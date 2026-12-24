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
//     OSC 9999 ; info ; col ; row ST  where the terminal writes a line about the picture (its format,
//                                 dimensions and so on); without the numbers: nowhere
//     OSC 9999 ; ahead ; path ST  a picture that may be asked for next: the terminal decodes it
//                                 meanwhile; said after each picture, of the ones before and after it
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
// F3 in the results of Find File is Far's too, and the view opens on its viewer
// in the same way. The files are on a drive there, so the pictures before and
// after come from the list of results, without Far's help.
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
//
// A macro can have the tab of its Far shown, when something has come for it
// from outside: Plugin.SyncCall("FB6B119A-37A3-4808-99C0-F2717334C0AF", "front").
//
//     OSC 9999 ; front ; CODE ST  CODE is what the terminal gave the tab's programs (FARTERM_TAB)

#include <plugin.hpp>

#include "version.h"

#include <initguid.h>

#include <cwchar>
#include <map>
#include <string>
#include <vector>

// {FB6B119A-37A3-4808-99C0-F2717334C0AF}
DEFINE_GUID(kPluginGuid, 0xfb6b119a, 0x37a3, 0x4808, 0x99, 0xc0, 0xf2, 0x71, 0x73, 0x34, 0xc0, 0xaf);
// {5D0E2C0B-6D53-4C0E-9B55-0A3C2E0F7A61}
DEFINE_GUID(kViewDialogGuid, 0x5d0e2c0b, 0x6d53, 0x4c0e, 0x9b, 0x55, 0x0a, 0x3c, 0x2e, 0x0f, 0x7a, 0x61);

// Far's own dialog with the results of Find File: {536754EB-C2D1-4626-933F-A25D1E1D110A}
DEFINE_GUID(kFoundDialogGuid, 0x536754eb, 0xc2d1, 0x4626, 0x93, 0x3f, 0xa2, 0x5d, 0x1e, 0x1d, 0x11, 0x0a);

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
HANDLE       g_borrowed_found = nullptr; // Closing, Closed: the Find File results to go back to, not the panels
bool         g_stepping = false;   // between one such picture and the next: no view is open
ULONGLONG    g_stepping_since = 0;
size_t       g_step_item = 0;      // ...the panel item of the next one
int          g_ahead = 0;          // ...and how many pictures further the keys pressed meanwhile would go
bool         g_stop = false;       // ...or that one of them was to close the view

// Formats WIC can open on a stock Windows 11 (some through Store codecs), and the two
// farterm reads itself: DDS and SVG.
const wchar_t* const kImageExtensions[] = {
    L".png", L".jpg",  L".jpeg", L".jpe",  L".jfif", L".bmp", L".dib", L".gif", L".tif",
    L".tiff", L".ico", L".webp", L".heic", L".heif", L".avif", L".jxr", L".wdp", L".dds",
    L".svg",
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

// --- What is remembered from F3 until the panels are back ---
//
// Closing the view of a picture in an archive and opening the next one is all
// one visit, though no view is open in between. All of it goes by the place of
// the file in the panel, which does not change as long as the user is in there.

std::map<size_t, bool> g_marks; // files marked (Ins) or unmarked (Del) in the view; the panel is told at the end

// Copies of the files Far took out of an archive for this visit, so that going
// back to one shows it at once. Far removes its own copy when its viewer closes.
struct Kept {
    size_t       item = 0;
    std::wstring path;
    uint64_t     size = 0;
};
std::vector<Kept>  g_kept; // in the order they were taken out
std::wstring       g_kept_dir;
constexpr uint64_t kKeptMax = 500ull * 1024 * 1024;

const std::wstring* kept_copy(size_t item) {
    for (const Kept& kept : g_kept)
        if (kept.item == item) return &kept.path;
    return nullptr;
}

void remove_file(const std::wstring& path) {
    if (DeleteFileW(path.c_str()) || GetLastError() != ERROR_ACCESS_DENIED) return;
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL); // read-only in the archive
    DeleteFileW(path.c_str());
}

