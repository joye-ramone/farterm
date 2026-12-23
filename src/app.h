// What the parts of the window share: the state of the application (App), of a
// tab (Session), and the functions one part calls in another. Each function is
// described where it is defined.

#pragma once

#include "config.h"
#include "conpty.h"
#include "environment.h"
#include "image.h"
#include "renderer.h"
#include "resource.h"
#include "terminal.h"
#include "zoom.h"

#include <ghupdate/update.h>

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

inline constexpr UINT  kMsgPtyData = WM_APP + 1;      // lParam = session id
inline constexpr UINT  kMsgChildExit = WM_APP + 2;    // lParam = session id
inline constexpr UINT  kMsgImageDecoded = WM_APP + 3; // lParam = DecodedImage*
inline constexpr UINT  kMsgOutputEnd = WM_APP + 5;    // lParam = session id: the program has ended and all it wrote is here
inline constexpr UINT  kMsgKeepKeyboard = WM_APP + 4; // the focus left the window: is it still the one in front?
inline constexpr UINT  kMsgUpdate = WM_APP + 6;       // a check for updates or an installation is done
inline constexpr UINT_PTR kSettleTimer = 1;
inline constexpr UINT_PTR kBlinkTimer = 2;
inline constexpr UINT_PTR kConsoleAdoptTimer = 3; // a new tab's console window is looked for
inline constexpr UINT_PTR kConsoleChildTimer = 4; // a program has a window of its own in a console window
inline constexpr UINT_PTR kFontSaveTimer = 5;     // the wheel has come to rest: the size goes into the settings
inline constexpr UINT_PTR kUpdateTimer = 6;       // a daily check may be due
inline constexpr UINT_PTR kPreviewTimer = 7;      // the taskbar's previews are out of date
inline constexpr UINT     kFontSaveMs = 1000;
inline constexpr UINT     kSettleTickMs = 20;
inline constexpr ULONGLONG kSettleQuietMs = 60;  // output must be quiet this long before the image is pinned
inline constexpr ULONGLONG kSettleMaxMs = 300;   // ...but never wait longer than this
inline constexpr ULONGLONG kLeaveQuietMs = 60;   // a picture that is leaving goes when output has been quiet this long
inline constexpr ULONGLONG kLeaveMaxMs = 500;    // ...and no later than this
inline constexpr ULONGLONG kNextMaxMs = 1000;    // ...or this, when another picture is on its way
inline constexpr int   kWheelLines = 3;
inline constexpr float kMinFontPt = 6.0f;
inline constexpr float kMaxFontPt = 72.0f;
inline constexpr size_t kMaxPasteChars = 1 << 20;

// What a cell looked like when the image over it was pinned.
struct CellSig {
    uint32_t ch;
    uint32_t fg;
    uint32_t bg;
    bool operator==(const CellSig&) const = default;
};

// A picture that may be asked for next (OSC 9999;ahead), decoded while the one
// on the screen is looked at; or the one that was on the screen before it.
struct AheadPicture {
    std::wstring                  path;
    bool                          wanted = false; // named since the last `img`: the others go before anything new is decoded
    bool                          failed = false;
    uint64_t                      decode_id = 0;  // of its decode, while that runs...
    SIZE                          box{};          // ...and the box that is for
    std::unique_ptr<DecodedImage> image;
};

// The one image overlay (see ImageCommand in terminal.h).
//
// The image is anchored to screen cells, not to text, so something has to
// decide when it is stale. Rule: once the screen has settled after the request,
// remember what is under the image; from then on the image shows only on cells
// that still hold exactly that. A dialog drawn over the panel, Ctrl+O, a viewer
// opened on top: the application just draws, and its cells show through. When
// it restores the old cells, the image is back. No cooperation needed.
//
// One change is not "something else": the shadow Far lays beside a dialog. It
// keeps the character and darkens the colours by a fixed rule, so it can be
// told apart from any other drawing; there the image stays, darkened too.
//
// "Settled" is a pause in output, because the inbox ConPTY delivers an unknown
// OSC a frame ahead of the text that was written before it.
struct Overlay {
    bool         active = false;
    uint64_t     id = 0; // one per request
    int          col = 0;
    int          row = 0;
    int          cols = 0;
    int          rows = 0;
    std::wstring path;

