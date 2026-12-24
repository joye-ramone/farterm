// Tests of the terminal state (src/terminal.cpp) that need no window and no
// child process: bytes go in with feed(), and the cells, the history, the
// search and the reports are read back. The tests of the DDS decoder
// (dds_tests.cpp) run from here too. Built as farterm_tests and run by ctest;
// the GitHub build runs it too.
//
//   farterm_tests            run everything
//   farterm_tests <word>     run the tests whose name contains <word>
//   farterm_tests --dds-list <file> [box]
//                            decode the DDS files listed in <file> (dds_tests.cpp)
//   farterm_tests --svg-list <file> [box] [folder]
//                            draw the SVG files listed in <file>, into <folder> if given (svg_tests.cpp)

#include "config.h"
#include "environment.h"
#include "paste.h"
#include "terminal.h"
#include "upright.h"
#include "zoom.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

// dds_tests.cpp: one group of its checks, each reported through `report`.
void run_dds_tests(const char* which, void (*report)(bool ok, const char* file, int line, const std::string& what));
int  run_dds_list(const char* list_path, int box);
// svg_tests.cpp: the same.
void run_svg_tests(const char* which, void (*report)(bool ok, const char* file, int line, const std::string& what));
int  run_svg_list(const char* list_path, int box, const char* folder);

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

// The words about the picture that is shown: closer, back, over to one side.
void test_picture_view_words() {
    Term         x(80, 25);
    ImageCommand cmd;

    // They follow the picture they are about, in the order they came.
    x.feed("\x1b]9999;img;0;1;80;24;C:\\a.png" ST "\x1b]9999;zoom;in" ST "\x1b]9999;zoom;out;12;7" ST
           "\x1b]9999;pan;-3;2" ST "\x1b]9999;zoom;fit" ST "\x1b]9999;zoom;real" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::None);
    CHECK_EQ(cmd.path, std::wstring(L"C:\\a.png"));
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::Zoom);
    CHECK_EQ(cmd.steps, 1);
    CHECK_EQ(cmd.at_col, -1);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::Zoom);
    CHECK_EQ(cmd.steps, -1);
    CHECK_EQ(cmd.at_col, 12);
    CHECK_EQ(cmd.at_row, 7);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::Pan);
    CHECK_EQ(cmd.dx, -3);
    CHECK_EQ(cmd.dy, 2);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::Fit);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::RealSize);
    CHECK(!x.t.take_image_command(cmd));

    // A new picture, or none, leaves nothing of what was said about the old one.
    x.feed("\x1b]9999;zoom;in" ST "\x1b]9999;img;0;1;80;24;C:\\b.png" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK_EQ(cmd.path, std::wstring(L"C:\\b.png"));
    CHECK(!x.t.take_image_command(cmd));
    x.feed("\x1b]9999;pan;1;1" ST "\x1b]9999;clr" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.clear && cmd.view == ViewOp::None);
    CHECK(!x.t.take_image_command(cmd));

    // What is behind the picture follows it; a new picture starts without.
    x.feed("\x1b]9999;img;0;1;80;24;C:\\c.png" ST "\x1b]9999;back;2" ST "\x1b]9999;back;0" ST "\x1b]9999;back;1" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK_EQ(cmd.path, std::wstring(L"C:\\c.png"));
    for (const int want : {kBackSquares, kBackCells, kBackWhite}) {
        CHECK(x.t.take_image_command(cmd));
        CHECK(cmd.view == ViewOp::Back && !cmd.clear);
        CHECK_EQ(cmd.back, want);
    }
    CHECK(!x.t.take_image_command(cmd));
    x.feed("\x1b]9999;back;" ST "\x1b]9999;back;3" ST "\x1b]9999;back;-1" ST "\x1b]9999;back;1;1" ST "\x1b]9999;back;01" ST
           "\x1b]9999;back" ST "\x1b]9999;backs;1" ST);
    CHECK(!x.t.take_image_command(cmd));

    // "leave" is a word about the picture too; a new picture after it stands.
    x.feed("\x1b]9999;leave" ST "\x1b]9999;leave;1" ST "\x1b]9999;leaves" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::Leave && !cmd.clear && !cmd.next);
    CHECK(!x.t.take_image_command(cmd));
    x.feed("\x1b]9999;leave;next" ST "\x1b]9999;leave;nex" ST "\x1b]9999;leave;" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::Leave && cmd.next);
    CHECK(!x.t.take_image_command(cmd));
    x.feed("\x1b]9999;leave" ST "\x1b]9999;img;0;1;80;24;C:\\d.png" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::None);
    CHECK_EQ(cmd.path, std::wstring(L"C:\\d.png"));
    CHECK(!x.t.take_image_command(cmd));

    // Pictures that may be asked for next follow theirs; their names may hold a ';'.
    x.feed("\x1b]9999;img;0;1;80;24;C:\\e.png" ST "\x1b]9999;ahead;C:\\a;b.png" ST "\x1b]9999;ahead;" ST "\x1b]9999;ahead" ST
           "\x1b]9999;ahead;\xff" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::None);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::Ahead && !cmd.clear);
    CHECK_EQ(cmd.path, std::wstring(L"C:\\a;b.png"));
    CHECK(!x.t.take_image_command(cmd));

    // Where a line about the picture goes.
    x.feed("\x1b]9999;info;12;1" ST "\x1b]9999;info" ST "\x1b]9999;info;" ST "\x1b]9999;info;1" ST "\x1b]9999;info;-1;1" ST
           "\x1b]9999;info;1;2;3" ST "\x1b]9999;infos" ST);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::Info && !cmd.clear);
    CHECK_EQ(cmd.info_col, 12);
    CHECK_EQ(cmd.info_row, 1);
    CHECK(x.t.take_image_command(cmd));
    CHECK(cmd.view == ViewOp::Info && cmd.info_col == -1);
    CHECK(!x.t.take_image_command(cmd));

    // Words that make no sense are dropped.
    x.feed("\x1b]9999;zoom;" ST "\x1b]9999;zoom;closer" ST "\x1b]9999;zoom;in;5" ST "\x1b]9999;zoom;in;-1;2" ST
           "\x1b]9999;zoom;fit;1;1" ST "\x1b]9999;zoom;in;1;2;3" ST "\x1b]9999;pan;1" ST "\x1b]9999;pan;1;x" ST
           "\x1b]9999;pan;10000;1" ST "\x1b]9999;pan;;" ST "\x1b]9999;pan;1;2;" ST);
    CHECK(!x.t.take_image_command(cmd));

    // A program cannot pile them up without end.
    for (int i = 0; i < 500; ++i) x.feed("\x1b]9999;zoom;in" ST);
    int waiting = 0;
    while (x.t.take_image_command(cmd)) ++waiting;
    CHECK(waiting > 0 && waiting <= 64);
}

