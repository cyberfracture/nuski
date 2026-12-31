// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifdef _WIN32
#define NOMINMAX
#include "win32_ole.h"
#include "win32_ime.h"
#include "win32_frame_wait.h"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <imm.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace nuski::window::detail {

// WinWindow and the presenter both unlink their entries before destruction.
// No native wait survives a message dispatch and no application callback runs
// inside the wait. The normal WindowBase post coalesces simultaneous damage.
class WinFrameQueue {
    using Clock = std::chrono::steady_clock;
    using Result = WinFrameWait::Result;
    struct Entry {
        WinFrameWait* wait;
        WindowBase* window;
        HANDLE handle;
        Clock::time_point deadline;
    };
    std::vector<Entry> entries_;

    struct Handles {
        // Reserve one wake event and one message queue. Extra windows are
        // checked on every dispatch, even on a continuous stream of posts.
        HANDLE handles[MAXIMUM_WAIT_OBJECTS - 1];
        DWORD count{};
        DWORD timeout;

        explicit Handles(DWORD ms) : timeout(ms) {}
        void add(const Entry& entry, Clock::time_point now) {
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(entry.deadline - now).count();
            timeout = std::min(timeout, left > 0 ? DWORD(left) : 0ul);
            if (!entry.handle) return;
            if (count == MAXIMUM_WAIT_OBJECTS - 2) timeout = std::min(timeout, 1ul);
            else handles[count++] = entry.handle;
        }
        HANDLE wait(HANDLE wake) {
            const DWORD frames = count;
            if (wake) handles[count++] = wake;
            const auto index = MsgWaitForMultipleObjectsEx(count, handles, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            return index < frames ? handles[index] : nullptr;
        }
    };

    static Result poll(const Entry& entry, HANDLE acquired, Clock::time_point now) {
        if (entry.handle) {
            // MsgWait already decremented this semaphore or reset this event.
            if (entry.handle == acquired) return Result::Signaled;
            const auto status = WaitForSingleObject(entry.handle, 0);
            if (status == WAIT_OBJECT_0) return Result::Signaled;
            if (status != WAIT_TIMEOUT) return Result::Failed;
        }
        return now >= entry.deadline ? Result::Timeout : Result::Idle;
    }

public:
    bool empty() const noexcept { return entries_.empty(); }
    bool arm(WinFrameWait& wait, WindowBase& window, HANDLE handle, std::uint32_t ms) {
        if (wait.pending() || wait.result_ != Result::Idle) return false;
        for (const auto& entry : entries_)
            if (handle && handle == entry.handle) return false;
        entries_.push_back({&wait, &window, handle, Clock::now() + std::chrono::milliseconds(ms)});
        wait.queue_ = this;
        return true;
    }

    void cancel(WinFrameWait& wait) noexcept {
        std::erase_if(entries_, [&](const Entry& e) { return e.wait == &wait; });
        wait.queue_ = nullptr;
    }

    void cancel(WindowBase& window) noexcept {
        std::erase_if(entries_, [&](const Entry& e) {
            if (e.window != &window) return false;
            e.wait->queue_ = nullptr;
            return true;
        });
    }

    void dispatch(HANDLE wake, DWORD timeout) {
        Handles set(timeout);
        const auto start = Clock::now();
        for (const auto& entry : entries_) set.add(entry, start);
        const auto acquired = set.wait(wake);
        const auto now = Clock::now();
        for (auto i = entries_.size(); i > 0; --i) {
            const auto entry = entries_[i - 1];
            const auto result = poll(entry, acquired, now);
            if (result == Result::Idle) continue;
            entry.wait->result_ = result;
            entry.wait->queue_ = nullptr;
            entries_.erase(entries_.begin() + std::ptrdiff_t(i - 1));
            entry.window->WindowBase::requestFrame();
        }
    }
};

void WinFrameWait::cancel() noexcept {
    if (queue_) queue_->cancel(*this);
}
} // namespace nuski::window::detail

namespace nuski::window {
namespace {
constexpr LPARAM compositionFlags = GCS_COMPREADSTR | GCS_COMPREADATTR | GCS_COMPREADCLAUSE |
    GCS_COMPSTR | GCS_COMPATTR | GCS_COMPCLAUSE | GCS_CURSORPOS | GCS_DELTASTART |
    GCS_RESULTREADSTR | GCS_RESULTREADCLAUSE | GCS_RESULTSTR | GCS_RESULTCLAUSE;
constexpr UINT_PTR kModalTimerId = 1;
constexpr UINT kModalTimerIntervalMs = 16;
constexpr UINT kMaxDropPaths = 4096u;
constexpr DWORD kDwmUseImmersiveDarkMode = 20;
constexpr DWORD kDwmUseImmersiveDarkModeLegacy = 19;
thread_local std::size_t gWinIdleInhibitRefs{};

bool acquireThreadIdleInhibit() noexcept {
    constexpr EXECUTION_STATE active = ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED;
    if (gWinIdleInhibitRefs == 0 && !SetThreadExecutionState(active)) return false;
    ++gWinIdleInhibitRefs;
    return true;
}

bool releaseThreadIdleInhibit() noexcept {
    if (gWinIdleInhibitRefs == 0) return true;
    if (gWinIdleInhibitRefs == 1 && !SetThreadExecutionState(ES_CONTINUOUS)) return false;
    --gWinIdleInhibitRefs;
    return true;
}

std::wstring wide(std::string_view text) {
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring out(n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n);
    return out;
}
std::string utf8(std::wstring_view text) {
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    if (n) WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

constexpr void fillWin32ExtraKeys(std::array<Key, 256>& table) {
    constexpr std::pair<unsigned, Key> extras[]{
        {VK_OEM_1, Key::Semicolon}, {VK_OEM_PLUS, Key::Equal}, {VK_OEM_COMMA, Key::Comma},
        {VK_OEM_MINUS, Key::Minus}, {VK_OEM_PERIOD, Key::Period}, {VK_OEM_2, Key::Slash},
        {VK_OEM_3, Key::Grave}, {VK_OEM_4, Key::LeftBracket}, {VK_OEM_5, Key::Backslash},
        {VK_OEM_6, Key::RightBracket}, {VK_OEM_7, Key::Apostrophe},
        {VK_MULTIPLY, Key::KpMultiply}, {VK_ADD, Key::KpAdd}, {VK_SUBTRACT, Key::KpSubtract},
        {VK_DECIMAL, Key::KpDecimal}, {VK_DIVIDE, Key::KpDivide},
        {VK_VOLUME_MUTE, Key::VolumeMute}, {VK_VOLUME_DOWN, Key::VolumeDown},
        {VK_VOLUME_UP, Key::VolumeUp}, {VK_MEDIA_NEXT_TRACK, Key::MediaNext},
        {VK_MEDIA_PREV_TRACK, Key::MediaPrev}, {VK_MEDIA_STOP, Key::MediaStop},
        {VK_MEDIA_PLAY_PAUSE, Key::MediaPlayPause},
    };
    for (auto [vk, key] : extras) table[vk] = key;
}

Key keyName(WPARAM code) {
    static constexpr auto keys = [] {
        std::array<Key, 256> table{};
        for (unsigned i = 0; i < 26; ++i) table['A' + i] = Key(unsigned(Key::A) + i);
        for (unsigned i = 0; i < 10; ++i) {
            table['0' + i] = Key(unsigned(Key::Digit0) + i);
            table[VK_NUMPAD0 + i] = Key(unsigned(Key::Kp0) + i);
        }
        for (unsigned i = 0; i < 12; ++i) table[VK_F1 + i] = Key(unsigned(Key::F1) + i);
        table[VK_ESCAPE] = Key::Escape;
        table[VK_RETURN] = Key::Return;
        table[VK_TAB] = Key::Tab;
        table[VK_BACK] = Key::Backspace;
        table[VK_DELETE] = Key::Delete;
        table[VK_SPACE] = Key::Space;
        table[VK_LEFT] = Key::Left;
        table[VK_RIGHT] = Key::Right;
        table[VK_UP] = Key::Up;
        table[VK_DOWN] = Key::Down;
        table[VK_HOME] = Key::Home;
        table[VK_END] = Key::End;
        table[VK_PRIOR] = Key::PageUp;
        table[VK_NEXT] = Key::PageDown;
        fillWin32ExtraKeys(table);
        return table;
    }();
    return code < keys.size() ? keys[code] : Key::Unknown;
}

std::uint8_t modifiers() {
    std::uint8_t mods{};
    if (GetKeyState(VK_SHIFT) < 0) mods |= ModShift;
    if (GetKeyState(VK_CONTROL) < 0) mods |= ModCtrl;
    if (GetKeyState(VK_MENU) < 0) mods |= ModAlt;
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) mods |= ModSuper;
    const bool altGr = GetKeyState(VK_RMENU) < 0 && GetKeyState(VK_LCONTROL) < 0 &&
                       GetKeyState(VK_RCONTROL) >= 0;
    if (altGr) mods &= static_cast<std::uint8_t>(~(ModCtrl | ModAlt));
    return mods;
}

struct ClipboardGuard {
    bool open{false};

    explicit ClipboardGuard(HWND hwnd) noexcept {
        for (int attempt = 0; attempt < 6; ++attempt) {
            if (OpenClipboard(hwnd)) {
                open = true;
                return;
            }
            if (attempt + 1 < 6) Sleep(8);
        }
    }
    bool close() noexcept {
        if (open && !CloseClipboard()) return false;
        open = false;
        return true;
    }
    ~ClipboardGuard() { close(); }
    ClipboardGuard(const ClipboardGuard&) = delete;
    ClipboardGuard& operator=(const ClipboardGuard&) = delete;
    explicit operator bool() const noexcept { return open; }
};

struct GlobalLockGuard {
    HGLOBAL handle{};
    void* ptr{};

