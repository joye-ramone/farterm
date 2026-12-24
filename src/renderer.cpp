#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <dwrite_1.h>
#include <iterator>
#include <string>

using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT16 kUnknownGlyph = 0xFFFF; // cache slot not looked up yet

const wchar_t* const kFontFamilies[] = {L"Cascadia Mono", L"Consolas", L"Courier New"};

constexpr float kBarFontScale = 0.82f; // title bar text against the terminal's own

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

// Both keep the fonts they had if the new ones cannot be made.
bool Renderer::set_dpi(UINT dpi) {
    const UINT old = dpi_;
    dpi_ = dpi;
    if (build_fonts()) return true;
    dpi_ = old;
    return false;
}

bool Renderer::set_font(const std::wstring& family, float font_pt) {
    const std::wstring old_family = family_;
    const float        old_pt = font_pt_;
    family_ = family;
    font_pt_ = font_pt;
    if (build_fonts()) return true;
    family_ = old_family;
    font_pt_ = old_pt;
    return false;
}

std::vector<std::wstring> Renderer::monospace_fonts() const {
    std::vector<std::wstring>     names;
    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(dwrite_->GetSystemFontCollection(&collection))) return names;
    for (UINT32 i = 0; i < collection->GetFontFamilyCount(); ++i) {
        ComPtr<IDWriteFontFamily>       family;
        ComPtr<IDWriteFont>             font;
        ComPtr<IDWriteFont1>            font1;
        ComPtr<IDWriteLocalizedStrings> strings;
        if (FAILED(collection->GetFontFamily(i, &family)) ||
            FAILED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STRETCH_NORMAL,
                                                DWRITE_FONT_STYLE_NORMAL, &font)) ||
            FAILED(font.As(&font1)) || !font1->IsMonospacedFont() || font->IsSymbolFont())
            continue;
        BOOL letters = FALSE;
        if (FAILED(font->HasCharacter(L'M', &letters)) || !letters || FAILED(family->GetFamilyNames(&strings))) continue;
        UINT32 index = 0;
        BOOL   exists = FALSE;
        if (FAILED(strings->FindLocaleName(L"en-us", &index, &exists)) || !exists) index = 0;
        wchar_t name[128];
        if (SUCCEEDED(strings->GetString(index, name, 128))) names.emplace_back(name);
    }
    std::sort(names.begin(), names.end(),
              [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    return names;
}

// Everything is made first and only then put in place, so a failure half way
// leaves the renderer with the complete set it had.
bool Renderer::build_fonts() {
    const float em_px = font_pt_ * static_cast<float>(dpi_) / 72.0f;
    const float bar_em = std::max(9.0f, std::round(em_px * kBarFontScale));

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

    ComPtr<IDWriteFontFace>   faces[4];
    ComPtr<IDWriteTextFormat> formats[4];
    ComPtr<IDWriteTextFormat> bar_format;
    for (int i = 0; i < 4; ++i) {
        const DWRITE_FONT_WEIGHT weight = (i & 1) ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_REGULAR;
        const DWRITE_FONT_STYLE  style = (i & 2) ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;

        ComPtr<IDWriteFont> font;
        if (FAILED(family->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, style, &font))) return false;
        if (FAILED(font->CreateFontFace(&faces[i]))) return false;
        if (FAILED(dwrite_->CreateTextFormat(family_name, nullptr, weight, style, DWRITE_FONT_STRETCH_NORMAL, em_px,
                                             L"", &formats[i])))
            return false;
    }
    if (FAILED(dwrite_->CreateTextFormat(family_name, nullptr, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, bar_em, L"", &bar_format)))
        return false;

    used_family_ = family_name;
    em_px_ = em_px;
    bar_format_ = bar_format;
    for (int i = 0; i < 4; ++i) {
        faces_[i] = faces[i];
        formats_[i] = formats[i];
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

    // The title bar's text: one line, centred in its box, cut with an ellipsis.
    bar_cell_w_ = std::max(1, static_cast<int>(std::lround(static_cast<float>(gm.advanceWidth) * scale * bar_em / em_px_)));
    bar_format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    bar_format_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(bar_format_.Get(), &ellipsis))) {
        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        bar_format_->SetTrimming(&trimming, ellipsis.Get());
    }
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
    const int x = (static_cast<int>(width_) - scrollbar_width() - cols * cell_w_) / 2;
    const int y = (static_cast<int>(height_) - top_inset_ - rows * cell_h_) / 2;
    return POINT{std::max(0, x), top_inset_ + std::max(0, y)};
}

