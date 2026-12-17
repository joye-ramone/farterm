// Tests of the terminal state (src/terminal.cpp) that need no window and no
// child process: bytes go in with feed(), and the cells, the history, the
// search and the reports are read back. Built as farterm_tests and run by
// ctest; the GitHub build runs it too.
//
//   farterm_tests            run everything
//   farterm_tests <word>     run the tests whose name contains <word>

#include "terminal.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

int         g_checks = 0;
int         g_failed = 0;
const char* g_test = "";

std::string show(const std::string& s) { return '"' + s + '"'; }
std::string show(const char* s) { return show(std::string(s)); }
std::string show(const std::wstring& s) {
    std::string out = "L\"";
    for (const wchar_t ch : s) out += ch < 0x80 ? static_cast<char>(ch) : '?';
    return out + '"';
}
std::string show(unsigned long long v) { return std::to_string(v); }
std::string show(int v) { return std::to_string(v); }
std::string show(unsigned v) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%06X", v);
    return buf;
}
std::string show(ProgressState v) { return std::to_string(static_cast<int>(v)); }
std::string show(CursorShape v) { return std::to_string(static_cast<int>(v)); }

void fail(const char* file, int line, const std::string& what) {
    ++g_failed;
    std::printf("  FAILED %s:%d  [%s]\n         %s\n", file, line, g_test, what.c_str());
}

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        if (!(cond)) fail(__FILE__, __LINE__, #cond);                                                                  \
    } while (0)

