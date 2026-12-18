// Tests of the DDS decoder (src/dds.cpp). The files are made here, byte by
// byte, with pixels whose colours are known: what is checked is that every
// kind of file ends up as the right picture - the right way up, the channels
// in their places, alpha applied, the right level chosen.

#include "dds.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Report = void (*)(bool ok, const char* file, int line, const std::string& what);
Report g_report = nullptr;

#define DDS_CHECK(cond) g_report((cond), __FILE__, __LINE__, #cond)

const DdsLimits kLimits{32768, 160ull * 1000 * 1000};

// --- Making files ---

struct Bytes {
    std::vector<uint8_t> data;
    void u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) data.push_back(static_cast<uint8_t>(v >> (8 * i)));
    }
    void raw(std::initializer_list<int> bytes) {
        for (const int b : bytes) data.push_back(static_cast<uint8_t>(b));
    }
    void append(const std::vector<uint8_t>& more) { data.insert(data.end(), more.begin(), more.end()); }
};

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return static_cast<uint32_t>(static_cast<uint8_t>(a)) | static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8 |
           static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16 | static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24;
}

struct PixelFormat {
    uint32_t flags = 0;
    uint32_t four = 0;
    uint32_t bits = 0;
    uint32_t r = 0, g = 0, b = 0, a = 0;
};
const PixelFormat kArgb{0x41, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000};
const PixelFormat kXrgb{0x40, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0};
const PixelFormat kRgb24{0x40, 0, 24, 0x00FF0000, 0x0000FF00, 0x000000FF, 0};
const PixelFormat kGrey{0x20000, 0, 8, 0xFF, 0, 0, 0};
PixelFormat       compressed(uint32_t four) { return PixelFormat{0x4, four, 0, 0, 0, 0, 0}; }

// The header of a DDS file; `dxgi` adds the newer header with that format.
Bytes header(uint32_t width, uint32_t height, const PixelFormat& pf, uint32_t mips = 1, uint32_t dxgi = 0, uint32_t alpha_mode = 0,
             bool cube = false) {
    Bytes f;
    f.u32(fourcc('D', 'D', 'S', ' '));
    f.u32(124);
    f.u32(0x1 | 0x2 | 0x4 | 0x1000 | (mips > 1 ? 0x20000u : 0u));
    f.u32(height);
    f.u32(width);
    f.u32(0);
    f.u32(0);
    f.u32(mips > 1 ? mips : 0);
    for (int i = 0; i < 11; ++i) f.u32(0);
    f.u32(32);
    f.u32(dxgi ? 0x4 : pf.flags);
    f.u32(dxgi ? fourcc('D', 'X', '1', '0') : pf.four);
    f.u32(dxgi ? 0 : pf.bits);
    f.u32(dxgi ? 0 : pf.r);
    f.u32(dxgi ? 0 : pf.g);
    f.u32(dxgi ? 0 : pf.b);
    f.u32(dxgi ? 0 : pf.a);
    f.u32(0x1000 | (mips > 1 ? 0x400008u : 0u) | (cube ? 0x8u : 0u));
    f.u32(cube ? 0xFE00u : 0u);
    f.u32(0);
    f.u32(0);
    f.u32(0);
    if (dxgi) {
        f.u32(dxgi);
        f.u32(3); // a 2D texture
        f.u32(0);
        f.u32(1);
        f.u32(alpha_mode);
    }
    return f;
}

// Bits, lowest first: how the block formats are packed.
struct Bits {
    uint8_t block[16] = {};
    int     at = 0;
    void    put(uint32_t value, int count) {
        for (int i = 0; i < count; ++i, ++at)
            if (value >> i & 1) block[at / 8] = static_cast<uint8_t>(block[at / 8] | 1 << (at % 8));
    }
    std::vector<uint8_t> bytes() const { return std::vector<uint8_t>(block, block + 16); }
};

