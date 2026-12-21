// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <atomic>
#include <mutex>
#include <nuski/core/event_loop.h>
#include <nuski/ui/semantics.h>
#include <string_view>

namespace nuski::a11y {
using Snapshot = std::shared_ptr<const ui::SemanticSnapshot>;

bool password(const ui::A11yNode&);
std::string_view visibleValue(const ui::A11yNode&);
std::size_t codepointOffset(std::string_view utf8, std::size_t byte);
std::size_t byteOffset(std::string_view utf8, std::size_t codepoint);
std::u16string utf16(std::string_view utf8);
struct TextRange {
    std::size_t start{}, length{}, caret{};
};
struct UiaProvider {
    ui::A11yNode node;
    int controlType{};
    std::u16string text;
    TextRange selection;
    bool supports(ui::SemanticAction action) const;
};

// May be queried by native provider threads. Every action is posted to the UI loop.
class UiaBridge : public ui::SemanticSnapshotObserver {
  public:
    UiaBridge(EventLoop& loop, ui::SemanticActionDispatcher dispatcher);
    ~UiaBridge() override;
    void onSnapshot(const Snapshot&, const ui::SemanticDelta*) override;
    Snapshot snapshot() const;
    std::optional<UiaProvider> provider(ui::NodeId id) const;
    bool perform(ui::SemanticActionRequest request) const;
#ifdef _WIN32
    // Pass HWND, wParam and lParam from WM_GETOBJECT.
    std::intptr_t getObject(void* window, std::uintptr_t wParam, std::intptr_t lParam);
#endif
  private:
#ifdef _WIN32
    void setNativeWindow(void* window) noexcept;
    std::atomic<void*> nativeWindow_{};
#endif
    mutable std::mutex snapshotMutex_;
    Snapshot snapshot_;
    EventLoop::Poster poster_;
    ui::SemanticActionDispatcher dispatcher_;
};
} // namespace nuski::a11y