#define CHECK_EQ(got, want)                                                                                            \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        const auto got_ = (got);                                                                                       \
        const auto want_ = (want);                                                                                     \
        if (!(got_ == want_))                                                                                          \
            fail(__FILE__, __LINE__, std::string(#got) + " is " + show(got_) + ", expected " + show(want_));           \
    } while (0)

// A terminal with everything it sends to the child collected in `sent`.
struct Term {
    Terminal    t;
    std::string sent;

    Term(int cols, int rows, int scrollback = 1000) {
        TerminalOptions options;
        options.scrollback = scrollback;
        const bool ok = t.init(
            cols, rows, options,
            [](const char* data, size_t len, void* user) { static_cast<Term*>(user)->sent.append(data, len); }, this);
        if (!ok) fail(__FILE__, __LINE__, "Terminal::init failed");
    }
    void feed(std::string_view s) { t.feed(s.data(), s.size()); }
};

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

// The text of a row of the window as it is scrolled now, without trailing blanks.
std::string view_text(const Terminal& t, int view_row) {
    std::string out;
    for (int col = 0; col < t.cols(); ++col) {
        CellView cell;
        t.get_cell(view_row, col, cell);
        if (cell.width == 0) continue; // the right half of a wide character
        if (cell.chars[0] == 0) {
            out += ' ';
            continue;
        }
        for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i]; ++i) append_utf8(out, cell.chars[i]);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// The text of a row of the live screen.
std::string screen_text(Terminal& t, int row) {
    const int offset = t.scroll_offset();
    t.scroll_to_bottom();
    std::string out = view_text(t, row);
    t.scroll_to(offset);
    return out;
}

// History and screen as whole lines: rows that wrap into the next are joined.
// Stops at the first blank line after the text.
std::vector<std::string> lines(Terminal& t) {
    const int                offset = t.scroll_offset();
    std::vector<std::string> out;
    std::string              line;
    bool                     open = false;
    for (int row = 0; row < t.total_rows(); ++row) {
        t.scroll_to(t.history_size() - row > 0 ? t.history_size() - row : 0);
        const int view_row = t.view_row_of(row);
        line += view_text(t, view_row);
        open = true;
        if (!t.wraps_to_next(view_row)) {
            out.push_back(line);
            line.clear();
            open = false;
        }
    }
    if (open) out.push_back(line);
    while (!out.empty() && out.back().empty()) out.pop_back();
    t.scroll_to(offset);
    return out;
}

// "L07 01abcdefgh02abcdefgh ... END07": a line that says where it starts and ends.
std::string numbered(int n, int chunks) {
    char        buf[32];
    std::string out;
    std::snprintf(buf, sizeof buf, "L%02d ", n);
    out = buf;
    for (int i = 1; i <= chunks; ++i) {
        std::snprintf(buf, sizeof buf, "%02dabcdefgh", i);
        out += buf;
    }
    std::snprintf(buf, sizeof buf, " END%02d", n);
    return out + buf;
}

std::u32string u32(std::string_view ascii) { return std::u32string(ascii.begin(), ascii.end()); }

const char* const kEsc = "\x1b";
#define ST "\x1b\\"
#define BEL "\x07"

// ------------------------------------------------------------------------------------------------------------------

void test_text_and_colours() {
    Term x(40, 5);
    x.feed("hello \x1b[31mred\x1b[0m \x1b[1;4mbu\x1b[0m");
    CHECK_EQ(view_text(x.t, 0), "hello red bu");
    CellView cell;
    x.t.get_cell(0, 0, cell);
    CHECK_EQ(cell.fg, 0xC0C0C0u);
    CHECK_EQ(cell.bg, 0x000000u);
    x.t.get_cell(0, 6, cell);
    CHECK_EQ(cell.fg, 0x800000u); // the classic console's dark red, not xterm's
    x.t.get_cell(0, 10, cell);
    CHECK(cell.bold);
    CHECK(cell.underline);
    CHECK_EQ(x.t.cursor_col(), 12);
    CHECK_EQ(x.t.cursor_view_row(), 0);

    // 24-bit and reverse.
    x.feed("\r\n\x1b[38;2;1;2;3;48;2;4;5;6mT\x1b[0m\x1b[7mR\x1b[0m");
    x.t.get_cell(1, 0, cell);
    CHECK_EQ(cell.fg, 0x010203u);
    CHECK_EQ(cell.bg, 0x040506u);
    x.t.get_cell(1, 1, cell);
    CHECK_EQ(cell.fg, 0x000000u);
    CHECK_EQ(cell.bg, 0xC0C0C0u);
}

void test_wide_characters() {
    Term x(10, 3);
    x.feed("a\xE4\xB8\xAD" "b"); // a, U+4E2D (two cells), b
    CellView cell;
    x.t.get_cell(0, 1, cell);
    CHECK_EQ(cell.chars[0], 0x4E2Du);
    CHECK_EQ(static_cast<int>(cell.width), 2);
    x.t.get_cell(0, 2, cell);
    CHECK_EQ(static_cast<int>(cell.width), 0);
    x.t.get_cell(0, 3, cell);
    CHECK_EQ(cell.chars[0], static_cast<uint32_t>('b'));
}

void test_cursor() {
    Term x(20, 5);
    CHECK(x.t.cursor_visible());
    x.feed("\x1b[?25l");
    CHECK(!x.t.cursor_visible());
    x.feed("\x1b[?25h\x1b[5 q");
    CHECK(x.t.cursor_visible());
    CHECK_EQ(x.t.cursor_shape(), CursorShape::Bar);
    x.feed("\x1b[3 q");
    CHECK_EQ(x.t.cursor_shape(), CursorShape::Underline);
    x.feed("\x1b[3;7H");
    CHECK_EQ(x.t.cursor_view_row(), 2);
    CHECK_EQ(x.t.cursor_col(), 6);
}

void test_replies() {
    Term x(20, 5);
    x.feed("\x1b[c"); // "what are you?"
    CHECK(x.sent.rfind("\x1b[?", 0) == 0);
    x.sent.clear();
    x.feed("\x1b[2;5H\x1b[6n"); // "where is the cursor?"
    CHECK_EQ(x.sent, "\x1b[2;5R");
}

void test_history_and_scrolling() {
    Term x(40, 5);
    for (int i = 0; i < 12; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "line%02d\r\n", i);
        x.feed(buf);
    }
    // 12 lines and the cursor's empty row: the last 4 lines are on the screen.
    CHECK_EQ(x.t.history_size(), 8);
    CHECK_EQ(x.t.total_rows(), 13);
    CHECK_EQ(view_text(x.t, 0), "line08");
    CHECK_EQ(view_text(x.t, 3), "line11");

    x.t.scroll_lines(3);
    CHECK_EQ(x.t.scroll_offset(), 3);
    CHECK_EQ(view_text(x.t, 0), "line05");
    CHECK_EQ(screen_text(x.t, 0), "line08"); // the live screen is where it was
    CHECK_EQ(x.t.cursor_view_row(), 4 + 3);  // and the cursor has gone down with it

    x.t.scroll_lines(100); // no further than the oldest line
    CHECK_EQ(x.t.scroll_offset(), 8);
    CHECK_EQ(view_text(x.t, 0), "line00");
    x.t.scroll_lines(-100);
    CHECK_EQ(x.t.scroll_offset(), 0);
    x.t.scroll_to(5);
    CHECK_EQ(view_text(x.t, 0), "line03");
    x.t.scroll_to_bottom();
    CHECK_EQ(x.t.scroll_offset(), 0);
}

