// farterm - a small Direct2D + ConPTY terminal built to run Far Manager.
//
// Usage: farterm.exe [command line]     (default: `command` from farterm.ini, else %COMSPEC%)
//
// farterm.ini can name kinds of tab ([profiles]: name = command line), say which
// of them to open at start and which one "+" opens ([tabs]: open, new).
// Right-click the "+" to pick one from a menu.
//
// The taskbar icon is the icon of the program the active tab was started with.
//
// What a program reports about itself is used (Far reports both): the progress
// of a long job shows as a line in its tab and on the taskbar button, and a new
// tab starts in the folder the active tab's program is in.
//
// Keys the terminal keeps for itself; every other key goes to the application:
//   Ctrl+Shift+T / Ctrl+Shift+W        new tab / close tab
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
// selection), entry.cpp (typing into the bar) and overlay.cpp (pictures); what
// they share is in app.h.

#include "app.h"

// Everything after our own program name is the child's command line, verbatim
// (`from_args`). Without one: `command` from the ini file, and failing that the
// system shell.
static std::wstring child_command_line(const Config& cfg, bool& from_args) {
    const wchar_t* p = GetCommandLineW();
    if (*p == L'"') {
        ++p;
        while (*p && *p != L'"') ++p;
        if (*p) ++p;
    } else {
        while (*p && *p != L' ' && *p != L'\t') ++p;
    }
    while (*p == L' ' || *p == L'\t') ++p;
    from_args = *p != L'\0';
    if (from_args) return p;
    if (!cfg.command.empty()) return cfg.command;

    wchar_t     comspec[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"COMSPEC", comspec, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(comspec) : std::wstring(L"cmd.exe");
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    static App app; // static: too large and too long-lived for the stack
    app.cfg = load_config();
    // For the taskbar's progress interface; kept for the life of the process.
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    bool from_args = false;
    app.command = child_command_line(app.cfg, from_args);
    app.new_command = app.command;
    if (const TabProfile* profile = find_profile(app.cfg, app.cfg.new_tab)) {
        app.new_command = profile->command;
        app.new_name = profile->name;
    }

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

    const UINT dpi = GetDpiForWindow(app.hwnd);
    if (!app.renderer.init(app.hwnd, app.cfg.font_family, app.cfg.font_pt, dpi)) {
        // The one message farterm cannot draw itself: there is nothing to draw with.
        MessageBoxW(nullptr, L"Direct2D / DirectWrite initialisation failed.", L"farterm", MB_ICONERROR);
        return 1;
    }

    // Size the window so the client area holds the bar and the initial grid exactly.
    const SIZE size = window_size_for_grid(app, app.cfg.cols, app.cfg.rows);
    SetWindowPos(app.hwnd, nullptr, 0, 0, size.cx, size.cy,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    // Show first, spawn second: the launcher may ask for a maximized window, and
    // the child should start at the final grid size. Resizing a console right
    // after a full-screen program has painted makes conhost reflow that paint
    // into its buffer.
    ShowWindow(app.hwnd, show);

    // Lets programs know image requests will be understood (the Far plugin checks it).
    SetEnvironmentVariableW(L"FARTERM", L"1");
    if (!app.cfg.far_view) SetEnvironmentVariableW(L"FARTERM_VIEW", L"0"); // F3 on a picture stays Far's
    SetEnvironmentVariableW(L"FARTERM_VIEW_PAUSE", std::to_wstring(app.cfg.far_view_pause).c_str());

    if (app.cfg.cursor_blink) {
        const UINT system_rate = GetCaretBlinkTime(); // INFINITE = the user turned blinking off
        app.blink_ms = app.cfg.cursor_blink_ms > 0 ? static_cast<UINT>(app.cfg.cursor_blink_ms)
                                                   : (system_rate == INFINITE ? 0 : system_rate);
    }

    // A command line of our own opens just that; otherwise the tabs listed in
    // the ini file, and failing that one tab with the default command.
    if (!from_args)
        for (const std::wstring& name : app.cfg.open)
            if (const TabProfile* profile = find_profile(app.cfg, name)) open_tab(app, profile->command, profile->name);
    if (app.tabs.empty()) open_tab(app, app.command, std::wstring());
    // Nothing could be started. The message that says so is shown over an empty
    // tab, and the window goes when the message is answered.
    const bool nothing_started = app.tabs.empty();
    if (nothing_started) {
        if (!open_empty_tab(app)) return 1;
        app.popup_action = PopupAction::CloseWindow;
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
    return nothing_started ? 1 : static_cast<int>(msg.wParam);
}
