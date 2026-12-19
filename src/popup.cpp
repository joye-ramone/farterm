// farterm's own menu and messages: drawn over the grid by the renderer, in the
// look of the title bar, instead of a Win32 popup menu or message box.
//
// A popup is part of the window, not a window of its own: it cannot reach past
// the window's edge, and nothing waits in a message loop of its own while it is
// up. Output keeps arriving behind it; what was chosen comes back as an action.

#include "app.h"
#include "version.h"

using Microsoft::WRL::ComPtr;

// ---- where the parts are, and how they are drawn ---------------------------

constexpr int kNumberChars = 3; // a menu's entries start with their number, this wide

ComPtr<IDWriteTextLayout> Renderer::ui_text(const std::wstring& text, float width, float height, bool wrap,
                                            bool centred) const {
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), bar_format_.Get(),
                                         width > 0.0f ? width : 100000.0f, height, &layout)))
        return nullptr;
    if (wrap) { // the bar's format is one line, centred in its height and cut with an ellipsis
        const DWRITE_TRIMMING none{DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0};
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK); // a long path has no place to break
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        layout->SetTrimming(&none, nullptr);
    }
    if (centred) layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    return layout;
}

// A wrap width of 0 measures one line.
SIZE Renderer::ui_text_size(const std::wstring& text, float wrap_width) const {
    const ComPtr<IDWriteTextLayout> layout = ui_text(text, wrap_width, 100000.0f, wrap_width > 0.0f, false);
    DWRITE_TEXT_METRICS             metrics{};
    if (!layout || FAILED(layout->GetMetrics(&metrics))) return SIZE{0, 0};
    return SIZE{static_cast<LONG>(std::ceil(metrics.widthIncludingTrailingWhitespace)),
                static_cast<LONG>(std::ceil(metrics.height))};
}