void test_history_limit() {
    Term x(40, 5, 5);
    for (int i = 0; i < 12; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "line%02d\r\n", i);
        x.feed(buf);
    }
    CHECK_EQ(x.t.history_size(), 5);
    CHECK_EQ(x.t.history_dropped(), 3ull);
    x.t.scroll_lines(100);
    CHECK_EQ(view_text(x.t, 0), "line03");

    Term none(40, 5, 0);
    for (int i = 0; i < 12; ++i) none.feed("x\r\n");
    CHECK_EQ(none.t.history_size(), 0);
}

void test_history_cleared() {
    Term x(40, 5);
    for (int i = 0; i < 12; ++i) x.feed("x\r\n");
    x.t.scroll_lines(2);
    x.feed("\x1b[3J");
    CHECK_EQ(x.t.history_size(), 0);
    CHECK_EQ(x.t.scroll_offset(), 0);
}

void test_wrapping() {
    Term x(20, 5);
    x.feed("0123456789012345678901234567890123456789012345678\r\nnext");
    CHECK(x.t.wraps_to_next(0));
    CHECK(x.t.wraps_to_next(1));
    CHECK(!x.t.wraps_to_next(2));
    CHECK(!x.t.wraps_to_next(3));
    CHECK_EQ(x.t.wrapped_cells(0), 20);
    const std::vector<std::string> got = lines(x.t);
    CHECK_EQ(got.size(), static_cast<size_t>(2));
    if (got.size() == 2) {
        CHECK_EQ(got[0], "0123456789012345678901234567890123456789012345678");
        CHECK_EQ(got[1], "next");
    }
}

// A row that ends in blanks did not wrap, whatever the console host said: Far
// paints its panels row by row and each row is full width.
void test_full_width_rows_are_not_one_line() {
    Term x(20, 5);
    x.feed("left panel row     |"); // exactly 20 cells, the cursor stays on the row
    x.feed("second row         |");
    CHECK(x.t.wraps_to_next(0)); // text up to the edge and text straight after it: one line
    Term y(20, 5);
    y.feed("ends in blanks      ");
    y.feed("second row");
    CHECK(!y.t.wraps_to_next(0));
}

