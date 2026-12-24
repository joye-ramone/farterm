#pragma once

#include "config.h"
#include "terminal.h"
#include "zoom.h"

#include <windows.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

// An image laid over a rectangle of cells. The image is fitted inside the
// rectangle (never enlarged, unless it `grows`) and centred, unless `view` says to look closer;
// `mask` says which cells it may cover.
struct OverlayView {
    int            col = 0;
    int            row = 0;
    int            cols = 0;
    int            rows = 0;
    const uint8_t* mask = nullptr;   // cols * rows, row-major; 0 = no image on this cell, 1 = image, 2 = image in shadow
    const uint8_t* bgra = nullptr;   // premultiplied BGRA32
    int            width = 0;
    int            height = 0;
    uint64_t       pixels_id = 0;    // changes whenever the pixels do
    int            full_width = 0;   // the picture's own size, which `view` is about
    int            full_height = 0;
    bool           grows = false;    // a drawn picture (SVG): enlarged to fill the rectangle, and never shown as squares
    PictureView    view;
    int            back = 0;         // what shows where the picture is transparent (kBack... in terminal.h)
    const std::wstring* info = nullptr; // a line about the picture, written on the cells from here on if they are blank
    int            info_col = 0;
    int            info_row = 0;
};

// A part of the title bar.
enum class BarPart { None, Tab, TabClose, New, Earlier, Later, Find, Min, Max, Close };

struct BarHit {
    BarPart part = BarPart::None; // None = bare bar: the window is dragged by it
    int     tab = -1;             // for Tab and TabClose
    bool    operator==(const BarHit&) const = default;
};

// What the title bar shows: the tabs on the left (each with a cross to close
// it), arrows when they do not all fit, the "+", the search box while a search
// is on, and the window buttons on the right.
// A tab's progress line. state: 0 none, 1 percent, 2 error, 3 busy without a percentage, 4 paused.
struct TabProgress {
    uint8_t state = 0;
    uint8_t percent = 0;
};

struct BarState {
    const std::vector<std::wstring>* tabs = nullptr;
    const std::vector<TabProgress>*  progress = nullptr; // one per tab, or null
    int                 active = 0;
    int                 first = 0;       // first tab shown when they do not all fit
    BarHit              hot;             // the part under the pointer...
    bool                pressed = false; // ...and whether it is being pressed
    int                 edit_tab = -1;   // the tab whose name is being typed, with what was typed so far
    const std::wstring* edit_text = nullptr;
    bool                find = false;    // the search box, with the text looked for
    const std::wstring* find_text = nullptr;
    bool                find_failed = false;
    bool                maximized = false; // the middle window button shows "restore"
};

// A popup drawn over the grid, by farterm itself: a menu (a column of entries)
// or a message with buttons. A message keeps the rest of the window dimmed.
enum class PopupKind { None, Menu, Message };

struct PopupState {
    PopupKind                 kind = PopupKind::None;
    std::vector<std::wstring> items;         // the menu's entries ("text\tkey": the key is at the right), or the message's buttons
    std::wstring              title;         // message only
    std::wstring              text;          // message only; may have several lines
    bool                      error = false; // message only: it reports a failure
    bool                      input = false; // message only: there is a field to type in...
    std::wstring              value;         // ...with this in it...
    bool                      fresh = false; // ...which the first character typed replaces
    int                       split = 0;     // menu only: a line is drawn above this entry (0 = none)
    int                       first = 0;     // menu only: the first entry shown when they do not all fit (those after `split` always are)
    std::wstring              note;          // menu only: a line of text under the entries
    POINT                     pointer{};     // menu only: where on the screen the pointer was: a menu that moves under it lights nothing
    bool                      centred = false; // menu only: in the middle of the window...
    int                       x = 0;         // ...or with its top left corner here, where it fits
    int                       y = 0;
    int                       current = 0;   // the entry or button the keyboard is on
    int                       hot = -1;      // message only: the button under the pointer...
    bool                      pressed = false; // ...and whether it is being pressed
};

// Where a popup's parts are, in client pixels.
struct PopupLayout {
    RECT              box{};
    RECT              title{}; // message only, like `text`
    RECT              text{};
    RECT              input{}; // only if there is one
    std::vector<RECT> items; // empty for an entry that is not shown
    int               first = 0;   // menu only: the entries shown of those that scroll
    int               visible = 0;
    int               line_y = 0;  // menu only: the line between its two parts, 0 = none
};

