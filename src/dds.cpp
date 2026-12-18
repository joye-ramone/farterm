#include "dds.h"

#include <windows.h>

#include <DirectXTex.h>
#include <bcdec.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace {

using namespace DirectX;

// --- Rows on every core ---
// Blocks do not depend on each other, so the rows of blocks are shared out:
// this thread takes them a few at a time, and so does a pool thread for every
// other processor.

struct RowJob {
    std::atomic<int> next{0};
    int              count = 0;
    int              chunk = 1;
    void (*run)(const void* context, int row) = nullptr;
    const void* context = nullptr;
};

void work_rows(RowJob& job) {
    for (;;) {
        const int first = job.next.fetch_add(job.chunk);
        if (first >= job.count) return;
        const int end = std::min(job.count, first + job.chunk);
        for (int row = first; row < end; ++row) job.run(job.context, row);
    }
}

void CALLBACK rows_callback(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) { work_rows(*static_cast<RowJob*>(context)); }

template <typename Fn>
void for_rows(int count, int chunk, const Fn& fn) {
    RowJob job;
    job.count = count;
    job.chunk = std::max(1, chunk);
    job.run = [](const void* context, int row) { (*static_cast<const Fn*>(context))(row); };
    job.context = &fn;

    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const int chunks = (count + job.chunk - 1) / job.chunk;
    const int helpers = std::min(static_cast<int>(system.dwNumberOfProcessors), chunks) - 1;
    const PTP_WORK work = helpers > 0 ? CreateThreadpoolWork(rows_callback, &job, nullptr) : nullptr;
    if (work)
        for (int i = 0; i < helpers; ++i) SubmitThreadpoolWork(work);
    work_rows(job);
    if (work) {
        WaitForThreadpoolWorkCallbacks(work, FALSE); // the job is on this stack: nobody may still be in it
        CloseThreadpoolWork(work);
    }
}

// --- Pixels ---

enum class Alpha { Straight, Premultiplied, Opaque };

// One pixel as the window wants it: BGRA, the colour already multiplied by alpha.
inline void put(uint8_t* out, unsigned r, unsigned g, unsigned b, unsigned a, Alpha alpha) {
    if (alpha == Alpha::Opaque) {
        a = 255;
    } else if (alpha == Alpha::Straight && a != 255) {
        r = (r * a + 127) / 255;
        g = (g * a + 127) / 255;
        b = (b * a + 127) / 255;
    } else if (alpha == Alpha::Premultiplied) {
        // Never above alpha, whatever the file says: the blend would overflow.
        r = std::min(r, a);
        g = std::min(g, a);
        b = std::min(b, a);
    }
    out[0] = static_cast<uint8_t>(b);
    out[1] = static_cast<uint8_t>(g);
    out[2] = static_cast<uint8_t>(r);
    out[3] = static_cast<uint8_t>(a);
}

// Light as the screen's 0..255: values above 1 are cut off, not squeezed.
inline unsigned to_screen(float linear) {
    if (!(linear > 0.0f)) return 0; // negative, or not a number
    if (linear >= 1.0f) return 255;
    const float s = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    return static_cast<unsigned>(s * 255.0f + 0.5f);
}

// A signed channel (-1..1) shown the way normal maps are looked at: 0 is mid grey.
inline unsigned from_signed(uint8_t raw) { return static_cast<unsigned>(std::max<int>(static_cast<int8_t>(raw), -127) + 128); }

enum class Block { None, Bc1, Bc2, Bc3, Bc4, Bc5, Bc6, Bc7 };

struct BlockFormat {
    Block kind = Block::None;
    bool  is_signed = false;
};

