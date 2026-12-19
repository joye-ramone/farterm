#include "terminal.h"

#include <windows.h>

#include <algorithm>
#include <cstring>

namespace {

// How long after the program's word the screen is still looked at for output
// that lost its colours (see Terminal::keep_screen).
constexpr uint64_t kRestoreMs = 1000;
constexpr uint32_t kWideContinuation = static_cast<uint32_t>(-1); // libvterm's marker for the right half
constexpr size_t   kMaxTitleBytes = 4096;                         // what is kept of a window title

constexpr uint32_t kAttrBold = 1u << 24;
constexpr uint32_t kAttrItalic = 1u << 25;
constexpr uint32_t kAttrUnderline = 1u << 26;
constexpr uint32_t kAttrStrike = 1u << 27;

VTermColor make_color(uint32_t rgb) {
    VTermColor c;
    vterm_color_rgb(&c, static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb));
    return c;
}

uint32_t cell_width(const HistoryCell& c) {
    return c.bg_width >> 24;
}

// How many cells of a row are left once the ones that would draw as plain
// background anyway are dropped from its end.
int used_cells(const VTermScreenCell* cells, int cols) {
    int used = cols;
    while (used > 0) {
        const VTermScreenCell& c = cells[used - 1];
        const bool blank = (c.chars[0] == 0 || c.chars[0] == ' ') && VTERM_COLOR_IS_DEFAULT_BG(&c.bg) &&
                           !c.attrs.reverse && !c.attrs.underline && !c.attrs.strike;
        if (!blank) break;
        --used;
    }
    return used;
}

// Where the row that starts at `begin` ends when rows are `cols` cells wide. A
// wide character is never cut in two, and a row always takes at least one character.
size_t row_end(const std::vector<HistoryCell>& cells, size_t begin, int cols) {
    size_t k = begin;
    int    fill = 0;
    while (k < cells.size()) {
        const bool wide = cell_width(cells[k]) == 2 && k + 1 < cells.size() && cell_width(cells[k + 1]) == 0;
        const int  span = wide ? 2 : 1;
        if (fill > 0 && fill + span > cols) break;
        fill += span;
        k += static_cast<size_t>(span);
    }
    return k;
}

// Cuts rows again for a width of `cols`: rows joined by `cont` are one line.
// Rows that need no change are moved, not copied. `anchor`, if given, is a row
// of `in` and becomes the row of `out` that holds that row's first cell.
template <class In, class Out>
void rewrap_rows(In& in, int cols, Out& out, size_t* anchor) {
    const size_t             n = in.size();
    std::vector<HistoryCell> joined;
    size_t                   new_anchor = 0;
    bool                     anchored = false;
    for (size_t i = 0; i < n;) {
        size_t end = i + 1;
        while (end < n && in[end].cont) ++end;
        const bool has_anchor = anchor && *anchor >= i && *anchor < end;

        if (end == i + 1 && static_cast<int>(in[i].cells.size()) <= cols) {
            if (has_anchor) {
                new_anchor = out.size();
                anchored = true;
            }
            out.push_back(std::move(in[i]));
            i = end;
            continue;
        }

        joined.clear();
        size_t anchor_cell = 0;
        for (size_t r = i; r < end; ++r) {
            if (has_anchor && r == *anchor) anchor_cell = joined.size();
            joined.insert(joined.end(), in[r].cells.begin(), in[r].cells.end());
        }
        bool   first = true;
        size_t begin = 0;
        while (first || begin < joined.size()) {
            const size_t stop = row_end(joined, begin, cols);
            if (has_anchor && !anchored && (anchor_cell < stop || stop >= joined.size())) {
                new_anchor = out.size();
                anchored = true;
            }
            HistoryLine line;
            line.cont = first ? in[i].cont : true;
            line.cells.assign(joined.begin() + static_cast<std::ptrdiff_t>(begin),
                              joined.begin() + static_cast<std::ptrdiff_t>(stop));
            out.push_back(std::move(line));
            begin = stop;
            first = false;
        }
        i = end;
    }
    if (anchor) *anchor = anchored ? new_anchor : out.size();
}

// Lower case of a codepoint, for searching.
uint32_t fold_case(uint32_t cp) {
    if (cp < 0x80) return (cp >= 'A' && cp <= 'Z') ? cp + 32 : cp;
    if (cp >= 0x10000) return cp;
    // CharLower takes a single character in place of a string pointer.
    return static_cast<uint32_t>(
        reinterpret_cast<uintptr_t>(CharLowerW(reinterpret_cast<LPWSTR>(static_cast<uintptr_t>(cp)))) & 0xFFFF);
}

} // namespace

Terminal::~Terminal() {
    if (vt_) vterm_free(vt_);
}

bool Terminal::init(int cols, int rows, const TerminalOptions& options, WriteFn write, void* user) {
    cols_ = cols;
    rows_ = rows;
    max_scrollback_ = static_cast<size_t>(std::max(0, options.scrollback));
    damage_rows_.assign(static_cast<size_t>(rows), 0);
    write_ = write;
    write_user_ = user;

    vt_ = vterm_new(rows, cols);
    if (!vt_) return false;
    vterm_set_utf8(vt_, 1);
    vterm_output_set_callback(vt_, on_output, this);

    screen_ = vterm_obtain_screen(vt_);
    state_ = vterm_obtain_state(vt_);

    static VTermScreenCallbacks callbacks; // zero-initialised; libvterm keeps the pointer
    callbacks.damage = on_damage;
    callbacks.movecursor = on_movecursor;
    callbacks.settermprop = on_settermprop;
    // The four-argument form says whether the row continues the one above it.
    // No sb_popline: history is never pulled back onto the screen (see resize).
    callbacks.sb_pushline4 = on_sb_pushline;
    callbacks.sb_clear = on_sb_clear;
    vterm_screen_set_callbacks(screen_, &callbacks, this);
    vterm_screen_callbacks_has_pushline4(screen_);
    static VTermStateFallbacks fallbacks; // sequences libvterm does not know itself
    fallbacks.osc = on_osc;
    vterm_screen_set_unrecognised_fallbacks(screen_, &fallbacks, this);
    vterm_screen_enable_altscreen(screen_, 1);
    // Row by row: the other merge modes fold an update into one bounding box, and
    // Far's smallest update (cursor line + status line) spans most of the screen.
    vterm_screen_set_damage_merge(screen_, VTERM_DAMAGE_ROW);
    vterm_screen_reset(screen_, 1);

    set_colors(options);
    return true;
}

void Terminal::set_colors(const TerminalOptions& options) {
    default_fg_ = options.fg & 0xFFFFFF;
    default_bg_ = options.bg & 0xFFFFFF;
    for (int i = 0; i < 16; ++i) {
        palette_[i] = options.palette[i] & 0xFFFFFF;
        const VTermColor c = make_color(palette_[i]);
        vterm_state_set_palette_color(state_, i, &c);
    }
    const VTermColor fg = make_color(default_fg_);
    const VTermColor bg = make_color(default_bg_);
    vterm_screen_set_default_colors(screen_, &fg, &bg);
}

