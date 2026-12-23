#include "config.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

std::wstring config_path() {
    wchar_t buf[MAX_PATH];
    DWORD   n = GetEnvironmentVariableW(L"FARTERM_CONFIG", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return std::wstring(buf, n);

    n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    std::wstring       path(buf, n);
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    path.resize(slash + 1);
    return path + L"farterm.ini";
}

namespace {

constexpr DWORD  kMaxConfigBytes = 256 * 1024;
constexpr size_t kMaxProfiles = 32;
constexpr size_t kMaxVariables = 256; // in one [env] section

// The whole file. An editor may have it open.
bool read_bytes(const std::wstring& path, std::string& bytes) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool          ok = GetFileSizeEx(file, &size) && size.QuadPart <= kMaxConfigBytes;
    if (ok && size.QuadPart > 0) {
        bytes.resize(static_cast<size_t>(size.QuadPart));
        DWORD got = 0;
        ok = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) != FALSE;
        bytes.resize(ok ? got : 0);
    }
    CloseHandle(file);
    return ok;
}

// What the byte order mark takes at the start of a file, if it has one.
size_t mark_length(const std::string& bytes) {
    return bytes.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
}

// The file as text: it is UTF-8, with or without that mark.
bool read_text(const std::wstring& path, std::wstring& text) {
    std::string bytes;
    if (!read_bytes(path, bytes)) return false;
    const size_t skip = mark_length(bytes);
    const int    in_len = static_cast<int>(bytes.size() - skip);
    if (in_len <= 0) return true;
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data() + skip, in_len, nullptr, 0);
    if (n <= 0) return false;
    text.resize(static_cast<size_t>(n));
    MultiByteToWideChar(CP_UTF8, 0, bytes.data() + skip, in_len, text.data(), n);
    return true;
}

