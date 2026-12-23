// Tabs: opening, closing, switching and moving them, and what follows the
// active one - the taskbar icon and the progress on the taskbar button.

#include "app.h"

#include <cstdio>

// A profile by name; upper and lower case are the same.
const TabProfile* find_profile(const Config& cfg, const std::wstring& name) {
    for (const TabProfile& profile : cfg.profiles)
        if (CompareStringOrdinal(profile.name.c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL) return &profile;
    return nullptr;
}

// The tab's own title, after the name the user gave it, if any: "work: C:\src".
std::wstring tab_label(const Session& s) {
    std::wstring label = !s.term.title().empty() ? s.term.title() : !s.name.empty() ? s.name : L"farterm";
    if (!s.custom_name.empty()) label.insert(0, s.custom_name + L": ");
    return label;
}

static void pty_write(const char* data, size_t len, void* user) {
    static_cast<Session*>(user)->pty.write(data, len);
}

// Puts a tab in another place among the tabs; the active tab stays the active one.
void move_tab(App& app, int from, int to) {
    const int count = static_cast<int>(app.tabs.size());
    if (from == to || from < 0 || to < 0 || from >= count || to >= count) return;
    const Session* const active = &cur(app);
    std::unique_ptr<Session> tab = std::move(app.tabs[static_cast<size_t>(from)]);
    app.tabs.erase(app.tabs.begin() + from);
    app.tabs.insert(app.tabs.begin() + to, std::move(tab));
    for (int i = 0; i < count; ++i)
        if (app.tabs[static_cast<size_t>(i)].get() == active) app.active = i;
    show_active_tab(app);
    invalidate_bar(app);
    update_previews(app);
}

// The executable a command line starts, looked up the way CreateProcess does:
// a quoted name as it stands, an unquoted one by trying ever longer pieces,
// each ending at a blank. Empty if it cannot be found.
static std::wstring program_path(const std::wstring& command) {
    const auto find = [](const std::wstring& name) {
        wchar_t     path[MAX_PATH];
        const DWORD n = SearchPathW(nullptr, name.c_str(), L".exe", MAX_PATH, path, nullptr);
        return (n > 0 && n < MAX_PATH) ? std::wstring(path, n) : std::wstring();
    };
    if (!command.empty() && command[0] == L'"') {
        const size_t close = command.find(L'"', 1);
        return find(command.substr(1, close == std::wstring::npos ? close : close - 1));
    }
    for (size_t blank = command.find_first_of(L" \t");; blank = command.find_first_of(L" \t", blank + 1)) {
        std::wstring found = find(command.substr(0, blank));
        if (!found.empty() || blank == std::wstring::npos) return found;
    }
}

// Works out what "+" offers and what it opens by itself: after the settings
// were read. Without any profile in them there is one, the default command: what
// farterm was started with, else `command` from the file, else the system shell.
void set_profiles(App& app) {
    Config&      cfg = app.cfg;
    std::wstring command = app.started_with.empty() ? cfg.command : app.started_with;
    app.own_profiles = !cfg.profiles.empty();
    app.default_profile = 0;
    app.last_profile = -1;
    if (!app.own_profiles) {
        if (command.empty()) {
            wchar_t     comspec[MAX_PATH];
            const DWORD n = GetEnvironmentVariableW(L"COMSPEC", comspec, MAX_PATH);
            command = (n > 0 && n < MAX_PATH) ? comspec : L"cmd.exe";
        }
        std::wstring name = program_path(command);
        if (name.empty()) name = command;
        name.erase(0, name.find_last_of(L"\\/") + 1); // npos + 1 is 0
        name.resize(std::min(name.size(), name.find_last_of(L'.')));
        cfg.profiles.push_back(TabProfile{std::move(name), std::move(command), {}});
    } else {
        if (const TabProfile* profile = find_profile(cfg, cfg.new_tab))
            app.default_profile = static_cast<int>(profile - cfg.profiles.data());
        if (const TabProfile* profile = find_profile(cfg, cfg.last_tab))
            app.last_profile = static_cast<int>(profile - cfg.profiles.data());
    }
}

static void load_icons(Session& s, const std::wstring& command) {
    const std::wstring path = program_path(command);
    if (!path.empty()) ExtractIconExW(path.c_str(), 0, &s.icon_big, &s.icon_small, 1);
}

// The taskbar's own interface, made the first time there is something to show.
ITaskbarList3* taskbar_list(App& app) {
    if (!app.taskbar) {
        if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&app.taskbar))))
            return nullptr;
        if (FAILED(app.taskbar->HrInit())) app.taskbar.Reset();
    }
    return app.taskbar.Get();
}

