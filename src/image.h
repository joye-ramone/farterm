#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

// Result of a background decode, handed to the UI thread.
struct DecodedImage {
    uint64_t             id = 0;
    bool                 ok = false;
    int                  width = 0;  // already scaled down to fit the requested box
    int                  height = 0;
    int                  full_width = 0; // the picture's own size
    int                  full_height = 0;
    std::vector<uint8_t> bgra;       // premultiplied BGRA32, width * height * 4
};

// Image paths arrive in the terminal's output stream, which anything can write
// to (a remote host over ssh, a file being `type`d). So only a plain absolute
// path on a drive letter is accepted: no UNC or device paths (which could make
// us authenticate to a server of the sender's choosing), no relative paths, no
// alternate data streams. A mapped network drive is allowed: the user set that
// connection up themselves.
bool is_allowed_image_path(const std::wstring& path);

// Decodes `path` with WIC on a thread-pool thread, scaled to fit inside
// max_width x max_height, then posts `msg` to `hwnd` with a heap-allocated
// DecodedImage* in lParam. The receiver owns and deletes it.
bool decode_image_async(HWND hwnd, UINT msg, uint64_t id, const std::wstring& path, int max_width, int max_height);