BlockFormat block_format(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_BC1_TYPELESS:
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB: return {Block::Bc1, false};
    case DXGI_FORMAT_BC2_TYPELESS:
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_UNORM_SRGB: return {Block::Bc2, false};
    case DXGI_FORMAT_BC3_TYPELESS:
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB: return {Block::Bc3, false};
    case DXGI_FORMAT_BC4_TYPELESS:
    case DXGI_FORMAT_BC4_UNORM: return {Block::Bc4, false};
    case DXGI_FORMAT_BC4_SNORM: return {Block::Bc4, true};
    case DXGI_FORMAT_BC5_TYPELESS:
    case DXGI_FORMAT_BC5_UNORM: return {Block::Bc5, false};
    case DXGI_FORMAT_BC5_SNORM: return {Block::Bc5, true};
    case DXGI_FORMAT_BC6H_TYPELESS:
    case DXGI_FORMAT_BC6H_UF16: return {Block::Bc6, false};
    case DXGI_FORMAT_BC6H_SF16: return {Block::Bc6, true};
    case DXGI_FORMAT_BC7_TYPELESS:
    case DXGI_FORMAT_BC7_UNORM:
    case DXGI_FORMAT_BC7_UNORM_SRGB: return {Block::Bc7, false};
    default: return {};
    }
}

// Block compressed data: each 4x4 block is decoded into a small buffer and its
// pixels - fewer at the right and bottom edge of a size that is no multiple of
// four - go to the picture.
bool decode_blocks(const Image& src, BlockFormat format, Alpha alpha, uint8_t* out) {
    const size_t width = src.width;
    const size_t height = src.height;
    const size_t across = (width + 3) / 4;
    const size_t down = (height + 3) / 4;
    const size_t block_bytes = format.kind == Block::Bc1 || format.kind == Block::Bc4 ? 8 : 16;
    if (!src.pixels || src.rowPitch < across * block_bytes || src.slicePitch < src.rowPitch * down) return false;

    const bool one = format.kind == Block::Bc4; // one channel: grey
    const bool two = format.kind == Block::Bc5; // two channels: red and green
    // These carry no alpha of their own.
    if (one || two || format.kind == Block::Bc6) alpha = Alpha::Opaque;

    for_rows(static_cast<int>(down), 8, [&](int block_row) {
        const uint8_t* block = src.pixels + static_cast<size_t>(block_row) * src.rowPitch;
        const size_t   y0 = static_cast<size_t>(block_row) * 4;
        const size_t   rows = std::min<size_t>(4, height - y0);
        uint8_t        rgba[4 * 4 * 4];
        uint8_t        channels[4 * 4 * 2];
        float          light[4 * 4 * 3];
        for (size_t bx = 0; bx < across; ++bx, block += block_bytes) {
            switch (format.kind) {
            case Block::Bc1: bcdec_bc1(block, rgba, 16); break;
            case Block::Bc2: bcdec_bc2(block, rgba, 16); break;
            case Block::Bc3: bcdec_bc3(block, rgba, 16); break;
            case Block::Bc7: bcdec_bc7(block, rgba, 16); break;
            case Block::Bc4: bcdec_bc4(block, channels, 4, format.is_signed); break;
            case Block::Bc5: bcdec_bc5(block, channels, 8, format.is_signed); break;
            case Block::Bc6: bcdec_bc6h_float(block, light, 12, format.is_signed); break;
            case Block::None: break;
            }
            const size_t x0 = bx * 4;
            const size_t cols = std::min<size_t>(4, width - x0);
            for (size_t y = 0; y < rows; ++y) {
                uint8_t* to = out + ((y0 + y) * width + x0) * 4;
                for (size_t x = 0; x < cols; ++x, to += 4) {
                    const size_t at = y * 4 + x;
                    if (one) {
                        const unsigned v = format.is_signed ? from_signed(channels[at]) : channels[at];
                        put(to, v, v, v, 255, alpha);
                    } else if (two) {
                        const unsigned r = format.is_signed ? from_signed(channels[at * 2]) : channels[at * 2];
                        const unsigned g = format.is_signed ? from_signed(channels[at * 2 + 1]) : channels[at * 2 + 1];
                        put(to, r, g, 0, 255, alpha);
                    } else if (format.kind == Block::Bc6) {
                        put(to, to_screen(light[at * 3]), to_screen(light[at * 3 + 1]), to_screen(light[at * 3 + 2]), 255, alpha);
                    } else {
                        put(to, rgba[at * 4], rgba[at * 4 + 1], rgba[at * 4 + 2], rgba[at * 4 + 3], alpha);
                    }
                }
            }
        }
    });
    return true;
}

