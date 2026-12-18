#pragma once

#include "terminal.h"

#include <string>
#include <vector>

// A kind of tab: a name and the command line it runs.
struct TabProfile {
    std::wstring name;
    std::wstring command;
};

// Settings read from farterm.ini (see farterm.example.ini for every key).
struct Config {
    std::wstring    font_family;           // empty = built-in list (Cascadia Mono, Consolas, Courier New)
    float           font_pt = 12.0f;
    int             cols = 120;            // initial window size, in cells
    int             rows = 30;
    TerminalOptions term;                  // colours and history size
    bool            cursor_blink = true;
    int             cursor_blink_ms = 0;   // half period; 0 = the system caret rate
    bool            copy_on_select = false;
    bool            confirm_close = false; // ask before closing a window with several tabs
    std::wstring    command;               // what a tab runs; empty = %COMSPEC%
    bool            far_view = true;       // [far] view: F3 on a picture in Far shows it (the plugin does)
    int             far_view_pause = 200;  // [far] view_pause: in an archive, how long the keys rest before the picture is taken out, ms

    std::vector<TabProfile>   profiles;    // [profiles], in file order
    std::vector<std::wstring> open;        // [tabs] open: profiles opened at start
    std::wstring              new_tab;     // [tabs] new: profile that "+" opens
};

// Reads the file named by %FARTERM_CONFIG%, or else farterm.ini next to the
// executable. A missing file, an unknown key or a bad value just leaves the default.
Config load_config();
