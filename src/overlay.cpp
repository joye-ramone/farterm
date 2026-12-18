// The picture laid over the cells (OSC 9999): when it shows, where it is cut
// away, and its decoding. The rule it follows is described at Overlay in app.h.

#include "app.h"

namespace {

// Looked at closer, a picture is decoded with its own pixels - up to this many,
// which is 96 MB of them, and no side longer than a texture may be.
constexpr double kDetailPixels = 24e6;
constexpr double kDetailSide = 8192;

} // namespace

void clear_overlay(App& app, Session& s) {
    s.overlay.back = kBackCells; // also when it was said of a picture that was refused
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
    int max_w = ov.cols * ov.decode_cell_w;
    int max_h = ov.rows * ov.decode_cell_h;
    if (ov.detail && ov.image && ov.image_for == ov.id) {
        const double w = ov.image->full_width;
        const double h = ov.image->full_height;
        const double keep = std::min({1.0, std::sqrt(kDetailPixels / (w * h)), kDetailSide / w, kDetailSide / h});
        max_w = std::max(max_w, static_cast<int>(std::ceil(w * keep)));
        max_h = std::max(max_h, static_cast<int>(std::ceil(h * keep)));
    }
    if (decode_image_async(app.hwnd, kMsgImageDecoded, s.decode_id, ov.path, max_w, max_h))
        s.decoding = true;
    else
        clear_overlay(app, s);
}

// A word about the picture that is shown: closer, back, over to one side.
static void apply_view_op(App& app, Session& s, const ImageCommand& cmd) {
    Overlay& ov = s.overlay;
    // Nothing to look closer at while the picture asked for is not there yet.
    if (!ov.active || !ov.image || ov.image_for != ov.id || ov.image->full_width <= 0 || ov.image->full_height <= 0) return;

    const int   cell_w = app.renderer.cell_width();
    const int   cell_h = app.renderer.cell_height();
    const int   box_w = ov.cols * cell_w;
    const int   box_h = ov.rows * cell_h;
    const int   pic_w = ov.image->full_width;
    const int   pic_h = ov.image->full_height;
    PictureView v = ov.view;
    switch (cmd.view) {
    case ViewOp::Zoom: {
        double px = 0;
        double py = 0;
        if (cmd.at_col >= ov.col && cmd.at_col < ov.col + ov.cols && cmd.at_row >= ov.row && cmd.at_row < ov.row + ov.rows) {
            px = (cmd.at_col - ov.col + 0.5) * cell_w - box_w / 2.0;
            py = (cmd.at_row - ov.row + 0.5) * cell_h - box_h / 2.0;
        }
        zoom_view(v, cmd.steps, px, py, box_w, box_h, pic_w, pic_h);
        break;
    }
    case ViewOp::Fit: v = PictureView{}; break;
    case ViewOp::RealSize: real_size_view(v, box_w, box_h, pic_w, pic_h); break;
    case ViewOp::Pan: pan_view(v, cmd.dx * cell_w, cmd.dy * cell_h, box_w, box_h, pic_w, pic_h); break;
    case ViewOp::Back:
    case ViewOp::Leave:
    case ViewOp::None: return;
    }
    if (v.zoom == ov.view.zoom && v.cx == ov.view.cx && v.cy == ov.view.cy) return;
    ov.view = v;

    // Closer than the pixels at hand allow: decode it with its own. Fitted
    // again: with no more than the box needs, and the memory is given back.
    const double have = static_cast<double>(ov.image->width) / pic_w;
    const bool   wants_detail = v.zoom > 0 && (ov.detail || (have < 1.0 && v.zoom > have * 1.0001));
    if (wants_detail != ov.detail) {
        ov.detail = wants_detail;
        request_decode(app, s);
    }
    if (&s == &cur(app)) invalidate_all(app);
}

void apply_image_command(App& app, Session& s, const ImageCommand& cmd) {
    if (cmd.view == ViewOp::Back) { // follows its picture, which may not be decoded yet
        if (s.overlay.back == cmd.back) return;
        s.overlay.back = cmd.back;
        if (s.overlay.active && &s == &cur(app)) invalidate_all(app);
        return;
    }
    if (cmd.view == ViewOp::Leave) {
        Overlay& ov = s.overlay;
        if (!ov.active || (ov.leaving && ov.next_follows == cmd.next)) return;
        ov.leaving = true;
        ov.next_follows = cmd.next;
        ov.held = true;
        ov.leaving_since = GetTickCount64();
        SetTimer(app.hwnd, kSettleTimer, kSettleTickMs, nullptr);
        return;
    }
    if (cmd.view != ViewOp::None) {
        apply_view_op(app, s, cmd);
        return;
    }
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
    if (!same_place) ov.place_since = ov.id;
    ov.col = cmd.col;
    ov.row = cmd.row;
    ov.cols = cols;
    ov.rows = rows;
    ov.path = cmd.path;
    ov.view = PictureView{}; // a new picture is seen whole
    ov.back = kBackCells;    // and on the cells, unless its "back" follows (taken before anything is painted)
    ov.detail = false;
    ov.pinned = false;
    ov.leaving = false; // if it was held, it stays so until this picture is pinned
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

// Pins the image once the screen has settled, or takes away one that was told
// to leave. Returns true while still waiting.
bool settle_overlay(App& app, Session& s) {
    Overlay& ov = s.overlay;
    const ULONGLONG now = GetTickCount64();
    if (ov.active && ov.leaving) {
        const ULONGLONG quiet_since = std::max(ov.leaving_since, s.last_output_at);
        if (ov.next_follows ? now - ov.leaving_since < kNextMaxMs
                            : now - quiet_since < kLeaveQuietMs && now - ov.leaving_since < kLeaveMaxMs)
            return true;
        clear_overlay(app, s);
        return false;
    }
    if (!ov.active || ov.pinned) return false;
    const ULONGLONG quiet_since = std::max(ov.requested_at, s.last_output_at);
    if (now - quiet_since < kSettleQuietMs && now - ov.requested_at < kSettleMaxMs) return true;

    ov.under.resize(static_cast<size_t>(ov.cols) * static_cast<size_t>(ov.rows));
    for (int r = 0; r < ov.rows; ++r)
        for (int c = 0; c < ov.cols; ++c)
            ov.under[static_cast<size_t>(r) * static_cast<size_t>(ov.cols) + static_cast<size_t>(c)] =
                cell_sig(s.term, ov.row + r, ov.col + c);
    ov.pinned = true;
    if (ov.held) {
        ov.held = false;
        if (&s == &cur(app)) invalidate_all(app);
    }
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
    if (!ov.active) return;
    // A picture that has been passed by already is still a step on from the one
    // on the screen: with a key held down, that is how one sees them go by.
    const bool passed = decoded_for != ov.id;
    if (passed && (!result->ok || decoded_for < ov.place_since || decoded_for <= ov.image_for)) return;
    if (!result->ok) {
        if (!ov.leaving) clear_overlay(app, s); // a leaving one goes by itself, when the screen is at rest
        return;
    }
    ov.image = std::move(result);
    ov.image_for = decoded_for;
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
    view.back = ov.back;
    // The picture kept on screen while the next one loads is seen whole.
    const bool current = ov.image_for == ov.id && ov.image->full_width > 0 && ov.image->full_height > 0;
    view.full_width = ov.image->full_width > 0 ? ov.image->full_width : ov.image->width;
    view.full_height = ov.image->full_height > 0 ? ov.image->full_height : ov.image->height;
    view.view = current ? ov.view : PictureView{};
    return true;
}
