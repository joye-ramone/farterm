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
//                                      an empty name gives the tab its own title back)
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

// This file is the start-up only. The rest of the window is in window.cpp (the
// window procedure, painting, the frame), tabs.cpp, input.cpp (keys, mouse,
// selection), entry.cpp (typing into the bar), popup.cpp (the menu and messages),
// settings.cpp (farterm.ini while farterm runs) and overlay.cpp (pictures); what
// they share is in app.h.

#include "app.h"

// What farterm was started with.
struct Arguments {
    std::vector<std::wstring> profiles; // each -p (or --profile) and the name after it
    std::wstring              command;  // the rest, verbatim: a command line to run
};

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
    std::wstring missing;
    const auto   open = [&](const std::wstring& name) {
        const TabProfile* profile = app.own_profiles ? find_profile(app.cfg, name) : nullptr;
        if (profile) open_profile(app, static_cast<int>(profile - app.cfg.profiles.data()));
        return profile != nullptr;
    };
    for (const std::wstring& name : args.profiles)
        if (!open(name)) missing += (missing.empty() ? L"" : L"\n") + name;
    if (!args.command.empty()) open_tab(app, args.command, std::wstring());

    if (args.profiles.empty() && args.command.empty()) {
        for (const std::wstring& name : app.cfg.open) open(name);
        // Nothing to choose from, or the file says what to run: no menu.
        if (app.cfg.open.empty() && (!app.own_profiles || !app.cfg.command.empty()))
            open_tab(app, app.own_profiles ? app.cfg.command : app.cfg.profiles[0].command, std::wstring());
    }
    if (!missing.empty() && app.popup.kind == PopupKind::None) {
        std::wstring names;
        if (app.own_profiles)
            for (const TabProfile& profile : app.cfg.profiles) names += (names.empty() ? L"" : L", ") + profile.name;
        show_message(app, L"No such profile", missing + L"\n\nIn farterm.ini: " + (names.empty() ? L"none" : names),
                     {L"OK"}, true, PopupAction::None);
    }
    return !app.tabs.empty() || (args.command.empty() && app.own_profiles);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    static App app; // static: too large and too long-lived for the stack
    load_config(app.cfg);
    // For the taskbar's progress interface; kept for the life of the process.
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    const Arguments args = read_arguments();
    app.started_with = args.command;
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
    app.hwnd = CreateWindowExW(0, wc.lpszClassName, L"farterm", style, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr,
                               nullptr, instance, &app);
    if (!app.hwnd) return 1;

    DragAcceptFiles(app.hwnd, TRUE);
    app.taskbar_message = RegisterWindowMessageW(L"TaskbarButtonCreated");
    ChangeWindowMessageFilterEx(app.hwnd, app.taskbar_message, MSGFLT_ALLOW, nullptr); // when farterm runs as administrator

    const UINT dpi = GetDpiForWindow(app.hwnd);
    if (!app.renderer.init(app.hwnd, app.cfg.font_family, app.cfg.font_pt, dpi)) {
        // The one message farterm cannot draw itself: there is nothing to draw with.
        MessageBoxW(nullptr, L"Direct2D / DirectWrite initialisation failed.", L"farterm", MB_ICONERROR);
        return 1;
    }

    app.renderer.set_frames(app.cfg.frame_lines, app.cfg.frame_round);

    // Size the window so the client area holds the bar and the initial grid exactly.
    const SIZE size = window_size_for_grid(app, app.cfg.cols, app.cfg.rows);
    SetWindowPos(app.hwnd, nullptr, 0, 0, size.cx, size.cy,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    // Show first, spawn second: the launcher may ask for a maximized window, and
    // the child should start at the final grid size. Resizing a console right
    // after a full-screen program has painted makes conhost reflow that paint
    // into its buffer.
    ShowWindow(app.hwnd, show);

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

    // The tabs' messages posted so far are still in the queue: nothing has run a
    // message loop yet, so none was handed to the window before it was ready.

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return started ? static_cast<int>(msg.wParam) : 1;
}
