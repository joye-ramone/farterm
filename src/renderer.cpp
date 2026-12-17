#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>

using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT16 kUnknownGlyph = 0xFFFF; // cache slot not looked up yet

const wchar_t* const kFontFamilies[] = {L"Cascadia Mono", L"Consolas", L"Courier New"};

D2D1_COLOR_F color(uint32_t rgb) {
    return D2D1::ColorF(rgb, 1.0f);
}

int face_index(const CellView& cell) {
    return (cell.bold ? 1 : 0) | (cell.italic ? 2 : 0);
}

} // namespace

bool Renderer::init(HWND hwnd, const std::wstring& family, float font_pt, UINT dpi) {
    hwnd_ = hwnd;
    family_ = family;
    font_pt_ = font_pt;
    dpi_ = dpi;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf()))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()))))
        return false;
    return build_fonts();
}

bool Renderer::set_dpi(UINT dpi) {
    dpi_ = dpi;
    return build_fonts();
}

bool Renderer::set_font_pt(float font_pt) {
    font_pt_ = font_pt;
    return build_fonts();
}

bool Renderer::build_fonts() {
    em_px_ = font_pt_ * static_cast<float>(dpi_) / 72.0f;

    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(dwrite_->GetSystemFontCollection(&collection))) return false;

    ComPtr<IDWriteFontFamily> family;
    const wchar_t*            family_name = nullptr;
    const wchar_t*            candidates[1 + std::size(kFontFamilies)] = {family_.c_str()};
    std::copy(std::begin(kFontFamilies), std::end(kFontFamilies), candidates + 1);
    for (const wchar_t* name : candidates) {
        if (!*name) continue;
        UINT32 index = 0;
        BOOL   exists = FALSE;
        if (SUCCEEDED(collection->FindFamilyName(name, &index, &exists)) && exists &&
            SUCCEEDED(collection->GetFontFamily(index, &family))) {
            family_name = name;
            break;
        }
    }
    if (!family) return false;

    for (int i = 0; i < 4; ++i) {
        const DWRITE_FONT_WEIGHT weight = (i & 1) ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_REGULAR;
        const DWRITE_FONT_STYLE  style = (i & 2) ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;

        ComPtr<IDWriteFont> font;
        if (FAILED(family->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, style, &font))) return false;
        faces_[i].Reset();
        if (FAILED(font->CreateFontFace(&faces_[i]))) return false;

        formats_[i].Reset();
        if (FAILED(dwrite_->CreateTextFormat(family_name, nullptr, weight, style, DWRITE_FONT_STRETCH_NORMAL, em_px_,
                                             L"", &formats_[i])))
            return false;
        formats_[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

        glyph_cache_[i].assign(0x10000, kUnknownGlyph);
        space_glyph_[i] = glyph_for(i, ' ');
    }

    DWRITE_FONT_METRICS fm{};
    faces_[0]->GetMetrics(&fm);
    const float scale = em_px_ / static_cast<float>(fm.designUnitsPerEm);

    const UINT16         m_glyph = glyph_for(0, 'M');
    DWRITE_GLYPH_METRICS gm{};
    faces_[0]->GetDesignGlyphMetrics(&m_glyph, 1, &gm, FALSE);

    cell_w_ = std::max(1, static_cast<int>(std::lround(static_cast<float>(gm.advanceWidth) * scale)));
    cell_h_ = std::max(1, static_cast<int>(std::ceil(static_cast<float>(fm.ascent + fm.descent + fm.lineGap) * scale)));
    baseline_ = static_cast<int>(std::lround((static_cast<float>(fm.ascent) + static_cast<float>(fm.lineGap) * 0.5f) * scale));
    line_thickness_ = std::max(1, static_cast<int>(std::lround(static_cast<float>(fm.underlineThickness) * scale)));
    // Both positions are measured upwards from the baseline in design units.
    underline_y_ = std::min(cell_h_ - line_thickness_,
                            baseline_ - static_cast<int>(std::lround(static_cast<float>(fm.underlinePosition) * scale)));
    strike_y_ = baseline_ - static_cast<int>(std::lround(static_cast<float>(fm.strikethroughPosition) * scale));

    box_stroke_ = std::max(1, static_cast<int>(std::lround(em_px_ / 14.0f)));
    box_gap_ = std::max(box_stroke_, (cell_w_ + 2) / 5);

    // Pin fallback fonts to our line box so they share the grid's baseline.
    for (auto& format : formats_)
        format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, static_cast<float>(cell_h_),
                               static_cast<float>(baseline_));
    return true;
}

UINT16 Renderer::glyph_for(int face, uint32_t codepoint) {
    if (codepoint < 0x10000) {
        UINT16& slot = glyph_cache_[face][codepoint];
        if (slot == kUnknownGlyph) {
            UINT16 glyph = 0;
            faces_[face]->GetGlyphIndices(&codepoint, 1, &glyph);
            slot = glyph;
        }
        return slot;
    }
    UINT16 glyph = 0;
    faces_[face]->GetGlyphIndices(&codepoint, 1, &glyph);
    return glyph;
}

