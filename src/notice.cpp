// The notice: a line of text with a button and a cross, in the top right corner of
// the grid. It says something nobody has asked for, so it is never in the way: the
// keyboard is not its own, and the tab goes on beside it. It stays until it is clicked.

#include "app.h"

using Microsoft::WRL::ComPtr;

NoticeLayout Renderer::notice_layout(const Notice& notice) const {
    NoticeLayout l;
    if (notice.text.empty()) return l;
    const int u = bar_cell_w_; // one character of the bar's font
    const int line = bar_height();
    const int edge = line / 5;
    const int button_w = notice.button.empty() ? 0 : static_cast<int>(ui_text_size(notice.button, 0.0f).cx) + 3 * u;
    const int rest = 3 * u + (button_w ? button_w + u / 2 : 0) + line + 2 * edge; // everything but the text
    const int right = static_cast<int>(width_) - scrollbar_width() - u;
    const int text_w = std::clamp(static_cast<int>(ui_text_size(notice.text, 0.0f).cx) + 1, 0, std::max(0, right - u - rest));
    const int top = bar_px() + u;

    l.box = RECT{right - text_w - rest, top, right, top + line + 2 * edge};
    l.close = RECT{right - edge - line, top + edge, right - edge, top + edge + line};
    l.button = l.close;
    if (button_w) {
        l.button.right = l.close.left - u / 2;
        l.button.left = l.button.right - button_w;
    } else {
        l.button.right = l.button.left; // none
    }
    l.text = RECT{l.box.left + 2 * u, l.close.top, l.box.left + 2 * u + text_w, l.close.bottom};
    return l;
}

void Renderer::draw_notice(const Notice& notice) {
    const NoticeLayout l = notice_layout(notice);
    const auto         box = [&](const RECT& r, uint32_t rgb) {
        fill(static_cast<float>(r.left), static_cast<float>(r.top), static_cast<float>(r.right - r.left),
             static_cast<float>(r.bottom - r.top), rgb);
    };
    const auto framed = [&](const RECT& r, uint32_t edge, uint32_t inside) {
        box(r, edge);
        box(RECT{r.left + 1, r.top + 1, r.right - 1, r.bottom - 1}, inside);
    };
    const auto text = [&](const std::wstring& s, const RECT& r, uint32_t rgb, bool centred) {
        const ComPtr<IDWriteTextLayout> layout =
            r.right > r.left ? ui_text(s, static_cast<float>(r.right - r.left), static_cast<float>(r.bottom - r.top), false, centred)
                             : nullptr;
        if (!layout) return;
        brush_->SetColor(color(rgb));
        target_->DrawTextLayout(D2D1::Point2F(static_cast<float>(r.left), static_cast<float>(r.top)), layout.Get(), brush_.Get(),
                                D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };
    const auto back = [&](NoticePart part, uint32_t plain) {
        return notice.hot != part ? plain : (notice.pressed == part ? 0x606060 : 0x4A4A4A);
    };

    framed(l.box, 0x5A5A5A, 0x2B2B2B);
    box(RECT{l.box.left, l.box.top, l.box.left + std::max(3, bar_cell_w_ / 2), l.box.bottom}, notice.error ? 0xC42B1C : 0x3FA34D);
    text(notice.text, l.text, 0xE0E0E0, false);
    if (l.button.right > l.button.left) {
        framed(l.button, 0x787878, back(NoticePart::Button, 0x363636));
        text(notice.button, l.button, 0xF0F0F0, true);
    }
    box(l.close, back(NoticePart::Close, 0x2B2B2B));
    const float size = static_cast<float>(std::max(6, (cell_h_ + 1) / 3 + 1)); // the cross of a tab
    const float x = std::floor((static_cast<float>(l.close.left + l.close.right) - size) / 2.0f);
    const float y = std::floor((static_cast<float>(l.close.top + l.close.bottom) - size) / 2.0f);
    const float stroke = static_cast<float>(std::max(1, (cell_h_ + 8) / 20));
    brush_->SetColor(color(notice.hot == NoticePart::Close ? 0xFFFFFF : 0xB0B0B0));
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target_->DrawLine(D2D1::Point2F(x + 0.5f, y + 0.5f), D2D1::Point2F(x + size - 0.5f, y + size - 0.5f), brush_.Get(), stroke);
    target_->DrawLine(D2D1::Point2F(x + size - 0.5f, y + 0.5f), D2D1::Point2F(x + 0.5f, y + size - 0.5f), brush_.Get(), stroke);
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
}

// An empty text takes the notice away.
void show_notice(App& app, const std::wstring& text, const std::wstring& button, bool error) {
    if (app.notice.pressed != NoticePart::None && GetCapture() == app.hwnd) ReleaseCapture();
    app.notice = Notice{};
    app.notice.text = text;
    app.notice.button = button;
    app.notice.error = error;
    invalidate_all(app);
}

void set_notice_state(App& app, NoticePart hot, NoticePart pressed) {
    if (app.notice.hot == hot && app.notice.pressed == pressed) return;
    app.notice.hot = hot;
    app.notice.pressed = pressed;
    const RECT box = app.renderer.notice_layout(app.notice).box;
    InvalidateRect(app.hwnd, &box, FALSE);
}

// Whether the mouse message was the notice's. A menu may lie over it, a message always does.
bool notice_mouse(App& app, UINT msg, LPARAM lp) {
    if (app.notice.text.empty() || app.popup.kind == PopupKind::Message) return false;
    const POINT        pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    const NoticeLayout l = app.renderer.notice_layout(app.notice);
    const RECT         menu = app.popup.kind == PopupKind::Menu ? app.renderer.popup_layout(app.popup).box : RECT{};
    const bool         over = PtInRect(&l.box, pt) && !PtInRect(&menu, pt);
    const bool         pressing = app.notice.pressed != NoticePart::None;
    if (!pressing && (!over || GetCapture() == app.hwnd)) { // not here, or something else is being dragged
        set_notice_state(app, NoticePart::None, NoticePart::None);
        return false;
    }
    const NoticePart part = !over                        ? NoticePart::None
                            : PtInRect(&l.button, pt) ? NoticePart::Button
                            : PtInRect(&l.close, pt)  ? NoticePart::Close
                                                      : NoticePart::Text;
    switch (msg) {
    case WM_MOUSEMOVE:
        if (!app.tracking_client) { // to hear when the pointer leaves the window
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, app.hwnd, 0};
            app.tracking_client = TrackMouseEvent(&track) != FALSE;
        }
        if (app.popup.kind == PopupKind::None) set_bar_state(app, BarHit{}, app.down); // the pointer came from there
        set_notice_state(app, part, app.notice.pressed);
        return true;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        if (app.popup.kind == PopupKind::Menu && !window_empty(app)) close_popup(app); // as with a click anywhere else
        set_notice_state(app, part, part);
        SetCapture(app.hwnd);
        return true;
    case WM_LBUTTONUP: {
        if (!pressing) return false; // pressed somewhere else
        const bool clicked = part == app.notice.pressed;
        set_notice_state(app, part, NoticePart::None);
        ReleaseCapture();
        if (clicked && part == NoticePart::Close) show_notice(app, std::wstring(), std::wstring(), false);
        if (clicked && part == NoticePart::Button) update_notice_clicked(app); // only updates.cpp has notices so far
        return true;
    }
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK: app.swallow_rbutton_up = true; return true;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK: return true;
    default: return false;
    }
}
