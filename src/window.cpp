// The window itself: what gets invalidated and painted, the grid's size, the
// frame without a Win32 caption, and the window procedure.

#include "app.h"

void invalidate_all(App& app) {
    InvalidateRect(app.hwnd, nullptr, FALSE);
}

// In full screen and in a box there is no bar. While a name or a search text is typed, the
// box it is typed in shows alone, over the top right corner of the grid.
static bool sync_bar(App& app) {
    const bool over = (app.fullscreen || app.box) && app.entry != Entry::None;
    if (over == app.renderer.bar_over()) return false;
    app.renderer.set_bar_over(over);
    return true;
}

void invalidate_bar(App& app) {
    if (sync_bar(app)) return invalidate_all(app); // it came or went: what it covered is redrawn too
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    rc.bottom = app.renderer.bar_px();
    if (rc.bottom > 0) InvalidateRect(app.hwnd, &rc, FALSE);
}

void invalidate_scrollbar(App& app) {
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    rc.left = rc.right - app.renderer.scrollbar_width();
    rc.top = app.renderer.top_inset();
    InvalidateRect(app.hwnd, &rc, FALSE);
}

// The empty tab is not one to show.
static int tabs_in_bar(const App& app) {
    return window_empty(app) ? 0 : static_cast<int>(app.tabs.size());
}

BarHit bar_hit(App& app, int x, int y) {
    return app.renderer.bar_at(x, y, tabs_in_bar(app), app.tab_first, app.entry == Entry::Find);
}

Renderer::BarLayout bar_layout(App& app) {
    return app.renderer.bar_layout(tabs_in_bar(app), app.tab_first, app.entry == Entry::Find);
}

// The first tab shown when they do not all fit, with tab `index` among those shown.
static int first_with(App& app, int index) {
    const Renderer::BarLayout l = bar_layout(app);
    int first = l.first;
    if (index < first) first = index;
    if (index >= first + l.shown) first = index - l.shown + 1;
    return std::max(0, first);
}

// Keeps the active tab among those shown.
void show_active_tab(App& app) {
    app.tab_first = first_with(app, app.active);
}

// History that can be scrolled to: none on the alternate screen.
int shown_history(const Session& s) {
    return s.term.history_hidden() ? 0 : s.term.history_size();
}

// Rows [first, end) of the active tab.
void invalidate_rows(App& app, int first, int end) {
    const Terminal& term = cur(app).term;
    first = std::max(first, 0);
    end = std::min(end, term.rows());
    if (end <= first) return;
    const RECT band = app.renderer.rows_rect(first, end, term.cols(), term.rows());
    InvalidateRect(app.hwnd, &band, FALSE);
}

// Invalidates what the active terminal changed: the whole window, or only the
// bands of the rows that did. WM_PAINT then redraws exactly the rows in the
// update region. A selection whose text changed under it is dropped.
void redraw_if_dirty(App& app) {
    bool all = false;
    if (!cur(app).term.take_damage(app.damage, all)) return;

    if (app.sel.active || app.sel.dragging) {
        int r0, c0, r1, c1;
        sel_range(app.sel, r0, c0, r1, c1);
        bool hit = all;
        for (int r = r0; r <= r1 && !hit; ++r)
            hit = r >= 0 && r < static_cast<int>(app.damage.size()) && app.damage[static_cast<size_t>(r)];
        if (hit) clear_selection(app);
    }

    if (all) {
        invalidate_all(app);
        return;
    }
    const int rows = static_cast<int>(app.damage.size());
    for (int r = 0; r < rows;) {
        if (!app.damage[static_cast<size_t>(r)]) {
            ++r;
            continue;
        }
        int end = r + 1;
        while (end < rows && app.damage[static_cast<size_t>(end)]) ++end;
        invalidate_rows(app, r, end);
        r = end;
    }
}

// --- Cursor blink ---

static void invalidate_cursor_row(App& app) {
    const Terminal& term = cur(app).term;
    if (term.cursor_visible()) invalidate_rows(app, term.cursor_view_row(), term.cursor_view_row() + 1);
}

// Shows the cursor and starts its blink period over (typing keeps it lit).
void restart_blink(App& app) {
    KillTimer(app.hwnd, kBlinkTimer);
    if (!app.blink_on) {
        app.blink_on = true;
        invalidate_cursor_row(app);
    }
    if (app.focused && app.blink_ms > 0) SetTimer(app.hwnd, kBlinkTimer, app.blink_ms, nullptr);
}

// ---------------------------------------------------------------------------
// The window's size and the grid that fits it
// ---------------------------------------------------------------------------

void update_title(App& app) {
    SetWindowTextW(app.hwnd, tab_label(cur(app)).c_str());
    update_far_mark(app);
}

