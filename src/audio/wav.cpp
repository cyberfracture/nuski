// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/audio/wav.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

namespace nuski::audio {
namespace {

constexpr std::uint16_t kWavFormatPcm = 1u;
constexpr std::uint16_t kWavFormatIeeeFloat = 3u;
constexpr std::uint16_t kWavFormatExtensible = 0xFFFEu;
constexpr std::uint32_t kMinSampleRate = 1000u;
constexpr std::uint32_t kMaxSampleRate = 384000u;
constexpr std::uint64_t kMaxAudioFrames = 48000ULL * 600ULL;
constexpr std::uintmax_t kMaxWavFileBytes = 256ULL * 1024ULL * 1024ULL;

constexpr std::array<std::uint8_t, 12> kWavGuidTail = {
    0x00u, 0x00u, 0x10u, 0x00u, 0x80u, 0x00u,
    0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u,
};

struct WavFormat {
    std::uint16_t format{0u};
    std::uint16_t channels{0u};
    std::uint32_t sampleRate{0u};
    std::uint16_t blockAlign{0u};
    std::uint16_t bitsPerSample{0u};
};

struct ParsedWav {
    WavFormat fmt{};
    bool hasFmt{false};
    bool hasData{false};
    std::size_t dataOffset{0u};
    std::size_t dataSize{0u};
};

std::uint16_t readU16Le(const std::uint8_t* ptr) noexcept {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(ptr[0]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(ptr[1]) << 8u));
}

std::uint32_t readU32Le(const std::uint8_t* ptr) noexcept {
    return static_cast<std::uint32_t>(ptr[0]) |
           (static_cast<std::uint32_t>(ptr[1]) << 8u) |
           (static_cast<std::uint32_t>(ptr[2]) << 16u) |
           (static_cast<std::uint32_t>(ptr[3]) << 24u);
}

bool matchFourCc(const std::uint8_t* ptr, const char (&tag)[5]) noexcept {
    return std::memcmp(ptr, tag, 4u) == 0;
}

bool resolveExtensibleFormat(std::span<const std::uint8_t> chunk, std::uint16_t& format) noexcept {
    if (chunk.size() < 40u) {
        return false;
    }
    if (std::memcmp(chunk.data() + 28u, kWavGuidTail.data(), kWavGuidTail.size()) != 0) {
        return false;
    }
    if (readU16Le(chunk.data() + 26u) != 0u) {
        return false;
    }
    format = readU16Le(chunk.data() + 24u);
    return true;
}

bool isSupportedBits(std::uint16_t format, std::uint16_t bits) noexcept {
    if (format == kWavFormatIeeeFloat) {
        return bits == 32u;
    }
    if (format != kWavFormatPcm) {
        return false;
    }
    return bits == 8u || bits == 16u || bits == 24u || bits == 32u;
}

bool validateFormat(const WavFormat& fmt) noexcept {
    if (fmt.channels != 1u && fmt.channels != 2u) {
        return false;
    }
    if (fmt.sampleRate < kMinSampleRate || fmt.sampleRate > kMaxSampleRate) {
        return false;
    }
    if (!isSupportedBits(fmt.format, fmt.bitsPerSample)) {
        return false;
    }
    const std::uint32_t expectedAlign =
        static_cast<std::uint32_t>(fmt.channels) * static_cast<std::uint32_t>(fmt.bitsPerSample / 8u);
    return fmt.blockAlign != 0u && fmt.blockAlign == expectedAlign;
}

bool parseFmtChunk(std::span<const std::uint8_t> chunk, WavFormat& out) noexcept {
    if (chunk.size() < 16u) {
        return false;
    }
    out.format = readU16Le(chunk.data());
    out.channels = readU16Le(chunk.data() + 2u);
    out.sampleRate = readU32Le(chunk.data() + 4u);
    out.blockAlign = readU16Le(chunk.data() + 12u);
    out.bitsPerSample = readU16Le(chunk.data() + 14u);
    if (out.format == kWavFormatExtensible && !resolveExtensibleFormat(chunk, out.format)) {
        return false;
    }
    return validateFormat(out);
}

bool handleChunk(const std::uint8_t* idPtr, std::span<const std::uint8_t> payload,
                 std::size_t payloadOffset, ParsedWav& parsed) noexcept {
    if (matchFourCc(idPtr, "fmt ")) {
        if (!parseFmtChunk(payload, parsed.fmt)) {
            return false;
        }
        parsed.hasFmt = true;
    } else if (matchFourCc(idPtr, "data")) {
        parsed.dataOffset = payloadOffset;
        parsed.dataSize = payload.size();
        parsed.hasData = true;
    }
    return true;
}

bool scanChunks(std::span<const std::uint8_t> bytes, std::size_t limit, ParsedWav& parsed) noexcept {
    std::size_t offset = 12u;
    while (offset < limit) {
        if (limit - offset < 8u) {
            return false;
        }
        const std::uint8_t* hdr = bytes.data() + offset;
        const std::uint32_t chunkSize = readU32Le(hdr + 4u);
        const std::size_t payloadOffset = offset + 8u;
        if (static_cast<std::size_t>(chunkSize) > limit - payloadOffset) {
            return false;
        }
        const auto payload = bytes.subspan(payloadOffset, chunkSize);
        if (!handleChunk(hdr, payload, payloadOffset, parsed)) {
            return false;
        }
        offset = payloadOffset + chunkSize;
        if ((chunkSize & 1u) != 0u && offset < limit) {
            ++offset;
        }
    }
    return parsed.hasFmt && parsed.hasData;
}

float decodePcm24(const std::uint8_t* ptr) noexcept {
    std::uint32_t bits = static_cast<std::uint32_t>(ptr[0]) |
                         (static_cast<std::uint32_t>(ptr[1]) << 8u) |
                         (static_cast<std::uint32_t>(ptr[2]) << 16u);
    if ((bits & 0x800000u) != 0u) {
        bits |= 0xFF000000u;
    }
    const auto signedVal = static_cast<std::int32_t>(bits);
    return static_cast<float>(signedVal) / 8388608.0f;
}

float decodePcm32(const std::uint8_t* ptr) noexcept {
    const auto signedVal = static_cast<std::int32_t>(readU32Le(ptr));
    return static_cast<float>(static_cast<double>(signedVal) / 2147483648.0);
}

float decodeFloat32(const std::uint8_t* ptr) noexcept {
    const float value = std::bit_cast<float>(readU32Le(ptr));
    return std::isfinite(value) ? value : 0.0f;
}

float decodeSample(const std::uint8_t* ptr, const WavFormat& fmt) noexcept {
    float raw = 0.0f;
    if (fmt.format == kWavFormatIeeeFloat) {
        raw = decodeFloat32(ptr);
    } else if (fmt.bitsPerSample == 8u) {
        raw = (static_cast<float>(ptr[0]) - 128.0f) / 128.0f;
    } else if (fmt.bitsPerSample == 16u) {
        const auto signedVal = static_cast<std::int16_t>(readU16Le(ptr));
        raw = static_cast<float>(signedVal) / 32768.0f;
    } else if (fmt.bitsPerSample == 24u) {
        raw = decodePcm24(ptr);
    } else {
        raw = decodePcm32(ptr);
    }
    return std::clamp(raw, -1.0f, 1.0f);
}

std::vector<float> decodeInterleavedStereo(std::span<const std::uint8_t> data,
                                           const WavFormat& fmt) {
    const std::size_t bytesPerSample = static_cast<std::size_t>(fmt.bitsPerSample / 8u);
    const std::size_t frameCount = data.size() / fmt.blockAlign;
    std::vector<float> stereo(frameCount * 2u);
    const std::uint8_t* ptr = data.data();
    for (std::size_t i = 0u; i < frameCount; ++i) {
        const float left = decodeSample(ptr, fmt);
        const float right = fmt.channels == 2u ? decodeSample(ptr + bytesPerSample, fmt) : left;
        stereo[i * 2u] = left;
        stereo[i * 2u + 1u] = right;
        ptr += fmt.blockAlign;
    }
    return stereo;
}

std::optional<std::vector<float>> resampleLinearStereo(const std::vector<float>& src,
                                                       std::uint32_t srcRate) {
    const std::size_t srcFrames = src.size() / 2u;
    if (srcFrames == 0u) {
        return std::vector<float>{};
    }
    const double scaled = static_cast<double>(srcFrames) *
                          static_cast<double>(kDefaultSampleRate) /
                          static_cast<double>(srcRate);
    const auto dstFrames = static_cast<std::uint64_t>(std::max<long long>(1LL, std::llround(scaled)));
    if (dstFrames > kMaxAudioFrames) {
        return std::nullopt;
    }
    std::vector<float> dst(static_cast<std::size_t>(dstFrames) * 2u);
    const double ratio = static_cast<double>(srcRate) / static_cast<double>(kDefaultSampleRate);
    const std::size_t lastIdx = srcFrames - 1u;
    for (std::size_t i = 0u; i < static_cast<std::size_t>(dstFrames); ++i) {
        const double srcPos = static_cast<double>(i) * ratio;
        const std::size_t idx0 = std::min(static_cast<std::size_t>(srcPos), lastIdx);
        const std::size_t idx1 = std::min(idx0 + 1u, lastIdx);
        const float frac = idx0 == lastIdx ? 0.0f : static_cast<float>(srcPos - static_cast<double>(idx0));
        const float l0 = src[idx0 * 2u];
        const float r0 = src[idx0 * 2u + 1u];
        dst[i * 2u] = std::clamp(l0 + (src[idx1 * 2u] - l0) * frac, -1.0f, 1.0f);
        dst[i * 2u + 1u] = std::clamp(r0 + (src[idx1 * 2u + 1u] - r0) * frac, -1.0f, 1.0f);
    }
    return dst;
}

std::optional<std::size_t> parseRiffLimit(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < 12u || !matchFourCc(bytes.data(), "RIFF") ||
        !matchFourCc(bytes.data() + 8u, "WAVE")) {
        return std::nullopt;
    }
    const std::uint32_t riffSize = readU32Le(bytes.data() + 4u);
    if (riffSize < 4u || static_cast<std::uint64_t>(riffSize) + 8ULL > bytes.size()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(riffSize) + 8u;
}

} // namespace

