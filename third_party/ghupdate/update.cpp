// See update.h. From top to bottom: versions, reading GitHub's answer, files and
// SHA-256, the network, replacing files, the check and the installation, Updater.

#include "update.h"

#include <bcrypt.h>
#include <process.h>
#include <winhttp.h>

#include <atomic>
#include <cstring>
#include <functional>
#include <utility>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

namespace ghupdate {

// ---- versions --------------------------------------------------------------

namespace {

bool is_digit(wchar_t c) { return c >= L'0' && c <= L'9'; }
bool is_hex(wchar_t c) { return is_digit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); }

// Takes a number of at most nine digits from the front.
bool take_number(std::wstring_view& text, unsigned& number) {
    size_t n = 0;
    unsigned value = 0;
    while (n < text.size() && is_digit(text[n])) {
        if (n == 9) return false;
        value = value * 10 + static_cast<unsigned>(text[n++] - L'0');
    }
    if (n == 0) return false;
    number = value;
    text.remove_prefix(n);
    return true;
}

// Takes "-4-gabcdef" from the end.
void take_commits(std::wstring_view& text, unsigned& commits) {
    const size_t g = text.rfind(L"-g");
    if (g == std::wstring_view::npos || g == 0 || g + 2 == text.size()) return;
    for (const wchar_t c : text.substr(g + 2)) {
        if (!is_hex(c)) return;
    }
    const size_t dash = text.rfind(L'-', g - 1);
    if (dash == std::wstring_view::npos) return;
    std::wstring_view count = text.substr(dash + 1, g - dash - 1);
    unsigned value = 0;
    if (!take_number(count, value) || !count.empty()) return;
    commits = value;
    text = text.substr(0, dash);
}

// Numbers inside the text count as numbers: rc2 < rc10.
int compare_pre(std::wstring_view a, std::wstring_view b) {
    while (!a.empty() && !b.empty()) {
        unsigned x = 0, y = 0;
        if (is_digit(a[0]) && is_digit(b[0]) && take_number(a, x) && take_number(b, y)) {
            if (x != y) return x < y ? -1 : 1;
            continue;
        }
        if (a.empty() || b.empty()) break;
        if (a[0] != b[0]) return a[0] < b[0] ? -1 : 1;
        a.remove_prefix(1);
        b.remove_prefix(1);
    }
    if (a.empty() && b.empty()) return 0;
    return a.empty() ? -1 : 1;
}

} // namespace