// --- Scrollbar: a strip at the right edge, in the terminal's background colour,
// --- with a thumb while there is history to scroll through.

int Renderer::scrollbar_width() const {
    return std::max(6, cell_w_);
}

bool Renderer::in_scrollbar(int x, int y) const {
    return y >= top_inset_ && x >= static_cast<int>(width_) - scrollbar_width();
}

void Renderer::scroll_thumb(int history, int rows, int offset, int& top, int& height) const {
    const int track = static_cast<int>(height_) - top_inset_;
    top = top_inset_;
    height = 0;
    if (history <= 0 || rows <= 0 || track <= 0) return;
    const long long total = static_cast<long long>(history) + rows;
    height = std::clamp(static_cast<int>(track * static_cast<long long>(rows) / total), std::min(track, 3 * cell_w_), track);
    offset = std::clamp(offset, 0, history);
    top += static_cast<int>(static_cast<long long>(track - height) * (history - offset) / history);
}

int Renderer::scroll_offset_at(int thumb_top, int history, int rows) const {
    int top, height;
    scroll_thumb(history, rows, 0, top, height);
    const int span = static_cast<int>(height_) - top_inset_ - height;
    if (height <= 0 || span <= 0) return 0;
    const long long pos = std::clamp(thumb_top - top_inset_, 0, span);
    return history - static_cast<int>((pos * history + span / 2) / span);
}

// Part `percent` of the way from one colour to another.
static uint32_t mix(uint32_t from, uint32_t to, uint32_t percent) {
    uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        const uint32_t a = from >> shift & 0xFF;
        const uint32_t b = to >> shift & 0xFF;
        out |= (a * (100 - percent) + b * percent) / 100 << shift;
    }
    return out;
}

void Renderer::draw_scrollbar(const Terminal& term, const FrameInfo& frame, int dim) {
    const float w = static_cast<float>(scrollbar_width());
    const float x = static_cast<float>(width_) - w;
    fill(x, static_cast<float>(top_inset_), w, static_cast<float>(height_) - static_cast<float>(top_inset_),
         mix(term.default_bg(), 0x000000, static_cast<uint32_t>(dim)));
    int top, height;
    scroll_thumb(frame.history, term.rows(), frame.scroll_offset, top, height);
    if (height > 0)
        fill(x + 1.0f, static_cast<float>(top), w - 2.0f, static_cast<float>(height),
             mix(frame.scroll_hot ? 0xA0A0A0 : 0x505050, 0x000000, static_cast<uint32_t>(dim)));
}

RECT Renderer::rows_rect(int first, int end, int cols, int rows) const {
    const POINT origin = grid_origin(cols, rows);
    return RECT{0, origin.y + first * cell_h_, static_cast<LONG>(width_), origin.y + end * cell_h_};
}

void Renderer::resize(UINT width, UINT height) {
    width_ = width;
    height_ = height;
    if (window_target_) window_target_->Resize(D2D1::SizeU(width, height));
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
            &window_target_)))
        return false;
    target_ = window_target_;
    retained_ = false;
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    if (FAILED(target_->CreateSolidColorBrush(color(0xFFFFFF), &brush_))) {
        window_target_.Reset();
        target_.Reset(); // a target without its brush is no use: try for both again next time
        return false;
    }
    return true;
}

