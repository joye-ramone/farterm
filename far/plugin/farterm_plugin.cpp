// farterm.dll - the Far Manager plugin: farterm's side inside Far. It does
// nothing unless Far runs in farterm.
//
// It shows pictures in the Quick View panel (Ctrl+Q). It draws nothing itself. Whenever the Quick View panel holds an image file,
// it tells the terminal which file and which cells:
//
//     OSC 9999 ; img ; col ; row ; cols ; rows ; path ST
//     OSC 9999 ; clr ST
//
// The terminal lays the picture over those cells and takes it away wherever Far
// later draws something else there, so dialogs, menus, Ctrl+O and the viewer
// need no handling here.
//
// F3 on a picture in a file panel shows it over the whole window instead of
// opening Far's viewer on it: a dialog of Far's that fills the screen, black,
// with the picture asked for in the same way. Its keys and the mouse turn into
// words about the picture, which the terminal keeps the state of:
//
//     OSC 9999 ; zoom ; in ST     closer; "out" back; either may go on "; col ; row",
//                                 the cell that stays in place (the pointer's)
//     OSC 9999 ; zoom ; fit ST    the whole picture; "real": pixel for pixel
//     OSC 9999 ; pan ; dx ; dy ST over the picture, in cells to the right and down
//
//     OSC 9999 ; back ; N ST      what shows where the picture is transparent (the B key):
//                                 0 the black of the dialog, 1 white, 2 grey and white squares
//
// A picture inside an archive (any panel whose files are not files on a
// drive) is shown the same way, with Far's help: F3 is left to Far, which has
// the file taken out and opens its viewer on it, and the view opens when that
// viewer reports the file. Closing the view closes the viewer behind it:
//
//     OSC 9999 ; leave ST         the picture goes once the screen has come to rest
//     OSC 9999 ; leave ; next ST  ...or stays until the next one, which is being taken out
//
// so that Far's viewer, which is on the screen for a moment then, is not seen.
//
// It also tells the terminal what its history is to Far at the moment:
//
//     OSC 9999 ; scroll ; 0 ST    Far's own screen fills the window (panels, editor, a dialog)
//     OSC 9999 ; scroll ; 1 ST    the panels are off: the screen is the end of the output
//
// With 0 the terminal shows no history and no scrollbar; with 1 the wheel and
// PgUp/PgDn scroll the history instead of going to Far. The same word tells
// the terminal when the output is on the screen again: Far writes it back in
// the console's sixteen colours, and the terminal then gives it its own.
//
//     OSC 9999 ; clock ; N ST     N cells at the right end of the top row are Far's clock
//     OSC 9999 ; keybar ; N ST    N rows at the bottom are Far's key bar
//
// so that the clock stays in the corner and the key bar at the bottom while
// the history is scrolled.

#include <plugin.hpp>

#include "version.h"

#include <initguid.h>

#include <cwchar>
#include <string>
#include <vector>

// {FB6B119A-37A3-4808-99C0-F2717334C0AF}
DEFINE_GUID(kPluginGuid, 0xfb6b119a, 0x37a3, 0x4808, 0x99, 0xc0, 0xf2, 0x71, 0x73, 0x34, 0xc0, 0xaf);
// {5D0E2C0B-6D53-4C0E-9B55-0A3C2E0F7A61}
DEFINE_GUID(kViewDialogGuid, 0x5d0e2c0b, 0x6d53, 0x4c0e, 0x9b, 0x55, 0x0a, 0x3c, 0x2e, 0x0f, 0x7a, 0x61);

namespace {

PluginStartupInfo g_far{};
bool              g_enabled = false; // running inside farterm
bool              g_queued = false;  // an evaluation is waiting in Far's queue
bool              g_force = false;   // send even if nothing seems to have changed
std::wstring      g_shown;           // the request the terminal has now; empty = no image
int               g_scroll = -1;     // what the terminal was told about its history; -1 = nothing yet
int               g_clock = 0;       // ...and about the cells of Far's clock
int               g_keybar = 0;      // ...and the rows of its key bar
ULONGLONG         g_pause_ms = 200;  // see view_step (FARTERM_VIEW_PAUSE, [far] view_pause in farterm.ini)
bool              g_view_on = true;  // F3 on a picture shows it (FARTERM_VIEW=0 leaves F3 to Far)
bool              g_view_wanted = false; // F3 was taken from Far: the view opens once Far is idle
bool              g_viewing = false;     // the view is open
int               g_back = 0;            // what the view shows where a picture is transparent: 0 black, 1 white, 2 squares

// A picture that is not a file on a drive (inside an archive, on a server) is
// seen through Far's viewer; see "Pictures that are not files" below.
enum class Borrowed {
    No,
    Awaited, // F3 went to Far on such a picture: its viewer will report the file taken out
    Closing, // the view is closed; Far's viewer, which is behind it, has to go as well
    Closed,  // ...and has been told to; the panels are next
};
Borrowed     g_borrowed = Borrowed::No;
std::wstring g_borrowed_name;      // Awaited: the name F3 was pressed on
intptr_t     g_borrowed_next = -1; // Closing, Closed: the panel item to go on to; -1 for none
size_t       g_borrowed_cursor = 0; // Closing, Closed: the panel item to leave the cursor on, if none
bool         g_stepping = false;   // between one such picture and the next: no view is open
ULONGLONG    g_stepping_since = 0;
int          g_ahead = 0;          // ...and how many pictures further the keys pressed meanwhile would go
bool         g_stop = false;       // ...or that one of them was to close the view

// Formats WIC can open on a stock Windows 11 (some through Store codecs).
const wchar_t* const kImageExtensions[] = {
    L".png", L".jpg",  L".jpeg", L".jpe",  L".jfif", L".bmp", L".dib", L".gif", L".tif",
    L".tiff", L".ico", L".webp", L".heic", L".heif", L".avif", L".jxr", L".wdp", L".dds",
};

bool is_image_name(const std::wstring& path) {
    const size_t dot = path.find_last_of(L".\\/");
    if (dot == std::wstring::npos || path[dot] != L'.') return false;
    for (const wchar_t* ext : kImageExtensions)
        if (lstrcmpiW(path.c_str() + dot, ext) == 0) return true;
    return false;
}

// A control character in the name would end the sequence early and let the rest
// of the name be read as terminal commands. Such a file is simply not shown.
bool is_safe_for_osc(const std::wstring& path) {
    for (const wchar_t ch : path)
        if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F)) return false;
    return true;
}

