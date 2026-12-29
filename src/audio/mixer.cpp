// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/audio/mixer.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace nuski::audio {
namespace {

constexpr double kQuarterPi = 0.78539816339744830962;
constexpr double kFpScale = 4294967296.0;
constexpr double kInvFpScale = 1.0 / 4294967296.0;
constexpr float kMinPitch = 0.0625f;
constexpr float kMaxPitch = 16.0f;
constexpr float kMaxGain = 8.0f;
constexpr float kLimiterThreshold = 0.85f;
constexpr float kLimiterHeadroom = 0.15f;

float sanitizeGain(float gain) noexcept {
    if (!std::isfinite(gain)) {
        return 0.0f;
    }
    return std::clamp(gain, 0.0f, kMaxGain);
}

float sanitizePan(float pan) noexcept {
    if (!std::isfinite(pan)) {
        return 0.0f;
    }
    return std::clamp(pan, -1.0f, 1.0f);
}

float sanitizePitch(float pitch) noexcept {
    if (!std::isfinite(pitch)) {
        return 1.0f;
    }
    return std::clamp(pitch, kMinPitch, kMaxPitch);
}

std::uint64_t pitchToPhaseStep(float pitch) noexcept {
    const double scaled = static_cast<double>(sanitizePitch(pitch)) * kFpScale;
    const auto step = static_cast<std::uint64_t>(std::llround(scaled));
    return step == 0u ? 1u : step;
}

void computeEqualPowerPan(float pan, float& gainL, float& gainR) noexcept {
    const float clamped = sanitizePan(pan);
    const double angle = (static_cast<double>(clamped) + 1.0) * kQuarterPi;
    gainL = clamped >= 1.0f ? 0.0f : static_cast<float>(std::cos(angle));
    gainR = clamped <= -1.0f ? 0.0f : static_cast<float>(std::sin(angle));
}

std::size_t busIndex(AudioBus bus) noexcept {
    const auto raw = static_cast<std::size_t>(bus);
    return raw < kAudioBusCount ? raw : static_cast<std::size_t>(AudioBus::Sfx);
}

void sampleClipStereo(const AudioClip& clip, std::uint64_t phaseFp, bool loop,
                      float& outL, float& outR) noexcept {
    const std::size_t frames = clip.frameCount();
    const auto rawIdx = static_cast<std::size_t>(phaseFp >> 32u);
    const std::size_t idx0 = loop ? (rawIdx % frames) : std::min(rawIdx, frames - 1u);
    const std::size_t idx1 = loop ? ((idx0 + 1u) % frames) : std::min(idx0 + 1u, frames - 1u);
    const float frac = static_cast<float>(
        static_cast<double>(phaseFp & 0xFFFFFFFFULL) * kInvFpScale);
    const float l0 = clip.samples[idx0 * 2u];
    const float r0 = clip.samples[idx0 * 2u + 1u];
    outL = l0 + (clip.samples[idx1 * 2u] - l0) * frac;
    outR = r0 + (clip.samples[idx1 * 2u + 1u] - r0) * frac;
}

void advanceVoiceState(std::uint64_t& phaseFp, std::uint64_t phaseStepFp, std::size_t clipFrames,
                       bool loop, bool stopping, std::uint32_t rampRemaining,
                       bool& active) noexcept {
    phaseFp += phaseStepFp;
    const std::uint64_t limitFp = static_cast<std::uint64_t>(clipFrames) << 32u;
    if (phaseFp >= limitFp) {
        if (loop) {
            phaseFp %= limitFp;
        } else {
            active = false;
        }
    }
    if (stopping && rampRemaining == 0u) {
        active = false;
    }
}

} // namespace

void AudioMixer::LinearRamp::setImmediate(float value) noexcept {
    current = value;
    start = value;
    target = value;
    remaining = 0u;
    total = kRampFrames;
}

void AudioMixer::LinearRamp::setTarget(float nextTarget, std::uint32_t frames) noexcept {
    if (frames == 0u || current == nextTarget) {
        setImmediate(nextTarget);
        return;
    }
    start = current;
    target = nextTarget;
    remaining = frames;
    total = frames;
}

float AudioMixer::LinearRamp::advance() noexcept {
    if (remaining == 0u) {
        return current;
    }
    --remaining;
    if (remaining == 0u) {
        current = target;
        return current;
    }
    const float progress = static_cast<float>(total - remaining) / static_cast<float>(total);
    current = start + (target - start) * progress;
    return current;
}

AudioMixer::AudioMixer() noexcept {
    for (auto& bus : buses_) {
        bus.gainRamp.setImmediate(1.0f);
        bus.muteRamp.setImmediate(1.0f);
    }
}