// A folder of that name is this plugin's; removes it with the files in it.
void remove_kept_dir(const std::wstring& dir) {
    WIN32_FIND_DATAW found{};
    const HANDLE     find = FindFirstFileW((dir + L"\\*").c_str(), &found);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) remove_file(dir + L"\\" + found.cFileName);
        } while (FindNextFileW(find, &found));
        FindClose(find);
    }
    RemoveDirectoryW(dir.c_str());
}

// The folder for the copies: %TEMP%\farterm-kept-<process id>. One that a Far
// left behind when it was ended in the middle of a visit is removed.
bool make_kept_dir() {
    if (!g_kept_dir.empty()) return true;
    wchar_t     temp[MAX_PATH + 2];
    const DWORD length = GetTempPathW(static_cast<DWORD>(sizeof(temp) / sizeof(*temp)), temp);
    if (length == 0 || length >= sizeof(temp) / sizeof(*temp)) return false;
    const std::wstring     prefix = std::wstring(temp) + L"farterm-kept-";
    std::vector<std::wstring> old;
    WIN32_FIND_DATAW       found{};
    const HANDLE           find = FindFirstFileW((prefix + L"*").c_str(), &found);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const DWORD id = static_cast<DWORD>(wcstoul(found.cFileName + 13, nullptr, 10));
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || id == 0)
                continue;
            if (id != GetCurrentProcessId()) {
                const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, id);
                const bool   alive = process ? WaitForSingleObject(process, 0) == WAIT_TIMEOUT : GetLastError() == ERROR_ACCESS_DENIED;
                if (process) CloseHandle(process);
                if (alive) continue;
            }
            old.push_back(std::wstring(temp) + found.cFileName);
        } while (FindNextFileW(find, &found));
        FindClose(find);
    }
    for (const std::wstring& dir : old) remove_kept_dir(dir);

    const std::wstring dir = prefix + std::to_wstring(GetCurrentProcessId());
    if (dir.size() < 4 || dir[1] != L':' || !is_safe_for_osc(dir) || !CreateDirectoryW(dir.c_str(), nullptr)) return false;
    g_kept_dir = dir;
    return true;
}

// Keeps the file Far has taken out for `item`. Returns its new path, or the old
// one if it cannot be kept.
std::wstring keep_copy(size_t item, const std::wstring& path) {
    if (const std::wstring* kept = kept_copy(item)) return *kept;
    WIN32_FILE_ATTRIBUTE_DATA file{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file)) return path;
    const uint64_t size = static_cast<uint64_t>(file.nFileSizeHigh) << 32 | file.nFileSizeLow;
    if (size > kKeptMax || !make_kept_dir()) return path;

    uint64_t total = size;
    for (const Kept& kept : g_kept) total += kept.size;
    while (total > kKeptMax && !g_kept.empty()) { // the oldest go first
        total -= g_kept.front().size;
        remove_file(g_kept.front().path);
        g_kept.erase(g_kept.begin());
    }
    // A second name for the same file costs nothing and stays when Far removes its own.
    const std::wstring copy = g_kept_dir + L"\\" + std::to_wstring(item) + path.substr(path.find_last_of(L'.'));
    if (!CreateHardLinkW(copy.c_str(), path.c_str(), nullptr) && !CopyFileW(path.c_str(), copy.c_str(), TRUE)) return path;
    g_kept.push_back({item, copy, size});
    return copy;
}

bool is_marked(size_t item) {
    if (const auto mark = g_marks.find(item); mark != g_marks.end()) return mark->second;
    const intptr_t size = g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(item), nullptr);
    if (size <= 0) return false;
    std::vector<char>     buffer(static_cast<size_t>(size));
    FarGetPluginPanelItem get{sizeof(get), static_cast<size_t>(size), reinterpret_cast<PluginPanelItem*>(buffer.data())};
    return g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(item), &get) &&
           (get.Item->Flags & PPIF_SELECTED);
}

