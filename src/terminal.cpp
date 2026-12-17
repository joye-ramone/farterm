#include "terminal.h"

#include <windows.h>

#include <algorithm>
#include <cstring>

namespace {

constexpr uint32_t kWideContinuation = static_cast<uint32_t>(-1); // libvterm's marker for the right half

constexpr uint32_t kAttrBold = 1u << 24;
constexpr uint32_t kAttrItalic = 1u << 25;
constexpr uint32_t kAttrUnderline = 1u << 26;
constexpr uint32_t kAttrStrike = 1u << 27;

VTermColor make_color(uint32_t rgb) {
    VTermColor c;
    vterm_color_rgb(&c, static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb));
    return c;
}

} // namespace

Terminal::~Terminal() {
    if (vt_) vterm_free(vt_);
}

bool Terminal::init(int cols, int rows, const TerminalOptions& options, WriteFn write, void* user) {
    cols_ = cols;
    rows_ = rows;
    default_fg_ = options.fg & 0xFFFFFF;
    default_bg_ = options.bg & 0xFFFFFF;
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
    callbacks.sb_pushline = on_sb_pushline;
    callbacks.sb_popline = on_sb_popline;
    callbacks.sb_clear = on_sb_clear;
    vterm_screen_set_callbacks(screen_, &callbacks, this);
    static VTermStateFallbacks fallbacks; // sequences libvterm does not know itself
    fallbacks.osc = on_osc;
    vterm_screen_set_unrecognised_fallbacks(screen_, &fallbacks, this);
    vterm_screen_enable_altscreen(screen_, 1);
    // Row by row: the other merge modes fold an update into one bounding box, and
    // Far's smallest update (cursor line + status line) spans most of the screen.
    vterm_screen_set_damage_merge(screen_, VTERM_DAMAGE_ROW);
    vterm_screen_reset(screen_, 1);

    for (int i = 0; i < 16; ++i) {
        const VTermColor c = make_color(options.palette[i] & 0xFFFFFF);
        vterm_state_set_palette_color(state_, i, &c);
    }
    const VTermColor fg = make_color(default_fg_);
    const VTermColor bg = make_color(default_bg_);
    vterm_screen_set_default_colors(screen_, &fg, &bg);
    return true;
}

void Terminal::feed(const char* data, size_t len) {
    vterm_input_write(vt_, data, len);
    vterm_screen_flush_damage(screen_);
}

void Terminal::resize(int cols, int rows) {
    if (cols == cols_ && rows == rows_) return;
    cols_ = cols;
    rows_ = rows;
    damage_rows_.assign(static_cast<size_t>(rows), 0);
    vterm_set_size(vt_, rows, cols);
    vterm_screen_flush_damage(screen_);
    scroll_offset_ = std::min(scroll_offset_, static_cast<int>(scrollback_.size()));
    damage_all_ = true;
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

    const int row = view_row - scroll_offset_;
    if (row < 0) {
        // History line.
        const int index = static_cast<int>(scrollback_.size()) + row;
        if (index < 0) return;
        const SbLine& line = scrollback_[static_cast<size_t>(index)];
        if (col >= static_cast<int>(line.size())) return;
        const SbCell& c = line[static_cast<size_t>(col)];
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
    const int max_offset = static_cast<int>(scrollback_.size());
    const int next = std::clamp(scroll_offset_ + lines, 0, max_offset);
    if (next != scroll_offset_) {
        scroll_offset_ = next;
        damage_all_ = true;
    }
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
    if (!image_cmd_pending_) return false;
    image_cmd_pending_ = false;
    out = std::move(image_cmd_);
    return true;
}

// --- OSC 9999: image overlay ---

namespace {

constexpr int    kImageOsc = 9999;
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

} // namespace

int Terminal::on_osc(int command, VTermStringFragment frag, void* user) {
    if (command != kImageOsc) return 0;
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
        if (!self->osc_overflow_) self->parse_image_osc();
        self->osc_buf_.clear();
    }
    return 1;
}

void Terminal::parse_image_osc() {
    const std::string& s = osc_buf_;
    if (s == "clr") {
        image_cmd_ = ImageCommand{};
        image_cmd_pending_ = true;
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

    // The rest is the path, which may itself contain ';'.
    const int in_len = static_cast<int>(s.size() - pos);
    if (in_len <= 0) return;
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data() + pos, in_len, nullptr, 0);
    if (n <= 0) return;
    cmd.path.resize(static_cast<size_t>(n));
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data() + pos, in_len, cmd.path.data(), n);

    image_cmd_ = std::move(cmd);
    image_cmd_pending_ = true;
}