POINT Renderer::grid_origin(int cols, int rows) const {
    const int x = (static_cast<int>(width_) - cols * cell_w_) / 2;
    const int y = (static_cast<int>(height_) - top_inset_ - rows * cell_h_) / 2;
    return POINT{std::max(0, x), top_inset_ + std::max(0, y)};
}

// --- Title bar: tabs, "+", bare bar to drag the window by, window buttons ---

int Renderer::bar_height() const {
    return cell_h_ + 2 * std::max(2, cell_h_ / 5);
}

int Renderer::button_width() const {
    return bar_height() * 7 / 4;
}

int Renderer::tab_width(int count) const {
    // What the three window buttons, the "+" (as wide as the bar is high) and a
    // stretch of bare bar leave free.
    const int room = static_cast<int>(width_) - 5 * button_width() - bar_height();
    return std::clamp(room / std::max(1, count), 4 * cell_w_, 26 * cell_w_);
}

int Renderer::bar_at(int x, int y, int tab_count) const {
    if (y < 0 || y >= top_inset_ || x < 0) return kBarNone;
    const int from_right = static_cast<int>(width_) - x;
    const int bw = button_width();
    if (from_right <= bw) return kBarClose;
    if (from_right <= 2 * bw) return kBarMax;
    if (from_right <= 3 * bw) return kBarMin;
    const int w = tab_width(tab_count);
    if (x < w * tab_count) return x / w;
    return x < w * tab_count + bar_height() ? kBarNew : kBarNone;
}

void Renderer::draw_bar(const FrameInfo& frame) {
    const int   count = static_cast<int>(frame.tabs->size());
    const int   w = tab_width(count);
    const float bar_w = static_cast<float>(width_);
    const float bar_h = static_cast<float>(top_inset_);
    const float pad = static_cast<float>(cell_w_);
    const float text_y = static_cast<float>((top_inset_ - cell_h_) / 2);
    const float buttons_x = bar_w - 3.0f * static_cast<float>(button_width());

    target_->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, bar_w, bar_h), D2D1_ANTIALIAS_MODE_ALIASED);
    fill(0.0f, 0.0f, bar_w, bar_h, 0x202020);

    // Tabs, cut off where the window buttons begin.
    target_->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, buttons_x, bar_h), D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = 0; i < count; ++i) {
        const float x = static_cast<float>(i * w);
        const bool  active = i == frame.active_tab;
        if (active) fill(x, 0.0f, static_cast<float>(w), bar_h, 0x404040);
        fill(x + static_cast<float>(w) - 1.0f, 0.0f, 1.0f, bar_h, 0x101010);

        const std::wstring label = std::to_wstring(i + 1) + L" " + (*frame.tabs)[static_cast<size_t>(i)];
        brush_->SetColor(color(active ? (frame.focused ? 0xFFFFFF : 0xB0B0B0) : (frame.focused ? 0xA0A0A0 : 0x808080)));
        target_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), formats_[0].Get(),
                           D2D1::RectF(x + pad, text_y, x + static_cast<float>(w) - pad, text_y + static_cast<float>(cell_h_)),
                           brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    const float plus_x = static_cast<float>(count * w) + static_cast<float>((bar_height() - cell_w_) / 2);
    brush_->SetColor(color(0xA0A0A0));
    target_->DrawTextW(L"+", 1, formats_[0].Get(),
                       D2D1::RectF(plus_x, text_y, plus_x + 2.0f * pad, text_y + static_cast<float>(cell_h_)), brush_.Get(),
                       D2D1_DRAW_TEXT_OPTIONS_CLIP);
    target_->PopAxisAlignedClip();

    // Window buttons: minimize, maximize / restore, close. The glyphs are drawn
    // as pixel-aligned strokes; only the diagonals of the cross are antialiased.
    const float bw = static_cast<float>(button_width());
    const float stroke = static_cast<float>(std::max(1, (cell_h_ + 8) / 20));
    const float glyph = static_cast<float>(std::max(8, (cell_h_ + 1) / 2));
    const auto  outline = [&](float x, float y, float size, uint32_t rgb) {
        fill(x, y, size, stroke, rgb);
        fill(x, y + size - stroke, size, stroke, rgb);
        fill(x, y, stroke, size, rgb);
        fill(x + size - stroke, y, stroke, size, rgb);
    };
    const int ids[3] = {kBarMin, kBarMax, kBarClose};
    for (int i = 0; i < 3; ++i) {
        const int   id = ids[i];
        const float bx = buttons_x + static_cast<float>(i) * bw;
        const bool  hot = frame.hot_button == id;
        if (hot) {
            const uint32_t back = id == kBarClose ? (frame.button_down ? 0x941F14 : 0xC42B1C)
                                                  : (frame.button_down ? 0x585858 : 0x404040);
            fill(bx, 0.0f, bw, bar_h, back);
        }
        const uint32_t rgb = hot ? 0xFFFFFF : (frame.focused ? 0xD0D0D0 : 0x808080);
        const float    gx = std::floor(bx + (bw - glyph) / 2.0f);
        const float    gy = std::floor((bar_h - glyph) / 2.0f);
        if (id == kBarMin) {
            fill(gx, gy + std::floor(glyph / 2.0f), glyph, stroke, rgb);
        } else if (id == kBarMax && !frame.maximized) {
            outline(gx, gy, glyph, rgb);
        } else if (id == kBarMax) { // restore: a window in front of another
            const float off = std::max(2.0f, std::floor(glyph / 4.0f));
            fill(gx + off, gy, glyph - off, stroke, rgb);
            fill(gx + glyph - stroke, gy, stroke, glyph - off, rgb);
            outline(gx, gy + off, glyph - off, rgb);
        } else {
            brush_->SetColor(color(rgb));
            target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            target_->DrawLine(D2D1::Point2F(gx + 0.5f, gy + 0.5f), D2D1::Point2F(gx + glyph - 0.5f, gy + glyph - 0.5f),
                              brush_.Get(), stroke);
            target_->DrawLine(D2D1::Point2F(gx + glyph - 0.5f, gy + 0.5f), D2D1::Point2F(gx + 0.5f, gy + glyph - 0.5f),
                              brush_.Get(), stroke);
            target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        }
    }
    target_->PopAxisAlignedClip();
}