uint64_t panel_item_size(size_t item) {
    const intptr_t size = g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(item), nullptr);
    if (size <= 0) return 0;
    std::vector<char>     buffer(static_cast<size_t>(size));
    FarGetPluginPanelItem get{sizeof(get), static_cast<size_t>(size), reinterpret_cast<PluginPanelItem*>(buffer.data())};
    return g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(item), &get) ? get.Item->FileSize : 0;
}

uint64_t file_size(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA file{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file)) return 0;
    return static_cast<uint64_t>(file.nFileSizeHigh) << 32 | file.nFileSizeLow;
}

std::wstring panel_item_name(size_t item) {
    const intptr_t size = g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(item), nullptr);
    if (size <= 0) return {};
    std::vector<char>     buffer(static_cast<size_t>(size));
    FarGetPluginPanelItem get{sizeof(get), static_cast<size_t>(size), reinterpret_cast<PluginPanelItem*>(buffer.data())};
    if (!g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELITEM, static_cast<intptr_t>(item), &get) || !get.Item->FileName) return {};
    return get.Item->FileName;
}

void forget_visit() {
    g_marks.clear();
    g_kept.clear();
    if (!g_kept_dir.empty()) remove_kept_dir(g_kept_dir);
    g_kept_dir.clear();
}

// The visit is over and the panels are on top: the files marked in it are
// marked there, the cursor goes to `cursor`, and the copies are removed.
void end_visit(size_t cursor) {
    PanelInfo info{};
    info.StructSize = sizeof(info);
    const bool panel = g_far.PanelControl(PANEL_ACTIVE, FCTL_GETPANELINFO, 0, &info) && info.PanelType == PTYPE_FILEPANEL;
    if (panel && !g_marks.empty()) {
        // With "selected files first" on, Far sorts the panel anew at the end of
        // this, and the file the cursor is for has to be looked for.
        const std::wstring name = cursor < info.ItemsNumber ? panel_item_name(cursor) : std::wstring();
        g_far.PanelControl(PANEL_ACTIVE, FCTL_BEGINSELECTION, 0, nullptr);
        for (const auto& [item, marked] : g_marks)
            if (item < info.ItemsNumber)
                g_far.PanelControl(PANEL_ACTIVE, FCTL_SETSELECTION, static_cast<intptr_t>(item), reinterpret_cast<void*>(static_cast<intptr_t>(marked)));
        g_far.PanelControl(PANEL_ACTIVE, FCTL_ENDSELECTION, 0, nullptr);
        if (!name.empty() && panel_item_name(cursor) != name)
            for (size_t i = 0; i < info.ItemsNumber; ++i)
                if (panel_item_name(i) == name) {
                    cursor = i;
                    break;
                }
    }
    if (panel && cursor < info.ItemsNumber) {
        PanelRedrawInfo there{sizeof(there), cursor, info.TopPanelItem};
        g_far.PanelControl(PANEL_ACTIVE, FCTL_REDRAWPANEL, 0, &there);
    }
    forget_visit();
}

struct View {
    std::wstring        dir;
    std::wstring        file;     // not empty: the panel's files are not on a drive, and this is Far's copy of the one shown
    intptr_t            next = -1; // ...and the panel item to show after this one, which closes the view first
    std::vector<std::wstring> found; // not empty: the pictures are those of Find File, by their full names
    std::vector<size_t> pictures; // the panel's pictures, by their place in the panel; with `found`, in the list of results
    size_t              at = 0;   // the one shown, in `pictures`
    size_t              goal = 0; // the one the keys are on, and the title names: another than `at` until its picture is asked for
    HANDLE              dlg = nullptr;
    HANDLE              timer = nullptr; // runs while `goal` waits
    int                 cols = 0;
    int                 rows = 0;
    std::wstring        title;
    std::wstring        info;             // the row under it: the file's size; the terminal goes on from info_col
    int                 info_col = 0;
    bool                marked = false;   // the file the title names is marked in the panel, or will be
    bool                back = false;     // the last step was to a picture before
    bool                dragging = false; // the left button is down: the picture goes with the pointer
    COORD               drag_at{};
};

