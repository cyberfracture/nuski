// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
// Independent Win32 client for test_native_transfer.py. No framework codecs or headers.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using Bytes = std::vector<BYTE>;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

bool allowed(std::string_view name) {
    constexpr std::string_view prefix = "nuski-test-";
    char mode[16]{};
    return GetEnvironmentVariableA("NUSKI_ISOLATED_CLIPBOARD", mode, sizeof mode) == 7 &&
           std::string_view(mode) == "private" && name.size() == prefix.size() + 32 &&
           name.starts_with(prefix) && name.find_first_not_of("0123456789abcdef", prefix.size()) == name.npos;
}

bool isolated(std::string_view expected) {
    const auto current = GetProcessWindowStation();
    USEROBJECTFLAGS flags{};
    char name[128]{};
    return GetUserObjectInformationA(current, UOI_NAME, name, sizeof name, nullptr) &&
           expected == name &&
           GetUserObjectInformationA(current, UOI_FLAGS, &flags, sizeof flags, nullptr) &&
           !(flags.dwFlags & WSF_VISIBLE);
}

struct PrivateStation {
    HWINSTA original = GetProcessWindowStation();
    HDESK previous = GetThreadDesktop(GetCurrentThreadId());
    HWINSTA station{};
    HDESK desktop{};

    bool join(const char* name) {
        if (!allowed(name)) return false;
        station = OpenWindowStationA(name, FALSE, GENERIC_ALL);
        if (!station || !SetProcessWindowStation(station) || !isolated(name)) return false;
        desktop = OpenDesktopW(L"Test", 0, FALSE, GENERIC_ALL);
        return desktop && SetThreadDesktop(desktop);
    }
    ~PrivateStation() {
        if (station) SetProcessWindowStation(original);
        if (desktop) {
            SetThreadDesktop(previous);
            CloseDesktop(desktop);
        }
        if (station) CloseWindowStation(station);
    }
};

struct Clipboard {
    HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                  nullptr, GetModuleHandleW(nullptr), nullptr);
    bool open{};
    ~Clipboard() {
        if (open) CloseClipboard();
        if (owner) DestroyWindow(owner);
    }
};

Bytes readBlock(UINT format) {
    auto block = GetClipboardData(format);
    const auto size = block ? GlobalSize(block) : 0;
    require(size && size <= 65536, "missing or oversized clipboard fixture");
    Bytes bytes(size);
    const auto* data = GlobalLock(block);
    require(data != nullptr, "lock clipboard data");
    std::memcpy(bytes.data(), data, size);
    GlobalUnlock(block);
    return bytes;
}

void publish(UINT format, const void* bytes, std::size_t size) {
    auto block = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
    require(block != nullptr, "allocate clipboard data");
    if (auto* data = GlobalLock(block)) {
        std::memcpy(data, bytes, size);
        GlobalUnlock(block);
        if (SetClipboardData(format, block)) return; // Ownership passed to Windows.
    }
    GlobalFree(block);
    throw std::runtime_error("publish clipboard format");
}

void checkFiles() {
    const auto bytes = readBlock(CF_HDROP);
    DROPFILES header{};
    require(bytes.size() >= sizeof header, "CF_HDROP header");
    std::memcpy(&header, bytes.data(), sizeof header);
    require(header.fWide && header.pFiles >= sizeof header && header.pFiles < bytes.size(),
            "CF_HDROP Unicode file list");
    auto drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
    require(drop && DragQueryFileW(drop, 0xffffffffu, nullptr, 0) == 2, "CF_HDROP path count");
    constexpr std::wstring_view expected[]{LR"(C:\Sample #1.txt)", LR"(C:\café.txt)"};
    for (UINT index = 0; index < 2; ++index) {
        wchar_t path[MAX_PATH]{};
        const auto length = DragQueryFileW(drop, index, path, MAX_PATH);
        require(length == expected[index].size() && path == expected[index], "CF_HDROP path");
    }
}

void publishFiles() {
    constexpr wchar_t paths[] = L"C:\\Reply #1.txt\0C:\\日本.txt\0"; // Plus the final implicit NUL.
    DROPFILES header{};
    header.pFiles = sizeof header;
    header.fWide = TRUE;
    Bytes bytes(sizeof header + sizeof paths);
    std::memcpy(bytes.data(), &header, sizeof header);
    std::memcpy(bytes.data() + sizeof header, paths, sizeof paths);
    publish(CF_HDROP, bytes.data(), bytes.size());
}