// A line in the top right corner of the grid, with a button and a cross (notice.cpp).
enum class NoticePart { None, Text, Button, Close };
struct Notice {
    std::wstring text;
    std::wstring button;        // empty: there is none
    bool         error = false; // it reports a failure
    NoticePart   hot = NoticePart::None; // under the pointer...
    NoticePart   pressed = NoticePart::None;
};

// Where its parts are, in client pixels. A button that is not there has no width.
struct NoticeLayout {
    RECT box{};
    RECT text{};
    RECT button{};
    RECT close{};
};

// Everything about one frame that is not the terminal's own state.
struct FrameInfo {
    bool               focused = false;
    int                dim = 0;             // without the keyboard: how much darker, in percent
    bool               cursor_on = true;    // false in the dark half of a blink
    CursorLook         cursor_look = CursorLook::Block; // these three: see Config
    bool               cursor_colored = false;
    uint32_t           cursor_color = 0;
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

    // Found text, marked in its own colour: cells (row0, col0) .. (row1, col1) of the window.
    bool match = false;
    int  match_row0 = 0;
    int  match_col0 = 0;
    int  match_row1 = 0;
    int  match_col1 = 0;

    // Scrollbar: lines of history above the screen (0 = no thumb) and how far
    // back the view is.
    int  history = 0;
    int  scroll_offset = 0;
    bool scroll_hot = false; // the pointer is on it

    // Title bar. Drawn in full frames, and on its own when `draw_bar` is set.
    BarState bar;
    bool     draw_bar = false;

    // The menu or message over the grid. Only full frames draw it.
    const PopupState* popup = nullptr;
    const Notice*     notice = nullptr; // under it, in every frame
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
    bool set_font(const std::wstring& family, float font_pt);
    const std::wstring& font_family() const { return family_; }
    const std::wstring& font_used() const { return used_family_; } // the one found: `family`, or one of the built-in list
    // The installed fonts whose characters are all equally wide, by name.
    std::vector<std::wstring> monospace_fonts() const;
    float font_pt() const { return font_pt_; }
    void set_frames(FrameLines lines, bool round) {
        frame_lines_ = lines;
        frame_round_ = round;
    }
    void resize(UINT width, UINT height);
    void paint(const Terminal& term, const FrameInfo& frame);
    // The same frame, whole, in a bitmap instead of the window, which stays as it
    // is. The caller deletes it. Null: it could not be drawn, or the window has had no size yet.
    HBITMAP picture(const Terminal& term, const FrameInfo& frame);
    static HBITMAP new_bitmap(int width, int height); // 32 bits, top row first
    static void    make_opaque(HBITMAP bitmap);       // GDI and Direct2D leave the fourth byte at 0

    // The title bar lives in a strip above the grid. Inset 0 = no bar...
    void set_top_inset(int pixels) { top_inset_ = pixels; }
    int  top_inset() const { return top_inset_; }
    // ...unless only the box something is typed in is shown, over the top right
    // corner of the grid (full screen, which has no bar).
    void set_bar_over(bool over) { bar_over_ = over; }
    bool bar_over() const { return bar_over_; }
    int  bar_px() const { return bar_over_ ? bar_height() : top_inset_; } // the bar's height as it is now
    RECT over_box() const;                                                 // that box
    bool in_bar(int x, int y) const;                                       // is this point the bar's (or the box's)?
    int  bar_height() const;
    int  button_width() const; // one window button
    // Where things are in the bar, for `count` tabs.
    struct BarLayout {
        int  tab_w = 0;        // width of one tab
        int  first = 0;        // first tab shown
        int  shown = 0;        // number of tabs shown
        int  tabs_end = 0;     // x just past the last tab
        bool overflow = false; // not all tabs fit: two arrows follow the tabs
        int  side = 0;         // width of an arrow and of the "+"
        int  new_x = 0;        // the "+"
        int  find_x = 0;       // the search box
        int  find_w = 0;
        int  buttons_x = 0;    // the three window buttons
    };
    BarLayout bar_layout(int count, int first, bool find) const;
    // What a point of the client area is on, if it is in the bar.
    BarHit bar_at(int x, int y, int count, int first, bool find) const;