// farterm's own icon, in one of the system's sizes (SM_CXICON, SM_CYICON...).
HICON own_icon(int cx, int cy) {
    return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_FARTERM), IMAGE_ICON,
                                         GetSystemMetrics(cx), GetSystemMetrics(cy), LR_SHARED));
}

// The taskbar and Alt+Tab show the icon of the program in the active tab, or
// farterm's own if that program has none. A program's icon has farterm's small
// one in its corner on the taskbar, to tell it from the program in a window of its own.
void update_icon(App& app) {
    const Session& s = cur(app);
    const HICON    big = s.icon_big ? s.icon_big : own_icon(SM_CXICON, SM_CYICON);
    const HICON    little = s.icon_small ? s.icon_small : s.icon_big ? s.icon_big : own_icon(SM_CXSMICON, SM_CYSMICON);
    SendMessageW(app.hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
    SendMessageW(app.hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(little));
    if (ITaskbarList3* const bar = taskbar_list(app)) {
        const bool others = s.icon_big || s.icon_small;
        bar->SetOverlayIcon(app.hwnd, others ? own_icon(SM_CXSMICON, SM_CYSMICON) : nullptr, others ? L"farterm" : L"");
    }
}

static bool is_folder(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

// The folder a new tab starts in: the one the active tab's program says it is
// in, if it says so and the folder is there; otherwise farterm's own. (The
// terminal only takes a folder on a drive for an answer, never a network name.)
static std::wstring new_tab_dir(App& app) {
    if (app.tabs.empty()) return {};
    const std::wstring& dir = cur(app).term.reported_dir();
    return !dir.empty() && is_folder(dir) ? dir : std::wstring();
}

// The active tab as a profile: what it was started with, in the folder it is in
// as far as that is known. The name is only a suggestion.
TabProfile active_tab_profile(App& app) {
    const Session& s = cur(app);
    TabProfile     profile{s.custom_name, s.command, new_tab_dir(app)};
    if (profile.dir.empty()) profile.dir = s.dir;
    if (profile.name.empty() && !profile.dir.empty()) {
        std::wstring dir = profile.dir;
        while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L':')) dir.pop_back();
        profile.name = dir.substr(dir.find_last_of(L'\\') + 1); // npos + 1 is 0
    }
    return profile;
}

// Progress on the taskbar button: the active tab's, or failing that the first
// tab that reports any, so a copy running in a background tab still shows.
void update_progress(App& app) {
    const Session* shown = nullptr;
    if (!app.tabs.empty() && cur(app).term.progress_state() != ProgressState::None) shown = &cur(app);
    for (size_t i = 0; !shown && i < app.tabs.size(); ++i)
        if (app.tabs[i]->term.progress_state() != ProgressState::None) shown = app.tabs[i].get();
    if (!shown && !app.taskbar) return; // nothing to show and nothing to take back

    if (!taskbar_list(app)) return;
    TBPFLAG flag = TBPF_NOPROGRESS;
    if (shown) {
        switch (shown->term.progress_state()) {
        case ProgressState::Normal: flag = TBPF_NORMAL; break;
        case ProgressState::Error: flag = TBPF_ERROR; break;
        case ProgressState::Indeterminate: flag = TBPF_INDETERMINATE; break;
        case ProgressState::Paused: flag = TBPF_PAUSED; break;
        case ProgressState::None: break;
        }
    }
    app.taskbar->SetProgressState(app.hwnd, flag);
    if (flag == TBPF_NORMAL || flag == TBPF_ERROR || flag == TBPF_PAUSED)
        app.taskbar->SetProgressValue(app.hwnd, static_cast<ULONGLONG>(shown->term.progress_percent()), 100);
}

// What a tab's programs show to have the tab brought forward: 32 random digits.
static std::string new_code() {
    GUID id{};
    if (FAILED(CoCreateGuid(&id))) return {}; // no code: nothing is taken for one
    char text[33];
    std::snprintf(text, sizeof(text), "%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x", id.Data1, id.Data2, id.Data3, id.Data4[0],
                  id.Data4[1], id.Data4[2], id.Data4[3], id.Data4[4], id.Data4[5], id.Data4[6], id.Data4[7]);
    return text;
}