void send(const std::wstring& body) {
    const HANDLE out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, 0, nullptr);
    if (out == INVALID_HANDLE_VALUE) return;
    DWORD mode = 0;
    if (GetConsoleMode(out, &mode)) {
        const bool had_vt = (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
        if (had_vt || SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
            const std::wstring seq = L"\x1b]9999;" + body + L"\x1b\\";
            DWORD              written = 0;
            WriteConsoleW(out, seq.data(), static_cast<DWORD>(seq.size()), &written, nullptr);
            if (!had_vt) SetConsoleMode(out, mode);
        }
    }
    CloseHandle(out);
}

// The request that matches what Far shows right now; empty for "no image".
// Returns false if this is not the moment to decide (something is on top of the
// panels), in which case the terminal keeps what it has.
bool wanted_request(std::wstring& request) {
    request.clear();

    WindowType window{};
    window.StructSize = sizeof(window);
    if (!g_far.AdvControl(&kPluginGuid, ACTL_GETWINDOWTYPE, 0, &window) || window.Type != WTYPE_PANELS) return false;

    for (const HANDLE panel : {PANEL_ACTIVE, PANEL_PASSIVE}) {
        PanelInfo info{};
        info.StructSize = sizeof(info);
        if (!g_far.PanelControl(panel, FCTL_GETPANELINFO, 0, &info)) continue;
        if (info.PanelType != PTYPE_QVIEWPANEL || !(info.Flags & PFLAGS_VISIBLE)) continue;

        // With the panels on top, "the current viewer" is the Quick View one.
        // It does not exist while the panel shows a folder summary.
        const intptr_t size = g_far.ViewerControl(-1, VCTL_GETFILENAME, 0, nullptr);
        if (size <= 1) return true;
        std::wstring path(static_cast<size_t>(size), L'\0');
        g_far.ViewerControl(-1, VCTL_GETFILENAME, size, path.data());
        path.resize(static_cast<size_t>(size) - 1);
        if (!is_image_name(path) || !is_safe_for_osc(path)) return true;

        // Far gives the viewer the panel minus its frame and the three status rows.
        const int col = info.PanelRect.left + 1;
        const int row = info.PanelRect.top + 1;
        const int cols = info.PanelRect.right - info.PanelRect.left - 1;
        const int rows = info.PanelRect.bottom - info.PanelRect.top - 3;
        if (col < 0 || row < 0 || cols < 2 || rows < 1) return true;

        request = L"img;" + std::to_wstring(col) + L';' + std::to_wstring(row) + L';' + std::to_wstring(cols) + L';' +
                  std::to_wstring(rows) + L';' + path;
        return true;
    }
    return true;
}

// Whether Far shows the output and nothing over it: the panels window on top,
// both panels hidden.
bool output_shown() {
    WindowType window{};
    window.StructSize = sizeof(window);
    if (!g_far.AdvControl(&kPluginGuid, ACTL_GETWINDOWTYPE, 0, &window) || window.Type != WTYPE_PANELS) return false;
    for (const HANDLE panel : {PANEL_ACTIVE, PANEL_PASSIVE}) {
        PanelInfo info{};
        info.StructSize = sizeof(info);
        if (!g_far.PanelControl(panel, FCTL_GETPANELINFO, 0, &info) || (info.Flags & PFLAGS_VISIBLE)) return false;
    }
    return true;
}

// How many cells at the right end of the top row hold Far's clock; 0 if it
// shows none. Far does not let a plugin read that setting, so the screen is
// asked: the clock is the time of day the way Windows writes it without seconds.
int clock_cells() {
    const HANDLE out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, 0, nullptr);
    if (out == INVALID_HANDLE_VALUE) return 0;
    int                        cells = 0;
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(out, &info)) {
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER ticks{};
        ticks.LowPart = now.dwLowDateTime;
        ticks.HighPart = now.dwHighDateTime;
        // The clock may still show the minute that has just ended.
        for (int back = 0; back < 2 && cells == 0; ++back, ticks.QuadPart -= 60ull * 10'000'000ull) {
            FILETIME   then{static_cast<DWORD>(ticks.LowPart), static_cast<DWORD>(ticks.HighPart)};
            SYSTEMTIME utc{}, local{};
            wchar_t    text[40], shown[40];
            if (!FileTimeToSystemTime(&then, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) break;
            const int length = GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, text, 40) - 1;
            const int width = info.srWindow.Right - info.srWindow.Left + 1;
            if (length < 1 || length > width) break;
            DWORD       read = 0;
            const COORD at{static_cast<SHORT>(info.srWindow.Right + 1 - length), info.srWindow.Top};
            if (!ReadConsoleOutputCharacterW(out, shown, static_cast<DWORD>(length), at, &read) || read != static_cast<DWORD>(length)) break;
            if (std::wmemcmp(text, shown, static_cast<size_t>(length)) == 0) cells = length;
        }
    }
    CloseHandle(out);
    return cells;
}