void Renderer::fill(float x, float y, float w, float h, uint32_t rgb) {
    brush_->SetColor(color(rgb));
    target_->FillRectangle(D2D1::RectF(x, y, x + w, y + h), brush_.Get());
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

    // Fit inside the cell rectangle without enlarging, centred, on whole pixels
    // - or as close and as far to one side as the view says (zoom.h).
    const int    box_w = ov.cols * cell_w_;
    const int    box_h = ov.rows * cell_h_;
    const int    pic_w = ov.full_width > 0 ? ov.full_width : ov.width;
    const int    pic_h = ov.full_height > 0 ? ov.full_height : ov.height;
    const double scale = view_scale(ov.view, box_w, box_h, pic_w, pic_h, ov.grows);
    const int    img_w = std::max(1, static_cast<int>(std::lround(pic_w * scale)));
    const int    img_h = std::max(1, static_cast<int>(std::lround(pic_h * scale)));
    const float  box_x = static_cast<float>(origin.x + ov.col * cell_w_);
    const float  box_y = static_cast<float>(origin.y + ov.row * cell_h_);
    const bool   fitted = ov.view.zoom <= 0;
    const float  img_x = box_x + (fitted ? static_cast<float>((box_w - img_w) / 2)
                                         : static_cast<float>(std::floor(box_w / 2.0 - ov.view.cx * img_w + 0.5)));
    const float  img_y = box_y + (fitted ? static_cast<float>((box_h - img_h) / 2)
                                         : static_cast<float>(std::floor(box_h / 2.0 - ov.view.cy * img_h + 0.5)));
    const D2D1_RECT_F dest = D2D1::RectF(img_x, img_y, img_x + static_cast<float>(img_w), img_y + static_cast<float>(img_h));
    // Pixel for pixel, or each pixel a clean square when it is much enlarged;
    // smoothed in between; and made smaller with care, where plain smoothing
    // would leave a large photograph gritty.
    const bool exact = img_w == ov.width && img_h == ov.height;
    const bool squares = !ov.grows && img_w >= ov.width * 2;
    const auto mode = exact || squares ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> careful;
    if (img_w < ov.width) target_.As(&careful);

    // What shows where the picture is transparent, if not the cells: white, or
    // squares the size of a cell's width that start at the picture's corner
    // and do not grow with it.
    ID2D1Brush* behind = nullptr;
    if (ov.back == kBackWhite) {
        behind = brush_.Get(); // takes its colour where it is used: the brush is everybody's
    } else if (ov.back == kBackSquares) {
        if (!squares_) {
            const uint32_t four[4] = {0xFFFFFFFF, 0xFFCCCCCC, 0xFFCCCCCC, 0xFFFFFFFF};
            Microsoft::WRL::ComPtr<ID2D1Bitmap> two_by_two;
            const D2D1_BITMAP_PROPERTIES        props =
                D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            if (SUCCEEDED(target_->CreateBitmap(D2D1::SizeU(2, 2), four, 8, props, &two_by_two)))
                target_->CreateBitmapBrush(two_by_two.Get(),
                                           D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP,
                                                                       D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR),
                                           &squares_);
        }
        if (squares_) {
            const float side = static_cast<float>(std::max(cell_w_, 4));
            squares_->SetTransform(D2D1::Matrix3x2F::Scale(side, side) * D2D1::Matrix3x2F::Translation(img_x, img_y));
            behind = squares_.Get();
        }
    }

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
            if (behind) {
                if (behind == brush_.Get()) brush_->SetColor(color(0xFFFFFF));
                target_->FillRectangle(dest, behind);
            }
            if (careful)
                careful->DrawBitmap(overlay_bitmap_.Get(), &dest, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            else
                target_->DrawBitmap(overlay_bitmap_.Get(), dest, 1.0f, mode);
            target_->PopAxisAlignedClip();

            // Cells in a dialog's shadow: the picture stays, at half brightness.
            for (int k = run_start; k < c; ++k) {
                if (mask[k] != 2) continue;
                const int from = k;
                while (k + 1 < c && mask[k + 1] == 2) ++k;
                const float x0 = std::max(dest.left, box_x + static_cast<float>(from * cell_w_));
                const float x1 = std::min(dest.right, box_x + static_cast<float>((k + 1) * cell_w_));
                const float y0 = std::max(dest.top, y);
                const float y1 = std::min(dest.bottom, y + static_cast<float>(cell_h_));
                if (x1 <= x0 || y1 <= y0) continue;
                brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.5f));
                target_->FillRectangle(D2D1::RectF(x0, y0, x1, y1), brush_.Get());
            }
        }
    }
}