// The full name of the picture `at`, if it is a file on a drive.
bool view_path(const View& view, size_t at, std::wstring& path) {
    if (view.found.empty()) return panel_picture(view.pictures[at], view.dir, path);
    path = view.found[at];
    return true;
}

constexpr int kViewPicture = 0; // the dialog's items
constexpr int kViewTitle = 1;
constexpr int kViewInfo = 2;
constexpr int kViewTop = 2; // rows above the picture

FarColor console_colour(unsigned fg, unsigned bg) {
    FarColor colour{};
    colour.Flags = FCF_FG_4BIT | FCF_BG_4BIT;
    colour.ForegroundColor = 0xFF000000u | fg;
    colour.BackgroundColor = 0xFF000000u | bg;
    return colour;
}

// "823 B", "45.3 KB", "4.2 MB": as Far counts them, 1024 to the next.
std::wstring size_text(uint64_t bytes) {
    if (bytes < 1024) return std::to_wstring(bytes) + L" B";
    uint64_t       tenths = 0;
    const wchar_t* unit = L"";
    uint64_t       one = 1;
    for (const wchar_t* name : {L" KB", L" MB", L" GB", L" TB"}) {
        one *= 1024;
        unit = name;
        tenths = bytes / one * 10 + (bytes % one * 10 + one / 2) / one;
        if (tenths < 10240) break;
    }
    return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10) + unit;
}

// The top row: which of the folder's pictures it is, and the file's name, with
// Far's own sign before it if the file is marked. The
// number is as wide as the last one, so that the name stays where it is. Far
// draws its clock over the right end of that row, which is why the row is
// there and not the picture.
void view_title(View& view) {
    std::wstring path;
    if (view.file.empty())
        view_path(view, view.goal, path);
    else
        panel_picture_name(view.pictures[view.goal], path);
    const size_t slash = path.find_last_of(L'\\');
    const std::wstring number = std::to_wstring(view.goal + 1);
    const std::wstring count = std::to_wstring(view.pictures.size());
    view.marked = view.found.empty() && is_marked(view.pictures[view.goal]);
    view.title = L" " + std::wstring(count.size() - number.size(), L' ') + number + L"/" + count + (view.marked ? L" \x221A " : L"   ") +
                 (slash == std::wstring::npos ? path : path.substr(slash + 1));
    const size_t width = static_cast<size_t>(view.cols);
    if (view.title.size() < width) view.title.append(width - view.title.size(), L' ');
    view.title.resize(width);

    // The second row, under the name: the file's size in a field of its own
    // width, so that what the terminal writes after it stays where it is too.
    constexpr size_t kSizeField = 12;
    const size_t     name_col = 1 + count.size() * 2 + 1 + 3;
    view.info = std::wstring(name_col, L' ') + size_text(view.found.empty() ? panel_item_size(view.pictures[view.goal]) : file_size(path));
    view.info_col = static_cast<int>(name_col + kSizeField);
    if (view.info.size() < width) view.info.append(width - view.info.size(), L' ');
    view.info.resize(width);
}

// Puts both rows on the screen.
void view_title_show(HANDLE dlg, View& view) {
    g_far.SendDlgMessage(dlg, DM_SETTEXTPTR, kViewTitle, const_cast<wchar_t*>(view.title.c_str()));
    g_far.SendDlgMessage(dlg, DM_SETTEXTPTR, kViewInfo, const_cast<wchar_t*>(view.info.c_str()));
}