// A photo is turned the way its file says it was taken (upright.h).
void test_photo_orientation() {
    // What each orientation looks like as stored, of a picture that is upright
    //   A B C
    //   D E F
    struct Stored {
        int         orientation;
        int         width;
        const char* pixels;
    };
    const Stored stored[] = {{1, 3, "ABCDEF"}, {2, 3, "CBAFED"}, {3, 3, "FEDCBA"}, {4, 3, "DEFABC"},
                             {5, 2, "ADBECF"}, {6, 2, "CFBEAD"}, {7, 2, "FCEBDA"}, {8, 2, "DAEBFC"},
                             {0, 3, "ABCDEF"}, {9, 3, "ABCDEF"}};
    for (const Stored& s : stored) {
        std::vector<uint8_t> pixels;
        for (const char* p = s.pixels; *p; ++p)
            for (int i = 0; i < 4; ++i) pixels.push_back(static_cast<uint8_t>(*p + i));
        int w = s.width;
        int h = 6 / s.width;
        turn_upright(pixels, w, h, s.orientation);
        CHECK_EQ(w, 3);
        CHECK_EQ(h, 2);
        CHECK_EQ(is_sideways(s.orientation), s.width == 2);
        std::string got;
        bool        whole = true;
        for (size_t i = 0; i < pixels.size(); i += 4) {
            got += static_cast<char>(pixels[i]);
            for (size_t k = 1; k < 4; ++k) whole = whole && pixels[i + k] == pixels[i] + k;
        }
        CHECK_EQ(got, std::string("ABCDEF"));
        CHECK(whole);
    }
    // Larger than the squares it is done in: there and back.
    std::vector<uint8_t> big(100 * 70 * 4);
    for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<uint8_t>(i * 31 >> 3);
    const std::vector<uint8_t> before = big;
    int                        w = 100, h = 70;
    turn_upright(big, w, h, 6);
    CHECK(w == 70 && h == 100 && big != before);
    turn_upright(big, w, h, 8);
    CHECK(w == 100 && h == 70 && big == before);
}

// Where the picture lies when it is looked at closer (zoom.h).
void test_picture_view_geometry() {
    // A picture of 4000 x 2000 in a box of 1000 x 600: fitted at a quarter.
    const int   bw = 1000, bh = 600, pw = 4000, ph = 2000;
    PictureView v;
    CHECK(view_scale(v, bw, bh, pw, ph) == 0.25);
    // A small picture is never enlarged to fit.
    CHECK(fit_scale(bw, bh, 100, 50) == 1.0);

    // One step closer about the middle: a quarter more, the middle stays.
    zoom_view(v, 1, 0, 0, bw, bh, pw, ph);
    CHECK(v.zoom == 0.25 * kZoomStep);
    CHECK(v.cx == 0.5 && v.cy == 0.5);
    // ...and one back: fitted again, exactly.
    zoom_view(v, -1, 0, 0, bw, bh, pw, ph);
    CHECK(v.zoom == 0);

    // Closer about a point: that point of the picture stays under the pointer.
    v = PictureView{};
    const double px = 300, py = -100; // from the middle of the box
    const double before_x = v.cx + px / (0.25 * pw);
    zoom_view(v, 3, px, py, bw, bh, pw, ph);
    const double after_x = v.cx + px / (v.zoom * pw);
    CHECK(std::fabs(before_x - after_x) < 1e-9);

    // On the way past 100% it stops there once.
    v = PictureView{};
    for (int i = 0; i < 7; ++i) zoom_view(v, 1, 0, 0, bw, bh, pw, ph); // 0.25 * 1.25^7 = 1.19
    CHECK(v.zoom == 1.0);
    // ...and it does not go on for ever.
    for (int i = 0; i < 100; ++i) zoom_view(v, 1, 0, 0, bw, bh, pw, ph);
    CHECK(v.zoom == kZoomMax);

    // Pixel for pixel; for a picture that fits that way, fitted is the same.
    real_size_view(v, bw, bh, pw, ph);
    CHECK(v.zoom == 1.0);
    real_size_view(v, bw, bh, 100, 50);
    CHECK(v.zoom == 0);

    // Moving over it stops at its edges: at 100% the box shows a quarter of the
    // width, so the middle of the view stays an eighth away from either side.
    real_size_view(v, bw, bh, pw, ph);
    pan_view(v, -100000, 0, bw, bh, pw, ph);
    CHECK(std::fabs(v.cx - 0.125) < 1e-9);
    pan_view(v, 100000, 100000, bw, bh, pw, ph);
    CHECK(std::fabs(v.cx - 0.875) < 1e-9);
    CHECK(std::fabs(v.cy - (1.0 - 300.0 / 2000.0)) < 1e-9);
    pan_view(v, -400, 0, bw, bh, pw, ph); // 400 pixels of the screen are 400 of the picture's 4000
    CHECK(std::fabs(v.cx - 0.775) < 1e-9);

    // A fitted picture does not move, and one narrower than the box stays in the middle.
    v = PictureView{};
    pan_view(v, 50, 50, bw, bh, pw, ph);
    CHECK(v.zoom == 0 && v.cx == 0.5);
    v.zoom = 2.0; // 200 x 4000 pixels on screen for a picture of 100 x 2000
    v.cx = 0.9;
    clamp_view(v, bw, bh, 100, 2000);
    CHECK(v.cx == 0.5);
}

