// farterm - a small Direct2D + ConPTY terminal built to run Far Manager.
//
// Usage: farterm.exe [-p profile]... [command line]
//
// farterm.ini names kinds of tab ([profiles]: name = command line). Started
// without arguments, farterm shows a menu of them in an empty window - or opens
// those named there as `open` in [tabs]. -p opens the profile it names, and may
// be given more than once; a command line is a tab of its own, with no profile.
// The "+" shows the same menu, which also opens and reloads farterm.ini; a
// right-click on it opens the default profile (`new` in [tabs]) at once.
//
// The taskbar icon is the icon of the program the active tab was started with,
// with a small farterm icon in its corner.
//
// What a program reports about itself is used (Far reports both): the progress
// of a long job shows as a line in its tab and on the taskbar button, and a new
// tab starts in the folder the active tab's program is in.
//
// Keys the terminal keeps for itself; every other key goes to the application:
//   Ctrl+Shift+F1                      a list of these keys
//   Ctrl+Shift+T / Ctrl+Shift+W        the menu of "+" / close tab
//   Ctrl+Shift+PgDn / Ctrl+Shift+PgUp  next / previous tab
//   Ctrl+Shift+R                       name the tab (Enter keeps the name, Esc does not;
//                                      it goes before the title, an empty name takes it away)
//   Ctrl+Shift+F                       search: type the text; Enter or F3 goes to the match
//                                      before, Shift+Enter or Shift+F3 to the one after, Esc ends
//   Ctrl+Shift+C / Ctrl+Shift+V        copy the selection / paste
//   Shift+PgUp / Shift+PgDn            page through history (outside full-screen programs)
//   PgUp / PgDn                        the same in Far with its panels off
// While text is selected: Enter, Ctrl+C or Ctrl+Ins copy it, Esc drops it.
//
// The window has no Win32 caption. Its place is taken by a bar farterm draws:
// the tabs, a "+", and the minimize / maximize / close buttons. The bare part
// of the bar moves the window, and a double-click there maximizes it.
// A tab is closed by its cross (or a middle click), moved by dragging it, and
// named by a double-click. Tabs that do not fit are reached with the two arrows
// that then appear after them, or with the wheel over the bar.
//
// History: the strip at the right edge is the scrollbar; the wheel scrolls too.
// When the window changes width, history is wrapped again to fit.
//
// Mouse: dragging selects text when the application has not asked for the mouse;
// Shift+drag always does (Far asks for the mouse). Double-click selects a word.
// Right-click (Shift+right-click under Far) copies the selection, or pastes.

// With --box it is a small window for one program: the grid and a thin frame, no
// bar, no tabs. Alt+drag moves it, and it goes when the program ends, with the
// program's exit code. fbox.exe starts one and waits for it.
//
// This file is the start-up only. The rest of the window is in window.cpp (the
// window procedure, painting, the frame), tabs.cpp, input.cpp (keys, mouse,
// selection), entry.cpp (typing into the bar), popup.cpp (the menu and messages),
// settings.cpp (farterm.ini while farterm runs) and overlay.cpp (pictures); what
// they share is in app.h.

#include "app.h"

#include <cwchar>

// A place across the screen, or down it.
enum class Side { None, Low, Middle, High };

// What farterm was started with.
struct Arguments {
    std::vector<std::wstring> profiles; // each -p (or --profile) and the name after it
    std::wstring              command;  // the rest, verbatim: a command line to run
    bool                      box = false;
    bool                      keep = false;
    bool                      top = false;
    int                       cols = 0; // --size in cells...
    int                       rows = 0;
    int                       width = 0; // ...or the window's in pixels, as it is seen
    int                       height = 0;
    bool                      placed = false; // --at: each is a side, or pixels of the screen
    Side                      side_x = Side::None;
    Side                      side_y = Side::None;
    int                       x = 0;
    int                       y = 0;
    std::wstring              error; // an option that makes no sense
};