    explicit GlobalLockGuard(HGLOBAL h) noexcept
        : handle(h), ptr(h ? GlobalLock(h) : nullptr) {}
    ~GlobalLockGuard() {
        if (ptr) GlobalUnlock(handle);
    }
    GlobalLockGuard(const GlobalLockGuard&) = delete;
    GlobalLockGuard& operator=(const GlobalLockGuard&) = delete;
    explicit operator bool() const noexcept { return ptr != nullptr; }
};

using ClipboardBytes = std::span<const std::uint8_t>;

bool publishBytes(UINT format, ClipboardBytes bytes) {
    if (!format || bytes.empty()) return false;
    HGLOBAL block = detail::globalCopy(bytes);
    if (!block) return false;
    if (SetClipboardData(format, block)) return true;
    {
        GlobalLockGuard locked(block);
        if (locked) detail::wipeBytes(locked.ptr, bytes.size());
    }
    GlobalFree(block);
    return false;
}

HICON makeIcon(const gfx::Image& image) {
    BITMAPINFO info{};
    auto& header = info.bmiHeader;
    header.biSize = sizeof header;
    header.biWidth = LONG(image.width);
    header.biHeight = -LONG(image.height);
    header.biPlanes = 1;
    header.biBitCount = 32;
    header.biCompression = BI_RGB;
    const auto stride = ((image.width + 15u) / 16u) * 2u;
    std::vector<std::uint8_t> mask(stride * image.height);
    void* bits{};
    HBITMAP color = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color || !bits) {
        if (color) DeleteObject(color);
        return nullptr;
    }
    auto* bgra = static_cast<std::uint8_t*>(bits);
    const auto& rgba = image.pixels;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        bgra[i] = rgba[i + 2];
        bgra[i + 1] = rgba[i + 1];
        bgra[i + 2] = rgba[i];
        bgra[i + 3] = rgba[i + 3];
        if (!rgba[i + 3]) {
            const auto x = (i / 4) % image.width;
            mask[(i / 4 / image.width) * stride + x / 8] |= std::uint8_t(0x80u >> (x % 8));
        }
    }
    ICONINFO icon{};
    icon.fIcon = TRUE;
    icon.hbmColor = color;
    icon.hbmMask = CreateBitmap(int(image.width), int(image.height), 1, 1, mask.data());
    HICON result = icon.hbmMask ? CreateIconIndirect(&icon) : nullptr;
    if (icon.hbmMask) DeleteObject(icon.hbmMask);
    DeleteObject(color);
    return result;
}

const gfx::Image* bestIcon(std::span<const gfx::Image> icons, int size) {
    const gfx::Image* best{};
    int distance = INT_MAX;
    for (const auto& image : icons) {
        if (!detail::validIcon(image)) continue;
        const int score = std::abs(int(image.width) - size) + std::abs(int(image.height) - size);
        if (score < distance) {
            best = &image;
            distance = score;
        }
    }
    return best;
}

// Called only after encodePng has validated RGBA dimensions and buffer size.
std::vector<std::uint8_t> clipboardDib(const gfx::Image& image) {
    if (!image.width || !image.height ||
        image.pixels.size() != std::size_t(image.width) * image.height * 4u)
        return {};
    BITMAPINFOHEADER header{};
    header.biSize = sizeof header;
    header.biWidth = LONG(image.width);
    header.biHeight = -LONG(image.height); // top down
    header.biPlanes = 1;
    header.biBitCount = 32;
    header.biCompression = BI_RGB;
    header.biSizeImage = DWORD(image.pixels.size());
    std::vector<std::uint8_t> dib(sizeof header + image.pixels.size());
    std::memcpy(dib.data(), &header, sizeof header);
    auto* dst = dib.data() + sizeof header;
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        dst[i] = image.pixels[i + 2];
        dst[i + 1] = image.pixels[i + 1];
        dst[i + 2] = image.pixels[i];
        // BI_RGB reserves the high byte. The PNG format preserves alpha.
        dst[i + 3] = 255;
    }
    return dib;
}

bool validDibHeader(const BITMAPINFOHEADER& h, ClipboardBytes dib) {
    if (h.biSize < sizeof h || h.biSize > dib.size() || h.biPlanes != 1) return false;
    if (h.biWidth <= 0 || !h.biHeight || h.biHeight == LONG_MIN) return false;
    if (h.biCompression == BI_RGB) return h.biBitCount == 24 || h.biBitCount == 32;
    return h.biCompression == BI_BITFIELDS && h.biBitCount == 32;
}

// Accept the documented BGRA layout we publish. Other bit masks require
// different channel extraction and must not be interpreted as BGRA.
bool bgraMasks(const BITMAPINFOHEADER& h, ClipboardBytes dib) {
    BITMAPV5HEADER v5{};
    if (h.biSize != sizeof v5) return false;
    std::memcpy(&v5, dib.data(), sizeof v5);
    return v5.bV5RedMask == 0xff0000 && v5.bV5GreenMask == 0xff00 &&
           v5.bV5BlueMask == 0xff && v5.bV5AlphaMask == 0xff000000;
}

void copyDibPixels(gfx::Image& image, ClipboardBytes pixels, std::size_t stride,
                   unsigned step, bool topDown, bool alpha) {
    auto* out = image.pixels.data();
    for (unsigned y = 0; y < image.height; ++y) {
        const auto* row = pixels.data() + (topDown ? y : image.height - 1 - y) * stride;
        for (unsigned x = 0; x < image.width; ++x, row += step) {
            *out++ = row[2];
            *out++ = row[1];
            *out++ = row[0];
            *out++ = alpha ? row[3] : 255;
        }
    }
}

std::optional<gfx::Image> decodeDib(ClipboardBytes dib) {
    BITMAPINFOHEADER h{};
    if (dib.size() < sizeof h) return {};
    std::memcpy(&h, dib.data(), sizeof h);
    if (!validDibHeader(h, dib)) return {};
    const bool alpha = h.biCompression == BI_BITFIELDS;
    if (alpha && !bgraMasks(h, dib)) return {};
    const unsigned width = unsigned(h.biWidth);
    const unsigned height = unsigned(std::abs(h.biHeight));
    if (width > 16u * 1024u * 1024u / height) return {};
    const unsigned step = h.biBitCount / 8u;
    const std::size_t stride = (width * step + 3u) & ~3u;
    if (h.biClrUsed > (dib.size() - h.biSize) / sizeof(RGBQUAD)) return {};
    const auto pixels = dib.subspan(h.biSize + h.biClrUsed * sizeof(RGBQUAD));
    if (height > pixels.size() / stride) return {};
    gfx::Image image{width, height, std::vector<std::uint8_t>(width * height * 4u)};
    copyDibPixels(image, pixels, stride, step, h.biHeight < 0, alpha);
    return image;
}

// GlobalSize can include allocator padding. Locate the end of the PNG
// before passing it to the strict decoder, which checks every chunk and CRC.
ClipboardBytes pngPayload(ClipboardBytes bytes) {
    std::size_t offset = 8;
    while (offset <= bytes.size() && bytes.size() - offset >= 12) {
        const auto* p = bytes.data() + offset;
        const auto size = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
                          (std::uint32_t(p[2]) << 8) | p[3];
        if (size > bytes.size() - offset - 12) break;
        offset += std::size_t(size) + 12;
        if (std::memcmp(p + 4, "IEND", 4) == 0) return bytes.first(offset);
    }
    return {};
}

std::string normalizeToCrlf(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            out += "\r\n";
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else if (text[i] == '\n') {
            out += "\r\n";
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

std::string normalizeToLf(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            out.push_back('\n');
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

UINT clipboardFormat(std::string_view type) {
    if (detail::sameMime(type, detail::plainMime)) return CF_UNICODETEXT;
    if (type == detail::uriMime) return CF_HDROP;
    if (type == detail::pngMime) return RegisterClipboardFormatW(L"PNG");
    if (type == detail::htmlMime) return RegisterClipboardFormatW(L"HTML Format");
    if (type == detail::richMime) return RegisterClipboardFormatW(L"application/x-nuski-richtext+json");
    return 0;
}

using Bytes = std::vector<std::uint8_t>;

Bytes wideBytes(const std::wstring& text) {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.c_str());
    return {bytes, bytes + (text.size() + 1) * sizeof(wchar_t)};
}

Bytes fileBytes(std::string_view value) {
    std::wstring paths;
    for (const auto& path : detail::localFiles(value)) {
        paths += wide(path);
        paths += L'\0';
    }
    if (paths.empty()) return {};
    DROPFILES header{};
    header.pFiles = sizeof header;
    header.fWide = TRUE;
    auto data = wideBytes(paths);
    data.insert(data.begin(), sizeof header, 0);
    std::memcpy(data.data(), &header, sizeof header);
    return data;
}

Bytes encodeEntry(UINT format, const ClipboardMimeData::Entry& entry) {
    const auto value = detail::byteView(entry);
    if (format == CF_HDROP) return fileBytes(value);
    if (entry.mimeType == detail::pngMime) return entry.bytes;
    if (value.find('\0') != value.npos) return {};
    if (format == CF_UNICODETEXT) return wideBytes(wide(normalizeToCrlf(value)));
    const auto text = entry.mimeType == detail::htmlMime ? detail::htmlClipboard(value) : std::string(value);
    Bytes data(text.begin(), text.end());
    data.push_back(0);
    return data;
}

Bytes dibV5(const gfx::Image& image) {
    BITMAPV5HEADER h{};
    h.bV5Size = sizeof h;
    h.bV5Width = LONG(image.width);
    h.bV5Height = -LONG(image.height);
    h.bV5Planes = 1;
    h.bV5BitCount = 32;
    h.bV5Compression = BI_BITFIELDS;
    h.bV5SizeImage = DWORD(image.pixels.size());
    h.bV5RedMask = 0xff0000;
    h.bV5GreenMask = 0xff00;
    h.bV5BlueMask = 0xff;
    h.bV5AlphaMask = 0xff000000;
    h.bV5CSType = LCS_sRGB;
    Bytes bytes(sizeof h + image.pixels.size());
    std::memcpy(bytes.data(), &h, sizeof h);
    auto* dst = bytes.data() + sizeof h;
    std::memcpy(dst, image.pixels.data(), image.pixels.size());
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) std::swap(dst[i], dst[i + 2]);
    return bytes;
}

} // namespace