// The same for a picture that is drawn (SVG): an icon of 20 x 10 in a box of 1000 x 600.
void test_drawn_picture_geometry() {
    const int   bw = 1000, bh = 600, pw = 20, ph = 10;
    PictureView v;
    CHECK(view_scale(v, bw, bh, pw, ph, true) == 50.0); // fills the box
    zoom_view(v, 1, 0, 0, bw, bh, pw, ph, true);
    CHECK(v.zoom == 50.0 * kZoomStep);
    for (int i = 0; i < 100; ++i) zoom_view(v, 1, 0, 0, bw, bh, pw, ph, true);
    CHECK(v.zoom == 50.0 * kZoomMax);
    // The size it says it has is a small one, in the middle; a step closer fills the box again.
    real_size_view(v, bw, bh, pw, ph, true);
    CHECK(v.zoom == 1.0);
    zoom_view(v, 1, 0, 0, bw, bh, pw, ph, true);
    CHECK(v.zoom == 0);
    // One larger than the box is fitted like any other.
    CHECK(fit_scale(bw, bh, 4000, 2000, true) == 0.25);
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

uint32_t fg_at(const Terminal& t, int view_row, int col) {
    CellView cell;
    t.get_cell(view_row, col, cell);
    return cell.fg;
}
uint32_t bg_at(const Terminal& t, int view_row, int col) {
    CellView cell;
    t.get_cell(view_row, col, cell);
    return cell.bg;
}

// A program that draws over the output (Far's panels) puts it back in the
// sixteen colours the console gave it. Once its plugin has spoken the terminal
// gives the text its own colours again.
void test_kept_colors() {
    const std::string rich = "\x1b[38;2;200;120;40mORANGE\x1b[m plain\r\n\x1b[38;5;208mINDEXED\x1b[m\r\n\x1b[48;2;10;20;30m bar \x1b[m\r\n";
    const std::string panels = "\x1b[H\x1b[44;97mPANEL PANEL PANEL   \r\nPANEL PANEL PANEL   \r\n     \x1b[m\x1b[4;1H";
    // The nearest of the sixteen, as the console gives them.
    const std::string back = "\x1b[H\x1b[mORANGE plain\x1b[K\r\n\x1b[33mINDEXED\x1b[m\x1b[K\r\n\x1b[44m bar \x1b[m\x1b[K\x1b[4;1H";
    {
        Term x(20, 5);
        x.feed(rich);
        const uint32_t orange = fg_at(x.t, 0, 0), indexed = fg_at(x.t, 1, 0), plain = fg_at(x.t, 0, 7), bar = bg_at(x.t, 2, 0);
        CHECK_EQ(orange, 0xC87828u);
        CHECK(indexed != plain);
        CHECK_EQ(bar, 0x0A141Eu);

        x.feed("\x1b[?1003h\x1b]9999;scroll;0\x1b\\"); // takes the mouse: the screen is kept
        x.feed(panels);
        CHECK_EQ(view_text(x.t, 0), "PANEL PANEL PANEL");
        CHECK_EQ(fg_at(x.t, 0, 0), 0xFFFFFFu);
        CHECK_EQ(bg_at(x.t, 2, 0), 0x000080u); // a blank of the panels is no blank of the output

        x.feed(back); // panels off: the rows that read as they did have their colours again
        CHECK_EQ(fg_at(x.t, 0, 0), orange);
        x.feed("\x1b]9999;scroll;1\x1b\\");
        CHECK_EQ(view_text(x.t, 0), "ORANGE plain");
        CHECK_EQ(fg_at(x.t, 0, 0), orange);
        CHECK_EQ(fg_at(x.t, 0, 5), orange);
        CHECK_EQ(fg_at(x.t, 0, 7), plain);
        CHECK_EQ(fg_at(x.t, 1, 0), indexed);
        CHECK_EQ(bg_at(x.t, 2, 0), bar);
        CHECK_EQ(bg_at(x.t, 2, 4), bar);
        CHECK_EQ(bg_at(x.t, 2, 5), bg_at(x.t, 0, 0));
        CHECK_EQ(x.t.cursor_view_row(), 3); // the cursor and the pen are the program's
        CHECK_EQ(x.t.cursor_col(), 0);
        x.feed("x");
        CHECK_EQ(fg_at(x.t, 3, 0), plain);
        x.feed("\r\x1b[K");

        // The word may come before the output it speaks of: the console host sends them in either order.
        x.feed("\x1b]9999;scroll;0\x1b\\" + panels);
        x.feed("\x1b]9999;scroll;1\x1b\\");
        CHECK_EQ(fg_at(x.t, 0, 0), 0xFFFFFFu); // the panels are still there, and are left alone
        CHECK_EQ(bg_at(x.t, 2, 0), 0x000080u);
        x.feed(back);
        CHECK_EQ(fg_at(x.t, 0, 0), orange);
        CHECK_EQ(bg_at(x.t, 2, 0), bar);

        // A character that is not what it was keeps the colour it came in...
        x.feed("\x1b]9999;scroll;0\x1b\\" + panels);
        x.feed("\x1b[H\x1b[mORANGX plain\x1b[K\r\n\x1b[33mINDEXED\x1b[m\x1b[K\r\n\x1b[44m bar \x1b[m\x1b[K\x1b[4;1H\x1b]9999;scroll;1\x1b\\");
        CHECK_EQ(fg_at(x.t, 0, 4), orange);
        CHECK_EQ(fg_at(x.t, 0, 5), plain);
        // ...and a row that reads differently is not the output: a dialog of
        // the program's, with a letter and its blanks where the output has them.
        x.feed("\x1b[2;1H\x1b[30;47mIN A DIALOG, NOT OUT\x1b[m\x1b[3;1H\x1b[44m     \x1b[m\x1b[4;1H");
        CHECK_EQ(fg_at(x.t, 1, 0), 0x000000u);
        CHECK_EQ(bg_at(x.t, 2, 0), 0x000080u);

        // A command: the output goes back, the screen scrolls for the command
        // line, the mouse is let go and the command writes. All in one piece.
        x.feed("\x1b]9999;scroll;0\x1b\\" + panels);
        x.feed(back + "\x1b[5;1H>cmd\r\n\x1b[?1003l" "out1\r\nout2\r\nout3\r\n");
        CHECK_EQ(x.t.history_size(), 4);
        x.t.scroll_to(4);
        CHECK_EQ(view_text(x.t, 0), "ORANGE plain");
        CHECK_EQ(fg_at(x.t, 0, 0), orange); // left the screen before the mouse was let go
        CHECK_EQ(view_text(x.t, 1), "INDEXED");
        CHECK_EQ(fg_at(x.t, 1, 0), indexed); // ...and after
        CHECK_EQ(bg_at(x.t, 2, 0), bar);
        CHECK_EQ(view_text(x.t, 4), ">cmd");
        x.t.scroll_to_bottom();

        // The copy went with that screen: the same words later are new words.
        x.feed("\x1b[2J\x1b[HORANGE plain\r\n");
        CHECK_EQ(fg_at(x.t, 0, 0), plain);

        // Leaving: the word is taken back, the mouse let go, and only then the output put back.
        x.feed("\x1b[2J\x1b[H" + rich + "\x1b[?1003h");
        x.feed(panels);
        x.feed("\x1b]9999;scroll\x1b\\\x1b[?1003l");
        x.feed(back);
        CHECK_EQ(fg_at(x.t, 0, 0), orange);
        CHECK_EQ(fg_at(x.t, 1, 0), indexed);
    }
    {
        // With the panels off the output is written back at any time, with no
        // word about it: the console host sends its screen - where the colours
        // are lost for good - after every command.
        Term x(20, 5);
        x.feed(rich);
        const uint32_t orange = fg_at(x.t, 0, 0), bar = bg_at(x.t, 2, 0);
        x.feed("\x1b[?1003h\x1b]9999;scroll;1\x1b\\");
        x.feed("\x1b[4;1H>cmd\r\n\x1b[?1003l" "out\r\n\x1b[?1003h"); // a command, panels off; one row has gone into history
        x.feed("\x1b[H\x1b[33mINDEXED\x1b[m\x1b[K\r\n\x1b[44m bar \x1b[m\x1b[K\r\n>cmd\r\nout\x1b[5;1H");
        CHECK_EQ(view_text(x.t, 1), " bar");
        CHECK_EQ(bg_at(x.t, 1, 0), bar);
        x.feed("\x1b[4;1H\x1b[K\x1b[5;1H"); // the same while something else is redrawn
        x.feed("\x1b[H\x1b[33mINDEXED\x1b[m\x1b[K\r\n\x1b[44m bar \x1b[m\x1b[K\x1b[5;1H");
        CHECK_EQ(bg_at(x.t, 1, 0), bar);
        CHECK(fg_at(x.t, 0, 0) != 0x808000u);
        x.t.scroll_to(1);
        CHECK_EQ(view_text(x.t, 0), "ORANGE plain");
        CHECK_EQ(fg_at(x.t, 0, 0), orange);
    }
    {
        // A menu over part of a row: the output beside it keeps its colours,
        // the menu and its shadow are the program's.
        Term x(40, 4);
        x.feed("\x1b[38;2;200;120;40mabcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMN\x1b[m\r\n\x1b[38;2;200;120;40mxyz\x1b[m\r\n");
        const uint32_t orange = fg_at(x.t, 0, 0);
        x.feed("\x1b[?1003h\x1b]9999;scroll;1\x1b\\");
        x.feed("\x1b[H\x1b[mabcdefghij\x1b[30;47m[##################]\x1b[90mEF\x1b[mGHIJKLMN"
               "\x1b[2;1Hxyz\x1b[30;47m[##################]\x1b[m\x1b[3;1H");
        CHECK_EQ(fg_at(x.t, 0, 0), orange);
        CHECK_EQ(fg_at(x.t, 0, 9), orange);
        CHECK_EQ(fg_at(x.t, 0, 10), 0x000000u);
        CHECK_EQ(fg_at(x.t, 0, 29), 0x000000u);
        CHECK(fg_at(x.t, 0, 30) != orange); // the shadow
        CHECK(fg_at(x.t, 0, 31) != orange);
        CHECK_EQ(fg_at(x.t, 0, 32), orange);
        CHECK(fg_at(x.t, 1, 0) != orange); // three letters beside a box say too little
        x.feed("\x1b[H\x1b[mabcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMN\x1b[2;1Hxyz\x1b[K\x1b[3;1H"); // the menu goes
        CHECK_EQ(fg_at(x.t, 0, 20), orange);
        CHECK_EQ(fg_at(x.t, 0, 30), orange);
        CHECK_EQ(fg_at(x.t, 1, 0), orange);
    }
    {
        // No plugin, no word: nothing is touched.
        Term x(20, 5);
        x.feed(rich + "\x1b[?1003h" + panels + back);
        const uint32_t plain = fg_at(x.t, 0, 7);
        CHECK_EQ(fg_at(x.t, 0, 0), plain);
        x.feed("\x1b[?1003l");
        CHECK_EQ(fg_at(x.t, 0, 0), plain);
    }
}

// A program asks for its tab to be shown with the code it was given. Printed
// text that looks the same, but does not know the code, does nothing.
void test_show_my_tab() {
    Term x(20, 4);
    x.feed("\x1b]9999;front;\x1b\\\x1b]9999;front;0123\x1b\\"); // no code was given: nothing fits
    CHECK(!x.t.take_front_asked());
    x.t.set_code("0123abcd");
    x.feed("\x1b]9999;front\x1b\\\x1b]9999;front;\x1b\\\x1b]9999;front;0123\x1b\\\x1b]9999;front;0123abcde\x1b\\");
    CHECK(!x.t.take_front_asked());
    x.feed("\x1b]9999;front;0123");
    x.feed("abcd\x1b\\"); // in two pieces
    CHECK(x.t.take_front_asked());
    CHECK(!x.t.take_front_asked()); // once

    CHECK(!x.t.far_here());
    x.feed("\x1b]9999;scroll;1\x1b\\");
    CHECK(x.t.far_here());
    x.feed("\x1b]9999;scroll\x1b\\"); // Far ends
    CHECK(!x.t.far_here());
}

// Far's clock sits in the corner of its screen. With the history scrolled under
// Far the corner of the window keeps it.
void test_pinned_clock() {
    Term x(20, 4);
    for (int i = 0; i < 10; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "line%02d\r\n", i);
        x.feed(buf);
    }
    x.feed("\x1b[?1003h\x1b]9999;scroll;1\x1b\\\x1b]9999;clock;5\x1b\\");
    x.feed("\x1b[1;16H12:34\x1b[4;1H");
    CHECK_EQ(view_text(x.t, 0), "line07         12:34");
    CHECK_EQ(x.t.pinned_cells(), 0); // nothing is scrolled

    x.t.scroll_lines(2);
    CHECK_EQ(x.t.pinned_cells(), 5);
    CHECK_EQ(view_text(x.t, 0), "line05         12:34");
    CHECK_EQ(view_text(x.t, 1), "line06");
    CHECK_EQ(view_text(x.t, 2), "line07");
    x.feed("\x1b[1;16H12:35\x1b[4;1H"); // the minute ends while the history is read
    CHECK_EQ(view_text(x.t, 0), "line05         12:35");

    x.feed("\x1b]9999;clock;0\x1b\\"); // Far shows no clock
    CHECK_EQ(view_text(x.t, 0), "line05");
    CHECK_EQ(view_text(x.t, 2), "line07         12:35");
    x.feed("\x1b]9999;clock;5\x1b\\\x1b]9999;scroll;0\x1b\\"); // panels: no history, nothing to keep in place
    CHECK_EQ(x.t.pinned_cells(), 0);
    CHECK_EQ(view_text(x.t, 0), "line07         12:35");
    x.feed("\x1b]9999;scroll;1\x1b\\\x1b]9999;clock;999\x1b\\"); // not a clock
    x.t.scroll_lines(2);
    CHECK_EQ(x.t.pinned_cells(), 0);

    // The key bar: the bottom row of the screen stays the bottom row of the window.
    x.t.scroll_to_bottom();
    x.feed("\x1b[4;1H1Help 2Menu\x1b[3;1H");
    x.feed("\x1b]9999;clock;5\x1b\\\x1b]9999;keybar;1\x1b\\");
    CHECK_EQ(x.t.pinned_rows(), 0);
    x.t.scroll_lines(2);
    CHECK_EQ(x.t.pinned_rows(), 1);
    CHECK_EQ(view_text(x.t, 0), "line05         12:35");
    CHECK_EQ(view_text(x.t, 2), "line07");
    CHECK_EQ(view_text(x.t, 3), "1Help 2Menu");
    x.t.scroll_lines(100);
    CHECK_EQ(view_text(x.t, 0), "line00         12:35");
    CHECK_EQ(view_text(x.t, 3), "1Help 2Menu");
    x.feed("\x1b]9999;keybar;0\x1b\\");
    CHECK_EQ(view_text(x.t, 3), "line03");
    x.feed("\x1b]9999;keybar;1\x1b\\\x1b]9999;scroll\x1b\\"); // the word taken back takes these along
    CHECK_EQ(x.t.pinned_rows(), 0);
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
// The output is cut wherever the pipe cuts it; the screen must not show where.
// The tail has a character of two, three and four bytes.
void test_cut_output() {
    const std::string rich = "\x1b[38;2;200;120;40mORANGE\x1b[m plain\r\n\x1b[38;5;208mINDEXED\x1b[m\r\n";
    const std::string panels = "\x1b[H\x1b[44;97mPANEL PANEL PANEL   \r\nPANEL PANEL PANEL   \x1b[m\x1b[4;1H";
    const std::string back = "\x1b[H\x1b[mORANGE plain\x1b[K\r\n\x1b[33mINDEXED\x1b[m\x1b[K\x1b[4;1H\x1b[31mred "
                             "\xD0\x96 \xE6\xBC\xA2 \xF0\x9F\x98\x80\x1b[m \x1b]0;a title\x1b\\.";
    for (const bool kept : {false, true}) { // a screen whose colours are put back, and one left alone
        const auto shown = [&](size_t cut) {
            Term x(20, 5);
            x.feed(rich);
            if (kept) x.feed("\x1b[?1003h\x1b]9999;scroll;0\x1b\\" + panels + "\x1b]9999;scroll;1\x1b\\");
            x.feed(std::string_view(back).substr(0, cut));
            x.feed(std::string_view(back).substr(cut));
            std::string out;
            for (int row = 0; row < x.t.rows(); ++row) {
                out += view_text(x.t, row) + '|';
                for (int col = 0; col < x.t.cols(); ++col) out += std::to_string(fg_at(x.t, row, col)) + ' ';
            }
            return out;
        };
        const std::string whole = shown(0);
        CHECK(whole.find("red \xD0\x96 \xE6\xBC\xA2 \xF0\x9F\x98\x80 .|") != std::string::npos);
        for (size_t cut = 1; cut < back.size(); ++cut)
            if (shown(cut) != whole) fail(__FILE__, __LINE__, "cut after byte " + std::to_string(cut) + (kept ? ", kept" : ""));
    }
    // Bytes that are the beginning of nothing do not hold anything up for long.
    Term x(20, 3);
    x.feed("a\xD0");
    x.feed("b");
    CHECK_EQ(view_text(x.t, 0), "a\xEF\xBF\xBD" "b");
}

// Sequences no program should send. What they broke was memory, so the
// terminal has to be there and to work afterwards.
void test_hostile_sequences() {
    const auto numbers = [](int count, const char* between) {
        std::string out = "1";
        for (int i = 1; i < count; ++i) out += std::string(between) + "1";
        return out;
    };
    for (const int count : {16, 17, 18, 31, 32, 33, 34, 100, 5000})
        for (const char* between : {";", ":"}) {
            Term x(40, 5);
            x.feed("\x1b[" + numbers(count, between) + "q\x1b[" + numbers(count, between) + "mtext\x1b[m");
            CHECK_EQ(view_text(x.t, 0), "text");
        }
    {
        Term x(40, 5); // what fits counts: the 32nd is the colour, the 33rd is left out
        x.feed("\x1b[" + numbers(31, ";") + ";38;5;1mx");
        x.feed("\x1b[0;" + numbers(30, ";") + ";32;31my");
        CHECK_EQ(view_text(x.t, 0), "xy");
        Term plain(40, 5);
        plain.feed("\x1b[1;32my");
        CHECK_EQ(fg_at(x.t, 0, 1), fg_at(plain.t, 0, 0));
    }
    {
        Term x(40, 10);
        x.feed("\x1b[99999999999999999999;99999999999999999999Hx\x1b[H\x1b]99999999999999999999;a\x07");
        CHECK_EQ(view_text(x.t, 9), std::string(39, ' ') + "x");
        x.feed("\x1b[1;5r\x1b[7;9r\x1b[10;40H\x1b" "7"); // a scroll region and a saved cursor...
        x.t.resize(20, 5);                             // ...that are off the screen now
        x.feed("\x1b" "8A\x1b[5;1H\nB\n\n\x1bM\x1bM");
        CHECK(x.t.cursor_view_row() >= 0 && x.t.cursor_view_row() < 5);
        CHECK(x.t.cursor_col() >= 0 && x.t.cursor_col() < 20);
    }
    Term x(10, 3);
    x.feed("\x1b[5b"); // repeat what was never written
    x.feed("\r\n\xCC\x81\x1b[5b"); // ...or has no width
    x.feed("\r\nok\x1b[2b");
    CHECK_EQ(view_text(x.t, 2), "okkk");
}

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

void dds_check(bool ok, const char* file, int line, const std::string& what) {
    ++g_checks;
    if (!ok) fail(file, line, what);
}
void test_dds_plain() { run_dds_tests("plain", dds_check); }
void test_dds_alpha() { run_dds_tests("alpha", dds_check); }
void test_dds_blocks() { run_dds_tests("blocks", dds_check); }
void test_dds_levels() { run_dds_tests("levels", dds_check); }
void test_dds_bad() { run_dds_tests("bad", dds_check); }
void test_svg_size() { run_svg_tests("size", dds_check); }
void test_svg_content() { run_svg_tests("content", dds_check); }
void test_svg_files() { run_svg_tests("files", dds_check); }
void test_svg_bad() { run_svg_tests("bad", dds_check); }

struct TestCase {
    const char* name;
    void (*run)();
};

void test_new_options() {
    Term x(10, 2, 4);
    x.feed("\x1b[31mred\x1b[0m one\r\n\x1b[38;2;1;2;3mown\x1b[0m\r\n\x1b[31mlast\x1b[0m\r\nend");
    CHECK_EQ(x.t.history_size(), 2);
    TerminalOptions options;
    options.fg = 0x111111;
    options.bg = 0x222222;
    options.palette[1] = 0x333333;
    options.scrollback = 4;
    x.t.set_options(options);
    CellView cell;
    x.t.get_cell(0, 0, cell); // the screen: a colour of the sixteen, then the default ones
    CHECK_EQ(cell.fg, 0x333333u);
    CHECK_EQ(cell.bg, 0x222222u);
    x.t.get_cell(1, 0, cell);
    CHECK_EQ(cell.fg, 0x111111u);
    x.t.scroll_to(2);
    x.t.get_cell(0, 0, cell); // the history: the same, and a colour of the program's own is left alone
    CHECK_EQ(cell.fg, 0x333333u);
    CHECK_EQ(cell.bg, 0x222222u);
    x.t.get_cell(0, 4, cell);
    CHECK_EQ(cell.fg, 0x111111u);
    x.t.get_cell(1, 0, cell);
    CHECK_EQ(cell.fg, 0x010203u);
    options.scrollback = 1; // a shorter history: the oldest lines go, and the view follows
    x.t.set_options(options);
    CHECK_EQ(x.t.history_size(), 1);
    CHECK_EQ(x.t.scroll_offset(), 1);
    CHECK_EQ(view_text(x.t, 0), std::string("own"));
}

// A program asks for pasted text as one block, and takes that back. Looking
// whether it has sends nothing to the program.
void test_takes_blocks() {
    Term x(20, 4);
    CHECK(!x.t.takes_blocks());
    x.feed("\x1b[?2004h");
    CHECK(x.t.takes_blocks());
    CHECK(x.t.takes_blocks());
    x.feed("\x1b[?2004l");
    CHECK(!x.t.takes_blocks());
    CHECK_EQ(x.sent, std::string());
}

void test_paste_text() {
    CHECK_EQ(paste_lines(L"one"), 1);
    CHECK_EQ(paste_lines(L"one\r\n"), 1); // a line copied with its end is one line
    CHECK_EQ(paste_lines(L"one\r\ntwo"), 2);
    CHECK_EQ(paste_lines(L"one\ntwo\n"), 2);
    CHECK_EQ(paste_lines(L"one\rtwo\r\r"), 3);
    CHECK_EQ(paste_lines(L"\r\none"), 2);
    CHECK_EQ(paste_preview(L"one\r\n\ttwo\x1b\x7f\r\n", 6, 60), std::wstring(L"one\n two.."));
    CHECK_EQ(paste_preview(L"a\nb\nc\nd", 2, 60), std::wstring(L"a\nb\n... and 2 more lines"));
    CHECK_EQ(paste_preview(L"a\nb\nc\n", 2, 60), std::wstring(L"a\nb\n... and 1 more line"));
    CHECK_EQ(paste_preview(L"1234567890\nb", 6, 9), std::wstring(L"123456...\nb"));
    CHECK_EQ(paste_preview(L"12345\xD83D\xDE00" L"890\nb", 6, 9), std::wstring(L"12345...\nb")); // no half of an emoji
    CHECK_EQ(paste_block(L"a\tb\r\nc\x1b[201~d\x9b" L"e\x03"), std::wstring(L"a\tb\r\nc[201~de"));
}

std::wstring own_variable(const wchar_t* name) {
    std::wstring text(32768, L'\0');
    const DWORD  n = GetEnvironmentVariableW(name, text.data(), 32768);
    if (n == 0) return L"(none)";
    text.resize(n);
    return text;
}

// What changed in Windows' environment is taken over; what farterm was started with is kept.
void test_environment() {
    const std::wstring path = own_variable(L"PATH");
    SetEnvironmentVariableW(L"FT_SAME", L"1");
    SetEnvironmentVariableW(L"FT_CHANGED", L"old");
    SetEnvironmentVariableW(L"FT_OWN", L"mine");
    SetEnvironmentVariableW(L"FT_GONE", L"old");
    SetEnvironmentVariableW(L"FT_GONE_OWN", L"mine");
    SetEnvironmentVariableW(L"FT_STARTED_WITH", L"mine");
    const Environment before = {{L"FT_SAME", L"1"},       {L"FT_CHANGED", L"old"},  {L"FT_OWN", L"old"},
                                {L"FT_GONE", L"old"},     {L"FT_GONE_OWN", L"old"}, {L"FT_REMOVED", L"old"},
                                {L"Path", L"C:\\a;C:\\b;C:\\c"}};
    const Environment now = {{L"FT_SAME", L"1"},       {L"ft_changed", L"new"},      {L"FT_OWN", L"new"},
                             {L"FT_REMOVED", L"new"},  {L"FT_STARTED_WITH", L"new"}, {L"FT_NEW", L"new"},
                             {L"Path", L"C:\\a;C:\\c;C:\\tool"}};
    SetEnvironmentVariableW(L"PATH", L"D:\\dev;C:\\A;C:\\b;C:\\c"); // a developer prompt's, with a folder of its own
    follow_environment(before, now);
    CHECK_EQ(own_variable(L"FT_SAME"), std::wstring(L"1"));
    CHECK_EQ(own_variable(L"FT_CHANGED"), std::wstring(L"new"));
    CHECK_EQ(own_variable(L"FT_OWN"), std::wstring(L"mine"));
    CHECK_EQ(own_variable(L"FT_GONE"), std::wstring(L"(none)"));
    CHECK_EQ(own_variable(L"FT_GONE_OWN"), std::wstring(L"mine"));
    CHECK_EQ(own_variable(L"FT_REMOVED"), std::wstring(L"(none)")); // farterm was started without it
    CHECK_EQ(own_variable(L"FT_STARTED_WITH"), std::wstring(L"mine"));
    CHECK_EQ(own_variable(L"FT_NEW"), std::wstring(L"new"));
    CHECK_EQ(own_variable(L"PATH"), std::wstring(L"D:\\dev;C:\\A;C:\\c;C:\\tool"));

    SetEnvironmentVariableW(L"PATH", L"C:\\a;C:\\b;C:\\c"); // the plain one becomes the new one as it is
    follow_environment(before, now);
    CHECK_EQ(own_variable(L"PATH"), std::wstring(L"C:\\a;C:\\c;C:\\tool"));
    follow_environment(before, {}); // Windows did not say: nothing is taken for gone
    follow_environment({}, before);
    CHECK_EQ(own_variable(L"PATH"), std::wstring(L"C:\\a;C:\\c;C:\\tool"));
    for (const wchar_t* name : {L"FT_SAME", L"FT_CHANGED", L"FT_OWN", L"FT_GONE_OWN", L"FT_STARTED_WITH", L"FT_NEW"})
        SetEnvironmentVariableW(name, nullptr);
    SetEnvironmentVariableW(L"PATH", path.c_str());

    const Environment real = system_environment(); // Windows' own: it has a PATH, and is the same a moment later
    bool              has_path = false;
    for (const auto& [name, value] : real) has_path = has_path || (_wcsicmp(name.c_str(), L"PATH") == 0 && !value.empty());
    CHECK(has_path);
    CHECK(real == system_environment());
}

// A tab's own environment: the changes of [env] sections, made in a copy of farterm's.
void test_tab_environment() {
    const Environment base = {{L"=C:", L"C:\\work"}, {L"Path", L"C:\\a;C:\\b"}, {L"TEMP", L"C:\\t"}, {L"KEEP", L"k"}};
    CHECK_EQ(expand_in(base, L"%PATH%;%keep%"), std::wstring(L"C:\\a;C:\\b;k"));
    CHECK_EQ(expand_in(base, L"100% %NONE% %KEEP%%"), std::wstring(L"100% %NONE% k%")); // what is no variable stays
    CHECK_EQ(expand_in(base, L"%NONE%KEEP%"), std::wstring(L"%NONEk")); // the second % may begin a name, as in Windows
    CHECK_EQ(expand_in(base, L"%%"), std::wstring(L"%%"));

    Environment env = base;
    change_environment(env, {{L"PATH", L"D:\\tools;%PATH%"}, {L"NEW", L"[%path%]"}, {L"temp", L""}, {L"NONE", L""},
                             {L"Keep", L"%KEEP%2"}});
    const Environment want = {{L"=C:", L"C:\\work"}, {L"Path", L"D:\\tools;C:\\a;C:\\b"}, {L"KEEP", L"k2"},
                              {L"NEW", L"[D:\\tools;C:\\a;C:\\b]"}};
    CHECK(env == want);
    static const wchar_t kBlock[] = L"=C:=C:\\work\0KEEP=k2\0NEW=[D:\\tools;C:\\a;C:\\b]\0Path=D:\\tools;C:\\a;C:\\b\0"; // and its own zero
    CHECK(environment_block(env) == std::wstring(kBlock, sizeof(kBlock) / sizeof(kBlock[0])));
    CHECK(environment_block({}) == std::wstring(L"\0\0", 2));

    SetEnvironmentVariableW(L"FT_OWN_ENV", L"here"); // farterm's own, as a tab would start from it
    bool found = false;
    for (const auto& [name, value] : own_environment()) found = found || (name == L"FT_OWN_ENV" && value == L"here");
    CHECK(found);
    SetEnvironmentVariableW(L"FT_OWN_ENV", nullptr);
}

// [env] and [env name] in the settings file: in file order, also before the profile.
void test_env_settings() {
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    const std::wstring path = std::wstring(dir) + L"farterm-env-test.ini";
    const char         text[] = "[env far]\r\nA = 1\r\n[env]\r\nALL = x\r\n[profiles]\r\nFar = far.exe\r\nmy shell = cmd.exe\r\n"
                                "[ENV  My Shell ]\r\nB = %A%\r\nGONE =\r\n[env far]\r\nA = 2\r\n= no name\r\n[env nobody]\r\nC = 3\r\n";
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD        written = 0;
    WriteFile(file, text, sizeof(text) - 1, &written, nullptr);
    CloseHandle(file);
    SetEnvironmentVariableW(L"FARTERM_CONFIG", path.c_str());
    Config cfg;
    CHECK(load_config(cfg));
    SetEnvironmentVariableW(L"FARTERM_CONFIG", nullptr);
    DeleteFileW(path.c_str());
    CHECK(cfg.env == Environment({{L"ALL", L"x"}}));
    CHECK_EQ(cfg.profiles.size(), size_t(2));
    if (cfg.profiles.size() != 2) return;
    CHECK(cfg.profiles[0].env == Environment({{L"A", L"1"}, {L"A", L"2"}}));
    CHECK(cfg.profiles[1].env == Environment({{L"B", L"%A%"}, {L"GONE", L""}}));
}

const TestCase kTests[] = {
    {"new options", test_new_options},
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
    {"picture view words", test_picture_view_words},
    {"picture view geometry", test_picture_view_geometry},
    {"scroll hint", test_scroll_hint},
    {"kept colours", test_kept_colors},
    {"pinned clock", test_pinned_clock},
    {"show my tab", test_show_my_tab},
    {"paste: one block", test_takes_blocks},
    {"paste: the text", test_paste_text},
    {"environment", test_environment},
    {"environment of a tab", test_tab_environment},
    {"environment in the settings", test_env_settings},
    {"mouse reports", test_mouse_reports},
    {"focus reports", test_focus_reports},
    {"damage", test_damage},
    {"cut output", test_cut_output},
    {"hostile sequences", test_hostile_sequences},
    {"noise", test_noise},
    {"dds: plain formats", test_dds_plain},
    {"dds: what alpha means", test_dds_alpha},
    {"dds: block compressed formats", test_dds_blocks},
    {"photo orientation", test_photo_orientation},
    {"dds: smaller copies, cubes", test_dds_levels},
    {"dds: damaged files", test_dds_bad},
    {"svg: size and colour", test_svg_size},
    {"svg: styles and text", test_svg_content},
    {"svg: opens no other file", test_svg_files},
    {"svg: damaged and hostile files", test_svg_bad},
    {"svg: drawn picture geometry", test_drawn_picture_geometry},
};

} // namespace

int main(int argc, char** argv) {
    if (argc > 2 && std::strcmp(argv[1], "--dds-list") == 0) return run_dds_list(argv[2], argc > 3 ? std::atoi(argv[3]) : 4096);
    if (argc > 2 && std::strcmp(argv[1], "--svg-list") == 0)
        return run_svg_list(argv[2], argc > 3 ? std::atoi(argv[3]) : 1000, argc > 4 ? argv[4] : nullptr);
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