static bool to_number(const std::wstring& text, int low, int high, int& out) {
    wchar_t*   end = nullptr;
    const long value = std::wcstol(text.c_str(), &end, 10);
    if (text.empty() || *end || value < low || value > high) return false;
    out = static_cast<int>(value);
    return true;
}

// "80x20" is cells, "800x400px" pixels.
static bool parse_size(std::wstring text, Arguments& args) {
    const bool pixels = text.size() > 2 && _wcsicmp(text.c_str() + text.size() - 2, L"px") == 0;
    if (pixels) text.resize(text.size() - 2);
    const size_t x = text.find_first_of(L"xX");
    if (x == std::wstring::npos) return false;
    const std::wstring w = text.substr(0, x);
    const std::wstring h = text.substr(x + 1);
    if (pixels) return to_number(w, 50, 30000, args.width) && to_number(h, 20, 30000, args.height);
    return to_number(w, 10, 500, args.cols) && to_number(h, 1, 300, args.rows);
}

static bool parse_side(const std::wstring& text, const wchar_t* low, const wchar_t* high, Side& side, int& value) {
    side = _wcsicmp(text.c_str(), low) == 0         ? Side::Low
           : _wcsicmp(text.c_str(), L"center") == 0 ? Side::Middle
           : _wcsicmp(text.c_str(), high) == 0      ? Side::High
                                                    : Side::None;
    return side != Side::None || to_number(text, -100000, 100000, value);
}

// "100,200", "right,bottom", "center,40"
static bool parse_place(const std::wstring& text, Arguments& args) {
    const size_t comma = text.find(L',');
    args.placed = comma != std::wstring::npos &&
                  parse_side(text.substr(0, comma), L"left", L"right", args.side_x, args.x) &&
                  parse_side(text.substr(comma + 1), L"top", L"bottom", args.side_y, args.y);
    return args.placed;
}

static Arguments read_arguments() {
    Arguments      args;
    const wchar_t* p = GetCommandLineW();
    const auto     blank = [](wchar_t ch) { return ch == L' ' || ch == L'\t'; };
    const auto     word = [&] { // the next one, without its quotes
        std::wstring out;
        if (*p == L'"') {
            for (++p; *p && *p != L'"'; ++p) out += *p;
            if (*p) ++p;
        } else {
            for (; *p && !blank(*p); ++p) out += *p;
        }
        while (blank(*p)) ++p;
        return out;
    };
    word(); // our own program name
    for (;;) {
        const wchar_t* const here = p;
        const std::wstring   option = word();
        if (option == L"--box") {
            args.box = true;
            continue;
        }
        if (option == L"--keep") {
            args.keep = true;
            continue;
        }
        if (option == L"--top") {
            args.top = true;
            continue;
        }
        if (option == L"--size" || option == L"--at") {
            const bool         size = option == L"--size";
            const std::wstring value = word();
            if (!(size ? parse_size(value, args) : parse_place(value, args)) && args.error.empty())
                args.error = option + L" " + value +
                             (size ? L"\n\nA size is 80x20 (cells) or 800x400px (pixels)."
                                   : L"\n\nA place is 100,200 (pixels of the screen) or sides of it:\n"
                                     L"left, center or right, then top, center or bottom, as in right,bottom.");
            continue;
        }
        if (option != L"-p" && option != L"--profile") {
            args.command = here;
            return args;
        }
        std::wstring name = word();
        if (!name.empty()) args.profiles.push_back(std::move(name));
    }
}