std::string to_utf8(const std::wstring& text) {
    const int   in_len = static_cast<int>(text.size());
    const int   n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), in_len, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(std::max(n, 0)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, text.c_str(), in_len, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring trim(const std::wstring& s) {
    const wchar_t* const blanks = L" \t\r\n";
    const size_t         first = s.find_first_not_of(blanks);
    if (first == std::wstring::npos) return {};
    return s.substr(first, s.find_last_not_of(blanks) - first + 1);
}

std::wstring lower(std::wstring s) {
    for (wchar_t& ch : s)
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    return s;
}

bool parse_int(const std::wstring& value, int low, int high, int& out) {
    if (value.empty()) return false;
    wchar_t*   end = nullptr;
    const long n = std::wcstol(value.c_str(), &end, 10);
    if (*end != L'\0' || n < low || n > high) return false;
    out = static_cast<int>(n);
    return true;
}

bool parse_bool(const std::wstring& value, bool& out) {
    const std::wstring v = lower(value);
    if (v == L"1" || v == L"true" || v == L"yes" || v == L"on") {
        out = true;
        return true;
    }
    if (v == L"0" || v == L"false" || v == L"no" || v == L"off") {
        out = false;
        return true;
    }
    return false;
}

// RRGGBB, with or without a leading '#'.
bool parse_color(const std::wstring& value, uint32_t& out) {
    const size_t start = (!value.empty() && value[0] == L'#') ? 1 : 0;
    if (value.size() - start != 6) return false;
    uint32_t rgb = 0;
    for (size_t i = start; i < value.size(); ++i) {
        const wchar_t ch = value[i];
        uint32_t      digit;
        if (ch >= L'0' && ch <= L'9')
            digit = static_cast<uint32_t>(ch - L'0');
        else if (ch >= L'a' && ch <= L'f')
            digit = static_cast<uint32_t>(ch - L'a' + 10);
        else if (ch >= L'A' && ch <= L'F')
            digit = static_cast<uint32_t>(ch - L'A' + 10);
        else
            return false;
        rgb = (rgb << 4) | digit;
    }
    out = rgb;
    return true;
}

template <typename Look>
struct LookName {
    const wchar_t* name;
    Look           look;
};
constexpr LookName<CursorLook> kCursorLooks[] = {
    {L"block", CursorLook::Block},     {L"soft", CursorLook::Soft},           {L"half", CursorLook::Half},
    {L"outline", CursorLook::Outline}, {L"underline", CursorLook::Underline}, {L"bar", CursorLook::Bar}};
constexpr LookName<FrameLines> kFrameLines[] = {
    {L"normal", FrameLines::Normal}, {L"tight", FrameLines::Tight}, {L"wide", FrameLines::Wide}, {L"bold", FrameLines::Bold}};
constexpr LookName<bool> kCorners[] = {{L"square", false}, {L"round", true}};

template <typename Look, size_t N>
bool parse_look(const std::wstring& value, const LookName<Look> (&looks)[N], Look& out) {
    const std::wstring v = lower(value);
    for (const auto& l : looks)
        if (v == l.name) {
            out = l.look;
            return true;
        }
    return false;
}

// A folder as written: quotes are not needed but allowed, and so is %USERPROFILE%.
std::wstring folder(const std::wstring& value) {
    const size_t quotes = value.size() >= 2 && value.front() == L'"' && value.back() == L'"' ? 1 : 0;
    return expand_variables(value.substr(quotes, value.size() - 2 * quotes));
}

// `name` is the key as written; `key` is the same in lower case.
void apply(Config& cfg, const std::wstring& section, const std::wstring& name, const std::wstring& key,
           const std::wstring& value) {
    if (section == L"profiles") {
        if (value.empty()) return;
        for (TabProfile& profile : cfg.profiles)
            if (lower(profile.name) == key) { // a repeated name replaces the earlier line
                profile.command = value;
                return;
            }
        if (cfg.profiles.size() < kMaxProfiles) cfg.profiles.push_back(TabProfile{name, value, {}});
    } else if (section == L"tabs") {
        if (key == L"new") {
            cfg.new_tab = value;
        } else if (key == L"last") {
            cfg.last_tab = value;
        } else if (key == L"confirm_close") {
            parse_bool(value, cfg.confirm_close);
        } else if (key == L"previews") {
            parse_bool(value, cfg.previews);
        } else if (key == L"open") {
            cfg.open.clear();
            for (size_t pos = 0; pos <= value.size();) {
                size_t comma = value.find(L',', pos);
                if (comma == std::wstring::npos) comma = value.size();
                const std::wstring item = trim(value.substr(pos, comma - pos));
                if (!item.empty() && cfg.open.size() < kMaxProfiles) cfg.open.push_back(item);
                pos = comma + 1;
            }
        }
    } else if (section == L"font") {
        if (key == L"family") {
            cfg.font_family = value;
        } else if (key == L"size") {
            wchar_t*     end = nullptr;
            const double pt = std::wcstod(value.c_str(), &end);
            if (!value.empty() && *end == L'\0' && pt >= 6.0 && pt <= 72.0) cfg.font_pt = static_cast<float>(pt);
        }
    } else if (section == L"window") {
        if (key == L"cols")
            parse_int(value, 20, 500, cfg.cols);
        else if (key == L"rows")
            parse_int(value, 5, 200, cfg.rows);
        else if (key == L"maximized")
            parse_bool(value, cfg.maximized);
        else if (key == L"dim")
            parse_int(value, 0, 90, cfg.dim);
    } else if (section == L"colors") {
        if (key == L"foreground") {
            parse_color(value, cfg.term.fg);
        } else if (key == L"background") {
            parse_color(value, cfg.term.bg);
        } else if (key.size() > 5 && key.compare(0, 5, L"color") == 0) {
            int index = -1;
            if (parse_int(key.substr(5), 0, 15, index)) parse_color(value, cfg.term.palette[index]);
        }
    } else if (section == L"cursor") {
        if (key == L"look")
            parse_look(value, kCursorLooks, cfg.cursor_look);
        else if (key == L"color")
            cfg.cursor_colored = parse_color(value, cfg.cursor_color);
        else if (key == L"blink")
            parse_bool(value, cfg.cursor_blink);
        else if (key == L"blink_ms")
            parse_int(value, 100, 5000, cfg.cursor_blink_ms);
    } else if (section == L"frames") {
        if (key == L"lines")
            parse_look(value, kFrameLines, cfg.frame_lines);
        else if (key == L"corners")
            parse_look(value, kCorners, cfg.frame_round);
    } else if (section == L"selection") {
        if (key == L"copy_on_select") parse_bool(value, cfg.copy_on_select);
        else if (key == L"confirm_paste") parse_bool(value, cfg.confirm_paste);
    } else if (section == L"terminal") {
        if (key == L"scrollback")
            parse_int(value, 0, 1000000, cfg.term.scrollback);
        else if (key == L"command")
            cfg.command = value;
    } else if (section == L"far") {
        if (key == L"view")
            parse_bool(value, cfg.far_view);
        else if (key == L"view_pause")
            parse_int(value, 0, 2000, cfg.far_view_pause);
    } else if (section == L"update") {
        bool yes = false;
        if (key == L"check" && parse_bool(value, yes)) cfg.update_check = yes ? UpdateCheck::Yes : UpdateCheck::No;
    }
}

} // namespace