RECT Renderer::rows_rect(int first, int end, int cols, int rows) const {
    const POINT origin = grid_origin(cols, rows);
    return RECT{0, origin.y + first * cell_h_, static_cast<LONG>(width_), origin.y + end * cell_h_};
}

void Renderer::resize(UINT width, UINT height) {
    width_ = width;
    height_ = height;
    if (target_) target_->Resize(D2D1::SizeU(width, height));
    retained_ = false;
}

bool Renderer::ensure_target() {
    if (target_) return true;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    width_ = static_cast<UINT>(rc.right);
    height_ = static_cast<UINT>(rc.bottom);

    // Opaque target at a fixed 96 DPI: 1 DIP == 1 pixel, and ClearType is allowed.
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);
    // The frame survives presenting, so a paint only has to touch the rows that changed.
    if (FAILED(d2d_->CreateHwndRenderTarget(
            props,
            D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(width_, height_), D2D1_PRESENT_OPTIONS_RETAIN_CONTENTS),
            &target_)))
        return false;
    retained_ = false;
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    return SUCCEEDED(target_->CreateSolidColorBrush(color(0xFFFFFF), &brush_));
}

void Renderer::fill(float x, float y, float w, float h, uint32_t rgb) {
    brush_->SetColor(color(rgb));
    target_->FillRectangle(D2D1::RectF(x, y, x + w, y + h), brush_.Get());
}

// ---------------------------------------------------------------------------
// Box drawing (U+2500..U+257F) and block elements (U+2580..U+259F)
// ---------------------------------------------------------------------------