    bool                 pinned = false;
    ULONGLONG            requested_at = 0;
    // Told to leave (OSC 9999;leave): the program is about to change the whole
    // screen more than once - Far closing its viewer under the picture view, and
    // maybe opening the next file - and none of that is to be seen. The window
    // is held as it is (nothing is painted) until the screen is at rest, and
    // then the picture goes; or, if a new picture is named in the meantime,
    // until that one's screen is at rest, and it takes the old one's place.
    bool                 leaving = false;
    bool                 next_follows = false; // another picture was announced: a quiet moment is not yet rest
    bool                 held = false;
    ULONGLONG            leaving_since = 0;
    std::vector<CellSig> under; // cols * rows, valid once pinned
    std::vector<uint8_t> mask;  // scratch for painting

    std::unique_ptr<DecodedImage> image; // null until the first decode arrives
    uint64_t                      image_for = 0; // the request (id) it was decoded for: not this one while the next picture loads
    uint64_t                      place_since = 0; // the first request for these very cells
    uint64_t                      pixels_id = 0;
    int                           decode_cell_w = 0; // cell size the last decode was asked for
    int                           decode_cell_h = 0;

    PictureView view;           // how close it is looked at, and where (zoom.h)
    int         back = kBackCells; // what shows where it is transparent: said after each picture, or it is the cells
    bool        detail = false; // decoded for looking closer: as many of its own pixels as are allowed
    int         info_col = -1;  // where the line about the picture starts (OSC 9999;info); -1: there is none
    int         info_row = -1;
    std::wstring info;          // scratch for painting

    std::vector<AheadPicture> ahead;
};

// One tab: a child process on its own pseudoconsole, and everything that belongs to it.
struct Session {
    uint64_t     id = 0; // tag of this session's window messages
    std::wstring name;   // profile it was opened from: the tab's label until the program sets a title
    bool         ended = false; // its program has ended, and what it wrote is kept (--keep)
    bool         empty = false; // no program: the window is open, but nothing has been picked yet
    std::wstring command; // what it runs...
    std::wstring dir;     // ...and the folder that was started in, if one was given
    std::wstring custom_name; // the name the user gave the tab; goes before its title
    HICON        icon_big = nullptr;   // the icon of the program it was started with, if it has one
    HICON        icon_small = nullptr;
    Terminal    term;
    ConPty      pty;
    std::string io_buf;
    int         mouse_row = -1;
    int         mouse_col = -1;

    Overlay   overlay;
    bool      decoding = false;     // one decode in flight at most...
    bool      decode_again = false; // ...and at most one more queued behind it
    uint64_t  decode_id = 0;        // id of the decode in flight
    uint64_t  decode_for = 0;       // overlay request that decode was started for
    uint64_t  ahead_id = 0;         // id of the decode of a picture ahead, one at a time too; 0 = none
    ULONGLONG last_output_at = 0;

    HWND              console = nullptr; // the window GetConsoleWindow() gives the tab's programs, taken into farterm's
    int               console_tries = 0; // ...looked for this many times so far
    std::vector<RECT> console_rects;     // what programs have put in it: the window's region

    HWND preview = nullptr;     // stands for the tab in the taskbar's previews (previews.cpp)
    bool preview_seen = false;  // Windows has a picture of the tab from us...
    bool preview_stale = false; // ...that is no longer what the tab looks like

    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        if (icon_big) DestroyIcon(icon_big);
        if (icon_small) DestroyIcon(icon_small);
    }
};

// Text selected with the mouse, in cells of the window as it is scrolled now.
// The selection is dropped as soon as one of its rows changes.
struct Selection {
    bool active = false;   // something is selected
    bool dragging = false; // the button is still down
    int  anchor_row = 0;
    int  anchor_col = 0;
    int  row = 0;
    int  col = 0;
};

// Opt-in timing log: set FARTERM_PERF to a file path and a summary is written
// there when the window closes. Costs nothing when the variable is not set.
struct Perf {
    bool         on = false;
    std::wstring path;
    double       ticks_per_ms = 1.0;
    int64_t      key_at = 0;    // a key-down is waiting for the application's answer
    int64_t      output_at = 0; // ...and this is when the first output after it arrived
    std::vector<float> draw_ms, present_ms, rows_painted;
    std::vector<float> key_to_output_ms, output_to_frame_ms, key_to_frame_ms;

    static int64_t now() {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }
    double ms_since(int64_t t) const { return static_cast<double>(now() - t) / ticks_per_ms; }