void test_history_rewrap() {
    Term x(80, 5);
    for (int i = 1; i <= 10; ++i) x.feed(numbered(i, 13) + "\r\n"); // 139 characters: two rows each
    CHECK_EQ(x.t.history_size(), 16);                                // lines 1..8
    std::vector<std::string> got = lines(x.t);
    CHECK_EQ(got.size(), static_cast<size_t>(10));
    for (size_t i = 0; i < got.size() && i < 10; ++i) CHECK_EQ(got[i], numbered(static_cast<int>(i) + 1, 13));

    // Wider: every line of history fits a row. (The screen itself is the
    // console host's to redraw, so only the lines already in history count.)
    x.t.resize(160, 5);
    got = lines(x.t);
    CHECK(got.size() >= 8);
    for (size_t i = 0; i < 8 && i < got.size(); ++i) CHECK_EQ(got[i], numbered(static_cast<int>(i) + 1, 13));
    x.t.scroll_to(x.t.history_size());
    CHECK_EQ(view_text(x.t, 0), numbered(1, 13));
    CHECK_EQ(view_text(x.t, 1), numbered(2, 13));
    CHECK(!x.t.wraps_to_next(0));
    x.t.scroll_to_bottom();

    // Narrower: four rows a line, still the same lines.
    x.t.resize(40, 5);
    got = lines(x.t);
    CHECK(got.size() >= 8);
    for (size_t i = 0; i < 8 && i < got.size(); ++i) CHECK_EQ(got[i], numbered(static_cast<int>(i) + 1, 13));
    x.t.scroll_to(x.t.history_size());
    CHECK_EQ(view_text(x.t, 0), numbered(1, 13).substr(0, 40));
    CHECK(x.t.wraps_to_next(0));
    x.t.scroll_to_bottom();

    // And back.
    x.t.resize(80, 5);
    got = lines(x.t);
    CHECK(got.size() >= 8);
    for (size_t i = 0; i < 8 && i < got.size(); ++i) CHECK_EQ(got[i], numbered(static_cast<int>(i) + 1, 13));
}

// A shorter window: the rows that no longer fit go into history, not away.
void test_shrinking_keeps_rows() {
    Term x(40, 10);
    for (int i = 0; i < 9; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "line%02d\r\n", i);
        x.feed(buf);
    }
    CHECK_EQ(x.t.history_size(), 0);
    x.t.resize(40, 4);
    const std::vector<std::string> got = lines(x.t);
    CHECK(got.size() >= 6);
    for (size_t i = 0; i < 6 && i < got.size(); ++i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "line%02d", static_cast<int>(i));
        CHECK_EQ(got[i], buf);
    }
    CHECK(x.t.history_size() >= 6);
}

// A line of wide characters wraps between two of them; in history it is still one line.
void test_wide_line_in_history() {
    Term x(10, 3);
    std::string text;
    for (int i = 0; i < 12; ++i) text += "\xE4\xB8\xAD";
    x.feed(text + "\r\n\r\n\r\n\r\n");
    CHECK(x.t.history_size() >= 3);
    const std::vector<std::string> got = lines(x.t);
    CHECK(!got.empty());
    if (!got.empty()) CHECK_EQ(got[0], text);
}

void test_find() {
    Term x(40, 5);
    for (int i = 0; i < 12; ++i) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "row%02d Needle%02d\r\n", i, i);
        x.feed(buf);
    }
    TextMatch m;
    // From the very end, towards older text: the newest one, letter case ignored.
    CHECK(x.t.find(u32("needle"), -1, -1, true, m));
    CHECK_EQ(m.row0, 11);
    CHECK_EQ(m.col0, 6);
    CHECK_EQ(m.row1, 11);
    CHECK_EQ(m.col1, 11);
    // The one before it.
    CHECK(x.t.find(u32("NEEDLE"), m.row0, m.col0, true, m));
    CHECK_EQ(m.row0, 10);
    // History is searched too, and the rows are numbered from its oldest line.
    CHECK(x.t.find(u32("needle03"), -1, -1, true, m));
    CHECK_EQ(m.row0, 3);
    // Forward from the very start, then on from there.
    CHECK(x.t.find(u32("needle"), -1, -1, false, m));
    CHECK_EQ(m.row0, 0);
    CHECK(x.t.find(u32("needle"), m.row0, m.col0, false, m));
    CHECK_EQ(m.row0, 1);
    // Nothing older than the oldest, and nothing that is not there.
    CHECK(x.t.find(u32("needle"), 0, 6, false, m));
    CHECK(!x.t.find(u32("needle"), 0, 6, true, m));
    CHECK(!x.t.find(u32("haystack"), -1, -1, true, m));
    CHECK(!x.t.find(u32(""), -1, -1, true, m));
}