void Terminal::set_options(const TerminalOptions& options) {
    const uint32_t old_fg = default_fg_;
    const uint32_t old_bg = default_bg_;
    uint32_t       old_palette[16];
    std::copy(std::begin(palette_), std::end(palette_), old_palette);
    set_colors(options);

    // The screen remembers which colour of the sixteen a cell has, the history
    // only what that looked like: there the old value stands for the colour.
    const auto renew = [&](uint32_t& field, uint32_t old_default, uint32_t new_default) {
        const uint32_t rgb = field & 0xFFFFFF;
        uint32_t       now = rgb;
        if (rgb == old_default) {
            now = new_default;
        } else {
            for (int i = 0; i < 16; ++i)
                if (old_palette[i] == rgb) {
                    now = palette_[i];
                    break;
                }
        }
        field = (field & 0xFF000000) | now;
    };
    if (old_fg != default_fg_ || old_bg != default_bg_ || !std::equal(std::begin(palette_), std::end(palette_), old_palette))
        for (HistoryLine& line : scrollback_)
            for (HistoryCell& cell : line.cells) {
                renew(cell.fg_attrs, old_fg, default_fg_);
                renew(cell.bg_width, old_bg, default_bg_);
            }

    max_scrollback_ = static_cast<size_t>(std::max(0, options.scrollback));
    while (scrollback_.size() > max_scrollback_) {
        scrollback_.pop_front();
        ++sb_dropped_;
    }
    scroll_offset_ = std::min(scroll_offset_, static_cast<int>(scrollback_.size()));
}

// How many bytes at the end are the beginning of a UTF-8 character whose rest is missing.
static size_t unfinished_char(const char* data, size_t len) {
    for (size_t back = 1; back <= std::min<size_t>(len, 3); ++back) {
        const auto b = static_cast<unsigned char>(data[len - back]);
        if ((b & 0xC0) == 0x80) continue; // not its first byte
        const size_t size = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        return size > back ? back : 0;
    }
    return 0;
}

void Terminal::feed(const char* data, size_t len) {
    // Output is cut where the pipe happens to cut it. The beginning of a
    // character waits for its rest: libvterm would make two broken ones of it.
    std::string joined;
    if (!cut_char_.empty()) {
        joined = std::move(cut_char_);
        joined.append(data, len);
        data = joined.data();
        len = joined.size();
    }
    const size_t unfinished = unfinished_char(data, len);
    cut_char_.assign(data + len - unfinished, unfinished);
    len -= unfinished;

    size_t begin = 0;
    if (restores_ && !kept_.empty()) {
        // Colours are put back at the very moment the program lets go of the
        // mouse ("CSI ? ... l"), before what follows scrolls the screen: the
        // output is cut after every such sequence.
        for (size_t i = 0; i < len; ++i) {
            const char b = data[i];
            bool       cut = false;
            switch (scan_) {
            case 0: scan_ = b == 0x1b ? 1 : 0; break;
            case 1: scan_ = b == '[' ? 2 : (b == 0x1b ? 1 : 0); break;
            case 2: scan_ = b == '?' ? 3 : (b == 0x1b ? 1 : 0); break;
            default:
                if ((b >= '0' && b <= '9') || b == ';') break;
                cut = b == 'l';
                scan_ = b == 0x1b ? 1 : 0;
                break;
            }
            if (!cut) continue;
            vterm_input_write(vt_, data + begin, i + 1 - begin);
            begin = i + 1;
            settle_kept();
        }
    } else {
        scan_ = 0;
    }
    if (begin < len) vterm_input_write(vt_, data + begin, len - begin);
    vterm_screen_flush_damage(screen_);
    settle_kept();
}

namespace {

// One of the sixteen colours or the default one: all a program can get back
// from the console.
bool plain_color(const VTermColor& c) {
    if (VTERM_COLOR_IS_DEFAULT_FG(&c) || VTERM_COLOR_IS_DEFAULT_BG(&c)) return true;
    return VTERM_COLOR_IS_INDEXED(&c) && c.indexed.idx < 16;
}

bool blank_cell(const VTermScreenCell& c) { return c.chars[0] == 0 || (c.chars[0] == ' ' && c.chars[1] == 0); }

bool same_glyph(const VTermScreenCell& a, const VTermScreenCell& b) {
    if (blank_cell(a) || blank_cell(b)) return blank_cell(a) && blank_cell(b);
    if (a.width != b.width) return false;
    for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL; ++i) {
        if (a.chars[i] != b.chars[i]) return false;
        if (a.chars[i] == 0) break;
    }
    return true;
}

// Which colour of the sixteen the console gave for a colour of the output, as
// seen on text that came back.
using ColorMap = std::vector<std::pair<VTermColor, VTermColor>>;

bool mapped(const ColorMap& map, const VTermColor& from, const VTermColor& to) {
    for (const auto& entry : map)
        if (vterm_color_is_equal(&entry.first, &from)) return vterm_color_is_equal(&entry.second, &to) != 0;
    return false;
}

// A row of the screen against the same row of the kept screen: which of its
// cells hold what they held then and lost their colours on the way (`lost`, a
// flag per cell). False if there is none, or the row is something else now.
//
// What must never happen is that a cell the program drew for itself - a
// dialog, a panel - is taken for output and painted in the output's colours.
// So the row has to read the same as it did, but for a few cells (a clock in
// the corner); a cell with a character in it has to hold the same character;
// and an empty cell counts only if the row is the old row to the letter, or
// its colour is known to come back as the colour the cell has now.
bool lost_cells(const VTermScreenCell* now, const VTermScreenCell* kept, int cols, ColorMap& map, std::vector<uint8_t>& lost) {
    constexpr int kForeign = 12; // a row with more cells than this changed is the output no longer...
    constexpr int kBeside = 4;   // ...unless a box lies over it and this much of its text reads on beside the box
    constexpr int kShadow = 2;   // the cells right of a box are its shadow
    lost.assign(static_cast<size_t>(cols), 0);
    int differ = 0, first = cols, last = -1;
    for (int c = 0; c < cols; ++c) {
        if (same_glyph(now[c], kept[c])) continue;
        ++differ;
        first = std::min(first, c);
        last = c;
    }
    // A menu or half of the panels over part of the row: what is seen beside
    // it is still the output, the box and its shadow are the program's.
    const bool boxed = differ > kForeign;
    const auto beside = [&](int c) { return !boxed || c < first || c > last + kShadow; };
    int text = 0;
    for (int c = 0; c < cols; ++c)
        if (beside(c) && !blank_cell(kept[c]) && same_glyph(now[c], kept[c])) ++text;
    if (text < (boxed ? kBeside : 1)) return false;

    bool any = false;
    for (int c = 0; c < cols; ++c) { // text first: it says what became of the colours
        const VTermScreenCell& n = now[c];
        const VTermScreenCell& k = kept[c];
        if (!beside(c) || blank_cell(k) || k.chars[0] == kWideContinuation || !same_glyph(n, k)) continue;
        if (!plain_color(n.fg) || !plain_color(n.bg) || (plain_color(k.fg) && plain_color(k.bg))) continue;
        lost[static_cast<size_t>(c)] = 1;
        any = true;
        if (plain_color(k.bg) || map.size() >= 64) continue;
        bool known = false;
        for (const auto& entry : map) known = known || vterm_color_is_equal(&entry.first, &k.bg);
        if (!known) map.emplace_back(k.bg, n.bg);
    }
    for (int c = 0; c < cols; ++c) {
        const VTermScreenCell& n = now[c];
        const VTermScreenCell& k = kept[c];
        if (!beside(c) || !blank_cell(k) || !blank_cell(n) || plain_color(k.bg) || !plain_color(n.fg) || !plain_color(n.bg)) continue;
        if (differ != 0 && !mapped(map, k.bg, n.bg)) continue;
        lost[static_cast<size_t>(c)] = 1;
        any = true;
    }
    return any;
}

void append_number(std::string& out, unsigned value) {
    char   digits[12];
    size_t n = 0;
    do { digits[n++] = static_cast<char>('0' + value % 10); value /= 10; } while (value);
    while (n) out += digits[--n];
}

void append_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

