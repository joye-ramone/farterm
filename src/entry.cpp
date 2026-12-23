// Typing into the title bar: a tab's name, or the text to search for.

#include "app.h"

static std::u32string to_codepoints(const std::wstring& text) {
    std::u32string out;
    for (size_t i = 0; i < text.size(); ++i) {
        char32_t cp = text[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] < 0xE000)
            cp = 0x10000 + ((cp - 0xD800) << 10) + (static_cast<char32_t>(text[++i]) - 0xDC00);
        out += cp;
    }
    return out;
}

// Goes to the match before the current one (`backward`: towards older text) or
// after it, starting over at the other end when there is none. `again`: the
// text has just changed, so the place already shown may be the match.
static void find_next(App& app, bool backward, bool again) {
    clear_selection(app); // the view may move under it
    Terminal&            term = cur(app).term;
    const std::u32string needle = to_codepoints(app.entry_text);
    const bool           had = app.has_match;
    app.has_match = false;
    app.find_failed = false;
    if (!needle.empty()) {
        const int total = term.total_rows();
        const int far_end = backward ? total : -1;
        int       row = far_end;
        int       col = 0;
        if (had && app.match_row0 >= term.history_dropped() &&
            app.match_row0 - term.history_dropped() < static_cast<uint64_t>(total)) {
            row = static_cast<int>(app.match_row0 - term.history_dropped());
            col = app.match_col0 + (again ? (backward ? 1 : -1) : 0);
        }
        TextMatch  m;
        const bool found = term.find(needle, row, col, backward, m) ||
                           (row != far_end && term.find(needle, far_end, 0, backward, m));
        if (found) {
            app.has_match = true;
            app.match_row0 = static_cast<uint64_t>(m.row0) + term.history_dropped();
            app.match_row1 = static_cast<uint64_t>(m.row1) + term.history_dropped();
            app.match_col0 = m.col0;
            app.match_col1 = m.col1;
            const int view = term.view_row_of(m.row0);
            if (view < 0 || view >= term.rows()) // bring it into view, a third of the way down
                term.scroll_to(std::clamp(term.rows() / 3 - m.row0 + term.history_size(), 0, term.history_size()));
        } else {
            app.find_failed = true;
        }
    }
    bool all = false;
    term.take_damage(app.damage, all);
    invalidate_all(app);
}

// Ends the typing. `keep`: a name that was typed is given to its tab.
void end_entry(App& app, bool keep) {
    if (app.entry == Entry::None) return;
    const Entry was = app.entry;
    app.entry = Entry::None;
    if (was == Entry::Rename && keep) {
        if (Session* s = find_session(app, app.rename_id)) {
            std::wstring& name = app.entry_text;
            while (!name.empty() && name.back() == L' ') name.pop_back();
            name.erase(0, name.find_first_not_of(L' '));
            s->custom_name = name;
            name_preview(*s);
            stale_previews(app);
            if (s == &cur(app)) update_title(app);
        }
    }
    app.entry_text.clear();
    app.has_match = false;
    app.find_failed = false;
    if (was == Entry::Find) {
        show_active_tab(app); // the box is gone: the tabs have more room
        invalidate_all(app);
    }
    invalidate_bar(app);
}

void start_rename(App& app, int index) {
    if (index < 0 || index >= static_cast<int>(app.tabs.size())) return;
    end_entry(app, true);
    const Session& s = *app.tabs[static_cast<size_t>(index)];
    app.entry = Entry::Rename;
    app.rename_id = s.id;
    app.entry_text = s.custom_name;
    invalidate_bar(app);
}

void start_find(App& app) {
    end_entry(app, true);
    app.entry = Entry::Find;
    show_active_tab(app); // the box takes room from the tabs
    invalidate_bar(app);
}

static void entry_changed(App& app) {
    if (app.entry == Entry::Find) find_next(app, true, true);
    invalidate_bar(app);
}

void entry_char(App& app, wchar_t ch) {
    if (ch < 0x20 || ch == 0x7F || app.entry_text.size() >= 256) return;
    app.entry_text += ch;
    entry_changed(app);
}

// The first line of the clipboard's text, for a place where one line is typed.
std::wstring clipboard_line(HWND hwnd) {
    std::wstring text;
    if (!OpenClipboard(hwnd)) return text;
    if (const HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            text.assign(p, wcsnlen(p, 256));
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    text.erase(std::min(text.find_first_of(L"\r\n"), text.size()));
    return text;
}

static void entry_paste(App& app) {
    std::wstring text = clipboard_line(app.hwnd);
    text.erase(std::min(256 - std::min<size_t>(256, app.entry_text.size()), text.size()));
    if (text.empty()) return;
    app.entry_text += text;
    entry_changed(app);
}

// A key pressed while the bar has the keyboard.
void entry_key(App& app, UINT vk, bool ctrl, bool shift, const wchar_t* chars, int count) {
    switch (vk) {
    case VK_ESCAPE:
        end_entry(app, false);
        return;
    case VK_RETURN:
        if (app.entry == Entry::Rename)
            end_entry(app, true);
        else
            find_next(app, !shift, false);
        return;
    case VK_F3:
        if (app.entry == Entry::Find) find_next(app, !shift, false);
        return;
    case VK_BACK:
        if (app.entry_text.empty()) return;
        app.entry_text.pop_back();
        if (!app.entry_text.empty() && app.entry_text.back() >= 0xD800 && app.entry_text.back() < 0xDC00)
            app.entry_text.pop_back(); // the other half of a surrogate pair
        entry_changed(app);
        return;
    }
    if (ctrl && vk == 'V') {
        entry_paste(app);
        return;
    }
    for (int i = 0; i < count; ++i) entry_char(app, chars[i]);
}