// Blocks of one colour each.
std::vector<uint8_t> bc1_block(unsigned r, unsigned g, unsigned b) { // r, b: 0..31, g: 0..63
    const unsigned c = r << 11 | g << 5 | b;
    return {static_cast<uint8_t>(c), static_cast<uint8_t>(c >> 8), 0, 0, 0, 0, 0, 0}; // second colour black, every pixel the first
}
std::vector<uint8_t> alpha_block(unsigned value) { return {static_cast<uint8_t>(value), 0, 0, 0, 0, 0, 0, 0}; }
std::vector<uint8_t> bc7_block(unsigned r, unsigned g, unsigned b) { // odd values 1..255; opaque
    Bits bits;
    bits.put(1 << 6, 7); // mode 6: one pair of colours, 7 bits a channel and one shared low bit
    for (const unsigned channel : {r, g, b, 255u}) {
        bits.put(channel >> 1, 7);
        bits.put(channel >> 1, 7);
    }
    bits.put(1, 1);
    bits.put(1, 1);
    return bits.bytes(); // every index 0: the first colour
}
std::vector<uint8_t> bc6_block(unsigned r, unsigned g, unsigned b) { // 0..1023 a channel
    Bits bits;
    bits.put(0x03, 5); // one pair of colours, ten bits a channel, stored whole
    for (int pass = 0; pass < 2; ++pass)
        for (const unsigned channel : {r, g, b}) bits.put(channel, 10);
    return bits.bytes();
}

// --- Reading the result ---

struct Pixel {
    int  b, g, r, a;
    bool operator==(const Pixel&) const = default;
};
Pixel at(const DdsPicture& p, int x, int y) {
    const uint8_t* q = p.bgra.data() + (static_cast<size_t>(y) * static_cast<size_t>(p.width) + static_cast<size_t>(x)) * 4;
    return {q[0], q[1], q[2], q[3]};
}
bool close_to(const Pixel& got, const Pixel& want, int by = 2) {
    return std::abs(got.b - want.b) <= by && std::abs(got.g - want.g) <= by && std::abs(got.r - want.r) <= by &&
           std::abs(got.a - want.a) <= by;
}
bool decode(const Bytes& file, DdsPicture& out, int box = 4096) {
    return decode_dds(file.data.data(), file.data.size(), box, box, kLimits, out);
}

// --- The tests ---

void plain_formats() {
    {
        // 32 bits with alpha, the colour not multiplied: what game UI textures are.
        Bytes f = header(2, 2, kArgb);
        f.raw({0, 0, 255, 255});     // opaque red
        f.raw({255, 255, 255, 128}); // white, half there
        f.raw({255, 255, 255, 0});   // white, not there at all
        f.raw({10, 20, 30, 255});
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        DDS_CHECK(p.width == 2 && p.height == 2 && p.full_width == 2 && p.full_height == 2);
        DDS_CHECK(p.bgra.size() == 16);
        if (p.bgra.size() == 16) {
            DDS_CHECK((at(p, 0, 0) == Pixel{0, 0, 255, 255}));
            DDS_CHECK((at(p, 1, 0) == Pixel{128, 128, 128, 128}));
            DDS_CHECK((at(p, 0, 1) == Pixel{0, 0, 0, 0}));
            DDS_CHECK((at(p, 1, 1) == Pixel{10, 20, 30, 255}));
        }
    }
    {
        // 32 bits without alpha: the unused byte is not transparency.
        Bytes f = header(1, 1, kXrgb);
        f.raw({10, 20, 30, 0});
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 4) DDS_CHECK((at(p, 0, 0) == Pixel{10, 20, 30, 255}));
    }
    {
        // 24 bits: an old format that has to be widened.
        Bytes f = header(2, 1, kRgb24);
        f.raw({10, 20, 30, 40, 50, 60});
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        DDS_CHECK(p.width == 2 && p.height == 1);
        if (p.bgra.size() == 8) {
            DDS_CHECK((at(p, 0, 0) == Pixel{10, 20, 30, 255}));
            DDS_CHECK((at(p, 1, 0) == Pixel{40, 50, 60, 255}));
        }
    }
    {
        // One channel of grey is grey, not red.
        Bytes f = header(1, 1, kGrey);
        f.raw({77});
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 4) DDS_CHECK((at(p, 0, 0) == Pixel{77, 77, 77, 255}));
    }
    {
        // Floating point is light: 1 is full, and 0.214 is mid grey on a screen.
        Bytes       f = header(1, 1, kArgb, 1, 2 /* R32G32B32A32_FLOAT */);
        const float rgba[4] = {1.0f, 0.0f, 0.2140f, 1.0f};
        f.data.insert(f.data.end(), reinterpret_cast<const uint8_t*>(rgba), reinterpret_cast<const uint8_t*>(rgba) + 16);
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 4) DDS_CHECK(close_to(at(p, 0, 0), Pixel{128, 0, 255, 255}));
    }
}

