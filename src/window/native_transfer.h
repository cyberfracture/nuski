// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "platform_logic.h"

namespace nuski::window::detail {

inline constexpr std::string_view htmlMime = "text/html";
inline constexpr std::string_view richMime = "application/x-nuski-richtext+json";
inline constexpr std::string_view pngMime = "image/png";
inline constexpr std::array publicFormats{plainMime, richMime, htmlMime, pngMime, uriMime};

inline ClipboardMimeData fileList(const std::vector<std::string>& paths) {
    if (paths.size() > kMaxUriListPaths) return {};
    std::vector<std::string_view> views(paths.begin(), paths.end());
    auto encoded = encodeUriList(views);
    if (!encoded || encoded->size() > kMaxUriListBytes) return {};
    return singleMime(uriMime, *encoded);
}

// Reject a partially unrepresentable list before replacing any existing clipboard.
inline std::vector<std::string> localFiles(std::string_view text) {
    if (text.size() > kMaxUriListBytes) return {};
    std::vector<std::string> files;
    while (!text.empty()) {
        const auto line = nextLine(text);
        if (line.empty() || line.starts_with('#')) continue;
        auto path = parseSingleFileUri(line);
        if (!path || files.size() == kMaxUriListPaths) return {};
#ifdef _WIN32
        std::ranges::replace(*path, '/', '\\');
#endif
        files.push_back(std::move(*path));
    }
    return files;
}

inline std::string htmlClipboard(std::string_view fragment) {
    // CF_HTML uses decimal byte offsets into the complete UTF-8 buffer.
    std::string data = "Version:1.0\r\nStartHTML:0000000000\r\nEndHTML:0000000000\r\n"
                       "StartFragment:0000000000\r\nEndFragment:0000000000\r\n";
    const auto html = data.size();
    data += "<html><body><!--StartFragment-->";
    const auto start = data.size();
    data.append(fragment);
    const auto end = data.size();
    data += "<!--EndFragment--></body></html>";
    auto put = [&](std::string_view key, std::size_t value) {
        auto digits = std::to_string(value);
        data.replace(data.find(key) + key.size() + 10 - digits.size(), digits.size(), digits);
    };
    put("StartHTML:", html);
    put("EndHTML:", data.size());
    put("StartFragment:", start);
    put("EndFragment:", end);
    return data;
}

inline std::optional<std::size_t> htmlOffset(std::string_view data, std::string_view key) {
    const auto pos = data.find(key);
    if (pos == data.npos || pos > 4096) return {};
    auto line = data.substr(pos + key.size());
    line = trimAsciiWs(line.substr(0, line.find('\n')));
    std::size_t offset{};
    auto result = std::from_chars(line.data(), line.data() + line.size(), offset);
    if (result.ec != std::errc{} || result.ptr != line.data() + line.size()) return {};
    return offset;
}

inline ClipboardMimeData htmlFragment(std::string_view bytes) {
    auto start = htmlOffset(bytes, "StartFragment:");
    auto end = htmlOffset(bytes, "EndFragment:");
    if (!start || !end || *start > *end || *end > bytes.size()) return {};
    return singleMime(htmlMime, bytes.substr(*start, *end - *start));
}

// The callback is removed before notification. Either notification can close
// a window or start a new drag without completing the previous drag twice.
struct NativeDrag {
    DragAction allowed{};
    bool local{};
    bool done{};
    std::function<void(DragOutcome)> finish;

    explicit NativeDrag(OutboundDragRequest& request)
        : allowed(request.allowedActions), local(request.localPointerEvents),
          finish(std::move(request.onFinished)) {}

    void complete(bool dropped) noexcept {
        if (std::exchange(done, true)) return;
        auto callback = std::move(finish);
        if (!callback) return;
        if (dropped) {
            try { callback(DragOutcome::DropPerformed); } catch (...) {}
        }
        notifyDrag(std::move(callback), dropped ? DragOutcome::Finished : DragOutcome::Cancelled);
    }
    ~NativeDrag() { complete(false); }
};

} // namespace nuski::window::detail