// `command` and `dir` are as written in the settings: they may have %VARIABLES%
// in them. `changes` are those of the tab's environment ([env] in the settings);
// without any it gets farterm's own.
bool open_tab(App& app, const std::wstring& command, const std::wstring& name, const std::wstring& dir,
              const Environment& changes) {
    if (app.ready && !app.environment.empty()) { // PATH may have changed since the tab before
        Environment now = system_environment();
        follow_environment(app.environment, now);
        if (!now.empty()) app.environment = std::move(now);
    }
    // The tab's own environment is made from farterm's, which does not change:
    // the other tabs, and farterm itself, never see what it sets.
    Environment env;
    if (!changes.empty()) {
        env = own_environment();
        change_environment(env, changes);
    }
    const std::wstring line = changes.empty() ? expand_variables(command) : expand_in(env, command);
    const std::wstring folder = changes.empty() ? dir : expand_in(env, dir);
    if (!folder.empty() && !is_folder(folder)) {
        show_start_error(app, line + L"\nNo such folder: " + folder);
        return false;
    }

    int cols, rows;
    grid_size(app, cols, rows);

    auto s = std::make_unique<Session>();
    s->id = app.next_session_id++;
    s->name = name;
    s->command = command;
    s->dir = folder;
    const std::string  code = new_code();
    const std::wstring wide_code(code.begin(), code.end());
    s->term.set_code(code);
    SetEnvironmentVariableW(L"FARTERM_TAB", wide_code.c_str()); // for this tab's programs
    std::wstring block;
    if (!changes.empty()) {
        change_environment(env, {{L"FARTERM_TAB", wide_code}});
        block = environment_block(std::move(env));
    }
    if (!s->term.init(cols, rows, app.cfg.term, pty_write, s.get()) ||
        !s->pty.start(line.c_str(), folder.c_str(), cols, rows, app.hwnd, kMsgPtyData, kMsgChildExit,
                      static_cast<LPARAM>(s->id), block.empty() ? nullptr : block.c_str())) {
        show_start_error(app, line);
        return false;
    }

    load_icons(*s, line);

    if (window_empty(app)) {
        app.tabs.clear(); // its place is taken
    } else if (!app.tabs.empty()) {
        end_entry(app, true);
        clear_selection(app);
        if (app.focused) cur(app).term.focus(false);
    }
    app.tabs.push_back(std::move(s));
    app.active = static_cast<int>(app.tabs.size()) - 1;
    SetTimer(app.hwnd, kConsoleAdoptTimer, 250, nullptr); // its console window is taken in once it is there
    if (!app.ready) return true; // the first tab: wWinMain finishes the setup
    if (app.focused) cur(app).term.focus(true);
    layout(app);
    update_title(app);
    update_icon(app);
    update_progress(app);
    update_previews(app);
    return true;
}

// A tab with no program in it, for a window in which nothing has been opened
// yet: the menu, or the message that something could not be started, has to be
// shown over something. The first tab opened takes its place.
bool open_empty_tab(App& app) {
    int cols, rows;
    grid_size(app, cols, rows);
    auto s = std::make_unique<Session>();
    s->id = app.next_session_id++;
    if (!s->term.init(cols, rows, app.cfg.term, pty_write, s.get())) return false;
    s->empty = true;
    s->term.feed("\x1b[?25l", 6); // no cursor
    app.tabs.push_back(std::move(s));
    app.active = static_cast<int>(app.tabs.size()) - 1;
    return true;
}

bool open_profile(App& app, int index) {
    if (index < 0 || static_cast<size_t>(index) >= app.cfg.profiles.size()) return false;
    const TabProfile profile = app.cfg.profiles[static_cast<size_t>(index)];
    Environment      changes = app.cfg.env; // [env] first, then [env name]
    changes.insert(changes.end(), profile.env.begin(), profile.env.end());
    return open_tab(app, profile.command, profile.name, profile.dir.empty() ? new_tab_dir(app) : profile.dir, changes);
}

// A profile picked in the menu, and started: it is the one lit in the menu from
// now on, in this window and in the next, as the settings file keeps it.
static void remember_profile(App& app, int index) {
    if (!app.own_profiles || index == app.last_profile) return;
    app.last_profile = index;
    app.cfg.last_tab = app.cfg.profiles[static_cast<size_t>(index)].name;
    save_last_tab(app.cfg.last_tab); // without a file it is kept until farterm ends
}