namespace {

// Each character is four arms meeting in the middle of the cell.
// Arm styles: 0 none, 1 light, 2 heavy, 3 double.
constexpr uint8_t box(int left, int right, int up, int down) {
    return static_cast<uint8_t>(left | (right << 2) | (up << 4) | (down << 6));
}

// Indexed by codepoint - 0x2500. Zero = not an arm shape (dashes are handled
// separately; arcs and diagonals fall back to the font).
constexpr uint8_t kBoxArms[128] = {
    // 2500 ─ ━ │ ┃, then eight dashed forms
    box(1, 1, 0, 0), box(2, 2, 0, 0), box(0, 0, 1, 1), box(0, 0, 2, 2), 0, 0, 0, 0, 0, 0, 0, 0,
    // 250C ┌ ┍ ┎ ┏
    box(0, 1, 0, 1), box(0, 2, 0, 1), box(0, 1, 0, 2), box(0, 2, 0, 2),
    // 2510 ┐ ┑ ┒ ┓
    box(1, 0, 0, 1), box(2, 0, 0, 1), box(1, 0, 0, 2), box(2, 0, 0, 2),
    // 2514 └ ┕ ┖ ┗
    box(0, 1, 1, 0), box(0, 2, 1, 0), box(0, 1, 2, 0), box(0, 2, 2, 0),
    // 2518 ┘ ┙ ┚ ┛
    box(1, 0, 1, 0), box(2, 0, 1, 0), box(1, 0, 2, 0), box(2, 0, 2, 0),
    // 251C ├ ┝ ┞ ┟ ┠ ┡ ┢ ┣
    box(0, 1, 1, 1), box(0, 2, 1, 1), box(0, 1, 2, 1), box(0, 1, 1, 2),
    box(0, 1, 2, 2), box(0, 2, 2, 1), box(0, 2, 1, 2), box(0, 2, 2, 2),
    // 2524 ┤ ┥ ┦ ┧ ┨ ┩ ┪ ┫
    box(1, 0, 1, 1), box(2, 0, 1, 1), box(1, 0, 2, 1), box(1, 0, 1, 2),
    box(1, 0, 2, 2), box(2, 0, 2, 1), box(2, 0, 1, 2), box(2, 0, 2, 2),
    // 252C ┬ ┭ ┮ ┯ ┰ ┱ ┲ ┳
    box(1, 1, 0, 1), box(2, 1, 0, 1), box(1, 2, 0, 1), box(2, 2, 0, 1),
    box(1, 1, 0, 2), box(2, 1, 0, 2), box(1, 2, 0, 2), box(2, 2, 0, 2),
    // 2534 ┴ ┵ ┶ ┷ ┸ ┹ ┺ ┻
    box(1, 1, 1, 0), box(2, 1, 1, 0), box(1, 2, 1, 0), box(2, 2, 1, 0),
    box(1, 1, 2, 0), box(2, 1, 2, 0), box(1, 2, 2, 0), box(2, 2, 2, 0),
    // 253C ┼ ┽ ┾ ┿ ╀ ╁ ╂ ╃ ╄ ╅ ╆ ╇ ╈ ╉ ╊ ╋
    box(1, 1, 1, 1), box(2, 1, 1, 1), box(1, 2, 1, 1), box(2, 2, 1, 1),
    box(1, 1, 2, 1), box(1, 1, 1, 2), box(1, 1, 2, 2), box(2, 1, 2, 1),
    box(1, 2, 2, 1), box(2, 1, 1, 2), box(1, 2, 1, 2), box(2, 2, 2, 1),
    box(2, 2, 1, 2), box(2, 1, 2, 2), box(1, 2, 2, 2), box(2, 2, 2, 2),
    // 254C four dashed forms
    0, 0, 0, 0,
    // 2550 ═ ║ ╒ ╓ ╔ ╕ ╖ ╗
    box(3, 3, 0, 0), box(0, 0, 3, 3), box(0, 3, 0, 1), box(0, 1, 0, 3),
    box(0, 3, 0, 3), box(3, 0, 0, 1), box(1, 0, 0, 3), box(3, 0, 0, 3),
    // 2558 ╘ ╙ ╚ ╛ ╜ ╝
    box(0, 3, 1, 0), box(0, 1, 3, 0), box(0, 3, 3, 0), box(3, 0, 1, 0), box(1, 0, 3, 0), box(3, 0, 3, 0),
    // 255E ╞ ╟ ╠ ╡ ╢ ╣
    box(0, 3, 1, 1), box(0, 1, 3, 3), box(0, 3, 3, 3), box(3, 0, 1, 1), box(1, 0, 3, 3), box(3, 0, 3, 3),
    // 2564 ╤ ╥ ╦ ╧ ╨ ╩ ╪ ╫ ╬
    box(3, 3, 0, 1), box(1, 1, 0, 3), box(3, 3, 0, 3), box(3, 3, 1, 0), box(1, 1, 3, 0), box(3, 3, 3, 0),
    box(3, 3, 1, 1), box(1, 1, 3, 3), box(3, 3, 3, 3),
    // 256D four arcs and three diagonals: left to the font
    0, 0, 0, 0, 0, 0, 0,
    // 2574 ╴ ╵ ╶ ╷ ╸ ╹ ╺ ╻ ╼ ╽ ╾ ╿
    box(1, 0, 0, 0), box(0, 0, 1, 0), box(0, 1, 0, 0), box(0, 0, 0, 1),
    box(2, 0, 0, 0), box(0, 0, 2, 0), box(0, 2, 0, 0), box(0, 0, 0, 2),
    box(1, 2, 0, 0), box(0, 0, 1, 2), box(2, 1, 0, 0), box(0, 0, 2, 1),
};

// Quadrants U+2596..U+259F as a mask: 1 upper-left, 2 upper-right, 4 lower-left, 8 lower-right.
constexpr uint8_t kQuadrants[10] = {4, 8, 1, 1 | 4 | 8, 1 | 8, 1 | 2 | 4, 1 | 2 | 8, 2, 2 | 4, 2 | 4 | 8};

} // namespace

