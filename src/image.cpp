#include "image.h"

#include "dds.h"
#include "svg.h"
#include "upright.h"

#include <objbase.h>
#include <wincodec.h>
#include <winioctl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <memory>
#include <new>

using Microsoft::WRL::ComPtr;

namespace {

constexpr size_t    kMaxPathChars = 1024;
constexpr LONGLONG  kMaxFileBytes = 256ll * 1024 * 1024;
constexpr UINT      kMaxSourceSide = 32768;
constexpr ULONGLONG kMaxSourcePixels = 160ull * 1000 * 1000;

struct Job {
    HWND         hwnd = nullptr;
    UINT         msg = 0;
    uint64_t     id = 0;
    std::wstring path;
    int          max_width = 0;
    int          max_height = 0;
    FileStamp    known;
};

// Where the open file really is. The check of the name before opening sees only
// its last part: a folder further up may be a link to a network share, and the
// name may have been swapped for a link in between. So the answer is taken from
// the handle itself. A file on a network drive the user mapped is fine; a path
// that started on a local drive and ended up on a server is not.
bool stays_off_network(HANDLE file, const wchar_t* full_path) {
    const wchar_t root[] = {full_path[0], L':', L'\\', L'\0'};
    if (GetDriveTypeW(root) == DRIVE_REMOTE) return true;
    wchar_t     device[kMaxPathChars + 256];
    const DWORD n = GetFinalPathNameByHandleW(file, device, static_cast<DWORD>(std::size(device)),
                                              FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
    if (n == 0 || n >= std::size(device)) return false;
    // Every network redirector is reached through the multiple UNC provider.
    static const wchar_t kMup[] = L"\\Device\\Mup\\";
    return _wcsnicmp(device, kMup, std::size(kMup) - 1) != 0;
}

// Opens the file for reading only if it really is an ordinary disk file.
HANDLE open_ordinary_file(const std::wstring& requested) {
    // Normalise ("..", "/", trailing dots) and switch to the \\?\ form: that
    // lifts the MAX_PATH limit and turns off the DOS device names (CON, NUL...).
    wchar_t     full[kMaxPathChars + 8];
    const DWORD n = GetFullPathNameW(requested.c_str(), static_cast<DWORD>(std::size(full)), full, nullptr);
    if (n < 4 || n >= std::size(full) || full[1] != L':' || full[2] != L'\\') return INVALID_HANDLE_VALUE;
    const std::wstring path = std::wstring(L"\\\\?\\") + full;

    // Look at the name itself first, without following a link: a symlink or
    // junction could point at a network share, which the path check exists to
    // prevent. Other reparse points (cloud placeholders, dedup) are fine.
    {
        const HANDLE probe = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                         FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (probe == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
        FILE_ATTRIBUTE_TAG_INFO info{};
        const bool known = GetFileInformationByHandleEx(probe, FileAttributeTagInfo, &info, sizeof(info)) != FALSE;
        CloseHandle(probe);
        if (!known || (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return INVALID_HANDLE_VALUE;
        if ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            (info.ReparseTag == IO_REPARSE_TAG_SYMLINK || info.ReparseTag == IO_REPARSE_TAG_MOUNT_POINT))
            return INVALID_HANDLE_VALUE;
    }

    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;

    LARGE_INTEGER size{};
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        size.QuadPart > kMaxFileBytes || !stays_off_network(file, full)) {
        CloseHandle(file);
        return INVALID_HANDLE_VALUE;
    }
    return file;
}

// Whether the name says DDS. Such a file never goes to Windows' own codec,
// which reads three of the formats a DDS file can hold.
bool is_dds_name(const std::wstring& path) {
    return path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".dds") == 0;
}

// The same for SVG, which Windows has no codec for.
bool is_svg_name(const std::wstring& path) {
    return path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".svg") == 0;
}

// The whole of an open file, or nothing if it cannot be had.
std::unique_ptr<uint8_t[]> read_all(HANDLE file, size_t& size) {
    size = 0;
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || length.QuadPart <= 0 || length.QuadPart > kMaxFileBytes) return nullptr;
    const size_t               total = static_cast<size_t>(length.QuadPart);
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[total]);
    if (!data) return nullptr;
    for (size_t done = 0; done < total;) {
        const DWORD ask = static_cast<DWORD>(std::min<size_t>(total - done, 64u * 1024 * 1024));
        DWORD       got = 0;
        if (!ReadFile(file, data.get() + done, ask, &got, nullptr) || got == 0) return nullptr;
        done += got;
    }
    size = total;
    return data;
}

FileStamp stamp_of(HANDLE file) {
    FILETIME      written{};
    LARGE_INTEGER size{};
    if (!GetFileTime(file, nullptr, nullptr, &written) || !GetFileSizeEx(file, &size)) return {};
    return {static_cast<uint64_t>(written.dwHighDateTime) << 32 | written.dwLowDateTime, static_cast<uint64_t>(size.QuadPart)};
}