// The line about the picture goes with the one that is shown: none while the
// title is on another, which is yet to be taken out of its archive.
void view_send_info(const View& view) {
    if (view.goal == view.at && view.info_col < view.cols)
        send(L"info;" + std::to_wstring(view.info_col) + L";1");
    else
        send(L"info");
}

// Tells the terminal of the picture `at`, if it can be shown without Far's help.
void view_send_ahead(const View& view, size_t at) {
    if (at >= view.pictures.size()) return;
    std::wstring path;
    if (view.file.empty()) {
        if (!view_path(view, at, path)) return;
    } else if (const std::wstring* kept = kept_copy(view.pictures[at])) {
        path = *kept;
    } else {
        return;
    }
    send(L"ahead;" + path);
}

// Asks the terminal for the picture, under the two rows of text.
void view_send(const View& view) {
    std::wstring path = view.file;
    if (path.empty() && !view_path(view, view.at, path)) return;
    g_shown = L"img;0;" + std::to_wstring(kViewTop) + L';' + std::to_wstring(view.cols) + L';' + std::to_wstring(view.rows - kViewTop) + L';' + path;
    send(g_shown);
    if (g_back != 0) send(L"back;" + std::to_wstring(g_back)); // said anew of every picture
    view_send_info(view);
    view_send_ahead(view, view.back ? view.at - 1 : view.at + 1); // the way the keys went comes first
    view_send_ahead(view, view.back ? view.at + 1 : view.at - 1);
}

// A picture that Far has to take out of an archive first takes Far a while. So
// there the keys go over the list of files - the title says which one, as fast
// as the key repeats - and the picture is asked for when they have been still
// for g_pause_ms. A press after such a pause has its picture at once.

View* g_view = nullptr;  // the open one
bool  g_modified = false; // the last key pressed had Shift, Ctrl or Alt with it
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
    if (const std::wstring* kept = kept_copy(view.pictures[view.goal])) { // been here before: nothing to wait for
        stop_still_timer(view);
        view.at = view.goal;
        view.file = *kept;
        view_send(view);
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
    view.back = at < view.goal;
    view.goal = at;
    view_title(view);
    view_title_show(dlg, view);
    if (!files) {
        view_send_info(view);
        view_step(view, at_once);
        return;
    }
    view.at = at;
    view_send(view);
}