// What a file says it holds; the pixels do not matter here.
void descriptions() {
    const struct {
        Bytes          file;
        size_t         pixels; // bytes that follow the header
        const wchar_t* format;
        const wchar_t* details;
    } files[] = {
        {header(4, 4, kArgb), 64, L"DDS", L"32-bit with alpha"},
        {header(4, 4, kXrgb), 64, L"DDS", L"32-bit"},
        {header(4, 4, kRgb24), 48, L"DDS", L"24-bit"}, // the reader makes 32 bits of it
        {header(4, 4, kGrey), 16, L"DDS", L"8-bit"},
        {header(4, 4, kArgb, 1, 2 /* R32G32B32A32_FLOAT */), 256, L"DDS", L"128-bit float with alpha"},
        {header(4, 4, kArgb, 1, 29 /* R8G8B8A8_UNORM_SRGB */), 64, L"DDS sRGB", L"32-bit with alpha"},
        {header(8, 8, compressed(fourcc('D', 'X', 'T', '5')), 4), 64 + 16 * 3, L"DDS BC3 (DXT5)", L"4 mips"},
        {header(4, 4, kArgb, 1, 98 /* BC7_UNORM */), 16, L"DDS BC7", L""},
        {header(4, 4, kArgb, 1, 0, 0, true), 64 * 6, L"DDS", L"32-bit with alpha, cube map"},
    };
    for (const auto& f : files) {
        Bytes file = f.file;
        file.data.resize(file.data.size() + f.pixels);
        DdsPicture p;
        DDS_CHECK(decode(file, p));
        const std::wstring got = p.format + L" | " + p.details;
        const std::wstring want = std::wstring(f.format) + L" | " + f.details;
        std::string        both = "described as: ";
        for (const wchar_t c : got + L"; expected: " + want) both += static_cast<char>(c);
        g_report(got == want, __FILE__, __LINE__, both);
    }
}

void alpha_modes() {
    // The newer header can say what the alpha means.
    for (const uint32_t mode : {1u, 2u, 3u}) {
        Bytes f = header(1, 1, kArgb, 1, 87 /* B8G8R8A8_UNORM */, mode);
        f.raw({100, 100, 100, 128});
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() != 4) continue;
        if (mode == 1) DDS_CHECK((at(p, 0, 0) == Pixel{50, 50, 50, 128}));     // straight: multiplied here
        if (mode == 2) DDS_CHECK((at(p, 0, 0) == Pixel{100, 100, 100, 128})); // already multiplied
        if (mode == 3) DDS_CHECK((at(p, 0, 0) == Pixel{100, 100, 100, 255})); // "ignore it"
    }
}