    void init() {
        wchar_t     buf[MAX_PATH];
        const DWORD n = GetEnvironmentVariableW(L"FARTERM_PERF", buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return;
        path.assign(buf, n);
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        ticks_per_ms = static_cast<double>(f.QuadPart) / 1000.0;
        on = true;
    }

    static void line(FILE* f, const char* name, std::vector<float>& v) {
        if (v.empty()) {
            std::fprintf(f, "%-22s n=0\n", name);
            return;
        }
        std::sort(v.begin(), v.end());
        double sum = 0;
        for (const float x : v) sum += x;
        const auto at = [&](double q) { return v[static_cast<size_t>(q * static_cast<double>(v.size() - 1))]; };
        std::fprintf(f, "%-22s n=%-6zu avg=%8.3f  p50=%8.3f  p95=%8.3f  max=%8.3f\n", name, v.size(),
                     sum / static_cast<double>(v.size()), at(0.5), at(0.95), v.back());
    }

    void write() {
        if (!on) return;
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"w") != 0 || !f) return;
        std::fprintf(f, "milliseconds, except rows_painted\n");
        line(f, "draw_ms", draw_ms);
        line(f, "present_ms", present_ms);
        line(f, "rows_painted", rows_painted);
        line(f, "key_to_output_ms", key_to_output_ms);
        line(f, "output_to_frame_ms", output_to_frame_ms);
        line(f, "key_to_frame_ms", key_to_frame_ms);
        std::fclose(f);
    }
};

// What choosing a popup's entry or button does.
enum class PopupAction {
    None,        // a message that only tells something
    OpenProfile, // the menu of "+": a profile is opened as a tab, the entries after those are kMenuExtras
    Keys,        // the list of keys
    Font,        // the list of fonts: the window shows the one the keyboard is on
    Paste,       // the first button pastes App::paste_text
    SaveProfile, // the first button saves the active tab as a profile, with the name typed
    CloseWindow, // the first button closes the window
    UpdateCheck, // the first button has farterm look for a new version once a day, the second has it not do so
    UpdateWait,  // GitHub is being asked, or the new version downloaded: the answer takes this message's place
    UpdateOffer, // the first button installs the new version, or opens its page
};

// What is being typed into the title bar, if anything. While it is, the
// keyboard belongs to the bar and nothing reaches the application.
enum class Entry { None, Rename, Find };

struct App {
    HWND     hwnd = nullptr;
    Config   cfg;
    Renderer renderer;

    std::vector<std::unique_ptr<Session>> tabs;
    int          active = 0;
    uint64_t     next_session_id = 1;
    std::vector<HANDLE> ending; // threads that end tabs already gone from the window (end_session)
    Environment  environment;   // what Windows gave new programs when it was last looked at
    std::wstring started_with; // the command line farterm was started with, if any
    int          default_profile = 0; // in cfg.profiles: what a right-click on "+" opens
    int          last_profile = -1;   // in cfg.profiles: the one last picked in the menu, lit in it; -1 = none
    bool         own_profiles = false; // the ini file has profiles; if not, cfg.profiles is the default command

    bool  box = false;       // --box: a small window for one program - no bar, no tabs, moved by Alt+drag
    bool  keep = false;      // --keep: a tab stays when its program has ended
    bool  has_exit = false;  // the last program has ended...
    DWORD exit_code = 0;     // ...with this, which becomes farterm's own

    bool      ready = false;
    bool      focused = false;
    bool            fullscreen = false; // the whole screen, no frame and no bar (Alt+Shift+Enter)
    WINDOWPLACEMENT windowed{};         // ...and where the window goes back to
    DWORD           windowed_style = 0;
    wchar_t   key_char[512] = {}; // character sent with each key-down, replayed on its key-up
    UINT      swallow_up_vk = 0;  // key-up of a shortcut we handled ourselves
    bool      swallow_rbutton_up = false;
    bool      swallow_lbutton_up = false; // the press went to the scrollbar: so does the release
    int       wheel_accum = 0;
    Selection sel;

    int    tab_first = 0;           // first tab shown when they do not all fit
    BarHit hot;                     // part of the bar under the pointer
    BarHit down;                    // part of the bar being pressed
    bool   tracking_bar = false;    // waiting for the pointer to leave the window buttons
    bool   tracking_client = false; // ...or the rest of the window

    int  drag_tab = -1; // tab being dragged to a new place
    int  drag_from_x = 0;
    bool drag_moved = false;