PopupLayout Renderer::popup_layout(const PopupState& popup) const {
    PopupLayout l;
    const int   u = bar_cell_w_;     // one character of the bar's font
    const int   line = bar_height(); // an entry, a button, the title strip
    const int   w = static_cast<int>(width_);
    const int   h = static_cast<int>(height_);
    const int   count = static_cast<int>(popup.items.size());

    if (popup.kind == PopupKind::Menu) {
        int text_w = 0;
        for (const std::wstring& item : popup.items) { // a tab (before a key) is as wide as three characters
            const bool key = item.find(L'\t') != std::wstring::npos;
            std::wstring text = item;
            if (key) text.replace(text.find(L'\t'), 1, 3, L' ');
            text_w = std::max(text_w, static_cast<int>(ui_text_size(text, 0.0f).cx));
        }
        text_w += kNumberChars * u;
        if (!popup.note.empty()) text_w = std::max(text_w, static_cast<int>(ui_text_size(popup.note, 0.0f).cx));
        const bool parts = popup.split > 0 || !popup.note.empty();
        const int  gap = parts ? line / 3 : 0; // holds the line between the two parts
        const int  list = popup.split > 0 ? popup.split : count; // these scroll if the window is too low for them all
        const int  below = count - list + (popup.note.empty() ? 0 : 1);
        l.visible = std::clamp((h - top_inset_ - gap - 2) / line - below, 1, list);
        l.first = std::clamp(popup.first, 0, list - l.visible);
        const int box_w = std::max(text_w + 4 * u, 14 * u) + 2;
        const int box_h = (l.visible + below) * line + gap + 2;
        const int x = popup.centred ? (w - box_w) / 2 : std::min(popup.x, w - box_w);
        const int y = popup.centred ? top_inset_ + (h - top_inset_ - box_h) / 2 : std::min(popup.y, h - box_h);
        const int left = std::max(0, x);
        const int top = std::max(0, y);
        l.box = RECT{left, top, left + box_w, top + box_h};
        const auto row = [&](int n) { // the n-th line of the box
            const int row_top = top + 1 + n * line + (n >= l.visible ? gap : 0);
            return RECT{left + 1, row_top, left + box_w - 1, row_top + line};
        };
        for (int i = 0; i < count; ++i)
            l.items.push_back(i >= list                                        ? row(l.visible + i - list)
                              : i < l.first || i >= l.first + l.visible ? RECT{}
                                                                               : row(i - l.first));
        if (!popup.note.empty()) l.text = row(l.visible + below - 1);
        if (parts) l.line_y = top + 1 + l.visible * line + gap / 2;
        return l;
    }
    if (popup.kind != PopupKind::Message) return l;

    const int  pad = 2 * u;
    const int  gap = line / 2;
    const int  max_text = std::max(10 * u, std::min(64 * u, w - 2 * pad - 4 * u));
    const SIZE text = ui_text_size(popup.text, static_cast<float>(max_text));
    std::vector<int> widths;
    int              buttons_w = (count - 1) * u;
    for (const std::wstring& item : popup.items) {
        widths.push_back(std::max(static_cast<int>(ui_text_size(item, 0.0f).cx) + 4 * u, 10 * u));
        buttons_w += widths.back();
    }
    const int inner = std::max({static_cast<int>(text.cx), buttons_w, static_cast<int>(ui_text_size(popup.title, 0.0f).cx),
                                std::min((popup.input ? 44 : 28) * u, max_text)});
    const int box_w = inner + 2 * pad + 2;
    const int box_h = 1 + line + gap + static_cast<int>(text.cy) + gap + (popup.input ? line + gap : 0) + line + gap + 1;
    const int left = std::max(0, (w - box_w) / 2);
    const int top = top_inset_ + std::max(0, (h - top_inset_ - box_h) / 2);
    l.box = RECT{left, top, left + box_w, top + box_h};
    l.title = RECT{left + 1, top + 1, left + box_w - 1, top + 1 + line};
    l.text = RECT{left + 1 + pad, l.title.bottom + gap, left + 1 + pad + inner, l.title.bottom + gap + text.cy};
    int buttons_y = l.text.bottom + gap;
    if (popup.input) {
        l.input = RECT{l.text.left, buttons_y, l.text.right, buttons_y + line};
        buttons_y += line + gap;
    }
    int x = left + (box_w - buttons_w) / 2;
    for (int i = 0; i < count; ++i) {
        l.items.push_back(RECT{x, buttons_y, x + widths[static_cast<size_t>(i)], buttons_y + line});
        x += widths[static_cast<size_t>(i)] + u;
    }
    return l;
}

