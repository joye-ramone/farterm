// The taskbar's previews: with several tabs, one for each, which brings its tab
// forward when it is clicked and closes it with its cross.
//
// Windows makes previews of windows, not of parts of one. So every tab has a
// window that stands for it: never shown, registered with the taskbar as a tab
// of farterm's (ITaskbarList3). The taskbar takes the title and the icon from it,
// sends it the clicks, and asks it for a picture when one is to be seen - which
// is the only time one is drawn. The active tab's preview is the window itself,
// live, as is that of a window with a single tab.

#include "app.h"

static constexpr wchar_t kPreviewClass[] = L"FarTermTab";

static int tab_of(const App& app, HWND preview) {
    for (size_t i = 0; i < app.tabs.size(); ++i)
        if (app.tabs[i]->preview == preview) return static_cast<int>(i);
    return -1;
}

// `picture` made to fit into w x h, never enlarged. Takes the place of what was given.
static HBITMAP shrink(HBITMAP picture, int w, int h) {
    BITMAP from{};
    if (!picture || w <= 0 || h <= 0 || !GetObjectW(picture, sizeof(from), &from)) return picture;
    const double scale = std::min({1.0, static_cast<double>(w) / from.bmWidth, static_cast<double>(h) / from.bmHeight});
    if (scale == 1.0) return picture;
    const int     to_w = std::max(1, static_cast<int>(from.bmWidth * scale));
    const int     to_h = std::max(1, static_cast<int>(from.bmHeight * scale));
    const HBITMAP fitted = Renderer::new_bitmap(to_w, to_h);
    if (fitted) {
        const HDC     source = CreateCompatibleDC(nullptr);
        const HDC     target = CreateCompatibleDC(nullptr);
        const HGDIOBJ old_source = SelectObject(source, picture);
        const HGDIOBJ old_target = SelectObject(target, fitted);
        SetStretchBltMode(target, HALFTONE); // every pixel of the source counts
        SetBrushOrgEx(target, 0, 0, nullptr);
        StretchBlt(target, 0, 0, to_w, to_h, source, 0, 0, from.bmWidth, from.bmHeight, SRCCOPY);
        SelectObject(source, old_source);
        SelectObject(target, old_target);
        DeleteDC(source);
        DeleteDC(target);
        Renderer::make_opaque(fitted);
    }
    DeleteObject(picture);
    return fitted;
}

// The preview was clicked. What is on the screen comes first: a menu goes, as it
// does with a click anywhere else, but a question stays, and its tab with it.
static void preview_clicked(App& app, HWND preview) {
    if (app.popup.kind == PopupKind::Menu) close_popup(app);
    if (app.popup.kind == PopupKind::None) switch_tab(app, tab_of(app, preview));
    if (IsIconic(app.hwnd)) ShowWindow(app.hwnd, SW_RESTORE);
    SetForegroundWindow(app.hwnd);
}

static LRESULT CALLBACK preview_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* const app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const int   tab = app && app->ready ? tab_of(*app, hwnd) : -1;
    if (tab < 0) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_ACTIVATE: // how the taskbar says that it was clicked
        if (LOWORD(wp) != WA_INACTIVE) preview_clicked(*app, hwnd);
        return 0;
    case WM_CLOSE: // its cross
        close_tab(*app, tab); // this window is gone now
        return 0;
    case WM_SYSCOMMAND: // its menu: all but "Close" is about the window
        if ((wp & 0xFFF0) == SC_CLOSE) break;
        return SendMessageW(app->hwnd, msg, wp, lp);
    case WM_DWMSENDICONICTHUMBNAIL:
        if (const HBITMAP picture = shrink(tab_picture(*app, tab), HIWORD(lp), LOWORD(lp))) {
            DwmSetIconicThumbnail(hwnd, picture, 0);
            DeleteObject(picture); // Windows has made its copy
            app->tabs[static_cast<size_t>(tab)]->preview_seen = true;
        }
        return 0;
    case WM_DWMSENDICONICLIVEPREVIEWBITMAP: // the pointer rests on the preview: the tab in the window's place
        if (const HBITMAP picture = tab_picture(*app, tab)) {
            DwmSetIconicLivePreviewBitmap(hwnd, picture, nullptr, 0); // laid on the window's client area, which it is a picture of
            DeleteObject(picture);
            app->tabs[static_cast<size_t>(tab)]->preview_seen = true;
        }
        return 0;
    default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND new_preview(App& app) {
    static const ATOM window_class = [] {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = preview_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kPreviewClass;
        return RegisterClassExW(&wc);
    }();
    if (!window_class) return nullptr;
    const HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kPreviewClass, L"", WS_POPUP | WS_CAPTION | WS_SYSMENU,
                                      -32000, -32000, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), &app);
    if (!hwnd) return nullptr;
    const BOOL yes = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_FORCE_ICONIC_REPRESENTATION, &yes, sizeof(yes));
    DwmSetWindowAttribute(hwnd, DWMWA_HAS_ICONIC_BITMAP, &yes, sizeof(yes));
    ChangeWindowMessageFilterEx(hwnd, WM_DWMSENDICONICTHUMBNAIL, MSGFLT_ALLOW, nullptr); // when farterm runs as administrator
    ChangeWindowMessageFilterEx(hwnd, WM_DWMSENDICONICLIVEPREVIEWBITMAP, MSGFLT_ALLOW, nullptr);
    return hwnd;
}

