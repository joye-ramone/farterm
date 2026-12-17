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

#include "config.h"
#include "conpty.h"
#include "image.h"
#include "renderer.h"
#include "terminal.h"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr UINT  kMsgPtyData = WM_APP + 1;      // lParam = session id
constexpr UINT  kMsgChildExit = WM_APP + 2;    // lParam = session id
constexpr UINT  kMsgImageDecoded = WM_APP + 3; // lParam = DecodedImage*
constexpr UINT_PTR kSettleTimer = 1;
constexpr UINT_PTR kBlinkTimer = 2;
constexpr UINT     kSettleTickMs = 20;
constexpr ULONGLONG kSettleQuietMs = 60;  // output must be quiet this long before the image is pinned
constexpr ULONGLONG kSettleMaxMs = 300;   // ...but never wait longer than this
constexpr int   kWheelLines = 3;
constexpr float kMinFontPt = 6.0f;
constexpr float kMaxFontPt = 72.0f;
constexpr size_t kMaxPasteChars = 1 << 20;

// What a cell looked like when the image over it was pinned.
struct CellSig {
    uint32_t ch;
    uint32_t fg;
    uint32_t bg;
    bool operator==(const CellSig&) const = default;
};

// The one image overlay (see ImageCommand in terminal.h).
//
// The image is anchored to screen cells, not to text, so something has to
// decide when it is stale. Rule: once the screen has settled after the request,
// remember what is under the image; from then on the image shows only on cells
// that still hold exactly that. A dialog drawn over the panel, Ctrl+O, a viewer
// opened on top: the application just draws, and its cells show through. When
// it restores the old cells, the image is back. No cooperation needed.
//
// One change is not "something else": the shadow Far lays beside a dialog. It
// keeps the character and darkens the colours by a fixed rule, so it can be
// told apart from any other drawing; there the image stays, darkened too.
//
// "Settled" is a pause in output, because the inbox ConPTY delivers an unknown
// OSC a frame ahead of the text that was written before it.
struct Overlay {
    bool         active = false;
    uint64_t     id = 0; // one per request
    int          col = 0;
    int          row = 0;
    int          cols = 0;
    int          rows = 0;
    std::wstring path;

    bool                 pinned = false;
    ULONGLONG            requested_at = 0;
    std::vector<CellSig> under; // cols * rows, valid once pinned
    std::vector<uint8_t> mask;  // scratch for painting

    std::unique_ptr<DecodedImage> image; // null until the first decode arrives
    uint64_t                      pixels_id = 0;
    int                           decode_cell_w = 0; // cell size the last decode was asked for
    int                           decode_cell_h = 0;
};

// One tab: a child process on its own pseudoconsole, and everything that belongs to it.
struct Session {
    uint64_t     id = 0; // tag of this session's window messages
    std::wstring name;   // profile it was opened from: the tab's label until the program sets a title
    std::wstring custom_name; // the name the user gave the tab; wins over both
    HICON        icon_big = nullptr;   // the icon of the program it was started with, if it has one
    HICON        icon_small = nullptr;
    Terminal    term;
    ConPty      pty;
    std::string io_buf;
    int         mouse_row = -1;
    int         mouse_col = -1;

    Overlay   overlay;
    bool      decoding = false;     // one decode in flight at most...
    bool      decode_again = false; // ...and at most one more queued behind it
    uint64_t  decode_id = 0;        // id of the decode in flight
    uint64_t  decode_for = 0;       // overlay request that decode was started for
    ULONGLONG last_output_at = 0;

    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        if (icon_big) DestroyIcon(icon_big);
        if (icon_small) DestroyIcon(icon_small);
    }
};

// Text selected with the mouse, in cells of the window as it is scrolled now.
// The selection is dropped as soon as one of its rows changes.
struct Selection {
    bool active = false;   // something is selected
    bool dragging = false; // the button is still down
    int  anchor_row = 0;
    int  anchor_col = 0;
    int  row = 0;
    int  col = 0;
};

// Opt-in timing log: set FARTERM_PERF to a file path and a summary is written
// there when the window closes. Costs nothing when the variable is not set.
struct Perf {
    bool         on = false;
    std::wstring path;
    double       ticks_per_ms = 1.0;
    int64_t      key_at = 0;    // a key-down is waiting for the application's answer
    int64_t      output_at = 0; // ...and this is when the first output after it arrived
    std::vector<float> draw_ms, present_ms, rows_painted;
    std::vector<float> key_to_output_ms, output_to_frame_ms, key_to_frame_ms;

    static int64_t now() {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }
    double ms_since(int64_t t) const { return static_cast<double>(now() - t) / ticks_per_ms; }

    void init() {
        wchar_t     buf[MAX_PATH];
        const DWORD n = GetEnvironmentVariableW(L"FARTERM_PERF", buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return;
        path.assign(buf, n);
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        ticks_per_ms = static_cast<double>(f.QuadPart) / 1000.0;
        on = true;
    }

    static void line(FILE* f, const char* name, std::vector<float>& v) {
        if (v.empty()) {
            std::fprintf(f, "%-22s n=0\n", name);
            return;
        }
        std::sort(v.begin(), v.end());
        double sum = 0;
        for (const float x : v) sum += x;
        const auto at = [&](double q) { return v[static_cast<size_t>(q * static_cast<double>(v.size() - 1))]; };
        std::fprintf(f, "%-22s n=%-6zu avg=%8.3f  p50=%8.3f  p95=%8.3f  max=%8.3f\n", name, v.size(),
                     sum / static_cast<double>(v.size()), at(0.5), at(0.95), v.back());
    }

    void write() {
        if (!on) return;
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"w") != 0 || !f) return;
        std::fprintf(f, "milliseconds, except rows_painted\n");
        line(f, "draw_ms", draw_ms);
        line(f, "present_ms", present_ms);
        line(f, "rows_painted", rows_painted);
        line(f, "key_to_output_ms", key_to_output_ms);
        line(f, "output_to_frame_ms", output_to_frame_ms);
        line(f, "key_to_frame_ms", key_to_frame_ms);
        std::fclose(f);
    }
};

// What is being typed into the title bar, if anything. While it is, the
// keyboard belongs to the bar and nothing reaches the application.
enum class Entry { None, Rename, Find };

struct App {
    HWND     hwnd = nullptr;
    Config   cfg;
    Renderer renderer;

    std::vector<std::unique_ptr<Session>> tabs;
    int          active = 0;
    uint64_t     next_session_id = 1;
    std::wstring command;     // the command line farterm was started with, or the configured default
    std::wstring new_command; // what "+" and Ctrl+Shift+T run...
    std::wstring new_name;    // ...and the profile it came from, if any

    bool      ready = false;
    bool      focused = false;
    wchar_t   key_char[512] = {}; // character sent with each key-down, replayed on its key-up
    UINT      swallow_up_vk = 0;  // key-up of a shortcut we handled ourselves
    bool      swallow_rbutton_up = false;
    bool      swallow_lbutton_up = false; // the press went to the scrollbar: so does the release
    int       wheel_accum = 0;
    Selection sel;

    int    tab_first = 0;           // first tab shown when they do not all fit
    BarHit hot;                     // part of the bar under the pointer
    BarHit down;                    // part of the bar being pressed
    bool   tracking_bar = false;    // waiting for the pointer to leave the window buttons
    bool   tracking_client = false; // ...or the rest of the window

    int  drag_tab = -1; // tab being dragged to a new place
    int  drag_from_x = 0;
    bool drag_moved = false;

    bool scroll_hot = false;  // the pointer is on the scrollbar
    bool scroll_drag = false; // the thumb is being dragged...
    int  scroll_grab = 0;     // ...by this point of it, measured from its top

    Entry        entry = Entry::None;
    std::wstring entry_text;
    uint64_t     rename_id = 0; // session whose name is being typed
    bool         find_failed = false;
    bool         has_match = false;
    uint64_t     match_row0 = 0; // rows by name: row + Terminal::history_dropped()
    uint64_t     match_row1 = 0;
    int          match_col0 = 0;
    int          match_col1 = 0;

