#pragma once

#include <vterm.h>

#include <cstdint>
#include <algorithm>
#include <deque>
#include <string>
#include <utility>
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
//   OSC 9999 ; back ; N ST                               what shows where the image is transparent:
//                                                        0 the cells under it, 1 white, 2 grey and white squares;
//                                                        it is about the image named last, and ends with it
//   OSC 9999 ; leave ST                                  the image goes once the screen has come to rest; until
//                                                        then the window stays as it is, whatever is drawn
//   OSC 9999 ; leave ; next ST                           the same, but another image is on its way: rest is not
//                                                        waited for, only that image (or "clr", or "leave")
// Coordinates are zero-based cells of the visible screen. The path is not
// validated here; the caller decides whether it may be opened.
// What a program says about a long job it is doing (OSC 9;4).
enum class ProgressState { None, Normal, Error, Indeterminate, Paused };

// What shows where a picture is transparent.
inline constexpr int kBackCells = 0;   // the cells under it: a panel's colour, the black of the full view
inline constexpr int kBackWhite = 1;
inline constexpr int kBackSquares = 2; // grey and white squares, as picture editors have them

// A word about the picture that is shown: look closer, move over it, what is behind it.
enum class ViewOp { None, Zoom, Fit, RealSize, Pan, Back, Leave, Ahead, Info };

struct ImageCommand {
    bool         clear = true;
    int          col = 0;
    int          row = 0;
    int          cols = 0;
    int          rows = 0;
    std::wstring path;

    ViewOp view = ViewOp::None; // not None: nothing above counts, but for the path of Ahead
    int    steps = 0;           // Zoom: steps closer, or back if negative...
    int    at_col = -1;         // ...about this cell of the grid; -1: about the middle of the picture's box
    int    at_row = -1;
    int    dx = 0;              // Pan: cells to the right and down
    int    dy = 0;
    bool   next = false;        // Leave: another picture is on its way
    int    back = 0;            // Back: what is behind the picture (kBack...)
    int    info_col = -1;       // Info: the cell a line about the picture starts at; -1: no such line
    int    info_row = -1;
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

// One stored cell of history: 12 bytes. Trailing blanks of a line are not stored at all.
struct HistoryCell {
    uint32_t ch;       // first codepoint only (combining marks are dropped in history)
    uint32_t fg_attrs; // fg RGB in the low 24 bits, attribute bits above
    uint32_t bg_width; // bg RGB in the low 24 bits, width above (0 = right half of a wide cell)
};

// One row of history. `cont` marks a row that continues the row above it: the
// text wrapped there, so the two are one line and are cut again at a new width.
struct HistoryLine {
    std::vector<HistoryCell> cells;
    bool                     cont = false;
};

// A piece of text found by Terminal::find. Rows count from the oldest history
// line; both ends are inclusive.
struct TextMatch {
    int row0 = 0;
    int col0 = 0;
    int row1 = 0;
    int col1 = 0;
};

// Terminal state: libvterm screen + our own compact scrollback and view offset.
// Single-threaded; everything runs on the UI thread.
//
// Resizing: under ConPTY the console host re-wraps the visible screen itself and
// sends it again, so the screen is left to it. What it cannot know about is the
// history above the screen - that is re-wrapped here, and the rows the narrower
// or shorter screen has no room for are moved into history first.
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
    // Other colours and another limit for the history, for what is there already too.
    void set_options(const TerminalOptions& options);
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
    void scroll_to(int offset); // lines back from the live screen
    void scroll_to_bottom();
    int  scroll_offset() const { return scroll_offset_; }
    int  history_size() const { return static_cast<int>(scrollback_.size()); }
    // History and screen as one run of rows, the oldest history line being row 0.
    int  total_rows() const { return history_size() + rows_; }
    int  view_row_of(int total_row) const { return total_row - history_size() + scroll_offset_; }
    // How many history lines have been dropped at the old end so far. A row's
    // number plus this is a name for it that survives the dropping.
    uint64_t history_dropped() const { return sb_dropped_; }
    // True if the text of this window row runs on into the next row, and how
    // many cells of the row then belong to the line.
    bool wraps_to_next(int view_row) const;
    int  wrapped_cells(int view_row) const;

    // Looks for `needle` (letter case ignored) through history and screen,
    // towards older text if `backward`. Only matches that start strictly before
    // (after, going forward) the given position count; a position outside the
    // rows means "from the very end" / "from the very start". Text that wraps
    // over several rows is searched as one line.
    bool find(const std::u32string& needle, int from_row, int from_col, bool backward, TextMatch& out) const;

