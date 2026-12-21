# Tests

## Without a window: `unit/`

`unit/term_tests.cpp` feeds bytes to the terminal state (`src/terminal.cpp`)
and reads back cells, history, search results and reports. It needs no window
and no child process, so it also runs in the GitHub build.

It is built with farterm as `farterm_tests.exe` in the build folder:

```bat
build\farterm_tests.exe            every test
build\farterm_tests.exe history    the tests whose name contains "history"
ctest --test-dir build             the same, through CTest
```

What it covers: text, colours and wide characters; history, its limit and
scrolling; wrapped lines and the re-wrap of history at a new width; search;
the alternate screen; title, progress and folder reports, with the folder
names that must be refused; picture requests, whole, in pieces and malformed,
and the words that look closer at a picture, with where it then lies;
mouse and focus reports; pasted text; the environment of new tabs, and that
of a tab with `[env]` in the settings; what is marked for redrawing; random bytes.

A new test is a function and a line in the `kTests` table at the end of the file.

## With real windows: `ui/`

`ui/run.ps1` starts `out\farterm.exe` with a configuration of its own for each
test, types into the window and checks the result: the text that selecting the
window and copying it gives, or two photographs of the window that must be equal.

```bat
powershell -ExecutionPolicy Bypass -File tests\ui\run.ps1
powershell -ExecutionPolicy Bypass -File tests\ui\run.ps1 -List
powershell -ExecutionPolicy Bypass -File tests\ui\run.ps1 -Only rewrap,search
powershell -ExecutionPolicy Bypass -File tests\ui\run.ps1 -Far "C:\Program Files\Far Manager\Far.exe"
```

Things to know before running it:

- **It needs a desktop.** The windows are real; this does not run in the GitHub build.
- **The windows stay in the background.** They open behind the other windows and
  are never activated, so they cannot take the keyboard. If one ever does, the
  test fails with `TEST WINDOW TOOK THE KEYBOARD` and the step that did it.
- **It uses the clipboard.** What was on it is saved first and put back at the
  end; do not copy anything while the tests run.
- **Sizes are in pixels**, chosen for the default font at 100% display scaling.
  At another scaling the selections may miss.
- **The Far tests are skipped without Far.** Pass `-Far` (or set
  `FARTERM_TEST_FAR`) and build the plugin. Far runs with an empty profile of
  its own in the work folder; your Far settings are not touched.
- Screenshots and the generated files go to `build\ui-tests`.

`ui/drive.ps1` is the part that drives one window; its header lists the
commands a test can use. `ui/imgdiff.ps1` compares two screenshots.

A settings file made for a test says `check = no` in `[update]`: without it farterm
asks its question about updates first. No test uses the network; installing an
update is tried by hand, with a build marked as an older version
(`-DFARTERM_VERSION=0.1.5`, in a build folder of its own).

The menu and message tests also count the program's windows: farterm draws
those itself, so there must be one. A Windows menu or message box would be a
second one, and would wait for a real key.

A new test is an entry in `$tests` in `run.ps1`: a script block that returns
nothing when it passed, or a text saying what is wrong.
