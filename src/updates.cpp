// Newer versions of farterm: asked for on GitHub once a day if the user said so, or
// from the menu of "+"; installed only when the user picks it. third_party/ghupdate
// does the asking, the download and the exchange of the files. Here is what is shown:
// a notice in the corner for what comes by itself, messages for what the menu asked for.

#include "app.h"
#include "version.h"

constexpr wchar_t kVersion[] = L"" FARTERM_VERSION_TEXT;
constexpr UINT    kLookMs = 60 * 60 * 1000; // how often it is looked whether the daily check is due

static ghupdate::Config what_to_update() {
    ghupdate::Config config;
    config.owner = L"joye-ramone";
    config.repo = L"farterm";
    config.version = kVersion;
    wchar_t     exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        const std::wstring path(exe, n);
        config.files = {{L"farterm.exe", path}, {L"fbox.exe", path.substr(0, path.find_last_of(L"\\/") + 1) + L"fbox.exe"}};
    }
    return config;
}

// The question about the daily check needs a settings file that can take the answer:
// without one it would come back at every start.
static bool can_keep_answer() {
    const HANDLE file = CreateFileW(config_path().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

// Whether the question may come up: nothing else is but the menu of an empty window.
static bool nothing_up(const App& app) {
    return app.entry == Entry::None &&
           (app.popup.kind == PopupKind::None || (window_empty(app) && app.popup_action == PopupAction::OpenProfile));
}

// At start, once the window is there.
void start_updates(App& app) {
    app.updater = std::make_unique<ghupdate::Updater>(what_to_update());
    app.updater->clean_up(); // what the last update has left
    SetTimer(app.hwnd, kUpdateTimer, kLookMs, nullptr);
    if (app.cfg.update_check == UpdateCheck::Yes)
        app.updater->check_if_due(app.hwnd, kMsgUpdate);
    else if (app.cfg.update_check == UpdateCheck::Ask && wcscmp(kVersion, L"0.0.0") != 0 && nothing_up(app) && can_keep_answer())
        show_message(app, L"Updates",
                     L"Look for a new version of farterm once a day?\n\n"
                     L"farterm then asks github.com, which sees the address of this computer. A new version is installed only "
                     L"when you say so.\n\nThe answer is kept in farterm.ini: check, in [update].",
                     {L"Yes", L"No"}, false, PopupAction::UpdateCheck);
}

void update_check_answered(App& app, bool yes) {
    app.cfg.update_check = yes ? UpdateCheck::Yes : UpdateCheck::No;
    if (!save_update_check(yes))
        show_message(app, L"Could not write the settings", config_path(), {L"OK"}, true, PopupAction::None);
    if (yes) app.updater->check_if_due(app.hwnd, kMsgUpdate);
}

static void show_waiting(App& app) {
    show_message(app, L"Updates",
                 app.updating ? L"Getting farterm " + app.updater->state().release.version + L" from github.com..."
                              : std::wstring(L"Asking github.com for a newer version..."),
                 {L"Hide"}, false, PopupAction::UpdateWait);
}

// "Check for updates" in the menu. What runs already, runs on: its answer is as good.
void check_for_updates(App& app) {
    if (!app.updater) return;
    show_notice(app, std::wstring(), std::wstring(), false); // the messages say it all
    app.updater->check(app.hwnd, kMsgUpdate);
    show_waiting(app);
}

// What the last check or installation came to.
static void show_result(App& app) {
    const ghupdate::State state = app.updater->state();
    const std::wstring    name = L"farterm " + state.release.version;
    switch (state.status) {
    case ghupdate::Status::Available:
        show_message(app, name + L" is available",
                     L"This is farterm " + std::wstring(kVersion) + L".\n\n" +
                         (state.writable ? L"The new version runs from the next start. This window and its tabs stay open."
                                         : L"farterm's folder cannot be written to, so the new version has to be put there by hand.") +
                         L"\n\nWhat is new:\n" + state.release.page,
                     {state.writable ? L"Update" : L"Open the page", L"Later"}, false, PopupAction::UpdateOffer);
        break;
    case ghupdate::Status::Installed:
    case ghupdate::Status::RestartNeeded:
        show_message(app, name + L" is installed",
                     L"It runs from the next start. This window goes on with " + std::wstring(kVersion) +
                         L".\n\nThe Far plugin is not updated. It is in the zip at:\n" + state.release.page,
                     {L"OK"}, false, PopupAction::None);
        break;
    case ghupdate::Status::UpToDate:
        show_message(app, L"farterm " + std::wstring(kVersion), ghupdate::text(state.status), {L"OK"}, false, PopupAction::None);
        break;
    default:
        show_message(app, app.update_tried ? L"Could not update" : L"Could not check for updates",
                     ghupdate::text(state.status) + (state.error ? L" (" + std::to_wstring(state.error) + L")" : std::wstring()),
                     {L"OK"}, true, PopupAction::None);
        break;
    }
}

// The same in the corner, for what nobody waits for.
static void show_result_notice(App& app) {
    const ghupdate::State state = app.updater->state();
    const std::wstring    name = L"farterm " + state.release.version;
    if (state.status == ghupdate::Status::Available)
        show_notice(app, name + L" is available", state.writable ? L"Update" : L"Open the page", false);
    else if (state.status == ghupdate::Status::Installed)
        show_notice(app, name + L" runs from the next start", L"Details", false);
    else
        show_notice(app, L"farterm could not be updated", L"Details", true);
}

// kMsgUpdate: a check or an installation is done.
void on_update(App& app) {
    if (!app.updater) return;
    app.update_tried = app.updating;
    app.updating = false;
    if (app.popup_action == PopupAction::UpdateWait)
        show_result(app);
    else if (app.update_tried || app.updater->state().status == ghupdate::Status::Available)
        show_result_notice(app); // a check that found nothing is not worth a word
}

// Not while something about the last answer is on the screen: what it offers is that answer's.
void on_update_timer(App& app) {
    if (app.cfg.update_check == UpdateCheck::Yes && app.notice.text.empty() && app.popup_action != PopupAction::UpdateOffer)
        app.updater->check_if_due(app.hwnd, kMsgUpdate);
}

// The first button of the message that a version is available, or the one of the notice.
void update_accepted(App& app, bool from_notice) {
    const ghupdate::State state = app.updater->state();
    if (from_notice) show_notice(app, std::wstring(), std::wstring(), false);
    if (!state.writable) {
        ShellExecuteW(app.hwnd, nullptr, state.release.page.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    app.updating = app.updater->install(app.hwnd, kMsgUpdate);
    if (!app.updating) return;
    if (from_notice)
        show_notice(app, L"Getting farterm " + state.release.version + L"...", std::wstring(), false);
    else
        show_waiting(app);
}

void update_notice_clicked(App& app) {
    if (app.updater->state().status == ghupdate::Status::Available) return update_accepted(app, true);
    show_notice(app, std::wstring(), std::wstring(), false);
    show_result(app);
}