void append_color(std::string& out, const VTermColor& c, bool fg) {
    if (VTERM_COLOR_IS_DEFAULT_FG(&c) || VTERM_COLOR_IS_DEFAULT_BG(&c)) return; // the reset before it did that
    out += ';';
    if (VTERM_COLOR_IS_INDEXED(&c)) {
        if (c.indexed.idx < 16) {
            append_number(out, (c.indexed.idx < 8 ? (fg ? 30u : 40u) : (fg ? 82u : 92u)) + c.indexed.idx);
        } else {
            out += fg ? "38;5;" : "48;5;";
            append_number(out, c.indexed.idx);
        }
        return;
    }
    out += fg ? "38;2;" : "48;2;";
    append_number(out, c.rgb.red);
    out += ';';
    append_number(out, c.rgb.green);
    out += ';';
    append_number(out, c.rgb.blue);
}

// The sequence that makes the pen what the cell was written with.
void append_pen(std::string& out, const VTermScreenCellAttrs& a, const VTermColor& fg, const VTermColor& bg) {
    out += "\x1b[0";
    if (a.bold) out += ";1";
    if (a.italic) out += ";3";
    if (a.underline == VTERM_UNDERLINE_SINGLE) out += ";4";
    if (a.underline == VTERM_UNDERLINE_DOUBLE) out += ";21";
    if (a.underline == VTERM_UNDERLINE_CURLY) out += ";4:3";
    if (a.blink) out += ";5";
    if (a.reverse) out += ";7";
    if (a.conceal) out += ";8";
    if (a.strike) out += ";9";
    if (a.font) {
        out += ';';
        append_number(out, 10u + a.font);
    }
    if (a.baseline == VTERM_BASELINE_RAISE) out += ";73";
    if (a.baseline == VTERM_BASELINE_LOWER) out += ";74";
    append_color(out, fg, true);
    append_color(out, bg, false);
    out += 'm';
}

bool same_pen(const VTermScreenCell& a, const VTermScreenCell& b) {
    return std::memcmp(&a.attrs, &b.attrs, sizeof(a.attrs)) == 0 && vterm_color_is_equal(&a.fg, &b.fg) &&
           vterm_color_is_equal(&a.bg, &b.bg);
}

} // namespace

void Terminal::keep_screen() {
    drop_kept();
    if (alt_screen_ || cols_ <= 0 || rows_ <= 0) return;
    kept_cols_ = cols_;
    kept_rows_ = rows_;
    kept_top_ = 0;
    kept_.resize(static_cast<size_t>(cols_) * static_cast<size_t>(rows_));
    for (int r = 0; r < rows_; ++r)
        for (int c = 0; c < cols_; ++c) vterm_screen_get_cell(screen_, VTermPos{r, c}, kept_row(r) + c);
}

VTermScreenCell* Terminal::kept_row(int row) {
    return kept_.data() + static_cast<size_t>((kept_top_ + row) % kept_rows_) * static_cast<size_t>(kept_cols_);
}

void Terminal::drop_kept() {
    kept_.clear();
    kept_.shrink_to_fit();
    kept_map_.clear();
    kept_until_ = 0;
    restore_until_ = 0;
    kept_pushed_ = false;
    restore_wanted_ = false;
    if (restores_last_) restores_ = restores_last_ = false;
}

bool Terminal::restore_kept() {
    if (alt_screen_ || kept_cols_ != cols_ || kept_rows_ != rows_) return true;
    VTermPos pos;
    vterm_state_get_cursorpos(state_, &pos);
    // In the last column the next character may be about to wrap; moving the
    // cursor away and back would lose that.
    if (pos.col >= cols_ - 1) return false;

    std::string                  out;
    std::vector<VTermScreenCell> now(static_cast<size_t>(cols_));
    std::vector<uint8_t>         lost;
    for (int r = 0; r < rows_; ++r) {
        const VTermScreenCell* kept = kept_row(r);
        for (int c = 0; c < cols_; ++c) vterm_screen_get_cell(screen_, VTermPos{r, c}, &now[static_cast<size_t>(c)]);
        if (!lost_cells(now.data(), kept, cols_, kept_map_, lost)) continue;
        const VTermScreenCell* run = nullptr; // the kept cell the pen was last set for, while the cursor follows on
        for (int c = 0; c < cols_; ++c) {
            if (!lost[static_cast<size_t>(c)]) {
                if (now[static_cast<size_t>(c)].chars[0] != kWideContinuation) run = nullptr;
                continue;
            }
            if (!run) {
                out += "\x1b[";
                append_number(out, static_cast<unsigned>(r + 1));
                out += ';';
                append_number(out, static_cast<unsigned>(c + 1));
                out += 'H';
            }
            if (!run || !same_pen(*run, kept[c])) append_pen(out, kept[c].attrs, kept[c].fg, kept[c].bg);
            run = &kept[c];
            if (blank_cell(kept[c])) {
                out += ' ';
            } else {
                for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && kept[c].chars[i]; ++i) append_utf8(out, kept[c].chars[i]);
            }
        }
    }
    if (out.empty()) return true;

    // Then the pen and the cursor as the program left them.
    VTermScreenCell pen{};
    VTermValue      v;
    const auto      number = [&](VTermAttr attr) { return vterm_state_get_penattr(state_, attr, &v) ? static_cast<unsigned>(v.number) : 0u; };
    const auto      flag = [&](VTermAttr attr) { return vterm_state_get_penattr(state_, attr, &v) && v.boolean; };
    pen.attrs.bold = flag(VTERM_ATTR_BOLD);
    pen.attrs.underline = number(VTERM_ATTR_UNDERLINE) & 3u;
    pen.attrs.italic = flag(VTERM_ATTR_ITALIC);
    pen.attrs.blink = flag(VTERM_ATTR_BLINK);
    pen.attrs.reverse = flag(VTERM_ATTR_REVERSE);
    pen.attrs.conceal = flag(VTERM_ATTR_CONCEAL);
    pen.attrs.strike = flag(VTERM_ATTR_STRIKE);
    pen.attrs.font = number(VTERM_ATTR_FONT) & 15u;
    pen.attrs.baseline = number(VTERM_ATTR_BASELINE) & 3u;
    vterm_state_get_default_colors(state_, &pen.fg, &pen.bg);
    if (vterm_state_get_penattr(state_, VTERM_ATTR_FOREGROUND, &v)) pen.fg = v.color;
    if (vterm_state_get_penattr(state_, VTERM_ATTR_BACKGROUND, &v)) pen.bg = v.color;
    append_pen(out, pen.attrs, pen.fg, pen.bg);
    out += "\x1b[";
    append_number(out, static_cast<unsigned>(pos.row + 1));
    out += ';';
    append_number(out, static_cast<unsigned>(pos.col + 1));
    out += 'H';

    vterm_input_write(vt_, out.data(), out.size());
    vterm_screen_flush_damage(screen_);
    return true;
}

void Terminal::settle_kept() {
    if (kept_.empty()) return;
    // The output was cut inside a sequence: what is written here would break
    // it. There is more to come, and the next piece ends here again.
    if (vterm_input_unfinished(vt_)) return;
    const uint64_t now = GetTickCount64();
    // While the program has the mouse it can write any of the output back at
    // any time - whenever it redraws something near it, or takes a menu away
    // that lay over it - and the console host, whose own copy has lost the
    // colours by then, sends its whole screen again after every command. So
    // the screen is looked at after every piece of output. With the mouse let
    // go it is looked at for a moment more: the program's word, the mouse and
    // the output come through the console host in no fixed order.
    if (restores_ && (restore_wanted_ || now < restore_until_ || mouse_reporting())) {
        vterm_screen_flush_damage(screen_);
        if (restore_kept()) restore_wanted_ = false;
    }
    // After the mouse was let go the screen is the output again; the copy says
    // nothing about it once it has scrolled, and little a moment later.
    if (kept_until_ && (kept_pushed_ || !restores_ || now > kept_until_)) drop_kept();
}