// The line about the picture: text in the colour of the blank cells it is
// written on. Where the program has written something itself, it stays away.
void Renderer::draw_info(const Terminal& term, const OverlayView& ov, POINT origin) {
    const int count = std::min(static_cast<int>(ov.info->size()), term.cols() - ov.info_col);
    CellView  cell;
    for (int i = 0; i < count; ++i) {
        term.get_cell(ov.info_row, ov.info_col + i, cell);
        if (cell.width != 1 || (cell.chars[0] != 0 && cell.chars[0] != U' ')) return;
    }
    for (int i = 0; i < count; ++i) {
        const wchar_t ch = (*ov.info)[static_cast<size_t>(i)];
        if (ch == L' ') continue;
        term.get_cell(ov.info_row, ov.info_col + i, cell);
        cell.chars[0] = ch;
        cell.chars[1] = 0;
        draw_fallback(cell, static_cast<float>(origin.x + (ov.info_col + i) * cell_w_),
                      static_cast<float>(origin.y + ov.info_row * cell_h_), 0);
    }
}

// Black or white, whichever can be read on that colour.
static uint32_t readable_on(uint32_t rgb) {
    const uint32_t light = (rgb >> 16 & 0xFF) * 299 + (rgb >> 8 & 0xFF) * 587 + (rgb & 0xFF) * 114;
    return light >= 128000 ? 0x000000 : 0xFFFFFF;
}

