// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "native_transfer.h"
#include <windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <atomic>
#include <cstring>

namespace nuski::window::detail {

inline FORMATETC globalFormat(UINT id) {
    return {static_cast<CLIPFORMAT>(id), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
}

inline DWORD effects(DragAction actions) {
    DWORD result{};
    if (hasAction(actions, DragAction::Copy)) result |= DROPEFFECT_COPY;
    if (hasAction(actions, DragAction::Move)) result |= DROPEFFECT_MOVE;
    if (hasAction(actions, DragAction::Link)) result |= DROPEFFECT_LINK;
    return result;
}

inline DragAction actionsFor(DWORD mask) {
    DragAction actions{};
    if (mask & DROPEFFECT_COPY) actions = actions | DragAction::Copy;
    if (mask & DROPEFFECT_MOVE) actions = actions | DragAction::Move;
    if (mask & DROPEFFECT_LINK) actions = actions | DragAction::Link;
    return actions;
}

template<class Interface, class Derived>
class ComObject : public Interface {
    std::atomic<ULONG> refs_{1};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(Interface)) return E_NOINTERFACE;
        *out = static_cast<Interface*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto remaining = --refs_;
        if (!remaining) delete static_cast<Derived*>(this);
        return remaining;
    }
protected:
    ~ComObject() = default;
};

using WinFormats = std::map<UINT, std::vector<std::uint8_t>>;

WinFormats encodeFormats(const ClipboardMimeData&);
ClipboardMimeData readEntry(IDataObject*, std::string_view type);
std::vector<std::string> offeredTypes(IDataObject&);

inline HGLOBAL globalCopy(std::span<const std::uint8_t> bytes) {
    if (bytes.empty()) return nullptr;
    auto block = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes.size());
    if (!block) return nullptr;
    auto* dest = GlobalLock(block);
    if (!dest) {
        GlobalFree(block);
        return nullptr;
    }
    std::memcpy(dest, bytes.data(), bytes.size());
    GlobalUnlock(block);
    return block;
}

struct DragData final : ComObject<IDataObject, DragData> {
    WinFormats formats;
    explicit DragData(WinFormats data) : formats(std::move(data)) {}
    ~DragData() {
        for (auto& item : formats) wipeBytes(item.second.data(), item.second.size());
    }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override {
        if (!format) return E_POINTER;
        if (!(format->tymed & TYMED_HGLOBAL)) return DV_E_TYMED;
        if (format->dwAspect != DVASPECT_CONTENT) return DV_E_DVASPECT;
        if (format->lindex != -1) return DV_E_LINDEX;
        return formats.contains(format->cfFormat) ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* storage) override {
        if (!storage) return E_POINTER;
        const auto hr = QueryGetData(format);
        if (FAILED(hr)) return hr;
        auto handle = globalCopy(formats.at(format->cfFormat));
        if (!handle) return E_OUTOFMEMORY;
        storage->tymed = TYMED_HGLOBAL;
        storage->hGlobal = handle;
        storage->pUnkForRelease = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (direction != DATADIR_GET) return E_NOTIMPL;
        std::array<FORMATETC, ClipboardMimeData::kMaxFormats + 2> entries{};
        UINT count{};
        for (const auto& item : formats) entries[count++] = globalFormat(item.first);
        return SHCreateStdEnumFmtEtc(count, entries.data(), out);
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
};

struct DragSource final : ComObject<IDropSource, DragSource> {
    std::shared_ptr<NativeDrag> state;
    explicit DragSource(std::shared_ptr<NativeDrag> drag) : state(std::move(drag)) {}
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape || state->done) return DRAGDROP_S_CANCEL;
        return keys & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON) ? S_OK : DRAGDROP_S_DROP;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
};