// The tabs to start with, as far as there are any to open: those asked for in
// the command line, else those listed in the ini file. Returns false if the only
// thing there was to run could not be started.
static bool open_first_tabs(App& app, const Arguments& args) {
    if (!args.error.empty()) {
        show_message(app, L"Option not understood", args.error, {L"OK"}, true, PopupAction::None);
        return false;
    }
    std::wstring missing;
    const auto   open = [&](const std::wstring& name) {
        const TabProfile* profile = app.own_profiles ? find_profile(app.cfg, name) : nullptr;
        if (profile) open_profile(app, static_cast<int>(profile - app.cfg.profiles.data()));
        return profile != nullptr;
    };
    // A box holds one program: the first thing named, or else the default profile.
    for (const std::wstring& name : args.profiles)
        if (!(app.box && !app.tabs.empty()) && !open(name)) missing += (missing.empty() ? L"" : L"\n") + name;
    if (!args.command.empty() && !(app.box && !args.profiles.empty())) open_tab(app, args.command, std::wstring(), std::wstring(), app.cfg.env);

    if (app.box && args.profiles.empty() && args.command.empty()) {
        open_profile(app, app.default_profile);
    } else if (args.profiles.empty() && args.command.empty()) {
        for (const std::wstring& name : app.cfg.open) open(name);
        // Nothing to choose from, or the file says what to run: no menu.
        if (app.cfg.open.empty() && (!app.own_profiles || !app.cfg.command.empty()))
            open_tab(app, app.own_profiles ? app.cfg.command : app.cfg.profiles[0].command, std::wstring(), std::wstring(),
                     app.cfg.env);
    }
    if (!missing.empty() && app.popup.kind == PopupKind::None) {
        std::wstring names;
        if (app.own_profiles)
            for (const TabProfile& profile : app.cfg.profiles) names += (names.empty() ? L"" : L", ") + profile.name;
        show_message(app, L"No such profile", missing + L"\n\nIn farterm.ini: " + (names.empty() ? L"none" : names),
                     {L"OK"}, true, PopupAction::None);
    }
    return !app.tabs.empty() || (args.command.empty() && app.own_profiles && !app.box);
}