    bool scroll_hot = false;  // the pointer is on the scrollbar
    bool scroll_drag = false; // the thumb is being dragged...
    int  scroll_grab = 0;     // ...by this point of it, measured from its top

    // The menu or message shown over the grid, if any. While one is, the
    // keyboard and the mouse in the window are its own.
    PopupState  popup;
    PopupAction popup_action = PopupAction::None;

    std::wstring font_family_before; // what the window goes back to when no font is picked from the list
    float        font_pt_before = 0.0f;
    bool         font_unsaved = false; // the wheel has changed the size: kFontSaveTimer writes it down

    std::wstring paste_text;   // what the question before pasting is about...
    uint64_t     paste_to = 0; // ...and the session it is for

    Entry        entry = Entry::None;
    std::wstring entry_text;
    uint64_t     rename_id = 0; // session whose name is being typed
    bool         find_failed = false;
    bool         has_match = false;
    uint64_t     match_row0 = 0; // rows by name: row + Terminal::history_dropped()
    uint64_t     match_row1 = 0;
    int          match_col0 = 0;
    int          match_col1 = 0;

    std::unique_ptr<ghupdate::Updater> updater; // not in a box
    bool      updating = false;     // it is installing, not checking
    bool      update_tried = false; // the last thing it did was an installation
    Notice    notice;               // in the corner of the grid; no text: there is none

    UINT blink_ms = 0;    // half period of the cursor blink; 0 = steady
    bool blink_on = true; // the cursor is in its visible half

    Perf perf;

    std::vector<uint8_t>      damage;     // scratch: rows the terminal reported as changed
    std::vector<uint8_t>      paint_rows; // scratch: rows the current WM_PAINT has to draw
    std::vector<std::wstring> titles;     // scratch: tab bar labels
    std::vector<TabProgress>  progress;   // scratch: tab bar progress lines
    Microsoft::WRL::ComPtr<ITaskbarList3> taskbar; // made when there is something to show on the taskbar button
    UINT       taskbar_message = 0; // the message that says that button is there
    std::vector<HWND> preview_order; // the previews as the taskbar has them
    bool       previews_due = false; // kPreviewTimer runs
    TabProfile new_profile;         // being saved: what the question about its name is for

    uint64_t next_image_id = 0;
    uint64_t next_decode_id = 0;
    uint64_t next_pixels_id = 0;
};

inline Session& cur(App& app) {
    return *app.tabs[static_cast<size_t>(app.active)];
}

// Nothing has been opened yet: the window holds the empty tab, which the bar
// does not show, and the menu stays up until something is picked from it.
inline bool window_empty(const App& app) {
    return app.tabs.size() == 1 && app.tabs[0]->empty;
}

inline Session* find_session(App& app, uint64_t id) {
    for (const auto& s : app.tabs)
        if (s->id == id) return s.get();
    return nullptr;
}

// window.cpp - invalidation, painting, the grid's size, the frame, the window procedure
void invalidate_all(App& app);
void invalidate_bar(App& app);
void invalidate_scrollbar(App& app);
BarHit bar_hit(App& app, int x, int y);
Renderer::BarLayout bar_layout(App& app);
void show_active_tab(App& app);
int shown_history(const Session& s);
void invalidate_rows(App& app, int first, int end);
void redraw_if_dirty(App& app);
void restart_blink(App& app);
void update_title(App& app);
void update_far_mark(App& app);
void grid_size(App& app, int& cols, int& rows);
SIZE window_size_for_grid(App& app, int cols, int rows);
RECT unseen_frame(HWND hwnd);
HBITMAP tab_picture(App& app, int index);
void layout(App& app);
void change_font(App& app, const std::wstring& family, float pt);
void zoom(App& app, int steps);
void toggle_fullscreen(App& app);
void update_border(App& app);
void set_bar_state(App& app, BarHit hot, BarHit down);
void press_bar_part(App& app, BarHit part);
LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

// conwin.cpp - the window programs get from GetConsoleWindow(), as a part of farterm's
void adopt_console_windows(App& app);
void place_console_windows(App& app);
void track_console_children(App& app);
void release_console_window(Session& s);
void keep_keyboard(App& app);

