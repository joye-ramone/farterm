#include "svg.h"

#include <windows.h>

#include <farterm_limits.h>
#include <lunasvg.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>

namespace {

constexpr size_t kMaxFileBytes = 64u * 1024 * 1024;
constexpr size_t kMaxElements = 1000 * 1000;
constexpr size_t kMaxNesting = 1000;

// lunasvg walks the document by recursion, and how deep that goes is up to the
// file. So it gets a thread of its own with room to spare; only what is used
// of it takes memory.
constexpr SIZE_T kStackBytes = 512u * 1024 * 1024;

struct Work {
    std::string_view text;
    int              box_width = 0;
    int              box_height = 0;
    SvgLimits        limits;
    SvgPicture*      out = nullptr;
    bool             ok = false;
};

// The size in whole pixels, in the proportions of width x height. A picture that
// says it is 1 x 0.6 would be square if that were simply rounded; it counts as
// larger instead.
void whole_size(double width, double height, int max_side, int& w, int& h) {
    if (const double most = std::max(width, height); most > max_side) {
        width *= max_side / most;
        height *= max_side / most;
    }
    const auto whole = [](double side) { return std::max(1.0, std::round(side)); };
    while (std::abs(whole(width) / whole(height) * height / width - 1.0) > 0.02 && std::max(width, height) * 2 <= 4096) {
        width *= 2;
        height *= 2;
    }
    w = std::max(1, static_cast<int>(std::lround(width)));
    h = std::max(1, static_cast<int>(std::lround(height)));
}

bool draw(const Work& work) {
    lunasvg::beginWork({kMaxElements, kMaxNesting, work.limits.max_milliseconds});
    const std::unique_ptr<lunasvg::Document> document = lunasvg::Document::loadFromData(work.text.data(), work.text.size());
    if (!document || lunasvg::workWasCut()) return false;
    const double width = document->width();
    const double height = document->height();
    if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0) return false;

    SvgPicture& out = *work.out;
    whole_size(width, height, static_cast<int>(work.limits.max_side), out.full_width, out.full_height);

    const double scale = std::min(static_cast<double>(work.box_width) / out.full_width, static_cast<double>(work.box_height) / out.full_height);
    out.width = std::max(1, static_cast<int>(std::lround(out.full_width * scale)));
    out.height = std::max(1, static_cast<int>(std::lround(out.full_height * scale)));
    // A box made for the picture is met exactly, or it would be scaled by a pixel on the screen.
    if (std::abs(out.width - work.box_width) <= 1 && std::abs(out.height - work.box_height) <= 1) {
        out.width = work.box_width;
        out.height = work.box_height;
    }
    if (static_cast<uint32_t>(std::max(out.width, out.height)) > work.limits.max_side ||
        static_cast<uint64_t>(out.width) * static_cast<uint64_t>(out.height) > work.limits.max_pixels)
        return false;

    out.bgra.assign(static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 4, 0);
    lunasvg::Bitmap bitmap(out.bgra.data(), out.width, out.height, out.width * 4);
    document->render(bitmap, lunasvg::Matrix(static_cast<float>(out.width / width), 0, 0, static_cast<float>(out.height / height), 0, 0));
    return !lunasvg::workWasCut();
}

DWORD WINAPI draw_thread(void* context) {
    Work& work = *static_cast<Work*>(context);
    work.ok = draw(work);
    return 0;
}

} // namespace

bool decode_svg(const uint8_t* data, size_t size, int box_width, int box_height, const SvgLimits& limits, SvgPicture& out) {
    if (!data || size < 4 || size > kMaxFileBytes || box_width <= 0 || box_height <= 0) return false;

    std::string_view text(reinterpret_cast<const char*>(data), size);
    std::string      converted;
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    } else if (text.starts_with("\xFF\xFE")) { // UTF-16, as some programs save it
        std::wstring wide(size / 2 - 1, L'\0');
        std::copy_n(data + 2, wide.size() * 2, reinterpret_cast<uint8_t*>(wide.data()));
        const int length = static_cast<int>(wide.size());
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, nullptr, 0, nullptr, nullptr);
        if (bytes <= 0) return false;
        converted.resize(static_cast<size_t>(bytes));
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, converted.data(), bytes, nullptr, nullptr);
        text = converted;
    }

    Work         work{text, box_width, box_height, limits, &out};
    const HANDLE thread = CreateThread(nullptr, kStackBytes, draw_thread, &work, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!thread) return false;
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    if (!work.ok) out = SvgPicture{};
    return work.ok;
}
