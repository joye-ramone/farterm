// ghupdate: looks for a newer release of a program on GitHub and replaces the
// program's files with it. See README.md for how to use it.
//
// It has no user interface: it reports, the program shows it and asks. Nothing is
// replaced unless the program calls install().
//
// C++17, Windows 10 or later. Throws nothing and needs no exceptions or RTTI.

#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ghupdate {

// What `git describe --tags --dirty` makes: 1.2.3, 1.2.3-4-gabcdef, 1.2.3-dirty,
// and pre-releases such as 1.2.3-rc1. A leading v is allowed.
struct Version {
    unsigned number[3] = {};
    std::wstring pre;     // "rc1"; empty for a release
    unsigned commits = 0; // commits since the tag
    bool dirty = false;   // built with changes that were not committed
};

bool parse_version(std::wstring_view text, Version& version);
// Less than, equal to or greater than 0. 1.2.3-rc1 < 1.2.3 < 1.2.3-4-gabcdef < 1.2.4
int compare(const Version& a, const Version& b);

struct File {
    std::wstring asset; // the file's name in the release
    std::wstring path;  // the full path of the installed file
};

struct Config {
    std::wstring owner, repo; // github.com/owner/repo
    std::wstring version;     // of the running program
    bool prereleases = false; // also take releases marked as pre-release

    // The files to keep up to date. The first is the program that uses this module.
    // One that is not installed is left out. Never name a file with settings here.
    std::vector<File> files;

    // The file whose time says when the last automatic check was.
    // Empty: %LOCALAPPDATA%\repo\update-check
    std::wstring stamp;
};

struct Asset {
    std::wstring name;
    uint64_t size = 0;
    uint8_t sha256[32] = {};
};

struct Release {
    std::wstring tag;     // v1.2.3
    std::wstring version; // 1.2.3
    std::wstring page;    // its page on GitHub
    std::vector<Asset> assets;
};

enum class Status {
    Idle,           // nothing has been done yet
    UpToDate,
    Available,      // State::release is newer. State::writable: install() can replace the files
    Installed,      // the files are replaced; the new version runs from the next start
    RestartNeeded,  // the files on disk are the new version already; only this program is old

    UnknownVersion, // the program's version is 0.0.0 or not a version: nothing is offered
    NoFiles,        // none of Config::files is there
    Offline,        // no connection
    RateLimited,    // too many requests from this address; GitHub allows 60 an hour
    NotFound,       // no such repository or file
    ServerError,    // another answer than the file; State::error is the HTTP status
    BadAnswer,      // the answer was not understood
    MissingFile,    // the new release lacks one of the files, or its SHA-256
    NoAccess,       // the folder cannot be written to, for example below Program Files
    Busy,           // another copy of the program is updating the same files
    BadDownload,    // the size or the SHA-256 is not what GitHub says
    WriteFailed,    // the download could not be saved
    ReplaceFailed,  // a file could not be replaced; all files are the old ones
    RestoreFailed,  // as above, but a file could not be put back: its old version is beside it, *.old
    Cancelled,
};

// A short English sentence for a message or a log.
const wchar_t* text(Status status);

struct State {
    Status status = Status::Idle;
    Release release;       // for Available, Installed, RestartNeeded
    bool writable = false; // for Available
    DWORD error = 0;       // Windows error or HTTP status, for a log; 0 if there is none
};

// Runs one thing at a time on a thread of its own. When it is done, `message` is
// posted to `window` (both parameters 0), and state() has the result.
class Updater {
public:
    explicit Updater(Config config);
    // Stops what is running, without waiting for the network. Must run before the
    // process ends: it waits for a replacement that has begun, some milliseconds.
    ~Updater();
    Updater(const Updater&) = delete;
    Updater& operator=(const Updater&) = delete;

    // These return false, and post nothing, when something is running already.
    bool check(HWND window, UINT message);
    // Does nothing, and posts nothing, if the last automatic check by any copy of the
    // program was less than `hours` ago. Call it at the start and every hour or so.
    bool check_if_due(HWND window, UINT message, unsigned hours = 24);
    // Installs state().release, after Available. Only call it when the user said yes.
    bool install(HWND window, UINT message);

    bool busy() const;
    State state() const;

    // After Installed, when the new program does not start: puts the old files back.
    bool roll_back();
    // Removes the old files an update has left. Call it when the program has started
    // properly. Those still in use are removed another time.
    void clean_up();

private:
    struct Shared;
    enum class Work { Check, CheckIfDue, Install };
    struct Task;
    static unsigned __stdcall run(void* task);
    bool start(Work work, HWND window, UINT message, unsigned hours);

    std::shared_ptr<Shared> shared_;
};

} // namespace ghupdate