// How many rows at the bottom of the screen are Far's key bar (Ctrl+B).
int keybar_rows() {
    FarSettingsCreate settings{sizeof(FarSettingsCreate), {}, INVALID_HANDLE_VALUE}; // the zero id: Far's own settings
    if (!g_far.SettingsControl(INVALID_HANDLE_VALUE, SCTL_CREATE, 0, &settings)) return 0;
    FarSettingsItem item{};
    item.StructSize = sizeof(item);
    item.Root = FSSF_SCREEN;
    item.Name = L"KeyBar";
    item.Type = FST_QWORD;
    const bool shown = g_far.SettingsControl(settings.Handle, SCTL_GET, 0, &item) && item.Number != 0;
    g_far.SettingsControl(settings.Handle, SCTL_FREE, 0, nullptr);
    return shown ? 1 : 0;
}

void evaluate() {
    const int scroll = output_shown() ? 1 : 0;
    if (scroll != g_scroll) {
        send(scroll ? L"scroll;1" : L"scroll;0");
        g_scroll = scroll;
    }
    // With the output shown the terminal scrolls its history under Far, and has
    // to know what is not output: the clock stays in its corner and the key bar
    // at the bottom.
    const int clock = scroll ? clock_cells() : 0;
    if (clock != g_clock) {
        send(L"clock;" + std::to_wstring(clock));
        g_clock = clock;
    }
    const int keybar = scroll ? keybar_rows() : 0;
    if (keybar != g_keybar) {
        send(L"keybar;" + std::to_wstring(keybar));
        g_keybar = keybar;
    }

    std::wstring request;
    if (!wanted_request(request)) return;
    const bool force = g_force;
    g_force = false;
    if (request == g_shown && !(force && !request.empty())) return;
    send(request.empty() ? std::wstring(L"clr") : request);
    g_shown = request;
}

// Events arrive in the middle of whatever Far is doing. Ask to be called back
// once it is idle again, when the panels are in their final state.
void evaluate_later() {
    if (!g_enabled || g_queued) return;
    g_queued = true;
    g_far.AdvControl(&kPluginGuid, ACTL_SYNCHRO, 0, nullptr);
}

// --- The view: a picture over the whole window ---

// The file at `index` of the active panel, if it is a picture the terminal
// will take: a file on a drive, by its full name.
bool panel_picture(size_t index, const std::wstring& dir, std::wstring& path) {
    const intptr_t size = g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(index), nullptr);
    if (size <= 0) return false;
    std::vector<char>     buffer(static_cast<size_t>(size));
    FarGetPluginPanelItem get{sizeof(get), static_cast<size_t>(size), reinterpret_cast<PluginPanelItem*>(buffer.data())};
    if (!g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(index), &get)) return false;
    const PluginPanelItem& item = *get.Item;
    if (!item.FileName || (item.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    const std::wstring name = item.FileName;
    const bool         full = name.size() > 2 && name[1] == L':';
    path = full ? name : dir + name;
    return path.size() > 3 && path[1] == L':' && path[2] == L'\\' && is_image_name(path) && is_safe_for_osc(path);
}

// The name of the file at `index` of the active panel, without any folders, if
// it is a picture by its name. For panels whose files are not files on a drive.
bool panel_picture_name(size_t index, std::wstring& name) {
    const intptr_t size = g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(index), nullptr);
    if (size <= 0) return false;
    std::vector<char>     buffer(static_cast<size_t>(size));
    FarGetPluginPanelItem get{sizeof(get), static_cast<size_t>(size), reinterpret_cast<PluginPanelItem*>(buffer.data())};
    if (!g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(index), &get)) return false;
    const PluginPanelItem& item = *get.Item;
    if (!item.FileName || (item.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    name = item.FileName;
    const size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos) name.erase(0, slash + 1);
    return !name.empty() && is_image_name(name);
}

// The folder of the active panel, ending in a backslash; empty if it has none
// that files can be named in.
std::wstring panel_dir(const PanelInfo& info) {
    if ((info.Flags & PFLAGS_PLUGIN) && !(info.Flags & PFLAGS_REALNAMES)) return {};
    const intptr_t size = g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELDIRECTORY, 0, nullptr);
    if (size <= 0) return {};
    std::vector<char> buffer(static_cast<size_t>(size));
    auto*             got = reinterpret_cast<FarPanelDirectory*>(buffer.data());
    got->StructSize = sizeof(FarPanelDirectory);
    if (!g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELDIRECTORY, size, got) || !got->Name) return {};
    std::wstring dir = got->Name;
    if (!dir.empty() && dir.back() != L'\\') dir += L'\\';
    return dir;
}

// The active panel, if F3 there is about a file: the panels on top, a file panel.
bool file_panel(PanelInfo& info) {
    WindowType window{};
    window.StructSize = sizeof(window);
    if (!g_far.AdvControl(&kPluginGuid, ACTL_GETWINDOWTYPE, 0, &window) || window.Type != WTYPE_PANELS) return false;
    info = PanelInfo{};
    info.StructSize = sizeof(info);
    return g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELINFO, 0, &info) && info.PanelType == PTYPE_FILEPANEL &&
           info.ItemsNumber > 0 && info.CurrentItem < info.ItemsNumber;
}

