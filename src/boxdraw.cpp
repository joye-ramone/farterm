// Box-drawing characters (U+2500..U+257F) and block elements (U+2580..U+259F)
// drawn as rectangles on the pixel grid, so that lines join from cell to cell at
// any font size.

#include "renderer.h"

#include <algorithm>
#include <cmath>

namespace {

// Each character is four arms meeting in the middle of the cell.
// Arm styles: 0 none, 1 light, 2 heavy, 3 double.
constexpr uint8_t box(int left, int right, int up, int down) {
    return static_cast<uint8_t>(left | (right << 2) | (up << 4) | (down << 6));
}

// Indexed by codepoint - 0x2500. Zero = not an arm shape (dashes are handled
// separately; arcs and diagonals fall back to the font).
constexpr uint8_t kBoxArms[128] = {
    // 2500 ─ ━ │ ┃, then eight dashed forms
    box(1, 1, 0, 0), box(2, 2, 0, 0), box(0, 0, 1, 1), box(0, 0, 2, 2), 0, 0, 0, 0, 0, 0, 0, 0,
    // 250C ┌ ┍ ┎ ┏
    box(0, 1, 0, 1), box(0, 2, 0, 1), box(0, 1, 0, 2), box(0, 2, 0, 2),
    // 2510 ┐ ┑ ┒ ┓
    box(1, 0, 0, 1), box(2, 0, 0, 1), box(1, 0, 0, 2), box(2, 0, 0, 2),
    // 2514 └ ┕ ┖ ┗
    box(0, 1, 1, 0), box(0, 2, 1, 0), box(0, 1, 2, 0), box(0, 2, 2, 0),
    // 2518 ┘ ┙ ┚ ┛
    box(1, 0, 1, 0), box(2, 0, 1, 0), box(1, 0, 2, 0), box(2, 0, 2, 0),
    // 251C ├ ┝ ┞ ┟ ┠ ┡ ┢ ┣
    box(0, 1, 1, 1), box(0, 2, 1, 1), box(0, 1, 2, 1), box(0, 1, 1, 2),
    box(0, 1, 2, 2), box(0, 2, 2, 1), box(0, 2, 1, 2), box(0, 2, 2, 2),
    // 2524 ┤ ┥ ┦ ┧ ┨ ┩ ┪ ┫
    box(1, 0, 1, 1), box(2, 0, 1, 1), box(1, 0, 2, 1), box(1, 0, 1, 2),
    box(1, 0, 2, 2), box(2, 0, 2, 1), box(2, 0, 1, 2), box(2, 0, 2, 2),
    // 252C ┬ ┭ ┮ ┯ ┰ ┱ ┲ ┳
    box(1, 1, 0, 1), box(2, 1, 0, 1), box(1, 2, 0, 1), box(2, 2, 0, 1),
    box(1, 1, 0, 2), box(2, 1, 0, 2), box(1, 2, 0, 2), box(2, 2, 0, 2),
    // 2534 ┴ ┵ ┶ ┷ ┸ ┹ ┺ ┻
    box(1, 1, 1, 0), box(2, 1, 1, 0), box(1, 2, 1, 0), box(2, 2, 1, 0),
    box(1, 1, 2, 0), box(2, 1, 2, 0), box(1, 2, 2, 0), box(2, 2, 2, 0),
    // 253C ┼ ┽ ┾ ┿ ╀ ╁ ╂ ╃ ╄ ╅ ╆ ╇ ╈ ╉ ╊ ╋
    box(1, 1, 1, 1), box(2, 1, 1, 1), box(1, 2, 1, 1), box(2, 2, 1, 1),
    box(1, 1, 2, 1), box(1, 1, 1, 2), box(1, 1, 2, 2), box(2, 1, 2, 1),
    box(1, 2, 2, 1), box(2, 1, 1, 2), box(1, 2, 1, 2), box(2, 2, 2, 1),
    box(2, 2, 1, 2), box(2, 1, 2, 2), box(1, 2, 2, 2), box(2, 2, 2, 2),
    // 254C four dashed forms
    0, 0, 0, 0,
    // 2550 ═ ║ ╒ ╓ ╔ ╕ ╖ ╗
    box(3, 3, 0, 0), box(0, 0, 3, 3), box(0, 3, 0, 1), box(0, 1, 0, 3),
    box(0, 3, 0, 3), box(3, 0, 0, 1), box(1, 0, 0, 3), box(3, 0, 0, 3),
    // 2558 ╘ ╙ ╚ ╛ ╜ ╝
    box(0, 3, 1, 0), box(0, 1, 3, 0), box(0, 3, 3, 0), box(3, 0, 1, 0), box(1, 0, 3, 0), box(3, 0, 3, 0),
    // 255E ╞ ╟ ╠ ╡ ╢ ╣
    box(0, 3, 1, 1), box(0, 1, 3, 3), box(0, 3, 3, 3), box(3, 0, 1, 1), box(1, 0, 3, 3), box(3, 0, 3, 3),
    // 2564 ╤ ╥ ╦ ╧ ╨ ╩ ╪ ╫ ╬
    box(3, 3, 0, 1), box(1, 1, 0, 3), box(3, 3, 0, 3), box(3, 3, 1, 0), box(1, 1, 3, 0), box(3, 3, 3, 0),
    box(3, 3, 1, 1), box(1, 1, 3, 3), box(3, 3, 3, 3),
    // 256D four arcs and three diagonals: left to the font
    0, 0, 0, 0, 0, 0, 0,
    // 2574 ╴ ╵ ╶ ╷ ╸ ╹ ╺ ╻ ╼ ╽ ╾ ╿
    box(1, 0, 0, 0), box(0, 0, 1, 0), box(0, 1, 0, 0), box(0, 0, 0, 1),
    box(2, 0, 0, 0), box(0, 0, 2, 0), box(0, 2, 0, 0), box(0, 0, 0, 2),
    box(1, 2, 0, 0), box(0, 0, 1, 2), box(2, 1, 0, 0), box(0, 0, 2, 1),
};

// Quadrants U+2596..U+259F as a mask: 1 upper-left, 2 upper-right, 4 lower-left, 8 lower-right.
constexpr uint8_t kQuadrants[10] = {4, 8, 1, 1 | 4 | 8, 1 | 8, 1 | 2 | 4, 1 | 2 | 8, 2, 2 | 4, 2 | 4 | 8};

} // namespace