    UINT blink_ms = 0;    // half period of the cursor blink; 0 = steady
    bool blink_on = true; // the cursor is in its visible half

    Perf perf;

    std::vector<uint8_t>      damage;     // scratch: rows the terminal reported as changed
    std::vector<uint8_t>      paint_rows; // scratch: rows the current WM_PAINT has to draw
    std::vector<std::wstring> titles;     // scratch: tab bar labels
    std::vector<TabProgress>  progress;   // scratch: tab bar progress lines
    Microsoft::WRL::ComPtr<ITaskbarList3> taskbar; // made when the first progress report arrives

    uint64_t next_image_id = 0;
    uint64_t next_decode_id = 0;
    uint64_t next_pixels_id = 0;
};

Session& cur(App& app) {
    return *app.tabs[static_cast<size_t>(app.active)];
}

Session* find_session(App& app, uint64_t id) {
    for (const auto& s : app.tabs)
        if (s->id == id) return s.get();
    return nullptr;
}

// A profile by name; upper and lower case are the same.
const TabProfile* find_profile(const Config& cfg, const std::wstring& name) {
    for (const TabProfile& profile : cfg.profiles)
        if (CompareStringOrdinal(profile.name.c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL) return &profile;
    return nullptr;
}

const std::wstring& tab_label(const Session& s) {
    static const std::wstring fallback = L"farterm";
    if (!s.custom_name.empty()) return s.custom_name;
    if (!s.term.title().empty()) return s.term.title();
    return s.name.empty() ? fallback : s.name;
}

void pty_write(const char* data, size_t len, void* user) {
    static_cast<Session*>(user)->pty.write(data, len);
}

void invalidate_all(App& app) {
    InvalidateRect(app.hwnd, nullptr, FALSE);
}

void invalidate_bar(App& app) {
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    rc.bottom = app.renderer.top_inset();
    InvalidateRect(app.hwnd, &rc, FALSE);
}

void invalidate_scrollbar(App& app) {
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    rc.left = rc.right - app.renderer.scrollbar_width();
    rc.top = app.renderer.top_inset();
    InvalidateRect(app.hwnd, &rc, FALSE);
}

BarHit bar_hit(App& app, int x, int y) {
    return app.renderer.bar_at(x, y, static_cast<int>(app.tabs.size()), app.tab_first, app.entry == Entry::Find);
}

Renderer::BarLayout bar_layout(App& app) {
    return app.renderer.bar_layout(static_cast<int>(app.tabs.size()), app.tab_first, app.entry == Entry::Find);
}

// When the tabs do not all fit: keeps the active one among those shown.
void show_active_tab(App& app) {
    const Renderer::BarLayout l = bar_layout(app);
    int first = l.first;
    if (app.active < first) first = app.active;
    if (app.active >= first + l.shown) first = app.active - l.shown + 1;
    app.tab_first = std::max(0, first);
}

// History that can be scrolled to: none on the alternate screen.
int shown_history(const Session& s) {
    return s.term.alt_screen() ? 0 : s.term.history_size();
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

// ---------------------------------------------------------------------------
// Selection and clipboard
// ---------------------------------------------------------------------------

// The selection as a forward range: (r0, c0) .. (r1, c1), inclusive.
void sel_range(const Selection& s, int& r0, int& c0, int& r1, int& c1) {
    const bool forward = s.anchor_row < s.row || (s.anchor_row == s.row && s.anchor_col <= s.col);
    r0 = forward ? s.anchor_row : s.row;
    c0 = forward ? s.anchor_col : s.col;
    r1 = forward ? s.row : s.anchor_row;
    c1 = forward ? s.col : s.anchor_col;
}

void clear_selection(App& app) {
    if (app.sel.dragging && GetCapture() == app.hwnd) ReleaseCapture();
    if (app.sel.active) {
        int r0, c0, r1, c1;
        sel_range(app.sel, r0, c0, r1, c1);
        invalidate_rows(app, r0, r1 + 1);
    }
    app.sel = Selection{};
}

void append_utf16(std::wstring& out, uint32_t cp) {
    if (cp < 0x10000) {
        out += static_cast<wchar_t>(cp);
    } else {
        cp -= 0x10000;
        out += static_cast<wchar_t>(0xD800 + (cp >> 10));
        out += static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
    }
}

// Lines are joined with CR LF; blanks at the end of a line are not copied. A
// line that wraps over several rows is copied as the one line it is.
std::wstring selection_text(App& app) {
    const Terminal& term = cur(app).term;
    int             r0, c0, r1, c1;
    sel_range(app.sel, r0, c0, r1, c1);

    std::wstring out;
    std::wstring line;
    CellView     cell;
    for (int r = r0; r <= r1; ++r) {
        const bool wraps = r != r1 && term.wraps_to_next(r);
        const int  from = r == r0 ? c0 : 0;
        const int  to = std::min((wraps ? term.wrapped_cells(r) : term.cols()) - 1, r == r1 ? c1 : term.cols() - 1);
        line.clear();
        for (int c = from; c <= to; ++c) {
            term.get_cell(r, c, cell);
            if (cell.width == 0) continue; // right half of a wide character
            if (cell.chars[0] == 0) {
                line += L' ';
                continue;
            }
            for (const uint32_t cp : cell.chars) {
                if (cp == 0) break;
                append_utf16(line, cp);
            }
        }
        if (!wraps)
            while (!line.empty() && line.back() == L' ') line.pop_back();
        out += line;
        if (r != r1 && !wraps) out += L"\r\n";
    }
    return out;
}

void set_clipboard(HWND hwnd, const std::wstring& text) {
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    const size_t  bytes = (text.size() + 1) * sizeof(wchar_t);
    const HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        bool given = false;
        if (void* p = GlobalLock(mem)) {
            std::memcpy(p, text.c_str(), bytes);
            GlobalUnlock(mem);
            given = SetClipboardData(CF_UNICODETEXT, mem) != nullptr; // the clipboard owns it now
        }
        if (!given) GlobalFree(mem);
    }
    CloseClipboard();
}

void copy_selection(App& app, bool keep) {
    if (!app.sel.active) return;
    set_clipboard(app.hwnd, selection_text(app));
    if (!keep) clear_selection(app);
}

// ---------------------------------------------------------------------------
// Keyboard: Win32 Input Mode.
//
// Every key transition goes to ConPTY as  CSI Vk ; Sc ; Uc ; Kd ; Cs ; Rc _
// and conhost rebuilds the exact KEY_EVENT_RECORD for the application. This is
// the only keyboard encoding we need: ConPTY accepts it unconditionally, so
// there is no legacy VT key table and no hotkey is lost in translation.
// ---------------------------------------------------------------------------

DWORD control_key_state() {
    DWORD state = 0;
    if (GetKeyState(VK_RMENU) & 0x8000) state |= RIGHT_ALT_PRESSED;
    if (GetKeyState(VK_LMENU) & 0x8000) state |= LEFT_ALT_PRESSED;
    if (GetKeyState(VK_RCONTROL) & 0x8000) state |= RIGHT_CTRL_PRESSED;
    if (GetKeyState(VK_LCONTROL) & 0x8000) state |= LEFT_CTRL_PRESSED;
    if (GetKeyState(VK_SHIFT) & 0x8000) state |= SHIFT_PRESSED;
    if (GetKeyState(VK_NUMLOCK) & 1) state |= NUMLOCK_ON;
    if (GetKeyState(VK_SCROLL) & 1) state |= SCROLLLOCK_ON;
    if (GetKeyState(VK_CAPITAL) & 1) state |= CAPSLOCK_ON;
    return state;
}

void append_key(std::string& out, UINT vk, UINT scan, wchar_t ch, bool down, DWORD state, UINT repeat) {
    char      buf[64];
    const int n = std::snprintf(buf, sizeof(buf), "\x1b[%u;%u;%u;%u;%lu;%u_", vk, scan, static_cast<unsigned>(ch),
                                down ? 1u : 0u, state, repeat);
    if (n > 0) out.append(buf, static_cast<size_t>(n));
}

void send_key(App& app, UINT vk, UINT scan, wchar_t ch, bool down, DWORD state, UINT repeat) {
    std::string out;
    append_key(out, vk, scan, ch, down, state, repeat);
    cur(app).pty.write(out.data(), out.size());
}

// A character with no key behind it (IME result, injected Unicode input).
void send_char(App& app, wchar_t ch) {
    const DWORD state = control_key_state();
    send_key(app, 0, 0, ch, true, state, 1);
    send_key(app, 0, 0, ch, false, state, 1);
}

// Clipboard text arrives as typed characters, line ends as the Enter key. The
// shortcut's own Ctrl/Shift must not ride along, or the application would read
// every character as a Ctrl+Shift combination.
void paste(App& app) {
    if (!OpenClipboard(app.hwnd)) return;
    std::wstring text;
    if (const HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            text.assign(p, wcsnlen(p, kMaxPasteChars));
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    if (text.empty()) return;

    const DWORD state = control_key_state() & (NUMLOCK_ON | SCROLLLOCK_ON | CAPSLOCK_ON);
    std::string out;
    out.reserve(text.size() * 24);
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t ch = text[i];
        if (ch == L'\r' || ch == L'\n') {
            if (ch == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') ++i;
            append_key(out, VK_RETURN, 0x1C, L'\r', true, state, 1);
            append_key(out, VK_RETURN, 0x1C, L'\r', false, state, 1);
        } else {
            append_key(out, 0, 0, ch, true, state, 1);
            append_key(out, 0, 0, ch, false, state, 1);
        }
    }
    Session& s = cur(app);
    s.term.scroll_to_bottom();
    s.pty.write(out.data(), out.size());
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

void invalidate_cursor_row(App& app) {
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

void layout(App& app);
void new_tab(App& app);
void open_tab(App& app, const std::wstring& command, const std::wstring& name, const std::wstring& dir = std::wstring());
void close_tab(App& app, int index);
void switch_tab(App& app, int index);
void update_title(App& app);

// ---------------------------------------------------------------------------
// Typing into the title bar: a tab's name, or the text to search for.
// ---------------------------------------------------------------------------

std::u32string to_codepoints(const std::wstring& text) {
    std::u32string out;
    for (size_t i = 0; i < text.size(); ++i) {
        char32_t cp = text[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] < 0xE000)
            cp = 0x10000 + ((cp - 0xD800) << 10) + (static_cast<char32_t>(text[++i]) - 0xDC00);
        out += cp;
    }
    return out;
}

// Goes to the match before the current one (`backward`: towards older text) or
// after it, starting over at the other end when there is none. `again`: the
// text has just changed, so the place already shown may be the match.
void find_next(App& app, bool backward, bool again) {
    clear_selection(app); // the view may move under it
    Terminal&            term = cur(app).term;
    const std::u32string needle = to_codepoints(app.entry_text);
    const bool           had = app.has_match;
    app.has_match = false;
    app.find_failed = false;
    if (!needle.empty()) {
        const int total = term.total_rows();
        const int far_end = backward ? total : -1;
        int       row = far_end;
        int       col = 0;
        if (had && app.match_row0 >= term.history_dropped() &&
            app.match_row0 - term.history_dropped() < static_cast<uint64_t>(total)) {
            row = static_cast<int>(app.match_row0 - term.history_dropped());
            col = app.match_col0 + (again ? (backward ? 1 : -1) : 0);
        }
        TextMatch  m;
        const bool found = term.find(needle, row, col, backward, m) ||
                           (row != far_end && term.find(needle, far_end, 0, backward, m));
        if (found) {
            app.has_match = true;
            app.match_row0 = static_cast<uint64_t>(m.row0) + term.history_dropped();
            app.match_row1 = static_cast<uint64_t>(m.row1) + term.history_dropped();
            app.match_col0 = m.col0;
            app.match_col1 = m.col1;
            const int view = term.view_row_of(m.row0);
            if (view < 0 || view >= term.rows()) // bring it into view, a third of the way down
                term.scroll_to(std::clamp(term.rows() / 3 - m.row0 + term.history_size(), 0, term.history_size()));
        } else {
            app.find_failed = true;
        }
    }
    bool all = false;
    term.take_damage(app.damage, all);
    invalidate_all(app);
}

// Ends the typing. `keep`: a name that was typed is given to its tab.
void end_entry(App& app, bool keep) {
    if (app.entry == Entry::None) return;
    const Entry was = app.entry;
    app.entry = Entry::None;
    if (was == Entry::Rename && keep) {
        if (Session* s = find_session(app, app.rename_id)) {
            std::wstring& name = app.entry_text;
            while (!name.empty() && name.back() == L' ') name.pop_back();
            name.erase(0, name.find_first_not_of(L' '));
            s->custom_name = name;
            if (s == &cur(app)) update_title(app);
        }
    }
    app.entry_text.clear();
    app.has_match = false;
    app.find_failed = false;
    if (was == Entry::Find) {
        show_active_tab(app); // the box is gone: the tabs have more room
        invalidate_all(app);
    }
    invalidate_bar(app);
}

void start_rename(App& app, int index) {
    if (index < 0 || index >= static_cast<int>(app.tabs.size())) return;
    end_entry(app, true);
    const Session& s = *app.tabs[static_cast<size_t>(index)];
    app.entry = Entry::Rename;
    app.rename_id = s.id;
    app.entry_text = s.custom_name;
    invalidate_bar(app);
}

void start_find(App& app) {
    end_entry(app, true);
    app.entry = Entry::Find;
    show_active_tab(app); // the box takes room from the tabs
    invalidate_bar(app);
}

void entry_changed(App& app) {
    if (app.entry == Entry::Find) find_next(app, true, true);
    invalidate_bar(app);
}

void entry_char(App& app, wchar_t ch) {
    if (ch < 0x20 || ch == 0x7F || app.entry_text.size() >= 256) return;
    app.entry_text += ch;
    entry_changed(app);
}

// The first line of the clipboard's text, added to what is being typed.
void entry_paste(App& app) {
    if (!OpenClipboard(app.hwnd)) return;
    std::wstring text;
    if (const HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            text.assign(p, wcsnlen(p, 256));
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    text.erase(std::min(text.find_first_of(L"\r\n"), text.size()));
    text.erase(std::min(256 - std::min<size_t>(256, app.entry_text.size()), text.size()));
    if (text.empty()) return;
    app.entry_text += text;
    entry_changed(app);
}

// A key pressed while the bar has the keyboard.
void entry_key(App& app, UINT vk, bool ctrl, bool shift, const wchar_t* chars, int count) {
    switch (vk) {
    case VK_ESCAPE:
        end_entry(app, false);
        return;
    case VK_RETURN:
        if (app.entry == Entry::Rename)
            end_entry(app, true);
        else
            find_next(app, !shift, false);
        return;
    case VK_F3:
        if (app.entry == Entry::Find) find_next(app, !shift, false);
        return;
    case VK_BACK:
        if (app.entry_text.empty()) return;
        app.entry_text.pop_back();
        if (!app.entry_text.empty() && app.entry_text.back() >= 0xD800 && app.entry_text.back() < 0xDC00)
            app.entry_text.pop_back(); // the other half of a surrogate pair
        entry_changed(app);
        return;
    }
    if (ctrl && vk == 'V') {
        entry_paste(app);
        return;
    }
    for (int i = 0; i < count; ++i) entry_char(app, chars[i]);
}

bool is_modifier_key(UINT vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN ||
           vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL;
}

void on_key(App& app, UINT msg, WPARAM wp, LPARAM lp) {
    const bool   down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    const UINT   vk = static_cast<UINT>(wp);
    const UINT   scan = static_cast<UINT>(lp >> 16) & 0xFF;
    const bool   extended = (lp & (1 << 24)) != 0;
    const bool   held = down && (lp & (1 << 30)) != 0; // auto-repeat of a key already down
    const UINT   repeat = down ? std::max<UINT>(1, LOWORD(lp)) : 1;
    const size_t slot = scan | (extended ? 0x100u : 0u);

    // TranslateMessage already queued the characters this key-down produces.
    // Pull them now so they travel inside the key event (dead keys, AltGr and
    // Ctrl/Alt combinations then come out exactly as a real console reports).
    wchar_t chars[8];
    int     count = 0;
    if (down) {
        MSG m;
        while (count < 8 && (PeekMessageW(&m, app.hwnd, WM_CHAR, WM_DEADCHAR, PM_REMOVE) ||
                             PeekMessageW(&m, app.hwnd, WM_SYSCHAR, WM_SYSDEADCHAR, PM_REMOVE))) {
            if (m.message == WM_CHAR || m.message == WM_SYSCHAR) chars[count++] = static_cast<wchar_t>(m.wParam);
        }
    }

    if (vk == VK_PROCESSKEY) return; // IME is composing; its text arrives later as WM_CHAR

    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;

    // A name or a search text is being typed in the bar: the keys are its own.
    if (app.entry != Entry::None) {
        if (!down) return;
        if (vk == VK_PACKET) {
            for (int i = 0; i < count; ++i) entry_char(app, chars[i]);
            return;
        }
        app.swallow_up_vk = vk; // the typing may end with this key; its release is not the application's
        entry_key(app, vk, ctrl, shift, chars, count);
        return;
    }

    if (vk == VK_PACKET) { // injected Unicode: no real key to report
        for (int i = 0; i < count; ++i) send_char(app, chars[i]);
        return;
    }

    if (!down && app.swallow_up_vk == vk) { // the release of a shortcut handled below
        app.swallow_up_vk = 0;
        return;
    }

    // The terminal's own shortcuts, all on Ctrl+Shift.
    if (down && ctrl && shift && !alt &&
        (vk == 'T' || vk == 'W' || vk == 'C' || vk == 'V' || vk == 'F' || vk == 'R' || vk == VK_NEXT ||
         vk == VK_PRIOR)) {
        app.swallow_up_vk = vk;
        if (held) return;
        const int count_tabs = static_cast<int>(app.tabs.size());
        switch (vk) {
        case 'T': new_tab(app); break;
        case 'W': close_tab(app, app.active); break; // may close the window
        case 'F': start_find(app); break;
        case 'R': start_rename(app, app.active); break;
        case 'C': copy_selection(app, false); break;
        case 'V': paste(app); break;
        case VK_NEXT: switch_tab(app, (app.active + 1) % count_tabs); break;
        case VK_PRIOR: switch_tab(app, (app.active + count_tabs - 1) % count_tabs); break;
        }
        return;
    }

    // With text selected, the copy keys copy it and Esc drops it; any other key
    // drops it too and then does what it always does.
    if (down && app.sel.active && !is_modifier_key(vk)) {
        const bool copy = vk == VK_RETURN || (ctrl && !shift && !alt && (vk == 'C' || vk == VK_INSERT));
        if (copy || vk == VK_ESCAPE) {
            app.swallow_up_vk = vk;
            if (copy)
                copy_selection(app, false);
            else
                clear_selection(app);
            return;
        }
        clear_selection(app);
    }

    Session& s = cur(app);

    // Shift+PgUp/PgDn page through history, and only while the application is
    // not full-screen (no mouse reporting, no alternate screen). Far enables
    // mouse input, so it receives these keys too.
    if (down && (vk == VK_PRIOR || vk == VK_NEXT) && shift && !ctrl && !alt && !s.term.mouse_reporting() &&
        !s.term.alt_screen()) {
        const int page = std::max(1, s.term.rows() - 1);
        s.term.scroll_lines(vk == VK_PRIOR ? page : -page);
        redraw_if_dirty(app);
        return;
    }

    wchar_t ch;
    if (down) {
        ch = count > 0 ? chars[0] : L'\0';
        app.key_char[slot] = ch;
    } else {
        ch = app.key_char[slot];
        app.key_char[slot] = L'\0';
    }

    const DWORD state = control_key_state() | (extended ? ENHANCED_KEY : 0);
    send_key(app, vk, scan, ch, down, state, repeat);
    for (int i = 1; i < count; ++i) send_char(app, chars[i]);

    if (down && !is_modifier_key(vk)) {
        if (app.perf.on) {
            app.perf.key_at = Perf::now();
            app.perf.output_at = 0;
        }
        if (app.blink_ms > 0) restart_blink(app);
        s.term.scroll_to_bottom();
        redraw_if_dirty(app);
    }
}

// ---------------------------------------------------------------------------
// Mouse: libvterm encodes reports in whatever protocol the application asked
// for. ConPTY requests ?1003;1006 (any-motion, SGR) when the client enables
// mouse input and turns the reports back into MOUSE_EVENT_RECORDs.
// ---------------------------------------------------------------------------

VTermModifier mouse_modifiers() {
    int mods = VTERM_MOD_NONE;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= VTERM_MOD_SHIFT;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= VTERM_MOD_ALT;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= VTERM_MOD_CTRL;
    return static_cast<VTermModifier>(mods);
}

// The cell under a point of the client area (the nearest one, outside the grid).
void cell_at(App& app, int x, int y, int& row, int& col) {
    const Terminal& term = cur(app).term;
    const POINT     origin = app.renderer.grid_origin(term.cols(), term.rows());
    col = std::clamp((x - static_cast<int>(origin.x)) / app.renderer.cell_width(), 0, term.cols() - 1);
    row = std::clamp((y - static_cast<int>(origin.y)) / app.renderer.cell_height(), 0, term.rows() - 1);
}

// Updates the terminal's idea of where the pointer is. Returns false if the
// pointer is still in the same cell.
bool track_mouse(App& app, int x, int y) {
    Session& s = cur(app);
    int      row, col;
    cell_at(app, x, y, row, col);
    if (row == s.mouse_row && col == s.mouse_col) return false;
    s.mouse_row = row;
    s.mouse_col = col;
    s.term.mouse_move(row, col, mouse_modifiers());
    return true;
}

void forward_button(App& app, int button, bool pressed, LPARAM lp) {
    Session& s = cur(app);
    if (!s.term.mouse_reporting()) return;
    track_mouse(app, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
    if (pressed)
        SetCapture(app.hwnd);
    else if (!(GetKeyState(VK_LBUTTON) & 0x8000) && !(GetKeyState(VK_RBUTTON) & 0x8000) &&
             !(GetKeyState(VK_MBUTTON) & 0x8000))
        ReleaseCapture();
    s.term.mouse_button(button, pressed, mouse_modifiers());
}

// The mouse selects text unless the application wants the mouse for itself;
// Shift overrides that.
bool mouse_selects(App& app, WPARAM wp) {
    return !cur(app).term.mouse_reporting() || (wp & MK_SHIFT) != 0;
}

void set_bar_state(App& app, BarHit hot, BarHit down);
void press_bar_part(App& app, BarHit part);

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
}

void scroll_view_to(App& app, int offset) {
    cur(app).term.scroll_to(offset);
    redraw_if_dirty(app);
}

void on_lbutton_down(App& app, WPARAM wp, LPARAM lp, bool double_click) {
    const int x = GET_X_LPARAM(lp);
    const int y = GET_Y_LPARAM(lp);
    if (y < app.renderer.top_inset()) {
        const BarHit hit = bar_hit(app, x, y);
        // A click anywhere but on the name being typed ends the typing; the name is kept.
        if (app.entry == Entry::Rename) {
            const Session* const edited = find_session(app, app.rename_id);
            if (hit.tab >= 0 && app.tabs[static_cast<size_t>(hit.tab)].get() == edited) return;
            end_entry(app, true);
        }
        switch (hit.part) {
        case BarPart::Tab:
            if (double_click) {
                start_rename(app, hit.tab);
                break;
            }
            switch_tab(app, hit.tab); // and from here on it can be dragged to another place
            app.drag_tab = hit.tab;
            app.drag_from_x = x;
            app.drag_moved = false;
            SetCapture(app.hwnd);
            break;
        case BarPart::TabClose:
        case BarPart::New:
        case BarPart::Earlier:
        case BarPart::Later: // pressed now, done when the button comes up on the same part
            set_bar_state(app, hit, hit);
            SetCapture(app.hwnd);
            break;
        default:
            break;
        }
        return;
    }
    if (app.entry == Entry::Rename) end_entry(app, true);

    if (app.renderer.in_scrollbar(x, y)) { // never the application's, even when it has the mouse
        Session&  s = cur(app);
        const int history = shown_history(s);
        app.swallow_lbutton_up = true;
        if (history <= 0) return;
        int top, height;
        app.renderer.scroll_thumb(history, s.term.rows(), s.term.scroll_offset(), top, height);
        const int page = std::max(1, s.term.rows() - 1);
        if (y < top) {
            scroll_view_to(app, s.term.scroll_offset() + page);
        } else if (y >= top + height) {
            scroll_view_to(app, s.term.scroll_offset() - page);
        } else {
            app.scroll_drag = true;
            app.scroll_grab = y - top;
            SetCapture(app.hwnd);
            invalidate_scrollbar(app);
        }
        return;
    }
    if (!mouse_selects(app, wp)) {
        forward_button(app, 1, true, lp);
        return;
    }

    clear_selection(app);
    int row, col;
    cell_at(app, x, y, row, col);
    if (double_click) { // the word under the pointer
        const Terminal& term = cur(app).term;
        const auto      in_word = [&](int c) {
            CellView cell;
            term.get_cell(row, c, cell);
            return cell.width == 0 || (cell.chars[0] != 0 && cell.chars[0] != U' ');
        };
        if (!in_word(col)) return;
        int first = col;
        int last = col;
        while (first > 0 && in_word(first - 1)) --first;
        while (last + 1 < term.cols() && in_word(last + 1)) ++last;
        app.sel = Selection{true, false, row, first, row, last};
        invalidate_rows(app, row, row + 1);
        if (app.cfg.copy_on_select) copy_selection(app, true);
        return;
    }
    app.sel = Selection{false, true, row, col, row, col};
    SetCapture(app.hwnd);
}

void on_mouse_move(App& app, LPARAM lp) {
    const int x = GET_X_LPARAM(lp);
    const int y = GET_Y_LPARAM(lp);

    if (app.scroll_drag) { // the thumb follows the pointer
        const Session& s = cur(app);
        scroll_view_to(app, app.renderer.scroll_offset_at(y - app.scroll_grab, shown_history(s), s.term.rows()));
        return;
    }
    if (app.drag_tab >= 0) { // the tab goes where the pointer is, one place at a time
        if (!app.drag_moved && std::abs(x - app.drag_from_x) < GetSystemMetrics(SM_CXDRAG)) return;
        app.drag_moved = true;
        const Renderer::BarLayout l = bar_layout(app);
        const int slot = std::clamp(x / std::max(1, l.tab_w), 0, std::max(0, l.shown - 1));
        const int target = std::min(l.first + slot, static_cast<int>(app.tabs.size()) - 1);
        if (target != app.drag_tab) {
            move_tab(app, app.drag_tab, target);
            app.drag_tab = target;
        }
        return;
    }

    // What lights up under the pointer: the bar's small buttons and the scrollbar.
    BarHit hot = y < app.renderer.top_inset() ? bar_hit(app, x, y) : BarHit{};
    if (hot.part == BarPart::Tab || hot.part == BarPart::Find) hot = BarHit{};
    set_bar_state(app, hot, app.down);
    const bool on_scrollbar = app.renderer.in_scrollbar(x, y);
    if (on_scrollbar != app.scroll_hot) {
        app.scroll_hot = on_scrollbar;
        invalidate_scrollbar(app);
    }
    if ((hot.part != BarPart::None || on_scrollbar) && !app.tracking_client) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, app.hwnd, 0};
        app.tracking_client = TrackMouseEvent(&track) != FALSE;
    }

    if (!app.sel.dragging) {
        if (cur(app).term.mouse_reporting()) track_mouse(app, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return;
    }
    int row, col;
    cell_at(app, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), row, col);
    if (row == app.sel.row && col == app.sel.col) return;
    const int old_row = app.sel.row;
    app.sel.row = row;
    app.sel.col = col;
    app.sel.active = true;
    invalidate_rows(app, std::min({old_row, row, app.sel.anchor_row}), std::max({old_row, row, app.sel.anchor_row}) + 1);
}

void on_lbutton_up(App& app, LPARAM lp) {
    const bool swallow = app.swallow_lbutton_up;
    app.swallow_lbutton_up = false;
    if (app.scroll_drag) {
        app.scroll_drag = false;
        ReleaseCapture();
        invalidate_scrollbar(app);
        return;
    }
    if (swallow) return;
    if (app.drag_tab >= 0) {
        app.drag_tab = -1;
        ReleaseCapture();
        return;
    }
    if (app.down.part != BarPart::None) { // a small button of the bar: it acts if the pointer is still on it
        const BarHit down = app.down;
        const BarHit hit = GET_Y_LPARAM(lp) < app.renderer.top_inset()
                               ? bar_hit(app, GET_X_LPARAM(lp), GET_Y_LPARAM(lp))
                               : BarHit{};
        ReleaseCapture();
        set_bar_state(app, hit == down ? hit : BarHit{}, BarHit{});
        if (hit == down) press_bar_part(app, hit);
        return;
    }
    if (!app.sel.dragging) {
        forward_button(app, 1, false, lp);
        return;
    }
    app.sel.dragging = false;
    if (GetCapture() == app.hwnd) ReleaseCapture();
    if (app.sel.active && app.cfg.copy_on_select) copy_selection(app, true);
}

// ---------------------------------------------------------------------------
// Image overlay
// ---------------------------------------------------------------------------

void clear_overlay(App& app, Session& s) {
    if (!s.overlay.active) return;
    s.overlay = Overlay{};
    if (&s == &cur(app)) invalidate_all(app);
}

// Decodes for the current cell size. Requests are serialised per tab, so a
// flood of them costs one decode at a time and only the newest one counts.
void request_decode(App& app, Session& s) {
    Overlay& ov = s.overlay;
    if (!ov.active) return;
    if (s.decoding) {
        s.decode_again = true;
        return;
    }
    ov.decode_cell_w = app.renderer.cell_width();
    ov.decode_cell_h = app.renderer.cell_height();
    s.decode_id = ++app.next_decode_id;
    s.decode_for = ov.id;
    if (decode_image_async(app.hwnd, kMsgImageDecoded, s.decode_id, ov.path, ov.cols * ov.decode_cell_w,
                           ov.rows * ov.decode_cell_h))
        s.decoding = true;
    else
        clear_overlay(app, s);
}

void apply_image_command(App& app, Session& s, const ImageCommand& cmd) {
    const int grid_cols = s.term.cols();
    const int grid_rows = s.term.rows();
    if (cmd.clear || cmd.col >= grid_cols || cmd.row >= grid_rows || !is_allowed_image_path(cmd.path)) {
        clear_overlay(app, s); // a refused request still replaces whatever was shown
        return;
    }

    Overlay&  ov = s.overlay;
    const int cols = std::min(cmd.cols, grid_cols - cmd.col);
    const int rows = std::min(cmd.rows, grid_rows - cmd.row);
    // Same place: keep showing the old picture until the new one is decoded,
    // so stepping through files does not flash the text underneath.
    const bool same_place = ov.active && ov.col == cmd.col && ov.row == cmd.row && ov.cols == cols && ov.rows == rows;
    if (!same_place) ov.image.reset();

    ov.active = true;
    ov.id = ++app.next_image_id;
    ov.col = cmd.col;
    ov.row = cmd.row;
    ov.cols = cols;
    ov.rows = rows;
    ov.path = cmd.path;
    ov.pinned = false;
    ov.requested_at = GetTickCount64();
    SetTimer(app.hwnd, kSettleTimer, kSettleTickMs, nullptr);
    request_decode(app, s);
    if (&s == &cur(app)) invalidate_all(app);
}

CellSig cell_sig(const Terminal& term, int row, int col) {
    CellView cell;
    term.get_screen_cell(row, col, cell);
    const uint32_t ch = cell.width == 0 ? 0 : (cell.chars[0] == 0 ? U' ' : cell.chars[0]);
    return CellSig{ch, cell.fg, cell.bg};
}

// What Far's shadow makes of one of the 16 console colours (far/scrbuf.cpp,
// apply_nt_index_shadow): a bright colour loses its brightness, light gray
// becomes dark gray, any other colour becomes black. The rule reads the same in
// ANSI order as in the console's own.
bool palette_shadow(uint32_t rgb, const uint32_t* palette, uint32_t& shadow) {
    for (int i = 0; i < 16; ++i)
        if ((palette[i] & 0xFFFFFF) == rgb) {
            shadow = palette[i >= 8 ? i - 8 : (i == 7 ? 8 : 0)] & 0xFFFFFF;
            return true;
        }
    return false;
}

// With true colour Far mixes every colour half and half with black instead.
bool is_half_of(uint32_t was, uint32_t now) {
    for (int shift = 0; shift < 24; shift += 8) {
        const int a = static_cast<int>((was >> shift) & 0xFF);
        const int b = static_cast<int>((now >> shift) & 0xFF);
        if (b < a / 2 - 2 || b > a / 2 + 2) return false;
    }
    return true;
}

// True if `now` is `was` under a dialog's shadow: same character, both colours darkened by Far's rule.
bool is_shadowed(const CellSig& was, const CellSig& now, const uint32_t* palette) {
    if (was.ch != now.ch || was == now) return false;
    uint32_t fg = 0, bg = 0;
    if (palette_shadow(was.fg, palette, fg) && palette_shadow(was.bg, palette, bg) && now.fg == fg && now.bg == bg)
        return true;
    return is_half_of(was.fg, now.fg) && is_half_of(was.bg, now.bg);
}

// Pins the image once the screen has settled. Returns true while still waiting.
bool settle_overlay(Session& s) {
    Overlay& ov = s.overlay;
    if (!ov.active || ov.pinned) return false;
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG quiet_since = std::max(ov.requested_at, s.last_output_at);
    if (now - quiet_since < kSettleQuietMs && now - ov.requested_at < kSettleMaxMs) return true;

    ov.under.resize(static_cast<size_t>(ov.cols) * static_cast<size_t>(ov.rows));
    for (int r = 0; r < ov.rows; ++r)
        for (int c = 0; c < ov.cols; ++c)
            ov.under[static_cast<size_t>(r) * static_cast<size_t>(ov.cols) + static_cast<size_t>(c)] =
                cell_sig(s.term, ov.row + r, ov.col + c);
    ov.pinned = true;
    return false;
}

void on_image_decoded(App& app, std::unique_ptr<DecodedImage> result) {
    Session* found = nullptr;
    for (const auto& s : app.tabs)
        if (s->decoding && s->decode_id == result->id) found = s.get();
    if (!found) return; // its tab is gone

    Session&       s = *found;
    const uint64_t decoded_for = s.decode_for;
    s.decoding = false;
    if (s.decode_again) { // a newer request (or a new cell size) came in meanwhile
        s.decode_again = false;
        request_decode(app, s);
    }
    Overlay& ov = s.overlay;
    if (!ov.active || decoded_for != ov.id) return;
    if (!result->ok) {
        clear_overlay(app, s);
        return;
    }
    ov.image = std::move(result);
    ov.pixels_id = ++app.next_pixels_id;
    if (&s == &cur(app)) invalidate_all(app);
}

// Fills in what the renderer needs, or returns false if no image is visible.
bool overlay_view(Session& s, OverlayView& view, const uint32_t* palette) {
    Overlay& ov = s.overlay;
    if (!ov.active || !ov.image || s.term.scroll_offset() != 0) return false;

    ov.mask.assign(static_cast<size_t>(ov.cols) * static_cast<size_t>(ov.rows), 1);
    if (ov.pinned) {
        for (int r = 0; r < ov.rows; ++r)
            for (int c = 0; c < ov.cols; ++c) {
                const size_t i = static_cast<size_t>(r) * static_cast<size_t>(ov.cols) + static_cast<size_t>(c);
                const CellSig now = cell_sig(s.term, ov.row + r, ov.col + c);
                ov.mask[i] = now == ov.under[i] ? 1 : (is_shadowed(ov.under[i], now, palette) ? 2 : 0);
            }
    }
    view.col = ov.col;
    view.row = ov.row;
    view.cols = ov.cols;
    view.rows = ov.rows;
    view.mask = ov.mask.data();
    view.bgra = ov.image->bgra.data();
    view.width = ov.image->width;
    view.height = ov.image->height;
    view.pixels_id = ov.pixels_id;
    return true;
}

// ---------------------------------------------------------------------------
// Window and tabs
// ---------------------------------------------------------------------------

void update_title(App& app) {
    SetWindowTextW(app.hwnd, tab_label(cur(app)).c_str());
}

// The executable a command line starts, looked up the way CreateProcess does:
// a quoted name as it stands, an unquoted one by trying ever longer pieces,
// each ending at a blank. Empty if it cannot be found.
std::wstring program_path(const std::wstring& command) {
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

void load_icons(Session& s, const std::wstring& command) {
    const std::wstring path = program_path(command);
    if (!path.empty()) ExtractIconExW(path.c_str(), 0, &s.icon_big, &s.icon_small, 1);
}

// The taskbar and Alt+Tab show the icon of the program in the active tab.
void update_icon(App& app) {
    const Session& s = cur(app);
    const HICON    fallback = LoadIconW(nullptr, IDI_APPLICATION);
    const HICON    big = s.icon_big ? s.icon_big : fallback;
    const HICON    little = s.icon_small ? s.icon_small : big;
    SendMessageW(app.hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
    SendMessageW(app.hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(little));
}

// Outer size of the window whose client area is w x h. The client area reaches
// the window's top edge (see on_nccalcsize), so only the other three sides add to it.
SIZE window_size_for(HWND hwnd, int w, int h) {
    RECT rc{0, 0, w, h};
    AdjustWindowRectExForDpi(&rc, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE,
                             static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), GetDpiForWindow(hwnd));
    return SIZE{rc.right - rc.left, rc.bottom};
}

// The grid that fits the client area beside the title bar and the scrollbar.
void grid_size(App& app, int& cols, int& rows) {
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    cols = std::max(2, (static_cast<int>(rc.right) - app.renderer.scrollbar_width()) / app.renderer.cell_width());
    rows = std::max(1, (static_cast<int>(rc.bottom) - app.renderer.bar_height()) / app.renderer.cell_height());
}

// Outer size of the window that holds a grid of cols x rows.
SIZE window_size_for_grid(App& app, int cols, int rows) {
    return window_size_for(app.hwnd, cols * app.renderer.cell_width() + app.renderer.scrollbar_width(),
                           rows * app.renderer.cell_height() + app.renderer.bar_height());
}

// Fits the grid to the client area and tells every tab's libvterm and ConPTY.
// The title bar takes a strip at the top, the scrollbar one at the right.
void layout(App& app) {
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0 || app.tabs.empty()) return;
    const int inset = app.renderer.bar_height();
    app.renderer.set_top_inset(inset);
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
    bool all = false;
    cur(app).term.take_damage(app.damage, all); // everything is redrawn anyway
    invalidate_all(app);
}

// The folder a new tab starts in: the one the active tab's program says it is
// in, if it says so and the folder is there; otherwise farterm's own. (The
// terminal only takes a folder on a drive for an answer, never a network name.)
std::wstring new_tab_dir(App& app) {
    if (app.tabs.empty()) return {};
    const std::wstring& dir = cur(app).term.reported_dir();
    if (dir.empty()) return {};
    const DWORD attrs = GetFileAttributesW(dir.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) ? dir : std::wstring();
}

// Progress on the taskbar button: the active tab's, or failing that the first
// tab that reports any, so a copy running in a background tab still shows.
void update_progress(App& app) {
    const Session* shown = nullptr;
    if (!app.tabs.empty() && cur(app).term.progress_state() != ProgressState::None) shown = &cur(app);
    for (size_t i = 0; !shown && i < app.tabs.size(); ++i)
        if (app.tabs[i]->term.progress_state() != ProgressState::None) shown = app.tabs[i].get();
    if (!shown && !app.taskbar) return; // nothing to show and nothing to take back

    if (!app.taskbar) {
        if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&app.taskbar))))
            return;
        if (FAILED(app.taskbar->HrInit())) {
            app.taskbar.Reset();
            return;
        }
    }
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