// The console host keeps its own copy of the screen, re-wraps it for the new
// size and sends the result, so libvterm only has to change size here (it cuts
// rows off or adds blank ones; what it shows meanwhile is replaced at once).
// The host has no history, though: the rows it scrolls out to make room would
// be lost, and it never asks for one back. So the rows that will not fit are
// moved into history here, history is cut again for the new width, and nothing
// is ever pulled back out of it - the host fills new rows with blanks, and a
// line taken out of history would simply be overwritten.
void Terminal::resize(int cols, int rows) {
    if (cols == cols_ && rows == rows_) return;

    // The history row at the top of the view stays at the top.
    const bool     viewing = scroll_offset_ > 0;
    size_t         anchor = scrollback_.size() - std::min(static_cast<size_t>(scroll_offset_), scrollback_.size());
    const uint64_t dropped = sb_dropped_;

    // libvterm forgets, and the host never knew, that the top row continues the
    // last history row. As long as that row stays the top row, it still does.
    const bool top_continues = !alt_screen_ && top_joins_history();
    // A full-screen program draws its screen again; pieces of the old one would
    // only litter the history.
    const bool pushed = !alt_screen_ && !mouse_reporting() && (cols < cols_ || rows < rows_) && push_overflow(cols, rows);
    if (!pushed && !alt_screen_) top_cont_ = top_continues;
    anchor -= std::min(anchor, static_cast<size_t>(sb_dropped_ - dropped));
    if (cols != cols_) {
        rewrap_history(cols, anchor);
        last_exact_ = true; // whatever blanks its last row once had are not coming back
    }

    sb_locked_ = true;
    vterm_set_size(vt_, rows, cols);
    vterm_screen_flush_damage(screen_);
    sb_locked_ = false;

    cols_ = cols;
    rows_ = rows;
    // What the program draws back after this is cut for the new size its own way.
    if (kept_until_) {
        drop_kept();
    } else {
        kept_.clear();
        kept_map_.clear();
        restore_wanted_ = false;
        restore_until_ = 0;
    }
    damage_rows_.assign(static_cast<size_t>(rows), 0);
    scroll_offset_ = viewing ? static_cast<int>(scrollback_.size() - std::min(anchor, scrollback_.size())) : 0;
    damage_all_ = true;
}

HistoryCell Terminal::history_cell(const VTermScreenCell& c) const {
    uint32_t fg = to_rgb(c.fg);
    uint32_t bg = to_rgb(c.bg);
    if (c.attrs.reverse) std::swap(fg, bg);
    if (c.attrs.conceal) fg = bg;

    const bool     continuation = c.chars[0] == kWideContinuation;
    const uint32_t width = continuation ? 0u : (c.width == 2 ? 2u : 1u);
    HistoryCell    out;
    out.ch = continuation ? 0 : c.chars[0];
    out.fg_attrs = fg | (c.attrs.bold ? kAttrBold : 0) | (c.attrs.italic ? kAttrItalic : 0) |
                   (c.attrs.underline ? kAttrUnderline : 0) | (c.attrs.strike ? kAttrStrike : 0);
    out.bg_width = bg | (width << 24);
    return out;
}

void Terminal::read_screen_row(int row, std::vector<VTermScreenCell>& scratch, HistoryLine& out) const {
    scratch.resize(static_cast<size_t>(cols_));
    for (int c = 0; c < cols_; ++c) vterm_screen_get_cell(screen_, VTermPos{row, c}, &scratch[static_cast<size_t>(c)]);
    const int used = used_cells(scratch.data(), cols_);
    out.cells.resize(static_cast<size_t>(used));
    for (int c = 0; c < used; ++c) out.cells[static_cast<size_t>(c)] = history_cell(scratch[static_cast<size_t>(c)]);
}

void Terminal::history_append(HistoryLine&& line, int width, bool exact) {
    if (line.cont && width > 0 && !scrollback_.empty() && static_cast<int>(scrollback_.back().cells.size()) < width) {
        std::vector<HistoryCell>& prev = scrollback_.back().cells;
        if (last_exact_) {
            // The row above ends early because the line was cut there for another
            // width (its rest was still on the screen). Top it up from this row;
            // only what does not fit becomes a row of its own.
            std::vector<HistoryCell> joined = std::move(prev);
            joined.insert(joined.end(), line.cells.begin(), line.cells.end());
            const size_t stop = row_end(joined, 0, width);
            prev.assign(joined.begin(), joined.begin() + static_cast<std::ptrdiff_t>(stop));
            if (stop == joined.size()) return;
            line.cells.assign(joined.begin() + static_cast<std::ptrdiff_t>(stop), joined.end());
            exact = true;
        } else {
            // The row above was stored without its trailing blanks. Now that it
            // turns out to wrap into this one, they are part of the line again -
            // unless it ended one cell early because a wide character did not fit.
            const bool wide_wrapped = static_cast<int>(prev.size()) == width - 1 && !line.cells.empty() &&
                                      cell_width(line.cells[0]) == 2;
            if (!wide_wrapped) prev.resize(static_cast<size_t>(width), HistoryCell{U' ', default_fg_, default_bg_ | (1u << 24)});
        }
    }
    last_exact_ = exact;
    scrollback_.push_back(std::move(line));
    if (scrollback_.size() > max_scrollback_) {
        scrollback_.pop_front();
        ++sb_dropped_;
    } else if (scroll_offset_ > 0) {
        ++scroll_offset_; // keep the lines the user is reading in place
    }
}

// Moves into history the rows that a screen of new_cols x new_rows has no room
// for, the way the console host drops them: the text is wrapped at the new
// width and whatever then sticks out above the top is cut off.
bool Terminal::push_overflow(int new_cols, int new_rows) {
    if (max_scrollback_ == 0) return false;

    // The rows in use: down to the cursor or the last row with something on it.
    std::vector<VTermScreenCell> scratch;
    std::vector<HistoryLine>     rows(static_cast<size_t>(rows_));
    int                          last = std::clamp(cursor_.row, 0, rows_ - 1);
    for (int r = 0; r < rows_; ++r) {
        HistoryLine& line = rows[static_cast<size_t>(r)];
        read_screen_row(r, scratch, line);
        line.cont = screen_row_continues(r);
        if (!line.cells.empty()) last = std::max(last, r);
    }
    rows.resize(static_cast<size_t>(last) + 1);
    // A row that wraps is full width, blanks included (or one short, before a wide character).
    for (size_t r = 0; r + 1 < rows.size(); ++r) {
        std::vector<HistoryCell>& cells = rows[r].cells;
        const HistoryLine&        next = rows[r + 1];
        if (!next.cont || static_cast<int>(cells.size()) >= cols_) continue;
        if (static_cast<int>(cells.size()) == cols_ - 1 && !next.cells.empty() && cell_width(next.cells[0]) == 2) continue;
        cells.resize(static_cast<size_t>(cols_), HistoryCell{U' ', default_fg_, default_bg_ | (1u << 24)});
    }
    const bool joins_history = top_joins_history();

    std::vector<HistoryLine> cut;
    if (new_cols != cols_) {
        rewrap_rows(rows, new_cols, cut, nullptr);
        rows.swap(cut);
    }
    const int overflow = static_cast<int>(rows.size()) - new_rows;
    if (overflow <= 0) return false;
    rows[0].cont = joins_history;
    top_cont_ = static_cast<size_t>(overflow) < rows.size() && rows[static_cast<size_t>(overflow)].cont;
    // The first row may top up a history row cut at the old width; the rest are
    // already cut for the new one. Each holds all of its cells.
    for (int r = 0; r < overflow; ++r) history_append(std::move(rows[static_cast<size_t>(r)]), r == 0 ? cols_ : 0, true);
    return true;
}