float AudioMixer::softLimit(float sample) noexcept {
    if (!std::isfinite(sample)) {
        return std::isnan(sample) ? 0.0f : (sample > 0.0f ? 1.0f : -1.0f);
    }
    const float mag = std::fabs(sample);
    if (mag <= kLimiterThreshold) {
        return sample;
    }
    const float u = (mag - kLimiterThreshold) / kLimiterHeadroom;
    const float uSafe = u > 1.0e6f ? 1.0e6f : u;
    // C^2 rational Pade soft knee: g(u) = (u + u^2) / (1 + u + u^2) = 1 - 1 / (1 + u + u^2).
    const float denom = 1.0f + uSafe * (1.0f + uSafe);
    const float shaped = kLimiterThreshold + kLimiterHeadroom * (1.0f - (1.0f / denom));
    const float clamped = shaped > 1.0f ? 1.0f : shaped;
    return sample < 0.0f ? -clamped : clamped;
}

ClipId AudioMixer::registerClip(AudioClip clip) {
    if (clip.channels != kDefaultChannels || clip.samples.size() < 2u ||
        (clip.samples.size() & 1u) != 0u ||
        clip.frameCount() > std::numeric_limits<std::uint32_t>::max()) {
        return kInvalidClipId;
    }
    std::uint32_t slot = nextClipSlot_.load(std::memory_order_relaxed);
    while (slot < kMaxClips &&
           !nextClipSlot_.compare_exchange_weak(slot, slot + 1u, std::memory_order_acq_rel)) {
    }
    if (slot >= kMaxClips) {
        return kInvalidClipId;
    }
    clips_[slot].storage = std::make_unique<AudioClip>(std::move(clip));
    clips_[slot].published.store(clips_[slot].storage.get(), std::memory_order_release);
    return slot + 1u;
}

bool AudioMixer::hasClip(ClipId clip) const noexcept {
    if (clip == kInvalidClipId || clip > kMaxClips) {
        return false;
    }
    return clips_[clip - 1u].published.load(std::memory_order_acquire) != nullptr;
}

std::uint32_t AudioMixer::clipCount() const noexcept {
    const std::uint32_t count = nextClipSlot_.load(std::memory_order_acquire);
    return count > kMaxClips ? static_cast<std::uint32_t>(kMaxClips) : count;
}

bool AudioMixer::pushCommand(const Command& cmd) noexcept {
    const std::uint32_t write = ring_.writeIdx.load(std::memory_order_relaxed);
    const std::uint32_t read = ring_.readIdx.load(std::memory_order_acquire);
    if (write - read >= kCommandRingCapacity) {
        return false;
    }
    ring_.slots[write & (kCommandRingCapacity - 1u)] = cmd;
    ring_.writeIdx.store(write + 1u, std::memory_order_release);
    return true;
}

bool AudioMixer::popCommand(Command& out) noexcept {
    const std::uint32_t read = ring_.readIdx.load(std::memory_order_relaxed);
    const std::uint32_t write = ring_.writeIdx.load(std::memory_order_acquire);
    if (read == write) {
        return false;
    }
    out = ring_.slots[read & (kCommandRingCapacity - 1u)];
    ring_.readIdx.store(read + 1u, std::memory_order_release);
    return true;
}

VoiceId AudioMixer::play(ClipId clip, const PlayOptions& options) noexcept {
    if (!hasClip(clip)) {
        return kInvalidVoiceId;
    }
    VoiceId id = nextVoiceId_.fetch_add(1u, std::memory_order_relaxed);
    if (id == kInvalidVoiceId) {
        id = nextVoiceId_.fetch_add(1u, std::memory_order_relaxed);
    }
    Command cmd{};
    cmd.type = CommandType::Play;
    cmd.bus = options.bus;
    cmd.priority = options.priority;
    cmd.flag = options.loop;
    cmd.clipId = clip;
    cmd.voiceId = id;
    cmd.delayFrames = options.startDelayFrames;
    cmd.gain = sanitizeGain(options.gain);
    cmd.pan = sanitizePan(options.pan);
    cmd.pitch = sanitizePitch(options.pitch);
    return pushCommand(cmd) ? id : kInvalidVoiceId;
}

bool AudioMixer::stopVoice(VoiceId voice) noexcept {
    if (voice == kInvalidVoiceId) {
        return false;
    }
    Command cmd{};
    cmd.type = CommandType::StopVoice;
    cmd.voiceId = voice;
    return pushCommand(cmd);
}

bool AudioMixer::stopBus(AudioBus bus) noexcept {
    Command cmd{};
    cmd.type = CommandType::StopBus;
    cmd.bus = bus;
    return pushCommand(cmd);
}