void open_tab(App& app, const std::wstring& command, const std::wstring& name, const std::wstring& dir) {
    int cols, rows;
    grid_size(app, cols, rows);

    auto s = std::make_unique<Session>();
    s->id = app.next_session_id++;
    s->name = name;
    if (!s->term.init(cols, rows, app.cfg.term, pty_write, s.get()) ||
        !s->pty.start(command.c_str(), dir.c_str(), cols, rows, app.hwnd, kMsgPtyData, kMsgChildExit,
                      static_cast<LPARAM>(s->id))) {
        const std::wstring text = L"Could not start:\n\n" + command;
        MessageBoxW(app.hwnd, text.c_str(), L"farterm", MB_ICONERROR);
        return;
    }

    load_icons(*s, command);

    if (!app.tabs.empty()) {
        end_entry(app, true);
        clear_selection(app);
        if (app.focused) cur(app).term.focus(false);
    }
    app.tabs.push_back(std::move(s));
    app.active = static_cast<int>(app.tabs.size()) - 1;
    if (!app.ready) return; // the first tab: wWinMain finishes the setup
    if (app.focused) cur(app).term.focus(true);
    layout(app);
    update_title(app);
    update_icon(app);
    update_progress(app);
}

void new_tab(App& app) {
    open_tab(app, app.new_command, app.new_name, new_tab_dir(app));
}

