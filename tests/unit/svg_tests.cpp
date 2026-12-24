// Tests of the SVG decoder (src/svg.cpp). What is checked is what farterm adds
// to lunasvg - the size, the order of the channels, no other files, limits for
// hostile files - and that the parts of SVG that matter are there at all.

#include "svg.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Report = void (*)(bool ok, const char* file, int line, const std::string& what);
Report g_report = nullptr;

#define SVG_CHECK(cond) g_report((cond), __FILE__, __LINE__, #cond)

const SvgLimits kLimits{32768, 160ull * 1000 * 1000};

bool decode(const std::string& text, int box_w, int box_h, SvgPicture& p) {
    return decode_svg(reinterpret_cast<const uint8_t*>(text.data()), text.size(), box_w, box_h, kLimits, p);
}

std::string svg(const std::string& attributes, const std::string& body) {
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" " + attributes + ">" + body + "</svg>";
}

// A pixel as 0xAARRGGBB.
uint32_t at(const SvgPicture& p, int x, int y) {
    uint32_t v = 0;
    std::memcpy(&v, p.bgra.data() + (static_cast<size_t>(y) * static_cast<size_t>(p.width) + static_cast<size_t>(x)) * 4, 4);
    return v;
}

size_t painted(const SvgPicture& p) {
    size_t n = 0;
    for (size_t i = 3; i < p.bgra.size(); i += 4) n += p.bgra[i] != 0;
    return n;
}

void test_size() {
    const std::string red = "<rect width='100%' height='100%' fill='#ff0000'/>";
    SvgPicture        p;
    // A small one fills the box, in its own proportions.
    SVG_CHECK(decode(svg("width='24' height='12' viewBox='0 0 24 12'", red), 480, 480, p));
    SVG_CHECK(p.full_width == 24 && p.full_height == 12 && p.width == 480 && p.height == 240);
    SVG_CHECK(p.bgra.size() == 480u * 240 * 4);
    SVG_CHECK(at(p, 0, 0) == 0xFFFF0000 && at(p, 479, 239) == 0xFFFF0000);
    // A large one is made to fit.
    SVG_CHECK(decode(svg("width='4000' height='1000'", red), 400, 400, p));
    SVG_CHECK(p.full_width == 4000 && p.width == 400 && p.height == 100);
    // The size is in the viewBox alone, or nowhere.
    SVG_CHECK(decode(svg("viewBox='0 0 30 60'", red), 600, 600, p));
    SVG_CHECK(p.full_width == 30 && p.full_height == 60 && p.width == 300 && p.height == 600);
    SVG_CHECK(decode(svg("", "<rect width='50' height='20'/>"), 500, 500, p));
    SVG_CHECK(p.width == 500 && p.height == 200);
    // Less than a pixel is no reason to lose the proportions.
    SVG_CHECK(decode(svg("viewBox='0 0 1 0.5'", red), 400, 400, p));
    SVG_CHECK(p.width == 400 && p.height == 200);
    // Half transparent red, multiplied by its alpha.
    SVG_CHECK(decode(svg("width='10' height='10'", "<rect width='10' height='10' fill='#ff0000' fill-opacity='0.5'/>"), 10, 10, p));
    const uint32_t half = at(p, 5, 5);
    SVG_CHECK((half >> 24) >= 126 && (half >> 24) <= 129 && ((half >> 16) & 0xFF) == (half >> 24) && (half & 0xFFFF) == 0);
}

void test_content() {
    SvgPicture p;
    // Colours that come from a style sheet, as drawing programs write them.
    SVG_CHECK(decode(svg("viewBox='0 0 10 10'", "<style>.a{fill:#0000ff}</style><rect class='a' width='10' height='10'/>"), 10, 10, p));
    SVG_CHECK(at(p, 5, 5) == 0xFF0000FF);
    // Text, in a font that is there and in one that is not.
    for (const char* font : {"Arial", "No Such Font"}) {
        SVG_CHECK(decode(svg("viewBox='0 0 100 40'", std::string("<text x='5' y='30' font-size='30' font-family='") + font + "'>HHH</text>"), 200, 80, p));
        SVG_CHECK(painted(p) > 500);
    }
    // The first of several alternatives that can be drawn, and no other.
    SVG_CHECK(decode(svg("viewBox='0 0 10 10'", "<g><switch><foreignObject><div>x</div></foreignObject><rect width='5' height='10' fill='#0000ff'/>"
                                                "<rect width='10' height='10' fill='#ff0000'/></switch><rect y='8' width='10' height='2' fill='#00ff00'/></g>"), 10, 10, p));
    SVG_CHECK(at(p, 2, 5) == 0xFF0000FF && at(p, 7, 5) == 0 && at(p, 7, 9) == 0xFF00FF00);
    // A mark at the start, and UTF-16.
    const std::string plain = svg("viewBox='0 0 10 10'", "<rect width='10' height='10' fill='#00ff00'/>");
    SVG_CHECK(decode("\xEF\xBB\xBF" + plain, 10, 10, p) && at(p, 5, 5) == 0xFF00FF00);
    std::string wide = "\xFF\xFE";
    for (const char c : plain) wide += std::string{c, '\0'};
    SVG_CHECK(decode(wide, 10, 10, p) && at(p, 5, 5) == 0xFF00FF00);
}

