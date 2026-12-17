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
// It also tells the terminal what its history is to Far at the moment:
//
//     OSC 9999 ; scroll ; 0 ST    Far's own screen fills the window (panels, editor, a dialog)
//     OSC 9999 ; scroll ; 1 ST    the panels are off: the screen is the end of the output
//
// With 0 the terminal shows no history and no scrollbar; with 1 the wheel and
// Shift+PgUp scroll the history instead of going to Far. The same word tells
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

// {FB6B119A-37A3-4808-99C0-F2717334C0AF}
DEFINE_GUID(kPluginGuid, 0xfb6b119a, 0x37a3, 0x4808, 0x99, 0xc0, 0xf2, 0x71, 0x73, 0x34, 0xc0, 0xaf);

namespace {

PluginStartupInfo g_far{};
bool              g_enabled = false; // running inside farterm
bool              g_queued = false;  // an evaluation is waiting in Far's queue
bool              g_force = false;   // send even if nothing seems to have changed
std::wstring      g_shown;           // the request the terminal has now; empty = no image
int               g_scroll = -1;     // what the terminal was told about its history; -1 = nothing yet
int               g_clock = 0;       // ...and about the cells of Far's clock
int               g_keybar = 0;      // ...and the rows of its key bar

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

} // namespace

void WINAPI GetGlobalInfoW(GlobalInfo* info) {
    info->StructSize = sizeof(GlobalInfo);
    info->MinFarVersion = FARMANAGERVERSION;
    info->Version = MAKEFARVERSION(FARTERM_VERSION_MAJOR, FARTERM_VERSION_MINOR, FARTERM_VERSION_PATCH, FARTERM_VERSION_BUILD, VS_RELEASE);
    info->Guid = kPluginGuid;
    info->Title = L"farterm";
    info->Description = L"For Far in the farterm terminal: pictures in Quick View; history and the colours of the output when the panels are off";
    info->Author = L"farterm";
}

void WINAPI SetStartupInfoW(const PluginStartupInfo* info) {
    g_far = *info;
    wchar_t value[8];
    g_enabled = GetEnvironmentVariableW(L"FARTERM", value, 8) > 0;
    evaluate_later(); // the first word about the history, once Far is up
}

void WINAPI GetPluginInfoW(PluginInfo* info) {
    info->StructSize = sizeof(PluginInfo);
    info->Flags = PF_PRELOAD; // no menu entry: it has to be loaded to see the events
}

// A file was loaded into a viewer, or a viewer went away.
intptr_t WINAPI ProcessViewerEventW(const ProcessViewerEventInfo* info) {
    if (info->Event == VE_READ) g_force = true; // same name, maybe new contents
    if (info->Event == VE_READ || info->Event == VE_CLOSE) evaluate_later();
    return 0;
}

// Panels can also change without any viewer event: swapped, resized, hidden.
// Those all start with input, so look again after each key, click or resize.
intptr_t WINAPI ProcessConsoleInputW(ProcessConsoleInputInfo* info) {
    const INPUT_RECORD& rec = info->Rec;
    if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) {
        g_force = true; // the terminal drops its image when the grid changes
        evaluate_later();
    } else if ((rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown) ||
               (rec.EventType == MOUSE_EVENT && rec.Event.MouseEvent.dwEventFlags != MOUSE_MOVED)) {
        evaluate_later();
    }
    return 0; // never consumes input
}

intptr_t WINAPI ProcessSynchroEventW(const ProcessSynchroEventInfo* info) {
    if (info->Event == SE_COMMONSYNCHRO) {
        g_queued = false;
        evaluate();
    }
    return 0;
}

void WINAPI ExitFARW(const ExitInfo*) {
    if (g_enabled && !g_shown.empty()) send(L"clr");
    if (g_enabled && g_scroll >= 0) send(L"scroll"); // takes the word back
}