// Right-click on the "+": a menu of the configured profiles.
void show_profile_menu(App& app, int x, int y) {
    const std::vector<TabProfile>& profiles = app.cfg.profiles;
    if (profiles.empty()) return;
    const HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (size_t i = 0; i < profiles.size(); ++i) AppendMenuW(menu, MF_STRING, i + 1, profiles[i].name.c_str());
    POINT pt{x, y};
    ClientToScreen(app.hwnd, &pt);
    // The menu runs its own message loop: output keeps arriving, tabs may close.
    const int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, app.hwnd, nullptr);
    DestroyMenu(menu);
    if (!app.ready || chosen < 1 || static_cast<size_t>(chosen) > profiles.size()) return;
    const TabProfile& profile = profiles[static_cast<size_t>(chosen) - 1];
    open_tab(app, profile.command, profile.name, new_tab_dir(app));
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
    invalidate_all(app);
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
    app.tabs.erase(app.tabs.begin() + index);
    if (index < app.active || app.active >= static_cast<int>(app.tabs.size())) --app.active;
    if (was_active && app.focused) cur(app).term.focus(true);
    layout(app);
    update_title(app);
    update_icon(app); // before this the window still held the closed tab's icon
    update_progress(app);
}

// Ctrl+Wheel: one point per notch. A normal window grows or shrinks around the
// same grid, so the application is not resized (and conhost does not reflow);
// a maximized window keeps its size and changes the grid instead.
void zoom(App& app, int steps) {
    const float pt = std::clamp(app.renderer.font_pt() + static_cast<float>(steps), kMinFontPt, kMaxFontPt);
    if (pt == app.renderer.font_pt()) return;
    const int cols = cur(app).term.cols();
    const int rows = cur(app).term.rows();
    if (!app.renderer.set_font_pt(pt)) return;

    if (!IsZoomed(app.hwnd)) {
        const SIZE size = window_size_for_grid(app, cols, rows);
        SetWindowPos(app.hwnd, nullptr, 0, 0, size.cx, size.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    layout(app);
}

void on_mouse_wheel(App& app, WPARAM wp, LPARAM lp) {
    app.wheel_accum += GET_WHEEL_DELTA_WPARAM(wp);
    const int notches = app.wheel_accum / WHEEL_DELTA;
    if (notches == 0) return;
    app.wheel_accum -= notches * WHEEL_DELTA;

    if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) {
        zoom(app, notches);
        return;
    }

    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; // wheel coordinates are screen-relative
    ScreenToClient(app.hwnd, &pt);
    if (pt.y < app.renderer.top_inset()) { // over the bar: through the tabs that do not fit
        app.tab_first = app.renderer
                            .bar_layout(static_cast<int>(app.tabs.size()), std::max(0, app.tab_first - notches),
                                        app.entry == Entry::Find)
                            .first;
        invalidate_bar(app);
        return;
    }

    // Over the scrollbar the wheel is history's even when the application has the mouse.
    Session& s = cur(app);
    if (!s.term.mouse_reporting() || (app.renderer.in_scrollbar(pt.x, pt.y) && shown_history(s) > 0)) {
        s.term.scroll_lines(notches * kWheelLines); // wheel up = back in history
        redraw_if_dirty(app);
        return;
    }
    track_mouse(app, pt.x, pt.y);
    const int button = notches > 0 ? 4 : 5;
    for (int i = 0; i < std::abs(notches); ++i) s.term.mouse_button(button, true, mouse_modifiers());
}

// Dropped files arrive as typed text: their paths, quoted where needed and
// separated by spaces - what a classic console window does.
void on_drop(App& app, HDROP drop) {
    std::wstring text;
    const UINT   count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        const UINT   len = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring path(len, L'\0');
        DragQueryFileW(drop, i, path.data(), len + 1);
        if (!text.empty()) text += L' ';
        if (path.find_first_of(L" \t&()[]{}^=;!'+,`~") != std::wstring::npos)
            text += L'"' + path + L'"';
        else
            text += path;
    }
    DragFinish(drop);

    for (const wchar_t ch : text) send_char(app, ch);
    cur(app).term.scroll_to_bottom();
    redraw_if_dirty(app);
    SetForegroundWindow(app.hwnd);
}