// Which way up the photo is, as its file says; 1 if it says nothing. Windows'
// decoders hand over the pixels as they are stored and leave this to us. (The
// one for HEIF turns the picture itself, and then says 1.)
int orientation_of(IWICBitmapFrameDecode* frame) {
    ComPtr<IWICMetadataQueryReader> metadata;
    if (FAILED(frame->GetMetadataQueryReader(&metadata))) return 1;
    PROPVARIANT value;
    PropVariantInit(&value);
    int orientation = 1;
    if (SUCCEEDED(metadata->GetMetadataByName(L"System.Photo.Orientation", &value)) && value.vt == VT_UI2)
        orientation = value.uiVal;
    PropVariantClear(&value);
    return orientation >= 1 && orientation <= 8 ? orientation : 1;
}

// What the file is, in words.
void describe(IWICImagingFactory* factory, IWICBitmapDecoder* decoder, IWICBitmapFrameDecode* frame, const std::wstring& path,
              DecodedImage& out) {
    GUID container{};
    decoder->GetContainerFormat(&container);
    const struct {
        const GUID&    id;
        const wchar_t* name;
        const wchar_t* frames; // what it has several of, if it has
    } known[] = {
        {GUID_ContainerFormatPng, L"PNG", L" frames"},   {GUID_ContainerFormatJpeg, L"JPEG", L" pictures"},
        {GUID_ContainerFormatBmp, L"BMP", L" pictures"}, {GUID_ContainerFormatGif, L"GIF", L" frames"},
        {GUID_ContainerFormatTiff, L"TIFF", L" pages"},  {GUID_ContainerFormatIco, L"ICO", L" sizes"},
        {GUID_ContainerFormatWmp, L"JPEG XR", L" pictures"}, {GUID_ContainerFormatWebp, L"WebP", L" frames"},
        {GUID_ContainerFormatHeif, L"HEIF", L" pictures"},
    };
    const wchar_t* frames = L" pictures";
    for (const auto& k : known)
        if (container == k.id) {
            out.format = k.name;
            frames = k.frames;
        }
    if (path.size() > 5 && _wcsicmp(path.c_str() + path.size() - 5, L".avif") == 0) out.format = L"AVIF"; // HEIF around another codec

    WICPixelFormatGUID           pixels{};
    ComPtr<IWICComponentInfo>    info;
    ComPtr<IWICPixelFormatInfo2> format;
    UINT                         bits = 0;
    if (SUCCEEDED(frame->GetPixelFormat(&pixels)) && SUCCEEDED(factory->CreateComponentInfo(pixels, &info)) &&
        SUCCEEDED(info.As(&format)) && SUCCEEDED(format->GetBitsPerPixel(&bits)) && bits > 0) {
        UINT                               channels = 0;
        BOOL                               alpha = FALSE;
        WICPixelFormatNumericRepresentation numbers = WICPixelFormatNumericRepresentationUnspecified;
        format->GetChannelCount(&channels);
        format->SupportsTransparency(&alpha);
        format->GetNumericRepresentation(&numbers);
        out.details = std::to_wstring(bits) + L"-bit";
        if (numbers == WICPixelFormatNumericRepresentationIndexed) out.details += L" palette";
        else if (channels == 1) out.details += L" grey";
        if (numbers == WICPixelFormatNumericRepresentationFloat) out.details += L" float";
        if (alpha) out.details += L" with alpha";
    }
    UINT count = 0;
    if (SUCCEEDED(decoder->GetFrameCount(&count)) && count > 1)
        out.details += (out.details.empty() ? L"" : L", ") + std::to_wstring(count) + frames;
}