std::optional<AudioClip> decodeWav(std::span<const std::uint8_t> bytes) {
    const auto limit = parseRiffLimit(bytes);
    if (!limit) {
        return std::nullopt;
    }
    ParsedWav parsed{};
    if (!scanChunks(bytes, *limit, parsed) || (parsed.dataSize % parsed.fmt.blockAlign) != 0u) {
        return std::nullopt;
    }
    if ((parsed.dataSize / parsed.fmt.blockAlign) > kMaxAudioFrames) {
        return std::nullopt;
    }
    auto stereo = decodeInterleavedStereo(bytes.subspan(parsed.dataOffset, parsed.dataSize), parsed.fmt);
    if (parsed.fmt.sampleRate != kDefaultSampleRate) {
        auto resampled = resampleLinearStereo(stereo, parsed.fmt.sampleRate);
        if (!resampled) {
            return std::nullopt;
        }
        stereo = std::move(*resampled);
    }
    return AudioClip{kDefaultSampleRate, kDefaultChannels, std::move(stereo)};
}

std::optional<AudioClip> loadWavFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return std::nullopt;
    }
    const auto fileSize = std::filesystem::file_size(path, ec);
    if (ec || fileSize == 0u || fileSize > kMaxWavFileBytes) {
        return std::nullopt;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(fileSize));
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file || static_cast<std::size_t>(file.gcount()) != bytes.size()) {
        return std::nullopt;
    }
    return decodeWav(bytes);
}

} // namespace nuski::audio
