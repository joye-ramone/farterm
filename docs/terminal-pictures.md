# Standard picture protocols: findings

Status: **set aside.** Nothing here is built. This note keeps what was found on
2026-12-17 so the question does not have to be researched again.

## The question

farterm shows pictures through a sequence of its own, `OSC 9999`, which only
the Far plugin sends. Other programs draw pictures in a terminal
with one of three public protocols. Should farterm understand them?

| Protocol | Carried in | Sent by |
| --- | --- | --- |
| Sixel | `DCS q ... ST` | `chafa`, `img2sixel`, `lsix`, `timg`, gnuplot, mpv, `yazi` |
| kitty graphics | `APC G ... ST` | `kitty icat`, `yazi`, `chafa`, `viu`, `timg`, Neovim picture plugins |
| iTerm inline images | `OSC 1337 ; File=... BEL` | `imgcat`, `chafa`, `viu`, `timg`, `yazi` |

## Who would use it

Mostly Linux tools, reached from Windows over ssh or in WSL:

- file manager previews: `yazi`, `ranger`, `lf` - what the Far plugin
  already does for Far;
- `fzf` previews through `chafa`;
- logos of `fastfetch` and `neofetch`;
- plots without a window: matplotlib, gnuplot;
- viewers: `chafa`, `viu`, `timg`, `lsix`.

On Windows itself close to nothing. As far as I know `winget` can draw package
icons with sixel when a setting is on; that was not checked.

Conclusion: worth it only for someone who runs those tools. That is why it is
set aside.

## What the console host lets through

Everything a program writes passes the Windows console host before farterm
sees it, and the host decides what survives. Measured with [conpty-probe.ps1](conpty-probe.ps1), beside this file,
on Windows 11 build 26300.10251 (`conhost.exe` 10.0.26100.10248):

| Sent by the program | Reached the terminal |
| --- | --- |
| `OSC 9999 ; img ; ... ST` (farterm's own) | yes, unchanged |
| `OSC 1337 ; File=inline=1:... BEL` (iTerm) | **yes, unchanged** |
| `DCS q ... ST` (sixel) | **no, dropped** |
| `APC G ... ST` (kitty) | **no, dropped** |

Announcing sixel support in the answer to "what are you" (`CSI ? 61 ; 4 c`)
changed nothing: this console host did not even ask during the run.

To repeat it: `powershell -ExecutionPolicy Bypass -File docs\conpty-probe.ps1 -OutDir <folder>`
and look for `GH`, `IJ` and `K...L` in the output of the first run. Letters
with nothing between them mean the sequence was dropped.

Not measured: whether a long `OSC 1337` (a real picture is megabytes of
base64) passes whole, and how the newer console host that ships with Windows
Terminal behaves.

## Two ways to do it

### A. iTerm inline images, with the console host Windows has

- Nothing to ship; the single-exe goal holds.
- The picture arrives as base64 of a file. WIC decoding is already there
  (`src/image.cpp`), but it takes a path today and would have to take bytes.
- **The catch:** the console host does not know a picture was drawn. Its
  cursor does not move past the picture, so the text that follows is printed
  over it. Real terminals advance the cursor by the picture's height. Whether
  the tools leave room themselves has to be tried with real ones first.
- The 4096-byte limit on farterm's own `OSC` handling (`kMaxImageOscBytes` in
  `src/terminal.cpp`) must not apply to this sequence; it needs its own, much
  larger, limit.

### B. Sixel, with Microsoft's newer console host beside farterm

- Windows Terminal ships a newer console host (`OpenConsole.exe` with
  `conpty.dll`) than Windows has built in, and Terminal supports sixel since
  1.22. farterm could load `conpty.dll` from its own folder when it is there
  and fall back to the built-in one.
- About 1 MB of extra files, optional. To confirm first: that the package can
  be redistributed, and that this console host hands sixel on to the terminal
  rather than only drawing it itself.
- libvterm does not decode sixel. A decoder is a few hundred lines, fed from
  libvterm's fallback for `DCS` strings.
- This console host understands sixel, so it moves the cursor past the picture
  and the overprinting problem of route A should not exist.

kitty graphics has no route: `APC` is dropped, and nothing suggests a newer
console host passes it.

## The work after either route

This is the larger part and the same for both:

1. **Pictures that belong to the text.** Today there is one picture at a fixed
   rectangle of the screen (`Overlay` in `src/app.h`, `src/overlay.cpp`). These
   protocols put any number of pictures at the cursor, and they scroll with
   the lines they sit on.
2. **History.** A first version can drop a picture when its lines leave the
   screen. Keeping pictures in history means storing them with history rows
   and re-placing them when history is re-wrapped.
3. **Memory.** A limit on the number and total size of live pictures.
4. **Safety.** The data comes from whatever is being displayed, including a
   remote host: size limits before decoding, and the decoder must cope with
   anything. (`OSC 9999` takes a path and refuses network paths; here there is
   no path, which removes that risk and adds the size one.)
5. **Tests.** The headless tests can feed the sequences; a window test compares
   screenshots.

## If this is picked up again

1. Try route A's catch first: run `chafa -f iterm` and `yazi` under farterm
   with a throwaway handler and see whether text lands on the picture.
2. If it does, check route B's two open points.
3. Only then build the "pictures that belong to the text" part.