// Ins and Del: the file the title names is marked, or no longer. The panel is
// told when the view is left for good (end_visit).
void view_mark(HANDLE dlg, View& view, bool marked) {
    if (!view.found.empty() || view.marked == marked) return; // the results of Find File have no marks
    g_marks[view.pictures[view.goal]] = marked;
    view_title(view);
    view_title_show(dlg, view);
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
    case VK_INSERT: view_mark(dlg, view, true); break;
    case VK_DELETE: view_mark(dlg, view, false); break;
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
        const unsigned text = param1 == kViewTitle && view && view->marked ? 14 : 7; // yellow, as marked files are in the panel
        for (size_t i = 0; i < colours->ColorsCount; ++i) colours->Colors[i] = console_colour(text, 0);
        return TRUE;
    }
    case DN_CLOSE:
        // Said before the dialog goes: Far draws what is under it, its viewer, at once.
        if (view && (!view->file.empty() || !view->found.empty())) send(view->next >= 0 ? L"leave;next" : L"leave");
        break;
    case DN_RESIZECONSOLE: {
        if (!view) break;
        COORD size = *static_cast<COORD*>(param2);
        if (size.X < 4 || size.Y <= kViewTop) break;
        view->cols = size.X;
        view->rows = size.Y;
        view_title(*view);
        g_far.SendDlgMessage(dlg, DM_ENABLEREDRAW, FALSE, nullptr);
        COORD      origin{0, 0};
        SMALL_RECT picture{0, kViewTop, static_cast<SHORT>(size.X - 1), static_cast<SHORT>(size.Y - 1)};
        SMALL_RECT title{0, 0, static_cast<SHORT>(size.X - 1), 0};
        SMALL_RECT about{0, 1, static_cast<SHORT>(size.X - 1), 1};
        g_far.SendDlgMessage(dlg, DM_RESIZEDIALOG, 0, &size);
        g_far.SendDlgMessage(dlg, DM_MOVEDIALOG, TRUE, &origin);
        g_far.SendDlgMessage(dlg, DM_SETITEMPOSITION, kViewPicture, &picture);
        g_far.SendDlgMessage(dlg, DM_SETITEMPOSITION, kViewTitle, &title);
        g_far.SendDlgMessage(dlg, DM_SETITEMPOSITION, kViewInfo, &about);
        view_title_show(dlg, *view);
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

// Opens the view, whose pictures are known, and returns when it is closed.
bool run_view(View& view) {
    SMALL_RECT screen{};
    if (!g_far.AdvControl(&kPluginGuid, ACTL_GETFARRECT, 0, &screen)) return false;
    view.cols = screen.Right - screen.Left + 1;
    view.rows = screen.Bottom - screen.Top + 1;
    if (view.cols < 4 || view.rows <= kViewTop) return false;
    view_title(view);

    FarDialogItem items[3]{};
    items[kViewPicture].Type = DI_USERCONTROL; // draws nothing; it is what has the keyboard
    items[kViewPicture].Y1 = kViewTop;
    items[kViewPicture].X2 = view.cols - 1;
    items[kViewPicture].Y2 = view.rows - 1;
    items[kViewPicture].Flags = DIF_FOCUS;
    items[kViewTitle].Type = DI_TEXT;
    items[kViewTitle].X2 = view.cols - 1;
    items[kViewTitle].Data = view.title.c_str();
    items[kViewInfo].Type = DI_TEXT;
    items[kViewInfo].X2 = view.cols - 1;
    items[kViewInfo].Y1 = items[kViewInfo].Y2 = 1;
    items[kViewInfo].Data = view.info.c_str();
    const HANDLE dlg = g_far.DialogInit(&kPluginGuid, &kViewDialogGuid, 0, 0, view.cols - 1, view.rows - 1, nullptr, items, 3,
                                        0, FDLG_NODRAWSHADOW, view_proc, &view);
    if (dlg == INVALID_HANDLE_VALUE) return false;

    // The terminal is told first that the screen is Far's own (no history under
    // it, the wheel goes to Far), then which picture.
    if (g_scroll != 0) {
        send(L"scroll;0");
        g_scroll = 0;
    }
    view_send(view);
    view.dlg = dlg;
    if (!view.file.empty()) view_step(view); // keys pressed on the way here
    g_viewing = true;
    g_view = &view;
    g_far.DialogRun(dlg);
    g_view = nullptr;
    g_viewing = false;
    stop_still_timer(view);
    g_far.DialogFree(dlg);
    return true;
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
    } else {
        forget_visit(); // one that did not come to its end
    }
    View view;
    if (borrowed)
        view.file = keep_copy(info.CurrentItem, *borrowed);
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

    if (!run_view(view)) return;

    if (borrowed) {
        // Far's viewer is behind the view, or about to be, and has to go too;
        // the terminal keeps the window as it is over all of that (DN_CLOSE).
        g_shown.clear(); // the terminal takes it away by itself
        g_borrowed = Borrowed::Closing;
        g_borrowed_next = view.next;
        g_borrowed_cursor = view.pictures[view.goal];
        g_borrowed_found = nullptr;
        g_stepping = view.next >= 0;
        g_stepping_since = GetTickCount64();
        g_step_item = view.next >= 0 ? static_cast<size_t>(view.next) : 0;
        g_ahead = 0;
        evaluate_later();
        return;
    }

    end_visit(view.pictures[view.at]); // the cursor is left on the picture last looked at
    evaluate(); // takes the picture away, or puts back the Quick View panel's
}