void Terminal::rewrap_history(int cols, size_t& anchor) {
    bool needed = false;
    for (const HistoryLine& line : scrollback_)
        if (line.cont || static_cast<int>(line.cells.size()) > cols) {
            needed = true;
            break;
        }
    if (!needed) return;

    std::deque<HistoryLine> out;
    rewrap_rows(scrollback_, cols, out, &anchor);
    scrollback_.swap(out);
    while (scrollback_.size() > max_scrollback_) {
        scrollback_.pop_front();
        ++sb_dropped_;
        if (anchor > 0) --anchor;
    }
}

// The host writes a block of full rows (a screen Far puts back when it exits, a
// panel) as one run of characters that wraps at the right edge, so every one of
// those rows arrives marked as continuing the row above. Text that really
// wrapped fills its row to the edge; a row that ends in blanks did not wrap,
// whatever the mark says. (Text that wrapped exactly at two spaces is taken
// for two lines: rare, and harmless.)
bool Terminal::row_ends_blank(int row) const {
    VTermScreenCell cell;
    for (int col = std::max(0, cols_ - 2); col < cols_; ++col) {
        vterm_screen_get_cell(screen_, VTermPos{row, col}, &cell);
        if (cell.chars[0] != 0 && cell.chars[0] != U' ') return false;
    }
    return true;
}

// The same question about the newest history row, when it was `cols` wide.
// Rows cut by farterm itself hold exactly their cells and are not in doubt.
bool Terminal::history_ends_blank(int cols) const {
    if (scrollback_.empty() || last_exact_) return false;
    const std::vector<HistoryCell>& cells = scrollback_.back().cells; // trailing blanks are not stored
    const int                       n = static_cast<int>(cells.size());
    for (int i = std::max(0, cols - 2); i < cols && i < n; ++i) {
        const HistoryCell& c = cells[static_cast<size_t>(i)];
        // The right half of a wide character is stored without a character of its own.
        if (cell_width(c) == 0 || (c.ch != 0 && c.ch != U' ')) return false;
    }
    return true;
}

bool Terminal::screen_row_continues(int row) const {
    return row > 0 && vterm_state_get_lineinfo(state_, row)->continuation && !row_ends_blank(row - 1);
}

bool Terminal::top_joins_history() const {
    return top_cont_ || (vterm_state_get_lineinfo(state_, 0)->continuation && !history_ends_blank(cols_));
}

bool Terminal::row_continues(int total_row) const {
    const int history = history_size();
    if (total_row < history) return scrollback_[static_cast<size_t>(total_row)].cont;
    if (total_row == history) return top_joins_history();
    return screen_row_continues(total_row - history);
}

bool Terminal::wraps_to_next(int view_row) const {
    const int next = view_row - scroll_offset_ + history_size() + 1;
    return next > 0 && next < total_rows() && row_continues(next);
}

int Terminal::wrapped_cells(int view_row) const {
    const int row = view_row - scroll_offset_ + history_size();
    if (row < 0 || row >= history_size()) return cols_;
    return static_cast<int>(scrollback_[static_cast<size_t>(row)].cells.size());
}

// The characters of a row, lower-cased, each with the place it came from.
void Terminal::row_text(int total_row, std::vector<uint32_t>& text, std::vector<int>& rows,
                        std::vector<int>& cols) const {
    const int history = history_size();
    if (total_row < history) {
        const std::vector<HistoryCell>& cells = scrollback_[static_cast<size_t>(total_row)].cells;
        for (size_t c = 0; c < cells.size(); ++c) {
            if (cell_width(cells[c]) == 0) continue;
            text.push_back(fold_case(cells[c].ch ? cells[c].ch : U' '));
            rows.push_back(total_row);
            cols.push_back(static_cast<int>(c));
        }
        return;
    }
    for (int c = 0; c < cols_; ++c) {
        VTermScreenCell cell;
        vterm_screen_get_cell(screen_, VTermPos{total_row - history, c}, &cell);
        if (cell.chars[0] == kWideContinuation) continue;
        text.push_back(fold_case(cell.chars[0] ? cell.chars[0] : U' '));
        rows.push_back(total_row);
        cols.push_back(c);
    }
}

bool Terminal::find(const std::u32string& needle, int from_row, int from_col, bool backward, TextMatch& out) const {
    const int total = total_rows();
    const int low = history_hidden() ? history_size() : 0; // history cannot be shown under a full-screen program
    if (needle.empty() || total <= low) return false;
    std::vector<uint32_t> want;
    for (const char32_t cp : needle) want.push_back(fold_case(static_cast<uint32_t>(cp)));
    const size_t n = want.size();

    // The first line looked at is the one the position is in, and only there
    // does the position limit what counts.
    // A position outside the rows is no limit: the search starts at the far end.
    bool limited = from_row >= low && from_row < total;
    int  first = limited ? from_row : (backward ? total - 1 : low);
    while (first > low && row_continues(first)) --first;

    std::vector<uint32_t> text;
    std::vector<int>      rows, cols;
    for (;;) {
        int last = first;
        while (last + 1 < total && row_continues(last + 1)) ++last;
        text.clear();
        rows.clear();
        cols.clear();
        for (int r = first; r <= last; ++r) row_text(r, text, rows, cols);

        const auto allowed = [&](size_t i) {
            if (!limited) return true;
            if (backward) return rows[i] < from_row || (rows[i] == from_row && cols[i] < from_col);
            return rows[i] > from_row || (rows[i] == from_row && cols[i] > from_col);
        };
        const auto matches = [&](size_t i) {
            for (size_t k = 0; k < n; ++k)
                if (text[i + k] != want[k]) return false;
            return true;
        };
        if (text.size() >= n) {
            const size_t starts = text.size() - n + 1;
            for (size_t step = 0; step < starts; ++step) {
                const size_t i = backward ? starts - 1 - step : step;
                if (!allowed(i) || !matches(i)) continue;
                out = TextMatch{rows[i], cols[i], rows[i + n - 1], cols[i + n - 1]};
                return true;
            }
        }
        limited = false;
        if (backward) {
            if (first == low) return false;
            --first;
            while (first > low && row_continues(first)) --first;
        } else {
            first = last + 1;
            if (first >= total) return false;
        }
    }
}

uint32_t Terminal::to_rgb(VTermColor c) const {
    vterm_screen_convert_color_to_rgb(screen_, &c);
    return (static_cast<uint32_t>(c.rgb.red) << 16) | (static_cast<uint32_t>(c.rgb.green) << 8) | c.rgb.blue;
}

