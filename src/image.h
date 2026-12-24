#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

// What tells one state of a file from another.
struct FileStamp {
    uint64_t written = 0; // 0: not known
    uint64_t size = 0;

    bool operator==(const FileStamp&) const = default;
};

// Result of a background decode, handed to the UI thread.
struct DecodedImage {
    uint64_t             id = 0;
    bool                 ok = false;
    bool                 unchanged = false; // the file is still as `known` said: ok, and no pixels
    std::wstring         path;       // what was asked for...
    int                  max_width = 0; // ...and the box it was to fit
    int                  max_height = 0;
    FileStamp            stamp;      // the file, when it was read
    int                  width = 0;  // already made to fit the requested box
    int                  height = 0;
    int                  full_width = 0; // the picture's own size
    int                  full_height = 0;
    bool                 vector = false; // drawn, not made of pixels: sharp at any size, so it is enlarged to fill its box
    std::vector<uint8_t> bgra;       // premultiplied BGRA32, width * height * 4
    std::wstring         format;     // what the file is: "JPEG", "DDS BC7"...
    std::wstring         details;    // ...and more about it: "24-bit", "32-bit with alpha, 3 pages"; may be empty
};

// Image paths arrive in the terminal's output stream, which anything can write
// to (a remote host over ssh, a file being `type`d). So only a plain absolute
// path on a drive letter is accepted: no UNC or device paths (which could make
// us authenticate to a server of the sender's choosing), no relative paths, no
// alternate data streams. A mapped network drive is allowed: the user set that
// connection up themselves.
bool is_allowed_image_path(const std::wstring& path);

// Decodes `path` - with WIC, or as DDS or SVG by its name - on a thread-pool thread, scaled to fit inside
// max_width x max_height, then posts `msg` to `hwnd` with a heap-allocated
// DecodedImage* in lParam. The receiver owns and deletes it. With a `known`
// stamp, a file that still has it is not decoded again (`unchanged`).
bool decode_image_async(HWND hwnd, UINT msg, uint64_t id, const std::wstring& path, int max_width, int max_height,
                        const FileStamp& known = {});
