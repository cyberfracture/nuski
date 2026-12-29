// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/audio/engine.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nuski::audio {
namespace {

constexpr std::uint32_t kMinBufferFrames = 64u;
constexpr std::uint32_t kMaxBufferFrames = 4096u;

std::string readEnvLower(const char* name) {
    std::string result;
#if defined(_MSC_VER)
    char* raw = nullptr;
    std::size_t len = 0u;
    if (_dupenv_s(&raw, &len, name) == 0 && raw != nullptr) {
        result.assign(raw);
        std::free(raw);
    }
#else
    if (const char* raw = std::getenv(name); raw != nullptr) {
        result.assign(raw);
    }
#endif
    for (char& ch : result) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return result;
}

std::optional<AudioBackendKind> parseBackendName(const std::string& value) noexcept {
    if (value == "null" || value == "dummy" || value == "none") {
        return AudioBackendKind::Null;
    }
    if (value == "pulse" || value == "pulsesimple") {
        return AudioBackendKind::PulseSimple;
    }
    if (value == "alsa") {
        return AudioBackendKind::Alsa;
    }
    if (value == "win32") {
        return AudioBackendKind::Win32;
    }
    if (value == "coreaudio") {
        return AudioBackendKind::CoreAudio;
    }
    return std::nullopt;
}

AudioBackendKind resolveRequestedBackend(AudioBackendKind preferred) {
    const std::string envBackend = readEnvLower("NUSKI_AUDIO_BACKEND");
    if (auto parsed = parseBackendName(envBackend)) {
        return *parsed;
    }
    if (preferred == AudioBackendKind::Null) {
        return AudioBackendKind::Null;
    }
    if (readEnvLower("SDL_AUDIO_DRIVER") == "dummy") {
        return AudioBackendKind::Null;
    }
    return preferred;
}

class NullAudioOutput final : public detail::AudioOutput {
public:
    ~NullAudioOutput() override { stop(); }

    AudioBackendKind kind() const noexcept override { return AudioBackendKind::Null; }

    bool start(AudioMixer& mixer, std::uint32_t bufferFrames) override {
        stop();
        mixer_ = &mixer;
        bufferFrames_ = bufferFrames;
        scratch_.assign(static_cast<std::size_t>(bufferFrames) * kDefaultChannels, 0.0f);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopRequested_ = false;
        }
        worker_ = std::thread([this] { runLoop(); });
        return true;
    }

    void stop() noexcept override {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopRequested_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) {
            worker_.join();
        }
        mixer_ = nullptr;
    }

private:
    void runLoop() {
        const auto periodUs = std::chrono::microseconds(
            (static_cast<std::uint64_t>(bufferFrames_) * 1000000ULL) / kDefaultSampleRate);
        while (true) {
            mixer_->renderFrames(scratch_, bufferFrames_);
            std::unique_lock<std::mutex> lock(mutex_);
            if (cv_.wait_for(lock, periodUs, [this] { return stopRequested_; })) {
                break;
            }
        }
    }

    AudioMixer* mixer_{nullptr};
    std::uint32_t bufferFrames_{512u};
    std::vector<float> scratch_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stopRequested_{false};
    std::thread worker_;
};

} // namespace

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(__unix__)
namespace detail {
std::unique_ptr<AudioOutput> createPlatformOutput(const AudioEngineOptions&) {
    return nullptr;
}
} // namespace detail
#endif

AudioEngine::AudioEngine(AudioEngineOptions options) : options_(std::move(options)) {
    options_.bufferFrames = std::clamp(options_.bufferFrames, kMinBufferFrames, kMaxBufferFrames);
    if (options_.appName.empty()) {
        options_.appName = "Nuski";
    }
    if (options_.streamName.empty()) {
        options_.streamName = "Audio";
    }
    if (options_.autoStart) {
        (void)start();
    }
}

AudioEngine::~AudioEngine() {
    stop();
}

bool AudioEngine::start() {
    if (running_.load(std::memory_order_acquire)) {
        return true;
    }
    const AudioBackendKind resolved = resolveRequestedBackend(options_.preferredBackend);
    if (resolved != AudioBackendKind::Null) {
        AudioEngineOptions platformOpts = options_;
        platformOpts.preferredBackend = resolved;
        auto candidate = detail::createPlatformOutput(platformOpts);
        if (candidate && candidate->start(mixer_, options_.bufferFrames)) {
            activeBackend_.store(candidate->kind(), std::memory_order_release);
            output_ = std::move(candidate);
            running_.store(true, std::memory_order_release);
            return true;
        }
    }
    auto fallback = std::make_unique<NullAudioOutput>();
    if (!fallback->start(mixer_, options_.bufferFrames)) {
        return false;
    }
    activeBackend_.store(AudioBackendKind::Null, std::memory_order_release);
    output_ = std::move(fallback);
    running_.store(true, std::memory_order_release);
    return true;
}

void AudioEngine::stop() noexcept {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (output_) {
        output_->stop();
        output_.reset();
    }
    activeBackend_.store(AudioBackendKind::Null, std::memory_order_release);
}

bool AudioEngine::isRunning() const noexcept {
    return running_.load(std::memory_order_acquire);
}

AudioBackendKind AudioEngine::activeBackend() const noexcept {
    return activeBackend_.load(std::memory_order_acquire);
}

ClipId AudioEngine::registerClip(AudioClip clip) {
    return mixer_.registerClip(std::move(clip));
}

ClipId AudioEngine::loadClip(const std::filesystem::path& wavPath) {
    auto decoded = loadWavFile(wavPath);
    if (!decoded) {
        return kInvalidClipId;
    }
    return mixer_.registerClip(std::move(*decoded));
}

VoiceId AudioEngine::play(ClipId clip, const PlayOptions& options) noexcept {
    return mixer_.play(clip, options);
}

bool AudioEngine::stopVoice(VoiceId voice) noexcept {
    return mixer_.stopVoice(voice);
}

bool AudioEngine::stopBus(AudioBus bus) noexcept {
    return mixer_.stopBus(bus);
}

bool AudioEngine::stopAll() noexcept {
    return mixer_.stopAll();
}

bool AudioEngine::setBusGain(AudioBus bus, float gain) noexcept {
    return mixer_.setBusGain(bus, gain);
}

bool AudioEngine::setBusMuted(AudioBus bus, bool muted) noexcept {
    return mixer_.setBusMuted(bus, muted);
}

bool AudioEngine::setVoiceGain(VoiceId voice, float gain) noexcept {
    return mixer_.setVoiceGain(voice, gain);
}

bool AudioEngine::setVoicePan(VoiceId voice, float pan) noexcept {
    return mixer_.setVoicePan(voice, pan);
}

bool AudioEngine::setVoicePitch(VoiceId voice, float pitch) noexcept {
    return mixer_.setVoicePitch(voice, pitch);
}

std::uint32_t AudioEngine::activeVoiceCount() const noexcept {
    return mixer_.activeVoiceCount();
}

} // namespace nuski::audio