// A picture inside the file is shown if it is part of it; a file it names is not opened.
void test_no_files() {
    // One orange pixel (255, 128, 0) as BMP: made here, so that it is known to be readable.
    const uint8_t bmp[58] = {'B', 'M', 58, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 24, 0,
                             0,   0,   0,  0, 4, 0, 0, 0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 128, 255, 0};
    static const char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string base64;
    for (size_t i = 0; i < sizeof(bmp); i += 3) {
        const size_t   have = sizeof(bmp) - i;
        const uint32_t v = static_cast<uint32_t>(bmp[i]) << 16 | (have > 1 ? static_cast<uint32_t>(bmp[i + 1]) << 8 : 0) | (have > 2 ? bmp[i + 2] : 0u);
        base64 += kDigits[v >> 18];
        base64 += kDigits[v >> 12 & 63];
        base64 += have > 1 ? kDigits[v >> 6 & 63] : '=';
        base64 += have > 2 ? kDigits[v & 63] : '=';
    }
    const auto with = [](const std::string& href) { return svg("viewBox='0 0 10 10'", "<image width='10' height='10' xlink:href='" + href + "'/>"); };
    SvgPicture p;
    SVG_CHECK(decode(with("data:image/bmp;base64," + base64), 10, 10, p));
    SVG_CHECK(at(p, 5, 5) == 0xFFFF8000);

    char folder[MAX_PATH], path[MAX_PATH];
    GetTempPathA(MAX_PATH, folder);
    GetTempFileNameA(folder, "svg", 0, path);
    FILE* file = nullptr;
    if (fopen_s(&file, path, "wb") == 0) {
        std::fwrite(bmp, 1, sizeof(bmp), file);
        std::fclose(file);
    }
    SVG_CHECK(decode(with(path), 10, 10, p));
    SVG_CHECK(painted(p) == 0);
    DeleteFileA(path);
}

std::string repeated(const std::string& what, int times) {
    std::string all;
    for (int i = 0; i < times; ++i) all += what;
    return all;
}

void test_bad() {
    SvgPicture p;
    SVG_CHECK(!decode("", 100, 100, p));
    SVG_CHECK(!decode("not a picture at all", 100, 100, p));
    SVG_CHECK(!decode("<html><body/></html>", 100, 100, p));
    SVG_CHECK(!decode("<svg width='10' height='10'><rect", 100, 100, p));
    SVG_CHECK(!decode(svg("width='0' height='0'", ""), 100, 100, p));
    SVG_CHECK(p.bgra.empty());

    // Nested as no drawing is, and as some are.
    SVG_CHECK(!decode(svg("viewBox='0 0 9 9'", repeated("<g>", 200000) + repeated("</g>", 200000)), 100, 100, p));
    SVG_CHECK(decode(svg("viewBox='0 0 9 9'", repeated("<g>", 500) + "<rect width='9' height='9'/>" + repeated("</g>", 500)), 100, 100, p));
    SVG_CHECK(painted(p) == 100 * 100);

    // Ten times ten times ten... copies of a rectangle.
    std::string bomb = "<defs><g id='a0'><rect width='1' height='1'/></g>";
    for (int i = 1; i <= 12; ++i)
        bomb += "<g id='a" + std::to_string(i) + "'>" + repeated("<use xlink:href='#a" + std::to_string(i - 1) + "'/>", 10) + "</g>";
    SVG_CHECK(!decode(svg("viewBox='0 0 9 9'", bomb + "</defs><use xlink:href='#a12'/>"), 100, 100, p));

    // The same with patterns, which take no memory but time.
    std::string patterns = "<defs>";
    for (int i = 0; i < 40; ++i)
        patterns += "<pattern id='p" + std::to_string(i) + "' width='1' height='1'>" +
                    repeated("<rect width='9' height='9' fill='url(#p" + std::to_string(i + 1) + ")'/>", 4) + "</pattern>";
    const ULONGLONG since = GetTickCount64();
    const std::string endless = svg("viewBox='0 0 9 9'", patterns + "</defs><rect width='9' height='9' fill='url(#p0)'/>");
    SvgLimits         brief = kLimits;
    brief.max_milliseconds = 500;
    SVG_CHECK(!decode_svg(reinterpret_cast<const uint8_t*>(endless.data()), endless.size(), 100, 100, brief, p));
    SVG_CHECK(GetTickCount64() - since < 5000);

    // One that refers to itself is drawn without that part.
    SVG_CHECK(decode(svg("viewBox='0 0 9 9'", "<g id='x'><rect width='9' height='9'/><use xlink:href='#x'/></g>"), 100, 100, p));

    // Any piece of a file, and a file with bytes changed: whatever comes of it, it comes back.
    const std::string whole = svg("viewBox='0 0 50 50'",
                                  "<style>.a{fill:red}</style><defs><linearGradient id='g'><stop offset='0' stop-color='red'/></linearGradient>"
                                  "<clipPath id='c'><circle cx='9' cy='9' r='9'/></clipPath></defs><path class='a' d='M1 1L20 5C1 2 3 4 5 6A5 5 0 0 1 9 9z' "
                                  "stroke='url(#g)' stroke-dasharray='1 2' transform='rotate(5)'/><g clip-path='url(#c)'><text x='3' y='9'>x&amp;y</text></g>");
    for (size_t n = 0; n < whole.size(); n += 7) decode(whole.substr(0, n), 40, 40, p);
    uint32_t seed = 12345;
    for (int round = 0; round < 1500; ++round) {
        std::string changed = whole;
        for (int i = 0; i < 4; ++i) {
            seed = seed * 1664525 + 1013904223;
            changed[(seed >> 8) % changed.size()] = "0123456789.-eE<>/'\"#%() zMAC"[(seed >> 3) % 28];
        }
        decode(changed, 40, 40, p);
    }
    SVG_CHECK(true);
}