// Whether F3 now would be on a picture.
bool picture_under_cursor() {
    PanelInfo info{};
    if (!file_panel(info)) return false;
    std::wstring path;
    return panel_picture(info.CurrentItem, panel_dir(info), path);
}

// Whether F3 now would be on a picture that is not a file on a drive; its name.
bool borrowed_picture_under_cursor(std::wstring& name) {
    PanelInfo info{};
    return file_panel(info) && (info.Flags & PFLAGS_PLUGIN) && !(info.Flags & PFLAGS_REALNAMES) &&
           panel_picture_name(info.CurrentItem, name);
}

struct View {
    std::wstring        dir;
    std::wstring        file;     // not empty: the panel's files are not on a drive, and this is Far's copy of the one shown
    intptr_t            next = -1; // ...and the panel item to show after this one, which closes the view first
    std::vector<size_t> pictures; // the panel's pictures, by their place in the panel
    size_t              at = 0;   // the one shown, in `pictures`
    size_t              goal = 0; // the one the keys are on, and the title names: another than `at` until its picture is asked for
    HANDLE              dlg = nullptr;
    HANDLE              timer = nullptr; // runs while `goal` waits
    int                 cols = 0;
    int                 rows = 0;
    std::wstring        title;
    bool                dragging = false; // the left button is down: the picture goes with the pointer
    COORD               drag_at{};
};

constexpr int kViewPicture = 0; // the dialog's items
constexpr int kViewTitle = 1;

FarColor console_colour(unsigned fg, unsigned bg) {
    FarColor colour{};
    colour.Flags = FCF_FG_4BIT | FCF_BG_4BIT;
    colour.ForegroundColor = 0xFF000000u | fg;
    colour.BackgroundColor = 0xFF000000u | bg;
    return colour;
}

// The top row: which of the folder's pictures it is, and the file's name. The
// number is as wide as the last one, so that the name stays where it is. Far
// draws its clock over the right end of that row, which is why the row is
// there and not the picture.
void view_title(View& view) {
    std::wstring path;
    if (view.file.empty())
        panel_picture(view.pictures[view.goal], view.dir, path);
    else
        panel_picture_name(view.pictures[view.goal], path);
    const size_t slash = path.find_last_of(L'\\');
    const std::wstring number = std::to_wstring(view.goal + 1);
    const std::wstring count = std::to_wstring(view.pictures.size());
    view.title = L" " + std::wstring(count.size() - number.size(), L' ') + number + L"/" + count + L"   " +
                 (slash == std::wstring::npos ? path : path.substr(slash + 1));
    const size_t width = static_cast<size_t>(view.cols);
    if (view.title.size() < width) view.title.append(width - view.title.size(), L' ');
    view.title.resize(width);
}

// Asks the terminal for the picture, under the title row.
void view_send(const View& view) {
    std::wstring path = view.file;
    if (path.empty() && !panel_picture(view.pictures[view.at], view.dir, path)) return;
    g_shown = L"img;0;1;" + std::to_wstring(view.cols) + L';' + std::to_wstring(view.rows - 1) + L';' + path;
    send(g_shown);
    if (g_back != 0) send(L"back;" + std::to_wstring(g_back)); // said anew of every picture
}

// A picture that Far has to take out of an archive first takes Far a while. So
// there the keys go over the list of files - the title says which one, as fast
// as the key repeats - and the picture is asked for when they have been still
// for g_pause_ms. A press after such a pause has its picture at once.

View* g_view = nullptr;  // the open one
bool  g_repeat = false;  // the key that is being handled is held down, and this is not its first press
ULONGLONG g_paged_at = 0; // when a key last went to another picture, in this view or between two

// The keys may have been still for long enough. Not on Far's thread: Far is
// asked to call back on its own (ProcessSynchroEventW).
void CALLBACK still_timer(void*, BOOLEAN) { g_far.AdvControl(&kPluginGuid, ACTL_SYNCHRO, 0, nullptr); }

void stop_still_timer(View& view) {
    if (view.timer) DeleteTimerQueueTimer(nullptr, view.timer, INVALID_HANDLE_VALUE); // waits for a call under way
    view.timer = nullptr;
}

// Goes on to `goal` in a view of files that are not on a drive: at once, or
// when the keys have been still.
void view_step(View& view, bool at_once = false) {
    if (view.next >= 0) return;
    if (view.goal == view.at) { // there and back again
        stop_still_timer(view);
        return;
    }
    const ULONGLONG still = GetTickCount64() - g_paged_at;
    if (!at_once && still < g_pause_ms) {
        constexpr DWORD kAgainMs = 20; // the clock is coarse: the first call may be a little early
        const DWORD     due = static_cast<DWORD>(g_pause_ms - still);
        if (view.timer ? ChangeTimerQueueTimer(nullptr, view.timer, due, kAgainMs)
                       : CreateTimerQueueTimer(&view.timer, nullptr, still_timer, nullptr, due, kAgainMs, WT_EXECUTEDEFAULT))
            return;
        // no timer to be had: go on at once
    }
    // Far has to take the other file out first: the view closes, and opens
    // again when Far's viewer has it (see "Pictures that are not files").
    view.next = static_cast<intptr_t>(view.pictures[view.goal]);
    g_far.SendDlgMessage(view.dlg, DM_CLOSE, -1, nullptr);
}