void drain_pty(App& app, Session& s) {
    s.pty.take_output(s.io_buf);
    if (s.io_buf.empty()) return;
    const bool active = &s == &cur(app);
    s.last_output_at = GetTickCount64();
    if (active && app.perf.key_at && !app.perf.output_at) app.perf.output_at = Perf::now();
    s.term.feed(s.io_buf.data(), s.io_buf.size());

    ImageCommand cmd;
    if (s.term.take_image_command(cmd)) apply_image_command(app, s, cmd);
    if (s.term.take_title_changed()) {
        if (active) update_title(app);
        invalidate_bar(app); // the bar shows every tab's title
    }
    if (s.term.take_report_changed()) {
        invalidate_bar(app); // ...and every tab's progress
        update_progress(app);
    }
    if (active) redraw_if_dirty(app); // a background tab is drawn in full when it comes forward
}

// The update region says what to draw: the row bands invalidated by
// redraw_if_dirty, plus anything the system or the other code paths invalidated.
void on_paint(App& app) {
    const HRGN region = CreateRectRgn(0, 0, 0, 0);
    const int  kind = GetUpdateRgn(app.hwnd, region, FALSE); // before BeginPaint, which empties it
    PAINTSTRUCT ps;
    BeginPaint(app.hwnd, &ps);

    Session&  s = cur(app);
    const int cols = s.term.cols();
    const int rows = s.term.rows();
    bool      everything = kind == ERROR || kind == NULLREGION;
    bool      bar = false;
    if (!everything) {
        // The margins around the grid are only drawn by a full frame; the title
        // bar can be redrawn on its own.
        RECT client{};
        GetClientRect(app.hwnd, &client);
        const RECT grid = app.renderer.rows_rect(0, rows, cols, rows);
        const RECT strip{0, 0, client.right, app.renderer.top_inset()};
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
    frame.focused = app.focused;
    frame.cursor_on = !app.focused || app.blink_on;
    frame.overlay = overlay_view(s, view, app.cfg.term.palette) ? &view : nullptr;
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
    frame.history = shown_history(s);
    frame.scroll_offset = s.term.scroll_offset();
    frame.scroll_hot = app.scroll_hot || app.scroll_drag;

    app.titles.clear();
    for (const auto& tab : app.tabs) app.titles.push_back(tab_label(*tab));
    frame.bar.tabs = &app.titles;
    app.progress.clear();
    for (const auto& tab : app.tabs)
        app.progress.push_back(TabProgress{static_cast<uint8_t>(tab->term.progress_state()),
                                           static_cast<uint8_t>(tab->term.progress_percent())});
    frame.bar.progress = &app.progress;
    frame.bar.active = app.active;
    frame.bar.first = app.tab_first;
    frame.bar.hot = app.hot;
    frame.bar.pressed = app.down.part != BarPart::None && app.down == app.hot;
    frame.bar.maximized = IsZoomed(app.hwnd) != FALSE;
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
int frame_thickness(HWND hwnd) {
    const UINT dpi = GetDpiForWindow(hwnd);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// The client area starts at the window's top edge: no caption, no top border.
LRESULT on_nccalcsize(HWND hwnd, WPARAM wp, LPARAM lp) {
    if (!wp) return DefWindowProcW(hwnd, WM_NCCALCSIZE, wp, lp);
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
LRESULT on_nchittest(App& app, WPARAM wp, LPARAM lp) {
    const LRESULT hit = DefWindowProcW(app.hwnd, WM_NCHITTEST, wp, lp);
    POINT         pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(app.hwnd, &pt);
    // The top resize border has no frame of its own: it is the top few pixels of the bar.
    const bool top_edge = !IsZoomed(app.hwnd) && pt.y < std::max(3, frame_thickness(app.hwnd) / 2);
    if (hit == HTLEFT && top_edge) return HTTOPLEFT;
    if (hit == HTRIGHT && top_edge) return HTTOPRIGHT;
    if (hit != HTCLIENT) return hit; // the side and bottom borders
    if (pt.y >= app.renderer.top_inset()) return HTCLIENT;
    if (top_edge) return HTTOP;
    switch (bar_hit(app, pt.x, pt.y).part) {
    case BarPart::Min: return HTMINBUTTON;
    case BarPart::Max: return HTMAXBUTTON;
    case BarPart::Close: return HTCLOSE;
    case BarPart::None: return HTCAPTION;
    default: return HTCLIENT; // tabs, their crosses, the arrows, the "+", the search box: ordinary clicks
    }
}

BarHit button_from_hit(WPARAM hit) {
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
        ShowWindow(app.hwnd, IsZoomed(app.hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        break;
    case BarPart::Close:
        set_bar_state(app, BarHit{}, BarHit{});
        PostMessageW(app.hwnd, WM_CLOSE, 0, 0);
        break;
    case BarPart::TabClose: close_tab(app, part.tab); break; // may close the window
    case BarPart::New: new_tab(app); break;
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

    switch (msg) {
    case kMsgPtyData:
        if (Session* s = find_session(*app, static_cast<uint64_t>(lp))) drain_pty(*app, *s);
        return 0;

    case kMsgChildExit:
        if (Session* s = find_session(*app, static_cast<uint64_t>(lp))) {
            drain_pty(*app, *s);
            for (int i = 0; i < static_cast<int>(app->tabs.size()); ++i)
                if (app->tabs[static_cast<size_t>(i)].get() == s) {
                    close_tab(*app, i);
                    break;
                }
        }
        return 0;

    case kMsgImageDecoded:
        on_image_decoded(*app, std::unique_ptr<DecodedImage>(reinterpret_cast<DecodedImage*>(lp)));
        return 0;

    case WM_TIMER:
        if (wp == kSettleTimer) {
            bool waiting = false;
            for (const auto& s : app->tabs) waiting = settle_overlay(*s) || waiting;
            if (!waiting) KillTimer(hwnd, kSettleTimer);
        } else if (wp == kBlinkTimer) {
            app->blink_on = !app->blink_on;
            invalidate_cursor_row(*app);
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
    case WM_KILLFOCUS:
        if (app->tabs.empty()) return 0;
        app->focused = msg == WM_SETFOCUS;
        cur(*app).term.focus(app->focused);
        restart_blink(*app); // without focus the cursor is a steady outline
        invalidate_bar(*app); // ...the bar is gray
        update_border(*app);  // ...and so is the line around the window
        redraw_if_dirty(*app);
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
        if (GET_Y_LPARAM(lp) < app->renderer.top_inset()) { // middle-click on a tab closes it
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
        if (GET_Y_LPARAM(lp) < app->renderer.top_inset()) return 0;
        if (mouse_selects(*app, wp)) { // copy what is selected, else paste
            app->swallow_rbutton_up = true;
            if (app->sel.active)
                copy_selection(*app, false);
            else
                paste(*app);
            return 0;
        }
        forward_button(*app, 3, true, lp);
        return 0;
    case WM_RBUTTONUP:
        if (app->swallow_rbutton_up) {
            app->swallow_rbutton_up = false;
            return 0;
        }
        if (GET_Y_LPARAM(lp) < app->renderer.top_inset()) {
            if (bar_hit(*app, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)).part == BarPart::New)
                show_profile_menu(*app, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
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
        app->ready = false;
        app->tabs.clear(); // ends every child
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Everything after our own program name is the child's command line, verbatim
// (`from_args`). Without one: `command` from the ini file, and failing that the
// system shell.
std::wstring child_command_line(const Config& cfg, bool& from_args) {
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

} // namespace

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
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)); // shown until the first frame
    wc.lpszClassName = L"FarTermWindow";
    if (!RegisterClassExW(&wc)) return 1;

    const DWORD style = WS_OVERLAPPEDWINDOW;
    app.hwnd = CreateWindowExW(0, wc.lpszClassName, L"farterm", style, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr,
                               nullptr, instance, &app);
    if (!app.hwnd) return 1;

    DragAcceptFiles(app.hwnd, TRUE);

    const UINT dpi = GetDpiForWindow(app.hwnd);
    if (!app.renderer.init(app.hwnd, app.cfg.font_family, app.cfg.font_pt, dpi)) {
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
    if (app.tabs.empty()) return 1;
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

    // Until now the window ignored its tabs' messages, and one may have gone by
    // (a message box about a tab that did not start runs a message loop). A tab
    // posts only one "output is waiting" at a time, so a lost one would leave it
    // silent for good: ask every tab once.
    for (const auto& s : app.tabs) {
        PostMessageW(app.hwnd, kMsgPtyData, 0, static_cast<LPARAM>(s->id));
        if (s->pty.exited()) PostMessageW(app.hwnd, kMsgChildExit, 0, static_cast<LPARAM>(s->id));
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
