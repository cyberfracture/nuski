// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <nuski/audio/engine.h>

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

namespace nuski::audio::detail {
namespace {

constexpr std::size_t kWin32BufferCount = 3u;

void floatToInt16Stereo(const std::vector<float>& src, std::vector<std::int16_t>& dst) noexcept {
    for (std::size_t i = 0u; i < src.size(); ++i) {
        const float clamped = std::clamp(src[i], -1.0f, 1.0f);
        const long scaled = std::lround(static_cast<double>(clamped) * 32767.0);
        dst[i] = static_cast<std::int16_t>(std::clamp(scaled, -32768L, 32767L));
    }
}

class Win32AudioOutput final : public AudioOutput {
public:
    ~Win32AudioOutput() override { stop(); }

    AudioBackendKind kind() const noexcept override { return AudioBackendKind::Win32; }

    bool start(AudioMixer& mixer, std::uint32_t bufferFrames) override {
        stop();
        mixer_ = &mixer;
        bufferFrames_ = bufferFrames;
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (event_ == nullptr) {
            return false;
        }
        if (!openDevice() || !prepareBuffers()) {
            cleanupDevice();
            return false;
        }
        running_.store(true, std::memory_order_release);
        for (std::size_t i = 0u; i < kWin32BufferCount; ++i) {
            submitBuffer(i);
        }
        worker_ = std::thread([this] { runLoop(); });
        return true;
    }

    void stop() noexcept override {
        running_.store(false, std::memory_order_release);
        if (event_ != nullptr) {
            SetEvent(event_);
        }
        if (worker_.joinable()) {
            worker_.join();
        }
        cleanupDevice();
        mixer_ = nullptr;
    }

private:
    bool openDevice() noexcept {
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = kDefaultChannels;
        fmt.nSamplesPerSec = kDefaultSampleRate;
        fmt.wBitsPerSample = 16u;
        fmt.nBlockAlign = static_cast<WORD>(fmt.nChannels * (fmt.wBitsPerSample / 8u));
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        return waveOutOpen(&device_, WAVE_MAPPER, &fmt, reinterpret_cast<DWORD_PTR>(event_),
                           0u, CALLBACK_EVENT) == MMSYSERR_NOERROR;
    }

    bool prepareBuffers() {
        const std::size_t sampleCount = static_cast<std::size_t>(bufferFrames_) * kDefaultChannels;
        floatBuf_.assign(sampleCount, 0.0f);
        for (std::size_t i = 0u; i < kWin32BufferCount; ++i) {
            pcmBuffers_[i].assign(sampleCount, 0);
            headers_[i] = WAVEHDR{};
            headers_[i].lpData = reinterpret_cast<LPSTR>(pcmBuffers_[i].data());
            headers_[i].dwBufferLength = static_cast<DWORD>(sampleCount * sizeof(std::int16_t));
            if (waveOutPrepareHeader(device_, &headers_[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                return false;
            }
            prepared_[i] = true;
        }
        return true;
    }

    void submitBuffer(std::size_t index) noexcept {
        mixer_->renderFrames(floatBuf_, bufferFrames_);
        floatToInt16Stereo(floatBuf_, pcmBuffers_[index]);
        waveOutWrite(device_, &headers_[index], sizeof(WAVEHDR));
    }

    void runLoop() {
        while (running_.load(std::memory_order_acquire)) {
            WaitForSingleObject(event_, 50u);
            if (!running_.load(std::memory_order_acquire)) {
                break;
            }
            for (std::size_t i = 0u; i < kWin32BufferCount; ++i) {
                if ((headers_[i].dwFlags & WHDR_DONE) != 0u) {
                    submitBuffer(i);
                }
            }
        }
    }

    void cleanupDevice() noexcept {
        if (device_ != nullptr) {
            waveOutReset(device_);
            for (std::size_t i = 0u; i < kWin32BufferCount; ++i) {
                if (prepared_[i]) {
                    waveOutUnprepareHeader(device_, &headers_[i], sizeof(WAVEHDR));
                    prepared_[i] = false;
                }
            }
            waveOutClose(device_);
            device_ = nullptr;
        }
        if (event_ != nullptr) {
            CloseHandle(event_);
            event_ = nullptr;
        }
    }

    AudioMixer* mixer_{nullptr};
    std::uint32_t bufferFrames_{512u};
    HWAVEOUT device_{nullptr};
    HANDLE event_{nullptr};
    std::vector<float> floatBuf_;
    std::array<std::vector<std::int16_t>, kWin32BufferCount> pcmBuffers_{};
    std::array<WAVEHDR, kWin32BufferCount> headers_{};
    std::array<bool, kWin32BufferCount> prepared_{};
    std::atomic<bool> running_{false};
    std::thread worker_;
};

} // namespace

std::unique_ptr<AudioOutput> createPlatformOutput(const AudioEngineOptions& options) {
    if (options.preferredBackend != AudioBackendKind::Auto &&
        options.preferredBackend != AudioBackendKind::Win32) {
        return nullptr;
    }
    return std::make_unique<Win32AudioOutput>();
}

} // namespace nuski::audio::detail
#endif