inline bool runOleDrag(const std::shared_ptr<NativeDrag>& drag, WinFormats data) {
    if (drag->done) return false;
    auto* source = new DragSource(drag);
    auto* object = new DragData(std::move(data));
    DWORD effect{};
    const auto result = DoDragDrop(object, source, effects(drag->allowed), &effect);
    object->Release();
    source->Release();
    const auto chosen = actionsFor(effect);
    return result == DRAGDROP_S_DROP && chosen == firstAction(chosen) && hasAction(drag->allowed, chosen);
}

struct DropTarget final : ComObject<IDropTarget, DropTarget> {
    using Types = std::vector<std::string>;
    HWND hwnd{};
    WeakRef<WindowBase> owner;
    bool (*localPointer)(WindowBase&);
    Types types;
    DragChoice choice;
    DragAction allowed{};
    bool local{};

    DropTarget(HWND handle, WindowBase& target, decltype(localPointer) useLocal)
        : hwnd(handle), owner(target), localPointer(useLocal) {}

    template<class Event>
    void negotiate(WindowBase& win, float x, float y) {
        if (local) {
            win.injectEvent(PointerMoveEvent{x, y, 0});
            choice.action = firstAction(allowed);
        } else {
            choice = negotiateDrag<Event>(win, x, y, types, allowed, choice);
        }
    }
    bool receiveDrop(WindowBase& win, IDataObject& object, float x, float y) {
        if (choice.action == DragAction::None) return false;
        if (local) {
            win.injectEvent(PointerButtonEvent{x, y, MouseButton::Left, false});
            return true;
        }
        auto data = readEntry(&object, choice.mime);
        PayloadWipe wipe{data};
        if (data.entries.empty() || !owner.alive()) return false;
        return deliverDrop(win, x, y, allowed, choice, byteView(data.entries.front()));
    }
    template<class Callback>
    HRESULT dispatch(POINTL point, DWORD* effect, Callback callback) noexcept {
        if (!effect) return E_POINTER;
        allowed = actionsFor(*effect);
        *effect = DROPEFFECT_NONE;
        POINT p{point.x, point.y};
        if (!ScreenToClient(hwnd, &p)) return S_OK;
        try {
            owner.invoke([&](WindowBase& win) {
                if (win.isClosed()) return;
                callback(win, float(p.x) / win.scale(), float(p.y) / win.scale());
                if (hasAction(allowed, choice.action)) *effect = effects(choice.action);
            });
        } catch (...) { choice = {}; }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL p, DWORD* effect) override {
        if (!data) return E_POINTER;
        return dispatch(p, effect, [&](WindowBase& win, float x, float y) {
            local = localPointer(win);
            types = offeredTypes(*data);
            choice = initialChoice(types, allowed);
            if (owner.alive()) negotiate<DragEnterEvent>(win, x, y);
        });
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL p, DWORD* effect) override {
        return dispatch(p, effect, [&](WindowBase& win, float x, float y) {
            negotiate<DragMoveEvent>(win, x, y);
        });
    }
    HRESULT STDMETHODCALLTYPE DragLeave() noexcept override {
        if (types.empty() && !local) return S_OK;
        types.clear();
        choice = {};
        const bool wasLocal = std::exchange(local, false);
        try {
            owner.invoke([&](WindowBase& win) {
                if (win.isClosed()) return;
                if (wasLocal) win.injectPlatformEvent(PointerLeaveEvent{});
                else win.injectPlatformEvent(DragLeaveEvent{});
            });
        } catch (...) { return E_FAIL; }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD, POINTL p, DWORD* effect) override {
        if (!data) {
            DragLeave();
            return E_POINTER;
        }
        bool accepted = false;
        const auto result = dispatch(p, effect, [&](WindowBase& win, float x, float y) {
            accepted = hasAction(allowed, choice.action) && receiveDrop(win, *data, x, y);
            if (!accepted) choice = {};
        });
        // OLE ends a drag with either Drop or DragLeave. A failed data read
        // or changed action must also retire the widget's inbound offer.
        if (!accepted) DragLeave();
        else {
            types.clear();
            choice = {};
            local = false;
        }
        return result;
    }
};

} // namespace nuski::window::detail