    // True while the application asked for mouse reports (Far always does).
    bool mouse_reporting() const { return mouse_mode_ != VTERM_PROP_MOUSE_NONE; }
    bool alt_screen() const { return alt_screen_; }
    // The program wants pasted text as one block, between two marks (CSI ?2004h).
    bool takes_blocks();

    // A program that takes the mouse may say what the history is to it
    // (OSC 9999;scroll;N - Far's plugin does): 0, the whole window is its own
    // screen and the history has no place in it (Far with panels); 1, the screen
    // continues the history, which the wheel should scroll (Far with the panels
    // off). The word counts only while the program takes the mouse, so it cannot
    // outlive the program.
    // The history is not shown, scrolled to or searched.
    bool history_hidden() const { return alt_screen_ || (mouse_reporting() && scroll_hint_ == 0); }
    // The wheel and PgUp/PgDn are the history's although the program takes the mouse.
    bool scrolls_history() const { return !alt_screen_ && mouse_reporting() && scroll_hint_ == 1; }
    // While the history is scrolled that way, this many cells at the right end
    // of the program's top row stay in the corner of the window instead of
    // moving with the row (OSC 9999;clock;N - Far's clock).
    int  pinned_cells() const { return scrolls_history() && scroll_offset_ > 0 ? std::min(pinned_, cols_) : 0; }
    // ...and this many rows at the bottom of its screen stay at the bottom of
    // the window (OSC 9999;keybar;N - Far's key bar).
    int  pinned_rows() const { return scrolls_history() && scroll_offset_ > 0 ? std::min(pinned_rows_, rows_ - 1) : 0; }
    void mouse_move(int row, int col, VTermModifier mods);
    void mouse_button(int button, bool pressed, VTermModifier mods);
    void focus(bool gained);

    const std::wstring& title() const { return title_; }
    bool take_title_changed();
    // What has to be redrawn since the last call: everything (`all`), or the
    // window rows flagged in `rows` (one byte per row). False if nothing changed.
    bool take_damage(std::vector<uint8_t>& rows, bool& all);
    // The next image request, if any. Only one image exists at a time, so a
    // request for one supersedes everything before it; the words about the
    // picture that is shown (ViewOp) follow it in the order they came.
    bool take_image_command(ImageCommand& out);
    // "Show my tab" (OSC 9999;front;CODE): taken only with the code the tab's
    // programs were given, so that text which is merely printed cannot say it.
    void set_code(std::string code) { code_ = std::move(code); }
    bool take_front_asked() { return std::exchange(front_asked_, false); }
    // Far has the tab: its plugin has said so, and has not taken it back.
    bool far_here() const { return scroll_hint_ >= 0; }
    // What the program reports about itself: the progress of a long job
    // (OSC 9;4;state;percent) and the folder it is in (OSC 9;9;path, or
    // OSC 7;file://...). Far sends all of these. take_report_changed() is true
    // once after either has changed.
    ProgressState       progress_state() const { return progress_state_; }
    int                 progress_percent() const { return progress_percent_; }
    const std::wstring& reported_dir() const { return reported_dir_; }
    bool                take_report_changed();

private:
    static int  on_damage(VTermRect rect, void* user);
    static int  on_movecursor(VTermPos pos, VTermPos oldpos, int visible, void* user);
    static int  on_settermprop(VTermProp prop, VTermValue* val, void* user);
    static int  on_sb_pushline(int cols, const VTermScreenCell* cells, bool continuation, void* user);
    static int  on_sb_clear(void* user);
    static void on_output(const char* s, size_t len, void* user);
    static int  on_osc(int command, VTermStringFragment frag, void* user);

    uint32_t to_rgb(VTermColor c) const;

    // A program that draws its own screen over the output of others (Far's
    // panels) puts that output back from a copy it read from the console, and
    // the console only gives it the sixteen colours: text in any other colour
    // comes back in the nearest of them. The terminal still knows better. It
    // keeps the screen as it was when the program took the mouse, and when the
    // program puts the output back - its plugin says so, or it lets go of the
    // mouse to run a command or to leave - the rows that read as they did then,
    // now in plain colours, get their old colours again.
    // Only for a program whose plugin has spoken (OSC 9999;scroll).
    void keep_screen();
    void drop_kept();
    bool restore_kept();  // false: not now (the cursor may be in the middle of a wrap)
    void settle_kept();   // after a piece of output
    VTermScreenCell* kept_row(int row);
    void     damage_rows(int first, int end); // screen rows [first, end)
    void     parse_image_osc();

