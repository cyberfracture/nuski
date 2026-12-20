// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/store/store.h>
#include <array>

namespace nuski::store {

std::uint32_t crc32c(std::string_view bytes, std::uint32_t previous) noexcept {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> result{};
        for (std::uint32_t i = 0; i < result.size(); ++i) {
            auto c = i;
            for (int bit = 0; bit < 8; ++bit)
                c = (c >> 1) ^ ((c & 1) ? 0x82f63b78u : 0u);
            result[i] = c;
        }
        return result;
    }();
    auto c = ~previous;
    for (unsigned char b : bytes) c = table[(c ^ b) & 255] ^ (c >> 8);
    return ~c;
}

} // namespace nuski::store
