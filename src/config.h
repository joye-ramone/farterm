#pragma once

#include "environment.h"
#include "terminal.h"

#include <string>
#include <vector>

// A kind of tab: a name, the command line it runs, the folder it starts in and
// the environment variables it changes.
struct TabProfile {
    std::wstring name;
    std::wstring command;
    std::wstring dir; // [folders]; empty = the folder the active tab is in
    Environment  env{}; // [env name], in file order: a value, or an empty one that takes the variable away
};

// How the cursor looks where the program in the tab has not asked for a bar or
// an underline itself.
enum class CursorLook { Block, Soft, Half, Outline, Underline, Bar };

// How the lines of frames are drawn. Single ones stay single, double ones double.
enum class FrameLines {
    Normal,
    Tight, // the two lines of a double one closer together
    Wide,  // ...further apart
    Bold,  // every line twice as thick
};

// Whether a newer version is looked for once a day. Until the file says so or not, farterm asks.
enum class UpdateCheck { Ask, Yes, No };

// Settings read from farterm.ini (see farterm.example.ini for every key).
struct Config {
    std::wstring    font_family;           // empty = built-in list (Cascadia Mono, Consolas, Courier New)
    float           font_pt = 12.0f;
    int             cols = 120;            // initial window size, in cells
    int             rows = 30;
    bool            maximized = false; // a new window is; cols and rows are what it goes back to
    int             dim = 45;              // how much darker the window is without the keyboard, in percent
    TerminalOptions term;                  // colours and history size
    FrameLines      frame_lines = FrameLines::Normal;
    bool            frame_round = false;   // round corners
    CursorLook      cursor_look = CursorLook::Block;
    bool            cursor_colored = false; // in cursor_color; otherwise in the colour of the text it is on
    uint32_t        cursor_color = 0;
    bool            cursor_blink = true;
    int             cursor_blink_ms = 0;   // half period; 0 = the system caret rate
    bool            copy_on_select = false;
    bool            confirm_paste = true;  // ask before pasting several lines, where each would be run
    bool            confirm_close = false; // ask before closing a window with several tabs
    bool            previews = true;       // [tabs] previews: every tab has one of its own on the taskbar
    std::wstring    command;               // what a tab runs; empty = %COMSPEC%
    bool            far_view = true;       // [far] view: F3 on a picture in Far shows it (the plugin does)
    int             far_view_pause = 200;  // [far] view_pause: in an archive, how long the keys rest before the picture is taken out, ms
    UpdateCheck     update_check = UpdateCheck::Ask; // [update] check

    Environment               env;         // [env]: what every tab changes, before its profile's own
    std::vector<TabProfile>   profiles;    // [profiles], in file order
    std::vector<std::wstring> open;        // [tabs] open: profiles opened at start; none = the menu of them
    std::wstring              new_tab;     // [tabs] new: the profile a right-click on "+" opens
    std::wstring              last_tab;    // [tabs] last: the profile last picked in the menu, lit in it
};

// The file named by %FARTERM_CONFIG%, or else farterm.ini next to the executable.
std::wstring config_path();

// Reads that file. An unknown key or a bad value just leaves the default, and so
// does a missing file; false says that there was none, or that it could not be read.
bool load_config(Config& cfg);

// Text with %NAME% replaced by that environment variable, where there is one.
std::wstring expand_variables(const std::wstring& text);

// Writes a profile into that file, which has to be there: a line at the end of
// [profiles], and one in [folders] if it has a folder. The rest stays as it is.
bool save_profile(const TabProfile& profile);
// The same for the font: its lines in [font] get these values. Without a family only the size.
bool save_font(const std::wstring& family, float pt);
// And for the answer to whether to look for updates.
bool save_update_check(bool yes);
// And for the profile last picked in the menu.
bool save_last_tab(const std::wstring& name);