bool parse_version(std::wstring_view text, Version& version) {
    Version v;
    if (!text.empty() && (text[0] == L'v' || text[0] == L'V')) text.remove_prefix(1);
    if (!take_number(text, v.number[0])) return false;
    int numbers = 1;
    for (; numbers < 3 && !text.empty() && text[0] == L'.'; numbers++) {
        text.remove_prefix(1);
        if (!take_number(text, v.number[numbers])) return false;
    }
    if (numbers < 2) return false;

    constexpr std::wstring_view dirty = L"-dirty";
    if (text.size() >= dirty.size() && text.substr(text.size() - dirty.size()) == dirty) {
        v.dirty = true;
        text.remove_suffix(dirty.size());
    }
    take_commits(text, v.commits);
    if (!text.empty()) {
        if (text[0] != L'-' || text.size() == 1) return false;
        for (const wchar_t c : text.substr(1)) {
            const bool letter = (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
            if (!letter && !is_digit(c) && c != L'.' && c != L'-') return false;
        }
        v.pre = text.substr(1);
    }
    version = std::move(v);
    return true;
}

int compare(const Version& a, const Version& b) {
    for (int i = 0; i < 3; i++) {
        if (a.number[i] != b.number[i]) return a.number[i] < b.number[i] ? -1 : 1;
    }
    if (a.pre.empty() != b.pre.empty()) return a.pre.empty() ? 1 : -1;
    if (const int order = compare_pre(a.pre, b.pre)) return order;
    if (a.commits != b.commits) return a.commits < b.commits ? -1 : 1;
    if (a.dirty != b.dirty) return a.dirty ? 1 : -1;
    return 0;
}

const wchar_t* text(Status status) {
    switch (status) {
    case Status::Idle: return L"Not checked yet.";
    case Status::UpToDate: return L"This is the newest version.";
    case Status::Available: return L"A newer version is available.";
    case Status::Installed: return L"The new version is installed. It runs from the next start.";
    case Status::RestartNeeded: return L"The new version is installed already. It runs from the next start.";
    case Status::UnknownVersion: return L"This build has no version, so it cannot be compared.";
    case Status::NoFiles: return L"The files to update were not found.";
    case Status::Offline: return L"GitHub could not be reached.";
    case Status::RateLimited: return L"GitHub accepts no more requests from this address for now.";
    case Status::NotFound: return L"GitHub does not have it.";
    case Status::ServerError: return L"GitHub answered with an error.";
    case Status::BadAnswer: return L"GitHub's answer was not understood.";
    case Status::MissingFile: return L"The new release lacks a file or its checksum.";
    case Status::NoAccess: return L"The program's folder cannot be written to.";
    case Status::Busy: return L"Another copy of the program is being updated.";
    case Status::BadDownload: return L"The download is damaged. Nothing was replaced.";
    case Status::WriteFailed: return L"The download could not be saved. Nothing was replaced.";
    case Status::ReplaceFailed: return L"A file could not be replaced. The old version is still in place.";
    case Status::RestoreFailed: return L"A file could not be put back. Its old version is beside it, with .old at the end.";
    case Status::Cancelled: return L"Cancelled.";
    }
    return L"";
}

namespace {

// ---- GitHub's answer -------------------------------------------------------

// Walks through JSON text once, from front to back. Every function takes one value
// and returns false when the text is not what it should be; then all others do too.
class Json {
public:
    explicit Json(std::string_view text) : text_(text) {}

    bool at_end() {
        space();
        return ok_ && text_.empty();
    }

    // member(key) takes the member's value.
    template <class F>
    bool object(F member) {
        if (!enter('{')) return false;
        if (!take('}')) {
            do {
                std::string key;
                if (!string(&key) || !expect(':') || !member(key)) return fail();
            } while (take(','));
            if (!expect('}')) return false;
        }
        depth_--;
        return ok_;
    }

    // element() takes the element.
    template <class F>
    bool array(F element) {
        if (!enter('[')) return false;
        if (!take(']')) {
            do {
                if (!element()) return fail();
            } while (take(','));
            if (!expect(']')) return false;
        }
        depth_--;
        return ok_;
    }

    // Characters outside ASCII become '?': nothing that is used here may have any.
    bool string(std::string* out) {
        if (!expect('"')) return false;
        while (!text_.empty()) {
            char c = next();
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return fail();
            if (c == '\\') {
                if (text_.empty()) return fail();
                c = next();
                switch (c) {
                case '"': case '\\': case '/': break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case 'u': {
                    if (text_.size() < 4) return fail();
                    unsigned code = 0;
                    for (int i = 0; i < 4; i++) {
                        const wchar_t h = static_cast<unsigned char>(next());
                        if (!is_hex(h)) return fail();
                        code = code * 16 + static_cast<unsigned>(is_digit(h) ? h - L'0' : (h | 0x20) - L'a' + 10);
                    }
                    c = code < 0x80 ? static_cast<char>(code) : '?';
                    break;
                }
                default: return fail();
                }
            } else if (static_cast<unsigned char>(c) >= 0x80) {
                c = '?';
            }
            if (out) out->push_back(c);
        }
        return fail();
    }

    // As above; null leaves `out` empty.
    bool string_or_null(std::string* out) { return peek() == '"' ? string(out) : word("null"); }

    bool boolean(bool& out) {
        out = peek() == 't';
        return word(out ? "true" : "false");
    }

    bool whole_number(uint64_t& out) {
        space();
        size_t n = 0;
        uint64_t value = 0;
        while (n < text_.size() && is_digit(static_cast<unsigned char>(text_[n]))) {
            if (n == 18) return fail();
            value = value * 10 + static_cast<uint64_t>(text_[n++] - '0');
        }
        if (n == 0) return fail();
        text_.remove_prefix(n);
        out = value;
        return ok_;
    }

    // Takes any value.
    bool skip() {
        switch (peek()) {
        case '{': return object([this](const std::string&) { return skip(); });
        case '[': return array([this] { return skip(); });
        case '"': return string(nullptr);
        case 't': return word("true");
        case 'f': return word("false");
        case 'n': return word("null");
        default: break;
        }
        size_t n = text_.find_first_not_of("0123456789+-.eE");
        if (n == std::string_view::npos) n = text_.size();
        if (n == 0) return fail();
        text_.remove_prefix(n);
        return ok_;
    }

private:
    bool fail() {
        ok_ = false;
        text_ = {};
        return false;
    }
    char next() {
        const char c = text_[0];
        text_.remove_prefix(1);
        return c;
    }
    void space() {
        while (!text_.empty() && (text_[0] == ' ' || text_[0] == '\t' || text_[0] == '\n' || text_[0] == '\r')) {
            text_.remove_prefix(1);
        }
    }
    char peek() {
        space();
        return text_.empty() ? '\0' : text_[0];
    }
    bool take(char c) {
        if (peek() != c || !ok_) return false;
        text_.remove_prefix(1);
        return true;
    }
    bool expect(char c) { return take(c) || fail(); }
    bool enter(char c) { return expect(c) && (++depth_ <= 32 || fail()); }
    bool word(std::string_view w) {
        space();
        if (!ok_ || text_.substr(0, w.size()) != w) return fail();
        text_.remove_prefix(w.size());
        return true;
    }

    std::string_view text_;
    int depth_ = 0;
    bool ok_ = true;
};

// Tags and file names go into an address: only what needs no escaping is accepted.
bool plain_name(std::string_view name) {
    if (name.empty() || name.size() > 200 || name[0] == '.') return false;
    for (const char c : name) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!letter && !(c >= '0' && c <= '9') && c != '.' && c != '-' && c != '_') return false;
    }
    return true;
}

