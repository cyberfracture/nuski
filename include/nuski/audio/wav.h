// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace nuski::audio {

inline constexpr std::uint32_t kDefaultSampleRate = 48000u;
inline constexpr std::uint16_t kDefaultChannels = 2u;

// Normalized interleaved stereo float32 audio clip in [-1.0f, 1.0f] at 48 kHz.
struct AudioClip {
    std::uint32_t sampleRate{kDefaultSampleRate};
    std::uint16_t channels{kDefaultChannels};
    std::vector<float> samples;

    [[nodiscard]] std::size_t frameCount() const noexcept {
        return channels == 0u ? 0u : samples.size() / channels;
    }

    [[nodiscard]] bool empty() const noexcept {
        return samples.empty() || channels == 0u;
    }
};

// Decodes RIFF/WAVE bytes (PCM 8/16/24/32-bit or IEEE float32, mono or stereo)
// and normalizes to interleaved stereo float32 [-1.0f, 1.0f] at 48000 Hz.
[[nodiscard]] std::optional<AudioClip> decodeWav(std::span<const std::uint8_t> bytes);

// Loads and decodes a RIFF/WAVE file from disk.
[[nodiscard]] std::optional<AudioClip> loadWavFile(const std::filesystem::path& path);

} // namespace nuski::audio