void Terminal::get_cell(int view_row, int col, CellView& out) const {
    out = CellView{};
    out.chars[0] = 0;
    out.fg = default_fg_;
    out.bg = default_bg_;

    int row = view_row - scroll_offset_;
    if (view_row >= rows_ - pinned_rows() && view_row < rows_) {
        // The program's key bar: at the bottom of the window, not scrolled out of it.
        row = view_row;
    } else if (const int pinned = pinned_cells(); pinned > 0 && col >= cols_ - pinned) {
        // The program's clock: in the corner of the window, not on the row that scrolled away.
        if (view_row == 0) row = 0;
        else if (row == 0) return;
    }
    if (row < 0) {
        // History line.
        const int index = static_cast<int>(scrollback_.size()) + row;
        if (index < 0) return;
        const std::vector<HistoryCell>& line = scrollback_[static_cast<size_t>(index)].cells;
        if (col >= static_cast<int>(line.size())) return;
        const HistoryCell& c = line[static_cast<size_t>(col)];
        out.chars[0] = c.ch;
        out.chars[1] = 0;
        out.fg = c.fg_attrs & 0xFFFFFF;
        out.bg = c.bg_width & 0xFFFFFF;
        out.width = static_cast<uint8_t>(c.bg_width >> 24);
        out.bold = (c.fg_attrs & kAttrBold) != 0;
        out.italic = (c.fg_attrs & kAttrItalic) != 0;
        out.underline = (c.fg_attrs & kAttrUnderline) != 0;
        out.strike = (c.fg_attrs & kAttrStrike) != 0;
        return;
    }
    if (row >= rows_ || col >= cols_) return;

    VTermScreenCell c;
    vterm_screen_get_cell(screen_, VTermPos{row, col}, &c);
    out.fg = to_rgb(c.fg);
    out.bg = to_rgb(c.bg);
    if (c.attrs.reverse) std::swap(out.fg, out.bg);
    if (c.attrs.conceal) out.fg = out.bg;
    if (c.chars[0] == kWideContinuation) {
        out.width = 0;
        return;
    }
    std::memcpy(out.chars, c.chars, sizeof(out.chars));
    out.width = c.width == 2 ? 2 : 1;
    out.bold = c.attrs.bold;
    out.italic = c.attrs.italic;
    out.underline = c.attrs.underline != 0;
    out.strike = c.attrs.strike;
}

void Terminal::scroll_lines(int lines) {
    // A full-screen program is not scrolled away from: the alternate screen has
    // no history, and Far with its panels up asked for none.
    const int max_offset = history_hidden() ? 0 : static_cast<int>(scrollback_.size());
    const int next = std::clamp(scroll_offset_ + lines, 0, max_offset);
    if (next != scroll_offset_) {
        scroll_offset_ = next;
        damage_all_ = true;
    }
}

void Terminal::scroll_to(int offset) {
    scroll_lines(offset - scroll_offset_);
}

void Terminal::scroll_to_bottom() {
    if (scroll_offset_ != 0) {
        scroll_offset_ = 0;
        damage_all_ = true;
    }
}

void Terminal::mouse_move(int row, int col, VTermModifier mods) {
    vterm_mouse_move(vt_, row, col, mods);
}

void Terminal::mouse_button(int button, bool pressed, VTermModifier mods) {
    vterm_mouse_button(vt_, button, pressed, mods);
}

void Terminal::focus(bool gained) {
    if (gained)
        vterm_state_focus_in(state_);
    else
        vterm_state_focus_out(state_);
    damage_rows(cursor_.row, cursor_.row + 1); // the cursor is drawn differently without focus
}

bool Terminal::take_title_changed() {
    const bool changed = title_changed_;
    title_changed_ = false;
    return changed;
}

void Terminal::damage_rows(int first, int end) {
    if (scroll_offset_ != 0) {
        damage_all_ = true; // the view is in history, where screen rows sit elsewhere; not worth tracking
        return;
    }
    first = std::max(first, 0);
    end = std::min(end, static_cast<int>(damage_rows_.size()));
    for (int r = first; r < end; ++r) damage_rows_[static_cast<size_t>(r)] = 1;
    if (end > first) damage_any_ = true;
}

bool Terminal::take_damage(std::vector<uint8_t>& rows, bool& all) {
    if (!damage_all_ && !damage_any_) return false;
    all = damage_all_;
    rows = damage_rows_;
    std::fill(damage_rows_.begin(), damage_rows_.end(), uint8_t{0});
    damage_all_ = false;
    damage_any_ = false;
    return true;
}

bool Terminal::take_image_command(ImageCommand& out) {
    if (image_cmds_.empty()) return false;
    out = std::move(image_cmds_.front());
    image_cmds_.erase(image_cmds_.begin());
    return true;
}

bool Terminal::take_report_changed() {
    const bool changed = report_changed_;
    report_changed_ = false;
    return changed;
}

// --- OSC 9999: image overlay; OSC 9 and OSC 7: progress and current folder ---

namespace {

constexpr int    kImageOsc = 9999;
constexpr int    kStatusOsc = 9; // ConEmu's: "4;state;percent" is progress, "9;path" the current folder
constexpr int    kDirOsc = 7;    // "file://host/path"
constexpr size_t kMaxDirChars = 1024;

// A folder name as a program reported it. Rejects bad UTF-8, control characters
// and absurd lengths - and anything that is not a folder on a drive: the name
// comes from the program's output, which may be a file being shown or a remote
// host talking, and farterm later looks the folder up. A \\server\share name
// would make it call on a server of the sender's choosing.
bool to_dir(const std::string& utf8, std::wstring& out) {
    if (utf8.size() < 3) return false;
    const char drive = utf8[0];
    if (!((drive >= 'A' && drive <= 'Z') || (drive >= 'a' && drive <= 'z')) || utf8[1] != ':' ||
        (utf8[2] != '\\' && utf8[2] != '/'))
        return false;
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0 || static_cast<size_t>(n) > kMaxDirChars) return false;
    out.resize(static_cast<size_t>(n));
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    for (const wchar_t ch : out)
        if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F)) return false;
    return true;
}
constexpr size_t kMaxImageOscBytes = 4096;
constexpr int    kMaxImageCells = 2000; // per side; far beyond any real grid

// Reads a decimal field ending at ';'. Rejects anything but 1-4 digits.
bool read_field(const std::string& s, size_t& pos, int& out) {
    int    value = 0;
    size_t digits = 0;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9' && digits < 4) {
        value = value * 10 + (s[pos] - '0');
        ++pos;
        ++digits;
    }
    if (digits == 0 || pos >= s.size() || s[pos] != ';') return false;
    ++pos;
    out = value;
    return true;
}

// Reads a decimal field of 1-4 digits, with or without a minus sign, ending
// at `end` (';', or '\0' for the end of the text).
bool read_signed(const std::string& s, size_t& pos, int& out, char end) {
    const bool minus = pos < s.size() && s[pos] == '-';
    if (minus) ++pos;
    int    value = 0;
    size_t digits = 0;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9' && digits < 4) {
        value = value * 10 + (s[pos] - '0');
        ++pos;
        ++digits;
    }
    if (digits == 0) return false;
    if (end == '\0') {
        if (pos != s.size()) return false;
    } else {
        if (pos >= s.size() || s[pos] != end) return false;
        ++pos;
    }
    out = minus ? -value : value;
    return true;
}

constexpr size_t kMaxViewWords = 64; // waiting to be taken; a program cannot pile up more

} // namespace

int Terminal::on_osc(int command, VTermStringFragment frag, void* user) {
    if (command != kImageOsc && command != kStatusOsc && command != kDirOsc) return 0;
    auto* self = static_cast<Terminal*>(user);
    if (frag.initial) {
        self->osc_buf_.clear();
        self->osc_overflow_ = false;
    }
    if (self->osc_buf_.size() + frag.len > kMaxImageOscBytes)
        self->osc_overflow_ = true;
    else
        self->osc_buf_.append(frag.str, frag.len);
    if (frag.final) {
        if (!self->osc_overflow_) {
            if (command == kImageOsc)
                self->parse_image_osc();
            else if (command == kStatusOsc)
                self->parse_status_osc();
            else
                self->parse_dir_osc();
        }
        self->osc_buf_.clear();
    }
    return 1;
}

