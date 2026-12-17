#include "conpty.h"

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

} // namespace

bool ConPty::start(const wchar_t* cmdline, const wchar_t* dir, int cols, int rows, HWND hwnd, UINT data_msg,
                   UINT exit_msg, LPARAM tag) {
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
                            EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, nullptr,
                            dir && *dir ? dir : nullptr,
                            &si.StartupInfo, &pi) != FALSE;
        DeleteProcThreadAttributeList(attrs);
    }
    HeapFree(GetProcessHeap(), 0, attrs);
    if (!ok) return false;

    CloseHandle(pi.hThread);
    process_ = pi.hProcess;

    thread_ = CreateThread(nullptr, 0, reader_thunk, this, 0, nullptr);
    RegisterWaitForSingleObject(&exit_wait_, process_, exit_thunk, this, INFINITE, WT_EXECUTEONLYONCE);
    return thread_ != nullptr;
}

DWORD WINAPI ConPty::reader_thunk(void* self) {
    static_cast<ConPty*>(self)->reader_loop();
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
}

void ConPty::take_output(std::string& out) {
    out.clear();
    AcquireSRWLockExclusive(&lock_);
    out.swap(pending_);
    posted_ = false;
    ReleaseSRWLockExclusive(&lock_);
}

void ConPty::write(const char* data, size_t len) {
    while (in_write_ && len > 0) {
        DWORD n = 0;
        if (!WriteFile(in_write_, data, static_cast<DWORD>(len), &n, nullptr)) return;
        data += n;
        len -= n;
    }
}

void ConPty::resize(int cols, int rows) {
    if (hpc_) ResizePseudoConsole(hpc_, COORD{static_cast<SHORT>(cols), static_cast<SHORT>(rows)});
}

void ConPty::close() {
    AcquireSRWLockExclusive(&lock_);
    closing_ = true;
    ReleaseSRWLockExclusive(&lock_);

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
    close_handle(in_write_);
    if (thread_) {
        if (WaitForSingleObject(thread_, 3000) != WAIT_OBJECT_0) {
            CancelSynchronousIo(thread_);
            WaitForSingleObject(thread_, 1000);
        }
        close_handle(thread_);
    }
    close_handle(out_read_);
    close_handle(process_);
}