void view_show(HANDLE dlg, View& view, size_t at) {
    if (at >= view.pictures.size()) return;
    const bool      files = view.file.empty();
    const ULONGLONG now = GetTickCount64();
    const bool      at_once = !g_repeat && now - g_paged_at >= g_pause_ms;
    g_paged_at = now; // also at the end of the list, where the key changes nothing
    if (at == view.goal) return;
    view.goal = at;
    view_title(view);
    g_far.SendDlgMessage(dlg, DM_SETTEXTPTR, kViewTitle, const_cast<wchar_t*>(view.title.c_str()));
    if (!files) {
        view_step(view, at_once);
        return;
    }
    view.at = at;
    view_send(view);
}

void view_key(HANDLE dlg, View& view, const KEY_EVENT_RECORD& key) {
    if (!key.bKeyDown) return;
    const size_t last = view.pictures.size() - 1;
    const int    across = view.cols / 10 > 2 ? view.cols / 10 : 2; // about the same on screen as `down` rows
    const int    down = across / 2;
    const auto   pan = [](int dx, int dy) { send(L"pan;" + std::to_wstring(dx) + L';' + std::to_wstring(dy)); };
    switch (key.wVirtualKeyCode) {
    case VK_ESCAPE:
    case VK_F3:
    case VK_F10:
    case VK_RETURN: g_far.SendDlgMessage(dlg, DM_CLOSE, -1, nullptr); break;
    case VK_NEXT:
    case VK_SPACE: view_show(dlg, view, view.goal < last ? view.goal + 1 : last); break;
    case VK_PRIOR:
    case VK_BACK: view_show(dlg, view, view.goal > 0 ? view.goal - 1 : 0); break;
    case VK_HOME: view_show(dlg, view, 0); break;
    case VK_END: view_show(dlg, view, last); break;
    case VK_ADD:
    case VK_OEM_PLUS: send(L"zoom;in"); break;
    case VK_SUBTRACT:
    case VK_OEM_MINUS: send(L"zoom;out"); break;
    case VK_MULTIPLY:
    case '0': send(L"zoom;fit"); break;
    case VK_DIVIDE:
    case '1': send(L"zoom;real"); break;
    case VK_LEFT: pan(-across, 0); break;
    case VK_RIGHT: pan(across, 0); break;
    case VK_UP: pan(0, -down); break;
    case VK_DOWN: pan(0, down); break;
    case 'B': // behind the picture: black, white, grey and white squares
        g_back = (g_back + 1) % 3;
        send(L"back;" + std::to_wstring(g_back));
        break;
    default: break;
    }
}

void view_mouse(View& view, const MOUSE_EVENT_RECORD& mouse) {
    const COORD at = mouse.dwMousePosition;
    if (mouse.dwEventFlags & MOUSE_WHEELED) {
        const bool closer = static_cast<short>(HIWORD(mouse.dwButtonState)) > 0;
        send(std::wstring(closer ? L"zoom;in;" : L"zoom;out;") + std::to_wstring(at.X < 0 ? 0 : at.X) + L';' +
             std::to_wstring(at.Y < 0 ? 0 : at.Y));
        return;
    }
    const bool left = (mouse.dwButtonState & FROM_LEFT_1ST_BUTTON_PRESSED) != 0;
    if (left && view.dragging && (at.X != view.drag_at.X || at.Y != view.drag_at.Y))
        send(L"pan;" + std::to_wstring(view.drag_at.X - at.X) + L';' + std::to_wstring(view.drag_at.Y - at.Y));
    view.dragging = left;
    view.drag_at = at;
}

intptr_t WINAPI view_proc(HANDLE dlg, intptr_t msg, intptr_t param1, void* param2) {
    auto* view = reinterpret_cast<View*>(g_far.SendDlgMessage(dlg, DM_GETDLGDATA, 0, nullptr));
    switch (msg) {
    case DN_INITDIALOG:
        g_far.SendDlgMessage(dlg, DM_SETINPUTNOTIFY, TRUE, nullptr); // every key and the mouse come as DN_INPUT
        break;
    case DN_CTLCOLORDIALOG:
        *static_cast<FarColor*>(param2) = console_colour(7, 0);
        return TRUE;
    case DN_CTLCOLORDLGITEM: {
        auto* colours = static_cast<FarDialogItemColors*>(param2);
        for (size_t i = 0; i < colours->ColorsCount; ++i) colours->Colors[i] = console_colour(7, 0);
        return TRUE;
    }
    case DN_CLOSE:
        // Said before the dialog goes: Far draws what is under it, its viewer, at once.
        if (view && !view->file.empty()) send(view->next >= 0 ? L"leave;next" : L"leave");
        break;
    case DN_RESIZECONSOLE: {
        if (!view) break;
        COORD size = *static_cast<COORD*>(param2);
        if (size.X < 4 || size.Y < 3) break;
        view->cols = size.X;
        view->rows = size.Y;
        view_title(*view);
        g_far.SendDlgMessage(dlg, DM_ENABLEREDRAW, FALSE, nullptr);
        COORD      origin{0, 0};
        SMALL_RECT picture{0, 1, static_cast<SHORT>(size.X - 1), static_cast<SHORT>(size.Y - 1)};
        SMALL_RECT title{0, 0, static_cast<SHORT>(size.X - 1), 0};
        g_far.SendDlgMessage(dlg, DM_RESIZEDIALOG, 0, &size);
        g_far.SendDlgMessage(dlg, DM_MOVEDIALOG, TRUE, &origin);
        g_far.SendDlgMessage(dlg, DM_SETITEMPOSITION, kViewPicture, &picture);
        g_far.SendDlgMessage(dlg, DM_SETITEMPOSITION, kViewTitle, &title);
        g_far.SendDlgMessage(dlg, DM_SETTEXTPTR, kViewTitle, const_cast<wchar_t*>(view->title.c_str()));
        g_far.SendDlgMessage(dlg, DM_ENABLEREDRAW, TRUE, nullptr);
        view_send(*view); // the terminal dropped the picture with the old grid
        return TRUE;
    }
    case DN_INPUT: {
        if (!view) break;
        const INPUT_RECORD& rec = *static_cast<const INPUT_RECORD*>(param2);
        if (rec.EventType == KEY_EVENT) view_key(dlg, *view, rec.Event.KeyEvent);
        if (rec.EventType == MOUSE_EVENT) view_mouse(*view, rec.Event.MouseEvent);
        return FALSE; // nothing is left for the dialog to do with it
    }
    default: break;
    }
    return g_far.DefDlgProc(dlg, msg, param1, param2);
}

