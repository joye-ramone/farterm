#pragma once

#include <vterm.h>

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

// One cell as the renderer wants it: colours resolved to RGB, reverse applied.
struct CellView {
    uint32_t chars[VTERM_MAX_CHARS_PER_CELL]; // zero-terminated codepoints; chars[0]==0 means blank
    uint32_t fg = 0;                          // 0xRRGGBB
    uint32_t bg = 0;                          // 0xRRGGBB
    uint8_t  width = 1;                       // 1, 2 (wide lead), or 0 (right half of a wide cell)
    bool     bold = false;
    bool     italic = false;
    bool     underline = false;
    bool     strike = false;
};

enum class CursorShape { Block, Underline, Bar };

// An image overlay request from the application:
//   OSC 9999 ; img ; col ; row ; cols ; rows ; path ST   show `path` in that cell rectangle
//   OSC 9999 ; clr ST                                    remove the image
// Coordinates are zero-based cells of the visible screen. The path is not
// validated here; the caller decides whether it may be opened.
struct ImageCommand {
    bool         clear = true;
    int          col = 0;
    int          row = 0;
    int          cols = 0;
    int          rows = 0;
    std::wstring path;
};

// What the configuration can change about a terminal.
struct TerminalOptions {
    uint32_t fg = 0xC0C0C0;
    uint32_t bg = 0x000000;
    // Classic Windows console palette, in ANSI order. ConPTY sends Far's 16 console
    // colours as SGR 30-37 / 90-97, so this is what makes Far look like Far.
    uint32_t palette[16] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0,
                            0x808080, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF};
    int      scrollback = 10000; // lines of history
};

// Terminal state: libvterm screen + our own compact scrollback and view offset.
// Single-threaded; everything runs on the UI thread.
class Terminal {
public:
    using WriteFn = void (*)(const char* data, size_t len, void* user);

    Terminal() = default;
    ~Terminal();
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;

    // `write` receives bytes the terminal must send to the child (query replies,
    // mouse and focus reports).
    bool init(int cols, int rows, const TerminalOptions& options, WriteFn write, void* user);
    void feed(const char* data, size_t len);
    void resize(int cols, int rows);

    int cols() const { return cols_; }
    int rows() const { return rows_; }

    // `view_row` is a row of the window, honouring the scrollback offset.
    void get_cell(int view_row, int col, CellView& out) const;
    // A row of the live screen, wherever the view is scrolled to.
    void get_screen_cell(int row, int col, CellView& out) const { get_cell(row + scroll_offset_, col, out); }
    uint32_t default_bg() const { return default_bg_; }
    uint32_t default_fg() const { return default_fg_; }

    bool        cursor_visible() const { return cursor_visible_; }
    CursorShape cursor_shape() const { return cursor_shape_; }
    int         cursor_view_row() const { return cursor_.row + scroll_offset_; } // may be >= rows()
    int         cursor_col() const { return cursor_.col; }

    // Scrollback view. Positive `lines` moves back in history.
    void scroll_lines(int lines);
    void scroll_to_bottom();
    int  scroll_offset() const { return scroll_offset_; }

    // True while the application asked for mouse reports (Far always does).
    bool mouse_reporting() const { return mouse_mode_ != VTERM_PROP_MOUSE_NONE; }
    bool alt_screen() const { return alt_screen_; }
    void mouse_move(int row, int col, VTermModifier mods);
    void mouse_button(int button, bool pressed, VTermModifier mods);
    void focus(bool gained);

    const std::wstring& title() const { return title_; }
    bool take_title_changed();
    // What has to be redrawn since the last call: everything (`all`), or the
    // window rows flagged in `rows` (one byte per row). False if nothing changed.
    bool take_damage(std::vector<uint8_t>& rows, bool& all);
    // The most recent image request since the last call, if any. Only one image
    // exists at a time, so older requests are simply superseded.
    bool take_image_command(ImageCommand& out);

private:
    // 12 bytes per stored cell; trailing blanks of a line are not stored at all.
    struct SbCell {
        uint32_t ch;       // first codepoint only (combining marks are dropped in history)
        uint32_t fg_attrs; // fg RGB in the low 24 bits, attribute bits above
        uint32_t bg_width; // bg RGB in the low 24 bits, width above
    };
    using SbLine = std::vector<SbCell>;

    static int  on_damage(VTermRect rect, void* user);
    static int  on_movecursor(VTermPos pos, VTermPos oldpos, int visible, void* user);
    static int  on_settermprop(VTermProp prop, VTermValue* val, void* user);
    static int  on_sb_pushline(int cols, const VTermScreenCell* cells, void* user);
    static int  on_sb_popline(int cols, VTermScreenCell* cells, void* user);
    static int  on_sb_clear(void* user);
    static void on_output(const char* s, size_t len, void* user);
    static int  on_osc(int command, VTermStringFragment frag, void* user);

    uint32_t to_rgb(VTermColor c) const;
    void     damage_rows(int first, int end); // screen rows [first, end)
    void     parse_image_osc();

    VTerm*       vt_ = nullptr;
    VTermScreen* screen_ = nullptr;
    VTermState*  state_ = nullptr;

    WriteFn write_ = nullptr;
    void*   write_user_ = nullptr;

    int cols_ = 0;
    int rows_ = 0;
    uint32_t default_fg_ = 0xC0C0C0;
    uint32_t default_bg_ = 0x000000;

    VTermPos    cursor_{0, 0};
    bool        cursor_visible_ = true;
    CursorShape cursor_shape_ = CursorShape::Block;
    int         mouse_mode_ = VTERM_PROP_MOUSE_NONE;
    bool        alt_screen_ = false;

    std::deque<SbLine> scrollback_;
    size_t             max_scrollback_ = 10000;
    int                scroll_offset_ = 0; // 0 = live screen; N = N lines back

    std::string  title_utf8_;
    std::wstring title_;
    bool         title_changed_ = false;

    std::vector<uint8_t> damage_rows_; // one flag per row
    bool                 damage_any_ = false;
    bool                 damage_all_ = true;

    std::string  osc_buf_; // body of the OSC 9999 being received
    bool         osc_overflow_ = false;
    ImageCommand image_cmd_;
    bool         image_cmd_pending_ = false;
};
