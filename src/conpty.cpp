#include "conpty.h"

#include <algorithm>
#include <vector>

namespace {

// Stop queueing once this much unparsed output is waiting for the UI thread, so a
// flood (`dir /s C:\`) throttles the child instead of growing memory.
constexpr size_t kMaxPending = 1 << 20;

void close_handle(HANDLE& h) {
    if (h) {
        CloseHandle(h);
        h = nullptr;
    }
}

// Waits for a thread that has been told to end. One that is still inside a pipe
// call is knocked out of it; the object it works on must outlive it, so this
// does not give up.
void join(HANDLE& thread) {
    if (!thread) return;
    DWORD wait_ms = 3000;
    while (WaitForSingleObject(thread, wait_ms) != WAIT_OBJECT_0) {
        CancelSynchronousIo(thread);
        wait_ms = 200;
    }
    close_handle(thread);
}

} // namespace

bool ConPty::start(const wchar_t* cmdline, const wchar_t* dir, int cols, int rows, HWND hwnd, UINT data_msg,
                   UINT exit_msg, LPARAM tag, const wchar_t* env) {
    hwnd_ = hwnd;
    data_msg_ = data_msg;
    exit_msg_ = exit_msg;
    tag_ = tag;

    HANDLE in_read = nullptr;
    HANDLE out_write = nullptr;
    if (!CreatePipe(&in_read, &in_write_, nullptr, 0)) return false;
    if (!CreatePipe(&out_read_, &out_write, nullptr, 0)) {
        CloseHandle(in_read);
        return false;
    }

    const COORD size{static_cast<SHORT>(cols), static_cast<SHORT>(rows)};
    const HRESULT hr = CreatePseudoConsole(size, in_read, out_write, 0, &hpc_);
    // The pseudoconsole holds its own duplicates; ours must go, or we never see EOF.
    CloseHandle(in_read);
    CloseHandle(out_write);
    if (FAILED(hr)) {
        hpc_ = nullptr;
        return false;
    }

    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    auto* attrs = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, attr_size));
    if (!attrs) return false;
    bool ok = InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size) &&
              UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, hpc_, sizeof(HPCON),
                                        nullptr, nullptr);

    PROCESS_INFORMATION pi{};
    if (ok) {
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        // With this flag and null handles the child gets fresh console handles even
        // when we ourselves were launched with redirected stdio.
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.lpAttributeList = attrs;

        std::wstring cmd(cmdline); // CreateProcessW may modify the buffer
        ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                            EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, const_cast<wchar_t*>(env),
                            dir && *dir ? dir : nullptr,
                            &si.StartupInfo, &pi) != FALSE;
        DeleteProcThreadAttributeList(attrs);
    }
    HeapFree(GetProcessHeap(), 0, attrs);
    if (!ok) return false;

    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    pid_ = pi.dwProcessId;

    write_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!write_event_) return false;
    writer_ = CreateThread(nullptr, 0, writer_thunk, this, 0, nullptr);
    thread_ = CreateThread(nullptr, 0, reader_thunk, this, 0, nullptr);
    RegisterWaitForSingleObject(&exit_wait_, process_, exit_thunk, this, INFINITE, WT_EXECUTEONLYONCE);
    return thread_ != nullptr && writer_ != nullptr;
}

DWORD WINAPI ConPty::reader_thunk(void* self) {
    static_cast<ConPty*>(self)->reader_loop();
    return 0;
}

DWORD WINAPI ConPty::writer_thunk(void* self) {
    static_cast<ConPty*>(self)->writer_loop();
    return 0;
}

void CALLBACK ConPty::exit_thunk(void* self, BOOLEAN) {
    auto* pty = static_cast<ConPty*>(self);
    PostMessageW(pty->hwnd_, pty->exit_msg_, 0, pty->tag_);
}

