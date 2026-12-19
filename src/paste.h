// What is done to text from the clipboard before it goes to a program.

#pragma once

#include <string>

// How many lines it is. A line end after the last one does not start another.
inline int paste_lines(const std::wstring& text) {
    int lines = 1;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != L'\r' && text[i] != L'\n') continue;
        if (text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') ++i;
        if (i + 1 < text.size()) ++lines;
    }
    return lines;
}

// Its first lines, cut short, for the question whether to paste it. Control
// characters, which would not be seen, are shown as dots.
inline std::wstring paste_preview(const std::wstring& text, int max_lines, size_t max_chars) {
    std::wstring out, line;
    int          lines = 0;
    size_t       at = 0;
    while (at < text.size() && lines < max_lines) {
        const size_t end = text.find_first_of(L"\r\n", at);
        line = text.substr(at, end == std::wstring::npos ? end : end - at);
        for (wchar_t& ch : line)
            if (ch == L'\t') ch = L' ';
            else if (ch < 0x20 || (ch >= 0x7F && ch < 0xA0)) ch = L'.';
        if (line.size() > max_chars) {
            size_t keep = max_chars - 3;
            if (line[keep - 1] >= 0xD800 && line[keep - 1] < 0xDC00) --keep; // not half of a character
            line = line.substr(0, keep) + L"...";
        }
        out += (lines++ ? L"\n" : L"") + line;
        if (end == std::wstring::npos) break;
        at = end + (text[end] == L'\r' && end + 1 < text.size() && text[end + 1] == L'\n' ? 2 : 1);
    }
    if (const int more = paste_lines(text) - lines; more > 0)
        out += L"\n... and " + std::to_wstring(more) + (more == 1 ? L" more line" : L" more lines");
    return out;
}

// For a program that takes a paste as one block: without the control characters
// that could end the block early and have the rest taken for typing.
inline std::wstring paste_block(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size());
    for (const wchar_t ch : text)
        if (ch == L'\t' || ch == L'\r' || ch == L'\n' || (ch >= 0x20 && !(ch >= 0x7F && ch < 0xA0))) out += ch;
    return out;
}