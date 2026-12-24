#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// An .svg file drawn for showing.
struct SvgPicture {
    int                  width = 0; // as drawn
    int                  height = 0;
    int                  full_width = 0; // the size the file says it has
    int                  full_height = 0;
    std::vector<uint8_t> bgra; // premultiplied BGRA32, width * height * 4
};

struct SvgLimits {
    uint32_t max_side = 0;   // of what is drawn, in pixels
    uint64_t max_pixels = 0; // ...and its area
    uint32_t max_milliseconds = 10 * 1000; // for reading and drawing it
};

// Draws the SVG file held in `data` as large as fits in box_width x box_height,
// however small or large the file says it is. lunasvg does the work: shapes,
// gradients, patterns, masks, text and <style>, but no filters, scripts or
// animation. Text is drawn with the fonts in C:\Windows\Fonts. Pictures inside
// the file are shown if they are part of it; nothing else is ever opened.
//
// False for a file that is no SVG, and for one that would take unreasonably
// long or hold unreasonably much.
bool decode_svg(const uint8_t* data, size_t size, int box_width, int box_height, const SvgLimits& limits, SvgPicture& out);