// --- The results of Find File ---
//
// F3 there makes Far open its viewer, over the dialog. The view opens when that
// viewer reports the file, as for a picture in an archive (below), and closes it
// after itself. What is found has no place in a panel: the names are read from
// the dialog's list, which has a row for each folder, ending in a backslash, and
// under it a row for each file, the name in the last column.

constexpr intptr_t kFoundList = 1; // the list among the dialog's items

// The dialog with the results, if it is what is on top, or right under Far's
// viewer there; nullptr if not.
HANDLE found_dialog() {
    WindowInfo window{};
    window.StructSize = sizeof(window);
    window.Pos = -1;
    if (!g_far.AdvControl(&kPluginGuid, ACTL_GETWINDOWINFO, 0, &window)) return nullptr;
    if (window.Type == WTYPE_VIEWER && window.Pos > 0) {
        const intptr_t under = window.Pos - 1;
        window = WindowInfo{};
        window.StructSize = sizeof(window);
        window.Pos = under;
        if (!g_far.AdvControl(&kPluginGuid, ACTL_GETWINDOWINFO, 0, &window)) return nullptr;
    }
    if (window.Type != WTYPE_DIALOG) return nullptr;
    const HANDLE dlg = reinterpret_cast<HANDLE>(window.Id);
    DialogInfo   info{};
    info.StructSize = sizeof(info);
    if (!g_far.SendDlgMessage(dlg, DM_GETDIALOGINFO, 0, &info) || !IsEqualGUID(info.Id, kFoundDialogGuid)) return nullptr;
    return dlg;
}