// Everything that is not block compressed: DirectXTex turns it into BGRA.
bool decode_plain(const Image& src, Alpha alpha, uint8_t* out) {
    Image image = src;
    if (IsTypeless(image.format)) {
        image.format = MakeTypelessUNORM(image.format);
        if (IsTypeless(image.format)) image.format = MakeTypelessFLOAT(image.format);
    }
    // Eight bits are shown as they are stored, whatever the file says about
    // gamma. Floating point is light, and is turned into screen values.
    const bool        light = FormatDataType(image.format) == FORMAT_TYPE_FLOAT;
    const DXGI_FORMAT target = light || IsSRGB(image.format) ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
    if (!HasAlpha(image.format)) alpha = Alpha::Opaque;

    ScratchImage  converted;
    const Image*  bgra = &image;
    const bool    as_it_is = image.format == DXGI_FORMAT_B8G8R8A8_UNORM || image.format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    if (!as_it_is) {
        if (FAILED(Convert(image, target, TEX_FILTER_DEFAULT | TEX_FILTER_FORCE_NON_WIC, TEX_THRESHOLD_DEFAULT, converted))) return false;
        bgra = converted.GetImage(0, 0, 0);
        if (!bgra || bgra->width != src.width || bgra->height != src.height) return false;
    }
    if (!bgra->pixels || bgra->rowPitch < bgra->width * 4) return false;

    const size_t width = bgra->width;
    for_rows(static_cast<int>(bgra->height), 64, [&](int row) {
        const uint8_t* from = bgra->pixels + static_cast<size_t>(row) * bgra->rowPitch;
        uint8_t*       to = out + static_cast<size_t>(row) * width * 4;
        for (size_t x = 0; x < width; ++x, from += 4, to += 4) put(to, from[2], from[1], from[0], from[3], alpha);
    });
    return true;
}

uint32_t u32_at(const uint8_t* data, size_t size, size_t at) {
    if (at + 4 > size) return 0;
    return data[at] | static_cast<uint32_t>(data[at + 1]) << 8 | static_cast<uint32_t>(data[at + 2]) << 16 |
           static_cast<uint32_t>(data[at + 3]) << 24;
}

// What the file holds, in words. Told from the file itself where the reader
// turns an old format into another one on the way in.
void describe(const uint8_t* data, size_t size, const TexMetadata& meta, DdsPicture& out) {
    out.format = L"DDS";
    switch (block_format(meta.format).kind) {
    case Block::Bc1: out.format += L" BC1 (DXT1)"; break;
    case Block::Bc2: out.format += L" BC2 (DXT3)"; break;
    case Block::Bc3: out.format += L" BC3 (DXT5)"; break;
    case Block::Bc4: out.format += L" BC4"; break;
    case Block::Bc5: out.format += L" BC5"; break;
    case Block::Bc6: out.format += L" BC6H"; break;
    case Block::Bc7: out.format += L" BC7"; break;
    case Block::None: {
        constexpr uint32_t kAlpha = 0x1, kFourCc = 0x4; // of the flags of the old header's pixel format, at 80
        const uint32_t     flags = u32_at(data, size, 80);
        const bool         old = (flags & kFourCc) == 0;
        const uint32_t     bits = old ? u32_at(data, size, 88) : static_cast<uint32_t>(BitsPerPixel(meta.format));
        if (bits > 0 && bits <= 128) out.details = std::to_wstring(bits) + L"-bit";
        if (FormatDataType(meta.format) == FORMAT_TYPE_FLOAT) out.details += L" float";
        if (old ? (flags & kAlpha) != 0 : HasAlpha(meta.format)) out.details += L" with alpha";
        break;
    }
    }
    if (IsSRGB(meta.format)) out.format += L" sRGB";
    const auto add = [&](const std::wstring& what) { out.details += (out.details.empty() ? L"" : L", ") + what; };
    if (meta.mipLevels > 1) add(std::to_wstring(meta.mipLevels) + L" mips");
    if (meta.IsCubemap()) add(meta.arraySize > 6 ? std::to_wstring(meta.arraySize / 6) + L" cube maps" : L"cube map");
    else if (meta.arraySize > 1) add(L"array of " + std::to_wstring(meta.arraySize));
    if (meta.depth > 1) add(L"volume of " + std::to_wstring(meta.depth));
}

} // namespace