// Only for text of plain_name.
std::wstring widen(std::string_view ascii) { return std::wstring(ascii.begin(), ascii.end()); }

// "sha256:" and 64 hexadecimal digits.
bool parse_digest(std::string_view text, uint8_t (&sha256)[32]) {
    constexpr std::string_view prefix = "sha256:";
    if (text.size() != prefix.size() + 64 || text.substr(0, prefix.size()) != prefix) return false;
    text.remove_prefix(prefix.size());
    for (size_t i = 0; i < 64; i++) {
        const wchar_t c = static_cast<unsigned char>(text[i]);
        if (!is_hex(c)) return false;
        const int digit = is_digit(c) ? c - L'0' : (c | 0x20) - L'a' + 10;
        sha256[i / 2] = static_cast<uint8_t>(i % 2 ? sha256[i / 2] | digit : digit << 4);
    }
    return true;
}

// The releases that may be offered, from the answer to /repos/OWNER/REPO/releases.
// Left out: drafts, tags that are not a version, pre-releases unless asked for. Of a
// release, files without a checksum or not completely uploaded are left out.
bool parse_releases(std::string_view answer, bool prereleases, std::vector<Release>& releases) {
    Json json(answer);
    const bool ok = json.array([&] {
        Release release;
        std::string tag;
        bool draft = false, prerelease = false;
        const bool read = json.object([&](const std::string& key) {
            if (key == "tag_name") return json.string(&tag);
            if (key == "draft") return json.boolean(draft);
            if (key == "prerelease") return json.boolean(prerelease);
            if (key != "assets") return json.skip();
            return json.array([&] {
                Asset asset;
                std::string name, state, digest;
                const bool read_asset = json.object([&](const std::string& field) {
                    if (field == "name") return json.string(&name);
                    if (field == "state") return json.string(&state);
                    if (field == "digest") return json.string_or_null(&digest);
                    if (field == "size") return json.whole_number(asset.size);
                    return json.skip();
                });
                if (read_asset && plain_name(name) && state == "uploaded" && parse_digest(digest, asset.sha256)) {
                    asset.name = widen(name);
                    release.assets.push_back(std::move(asset));
                }
                return read_asset;
            });
        });
        Version version;
        if (!read) return false;
        if (draft || !plain_name(tag)) return true;
        release.tag = widen(tag);
        if (!parse_version(release.tag, version)) return true;
        if ((prerelease || !version.pre.empty()) && !prereleases) return true;
        release.version = release.tag.substr(is_digit(release.tag[0]) ? 0 : 1);
        releases.push_back(std::move(release));
        return true;
    });
    return ok && json.at_end();
}