bool AudioMixer::stopAll() noexcept {
    Command cmd{};
    cmd.type = CommandType::StopAll;
    return pushCommand(cmd);
}

bool AudioMixer::setBusGain(AudioBus bus, float gain) noexcept {
    Command cmd{};
    cmd.type = CommandType::SetBusGain;
    cmd.bus = bus;
    cmd.gain = sanitizeGain(gain);
    return pushCommand(cmd);
}

bool AudioMixer::setBusMuted(AudioBus bus, bool muted) noexcept {
    Command cmd{};
    cmd.type = CommandType::SetBusMute;
    cmd.bus = bus;
    cmd.flag = muted;
    return pushCommand(cmd);
}

bool AudioMixer::setVoiceGain(VoiceId voice, float gain) noexcept {
    if (voice == kInvalidVoiceId) {
        return false;
    }
    Command cmd{};
    cmd.type = CommandType::SetVoiceGain;
    cmd.voiceId = voice;
    cmd.gain = sanitizeGain(gain);
    return pushCommand(cmd);
}

bool AudioMixer::setVoicePan(VoiceId voice, float pan) noexcept {
    if (voice == kInvalidVoiceId) {
        return false;
    }
    Command cmd{};
    cmd.type = CommandType::SetVoicePan;
    cmd.voiceId = voice;
    cmd.pan = sanitizePan(pan);
    return pushCommand(cmd);
}

bool AudioMixer::setVoicePitch(VoiceId voice, float pitch) noexcept {
    if (voice == kInvalidVoiceId) {
        return false;
    }
    Command cmd{};
    cmd.type = CommandType::SetVoicePitch;
    cmd.voiceId = voice;
    cmd.pitch = sanitizePitch(pitch);
    return pushCommand(cmd);
}

AudioMixer::Voice* AudioMixer::acquireVoiceSlot(std::uint8_t incomingPriority) noexcept {
    Voice* victim = nullptr;
    for (auto& voice : voices_) {
        if (!voice.active) {
            return &voice;
        }
        const bool lowerPriority = victim == nullptr || voice.priority < victim->priority;
        const bool olderTie = victim != nullptr && voice.priority == victim->priority &&
                              voice.birthOrder < victim->birthOrder;
        if (lowerPriority || olderTie) {
            victim = &voice;
        }
    }
    if (victim != nullptr && victim->priority <= incomingPriority) {
        return victim;
    }
    return nullptr;
}

void AudioMixer::handlePlay(const Command& cmd) noexcept {
    if (cmd.clipId == kInvalidClipId || cmd.clipId > kMaxClips) {
        return;
    }
    const AudioClip* clip = clips_[cmd.clipId - 1u].published.load(std::memory_order_acquire);
    if (clip == nullptr || clip->frameCount() == 0u) {
        return;
    }
    Voice* slot = acquireVoiceSlot(cmd.priority);
    if (slot == nullptr) {
        return;
    }
    slot->active = true;
    slot->loop = cmd.flag;
    slot->stopping = false;
    slot->bus = cmd.bus;
    slot->priority = cmd.priority;
    slot->id = cmd.voiceId;
    slot->birthOrder = nextBirthOrder_++;
    slot->clip = clip;
    slot->phaseFp = 0u;
    slot->phaseStepFp = pitchToPhaseStep(cmd.pitch);
    slot->delayFrames = cmd.delayFrames;
    slot->gainRamp.setImmediate(cmd.gain);
    computeEqualPowerPan(cmd.pan, slot->panGainL, slot->panGainR);
}

void AudioMixer::handleStopVoice(VoiceId voiceId) noexcept {
    for (auto& voice : voices_) {
        if (!voice.active || voice.id != voiceId) {
            continue;
        }
        if (voice.delayFrames > 0u) {
            voice.active = false;
        } else {
            voice.stopping = true;
            voice.gainRamp.setTarget(0.0f, kRampFrames);
        }
        return;
    }
}

void AudioMixer::handleStopBus(AudioBus bus) noexcept {
    const std::size_t targetBus = busIndex(bus);
    for (auto& voice : voices_) {
        if (!voice.active || busIndex(voice.bus) != targetBus) {
            continue;
        }
        if (voice.delayFrames > 0u) {
            voice.active = false;
        } else {
            voice.stopping = true;
            voice.gainRamp.setTarget(0.0f, kRampFrames);
        }
    }
}

void AudioMixer::handleStopAll() noexcept {
    for (auto& voice : voices_) {
        if (!voice.active) {
            continue;
        }
        if (voice.delayFrames > 0u) {
            voice.active = false;
        } else {
            voice.stopping = true;
            voice.gainRamp.setTarget(0.0f, kRampFrames);
        }
    }
}