void write_bmp(const std::string& path, const SvgPicture& p) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = p.width;
    info.biHeight = -p.height;
    info.biPlanes = 1;
    info.biBitCount = 32;
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + static_cast<DWORD>(p.bgra.size());
    std::vector<uint8_t> on_white = p.bgra;
    for (size_t i = 0; i < on_white.size(); i += 4)
        for (size_t c = 0; c < 3; ++c) on_white[i + c] = static_cast<uint8_t>(on_white[i + c] + 255 - p.bgra[i + 3]);
    FILE* out = nullptr;
    if (fopen_s(&out, path.c_str(), "wb") != 0) return;
    std::fwrite(&file, sizeof(file), 1, out);
    std::fwrite(&info, sizeof(info), 1, out);
    std::fwrite(on_white.data(), 1, on_white.size(), out);
    std::fclose(out);
}

} // namespace

void run_svg_tests(const char* which, Report report) {
    g_report = report;
    if (std::strcmp(which, "size") == 0) test_size();
    if (std::strcmp(which, "content") == 0) test_content();
    if (std::strcmp(which, "files") == 0) test_no_files();
    if (std::strcmp(which, "bad") == 0) test_bad();
}

// Draws the files listed in a text file, one path a line, and says how long
// each took; with a folder, each is also written there as 1.bmp, 2.bmp... on white.
int run_svg_list(const char* list_path, int box, const char* folder) {
    FILE* list = nullptr;
    if (fopen_s(&list, list_path, "rb") != 0) return 2;
    int  ok = 0, failed = 0;
    char line[2048];
    while (std::fgets(line, sizeof(line), list)) {
        std::string path = line;
        while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
        if (path.empty()) continue;
        std::vector<uint8_t> data;
        FILE*                file = nullptr;
        if (fopen_s(&file, path.c_str(), "rb") == 0) {
            uint8_t part[65536];
            while (const size_t got = std::fread(part, 1, sizeof(part), file)) data.insert(data.end(), part, part + got);
            std::fclose(file);
        }
        LARGE_INTEGER frequency{}, start{}, end{};
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&start);
        SvgPicture p;
        const bool good = decode_svg(data.data(), data.size(), box, box, kLimits, p);
        QueryPerformanceCounter(&end);
        const double ms = static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
        good ? ++ok : ++failed;
        std::printf("%s %5dx%-5d as %4dx%-4d %8.2f ms  %s\n", good ? "ok    " : "FAILED", p.full_width, p.full_height, p.width, p.height, ms, path.c_str());
        if (good && folder) write_bmp(std::string(folder) + "\\" + std::to_string(ok + failed) + ".bmp", p);
    }
    std::fclose(list);
    std::printf("\n%d drawn, %d failed\n", ok, failed);
    return failed ? 1 : 0;
}
