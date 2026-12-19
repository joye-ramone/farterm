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

} // namespace

Environment system_environment() {
    Environment out;
    HANDLE      token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token)) return out;
    void* block = nullptr;
    if (CreateEnvironmentBlock(&block, token, FALSE)) {
        for (const auto* p = static_cast<const wchar_t*>(block); *p; p += wcslen(p) + 1) {
            const wchar_t* equals = wcschr(p, L'=');
            if (equals && equals != p) out.emplace_back(std::wstring(p, equals), std::wstring(equals + 1));
        }
        DestroyEnvironmentBlock(block);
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