void block_formats() {
    {
        // DXT1, four blocks of four colours: the blocks land where they belong.
        Bytes f = header(8, 8, compressed(fourcc('D', 'X', 'T', '1')));
        f.append(bc1_block(31, 0, 0));
        f.append(bc1_block(0, 63, 0));
        f.append(bc1_block(0, 0, 31));
        f.append(bc1_block(31, 63, 31));
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        DDS_CHECK(p.width == 8 && p.height == 8);
        if (p.bgra.size() == 8 * 8 * 4) {
            DDS_CHECK((at(p, 0, 0) == Pixel{0, 0, 255, 255}));
            DDS_CHECK((at(p, 3, 3) == Pixel{0, 0, 255, 255}));
            DDS_CHECK((at(p, 4, 0) == Pixel{0, 255, 0, 255}));
            DDS_CHECK((at(p, 7, 3) == Pixel{0, 255, 0, 255}));
            DDS_CHECK((at(p, 0, 4) == Pixel{255, 0, 0, 255}));
            DDS_CHECK((at(p, 7, 7) == Pixel{255, 255, 255, 255}));
        }
    }
    {
        // A size that is no multiple of four: the last blocks are only partly used.
        Bytes f = header(6, 5, compressed(fourcc('D', 'X', 'T', '1')));
        f.append(bc1_block(31, 0, 0));
        f.append(bc1_block(0, 63, 0));
        f.append(bc1_block(0, 0, 31));
        f.append(bc1_block(31, 63, 31));
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        DDS_CHECK(p.width == 6 && p.height == 5);
        if (p.bgra.size() == 6 * 5 * 4) {
            DDS_CHECK((at(p, 5, 0) == Pixel{0, 255, 0, 255}));
            DDS_CHECK((at(p, 0, 4) == Pixel{255, 0, 0, 255}));
            DDS_CHECK((at(p, 5, 4) == Pixel{255, 255, 255, 255}));
        }
    }
    {
        // DXT5: white at half alpha.
        Bytes f = header(4, 4, compressed(fourcc('D', 'X', 'T', '5')));
        f.append(alpha_block(128));
        f.append(bc1_block(31, 63, 31));
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 64) DDS_CHECK((at(p, 2, 1) == Pixel{128, 128, 128, 128}));
    }
    {
        // DXT3: alpha is four bits a pixel, written out.
        Bytes f = header(4, 4, compressed(fourcc('D', 'X', 'T', '3')));
        f.raw({0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00});
        f.append(bc1_block(31, 63, 31));
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 64) {
            DDS_CHECK((at(p, 0, 0) == Pixel{255, 255, 255, 255}));
            DDS_CHECK((at(p, 0, 3) == Pixel{0, 0, 0, 0}));
        }
    }
    {
        // One channel (ATI1 / BC4) is grey.
        Bytes f = header(4, 4, compressed(fourcc('A', 'T', 'I', '1')));
        f.append(alpha_block(200));
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 64) DDS_CHECK((at(p, 3, 3) == Pixel{200, 200, 200, 255}));
    }
    {
        // Two channels (ATI2 / BC5) are red and green.
        Bytes f = header(4, 4, compressed(fourcc('A', 'T', 'I', '2')));
        f.append(alpha_block(10));
        f.append(alpha_block(250));
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 64) DDS_CHECK((at(p, 1, 2) == Pixel{0, 250, 10, 255}));
    }
    {
        // Signed one channel: nought is mid grey.
        Bytes f = header(4, 4, kArgb, 1, 81 /* BC4_SNORM */);
        f.append(alpha_block(0));
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 64) DDS_CHECK((at(p, 0, 0) == Pixel{128, 128, 128, 255}));
    }
    {
        // BC7, which only the newer header can name.
        Bytes f = header(4, 4, kArgb, 1, 98 /* BC7_UNORM */);
        f.append(bc7_block(201, 101, 51));
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 64) {
            DDS_CHECK((at(p, 0, 0) == Pixel{51, 101, 201, 255}));
            DDS_CHECK((at(p, 3, 3) == Pixel{51, 101, 201, 255}));
        }
    }
    {
        // BC6H: light. Full red and blue, no green.
        Bytes f = header(4, 4, kArgb, 1, 95 /* BC6H_UF16 */);
        f.append(bc6_block(1023, 0, 1023));
        DdsPicture p;
        DDS_CHECK(decode(f, p));
        if (p.bgra.size() == 64) DDS_CHECK((at(p, 2, 2) == Pixel{255, 0, 255, 255}));
    }
}

void levels() {
    // 8x8 in one colour with a 4x4 copy in another: which one is decoded shows
    // in the colour.
    Bytes f = header(8, 8, kArgb, 2, 98 /* BC7_UNORM */);
    for (int i = 0; i < 4; ++i) f.append(bc7_block(201, 1, 1));
    f.append(bc7_block(1, 201, 1));
    {
        DdsPicture p; // shown at 4x4 or less: the small copy is enough
        DDS_CHECK(decode(f, p, 4));
        DDS_CHECK(p.width == 4 && p.height == 4 && p.full_width == 8 && p.full_height == 8);
        if (p.bgra.size() == 64) DDS_CHECK((at(p, 1, 1) == Pixel{1, 201, 1, 255}));
    }
    {
        DdsPicture p; // shown at 5x5: the small copy would have to be enlarged
        DDS_CHECK(decode(f, p, 5));
        DDS_CHECK(p.width == 8 && p.height == 8 && p.full_width == 8);
        if (p.bgra.size() == 256) DDS_CHECK((at(p, 6, 6) == Pixel{1, 1, 201, 255}));
    }
    {
        DdsPicture p; // room for all of it
        DDS_CHECK(decode(f, p));
        DDS_CHECK(p.width == 8);
        if (p.bgra.size() == 256) DDS_CHECK((at(p, 0, 7) == Pixel{1, 1, 201, 255}));
    }
    {
        // A cube: its first face is the picture.
        Bytes cube = header(1, 1, kXrgb, 1, 0, 0, true);
        for (int face = 0; face < 6; ++face) cube.raw({face * 40, 0, 0, 0});
        DdsPicture p;
        DDS_CHECK(decode(cube, p));
        DDS_CHECK(p.width == 1 && p.height == 1);
        if (p.bgra.size() == 4) DDS_CHECK((at(p, 0, 0) == Pixel{0, 0, 0, 255}));
    }
}