// The window is marked while the tab that is shown has a Far in it, for
// programs that want to know whether a Far is in front (evgo, which leaves its
// key to Far then). They follow the window's title, so they are told that way
// to look again.
void update_far_mark(App& app) {
    const bool has_far = cur(app).term.far_here();
    if (has_far == (GetPropW(app.hwnd, L"farterm.far") != nullptr)) return;
    if (has_far)
        SetPropW(app.hwnd, L"farterm.far", reinterpret_cast<HANDLE>(1));
    else
        RemovePropW(app.hwnd, L"farterm.far");
    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, app.hwnd, OBJID_WINDOW, CHILDID_SELF);
}

// Outer size of the window whose client area is w x h. The client area reaches
// the window's top edge (see on_nccalcsize), so only the other three sides add to it.
static SIZE window_size_for(HWND hwnd, int w, int h) {
    RECT rc{0, 0, w, h};
    AdjustWindowRectExForDpi(&rc, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE,
                             static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), GetDpiForWindow(hwnd));
    return SIZE{rc.right - rc.left, rc.bottom};
}

// The strip the title bar takes from the grid: none in full screen, nor in a box.
static int bar_inset(const App& app) {
    return app.fullscreen || app.box ? 0 : app.renderer.bar_height();
}

// The grid that fits the client area beside the title bar and the scrollbar.
void grid_size(App& app, int& cols, int& rows) {
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    if (IsIconic(app.hwnd)) {
        // A minimized window has no client area. A program started in it now
        // would get a grid two cells wide and wrap whatever it prints first
        // into the history: use the area the window has when it is back.
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        if (GetWindowPlacement(app.hwnd, &placement)) {
            const SIZE frame = window_size_for(app.hwnd, 0, 0);
            rc.right = placement.rcNormalPosition.right - placement.rcNormalPosition.left - frame.cx;
            rc.bottom = placement.rcNormalPosition.bottom - placement.rcNormalPosition.top - frame.cy;
        }
    }
    cols = std::max(2, (static_cast<int>(rc.right) - app.renderer.scrollbar_width()) / app.renderer.cell_width());
    rows = std::max(1, (static_cast<int>(rc.bottom) - bar_inset(app)) / app.renderer.cell_height());
}

// Outer size of the window that holds a grid of cols x rows.
SIZE window_size_for_grid(App& app, int cols, int rows) {
    return window_size_for(app.hwnd, cols * app.renderer.cell_width() + app.renderer.scrollbar_width(),
                           rows * app.renderer.cell_height() + bar_inset(app));
}

// Fits the grid to the client area and tells every tab's libvterm and ConPTY.
// The title bar takes a strip at the top, the scrollbar one at the right.
void layout(App& app) {
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0 || app.tabs.empty()) return;
    app.renderer.set_top_inset(bar_inset(app));
    sync_bar(app);
    app.renderer.resize(static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom));

    int cols, rows;
    grid_size(app, cols, rows);
    app.has_match = false; // the rows it named are not where they were
    show_active_tab(app);
    for (const auto& s : app.tabs) {
        if (cols != s->term.cols() || rows != s->term.rows()) {
            clear_overlay(app, *s); // its cell coordinates mean nothing in the new grid
            s->term.resize(cols, rows);
            s->pty.resize(cols, rows);
        } else if (s->overlay.active && (s->overlay.decode_cell_w != app.renderer.cell_width() ||
                                         s->overlay.decode_cell_h != app.renderer.cell_height())) {
            request_decode(app, *s); // same grid, new cell size (zoom, DPI): decode again at that size
        }
    }
    clear_selection(app);
    place_console_windows(app);
    bool all = false;
    cur(app).term.take_damage(app.damage, all); // everything is redrawn anyway
    invalidate_all(app);
    stale_previews(app);
}