    PopupLayout popup_layout(const PopupState& popup) const;
    NoticeLayout notice_layout(const Notice& notice) const;

    // The scrollbar is a strip at the right edge, beside the grid.
    int  scrollbar_width() const;
    bool in_scrollbar(int x, int y) const;
    // The thumb for `history` lines above a screen of `rows`, viewed `offset`
    // lines back. Height 0: there is nothing to scroll.
    void scroll_thumb(int history, int rows, int offset, int& top, int& height) const;
    // The offset that puts the top of the thumb at `thumb_top`.
    int  scroll_offset_at(int thumb_top, int history, int rows) const;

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
    static D2D1_COLOR_F color(uint32_t rgb) { return D2D1::ColorF(rgb, 1.0f); } // 0xRRGGBB, opaque
    // Draws U+2500..U+259F as pixel-aligned rectangles instead of font glyphs, so
    // frames join exactly and block elements tile without seams. Returns false
    // for the few shapes left to the font (arcs, diagonals).
    bool   draw_box_char(uint32_t codepoint, int x0, int y0, int w, uint32_t rgb);
    void   draw_row(const Terminal& term, int cols, float ox, float y);
    void   draw_fallback(const CellView& cell, float x, float y, int face);
    void   draw_info(const Terminal& term, const OverlayView& overlay, POINT origin);
    void   draw_overlay(const Terminal& term, const OverlayView& overlay, POINT origin, const uint8_t* only_rows);
    void   draw_bar(const BarState& bar, bool focused);
    void   draw_entry(const std::wstring& text, float x, float y, float w, float h, uint32_t rgb);
    void   draw_scrollbar(const Terminal& term, const FrameInfo& frame, int dim);
    void   close_box(const BarLayout& l, int slot, int& x, int& y, int& size) const;
    void   draw_popup(const PopupState& popup);
    void   draw_notice(const Notice& notice);
    // Text in the bar's font. A width of 0 means one line of any length.
    Microsoft::WRL::ComPtr<IDWriteTextLayout> ui_text(const std::wstring& text, float width, float height, bool wrap,
                                                      bool centred) const;
    SIZE   ui_text_size(const std::wstring& text, float wrap_width) const;

    HWND hwnd_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1Factory>          d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory>        dwrite_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> window_target_;
    Microsoft::WRL::ComPtr<ID2D1RenderTarget>     target_;         // what is drawn on: window_target_, or a bitmap while picture() draws
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>  brush_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>           overlay_bitmap_; // belongs to target_
    uint64_t                                      overlay_bitmap_id_ = 0;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush>      squares_;        // grey and white squares; belongs to target_
    bool                                          retained_ = false; // target_ holds the previous frame
    bool                                          timed_ = false;
    double                                        last_draw_ms_ = 0.0;
    double                                        last_present_ms_ = 0.0;

    // Index = bold | italic << 1.
    Microsoft::WRL::ComPtr<IDWriteFontFace>   faces_[4];
    Microsoft::WRL::ComPtr<IDWriteTextFormat> formats_[4]; // font-fallback path
    Microsoft::WRL::ComPtr<IDWriteTextFormat> bar_format_; // title bar text: the same family, smaller
    int                                       bar_cell_w_ = 7; // advance of one character in it
    std::vector<UINT16>                       glyph_cache_[4]; // BMP codepoint -> glyph index
    UINT16                                    space_glyph_[4] = {};

    std::wstring family_;
    std::wstring used_family_;
    int          top_inset_ = 0;
    bool         bar_over_ = false;
    float font_pt_ = 12.0f;
    UINT  dpi_ = 96;
    float em_px_ = 16.0f;
    int   cell_w_ = 8;
    int   cell_h_ = 16;
    int   baseline_ = 12;
    int   underline_y_ = 14;
    int   strike_y_ = 8;
    int   line_thickness_ = 1;
    FrameLines frame_lines_ = FrameLines::Normal;
    bool  frame_round_ = false;
    int   box_stroke_ = 1; // light box-drawing line, in pixels
    int   box_gap_ = 2;    // space between the two strokes of a double line
    UINT  width_ = 0;
    UINT  height_ = 0;

    // Scratch buffers reused across rows and frames.
    std::vector<CellView> row_;
    std::vector<UINT16>   glyphs_;
    std::vector<FLOAT>    advances_;
};
