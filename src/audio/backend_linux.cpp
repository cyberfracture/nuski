// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#if defined(__unix__) && !defined(__APPLE__)
#include "linux_abi.h"

#include <nuski/audio/engine.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <memory>
#include <thread>
#include <vector>

namespace nuski::audio::detail {
namespace {

template <class Fn>
bool loadSymbol(void* library, const char* name, Fn& out) noexcept {
    static_assert(sizeof(Fn) == sizeof(void*));
    void* symbol = dlsym(library, name);
    if (symbol == nullptr) {
        return false;
    }
    std::memcpy(&out, &symbol, sizeof(Fn));
    return true;
}

bool loadPulseApi(void* library, linux_abi::PulseSimpleApi& api) noexcept {
    return loadSymbol(library, "pa_simple_new", api.simpleNew) &&
           loadSymbol(library, "pa_simple_write", api.simpleWrite) &&
           loadSymbol(library, "pa_simple_flush", api.simpleFlush) &&
           loadSymbol(library, "pa_simple_free", api.simpleFree);
}

bool loadAlsaApi(void* library, linux_abi::AlsaApi& api) noexcept {
    return loadSymbol(library, "snd_pcm_open", api.pcmOpen) &&
           loadSymbol(library, "snd_pcm_close", api.pcmClose) &&
           loadSymbol(library, "snd_pcm_set_params", api.pcmSetParams) &&
           loadSymbol(library, "snd_pcm_writei", api.pcmWritei) &&
           loadSymbol(library, "snd_pcm_recover", api.pcmRecover) &&
           loadSymbol(library, "snd_pcm_drop", api.pcmDrop);
}

void floatToInt16Stereo(const std::vector<float>& src, std::vector<std::int16_t>& dst) noexcept {
    for (std::size_t i = 0u; i < src.size(); ++i) {
        const float clamped = std::clamp(src[i], -1.0f, 1.0f);
        const long scaled = std::lround(static_cast<double>(clamped) * 32767.0);
        dst[i] = static_cast<std::int16_t>(std::clamp(scaled, -32768L, 32767L));
    }
}

class PulseSimpleOutput final : public AudioOutput {
public:
    PulseSimpleOutput(void* library, linux_abi::PulseSimpleApi api, linux_abi::PaSimple* stream) noexcept
        : library_(library), api_(api), stream_(stream) {}

    ~PulseSimpleOutput() override {
        stop();
        releaseResources();
    }

    AudioBackendKind kind() const noexcept override { return AudioBackendKind::PulseSimple; }

    bool start(AudioMixer& mixer, std::uint32_t bufferFrames) override {
        if (stream_ == nullptr) {
            return false;
        }
        mixer_ = &mixer;
        bufferFrames_ = bufferFrames;
        scratch_.assign(static_cast<std::size_t>(bufferFrames) * kDefaultChannels, 0.0f);
        running_.store(true, std::memory_order_release);
        worker_ = std::thread([this] { runLoop(); });
        return true;
    }

    void stop() noexcept override {
        running_.store(false, std::memory_order_release);
        if (worker_.joinable()) {
            worker_.join();
        }
        mixer_ = nullptr;
    }

private:
    void releaseResources() noexcept {
        if (stream_ != nullptr) {
            int err = 0;
            api_.simpleFlush(stream_, &err);
            api_.simpleFree(stream_);
            stream_ = nullptr;
        }
        if (library_ != nullptr) {
            dlclose(library_);
            library_ = nullptr;
        }
    }

    void runLoop() {
        const std::size_t chunkBytes = scratch_.size() * sizeof(float);
        while (running_.load(std::memory_order_acquire)) {
            mixer_->renderFrames(scratch_, bufferFrames_);
            int err = 0;
            if (api_.simpleWrite(stream_, scratch_.data(), chunkBytes, &err) < 0) {
                break;
            }
        }
    }

    void* library_{nullptr};
    linux_abi::PulseSimpleApi api_{};
    linux_abi::PaSimple* stream_{nullptr};
    AudioMixer* mixer_{nullptr};
    std::uint32_t bufferFrames_{512u};
    std::vector<float> scratch_;
    std::atomic<bool> running_{false};
    std::thread worker_;
};

class AlsaOutput final : public AudioOutput {
public:
    AlsaOutput(void* library, linux_abi::AlsaApi api, linux_abi::SndPcm* pcm) noexcept
        : library_(library), api_(api), pcm_(pcm) {}

    ~AlsaOutput() override {
        stop();
        releaseResources();
    }

    AudioBackendKind kind() const noexcept override { return AudioBackendKind::Alsa; }

    bool start(AudioMixer& mixer, std::uint32_t bufferFrames) override {
        if (pcm_ == nullptr) {
            return false;
        }
        mixer_ = &mixer;
        bufferFrames_ = bufferFrames;
        const std::size_t samples = static_cast<std::size_t>(bufferFrames) * kDefaultChannels;
        floatBuf_.assign(samples, 0.0f);
        pcmBuf_.assign(samples, 0);
        running_.store(true, std::memory_order_release);
        worker_ = std::thread([this] { runLoop(); });
        return true;
    }