bool load_config(Config& cfg) {
    std::wstring text;
    if (!read_text(config_path(), text)) return false;

    std::vector<std::pair<std::wstring, std::wstring>> folders; // the profiles they are for may come later
    std::vector<std::pair<std::wstring, Environment>>  variables; // [env name]: the same
    std::wstring                                       section;
    for (size_t pos = 0; pos < text.size();) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        const std::wstring line = trim(text.substr(pos, eol - pos));
        pos = eol + 1;

        if (line.empty() || line[0] == L';' || line[0] == L'#') continue;
        if (line[0] == L'[') {
            const size_t close = line.find(L']');
            section = close == std::wstring::npos ? std::wstring() : lower(trim(line.substr(1, close - 1)));
            continue;
        }
        const size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        const std::wstring name = trim(line.substr(0, eq));
        if (section == L"folders") {
            folders.emplace_back(lower(name), folder(trim(line.substr(eq + 1))));
        } else if (section == L"env" || section.compare(0, 4, L"env ") == 0 || section.compare(0, 4, L"env\t") == 0) {
            if (name.empty()) continue;
            const std::wstring profile = trim(section.substr(3)); // empty: [env], for every tab
            if (variables.empty() || variables.back().first != profile) variables.emplace_back(profile, Environment());
            Environment& env = variables.back().second;
            if (env.size() < kMaxVariables) env.emplace_back(name, trim(line.substr(eq + 1)));
        } else
            apply(cfg, section, name, lower(name), trim(line.substr(eq + 1)));
    }
    for (const auto& [name, dir] : folders)
        for (TabProfile& profile : cfg.profiles)
            if (lower(profile.name) == name) profile.dir = dir;
    for (const auto& [name, env] : variables) { // a section may be there more than once: each adds to it
        Environment* to = name.empty() ? &cfg.env : nullptr;
        for (TabProfile& profile : cfg.profiles)
            if (!to && lower(profile.name) == name) to = &profile.env;
        for (size_t i = 0; to && i < env.size() && to->size() < kMaxVariables; ++i) to->push_back(env[i]);
    }
    return true;
}

std::wstring expand_variables(const std::wstring& text) {
    const DWORD n = ExpandEnvironmentStringsW(text.c_str(), nullptr, 0); // with the ending zero
    if (n == 0) return text;
    std::wstring out(n, L'\0');
    const DWORD  got = ExpandEnvironmentStringsW(text.c_str(), out.data(), n);
    if (got == 0 || got > n) return text;
    out.resize(got - 1);
    return out;
}