// The newest release if it is newer than `current`, else null.
const Release* newer_release(const std::vector<Release>& releases, const Version& current) {
    const Release* best = nullptr;
    Version best_version = current;
    for (const Release& release : releases) {
        Version version;
        if (parse_version(release.tag, version) && compare(version, best_version) > 0) {
            best = &release;
            best_version = std::move(version);
        }
    }
    return best;
}

const Asset* find_asset(const Release& release, const std::wstring& name) {
    for (const Asset& asset : release.assets) {
        if (asset.name == name) return &asset;
    }
    return nullptr;
}

// ---- files and SHA-256 -----------------------------------------------------

struct Handle {
    HANDLE h;
    explicit Handle(HANDLE handle) : h(handle) {}
    ~Handle() { close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
    void close() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
};

bool exists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

class Sha256 {
public:
    Sha256() { ok_ = BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash_, nullptr, 0, nullptr, 0, 0) == 0; }
    ~Sha256() {
        if (hash_) BCryptDestroyHash(hash_);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    void add(const void* data, DWORD size) {
        ok_ = ok_ && BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void*>(data)), size, 0) == 0;
    }
    // Call it once, at the end.
    bool is(const uint8_t (&expected)[32]) {
        uint8_t result[32] = {};
        ok_ = ok_ && BCryptFinishHash(hash_, result, sizeof(result), 0) == 0;
        return ok_ && std::memcmp(result, expected, sizeof(result)) == 0;
    }

private:
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool ok_ = false;
};

bool file_is(const std::wstring& path, const Asset& asset) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    LARGE_INTEGER size = {};
    if (!file || !GetFileSizeEx(file.h, &size) || static_cast<uint64_t>(size.QuadPart) != asset.size) return false;
    Sha256 hash;
    std::vector<uint8_t> buffer(64 * 1024);
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(file.h, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) return false;
        if (read == 0) break;
        hash.add(buffer.data(), read);
    }
    return hash.is(asset.sha256);
}

// A file that only exists while it is open. Made beside the program's files, it shows
// whether the folder can be written to, and keeps a second copy from updating.
HANDLE open_lock(const std::wstring& path, DWORD& error) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) error = GetLastError();
    return file;
}

Status lock_failure(DWORD error) { return error == ERROR_SHARING_VIOLATION ? Status::Busy : Status::NoAccess; }

// ---- the network -----------------------------------------------------------

struct Internet {
    HINTERNET h;
    explicit Internet(HINTERNET handle) : h(handle) {}
    ~Internet() {
        if (h) WinHttpCloseHandle(h);
    }
    Internet(const Internet&) = delete;
    Internet& operator=(const Internet&) = delete;
};

// Gets the next piece of a download; false stops it.
using Sink = std::function<bool(const void* data, DWORD size)>;

bool github_host(std::wstring_view host) {
    constexpr std::wstring_view files = L".githubusercontent.com";
    return host == L"api.github.com" || host == L"github.com" ||
           (host.size() > files.size() && host.substr(host.size() - files.size()) == files);
}

// Where the answer came from, after redirections.
bool came_from_github(HINTERNET request) {
    DWORD size = 0;
    WinHttpQueryOption(request, WINHTTP_OPTION_URL, nullptr, &size);
    std::vector<wchar_t> url(size / sizeof(wchar_t) + 1);
    if (size == 0 || !WinHttpQueryOption(request, WINHTTP_OPTION_URL, url.data(), &size)) return false;
    URL_COMPONENTS parts = {};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.data(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) return false;
    return github_host(std::wstring_view(parts.lpszHostName, parts.dwHostNameLength));
}