void Renderer::draw_popup(const PopupState& popup) {
    const PopupLayout l = popup_layout(popup);
    const float       pad = static_cast<float>(2 * bar_cell_w_);

    const auto box = [&](const RECT& r, uint32_t rgb) {
        fill(static_cast<float>(r.left), static_cast<float>(r.top), static_cast<float>(r.right - r.left),
             static_cast<float>(r.bottom - r.top), rgb);
    };
    const auto outline = [&](const RECT& r, uint32_t rgb) {
        box(RECT{r.left, r.top, r.right, r.top + 1}, rgb);
        box(RECT{r.left, r.bottom - 1, r.right, r.bottom}, rgb);
        box(RECT{r.left, r.top, r.left + 1, r.bottom}, rgb);
        box(RECT{r.right - 1, r.top, r.right, r.bottom}, rgb);
    };
    const auto text = [&](const std::wstring& s, const RECT& r, float inset, uint32_t rgb, bool wrap, bool centred) {
        const float                     w = static_cast<float>(r.right - r.left) - 2.0f * inset;
        const float                     h = static_cast<float>(r.bottom - r.top);
        const ComPtr<IDWriteTextLayout> layout = w > 0.0f ? ui_text(s, w, h, wrap, centred) : nullptr;
        if (!layout) return;
        brush_->SetColor(color(rgb));
        target_->DrawTextLayout(D2D1::Point2F(static_cast<float>(r.left) + inset, static_cast<float>(r.top)),
                                layout.Get(), brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };

    if (popup.kind == PopupKind::Menu) {
        box(l.box, 0x2B2B2B);
        for (size_t i = 0; i < l.items.size(); ++i) {
            if (l.items[i].bottom == 0) continue; // scrolled out
            const bool current = static_cast<int>(i) == popup.current;
            if (current) box(l.items[i], 0x454545);
            const std::wstring& item = popup.items[i];
            const size_t        tab = item.find(L'\t');
            RECT                name = l.items[i];
            if (i < 10) text(std::to_wstring((i + 1) % 10), name, pad, current ? 0xC8C8C8 : 0x8C8C8C, false, false); // the key that picks it
            name.left += kNumberChars * bar_cell_w_;
            text(item.substr(0, tab), name, pad, current ? 0xFFFFFF : 0xC8C8C8, false, false);
            if (tab != std::wstring::npos) {
                const std::wstring key = item.substr(tab + 1);
                RECT               right = l.items[i];
                right.left = right.right - static_cast<LONG>(2.0f * pad) - ui_text_size(key, 0.0f).cx;
                text(key, right, pad, 0x8C8C8C, false, false);
            }
        }
        if (l.line_y) box(RECT{l.box.left + 1, l.line_y, l.box.right - 1, l.line_y + 1}, 0x454545);
        if (!popup.note.empty()) text(popup.note, l.text, pad, 0x8C8C8C, false, false);
        const int list = popup.split > 0 ? popup.split : static_cast<int>(l.items.size());
        if (l.visible < list) { // how far down the list this is
            const int track = l.visible * bar_height();
            const int height = std::max(bar_cell_w_, track * l.visible / list);
            const int y = l.box.top + 1 + (track - height) * l.first / (list - l.visible);
            box(RECT{l.box.right - 5, y, l.box.right - 2, y + height}, 0x787878);
        }
        outline(l.box, 0x5A5A5A);
        return;
    }

    // A message: what is under it goes dark, so it is plain that the window waits for an answer.
    brush_->SetColor(D2D1::ColorF(0x000000, 0.45f));
    target_->FillRectangle(D2D1::RectF(0.0f, static_cast<float>(top_inset_), static_cast<float>(width_),
                                       static_cast<float>(height_)),
                           brush_.Get());
    box(l.box, 0x2B2B2B);
    box(l.title, 0x202020);
    text(popup.title, l.title, pad, 0xFFFFFF, false, false);
    // The line under the title is red when the message reports a failure.
    box(RECT{l.title.left, l.title.bottom - (popup.error ? 2 : 1), l.title.right, l.title.bottom},
        popup.error ? 0xC42B1C : 0x101010);
    text(popup.text, l.text, 0.0f, 0xD8D8D8, true, false);
    if (popup.input) {
        box(l.input, 0x101010);
        const float x = static_cast<float>(l.input.left + bar_cell_w_);
        const float y = static_cast<float>(l.input.top);
        const float w = static_cast<float>(l.input.right - l.input.left - 2 * bar_cell_w_);
        const float h = static_cast<float>(l.input.bottom - l.input.top);
        if (popup.fresh) fill(x, y + 4.0f, std::min(w, static_cast<float>(ui_text_size(popup.value, 0.0f).cx)), h - 8.0f, 0x264F78);
        draw_entry(popup.value, x, y, w, h, 0xFFFFFF);
        outline(l.input, 0x787878);
    }
    for (size_t i = 0; i < l.items.size(); ++i) {
        const int  index = static_cast<int>(i);
        const bool hot = index == popup.hot;
        box(l.items[i], hot && popup.pressed ? 0x606060 : (hot ? 0x4A4A4A : 0x363636));
        outline(l.items[i], index == popup.current ? 0xC0C0C0 : 0x5A5A5A); // the button Enter presses
        text(popup.items[i], l.items[i], 0.0f, 0xF0F0F0, false, true);
    }
    outline(l.box, 0x5A5A5A);
}

// ---- showing one, and what the keys and the mouse do to it -----------------

static void choose(App& app, int index);
static void show_current(App& app);

// Whatever the mouse or the keyboard was in the middle of is over.
static void begin_popup(App& app) {
    if (app.popup_action == PopupAction::Font) close_popup(app); // the font that was only looked at goes
    if (!app.ready) return; // at start: nothing is going on yet
    end_entry(app, true);
    app.sel.dragging = false;
    app.scroll_hot = false;
    if (GetCapture() == app.hwnd) ReleaseCapture(); // WM_CAPTURECHANGED lets go of what was dragged
    set_bar_state(app, BarHit{}, BarHit{});
}

// Scrolls a menu so that the entry the keyboard is on is in view.
static void show_current(App& app) {
    PopupState&       p = app.popup;
    const PopupLayout l = app.renderer.popup_layout(p);
    const int         list = p.split > 0 ? p.split : static_cast<int>(p.items.size());
    p.first = l.first;
    if (p.current >= 0 && p.current < list) p.first = std::clamp(p.first, p.current - l.visible + 1, p.current);
}

// `menu` says what is in it, where it goes and which entry is lit at first.
void show_menu(App& app, PopupState menu, PopupAction action) {
    if (menu.items.empty()) return;
    begin_popup(app);
    app.popup = std::move(menu);
    app.popup.kind = PopupKind::Menu;
    app.popup_action = action;
    GetCursorPos(&app.popup.pointer);
    show_current(app);
    invalidate_all(app);
}

// The first button is the one Enter presses; Esc stands for the last one.
void show_message(App& app, const std::wstring& title, const std::wstring& text, std::vector<std::wstring> buttons,
                  bool error, PopupAction action) {
    if (buttons.empty()) return;
    begin_popup(app);
    app.popup = PopupState{};
    app.popup.kind = PopupKind::Message;
    app.popup.title = title;
    app.popup.text = text;
    app.popup.items = std::move(buttons);
    app.popup.error = error;
    app.popup_action = action;
    invalidate_all(app);
}

// A program could not be started. Several of them (the tabs opened at start)
// are listed in one message.
void show_start_error(App& app, const std::wstring& command) {
    static const wchar_t* const kTitle = L"Could not start";
    if (app.popup.kind == PopupKind::Message && app.popup.error && app.popup.title == kTitle) {
        app.popup.text += L"\n\n" + command;
        invalidate_all(app);
        return;
    }
    show_message(app, kTitle, command, {L"OK"}, true, PopupAction::None);
}

void close_popup(App& app) {
    if (app.popup.kind == PopupKind::None) return;
    const bool pressed = app.popup.pressed;
    const bool font = app.popup_action == PopupAction::Font;
    app.popup = PopupState{};
    app.popup_action = PopupAction::None;
    if (font) change_font(app, app.font_family_before, app.font_pt_before); // the same, if one was picked
    if (pressed && GetCapture() == app.hwnd) ReleaseCapture();
    invalidate_all(app);
}

// Every key farterm keeps for itself, under its version. Ctrl+Shift+F1 or the menu of "+" shows them,
// whatever is on the screen; Ctrl+Shift+F1 again, or any key a message takes, puts them away.
void toggle_keys(App& app) {
    static constexpr struct {
        const wchar_t* keys;
        const wchar_t* what; // null: a heading
    } kList[] = {
        {L"Ctrl+Shift+T", L"profiles and settings"},
        {L"Ctrl+Shift+W", L"close the tab"},
        {L"Ctrl+Shift+PgDn / PgUp", L"next / previous tab"},
        {L"Ctrl+Shift+Wheel", L"the same"},
        {L"Ctrl+Shift+R", L"name the tab"},
        {L"Ctrl+Shift+F", L"search"},
        {L"Ctrl+Shift+C / V", L"copy / paste"},
        {L"Shift+PgUp / PgDn", L"page through history"},
        {L"Ctrl+Wheel", L"font size"},
        {L"Alt+Shift+Enter", L"full screen and back"},
        {L"Ctrl+Shift+F1", L"this list"},
        {L"\nIn Far", nullptr},
        {L"PgUp / PgDn", L"page through history, panels off"},
        {L"F3", L"show the picture under the cursor"},
        {L"\nIn Far, while a picture is shown", nullptr},
        {L"PgDn / PgUp", L"next / previous picture"},
        {L"Home / End", L"first / last picture"},
        {L"+  -  *  /", L"closer, farther, fit, real size"},
        {L"Arrows", L"move a picture seen close"},
        {L"Ins / Del", L"mark the file / take the mark off"},
        {L"B", L"what is behind it"},
        {L"Esc", L"back to the panels"},
    };
    if (app.popup_action == PopupAction::Keys) return choose(app, 0);
    if (app.popup.kind == PopupKind::Message) return; // it waits for an answer, or has something to say
    std::wstring text;
    for (const auto& line : kList) {
        std::wstring keys = line.keys;
        if (line.what) {
            keys.resize(std::max<size_t>(keys.size(), 24), L' ');
            keys += line.what;
        }
        text += (text.empty() ? L"" : L"\n") + keys;
    }
    show_message(app, L"Keys - farterm " FARTERM_VERSION_TEXT, text, {L"OK"}, false, PopupAction::Keys);
}

// ---- the fonts -------------------------------------------------------------
// The window takes on the font the keyboard is on while the list is up. One that
// is picked stays and goes into the settings; otherwise the old one comes back.

static std::wstring font_note(const App& app) {
    wchar_t note[80];
    std::swprintf(note, 80, L"%g pt    Left / Right, Ctrl+Wheel: size", static_cast<double>(app.renderer.font_pt()));
    return note;
}

void show_font_menu(App& app) {
    const std::wstring& used = app.renderer.font_used();
    PopupState          menu;
    menu.items = app.renderer.monospace_fonts();
    const auto same = [&](const std::wstring& name) { return _wcsicmp(name.c_str(), used.c_str()) == 0; };
    auto       at = std::find_if(menu.items.begin(), menu.items.end(), same);
    if (at == menu.items.end()) at = menu.items.insert(menu.items.begin(), used); // named in the file, whatever it is
    menu.current = static_cast<int>(at - menu.items.begin());
    menu.centred = true;
    menu.note = font_note(app);
    app.font_family_before = app.renderer.font_family();
    app.font_pt_before = app.renderer.font_pt();
    show_menu(app, std::move(menu), PopupAction::Font);
}

static void try_font(App& app, int index, int steps) {
    const std::wstring family = index >= 0 ? app.popup.items[static_cast<size_t>(index)] : app.renderer.font_family();
    const float        pt = std::clamp(app.renderer.font_pt() + static_cast<float>(steps), kMinFontPt, kMaxFontPt);
    if (family != app.renderer.font_family() || pt != app.renderer.font_pt()) change_font(app, family, pt);
    app.popup.note = font_note(app);
    show_current(app); // the window has another size now
    invalidate_all(app);
}

// The wheel over a menu or a message.
void popup_wheel(App& app, int notches, bool ctrl) {
    if (app.popup_action == PopupAction::Font && ctrl) return try_font(app, -1, notches);
    if (app.popup.kind != PopupKind::Menu) return;
    app.popup.first = app.renderer.popup_layout(app.popup).first - notches;
    app.popup.first = app.renderer.popup_layout(app.popup).first; // not past an end
    invalidate_all(app);
}

// An entry or a button was picked: the popup goes, then its action runs.
static void choose(App& app, int index) {
    const PopupAction action = app.popup_action;
    if (action == PopupAction::SaveProfile && index == 0 && !check_profile_name(app)) return; // it says why not
    const std::wstring value = app.popup.value;
    if (action == PopupAction::Font) {
        try_font(app, index, 0);
        app.font_family_before = app.renderer.font_family();
        app.font_pt_before = app.renderer.font_pt();
    }
    close_popup(app);
    switch (action) {
    case PopupAction::Font: keep_font(app); break;
    case PopupAction::SaveProfile:
        if (index == 0) save_tab_profile(app, value);
        break;
    case PopupAction::Paste: paste_answered(app, index == 0); break;
    case PopupAction::OpenProfile: choose_profile_menu(app, index); break;
    case PopupAction::CloseWindow:
        if (index == 0) DestroyWindow(app.hwnd);
        break;
    case PopupAction::UpdateCheck: update_check_answered(app, index == 0); break;
    case PopupAction::UpdateOffer:
        if (index == 0) update_accepted(app, false);
        break;
    case PopupAction::UpdateWait:
    case PopupAction::Keys:
    case PopupAction::None: break;
    }
    // Still nothing in the window: back to the menu.
    if (window_empty(app) && app.popup.kind == PopupKind::None) show_profile_menu(app, true);
}

// Typing into a message's field.
void popup_char(App& app, wchar_t ch) {
    PopupState& p = app.popup;
    if (!p.input || ch < 0x20 || ch == 0x7F) return;
    if (p.fresh) p.value.clear();
    p.fresh = false;
    if (p.value.size() < 64) p.value += ch;
    invalidate_all(app);
}

void popup_key(App& app, UINT vk, bool ctrl, bool shift, const wchar_t* chars, int char_count) {
    PopupState& p = app.popup;
    const int   count = static_cast<int>(p.items.size());
    const auto  move = [&](int to) {
        p.current = (to % count + count) % count;
        if (p.kind == PopupKind::Menu) show_current(app);
        if (app.popup_action == PopupAction::Font) try_font(app, p.current, 0);
        invalidate_all(app);
    };

    if (p.kind == PopupKind::Menu) {
        // 1 to 9, then 0: the first ten entries, at once. Whatever is held with
        // it: the keys that opened the menu may still be down.
        const int digit = vk >= '0' && vk <= '9' ? static_cast<int>(vk - '0')
                          : vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9 ? static_cast<int>(vk - VK_NUMPAD0)
                                                                 : -1;
        if (digit >= 0) {
            const int index = (digit + 9) % 10;
            if (index < count) choose(app, index);
            return;
        }
        switch (vk) {
        case VK_DOWN: move(p.current + 1); break;
        case VK_UP: move(p.current < 0 ? count - 1 : p.current - 1); break;
        case VK_HOME: move(0); break;
        case VK_END: move(count - 1); break;
        case VK_LEFT:
        case VK_RIGHT:
            if (app.popup_action == PopupAction::Font) try_font(app, -1, vk == VK_LEFT ? -1 : 1);
            break;
        case VK_RETURN:
        case VK_SPACE:
            if (p.current >= 0) choose(app, p.current);
            break;
        case VK_ESCAPE:
            if (app.popup_action == PopupAction::Font) {
                close_popup(app);
                if (window_empty(app)) show_profile_menu(app, true);
            } else if (window_empty(app))
                DestroyWindow(app.hwnd); // there is nothing to go back to
            else
                close_popup(app);
            break;
        default: break;
        }
        return;
    }

    if (p.input) {
        switch (vk) {
        case VK_TAB: move(p.current + (shift ? -1 : 1)); return;
        case VK_RETURN: choose(app, p.current); return;
        case VK_ESCAPE: choose(app, count - 1); return;
        case VK_BACK:
            if (p.fresh) p.value.clear();
            if (!p.value.empty()) {
                p.value.pop_back();
                if (!p.value.empty() && p.value.back() >= 0xD800 && p.value.back() < 0xDC00) p.value.pop_back();
            }
            p.fresh = false;
            invalidate_all(app);
            return;
        case VK_LEFT:
        case VK_RIGHT:
        case VK_HOME:
        case VK_END: // there is no moving about in it: what is there is kept, to go on from its end
            p.fresh = false;
            invalidate_all(app);
            return;
        default: break;
        }
        if (ctrl && vk == 'V' && char_count <= 1) {
            for (const wchar_t ch : clipboard_line(app.hwnd)) popup_char(app, ch);
            return;
        }
        for (int i = 0; i < char_count; ++i) popup_char(app, chars[i]);
        return;
    }

    // Ctrl+C or Ctrl+Insert copies what the message says: its title, an empty
    // line, its text. The message stays.
    if (ctrl) {
        if (vk == 'C' || vk == VK_INSERT) {
            std::wstring copy = p.title + L"\n\n" + p.text;
            for (size_t at = 0; (at = copy.find(L'\n', at)) != std::wstring::npos; at += 2) copy.insert(at, 1, L'\r');
            set_clipboard(app.hwnd, copy);
        }
        return; // with Ctrl held a letter is not a button's letter
    }

    switch (vk) {
    case VK_RIGHT:
    case VK_DOWN: move(p.current + 1); break;
    case VK_LEFT:
    case VK_UP: move(p.current - 1); break;
    case VK_TAB: move(p.current + (shift ? -1 : 1)); break;
    case VK_RETURN:
    case VK_SPACE: choose(app, p.current); break;
    case VK_ESCAPE: choose(app, count - 1); break;
    default:
        // The first letter of a button presses it. By key, not by character: it
        // works in any keyboard layout.
        if (vk >= 'A' && vk <= 'Z')
            for (int i = 0; i < count; ++i)
                if (!p.items[static_cast<size_t>(i)].empty() && towupper(p.items[static_cast<size_t>(i)][0]) == vk) {
                    choose(app, i);
                    break;
                }
        break;
    }
}

void popup_mouse(App& app, UINT msg, WPARAM, LPARAM lp) {
    PopupState&       p = app.popup;
    const POINT       pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    const PopupLayout l = app.renderer.popup_layout(p);
    const bool        menu = p.kind == PopupKind::Menu;
    int               over = -1;
    for (size_t i = 0; i < l.items.size(); ++i)
        if (PtInRect(&l.items[i], pt)) over = static_cast<int>(i);

    switch (msg) {
    case WM_MOUSEMOVE:
        if (!app.tracking_client) { // to hear when the pointer leaves the window
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, app.hwnd, 0};
            app.tracking_client = TrackMouseEvent(&track) != FALSE;
        }
        if (menu) {
            POINT on_screen = pt;
            ClientToScreen(app.hwnd, &on_screen);
            if (on_screen.x == p.pointer.x && on_screen.y == p.pointer.y) break; // the window moved, not the pointer
            p.pointer = on_screen;
            if (over >= 0 && over != p.current) {
                p.current = over;
                invalidate_all(app);
            }
        } else if (over != p.hot) {
            p.hot = over;
            invalidate_all(app);
        }
        break;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK: {
        const bool left = msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK;
        if (menu) {
            // A click anywhere else puts the menu away, and is not a click on what is there.
            // With nothing else in the window the menu stays.
            if (!PtInRect(&l.box, pt) && !window_empty(app)) {
                (left ? app.swallow_lbutton_up : app.swallow_rbutton_up) = true;
                close_popup(app);
            }
        } else if (left && over >= 0) {
            p.current = over;
            p.hot = over;
            p.pressed = true;
            SetCapture(app.hwnd);
            invalidate_all(app);
        }
        break;
    }

    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        if (menu) {
            if (over >= 0) choose(app, over);
        } else if (msg == WM_LBUTTONUP && p.pressed) { // a button acts if the pointer is still on it
            const int button = p.current;
            p.pressed = false;
            ReleaseCapture();
            invalidate_all(app);
            if (over == button) choose(app, button);
        }
        break;

    default: break; // the middle button does nothing here
    }
}

// The pointer left the window, or something else took the mouse.
void popup_pointer_left(App& app) {
    if (app.popup.kind != PopupKind::Message || (app.popup.hot < 0 && !app.popup.pressed)) return;
    app.popup.hot = -1;
    app.popup.pressed = false;
    invalidate_all(app);
}
