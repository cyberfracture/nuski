// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/audio/mixer.h>
#include <nuski/audio/wav.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace nuski::audio {

enum class AudioBackendKind : std::uint8_t {
    Auto = 0,
    Null = 1,
    PulseSimple = 2,
    Alsa = 3,
    Win32 = 4,
    CoreAudio = 5,
};

struct AudioEngineOptions {
    AudioBackendKind preferredBackend{AudioBackendKind::Auto};
    std::uint32_t bufferFrames{512u};
    std::string appName{"Nuski"};
    std::string streamName{"Audio"};
    bool autoStart{true};
};

namespace detail {

class AudioOutput {
public:
    virtual ~AudioOutput() = default;
    [[nodiscard]] virtual AudioBackendKind kind() const noexcept = 0;
    virtual bool start(AudioMixer& mixer, std::uint32_t bufferFrames) = 0;
    virtual void stop() noexcept = 0;
};

std::unique_ptr<AudioOutput> createPlatformOutput(const AudioEngineOptions& options);

} // namespace detail

// High-level audio playback engine owning an AudioMixer and platform audio sink.
// Respects NUSKI_AUDIO_BACKEND=null and SDL_AUDIO_DRIVER=dummy for silent offscreen execution.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4324)
#endif
class AudioEngine {
public:
    explicit AudioEngine(AudioEngineOptions options = {});
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool start();
    void stop() noexcept;

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] AudioBackendKind activeBackend() const noexcept;
    [[nodiscard]] std::uint32_t sampleRate() const noexcept { return kDefaultSampleRate; }
    [[nodiscard]] std::uint16_t channels() const noexcept { return kDefaultChannels; }

    [[nodiscard]] AudioMixer& mixer() noexcept { return mixer_; }
    [[nodiscard]] const AudioMixer& mixer() const noexcept { return mixer_; }

    [[nodiscard]] ClipId registerClip(AudioClip clip);
    [[nodiscard]] ClipId loadClip(const std::filesystem::path& wavPath);
    VoiceId play(ClipId clip, const PlayOptions& options = {}) noexcept;
    bool stopVoice(VoiceId voice) noexcept;
    bool stopBus(AudioBus bus) noexcept;
    bool stopAll() noexcept;
    bool setBusGain(AudioBus bus, float gain) noexcept;
    bool setBusMuted(AudioBus bus, bool muted) noexcept;
    bool setVoiceGain(VoiceId voice, float gain) noexcept;
    bool setVoicePan(VoiceId voice, float pan) noexcept;
    bool setVoicePitch(VoiceId voice, float pitch) noexcept;
    [[nodiscard]] std::uint32_t activeVoiceCount() const noexcept;

private:
    AudioEngineOptions options_{};
    AudioMixer mixer_{};
    std::unique_ptr<detail::AudioOutput> output_;
    std::atomic<bool> running_{false};
    std::atomic<AudioBackendKind> activeBackend_{AudioBackendKind::Null};
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

} // namespace nuski::audio
