// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/window/input.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <initializer_list>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <utility>

namespace nuski::window {

KeyEvent evdevKey(std::uint32_t code, bool down, std::uint8_t mods);

namespace detail {

struct DlSymbol {
    const char* name;
    void* slot;
};

inline bool loadDlSymbols(void* lib, std::initializer_list<DlSymbol> table) {
    if (!lib) return false;
    for (const auto& item : table) {
        void* address = dlsym(lib, item.name);
        if (!address) return false;
        std::memcpy(item.slot, &address, sizeof address);
    }
    return true;
}

inline std::array<std::string, 5> parseXkbRulesNames(std::string_view raw) {
    std::array<std::string, 5> fields{};
    std::size_t index = 0;
    std::size_t pos = 0;
    while (pos < raw.size() && index < fields.size()) {
        const auto nul = raw.find('\0', pos);
        const auto end = nul == std::string_view::npos ? raw.size() : nul;
        fields[index++] = std::string(raw.substr(pos, end - pos));
        if (nul == std::string_view::npos) break;
        pos = nul + 1;
    }
    return fields;
}

inline Key keyFromXkbKeysym(std::uint32_t sym) noexcept {
    struct Range { std::uint32_t first, count; Key key; };
    static constexpr Range ranges[]{
        {0x30, 10, Key::Digit0}, {0x41, 26, Key::A}, {0x61, 26, Key::A},
        {0xffb0, 10, Key::Kp0}, {0xffbe, 12, Key::F1},
    };
    for (auto r : ranges) {
        if (sym - r.first < r.count) return Key(std::uint32_t(r.key) + (sym - r.first));
    }
    struct Entry { std::uint32_t sym; Key key; };
    static constexpr Entry specials[]{
        {0x20, Key::Space}, {0x27, Key::Apostrophe}, {0x2c, Key::Comma},
        {0x2d, Key::Minus}, {0x2e, Key::Period}, {0x2f, Key::Slash},
        {0x3b, Key::Semicolon}, {0x3d, Key::Equal}, {0x5b, Key::LeftBracket},
        {0x5c, Key::Backslash}, {0x5d, Key::RightBracket}, {0x60, Key::Grave},
        {0xfe03, Key::RightAlt}, {0xfe20, Key::Tab}, {0xff08, Key::Backspace},
        {0xff09, Key::Tab}, {0xff0d, Key::Return}, {0xff13, Key::Pause},
        {0xff14, Key::ScrollLock}, {0xff15, Key::PrintScreen}, {0xff1b, Key::Escape},
        {0xff50, Key::Home}, {0xff51, Key::Left}, {0xff52, Key::Up},
        {0xff53, Key::Right}, {0xff54, Key::Down}, {0xff55, Key::PageUp},
        {0xff56, Key::PageDown}, {0xff57, Key::End}, {0xff61, Key::PrintScreen},
        {0xff63, Key::Insert}, {0xff67, Key::Menu}, {0xff7f, Key::NumLock},
        {0xff8d, Key::Return}, {0xff95, Key::Home}, {0xff96, Key::Left},
        {0xff97, Key::Up}, {0xff98, Key::Right}, {0xff99, Key::Down},
        {0xff9a, Key::PageUp}, {0xff9b, Key::PageDown}, {0xff9c, Key::End},
        {0xff9d, Key::Kp5}, {0xff9e, Key::Insert}, {0xff9f, Key::Delete},
        {0xffaa, Key::KpMultiply}, {0xffab, Key::KpAdd}, {0xffac, Key::KpDecimal},
        {0xffad, Key::KpSubtract}, {0xffae, Key::KpDecimal}, {0xffaf, Key::KpDivide},
        {0xffe1, Key::LeftShift}, {0xffe2, Key::RightShift}, {0xffe3, Key::LeftCtrl},
        {0xffe4, Key::RightCtrl}, {0xffe5, Key::CapsLock}, {0xffe9, Key::LeftAlt},
        {0xffea, Key::RightAlt}, {0xffeb, Key::LeftSuper}, {0xffec, Key::RightSuper},
        {0xffff, Key::Delete},
        {0x1008ff11, Key::VolumeDown}, {0x1008ff12, Key::VolumeMute},
        {0x1008ff13, Key::VolumeUp}, {0x1008ff14, Key::MediaPlayPause},
        {0x1008ff15, Key::MediaStop}, {0x1008ff16, Key::MediaPrev},
        {0x1008ff17, Key::MediaNext}, {0x1008ff31, Key::MediaPlayPause},
    };
    static_assert(std::ranges::is_sorted(specials, {}, &Entry::sym));
    auto it = std::ranges::lower_bound(specials, sym, {}, &Entry::sym);
    return it != std::end(specials) && it->sym == sym ? it->key : Key::Unknown;
}

class XkbHelper {
public:
    using U = std::uint32_t;

    struct RuleNames {
        const char* rules;
        const char* model;
        const char* layout;
        const char* variant;
        const char* options;
    };