// Another font or size. A normal window grows or shrinks around the same grid,
// so the application is not resized (and conhost does not reflow); a maximized
// window keeps its size and changes the grid instead.
void change_font(App& app, const std::wstring& family, float pt) {
    const int cols = cur(app).term.cols();
    const int rows = cur(app).term.rows();
    if (!app.renderer.set_font(family, pt)) return;

    if (IsIconic(app.hwnd)) { // the size it comes back with
        const SIZE      size = window_size_for_grid(app, cols, rows);
        WINDOWPLACEMENT place{};
        place.length = sizeof(place);
        if (!app.fullscreen && GetWindowPlacement(app.hwnd, &place)) {
            place.rcNormalPosition.right = place.rcNormalPosition.left + size.cx;
            place.rcNormalPosition.bottom = place.rcNormalPosition.top + size.cy;
            place.showCmd = SW_SHOWMINNOACTIVE;
            SetWindowPlacement(app.hwnd, &place);
        }
    } else if (!IsZoomed(app.hwnd) && !app.fullscreen) {
        const SIZE size = window_size_for_grid(app, cols, rows);
        SetWindowPos(app.hwnd, nullptr, 0, 0, size.cx, size.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    layout(app);
}

// Ctrl+Wheel: one point per notch. The size goes into the settings.
void zoom(App& app, int steps) {
    const float pt = std::clamp(app.renderer.font_pt() + static_cast<float>(steps), kMinFontPt, kMaxFontPt);
    if (pt == app.renderer.font_pt()) return;
    change_font(app, app.renderer.font_family(), pt);
    if (app.box) return; // a small window's size is its own
    app.font_unsaved = true;
    SetTimer(app.hwnd, kFontSaveTimer, kFontSaveMs, nullptr); // starts over with every notch
}

// Alt+Shift+Enter: the window takes the whole screen it is on - no frame, no
// bar, over the taskbar - and goes back to where it was. The tab shortcuts
// work as ever; a name or a search text is typed in a box of its own.
void toggle_fullscreen(App& app) {
    const HWND     hwnd = app.hwnd;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const UINT     flags = SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED;
    if (!app.fullscreen) {
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        app.windowed.length = sizeof(app.windowed);
        if (!GetWindowPlacement(hwnd, &app.windowed) ||
            !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
            return;
        app.windowed_style = static_cast<DWORD>(style);
        app.fullscreen = true;
        set_bar_state(app, BarHit{}, BarHit{});
        app.drag_tab = -1;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
        const RECT& rc = monitor.rcMonitor;
        SetWindowPos(hwnd, nullptr, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, flags);
    } else {
        app.fullscreen = false;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style | (app.windowed_style & WS_OVERLAPPEDWINDOW));
        // "Normal" would also make it the active window, which is not this key's to decide.
        if (app.windowed.showCmd == SW_SHOWNORMAL) app.windowed.showCmd = SW_SHOWNOACTIVATE;
        SetWindowPlacement(hwnd, &app.windowed);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, flags | SWP_NOMOVE | SWP_NOSIZE);
    }
    layout(app); // the size may be the same (a maximized window on a screen without a taskbar): the bar is not
}

// FARTERM_DUMP=<file>: everything the programs send, byte for byte, appended to
// that file. For finding out what a program really asked for.
static void dump_output(const char* data, size_t len) {
    static HANDLE file = [] {
        wchar_t path[MAX_PATH];
        const DWORD n = GetEnvironmentVariableW(L"FARTERM_DUMP", path, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return INVALID_HANDLE_VALUE;
        return CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }();
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, data, static_cast<DWORD>(len), &written, nullptr);
}

static void drain_pty(App& app, Session& s) {
    s.pty.take_output(s.io_buf);
    if (s.io_buf.empty()) return;
    const bool active = &s == &cur(app);
    s.last_output_at = GetTickCount64();
    if (active && app.perf.key_at && !app.perf.output_at) app.perf.output_at = Perf::now();
    dump_output(s.io_buf.data(), s.io_buf.size());
    s.term.feed(s.io_buf.data(), s.io_buf.size());

    ImageCommand cmd;
    while (s.term.take_image_command(cmd)) apply_image_command(app, s, cmd);
    if (s.term.take_title_changed()) {
        if (active) update_title(app);
        name_preview(s);
        invalidate_bar(app); // the bar shows every tab's title
        stale_previews(app);
    }
    if (s.term.take_report_changed()) {
        invalidate_bar(app); // ...and every tab's progress
        update_progress(app);
        stale_previews(app);
    }
    if (active) {
        update_far_mark(app);
        redraw_if_dirty(app); // a background tab is drawn in full when it comes forward
    } else {
        stale_previews(app, &s);
    }
    // Its program has something to show. The window comes to the front if
    // Windows lets it; whoever sent the program there has usually seen to that.
    if (s.term.take_front_asked() && app.ready && app.popup.kind == PopupKind::None) {
        for (size_t i = 0; i < app.tabs.size(); ++i)
            if (app.tabs[i].get() == &s) switch_tab(app, static_cast<int>(i));
        if (IsIconic(app.hwnd)) ShowWindow(app.hwnd, SW_RESTORE);
        SetForegroundWindow(app.hwnd);
    }
}

// What a frame shows of a tab, whether that is the window or a picture of the tab.
static void tab_frame(App& app, Session& s, FrameInfo& frame, OverlayView& view) {
    frame.focused = app.focused;
    frame.dim = app.cfg.dim;
    frame.cursor_look = app.cfg.cursor_look;
    frame.cursor_colored = app.cfg.cursor_colored;
    frame.cursor_color = app.cfg.cursor_color;
    frame.overlay = overlay_view(s, view, app.cfg.term.palette) ? &view : nullptr;
    frame.history = shown_history(s);
    frame.scroll_offset = s.term.scroll_offset();

    app.titles.clear();
    if (!window_empty(app))
        for (const auto& tab : app.tabs) app.titles.push_back(tab_label(*tab));
    frame.bar.tabs = &app.titles;
    app.progress.clear();
    for (const auto& tab : app.tabs)
        app.progress.push_back(TabProgress{static_cast<uint8_t>(tab->term.progress_state()),
                                           static_cast<uint8_t>(tab->term.progress_percent())});
    frame.bar.progress = &app.progress;
    frame.bar.maximized = app.fullscreen || IsZoomed(app.hwnd) != FALSE;
}

// The window's client area as it would be with that tab in front, for the
// taskbar's previews; the caller deletes it. Null if it cannot be drawn.
HBITMAP tab_picture(App& app, int index) {
    Session&    s = *app.tabs[static_cast<size_t>(index)];
    FrameInfo   frame;
    OverlayView view;
    tab_frame(app, s, frame, view);
    if (app.renderer.bar_over()) frame.bar.tabs = nullptr; // only the box something is typed in, for the active tab
    frame.bar.active = index;
    frame.bar.first = first_with(app, index);
    return app.renderer.picture(s.term, frame);
}

// The update region says what to draw: the row bands invalidated by
// redraw_if_dirty, plus anything the system or the other code paths invalidated.
static void on_paint(App& app) {
    const HRGN region = CreateRectRgn(0, 0, 0, 0);
    const int  kind = GetUpdateRgn(app.hwnd, region, FALSE); // before BeginPaint, which empties it
    PAINTSTRUCT ps;
    BeginPaint(app.hwnd, &ps);

    Session&  s = cur(app);
    // A picture that is leaving holds the window as it is (Overlay in app.h):
    // what would be painted now is painted when it lets go.
    if (s.overlay.active && s.overlay.held && app.popup.kind == PopupKind::None) {
        DeleteObject(region);
        EndPaint(app.hwnd, &ps);
        return;
    }
    const int cols = s.term.cols();
    const int rows = s.term.rows();
    // A menu or a message over the grid is only drawn by a full frame.
    bool      everything = kind == ERROR || kind == NULLREGION || app.popup.kind != PopupKind::None || app.renderer.bar_over();
    bool      bar = false;
    if (!everything) {
        // The margins around the grid are only drawn by a full frame; the title
        // bar can be redrawn on its own.
        RECT client{};
        GetClientRect(app.hwnd, &client);
        const RECT grid = app.renderer.rows_rect(0, rows, cols, rows);
        const RECT strip{0, 0, client.right, app.renderer.bar_px()};
        const RECT above{0, strip.bottom, client.right, grid.top};
        const RECT below{0, grid.bottom, client.right, client.bottom};
        everything = (above.bottom > above.top && RectInRegion(region, &above)) ||
                     (below.bottom > below.top && RectInRegion(region, &below));
        bar = strip.bottom > 0 && RectInRegion(region, &strip);
    }
    if (!everything) {
        app.paint_rows.assign(static_cast<size_t>(rows), 0);
        int count = 0;
        for (int r = 0; r < rows; ++r) {
            const RECT band = app.renderer.rows_rect(r, r + 1, cols, rows);
            if (RectInRegion(region, &band)) {
                app.paint_rows[static_cast<size_t>(r)] = 1;
                ++count;
            }
        }
        everything = count == rows && bar;
    }
    DeleteObject(region);

    FrameInfo   frame;
    OverlayView view;
    tab_frame(app, s, frame, view);
    frame.cursor_on = !app.focused || app.blink_on;
    frame.only_rows = everything ? nullptr : app.paint_rows.data();
    if (app.sel.active) {
        frame.selection = true;
        sel_range(app.sel, frame.sel_row0, frame.sel_col0, frame.sel_row1, frame.sel_col1);
    }
    if (app.has_match && app.match_row0 >= s.term.history_dropped()) {
        frame.match = true;
        frame.match_row0 = s.term.view_row_of(static_cast<int>(app.match_row0 - s.term.history_dropped()));
        frame.match_row1 = s.term.view_row_of(static_cast<int>(app.match_row1 - s.term.history_dropped()));
        frame.match_col0 = app.match_col0;
        frame.match_col1 = app.match_col1;
    }
    frame.scroll_hot = app.scroll_hot || app.scroll_drag;
    frame.bar.active = app.active;
    frame.bar.first = app.tab_first;
    frame.bar.hot = app.hot;
    frame.bar.pressed = app.down.part != BarPart::None && app.down == app.hot;
    if (app.entry == Entry::Rename) {
        for (int i = 0; i < static_cast<int>(app.tabs.size()); ++i)
            if (app.tabs[static_cast<size_t>(i)]->id == app.rename_id) frame.bar.edit_tab = i;
        frame.bar.edit_text = &app.entry_text;
    } else if (app.entry == Entry::Find) {
        frame.bar.find = true;
        frame.bar.find_text = &app.entry_text;
        frame.bar.find_failed = app.find_failed;
    }
    frame.draw_bar = bar;
    frame.popup = app.popup.kind != PopupKind::None ? &app.popup : nullptr;
    frame.notice = app.notice.text.empty() ? nullptr : &app.notice;
    app.renderer.paint(s.term, frame);
    EndPaint(app.hwnd, &ps);

    if (app.perf.on) {
        Perf& p = app.perf;
        int   painted = rows;
        if (!everything) {
            painted = 0;
            for (const uint8_t flag : app.paint_rows) painted += flag;
        }
        p.draw_ms.push_back(static_cast<float>(app.renderer.last_draw_ms()));
        p.present_ms.push_back(static_cast<float>(app.renderer.last_present_ms()));
        p.rows_painted.push_back(static_cast<float>(painted));
        if (p.key_at && p.output_at) { // the first frame that shows the answer to a key
            p.key_to_output_ms.push_back(static_cast<float>(static_cast<double>(p.output_at - p.key_at) / p.ticks_per_ms));
            p.output_to_frame_ms.push_back(static_cast<float>(p.ms_since(p.output_at)));
            p.key_to_frame_ms.push_back(static_cast<float>(p.ms_since(p.key_at)));
            p.key_at = 0;
            p.output_at = 0;
        }
    }
}

// ---------------------------------------------------------------------------
// The window frame. The window keeps its standard styles, so the system still
// gives it resize borders, a shadow, snapping and the minimize / maximize
// animations; only the caption is taken away and replaced by farterm's bar.
// ---------------------------------------------------------------------------

// The thin line around a window that is not maximized. The system draws it,
// following the window's rounded corners; farterm picks the colour: a clear
// gray for the active window, a faint one otherwise. (Windows 11; older systems
// ignore the request and keep their own border.)
void update_border(App& app) {
    const COLORREF rgb = app.focused ? RGB(0x78, 0x78, 0x78) : RGB(0x40, 0x40, 0x40);
    DwmSetWindowAttribute(app.hwnd, DWMWA_BORDER_COLOR, &rgb, sizeof(rgb));
}

// Thickness of the resize border the system puts around a sizable window.
static int frame_thickness(HWND hwnd) {
    const UINT dpi = GetDpiForWindow(hwnd);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// The part of that border nobody sees: around the window's visible edge there
// is room to take hold of it. The top has none (see below).
RECT unseen_frame(HWND hwnd) {
    RECT window{}, seen{};
    GetWindowRect(hwnd, &window);
    if (!IsIconic(hwnd) && SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &seen, sizeof(seen))) &&
        seen.left > window.left)
        return RECT{seen.left - window.left, seen.top - window.top, window.right - seen.right, window.bottom - seen.bottom};
    const LONG t = frame_thickness(hwnd) - 1; // not on the screen yet: all but the line
    return RECT{t, 0, t, t};
}

