// Three functions the vendored part of DirectXTex refers to that live in files
// not taken along (DirectXTexMipmaps.cpp and DirectXTexCompress.cpp, which
// would bring the resizer and the block compressors with them). The two that
// count levels are small and are written out here, to the same rules; the third
// belongs to a question farterm never asks.

#include <DirectXTex.h>

namespace {

size_t count_levels(size_t width, size_t height, size_t depth) {
    size_t levels = 1;
    while (width > 1 || height > 1 || depth > 1) {
        if (width > 1) width >>= 1;
        if (height > 1) height >>= 1;
        if (depth > 1) depth >>= 1;
        ++levels;
    }
    return levels;
}

// 0 asks for the full chain; a count is accepted only if the size has that many.
bool settle_levels(size_t most, size_t& levels) {
    if (levels > 1) return levels <= most;
    levels = levels == 0 ? most : 1;
    return true;
}

} // namespace

namespace DirectX {

bool __cdecl CalculateMipLevels(size_t width, size_t height, size_t& mipLevels) noexcept {
    return settle_levels(count_levels(width, height, 1), mipLevels);
}

bool __cdecl CalculateMipLevels3D(size_t width, size_t height, size_t depth, size_t& mipLevels) noexcept {
    return settle_levels(count_levels(width, height, depth), mipLevels);
}

namespace Internal {

// Whether a block compressed image has no transparent pixel: asked only by
// ScratchImage::IsAlphaAllOpaque, which is not called. "No" is the safe answer.
bool __cdecl IsAlphaAllOpaqueBC(const Image&) noexcept { return false; }

} // namespace Internal
} // namespace DirectX
