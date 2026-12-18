#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// A .dds file decoded for showing: one level of its first image (the first
// face of a cube, the first item of an array, the first slice of a volume).
struct DdsPicture {
    int                  width = 0;       // of the level that was decoded
    int                  height = 0;
    int                  full_width = 0;  // of the file's top level
    int                  full_height = 0;
    std::vector<uint8_t> bgra;            // premultiplied BGRA32, width * height * 4
    std::wstring         format;          // how the file holds it: "DDS BC7 sRGB"...
    std::wstring         details;         // ..."32-bit with alpha, 12 mips, cube map"; may be empty
};

struct DdsLimits {
    uint32_t max_side = 0;   // of the top level, in pixels
    uint64_t max_pixels = 0; // ...and its area
};

// Decodes the DDS file held in `data`. The reader is DirectXTex's, so the files
// it takes are the ones Direct3D programs take: old headers and the DX10 one,
// plain and block compressed formats. Windows' own DDS codec (BC1-BC3 only) is
// not used.
//
// The picture is wanted no larger than box_width x box_height. A file that
// carries smaller copies of itself (mip levels) is decoded from the smallest
// one that still fills that box, so a large texture costs no more than the
// size it is shown at. The caller scales the rest of the way.
bool decode_dds(const uint8_t* data, size_t size, int box_width, int box_height, const DdsLimits& limits, DdsPicture& out);