// input.cpp - keyboard, mouse, selection and clipboard
void sel_range(const Selection& s, int& r0, int& c0, int& r1, int& c1);
void clear_selection(App& app);
void set_clipboard(HWND hwnd, const std::wstring& text);
void copy_selection(App& app, bool keep);
void send_char(App& app, wchar_t ch);
void paste(App& app);
void paste_answered(App& app, bool yes);
void on_key(App& app, UINT msg, WPARAM wp, LPARAM lp);
void forward_button(App& app, int button, bool pressed, LPARAM lp);
bool mouse_selects(App& app, WPARAM wp);
void on_lbutton_down(App& app, WPARAM wp, LPARAM lp, bool double_click);
void on_mouse_move(App& app, LPARAM lp);
void on_lbutton_up(App& app, LPARAM lp);
void on_mouse_wheel(App& app, WPARAM wp, LPARAM lp);
void on_drop(App& app, HDROP drop);

// entry.cpp - typing into the title bar: a tab's name, the text to search for
std::wstring clipboard_line(HWND hwnd);
void end_entry(App& app, bool keep);
void start_rename(App& app, int index);
void start_find(App& app);
void entry_char(App& app, wchar_t ch);
void entry_key(App& app, UINT vk, bool ctrl, bool shift, const wchar_t* chars, int count);

// popup.cpp - farterm's own menu and messages
void show_menu(App& app, PopupState menu, PopupAction action);
void show_message(App& app, const std::wstring& title, const std::wstring& text, std::vector<std::wstring> buttons,
                  bool error, PopupAction action);
void show_start_error(App& app, const std::wstring& command);
void toggle_keys(App& app);
void show_font_menu(App& app);
void popup_wheel(App& app, int notches, bool ctrl);
void close_popup(App& app);
void popup_key(App& app, UINT vk, bool ctrl, bool shift, const wchar_t* chars, int char_count);
void popup_char(App& app, wchar_t ch);
void popup_mouse(App& app, UINT msg, WPARAM wp, LPARAM lp);
void popup_pointer_left(App& app);

// settings.cpp - the settings file while farterm runs
void apply_environment(App& app);
void open_settings(App& app);
void reload_settings(App& app);
void keep_font(App& app);
void keep_font_size(App& app);
void ask_profile_name(App& app);
bool check_profile_name(App& app);
void save_tab_profile(App& app, const std::wstring& name);

// updates.cpp - newer versions of farterm
void start_updates(App& app);
void update_check_answered(App& app, bool yes);
void check_for_updates(App& app);
void on_update(App& app);
void on_update_timer(App& app);
void update_accepted(App& app, bool from_notice);
void update_notice_clicked(App& app);

// notice.cpp - the line in the corner that waits to be clicked
void show_notice(App& app, const std::wstring& text, const std::wstring& button, bool error);
void set_notice_state(App& app, NoticePart hot, NoticePart pressed);
bool notice_mouse(App& app, UINT msg, LPARAM lp);

// overlay.cpp - the picture over the cells
void clear_overlay(App& app, Session& s);
void request_decode(App& app, Session& s);
void apply_image_command(App& app, Session& s, const ImageCommand& cmd);
bool settle_overlay(App& app, Session& s);
void on_image_decoded(App& app, std::unique_ptr<DecodedImage> result);
bool overlay_view(Session& s, OverlayView& view, const uint32_t* palette);

// tabs.cpp - tabs, the taskbar icon and progress
const TabProfile* find_profile(const Config& cfg, const std::wstring& name);
void set_profiles(App& app);
TabProfile active_tab_profile(App& app);
std::wstring tab_label(const Session& s);
void move_tab(App& app, int from, int to);
ITaskbarList3* taskbar_list(App& app);
HICON own_icon(int cx, int cy);
void update_icon(App& app);
void update_progress(App& app);
bool open_tab(App& app, const std::wstring& command, const std::wstring& name, const std::wstring& dir = std::wstring(),
              const Environment& changes = Environment());
bool open_empty_tab(App& app);
bool open_profile(App& app, int index);
void choose_profile_menu(App& app, int index);
void show_profile_menu(App& app, bool centred);
void switch_tab(App& app, int index);
void end_session(App& app, std::unique_ptr<Session> s);
void close_tab(App& app, int index);

// previews.cpp - a preview of every tab on the taskbar
void update_previews(App& app, bool anew = false);
void remove_preview(App& app, Session& s);
void name_preview(Session& s);
void stale_previews(App& app, Session* only = nullptr);
void on_preview_timer(App& app);