bool Renderer::draw_box_char(uint32_t cp, int x0, int y0, int w, uint32_t rgb) {
    const int h = cell_h_;
    const int x1 = x0 + w;
    const int y1 = y0 + h;
    const int t = box_stroke_;

    const auto rect = [&](int left, int top, int right, int bottom) {
        if (right > left && bottom > top)
            target_->FillRectangle(D2D1::RectF(static_cast<float>(left), static_cast<float>(top),
                                               static_cast<float>(right), static_cast<float>(bottom)),
                                   brush_.Get());
    };
    brush_->SetColor(color(rgb));

    // --- Block elements ---
    if (cp >= 0x2580) {
        const int i = static_cast<int>(cp - 0x2580);
        const int xm = x0 + (w + 1) / 2; // halves and quadrants split here, so they tile
        const int ym = y0 + h / 2;
        if (i == 0x00) {
            rect(x0, y0, x1, ym); // ▀
        } else if (i <= 0x08) {
            rect(x0, y1 - (h * i + 4) / 8, x1, y1); // ▁..█ lower eighths
        } else if (i <= 0x0F) {
            rect(x0, y0, x0 + (w * (0x10 - i) + 4) / 8, y1); // ▉..▏ left eighths
        } else if (i == 0x10) {
            rect(xm, y0, x1, y1); // ▐
        } else if (i <= 0x13) {
            // ░ ▒ ▓: a flat tint is steadier than a dither pattern at any zoom.
            brush_->SetColor(D2D1::ColorF(rgb, 0.25f * static_cast<float>(i - 0x10)));
            rect(x0, y0, x1, y1);
        } else if (i == 0x14) {
            rect(x0, y0, x1, y0 + std::max(1, (h + 4) / 8)); // ▔
        } else if (i == 0x15) {
            rect(x1 - std::max(1, (w + 4) / 8), y0, x1, y1); // ▕
        } else {
            const uint8_t mask = kQuadrants[i - 0x16];
            if (mask & 1) rect(x0, y0, xm, ym);
            if (mask & 2) rect(xm, y0, x1, ym);
            if (mask & 4) rect(x0, ym, xm, y1);
            if (mask & 8) rect(xm, ym, x1, y1);
        }
        return true;
    }

    // --- Dashed lines ---
    int  dashes = 0;
    bool heavy = false;
    bool vertical = false;
    if (cp >= 0x2504 && cp <= 0x250B) {
        const int k = static_cast<int>(cp - 0x2504);
        dashes = k < 4 ? 3 : 4;
        heavy = (k & 1) != 0;
        vertical = (k & 2) != 0;
    } else if (cp >= 0x254C && cp <= 0x254F) {
        const int k = static_cast<int>(cp - 0x254C);
        dashes = 2;
        heavy = (k & 1) != 0;
        vertical = (k & 2) != 0;
    }
    if (dashes > 0) {
        const int a = heavy ? 2 * t : t;
        const int length = vertical ? h : w;
        for (int d = 0; d < dashes; ++d) {
            const int from = d * length / dashes;
            const int to = (d + 1) * length / dashes;
            const int end = to - std::max(1, (to - from) / 3);
            if (vertical)
                rect(x0 + (w - a) / 2, y0 + from, x0 + (w - a) / 2 + a, y0 + end);
            else
                rect(x0 + from, y0 + (h - a) / 2, x0 + end, y0 + (h - a) / 2 + a);
        }
        return true;
    }

    // --- Lines made of arms ---
    const uint8_t arms = kBoxArms[cp - 0x2500];
    if (arms == 0) return false;
    const int L = arms & 3;
    const int R = (arms >> 2) & 3;
    const int U = (arms >> 4) & 3;
    const int D = (arms >> 6) & 3;

    if (L != 3 && R != 3 && U != 3 && D != 3) {
        // Light and heavy only. Every arm runs from its edge to the far side of
        // the junction box, which fills corners square and joins mixed weights.
        const auto thick = [t](int style) { return style == 2 ? 2 * t : style == 1 ? t : 0; };
        const int  vw = std::max(thick(U), thick(D));
        const int  hh = std::max(thick(L), thick(R));
        const int  jw = vw ? vw : t;
        const int  jh = hh ? hh : t;
        const int  jx0 = x0 + (w - jw) / 2, jx1 = jx0 + jw;
        const int  jy0 = y0 + (h - jh) / 2, jy1 = jy0 + jh;
        if (L) rect(x0, y0 + (h - thick(L)) / 2, jx1, y0 + (h - thick(L)) / 2 + thick(L));
        if (R) rect(jx0, y0 + (h - thick(R)) / 2, x1, y0 + (h - thick(R)) / 2 + thick(R));
        if (U) rect(x0 + (w - thick(U)) / 2, y0, x0 + (w - thick(U)) / 2 + thick(U), jy1);
        if (D) rect(x0 + (w - thick(D)) / 2, jy0, x0 + (w - thick(D)) / 2 + thick(D), y1);
        return true;
    }

    // Double lines (mixed with light ones only; Unicode has no heavy+double).
    // Two strokes `a` and `b` per direction with a gap between them; a light
    // stroke `m` runs down the middle of that gap.
    const int g = box_gap_;
    const int xa = x0 + (w - (2 * t + g)) / 2, xae = xa + t, xb = xae + g, xbe = xb + t;
    const int ya = y0 + (h - (2 * t + g)) / 2, yae = ya + t, yb = yae + g, ybe = yb + t;
    const int xm = x0 + (w - t) / 2, xme = xm + t;
    const int ym = y0 + (h - t) / 2, yme = ym + t;

    // For a double arm, each stroke stops at the near perpendicular stroke when
    // that side also has a double arm (an inner corner), runs to the far one
    // when only the other side has (an outer corner), and otherwise meets the
    // middle. `same`/`other` are the perpendicular arms on the stroke's own side
    // and on the opposite side.
    if (L == 3) {
        rect(x0, ya, U == 3 ? xae : D == 3 ? xbe : xme, yae);
        rect(x0, yb, D == 3 ? xae : U == 3 ? xbe : xme, ybe);
    } else if (L == 1) {
        const bool cross = U == 3 || D == 3;
        rect(x0, ym, !cross || R ? xme : (U == 3 && D == 3) ? xae : xbe, yme);
    }
    if (R == 3) {
        rect(U == 3 ? xb : D == 3 ? xa : xm, ya, x1, yae);
        rect(D == 3 ? xb : U == 3 ? xa : xm, yb, x1, ybe);
    } else if (R == 1) {
        const bool cross = U == 3 || D == 3;
        rect(!cross || L ? xm : (U == 3 && D == 3) ? xb : xa, ym, x1, yme);
    }
    if (U == 3) {
        rect(xa, y0, xae, L == 3 ? yae : R == 3 ? ybe : yme);
        rect(xb, y0, xbe, R == 3 ? yae : L == 3 ? ybe : yme);
    } else if (U == 1) {
        const bool cross = L == 3 || R == 3;
        rect(xm, y0, xme, !cross || D ? yme : (L == 3 && R == 3) ? yae : ybe);
    }
    if (D == 3) {
        rect(xa, L == 3 ? yb : R == 3 ? ya : ym, xae, y1);
        rect(xb, R == 3 ? yb : L == 3 ? ya : ym, xbe, y1);
    } else if (D == 1) {
        const bool cross = L == 3 || R == 3;
        rect(xm, !cross || U ? ym : (L == 3 && R == 3) ? yb : ya, xme, y1);
    }
    return true;
}

