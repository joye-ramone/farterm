// The picture laid over the cells (OSC 9999): when it shows, where it is cut
// away, and its decoding. The rule it follows is described at Overlay in app.h.

#include "app.h"

void clear_overlay(App& app, Session& s) {
    if (!s.overlay.active) return;
    s.overlay = Overlay{};
    if (&s == &cur(app)) invalidate_all(app);
}

// Decodes for the current cell size. Requests are serialised per tab, so a
// flood of them costs one decode at a time and only the newest one counts.
void request_decode(App& app, Session& s) {
    Overlay& ov = s.overlay;
    if (!ov.active) return;
    if (s.decoding) {
        s.decode_again = true;
        return;
    }
    ov.decode_cell_w = app.renderer.cell_width();
    ov.decode_cell_h = app.renderer.cell_height();
    s.decode_id = ++app.next_decode_id;
    s.decode_for = ov.id;
    if (decode_image_async(app.hwnd, kMsgImageDecoded, s.decode_id, ov.path, ov.cols * ov.decode_cell_w,
                           ov.rows * ov.decode_cell_h))
        s.decoding = true;
    else
        clear_overlay(app, s);
}

void apply_image_command(App& app, Session& s, const ImageCommand& cmd) {
    const int grid_cols = s.term.cols();
    const int grid_rows = s.term.rows();
    if (cmd.clear || cmd.col >= grid_cols || cmd.row >= grid_rows || !is_allowed_image_path(cmd.path)) {
        clear_overlay(app, s); // a refused request still replaces whatever was shown
        return;
    }

    Overlay&  ov = s.overlay;
    const int cols = std::min(cmd.cols, grid_cols - cmd.col);
    const int rows = std::min(cmd.rows, grid_rows - cmd.row);
    // Same place: keep showing the old picture until the new one is decoded,
    // so stepping through files does not flash the text underneath.
    const bool same_place = ov.active && ov.col == cmd.col && ov.row == cmd.row && ov.cols == cols && ov.rows == rows;
    if (!same_place) ov.image.reset();

    ov.active = true;
    ov.id = ++app.next_image_id;
    ov.col = cmd.col;
    ov.row = cmd.row;
    ov.cols = cols;
    ov.rows = rows;
    ov.path = cmd.path;
    ov.pinned = false;
    ov.requested_at = GetTickCount64();
    SetTimer(app.hwnd, kSettleTimer, kSettleTickMs, nullptr);
    request_decode(app, s);
    if (&s == &cur(app)) invalidate_all(app);
}

static CellSig cell_sig(const Terminal& term, int row, int col) {
    CellView cell;
    term.get_screen_cell(row, col, cell);
    const uint32_t ch = cell.width == 0 ? 0 : (cell.chars[0] == 0 ? U' ' : cell.chars[0]);
    return CellSig{ch, cell.fg, cell.bg};
}

// What Far's shadow makes of one of the 16 console colours (far/scrbuf.cpp,
// apply_nt_index_shadow): a bright colour loses its brightness, light gray
// becomes dark gray, any other colour becomes black. The rule reads the same in
// ANSI order as in the console's own.
static bool palette_shadow(uint32_t rgb, const uint32_t* palette, uint32_t& shadow) {
    for (int i = 0; i < 16; ++i)
        if ((palette[i] & 0xFFFFFF) == rgb) {
            shadow = palette[i >= 8 ? i - 8 : (i == 7 ? 8 : 0)] & 0xFFFFFF;
            return true;
        }
    return false;
}

// With true colour Far mixes every colour half and half with black instead.
static bool is_half_of(uint32_t was, uint32_t now) {
    for (int shift = 0; shift < 24; shift += 8) {
        const int a = static_cast<int>((was >> shift) & 0xFF);
        const int b = static_cast<int>((now >> shift) & 0xFF);
        if (b < a / 2 - 2 || b > a / 2 + 2) return false;
    }
    return true;
}

// True if `now` is `was` under a dialog's shadow: same character, both colours darkened by Far's rule.
static bool is_shadowed(const CellSig& was, const CellSig& now, const uint32_t* palette) {
    if (was.ch != now.ch || was == now) return false;
    uint32_t fg = 0, bg = 0;
    if (palette_shadow(was.fg, palette, fg) && palette_shadow(was.bg, palette, bg) && now.fg == fg && now.bg == bg)
        return true;
    return is_half_of(was.fg, now.fg) && is_half_of(was.bg, now.bg);
}

// Pins the image once the screen has settled. Returns true while still waiting.
bool settle_overlay(Session& s) {
    Overlay& ov = s.overlay;
    if (!ov.active || ov.pinned) return false;
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG quiet_since = std::max(ov.requested_at, s.last_output_at);
    if (now - quiet_since < kSettleQuietMs && now - ov.requested_at < kSettleMaxMs) return true;

    ov.under.resize(static_cast<size_t>(ov.cols) * static_cast<size_t>(ov.rows));
    for (int r = 0; r < ov.rows; ++r)
        for (int c = 0; c < ov.cols; ++c)
            ov.under[static_cast<size_t>(r) * static_cast<size_t>(ov.cols) + static_cast<size_t>(c)] =
                cell_sig(s.term, ov.row + r, ov.col + c);
    ov.pinned = true;
    return false;
}

void on_image_decoded(App& app, std::unique_ptr<DecodedImage> result) {
    Session* found = nullptr;
    for (const auto& s : app.tabs)
        if (s->decoding && s->decode_id == result->id) found = s.get();
    if (!found) return; // its tab is gone

    Session&       s = *found;
    const uint64_t decoded_for = s.decode_for;
    s.decoding = false;
    if (s.decode_again) { // a newer request (or a new cell size) came in meanwhile
        s.decode_again = false;
        request_decode(app, s);
    }
    Overlay& ov = s.overlay;
    if (!ov.active || decoded_for != ov.id) return;
    if (!result->ok) {
        clear_overlay(app, s);
        return;
    }
    ov.image = std::move(result);
    ov.pixels_id = ++app.next_pixels_id;
    if (&s == &cur(app)) invalidate_all(app);
}

// Fills in what the renderer needs, or returns false if no image is visible.
bool overlay_view(Session& s, OverlayView& view, const uint32_t* palette) {
    Overlay& ov = s.overlay;
    if (!ov.active || !ov.image || s.term.scroll_offset() != 0) return false;

    ov.mask.assign(static_cast<size_t>(ov.cols) * static_cast<size_t>(ov.rows), 1);
    if (ov.pinned) {
        for (int r = 0; r < ov.rows; ++r)
            for (int c = 0; c < ov.cols; ++c) {
                const size_t i = static_cast<size_t>(r) * static_cast<size_t>(ov.cols) + static_cast<size_t>(c);
                const CellSig now = cell_sig(s.term, ov.row + r, ov.col + c);
                ov.mask[i] = now == ov.under[i] ? 1 : (is_shadowed(ov.under[i], now, palette) ? 2 : 0);
            }
    }
    view.col = ov.col;
    view.row = ov.row;
    view.cols = ov.cols;
    view.rows = ov.rows;
    view.mask = ov.mask.data();
    view.bgra = ov.image->bgra.data();
    view.width = ov.image->width;
    view.height = ov.image->height;
    view.pixels_id = ov.pixels_id;
    return true;
}