void test_find_across_a_wrap() {
    Term x(20, 5);
    x.feed("0123456789abcdeNEEDLEfghij\r\n"); // the word sits over the edge of the row
    TextMatch m;
    CHECK(x.t.find(u32("needle"), -1, -1, true, m));
    CHECK_EQ(m.row0, 0);
    CHECK_EQ(m.col0, 15);
    CHECK_EQ(m.row1, 1);
    CHECK_EQ(m.col1, 0);
}

void test_alternate_screen() {
    Term x(40, 5);
    for (int i = 0; i < 12; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "line%02d\r\n", i);
        x.feed(buf);
    }
    x.t.scroll_lines(3);
    CHECK(!x.t.alt_screen());
    x.feed("\x1b[?1049h\x1b[HFULLSCREEN");
    CHECK(x.t.alt_screen());
    CHECK_EQ(x.t.scroll_offset(), 0); // the program has the window now
    CHECK_EQ(view_text(x.t, 0), "FULLSCREEN");
    x.t.scroll_lines(5); // history is not shown over a full-screen program
    CHECK_EQ(x.t.scroll_offset(), 0);
    x.t.scroll_to(5);
    CHECK_EQ(x.t.scroll_offset(), 0);
    CHECK_EQ(view_text(x.t, 0), "FULLSCREEN");

    TextMatch m;
    CHECK(x.t.find(u32("fullscreen"), -1, -1, true, m));
    CHECK(!x.t.find(u32("line0"), -1, -1, true, m)); // nor searched

    x.feed("\x1b[?1049l");
    CHECK(!x.t.alt_screen());
    CHECK_EQ(view_text(x.t, 3), "line11"); // the old screen is back
    CHECK_EQ(x.t.history_size(), 8);       // and the full-screen program left nothing in history
    x.t.scroll_lines(2);
    CHECK_EQ(x.t.scroll_offset(), 2);
    CHECK(x.t.find(u32("line0"), -1, -1, true, m));
}

void test_title() {
    Term x(40, 5);
    CHECK(!x.t.take_title_changed());
    x.feed("\x1b]0;hello \xD0\xB6" BEL);
    CHECK(x.t.take_title_changed());
    CHECK(!x.t.take_title_changed());
    CHECK_EQ(x.t.title(), std::wstring(L"hello \x0436"));
    x.feed("\x1b]2;second" ST);
    CHECK_EQ(x.t.title(), std::wstring(L"second"));

    // A title without end is cut, not kept.
    x.feed("\x1b]0;" + std::string(10000, 'a') + BEL);
    CHECK_EQ(x.t.title().size(), static_cast<size_t>(4096));
}

void test_progress_report() {
    Term x(40, 5);
    CHECK_EQ(x.t.progress_state(), ProgressState::None);
    CHECK(!x.t.take_report_changed());
    x.feed("\x1b]9;4;1;40" ST);
    CHECK(x.t.take_report_changed());
    CHECK(!x.t.take_report_changed());
    CHECK_EQ(x.t.progress_state(), ProgressState::Normal);
    CHECK_EQ(x.t.progress_percent(), 40);
    x.feed("\x1b]9;4;1;40" ST); // the same again is not a change
    CHECK(!x.t.take_report_changed());
    x.feed("\x1b]9;4;2" BEL); // an error keeps the percentage
    CHECK_EQ(x.t.progress_state(), ProgressState::Error);
    CHECK_EQ(x.t.progress_percent(), 40);
    x.feed("\x1b]9;4;4" BEL);
    CHECK_EQ(x.t.progress_state(), ProgressState::Paused);
    x.feed("\x1b]9;4;3" BEL);
    CHECK_EQ(x.t.progress_state(), ProgressState::Indeterminate);
    x.feed("\x1b]9;4;1;250" BEL);
    CHECK_EQ(x.t.progress_percent(), 100);
    x.feed("\x1b]9;4;7;10" BEL); // no such state
    CHECK_EQ(x.t.progress_state(), ProgressState::Normal);
    x.feed("\x1b]9;4;x" BEL);
    CHECK_EQ(x.t.progress_state(), ProgressState::Normal);
    x.feed("\x1b]9;4;0" BEL);
    CHECK_EQ(x.t.progress_state(), ProgressState::None);
    CHECK_EQ(x.t.progress_percent(), 0);
}