void bad_files() {
    DdsPicture p;
    {
        // Not a DDS file at all.
        Bytes f;
        for (int i = 0; i < 400; ++i) f.data.push_back(static_cast<uint8_t>(i * 37 + 11));
        DDS_CHECK(!decode(f, p));
    }
    {
        // The header promises pixels that are not there.
        Bytes f = header(64, 64, kArgb);
        f.raw({1, 2, 3, 4});
        DDS_CHECK(!decode(f, p));
        Bytes g = header(64, 64, kArgb, 1, 98);
        g.append(bc7_block(1, 1, 1));
        DDS_CHECK(!decode(g, p));
    }
    {
        // Cut off inside the header.
        Bytes f = header(4, 4, kArgb);
        f.data.resize(60);
        DDS_CHECK(!decode(f, p));
        DDS_CHECK(!decode_dds(nullptr, 0, 10, 10, kLimits, p));
    }
    {
        // Larger than a picture is allowed to be.
        Bytes f = header(40000, 4, kArgb);
        DDS_CHECK(!decode(f, p));
    }
    {
        // Every byte of a good header damaged in turn: nothing may crash, and
        // what is accepted must be a whole picture.
        Bytes good = header(4, 4, kArgb, 1, 98);
        good.append(bc7_block(201, 101, 51));
        for (size_t i = 0; i < 148; ++i) {
            for (const int value : {0x00, 0xFF, 0x80}) {
                Bytes f = good;
                f.data[i] = static_cast<uint8_t>(value);
                DdsPicture q;
                if (decode(f, q)) DDS_CHECK(q.width > 0 && q.height > 0 && q.bgra.size() == static_cast<size_t>(q.width) * static_cast<size_t>(q.height) * 4);
            }
        }
    }
}

} // namespace

void run_dds_tests(const char* which, Report report) {
    g_report = report;
    const std::string name = which;
    if (name == "plain") {
        plain_formats();
        descriptions();
    }
    if (name == "alpha") alpha_modes();
    if (name == "blocks") block_formats();
    if (name == "levels") levels();
    if (name == "bad") bad_files();
}

// farterm_tests --dds-list <file> [box]: decodes every file named in <file>
// (UTF-8, one path a line) the way the picture view would for a box of that
// many pixels a side, and says for each whether it worked, its size, the size
// it was decoded at and how long it took. For trying the decoder on real files.
int run_dds_list(const char* list_path, int box) {
    std::FILE* list = nullptr;
    if (fopen_s(&list, list_path, "rb") != 0 || !list) {
        std::printf("cannot open %s\n", list_path);
        return 2;
    }
    int           ok = 0, failed = 0;
    double        total_ms = 0, worst_ms = 0;
    char          line[2048];
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    while (std::fgets(line, sizeof(line), list)) {
        std::string path = line;
        while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
        if (path.size() >= 3 && static_cast<uint8_t>(path[0]) == 0xEF) path.erase(0, 3); // a byte order mark
        if (path.empty()) continue;
        wchar_t wide[2048];
        if (!MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide, 2048)) continue;
        const HANDLE file = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        std::vector<uint8_t> data;
        LARGE_INTEGER        size{};
        if (file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < (1ll << 30)) {
            data.resize(static_cast<size_t>(size.QuadPart));
            DWORD got = 0;
            if (!ReadFile(file, data.data(), static_cast<DWORD>(data.size()), &got, nullptr) || got != data.size()) data.clear();
        }
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);

        LARGE_INTEGER start{}, end{};
        QueryPerformanceCounter(&start);
        DdsPicture p;
        const bool good = !data.empty() && decode_dds(data.data(), data.size(), box, box, kLimits, p);
        QueryPerformanceCounter(&end);
        const double ms = static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
        total_ms += ms;
        if (ms > worst_ms) worst_ms = ms;
        good ? ++ok : ++failed;
        if (good)
            std::printf("ok    %5dx%-5d as %4dx%-4d %7.2f ms  %s\n", p.full_width, p.full_height, p.width, p.height, ms, path.c_str());
        else
            std::printf("FAILED %s\n", path.c_str());
    }
    std::fclose(list);
    std::printf("\n%d decoded, %d failed, %.1f ms in all, slowest %.2f ms\n", ok, failed, total_ms, worst_ms);
    return failed ? 1 : 0;
}