detail::WinFormats detail::encodeFormats(const ClipboardMimeData& data) {
    if (!data.valid()) return {};
    detail::WinFormats result;
    for (const auto& entry : data.entries) {
        const auto format = clipboardFormat(entry.mimeType);
        if (!format || result.contains(format)) return {};
        auto encoded = encodeEntry(format, entry);
        if (encoded.empty()) return {};
        if (entry.mimeType == detail::pngMime) {
            auto image = gfx::decodePng(encoded);
            if (!image) return {};
            result.emplace(CF_DIBV5, dibV5(*image));
            result.emplace(CF_DIB, clipboardDib(*image));
        }
        result.emplace(format, std::move(encoded));
    }
    return result;
}

namespace {
ClipboardMimeData readFiles(HDROP files) {
    const auto count = DragQueryFileW(files, 0xffffffff, nullptr, 0);
    if (!count || count > kMaxDropPaths) return {};
    std::vector<std::string> paths;
    std::size_t total{};
    for (UINT i = 0; i < count; ++i) {
        auto size = DragQueryFileW(files, i, nullptr, 0);
        if (!size || size > 32768) return {};
        std::wstring name(size + 1, L'\0');
        if (DragQueryFileW(files, i, name.data(), size + 1) != size) return {};
        name.resize(size);
        paths.push_back(utf8(name));
        total += paths.back().size();
        if (total > detail::kMaxUriListBytes) return {};
    }
    return detail::fileList(paths);
}

ClipboardMimeData decodeImage(UINT format, ClipboardBytes bytes) {
    if (format == CF_DIB || format == CF_DIBV5) {
        auto image = decodeDib(bytes);
        if (image) return {{{"image/png", gfx::encodePng(*image)}}};
        return {};
    }
    auto png = pngPayload(bytes);
    if (!gfx::decodePng(png)) return {};
    return {{{"image/png", Bytes(png.begin(), png.end())}}};
}

ClipboardMimeData decodeFormat(std::string_view type, UINT format, HGLOBAL handle) {
    if (!handle) return {};
    if (format == CF_HDROP) return readFiles(reinterpret_cast<HDROP>(handle));
    const auto size = GlobalSize(handle);
    if (!size || size > 4 * ClipboardMimeData::kMaxBytes + 512) return {};
    GlobalLockGuard lock(handle);
    if (!lock) return {};
    if (format == CF_UNICODETEXT) {
        std::wstring_view wideText(static_cast<const wchar_t*>(lock.ptr), size / sizeof(wchar_t));
        auto text = utf8(wideText.substr(0, wideText.find(L'\0')));
        detail::ClipboardWipe wipe{text};
        return detail::singleMime(type, normalizeToLf(text));
    }
    if (type == detail::pngMime)
        return decodeImage(format, {static_cast<const std::uint8_t*>(lock.ptr), size});
    std::string_view bytes(static_cast<const char*>(lock.ptr), size);
    if (type == detail::htmlMime) return detail::htmlFragment(bytes);
    return detail::singleMime(type, bytes.substr(0, bytes.find('\0')));
}

struct Medium {
    STGMEDIUM data{};
    ~Medium() { if (data.tymed) ReleaseStgMedium(&data); }
};

ClipboardMimeData readFormat(IDataObject* object, std::string_view type, UINT id) {
    if (!id) return {};
    if (!object) return decodeFormat(type, id, GetClipboardData(id));
    auto format = detail::globalFormat(id);
    Medium result;
    if (object->GetData(&format, &result.data) != S_OK || result.data.tymed != TYMED_HGLOBAL) return {};
    return decodeFormat(type, id, result.data.hGlobal);
}

} // namespace

ClipboardMimeData detail::readEntry(IDataObject* object, std::string_view type) {
    auto data = readFormat(object, type, clipboardFormat(type));
    if (data.valid()) return data;
    if (type != detail::pngMime) return {};
    data = readFormat(object, type, CF_DIBV5);
    if (data.valid()) return data;
    data = readFormat(object, type, CF_DIB);
    return data.valid() ? std::move(data) : ClipboardMimeData{};
}

std::vector<std::string> detail::offeredTypes(IDataObject& object) {
    auto offered = [&](UINT id) {
        auto format = detail::globalFormat(id);
        return id && object.QueryGetData(&format) == S_OK;
    };
    std::vector<std::string> types;
    for (auto type : detail::publicFormats) {
        if (offered(clipboardFormat(type)) ||
            (type == detail::pngMime && (offered(CF_DIB) || offered(CF_DIBV5))))
            types.emplace_back(type);
    }
    return types;
}

bool detail::WinImeState::sync(std::optional<TextInputToken> next, bool applying) {
    if (target_ == next) return false;
    high_ = imeHigh_ = 0;
    auto previous = std::exchange(target_, next);
    if (applying && previous) {
        // A result and the next preview can arrive in one message. Accept
        // exactly the revision produced by applying this input transaction.
        ++previous->revision;
        if (previous == next) return false;
    }
    return invalidate();
}

bool detail::WinImeState::invalidate() {
    // ImmNotifyIME can synchronously reenter the window with an END. Keep
    // rejecting the old IME's characters until a new composition or key.
    const bool cancel = active_;
    if (active_ || !echo.empty()) invalid_ = true;
    end(invalid_);
    return cancel;
}

void detail::WinImeState::begin() {
    keyDown();
    high_ = imeHigh_ = 0;
    active_ = true;
}

void detail::WinImeState::end(bool cancelled) {
    high_ = imeHigh_ = 0;
    active_ = false;
    if (cancelled) {
        echo.reset();
        // An explicit cancellation must also reject WM_IME_CHAR delivered
        // after the native END, even if the editor's revision never changed.
        if (target_) invalid_ = true;
    }
}

void detail::WinImeState::keyDown() {
    invalid_ = false;
    echo.reset();
}

static bool commandCharacter(wchar_t unit) {
    return unit < 32 || unit == 127;
}

std::string detail::WinImeState::character(wchar_t unit, bool fromIme) {
    if (invalid_ && fromIme) return {};
    auto& high = fromIme ? imeHigh_ : high_;
    if (IS_HIGH_SURROGATE(unit)) {
        high = unit;
        return {};
    }
    const wchar_t pair[] = {std::exchange(high, wchar_t{}), unit};
    const bool low = IS_LOW_SURROGATE(unit);
    if (low && !pair[0]) return {};
    // Compare the whole scalar. Two different emoji often share a high surrogate.
    const auto units = std::wstring_view(pair, 2).substr(low ? 0 : 1);
    if (echo.consumeScalar(units, fromIme) || commandCharacter(unit)) return {};
    return utf8(units);
}

TextInputEdit detail::WinImeState::update(std::wstring_view result,
                                          std::optional<ImePreeditEvent> preedit) const {
    TextInputEdit edit{};
    if (target_) edit.target = *target_;
    if (!result.empty()) edit.commit = utf8(result);
    edit.preedit = std::move(preedit);
    return edit;
}

namespace {
UINT safeWindowDpi(HWND h) noexcept {
    const UINT raw = h ? GetDpiForWindow(h) : GetDpiForSystem();
    return raw ? raw : 96u;
}

std::optional<std::wstring> composition(HIMC context, DWORD kind) {
    LONG length = ImmGetCompositionStringW(context, kind, nullptr, 0);
    if (length < 0 || length % sizeof(wchar_t)) return {};
    std::wstring result(length / sizeof(wchar_t), 0);
    if (length && ImmGetCompositionStringW(context, kind, result.data(), DWORD(length)) != length) return {};
    return result;
}

ImePreeditEvent preview(HIMC context) {
    auto text = composition(context, GCS_COMPSTR);
    if (!text) return {};
    const LONG pos = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
    auto offset = pos > 0 ? std::min<std::size_t>(std::size_t(pos), text->size()) : 0u;
    if (offset && offset < text->size() && IS_LOW_SURROGATE((*text)[offset])) --offset;
    const auto bytes = unsigned(utf8(std::wstring_view(*text).substr(0, offset)).size());
    return {utf8(*text), bytes, bytes};
}

void pumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

struct WinWakeState {
    detail::WinFrameQueue frames;
    HANDLE wakeEvent{};
    WakeCoalescer coalescer;
    std::mutex mutex;
    bool closed{false};

    WinWakeState() : wakeEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
    ~WinWakeState() { close(); }
    WinWakeState(const WinWakeState&) = delete;
    WinWakeState& operator=(const WinWakeState&) = delete;

    void wake() noexcept {
        if (!coalescer.request()) return;
        std::lock_guard<std::mutex> lock(mutex);
        if (!closed && wakeEvent) SetEvent(wakeEvent);
    }

    HANDLE eventHandle() noexcept {
        std::lock_guard<std::mutex> lock(mutex);
        return closed ? nullptr : wakeEvent;
    }

    void close() noexcept {
        HANDLE handle{};
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (closed) return;
            closed = true;
            handle = std::exchange(wakeEvent, nullptr);
        }
        if (handle) CloseHandle(handle);
    }
};

void win32WaitHook(WinWakeState& state, int timeoutMs, std::function<bool()> hasPending) {
    pumpMessages();
    state.coalescer.consume();
    if (hasPending()) timeoutMs = 0;
    if (!timeoutMs && state.frames.empty()) return;
    const DWORD waitMs = timeoutMs < 0 ? INFINITE : DWORD(timeoutMs);
    state.frames.dispatch(state.eventHandle(), waitMs);
    state.coalescer.consume();
    pumpMessages();
}