void test_folder_report() {
    Term x(40, 5);
    x.feed("\x1b]9;9;C:\\Windows\\Fonts" ST);
    CHECK(x.t.take_report_changed());
    CHECK_EQ(x.t.reported_dir(), std::wstring(L"C:\\Windows\\Fonts"));

    // Only a folder on a drive is taken: a new tab is started there, and a
    // \\server\share name would make farterm call on a server of the sender's choosing.
    x.feed("\x1b]9;9;\\\\server\\share\\dir" ST);
    x.feed("\x1b]9;9;relative\\dir" ST);
    x.feed("\x1b]9;9;C:" ST);
    x.feed("\x1b]9;9;" ST);
    x.feed("\x1b]7;file://server/share/dir" ST);
    x.feed("\x1b]7;http://host/C:/x" ST);
    CHECK(!x.t.take_report_changed());
    CHECK_EQ(x.t.reported_dir(), std::wstring(L"C:\\Windows\\Fonts"));

    // OSC 7: a URI with forward slashes and %XX, or the path as it is (Far). The host is not used.
    x.feed("\x1b]7;file://somehost/D:/Program%20Files/x" ST);
    CHECK_EQ(x.t.reported_dir(), std::wstring(L"D:\\Program Files\\x"));
    x.feed("\x1b]7;file:///e:/work" BEL);
    CHECK_EQ(x.t.reported_dir(), std::wstring(L"e:\\work"));
    x.feed("\x1b]7;file://pc/C:\\Users" BEL);
    CHECK_EQ(x.t.reported_dir(), std::wstring(L"C:\\Users"));
    x.feed("\x1b]7;file://pc/C:/bad%00name" BEL); // a control character
    CHECK_EQ(x.t.reported_dir(), std::wstring(L"C:\\Users"));
    x.feed("\x1b]9;9;C:\\" + std::string(2000, 'a') + ST); // absurdly long
    CHECK_EQ(x.t.reported_dir(), std::wstring(L"C:\\Users"));
}

