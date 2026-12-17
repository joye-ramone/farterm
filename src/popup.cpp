// farterm's own menu and messages: drawn over the grid by the renderer, in the
// look of the title bar, instead of a Win32 popup menu or message box.
//
// A popup is part of the window, not a window of its own: it cannot reach past
// the window's edge, and nothing waits in a message loop of its own while it is
// up. Output keeps arriving behind it; what was chosen comes back as an action.

#include "app.h"

using Microsoft::WRL::ComPtr;

// ---- where the parts are, and how they are drawn ---------------------------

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
        for (const std::wstring& item : popup.items)
            text_w = std::max(text_w, static_cast<int>(ui_text_size(item, 0.0f).cx));
        const int box_w = std::max(text_w + 4 * u, 14 * u) + 2;
        const int box_h = count * line + 2;
        const int left = std::max(0, std::min(popup.x, w - box_w));
        const int top = std::max(0, std::min(popup.y, h - box_h));
        l.box = RECT{left, top, left + box_w, top + box_h};
        for (int i = 0; i < count; ++i)
            l.items.push_back(RECT{left + 1, top + 1 + i * line, left + box_w - 1, top + 1 + (i + 1) * line});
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
                                std::min(28 * u, max_text)});
    const int box_w = inner + 2 * pad + 2;
    const int box_h = 1 + line + gap + static_cast<int>(text.cy) + gap + line + gap + 1;
    const int left = std::max(0, (w - box_w) / 2);
    const int top = top_inset_ + std::max(0, (h - top_inset_ - box_h) / 2);
    l.box = RECT{left, top, left + box_w, top + box_h};
    l.title = RECT{left + 1, top + 1, left + box_w - 1, top + 1 + line};
    l.text = RECT{left + 1 + pad, l.title.bottom + gap, left + 1 + pad + inner, l.title.bottom + gap + text.cy};
    int x = left + (box_w - buttons_w) / 2;
    for (int i = 0; i < count; ++i) {
        l.items.push_back(RECT{x, l.text.bottom + gap, x + widths[static_cast<size_t>(i)], l.text.bottom + gap + line});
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
            const bool current = static_cast<int>(i) == popup.current;
            if (current) box(l.items[i], 0x454545);
            text(popup.items[i], l.items[i], pad, current ? 0xFFFFFF : 0xC8C8C8, false, false);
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

// Whatever the mouse or the keyboard was in the middle of is over.
static void begin_popup(App& app) {
    if (!app.ready) return; // at start: nothing is going on yet
    end_entry(app, true);
    app.sel.dragging = false;
    app.scroll_hot = false;
    if (GetCapture() == app.hwnd) ReleaseCapture(); // WM_CAPTURECHANGED lets go of what was dragged
    set_bar_state(app, BarHit{}, BarHit{});
}

void show_menu(App& app, std::vector<std::wstring> items, int x, int y, PopupAction action) {
    if (items.empty()) return;
    begin_popup(app);
    app.popup = PopupState{};
    app.popup.kind = PopupKind::Menu;
    app.popup.items = std::move(items);
    app.popup.x = x;
    app.popup.y = y;
    app.popup.current = -1; // nothing yet: the pointer or an arrow key picks
    app.popup_action = action;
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
    app.popup = PopupState{};
    app.popup_action = PopupAction::None;
    if (pressed && GetCapture() == app.hwnd) ReleaseCapture();
    invalidate_all(app);
}

// An entry or a button was picked: the popup goes, then its action runs.
static void choose(App& app, int index) {
    const PopupAction action = app.popup_action;
    close_popup(app);
    switch (action) {
    case PopupAction::OpenProfile: open_profile(app, index); break;
    case PopupAction::CloseWindow:
        if (index == 0) DestroyWindow(app.hwnd);
        break;
    case PopupAction::None: break;
    }
}

void popup_key(App& app, UINT vk, bool ctrl, bool shift) {
    PopupState& p = app.popup;
    const int   count = static_cast<int>(p.items.size());
    const auto  move = [&](int to) {
        p.current = (to % count + count) % count;
        invalidate_all(app);
    };

    if (p.kind == PopupKind::Menu) {
        switch (vk) {
        case VK_DOWN: move(p.current + 1); break;
        case VK_UP: move(p.current < 0 ? count - 1 : p.current - 1); break;
        case VK_HOME: move(0); break;
        case VK_END: move(count - 1); break;
        case VK_RETURN:
        case VK_SPACE:
            if (p.current >= 0) choose(app, p.current);
            break;
        case VK_ESCAPE: close_popup(app); break;
        default: break;
        }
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
            if (!PtInRect(&l.box, pt)) {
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