void Renderer::paint(const Terminal& term, const FrameInfo& frame) {
    if (!ensure_target()) return;
    const bool               focused = frame.focused;
    const OverlayView* const overlay = frame.overlay;
    // A message darkens what is under it by itself: not twice.
    const int                dim = focused || (frame.popup && frame.popup->kind == PopupKind::Message) ? 0 : frame.dim;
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
    // A bar or an underline the program asked for is what it gets.
    const CursorLook look = term.cursor_shape() == CursorShape::Underline ? CursorLook::Underline
                            : term.cursor_shape() == CursorShape::Bar     ? CursorLook::Bar
                                                                          : frame.cursor_look;

    LARGE_INTEGER t0{}, t1{}, t2{}, freq{};
    if (timed_) QueryPerformanceCounter(&t0);

    target_->BeginDraw();
    target_->SetTransform(D2D1::Matrix3x2F::Identity());
    const bool has_bar = bar_px() > 0 && frame.bar.tabs;
    if (!only_rows) {
        target_->Clear(color(term.default_bg()));
        if (has_bar && !bar_over_) draw_bar(frame.bar, focused);
    } else if (has_bar && !bar_over_ && frame.draw_bar) {
        draw_bar(frame.bar, focused);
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

        if (frame.match && r >= frame.match_row0 && r <= frame.match_row1) { // found text: black on amber
            const int from = std::max(0, r == frame.match_row0 ? frame.match_col0 : 0);
            const int to = std::min(cols - 1, r == frame.match_row1 ? frame.match_col1 : cols - 1);
            for (int c = from; c <= to; ++c) {
                row_[static_cast<size_t>(c)].fg = 0x000000;
                row_[static_cast<size_t>(c)].bg = 0xFFC83D;
            }
        }

        const bool     has_cursor = r == cursor_row;
        const uint32_t cursor_rgb = frame.cursor_colored ? frame.cursor_color : row_[static_cast<size_t>(cursor_col)].fg;
        const int      cursor_cells = row_[static_cast<size_t>(cursor_col)].width == 2 && cursor_col + 1 < cols ? 2 : 1;
        // The cell as it is inside a block: a colour of its own, or the text's and the background's swapped.
        const auto under_block = [&] {
            for (int c = cursor_col; c < cursor_col + cursor_cells; ++c) {
                CellView& cell = row_[static_cast<size_t>(c)];
                if (frame.cursor_colored) {
                    cell.bg = cursor_rgb;
                    cell.fg = readable_on(cursor_rgb);
                } else {
                    invert(cell);
                }
            }
        };
        if (has_cursor && focused && look == CursorLook::Block) under_block();
        if (has_cursor && focused && look == CursorLook::Soft)
            for (int c = cursor_col; c < cursor_col + cursor_cells; ++c) {
                CellView& cell = row_[static_cast<size_t>(c)];
                cell.bg = mix(cell.bg, cursor_rgb, 40);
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
            const float    w = cw * static_cast<float>(cursor_cells);
            const auto     frame_around = [&](uint32_t rgb, float t) {
                fill(x, y, w, t, rgb);
                fill(x, y + ch - t, w, t, rgb);
                fill(x, y + t, t, ch - 2 * t, rgb);
                fill(x + w - t, y + t, t, ch - 2 * t, rgb);
            };
            if (!focused) {
                frame_around(term.default_fg(), 1.0f); // thin and gray, whatever the look: the keyboard is elsewhere
            } else if (look == CursorLook::Outline) {
                frame_around(cursor_rgb, static_cast<float>(std::max(2, cell_w_ / 6)));
            } else if (look == CursorLook::Underline) {
                const float t = static_cast<float>(std::max(2, cell_h_ / 8));
                fill(x, y + ch - t, w, t, cursor_rgb);
            } else if (look == CursorLook::Bar) {
                const int least = term.cursor_shape() == CursorShape::Bar ? 1 : 2;
                fill(x, y, static_cast<float>(std::max(least, cell_w_ / 6)), ch, cursor_rgb);
            } else if (look == CursorLook::Half) {
                // The row once more, as it is inside a block, in the lower half of the cell only.
                under_block();
                const float top = y + std::floor(ch / 2);
                target_->PushAxisAlignedClip(D2D1::RectF(x, top, x + w, y + ch), D2D1_ANTIALIAS_MODE_ALIASED);
                target_->Clear(color(term.default_bg()));
                draw_row(term, cols, ox, y);
                target_->PopAxisAlignedClip();
            }
        }
        target_->PopAxisAlignedClip();
    }

    // The strip is outside the grid and cheap, so it is simply drawn every time:
    // a row that was redrawn cleared its piece of it.
    draw_scrollbar(term, frame, dim);

    if (overlay && overlay->bgra && overlay->mask && overlay->width > 0 && overlay->height > 0)
        {
            draw_overlay(term, *overlay, origin, only_rows);
            if (overlay->info && (!only_rows || only_rows[overlay->info_row])) draw_info(term, *overlay, origin);
        }
    else
        overlay_bitmap_.Reset(); // nothing to show: give the pixels back

    // Without the keyboard everything under the bar is darker. Only what this
    // frame has drawn: the other rows were darkened when they were.
    if (dim > 0) {
        const float right = static_cast<float>(static_cast<int>(width_) - scrollbar_width());
        brush_->SetColor(D2D1::ColorF(0x000000, static_cast<float>(dim) / 100.0f));
        if (!only_rows)
            target_->FillRectangle(D2D1::RectF(0.0f, static_cast<float>(top_inset_), right, static_cast<float>(height_)), brush_.Get());
        for (int r = 0; only_rows && r < rows; ++r) {
            const float y = oy + static_cast<float>(r) * ch;
            if (only_rows[r]) target_->FillRectangle(D2D1::RectF(0.0f, y, right, y + ch), brush_.Get());
        }
    }

    // The bar over the top of the grid: after the rows it covers, in full frames only.
    if (has_bar && bar_over_ && !only_rows) draw_bar(frame.bar, focused);

    // The rows under it may just have been drawn. It covers what it lies on, so once more does no harm.
    if (frame.notice) draw_notice(*frame.notice);

    // Over everything else. Not in a frame of a few rows: a message dims what is
    // under it, and dimming twice what an earlier frame left would darken it more.
    if (frame.popup && frame.popup->kind != PopupKind::None && !only_rows) draw_popup(*frame.popup);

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
        squares_.Reset();
        brush_.Reset();
        target_.Reset();
        window_target_.Reset();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

HBITMAP Renderer::new_bitmap(int width, int height) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    return CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
}