    void stop() noexcept override {
        running_.store(false, std::memory_order_release);
        if (worker_.joinable()) {
            worker_.join();
        }
        mixer_ = nullptr;
    }

private:
    void releaseResources() noexcept {
        if (pcm_ != nullptr) {
            api_.pcmDrop(pcm_);
            api_.pcmClose(pcm_);
            pcm_ = nullptr;
        }
        if (library_ != nullptr) {
            dlclose(library_);
            library_ = nullptr;
        }
    }

    bool writeFrames(const std::int16_t* data, std::uint32_t totalFrames) noexcept {
        std::uint32_t written = 0u;
        while (written < totalFrames && running_.load(std::memory_order_acquire)) {
            const long rc = api_.pcmWritei(
                pcm_, data + static_cast<std::size_t>(written) * kDefaultChannels,
                static_cast<unsigned long>(totalFrames - written));
            if (rc > 0) {
                written += static_cast<std::uint32_t>(rc);
            } else if (api_.pcmRecover(pcm_, static_cast<int>(rc), 1) < 0) {
                return false;
            }
        }
        return true;
    }

    void runLoop() {
        while (running_.load(std::memory_order_acquire)) {
            mixer_->renderFrames(floatBuf_, bufferFrames_);
            floatToInt16Stereo(floatBuf_, pcmBuf_);
            if (!writeFrames(pcmBuf_.data(), bufferFrames_)) {
                break;
            }
        }
    }

    void* library_{nullptr};
    linux_abi::AlsaApi api_{};
    linux_abi::SndPcm* pcm_{nullptr};
    AudioMixer* mixer_{nullptr};
    std::uint32_t bufferFrames_{512u};
    std::vector<float> floatBuf_;
    std::vector<std::int16_t> pcmBuf_;
    std::atomic<bool> running_{false};
    std::thread worker_;
};

std::unique_ptr<AudioOutput> tryOpenPulseSimple(const AudioEngineOptions& options) {
    void* lib = dlopen("libpulse-simple.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (lib == nullptr) {
        return nullptr;
    }
    linux_abi::PulseSimpleApi api{};
    if (!loadPulseApi(lib, api)) {
        dlclose(lib);
        return nullptr;
    }
    const linux_abi::PaSampleSpec spec{
        linux_abi::kPaSampleFloat32Ne,
        kDefaultSampleRate,
        static_cast<std::uint8_t>(kDefaultChannels),
    };
    const std::uint32_t targetBytes =
        options.bufferFrames * kDefaultChannels * static_cast<std::uint32_t>(sizeof(float)) * 2u;
    const linux_abi::PaBufferAttr attr{
        linux_abi::kPaInvalidAttr,
        targetBytes,
        linux_abi::kPaInvalidAttr,
        linux_abi::kPaInvalidAttr,
        linux_abi::kPaInvalidAttr,
    };
    int err = 0;
    linux_abi::PaSimple* stream = api.simpleNew(
        nullptr, options.appName.c_str(), linux_abi::kPaStreamPlayback, nullptr,
        options.streamName.c_str(), &spec, nullptr, &attr, &err);
    if (stream == nullptr) {
        dlclose(lib);
        return nullptr;
    }
    return std::make_unique<PulseSimpleOutput>(lib, api, stream);
}

std::unique_ptr<AudioOutput> tryOpenAlsa(const AudioEngineOptions& options) {
    void* lib = dlopen("libasound.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (lib == nullptr) {
        return nullptr;
    }
    linux_abi::AlsaApi api{};
    if (!loadAlsaApi(lib, api)) {
        dlclose(lib);
        return nullptr;
    }
    linux_abi::SndPcm* pcm = nullptr;
    if (api.pcmOpen(&pcm, "default", linux_abi::kSndPcmStreamPlayback, 0) < 0 || pcm == nullptr) {
        dlclose(lib);
        return nullptr;
    }
    const auto latencyUs = static_cast<unsigned int>(
        std::max<std::uint64_t>(20000ULL,
            (static_cast<std::uint64_t>(options.bufferFrames) * 3ULL * 1000000ULL) / kDefaultSampleRate));
    if (api.pcmSetParams(pcm, linux_abi::kSndPcmFormatS16Ne, linux_abi::kSndPcmAccessRwInterleaved,
                         kDefaultChannels, kDefaultSampleRate, 1, latencyUs) < 0) {
        api.pcmClose(pcm);
        dlclose(lib);
        return nullptr;
    }
    return std::make_unique<AlsaOutput>(lib, api, pcm);
}

} // namespace

std::unique_ptr<AudioOutput> createPlatformOutput(const AudioEngineOptions& options) {
    if (options.preferredBackend == AudioBackendKind::PulseSimple) {
        return tryOpenPulseSimple(options);
    }
    if (options.preferredBackend == AudioBackendKind::Alsa) {
        return tryOpenAlsa(options);
    }
    if (options.preferredBackend != AudioBackendKind::Auto) {
        return nullptr;
    }
    if (auto pulse = tryOpenPulseSimple(options)) {
        return pulse;
    }
    return tryOpenAlsa(options);
}

} // namespace nuski::audio::detail
#endif