    std::uint8_t mods{};

    ~XkbHelper() {
        releaseCompose();
        if (state_) freeState_(state_);
        if (context_) freeContext_(context_);
        if (lib_) dlclose(lib_);
    }

    bool hasState() const noexcept { return state_ != nullptr; }

    void keymap(int fd, U length) {
        clearState();
        if (!length || length > 16u * 1024u * 1024u || !init()) return;
        struct stat status{};
        if (fstat(fd, &status) != 0 || status.st_size < off_t(length)) return;
        void* data = mmap(nullptr, length, PROT_READ, MAP_PRIVATE, fd, 0);
        if (data == MAP_FAILED) return;
        const auto* text = static_cast<const char*>(data);
        void* map = text[length - 1] == 0 ? newMapFromString_(context_, text, 1, 0) : nullptr;
        munmap(data, length);
        installKeymap(map);
    }

    bool keymapFromNames(const char* rules, const char* model, const char* layout,
                         const char* variant, const char* options) {
        clearState();
        if (!init() || !newMapFromNames_) return false;
        const RuleNames names{
            nonEmpty(rules), nonEmpty(model), nonEmpty(layout),
            nonEmpty(variant), nonEmpty(options),
        };
        void* map = newMapFromNames_(context_, &names, 0);
        if (!map) return false;
        installKeymap(map);
        return state_ != nullptr;
    }

    void updateStateMask(U pressed, U latched, U locked,
                         U depressedGroup, U latchedGroup, U lockedGroup) {
        if (state_) {
            update_(state_, pressed, latched, locked, depressedGroup, latchedGroup, lockedGroup);
        }
        refreshMods(pressed | latched);
    }

    void modifiers(U pressed, U latched, U locked, U group) {
        updateStateMask(pressed, latched, locked, 0, 0, group);
    }

    void resetCompose() {
        if (composeState_ && composeReset_) composeReset_(composeState_);
    }

    static Key mapKeysym(U sym, Key fallback) noexcept {
        const Key mapped = keyFromXkbKeysym(sym);
        return mapped != Key::Unknown ? mapped : fallback;
    }

    KeyEvent key(U code, bool down) {
        auto e = evdevKey(code, down, mods);
        if (!state_) return e;
        const U keycode = code + 8u;
        e.keysym = keyOneSym_ ? keyOneSym_(state_, keycode) : 0;
        e.baseKeysym = lookupBaseKeysym(keycode);
        e.key = eventKey(e);
        if (!down) return e;
        if (mods & (ModCtrl | ModAlt | ModSuper)) {
            resetCompose();
            return e;
        }
        e.text = lookupText(keycode);
        return e;
    }

private:
    static Key eventKey(const KeyEvent& e) noexcept {
        // Preserve the legacy logical Return mapping in keyFromXkbKeysym.
        // NumLock changes the effective keypad symbol, unlike shifted letters.
        if (e.keysym == 0xff8d) return Key::KpEnter;
        if (e.keysym >= 0xff95 && e.keysym <= 0xffb9) return mapKeysym(e.keysym, e.key);
        return mapKeysym(e.baseKeysym, e.key);
    }

    static const char* nonEmpty(const char* value) noexcept {
        return (value && *value) ? value : nullptr;
    }

    static const char* detectLocale() noexcept {
        for (const char* env : {"LC_ALL", "LC_CTYPE", "LANG"}) {
            if (const char* val = std::getenv(env); val && *val) return val;
        }
        return "C";
    }

    static std::string filterPrintable(const char* bytes, int size, int capacity) {
        if (size <= 0 || size >= capacity) return {};
        const auto first = static_cast<std::uint8_t>(bytes[0]);
        if (first < 32 || first == 127) return {};
        return std::string(bytes, std::size_t(size));
    }

    void clearState() {
        if (state_) freeState_(std::exchange(state_, nullptr));
        resetCompose();
    }

    void installKeymap(void* map) {
        if (!map) return;
        state_ = newState_(map);
        freeMap_(map);
    }

    void refreshMods(U fallbackMask) {
        constexpr const char* names[] = {"Shift", "Control", "Mod1", "Mod4"};
        constexpr U bits[] = {1, 4, 8, 64};
        mods = 0;
        for (unsigned i = 0; i < 4; ++i) {
            const bool isOn = state_ ? (active_(state_, names[i], 8) > 0)
                                     : ((fallbackMask & bits[i]) != 0);
            if (isOn) mods |= static_cast<std::uint8_t>(1u << i);
        }
    }

    void releaseCompose() {
        if (composeState_ && freeComposeState_) freeComposeState_(std::exchange(composeState_, nullptr));
        if (composeTable_ && freeComposeTable_) freeComposeTable_(std::exchange(composeTable_, nullptr));
    }