// Far's viewer is opening on `path` over the results in `dlg`: shows the picture instead.
void show_found(HANDLE dlg, const std::wstring& path) {
    FarListInfo list{};
    list.StructSize = sizeof(list);
    if (!g_far.SendDlgMessage(dlg, DM_LISTINFO, kFoundList, &list) || list.SelectPos < 0) return;
    const size_t current = static_cast<size_t>(list.SelectPos);

    View         view;
    std::wstring dir;
    bool         listed = false;
    for (size_t i = 0; i < list.ItemsNumber; ++i) {
        FarListGetItem get{};
        get.StructSize = sizeof(get);
        get.ItemIndex = static_cast<intptr_t>(i);
        if (!g_far.SendDlgMessage(dlg, DM_LISTGETITEM, kFoundList, &get) || !get.Item.Text || (get.Item.Flags & LIF_SEPARATOR)) continue;
        const std::wstring text = get.Item.Text;
        if (text.empty()) continue;
        if (text.back() == L'\\') {
            dir = text;
            continue;
        }
        if (!is_image_name(text)) continue;
        const size_t       column = text.find_last_of(L"\x2502|"); // without columns there is one space before the name
        const std::wstring name = dir + text.substr(column == std::wstring::npos ? 1 : column + 1);
        // One in an archive has a second colon, after the archive's name; only Far can take it out.
        if (name.size() < 4 || name[1] != L':' || name[2] != L'\\' || name.find(L':', 2) != std::wstring::npos || !is_safe_for_osc(name)) continue;
        if (i == current) {
            if (lstrcmpiW(name.c_str(), path.c_str()) != 0) break; // the list is not what it is taken for
            view.at = view.pictures.size();
            listed = true;
        }
        view.pictures.push_back(i);
        view.found.push_back(name);
    }
    if (!listed) { // in an archive, say: this one alone
        view.at = 0;
        view.pictures.assign(1, current);
        view.found.assign(1, path);
    }
    view.goal = view.at;
    if (!run_view(view)) return;

    g_shown.clear(); // the terminal takes it away by itself
    g_borrowed = Borrowed::Closing;
    g_borrowed_next = -1;
    g_borrowed_cursor = view.pictures[view.at];
    g_borrowed_found = dlg;
    evaluate_later();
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
    case VK_INSERT: // Far's own Ins would mark the file too, but go on to the next one
    case VK_DELETE:
        if (g_ahead == 0) g_marks[g_step_item] = key.wVirtualKeyCode == VK_INSERT;
        return true;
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
    static intptr_t last = -1;
    const bool      opened = viewer != last; // not another file in a viewer that is open (its + and - keys)
    last = viewer;
    if (g_viewing) return false;
    const HANDLE found = opened && g_borrowed == Borrowed::No && g_view_on && !g_modified ? found_dialog() : nullptr;
    if (g_borrowed != Borrowed::Awaited && !found) return false;
    intptr_t size = g_far.ViewerControl(viewer, VCTL_GETFILENAME, 0, nullptr);
    if (size <= 1) {
        viewer = -1;
        size = g_far.ViewerControl(viewer, VCTL_GETFILENAME, 0, nullptr);
    }
    if (size <= 1) return false;
    std::wstring path(static_cast<size_t>(size), L'\0');
    g_far.ViewerControl(viewer, VCTL_GETFILENAME, size, path.data());
    path.resize(static_cast<size_t>(size) - 1);
    if (found) {
        if (path.size() < 4 || path[1] != L':' || !is_image_name(path) || !is_safe_for_osc(path)) return false;
        show_found(found, path);
        return true;
    }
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
        g_borrowed_found = nullptr;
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
    if (const HANDLE found = g_borrowed_found) { // back in the results: the cursor goes to the picture last looked at
        g_borrowed = Borrowed::No;
        g_borrowed_found = nullptr;
        if (found_dialog() == found) {
            FarListPos there{sizeof(there), static_cast<intptr_t>(g_borrowed_cursor), -1};
            g_far.SendDlgMessage(found, DM_LISTSETCURPOS, kFoundList, &there);
        }
        evaluate();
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
        end_visit(g_borrowed_cursor); // the cursor: on the file the title named last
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
        end_visit(static_cast<size_t>(next));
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

// Called by a macro, with a word that says what for.
HANDLE WINAPI OpenW(const OpenInfo* info) {
    if (info->OpenFrom != OPEN_LUAMACRO && info->OpenFrom != OPEN_FROMMACRO) return nullptr;
    const auto* call = reinterpret_cast<const OpenMacroInfo*>(info->Data);
    if (!g_enabled || !call || call->Count < 1 || call->Values[0].Type != FMVT_STRING || wcscmp(call->Values[0].String, L"front") != 0)
        return nullptr;
    wchar_t     code[64];
    const DWORD length = GetEnvironmentVariableW(L"FARTERM_TAB", code, 64);
    if (length == 0 || length >= 64) return nullptr; // a farterm that does not know the word yet
    send(std::wstring(L"front;") + code);
    return INVALID_HANDLE_VALUE; // "true" for the macro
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
    constexpr DWORD kModifiers = SHIFT_PRESSED | LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED | LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED;
    if (rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown)
        g_modified = (rec.Event.KeyEvent.dwControlKeyState & kModifiers) != 0;
    else if (rec.EventType == MOUSE_EVENT && rec.Event.MouseEvent.dwEventFlags != MOUSE_MOVED)
        g_modified = false; // a click on the [ View ] button of Find File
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
        if (file_panel(info)) {
            g_borrowed = Borrowed::No;
            end_visit(info.CurrentItem);
        }
    }
    if (g_enabled && g_view_on && !g_viewing && g_borrowed == Borrowed::No && rec.EventType == KEY_EVENT &&
        rec.Event.KeyEvent.bKeyDown && rec.Event.KeyEvent.wVirtualKeyCode == VK_F3 &&
        !(rec.Event.KeyEvent.dwControlKeyState & kModifiers) && borrowed_picture_under_cursor(g_borrowed_name)) {
        g_borrowed = Borrowed::Awaited;
        forget_visit();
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
    if (!g_kept_dir.empty()) remove_kept_dir(g_kept_dir);
}