bool Renderer::draw_box_char(uint32_t cp, int x0, int y0, int w, uint32_t rgb) {
    const int h = cell_h_;
    const int x1 = x0 + w;
    const int y1 = y0 + h;
    // Thickness of a light line and the space inside a double one.
    int g = box_gap_;
    if (frame_lines_ == FrameLines::Tight) g = box_stroke_;
    if (frame_lines_ == FrameLines::Wide) g = std::max(g, std::min(cell_w_ / 2, cell_w_ - 2 - 2 * box_stroke_));
    const int t = frame_lines_ == FrameLines::Bold ? std::clamp((cell_w_ - 2 - g) / 2, box_stroke_, 2 * box_stroke_) : box_stroke_;

    const auto rect = [&](int left, int top, int right, int bottom) {
        if (right > left && bottom > top)
            target_->FillRectangle(D2D1::RectF(static_cast<float>(left), static_cast<float>(top),
                                               static_cast<float>(right), static_cast<float>(bottom)),
                                   brush_.Get());
    };
    brush_->SetColor(color(rgb));

    // --- Block elements ---
    if (cp >= 0x2580) {
        const int i = static_cast<int>(cp - 0x2580);
        const int xm = x0 + (w + 1) / 2; // halves and quadrants split here, so they tile
        const int ym = y0 + h / 2;
        if (i == 0x00) {
            rect(x0, y0, x1, ym); // ▀
        } else if (i <= 0x08) {
            rect(x0, y1 - (h * i + 4) / 8, x1, y1); // ▁..█ lower eighths
        } else if (i <= 0x0F) {
            rect(x0, y0, x0 + (w * (0x10 - i) + 4) / 8, y1); // ▉..▏ left eighths
        } else if (i == 0x10) {
            rect(xm, y0, x1, y1); // ▐
        } else if (i <= 0x13) {
            // ░ ▒ ▓: a flat tint is steadier than a dither pattern at any zoom.
            brush_->SetColor(D2D1::ColorF(rgb, 0.25f * static_cast<float>(i - 0x10)));
            rect(x0, y0, x1, y1);
        } else if (i == 0x14) {
            rect(x0, y0, x1, y0 + std::max(1, (h + 4) / 8)); // ▔
        } else if (i == 0x15) {
            rect(x1 - std::max(1, (w + 4) / 8), y0, x1, y1); // ▕
        } else {
            const uint8_t mask = kQuadrants[i - 0x16];
            if (mask & 1) rect(x0, y0, xm, ym);
            if (mask & 2) rect(xm, y0, x1, ym);
            if (mask & 4) rect(x0, ym, xm, y1);
            if (mask & 8) rect(xm, ym, x1, y1);
        }
        return true;
    }

    // --- Dashed lines ---
    int  dashes = 0;
    bool heavy = false;
    bool vertical = false;
    if (cp >= 0x2504 && cp <= 0x250B) {
        const int k = static_cast<int>(cp - 0x2504);
        dashes = k < 4 ? 3 : 4;
        heavy = (k & 1) != 0;
        vertical = (k & 2) != 0;
    } else if (cp >= 0x254C && cp <= 0x254F) {
        const int k = static_cast<int>(cp - 0x254C);
        dashes = 2;
        heavy = (k & 1) != 0;
        vertical = (k & 2) != 0;
    }
    if (dashes > 0) {
        const int a = heavy ? 2 * t : t;
        const int length = vertical ? h : w;
        for (int d = 0; d < dashes; ++d) {
            const int from = d * length / dashes;
            const int to = (d + 1) * length / dashes;
            const int end = to - std::max(1, (to - from) / 3);
            if (vertical)
                rect(x0 + (w - a) / 2, y0 + from, x0 + (w - a) / 2 + a, y0 + end);
            else
                rect(x0 + from, y0 + (h - a) / 2, x0 + end, y0 + (h - a) / 2 + a);
        }
        return true;
    }

    // --- Lines made of arms ---
    uint8_t arms = kBoxArms[cp - 0x2500];
    if (frame_round_ && cp >= 0x256D && cp <= 0x2570) { // the characters that are round already: to match
        constexpr uint8_t kArcs[4] = {box(0, 1, 0, 1), box(1, 0, 0, 1), box(1, 0, 1, 0), box(0, 1, 1, 0)};
        arms = kArcs[cp - 0x256D];
    }
    if (arms == 0) return false;
    const int L = arms & 3;
    const int R = (arms >> 2) & 3;
    const int U = (arms >> 4) & 3;
    const int D = (arms >> 6) & 3;

    // A round corner: a line from the left or right edge of the cell that turns
    // into one to the top or bottom edge. Its square corner would be at (px, py).
    const auto turn = [&](int px, int py, float radius) {
        const float cx = static_cast<float>(px) + static_cast<float>(t) / 2; // the middle of either line
        const float cy = static_cast<float>(py) + static_cast<float>(t) / 2;
        const float ox = R ? cx + radius : cx - radius; // of the circle
        const float oy = D ? cy + radius : cy - radius;
        const int   left = R ? px : static_cast<int>(std::floor(ox));
        const int   right = R ? static_cast<int>(std::ceil(ox)) : px + t;
        const int   top = D ? py : static_cast<int>(std::floor(oy));
        const int   bottom = D ? static_cast<int>(std::ceil(oy)) : py + t;
        target_->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(left), static_cast<float>(top), static_cast<float>(right),
                                                 static_cast<float>(bottom)),
                                     D2D1_ANTIALIAS_MODE_ALIASED);
        const D2D1_ANTIALIAS_MODE mode = target_->GetAntialiasMode(); // straight lines need none; this one does
        target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        target_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ox, oy), radius, radius), brush_.Get(), static_cast<float>(t));
        target_->SetAntialiasMode(mode);
        target_->PopAxisAlignedClip();
        // Straight on to the edges of the cell.
        rect(R ? right : x0, py, R ? x1 : left, py + t);
        rect(px, D ? bottom : y0, px + t, D ? y1 : top);
    };
    // As round as there is room for between the corner and those edges.
    const auto room = [&](int px, int py) {
        const float cx = static_cast<float>(px) + static_cast<float>(t) / 2;
        const float cy = static_cast<float>(py) + static_cast<float>(t) / 2;
        return std::min(R ? static_cast<float>(x1) - cx : cx - static_cast<float>(x0),
                        D ? static_cast<float>(y1) - cy : cy - static_cast<float>(y0));
    };
    if (frame_round_ && (L == 0) != (R == 0) && (U == 0) != (D == 0) && L + R == U + D) {
        if (L + R == 1) {
            const int px = x0 + (w - t) / 2;
            const int py = y0 + (h - t) / 2;
            turn(px, py, room(px, py));
            return true;
        }
        if (L + R == 3) {
            const int   near_x = x0 + (w - (2 * t + g)) / 2, far_x = near_x + t + g;
            const int   near_y = y0 + (h - (2 * t + g)) / 2, far_y = near_y + t + g;
            const float inner = room(R ? far_x : near_x, D ? far_y : near_y);
            turn(R ? far_x : near_x, D ? far_y : near_y, inner);
            turn(R ? near_x : far_x, D ? near_y : far_y, inner + static_cast<float>(t + g)); // around the same point
            return true;
        }
    }

    if (L != 3 && R != 3 && U != 3 && D != 3) {
        // Light and heavy only. Every arm runs from its edge to the far side of
        // the junction box, which fills corners square and joins mixed weights.
        const auto thick = [t](int style) { return style == 2 ? 2 * t : style == 1 ? t : 0; };
        const int  vw = std::max(thick(U), thick(D));
        const int  hh = std::max(thick(L), thick(R));
        const int  jw = vw ? vw : t;
        const int  jh = hh ? hh : t;
        const int  jx0 = x0 + (w - jw) / 2, jx1 = jx0 + jw;
        const int  jy0 = y0 + (h - jh) / 2, jy1 = jy0 + jh;
        if (L) rect(x0, y0 + (h - thick(L)) / 2, jx1, y0 + (h - thick(L)) / 2 + thick(L));
        if (R) rect(jx0, y0 + (h - thick(R)) / 2, x1, y0 + (h - thick(R)) / 2 + thick(R));
        if (U) rect(x0 + (w - thick(U)) / 2, y0, x0 + (w - thick(U)) / 2 + thick(U), jy1);
        if (D) rect(x0 + (w - thick(D)) / 2, jy0, x0 + (w - thick(D)) / 2 + thick(D), y1);
        return true;
    }

    // Double lines (mixed with light ones only; Unicode has no heavy+double).
    // Two strokes `a` and `b` per direction with a gap between them; a light
    // stroke `m` runs down the middle of that gap.
    const int xa = x0 + (w - (2 * t + g)) / 2, xae = xa + t, xb = xae + g, xbe = xb + t;
    const int ya = y0 + (h - (2 * t + g)) / 2, yae = ya + t, yb = yae + g, ybe = yb + t;
    const int xm = x0 + (w - t) / 2, xme = xm + t;
    const int ym = y0 + (h - t) / 2, yme = ym + t;

    // For a double arm, each stroke stops at the near perpendicular stroke when
    // that side also has a double arm (an inner corner), runs to the far one
    // when only the other side has (an outer corner), and otherwise meets the
    // middle. `same`/`other` are the perpendicular arms on the stroke's own side
    // and on the opposite side.
    if (L == 3) {
        rect(x0, ya, U == 3 ? xae : D == 3 ? xbe : xme, yae);
        rect(x0, yb, D == 3 ? xae : U == 3 ? xbe : xme, ybe);
    } else if (L == 1) {
        const bool cross = U == 3 || D == 3;
        rect(x0, ym, !cross || R ? xme : (U == 3 && D == 3) ? xae : xbe, yme);
    }
    if (R == 3) {
        rect(U == 3 ? xb : D == 3 ? xa : xm, ya, x1, yae);
        rect(D == 3 ? xb : U == 3 ? xa : xm, yb, x1, ybe);
    } else if (R == 1) {
        const bool cross = U == 3 || D == 3;
        rect(!cross || L ? xm : (U == 3 && D == 3) ? xb : xa, ym, x1, yme);
    }
    if (U == 3) {
        rect(xa, y0, xae, L == 3 ? yae : R == 3 ? ybe : yme);
        rect(xb, y0, xbe, R == 3 ? yae : L == 3 ? ybe : yme);
    } else if (U == 1) {
        const bool cross = L == 3 || R == 3;
        rect(xm, y0, xme, !cross || D ? yme : (L == 3 && R == 3) ? yae : ybe);
    }
    if (D == 3) {
        rect(xa, L == 3 ? yb : R == 3 ? ya : ym, xae, y1);
        rect(xb, R == 3 ? yb : L == 3 ? ya : ym, xbe, y1);
    } else if (D == 1) {
        const bool cross = L == 3 || R == 3;
        rect(xm, !cross || U ? ym : (L == 3 && R == 3) ? yb : ya, xme, y1);
    }
    return true;
}