    void initKeysymLookup() {
        (void)loadDlSymbols(lib_, {
            {"xkb_state_key_get_one_sym", &keyOneSym_},
        });
        (void)loadDlSymbols(lib_, {
            {"xkb_state_get_keymap", &getKeymap_},
            {"xkb_state_key_get_layout", &keyLayout_},
            {"xkb_keymap_key_get_syms_by_level", &symsByLevel_},
        });
    }

    void initCompose() {
        if (!keyOneSym_) return;
        if (!loadDlSymbols(lib_, {
                {"xkb_compose_table_new_from_locale", &newComposeTable_},
                {"xkb_compose_table_unref", &freeComposeTable_},
                {"xkb_compose_state_new", &newComposeState_},
                {"xkb_compose_state_unref", &freeComposeState_},
                {"xkb_compose_state_feed", &composeFeed_},
                {"xkb_compose_state_get_status", &composeStatus_},
                {"xkb_compose_state_get_utf8", &composeUtf8_},
                {"xkb_compose_state_reset", &composeReset_},
            })) {
            return;
        }
        composeTable_ = newComposeTable_(context_, detectLocale(), 0);
        if (composeTable_) composeState_ = newComposeState_(composeTable_, 0);
    }

    bool init() {
        if (lib_) return context_ != nullptr;
        lib_ = dlopen("libxkbcommon.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!loadDlSymbols(lib_, {
                {"xkb_context_new", &newContext_},
                {"xkb_context_unref", &freeContext_},
                {"xkb_keymap_new_from_string", &newMapFromString_},
                {"xkb_keymap_new_from_names", &newMapFromNames_},
                {"xkb_keymap_unref", &freeMap_},
                {"xkb_state_new", &newState_},
                {"xkb_state_unref", &freeState_},
                {"xkb_state_update_mask", &update_},
                {"xkb_state_mod_name_is_active", &active_},
                {"xkb_state_key_get_utf8", &utf8_},
            })) {
            return false;
        }
        context_ = newContext_(0);
        if (context_) {
            initKeysymLookup();
            initCompose();
        }
        return context_ != nullptr;
    }

    bool hasLevelLookup() const noexcept {
        return state_ && getKeymap_ && keyLayout_ && symsByLevel_;
    }

    U lookupLevelZeroSym(U keycode) const noexcept {
        if (!hasLevelLookup()) return 0u;
        void* map = getKeymap_(state_);
        const U layout = keyLayout_(state_, keycode);
        if (!map || layout == 0xFFFFFFFFu) return 0u;
        const U* syms = nullptr;
        const int count = symsByLevel_(map, keycode, layout, 0u, &syms);
        return (count == 1 && syms) ? syms[0] : 0u;
    }

    U lookupBaseKeysym(U keycode) const noexcept {
        if (!state_) return 0u;
        if (const U sym = lookupLevelZeroSym(keycode); sym != 0u) return sym;
        return keyOneSym_ ? keyOneSym_(state_, keycode) : 0u;
    }

    std::string lookupText(U keycode) {
        if (composeState_) {
            const U sym = keyOneSym_(state_, keycode);
            composeFeed_(composeState_, sym);
            const int status = composeStatus_(composeState_);
            if (status == 1) return {};
            if (status == 2) {
                char bytes[64]{};
                const int size = composeUtf8_(composeState_, bytes, sizeof bytes);
                composeReset_(composeState_);
                return filterPrintable(bytes, size, int(sizeof bytes));
            }
            if (status == 3) {
                composeReset_(composeState_);
                return {};
            }
        }
        char bytes[64]{};
        const int size = utf8_(state_, keycode, bytes, sizeof bytes);
        return filterPrintable(bytes, size, int(sizeof bytes));
    }

    void* lib_{};
    void* context_{};
    void* state_{};
    void* composeTable_{};
    void* composeState_{};
    void* (*newContext_)(int){};
    void (*freeContext_)(void*){};
    void* (*newMapFromString_)(void*, const char*, int, int){};
    void* (*newMapFromNames_)(void*, const RuleNames*, int){};
    void (*freeMap_)(void*){};
    void* (*newState_)(void*){};
    void (*freeState_)(void*){};
    int (*update_)(void*, U, U, U, U, U, U){};
    int (*active_)(void*, const char*, int){};
    int (*utf8_)(void*, U, char*, std::size_t){};
    U (*keyOneSym_)(void*, U){};
    void* (*getKeymap_)(void*){};
    U (*keyLayout_)(void*, U){};
    int (*symsByLevel_)(void*, U, U, U, const U**){};
    void* (*newComposeTable_)(void*, const char*, int){};
    void (*freeComposeTable_)(void*){};
    void* (*newComposeState_)(void*, int){};
    void (*freeComposeState_)(void*){};
    int (*composeFeed_)(void*, U){};
    int (*composeStatus_)(void*){};
    int (*composeUtf8_)(void*, char*, std::size_t){};
    void (*composeReset_)(void*){};
};

} // namespace detail
} // namespace nuski::window