// The menu of "+" and Ctrl+Shift+T: the profiles, and what else there is to do
// with farterm itself. It hangs from the "+" that was clicked, or is in the
// middle of the window. The profile picked last is lit, or else the default one.
void show_profile_menu(App& app, bool centred) {
    PopupState menu;
    for (const TabProfile& profile : app.cfg.profiles) menu.items.push_back(profile.name);
    menu.split = static_cast<int>(menu.items.size());
    menu.items.insert(menu.items.end(), {L"Open settings", L"Reload settings", L"Keys and version\tCtrl+Shift+F1", L"Font", L"Check for updates"});
    if (!window_empty(app)) menu.items.push_back(L"Save tab as profile"); // last: the numbers of the others stay
    menu.current = app.last_profile >= 0 ? app.last_profile : app.default_profile;
    menu.centred = centred;
    menu.x = bar_layout(app).new_x;
    menu.y = app.renderer.bar_px();
    show_menu(app, std::move(menu), PopupAction::OpenProfile);
}

// An entry of that menu was picked.
void choose_profile_menu(App& app, int index) {
    switch (index - static_cast<int>(app.cfg.profiles.size())) {
    case 0: open_settings(app); break;
    case 1: reload_settings(app); break;
    case 2: toggle_keys(app); break;
    case 3: show_font_menu(app); break;
    case 4: check_for_updates(app); break;
    case 5: ask_profile_name(app); break;
    default:
        if (open_profile(app, index)) remember_profile(app, index);
        break;
    }
}

void switch_tab(App& app, int index) {
    if (index < 0 || index >= static_cast<int>(app.tabs.size()) || index == app.active) return;
    end_entry(app, true);
    clear_selection(app);
    if (app.focused) cur(app).term.focus(false);
    app.active = index;
    show_active_tab(app);
    if (app.focused) cur(app).term.focus(true);
    bool all = false;
    cur(app).term.take_damage(app.damage, all);
    app.blink_on = true;
    update_title(app);
    update_icon(app);
    update_progress(app);
    update_previews(app);
    place_console_windows(app);
    invalidate_all(app);
}

// Ends the program of a tab that is gone from the window, on a thread of its
// own: one that does not end when its console is closed is waited for, for some
// seconds, and the window must not stand still for that.
void end_session(App& app, std::unique_ptr<Session> s) {
    std::erase_if(app.ending, [](HANDLE thread) {
        return WaitForSingleObject(thread, 0) == WAIT_OBJECT_0 && CloseHandle(thread);
    });
    const auto run = [](void* session) -> DWORD {
        delete static_cast<Session*>(session);
        return 0;
    };
    if (const HANDLE thread = CreateThread(nullptr, 0, run, s.get(), 0, nullptr)) {
        (void)s.release(); // the thread's now
        app.ending.push_back(thread);
    }
}

// Closing a tab ends its child process. The last tab takes the window with it.
void close_tab(App& app, int index) {
    if (index < 0 || index >= static_cast<int>(app.tabs.size())) return;
    // Typing that belongs to this tab ends with it; a tab being dragged is let go.
    if ((app.entry == Entry::Rename && app.tabs[static_cast<size_t>(index)]->id == app.rename_id) ||
        (app.entry == Entry::Find && index == app.active))
        end_entry(app, false);
    app.drag_tab = -1;
    app.hot = BarHit{};
    app.down = BarHit{};
    clear_selection(app);
    // The last tab: the window goes, and WM_DESTROY ends the tab. Not the other
    // way round - the window gets messages on its way out (it loses the focus),
    // and those expect a tab to be there.
    if (app.tabs.size() == 1) {
        DestroyWindow(app.hwnd);
        return;
    }
    const bool was_active = index == app.active;
    release_console_window(*app.tabs[static_cast<size_t>(index)]);
    remove_preview(app, *app.tabs[static_cast<size_t>(index)]);
    end_session(app, std::move(app.tabs[static_cast<size_t>(index)]));
    app.tabs.erase(app.tabs.begin() + index);
    if (index < app.active || app.active >= static_cast<int>(app.tabs.size())) --app.active;
    if (was_active && app.focused) cur(app).term.focus(true);
    layout(app);
    update_title(app);
    update_icon(app); // before this the window still held the closed tab's icon
    update_progress(app);
    update_previews(app);
}
