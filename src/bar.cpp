// The title bar farterm draws in place of a Win32 caption: tabs, the arrows to
// tabs that do not fit, "+", the search box, the window buttons. Where each
// part is (layout and hit test) and how it is drawn.

#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>

using Microsoft::WRL::ComPtr;

int Renderer::bar_height() const {
    return cell_h_ + 2 * std::max(2, cell_h_ / 5);
}

int Renderer::button_width() const {
    return bar_height() * 7 / 4;
}

Renderer::BarLayout Renderer::bar_layout(int count, int first, bool find) const {
    BarLayout l;
    const int bw = button_width();
    l.side = bar_height();
    l.buttons_x = static_cast<int>(width_) - 3 * bw;
    int right = l.buttons_x;
    if (find) {
        l.find_w = std::clamp(static_cast<int>(width_) / 4, 12 * cell_w_, 36 * cell_w_);
        l.find_x = l.buttons_x - cell_w_ - l.find_w;
        right = l.find_x - cell_w_;
    }

    // The tabs get what a stretch of bare bar (to move the window by) and the
    // "+" leave free. When even narrow tabs do not all fit, only some are shown
    // and two arrows move through the rest.
    int       room = right - 2 * bw - l.side;
    const int min_w = 12 * cell_w_;
    const int max_w = 48 * cell_w_; // a folder's path fits; many tabs share the room
    if (count <= 0) {
        l.tab_w = max_w; // no tab: the "+" comes first
    } else if (count * min_w <= room) {
        l.tab_w = std::min(room / count, max_w);
        l.shown = count;
    } else {
        l.overflow = true;
        room -= 2 * l.side;
        l.shown = std::clamp(room / min_w, 1, count);
        l.tab_w = std::clamp(room / l.shown, 4 * cell_w_, max_w);
        l.first = std::clamp(first, 0, count - l.shown);
    }
    l.tabs_end = l.shown * l.tab_w;
    l.new_x = l.tabs_end + (l.overflow ? 2 * l.side : 0);
    return l;
}

// The square around the close cross of the tab in the given slot.
void Renderer::close_box(const BarLayout& l, int slot, int& x, int& y, int& size) const {
    size = bar_px() - 2 * std::max(3, bar_px() / 5);
    x = (slot + 1) * l.tab_w - size - std::max(3, cell_w_ / 2);
    y = (bar_px() - size) / 2;
}

RECT Renderer::over_box() const {
    const int w = std::clamp(static_cast<int>(width_) / 4, 12 * cell_w_, 36 * cell_w_);
    const int right = static_cast<int>(width_) - scrollbar_width() - cell_w_;
    return RECT{std::max(0, right - w), 0, right, bar_height()};
}

bool Renderer::in_bar(int x, int y) const {
    if (!bar_over_) return y < top_inset_;
    const RECT box = over_box();
    return x >= box.left && x < box.right && y >= box.top && y < box.bottom;
}

BarHit Renderer::bar_at(int x, int y, int count, int first, bool find) const {
    if (bar_over_) return in_bar(x, y) ? BarHit{BarPart::Find} : BarHit{};
    if (y < 0 || y >= bar_px() || x < 0 || x >= static_cast<int>(width_)) return {};
    const int from_right = static_cast<int>(width_) - x;
    const int bw = button_width();
    if (from_right <= bw) return {BarPart::Close};
    if (from_right <= 2 * bw) return {BarPart::Max};
    if (from_right <= 3 * bw) return {BarPart::Min};

    const BarLayout l = bar_layout(count, first, find);
    if (find && x >= l.find_x && x < l.find_x + l.find_w) return {BarPart::Find};
    if (x < l.tabs_end) {
        const int slot = x / l.tab_w;
        int       bx, by, size;
        close_box(l, slot, bx, by, size);
        const bool on_cross = x >= bx && x < bx + size && y >= by && y < by + size;
        return {on_cross ? BarPart::TabClose : BarPart::Tab, l.first + slot};
    }
    if (l.overflow && x < l.tabs_end + l.side) return {BarPart::Earlier};
    if (l.overflow && x < l.tabs_end + 2 * l.side) return {BarPart::Later};
    if (x >= l.new_x && x < l.new_x + l.side) return {BarPart::New};
    return {};
}