void AudioMixer::handleVoiceParam(const Command& cmd) noexcept {
    for (auto& voice : voices_) {
        if (!voice.active || voice.id != cmd.voiceId) {
            continue;
        }
        if (cmd.type == CommandType::SetVoiceGain && !voice.stopping) {
            voice.gainRamp.setTarget(cmd.gain, kRampFrames);
        } else if (cmd.type == CommandType::SetVoicePan) {
            computeEqualPowerPan(cmd.pan, voice.panGainL, voice.panGainR);
        } else if (cmd.type == CommandType::SetVoicePitch) {
            voice.phaseStepFp = pitchToPhaseStep(cmd.pitch);
        }
        return;
    }
}

void AudioMixer::applyCommand(const Command& cmd) noexcept {
    if (cmd.type == CommandType::Play) {
        handlePlay(cmd);
    } else if (cmd.type == CommandType::StopVoice) {
        handleStopVoice(cmd.voiceId);
    } else if (cmd.type == CommandType::StopBus) {
        handleStopBus(cmd.bus);
    } else if (cmd.type == CommandType::StopAll) {
        handleStopAll();
    } else if (cmd.type == CommandType::SetBusGain) {
        buses_[busIndex(cmd.bus)].gainRamp.setTarget(cmd.gain, kRampFrames);
    } else if (cmd.type == CommandType::SetBusMute) {
        buses_[busIndex(cmd.bus)].muteRamp.setTarget(cmd.flag ? 0.0f : 1.0f, kRampFrames);
    } else {
        handleVoiceParam(cmd);
    }
}

void AudioMixer::drainCommands() noexcept {
    Command cmd{};
    while (popCommand(cmd)) {
        applyCommand(cmd);
    }
}

void AudioMixer::stepVoice(Voice& voice, std::array<float, kAudioBusCount>& busL,
                           std::array<float, kAudioBusCount>& busR) noexcept {
    if (!voice.active || voice.clip == nullptr) {
        return;
    }
    if (voice.delayFrames > 0u) {
        --voice.delayFrames;
        return;
    }
    const std::size_t clipFrames = voice.clip->frameCount();
    if (!voice.loop && (voice.phaseFp >> 32u) >= clipFrames) {
        voice.active = false;
        return;
    }
    float sampleL = 0.0f;
    float sampleR = 0.0f;
    sampleClipStereo(*voice.clip, voice.phaseFp, voice.loop, sampleL, sampleR);
    const float gain = voice.gainRamp.advance();
    const std::size_t busIdx = busIndex(voice.bus);
    busL[busIdx] += sampleL * gain * voice.panGainL;
    busR[busIdx] += sampleR * gain * voice.panGainR;

    advanceVoiceState(voice.phaseFp, voice.phaseStepFp, clipFrames, voice.loop, voice.stopping,
                      voice.gainRamp.remaining, voice.active);
}

void AudioMixer::renderFrames(std::span<float> interleavedStereo, std::uint32_t frameCount) noexcept {
    drainCommands();
    const std::uint32_t frames = static_cast<std::uint32_t>(
        std::min<std::size_t>(frameCount, interleavedStereo.size() / 2u));

    for (std::uint32_t f = 0u; f < frames; ++f) {
        std::array<float, kAudioBusCount> effBus{};
        for (std::size_t b = 0u; b < kAudioBusCount; ++b) {
            effBus[b] = buses_[b].gainRamp.advance() * buses_[b].muteRamp.advance();
        }
        std::array<float, kAudioBusCount> busL{};
        std::array<float, kAudioBusCount> busR{};
        for (auto& voice : voices_) {
            stepVoice(voice, busL, busR);
        }
        const float sumL = (busL[0] + busL[1] * effBus[1] + busL[2] * effBus[2] +
                            busL[3] * effBus[3]) * effBus[0];
        const float sumR = (busR[0] + busR[1] * effBus[1] + busR[2] * effBus[2] +
                            busR[3] * effBus[3]) * effBus[0];
        interleavedStereo[static_cast<std::size_t>(f) * 2u] = softLimit(sumL);
        interleavedStereo[static_cast<std::size_t>(f) * 2u + 1u] = softLimit(sumR);
    }

    std::uint32_t activeCount = 0u;
    for (const auto& voice : voices_) {
        if (voice.active) {
            ++activeCount;
        }
    }
    activeVoices_.store(activeCount, std::memory_order_relaxed);
}

std::uint32_t AudioMixer::activeVoiceCount() const noexcept {
    return activeVoices_.load(std::memory_order_relaxed);
}

} // namespace nuski::audio