struct WinSession {
    nuski::EventLoop& loop;
    std::shared_ptr<WinWakeState> wake = std::make_shared<WinWakeState>();

    bool ole{SUCCEEDED(OleInitialize(nullptr))};
    explicit WinSession(nuski::EventLoop& owner) : loop(owner) {}
    bool init() {
        loop.setWaitHook(
            [state = wake](int timeoutMs, std::function<bool()> hasPending) {
                win32WaitHook(*state, timeoutMs, std::move(hasPending));
            },
            [state = wake] { state->wake(); });
        return true;
    }
    ~WinSession() {
        loop.setWaitHook({}, {});
        wake->close();
        if (ole) OleUninitialize();
    }
};

void applyDarkTitlebar(HWND hwnd, bool dark) {
    if (!hwnd) return;
    const BOOL enabled = dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDwmUseImmersiveDarkMode, &enabled, sizeof(enabled)))) {
        DwmSetWindowAttribute(hwnd, kDwmUseImmersiveDarkModeLegacy, &enabled, sizeof(enabled));
    }
}

struct DropGuard {
    HDROP handle{};
    explicit DropGuard(HDROP h) noexcept : handle(h) {}
    ~DropGuard() {
        if (handle) DragFinish(handle);
    }
    DropGuard(const DropGuard&) = delete;
    DropGuard& operator=(const DropGuard&) = delete;
};

template<class T>
struct ComRelease {
    T* ptr{};
    ComRelease() = default;
    explicit ComRelease(T* p) noexcept : ptr(p) {}
    ~ComRelease() { reset(); }
    ComRelease(const ComRelease&) = delete;
    ComRelease& operator=(const ComRelease&) = delete;
    void reset() noexcept {
        if (ptr) {
            ptr->Release();
            ptr = nullptr;
        }
    }
    T** put() noexcept {
        reset();
        return &ptr;
    }
    T* operator->() const noexcept { return ptr; }
    explicit operator bool() const noexcept { return ptr != nullptr; }
};

struct CoTaskMemGuard {
    PWSTR ptr{};
    CoTaskMemGuard() = default;
    ~CoTaskMemGuard() {
        if (ptr) CoTaskMemFree(ptr);
    }
    CoTaskMemGuard(const CoTaskMemGuard&) = delete;
    CoTaskMemGuard& operator=(const CoTaskMemGuard&) = delete;
};

struct CoInitGuard {
    bool shouldUninit{};
    bool ready{};

    CoInitGuard() noexcept {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (hr == S_OK || hr == S_FALSE) {
            shouldUninit = true;
            ready = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            ready = true;
        }
    }
    ~CoInitGuard() {
        if (shouldUninit) CoUninitialize();
    }
    CoInitGuard(const CoInitGuard&) = delete;
    CoInitGuard& operator=(const CoInitGuard&) = delete;
};

HWND ownerHwnd(const Window* parent) noexcept {
    if (!parent || parent->surfaceHandle().kind != SurfaceKind::Win32) return nullptr;
    return static_cast<HWND>(parent->surfaceHandle().surface);
}

struct WinStyle {
    DWORD style{};
    DWORD extra{};
};

std::optional<std::string> shellItemPath(IShellItem* item) {
    if (!item) return std::nullopt;
    CoTaskMemGuard raw;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw.ptr)) || !raw.ptr) return std::nullopt;
    return utf8(raw.ptr);
}

std::wstring winFilterGlob(std::string_view ext) {
    if (ext.empty()) return {};
    if (ext.find('*') != std::string_view::npos) return wide(ext);
    if (ext.front() == '.') return L"*" + wide(ext);
    return L"*." + wide(ext);
}

std::wstring joinWinPatterns(const std::vector<std::string>& extensions) {
    std::wstring joined;
    for (const auto& ext : extensions) {
        auto glob = winFilterGlob(ext);
        if (glob.empty()) continue;
        if (!joined.empty()) joined.push_back(L';');
        joined += glob;
    }
    return joined;
}

void applyDialogFilters(IFileDialog* dialog, const std::vector<FileFilter>& filters) {
    std::vector<std::pair<std::wstring, std::wstring>> owned;
    owned.reserve(filters.size());
    for (const auto& filter : filters) {
        auto spec = joinWinPatterns(filter.extensions);
        if (spec.empty()) continue;
        auto name = filter.name.empty() ? spec : wide(filter.name);
        owned.emplace_back(std::move(name), std::move(spec));
    }
    if (owned.empty()) return;
    std::vector<COMDLG_FILTERSPEC> specs;
    specs.reserve(owned.size());
    for (const auto& [name, spec] : owned) specs.push_back({name.c_str(), spec.c_str()});
    dialog->SetFileTypes(UINT(specs.size()), specs.data());
}

void setDialogFolder(IFileDialog* dialog, std::string_view initialDir) {
    if (initialDir.empty()) return;
    std::wstring path = wide(initialDir);
    std::replace(path.begin(), path.end(), L'/', L'\\');
    ComRelease<IShellItem> folder;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(folder.put())))) {
        dialog->SetFolder(folder.ptr);
    }
}

void configureFileDialog(IFileDialog* dialog, const FileDialogOptions& opts,
                         DWORD extraFlags, bool withFilters, bool withDefaultName) {
    DWORD flags{};
    if (SUCCEEDED(dialog->GetOptions(&flags))) {
        dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | extraFlags);
    }
    if (!opts.title.empty()) dialog->SetTitle(wide(opts.title).c_str());
    setDialogFolder(dialog, opts.initialDir);
    if (withDefaultName && !opts.defaultName.empty()) {
        dialog->SetFileName(wide(opts.defaultName).c_str());
    }
    if (withFilters) applyDialogFilters(dialog, opts.filters);
}

std::vector<std::string> collectMultiResults(IFileOpenDialog* dialog) {
    ComRelease<IShellItemArray> items;
    if (FAILED(dialog->GetResults(items.put())) || !items) return {};
    DWORD count{};
    if (FAILED(items->GetCount(&count))) return {};
    std::vector<std::string> paths;
    paths.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        ComRelease<IShellItem> item;
        if (FAILED(items->GetItemAt(i, item.put()))) continue;
        if (auto path = shellItemPath(item.ptr)) paths.push_back(std::move(*path));
    }
    return paths;
}

bool blitDamaged(HDC dc, const std::uint8_t* data, const BITMAPINFO& info,
                 unsigned w, unsigned h, std::span<const gfx::RectF> damage) {
    if (damage.empty()) {
        return SetDIBitsToDevice(dc, 0, 0, w, h, 0, 0, 0, h, data, &info, DIB_RGB_COLORS) == int(h);
    }
    bool ok = true;
    for (const auto& rect : damage) {
        const auto r = detail::clampDamage(rect, w, h);
        if (r.empty()) continue;
        const int ySrc = int(h - (r.y + r.height));
        const int rows = SetDIBitsToDevice(dc, int(r.x), int(r.y), r.width, r.height,
                                           int(r.x), ySrc, 0, h, data, &info, DIB_RGB_COLORS);
        ok = ok && (rows == int(r.height));
    }
    return ok;
}

std::optional<MONITORINFO> windowMonitor(HWND window, DWORD fallback = MONITOR_DEFAULTTONEAREST) noexcept {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    if (!GetMonitorInfoW(MonitorFromWindow(window, fallback), &monitor)) return std::nullopt;
    return monitor;
}

class WinWindow final : public detail::MimeWindow {

    std::shared_ptr<detail::NativeDrag> nativeDrag_;
    bool registeredDrop_{};
    HWND hwnd{}, owner{};
    HICON smallIcon_{}, largeIcon_{};
    std::uint64_t ownedClipboardToken_{};
    HCURSOR cursor{};
    detail::WinImeState inputMethod_;
    MultiClickTracker clicks_;
    std::shared_ptr<WinSession> session_;
    std::uint8_t heldButtons_{};
    bool trackingMouse_{};
    bool fullscreen_{};
    bool deferredFullscreenResize_{};
    std::optional<bool> pendingMaximized_;
    bool inSizeMove_{};
    bool inMenuLoop_{};
    bool modalTimerActive_{};
    bool resizedDuringDpi_{};
    bool idleInhibited_{};
    DWORD savedStyle_{};
    WINDOWPLACEMENT savedPlacement_{};
    static constexpr wchar_t className[] = L"Nuski.Window";

    void replaceIcon(HICON& current, WPARAM kind, const gfx::Image* image) {
        HICON next = image ? makeIcon(*image) : nullptr;
        if (image && !next) return;
        SendMessageW(hwnd, WM_SETICON, kind, reinterpret_cast<LPARAM>(next));
        if (current) DestroyIcon(current);
        current = next;
    }
    void recordClipboardWrite() {
        ownedClipboardToken_ = GetClipboardSequenceNumber();
        if (!ownedClipboardToken_) {
            detail::advanceClipboardToken(clipboardToken_);
            ownedClipboardToken_ = (std::uint64_t{1} << 63) | clipboardToken_;
        }
        ownsClipboard_ = true;
    }

    static LRESULT CALLBACK procedure(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<WinWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<WinWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (msg == WM_NCDESTROY && self) {
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            self->hwnd = nullptr;
            self->finishClose();
            self = nullptr;
        }
        if (self) return self->message(msg, w, l);
        return DefWindowProcW(h, msg, w, l);
    }