// Text being typed, with a caret after it. When it is too long for its box, the
// end stays in view.
void Renderer::draw_entry(const std::wstring& text, float x, float y, float w, float h, uint32_t rgb) {
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), bar_format_.Get(), 100000.0f,
                                         h, &layout)))
        return;
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    const float text_w = std::ceil(metrics.widthIncludingTrailingWhitespace);
    const float shift = std::min(0.0f, w - 2.0f - text_w);
    const float inset = std::floor(h / 4.0f);

    target_->PushAxisAlignedClip(D2D1::RectF(x, y, x + w, y + h), D2D1_ANTIALIAS_MODE_ALIASED);
    brush_->SetColor(color(rgb));
    target_->DrawTextLayout(D2D1::Point2F(x + shift, y), layout.Get(), brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    fill(x + shift + text_w + 1.0f, y + inset, 1.0f, h - 2.0f * inset, rgb);
    target_->PopAxisAlignedClip();
}

void Renderer::draw_bar(const BarState& bar, bool focused) {
    const int       count = static_cast<int>(bar.tabs->size());
    const BarLayout l = bar_layout(count, bar.first, bar.find);
    const float     bar_w = static_cast<float>(width_);
    const float     bar_h = static_cast<float>(bar_px());
    const float     pad = static_cast<float>(cell_w_);
    const float     tab_w = static_cast<float>(l.tab_w);
    const float     side = static_cast<float>(l.side);
    const float     stroke = static_cast<float>(std::max(1, (cell_h_ + 8) / 20));
    const float     small_glyph = static_cast<float>(std::max(6, (cell_h_ + 1) / 3 + 1));

    // A window that is not the active one has a gray bar: the active tab is only
    // a shade apart and no text or glyph is bright. What the mouse is over still lights up.
    const uint32_t tab_back = focused ? 0x404040 : 0x2A2A2A;
    const uint32_t text_active = focused ? 0xFFFFFF : 0x808080;
    const uint32_t text_other = focused ? 0xA0A0A0 : 0x686868;
    const uint32_t cross_active = focused ? 0xB0B0B0 : 0x606060;
    const uint32_t cross_other = focused ? 0x787878 : 0x505050;
    const uint32_t glyph_rgb = focused ? 0xA0A0A0 : 0x606060;
    const uint32_t glyph_off = focused ? 0x505050 : 0x3A3A3A;
    const uint32_t button_rgb = focused ? 0xD0D0D0 : 0x686868;

    const auto hot = [&](BarPart part, int tab = -1) { return bar.hot.part == part && (tab < 0 || bar.hot.tab == tab); };
    // A cross in the square (x, y, size): the only strokes here that are antialiased.
    const auto cross = [&](float x, float y, float size, uint32_t rgb) {
        brush_->SetColor(color(rgb));
        target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        target_->DrawLine(D2D1::Point2F(x + 0.5f, y + 0.5f), D2D1::Point2F(x + size - 0.5f, y + size - 0.5f),
                          brush_.Get(), stroke);
        target_->DrawLine(D2D1::Point2F(x + size - 0.5f, y + 0.5f), D2D1::Point2F(x + 0.5f, y + size - 0.5f),
                          brush_.Get(), stroke);
        target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    };

    // A box text is typed in: an outline (red when a search found nothing), a word saying what it is, the text.
    const auto entry_box = [&](float x, float w, const wchar_t* word, const std::wstring& text, bool failed) {
        const float inset = std::floor(bar_h / 8.0f);
        fill(x, inset, w, bar_h - 2.0f * inset, failed ? 0xB03A3A : 0x606060);
        fill(x + 1.0f, inset + 1.0f, w - 2.0f, bar_h - 2.0f * inset - 2.0f, 0x101010);
        const float label_w = 5.0f * static_cast<float>(bar_cell_w_);
        brush_->SetColor(color(0x808080));
        target_->DrawTextW(word, static_cast<UINT32>(wcslen(word)), bar_format_.Get(),
                           D2D1::RectF(x + pad / 2.0f, 0.0f, x + pad / 2.0f + label_w, bar_h), brush_.Get(),
                           D2D1_DRAW_TEXT_OPTIONS_CLIP);
        draw_entry(text, x + pad / 2.0f + label_w, 0.0f, w - pad - label_w, bar_h, failed ? 0xFF9090 : 0xFFFFFF);
    };

    if (bar_over_) { // full screen: no bar, only that box, on a patch of the bar's colour
        const RECT  box = over_box();
        const float x = static_cast<float>(box.left);
        const float w = static_cast<float>(box.right - box.left);
        target_->PushAxisAlignedClip(D2D1::RectF(x, 0.0f, x + w, bar_h), D2D1_ANTIALIAS_MODE_ALIASED);
        fill(x, 0.0f, w, bar_h, 0x202020);
        if (bar.find && bar.find_text)
            entry_box(x, w, L"Find", *bar.find_text, bar.find_failed);
        else if (bar.edit_text)
            entry_box(x, w, L"Name", *bar.edit_text, false);
        target_->PopAxisAlignedClip();
        return;
    }

    target_->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, bar_w, bar_h), D2D1_ANTIALIAS_MODE_ALIASED);
    fill(0.0f, 0.0f, bar_w, bar_h, 0x202020);

    // Tabs: number and title, then the cross that closes the tab.
    for (int slot = 0; slot < l.shown && l.first + slot < count; ++slot) {
        const int   i = l.first + slot;
        const float x = static_cast<float>(slot * l.tab_w);
        const bool  active = i == bar.active;
        if (active) fill(x, 0.0f, tab_w, bar_h, tab_back);
        fill(x + tab_w - 1.0f, 0.0f, 1.0f, bar_h, 0x101010);

        if (i == bar.edit_tab && bar.edit_text) { // the name is being typed: a box across the tab
            const float inset = std::floor(bar_h / 8.0f);
            fill(x + pad / 2.0f, inset, tab_w - pad - 1.0f, bar_h - 2.0f * inset, 0x101010);
            draw_entry(*bar.edit_text, x + pad, 0.0f, tab_w - 2.0f * pad - 1.0f, bar_h, 0xFFFFFF);
            continue;
        }

        int bx, by, size;
        close_box(l, slot, bx, by, size);
        const std::wstring label = std::to_wstring(i + 1) + L" " + (*bar.tabs)[static_cast<size_t>(i)];
        brush_->SetColor(color(active ? text_active : text_other));
        const float text_right = static_cast<float>(bx) - pad / 4.0f;
        if (text_right > x + pad)
            target_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), bar_format_.Get(),
                               D2D1::RectF(x + pad, 0.0f, text_right, bar_h), brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

        // A long job the program reports: a line along the bottom of its tab.
        if (bar.progress && static_cast<size_t>(i) < bar.progress->size()) {
            const TabProgress p = (*bar.progress)[static_cast<size_t>(i)];
            const float       line = 2.0f * stroke;
            const float       full = tab_w - 1.0f;
            const uint32_t    rgb = p.state == 2 ? 0xC42B1C : (p.state == 4 ? 0xC9A227 : 0x3FA34D);
            if (p.state == 3) { // no percentage: dashes across the whole tab
                for (float dx = 0.0f; dx < full; dx += 2.0f * pad)
                    fill(x + dx, bar_h - line, std::min(pad, full - dx), line, rgb);
            } else if (p.state != 0) {
                fill(x, bar_h - line, full, line, 0x505050);
                fill(x, bar_h - line, std::floor(full * static_cast<float>(p.percent) / 100.0f), line, rgb);
            }
        }

        const bool cross_hot = hot(BarPart::TabClose, i);
        if (cross_hot)
            fill(static_cast<float>(bx), static_cast<float>(by), static_cast<float>(size), static_cast<float>(size),
                 bar.pressed ? 0x787878 : 0x5C5C5C);
        cross(std::floor(static_cast<float>(bx) + (static_cast<float>(size) - small_glyph) / 2.0f),
              std::floor(static_cast<float>(by) + (static_cast<float>(size) - small_glyph) / 2.0f), small_glyph,
              cross_hot ? 0xFFFFFF : (active ? cross_active : cross_other));
    }

    // Arrows to the tabs that do not fit; dimmed when there are none that way.
    if (l.overflow) {
        for (int k = 0; k < 2; ++k) {
            const BarPart part = k == 0 ? BarPart::Earlier : BarPart::Later;
            const bool    enabled = k == 0 ? l.first > 0 : l.first + l.shown < count;
            const float   x = static_cast<float>(l.tabs_end) + static_cast<float>(k) * side;
            if (enabled && hot(part)) fill(x, 0.0f, side, bar_h, bar.pressed ? 0x505050 : 0x383838);
            const float cx = std::floor(x + side / 2.0f) + 0.5f;
            const float cy = std::floor(bar_h / 2.0f) + 0.5f;
            const float half = std::floor(small_glyph / 2.0f);
            const float dir = k == 0 ? 1.0f : -1.0f; // which way the open side points
            brush_->SetColor(color(enabled ? (hot(part) ? 0xFFFFFF : glyph_rgb) : glyph_off));
            target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            target_->DrawLine(D2D1::Point2F(cx + dir * half / 2.0f, cy - half), D2D1::Point2F(cx - dir * half / 2.0f, cy),
                              brush_.Get(), stroke);
            target_->DrawLine(D2D1::Point2F(cx - dir * half / 2.0f, cy), D2D1::Point2F(cx + dir * half / 2.0f, cy + half),
                              brush_.Get(), stroke);
            target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        }
    }

    // The "+".
    {
        const float x = static_cast<float>(l.new_x);
        if (hot(BarPart::New)) fill(x, 0.0f, side, bar_h, bar.pressed ? 0x505050 : 0x383838);
        const float arm = static_cast<float>(std::max(4, (cell_h_ + 2) / 4));
        const float cx = std::floor(x + side / 2.0f);
        const float cy = std::floor(bar_h / 2.0f);
        const uint32_t rgb = hot(BarPart::New) ? 0xFFFFFF : glyph_rgb;
        fill(cx - arm, cy, 2.0f * arm + stroke, stroke, rgb);
        fill(cx, cy - arm, stroke, 2.0f * arm + stroke, rgb);
    }

    // The search box.
    if (bar.find && bar.find_text)
        entry_box(static_cast<float>(l.find_x), static_cast<float>(l.find_w), L"Find", *bar.find_text, bar.find_failed);

    // Window buttons: minimize, maximize / restore, close. The glyphs are drawn
    // as pixel-aligned strokes.
    const float bw = static_cast<float>(button_width());
    const float glyph = static_cast<float>(std::max(8, (cell_h_ + 1) / 2));
    const auto  outline = [&](float x, float y, float size, uint32_t rgb) {
        fill(x, y, size, stroke, rgb);
        fill(x, y + size - stroke, size, stroke, rgb);
        fill(x, y, stroke, size, rgb);
        fill(x + size - stroke, y, stroke, size, rgb);
    };
    const BarPart ids[3] = {BarPart::Min, BarPart::Max, BarPart::Close};
    for (int i = 0; i < 3; ++i) {
        const BarPart id = ids[i];
        const float   bx = static_cast<float>(l.buttons_x) + static_cast<float>(i) * bw;
        const bool    is_hot = hot(id);
        if (is_hot) {
            const uint32_t back = id == BarPart::Close ? (bar.pressed ? 0x941F14 : 0xC42B1C)
                                                       : (bar.pressed ? 0x585858 : 0x404040);
            fill(bx, 0.0f, bw, bar_h, back);
        }
        const uint32_t rgb = is_hot ? 0xFFFFFF : button_rgb;
        const float    gx = std::floor(bx + (bw - glyph) / 2.0f);
        const float    gy = std::floor((bar_h - glyph) / 2.0f);
        if (id == BarPart::Min) {
            fill(gx, gy + std::floor(glyph / 2.0f), glyph, stroke, rgb);
        } else if (id == BarPart::Max && !bar.maximized) {
            outline(gx, gy, glyph, rgb);
        } else if (id == BarPart::Max) { // restore: a window in front of another
            const float off = std::max(2.0f, std::floor(glyph / 4.0f));
            fill(gx + off, gy, glyph - off, stroke, rgb);
            fill(gx + glyph - stroke, gy, stroke, glyph - off, rgb);
            outline(gx, gy + off, glyph - off, rgb);
        } else {
            cross(gx, gy, glyph, rgb);
        }
    }
    target_->PopAxisAlignedClip();
}
