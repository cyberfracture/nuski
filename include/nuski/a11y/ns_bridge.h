// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/a11y/uia_bridge.h>

namespace nuski::a11y {
// AX role strings are also usable by hosts without Objective-C headers.
inline std::string_view nsRole(ui::SemanticRole role) {
    constexpr std::string_view roles[] = {
        "AXWindow",   "AXGroup",       "AXStaticText", "AXButton",      "AXCheckBox",
        "AXCheckBox", "AXRadioButton", "AXRadioGroup", "AXPopUpButton", "AXTextField",
        "AXTextArea", "AXList",        "AXRow",        "AXScrollArea",  "AXMenu",
        "AXMenuItem", "AXSheet",       "AXRow",        "AXSlider",      "AXProgressIndicator",
        "AXTabGroup", "AXRadioButton", "AXSplitter",   "AXImage",       "AXGroup",
        "AXTable",    "AXRow",         "AXCell",       "AXOutline",     "AXRow",
        "AXMenuBar",  "AXToolbar",     "AXGroup",      "AXIncrementor", "AXGroup",
        "AXTextArea"};
    static_assert(std::size(roles) == static_cast<unsigned>(ui::SemanticRole::RichText) + 1);
    return roles[static_cast<unsigned>(role)];
}
class NsAdapter : public UiaBridge {
  public:
    using UiaBridge::UiaBridge;
    std::optional<std::string_view> role(ui::NodeId id) const {
        auto p = provider(id);
        if (!p)
            return {};
        return nsRole(p->node.role);
    }
};
#ifdef __APPLE__
// Construct and publish snapshots on the AppKit main thread. The NSView is borrowed.
class NsBridge final : public NsAdapter {
  public:
    NsBridge(EventLoop&, ui::SemanticActionDispatcher, void* view);
    ~NsBridge() override;
    void onSnapshot(const Snapshot&, const ui::SemanticDelta*) override;
    void* rootElement() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif
} // namespace nuski::a11y