    bool frameOverhead(RECT& frame, UINT dpi) const noexcept {
        const DWORD style = DWORD(GetWindowLongW(hwnd, GWL_STYLE));
        const DWORD extra = DWORD(GetWindowLongW(hwnd, GWL_EXSTYLE));
        return AdjustWindowRectExForDpi(&frame, style, FALSE, extra, dpi) != FALSE;
    }
    void sampleNormalBounds(const RECT& normal, UINT dpi) {
        RECT frame{};
        if (!frameOverhead(frame, dpi)) return;
        const auto width = std::int64_t(normal.right) - normal.left - (frame.right - frame.left);
        const auto height = std::int64_t(normal.bottom) - normal.top - (frame.bottom - frame.top);
        if (width <= 0 || height <= 0) return;
        const float factor = float(dpi) / 96.f;
        normalWidth_ = detail::logicalFromPhysical(unsigned(width), factor);
        normalHeight_ = detail::logicalFromPhysical(unsigned(height), factor);
    }
    bool maximizedState(bool iconic, bool placed, const WINDOWPLACEMENT& placement) const noexcept {
        if (fullscreen_) return pendingMaximized_.value_or((savedStyle_ & WS_MAXIMIZE) != 0);
        if (iconic) {
            const bool restoreMax = placed && (placement.flags & WPF_RESTORETOMAXIMIZED) != 0;
            return pendingMaximized_.value_or(restoreMax);
        }
        return IsZoomed(hwnd) != FALSE;
    }
    bool hasVisibleStyle() const noexcept {
        return hwnd && (GetWindowLongW(hwnd, GWL_STYLE) & WS_VISIBLE) != 0;
    }
    bool applyPendingRestore(bool iconic) {
        if (iconic || fullscreen_ || !hasVisibleStyle() || !pendingMaximized_.has_value())
            return false;
        const bool wantMax = *std::exchange(pendingMaximized_, {});
        if (wantMax || !IsZoomed(hwnd)) return false;
        ShowWindow(hwnd, SW_SHOWNORMAL);
        return true;
    }
    void syncPlacement() {
        if (fullscreenTransition_) return;
        WINDOWPLACEMENT placement{};
        placement.length = sizeof placement;
        const bool placed = GetWindowPlacement(hwnd, &placement) != FALSE;
        const bool iconic = IsIconic(hwnd) != FALSE;
        if (iconic) frameQueue().cancel(*this);
        if (applyPendingRestore(iconic)) return;
        const bool maximized = maximizedState(iconic, placed, placement);
        // The borderless fullscreen frame has its own native restore rectangle.
        if (placed && !fullscreen_ && !owner)
            sampleNormalBounds(placement.rcNormalPosition, safeWindowDpi(hwnd));
        emitWindowState({iconic, maximized, fullscreen_});
    }
    void dimensions() {
        if (fullscreenTransition_) {
            deferredFullscreenResize_ = true;
            return;
        }
        WeakRef<WinWindow> self(*this);
        syncPlacement();
        if (!self.alive() || isClosed() || state_.minimized) return;
        RECT area{};
        GetClientRect(hwnd, &area);
        const unsigned w = area.right > 0 ? unsigned(area.right) : 0u;
        const unsigned h = area.bottom > 0 ? unsigned(area.bottom) : 0u;
        if (!w || !h) return;
        frameQueue().cancel(*this); // Recheck the target and its last fence on the next paint.
        resizedDuringDpi_ = true;
        const float dpi = detail::validScale(float(safeWindowDpi(hwnd)) / 96.f);
        injectEvent(ResizeEvent{detail::logicalFromPhysical(w, dpi),
                                detail::logicalFromPhysical(h, dpi), w, h, dpi});
    }
    void ensureMouseTracking() {
        if (trackingMouse_) return;
        TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
        trackingMouse_ = TrackMouseEvent(&tme) != FALSE;
    }
    void mouseWheel(UINT msg, WPARAM w, POINT point) {
        ScreenToClient(hwnd, &point);
        float d = GET_WHEEL_DELTA_WPARAM(w) * (48.f / 120.f);
        injectEvent(ScrollEvent{point.x / scale(), point.y / scale(),
            msg == WM_MOUSEHWHEEL ? d : 0, msg == WM_MOUSEWHEEL ? -d : 0, modifiers()});
    }
    void dispatchMouseButton(MouseButton btn, unsigned idx, bool down, float x, float y) {
        const auto bit = static_cast<std::uint8_t>(1u << idx);
        if (down) {
            if (heldButtons_ == 0) SetCapture(hwnd);
            heldButtons_ |= bit;
        } else {
            heldButtons_ &= static_cast<std::uint8_t>(~bit);
            if (heldButtons_ == 0 && GetCapture() == hwnd) ReleaseCapture();
        }
        const std::uint8_t count =
            down ? clicks_.recordPress(btn, x, y, loop_->now().count()) : std::uint8_t{1};
        injectEvent(PointerButtonEvent{x, y, btn, down, modifiers(), count});
    }
    void mouseButton(unsigned n, float x, float y) {
        constexpr MouseButton buttons[]{MouseButton::Left, MouseButton::Right, MouseButton::Middle};
        const unsigned idx = n / 3;
        dispatchMouseButton(buttons[idx], idx, n % 3 != 1, x, y);
    }
    void mouseXButton(UINT msg, WPARAM w, float x, float y) {
        const WORD xbtn = GET_XBUTTON_WPARAM(w);
        if (xbtn != XBUTTON1 && xbtn != XBUTTON2) return;
        const unsigned idx = (xbtn == XBUTTON1) ? 3u : 4u;
        const MouseButton btn = (xbtn == XBUTTON1) ? MouseButton::X1 : MouseButton::X2;
        dispatchMouseButton(btn, idx, msg != WM_XBUTTONUP, x, y);
    }
    LRESULT mouse(UINT msg, WPARAM w, LPARAM l) {
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
            mouseWheel(msg, w, point);
            return 0;
        }
        const float x = point.x / scale(), y = point.y / scale();
        if (msg == WM_MOUSEMOVE) {
            ensureMouseTracking();
            injectEvent(PointerMoveEvent{x, y, modifiers()});
            return 0;
        }
        if (msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP || msg == WM_XBUTTONDBLCLK) {
            mouseXButton(msg, w, x, y);
            return TRUE;
        }
        const unsigned n = msg - WM_LBUTTONDOWN;
        if (n < 9) mouseButton(n, x, y);
        return 0;
    }
    void handleMouseLeave() {
        trackingMouse_ = false;
        clicks_.reset();
        if (heldButtons_ == 0 && GetCapture() != hwnd) {
            injectEvent(PointerMoveEvent{-1e9f, -1e9f, modifiers()});
        }
        injectPlatformEvent(PointerLeaveEvent{});
    }
    void handleCaptureChanged(LPARAM l) {
        if (reinterpret_cast<HWND>(l) == hwnd || heldButtons_ == 0) return;
        heldButtons_ = 0;
        clicks_.reset();
        injectEvent(PointerMoveEvent{-1e9f, -1e9f, modifiers()});
    }
    void handleCancelMode() {
        heldButtons_ = 0;
        clicks_.reset();
        if (GetCapture() == hwnd) ReleaseCapture();
        injectEvent(PointerMoveEvent{-1e9f, -1e9f, modifiers()});
    }
    static LONG outerExtent(unsigned logical, UINT dpi, LONG overhead) noexcept {
        const auto px = detail::pixels(logical, float(dpi) / 96.f);
        return LONG(std::min<std::int64_t>(std::int64_t(px) + overhead, LONG_MAX));
    }
    void handleGetMinMaxInfo(LPARAM l) const {
        if (!l || !hwnd || owner || fullscreen_) return;
        const UINT dpi = safeWindowDpi(hwnd);
        RECT r{};
        if (!frameOverhead(r, dpi)) return;
        auto* info = reinterpret_cast<MINMAXINFO*>(l);
        if (config_.minWidth) info->ptMinTrackSize.x = outerExtent(config_.minWidth, dpi, r.right - r.left);
        if (config_.minHeight) info->ptMinTrackSize.y = outerExtent(config_.minHeight, dpi, r.bottom - r.top);
    }
    void handleSettingChange(LPARAM l) {
        if (!l) return;
        const auto* name = reinterpret_cast<const wchar_t*>(l);
        if (std::wcscmp(name, L"ImmersiveColorSet") != 0) return;
        const auto info = querySystemTheme();
        applyDarkTitlebar(hwnd, info.dark);
        injectPlatformEvent(ThemeChangedEvent{
            info.dark,
            SystemPalette{info.dark, info.windowBg, info.surfaceBg, info.text, info.muted, info.accent},
        });
    }
    void syncModalTimer() {
        if (!hwnd) return;
        const bool needTimer = !isClosed() && (inSizeMove_ || inMenuLoop_);
        if (needTimer == modalTimerActive_) return;
        if (needTimer) {
            modalTimerActive_ = SetTimer(hwnd, kModalTimerId, kModalTimerIntervalMs, nullptr) != 0;
        } else {
            KillTimer(hwnd, kModalTimerId);
            modalTimerActive_ = false;
        }
    }
    bool handleModalLoop(UINT msg) {
        if (msg == WM_ENTERSIZEMOVE) inSizeMove_ = true;
        else if (msg == WM_EXITSIZEMOVE) inSizeMove_ = false;
        else if (msg == WM_ENTERMENULOOP) inMenuLoop_ = true;
        else if (msg == WM_EXITMENULOOP) inMenuLoop_ = false;
        else return false;
        syncModalTimer();
        return true;
    }
    void handleDropFiles(HDROP hDrop) {
        if (!hDrop) return;
        DropGuard guard{hDrop};
        POINT pt{};
        DragQueryPoint(hDrop, &pt);
        const float x = pt.x / scale();
        const float y = pt.y / scale();
        const UINT count = std::min<UINT>(DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0), kMaxDropPaths);
        std::vector<std::string> paths;
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len == 0 || len >= 65536u) continue;
            std::wstring buf(len + 1, L'\0');
            const UINT copied = DragQueryFileW(hDrop, i, buf.data(), len + 1);
            if (copied > 0) paths.push_back(utf8(std::wstring_view(buf.data(), copied)));
        }
        if (!paths.empty()) injectPlatformEvent(FileDropEvent{x, y, std::move(paths)});
    }
    void handleDpiChanged(LPARAM l) {
        if (!l) return;
        auto& r = *reinterpret_cast<RECT*>(l);
        WeakRef<WinWindow> self(*this);
        resizedDuringDpi_ = false;
        SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (self.alive() && !resizedDuringDpi_) dimensions();
    }
    void handlePaint() {
        PAINTSTRUCT paint{};
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        WindowBase::requestFrame();
    }
    LRESULT handleTimer(WPARAM w, LPARAM l) {
        if (w != kModalTimerId) return DefWindowProcW(hwnd, WM_TIMER, w, l);
        WindowBase::requestFrame();
        return 0;
    }
    void character(wchar_t ch, bool fromIme) {
        textInputChanged();
        auto text = inputMethod_.character(ch, fromIme);
        if (text.empty()) return;
        if (inputMethod_.active() && inputMethod_.target()) {
            submitTextInput({*inputMethod_.target(), {}, std::move(text)});
        } else injectEvent(TextInputEvent{std::move(text)});
    }
    void cancelNativeComposition() {
        if (auto context = ImmGetContext(hwnd)) {
            ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            ImmReleaseContext(hwnd, context);
        }
    }
    void deliverComposition(TextInputEdit edit) {
        if (inputMethod_.target()) return submitTextInput(std::move(edit));
        if (edit.commit) injectEvent(TextInputEvent{std::move(*edit.commit)});
        if (edit.preedit) injectEvent(*edit.preedit);
    }
    void readComposition(HIMC context, LPARAM flags) {
        std::optional<std::wstring> result;
        std::optional<ImePreeditEvent> preedit;
        if (flags & GCS_RESULTSTR) {
            result = composition(context, GCS_RESULTSTR);
            if (!result || result->empty()) preedit.emplace();
        }
        if (flags & (GCS_COMPSTR | GCS_CURSORPOS)) preedit = preview(context);
        if (!result && !preedit) return;
        if (result && !result->empty()) {
            inputMethod_.echo.expect(*result);
            loop_->post(WeakRef<WinWindow>(*this), [generation = inputMethod_.echo.generation()](WinWindow& window) {
                window.inputMethod_.echo.expire(generation);
            });
        }
        const auto committed = result ? std::wstring_view(*result) : std::wstring_view{};
        deliverComposition(inputMethod_.update(committed, std::move(preedit)));
    }
    LRESULT ime(UINT msg, WPARAM w, LPARAM flags) {
        textInputChanged();
        if (msg == WM_IME_STARTCOMPOSITION) inputMethod_.begin();
        else if (msg == WM_IME_ENDCOMPOSITION || !(flags & compositionFlags)) {
            const bool clearPreview = !inputMethod_.invalid();
            inputMethod_.end(msg == WM_IME_COMPOSITION);
            if (clearPreview) deliverComposition(inputMethod_.update({}, ImePreeditEvent{}));
        } else if (inputMethod_.invalid()) return 0;
        else if (auto context = ImmGetContext(hwnd)) {
            if (!inputMethod_.active()) inputMethod_.begin();
            readComposition(context, flags);
            ImmReleaseContext(hwnd, context);
            flags &= ~LPARAM(GCS_RESULTSTR);
            if (!flags) return 0;
        }
        return DefWindowProcW(hwnd, msg, w, flags);
    }
    bool cursorInClientArea() const noexcept {
        if (!hwnd) return false;
        POINT pt{};
        RECT rc{};
        if (!GetCursorPos(&pt) || !ScreenToClient(hwnd, &pt) || !GetClientRect(hwnd, &rc)) return false;
        return PtInRect(&rc, pt) != FALSE;
    }
    HCURSOR effectiveClientCursor() const noexcept {
        if (cursor_ == CursorShape::Hidden && GetFocus() != hwnd) {
            return LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        }
        return cursor;
    }
    void handleFocus(bool focused) {
        if (!focused) {
            if (inputMethod_.invalidate()) cancelNativeComposition();
            clicks_.reset();
            if (cursor_ == CursorShape::Hidden && cursorInClientArea()) {
                SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));
            }
        } else if (cursor_ == CursorShape::Hidden && cursorInClientArea()) {
            SetCursor(nullptr);
        }
        injectEvent(FocusEvent{focused});
    }
    LRESULT platformInput(UINT msg, WPARAM w, LPARAM l) {
        if (handleModalLoop(msg)) return 0;
        if (msg == WM_DROPFILES) {
            handleDropFiles(reinterpret_cast<HDROP>(w));
            return 0;
        }
        if (msg == WM_MOUSELEAVE) {
            handleMouseLeave();
            return 0;
        }
        if (msg == WM_CAPTURECHANGED) {
            handleCaptureChanged(l);
            return 0;
        }
        if (msg == WM_CANCELMODE) {
            handleCancelMode();
            return DefWindowProcW(hwnd, msg, w, l);
        }
        if (msg == WM_SETTINGCHANGE) {
            handleSettingChange(l);
            return 0;
        }
        return keys(msg, w, l);
    }
    LRESULT input(UINT msg, WPARAM w, LPARAM l) {
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) return mouse(msg, w, l);
        else if (msg == WM_CHAR || msg == WM_IME_CHAR) character(wchar_t(w), msg == WM_IME_CHAR);
        else if (msg >= WM_IME_STARTCOMPOSITION && msg <= WM_IME_COMPOSITION) return ime(msg, w, l);
        else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) handleFocus(msg == WM_SETFOCUS);
        else return platformInput(msg, w, l);
        return 0;
    }
    LRESULT keys(UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) {
            bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
            if (down) inputMethod_.keyDown();
            injectEvent(KeyEvent{keyName(w), unsigned((l >> 16) & 511), down,
                                 down && (l & (1L << 30)), modifiers(), {}});
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }
    AccessibilityQuery accessibility_;
    LRESULT accessibilityObject(WPARAM w, LPARAM l) {
        if (auto query = accessibility_) {
            if (const auto result = query(hwnd, w, l)) return result;
        }
        return DefWindowProcW(hwnd, WM_GETOBJECT, w, l);
    }
    LRESULT message(UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_GETOBJECT) return accessibilityObject(w, l);
        switch (msg) {
        case WM_CLOSE: close(); return 0; // Never let DefWindowProc destroy a vetoed window.
        case WM_SIZE: dimensions(); break;
        case WM_GETMINMAXINFO: handleGetMinMaxInfo(l); break;
        case WM_DPICHANGED: handleDpiChanged(l); break;
        case WM_PAINT: handlePaint(); break;
        case WM_TIMER: return handleTimer(w, l);
        case WM_SETCURSOR:
            if (LOWORD(l) != HTCLIENT) return DefWindowProcW(hwnd, msg, w, l);
            SetCursor(effectiveClientCursor());
            return TRUE;
        default: return input(msg, w, l);
        }
        return 0;
    }

