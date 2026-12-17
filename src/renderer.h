#pragma once

#include "terminal.h"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

// An image laid over a rectangle of cells. The image is fitted inside the
// rectangle (never enlarged) and centred; `mask` says which cells it may cover.
struct OverlayView {
    int            col = 0;
    int            row = 0;
    int            cols = 0;
    int            rows = 0;
    const uint8_t* mask = nullptr;   // cols * rows, row-major; non-zero = draw the image on this cell
    const uint8_t* bgra = nullptr;   // premultiplied BGRA32
    int            width = 0;
    int            height = 0;
    uint64_t       pixels_id = 0;    // changes whenever the pixels do
};

// Everything about one frame that is not the terminal's own state.
struct FrameInfo {
    bool               focused = false;
    bool               cursor_on = true;    // false in the dark half of a blink
    const OverlayView* overlay = nullptr;
    // One byte per row: limits the work to the flagged rows and keeps the rest of
    // the previous frame. Null, or a target with nothing to keep yet, draws everything.
    const uint8_t*     only_rows = nullptr;

    // Selected text: a stream of cells from (row0, col0) to (row1, col1), inclusive.
    bool selection = false;
    int  sel_row0 = 0;
    int  sel_col0 = 0;
    int  sel_row1 = 0;
    int  sel_col1 = 0;

    // Title bar: the tabs on the left, the window buttons on the right. Drawn in
    // full frames, and on its own when `draw_bar` is set.
    const std::vector<std::wstring>* tabs = nullptr;
    int                              active_tab = 0;
    bool                             draw_bar = false;
    bool                             maximized = false;   // the middle button shows "restore"
    int                              hot_button = -1;     // Renderer::kBar* under the pointer, else kBarNone
    bool                             button_down = false; // ...and it is being pressed
};

// Direct2D / DirectWrite cell-grid renderer bound to one HWND.
//
// Works in physical pixels (the render target is fixed at 96 DPI and the font is
// scaled instead), so every cell edge lands on a pixel boundary.
class Renderer {
public:
    // `family` is tried first; the built-in list of monospace fonts follows.
    bool init(HWND hwnd, const std::wstring& family, float font_pt, UINT dpi);
    bool set_dpi(UINT dpi);
    bool set_font_pt(float font_pt);
    float font_pt() const { return font_pt_; }
    void resize(UINT width, UINT height);
    void paint(const Terminal& term, const FrameInfo& frame);

    // The title bar lives in a strip above the grid. Inset 0 = no bar.
    void set_top_inset(int pixels) { top_inset_ = pixels; }
    int  top_inset() const { return top_inset_; }
    int  bar_height() const;
    int  button_width() const; // one window button
    static constexpr int kBarNone = -1;  // bare bar: the window is dragged by it
    static constexpr int kBarNew = -2;   // the "+"
    static constexpr int kBarMin = -3;
    static constexpr int kBarMax = -4;
    static constexpr int kBarClose = -5;
    // What a point of the bar is on: a tab index (>= 0) or one of the kBar* values.
    int  bar_at(int x, int y, int tab_count) const;

    // Timing of the last paint, for the FARTERM_PERF log. With `timed` on, the
    // drawing is flushed to the GPU before presenting so the two can be told apart.
    void   set_timed(bool timed) { timed_ = timed; }
    double last_draw_ms() const { return last_draw_ms_; }       // issuing and flushing the drawing
    double last_present_ms() const { return last_present_ms_; } // EndDraw: present, including any wait

    int cell_width() const { return cell_w_; }
    int cell_height() const { return cell_h_; }
    // Top-left pixel of a cols x rows grid, centred in the client area.
    POINT grid_origin(int cols, int rows) const;
    // The full-width band of the client area that holds rows [first, end).
    RECT rows_rect(int first, int end, int cols, int rows) const;

private:
    bool   build_fonts();
    bool   ensure_target();
    UINT16 glyph_for(int face, uint32_t codepoint);
    void   fill(float x, float y, float w, float h, uint32_t rgb);
    // Draws U+2500..U+259F as pixel-aligned rectangles instead of font glyphs, so
    // frames join exactly and block elements tile without seams. Returns false
    // for the few shapes left to the font (arcs, diagonals).
    bool   draw_box_char(uint32_t codepoint, int x0, int y0, int w, uint32_t rgb);
    void   draw_row(const Terminal& term, int cols, float ox, float y);
    void   draw_fallback(const CellView& cell, float x, float y, int face);
    void   draw_overlay(const Terminal& term, const OverlayView& overlay, POINT origin, const uint8_t* only_rows);
    void   draw_bar(const FrameInfo& frame);
    int    tab_width(int count) const;

    HWND hwnd_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1Factory>          d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory>        dwrite_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>  brush_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>           overlay_bitmap_; // belongs to target_
    uint64_t                                      overlay_bitmap_id_ = 0;
    bool                                          retained_ = false; // target_ holds the previous frame
    bool                                          timed_ = false;
    double                                        last_draw_ms_ = 0.0;
    double                                        last_present_ms_ = 0.0;

    // Index = bold | italic << 1.
    Microsoft::WRL::ComPtr<IDWriteFontFace>   faces_[4];
    Microsoft::WRL::ComPtr<IDWriteTextFormat> formats_[4]; // font-fallback path
    std::vector<UINT16>                       glyph_cache_[4]; // BMP codepoint -> glyph index
    UINT16                                    space_glyph_[4] = {};

    std::wstring family_;
    int          top_inset_ = 0;
    float font_pt_ = 12.0f;
    UINT  dpi_ = 96;
    float em_px_ = 16.0f;
    int   cell_w_ = 8;
    int   cell_h_ = 16;
    int   baseline_ = 12;
    int   underline_y_ = 14;
    int   strike_y_ = 8;
    int   line_thickness_ = 1;
    int   box_stroke_ = 1; // light box-drawing line, in pixels
    int   box_gap_ = 2;    // space between the two strokes of a double line
    UINT  width_ = 0;
    UINT  height_ = 0;

    // Scratch buffers reused across rows and frames.
    std::vector<CellView> row_;
    std::vector<UINT16>   glyphs_;
    std::vector<FLOAT>    advances_;
};
