// The window a program gets from GetConsoleWindow().
//
// Under a pseudoconsole that is a hidden window of the console host's, sixteen
// pixels square, and whatever a program puts on "the console's window" is
// never seen: Far's PictureView plugin makes a child window there for its
// picture. farterm takes that window in. It becomes a child of farterm's own
// window and lies exactly over the grid of its tab, so a program that measures
// it finds the console it expects and what it puts there shows over the text.
//
// The window has nothing of its own to show and must not cover the grid: its
// region is the area of its children - none, as a rule. farterm's drawing is
// then clipped exactly where a program's picture is, and the mouse reaches
// that window only there.
//
// A program showing a window there is learned from the system's own news of
// windows being shown (the console window is another process's, so nothing
// else tells farterm); from then on a timer follows the program's window
// until it is gone.
//
// A window taken in shares farterm's keyboard input from then on (the system
// joins the two threads' input), and the keyboard focus can end up with the
// console window, or with no window at all - at the moment it is taken in, or
// when a program gives the keyboard "back to the console". The focus is
// farterm's whenever farterm's window is the one in front: keep_keyboard()
// sees to it, and is called wherever the focus may have gone.

#include "app.h"

#include <algorithm>

namespace {

constexpr UINT kAdoptTickMs = 250;
constexpr int  kAdoptTries = 40;   // ten seconds: the console host makes the window as it starts
constexpr UINT kChildTickMs = 50;

struct Search {
    DWORD pid;
    HWND  found;
};

BOOL CALLBACK match_console(HWND hwnd, LPARAM lp) {
    auto*   search = reinterpret_cast<Search*>(lp);
    DWORD   pid = 0;
    wchar_t name[32];
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid || !GetClassNameW(hwnd, name, 32) || wcscmp(name, L"PseudoConsoleWindow") != 0) return TRUE;
    search->found = hwnd;
    return FALSE;
}

// The console host hands the window to the first program of the console, so
// that is whose it says it is.
HWND find_console(DWORD pid) {
    Search search{pid, nullptr};
    if (pid) EnumWindows(match_console, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

struct Children {
    HWND              parent;
    std::vector<RECT> shown; // in the parent's client coordinates
    int               count = 0;
};

BOOL CALLBACK collect_child(HWND hwnd, LPARAM lp) {
    auto* children = reinterpret_cast<Children*>(lp);
    if (GetAncestor(hwnd, GA_PARENT) != children->parent) return TRUE; // a child's child lies inside it
    ++children->count;
    if (!(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE)) return TRUE;
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) return TRUE;
    MapWindowPoints(nullptr, children->parent, reinterpret_cast<POINT*>(&rc), 2);
    if (rc.right > rc.left && rc.bottom > rc.top) children->shown.push_back(rc);
    return TRUE;
}

bool same_rects(const std::vector<RECT>& a, const std::vector<RECT>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const RECT& x, const RECT& y) {
               return EqualRect(&x, &y) != FALSE;
           });
}

void set_region(HWND console, const std::vector<RECT>& rects) {
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    for (const RECT& rc : rects) {
        const HRGN part = CreateRectRgnIndirect(&rc);
        CombineRgn(region, region, part, RGN_OR);
        DeleteObject(part);
    }
    if (!SetWindowRgn(console, region, TRUE)) DeleteObject(region); // taken by the system when it worked
}

App* g_app = nullptr; // for the callback below, which is given nothing else

// Some window, somewhere, was shown or got the keyboard.
void CALLBACK window_event(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG, DWORD, DWORD) {
    if (!g_app || !hwnd || object != OBJID_WINDOW) return;
    if (event == EVENT_OBJECT_FOCUS) {
        // A program that gives the keyboard "back to the console" gives it to
        // the console window, which has no use for it: it is farterm's.
        keep_keyboard(*g_app);
        return;
    }
    if (event != EVENT_OBJECT_SHOW) return;
    // One shown in a console window of ours starts the timer.
    const HWND parent = GetAncestor(hwnd, GA_PARENT);
    if (!parent || parent == GetDesktopWindow()) return;
    for (const auto& tab : g_app->tabs) {
        if (tab->console != parent) continue;
        SetTimer(g_app->hwnd, kConsoleChildTimer, kChildTickMs, nullptr);
        track_console_children(*g_app);
        return;
    }
}

// The grid of the active tab, in farterm's client coordinates.
RECT grid_rect(App& app) {
    const Terminal& term = cur(app).term;
    const POINT     origin = app.renderer.grid_origin(term.cols(), term.rows());
    return RECT{origin.x, origin.y, origin.x + term.cols() * app.renderer.cell_width(),
                origin.y + term.rows() * app.renderer.cell_height()};
}

} // namespace