// The client area starts at the window's top edge: no caption, no top border.
static LRESULT on_nccalcsize(HWND hwnd, WPARAM wp, LPARAM lp) {
    if (!wp) return DefWindowProcW(hwnd, WM_NCCALCSIZE, wp, lp);
    const auto* app = reinterpret_cast<const App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app && app->fullscreen) return 0; // all of the window is client area, whatever state it was in before
    auto*         params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
    const LONG    top = params->rgrc[0].top;
    const LRESULT result = DefWindowProcW(hwnd, WM_NCCALCSIZE, wp, lp); // left, right and bottom borders
    if (result != 0) return result;
    params->rgrc[0].top = top;
    // A maximized window hangs over the screen edges by the border's thickness;
    // without this the top of the bar would be off screen.
    if (IsZoomed(hwnd)) params->rgrc[0].top += frame_thickness(hwnd);
    return 0;
}

// Tells the system what each part of the bar is. The window buttons are
// reported as the real ones (so Windows 11 offers its snap layouts on the
// maximize button), the bare bar as the caption (drag, double-click, system menu).
static LRESULT on_nchittest(App& app, WPARAM wp, LPARAM lp) {
    if (app.fullscreen) return HTCLIENT; // nothing to size or move it by
    const LRESULT hit = DefWindowProcW(app.hwnd, WM_NCHITTEST, wp, lp);
    POINT         pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(app.hwnd, &pt);
    // The top resize border has no frame of its own: it is the top few pixels of the bar.
    const bool top_edge = !IsZoomed(app.hwnd) && pt.y < std::max(3, frame_thickness(app.hwnd) / 2);
    if (hit == HTLEFT && top_edge) return HTTOPLEFT;
    if (hit == HTRIGHT && top_edge) return HTTOPRIGHT;
    if (hit != HTCLIENT) return hit; // the side and bottom borders
    if (app.box) {
        // No bar to take hold of: with Alt down all of the window is one. The
        // key as it is now, since the keyboard may be in another window.
        if (GetAsyncKeyState(VK_MENU) < 0) return HTCAPTION;
        return top_edge ? HTTOP : HTCLIENT;
    }
    if (pt.y >= app.renderer.bar_px()) return HTCLIENT;
    if (top_edge) return HTTOP;
    switch (bar_hit(app, pt.x, pt.y).part) {
    case BarPart::Min: return HTMINBUTTON;
    case BarPart::Max: return HTMAXBUTTON;
    case BarPart::Close: return HTCLOSE;
    case BarPart::None: return HTCAPTION;
    default: return HTCLIENT; // tabs, their crosses, the arrows, the "+", the search box: ordinary clicks
    }
}