    HistoryCell history_cell(const VTermScreenCell& c) const;
    // The cells of a screen row up to the last one that is not plain background.
    void        read_screen_row(int row, std::vector<VTermScreenCell>& scratch, HistoryLine& out) const;
    // Appends a row to history. `width` is the screen's width; `exact` says the
    // row holds all of its cells (it is not a screen row with its blanks cut off).
    void        history_append(HistoryLine&& line, int width, bool exact);
    bool        push_overflow(int new_cols, int new_rows);
    void        rewrap_history(int cols, size_t& anchor);
    bool        row_continues(int total_row) const; // continues the row above it
    void        row_text(int total_row, std::vector<uint32_t>& text, std::vector<int>& rows, std::vector<int>& cols) const;

    VTerm*       vt_ = nullptr;
    VTermScreen* screen_ = nullptr;
    VTermState*  state_ = nullptr;

    WriteFn write_ = nullptr;
    void*   write_user_ = nullptr;
    bool    asking_ = false;   // see takes_blocks
    bool    answered_ = false;

    int cols_ = 0;
    int rows_ = 0;
    void     set_colors(const TerminalOptions& options);
    uint32_t default_fg_ = 0xC0C0C0;
    uint32_t default_bg_ = 0x000000;
    uint32_t palette_[16] = {};

    VTermPos    cursor_{0, 0};
    bool        cursor_visible_ = true;
    CursorShape cursor_shape_ = CursorShape::Block;
    int         mouse_mode_ = VTERM_PROP_MOUSE_NONE;
    bool        alt_screen_ = false;

    std::deque<HistoryLine> scrollback_;
    size_t                  max_scrollback_ = 10000;
    int                     scroll_offset_ = 0; // 0 = live screen; N = N lines back
    int                     scroll_hint_ = -1;  // what the program said about the history: -1 nothing, 0, 1
    int                     pinned_ = 0;        // cells of the top row's right end that do not scroll (the program's clock)
    int                     pinned_rows_ = 0;   // rows at the bottom that do not scroll (its key bar)

    std::vector<VTermScreenCell> kept_;         // the screen when the program took the mouse; empty = none
    std::vector<std::pair<VTermColor, VTermColor>> kept_map_; // its colours, and what they were seen to come back as
    int      kept_cols_ = 0;
    int      kept_rows_ = 0;
    int      kept_top_ = 0;           // which of its rows is the top one: it scrolls with the screen
    bool     restores_ = false;       // the program's plugin has spoken: colours are put back
    bool     restores_last_ = false;  // ...and has taken its word back: once more, when the mouse is let go
    bool     restore_wanted_ = false;
    uint64_t restore_until_ = 0;      // ...and after every piece of output until then (tick count)
    bool     kept_pushed_ = false;    // a row went into history since the mouse was let go
    uint64_t kept_until_ = 0;         // the mouse was let go: the copy is good until then (tick count); 0 = still held
    uint8_t  scan_ = 0;               // where feed() is in a "CSI ? ... l" sequence
    std::string             cut_char_;           // the first bytes of a character the output was cut in
    uint64_t                sb_dropped_ = 0;
    bool                    sb_locked_ = false;  // resizing: libvterm must not add rows to history
    // Whether the newest history row holds all of its cells. A row that came
    // off the screen had its trailing blanks cut off; a row cut here did not.
    bool                    last_exact_ = true;
    // The top screen row continues the last history row. Known from a resize of
    // our own that cut a wrapped line there; the console host, which then sends
    // the screen again, starts that row as if it were a new line.
    bool                    top_cont_ = false;

    std::string  title_utf8_;
    std::wstring title_;
    bool         title_changed_ = false;

    std::vector<uint8_t> damage_rows_; // one flag per row
    bool                 damage_any_ = false;
    bool                 damage_all_ = true;

    std::string  osc_buf_; // body of the OSC being received (9999, 9 or 7)
    bool         osc_overflow_ = false;
    void         parse_status_osc();
    // Whether a row really continues the one above it (see row_ends_blank in the .cpp).
    bool         row_ends_blank(int row) const;
    bool         history_ends_blank(int cols) const;
    bool         screen_row_continues(int row) const;
    bool         top_joins_history() const;
    void         parse_dir_osc();
    ProgressState progress_state_ = ProgressState::None;
    int           progress_percent_ = 0;
    std::wstring  reported_dir_;
    bool          report_changed_ = false;
    std::vector<ImageCommand> image_cmds_;
    std::string               code_;                // see set_code
    bool                      front_asked_ = false;
};