// GET over HTTPS, with Windows' proxy settings and certificate check.
Status http_get(const std::wstring& host, const std::wstring& path, const std::wstring& agent,
                const std::atomic<bool>& cancel, const Sink& sink, DWORD& error) {
    const auto failed = [&](Status status) {
        error = GetLastError();
        return cancel ? Status::Cancelled : status;
    };
    Internet session(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                 WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h) return failed(Status::Offline);
    WinHttpSetTimeouts(session.h, 10000, 10000, 15000, 30000);
    Internet connection(WinHttpConnect(session.h, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection.h) return failed(Status::Offline);
    Internet request(WinHttpOpenRequest(connection.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.h) return failed(Status::Offline);
    DWORD features = WINHTTP_DISABLE_COOKIES;
    WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &features, sizeof(features));
    // Windows' default as well: never from HTTPS to HTTP.
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (!WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects))) {
        return failed(Status::Offline);
    }
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        return failed(Status::Offline);
    }

    DWORD code = 0, size = sizeof(code);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX)) {
        return failed(Status::Offline);
    }
    if (code != 200) {
        error = code;
        if (code == 403 || code == 429) return Status::RateLimited;
        return code == 404 ? Status::NotFound : Status::ServerError;
    }
    if (!came_from_github(request.h)) return Status::BadAnswer;

    std::vector<uint8_t> buffer(64 * 1024);
    for (;;) {
        DWORD read = 0;
        if (cancel) return Status::Cancelled;
        if (!WinHttpReadData(request.h, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
            return failed(Status::Offline);
        }
        if (read == 0) return Status::Idle; // all of it is there
        if (!sink(buffer.data(), read)) return Status::Cancelled;
    }
}

// The tests put a stand-in here.
Status (*g_get)(const std::wstring& host, const std::wstring& path, const std::wstring& agent,
                const std::atomic<bool>& cancel, const Sink& sink, DWORD& error) = http_get;

// Names the program, not its version and nothing about the computer.
std::wstring agent_of(const Config& config) { return config.repo + L"-update"; }

// ---- replacing files -------------------------------------------------------

// A running program or a loaded DLL cannot be overwritten or deleted, but it can be
// renamed. So the old file gets another name, and the new one takes its place.
struct Swap {
    std::wstring path;
    std::wstring old; // the name the old file was given
};

std::wstring fresh_name(const std::wstring& path) { return path + L".new"; }

std::wstring old_name(const std::wstring& path, int number) {
    return path + L".old" + (number > 1 ? std::to_wstring(number) : std::wstring());
}
constexpr int max_old = 9;

// Renames without overwriting. A virus scanner may have a new file open for a moment,
// so it tries again for half a second.
bool move_file(const std::wstring& from, const std::wstring& to, DWORD& error) {
    for (int attempt = 0;; attempt++) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
        error = GetLastError();
        if ((error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) || attempt == 5) return false;
        Sleep(100);
    }
}

// Puts the old files back, the last replaced first.
bool restore(std::vector<Swap>& done, DWORD& error) {
    bool all = true;
    while (!done.empty()) {
        const Swap swap = std::move(done.back());
        done.pop_back();
        const std::wstring fresh = fresh_name(swap.path);
        DeleteFileW(fresh.c_str());
        DWORD ignored = 0;
        if (exists(swap.path)) move_file(swap.path, fresh, ignored);
        if (!move_file(swap.old, swap.path, error)) {
            all = false;
            move_file(fresh, swap.path, ignored); // rather the new file than none
        }
        DeleteFileW(fresh.c_str());
    }
    return all;
}

// Puts path.new in the place of each path: all of them or none. The first path, the
// program whose version decides, is the last: if the power fails in between, the
// program is still the old one and the update is offered again.
Status replace_files(const std::vector<std::wstring>& paths, std::vector<Swap>& done, DWORD& error) {
    for (size_t i = paths.size(); i-- > 0;) {
        Swap swap;
        swap.path = paths[i];
        for (int n = 1; n <= max_old; n++) {
            swap.old = old_name(swap.path, n);
            DeleteFileW(swap.old.c_str()); // fails if a program still runs from it
            if (!exists(swap.old)) break;
        }
        bool ok = move_file(swap.path, swap.old, error);
        if (ok) {
            done.push_back(swap);
            ok = move_file(fresh_name(swap.path), swap.path, error);
        }
        if (!ok) {
            DWORD second = 0;
            if (restore(done, second)) return Status::ReplaceFailed;
            error = second;
            return Status::RestoreFailed;
        }
    }
    return Status::Installed;
}

void delete_fresh(const std::vector<std::wstring>& paths) {
    for (const std::wstring& path : paths) DeleteFileW(fresh_name(path).c_str());
}

