#include "environment.h"

#include <windows.h>
#include <userenv.h>

#include <algorithm>

namespace {

bool same_text(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

const std::wstring* value_of(const Environment& in, const std::wstring& name) {
    for (const auto& [n, value] : in)
        if (same_text(n, name)) return &value;
    return nullptr;
}

bool own_value(const std::wstring& name, std::wstring& value) {
    SetLastError(ERROR_SUCCESS);
    const DWORD size = GetEnvironmentVariableW(name.c_str(), nullptr, 0);
    if (size == 0) return false;
    value.resize(size);
    const DWORD length = GetEnvironmentVariableW(name.c_str(), value.data(), size);
    if (length >= size) return false;
    value.resize(length);
    return length > 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
}

std::vector<std::wstring> folders_of(const std::wstring& path) {
    std::vector<std::wstring> out;
    for (size_t at = 0; at <= path.size();) {
        const size_t end = std::min(path.find(L';', at), path.size());
        if (end > at) out.push_back(path.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

bool has_folder(const std::vector<std::wstring>& in, const std::wstring& folder) {
    return std::any_of(in.begin(), in.end(), [&](const std::wstring& f) { return same_text(f, folder); });
}

std::wstring merged_path(const std::wstring& own, const std::wstring& before, const std::wstring& now) {
    const std::vector<std::wstring> old_folders = folders_of(before), new_folders = folders_of(now);
    std::vector<std::wstring>       result;
    for (const std::wstring& folder : folders_of(own))
        if (!has_folder(old_folders, folder) || has_folder(new_folders, folder)) result.push_back(folder);
    for (const std::wstring& folder : new_folders)
        if (!has_folder(old_folders, folder) && !has_folder(result, folder)) result.push_back(folder);
    std::wstring text;
    for (const std::wstring& folder : result) text += (text.empty() ? L"" : L";") + folder;
    return text;
}

// The variables of a block in which each "NAME=value" ends in a zero. A name
// may begin with "=" (=C:, the folder a program was in on drive C).
Environment from_block(const wchar_t* block) {
    Environment out;
    for (const wchar_t* p = block; *p; p += wcslen(p) + 1) {
        const wchar_t* equals = wcschr(p + 1, L'=');
        if (equals) out.emplace_back(std::wstring(p, equals), std::wstring(equals + 1));
    }
    return out;
}

} // namespace

Environment own_environment() {
    wchar_t* const block = GetEnvironmentStringsW();
    if (!block) return {};
    Environment out = from_block(block);
    FreeEnvironmentStringsW(block);
    return out;
}

std::wstring expand_in(const Environment& env, const std::wstring& text) {
    std::wstring out;
    size_t       at = 0;
    while (at < text.size()) {
        const size_t open = text.find(L'%', at);
        const size_t close = open == std::wstring::npos ? open : text.find(L'%', open + 1);
        if (close == std::wstring::npos) break;
        out.append(text, at, open - at);
        const std::wstring* value = close > open + 1 ? value_of(env, text.substr(open + 1, close - open - 1)) : nullptr;
        if (value) {
            out += *value;
            at = close + 1;
        } else { // no such variable: the % stays, and the second one may begin the next name
            out.append(text, open, close - open);
            at = close;
        }
    }
    out.append(text, at, std::wstring::npos);
    return out;
}

void change_environment(Environment& env, const Environment& changes) {
    for (const auto& [name, raw] : changes) {
        const std::wstring value = expand_in(env, raw);
        const auto         it = std::find_if(env.begin(), env.end(), [&](const auto& v) { return same_text(v.first, name); });
        if (value.empty()) {
            if (it != env.end()) env.erase(it);
        } else if (it != env.end()) {
            it->second = value;
        } else {
            env.emplace_back(name, value);
        }
    }
}

std::wstring environment_block(Environment env) {
    std::stable_sort(env.begin(), env.end(), [](const auto& a, const auto& b) {
        return CompareStringOrdinal(a.first.c_str(), static_cast<int>(a.first.size()), b.first.c_str(),
                                    static_cast<int>(b.first.size()), TRUE) == CSTR_LESS_THAN;
    });
    std::wstring block;
    for (const auto& [name, value] : env) {
        block += name;
        block += L'=';
        block += value;
        block += L'\0';
    }
    if (block.empty()) block += L'\0';
    block += L'\0';
    return block;
}

Environment system_environment() {
    Environment out;
    HANDLE      token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token)) return out;
    void* block = nullptr;
    if (CreateEnvironmentBlock(&block, token, FALSE)) {
        out = from_block(static_cast<const wchar_t*>(block));
        DestroyEnvironmentBlock(block);
        out.erase(std::remove_if(out.begin(), out.end(), [](const auto& v) { return v.first[0] == L'='; }), out.end());
    }
    CloseHandle(token);
    return out;
}

void follow_environment(const Environment& before, const Environment& now) {
    if (before.empty() || now.empty()) return; // not known: everything would look new, or gone
    std::wstring own;
    for (const auto& [name, value] : now) {
        const std::wstring* old = value_of(before, name);
        if (old && *old == value) continue;
        const bool have = own_value(name, own);
        if (old ? have && own == *old : !have)
            SetEnvironmentVariableW(name.c_str(), value.c_str());
        else if (old && have && same_text(name, L"PATH"))
            SetEnvironmentVariableW(name.c_str(), merged_path(own, *old, value).c_str());
    }
    for (const auto& [name, value] : before)
        if (!value_of(now, name) && own_value(name, own) && own == value) SetEnvironmentVariableW(name.c_str(), nullptr);
}