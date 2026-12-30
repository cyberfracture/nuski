// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/audio/wav.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace nuski::audio {

enum class AudioBus : std::uint8_t {
    Master = 0,
    Sfx = 1,
    Ui = 2,
    Ambience = 3,
};

inline constexpr std::size_t kAudioBusCount = 4u;
inline constexpr std::size_t kMaxVoices = 32u;
inline constexpr std::size_t kMaxClips = 256u;
inline constexpr std::size_t kCommandRingCapacity = 256u;
inline constexpr std::uint32_t kRampFrames = 64u;

using ClipId = std::uint32_t;
using VoiceId = std::uint32_t;

inline constexpr ClipId kInvalidClipId = 0u;
inline constexpr VoiceId kInvalidVoiceId = 0u;

struct PlayOptions {
    AudioBus bus{AudioBus::Sfx};
    float gain{1.0f};
    float pan{0.0f};
    float pitch{1.0f};
    bool loop{false};
    std::uint32_t startDelayFrames{0u};
    std::uint8_t priority{128u};
};

// Real-time-safe stereo audio mixer with 32 fixed voices, 4 buses, 256-slot
// immutable clip registry, and lock-free 256-entry SPSC command ring.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4324)
#endif
class AudioMixer {
public:
    AudioMixer() noexcept;
    ~AudioMixer() = default;

    AudioMixer(const AudioMixer&) = delete;
    AudioMixer& operator=(const AudioMixer&) = delete;

    // Control-thread API. Registered clips remain immutable until AudioMixer destruction.
    [[nodiscard]] ClipId registerClip(AudioClip clip);
    [[nodiscard]] bool hasClip(ClipId clip) const noexcept;
    [[nodiscard]] std::uint32_t clipCount() const noexcept;

    VoiceId play(ClipId clip, const PlayOptions& options = {}) noexcept;
    bool stopVoice(VoiceId voice) noexcept;
    bool stopBus(AudioBus bus) noexcept;
    bool stopAll() noexcept;

    bool setBusGain(AudioBus bus, float gain) noexcept;
    bool setBusMuted(AudioBus bus, bool muted) noexcept;
    bool setVoiceGain(VoiceId voice, float gain) noexcept;
    bool setVoicePan(VoiceId voice, float pan) noexcept;
    bool setVoicePitch(VoiceId voice, float pitch) noexcept;

    // Real-time audio-thread API: zero heap allocations, zero mutexes, zero syscalls.
    void renderFrames(std::span<float> interleavedStereo, std::uint32_t frameCount) noexcept;

    [[nodiscard]] std::uint32_t activeVoiceCount() const noexcept;
    [[nodiscard]] static float softLimit(float sample) noexcept;

private:
    enum class CommandType : std::uint8_t {
        Play = 0,
        StopVoice = 1,
        StopBus = 2,
        StopAll = 3,
        SetBusGain = 4,
        SetBusMute = 5,
        SetVoiceGain = 6,
        SetVoicePan = 7,
        SetVoicePitch = 8,
    };

    struct Command {
        CommandType type{CommandType::Play};
        AudioBus bus{AudioBus::Sfx};
        std::uint8_t priority{128u};
        bool flag{false};
        ClipId clipId{kInvalidClipId};
        VoiceId voiceId{kInvalidVoiceId};
        std::uint32_t delayFrames{0u};
        float gain{1.0f};
        float pan{0.0f};
        float pitch{1.0f};
    };

    struct LinearRamp {
        float current{1.0f};
        float start{1.0f};
        float target{1.0f};
        std::uint32_t remaining{0u};
        std::uint32_t total{kRampFrames};

        void setImmediate(float value) noexcept;
        void setTarget(float nextTarget, std::uint32_t frames) noexcept;
        float advance() noexcept;
    };

    struct BusState {
        LinearRamp gainRamp{};
        LinearRamp muteRamp{};
    };

    struct Voice {
        bool active{false};
        bool loop{false};
        bool stopping{false};
        AudioBus bus{AudioBus::Sfx};
        std::uint8_t priority{128u};
        VoiceId id{kInvalidVoiceId};
        std::uint64_t birthOrder{0u};
        const AudioClip* clip{nullptr};
        std::uint64_t phaseFp{0u};
        std::uint64_t phaseStepFp{1ULL << 32};
        std::uint32_t delayFrames{0u};
        LinearRamp gainRamp{};
        float panGainL{0.70710678f};
        float panGainR{0.70710678f};
    };

    struct ClipSlot {
        std::unique_ptr<AudioClip> storage;
        std::atomic<const AudioClip*> published{nullptr};
    };

    struct alignas(64) CommandRing {
        std::array<Command, kCommandRingCapacity> slots{};
        alignas(64) std::atomic<std::uint32_t> writeIdx{0u};
        alignas(64) std::atomic<std::uint32_t> readIdx{0u};
    };

    bool pushCommand(const Command& cmd) noexcept;
    bool popCommand(Command& out) noexcept;
    void drainCommands() noexcept;
    void applyCommand(const Command& cmd) noexcept;
    void handlePlay(const Command& cmd) noexcept;
    void handleStopVoice(VoiceId voice) noexcept;
    void handleStopBus(AudioBus bus) noexcept;
    void handleStopAll() noexcept;
    void handleVoiceParam(const Command& cmd) noexcept;
    Voice* acquireVoiceSlot(std::uint8_t incomingPriority) noexcept;
    void stepVoice(Voice& voice, std::array<float, kAudioBusCount>& busL,
                   std::array<float, kAudioBusCount>& busR) noexcept;

    std::array<ClipSlot, kMaxClips> clips_{};
    std::atomic<std::uint32_t> nextClipSlot_{0u};
    std::atomic<std::uint32_t> nextVoiceId_{1u};
    std::atomic<std::uint32_t> activeVoices_{0u};

    CommandRing ring_{};
    std::array<BusState, kAudioBusCount> buses_{};
    std::array<Voice, kMaxVoices> voices_{};
    std::uint64_t nextBirthOrder_{1u};
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

} // namespace nuski::audio