// F3 was on a picture: shows it until Esc. With `borrowed`, the picture is
// Far's copy of a file that is not on a drive, and Far's viewer is opening on it.
void show_view(const std::wstring* borrowed = nullptr) {
    PanelInfo info{};
    if (borrowed) {
        // Far's viewer may or may not count as on top yet: only the panel is asked.
        info.StructSize = sizeof(info);
        if (!g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELINFO, 0, &info) || info.PanelType != PTYPE_FILEPANEL ||
            info.ItemsNumber == 0 || info.CurrentItem >= info.ItemsNumber)
            return;
    } else if (!file_panel(info)) {
        return;
    }
    View view;
    if (borrowed)
        view.file = *borrowed;
    else
        view.dir = panel_dir(info);
    std::wstring path;
    for (size_t i = 0; i < info.ItemsNumber; ++i) {
        if (borrowed ? !panel_picture_name(i, path) : !panel_picture(i, view.dir, path)) continue;
        if (i == info.CurrentItem) view.at = view.pictures.size();
        view.pictures.push_back(i);
    }
    if (view.pictures.empty() || view.pictures[view.at] != info.CurrentItem) return;
    const int64_t last = static_cast<int64_t>(view.pictures.size()) - 1;
    const int64_t goal = static_cast<int64_t>(view.at) + (borrowed ? g_ahead : 0);
    view.goal = static_cast<size_t>(goal < 0 ? 0 : (goal > last ? last : goal));

    SMALL_RECT screen{};
    if (!g_far.AdvControl(&kPluginGuid, ACTL_GETFARRECT, 0, &screen)) return;
    view.cols = screen.Right - screen.Left + 1;
    view.rows = screen.Bottom - screen.Top + 1;
    if (view.cols < 4 || view.rows < 3) return;
    view_title(view);

    FarDialogItem items[2]{};
    items[kViewPicture].Type = DI_USERCONTROL; // draws nothing; it is what has the keyboard
    items[kViewPicture].Y1 = 1;
    items[kViewPicture].X2 = view.cols - 1;
    items[kViewPicture].Y2 = view.rows - 1;
    items[kViewPicture].Flags = DIF_FOCUS;
    items[kViewTitle].Type = DI_TEXT;
    items[kViewTitle].X2 = view.cols - 1;
    items[kViewTitle].Data = view.title.c_str();
    const HANDLE dlg = g_far.DialogInit(&kPluginGuid, &kViewDialogGuid, 0, 0, view.cols - 1, view.rows - 1, nullptr, items, 2,
                                        0, FDLG_NODRAWSHADOW, view_proc, &view);
    if (dlg == INVALID_HANDLE_VALUE) return;

    // The terminal is told first that the screen is Far's own (no history under
    // it, the wheel goes to Far), then which picture.
    if (g_scroll != 0) {
        send(L"scroll;0");
        g_scroll = 0;
    }
    view_send(view);
    view.dlg = dlg;
    if (borrowed) view_step(view); // keys pressed on the way here
    g_viewing = true;
    g_view = &view;
    g_far.DialogRun(dlg);
    g_view = nullptr;
    g_viewing = false;
    stop_still_timer(view);
    g_far.DialogFree(dlg);

    if (borrowed) {
        // Far's viewer is behind the view, or about to be, and has to go too;
        // the terminal keeps the window as it is over all of that (DN_CLOSE).
        g_shown.clear(); // the terminal takes it away by itself
        g_borrowed = Borrowed::Closing;
        g_borrowed_next = view.next;
        g_borrowed_cursor = view.pictures[view.goal];
        g_stepping = view.next >= 0;
        g_stepping_since = GetTickCount64();
        g_ahead = 0;
        evaluate_later();
        return;
    }

    // The panel's cursor is left on the picture last looked at.
    PanelRedrawInfo redraw{sizeof(redraw), view.pictures[view.at], info.TopPanelItem};
    g_far.PanelControl(PANEL_ACTIVE, FCTL_REDRAWPANEL, 0, &redraw);
    evaluate(); // takes the picture away, or puts back the Quick View panel's
}

// --- Pictures that are not files: inside an archive, on a server ---
//
// Only Far can have such a file taken out, and it does so for its own viewer.
// So F3 goes to Far; when its viewer reports the file (VE_READ, before it has
// drawn anything), the view opens on Far's copy. When the view closes, Far's
// viewer comes up behind it and is closed in turn, which also removes the copy.
// The picture before or after is one more round of the same: the cursor goes
// to it, and F3 is pressed on the user's behalf.