// OSC 9: "4;state[;percent]" (0 none, 1 percent, 2 error, 3 busy without a
// percentage, 4 paused) or "9;folder". Anything else under this number is ignored.
void Terminal::parse_status_osc() {
    const std::string& s = osc_buf_;
    if (s.compare(0, 2, "9;") == 0) {
        std::wstring dir;
        if (to_dir(s.substr(2), dir) && dir != reported_dir_) {
            reported_dir_ = std::move(dir);
            report_changed_ = true;
        }
        return;
    }
    if (s.compare(0, 2, "4;") != 0) return;

    int    fields[2] = {0, 0};
    int    count = 0;
    size_t pos = 2;
    while (count < 2 && pos < s.size()) {
        int    value = 0;
        size_t digits = 0;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9' && digits < 3) {
            value = value * 10 + (s[pos] - '0');
            ++pos;
            ++digits;
        }
        if (digits == 0 || (pos < s.size() && s[pos] != ';')) return;
        fields[count++] = value;
        ++pos; // the ';'
    }
    if (count == 0 || fields[0] > 4) return;

    static constexpr ProgressState kStates[5] = {ProgressState::None, ProgressState::Normal, ProgressState::Error,
                                                 ProgressState::Indeterminate, ProgressState::Paused};
    const ProgressState state = kStates[fields[0]];
    // Error and paused keep the percentage they had when none is given.
    const int percent = count > 1 ? std::min(fields[1], 100) : (state == ProgressState::Normal ? 0 : progress_percent_);
    if (state == progress_state_ && percent == progress_percent_) return;
    progress_state_ = state;
    progress_percent_ = state == ProgressState::None ? 0 : percent;
    report_changed_ = true;
}

// OSC 7: "file://host/path". Far sends the path as it is; others send a proper
// URI with forward slashes and %XX escapes. Both are accepted. The host is not
// used: only a folder on a drive of this machine counts (see to_dir).
void Terminal::parse_dir_osc() {
    const std::string& s = osc_buf_;
    if (s.compare(0, 7, "file://") != 0) return;
    std::string path;
    size_t      pos = s.find('/', 7); // the end of the host name, which may be empty
    if (pos == std::string::npos) return;
    ++pos;
    const auto hex = [](char ch) {
        return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
    };
    for (; pos < s.size(); ++pos) {
        if (s[pos] == '%' && pos + 2 < s.size() && hex(s[pos + 1]) >= 0 && hex(s[pos + 2]) >= 0) {
            path += static_cast<char>(hex(s[pos + 1]) * 16 + hex(s[pos + 2]));
            pos += 2;
        } else {
            path += s[pos] == '/' ? '\\' : s[pos];
        }
    }
    std::wstring dir;
    if (to_dir(path, dir) && dir != reported_dir_) {
        reported_dir_ = std::move(dir);
        report_changed_ = true;
    }
}

// The rest of a word from `pos` on: a path in UTF-8, which may itself contain ';'.
static bool read_path(const std::string& s, size_t pos, std::wstring& path) {
    if (pos >= s.size()) return false;
    const int in_len = static_cast<int>(s.size() - pos);
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data() + pos, in_len, nullptr, 0);
    if (n <= 0) return false;
    path.resize(static_cast<size_t>(n));
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data() + pos, in_len, path.data(), n);
    return true;
}

void Terminal::parse_image_osc() {
    const std::string& s = osc_buf_;
    if (s == "clr") {
        image_cmds_.assign(1, ImageCommand{});
        return;
    }
    if (s.compare(0, 6, "front;") == 0) { // "front;CODE": this tab is to be shown
        if (!code_.empty() && s.compare(6, std::string::npos, code_) == 0) front_asked_ = true;
        return;
    }
    if (s == "info" || s.compare(0, 5, "info;") == 0) { // "info;col;row": where a line about the picture goes; "info": nowhere
        ImageCommand cmd;
        cmd.clear = false;
        cmd.view = ViewOp::Info;
        size_t pos = 5;
        if (s.size() > 4 && (!read_signed(s, pos, cmd.info_col, ';') || !read_signed(s, pos, cmd.info_row, '\0') ||
                             pos != s.size() || cmd.info_col < 0 || cmd.info_row < 0))
            return;
        if (image_cmds_.size() < kMaxViewWords) image_cmds_.push_back(std::move(cmd));
        return;
    }
    if (s.compare(0, 6, "ahead;") == 0) { // the rest is a path: a picture that may be asked for next
        ImageCommand cmd;
        cmd.clear = false;
        cmd.view = ViewOp::Ahead;
        if (read_path(s, 6, cmd.path) && image_cmds_.size() < kMaxViewWords) image_cmds_.push_back(std::move(cmd));
        return;
    }
    if (s == "leave" || s == "leave;next") {
        ImageCommand cmd;
        cmd.clear = false;
        cmd.view = ViewOp::Leave;
        cmd.next = s.size() > 5;
        if (image_cmds_.size() < kMaxViewWords) image_cmds_.push_back(std::move(cmd));
        return;
    }
    if (s.compare(0, 5, "back;") == 0) { // "back;0", "back;1", "back;2"
        if (s.size() != 6 || s[5] < '0' || s[5] > '2') return;
        ImageCommand cmd;
        cmd.clear = false;
        cmd.view = ViewOp::Back;
        cmd.back = s[5] - '0';
        if (image_cmds_.size() < kMaxViewWords) image_cmds_.push_back(std::move(cmd));
        return;
    }
    // "zoom;in", "zoom;out" (each may go on ";col;row": the cell to keep in
    // place), "zoom;fit", "zoom;real", "pan;dx;dy" in cells.
    if (s.compare(0, 5, "zoom;") == 0 || s.compare(0, 4, "pan;") == 0) {
        ImageCommand cmd;
        cmd.clear = false;
        int          n[2] = {0, 0};
        const size_t numbers = s.compare(0, 4, "pan;") == 0 ? 3 : s.find(';', 5);
        bool         with_numbers = numbers != std::string::npos;
        if (with_numbers) {
            size_t pos = numbers + 1;
            if (!read_signed(s, pos, n[0], ';') || !read_signed(s, pos, n[1], '\0') || pos != s.size()) return;
        }
        const std::string word = s[0] == 'p' ? "pan" : s.substr(5, with_numbers ? numbers - 5 : std::string::npos);
        if (word == "pan") {
            cmd.view = ViewOp::Pan;
            cmd.dx = n[0];
            cmd.dy = n[1];
        } else if (word == "in" || word == "out") {
            cmd.view = ViewOp::Zoom;
            cmd.steps = word == "in" ? 1 : -1;
            if (with_numbers) {
                if (n[0] < 0 || n[1] < 0) return;
                cmd.at_col = n[0];
                cmd.at_row = n[1];
            }
        } else if ((word == "fit" || word == "real") && !with_numbers) {
            cmd.view = word == "fit" ? ViewOp::Fit : ViewOp::RealSize;
        } else {
            return;
        }
        if (image_cmds_.size() < kMaxViewWords) image_cmds_.push_back(std::move(cmd));
        return;
    }
    if (s.compare(0, 6, "scroll") == 0) { // "scroll;0", "scroll;1"; anything else takes the word back
        const int hint = s == "scroll;1" ? 1 : (s == "scroll;0" ? 0 : -1);
        if (hint != scroll_hint_) {
            scroll_hint_ = hint;
            if (history_hidden()) scroll_offset_ = 0;
            damage_all_ = true; // the scrollbar comes or goes
        }
        // The same word says when the output is on the screen again (see keep_screen).
        if (hint >= 0) {
            restores_ = true;
            restores_last_ = false;
            restore_wanted_ = hint == 1;
            if (!kept_until_) restore_until_ = hint == 1 ? GetTickCount64() + kRestoreMs : 0;
        } else {
            pinned_ = pinned_rows_ = 0;
            if (kept_.empty() || kept_until_) restores_ = false;
            else restores_last_ = restores_;
        }
        return;
    }
    // "clock;N": N cells at the right end of the top row; "keybar;N": N rows at the bottom.
    const bool clock = s.compare(0, 6, "clock;") == 0;
    if (clock || s.compare(0, 7, "keybar;") == 0) {
        const size_t first = clock ? 6 : 7;
        int          count = 0;
        size_t       i = first;
        for (; i < s.size() && s[i] >= '0' && s[i] <= '9' && count < 1000; ++i) count = count * 10 + (s[i] - '0');
        if (i != s.size() || i == first || count > (clock ? 64 : 4)) count = 0;
        int& pinned = clock ? pinned_ : pinned_rows_;
        if (count != pinned) {
            pinned = count;
            if (scroll_offset_ > 0) damage_all_ = true;
        }
        return;
    }
    if (s.compare(0, 4, "img;") != 0) return;

    ImageCommand cmd;
    cmd.clear = false;
    size_t pos = 4;
    if (!read_field(s, pos, cmd.col) || !read_field(s, pos, cmd.row) || !read_field(s, pos, cmd.cols) ||
        !read_field(s, pos, cmd.rows))
        return;
    if (cmd.cols < 1 || cmd.rows < 1 || cmd.cols > kMaxImageCells || cmd.rows > kMaxImageCells) return;

    if (!read_path(s, pos, cmd.path)) return;

    image_cmds_.assign(1, std::move(cmd));
}