// Over the grid for the tab that is shown, out of sight for the others.
void place_console_windows(App& app) {
    if (app.tabs.empty()) return;
    const RECT grid = grid_rect(app);
    for (size_t i = 0; i < app.tabs.size(); ++i) {
        Session& s = *app.tabs[i];
        if (!s.console) continue;
        if (!IsWindow(s.console)) { // the console host has gone, or made itself another
            s.console = nullptr;
            s.console_rects.clear();
            continue;
        }
        const bool shown = (GetWindowLongPtrW(s.console, GWL_STYLE) & WS_VISIBLE) != 0;
        if (static_cast<int>(i) != app.active) {
            if (shown) ShowWindow(s.console, SW_HIDE);
            continue;
        }
        RECT now{};
        GetWindowRect(s.console, &now);
        MapWindowPoints(nullptr, app.hwnd, reinterpret_cast<POINT*>(&now), 2);
        if (shown && EqualRect(&now, &grid)) continue;
        SetWindowPos(s.console, HWND_TOP, grid.left, grid.top, grid.right - grid.left, grid.bottom - grid.top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

// The keyboard focus is farterm's while its window is the one in front. A
// window a program put on a console window may have it; the console window
// itself, or no window, may not.
void keep_keyboard(App& app) {
    if (GetForegroundWindow() != app.hwnd || IsIconic(app.hwnd)) return;
    const HWND focus = GetFocus();
    if (focus == app.hwnd) return;
    if (focus) {
        bool console = false;
        for (const auto& tab : app.tabs) console = console || tab->console == focus;
        if (!console) return;
    }
    SetFocus(app.hwnd);
}

// A new tab's console window, once the console host has made it.
void adopt_console_windows(App& app) {
    bool       waiting = false;
    bool       adopted = false;
    const bool in_front = GetForegroundWindow() == app.hwnd;
    for (const auto& tab : app.tabs) {
        Session& s = *tab;
        if (s.console || s.console_tries >= kAdoptTries) continue;
        ++s.console_tries;
        const HWND console = find_console(s.pty.pid());
        if (!console) {
            waiting = waiting || s.console_tries < kAdoptTries;
            continue;
        }
        // A child window with no frame; no longer one the system leaves out of
        // the picture ("layered", "transparent"): what is put in it must show.
        const LONG_PTR ex = GetWindowLongPtrW(console, GWL_EXSTYLE);
        SetWindowLongPtrW(console, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_WINDOWEDGE));
        SetWindowLongPtrW(console, GWL_STYLE, WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
        if (!SetParent(console, app.hwnd)) continue; // tried again at the next tick
        set_region(console, {});
        s.console = console;
        s.console_rects.clear();
        adopted = true;
    }
    if (adopted) {
        place_console_windows(app);
        // Taking a window in must not cost farterm its place in front, or the keyboard.
        if (in_front && GetForegroundWindow() != app.hwnd) SetForegroundWindow(app.hwnd);
        keep_keyboard(app);
        if (!g_app) { // the first one: from now on, listen for windows shown in them
            g_app = &app;
            SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_FOCUS, nullptr, window_event, 0, 0,
                            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        }
    }
    if (waiting)
        SetTimer(app.hwnd, kConsoleAdoptTimer, kAdoptTickMs, nullptr);
    else
        KillTimer(app.hwnd, kConsoleAdoptTimer);
}

// What programs have put in the console windows: each window's region follows
// it. Runs on a timer for as long as any of them has something in it.
void track_console_children(App& app) {
    bool any = false;
    for (const auto& tab : app.tabs) {
        Session& s = *tab;
        if (!s.console) continue;
        if (!IsWindow(s.console)) {
            s.console = nullptr;
            s.console_rects.clear();
            continue;
        }
        Children children{s.console, {}, 0};
        EnumChildWindows(s.console, collect_child, reinterpret_cast<LPARAM>(&children));
        any = any || children.count > 0;
        if (same_rects(children.shown, s.console_rects)) continue;
        set_region(s.console, children.shown);
        s.console_rects = std::move(children.shown);
        invalidate_all(app); // what a picture no longer covers is farterm's to draw again
    }
    if (any)
        SetTimer(app.hwnd, kConsoleChildTimer, kChildTickMs, nullptr);
    else
        KillTimer(app.hwnd, kConsoleChildTimer);
}

// Gives the window back before its console host ends: the host takes it down
// then, and must not have to tell a farterm that is waiting for the host.
void release_console_window(Session& s) {
    const HWND console = s.console;
    s.console = nullptr;
    s.console_rects.clear();
    if (!console || !IsWindow(console)) return;
    ShowWindow(console, SW_HIDE);
    SetParent(console, nullptr);
    SetWindowLongPtrW(console, GWL_STYLE, WS_POPUP);
}