// The size and the place asked for, or the size from the settings where Windows
// put the window. What is seen of the window counts, not the room around it.
static void place_window(App& app, const Arguments& args) {
    const RECT unseen = unseen_frame(app.hwnd);
    SIZE       size = window_size_for_grid(app, args.cols ? args.cols : app.cfg.cols, args.rows ? args.rows : app.cfg.rows);
    if (args.width && args.error.empty())
        size = SIZE{args.width + unseen.left + unseen.right, args.height + unseen.top + unseen.bottom};

    POINT at{};
    if (args.placed) {
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        GetMonitorInfoW(MonitorFromWindow(app.hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT& work = monitor.rcWork;
        const auto  along = [](Side side, int value, LONG low, LONG high, LONG before, LONG after, LONG length) {
            const LONG seen = length - before - after;
            switch (side) {
            case Side::Low: return low - before;
            case Side::Middle: return low + (high - low - seen) / 2 - before;
            case Side::High: return high - seen - before;
            default: return value - before;
            }
        };
        at.x = along(args.side_x, args.x, work.left, work.right, unseen.left, unseen.right, size.cx);
        at.y = along(args.side_y, args.y, work.top, work.bottom, unseen.top, unseen.bottom, size.cy);
    }
    SetWindowPos(app.hwnd, nullptr, at.x, at.y, size.cx, size.cy,
                 (args.placed ? 0 : SWP_NOMOVE) | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    static App app; // static: too large and too long-lived for the stack
    load_config(app.cfg);
    // For the taskbar's progress interface; kept for the life of the process.
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    const Arguments args = read_arguments();
    app.started_with = args.command;
    app.box = args.box;
    app.keep = args.keep;
    set_profiles(app);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_FARTERM));
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)); // shown until the first frame
    wc.lpszClassName = L"FarTermWindow";
    if (!RegisterClassExW(&wc)) return 1;

    // Drawing stops at child windows: the only ones are the console windows of
    // the tabs (conwin.cpp), which cover something only where a program has a picture.
    const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    app.hwnd = CreateWindowExW(args.top ? WS_EX_TOPMOST : 0, wc.lpszClassName, L"farterm", style, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr,
                               nullptr, instance, &app);
    if (!app.hwnd) return 1;

    DragAcceptFiles(app.hwnd, TRUE);
    app.taskbar_message = RegisterWindowMessageW(L"TaskbarButtonCreated");
    ChangeWindowMessageFilterEx(app.hwnd, app.taskbar_message, MSGFLT_ALLOW, nullptr); // when farterm runs as administrator

    // To the screen it goes to first: another one may have another DPI.
    if (args.placed && args.side_x == Side::None && args.side_y == Side::None)
        SetWindowPos(app.hwnd, nullptr, args.x, args.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (args.box) { // text goes into the corners, so they are not cut off
        const DWM_WINDOW_CORNER_PREFERENCE square = DWMWCP_DONOTROUND;
        DwmSetWindowAttribute(app.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &square, sizeof(square));
    }

    const UINT dpi = GetDpiForWindow(app.hwnd);
    if (!app.renderer.init(app.hwnd, app.cfg.font_family, app.cfg.font_pt, dpi)) {
        // The one message farterm cannot draw itself: there is nothing to draw with.
        MessageBoxW(nullptr, L"Direct2D / DirectWrite initialisation failed.", L"farterm", MB_ICONERROR);
        return 1;
    }

    app.renderer.set_frames(app.cfg.frame_lines, app.cfg.frame_round);

    // Size the window so the client area holds the bar and the initial grid exactly.
    place_window(app, args);

    // Show first, spawn second: the launcher may ask for a maximized window, and
    // the child should start at the final grid size. Resizing a console right
    // after a full-screen program has painted makes conhost reflow that paint
    // into its buffer.
    // The settings may ask for one too. A box, and a window whose size or place
    // was named, are as they were asked for.
    const bool maximized = app.cfg.maximized && !args.box && !args.placed && !args.width && !args.cols;
    if (maximized && (show == SW_SHOWNORMAL || show == SW_SHOWDEFAULT || show == SW_SHOW)) show = SW_SHOWMAXIMIZED;
    ShowWindow(app.hwnd, show);
    if (maximized && IsIconic(app.hwnd)) { // started minimized: it is when it comes up
        WINDOWPLACEMENT place{};
        place.length = sizeof(place);
        if (GetWindowPlacement(app.hwnd, &place)) {
            place.flags |= WPF_RESTORETOMAXIMIZED;
            place.showCmd = SW_SHOWMINNOACTIVE;
            SetWindowPlacement(app.hwnd, &place);
        }
    }
    // Once it is on the screen Windows knows for certain what is seen of it.
    if ((args.placed || args.width) && !IsIconic(app.hwnd) && !IsZoomed(app.hwnd)) {
        if (const UINT now = GetDpiForWindow(app.hwnd); now != dpi) app.renderer.set_dpi(now);
        place_window(app, args);
    }

    apply_environment(app);

    // Nothing open yet: the window is empty, with the menu of profiles in it (or
    // first with a message, which the menu follows). If the one thing farterm was
    // to run could not be started, the window goes when that message is answered.
    const bool started = open_first_tabs(app, args);
    if (app.tabs.empty()) {
        if (!open_empty_tab(app)) return 1;
        if (!started)
            app.popup_action = PopupAction::CloseWindow;
        else if (app.popup.kind == PopupKind::None)
            show_profile_menu(app, true);
    }
    app.active = 0;

    app.perf.init();
    app.renderer.set_timed(app.perf.on);
    app.ready = true;
    app.focused = GetFocus() == app.hwnd; // the focus message came before we were ready
    update_border(app);
    if (app.focused) cur(app).term.focus(true);
    restart_blink(app);
    layout(app);
    update_title(app);
    update_icon(app);
    update_previews(app);
    if (!app.box) {
        app.environment = system_environment(); // what it changes to is looked at with every new tab
        start_updates(app);
    }

    // The tabs' messages posted so far are still in the queue: nothing has run a
    // message loop yet, so none was handed to the window before it was ready.

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    for (const HANDLE thread : app.ending) WaitForSingleObject(thread, INFINITE); // the tabs' programs have their time to end
    return started ? static_cast<int>(msg.wParam) : 1;
}
