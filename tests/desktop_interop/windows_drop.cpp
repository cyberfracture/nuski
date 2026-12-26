// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../src/window/win32_ole.h"
#include <wrl/client.h>

#include <iostream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nuski::window::detail {
namespace {
bool offers(IDataObject& source, CLIPFORMAT format) {
    FORMATETC request{format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return source.QueryGetData(&request) == S_OK;
}

bool clipboardSource(IDataObject** source) {
    USEROBJECTFLAGS flags{};
    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof flags, nullptr) ||
        (flags.dwFlags & WSF_VISIBLE)) return false;
    const auto hr = OleGetClipboard(source);
    if (hr != S_OK || !*source) {
        std::cerr << "OleGetClipboard failed with HRESULT " << hr << '\n';
        return false;
    }
    if (offers(**source, CF_HDROP) && offers(**source, CF_UNICODETEXT)) return true;
    std::cerr << "Expected both CF_HDROP and CF_UNICODETEXT from the OLE data object\n";
    return false;
}

struct DropProbe {
    IDropTarget& target;
    IDataObject& source;
    EventLoop& loop;
    POINTL point;
    std::string_view mime{uriMime};
    std::string events{};

    bool matches(const DragDropEvent& drop) const {
        constexpr auto files = "file:///C:/Reply%20%231.txt\r\nfile:///C:/%E6%97%A5%E6%9C%AC.txt\r\n";
        const auto expected = singleMime(mime, mime == uriMime ? files : "reply\ncafé 日本");
        return *drop.chosenAction == DragAction::Copy && drop.payload == expected;
    }

    void observe(const PlatformEvent& event) {
        if (auto* enter = std::get_if<DragEnterEvent>(&event)) {
            events += "enter ";
            *enter->chosenAction = DragAction::Copy;
            *enter->chosenMime = mime;
        }
        if (std::holds_alternative<DragMoveEvent>(event)) events += "move ";
        if (std::holds_alternative<DragLeaveEvent>(event)) events += "leave ";
        if (auto* drop = std::get_if<DragDropEvent>(&event))
            events += matches(*drop) ? "drop " : "wrong payload ";
        if (auto* files = std::get_if<FileDropEvent>(&event)) {
            const std::vector<std::string> paths{"C:/Reply #1.txt", "C:/日本.txt"};
            events += files->paths == paths ? "files " : "wrong paths ";
        }
    }

    bool expect(std::string_view sequence) {
        if (events != sequence) {
            std::cerr << "Expected OLE events [" << sequence << "], received [" << events << "]\n";
            return false;
        }
        events.clear();
        return true;
    }

    bool enter() {
        DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        return target.DragEnter(&source, MK_LBUTTON, point, &effect) == S_OK && effect == DROPEFFECT_COPY;
    }

    bool cancelAndReject() {
        if (!enter() || target.DragLeave() != S_OK || !expect("enter leave ")) return false;
        // The source withdraws Copy before Drop. An unnegotiated Move must never be delivered.
        DWORD effect = DROPEFFECT_MOVE;
        if (!enter() || target.Drop(&source, 0, point, &effect) != S_OK) return false;
        loop.pumpNonBlocking();
        return effect == DROPEFFECT_NONE && expect("enter leave ");
    }

    bool deliver(std::string_view type) {
        mime = type;
        DWORD effect = DROPEFFECT_COPY;
        if (!enter() || target.DragOver(MK_LBUTTON, point, &effect) != S_OK || effect != DROPEFFECT_COPY)
            return false;
        if (target.Drop(&source, 0, point, &effect) != S_OK || effect != DROPEFFECT_COPY) return false;
        if (!expect("enter move drop ")) return false;
        // Only the accepted URI drop also posts a legacy FileDropEvent.
        loop.pumpNonBlocking();
        return expect(mime == uriMime ? "files " : "");
    }
};
} // namespace

bool verifyNativeDrop(Window& window, EventLoop& loop) {
    Microsoft::WRL::ComPtr<IDataObject> source;
    if (!window.transferCapabilities().incomingDrag || !clipboardSource(source.GetAddressOf())) return false;

    // Drive the production IDropTarget with the OS data object and explicit screen
    // coordinates. Never start a desktop drag or reposition the pointer.
    const auto hwnd = static_cast<HWND>(window.accessibilityHost());
    POINT point{12, 12};
    if (!ClientToScreen(hwnd, &point)) return false;
    DropTarget target(hwnd, static_cast<WindowBase&>(window), [](WindowBase&) { return false; });
    DropProbe probe{target, *source.Get(), loop, {point.x, point.y}};
    window.setPlatformEventCallback([&](const PlatformEvent& event) { probe.observe(event); });
    const bool ok = probe.cancelAndReject() && probe.deliver(plainMime) && probe.deliver(uriMime);
    window.setPlatformEventCallback({});
    return ok;
}
} // namespace nuski::window::detail