void remove_leftovers(const Config& config) {
    bool any = false;
    for (const File& file : config.files) {
        any = any || exists(fresh_name(file.path));
        for (int n = 1; n <= max_old && !any; n++) any = exists(old_name(file.path, n));
    }
    if (!any) return;
    DWORD ignored = 0;
    Handle lock(open_lock(config.files[0].path + L".lock", ignored));
    if (!lock) return; // an update is running, or the folder cannot be written to
    for (const File& file : config.files) {
        // The power failed between the two renames: the file is missing.
        if (!exists(file.path) && exists(old_name(file.path, 1))) move_file(old_name(file.path, 1), file.path, ignored);
        DeleteFileW(fresh_name(file.path).c_str());
        for (int n = 1; n <= max_old; n++) DeleteFileW(old_name(file.path, n).c_str());
    }
}

// ---- when the last check was -----------------------------------------------

constexpr uint64_t hour = 36000000000; // in FILETIME's units

std::wstring default_stamp(const std::wstring& repo) {
    wchar_t folder[MAX_PATH] = L"";
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", folder, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    return std::wstring(folder) + L"\\" + repo + L"\\update-check";
}

bool set_stamp(HANDLE file, uint64_t time) {
    FILETIME written = {static_cast<DWORD>(time), static_cast<DWORD>(time >> 32)};
    return SetFileTime(file, nullptr, nullptr, &written) != 0;
}

uint64_t now() {
    FILETIME time = {};
    GetSystemTimeAsFileTime(&time);
    return static_cast<uint64_t>(time.dwHighDateTime) << 32 | time.dwLowDateTime;
}