void Renderer::draw_fallback(const CellView& cell, float x, float y, int face) {
    // Not in the primary font (CJK, emoji, combining sequences): let DirectWrite
    // pick fallback fonts, clipped to the cell so it cannot disturb the grid.
    wchar_t text[2 * VTERM_MAX_CHARS_PER_CELL];
    UINT32  len = 0;
    for (uint32_t cp : cell.chars) {
        if (cp == 0) break;
        if (cp < 0x10000) {
            text[len++] = static_cast<wchar_t>(cp);
        } else {
            cp -= 0x10000;
            text[len++] = static_cast<wchar_t>(0xD800 + (cp >> 10));
            text[len++] = static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
        }
    }
    const float w = static_cast<float>(cell_w_ * std::max<int>(1, cell.width));
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text, len, formats_[face].Get(), w, static_cast<float>(cell_h_), &layout)))
        return;
    brush_->SetColor(color(cell.fg));
    target_->DrawTextLayout(D2D1::Point2F(x, y), layout.Get(), brush_.Get(),
                            D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void Renderer::draw_row(const Terminal& term, int cols, float ox, float y) {
    const float cw = static_cast<float>(cell_w_);
    const float ch = static_cast<float>(cell_h_);

    // Backgrounds: one rectangle per run of equal colour. The row was cleared
    // to the default background, so those runs cost nothing.
    for (int start = 0, c = 1; c <= cols; ++c) {
        if (c == cols || row_[c].bg != row_[start].bg) {
            if (row_[start].bg != term.default_bg())
                fill(ox + static_cast<float>(start) * cw, y, static_cast<float>(c - start) * cw, ch, row_[start].bg);
            start = c;
        }
    }

    // Text: one glyph run per stretch of cells sharing colour and font face.
    // Explicit per-glyph advances force every glyph onto the cell grid.
    int      run_start = -1;
    int      run_face = 0;
    uint32_t run_fg = 0;
    int      pending_blanks = 0;

    auto flush = [&] {
        if (run_start >= 0 && !glyphs_.empty()) {
            DWRITE_GLYPH_RUN run{};
            run.fontFace = faces_[run_face].Get();
            run.fontEmSize = em_px_;
            run.glyphCount = static_cast<UINT32>(glyphs_.size());
            run.glyphIndices = glyphs_.data();
            run.glyphAdvances = advances_.data();
            brush_->SetColor(color(run_fg));
            target_->DrawGlyphRun(D2D1::Point2F(ox + static_cast<float>(run_start) * cw, y + static_cast<float>(baseline_)),
                                  &run, brush_.Get(), DWRITE_MEASURING_MODE_NATURAL);
        }
        glyphs_.clear();
        advances_.clear();
        run_start = -1;
        pending_blanks = 0;
    };

    for (int c = 0; c < cols; ++c) {
        const CellView& cell = row_[c];
        if (cell.width == 0) continue; // right half of a wide cell; its lead carries the advance

        const float x = ox + static_cast<float>(c) * cw;
        const float w = cw * static_cast<float>(cell.width);
        const bool  blank = cell.chars[0] == 0 || cell.chars[0] == ' ';

        if (blank) {
            if (run_start >= 0) ++pending_blanks; // only materialised if the run continues
        } else if (cell.chars[0] >= 0x2500 && cell.chars[0] <= 0x259F && cell.chars[1] == 0 &&
                   draw_box_char(cell.chars[0], static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), cell.fg)) {
            if (run_start >= 0) ++pending_blanks; // drawn as vectors; the run just skips the cell
        } else {
            const int    face = face_index(cell);
            const UINT16 glyph = cell.chars[1] == 0 ? glyph_for(face, cell.chars[0]) : 0;
            if (glyph == 0) {
                flush();
                draw_fallback(cell, x, y, face);
            } else {
                if (run_start >= 0 && (cell.fg != run_fg || face != run_face)) flush();
                if (run_start < 0) {
                    run_start = c;
                    run_fg = cell.fg;
                    run_face = face;
                }
                for (; pending_blanks > 0; --pending_blanks) {
                    glyphs_.push_back(space_glyph_[run_face]);
                    advances_.push_back(cw);
                }
                glyphs_.push_back(glyph);
                advances_.push_back(w);
            }
        }

        if (cell.underline) fill(x, y + static_cast<float>(underline_y_), w, static_cast<float>(line_thickness_), cell.fg);
        if (cell.strike) fill(x, y + static_cast<float>(strike_y_), w, static_cast<float>(line_thickness_), cell.fg);
    }
    flush();
}

