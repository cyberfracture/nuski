// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifdef __APPLE__
#include <nuski/audio/engine.h>

#import <AudioToolbox/AudioToolbox.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>

namespace nuski::audio::detail {
namespace {

constexpr std::size_t kCoreAudioBufferCount = 3u;

class CoreAudioOutput final : public AudioOutput {
public:
    ~CoreAudioOutput() override { stop(); }

    AudioBackendKind kind() const noexcept override { return AudioBackendKind::CoreAudio; }

    bool start(AudioMixer& mixer, std::uint32_t bufferFrames) override {
        stop();
        mixer_ = &mixer;
        bufferFrames_ = bufferFrames;
        if (!createQueue() || !primeBuffers()) {
            disposeQueue();
            return false;
        }
        running_.store(true, std::memory_order_release);
        if (AudioQueueStart(queue_, nullptr) != noErr) {
            running_.store(false, std::memory_order_release);
            disposeQueue();
            return false;
        }
        return true;
    }

    void stop() noexcept override {
        running_.store(false, std::memory_order_release);
        if (queue_ != nullptr) {
            AudioQueueStop(queue_, true);
            disposeQueue();
        }
        mixer_ = nullptr;
    }

private:
    static void audioQueueCallback(void* userData, AudioQueueRef queue,
                                   AudioQueueBufferRef buffer) noexcept {
        auto* self = static_cast<CoreAudioOutput*>(userData);
        if (self == nullptr || !self->running_.load(std::memory_order_acquire)) {
            return;
        }
        self->fillAndEnqueue(queue, buffer);
    }

    bool createQueue() noexcept {
        AudioStreamBasicDescription desc{};
        desc.mSampleRate = static_cast<Float64>(kDefaultSampleRate);
        desc.mFormatID = kAudioFormatLinearPCM;
        desc.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        desc.mFramesPerPacket = 1u;
        desc.mChannelsPerFrame = kDefaultChannels;
        desc.mBitsPerChannel = 32u;
        desc.mBytesPerFrame = kDefaultChannels * static_cast<UInt32>(sizeof(float));
        desc.mBytesPerPacket = desc.mBytesPerFrame;
        return AudioQueueNewOutput(&desc, &CoreAudioOutput::audioQueueCallback, this,
                                   nullptr, nullptr, 0u, &queue_) == noErr;
    }

    bool primeBuffers() noexcept {
        const UInt32 byteSize =
            bufferFrames_ * kDefaultChannels * static_cast<UInt32>(sizeof(float));
        for (std::size_t i = 0u; i < kCoreAudioBufferCount; ++i) {
            if (AudioQueueAllocateBuffer(queue_, byteSize, &buffers_[i]) != noErr) {
                return false;
            }
            fillAndEnqueue(queue_, buffers_[i]);
        }
        return true;
    }

    void fillAndEnqueue(AudioQueueRef queue, AudioQueueBufferRef buffer) noexcept {
        const std::size_t sampleCount = static_cast<std::size_t>(bufferFrames_) * kDefaultChannels;
        auto* samples = static_cast<float*>(buffer->mAudioData);
        mixer_->renderFrames(std::span<float>(samples, sampleCount), bufferFrames_);
        buffer->mAudioDataByteSize = static_cast<UInt32>(sampleCount * sizeof(float));
        AudioQueueEnqueueBuffer(queue, buffer, 0u, nullptr);
    }

    void disposeQueue() noexcept {
        if (queue_ != nullptr) {
            AudioQueueDispose(queue_, true);
            queue_ = nullptr;
            buffers_.fill(nullptr);
        }
    }

    AudioMixer* mixer_{nullptr};
    std::uint32_t bufferFrames_{512u};
    AudioQueueRef queue_{nullptr};
    std::array<AudioQueueBufferRef, kCoreAudioBufferCount> buffers_{};
    std::atomic<bool> running_{false};
};

} // namespace

std::unique_ptr<AudioOutput> createPlatformOutput(const AudioEngineOptions& options) {
    if (options.preferredBackend != AudioBackendKind::Auto &&
        options.preferredBackend != AudioBackendKind::CoreAudio) {
        return nullptr;
    }
    return std::make_unique<CoreAudioOutput>();
}

} // namespace nuski::audio::detail
#endif
