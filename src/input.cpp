// Keyboard and mouse: keys to the application in Win32 Input Mode, farterm's
// own shortcuts, selection and the clipboard, mouse reports, the wheel, dropped files.

#include "app.h"
#include "paste.h"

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

static void append_utf16(std::wstring& out, uint32_t cp) {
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
static std::wstring selection_text(App& app) {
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

static DWORD control_key_state() {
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

static void append_key(std::string& out, UINT vk, UINT scan, wchar_t ch, bool down, DWORD state, UINT repeat) {
    char      buf[64];
    const int n = std::snprintf(buf, sizeof(buf), "\x1b[%u;%u;%u;%u;%lu;%u_", vk, scan, static_cast<unsigned>(ch),
                                down ? 1u : 0u, state, repeat);
    if (n > 0) out.append(buf, static_cast<size_t>(n));
}

static void send_key(App& app, UINT vk, UINT scan, wchar_t ch, bool down, DWORD state, UINT repeat) {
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
// every character as a Ctrl+Shift combination. A program that asked for it gets
// the text between two marks, and knows that the line ends in it are not Enter.
static void send_paste(Session& s, const std::wstring& clipboard) {
    const bool         block = s.term.takes_blocks();
    const std::wstring text = block ? L"\x1b[200~" + paste_block(clipboard) + L"\x1b[201~" : clipboard;
    const DWORD        state = control_key_state() & (NUMLOCK_ON | SCROLLLOCK_ON | CAPSLOCK_ON);
    std::string        out;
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
    s.term.scroll_to_bottom();
    s.pty.write(out.data(), out.size());
}

// A shell runs every pasted line as it comes, so several are asked about first.
// Not where a full-screen program has the tab (it took the mouse or the other
// screen: Far, an editor), nor where the program takes the text as one block.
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

    Session&  s = cur(app);
    const int lines = paste_lines(text);
    if (!app.cfg.confirm_paste || lines < 2 || s.term.mouse_reporting() || s.term.alt_screen() || s.term.takes_blocks())
        return send_paste(s, text);
    app.paste_text = std::move(text);
    app.paste_to = s.id;
    show_message(app, L"Paste " + std::to_wstring(lines) + L" lines?",
                 paste_preview(app.paste_text, 6, 60) + L"\n\nEach line is run as it is pasted.", {L"Paste", L"Cancel"}, false,
                 PopupAction::Paste);
}

void paste_answered(App& app, bool yes) {
    const std::wstring text = std::move(app.paste_text);
    app.paste_text.clear();
    if (Session* s = find_session(app, app.paste_to); s && yes) send_paste(*s, text); // it may have ended meanwhile
}

static bool is_modifier_key(UINT vk) {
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

    // Ctrl+Shift+F1: the list of keys, whatever else is on the screen.
    if (down && ctrl && shift && !alt && vk == VK_F1 && !app.box) {
        app.swallow_up_vk = vk;
        if (!held) toggle_keys(app);
        return;
    }

    // A menu or a message is up: the keys are its own.
    if (app.popup.kind != PopupKind::None) {
        if (down) {
            app.swallow_up_vk = vk; // the popup may go with this key; its release is not the application's
            popup_key(app, vk, ctrl, shift, chars, count);
            return;
        }
        // The application saw Ctrl and Shift go down for the shortcut that
        // opened the popup: it has to see them come up again.
        if (!is_modifier_key(vk)) return;
    }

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

    // Alt+Shift+Enter: full screen and back. (Alt+Enter is Far's.)
    if (down && alt && shift && !ctrl && vk == VK_RETURN && !app.box) {
        app.swallow_up_vk = vk;
        if (!held) toggle_fullscreen(app);
        return;
    }

    // The terminal's other shortcuts, all on Ctrl+Shift. A box has no tabs: there
    // the keys for them are the program's.
    if (down && ctrl && shift && !alt &&
        !(app.box && (vk == 'T' || vk == 'R' || vk == VK_NEXT || vk == VK_PRIOR)) &&
        (vk == 'T' || vk == 'W' || vk == 'C' || vk == 'V' || vk == 'F' || vk == 'R' || vk == VK_NEXT ||
         vk == VK_PRIOR)) {
        app.swallow_up_vk = vk;
        if (held) return;
        const int count_tabs = static_cast<int>(app.tabs.size());
        switch (vk) {
        case 'T': show_profile_menu(app, true); break;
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

    if (s.ended && down && (vk == VK_RETURN || vk == VK_ESCAPE)) { // nobody else is there for them
        app.swallow_up_vk = vk;
        if (!held) close_tab(app, app.active); // may close the window
        return;
    }

    // Shift+PgUp/PgDn page through history, and only while the application is
    // not full-screen (no mouse reporting, no alternate screen). Far enables
    // mouse input, so it receives these keys too - unless its plugin said the
    // panels are off and the history continues the screen. Then the keys page
    // without Shift as well: Far has no use for them with no panel to move in.
    // PgDn at the end of the output is still Far's.
    if (down && (vk == VK_PRIOR || vk == VK_NEXT) && !ctrl && !alt && !s.term.history_hidden()) {
        const bool far_output = s.term.scrolls_history();
        const bool plain = far_output && !shift && (vk == VK_PRIOR || s.term.scroll_offset() > 0);
        if (plain || (shift && (far_output || !s.term.mouse_reporting()))) {
            const int page = std::max(1, s.term.rows() - 1);
            app.swallow_up_vk = vk;
            s.term.scroll_lines(vk == VK_PRIOR ? page : -page);
            redraw_if_dirty(app);
            return;
        }
    }

    wchar_t ch;
    if (down) {
        if (app.swallow_up_vk == vk) app.swallow_up_vk = 0; // a held PgDn reached the end: this one and its release are the application's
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

static VTermModifier mouse_modifiers() {
    int mods = VTERM_MOD_NONE;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= VTERM_MOD_SHIFT;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= VTERM_MOD_ALT;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= VTERM_MOD_CTRL;
    return static_cast<VTermModifier>(mods);
}

// The cell under a point of the client area (the nearest one, outside the grid).
static void cell_at(App& app, int x, int y, int& row, int& col) {
    const Terminal& term = cur(app).term;
    const POINT     origin = app.renderer.grid_origin(term.cols(), term.rows());
    col = std::clamp((x - static_cast<int>(origin.x)) / app.renderer.cell_width(), 0, term.cols() - 1);
    row = std::clamp((y - static_cast<int>(origin.y)) / app.renderer.cell_height(), 0, term.rows() - 1);
}

// Updates the terminal's idea of where the pointer is. Returns false if the
// pointer is still in the same cell.
static bool track_mouse(App& app, int x, int y) {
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

static void scroll_view_to(App& app, int offset) {
    cur(app).term.scroll_to(offset);
    redraw_if_dirty(app);
}

void on_lbutton_down(App& app, WPARAM wp, LPARAM lp, bool double_click) {
    const int x = GET_X_LPARAM(lp);
    const int y = GET_Y_LPARAM(lp);
    if (app.renderer.in_bar(x, y)) {
        if (app.renderer.bar_over()) return; // the box being typed in, alone on a full screen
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
    BarHit hot = app.renderer.in_bar(x, y) ? bar_hit(app, x, y) : BarHit{};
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
        const BarHit hit = app.renderer.in_bar(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))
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

void on_mouse_wheel(App& app, WPARAM wp, LPARAM lp) {
    app.wheel_accum += GET_WHEEL_DELTA_WPARAM(wp);
    const int notches = app.wheel_accum / WHEEL_DELTA;
    if (notches == 0) return;
    app.wheel_accum -= notches * WHEEL_DELTA;

    if (app.popup.kind != PopupKind::None) {
        popup_wheel(app, notches, (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) != 0);
        return;
    }

    if ((GET_KEYSTATE_WPARAM(wp) & (MK_CONTROL | MK_SHIFT)) == (MK_CONTROL | MK_SHIFT)) { // down: the next tab
        const int count = static_cast<int>(app.tabs.size());
        if (count > 0) switch_tab(app, ((app.active - notches) % count + count) % count);
        return;
    }
    if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) {
        zoom(app, notches);
        return;
    }

    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; // wheel coordinates are screen-relative
    ScreenToClient(app.hwnd, &pt);
    if (app.renderer.in_bar(pt.x, pt.y)) { // over the bar: through the tabs that do not fit
        app.tab_first = app.renderer
                            .bar_layout(static_cast<int>(app.tabs.size()), std::max(0, app.tab_first - notches),
                                        app.entry == Entry::Find)
                            .first;
        invalidate_bar(app);
        return;
    }

    // Over the scrollbar the wheel is history's even when the application has the mouse.
    Session& s = cur(app);
    // A full-screen program that does not take the mouse - a pager, an editor
    // without mouse support - has no history to scroll here: the wheel is its
    // arrow keys, as in other terminals.
    if (s.term.alt_screen() && !s.term.mouse_reporting()) {
        const UINT  vk = notches > 0 ? VK_UP : VK_DOWN;
        const UINT  scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        const DWORD state = control_key_state() | ENHANCED_KEY;
        std::string keys;
        for (int i = 0; i < std::abs(notches) * kWheelLines; ++i) {
            append_key(keys, vk, scan, L'\0', true, state, 1);
            append_key(keys, vk, scan, L'\0', false, state, 1);
        }
        s.pty.write(keys.data(), keys.size());
        return;
    }
    if (!s.term.mouse_reporting() || s.term.scrolls_history() ||
        (app.renderer.in_scrollbar(pt.x, pt.y) && shown_history(s) > 0)) {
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