void test_picture_requests() {
    Term         x(80, 25);
    ImageCommand cmd;
    CHECK(!x.t.take_image_command(cmd));

    x.feed("\x1b]9999;img;2;3;10;5;C:\\pics\\a;b.png" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK(!cmd.clear);
    CHECK_EQ(cmd.col, 2);
    CHECK_EQ(cmd.row, 3);
    CHECK_EQ(cmd.cols, 10);
    CHECK_EQ(cmd.rows, 5);
    CHECK_EQ(cmd.path, std::wstring(L"C:\\pics\\a;b.png")); // the path may hold a ';'
    CHECK(!x.t.take_image_command(cmd));

    x.feed("\x1b]9999;clr" BEL);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.clear);

    // The request arrives in pieces, as it does from a pipe.
    x.feed("\x1b]99");
    x.feed("99;img;0;0;4");
    x.feed("0;20;D:\\x.jp");
    x.feed("g\x1b");
    CHECK(!x.t.take_image_command(cmd));
    x.feed("\\");
    CHECK(x.t.take_image_command(cmd));
    CHECK_EQ(cmd.cols, 40);
    CHECK_EQ(cmd.rows, 20);
    CHECK_EQ(cmd.path, std::wstring(L"D:\\x.jpg"));

    // Only the newest of several counts.
    x.feed("\x1b]9999;img;1;1;2;2;first" ST "\x1b]9999;img;1;1;2;2;second" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK_EQ(cmd.path, std::wstring(L"second"));
    CHECK(!x.t.take_image_command(cmd));

    // Requests that make no sense are dropped.
    x.feed("\x1b]9999;img;1;1;0;2;zero-wide" ST);
    x.feed("\x1b]9999;img;1;1;2;2;" ST);            // no path
    x.feed("\x1b]9999;img;1;1;2;path" ST);          // a field short
    x.feed("\x1b]9999;img;1;1;20000;2;huge" ST);    // five digits
    x.feed("\x1b]9999;img;1;1;2500;2;too-big" ST);  // beyond any grid
    x.feed("\x1b]9999;img;-1;1;2;2;negative" ST);
    x.feed("\x1b]9999;show;1;1;2;2;p" ST);
    x.feed("\x1b]9999;img;1;1;2;2;" + std::string(5000, 'p') + ST); // longer than a request may be
    x.feed("\x1b]9999;img;1;1;2;2;bad\xFFutf8" ST);
    CHECK(!x.t.take_image_command(cmd));
}

// What Far's plugin says about the history, and that it counts only while the
// program takes the mouse.
void test_scroll_hint() {
    Term x(40, 5);
    for (int i = 0; i < 12; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "line%02d\r\n", i);
        x.feed(buf);
    }
    TextMatch m;
    x.feed("\x1b]9999;scroll;0\x1b\\");
    CHECK(!x.t.history_hidden()); // no mouse taken: the word does not count yet
    x.t.scroll_lines(3);
    CHECK_EQ(x.t.scroll_offset(), 3);

    x.feed("\x1b[?1000h"); // the program takes the mouse: its screen is the whole window
    CHECK(x.t.history_hidden());
    CHECK(!x.t.scrolls_history());
    CHECK_EQ(x.t.scroll_offset(), 0);
    x.t.scroll_lines(3);
    CHECK_EQ(x.t.scroll_offset(), 0);
    CHECK(!x.t.find(u32("line00"), -1, -1, true, m));

    x.feed("\x1b]9999;scroll;1\x1b\\"); // panels off: the history continues the screen
    CHECK(!x.t.history_hidden());
    CHECK(x.t.scrolls_history());
    x.t.scroll_lines(3);
    CHECK_EQ(x.t.scroll_offset(), 3);
    CHECK(x.t.find(u32("line00"), -1, -1, true, m));

    x.feed("\x1b]9999;scroll;0\x1b\\"); // panels back: the view returns to the screen
    CHECK(x.t.history_hidden());
    CHECK_EQ(x.t.scroll_offset(), 0);

    x.feed("\x1b[?1000l"); // the program is gone, or runs another: a shell's rules again
    CHECK(!x.t.history_hidden());
    CHECK(!x.t.scrolls_history());
    x.t.scroll_lines(3);
    CHECK_EQ(x.t.scroll_offset(), 3);

    x.feed("\x1b[?1000h\x1b]9999;scroll\x1b\\"); // the word is taken back
    CHECK(!x.t.history_hidden());
    CHECK(!x.t.scrolls_history());
    x.feed("\x1b]9999;scroll;7\x1b\\"); // not a word that is known
    CHECK(!x.t.history_hidden());
    CHECK(!x.t.scrolls_history());

    x.feed("\x1b]9999;scroll;1\x1b\\\x1b[?1049h"); // the alternate screen has no history, whatever was said
    CHECK(x.t.history_hidden());
    CHECK(!x.t.scrolls_history());
}

void test_mouse_reports() {
    Term x(80, 25);
    CHECK(!x.t.mouse_reporting());
    x.feed("\x1b[?1000h\x1b[?1006h");
    CHECK(x.t.mouse_reporting());
    x.t.mouse_move(2, 3, VTERM_MOD_NONE);
    x.t.mouse_button(1, true, VTERM_MOD_NONE);
    CHECK_EQ(x.sent, "\x1b[<0;4;3M");
    x.sent.clear();
    x.t.mouse_button(1, false, VTERM_MOD_NONE);
    CHECK_EQ(x.sent, "\x1b[<0;4;3m");
    x.sent.clear();
    x.t.mouse_button(4, true, VTERM_MOD_NONE); // wheel up
    CHECK_EQ(x.sent, "\x1b[<64;4;3M");
    x.feed("\x1b[?1000l");
    CHECK(!x.t.mouse_reporting());
}

void test_focus_reports() {
    Term x(80, 25);
    x.t.focus(true);
    CHECK_EQ(x.sent, ""); // only a program that asked is told
    x.feed("\x1b[?1004h");
    x.sent.clear();
    x.t.focus(false);
    CHECK_EQ(x.sent, "\x1b[O");
    x.sent.clear();
    x.t.focus(true);
    CHECK_EQ(x.sent, "\x1b[I");
}

