// The picture laid over the cells (OSC 9999): when it shows, where it is cut
// away, and its decoding. The rule it follows is described at Overlay in app.h.

#include "app.h"

namespace {

// Looked at closer, a picture is decoded with its own pixels - up to this many,
// which is 96 MB of them, and no side longer than a texture may be.
constexpr double kDetailPixels = 24e6;
constexpr double kDetailSide = 8192;

// How much of a picture of w x h pixels can be had within those limits: 1 is all of it.
double detail_kept(double w, double h) {
    return std::min({1.0, std::sqrt(kDetailPixels / (w * h)), kDetailSide / w, kDetailSide / h});
}

constexpr int kMaxAhead = 2; // pictures named with "ahead": the one after and the one before

// The pixels a picture may have to fill its cells.
SIZE box_of(const App& app, const Overlay& ov) {
    return {ov.cols * app.renderer.cell_width(), ov.rows * app.renderer.cell_height()};
}

bool made_for(const DecodedImage& image, SIZE box) { return image.max_width == box.cx && image.max_height == box.cy; }

AheadPicture* find_ahead(Overlay& ov, const std::wstring& path) {
    for (AheadPicture& a : ov.ahead)
        if (a.path == path) return &a;
    return nullptr;
}

// Puts a decoded picture on the screen. The one that was there is kept for a
// step back, unless it was decoded for looking closer: that is too much to keep.
void put_on_screen(App& app, Session& s, std::unique_ptr<DecodedImage> image, uint64_t id) {
    Overlay&                      ov = s.overlay;
    std::unique_ptr<DecodedImage> old = std::move(ov.image);
    ov.image = std::move(image);
    ov.image_for = id;
    ov.pixels_id = ++app.next_pixels_id;
    if (old && old->path != ov.image->path && made_for(*old, box_of(app, ov))) {
        AheadPicture* a = find_ahead(ov, old->path);
        if (!a) {
            ov.ahead.emplace_back();
            a = &ov.ahead.back();
            a->path = old->path;
        }
        a->image = std::move(old);
        a->decode_id = 0; // if it was being decoded ahead, that is no longer waited for
        a->failed = false;
    }
    if (&s == &cur(app)) invalidate_all(app);
}

// The picture asked for, if it was decoded ahead. True if it is on the screen now.
bool take_ahead(App& app, Session& s) {
    Overlay&      ov = s.overlay;
    AheadPicture* a = find_ahead(ov, ov.path);
    if (!a || !a->image || !made_for(*a->image, box_of(app, ov))) return false;
    std::unique_ptr<DecodedImage> image = std::move(a->image);
    ov.ahead.erase(ov.ahead.begin() + (a - ov.ahead.data()));
    put_on_screen(app, s, std::move(image), ov.id);
    return true;
}

// Decodes the next of the pictures that may be asked for, once the one that was
// asked for is on the screen and nothing else is being decoded.
void decode_ahead(App& app, Session& s) {
    Overlay& ov = s.overlay;
    if (!ov.active || !ov.image || ov.image_for != ov.id || ov.leaving || s.decoding || s.ahead_id != 0) return;
    std::erase_if(ov.ahead, [](const AheadPicture& a) { return !a.wanted; });
    const SIZE box = box_of(app, ov);
    for (AheadPicture& a : ov.ahead) {
        if (a.failed || a.path == ov.path || (a.image && made_for(*a.image, box))) continue;
        a.image.reset(); // made for cells of another size
        a.decode_id = ++app.next_decode_id;
        a.box = box;
        if (decode_image_async(app.hwnd, kMsgImageDecoded, a.decode_id, a.path, box.cx, box.cy))
            s.ahead_id = a.decode_id;
        else
            a.failed = true;
        if (s.ahead_id != 0) return;
    }
}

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
        double w = ov.image->full_width;
        double h = ov.image->full_height;
        if (ov.image->vector) { // has no pixels of its own: drawn anew for the size it is looked at
            const double scale = view_scale(ov.view, max_w, max_h, ov.image->full_width, ov.image->full_height, true);
            w *= scale;
            h *= scale;
            const double keep = detail_kept(w, h);
            max_w = std::max(1, static_cast<int>(std::lround(w * keep)));
            max_h = std::max(1, static_cast<int>(std::lround(h * keep)));
        } else {
            const double keep = detail_kept(w, h);
            max_w = std::max(max_w, static_cast<int>(std::ceil(w * keep)));
            max_h = std::max(max_h, static_cast<int>(std::ceil(h * keep)));
        }
    }
    if (AheadPicture* a = find_ahead(ov, ov.path);
        a && s.ahead_id != 0 && a->decode_id == s.ahead_id && a->box.cx == max_w && a->box.cy == max_h) {
        // It is being decoded already: that one is waited for.
        s.decode_id = s.ahead_id;
        s.ahead_id = 0;
        s.decoding = true;
        ov.ahead.erase(ov.ahead.begin() + (a - ov.ahead.data()));
        return;
    }
    // On the screen already, decoded ahead or a moment ago: only looked at again if the file is another by now.
    FileStamp known;
    if (ov.image && ov.image_for == ov.id && ov.image->path == ov.path && made_for(*ov.image, {max_w, max_h}))
        known = ov.image->stamp;
    if (decode_image_async(app.hwnd, kMsgImageDecoded, s.decode_id, ov.path, max_w, max_h, known))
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
    const bool  grows = ov.image->vector;
    PictureView v = ov.view;
    switch (cmd.view) {
    case ViewOp::Zoom: {
        double px = 0;
        double py = 0;
        if (cmd.at_col >= ov.col && cmd.at_col < ov.col + ov.cols && cmd.at_row >= ov.row && cmd.at_row < ov.row + ov.rows) {
            px = (cmd.at_col - ov.col + 0.5) * cell_w - box_w / 2.0;
            py = (cmd.at_row - ov.row + 0.5) * cell_h - box_h / 2.0;
        }
        zoom_view(v, cmd.steps, px, py, box_w, box_h, pic_w, pic_h, grows);
        break;
    }
    case ViewOp::Fit: v = PictureView{}; break;
    case ViewOp::RealSize: real_size_view(v, box_w, box_h, pic_w, pic_h, grows); break;
    case ViewOp::Pan: pan_view(v, cmd.dx * cell_w, cmd.dy * cell_h, box_w, box_h, pic_w, pic_h); break;
    case ViewOp::Back:
    case ViewOp::Leave:
    case ViewOp::Ahead:
    case ViewOp::Info:
    case ViewOp::None: return;
    }
    if (v.zoom == ov.view.zoom && v.cx == ov.view.cx && v.cy == ov.view.cy) return;
    const double was = ov.view.zoom;
    ov.view = v;

    // Closer than the pixels at hand allow: decode it with its own. Fitted
    // again: with no more than the box needs, and the memory is given back.
    const double have = static_cast<double>(ov.image->width) / pic_w;
    const bool   closer = v.zoom > have * 1.0001;
    const bool   wants_detail = v.zoom > 0 && (ov.detail || ((have < 1.0 || grows) && closer));
    // A drawn picture is drawn anew each time it is looked at closer still.
    if (wants_detail != ov.detail || (grows && wants_detail && closer && v.zoom != was)) {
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
    if (cmd.view == ViewOp::Info) {
        Overlay& ov = s.overlay;
        if (!ov.active || (ov.info_col == cmd.info_col && ov.info_row == cmd.info_row)) return;
        ov.info_col = cmd.info_col;
        ov.info_row = cmd.info_row;
        if (&s == &cur(app)) invalidate_all(app);
        return;
    }
    if (cmd.view == ViewOp::Ahead) {
        Overlay& ov = s.overlay;
        if (!ov.active || !is_allowed_image_path(cmd.path) || cmd.path == ov.path) return;
        if (std::ranges::count_if(ov.ahead, &AheadPicture::wanted) >= kMaxAhead) return;
        AheadPicture* a = find_ahead(ov, cmd.path);
        if (!a) {
            ov.ahead.emplace_back();
            a = &ov.ahead.back();
            a->path = cmd.path;
        }
        a->wanted = true;
        decode_ahead(app, s);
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
    ov.info_col = ov.info_row = -1; // the same goes for "info"
    ov.detail = false;
    ov.pinned = false;
    ov.leaving = false; // if it was held, it stays so until this picture is pinned
    ov.requested_at = GetTickCount64();
    SetTimer(app.hwnd, kSettleTimer, kSettleTickMs, nullptr);
    // What was ahead of the picture before: gone with the next step, unless it is named again.
    std::erase_if(ov.ahead, [&](const AheadPicture& a) { return !a.wanted && a.path != ov.path; });
    for (AheadPicture& a : ov.ahead) a.wanted = false;
    take_ahead(app, s);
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

// A picture that may be asked for next is ready.
static void on_ahead_decoded(App& app, Session& s, std::unique_ptr<DecodedImage> result) {
    s.ahead_id = 0;
    for (AheadPicture& a : s.overlay.ahead)
        if (a.decode_id == result->id) {
            a.decode_id = 0;
            a.failed = !result->ok;
            if (result->ok) a.image = std::move(result);
            break;
        }
    if (s.overlay.active && s.overlay.image_for != s.overlay.id) take_ahead(app, s); // asked for in the meantime
    decode_ahead(app, s);
}

void on_image_decoded(App& app, std::unique_ptr<DecodedImage> result) {
    Session* found = nullptr;
    for (const auto& s : app.tabs) {
        if (s->decoding && s->decode_id == result->id) found = s.get();
        if (s->ahead_id == result->id) {
            on_ahead_decoded(app, *s, std::move(result));
            return;
        }
    }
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
    if (result->unchanged) { // what is on the screen is the file as it is
        decode_ahead(app, s);
        return;
    }
    // A picture that has been passed by already is still a step on from the one
    // on the screen: with a key held down, that is how one sees them go by.
    const bool passed = decoded_for != ov.id;
    if (passed && (!result->ok || decoded_for < ov.place_since || decoded_for <= ov.image_for)) return;
    if (!result->ok) {
        if (!ov.leaving) clear_overlay(app, s); // a leaving one goes by itself, when the screen is at rest
        return;
    }
    put_on_screen(app, s, std::move(result), decoded_for);
    decode_ahead(app, s);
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
    view.grows = ov.image->vector;
    view.view = current ? ov.view : PictureView{};
    if (current && ov.info_col >= 0 && ov.info_row >= 0 && ov.info_row < s.term.rows()) {
        ov.info = ov.image->format;
        for (const std::wstring& part : {std::to_wstring(view.full_width) + L" \u00D7 " + std::to_wstring(view.full_height), ov.image->details})
            if (!part.empty()) ov.info += (ov.info.empty() ? L"" : L"   ") + part;
        view.info = &ov.info;
        view.info_col = ov.info_col;
        view.info_row = ov.info_row;
    }
    return true;
}