// --- libvterm callbacks ---

void Terminal::on_output(const char* s, size_t len, void* user) {
    auto* self = static_cast<Terminal*>(user);
    if (self->write_) self->write_(s, len, self->write_user_);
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
    case VTERM_PROP_MOUSE:
        self->mouse_mode_ = val->number;
        break;
    case VTERM_PROP_ALTSCREEN:
        self->alt_screen_ = val->boolean != 0;
        self->damage_all_ = true;
        break;
    case VTERM_PROP_TITLE: {
        if (val->string.initial) self->title_utf8_.clear();
        self->title_utf8_.append(val->string.str, val->string.len);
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

int Terminal::on_sb_pushline(int cols, const VTermScreenCell* cells, void* user) {
    auto* self = static_cast<Terminal*>(user);

    // Drop trailing cells that would render as plain background anyway.
    int used = cols;
    while (used > 0) {
        const VTermScreenCell& c = cells[used - 1];
        const bool blank = (c.chars[0] == 0 || c.chars[0] == ' ') && VTERM_COLOR_IS_DEFAULT_BG(&c.bg) &&
                           !c.attrs.reverse && !c.attrs.underline && !c.attrs.strike;
        if (!blank) break;
        --used;
    }

    SbLine line(static_cast<size_t>(used));
    for (int i = 0; i < used; ++i) {
        const VTermScreenCell& c = cells[i];
        uint32_t fg = self->to_rgb(c.fg);
        uint32_t bg = self->to_rgb(c.bg);
        if (c.attrs.reverse) std::swap(fg, bg);
        if (c.attrs.conceal) fg = bg;

        SbCell& out = line[static_cast<size_t>(i)];
        const bool continuation = c.chars[0] == kWideContinuation;
        out.ch = continuation ? 0 : c.chars[0];
        out.fg_attrs = fg | (c.attrs.bold ? kAttrBold : 0) | (c.attrs.italic ? kAttrItalic : 0) |
                       (c.attrs.underline ? kAttrUnderline : 0) | (c.attrs.strike ? kAttrStrike : 0);
        const uint32_t width = continuation ? 0u : (c.width == 2 ? 2u : 1u);
        out.bg_width = bg | (width << 24);
    }

    self->scrollback_.push_back(std::move(line));
    if (self->scrollback_.size() > self->max_scrollback_) {
        self->scrollback_.pop_front();
    } else if (self->scroll_offset_ > 0) {
        ++self->scroll_offset_; // keep the lines the user is reading in place
    }
    return 1;
}

int Terminal::on_sb_popline(int cols, VTermScreenCell* cells, void* user) {
    auto* self = static_cast<Terminal*>(user);
    if (self->scrollback_.empty()) return 0;

    const SbLine line = std::move(self->scrollback_.back());
    self->scrollback_.pop_back();
    if (self->scroll_offset_ > 0) --self->scroll_offset_;

    const VTermColor default_fg = make_color(self->default_fg_);
    const VTermColor default_bg = make_color(self->default_bg_);
    for (int i = 0; i < cols; ++i) {
        VTermScreenCell& out = cells[i];
        std::memset(&out, 0, sizeof(out));
        out.width = 1; // libvterm advances by width, so it must never be 0
        out.fg = default_fg;
        out.bg = default_bg;
        if (i >= static_cast<int>(line.size())) continue;

        const SbCell& c = line[static_cast<size_t>(i)];
        const uint32_t width = c.bg_width >> 24;
        out.chars[0] = width == 0 ? 0 : c.ch;
        out.width = width == 2 ? 2 : 1;
        out.attrs.bold = (c.fg_attrs & kAttrBold) != 0;
        out.attrs.italic = (c.fg_attrs & kAttrItalic) != 0;
        out.attrs.underline = (c.fg_attrs & kAttrUnderline) ? 1 : 0;
        out.attrs.strike = (c.fg_attrs & kAttrStrike) != 0;
        out.fg = make_color(c.fg_attrs & 0xFFFFFF);
        out.bg = make_color(c.bg_width & 0xFFFFFF);
    }
    return 1;
}

int Terminal::on_sb_clear(void* user) {
    auto* self = static_cast<Terminal*>(user);
    self->scrollback_.clear();
    self->scroll_offset_ = 0;
    self->damage_all_ = true;
    return 1;
}