// Adds a line at the end of a section: after its last line that is not blank.
// A section that is not there yet is made, after the section `after` or at the
// end. In the file's own bytes: nothing else in it changes.
// With a `key` the line is that key's: one that is there already is replaced.
static void put_line(std::string& file, const std::string& section, const std::string& after, const std::string& line,
                     const std::string& key = std::string()) {
    size_t      old = std::string::npos; // the key's last line, the one that counts
    size_t      old_end = 0;
    size_t      at = std::string::npos;       // where the line goes...
    size_t      at_after = std::string::npos; // ...or the section, if there is none
    std::string current;
    for (size_t pos = mark_length(file); pos < file.size();) {
        size_t eol = file.find('\n', pos);
        eol = eol == std::string::npos ? file.size() : eol + 1;
        const size_t first = file.find_first_not_of(" \t\r\n", pos);
        pos = eol;
        if (first >= eol) continue; // blank
        if (file[first] == '[') {
            current.clear();
            for (const char ch : file.substr(first + 1, eol - first - 1)) {
                if (ch == ']') break;
                if (ch != ' ' && ch != '\t') current += ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
            }
        }
        if (current == section && !key.empty()) {
            size_t same = 0;
            while (same < key.size() && (file[first + same] | 0x20) == key[same]) ++same; // keys are plain letters
            const size_t next = file.find_first_not_of(" \t", first + same);
            if (same == key.size() && next < eol && file[next] == '=') {
                old = first;
                old_end = eol;
                while (old_end > old && (file[old_end - 1] == '\n' || file[old_end - 1] == '\r')) --old_end;
            }
        }
        if (current == section) at = eol;
        if (!after.empty() && current == after) at_after = eol;
    }
    if (old != std::string::npos) {
        file.replace(old, old_end - old, line);
        return;
    }
    const std::string nl = file.find('\n') != std::string::npos && file.find("\r\n") == std::string::npos ? "\n" : "\r\n";
    std::string       added = line + nl;
    if (at == std::string::npos) {
        at = at_after == std::string::npos ? file.size() : at_after;
        added = (at > mark_length(file) ? nl : std::string()) + "[" + section + "]" + nl + added;
    }
    if (at > mark_length(file) && file[at - 1] != '\n') added.insert(0, nl); // the last line of the file has no end
    file.insert(at, added);
}

static bool read_for_change(const std::wstring& path, std::string& bytes) {
    return read_bytes(path, bytes) && bytes.find('\0') == std::string::npos; // UTF-16: not read either
}

// Written beside the file first, so that it is never there by half.
static bool write_bytes(const std::wstring& path, const std::string& bytes) {
    if (bytes.size() > kMaxConfigBytes) return false;
    const std::wstring fresh = path + L".new";
    const HANDLE file = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const DWORD size = static_cast<DWORD>(bytes.size());
    DWORD       written = 0;
    const bool  ok = WriteFile(file, bytes.data(), size, &written, nullptr) && written == size;
    CloseHandle(file);
    if (ok && ReplaceFileW(path.c_str(), fresh.c_str(), nullptr, 0, nullptr, nullptr)) return true;
    DeleteFileW(fresh.c_str());
    return false;
}

bool save_profile(const TabProfile& profile) {
    const std::wstring path = config_path();
    std::string        bytes;
    if (!read_for_change(path, bytes)) return false;
    const std::string name = to_utf8(profile.name) + " = ";
    put_line(bytes, "profiles", "", name + to_utf8(profile.command));
    if (!profile.dir.empty()) put_line(bytes, "folders", "profiles", name + to_utf8(profile.dir));
    return write_bytes(path, bytes);
}

bool save_font(const std::wstring& family, float pt) {
    const std::wstring path = config_path();
    std::string        bytes;
    if (!read_for_change(path, bytes)) return false;
    const std::string before = bytes;
    char              size[32];
    std::snprintf(size, sizeof(size), "size = %g", static_cast<double>(pt));
    if (!family.empty()) put_line(bytes, "font", "", "family = " + to_utf8(family), "family");
    put_line(bytes, "font", "", size, "size");
    return bytes == before || write_bytes(path, bytes);
}

bool save_update_check(bool yes) {
    const std::wstring path = config_path();
    std::string        bytes;
    if (!read_for_change(path, bytes)) return false;
    put_line(bytes, "update", "", yes ? "check = yes" : "check = no", "check");
    return write_bytes(path, bytes);
}

bool save_last_tab(const std::wstring& name) {
    const std::wstring path = config_path();
    std::string        bytes;
    if (!read_for_change(path, bytes)) return false;
    put_line(bytes, "tabs", "", "last = " + to_utf8(name), "last");
    return write_bytes(path, bytes);
}