// A key pressed between two such pictures is meant for the view, which is not
// there at the moment. True if it was one, and is remembered.
bool step_key(const KEY_EVENT_RECORD& key) {
    constexpr ULONGLONG kMaxMs = 1000; // a file that takes longer: the keys are Far's again
    constexpr int       kFar = 1 << 20; // further than any panel goes
    if (!g_stepping || g_viewing || GetTickCount64() - g_stepping_since > kMaxMs) return false;
    // A dialog on top (a password is asked for, say) has its keys to itself.
    WindowType window{};
    window.StructSize = sizeof(window);
    if (!g_far.AdvControl(&kPluginGuid, ACTL_GETWINDOWTYPE, 0, &window) ||
        (window.Type != WTYPE_PANELS && window.Type != WTYPE_VIEWER))
        return false;
    if (!key.bKeyDown) return false;
    switch (key.wVirtualKeyCode) {
    case VK_NEXT:
    case VK_SPACE: if (g_ahead < kFar) ++g_ahead; break;
    case VK_PRIOR:
    case VK_BACK: if (g_ahead > -kFar) --g_ahead; break;
    case VK_HOME: g_ahead = -kFar; break;
    case VK_END: g_ahead = kFar; break;
    case VK_ESCAPE:
    case VK_F3:
    case VK_F10:
    case VK_RETURN: g_stop = true; return true;
    default: return false;
    }
    g_paged_at = GetTickCount64();
    return true;
}

// Far's viewer has loaded a file: opens the view if it is the picture F3 was pressed on.
bool show_borrowed(intptr_t viewer) {
    if (g_borrowed != Borrowed::Awaited || g_viewing) return false;
    intptr_t size = g_far.ViewerControl(viewer, VCTL_GETFILENAME, 0, nullptr);
    if (size <= 1) {
        viewer = -1;
        size = g_far.ViewerControl(viewer, VCTL_GETFILENAME, 0, nullptr);
    }
    if (size <= 1) return false;
    std::wstring path(static_cast<size_t>(size), L'\0');
    g_far.ViewerControl(viewer, VCTL_GETFILENAME, size, path.data());
    path.resize(static_cast<size_t>(size) - 1);
    const size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos || lstrcmpiW(path.c_str() + slash + 1, g_borrowed_name.c_str()) != 0) return false;
    g_borrowed = Borrowed::No;
    g_stepping = false;
    if (g_stop) { // the view was to be closed before it was open
        g_stop = false;
        g_ahead = 0;
        send(L"leave"); // no next one after all
        PanelInfo info{};
        info.StructSize = sizeof(info);
        if (g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELINFO, 0, &info)) g_borrowed_cursor = info.CurrentItem;
        g_borrowed = Borrowed::Closing;
        g_borrowed_next = -1;
        evaluate_later();
        return true;
    }
    if (path.size() < 4 || path[1] != L':' || !is_image_name(path) || !is_safe_for_osc(path)) return false;
    show_view(&path);
    return true;
}

// The view of such a picture is closed: Far's viewer goes, then the panels are
// back, and the next picture is asked for if one was.
void close_borrowed() {
    WindowType window{};
    window.StructSize = sizeof(window);
    const bool known = g_far.AdvControl(&kPluginGuid, ACTL_GETWINDOWTYPE, 0, &window) != 0;
    if (g_borrowed == Borrowed::Closing && known && window.Type == WTYPE_VIEWER) {
        g_borrowed = Borrowed::Closed;
        g_far.ViewerControl(-1, VCTL_QUIT, 0, nullptr);
        evaluate_later(); // called again once Far has the panels on top
        return;
    }
    const intptr_t next = g_stop ? -1 : g_borrowed_next;
    g_borrowed = Borrowed::No;
    g_borrowed_next = -1;
    g_stop = false;
    PanelInfo info{};
    if (next < 0 || !known || window.Type != WTYPE_PANELS || !file_panel(info) || static_cast<size_t>(next) >= info.ItemsNumber ||
        !panel_picture_name(static_cast<size_t>(next), g_borrowed_name)) {
        if (g_stepping) send(L"leave"); // no next one after all
        if (known && window.Type == WTYPE_PANELS && file_panel(info) && g_borrowed_cursor < info.ItemsNumber &&
            g_borrowed_cursor != info.CurrentItem) {
            PanelRedrawInfo there{sizeof(there), g_borrowed_cursor, info.TopPanelItem}; // the file the title named last
            g_far.PanelControl(PANEL_ACTIVE, FCTL_REDRAWPANEL, 0, &there);
        }
        g_stepping = false;
        g_ahead = 0;
        evaluate();
        return;
    }
    PanelRedrawInfo redraw{sizeof(redraw), static_cast<size_t>(next), info.TopPanelItem};
    g_far.PanelControl(PANEL_ACTIVE, FCTL_REDRAWPANEL, 0, &redraw);
    MacroSendMacroText f3{};
    f3.StructSize = sizeof(f3);
    f3.SequenceText = L"Keys('F3')";
    if (g_far.MacroControl(&kPluginGuid, MCTL_SENDSTRING, MSSC_POST, &f3))
        g_borrowed = Borrowed::Awaited;
    else {
        g_stepping = false;
        send(L"leave");
        evaluate();
    }
}

} // namespace