// The image goes on top of the finished text, one row of cells at a time, so it
// can be cut out wherever the mask says the application has drawn something
// else there since (a dialog over the panel, for instance).
void Renderer::draw_overlay(const Terminal& term, const OverlayView& ov, POINT origin, const uint8_t* only_rows) {
    if (!overlay_bitmap_ || overlay_bitmap_id_ != ov.pixels_id) {
        overlay_bitmap_.Reset();
        const D2D1_BITMAP_PROPERTIES props =
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(target_->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(ov.width), static_cast<UINT32>(ov.height)),
                                         ov.bgra, static_cast<UINT32>(ov.width) * 4, props, &overlay_bitmap_)))
            return;
        overlay_bitmap_id_ = ov.pixels_id;
    }

    // Fit inside the cell rectangle without enlarging, centred, on whole pixels.
    const int    box_w = ov.cols * cell_w_;
    const int    box_h = ov.rows * cell_h_;
    const double scale = std::min({1.0, static_cast<double>(box_w) / ov.width, static_cast<double>(box_h) / ov.height});
    const int    img_w = std::max(1, static_cast<int>(std::lround(ov.width * scale)));
    const int    img_h = std::max(1, static_cast<int>(std::lround(ov.height * scale)));
    const float  box_x = static_cast<float>(origin.x + ov.col * cell_w_);
    const float  box_y = static_cast<float>(origin.y + ov.row * cell_h_);
    const float  img_x = box_x + static_cast<float>((box_w - img_w) / 2);
    const float  img_y = box_y + static_cast<float>((box_h - img_h) / 2);
    const D2D1_RECT_F dest = D2D1::RectF(img_x, img_y, img_x + static_cast<float>(img_w), img_y + static_cast<float>(img_h));
    const auto        mode = (img_w == ov.width && img_h == ov.height) ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                                                                       : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;

    CellView cell;
    for (int r = 0; r < ov.rows; ++r) {
        if (only_rows && !only_rows[ov.row + r]) continue;
        const uint8_t* mask = ov.mask + static_cast<size_t>(r) * static_cast<size_t>(ov.cols);
        const float    y = box_y + static_cast<float>(r * cell_h_);
        int            c = 0;
        while (c < ov.cols) {
            if (!mask[c]) {
                ++c;
                continue;
            }
            const int run_start = c;
            // Wipe the text with each cell's own background, so the image sits on
            // the panel colour rather than on a black box.
            while (c < ov.cols && mask[c]) {
                term.get_cell(ov.row + r, ov.col + c, cell);
                const uint32_t bg = cell.bg;
                const int      same_start = c;
                ++c;
                while (c < ov.cols && mask[c]) {
                    term.get_cell(ov.row + r, ov.col + c, cell);
                    if (cell.bg != bg) break;
                    ++c;
                }
                fill(box_x + static_cast<float>(same_start * cell_w_), y, static_cast<float>((c - same_start) * cell_w_),
                     static_cast<float>(cell_h_), bg);
            }
            target_->PushAxisAlignedClip(D2D1::RectF(box_x + static_cast<float>(run_start * cell_w_), y,
                                                     box_x + static_cast<float>(c * cell_w_),
                                                     y + static_cast<float>(cell_h_)),
                                         D2D1_ANTIALIAS_MODE_ALIASED);
            target_->DrawBitmap(overlay_bitmap_.Get(), dest, 1.0f, mode);
            target_->PopAxisAlignedClip();
        }
    }
}

