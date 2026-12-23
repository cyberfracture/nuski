// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/window/input.h>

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
    if (sym - 0x0061u < 26u) return static_cast<Key>(std::uint32_t(Key::A) + (sym - 0x0061u));
    if (sym - 0x0041u < 26u) return static_cast<Key>(std::uint32_t(Key::A) + (sym - 0x0041u));
    if (sym - 0x0030u < 10u) return static_cast<Key>(std::uint32_t(Key::Digit0) + (sym - 0x0030u));
    if (sym - 0xFFB0u < 10u) return static_cast<Key>(std::uint32_t(Key::Digit0) + (sym - 0xFFB0u));
    if (sym - 0xFFBEu < 12u) return static_cast<Key>(std::uint32_t(Key::F1) + (sym - 0xFFBEu));
    struct Entry {
        std::uint32_t sym;
        Key key;
    };
    static constexpr Entry kSpecials[] = {
        {0x0020u, Key::Space},
        {0xFF08u, Key::Backspace},
        {0xFF09u, Key::Tab},
        {0xFE20u, Key::Tab},
        {0xFF0Du, Key::Return},
        {0xFF8Du, Key::Return},
        {0xFF1Bu, Key::Escape},
        {0xFF50u, Key::Home},
        {0xFF51u, Key::Left},
        {0xFF52u, Key::Up},
        {0xFF53u, Key::Right},
        {0xFF54u, Key::Down},
        {0xFF55u, Key::PageUp},
        {0xFF56u, Key::PageDown},
        {0xFF57u, Key::End},
        {0xFFFFu, Key::Delete},
        {0xFF95u, Key::Home},
        {0xFF96u, Key::Left},
        {0xFF97u, Key::Up},
        {0xFF98u, Key::Right},
        {0xFF99u, Key::Down},
        {0xFF9Au, Key::PageUp},
        {0xFF9Bu, Key::PageDown},
        {0xFF9Cu, Key::End},
        {0xFF9Fu, Key::Delete},
    };
    for (const auto& entry : kSpecials) {
        if (entry.sym == sym) return entry.key;
    }
    return Key::Unknown;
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
        e.key = mapKeysym(lookupBaseKeysym(keycode), e.key);
        if (!down) return e;
        if (mods & (ModCtrl | ModAlt | ModSuper)) {
            resetCompose();
            return e;
        }
        e.text = lookupText(keycode);
        return e;
    }

private:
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