static BarHit button_from_hit(WPARAM hit) {
    switch (hit) {
    case HTMINBUTTON: return BarHit{BarPart::Min};
    case HTMAXBUTTON: return BarHit{BarPart::Max};
    case HTCLOSE: return BarHit{BarPart::Close};
    default: return BarHit{};
    }
}

void set_bar_state(App& app, BarHit hot, BarHit down) {
    if (hot == app.hot && down == app.down) return;
    app.hot = hot;
    app.down = down;
    invalidate_bar(app);
}

// What a part of the bar does when it is clicked.
void press_bar_part(App& app, BarHit part) {
    switch (part.part) {
    case BarPart::Min:
        set_bar_state(app, BarHit{}, BarHit{});
        ShowWindow(app.hwnd, SW_MINIMIZE);
        break;
    case BarPart::Max:
        set_bar_state(app, BarHit{}, BarHit{});
        if (app.fullscreen)
            toggle_fullscreen(app); // "restore" there means out of full screen
        else
            ShowWindow(app.hwnd, IsZoomed(app.hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        break;
    case BarPart::Close:
        set_bar_state(app, BarHit{}, BarHit{});
        PostMessageW(app.hwnd, WM_CLOSE, 0, 0);
        break;
    case BarPart::TabClose: close_tab(app, part.tab); break; // may close the window
    case BarPart::New: show_profile_menu(app, false); break;
    case BarPart::Earlier:
    case BarPart::Later: {
        const Renderer::BarLayout l = bar_layout(app);
        app.tab_first = app.renderer
                            .bar_layout(static_cast<int>(app.tabs.size()),
                                        std::max(0, l.first + (part.part == BarPart::Earlier ? -1 : 1)),
                                        app.entry == Entry::Find)
                            .first;
        invalidate_bar(app);
        break;
    }
    default: break;
    }
}

// The window has the keyboard, or has lost it: the program in the tab is told,
// and the window looks it.
static void set_focused(App& app, bool focused) {
    if (app.tabs.empty() || app.focused == focused) return;
    app.focused = focused;
    cur(app).term.focus(focused);
    restart_blink(app);  // without focus the cursor is a steady outline
    invalidate_bar(app); // ...the bar is gray
    update_border(app);  // ...and so is the line around the window
    if (app.cfg.dim > 0) invalidate_all(app); // ...and everything under the bar is darker
    stale_previews(app);
    redraw_if_dirty(app);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (msg == WM_NCCALCSIZE) return on_nccalcsize(hwnd, wp, lp);
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!app || !app->ready) {
        if (msg == WM_DESTROY) PostQuitMessage(0);
        if (msg == kMsgImageDecoded) delete reinterpret_cast<DecodedImage*>(lp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    // A click in the window gives it the keyboard, should a console window
    // taken in (conwin.cpp) have ended up with it.
    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_NCLBUTTONDOWN)
        keep_keyboard(*app);

    if (msg >= WM_MOUSEFIRST && msg <= WM_MBUTTONDBLCLK && notice_mouse(*app, msg, lp)) return 0;
    if (msg == WM_MOUSELEAVE) set_notice_state(*app, NoticePart::None, app->notice.pressed);
    if (msg == WM_CAPTURECHANGED && reinterpret_cast<HWND>(lp) != hwnd)
        set_notice_state(*app, app->notice.hot, NoticePart::None);

    // A menu or a message is up: the mouse in the window is its own and typing
    // goes nowhere. The window can still be moved, sized, minimized and closed.
    if (app->popup.kind != PopupKind::None) {
        const bool menu = app->popup.kind == PopupKind::Menu && !window_empty(*app);
        switch (msg) {
        case WM_MOUSEMOVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:
        case WM_MBUTTONUP:
            popup_mouse(*app, msg, wp, lp);
            return 0;
        case WM_CHAR:
        case WM_SYSCHAR:
            popup_char(*app, static_cast<wchar_t>(wp));
            return 0;
        case WM_MOUSEWHEEL:
            on_mouse_wheel(*app, wp, lp);
            return 0;
        case WM_NCLBUTTONDOWN: // a menu goes as soon as something else is clicked or the window is left
        case WM_NCLBUTTONDBLCLK:
        case WM_NCRBUTTONDOWN:
        case WM_KILLFOCUS:
            if (menu && app->popup_action != PopupAction::Font) close_popup(*app); // a font may be looked at beside another window
            break;
        case WM_MOUSELEAVE:
            popup_pointer_left(*app);
            break;
        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(lp) != hwnd) popup_pointer_left(*app);
            break;
        default: break;
        }
    }

    // The taskbar has made the window's button, at start or because the taskbar
    // itself was started again: what it shows beside the icon is set now.
    if (msg == app->taskbar_message && msg != 0) {
        app->taskbar.Reset();
        update_icon(*app);
        update_progress(*app);
        update_previews(*app, true);
        return 0;
    }

    switch (msg) {
    case kMsgPtyData:
        if (Session* s = find_session(*app, static_cast<uint64_t>(lp))) drain_pty(*app, *s);
        return 0;

    case WM_CLOSE:
        // Asked for in the ini file: a window with several tabs is not closed by one click.
        if (app->popup.kind == PopupKind::Message && app->popup_action == PopupAction::CloseWindow &&
            app->popup.items.size() > 1)
            return 0; // the question is on the screen already
        if (app->cfg.confirm_close && app->tabs.size() > 1) {
            show_message(*app, L"farterm", L"Close all " + std::to_wstring(app->tabs.size()) + L" tabs?",
                         {L"Yes", L"No"}, false, PopupAction::CloseWindow);
            return 0;
        }
        break;

    case kMsgChildExit:
        if (Session* s = find_session(*app, static_cast<uint64_t>(lp))) {
            drain_pty(*app, *s);
            if (app->tabs.size() == 1) {
                app->has_exit = true;
                app->exit_code = s->pty.exit_code();
            }
            if (app->keep) {
                s->pty.end_output(kMsgOutputEnd);
                return 0;
            }
            for (int i = 0; i < static_cast<int>(app->tabs.size()); ++i)
                if (app->tabs[static_cast<size_t>(i)].get() == s) {
                    close_tab(*app, i);
                    break;
                }
        }
        return 0;

    case kMsgOutputEnd:
        if (Session* s = find_session(*app, static_cast<uint64_t>(lp))) {
            drain_pty(*app, *s);
            s->ended = true;
            // Under the output, with the mouse back for selecting and no cursor.
            const std::string note = "\x1b[?1000;1002;1003;1006l\r\n\x1b[0;90m[ended, code " +
                                     std::to_string(static_cast<int>(s->pty.exit_code())) +
                                     " - Enter or Esc closes]\x1b[0m\x1b[?25l";
            s->term.feed(note.data(), note.size());
            if (s == &cur(*app)) redraw_if_dirty(*app);
        }
        return 0;

    case kMsgImageDecoded:
        on_image_decoded(*app, std::unique_ptr<DecodedImage>(reinterpret_cast<DecodedImage*>(lp)));
        stale_previews(*app);
        return 0;

    case kMsgKeepKeyboard: // the focus left a moment ago: for good, or did it come straight back?
        keep_keyboard(*app);
        set_focused(*app, GetFocus() == hwnd);
        return 0;

    case kMsgUpdate:
        on_update(*app);
        return 0;

    case WM_TIMER:
        if (wp == kSettleTimer) {
            bool waiting = false;
            for (const auto& s : app->tabs) waiting = settle_overlay(*app, *s) || waiting;
            if (!waiting) KillTimer(hwnd, kSettleTimer);
        } else if (wp == kBlinkTimer) {
            app->blink_on = !app->blink_on;
            invalidate_cursor_row(*app);
        } else if (wp == kConsoleAdoptTimer) {
            adopt_console_windows(*app);
        } else if (wp == kFontSaveTimer) {
            keep_font_size(*app);
        } else if (wp == kConsoleChildTimer) {
            track_console_children(*app);
        } else if (wp == kUpdateTimer) {
            on_update_timer(*app);
        } else if (wp == kPreviewTimer) {
            on_preview_timer(*app);
        }
        return 0;

    case WM_NCHITTEST:
        return on_nchittest(*app, wp, lp);

    // The window buttons are in the non-client area as far as the system knows,
    // but farterm draws and presses them itself: DefWindowProc must not see the
    // clicks, or it would paint its own old-style buttons over the bar.
    case WM_NCMOUSEMOVE: {
        const BarHit button = button_from_hit(wp);
        set_bar_state(*app, button, app->down == button ? button : BarHit{});
        if (app->scroll_hot) {
            app->scroll_hot = false;
            invalidate_scrollbar(*app);
        }
        if (button.part != BarPart::None && !app->tracking_bar) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | TME_NONCLIENT, hwnd, 0};
            app->tracking_bar = TrackMouseEvent(&track) != FALSE;
        }
        break;
    }
    case WM_NCMOUSELEAVE:
        app->tracking_bar = false;
        set_bar_state(*app, BarHit{}, BarHit{});
        return 0;
    case WM_MOUSELEAVE: // the pointer left the client area: nothing in it is lit any more
        app->tracking_client = false;
        set_bar_state(*app, BarHit{}, app->down);
        if (app->scroll_hot) {
            app->scroll_hot = false;
            invalidate_scrollbar(*app);
        }
        return 0;
    case WM_CAPTURECHANGED: // something else took the mouse: whatever was dragged or pressed is let go
        if (reinterpret_cast<HWND>(lp) != hwnd) {
            app->drag_tab = -1;
            if (app->scroll_drag) invalidate_scrollbar(*app);
            app->scroll_drag = false;
            set_bar_state(*app, app->hot, BarHit{});
        }
        break;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (app->entry == Entry::Rename) end_entry(*app, true); // a click outside the name ends the typing
        if (const BarHit button = button_from_hit(wp); button.part != BarPart::None) {
            set_bar_state(*app, button, button);
            return 0;
        }
        break;
    case WM_NCLBUTTONUP:
        if (const BarHit button = button_from_hit(wp); button.part != BarPart::None) {
            const bool pressed = app->down == button;
            set_bar_state(*app, button, BarHit{});
            if (pressed) press_bar_part(*app, button);
            return 0;
        }
        break;

    case WM_GETMINMAXINFO: { // keep the bar's buttons and a few cells on screen
        auto*      info = reinterpret_cast<MINMAXINFO*>(lp);
        if (app->box) { // which has no bar: a few cells
            const SIZE size = window_size_for(hwnd, 10 * app->renderer.cell_width(), app->renderer.cell_height());
            info->ptMinTrackSize.x = size.cx;
            info->ptMinTrackSize.y = size.cy;
            return 0;
        }
        const SIZE size = window_size_for(hwnd, 5 * app->renderer.button_width() + 16 * app->renderer.cell_width(),
                                          app->renderer.bar_height() + 3 * app->renderer.cell_height());
        info->ptMinTrackSize.x = size.cx;
        info->ptMinTrackSize.y = size.cy;
        return 0;
    }

    case WM_PAINT:
        on_paint(*app);
        return 0;
    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) layout(*app);
        return 0;

    case WM_DPICHANGED: {
        app->renderer.set_dpi(HIWORD(wp));
        const RECT* rc = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        layout(*app);
        return 0;
    }

    case WM_SETFOCUS:
        set_focused(*app, true);
        return 0;
    case WM_KILLFOCUS:
        // Not acted on at once. A program that hands the keyboard "to the
        // console window" (conwin.cpp) takes the focus for a moment and
        // farterm takes it straight back: neither the look of the window nor
        // the program in the tab should learn of that. Whether the focus is
        // gone is looked at once this message is done with.
        PostMessageW(hwnd, kMsgKeepKeyboard, 0, 0);
        return 0;

    // Every key goes to the application, apart from the few on_key keeps.
    // Nothing reaches DefWindowProc, so Alt+F4, F10, Alt+Space and a bare Alt
    // stay Far's to use.
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
        on_key(*app, msg, wp, lp);
        return 0;
    case WM_CHAR:
    case WM_SYSCHAR: // no key-down claimed it: IME text
        if (app->entry != Entry::None)
            entry_char(*app, static_cast<wchar_t>(wp));
        else
            send_char(*app, static_cast<wchar_t>(wp));
        return 0;
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
        return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_KEYMENU) return 0; // no keyboard-activated system menu
        break;

    case WM_MOUSEMOVE:
        on_mouse_move(*app, lp);
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        on_lbutton_down(*app, wp, lp, msg == WM_LBUTTONDBLCLK);
        return 0;
    case WM_LBUTTONUP:
        on_lbutton_up(*app, lp);
        return 0;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
        if (app->renderer.in_bar(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) { // middle-click on a tab closes it
            const BarHit hit = bar_hit(*app, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (hit.tab >= 0) close_tab(*app, hit.tab);
            return 0;
        }
        forward_button(*app, 2, true, lp);
        return 0;
    case WM_MBUTTONUP:
        forward_button(*app, 2, false, lp);
        return 0;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
        if (app->renderer.in_bar(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) return 0;
        if (mouse_selects(*app, wp)) { // copy what is selected, else paste
            app->swallow_rbutton_up = true;
            if (app->sel.active)
                copy_selection(*app, false);
            else
                paste(*app);
            if (app->popup.kind != PopupKind::None) app->swallow_rbutton_up = false; // the question gets it
            return 0;
        }
        forward_button(*app, 3, true, lp);
        return 0;
    case WM_RBUTTONUP:
        if (app->swallow_rbutton_up) {
            app->swallow_rbutton_up = false;
            return 0;
        }
        if (app->renderer.in_bar(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) {
            if (bar_hit(*app, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)).part == BarPart::New) open_profile(*app, app->default_profile);
            return 0;
        }
        forward_button(*app, 3, false, lp);
        return 0;
    case WM_MOUSEWHEEL:
        on_mouse_wheel(*app, wp, lp);
        return 0;
    case WM_DROPFILES:
        on_drop(*app, reinterpret_cast<HDROP>(wp));
        return 0;

    case WM_DESTROY:
        app->perf.write();
        keep_font_size(*app);
        app->ready = false;
        app->updater.reset(); // waits for files that are being renamed at this moment, not for the network
        RemovePropW(hwnd, L"farterm.far");
        for (const auto& tab : app->tabs) {
            release_console_window(*tab);
            remove_preview(*app, *tab);
        }
        for (auto& tab : app->tabs) end_session(*app, std::move(tab)); // ends every child
        app->tabs.clear();
        // A box closed before its program has ended has not done its job: the code
        // a console program gets when its console is closed.
        PostQuitMessage(app->has_exit ? static_cast<int>(app->exit_code)
                        : app->box    ? static_cast<int>(STATUS_CONTROL_C_EXIT)
                                      : 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
