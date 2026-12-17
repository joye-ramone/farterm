#pragma once

#include <windows.h>
#include <string>

// Hosts one child process on a Windows pseudoconsole (ConPTY).
//
// Output is read on a background thread and queued; the window is notified with
// `data_msg` and drains the queue with take_output() on the UI thread. When the
// child exits, `exit_msg` is posted. Both carry `tag` in lParam, so one window
// can host several sessions.
class ConPty {
public:
    ConPty() = default;
    ~ConPty() { close(); }
    ConPty(const ConPty&) = delete;
    ConPty& operator=(const ConPty&) = delete;

    // `dir` is the folder the program starts in; null or empty means farterm's own.
    bool start(const wchar_t* cmdline, const wchar_t* dir, int cols, int rows, HWND hwnd, UINT data_msg, UINT exit_msg,
               LPARAM tag);
    void write(const char* data, size_t len);
    void resize(int cols, int rows);
    void take_output(std::string& out);
    void close();

private:
    static DWORD WINAPI reader_thunk(void* self);
    static void CALLBACK exit_thunk(void* self, BOOLEAN timed_out);
    void reader_loop();

    HPCON  hpc_ = nullptr;
    HANDLE in_write_ = nullptr;  // we write keyboard/mouse/replies here
    HANDLE out_read_ = nullptr;  // we read the VT stream here
    HANDLE process_ = nullptr;
    HANDLE thread_ = nullptr;
    HANDLE exit_wait_ = nullptr;

    HWND hwnd_ = nullptr;
    UINT data_msg_ = 0;
    UINT exit_msg_ = 0;
    LPARAM tag_ = 0;

    SRWLOCK     lock_ = SRWLOCK_INIT;
    std::string pending_;        // guarded by lock_
    bool        posted_ = false; // guarded by lock_: a data_msg is already queued
    bool        closing_ = false; // guarded by lock_
};