// The tab's preview goes. Before the tab does: it may end on another thread.
void remove_preview(App& app, Session& s) {
    if (!s.preview) return;
    if (ITaskbarList3* const bar = taskbar_list(app)) bar->UnregisterTab(s.preview);
    const HWND hwnd = s.preview;
    s.preview = nullptr;
    DestroyWindow(hwnd);
}

// The preview's text is the tab's label.
void name_preview(Session& s) {
    if (s.preview) SetWindowTextW(s.preview, tab_label(s).c_str());
}

// What the previews show has changed. The ones Windows has a picture of are asked
// for again, but no more than twice a second; as long as nobody looks at them
// there are none, and this costs nothing. Every picture has all the tabs in its bar.
void stale_previews(App& app, Session* only) {
    bool any = false;
    for (const auto& s : app.tabs)
        if (s->preview_seen && (!only || s.get() == only)) any = s->preview_stale = true;
    if (!any || app.previews_due) return;
    app.previews_due = SetTimer(app.hwnd, kPreviewTimer, 500, nullptr) != 0;
}

void on_preview_timer(App& app) {
    KillTimer(app.hwnd, kPreviewTimer);
    app.previews_due = false;
    for (const auto& s : app.tabs) {
        if (!s->preview_stale) continue;
        s->preview_stale = s->preview_seen = false;
        if (s->preview) DwmInvalidateIconicBitmaps(s->preview);
    }
}

// Makes the previews follow the tabs: which there are, their order, and which is
// active. `anew`: the taskbar has just been started and knows of none.
void update_previews(App& app, bool anew) {
    if (!app.cfg.previews || app.box || app.tabs.size() < 2) {
        for (const auto& s : app.tabs) remove_preview(app, *s);
        app.preview_order.clear();
        return;
    }
    ITaskbarList3* const bar = taskbar_list(app);
    if (!bar) return;

    std::vector<HWND> order;
    for (const auto& s : app.tabs) {
        const bool made = !s->preview;
        if (made) {
            s->preview = new_preview(app);
            if (!s->preview) continue;
            name_preview(*s);
            const HICON icon = s->icon_small ? s->icon_small : s->icon_big ? s->icon_big : own_icon(SM_CXSMICON, SM_CYSMICON);
            SendMessageW(s->preview, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        }
        if (made || anew) {
            bar->RegisterTab(s->preview, app.hwnd);
            Microsoft::WRL::ComPtr<ITaskbarList4> bar4;
            if (SUCCEEDED(bar->QueryInterface(IID_PPV_ARGS(&bar4))))
                bar4->SetTabProperties(s->preview, static_cast<STPFLAG>(STPF_USEAPPTHUMBNAILWHENACTIVE | STPF_USEAPPPEEKWHENACTIVE));
        }
        order.push_back(s->preview);
    }
    if (anew || order != app.preview_order) {
        for (const HWND preview : order) bar->SetTabOrder(preview, nullptr); // each to the end: then they are in order
        app.preview_order = std::move(order);
    }
    if (const HWND preview = cur(app).preview) bar->SetTabActive(preview, app.hwnd, 0);
    stale_previews(app);
}