public:
    WinWindow(const WindowConfig& c, EventLoop& loop) : MimeWindow(c, &loop) {}
    void* accessibilityHost() const noexcept override { return hwnd; }
    void setAccessibilityQuery(AccessibilityQuery query) override { accessibility_ = std::move(query); }
    detail::WinFrameQueue& frameQueue() { return session_->wake->frames; }
    ~WinWindow() override {
        if (session_) frameQueue().cancel(*this);
        restoreIdleInhibit();
        if (registeredDrop_) RevokeDragDrop(hwnd);
        cancelDrag();
        dismissChildren();
        detachLifetime();
        if (hwnd && IsWindow(hwnd)) {
            if (modalTimerActive_) KillTimer(hwnd, kModalTimerId);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DestroyWindow(hwnd);
        }
        if (smallIcon_) DestroyIcon(smallIcon_);
        if (largeIcon_) DestroyIcon(largeIcon_);
    }
    static bool registerClass() {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = procedure;
        wc.hInstance = instance;
        wc.lpszClassName = className;
        return RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }
    std::unique_ptr<WindowBase> makePopup(const WindowConfig& c, const PopupConfig& config,
                                              EventLoop& loop) const override {
        auto child = std::make_unique<WinWindow>(c, loop);
        child->owner = hwnd;
        if (!child->init(&config)) return {};
        return child;
    }
    bool popupOrigin(const PopupConfig& config, POINT& origin) {
        POINT client{};
        if (!ClientToScreen(owner, &client)) return false;
        const auto monitor = windowMonitor(owner);
        if (!monitor) return false;
        const auto& area = monitor->rcWork;
        popupRect_ = detail::placePopup(config, {(area.left - client.x) / scale(),
                                                (area.top - client.y) / scale(),
                                                (area.right - area.left) / scale(),
                                                (area.bottom - area.top) / scale()});
        origin.x = client.x + std::lround(popupRect_->x * scale());
        origin.y = client.y + std::lround(popupRect_->y * scale());
        return true;
    }
    WinStyle windowStyle() const {
        WinStyle out{static_cast<DWORD>(config_.decorated ? WS_OVERLAPPEDWINDOW : WS_POPUP),
                     static_cast<DWORD>(owner ? WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE : 0)};
        if (!config_.resizable) out.style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        return out;
    }
    RECT initialDpiRect(const WinStyle& winStyle) const {
        const UINT dpi = owner ? safeWindowDpi(owner) : safeWindowDpi(nullptr);
        RECT r{0, 0, MulDiv(int(logicalWidth()), int(dpi), 96),
               MulDiv(int(logicalHeight()), int(dpi), 96)};
        AdjustWindowRectExForDpi(&r, winStyle.style, FALSE, winStyle.extra, dpi);
        return r;
    }
    void finishCreate(HINSTANCE instance) {
        if (session_->ole) {
            auto* target = new detail::DropTarget(hwnd, *this, [](WindowBase& base) {
                const auto& drag = static_cast<WinWindow&>(base).nativeDrag_;
                return drag && drag->local && !drag->done;
            });
            registeredDrop_ = SUCCEEDED(RegisterDragDrop(hwnd, target));
            target->Release();
        }
        if (!registeredDrop_) DragAcceptFiles(hwnd, TRUE);
        applyDarkTitlebar(hwnd, querySystemTheme().dark);
        dimensions();
        if (config_.decorated) decorationMode_ = WindowDecorationMode::System;
        attach(SurfaceKind::Win32, instance, hwnd);
        setCursor(CursorShape::Default);
        if (config_.visible) show();
    }
    bool init(const PopupConfig* popup = nullptr) {
        static const bool registered = registerClass();
        if (!registered) return false;
        session_ = detail::sessionFor<WinSession>(*loop_);
        auto instance = GetModuleHandleW(nullptr);
        const WinStyle winStyle = windowStyle();
        POINT origin{CW_USEDEFAULT, CW_USEDEFAULT};
        if (popup && !popupOrigin(*popup, origin)) return false;
        const RECT r = initialDpiRect(winStyle);
        if (!CreateWindowExW(winStyle.extra, className, wide(config_.title).c_str(), winStyle.style,
                             origin.x, origin.y, r.right - r.left, r.bottom - r.top, owner, nullptr,
                             instance, this)) return false;
        finishCreate(instance);
        return true;
    }
    void setTitle(std::string_view text) override { SetWindowTextW(hwnd, wide(text).c_str()); }
    void setIcon(std::span<const gfx::Image> icons) override {
        if (!hwnd) return;
        replaceIcon(smallIcon_, ICON_SMALL, bestIcon(icons, GetSystemMetrics(SM_CXSMICON)));
        replaceIcon(largeIcon_, ICON_BIG, bestIcon(icons, GetSystemMetrics(SM_CXICON)));
    }
    void setCursor(CursorShape shape) override {
        static constexpr std::array<WORD, 14> ids{
            32512, // IDC_ARROW     (Default)
            32649, // IDC_HAND      (Pointer)
            32513, // IDC_IBEAM     (Text)
            32649, // IDC_HAND      (Grab)
            32646, // IDC_SIZEALL   (Grabbing)
            32644, // IDC_SIZEWE    (ResizeEW)
            32645, // IDC_SIZENS    (ResizeNS)
            32648, // IDC_NO        (NoDrop)
            32512, // IDC_ARROW     (Copy)
            32646, // IDC_SIZEALL   (Move)
            32514, // IDC_WAIT      (Wait)
            32515, // IDC_CROSS     (Crosshair)
            32643, // IDC_SIZENESW  (ResizeNESW)
            32642, // IDC_SIZENWSE  (ResizeNWSE)
        };
        static_assert(ids.size() == std::size_t(CursorShape::ResizeNWSE) + 1);
        cursor_ = shape;
        if (shape == CursorShape::Hidden) {
            cursor = nullptr;
            if (cursorInClientArea() && GetFocus() == hwnd) SetCursor(nullptr);
            return;
        }
        const auto index = std::size_t(shape);
        if (index < ids.size()) cursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(ids[index]));
        if (cursorInClientArea()) SetCursor(cursor);
    }
    void textInputChanged() override {
        const auto state = textInputContext();
        const auto& target = inputMethod_.target();
        const bool applying = target && applyingTextInput(*target);
        if (inputMethod_.sync(state ? std::optional(state->token) : std::nullopt, applying))
            cancelNativeComposition();
    }
    void setImeCursorRect(gfx::RectF rect) override {
        ime_ = rect;
        auto context = ImmGetContext(hwnd);
        if (!context) return;
        const float s = scale();
        const LONG left = LONG(std::lround(rect.x * s));
        const LONG top = LONG(std::lround(rect.y * s));
        const LONG right = LONG(std::lround(rect.right() * s));
        const LONG bottom = LONG(std::lround(rect.bottom() * s));
        COMPOSITIONFORM form{};
        form.dwStyle = CFS_POINT;
        form.ptCurrentPos = {left, bottom};
        ImmSetCompositionWindow(context, &form);
        CANDIDATEFORM cand{};
        cand.dwIndex = 0;
        cand.dwStyle = CFS_EXCLUDE;
        cand.ptCurrentPos = {left, bottom};
        cand.rcArea = {left, top, std::max(left + 1L, right), std::max(top + 1L, bottom)};
        ImmSetCandidateWindow(context, &cand);
        ImmReleaseContext(hwnd, context);
    }
    bool isVisible() const noexcept override {
        return !isClosed() && hasVisibleStyle();
    }
    bool isExposed() const noexcept override {
        if (!isVisible() || IsIconic(hwnd)) return false;
        DWORD cloaked{};
        return FAILED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) ||
               cloaked == 0;
    }
    gfx::RectF availableWorkArea() const noexcept override {
        const auto monitor = windowMonitor(hwnd);
        if (!monitor) return Window::availableWorkArea();
        const auto& area = monitor->rcWork;
        return {float(area.left) / scale(), float(area.top) / scale(),
                float(area.right - area.left) / scale(), float(area.bottom - area.top) / scale()};
    }
    void showUnmaximized() {
        WeakRef<WinWindow> self(*this);
        WINDOWPLACEMENT placement{};
        placement.length = sizeof placement;
        if (IsIconic(hwnd) && GetWindowPlacement(hwnd, &placement)) {
            placement.flags &= ~UINT(WPF_RESTORETOMAXIMIZED);
            placement.showCmd = SW_SHOWNORMAL;
            SetWindowPlacement(hwnd, &placement);
        } else {
            ShowWindow(hwnd, SW_SHOWNORMAL);
        }
        if (self.alive() && hwnd && !isClosed() && (!hasVisibleStyle() || IsZoomed(hwnd)))
            ShowWindow(hwnd, SW_SHOWNORMAL);
    }
    void presentWindow() {
        if (!fullscreen_) {
            if (auto pending = std::exchange(pendingMaximized_, {})) {
                if (!*pending) return showUnmaximized();
                ShowWindow(hwnd, SW_SHOWMAXIMIZED);
                return;
            }
        }
        ShowWindow(hwnd, owner ? SW_SHOWNOACTIVATE : SW_SHOW);
    }
    void show() override {
        if (isClosed() || !hwnd) return;
        config_.visible = true;
        WeakRef<WinWindow> self(*this);
        presentWindow();
        if (!self.alive() || !hwnd || isClosed()) return;
        notifyVisible();
        if (self.alive()) requestFrame();
    }
    void restoreIdleInhibit() noexcept {
        if (!std::exchange(idleInhibited_, false)) return;
        if (gWinIdleInhibitRefs > 0 && --gWinIdleInhibitRefs == 0) {
            SetThreadExecutionState(ES_CONTINUOUS);
        }
    }
    bool setAlwaysOnTop(bool enabled) override {
        if (isClosed() || !hwnd) return false;
        return SetWindowPos(hwnd, enabled ? HWND_TOPMOST : HWND_NOTOPMOST,
                            0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE;
    }
    bool setIdleInhibit(bool enabled) override {
        if (isClosed() || !hwnd) return false;
        if (enabled == idleInhibited_) return true;
        const bool ok = enabled ? acquireThreadIdleInhibit() : releaseThreadIdleInhibit();
        if (ok) idleInhibited_ = enabled;
        return ok;
    }
    bool flushPendingExternalPresent(std::uint32_t w, std::uint32_t h) override {
        return config_.externalPresent && isExposed() &&
               w == physicalWidth() && h == physicalHeight();
    }
    void hide() override {
        frameQueue().cancel(*this);
        if (isClosed()) restoreIdleInhibit();
        WindowBase::hide();
        if (hwnd) ShowWindow(hwnd, SW_HIDE);
        cancelDrag();
    }
    void requestFrame() override {
        if (!hwnd || isClosed()) return;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void activate(std::string_view) override { SetForegroundWindow(hwnd); }
    void minimize() override {
        if (isClosed() || !hwnd) return;
        ShowWindow(hwnd, SW_MINIMIZE);
    }
    void clearMaximizedRestore() {
        WINDOWPLACEMENT placement{};
        placement.length = sizeof placement;
        if (GetWindowPlacement(hwnd, &placement)) {
            placement.flags &= ~UINT(WPF_RESTORETOMAXIMIZED);
            WeakRef<WinWindow> self(*this);
            SetWindowPlacement(hwnd, &placement);
            if (!self.alive() || !hwnd || isClosed()) return;
        }
        pendingMaximized_ = false;
        syncPlacement();
    }
    void setMaximized(bool maximized) override {
        if (isClosed() || !hwnd || owner) return;
        if (fullscreen_) {
            pendingMaximized_ = maximized;
            syncPlacement();
            return;
        }
        if (IsIconic(hwnd) && !maximized) return clearMaximizedRestore();
        if (!hasVisibleStyle()) {
            pendingMaximized_ = maximized;
            return;
        }
        pendingMaximized_.reset();
        ShowWindow(hwnd, maximized ? SW_MAXIMIZE : SW_SHOWNORMAL);
    }
    bool requestSize(unsigned width, unsigned height) override {
        if (isClosed() || !hwnd || owner || !width || !height || !isFloatingNormalState()) return false;
        const UINT dpi = safeWindowDpi(hwnd);
        RECT frame{};
        if (!frameOverhead(frame, dpi)) return false;
        const LONG w = outerExtent(width, dpi, frame.right - frame.left);
        const LONG h = outerExtent(height, dpi, frame.bottom - frame.top);
        if (w == LONG_MAX || h == LONG_MAX) return false;
        config_.minWidth = std::min(config_.minWidth, width);
        config_.minHeight = std::min(config_.minHeight, height);
        return SetWindowPos(hwnd, nullptr, 0, 0, int(w), int(h),
                            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    }
    void finishFullscreenTransition(bool fullscreen) {
        if (!hwnd || isClosed()) return;
        fullscreen_ = fullscreen;
        fullscreenTransition_ = false;
        if (std::exchange(deferredFullscreenResize_, false)) dimensions();
        else syncPlacement();
    }
    DWORD restoreStyle() {
        const DWORD visible = DWORD(GetWindowLongW(hwnd, GWL_STYLE)) & WS_VISIBLE;
        DWORD nextStyle = (savedStyle_ & ~WS_VISIBLE) | visible;
        if (!visible) {
            savedPlacement_.showCmd = SW_HIDE;
            if (!pendingMaximized_.has_value() && (savedStyle_ & WS_MAXIMIZE) != 0)
                pendingMaximized_ = true;
            nextStyle &= ~DWORD(WS_MAXIMIZE);
        } else if (savedPlacement_.showCmd == SW_HIDE || pendingMaximized_.has_value()) {
            const bool wantMax = std::exchange(pendingMaximized_, {}).value_or((savedStyle_ & WS_MAXIMIZE) != 0);
            savedPlacement_.showCmd = wantMax ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
            if (!wantMax) nextStyle &= ~DWORD(WS_MAXIMIZE);
        }
        return nextStyle;
    }
    void restorePlacement() {
        WeakRef<WinWindow> self(*this);
        // Keep the fullscreen guard through synchronous WM_SIZE messages.
        fullscreenTransition_ = true;
        deferredFullscreenResize_ = false;
        const DWORD nextStyle = restoreStyle();
        SetWindowLongW(hwnd, GWL_STYLE, LONG(nextStyle));
        if (!self.alive() || !hwnd || isClosed()) return;
        SetWindowPlacement(hwnd, &savedPlacement_);
        if (!self.alive() || !hwnd || isClosed()) return;
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        if (!self.alive() || !hwnd || isClosed()) return;
        finishFullscreenTransition(false);
    }
    void setFullscreen(bool fullscreen) override {
        if (isClosed() || !hwnd || fullscreenTransition_ || fullscreen == fullscreen_) return;
        if (!fullscreen) return restorePlacement();
        enterFullscreen();
    }
    void enterFullscreen() {
        const auto monitor = windowMonitor(hwnd, MONITOR_DEFAULTTOPRIMARY);
        savedPlacement_.length = sizeof savedPlacement_;
        if (!monitor || !GetWindowPlacement(hwnd, &savedPlacement_)) return;
        savedStyle_ = DWORD(GetWindowLongW(hwnd, GWL_STYLE));
        sampleNormalBounds(savedPlacement_.rcNormalPosition, safeWindowDpi(hwnd));
        const auto& rect = monitor->rcMonitor;
        WeakRef<WinWindow> self(*this);
        fullscreenTransition_ = fullscreen_ = true;
        deferredFullscreenResize_ = false;
        SetWindowLongW(hwnd, GWL_STYLE, LONG(savedStyle_ & ~WS_OVERLAPPEDWINDOW));
        if (!self.alive() || !hwnd || isClosed()) return;
        SetWindowPos(hwnd, HWND_TOP, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        if (!self.alive() || !hwnd || isClosed()) return;
        finishFullscreenTransition(true);
    }

    TransferCapabilities transferCapabilities() const noexcept override {
        const bool ole = session_ && session_->ole;
        const bool ready = isVisible() && heldButtons_ && !isLocalDragActive();
        return {true, !isClosed() && !GetOpenClipboardWindow(), registeredDrop_, ole, ole && ready, false};
    }
    bool setClipboardData(ClipboardMimeData data) override {
        detail::PayloadWipe wipe{data};
        if (isClosed()) return false;
        auto formats = detail::encodeFormats(data);
        if (formats.empty()) return false;
        ClipboardGuard clip(hwnd);
        if (!clip || !EmptyClipboard()) return false;
        ownsClipboard_ = false;
        std::size_t sent{};
        for (auto& [format, bytes] : formats) {
            if (publishBytes(format, bytes)) ++sent;
            detail::wipeBytes(bytes.data(), bytes.size());
        }
        // Windows can synthesize additional formats and advance the sequence
        // during CloseClipboard. A token taken before then is already stale.
        if (!clip.close()) return false;
        if (sent && GetClipboardOwner() == hwnd) recordClipboardWrite();
        return sent == formats.size();
    }
    ClipboardMimeData clipboardData(std::span<const std::string_view> preferred) const override {
        if (isClosed()) return {};
        ClipboardGuard clip(hwnd);
        if (!clip) return {};
        for (auto type : preferred) {
            auto data = detail::readEntry(nullptr, type);
            if (!data.entries.empty()) return data;
        }
        return {};
    }
    bool startDrag(ClipboardMimeData data, DragAction allowed) override {
        return startDrag(OutboundDragRequest{std::move(data), {}, allowed});
    }
    bool startDrag(OutboundDragRequest request) override {
        if (!transferCapabilities().dragReady || !request.deferredFormats.empty() ||
            !detail::validOutbound(request)) return false;
        auto formats = detail::encodeFormats(request.immediate);
        if (formats.empty()) return false;
        auto state = std::make_shared<detail::NativeDrag>(request);
        nativeDrag_ = state;
        // Run OLE after the initiating callback has unwound. Its modal loop may
        // synchronously re-enter either window or destroy the source.
        const bool queued = loop_->post(WeakRef<WinWindow>(*this),
            [state, data = std::move(formats)](WinWindow& window) mutable {
                auto session = window.session_;
                auto& loop = session->loop;
                const bool dropped = detail::runOleDrag(state, std::move(data));
                // Deliver a same-window pointer release before its terminal notification.
                if (!loop.post([state, dropped] { state->complete(dropped); })) state->complete(false);
            });
        if (!queued) {
            state->finish = {};
            nativeDrag_.reset();
        }
        return queued;
    }
    bool isLocalDragActive() const noexcept override { return nativeDrag_ && !nativeDrag_->done; }
    void cancelDrag() override {
        if (auto drag = std::exchange(nativeDrag_, {})) drag->complete(false);
    }
    std::uint64_t clipboardChangeToken() const override {
        const auto sequence = GetClipboardSequenceNumber();
        if (sequence) return sequence;
        if (hwnd && ownsClipboard_ && ownedClipboardToken_ > UINT32_MAX &&
            GetClipboardOwner() == hwnd) {
            return ownedClipboardToken_;
        }
        return 0;
    }
    bool ownsClipboard(std::uint64_t expectedToken) const override {
        return hwnd && expectedToken != 0 && ownsClipboard_ &&
               expectedToken == ownedClipboardToken_ &&
               clipboardChangeToken() == expectedToken && GetClipboardOwner() == hwnd;
    }
    bool clearClipboard(std::uint64_t expectedToken) override {
        if (!ownsClipboard(expectedToken)) return false;
        ClipboardGuard clip(hwnd);
        if (!clip || !ownsClipboard(expectedToken) || !EmptyClipboard()) return false;
        ownsClipboard_ = false;
        return true;
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) override {
        return commitSoftwarePixels(bytes, w, h, {});
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h,
                              std::span<const gfx::RectF> damage) override {
        if (!hwnd || !validFrame(bytes, w, h)) return false;
        BITMAPINFO info{};
        auto& header = info.bmiHeader;
        header.biSize = sizeof header;
        header.biWidth = LONG(w);
        header.biHeight = -LONG(h);
        header.biPlanes = 1;
        header.biBitCount = 32;
        auto dc = GetDC(hwnd);
        if (!dc) return false;
        const bool ok = blitDamaged(dc, bytes.data(), info, w, h, damage);
        ReleaseDC(hwnd, dc);
        return ok;
    }
};
} // namespace

bool detail::WinFrameWait::arm(Window& window, void* handle, std::uint32_t timeoutMs) {
    auto* win = dynamic_cast<WinWindow*>(&window);
    return win && !win->isClosed() && win->frameQueue().arm(*this, *win, handle, timeoutMs);
}

std::unique_ptr<Window> Window::createNative(const WindowConfig& config, EventLoop& loop) {
    auto window = std::make_unique<WinWindow>(config, loop);
    if (window->init()) return window;
    return {};
}

std::vector<std::string> openFileDialog(const Window* parent, const FileDialogOptions& opts) {
    CoInitGuard com;
    if (!com.ready) return {};
    ComRelease<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.put())))) {
        return {};
    }
    DWORD flags = FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST;
    if (opts.multiple) flags |= FOS_ALLOWMULTISELECT;
    configureFileDialog(dialog.ptr, opts, flags, true, true);
    if (FAILED(dialog->Show(ownerHwnd(parent)))) return {};
    if (opts.multiple) return collectMultiResults(dialog.ptr);
    ComRelease<IShellItem> item;
    if (FAILED(dialog->GetResult(item.put()))) return {};
    if (auto path = shellItemPath(item.ptr)) return {std::move(*path)};
    return {};
}

std::optional<std::string> saveFileDialog(const Window* parent, const FileDialogOptions& opts) {
    CoInitGuard com;
    if (!com.ready) return std::nullopt;
    ComRelease<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.put())))) {
        return std::nullopt;
    }
    configureFileDialog(dialog.ptr, opts, FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST, true, true);
    if (FAILED(dialog->Show(ownerHwnd(parent)))) return std::nullopt;
    ComRelease<IShellItem> item;
    if (FAILED(dialog->GetResult(item.put()))) return std::nullopt;
    return shellItemPath(item.ptr);
}

std::optional<std::string> selectFolderDialog(const Window* parent, const FileDialogOptions& opts) {
    CoInitGuard com;
    if (!com.ready) return std::nullopt;
    ComRelease<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.put())))) {
        return std::nullopt;
    }
    configureFileDialog(dialog.ptr, opts, FOS_PICKFOLDERS | FOS_PATHMUSTEXIST, false, false);
    if (FAILED(dialog->Show(ownerHwnd(parent)))) return std::nullopt;
    ComRelease<IShellItem> item;
    if (FAILED(dialog->GetResult(item.put()))) return std::nullopt;
    return shellItemPath(item.ptr);
}
} // namespace nuski::window
#endif