void test_damage() {
    Term                 x(40, 5);
    std::vector<uint8_t> rows;
    bool                 all = false;
    CHECK(x.t.take_damage(rows, all));
    CHECK(all); // a new terminal is drawn whole
    CHECK(!x.t.take_damage(rows, all));

    x.feed("\x1b[3;1Hx");
    CHECK(x.t.take_damage(rows, all));
    CHECK(!all);
    CHECK_EQ(rows.size(), static_cast<size_t>(5));
    if (rows.size() == 5) {
        CHECK(rows[2] != 0);
        CHECK(rows[4] == 0);
    }
    CHECK(!x.t.take_damage(rows, all));

    x.feed("\x1b[?1049h"); // another screen: everything
    CHECK(x.t.take_damage(rows, all));
    CHECK(all);
}

// Bytes that mean nothing, cut anywhere, must not bring the terminal down.
void test_noise() {
    Term     x(40, 10);
    uint32_t state = 12345;
    for (int round = 0; round < 400; ++round) {
        std::string chunk;
        const int   len = 1 + static_cast<int>((state >> 8) % 300);
        for (int i = 0; i < len; ++i) {
            state = state * 1664525u + 1013904223u;
            const uint32_t pick = (state >> 16) % 16;
            if (pick == 0)
                chunk += kEsc;
            else if (pick == 1)
                chunk += "]";
            else if (pick == 2)
                chunk += "[";
            else if (pick == 3)
                chunk += ";";
            else if (pick == 4)
                chunk += static_cast<char>('0' + (state >> 20) % 10);
            else if (pick == 5)
                chunk += "9999;img;";
            else if (pick == 6)
                chunk += "\r\n";
            else
                chunk += static_cast<char>((state >> 12) & 0xFF);
        }
        x.feed(chunk);
        if (round % 50 == 49) x.t.resize(20 + round % 60, 5 + round % 20);
    }
    CellView cell;
    for (int row = 0; row < x.t.rows(); ++row)
        for (int col = 0; col < x.t.cols(); ++col) x.t.get_cell(row, col, cell);
    TextMatch m;
    x.t.find(u32("a"), -1, -1, true, m);
    CHECK(x.t.cols() > 0);
}

struct TestCase {
    const char* name;
    void (*run)();
};

const TestCase kTests[] = {
    {"text and colours", test_text_and_colours},
    {"wide characters", test_wide_characters},
    {"cursor", test_cursor},
    {"replies", test_replies},
    {"history and scrolling", test_history_and_scrolling},
    {"history limit", test_history_limit},
    {"history cleared", test_history_cleared},
    {"wrapping", test_wrapping},
    {"full-width rows are not one line", test_full_width_rows_are_not_one_line},
    {"history re-wrap", test_history_rewrap},
    {"shrinking keeps rows", test_shrinking_keeps_rows},
    {"wide line in history", test_wide_line_in_history},
    {"find", test_find},
    {"find across a wrap", test_find_across_a_wrap},
    {"alternate screen", test_alternate_screen},
    {"title", test_title},
    {"progress report", test_progress_report},
    {"folder report", test_folder_report},
    {"picture requests", test_picture_requests},
    {"scroll hint", test_scroll_hint},
    {"mouse reports", test_mouse_reports},
    {"focus reports", test_focus_reports},
    {"damage", test_damage},
    {"noise", test_noise},
};

} // namespace

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int         ran = 0;
    for (const TestCase& test : kTests) {
        if (filter && !std::strstr(test.name, filter)) continue;
        g_test = test.name;
        const int before = g_failed;
        test.run();
        std::printf("%s  %s\n", g_failed == before ? "ok    " : "FAILED", test.name);
        ++ran;
    }
    std::printf("\n%d tests, %d checks, %d failed\n", ran, g_checks, g_failed);
    return g_failed == 0 && ran > 0 ? 0 : 1;
}