void WINAPI GetGlobalInfoW(GlobalInfo* info) {
    info->StructSize = sizeof(GlobalInfo);
    info->MinFarVersion = FARMANAGERVERSION;
    info->Version = MAKEFARVERSION(FARTERM_VERSION_MAJOR, FARTERM_VERSION_MINOR, FARTERM_VERSION_PATCH, FARTERM_VERSION_BUILD, VS_RELEASE);
    info->Guid = kPluginGuid;
    info->Title = L"farterm";
    info->Description = L"For Far in the farterm terminal: pictures in Quick View and on F3; history and the colours of the output when the panels are off";
    info->Author = L"farterm";
}

void WINAPI SetStartupInfoW(const PluginStartupInfo* info) {
    g_far = *info;
    wchar_t value[8];
    g_enabled = GetEnvironmentVariableW(L"FARTERM", value, 8) > 0;
    g_view_on = !(GetEnvironmentVariableW(L"FARTERM_VIEW", value, 8) == 1 && value[0] == L'0');
    const DWORD digits = GetEnvironmentVariableW(L"FARTERM_VIEW_PAUSE", value, 8);
    if (digits > 0 && digits < 5) { // up to four digits
        ULONGLONG ms = 0;
        bool      number = true;
        for (DWORD i = 0; i < digits; ++i) {
            number = number && value[i] >= L'0' && value[i] <= L'9';
            ms = ms * 10 + static_cast<ULONGLONG>(value[i] - L'0');
        }
        if (number) g_pause_ms = ms;
    }
    evaluate_later(); // the first word about the history, once Far is up
}

void WINAPI GetPluginInfoW(PluginInfo* info) {
    info->StructSize = sizeof(PluginInfo);
    info->Flags = PF_PRELOAD; // no menu entry: it has to be loaded to see the events
}

// A file was loaded into a viewer, or a viewer went away.
intptr_t WINAPI ProcessViewerEventW(const ProcessViewerEventInfo* info) {
    if (info->Event == VE_READ && g_enabled && show_borrowed(info->ViewerID)) return 0;
    if (info->Event == VE_READ) g_force = true; // same name, maybe new contents
    if (info->Event == VE_READ || info->Event == VE_CLOSE) evaluate_later();
    return 0;
}

// Panels can also change without any viewer event: swapped, resized, hidden.
// Those all start with input, so look again after each key, click or resize.
intptr_t WINAPI ProcessConsoleInputW(ProcessConsoleInputInfo* info) {
    const INPUT_RECORD& rec = info->Rec;
    // The F3 that the plugin's own macro presses comes by here too.
    if (g_stepping && g_borrowed == Borrowed::Awaited && rec.EventType == KEY_EVENT &&
        rec.Event.KeyEvent.wVirtualKeyCode == VK_F3)
        return 0;
    if (rec.EventType == KEY_EVENT) { // before the view gets it (DN_INPUT)
        static WORD down = 0;
        const WORD  vk = rec.Event.KeyEvent.wVirtualKeyCode;
        if (rec.Event.KeyEvent.bKeyDown) {
            g_repeat = vk == down;
            down = vk;
        } else if (vk == down) {
            down = 0;
        }
        if (g_stepping && step_key(rec.Event.KeyEvent)) return 1;
    }
    // F3 on a picture is the plugin's: Far never sees the key.
    constexpr DWORD kModifiers = SHIFT_PRESSED | LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED | LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED;
    if (g_enabled && g_view_on && !g_viewing && rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown &&
        rec.Event.KeyEvent.wVirtualKeyCode == VK_F3 && !(rec.Event.KeyEvent.dwControlKeyState & kModifiers) &&
        picture_under_cursor()) {
        g_view_wanted = true;
        evaluate_later();
        return 1;
    }
    // A key in the panels: if Far's viewer was awaited, it has not come. F3 on a
    // picture that is not a file on a drive goes to Far, and its viewer is awaited.
    if (g_borrowed == Borrowed::Awaited && rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown) {
        PanelInfo info{};
        if (file_panel(info)) g_borrowed = Borrowed::No;
    }
    if (g_enabled && g_view_on && !g_viewing && g_borrowed == Borrowed::No && rec.EventType == KEY_EVENT &&
        rec.Event.KeyEvent.bKeyDown && rec.Event.KeyEvent.wVirtualKeyCode == VK_F3 &&
        !(rec.Event.KeyEvent.dwControlKeyState & kModifiers) && borrowed_picture_under_cursor(g_borrowed_name)) {
        g_borrowed = Borrowed::Awaited;
        g_stepping = false; // a step that came to nothing leaves nothing behind
        g_ahead = 0;
        g_stop = false;
    }
    if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) {
        g_force = true; // the terminal drops its image when the grid changes
        evaluate_later();
    } else if ((rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown) ||
               (rec.EventType == MOUSE_EVENT && rec.Event.MouseEvent.dwEventFlags != MOUSE_MOVED)) {
        evaluate_later();
    }
    return 0; // nothing else is taken from Far
}

intptr_t WINAPI ProcessSynchroEventW(const ProcessSynchroEventInfo* info) {
    if (info->Event == SE_COMMONSYNCHRO) {
        g_queued = false;
        if (g_borrowed == Borrowed::Closing || g_borrowed == Borrowed::Closed) {
            close_borrowed();
            return 0;
        }
        if (g_view && !g_view->file.empty()) view_step(*g_view);
        if (g_view_wanted && !g_viewing) {
            g_view_wanted = false;
            show_view();
        }
        evaluate();
    }
    return 0;
}

void WINAPI ExitFARW(const ExitInfo*) {
    if (g_enabled && !g_shown.empty()) send(L"clr");
    if (g_enabled && g_scroll >= 0) send(L"scroll"); // takes the word back
}