void ConPty::reader_loop() {
    std::vector<char> storage(64 * 1024); // per session: every tab has its own reader thread
    char* const       buf = storage.data();
    for (;;) {
        DWORD n = 0;
        if (!ReadFile(out_read_, buf, static_cast<DWORD>(storage.size()), &n, nullptr) || n == 0) break;

        for (;;) {
            bool post = false;
            bool done = false;
            AcquireSRWLockExclusive(&lock_);
            if (closing_) {
                done = true; // keep draining the pipe, discard the bytes
            } else if (pending_.size() < kMaxPending) {
                pending_.append(buf, n);
                post = !posted_;
                posted_ = true;
                done = true;
            }
            ReleaseSRWLockExclusive(&lock_);
            if (post) PostMessageW(hwnd_, data_msg_, 0, tag_);
            if (done) break;
            Sleep(1); // UI thread is behind: wait, which back-pressures the child
        }
    }
    AcquireSRWLockExclusive(&lock_);
    const UINT end_msg = closing_ ? 0 : end_msg_;
    ReleaseSRWLockExclusive(&lock_);
    if (end_msg) PostMessageW(hwnd_, end_msg, 0, tag_);
}

void ConPty::take_output(std::string& out) {
    out.clear();
    AcquireSRWLockExclusive(&lock_);
    out.swap(pending_);
    posted_ = false;
    ReleaseSRWLockExclusive(&lock_);
}

void ConPty::write(const char* data, size_t len) {
    if (len == 0 || !write_event_) return;
    AcquireSRWLockExclusive(&lock_);
    const bool queued = !closing_;
    if (queued) outgoing_.append(data, len);
    ReleaseSRWLockExclusive(&lock_);
    if (queued) SetEvent(write_event_);
}

void ConPty::writer_loop() {
    std::string chunk;
    for (;;) {
        WaitForSingleObject(write_event_, INFINITE);
        for (;;) {
            chunk.clear();
            AcquireSRWLockExclusive(&lock_);
            const bool closing = closing_;
            chunk.swap(outgoing_);
            ReleaseSRWLockExclusive(&lock_);
            if (closing) return;
            if (chunk.empty()) break;

            const char* p = chunk.data();
            size_t      left = chunk.size();
            while (left > 0) {
                DWORD n = 0;
                if (!WriteFile(in_write_, p, static_cast<DWORD>(std::min<size_t>(left, 64 * 1024)), &n, nullptr))
                    return; // the console host is gone
                p += n;
                left -= n;
            }
            if (chunk.capacity() > (1u << 20)) std::string().swap(chunk); // a big paste: give the memory back
        }
    }
}

bool ConPty::exited() const {
    return process_ && WaitForSingleObject(process_, 0) == WAIT_OBJECT_0;
}

DWORD ConPty::exit_code() const {
    DWORD code = 0;
    return process_ && GetExitCodeProcess(process_, &code) ? code : 0;
}

DWORD WINAPI ConPty::closer_thunk(void* hpc) {
    ClosePseudoConsole(static_cast<HPCON>(hpc));
    return 0;
}

void ConPty::end_output(UINT end_msg) {
    if (!hpc_) return;
    AcquireSRWLockExclusive(&lock_);
    end_msg_ = end_msg;
    ReleaseSRWLockExclusive(&lock_);
    closer_ = CreateThread(nullptr, 0, closer_thunk, hpc_, 0, nullptr);
    if (closer_) hpc_ = nullptr;
}

void ConPty::resize(int cols, int rows) {
    if (hpc_) ResizePseudoConsole(hpc_, COORD{static_cast<SHORT>(cols), static_cast<SHORT>(rows)});
}

void ConPty::close() {
    AcquireSRWLockExclusive(&lock_);
    closing_ = true;
    ReleaseSRWLockExclusive(&lock_);
    if (write_event_) SetEvent(write_event_); // the writer sees `closing_` and ends

    if (exit_wait_) {
        UnregisterWaitEx(exit_wait_, INVALID_HANDLE_VALUE);
        exit_wait_ = nullptr;
    }
    // Older Windows builds block here until the output pipe is drained; the reader
    // thread is still running and discarding, so that cannot deadlock.
    if (hpc_) {
        ClosePseudoConsole(hpc_);
        hpc_ = nullptr;
    }
    join(closer_);
    // Both threads use the pipe handles and this object: they end before either goes.
    join(writer_);
    close_handle(in_write_);
    join(thread_);
    close_handle(out_read_);
    close_handle(process_);
    close_handle(write_event_);
}
