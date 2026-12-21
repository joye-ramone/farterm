#pragma once

#include <windows.h>
#include <string>

// Hosts one child process on a Windows pseudoconsole (ConPTY).
//
// Output is read on a background thread and queued; the window is notified with
// `data_msg` and drains the queue with take_output() on the UI thread. When the
// child exits, `exit_msg` is posted. Both carry `tag` in lParam, so one window
// can host several sessions.
//
// Input is queued too and written by a thread of its own: the UI thread must
// never wait on the pipe. The console host stops reading input while it is
// itself stuck writing output, and output is only taken off its hands when the
// UI thread drains the queue - a blocked UI thread would close that circle.
class ConPty {
public:
    ConPty() = default;
    ~ConPty() { close(); }
    ConPty(const ConPty&) = delete;
    ConPty& operator=(const ConPty&) = delete;

    // `dir` is the folder the program starts in; null or empty means farterm's own.
    // `env` is its environment, as environment_block() makes it; null means farterm's own.
    bool start(const wchar_t* cmdline, const wchar_t* dir, int cols, int rows, HWND hwnd, UINT data_msg, UINT exit_msg,
               LPARAM tag, const wchar_t* env = nullptr);
    // Queues bytes for the child; never blocks.
    void write(const char* data, size_t len);
    void resize(int cols, int rows);
    void take_output(std::string& out);
    bool exited() const; // the child process has ended
    DWORD exit_code() const; // ...with this code
    // For after that: shuts the console down, which makes it send what it still
    // had to say, and posts `end_msg` once the last of it is in the queue.
    void end_output(UINT end_msg);
    DWORD pid() const { return pid_; } // the program it started
    void close();

private:
    static DWORD WINAPI reader_thunk(void* self);
    static DWORD WINAPI writer_thunk(void* self);
    static DWORD WINAPI closer_thunk(void* hpc);
    static void CALLBACK exit_thunk(void* self, BOOLEAN timed_out);
    void reader_loop();
    void writer_loop();

    HPCON  hpc_ = nullptr;
    HANDLE in_write_ = nullptr;  // keyboard/mouse/replies go in here (writer thread only)
    HANDLE out_read_ = nullptr;  // we read the VT stream here
    HANDLE process_ = nullptr;
    DWORD  pid_ = 0;
    HANDLE thread_ = nullptr;      // reader
    HANDLE writer_ = nullptr;
    HANDLE closer_ = nullptr;      // end_output: closes hpc_, which may wait for the reader
    HANDLE write_event_ = nullptr; // set when outgoing_ has something, and to end the writer
    HANDLE exit_wait_ = nullptr;

    HWND hwnd_ = nullptr;
    UINT data_msg_ = 0;
    UINT exit_msg_ = 0;
    LPARAM tag_ = 0;

    SRWLOCK     lock_ = SRWLOCK_INIT;
    std::string pending_;        // guarded by lock_: output not yet taken
    std::string outgoing_;       // guarded by lock_: input not yet written
    bool        posted_ = false; // guarded by lock_: a data_msg is already queued
    bool        closing_ = false; // guarded by lock_
    UINT        end_msg_ = 0;     // guarded by lock_: to post when the output ends by itself
};
