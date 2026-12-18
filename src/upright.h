#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// Which way up a photo was taken, as its file tells it (the EXIF orientation):
// 1 as it is, 2 mirrored, 3 upside down, 4 both, 5 to 8 the same four lying on
// their side. Cameras and phones store the pixels as the sensor had them.

// Whether the picture stands up only when its width and height change places.
inline bool is_sideways(int orientation) { return orientation >= 5 && orientation <= 8; }

// Turns 32-bit pixels the right way up, and `width` and `height` with them.
// Anything but 2 to 8 leaves them alone.
inline void turn_upright(std::vector<uint8_t>& pixels, int& width, int& height, int orientation) {
    if (orientation < 2 || orientation > 8 || width <= 0 || height <= 0) return;
    const bool   sideways = is_sideways(orientation);
    const int    new_w = sideways ? height : width;
    const int    new_h = sideways ? width : height;
    // For each, where the first pixel of the result comes from, and how far
    // apart in the source its neighbours to the right and below are.
    const bool from_right = orientation == 2 || orientation == 3 || orientation == 7 || orientation == 8;
    const bool from_bottom = orientation == 3 || orientation == 4 || orientation == 6 || orientation == 7;
    const ptrdiff_t across = from_right ? -1 : 1;
    const ptrdiff_t down = from_bottom ? -static_cast<ptrdiff_t>(width) : static_cast<ptrdiff_t>(width);
    const ptrdiff_t first = (from_right ? width - 1 : 0) + (from_bottom ? static_cast<ptrdiff_t>(height - 1) * width : 0);
    const ptrdiff_t step_x = sideways ? down : across;
    const ptrdiff_t step_y = sideways ? across : down;

    std::vector<uint8_t> turned(pixels.size());
    constexpr int        kTile = 32; // in squares: a column at a time would miss the cache at every pixel
    for (int ty = 0; ty < new_h; ty += kTile)
        for (int tx = 0; tx < new_w; tx += kTile)
            for (int y = ty; y < std::min(ty + kTile, new_h); ++y)
                for (int x = tx; x < std::min(tx + kTile, new_w); ++x) {
                    const ptrdiff_t from = first + x * step_x + y * step_y;
                    std::memcpy(&turned[(static_cast<size_t>(y) * static_cast<size_t>(new_w) + static_cast<size_t>(x)) * 4],
                                &pixels[static_cast<size_t>(from) * 4], 4);
                }
    pixels = std::move(turned);
    width = new_w;
    height = new_h;
}