std::size_t offset(std::string_view html, std::string_view field) {
    const auto pos = html.find(field);
    require(pos != html.npos, "missing HTML offset");
    const auto rest = html.substr(pos + field.size());
    const auto digits = rest.substr(0, rest.find_first_of("\r\n"));
    std::size_t value{};
    const auto* end = digits.data() + digits.size();
    const auto parsed = std::from_chars(digits.data(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr == end, "invalid HTML offset");
    return value;
}

void checkHtml(const Bytes& bytes) {
    const std::string_view html(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const auto begin = offset(html, "StartHTML:");
    const auto first = offset(html, "StartFragment:");
    const auto last = offset(html, "EndFragment:");
    const auto end = offset(html, "EndHTML:");
    require(begin <= first && first < last && last <= end && end <= html.size(), "HTML bounds");
    require(html.substr(first, last - first) == "<b>日本</b>", "HTML fragment");
}

std::string htmlReply() {
    // Include multibyte text before the fragment. CF_HTML offsets count UTF-8 bytes.
    constexpr std::string_view prefix = "<html><head><title>café</title></head><body><!--StartFragment-->";
    constexpr std::string_view fragment = "<i>reply 日本</i>";
    constexpr std::string_view suffix = "<!--EndFragment--></body></html>";
    auto header = [](std::size_t begin, std::size_t end, std::size_t first, std::size_t last) {
        return std::format("Version:1.0\r\nStartHTML:{:010}\r\nEndHTML:{:010}\r\n"
                           "StartFragment:{:010}\r\nEndFragment:{:010}\r\n", begin, end, first, last);
    };
    const auto begin = header(0, 0, 0, 0).size();
    const auto first = begin + prefix.size();
    const auto last = first + fragment.size();
    auto html = header(begin, last + suffix.size(), first, last);
    return html.append(prefix).append(fragment).append(suffix);
}

void checkPng(Bytes& bytes) {
    // GlobalSize can include allocator padding after the PNG end chunk.
    constexpr std::array<BYTE, 12> end{0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82};
    const auto chunk = std::find_end(bytes.begin(), bytes.end(), end.begin(), end.end());
    require(chunk != bytes.end(), "PNG end chunk");
    bytes.resize(static_cast<std::size_t>(chunk - bytes.begin()) + end.size());

    ComPtr<IWICImagingFactory> factory;
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(factory.GetAddressOf()))), "WIC factory");
    ComPtr<IWICStream> stream;
    require(SUCCEEDED(factory->CreateStream(&stream)), "WIC stream");
    require(SUCCEEDED(stream->InitializeFromMemory(bytes.data(), DWORD(bytes.size()))), "PNG stream");
    ComPtr<IWICBitmapDecoder> decoder;
    require(SUCCEEDED(factory->CreateDecoder(GUID_ContainerFormatPng, &GUID_VendorMicrosoft, &decoder)),
            "WIC PNG decoder");
    require(SUCCEEDED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnLoad)), "decode PNG");
    ComPtr<IWICBitmapFrameDecode> frame;
    require(SUCCEEDED(decoder->GetFrame(0, &frame)), "PNG frame");
    UINT width{}, height{};
    require(SUCCEEDED(frame->GetSize(&width, &height)) && width == 1 && height == 1, "PNG dimensions");
    ComPtr<IWICBitmapSource> rgba;
    require(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA, frame.Get(), &rgba)), "RGBA");
    std::array<BYTE, 4> pixel{};
    require(SUCCEEDED(rgba->CopyPixels(nullptr, 4, 4, pixel.data())), "PNG pixel");
    require(pixel == std::array<BYTE, 4>{55, 128, 90, 175}, "PNG RGBA value");
}

void exchange() {
    const auto htmlFormat = RegisterClipboardFormatW(L"HTML Format");
    const auto pngFormat = RegisterClipboardFormatW(L"PNG");
    require(htmlFormat && pngFormat, "register clipboard formats");
    Clipboard clip;
    clip.open = clip.owner && OpenClipboard(clip.owner);
    require(clip.open, "open private clipboard");
    constexpr wchar_t expected[] = L"first\r\ncafé";
    const auto text = readBlock(CF_UNICODETEXT);
    require(text.size() >= sizeof expected && !std::memcmp(text.data(), expected, sizeof expected),
            "CF_UNICODETEXT with CRLF");
    checkFiles();
    checkHtml(readBlock(htmlFormat));
    auto png = readBlock(pngFormat);
    checkPng(png);

    constexpr wchar_t reply[] = L"reply\r\ncafé 日本";
    const auto html = htmlReply();
    require(EmptyClipboard() != FALSE, "replace private clipboard");
    publish(CF_UNICODETEXT, reply, sizeof reply);
    publish(htmlFormat, html.c_str(), html.size() + 1);
    publish(pngFormat, png.data(), png.size());
    publishFiles();
    require(CloseClipboard() != FALSE, "close private clipboard");
    clip.open = false;
}
} // namespace

int main(int argc, char** argv) {
    PrivateStation station;
    if (argc != 2 || !station.join(argv[1])) {
        std::cerr << "Windows peer requires the named private test station\n";
        return 2;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int result = 0;
    try {
        exchange();
    } catch (const std::exception& error) {
        std::cerr << "Windows clipboard peer failed at " << error.what() << '\n';
        result = 1;
    }
    CoUninitialize();
    return result;
}
