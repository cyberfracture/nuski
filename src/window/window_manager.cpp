// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/window/window_manager.h>

#include "window_base.h"

namespace nuski::window {

#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
namespace detail {
std::optional<bool> nativeBackendRoleSupport(EventLoop& loop, WindowRole role);
}
#endif

struct WindowManager::Impl : WeakAnchor {
    struct Slot {
        std::uint64_t generation{};
        WindowState state{WindowState::Retired};
        std::uint32_t remainingChildren{};
        WindowHandle parent{};
        bool countsAsTopLevel{};
        std::unique_ptr<Window> window;
    };

    EventLoop& loop;
    std::vector<Slot> slots;
    std::size_t roots{};
    bool autoQuit{};

    explicit Impl(EventLoop& owner) : loop(owner) {}
    ~Impl() {
        detachLifetime();
        for (auto& slot : slots) {
            if (!slot.window) continue;
            if (auto* parent = lookup(slot.parent)) ++parent->remainingChildren;
            else static_cast<detail::WindowBase&>(*slot.window).finishClose();
        }
        // Slot reuse breaks creation order. Release each popup after its last child.
        for (auto& slot : slots) {
            auto* child = &slot;
            while (child->window && child->parent && !child->remainingChildren) {
                child->window.reset();
                child = lookup(child->parent);
                if (!child) break;
                --child->remainingChildren;
            }
        }
    }

    Slot* lookup(WindowHandle handle) noexcept {
        if (handle.index >= slots.size()) return nullptr;
        auto& slot = slots[handle.index];
        if (slot.generation != handle.generation || !slot.window) return nullptr;
        return &slot;
    }

    WindowHandle reserve() {
        std::size_t index = 0;
        for (; index < slots.size(); ++index) {
            const auto& slot = slots[index];
            if (slot.state == WindowState::Retired && slot.generation < UINT64_MAX) break;
        }
        if (index == UINT32_MAX) return {};
        if (index == slots.size()) slots.emplace_back();
        auto& slot = slots[index];
        slot.state = WindowState::Constructing;
        return {std::uint32_t(index), ++slot.generation};
    }

    void retire(WindowHandle handle) {
        auto* slot = lookup(handle);
        if (!slot || slot->state != WindowState::Closing) return;
        const bool root = slot->countsAsTopLevel;
        auto window = std::move(slot->window);
        slot->countsAsTopLevel = false;
        slot->state = WindowState::Retired;
        if (root && --roots == 0 && autoQuit) loop.quit();
    }

    void closing(WindowHandle handle) {
        auto* slot = lookup(handle);
        if (!slot) return;
        slot->state = WindowState::Closing;
        loop.post(WeakRef<Impl>(*this), [handle](Impl& self) { self.retire(handle); });
    }

    template<class Factory>
    WindowHandle create(WindowHandle parent, WindowRole role, Factory factory) {
        const auto handle = reserve();
        if (!handle) return {};
        auto window = factory();
        auto& slot = slots[handle.index];
        if (!window || window->isClosed()) {
            slot.state = WindowState::Retired;
            return {};
        }
        slot.parent = parent;
        slot.countsAsTopLevel = !parent && role != WindowRole::NotificationToast;
        slot.state = WindowState::Configuring;
        slot.window = std::move(window);
        if (slot.countsAsTopLevel) ++roots;
        observe(handle, static_cast<detail::WindowBase&>(*slot.window));
        return handle;
    }

    void observe(WindowHandle handle, detail::WindowBase& window) {
        const WeakRef<Impl> ref(*this);
        window.onClosed = [ref, handle] {
            ref.invoke([handle](Impl& self) { self.closing(handle); });
        };
        window.onConfigured = [ref, handle] {
            ref.invoke([handle](Impl& self) {
                auto* slot = self.lookup(handle);
                if (!slot || slot->state != WindowState::Configuring) return;
                const auto& win = static_cast<const detail::WindowBase&>(*slot->window);
                if (win.configuredForDisplay() && win.isVisible()) {
                    slot->state = WindowState::Visible;
                }
            });
        };
        if (window.configuredForDisplay() && window.isVisible()) window.onConfigured();
    }
};

WindowManager::WindowManager(EventLoop& loop) : impl_(std::make_unique<Impl>(loop)) {}
WindowManager::~WindowManager() = default;

WindowHandle WindowManager::createNative(const WindowConfig& config) {
    return impl_->create({}, config.role, [&] { return Window::createNative(config, impl_->loop); });
}

WindowHandle WindowManager::createHeadless(const WindowConfig& config) {
    return impl_->create({}, config.role, [&] { return Window::createHeadless(config, impl_->loop); });
}

WindowHandle WindowManager::createPopup(WindowHandle parent, const PopupConfig& config) {
    auto* owner = get(parent);
    if (!owner || owner->isClosed()) return {};
    return impl_->create(parent, WindowRole::TopLevel,
                         [&] { return Window::createPopup(*owner, config, impl_->loop); });
}

Window* WindowManager::get(WindowHandle handle) const noexcept {
    auto* slot = impl_->lookup(handle);
    return slot ? slot->window.get() : nullptr;
}

WindowState WindowManager::state(WindowHandle handle) const noexcept {
    auto* slot = impl_->lookup(handle);
    return slot ? slot->state : WindowState::Retired;
}

WindowHandle WindowManager::parent(WindowHandle handle) const noexcept {
    auto* slot = impl_->lookup(handle);
    return slot ? slot->parent : WindowHandle{};
}

std::size_t WindowManager::topLevelCount() const noexcept { return impl_->roots; }

bool WindowManager::supportsRole(WindowRole role) const noexcept {
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    try {
        if (const auto native = detail::nativeBackendRoleSupport(impl_->loop, role)) return *native;
    } catch (...) {
        return false;
    }
    return true;
#else
    return role == WindowRole::TopLevel;
#endif
}

bool WindowManager::close(WindowHandle handle) {
    auto* window = get(handle);
    if (!window || window->isClosed()) return false;
    const WeakRef<Impl> self(*impl_);
    window->close();
    return self.alive() && state(handle) == WindowState::Closing;
}

void WindowManager::quitOnLastWindowClosed(bool enabled) noexcept { impl_->autoQuit = enabled; }

} // namespace nuski::window
