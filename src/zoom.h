#pragma once

// Where a picture lies in its box of cells when it is looked at closer.
//
// `zoom` is screen pixels for one pixel of the picture; 0 means "fitted": the
// whole picture in the box, never enlarged. (cx, cy) is the point of the
// picture at the middle of the box, as a fraction of its width and height.
//
// `grows` is said of a picture that is drawn rather than made of pixels (SVG):
// it is as sharp at any size, so fitted it fills the box, however small it says
// it is, and how close one can get is counted from there.

#include <algorithm>
#include <cmath>

struct PictureView {
    double zoom = 0;
    double cx = 0.5;
    double cy = 0.5;
};

inline constexpr double kZoomStep = 1.25;
inline constexpr double kZoomMax = 16.0;

// The scale at which the whole picture is in the box.
inline double fit_scale(int box_w, int box_h, int pic_w, int pic_h, bool grows = false) {
    const double fit = std::min(static_cast<double>(box_w) / pic_w, static_cast<double>(box_h) / pic_h);
    return grows ? fit : std::min(1.0, fit);
}

inline double view_scale(const PictureView& v, int box_w, int box_h, int pic_w, int pic_h, bool grows = false) {
    return v.zoom > 0 ? v.zoom : fit_scale(box_w, box_h, pic_w, pic_h, grows);
}

// Keeps the picture from leaving the box: an edge of it is never inside the
// box while there is more of it beyond the other edge.
inline void clamp_view(PictureView& v, int box_w, int box_h, int pic_w, int pic_h) {
    if (v.zoom <= 0) {
        v.cx = v.cy = 0.5;
        return;
    }
    const auto clamp = [&](double& c, int box, int pic) {
        const double half = box / (2.0 * v.zoom * pic); // half the box, in the picture's fraction
        c = half >= 0.5 ? 0.5 : std::clamp(c, half, 1.0 - half);
    };
    clamp(v.cx, box_w, pic_w);
    clamp(v.cy, box_h, pic_h);
}

// One step closer (steps > 0) or back (steps < 0), with the point of the
// picture at (px, py) - pixels from the middle of the box - staying where it is.
// Passing 100% it stops there once; back at the fitted size it is fitted again.
inline void zoom_view(PictureView& v, int steps, double px, double py, int box_w, int box_h, int pic_w, int pic_h,
                      bool grows = false) {
    const double fit = fit_scale(box_w, box_h, pic_w, pic_h, grows);
    const double was = view_scale(v, box_w, box_h, pic_w, pic_h, grows);
    double       now = was;
    for (int i = 0; i < std::abs(steps); ++i) {
        const double next = steps > 0 ? now * kZoomStep : now / kZoomStep;
        const bool   through_one = (now < 1.0 && next > 1.0) || (now > 1.0 && next < 1.0);
        now = through_one ? 1.0 : next;
    }
    now = std::min(now, grows ? kZoomMax * fit : std::max(kZoomMax, fit));
    if (now <= fit * 1.0001) {
        v = PictureView{};
        return;
    }
    // The picture's point under (px, py) before, and the centre that keeps it there.
    const double at_x = v.cx + px / (was * pic_w);
    const double at_y = v.cy + py / (was * pic_h);
    v.zoom = now;
    v.cx = at_x - px / (now * pic_w);
    v.cy = at_y - py / (now * pic_h);
    clamp_view(v, box_w, box_h, pic_w, pic_h);
}

// Every pixel of the picture is one pixel of the screen. A picture that fits
// that way is simply fitted - but one that was enlarged to fit gets smaller.
inline void real_size_view(PictureView& v, int box_w, int box_h, int pic_w, int pic_h, bool grows = false) {
    v = PictureView{};
    if (fit_scale(box_w, box_h, pic_w, pic_h, grows) != 1.0) v.zoom = 1.0;
}

// Moves the view by (dx, dy) screen pixels over the picture.
inline void pan_view(PictureView& v, double dx, double dy, int box_w, int box_h, int pic_w, int pic_h) {
    if (v.zoom <= 0) return;
    v.cx += dx / (v.zoom * pic_w);
    v.cy += dy / (v.zoom * pic_h);
    clamp_view(v, box_w, box_h, pic_w, pic_h);
}