bool decode(const Job& job, DecodedImage& out) {
    const HANDLE file = open_ordinary_file(job.path);
    if (file == INVALID_HANDLE_VALUE) return false;
    const auto close_file = [file](void*) { CloseHandle(file); };
    const std::unique_ptr<void, decltype(close_file)> file_guard(file, close_file);

    out.stamp = stamp_of(file);
    if (job.known.written != 0 && job.known == out.stamp) {
        out.unchanged = true;
        return true;
    }

    if (is_svg_name(job.path)) { // drawn at the size wanted: nothing is left to scale
        size_t                           size = 0;
        const std::unique_ptr<uint8_t[]> data = read_all(file, size);
        SvgPicture                       svg;
        if (!data || !decode_svg(data.get(), size, job.max_width, job.max_height, SvgLimits{kMaxSourceSide, kMaxSourcePixels}, svg))
            return false;
        out.width = svg.width;
        out.height = svg.height;
        out.full_width = svg.full_width;
        out.full_height = svg.full_height;
        out.bgra = std::move(svg.bgra);
        out.format = L"SVG";
        out.vector = true;
        return true;
    }

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        return false;

    // The picture as 32bpp PBGRA, at the size it was decoded at (w x h), and the
    // file's own size, which a DDS file may have been decoded smaller than.
    ComPtr<IWICBitmapSource> picture;
    DdsPicture               dds;
    UINT                     w = 0;
    UINT                     h = 0;
    int                      orientation = 1;
    if (is_dds_name(job.path)) {
        size_t                           size = 0;
        const std::unique_ptr<uint8_t[]> data = read_all(file, size);
        if (!data || !decode_dds(data.get(), size, job.max_width, job.max_height, DdsLimits{kMaxSourceSide, kMaxSourcePixels}, dds))
            return false;
        w = static_cast<UINT>(dds.width);
        h = static_cast<UINT>(dds.height);
        out.full_width = dds.full_width;
        out.full_height = dds.full_height;
        out.format = std::move(dds.format);
        out.details = std::move(dds.details);
    } else {
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromFileHandle(reinterpret_cast<ULONG_PTR>(file), nullptr,
                                                        WICDecodeMetadataCacheOnDemand, &decoder)))
            return false;

        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, &frame))) return false; // first frame only (GIF, ICO, TIFF)

        if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return false;
        if (w > kMaxSourceSide || h > kMaxSourceSide || static_cast<ULONGLONG>(w) * h > kMaxSourcePixels) return false;

        // Convert to 32bpp PBGRA before scaling: IWICBitmapScaler rejects several
        // indexed, greyscale and 16-bit source formats.
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                         WICBitmapPaletteTypeMedianCut)))
            return false;
        picture = converter;
        out.full_width = static_cast<int>(w);
        out.full_height = static_cast<int>(h);
        orientation = orientation_of(frame.Get());
        describe(factory.Get(), decoder.Get(), frame.Get(), job.path, out);
    }

    // The size to hand over: the file's own, made to fit the box - which lies
    // on its side for a photo that does, as it is turned last.
    const bool   sideways = is_sideways(orientation);
    const double scale = std::min({1.0, static_cast<double>(sideways ? job.max_height : job.max_width) / out.full_width,
                                   static_cast<double>(sideways ? job.max_width : job.max_height) / out.full_height});
    const UINT nw = scale < 1.0 ? std::max<UINT>(1, static_cast<UINT>(std::lround(out.full_width * scale))) : w;
    const UINT nh = scale < 1.0 ? std::max<UINT>(1, static_cast<UINT>(std::lround(out.full_height * scale))) : h;

    if (!picture) {
        if (nw == w && nh == h) { // the level that was decoded is the size wanted
            out.width = dds.width;
            out.height = dds.height;
            out.bgra = std::move(dds.bgra);
            return true;
        }
        ComPtr<IWICBitmap> bitmap; // the pixels only: Windows scales them, it has decoded nothing
        if (FAILED(factory->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPBGRA, w * 4, static_cast<UINT>(dds.bgra.size()),
                                                   dds.bgra.data(), &bitmap)))
            return false;
        picture = bitmap;
        dds.bgra = {};
    }

    ComPtr<IWICBitmapSource> source = picture;
    if (nw != w || nh != h) {
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(picture.Get(), nw, nh, WICBitmapInterpolationModeFant)))
            return false;
        source = scaler;
        w = nw;
        h = nh;
    }

    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.bgra.resize(static_cast<size_t>(w) * h * 4);
    if (FAILED(source->CopyPixels(nullptr, w * 4, static_cast<UINT>(out.bgra.size()), out.bgra.data()))) return false;
    turn_upright(out.bgra, out.width, out.height, orientation);
    if (sideways) std::swap(out.full_width, out.full_height);
    return true;
}

void CALLBACK decode_callback(PTP_CALLBACK_INSTANCE, void* context) {
    const std::unique_ptr<Job> job(static_cast<Job*>(context));
    auto*                      result = new DecodedImage;
    result->id = job->id;
    result->path = job->path;
    result->max_width = job->max_width;
    result->max_height = job->max_height;

    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    result->ok = decode(*job, *result); // every COM pointer is released before CoUninitialize
    if (SUCCEEDED(com)) CoUninitialize();
    if (!result->ok) result->bgra.clear();

    if (!PostMessageW(job->hwnd, job->msg, 0, reinterpret_cast<LPARAM>(result))) delete result;
}

} // namespace

bool is_allowed_image_path(const std::wstring& path) {
    if (path.size() < 4 || path.size() > kMaxPathChars) return false;
    const wchar_t drive = path[0];
    if (!((drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z'))) return false;
    if (path[1] != L':' || (path[2] != L'\\' && path[2] != L'/')) return false;
    for (size_t i = 2; i < path.size(); ++i) {
        const wchar_t ch = path[i];
        if (ch < 32 || ch == L':' || ch == L'<' || ch == L'>' || ch == L'"' || ch == L'|' || ch == L'?' || ch == L'*')
            return false;
    }
    const wchar_t root[] = {drive, L':', L'\\', L'\0'};
    const UINT    type = GetDriveTypeW(root);
    return type != DRIVE_UNKNOWN && type != DRIVE_NO_ROOT_DIR;
}

bool decode_image_async(HWND hwnd, UINT msg, uint64_t id, const std::wstring& path, int max_width, int max_height,
                        const FileStamp& known) {
    if (max_width <= 0 || max_height <= 0) return false;
    auto* job = new Job{hwnd, msg, id, path, max_width, max_height, known};
    if (!TrySubmitThreadpoolCallback(decode_callback, job, nullptr)) {
        delete job;
        return false;
    }
    return true;
}
