# farterm

A small native terminal for Windows, built first of all to run
[Far Manager 3](https://www.farmanager.com/) and, beside it, `cmd` and
PowerShell.

C++20, Win32, Direct2D and DirectWrite for drawing, ConPTY for the console.
One executable of less than 1 MB, statically linked, no installer, no runtime to
install.

## Goal

Far Manager is a console program that draws a full screen of box characters,
uses every key combination there is, and expects the console to answer at once.
The goal is a terminal in which Far looks and behaves as it does in a classic
console window, while adding what that window lacks: tabs, GPU text, true
vector box lines, pictures in Far's Quick View panel.

That sets the priorities:

- **Every key reaches the program.** Keys travel in ConPTY's Win32 Input Mode,
  so the program gets the same key records a real console would give it:
  `Ctrl+Shift+F1`, `AltGr` combinations, key releases, the numeric keypad.
  farterm keeps a handful of `Ctrl+Shift` shortcuts for itself and nothing else.
- **Far's panels are drawn exactly.** Box-drawing and block characters
  (U+2500..U+259F) are drawn as rectangles on the pixel grid rather than taken
  from the font, so lines join at any font size and zoom.
- **It answers fast.** Only the rows that changed are redrawn. On the
  development machine a cursor move in a Far panel reaches the screen about
  1.5 ms after the key (median), of which drawing is about 0.2 ms.
- **Its own look everywhere.** The window has no Win32 caption; the bar with the
  tabs and the window buttons, the menu and the messages are drawn by farterm
  in one flat style.
- **Small.** No frameworks; the third-party code is libvterm, for DDS textures
  a part of DirectXTex and bcdec, for SVG lunasvg, and for updates ghupdate.

It is developed and tested on Windows 11 with the console host that ships with
Windows. Windows 10 before 1809 has no ConPTY and cannot run it.

## What it does

- **Your font.** The font family and size are set in `farterm.ini`, and only
  there: there is no settings window. See [Settings](#settings).
- Tabs, each with its own program: open, close, drag to reorder, rename;
  arrows and the wheel reach tabs that do not fit.
- Tab profiles in an ini file: which programs exist, which open at start, which
  one "+" opens.
- History per tab with a scrollbar, re-wrapped when the window changes width.
- Search through history and screen.
- Mouse selection, copy and paste, dropped files typed as paths.
- Mouse reporting for programs that ask for it (Far does).
- True colour, bold, italic, underline, strike-through, wide characters, colour
  emoji and font fallback.
- Zoom with `Ctrl`+wheel; per-monitor DPI.
- Pictures in Far's Quick View panel (with the plugin in `far/plugin/`).
- Progress of a long job as a line in its tab and on the taskbar button.
- With several tabs, a preview of each on the taskbar: a click brings that tab
  forward, its cross closes it.
- A new tab starts in the folder the active tab's program is in.
- The taskbar icon is the icon of the program in the active tab, with farterm's
  own small one in its corner.

## Building

Requirements: Visual Studio with the "C++ Clang tools for Windows" component
(clang-cl and lld-link), CMake 3.25 or newer, Ninja.

```bat
build.bat
```

`build.bat` takes the newest Visual Studio installed, any edition, and stops with
a message if it or its Clang tools are missing. `build.bat <folder>` builds in
another folder than `build`. The result is `out\farterm.exe`.

The compiler flags are `/W4 /utf-8`, exceptions and RTTI off, static runtime
(`/MT`). The build is expected to stay free of warnings.

The Far plugin is built as well if the Far plugin SDK header `plugin.hpp` is
found. Point the `FARSDK` environment variable at the folder that holds it; the
result is `out\farterm\farterm.dll`.

The version in `farterm.exe`'s Properties comes from git: the newest `v` tag,
plus the number of commits since it (`0.1.0-3-g1a2b3c4`). Nothing is edited for
a release. A build without git, from a source zip, is version 0.0.0: unknown.

### Tests

There are two kinds, both described in [tests/README.md](tests/README.md):

- `farterm_tests.exe`, in the build folder, checks the terminal state - cells,
  history and its re-wrap, search, the reports and picture requests - without a
  window. It is built with farterm and the GitHub build runs it.
- `tests\ui\run.ps1` starts real windows, types into them and checks what a
  selection copies or what the window looks like. It runs on a desktop only.

```bat
build\farterm_tests.exe
powershell -ExecutionPolicy Bypass -File tests\ui\run.ps1
```

### Builds and releases on GitHub

Every push to `main` is built by the workflow in `.github/workflows/build.yml`;
the result can be downloaded from the run as the `farterm-windows-x64`
artifact. Pushing a tag that starts with `v` publishes a release with the same
files as `farterm-windows-x64.zip`, and `farterm.exe` and `fbox.exe` beside it.
If the version in the two programs is not the tag's, the run fails and nothing is
published:

```bat
git tag v0.1.0
git push origin v0.1.0
```

The zip holds `farterm.exe`, `fbox.exe`, `farterm.example.ini`, the plugin folder
`farterm`, the Far patch, this file and the licences. The plugin is compiled
against the Far build named in the workflow (`FAR_SDK_REF`) and needs that
build of Far or a newer one.

## Running

```bat
farterm.exe                 an empty window with a menu of the profiles in farterm.ini
farterm.exe -p far          a tab with the profile "far"
farterm.exe -p far -p cmd   several of them (--profile is the same as -p)
farterm.exe far.exe         one tab running that command line
```

A profile's name that has blanks in it goes in quotes. Everything after the
profiles is a command line, taken as it is.

Pick from the menu with the number before an entry (`1` to `9`, then `0`), with
the arrow keys and `Enter`, or click; `Esc` closes the empty window. There is no menu when `open` in `[tabs]` lists the tabs to start
with, when `command` in `[terminal]` says what to run, or when the file has no
profiles at all: then it is one tab with `%COMSPEC%`.

### A box: one command in a small window

`fbox.exe`, beside `farterm.exe`, runs a command in a small window of its own:
the text and a thin frame, no bar and no tabs. The shell waits for it, and gets
the command's exit code:

```bat
fbox --size 80x20 build.cmd && echo done
fbox --at right,bottom --size 60x15 --keep cmd /c dir
fbox -p ps
```

| Option | |
| --- | --- |
| `--size 80x20` | in cells; `--size 800x400px` is in pixels, frame included |
| `--at 100,200` | where its top left corner goes, in pixels of the screen; or sides of the screen it is on: `left`, `center` or `right`, then `top`, `center` or `bottom`, as in `right,bottom` |
| `--keep` | the window stays when the command has ended, until `Enter` or `Esc` |
| `--top` | it stays over the other windows |

After the options comes `-p` and a profile, or a command line; with neither it is
the default profile. The window goes when the command ends, so `exit` closes a
shell. `Ctrl+Shift+W`, or `Ctrl+C` in the shell that waits, closes it before that;
the exit code then is not 0.

**Alt and the left button**, anywhere in the window, move it; its edges size it.
Copy, paste, search, zoom and the scrollbar are as in a full window. The keys for
tabs, full screen and the list of keys go to the program instead.

`farterm.exe --box` is the same window without the waiting, for a shortcut or a
program that has no console. The options work without `--box` too, for a full
window.

To see what a program really sends, set the environment variable
`FARTERM_DUMP` to a file name before starting farterm: every byte that comes
from the programs in its tabs is appended to that file.

### Settings

All settings are in one ini file; farterm has no settings window. Copy
`farterm.example.ini` to `farterm.ini` next to `farterm.exe`, or point the
`FARTERM_CONFIG` environment variable at a file. Every key is optional.

The menu of the "+" (`Ctrl+Shift+T`) has two entries for the file. **Open
settings** opens it in the program that opens `.ini` files; if there is no file
yet, the example is copied first. **Reload settings** reads it again and puts it
to use at once, in the open tabs too. Only `[window]`'s size and `maximized` and
the tabs to open matter at start alone; what `[far]` says reaches programs started
from then on.

**The font** is the setting that matters most, since the whole window is drawn
with it, the bar included:

```ini
[font]
family = Cascadia Mono
size = 12
```

- `family` is a monospace font installed on the machine. If it is missing or
  the line is left out, farterm takes the first of Cascadia Mono, Consolas,
  Courier New that it finds.
- `size` is in points, 6 to 72. Bold and italic come from the same family.

Neither has to be typed. **Font** in the menu of the "+" lists the monospace
fonts installed; the window takes on each one as the arrow keys go over it, and
`Left` and `Right` change the size. `Enter` or a click picks one and saves both
lines; `Esc` goes back to what was there. `Ctrl`+wheel changes the size at any
time, and it is saved when the wheel comes to rest. (Not in a box: its size is
its own.) The rest of the file stays as it is.

Tab profiles, and the default one:

```ini
[profiles]
far  = "C:\Program Files\Far Manager\Far.exe"
cmd  = cmd.exe
pwsh = pwsh.exe -NoLogo

[tabs]
new  = cmd
```

`new` is the default profile: a right-click on the "+" opens it at once. Left
out, it is the first one. The menu lights the profile picked in it last, so
`Ctrl+Shift+T`, `Enter` opens that one again, in this window and the next:
farterm keeps it as `last` in `[tabs]`. Before anything was picked the menu
lights `new`. `open = far, cmd` opens those two at start instead of showing the
menu.

A profile can have a folder to start in, and `cmd.exe /k` runs a `.cmd` file
before its first prompt; what it sets stays. The developer prompt of Visual
Studio, for one:

```ini
[profiles]
vs  = %comspec% /k "C:\Program Files\Microsoft Visual Studio\18\Professional\Common7\Tools\VsDevCmd.bat"
ps  = powershell.exe -NoLogo

[folders]
vs = C:\work\project
ps = %USERPROFILE%
```

`%NAME%` is an environment variable, in commands and folders. A `.cmd` file given
without a path is looked for in the profile's folder. Without a folder a tab starts
in the one the active tab's program is in, if that is known. Far opens the folders
its panels had last, wherever it is started; a folder on its command
line changes that (`"...\Far.exe" C:\work`).

Environment variables can be set for the tabs of one profile, in a section
`[env name]`, and for every tab in `[env]`:

```ini
[env]
LANG = en_US.UTF-8

[env vs]
PATH = C:\tools;%PATH%
VSCMD_SKIP_SENDTELEMETRY = 1
TEMP =
```

They are made in order, `[env]` first: `%PATH%` is the `PATH` as it is by then,
and a line may use a variable set on a line before it. An empty value takes the
variable away. The profile's command line and folder see them too
(`TOOLS = C:\tools` and then `%TOOLS%\app.exe`). Only the tabs they are for get
them: other tabs, and farterm itself, keep the environment they had. A change in
the file reaches new tabs once the settings are reloaded.

A new tab has the environment variables as they are in Windows now: the folder a
new program added to `PATH` is there without starting farterm again. Open tabs
keep what they have, and so does a variable that farterm itself was started with
another value of.

**Save tab as profile** in the menu of the "+" adds the active tab to the file: the
command line it was started with and the folder it is in, under a name you type.
Far says which folder it is in. `cmd` does not, unless its prompt does; without
that the folder is the one the tab was started in. This prompt looks like the
usual one, and new tabs then open in that folder too:

```ini
cmd = cmd.exe /k prompt $e]9;9;$P$e\$P$G
```

The example file lists every key with its default: window size in cells,
history length, frames and the cursor (below), copy on select, the question
before a paste, the 16 colours, and `confirm_close` in `[tabs]`, which makes
closing a window with several tabs ask first.

A window with several tabs has a preview of each on the taskbar. Windows then
shows the previews when the taskbar button is clicked, instead of bringing the
window forward at once. `previews = 0` in `[tabs]` goes back to one preview, of
the window.

Frames, such as those of Far's panels and dialogs, can be drawn in several ways;
double lines stay double and single ones single. `lines` in `[frames]` is
`normal` (the default), `tight`, `wide` or `bold`, and `corners` is
`square` or `round`. Only the drawing differs: what programs send, and what is
copied, stays the same.

A window opens with the `cols` and `rows` of `[window]`, or maximized with
`maximized = yes`. A box, and a window started with `--size` or `--at`, is as it
was asked for all the same. How a window was left is not remembered.

While another window has the keyboard, farterm is darker, as it is behind a
message. `dim` in `[window]` says how much, in percent; `dim = 0` leaves it as
it is.

The cursor has six looks, `look` in `[cursor]`: `block` (the default), `soft` (a
tint that leaves the text as it is), `half`, `outline`, `underline` and `bar`.
`color` gives it a colour of its own; without one it takes the colour of the
text it is on. A program that asks for a bar or an underline, as some editors
do while text is typed in, gets that. In a window without the keyboard every
look is the same thin gray frame.

### Updates

farterm can look for a new version of itself on GitHub. It asks once whether to
do that every day, as soon as there is a settings file to keep the answer in;
`check = yes` or `no` in `[update]` changes it later. **Check for updates** in the
menu of the "+" looks at any time, whatever the setting.

When the daily check finds a new version, a line in the top right corner says
so. It takes no keys, and the tab goes on beside it; its cross puts it away until
the next day's check. **Update** downloads the new version, compares it with the
checksum GitHub has for it, and puts it in place of `farterm.exe` and, if it is
there, `fbox.exe`; it runs from the next start, and the open windows go on with
the old one. Nothing is installed without that button. The old files stay beside
the new ones as `*.old` until farterm is started again.

- The Far plugin is not updated: copy it from the release's zip.
- Where farterm's folder cannot be written to (below `Program Files`, for example)
  the button opens the release's page instead.
- A check sends nothing but the request itself: GitHub sees the computer's address
  and the name `farterm`. Without a yes to the question, or a click on the menu
  entry, farterm never uses the network itself.
- The programs are not signed. What protects an update is HTTPS and the checksum,
  both GitHub's; they do not help if the GitHub account itself is taken over.

### Keys

Every key goes to the program in the tab, except these:

| Key | What it does |
| --- | --- |
| `Ctrl+Shift+F1` | farterm's version and a list of these keys, and those of the picture view; again, or `Esc`, puts it away |
| `Ctrl+Shift+T` / `Ctrl+Shift+W` | the menu of the "+" (profiles, settings, keys, font, updates) / close tab |
| `Ctrl+Shift+PgDn` / `Ctrl+Shift+PgUp`, `Ctrl+Shift`+wheel down / up | next / previous tab |
| `Ctrl+Shift+R` | name the tab (`Enter` keeps the name, `Esc` does not); it goes before the tab's own title, as in `work: C:\src`; an empty name takes it away |
| `Ctrl+Shift+F` | search: type the text; `Enter` or `F3` goes to the match before, `Shift+Enter` or `Shift+F3` to the one after, `Esc` ends |
| `Ctrl+Shift+C` / `Ctrl+Shift+V` | copy the selection / paste |
| `Shift+PgUp` / `Shift+PgDn` | page through history (not in full-screen programs; in Far, with the panels off) |
| `PgUp` / `PgDn` | the same in Far with the panels off, where Far has no use for them (`PgDn` at the end of the output still goes to Far) |
| `Ctrl`+wheel | text size; it is saved |
| `Alt+Shift+Enter` | full screen and back: the whole screen, no frame, no bar (a search text or a tab's name is typed in a small box at the top right) |

Pasted text is typed into the program, so a shell runs every line of it. Text of
more than one line is therefore shown first, with the question whether to paste
it. There is no question in a full-screen program (one that takes the mouse or
the alternate screen: Far, an editor), nor in one that asks for pasted text as
one block (`CSI ?2004h`; bash does), which gets it as that, without control
characters. `confirm_paste = 0` in `[selection]` turns the question off.

While text is selected, `Enter`, `Ctrl+C` or `Ctrl+Ins` copy it and `Esc` drops
it.

### Mouse

- Dragging selects text when the program has not asked for the mouse;
  `Shift`+drag always does (Far asks for the mouse). A double-click selects a
  word.
- Right-click copies the selection, or pastes if there is none
  (`Shift`+right-click under Far).
- The bar: drag a tab to move it, double-click it to name it, middle-click or
  its cross to close it. The bare part of the bar moves the window; a
  double-click there maximizes it.
- Click the "+" for a menu: the profiles, then the settings, the list of keys,
  the font, the check for updates and saving the tab as a profile. Click an entry, press its number, or use the arrow keys and `Enter`;
  `Esc` or a click elsewhere puts the menu away. `Ctrl+Shift+T` shows the same
  menu in the middle of the window. Right-click the "+" to open the default profile.
- The strip at the right edge is the scrollbar.
- The wheel scrolls the history. A program that asked for the mouse gets the
  wheel itself (Far, vim); a full-screen program that did not (`less`, `man`)
  gets it as arrow keys. In Far with the plugin, the wheel scrolls the history
  while the panels are off (see "History under Far").

### Messages

A message - a program could not be started, or the question before closing -
is drawn in the window, which goes dark and waits for the answer. `Enter`
presses the outlined button; `Tab` and the arrow keys move the outline; `Esc`
stands for the last button; the first letter of a button presses it. Or click.
`Ctrl+C` copies the message's title and text.

## Far Manager

Far runs unmodified. Two optional pieces make it better.

### The Far plugin

`far/plugin/farterm_plugin.cpp` builds `farterm.dll`, the Far plugin. Copy the
folder `out\farterm` (`farterm` in the release zip) into Far's `Plugins`
folder. Before v0.1.2 the plugin was `FarTermQView`: delete that folder from
`Plugins`, Far must not find both. When the Quick View panel
(`Ctrl+Q`) holds an image file, the picture is shown in the panel.

The plugin draws nothing. It tells the terminal which file and which cells:

```
OSC 9999 ; img ; col ; row ; cols ; rows ; path ST
OSC 9999 ; clr ST
```

farterm decodes the file on a worker thread - with WIC, Windows' own codecs, or
for a `.dds` or `.svg` file with a decoder of its own (below) - scaled to the cell rectangle,
and lays it over those cells. It remembers what was under the
picture; wherever the program later draws something else there (a dialog, a
menu, `Ctrl+O`), the picture is cut away, and it returns when the old cells do.
Under the shadow of a Far dialog the picture stays, darkened. The plugin
therefore needs no knowledge of dialogs, and any other program can use the same
sequence.

The plugin is active only when the `FARTERM` environment variable is set, which
farterm does for its children.

### DDS textures

Windows' own DDS codec reads three of the formats such a file can hold (BC1 to
BC3, the old DXT1/3/5), so a file with the name `.dds` never goes to it. farterm
reads it the way Direct3D programs do:

- The file is read by DirectXTex's reader: old headers and the `DX10` one, the
  old formats that have to be widened (24 bits, grey, palettes, 5:6:5 and the
  like), and headers that old tools wrote slightly wrong.
- Block compressed data - BC1 to BC7, with the one and two channel formats
  (ATI1/ATI2), signed ones and BC6H - is decoded by bcdec, the rows of blocks
  shared out over all processors. Everything else is converted by DirectXTex.
- A file that carries smaller copies of itself (mip levels) is decoded from the
  smallest one that still fills the place it is shown at, so a large texture
  costs no more than its size on the screen.
- Alpha is taken as transparency, the colour not yet multiplied by it, unless
  the file says otherwise: the panel, or the black of the full view, shows
  through. One channel is shown grey, two as red and green; light (BC6H and
  the floating point formats) is cut off at 1 and shown as the screen's values.
- Of a cube, an array or a volume the first image is shown.

Not read: ASTC, ETC and PVRTC data in a DDS wrapper, and the Xbox variants.

### SVG drawings

Windows has no codec for SVG, so lunasvg draws a file with the name `.svg`, at
the size it is shown at. A drawing fills the window or the panel, however small
it says it is, and is drawn anew when it is looked at closer (up to 24 million
pixels; closer than that it is smoothed).

- Shapes, gradients, patterns, masks, `<style>` sheets and text are drawn. Text
  uses the fonts in `C:\Windows\Fonts`, and Arial for a font that is not there.
- Not drawn: filters (blur, shadows), HTML in `<foreignObject>`, animation and
  scripts; the `font:` shorthand in styles is passed over (`font-size:` and the
  others are not). Compressed `.svgz` files are not read.
- A picture inside the drawing is shown if it is part of the file. Other files or
  addresses it names are never opened.
- A file with more than a million elements, or one that takes longer than ten
  seconds, is not shown.

### Pictures on F3

With the plugin, `F3` on a picture in a file panel shows it over the whole
window instead of opening Far's viewer on it. The top row has the number of the
picture among the folder's and the file's name (and Far's clock). The second
has the file's size and what the picture is: the format, width × height, bits a
pixel, and the number of pages, frames or mip levels if there are several. The
rest is the picture, the whole of it, never enlarged (but for an SVG drawing,
which fills the window).

| Key | What it does |
| --- | --- |
| `PgDn`, `Space` / `PgUp`, `Backspace` | the next / previous picture of the panel, in the panel's order |
| `Home` / `End` | the first / last one |
| `+` / `-`, the wheel | closer / back; the wheel keeps the point under the pointer in place |
| `/` or `1` | real size: a pixel of the picture is a pixel of the screen; an SVG drawing has the size its file says |
| `*` or `0` | the whole picture again |
| arrows, dragging | move over a picture that is larger than the window |
| `B` | what shows where the picture is transparent: black, white, grey and white squares |
| `Ins` / `Del` | mark the file / take the mark off; no file is deleted |
| `Esc`, `F3`, `Enter`, `F10` | back to the panels, the cursor on the picture last shown |

Any other file, and `F3` with `Shift`, `Ctrl` or `Alt`, is Far's as before. So
are files on a network path. The pictures are the kinds Windows itself can open
(PNG, JPEG, BMP, GIF, TIFF, ICO, and WebP, HEIF, AVIF with their codecs
installed), DDS textures and SVG drawings; of an animation or a file of several pages, the
first picture is shown. A photo that was taken with the camera on its side is
turned upright, as its file says (the EXIF orientation).

A marked file has Far's `√` before its name, and the row is yellow. The panel
gets the marks when the view is closed, and there they are as any others: copy,
move or delete the files with Far's own keys.

In a folder, the pictures before and after the one shown are decoded while it is
looked at, so the next one is there at once. They are kept at the size of the
window, two at most besides the one shown, and go when the view is closed. If a
file is written anew in the meantime, the new picture is shown.

`B` is for pictures with transparent parts, textures above all. The white or
the squares are behind the picture only, so its edges show as well, and the
squares keep their size when the picture is looked at closer. The choice stays
until Far is closed.

**Inside an archive**, or in any other panel whose files are not files on a
drive, the view works the same, with Far's help: `F3` goes to Far, which has the
file taken out and opens its viewer on it, and the view opens on that copy
before the viewer has drawn anything. Closing the view closes the viewer
behind it, and Far removes the copy. The picture before or after is one more
round of this - the plugin moves the cursor and presses `F3` through a macro,
which needs Far's LuaMacro plugin - so a step costs what taking the file out
costs. While Far changes screens underneath, farterm holds the window as it is,
and the pictures follow one another without the panels or the viewer between.
With `PgDn` or `PgUp` held down nothing is taken out: the name and the number at
the top go over the files as fast as the key repeats, and the picture is shown
once the key has rested for 200 ms. A single press shows its picture at once.
The time is `view_pause` under `[far]` in `farterm.ini`, in milliseconds.

The files taken out are kept until the view is closed, so going back to a
picture does not take it out again: up to 500 MB of them, the oldest go first,
in a folder `farterm-kept-...` in `%TEMP%`. One that a killed Far left there is
removed the next time.

**In the results of Find File** (`Alt+F7`) `F3` shows a picture in the same way,
and so does the `View` button. The pictures before and after it are those found,
from all folders, and closing the view goes back to the results, onto the
picture last shown. There are no marks there, and a picture found inside an
archive is shown alone.

With `Shift`, `Ctrl` or `Alt` held, `F3` is Far's alone here too.

The view is a dialog of Far's that fills the screen and is black; the picture
is asked for with the same `img` as in the Quick View panel. Keys and the mouse
become words about the picture, and farterm keeps the state:

```
OSC 9999 ; zoom ; in ST            closer;  "out": back
OSC 9999 ; zoom ; in ; col ; row ST   ...with that cell staying in place
OSC 9999 ; zoom ; fit ST           the whole picture;  "real": pixel for pixel
OSC 9999 ; pan ; dx ; dy ST        over the picture, in cells to the right and down
OSC 9999 ; back ; N ST             behind it: 0 the cells, 1 white, 2 grey and white squares
OSC 9999 ; info ; col ; row ST     farterm writes a line about it from that cell on;  "info": no more
OSC 9999 ; ahead ; path ST         a picture that may be asked for next
OSC 9999 ; leave ST                it goes once the screen is at rest; until then the window stays as it is
OSC 9999 ; leave ; next ST         the same, until the next picture, which is on its way
```

`back` and `info` are about the picture named last and end with it. The line of
`info` has the format, the dimensions and more about the file; it is written
once the picture is there, and only on blank cells. `ahead` follows an
`img` too, for two pictures at most: they are decoded for the same cells once
that one is on the screen, and dropped unless the next `img` names them or is
followed by them again.

After `leave` nothing is painted until output has been quiet for 60 ms, and for
half a second at most; a new `img` in that time takes the old picture's place.
`leave;next` waits for that `img`, whatever the output does, for a second at
most.

Looked at closer, the picture is decoded again with its own pixels (up to 24
million of them; a larger one is scaled down to that), and with no more than
the window needs once it is whole again.

To leave `F3` to Far - or to another plugin, such as PictureView - put this in
`farterm.ini`:

```ini
[far]
view = no
```

### The resize patch

`far/patch/no-console-sync-under-pseudoconsole.patch` is a small change to Far's
source (`far/console.cpp`, `far/console.hpp`, `far/desktop.cpp`): when Far runs
under a pseudoconsole, it no longer tries to bring the console buffer and
window in line after a resize. There is no real console window to adjust in
that case, and the attempt disturbed the redraw after the window changed size.
Apply it to a Far 3 source tree and rebuild Far. Without it Far still works;
resizing is less clean.

### History under Far

Far runs on the same screen as a shell, so the output of a command run from
Far goes into farterm's history like any other. With the plugin installed:

- **Panels up** (or the editor, the viewer, a dialog): the window is Far's own
  screen. No history is shown, there is no scrollbar thumb, and the wheel and
  `Shift+PgUp` go to Far.
- **Panels off** (`Ctrl+O`): the screen is the end of the output and the
  history continues it. The scrollbar is back, and the wheel, `PgUp` / `PgDn`
  and `Shift+PgUp` / `Shift+PgDn` scroll the history. Any other key returns to
  the end and goes to Far, and so does `PgDn` once the end is reached.

The plugin tells the terminal which of the two it is, after every key or click:

```
OSC 9999 ; scroll ; 0 ST    Far's own screen fills the window
OSC 9999 ; scroll ; 1 ST    the panels are off
OSC 9999 ; clock ; N ST     N cells at the right end of the top row are Far's clock
OSC 9999 ; keybar ; N ST    N rows at the bottom are Far's key bar
```

A macro can have the tab of its Far shown, when something has come for it from
another program:
`Plugin.SyncCall("FB6B119A-37A3-4808-99C0-F2717334C0AF", "front")`. The plugin sends

```
OSC 9999 ; front ; CODE ST  show this tab; CODE is the tab's FARTERM_TAB
```

Every tab's programs are given a random `FARTERM_TAB` of their own. Without it the
word does nothing, so a file that is merely printed cannot switch tabs.

While the tab that is shown has a Far in it, farterm's window has the property
`farterm.far` (`GetPropW`). Other programs can tell by it that a Far is in front;
a change is announced as a change of the window's title.

Far draws its clock on the top row of the screen and its key bar (`Ctrl+B`)
on the bottom row. With the history scrolled those rows move down the window;
the clock and the key bar do not, they stay where they are. (Far does not let
a plugin read whether it shows a clock, so the plugin looks at the screen for
the time of day.)

The word counts only while the program takes the mouse, so it ends with Far.
Without the plugin the history stays reachable by the scrollbar and search
only, panels up or not. Far's own way to scroll (`Ctrl+Alt+Up` and the like)
moves the console window inside a larger console buffer; under a terminal the
buffer is the window, so it does nothing.

### The colours of the output

Far keeps its own copy of the output its panels cover, read from the console,
and the console hands out sixteen colours: text a command wrote in any other
colour is written back in the nearest of the sixteen when the panels go off,
before a command, and when Far leaves. (Far knows; it asks the terminal to
keep the output on a spare page instead, which the console host of Windows 11
does not have.) A Far colour scheme with colours of its own for the command
line and the output shows it at once.

farterm has the output with its real colours until Far draws over it. With the
plugin installed it keeps that screen, and when the output is written back -
by Far, or by the console host, which sends its own colourless copy of the
screen after every command - the rows that read as they did get their colours
again, on the screen and on their way into the history. Where a menu or half
of the panels lies over a row, the part that shows beside it does too. What it
will not touch: a row that reads differently (so nothing Far draws for itself
is ever recoloured), and a block of colour with no text in it in a colour seen
nowhere under text. After the window changed size the output keeps Far's sixteen
colours until the next command.

### Plugins that draw on the console window

Some programs draw on the console's own window: Far's PictureView plugin puts
a child window on the window `GetConsoleWindow()` gives it and shows the
picture there. Under a pseudoconsole that window is a hidden one of the
console host's, sixteen pixels square, so nothing is seen (PictureView says
"Parent window is invisible").

farterm takes that window in: it becomes a child of farterm's window, laid
exactly over the grid of its tab, with nothing of its own to show. A program
that measures it finds a console window of the size it expects, and what it
puts there shows over the text. farterm's own drawing stops exactly where such
a window is, and the keyboard comes back to farterm when the program hands it
"to the console" (neither the window's look nor the program in the tab is told
of such a moment without the keyboard). This needs no plugin and is not only
for Far.

### Other picture viewers in Far

A viewer that takes over the Quick View panel gets in the way of farterm's
picture. The `picture.lua` macro script ("Picture View", from the Far forum)
is one: for every picture it opens a dialog of its own exactly over the panel
and paints on the console window - which shows nothing under a pseudoconsole,
in any terminal. While that dialog is up the panels are not Far's top window,
so farterm's plugin waits. A new picture then does not show until the cursor
moves once more, and it can end up over a dialog Far opened in the meantime.

farterm sets `FARTERM=1` for the programs it starts, so the macro can stand
down there and keep working in a classic console window. One line at the top
of its `VE_READ` handler does it:

```lua
if win.GetEnv("FARTERM") then return end -- farterm shows the picture itself
```

### What Far reports and farterm uses

| Sequence | Meaning | Use |
| --- | --- | --- |
| `OSC 9;4;state;percent` | progress of a copy, move, delete | line in the tab, taskbar button |
| `OSC 9;9;path`, `OSC 7;file://…` | current folder | where a new tab starts |
| `OSC 0` / `OSC 2` | window title | tab label |

Only a folder on a drive letter is accepted as a current folder, and only a
plain file on a drive letter as a picture. Both arrive in the program's output,
which can be a file being shown or a remote host; a network name there would
make farterm call on a server of the sender's choosing.

## How it works

```
 keys, mouse ──► window   ──► ConPty ──► console host ──► far.exe / cmd.exe
                    ▲            │
                    │            ▼  (VT stream, reader thread)
                 Renderer ◄── Terminal (libvterm + history)
```

"window" in the picture is the window code in `main.cpp`, `window.cpp`,
`tabs.cpp`, `input.cpp`, `entry.cpp` and `overlay.cpp`.

| File | What is in it |
| --- | --- |
| `src/main.cpp` | Start-up: settings, the window, the first tabs, the message loop. |
| `src/fbox.cpp` | `fbox.exe`: starts `farterm.exe --box` and waits for it. |
| `src/app.h` | What the parts of the window share: the state of the application and of a tab. |
| `src/window.cpp` | The window procedure, what is invalidated and painted, the grid's size, the frame without a caption. |
| `src/tabs.cpp` | Opening, closing, switching and moving tabs; the taskbar icon and progress. |
| `src/previews.cpp` | A preview of every tab on the taskbar: the windows that stand for the tabs there. |
| `src/input.cpp` | Keyboard (Win32 Input Mode, farterm's shortcuts), mouse, selection and clipboard. |
| `src/entry.cpp` | Typing into the bar: a tab's name, the search text. |
| `src/overlay.cpp` | The picture over the cells: when it shows and where it is cut away. `src/zoom.h`: where it lies when looked at closer. `src/upright.h`: a photo turned the right way up. |
| `src/conwin.cpp` | The window programs get from `GetConsoleWindow()`, made a part of farterm's window. |
| `src/conpty.*` | One child process on a pseudoconsole. A reader thread queues output for the UI thread; a writer thread sends input, so the UI thread never waits on a pipe. |
| `src/environment.*` | The environment variables of new tabs, kept up to date, and the one a tab with `[env]` changes gets. |
| `src/paste.h` | Pasted text: its lines, the preview in the question, what a program gets as one block. |
| `src/terminal.*` | Screen state (libvterm), farterm's own compact history, re-wrap on resize, search, the `OSC` extensions. |
| `src/renderer.*` | Direct2D drawing: fonts, the cell grid, the scrollbar, the picture. |
| `src/bar.cpp` | The title bar: where its parts are and how they are drawn. |
| `src/popup.cpp` | farterm's own menu and messages: layout, drawing, keys and mouse; the list of keys. |
| `src/notice.cpp` | The line in the corner that says something nobody asked for: layout, drawing and mouse. |
| `src/settings.cpp` | `farterm.ini` while farterm runs: opening it, reloading it into the open window, saving a tab as a profile. |
| `src/updates.cpp` | Looking for a newer version and installing it: what is asked and shown. `third_party/ghupdate` does the rest. |
| `src/boxdraw.cpp` | Box and block characters as rectangles, and the looks of frames. |
| `src/image.*` | Path checks and decoding on the thread pool: WIC, or `src/dds.*` for a DDS file and `src/svg.*` for an SVG. |
| `src/dds.*` | The DDS decoder: DirectXTex reads the file, bcdec decodes its blocks on every processor. `src/bcdec_impl.cpp` and `src/directxtex_parts.cpp` are what the two need to be built. |
| `src/svg.*` | SVG files: lunasvg draws them, on a thread of its own, within limits. |
| `src/config.*` | The ini file. |
| `src/farterm.rc`, `src/farterm.ico` | The icon and the version information. `tools/make-icon.ps1` draws the icon. |
| `tests/` | The tests: `unit/` without a window, `ui/` with real windows. |
| `docs/` | Notes for later: free code signing, standard picture protocols. `conpty-probe.ps1` there shows what a console host does with given sequences on the way through ConPTY. |
| `far/plugin/` | The Far plugin `farterm.dll`: pictures in Quick View and on `F3`, what the history is to Far, where its clock and key bar are. |
| `far/patch/` | The optional patch to Far (`far-patch` in the release zip). |
| `third_party/libvterm` | libvterm 0.3.3 with a few fixes, listed in its `VERSION.txt` (MIT licence). |
| `third_party/DirectXTex` | The part of Microsoft's DirectXTex that reads DDS files, unmodified (MIT licence). |
| `third_party/bcdec` | bcdec, the block decoder, one header, unmodified (MIT licence or the Unlicense). |
| `third_party/lunasvg` | lunasvg and plutovg, which draw SVG files, with a few changes, listed in its `VERSION.txt` (MIT licence; plutovg's rasterizer comes from FreeType, under its licence). |
| `third_party/ghupdate` | ghupdate, which finds, downloads and installs a release from GitHub, unmodified (MIT licence). |

Some points that are not obvious from the code layout:

- **Keyboard.** Each key press and release is sent as
  `CSI Vk ; Sc ; Uc ; Kd ; Cs ; Rc _`. The console host turns that back into the
  exact key record. There is no table of VT key sequences.
- **Drawing.** The render target keeps its contents between frames. The
  terminal reports which rows changed; only those are cleared and drawn, each
  clipped to its own band. A full frame and a row-by-row frame give identical
  pixels.
- **History.** The console host has no history under ConPTY, so farterm keeps
  it: 12 bytes per cell, trailing blanks not stored. Rows that belong to one
  wrapped line are marked, and on a width change the lines are cut again. The
  visible screen is left to the console host, which re-wraps it itself.
- **Wrap marks.** The console host sends a block of full rows as one run that
  wraps at the edge, so every such row arrives marked as wrapped. farterm takes
  a row that ends in blanks as not wrapped.
- **Threads.** The UI thread owns all terminal state. Per tab there is one
  thread reading the console's output and one writing its input. Pictures are
  decoded on the system thread pool.

## Numbers

Measured on the development machine (Windows 11, 120×30 cells), with the
timing log described below:

| What | Value |
| --- | --- |
| Key to frame, cursor move in a Far panel | about 1.5 ms median |
| Drawing that frame | about 0.2 ms median |
| Memory, one tab | about 50 MB |
| Each further tab | about 1.5 MB, plus a console host process of about 10 MB |
| 10,000 lines of history, 84 characters each | about 11 MB |
| `farterm.exe` | about 450 KB |

Set the `FARTERM_PERF` environment variable to a file path and farterm writes a
summary of draw and key-to-frame times there when the window closes.

## Limits

- One window; tabs cannot be moved between windows.
- No clickable links.
- The menu and the messages are part of the window: they cannot reach past its
  edge. One message is still a Windows message box: Direct2D could not be
  started, so there is nothing to draw with.
- Closing a tab does not ask first, even if a program is running. Closing the
  window asks only with `confirm_close` on, and only when it has several tabs.
- Command marks (`OSC 133`) are not used. Synchronized output (`CSI ?2026`)
  cannot be: the console host passes the two brackets on ahead of the text they
  enclose.
- A line that wrapped exactly at two spaces is taken for two lines when copied.
- The picture view shows still pictures: no animation, one page of a file with
  several. A picture of more than 24 million pixels is not seen pixel for pixel.

## Licence

farterm is under the MIT licence; see [LICENSE](LICENSE). The bundled libvterm
has its own, also MIT, in `third_party/libvterm/LICENSE`; so has the part of
DirectXTex, in `third_party/DirectXTex/LICENSE`. bcdec is under the MIT licence
or the Unlicense (`third_party/bcdec/LICENSE`), ghupdate under the MIT licence
(`third_party/ghupdate/LICENSE`). The release zip has the four texts in `licenses`. The patch in
`far/patch/` is a change to Far Manager's source and falls under Far's licence.