// --- libvterm callbacks ---

void Terminal::on_output(const char* s, size_t len, void* user) {
    auto* self = static_cast<Terminal*>(user);
    if (self->asking_)
        self->answered_ = true;
    else if (self->write_)
        self->write_(s, len, self->write_user_);
}

// libvterm keeps the mode to itself, but writes the mark only when it is on.
bool Terminal::takes_blocks() {
    asking_ = true;
    answered_ = false;
    vterm_keyboard_start_paste(vt_);
    asking_ = false;
    return answered_;
}

int Terminal::on_damage(VTermRect rect, void* user) {
    static_cast<Terminal*>(user)->damage_rows(rect.start_row, rect.end_row);
    return 1;
}

int Terminal::on_movecursor(VTermPos pos, VTermPos oldpos, int, void* user) {
    auto* self = static_cast<Terminal*>(user);
    self->cursor_ = pos;
    self->damage_rows(oldpos.row, oldpos.row + 1);
    self->damage_rows(pos.row, pos.row + 1);
    return 1;
}

int Terminal::on_settermprop(VTermProp prop, VTermValue* val, void* user) {
    auto* self = static_cast<Terminal*>(user);
    switch (prop) {
    case VTERM_PROP_CURSORVISIBLE:
        self->cursor_visible_ = val->boolean != 0;
        self->damage_rows(self->cursor_.row, self->cursor_.row + 1);
        break;
    case VTERM_PROP_CURSORSHAPE:
        self->cursor_shape_ = val->number == VTERM_PROP_CURSORSHAPE_UNDERLINE  ? CursorShape::Underline
                              : val->number == VTERM_PROP_CURSORSHAPE_BAR_LEFT ? CursorShape::Bar
                                                                               : CursorShape::Block;
        self->damage_rows(self->cursor_.row, self->cursor_.row + 1);
        break;
    case VTERM_PROP_MOUSE: {
        const bool had = self->mouse_reporting();
        self->mouse_mode_ = val->number;
        if (!had && self->mouse_reporting()) {
            self->keep_screen(); // the program is about to draw over the output
        } else if (had && !self->mouse_reporting() && !self->kept_.empty()) {
            self->restore_wanted_ = true; // it has put the output back, or is about to
            self->kept_pushed_ = false;
            self->kept_until_ = self->restore_until_ = GetTickCount64() + kRestoreMs;
        }
        if (self->scroll_hint_ >= 0) { // what the program said about the history starts or stops counting
            if (self->history_hidden()) self->scroll_offset_ = 0;
            self->damage_all_ = true;
        }
        break;
    }
    case VTERM_PROP_ALTSCREEN:
        self->alt_screen_ = val->boolean != 0;
        if (self->alt_screen_) self->scroll_offset_ = 0; // whatever history was being read, the program has the window now
        self->damage_all_ = true;
        break;
    case VTERM_PROP_TITLE: {
        if (val->string.initial) self->title_utf8_.clear();
        if (self->title_utf8_.size() < kMaxTitleBytes)
            self->title_utf8_.append(val->string.str, std::min(val->string.len, kMaxTitleBytes - self->title_utf8_.size()));
        if (val->string.final) {
            const int in_len = static_cast<int>(self->title_utf8_.size());
            const int n = MultiByteToWideChar(CP_UTF8, 0, self->title_utf8_.data(), in_len, nullptr, 0);
            self->title_.resize(static_cast<size_t>(n));
            MultiByteToWideChar(CP_UTF8, 0, self->title_utf8_.data(), in_len, self->title_.data(), n);
            self->title_changed_ = true;
        }
        return 1;
    }
    default:
        return 0;
    }
    return 1;
}

int Terminal::on_sb_pushline(int cols, const VTermScreenCell* cells, bool continuation, void* user) {
    auto* self = static_cast<Terminal*>(user);
    if (self->sb_locked_) return 1;

    HistoryLine line;
    // Rows leave from the top: this is the top row, and the row above it is the newest in history.
    line.cont = self->top_cont_ || (continuation && !self->history_ends_blank(cols));
    self->top_cont_ = false;
    // The copy of the screen (see keep_screen) scrolls with the screen; the row
    // that leaves takes its old colours along.
    std::vector<VTermScreenCell> fixed;
    if (!self->kept_.empty() && cols == self->kept_cols_) {
        VTermScreenCell*     kept = self->kept_row(0);
        std::vector<uint8_t> lost;
        if (self->restores_ && lost_cells(cells, kept, cols, self->kept_map_, lost)) {
            fixed.assign(cells, cells + cols);
            for (int i = 0; i < cols; ++i) {
                if (!lost[static_cast<size_t>(i)]) continue;
                fixed[static_cast<size_t>(i)].attrs = kept[i].attrs;
                fixed[static_cast<size_t>(i)].fg = kept[i].fg;
                fixed[static_cast<size_t>(i)].bg = kept[i].bg;
            }
            cells = fixed.data();
        }
        // Its place is the new bottom row, which holds nothing worth keeping.
        VTermScreenCell blank{};
        blank.width = 1;
        vterm_state_get_default_colors(self->state_, &blank.fg, &blank.bg);
        std::fill(kept, kept + cols, blank);
        self->kept_top_ = (self->kept_top_ + 1) % self->kept_rows_;
        self->kept_pushed_ = true;
    }
    const int used = used_cells(cells, cols);
    line.cells.resize(static_cast<size_t>(used));
    for (int i = 0; i < used; ++i) line.cells[static_cast<size_t>(i)] = self->history_cell(cells[i]);
    self->history_append(std::move(line), cols, false);
    return 1;
}

int Terminal::on_sb_clear(void* user) {
    auto* self = static_cast<Terminal*>(user);
    self->scrollback_.clear();
    self->scroll_offset_ = 0;
    self->last_exact_ = true;
    self->top_cont_ = false;
    self->damage_all_ = true;
    return 1;
}