bool decode_dds(const uint8_t* data, size_t size, int box_width, int box_height, const DdsLimits& limits, DdsPicture& out) {
    if (!data || size < 4 || box_width <= 0 || box_height <= 0) return false;

    // Headers that old tools wrote slightly wrong and sizes beyond what a
    // graphics card takes are read rather than refused, and grey stored as one
    // channel is shown as grey.
    const DDS_FLAGS flags = DDS_FLAGS_PERMISSIVE | DDS_FLAGS_ALLOW_LARGE_FILES | DDS_FLAGS_EXPAND_LUMINANCE;

    TexMetadata meta{};
    if (FAILED(GetMetadataFromDDSMemory(data, size, flags, meta))) return false;
    if (meta.width == 0 || meta.height == 0 || meta.width > limits.max_side || meta.height > limits.max_side ||
        static_cast<uint64_t>(meta.width) * meta.height > limits.max_pixels)
        return false;

    // The reader makes room for everything the header announces before it looks
    // whether the file holds it. A header that announces thousands of images, in
    // a file of a few bytes, must not get that far: what is announced has to fit
    // the file. Old formats that are widened on the way in grow at most fourfold
    // (8 bits to 32), and levels add a third.
    {
        const uint64_t images = static_cast<uint64_t>(std::max<size_t>(meta.arraySize, 1)) * std::max<size_t>(meta.depth, 1);
        const uint64_t top_bits = static_cast<uint64_t>(meta.width) * meta.height * std::max<size_t>(BitsPerPixel(meta.format), 1);
        if (meta.arraySize > 4096 || meta.depth > 4096 || meta.mipLevels > 16 || images > 4096) return false;
        if (top_bits / 8 * images > static_cast<uint64_t>(size) * 4 + 4096) return false;
    }

    // Two kinds of file come up short and are read all the same: old DXTn files
    // whose smallest levels were written with too few blocks, and files whose
    // header counts more levels than there are - of those the top one will do.
    ScratchImage file;
    if (FAILED(LoadFromDDSMemory(data, size, flags, &meta, file))) {
        file.Release();
        if (FAILED(LoadFromDDSMemory(data, size, flags | DDS_FLAGS_BAD_DXTN_TAILS, &meta, file))) {
            file.Release();
            if (FAILED(LoadFromDDSMemory(data, size, flags | DDS_FLAGS_IGNORE_MIPS, &meta, file))) return false;
        }
    }

    // The size the picture is wanted at, and the smallest level that still has it.
    const double scale = std::min({1.0, static_cast<double>(box_width) / static_cast<double>(meta.width),
                                   static_cast<double>(box_height) / static_cast<double>(meta.height)});
    const size_t want_width = std::max<size_t>(1, static_cast<size_t>(std::lround(static_cast<double>(meta.width) * scale)));
    const size_t want_height = std::max<size_t>(1, static_cast<size_t>(std::lround(static_cast<double>(meta.height) * scale)));
    const Image* level = file.GetImage(0, 0, 0);
    for (size_t mip = 1; mip < meta.mipLevels; ++mip) {
        const Image* smaller = file.GetImage(mip, 0, 0);
        if (!smaller || smaller->width < want_width || smaller->height < want_height) break;
        level = smaller;
    }
    if (!level || level->width == 0 || level->height == 0 || level->width > limits.max_side || level->height > limits.max_side) return false;

    const TEX_ALPHA_MODE mode = meta.GetAlphaMode();
    const Alpha alpha = mode == TEX_ALPHA_MODE_OPAQUE ? Alpha::Opaque : mode == TEX_ALPHA_MODE_PREMULTIPLIED ? Alpha::Premultiplied : Alpha::Straight;

    out.bgra.resize(level->width * level->height * 4);
    const BlockFormat blocks = block_format(level->format);
    const bool        ok = blocks.kind != Block::None ? decode_blocks(*level, blocks, alpha, out.bgra.data())
                                                      : !IsCompressed(level->format) && decode_plain(*level, alpha, out.bgra.data());
    if (!ok) {
        out.bgra.clear();
        return false;
    }
    out.width = static_cast<int>(level->width);
    out.height = static_cast<int>(level->height);
    out.full_width = static_cast<int>(meta.width);
    out.full_height = static_cast<int>(meta.height);
    describe(data, size, meta, out);
    return true;
}
