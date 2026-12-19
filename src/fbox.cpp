// fbox.exe: a command in a small farterm window of its own, and waits for it.
//
//   fbox --size 80x20 --at right,bottom build.cmd && echo done
//
// farterm.exe is a program with a window, so a shell that starts it goes on at
// once. This one is a console program: the shell waits for it, and its exit code
// is that of the command in the box. It starts farterm.exe, which lies beside
// it, with --box and everything it was given itself.

#include <windows.h>

#include <string>

static DWORD g_box_thread = 0; // farterm's main thread: the one that owns the window

static void print(const wchar_t* text) {
    const HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
    const DWORD  len = static_cast<DWORD>(wcslen(text));
    DWORD        done = 0;
    if (WriteConsoleW(out, text, len, &done, nullptr)) return;
    std::string bytes(static_cast<size_t>(len) * 3, '\0'); // sent to a file or a pipe
    const int   n = WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(len), bytes.data(), static_cast<int>(bytes.size()),
                                        nullptr, nullptr);
    if (n > 0) WriteFile(out, bytes.data(), static_cast<DWORD>(n), &done, nullptr);
}

// Ctrl+C here, or this console being closed, closes the box. fbox goes on
// waiting: the box says when it is gone.
static BOOL WINAPI on_console_event(DWORD) {
    EnumThreadWindows(
        g_box_thread,
        [](HWND hwnd, LPARAM) -> BOOL {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return TRUE;
        },
        0);
    return TRUE;
}

int wmain() {
    const wchar_t* rest = GetCommandLineW(); // past our own name; as it was typed, quotes and all
    if (*rest == L'"') {
        for (++rest; *rest && *rest != L'"'; ++rest) {}
        if (*rest) ++rest;
    } else {
        while (*rest && *rest != L' ' && *rest != L'\t') ++rest;
    }
    while (*rest == L' ' || *rest == L'\t') ++rest;

    if (wcscmp(rest, L"/?") == 0 || wcscmp(rest, L"-h") == 0 || wcscmp(rest, L"--help") == 0) {
        print(L"Runs a command in a small farterm window and waits for it to end.\r\n\r\n"
              L"fbox [--size 80x20 | 800x400px] [--at x,y] [--keep] [--top] [-p profile | command]\r\n\r\n"
              L"  --size   in cells, or in pixels with px\r\n"
              L"  --at     pixels of the screen, or left / center / right , top / center / bottom\r\n"
              L"  --keep   the window stays when the command has ended, until Enter or Esc\r\n"
              L"  --top    over the other windows\r\n\r\n"
              L"The exit code is that of the command. Alt+drag moves the window.\r\n");
        return 0;
    }

    wchar_t     self[32768];
    const DWORD n = GetModuleFileNameW(nullptr, self, 32768);
    if (n == 0 || n >= 32768) return 1;
    std::wstring exe(self, n);
    exe.erase(exe.find_last_of(L'\\') + 1);
    exe += L"farterm.exe";

    std::wstring command = L"\"" + exe + L"\" --box " + rest;
    STARTUPINFOW own{};
    GetStartupInfoW(&own);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = own.dwFlags & STARTF_USESHOWWINDOW; // "start /min fbox ..." is meant for the box
    si.wShowWindow = own.wShowWindow;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        print((L"fbox: could not start " + exe + L"\r\n").c_str());
        return 1;
    }
    g_box_thread = pi.dwThreadId;
    SetConsoleCtrlHandler(on_console_event, TRUE);
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}