void Renderer::paint(const Terminal& term, const FrameInfo& frame) {
    if (!ensure_target()) return;
    const bool               focused = frame.focused;
    const OverlayView* const overlay = frame.overlay;
    // New or resized target: there is no previous frame to keep.
    const uint8_t* const     only_rows = retained_ ? frame.only_rows : nullptr;

    const int   cols = term.cols();
    const int   rows = term.rows();
    const POINT origin = grid_origin(cols, rows);
    const float ox = static_cast<float>(origin.x);
    const float oy = static_cast<float>(origin.y);
    const float cw = static_cast<float>(cell_w_);
    const float ch = static_cast<float>(cell_h_);

    const int cursor_row = term.cursor_visible() && frame.cursor_on ? term.cursor_view_row() : -1;
    const int cursor_col = std::min(term.cursor_col(), cols - 1);

    LARGE_INTEGER t0{}, t1{}, t2{}, freq{};
    if (timed_) QueryPerformanceCounter(&t0);

    target_->BeginDraw();
    target_->SetTransform(D2D1::Matrix3x2F::Identity());
    const bool has_bar = top_inset_ > 0 && frame.tabs && !frame.tabs->empty();
    if (!only_rows) {
        target_->Clear(color(term.default_bg()));
        if (has_bar) draw_bar(frame);
    } else if (has_bar && frame.draw_bar) {
        draw_bar(frame);
    }

    // Selected cells and the block cursor are the cell with its colours swapped.
    const auto invert = [&](CellView& cell) {
        std::swap(cell.fg, cell.bg);
        if (cell.fg == cell.bg) {
            cell.bg = term.default_fg();
            cell.fg = term.default_bg();
        }
    };

    row_.resize(static_cast<size_t>(cols));
    for (int r = 0; r < rows; ++r) {
        if (only_rows && !only_rows[r]) continue;
        for (int c = 0; c < cols; ++c) term.get_cell(r, c, row_[static_cast<size_t>(c)]);

        if (frame.selection && r >= frame.sel_row0 && r <= frame.sel_row1) {
            const int from = std::max(0, r == frame.sel_row0 ? frame.sel_col0 : 0);
            const int to = std::min(cols - 1, r == frame.sel_row1 ? frame.sel_col1 : cols - 1);
            for (int c = from; c <= to; ++c) invert(row_[static_cast<size_t>(c)]);
        }

        const bool has_cursor = r == cursor_row;
        if (has_cursor && focused && term.cursor_shape() == CursorShape::Block) {
            CellView& cell = row_[static_cast<size_t>(cursor_col)];
            invert(cell);
            if (cell.width == 2 && cursor_col + 1 < cols) invert(row_[static_cast<size_t>(cursor_col) + 1]);
        }

        // Every row is confined to its own band, in a full frame too. A glyph
        // taller than the line box is cut there instead of leaking into the next
        // row - where a later repaint of one row alone could not clean it up.
        const float y = oy + static_cast<float>(r) * ch;
        target_->PushAxisAlignedClip(D2D1::RectF(0.0f, y, static_cast<float>(width_), y + ch),
                                     D2D1_ANTIALIAS_MODE_ALIASED);
        if (only_rows) target_->Clear(color(term.default_bg()));
        draw_row(term, cols, ox, y);

        if (has_cursor) {
            const float    x = ox + static_cast<float>(cursor_col) * cw;
            const uint32_t fg = row_[static_cast<size_t>(cursor_col)].fg;
            if (!focused) {
                brush_->SetColor(color(term.default_fg()));
                target_->DrawRectangle(D2D1::RectF(x + 0.5f, y + 0.5f, x + cw - 0.5f, y + ch - 0.5f), brush_.Get(), 1.0f);
            } else if (term.cursor_shape() == CursorShape::Underline) {
                const float t = static_cast<float>(std::max(2, cell_h_ / 8));
                fill(x, y + ch - t, cw, t, fg);
            } else if (term.cursor_shape() == CursorShape::Bar) {
                fill(x, y, static_cast<float>(std::max(1, cell_w_ / 6)), ch, fg);
            }
        }
        target_->PopAxisAlignedClip();
    }

    if (overlay && overlay->bgra && overlay->mask && overlay->width > 0 && overlay->height > 0)
        draw_overlay(term, *overlay, origin, only_rows);
    else
        overlay_bitmap_.Reset(); // nothing to show: give the pixels back

    if (timed_) {
        target_->Flush();
        QueryPerformanceCounter(&t1);
    }
    const HRESULT hr = target_->EndDraw();
    if (timed_) {
        QueryPerformanceCounter(&t2);
        QueryPerformanceFrequency(&freq);
        last_draw_ms_ = 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(freq.QuadPart);
        last_present_ms_ = 1000.0 * static_cast<double>(t2.QuadPart - t1.QuadPart) / static_cast<double>(freq.QuadPart);
    }
    retained_ = SUCCEEDED(hr);
    if (hr == D2DERR_RECREATE_TARGET) {
        // Device lost (driver update, RDP switch...): rebuild on the next paint.
        overlay_bitmap_.Reset();
        brush_.Reset();
        target_.Reset();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}