// True for one caller in `hours` hours. False when the time cannot be noted: then it
// is better not to check than to check at every start.
bool claim_check(const std::wstring& stamp, unsigned hours) {
    if (stamp.empty()) return false;
    const size_t slash = stamp.find_last_of(L'\\');
    if (slash != std::wstring::npos) CreateDirectoryW(stamp.substr(0, slash).c_str(), nullptr);
    Handle file(CreateFileW(stamp.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    const bool first = GetLastError() != ERROR_ALREADY_EXISTS;
    if (!file) return false;
    FILETIME written = {};
    if (!GetFileTime(file.h, nullptr, nullptr, &written)) return false;
    const uint64_t last = static_cast<uint64_t>(written.dwHighDateTime) << 32 | written.dwLowDateTime;
    const uint64_t current = now();
    if (!first && last <= current && current - last < hours * hour) return false;
    return set_stamp(file.h, current);
}

// After a check without an answer: the next one may be in an hour.
void check_again_soon(const std::wstring& stamp, unsigned hours) {
    Handle file(CreateFileW(stamp.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    if (file && hours > 1) set_stamp(file.h, now() - (hours - 1) * hour);
}

// ---- the check and the installation ----------------------------------------

struct Control {
    std::atomic<bool> cancel{false};
    SRWLOCK replacing = SRWLOCK_INIT; // held while files are renamed
};

struct Job {
    std::wstring path;
    const Asset* asset;
};

// What the release has for the installed files.
Status plan(const Config& config, const Release& release, std::vector<Job>& jobs) {
    for (const File& file : config.files) {
        if (!exists(file.path)) continue;
        const Asset* asset = find_asset(release, file.asset);
        if (!asset) return Status::MissingFile;
        jobs.push_back({file.path, asset});
    }
    return jobs.empty() ? Status::NoFiles : Status::Available;
}

bool known_version(const Config& config, Version& version) {
    return parse_version(config.version, version) && (version.number[0] || version.number[1] || version.number[2]);
}

State run_check(const Config& config, const Control& control) {
    State state;
    Version current;
    if (!known_version(config, current)) {
        state.status = Status::UnknownVersion;
        return state;
    }

    std::string answer;
    const std::wstring path = L"/repos/" + config.owner + L"/" + config.repo + L"/releases?per_page=20";
    const Sink keep = [&](const void* data, DWORD size) {
        if (answer.size() + size > 8 * 1024 * 1024) return false;
        answer.append(static_cast<const char*>(data), size);
        return true;
    };
    state.status = g_get(L"api.github.com", path, agent_of(config), control.cancel, keep, state.error);
    if (state.status != Status::Idle) {
        if (state.status == Status::Cancelled && !control.cancel) state.status = Status::BadAnswer; // far too long
        return state;
    }

    std::vector<Release> releases;
    if (!parse_releases(answer, config.prereleases, releases)) {
        state.status = Status::BadAnswer;
        return state;
    }
    const Release* release = newer_release(releases, current);
    if (!release) {
        state.status = Status::UpToDate;
        return state;
    }
    state.release = *release;
    state.release.page = L"https://github.com/" + config.owner + L"/" + config.repo + L"/releases/tag/" + release->tag;

    std::vector<Job> jobs;
    state.status = plan(config, state.release, jobs);
    if (state.status != Status::Available) return state;
    bool all_new = true;
    state.writable = true;
    for (const Job& job : jobs) {
        all_new = all_new && file_is(job.path, *job.asset);
        // A name of its own, so that it cannot be taken for an update by another copy.
        DWORD error = 0;
        Handle probe(open_lock(job.path + L".probe", error));
        if (!probe && error != ERROR_SHARING_VIOLATION) state.writable = false;
    }
    if (all_new) state.status = Status::RestartNeeded;
    return state;
}

// Saves the release's file as path.new and compares it with the checksum.
Status download(const Config& config, const Release& release, const Job& job, const Control& control, DWORD& error) {
    const std::wstring fresh = fresh_name(job.path);
    Handle file(CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) {
        error = GetLastError();
        return Status::NoAccess;
    }
    Sha256 hash;
    uint64_t size = 0;
    Status stopped = Status::Cancelled;
    const Sink save = [&](const void* data, DWORD count) {
        size += count;
        if (size > job.asset->size) {
            stopped = Status::BadDownload;
            return false;
        }
        hash.add(data, count);
        DWORD written = 0;
        if (WriteFile(file.h, data, count, &written, nullptr) && written == count) return true;
        error = GetLastError();
        stopped = Status::WriteFailed;
        return false;
    };
    const std::wstring path = L"/" + config.owner + L"/" + config.repo + L"/releases/download/" + release.tag + L"/" + job.asset->name;
    const Status status = g_get(L"github.com", path, agent_of(config), control.cancel, save, error);
    if (status == Status::Cancelled) return control.cancel ? Status::Cancelled : stopped;
    if (status != Status::Idle) return status;
    if (size != job.asset->size || !hash.is(job.asset->sha256)) return Status::BadDownload;
    if (!FlushFileBuffers(file.h)) {
        error = GetLastError();
        return Status::WriteFailed;
    }
    return Status::Idle;
}

State run_install(const Config& config, const Release& release, Control& control, std::vector<Swap>& done) {
    State state;
    state.release = release;
    Version current, next;
    std::vector<Job> jobs;
    state.status = plan(config, release, jobs);
    if (state.status != Status::Available) return state;
    if (!known_version(config, current) || !parse_version(release.tag, next) || compare(next, current) <= 0) {
        state.status = Status::UpToDate; // never to an older version
        return state;
    }

    Handle lock(open_lock(config.files[0].path + L".lock", state.error));
    if (!lock) {
        state.status = lock_failure(state.error);
        return state;
    }

    std::vector<std::wstring> paths;
    for (const Job& job : jobs) {
        if (file_is(job.path, *job.asset)) continue; // another copy of the program has updated it
        paths.push_back(job.path);
        state.status = download(config, release, job, control, state.error);
        if (state.status != Status::Idle) {
            delete_fresh(paths);
            return state;
        }
    }

    AcquireSRWLockExclusive(&control.replacing);
    state.status = control.cancel ? Status::Cancelled : replace_files(paths, done, state.error);
    ReleaseSRWLockExclusive(&control.replacing);
    if (state.status != Status::Installed) delete_fresh(paths);
    return state;
}

} // namespace

// ---- Updater ---------------------------------------------------------------

struct Updater::Shared {
    Config config;
    Control control;
    mutable SRWLOCK lock = SRWLOCK_INIT; // for the two below
    State state;
    bool busy = false;
    std::vector<Swap> done; // of the last installation; only touched while busy is set
};

struct Updater::Task {
    std::shared_ptr<Shared> shared;
    Work work;
    HWND window;
    UINT message;
    unsigned hours;
};

Updater::Updater(Config config) : shared_(std::make_shared<Shared>()) {
    if (config.stamp.empty()) config.stamp = default_stamp(config.repo);
    shared_->config = std::move(config);
}

Updater::~Updater() {
    shared_->control.cancel = true;
    // The thread keeps `shared` alive. It may wait for the network until the process
    // ends, but from here on it replaces nothing and posts nothing.
    AcquireSRWLockExclusive(&shared_->control.replacing);
    ReleaseSRWLockExclusive(&shared_->control.replacing);
    AcquireSRWLockExclusive(&shared_->lock);
    ReleaseSRWLockExclusive(&shared_->lock);
}

unsigned __stdcall Updater::run(void* parameter) {
    const std::unique_ptr<Task> task(static_cast<Task*>(parameter));
    Shared& shared = *task->shared;
    const Config& config = shared.config;
    State state;
    bool report = true;
    switch (task->work) {
    case Work::CheckIfDue:
        report = claim_check(config.stamp, task->hours);
        if (!report) break;
        state = run_check(config, shared.control);
        if (state.status == Status::Offline || state.status == Status::RateLimited || state.status == Status::ServerError) {
            check_again_soon(config.stamp, task->hours);
        }
        break;
    case Work::Check:
        state = run_check(config, shared.control);
        break;
    case Work::Install:
        // state.release does not change while busy is set.
        shared.done.clear();
        state = run_install(config, shared.state.release, shared.control, shared.done);
        break;
    }
    AcquireSRWLockExclusive(&shared.lock);
    if (report) shared.state = std::move(state);
    shared.busy = false;
    if (report && task->window && !shared.control.cancel) PostMessageW(task->window, task->message, 0, 0);
    ReleaseSRWLockExclusive(&shared.lock);
    return 0;
}

bool Updater::start(Work work, HWND window, UINT message, unsigned hours) {
    Shared& shared = *shared_;
    AcquireSRWLockExclusive(&shared.lock);
    const bool possible = !shared.busy && (work != Work::Install || !shared.state.release.tag.empty());
    if (possible) shared.busy = true;
    ReleaseSRWLockExclusive(&shared.lock);
    if (!possible) return false;

    auto task = std::make_unique<Task>(Task{shared_, work, window, message, hours});
    const uintptr_t thread = _beginthreadex(nullptr, 0, &Updater::run, task.get(), 0, nullptr);
    if (!thread) {
        AcquireSRWLockExclusive(&shared.lock);
        shared.busy = false;
        ReleaseSRWLockExclusive(&shared.lock);
        return false;
    }
    task.release(); // run() has it now
    CloseHandle(reinterpret_cast<HANDLE>(thread));
    return true;
}

bool Updater::check(HWND window, UINT message) { return start(Work::Check, window, message, 0); }

bool Updater::check_if_due(HWND window, UINT message, unsigned hours) {
    return start(Work::CheckIfDue, window, message, hours);
}

bool Updater::install(HWND window, UINT message) { return start(Work::Install, window, message, 0); }

bool Updater::busy() const {
    AcquireSRWLockShared(&shared_->lock);
    const bool busy = shared_->busy;
    ReleaseSRWLockShared(&shared_->lock);
    return busy;
}

State Updater::state() const {
    AcquireSRWLockShared(&shared_->lock);
    State state = shared_->state;
    ReleaseSRWLockShared(&shared_->lock);
    return state;
}

bool Updater::roll_back() {
    if (busy() || state().status != Status::Installed || shared_->done.empty()) return false;
    DWORD error = 0;
    Handle lock(open_lock(shared_->config.files[0].path + L".lock", error));
    if (!lock) return false;
    const bool restored = restore(shared_->done, error);
    AcquireSRWLockExclusive(&shared_->lock);
    shared_->state.status = restored ? Status::Available : Status::RestoreFailed;
    shared_->state.writable = true;
    shared_->state.error = error;
    ReleaseSRWLockExclusive(&shared_->lock);
    return restored;
}

void Updater::clean_up() {
    if (!busy() && !shared_->config.files.empty()) remove_leftovers(shared_->config);
}

} // namespace ghupdate