void Renderer::make_opaque(HBITMAP bitmap) {
    BITMAP info{};
    if (!GetObjectW(bitmap, sizeof(info), &info) || !info.bmBits) return;
    GdiFlush(); // what GDI has yet to draw
    auto* const  pixels = static_cast<uint32_t*>(info.bmBits);
    const size_t count = static_cast<size_t>(info.bmWidth) * static_cast<size_t>(info.bmHeight);
    for (size_t i = 0; i < count; ++i) pixels[i] |= 0xFF000000;
}

HBITMAP Renderer::picture(const Terminal& term, const FrameInfo& frame) {
    if (width_ == 0 || height_ == 0) return nullptr;
    const HBITMAP bitmap = new_bitmap(static_cast<int>(width_), static_cast<int>(height_));
    if (!bitmap) return nullptr;
    const HDC     dc = CreateCompatibleDC(nullptr);
    const HGDIOBJ old = SelectObject(dc, bitmap);
    const RECT    all{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    bool          drawn = false;

    ComPtr<ID2D1DCRenderTarget>  target;
    ComPtr<ID2D1SolidColorBrush> brush;
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    if (SUCCEEDED(d2d_->CreateDCRenderTarget(&props, &target)) && SUCCEEDED(target->BindDC(dc, &all)) &&
        SUCCEEDED(target->CreateSolidColorBrush(color(0xFFFFFF), &brush))) {
        target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        // What belongs to the window's target makes room while this one is drawn on.
        ComPtr<ID2D1RenderTarget>     window_target = std::move(target_);
        ComPtr<ID2D1SolidColorBrush>  window_brush = std::move(brush_);
        ComPtr<ID2D1Bitmap>           window_overlay = std::move(overlay_bitmap_);
        ComPtr<ID2D1BitmapBrush>      window_squares = std::move(squares_);
        ComPtr<ID2D1HwndRenderTarget> window_itself = std::move(window_target_); // paint() lets go of it if the device is lost
        const uint64_t                overlay_id = overlay_bitmap_id_;
        const bool                    retained = retained_;
        const bool                    timed = timed_;
        target_ = target;
        brush_ = brush;
        retained_ = false;
        timed_ = false;
        paint(term, frame);
        drawn = retained_;
        target_ = std::move(window_target);
        brush_ = std::move(window_brush);
        overlay_bitmap_ = std::move(window_overlay);
        squares_ = std::move(window_squares);
        window_target_ = std::move(window_itself);
        overlay_bitmap_id_ = overlay_id;
        retained_ = retained;
        timed_ = timed;
    }
    target.Reset(); // before the DC it is bound to
    SelectObject(dc, old);
    DeleteDC(dc);
    if (!drawn) {
        DeleteObject(bitmap);
        return nullptr;
    }
    make_opaque(bitmap);
    return bitmap;
}
