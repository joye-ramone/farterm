// The settings file while farterm runs: opening it, and taking its values over
// into the open window. Reading it is in config.cpp.

#include "app.h"

// What follows from the settings and is kept apart from them: what programs in
// new tabs are told, and the cursor's blink rate.
void apply_environment(App& app) {
    // Lets programs know image requests will be understood (the Far plugin checks it).
    SetEnvironmentVariableW(L"FARTERM", L"1");
    SetEnvironmentVariableW(L"FARTERM_VIEW", app.cfg.far_view ? nullptr : L"0"); // 0: F3 on a picture stays Far's
    SetEnvironmentVariableW(L"FARTERM_VIEW_PAUSE", std::to_wstring(app.cfg.far_view_pause).c_str());

    app.blink_ms = 0;
    if (app.cfg.cursor_blink) {
        const UINT system_rate = GetCaretBlinkTime(); // INFINITE = the user turned blinking off
        app.blink_ms = app.cfg.cursor_blink_ms > 0 ? static_cast<UINT>(app.cfg.cursor_blink_ms)
                                                   : (system_rate == INFINITE ? 0 : system_rate);
    }
}

// A first settings file: the example that comes with farterm, or failing that a few lines.
static bool create_settings(const std::wstring& path) {
    wchar_t     exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::wstring example(exe, n);
        example.resize(example.find_last_of(L"\\/") + 1);
        example += L"farterm.example.ini";
        if (CopyFileW(example.c_str(), path.c_str(), TRUE)) return true;
    }
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    static constexpr char kText[] = "; farterm settings. farterm.example.ini lists every key.\r\n\r\n"
                                    "[profiles]\r\n; Kinds of tab: name = command line.\r\ncmd = cmd.exe\r\n";
    DWORD      written = 0;
    const bool ok = WriteFile(file, kText, sizeof(kText) - 1, &written, nullptr) != FALSE;
    CloseHandle(file);
    return ok;
}

// Opens the file in whatever program opens such files, or in Notepad.
void open_settings(App& app) {
    keep_font_size(app); // the editor is to show what is in use
    const std::wstring path = config_path();
    const auto         opened = [&](const wchar_t* program, const std::wstring& what) {
        return reinterpret_cast<INT_PTR>(ShellExecuteW(app.hwnd, nullptr, program ? program : what.c_str(),
                                                       program ? what.c_str() : nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    };
    const bool there = GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES || create_settings(path);
    if (!there || (!opened(nullptr, path) && !opened(L"notepad.exe", L"\"" + path + L"\"")))
        show_message(app, L"Could not open the settings", path, {L"OK"}, true, PopupAction::None);
}

// "Save tab as profile" in the menu: asks for the name. What is saved is what
// the tab was started with and the folder it is in now.
static std::wstring new_profile_text(const App& app) {
    return L"Runs: " + app.new_profile.command +
           (app.new_profile.dir.empty() ? std::wstring() : L"\nIn:   " + app.new_profile.dir) + L"\n\nName of the profile:";
}

void ask_profile_name(App& app) {
    app.new_profile = active_tab_profile(app);
    show_message(app, L"Save tab as profile", new_profile_text(app), {L"Save", L"Cancel"}, false, PopupAction::SaveProfile);
    app.popup.input = true;
    app.popup.value = app.new_profile.name;
    app.popup.fresh = !app.popup.value.empty();
}

static std::wstring trimmed(const std::wstring& name) {
    const size_t first = name.find_first_not_of(L' ');
    return first == std::wstring::npos ? std::wstring() : name.substr(first, name.find_last_not_of(L' ') - first + 1);
}

// Whether the name typed can be one. If not, the question stays and says why.
bool check_profile_name(App& app) {
    const std::wstring name = trimmed(app.popup.value);
    const wchar_t*     why = nullptr;
    if (name.empty())
        why = L"It needs a name.";
    else if (name.find_first_of(L"=,") != std::wstring::npos || wcschr(L";#[\"", name[0]))
        why = L"Not a name for the settings file: no = or , in it, and no ; # [ \" at its start.";
    else if (find_profile(app.cfg, name))
        why = L"There is a profile with this name already.";
    if (!why) return true;
    app.popup.text = new_profile_text(app) + L"\n" + why;
    app.popup.error = true;
    invalidate_all(app);
    return false;
}

void save_tab_profile(App& app, const std::wstring& name) {
    const std::wstring path = config_path();
    app.new_profile.name = trimmed(name);
    const bool there = GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES || create_settings(path);
    // The first profile in the file: the default command, which was offered
    // without one, goes in before it to stay in the menu.
    const bool kept = !there || app.own_profiles || app.cfg.profiles.empty() || save_profile(app.cfg.profiles[0]);
    if (there && kept && save_profile(app.new_profile))
        reload_settings(app); // and it is in the menu
    else
        show_message(app, L"Could not write the settings", path, {L"OK"}, true, PopupAction::None);
}

// A font was picked from the list: it goes into the file.
void keep_font(App& app) {
    const std::wstring path = config_path();
    app.font_unsaved = false;
    app.cfg.font_family = app.renderer.font_family();
    app.cfg.font_pt = app.renderer.font_pt();
    const bool there = GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES || create_settings(path);
    if (!there || !save_font(app.cfg.font_family, app.cfg.font_pt))
        show_message(app, L"Could not write the settings", path, {L"OK"}, true, PopupAction::None);
}

// The size was changed with the wheel. Where it cannot be written down it holds
// for this window, and nothing is said: nobody asked for a file.
void keep_font_size(App& app) {
    KillTimer(app.hwnd, kFontSaveTimer);
    if (!app.font_unsaved) return;
    app.font_unsaved = false;
    const std::wstring path = config_path();
    app.cfg.font_pt = app.renderer.font_pt();
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES || create_settings(path))
        save_font(std::wstring(), app.cfg.font_pt);
}

// Reads the file again and puts everything in it to use at once, for the tabs
// that are open too. What only matters at start (the window's size in cells, the
// tabs to open) is left alone, and so is a program's environment once it runs.
void reload_settings(App& app) {
    keep_font_size(app);
    Config fresh;
    if (!load_config(fresh)) { // gone, or being written: what was read before stays
        show_message(app, L"Could not read the settings", config_path(), {L"OK"}, true, PopupAction::None);
        return;
    }
    const Config old = std::move(app.cfg);
    app.cfg = std::move(fresh);
    set_profiles(app);
    apply_environment(app);
    app.renderer.set_frames(app.cfg.frame_lines, app.cfg.frame_round);

    for (const auto& s : app.tabs) {
        s->term.set_options(app.cfg.term);
        if (s->overlay.active && s->overlay.pinned) { // the cells under a picture may look different now
            s->overlay.pinned = false;
            s->overlay.requested_at = GetTickCount64();
            SetTimer(app.hwnd, kSettleTimer, kSettleTickMs, nullptr);
        }
    }
    // A font that is the same as before is not set again.
    if (app.cfg.font_family != old.font_family || app.cfg.font_pt != old.font_pt)
        change_font(app, app.cfg.font_family, app.cfg.font_pt);
    update_previews(app);
    layout(app); // also redraws everything
    restart_blink(app);
}
