// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/audio/audio.h>
#include <nuski/core/fs.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace nuski::audio;

namespace {

void require(bool cond, const char* msg) {
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

bool near(float a, float b, float eps = 1e-4f) noexcept {
    return std::fabs(a - b) <= eps;
}

void appendU16Le(std::vector<std::uint8_t>& dst, std::uint16_t v) {
    dst.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    dst.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
}

void appendU32Le(std::vector<std::uint8_t>& dst, std::uint32_t v) {
    dst.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    dst.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
    dst.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xFFu));
    dst.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xFFu));
}

void appendTag(std::vector<std::uint8_t>& dst, const char (&tag)[5]) {
    for (int i = 0; i < 4; ++i) {
        dst.push_back(static_cast<std::uint8_t>(tag[i]));
    }
}

void patchU32Le(std::vector<std::uint8_t>& dst, std::size_t offset, std::uint32_t v) {
    dst[offset] = static_cast<std::uint8_t>(v & 0xFFu);
    dst[offset + 1u] = static_cast<std::uint8_t>((v >> 8u) & 0xFFu);
    dst[offset + 2u] = static_cast<std::uint8_t>((v >> 16u) & 0xFFu);
    dst[offset + 3u] = static_cast<std::uint8_t>((v >> 24u) & 0xFFu);
}

std::vector<std::uint8_t> buildWavBytes(std::uint16_t format, std::uint16_t channels,
                                        std::uint32_t sampleRate, std::uint16_t bitsPerSample,
                                        const std::vector<std::uint8_t>& payload,
                                        bool withOddJunkChunk = false) {
    std::vector<std::uint8_t> out;
    appendTag(out, "RIFF");
    appendU32Le(out, 0u);
    appendTag(out, "WAVE");

    if (withOddJunkChunk) {
        appendTag(out, "JUNK");
        appendU32Le(out, 3u);
        out.insert(out.end(), {0x11u, 0x22u, 0x33u, 0x00u});
    }

    const auto blockAlign = static_cast<std::uint16_t>(channels * (bitsPerSample / 8u));
    appendTag(out, "fmt ");
    appendU32Le(out, 16u);
    appendU16Le(out, format);
    appendU16Le(out, channels);
    appendU32Le(out, sampleRate);
    appendU32Le(out, sampleRate * blockAlign);
    appendU16Le(out, blockAlign);
    appendU16Le(out, bitsPerSample);

    appendTag(out, "data");
    appendU32Le(out, static_cast<std::uint32_t>(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    if ((payload.size() & 1u) != 0u) {
        out.push_back(0u);
    }

    patchU32Le(out, 4u, static_cast<std::uint32_t>(out.size() - 8u));
    return out;
}

AudioClip makeDcClip(std::size_t frames, float left, float right) {
    AudioClip clip{};
    clip.samples.resize(frames * 2u);
    for (std::size_t i = 0u; i < frames; ++i) {
        clip.samples[i * 2u] = left;
        clip.samples[i * 2u + 1u] = right;
    }
    return clip;
}

AudioClip makeSineClip(std::size_t frames, float freqHz, float amp = 0.6f) {
    AudioClip clip{};
    clip.samples.resize(frames * 2u);
    constexpr double kTwoPi = 6.28318530717958647692;
    for (std::size_t i = 0u; i < frames; ++i) {
        const double phase = kTwoPi * static_cast<double>(freqHz) * static_cast<double>(i) /
                             static_cast<double>(kDefaultSampleRate);
        clip.samples[i * 2u] = amp * static_cast<float>(std::sin(phase));
        clip.samples[i * 2u + 1u] = amp * static_cast<float>(std::cos(phase));
    }
    return clip;
}

std::uint64_t hashFloatBuffer(const std::vector<float>& samples) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    for (float s : samples) {
        const auto bits = std::bit_cast<std::uint32_t>(s);
        hash ^= bits;
        hash *= 1099511628211ULL;
    }
    return hash;
}

void testWavPcm8And16() {
    const std::vector<std::uint8_t> pcm8 = {0u, 128u, 255u};
    const auto wav8 = buildWavBytes(1u, 1u, 48000u, 8u, pcm8, true);
    const auto clip8 = decodeWav(wav8);
    require(clip8.has_value(), "PCM8 decode failed");
    require(clip8->sampleRate == 48000u && clip8->channels == 2u, "PCM8 format mismatch");
    require(clip8->frameCount() == 3u, "PCM8 frame count");
    require(near(clip8->samples[0], -1.0f) && near(clip8->samples[1], -1.0f), "PCM8 min mono->stereo");
    require(near(clip8->samples[2], 0.0f) && near(clip8->samples[3], 0.0f), "PCM8 silence");
    require(near(clip8->samples[4], 127.0f / 128.0f), "PCM8 max");

    std::vector<std::uint8_t> pcm16;
    appendU16Le(pcm16, static_cast<std::uint16_t>(std::int16_t{-32768}));
    appendU16Le(pcm16, static_cast<std::uint16_t>(std::int16_t{16384}));
    const auto wav16 = buildWavBytes(1u, 2u, 48000u, 16u, pcm16);
    const auto clip16 = decodeWav(wav16);
    require(clip16.has_value() && clip16->frameCount() == 1u, "PCM16 decode failed");
    require(near(clip16->samples[0], -1.0f) && near(clip16->samples[1], 0.5f), "PCM16 stereo values");
}

void testWavPcm24And32AndFloat() {
    std::vector<std::uint8_t> pcm24 = {
        0x00u, 0x00u, 0x80u, // -8388608 -> -1.0
        0x00u, 0x00u, 0x40u, // +4194304 -> +0.5
    };
    const auto clip24 = decodeWav(buildWavBytes(1u, 2u, 48000u, 24u, pcm24));
    require(clip24.has_value() && clip24->frameCount() == 1u, "PCM24 decode failed");
    require(near(clip24->samples[0], -1.0f) && near(clip24->samples[1], 0.5f), "PCM24 values");

    std::vector<std::uint8_t> pcm32;
    appendU32Le(pcm32, static_cast<std::uint32_t>(std::int32_t{-1073741824})); // -0.5
    appendU32Le(pcm32, static_cast<std::uint32_t>(std::int32_t{1073741824}));  // +0.5
    const auto clip32 = decodeWav(buildWavBytes(1u, 2u, 48000u, 32u, pcm32));
    require(clip32.has_value() && clip32->frameCount() == 1u, "PCM32 decode failed");
    require(near(clip32->samples[0], -0.5f) && near(clip32->samples[1], 0.5f), "PCM32 values");

    std::vector<std::uint8_t> flt;
    appendU32Le(flt, std::bit_cast<std::uint32_t>(0.25f));
    appendU32Le(flt, std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN()));
    appendU32Le(flt, std::bit_cast<std::uint32_t>(2.5f));
    appendU32Le(flt, std::bit_cast<std::uint32_t>(-3.0f));
    const auto clipFlt = decodeWav(buildWavBytes(3u, 2u, 48000u, 32u, flt));
    require(clipFlt.has_value() && clipFlt->frameCount() == 2u, "Float32 decode failed");
    require(near(clipFlt->samples[0], 0.25f) && near(clipFlt->samples[1], 0.0f), "Float32 NaN sanitize");
    require(near(clipFlt->samples[2], 1.0f) && near(clipFlt->samples[3], -1.0f), "Float32 clamp");
}

void testWavResampleAndFileLoad() {
    std::vector<std::uint8_t> pcm16;
    const std::array<std::int16_t, 4> ramp = {0, 16384, 32767, 0};
    for (std::int16_t sample : ramp) {
        appendU16Le(pcm16, static_cast<std::uint16_t>(sample));
    }
    const auto wav24k = buildWavBytes(1u, 1u, 24000u, 16u, pcm16);
    const auto clip = decodeWav(wav24k);
    require(clip.has_value() && clip->sampleRate == 48000u && clip->channels == 2u, "Resample header");
    require(clip->frameCount() == 8u, "24k->48k doubles frame count");
    require(near(clip->samples[0], 0.0f) && near(clip->samples[2], 0.25f) &&
                near(clip->samples[4], 0.5f),
            "Linear resample midpoint accuracy");

    const auto tmpPath = std::filesystem::temp_directory_path() /
                         ("nuski-audio-test-" + nuski::core::uuidV4() + ".wav");
    {
        std::ofstream out(tmpPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(wav24k.data()),
                  static_cast<std::streamsize>(wav24k.size()));
    }
    const auto loaded = loadWavFile(tmpPath);
    std::error_code ec;
    std::filesystem::remove(tmpPath, ec);
    require(loaded.has_value() && loaded->samples == clip->samples, "loadWavFile round-trip");
    require(!loadWavFile(tmpPath).has_value(), "Missing file rejected");
}

void testWavMalformedRejection() {
    require(!decodeWav({}).has_value(), "Empty bytes rejected");
    const std::vector<std::uint8_t> valid = buildWavBytes(1u, 1u, 48000u, 16u, {0u, 0u, 10u, 0u});
    for (std::size_t trunc = 1u; trunc < valid.size(); ++trunc) {
        require(!decodeWav(std::span<const std::uint8_t>(valid.data(), trunc)).has_value(),
                "Truncated WAV rejected");
    }

    auto badMagic = valid;
    badMagic[0] = 'X';
    require(!decodeWav(badMagic).has_value(), "Bad RIFF magic rejected");

    require(!decodeWav(buildWavBytes(2u, 1u, 48000u, 16u, {0u, 0u})).has_value(),
            "Unsupported ADPCM format rejected");
    require(!decodeWav(buildWavBytes(1u, 3u, 48000u, 16u, {0u, 0u, 0u, 0u, 0u, 0u})).has_value(),
            "3-channel WAV rejected");
    require(!decodeWav(buildWavBytes(1u, 1u, 48000u, 12u, {0u, 0u})).has_value(),
            "12-bit PCM rejected");
    require(!decodeWav(buildWavBytes(1u, 1u, 0u, 16u, {0u, 0u})).has_value(),
            "Zero sample rate rejected");
    require(!decodeWav(buildWavBytes(1u, 2u, 48000u, 16u, {0u, 0u, 0u})).has_value(),
            "Unaligned data chunk rejected");

    auto overflowChunk = valid;
    patchU32Le(overflowChunk, 16u, 0xFFFFFFFFu);
    require(!decodeWav(overflowChunk).has_value(), "Overflow chunk size rejected");
}

std::vector<float> renderDeterministicScenario(std::uint32_t chunkFrames) {
    AudioMixer mixer;
    const ClipId toneA = mixer.registerClip(makeSineClip(4096u, 440.0f, 0.45f));
    const ClipId toneB = mixer.registerClip(makeSineClip(2048u, 660.0f, 0.35f));
    const ClipId loopC = mixer.registerClip(makeSineClip(512u, 220.0f, 0.25f));

    mixer.play(toneA, PlayOptions{AudioBus::Sfx, 0.9f, -0.5f, 1.0f, false, 0u, 128u});
    mixer.play(toneB, PlayOptions{AudioBus::Ui, 0.8f, 0.6f, 1.333f, false, 137u, 150u});
    mixer.play(loopC, PlayOptions{AudioBus::Ambience, 0.7f, 0.2f, 0.75f, true, 520u, 90u});
    mixer.setBusGain(AudioBus::Sfx, 0.65f);
    mixer.setBusMuted(AudioBus::Ambience, false);

    constexpr std::uint32_t kTotalFrames = 2048u;
    std::vector<float> output(kTotalFrames * 2u, 0.0f);
    std::uint32_t rendered = 0u;
    while (rendered < kTotalFrames) {
        const std::uint32_t step = std::min(chunkFrames, kTotalFrames - rendered);
        mixer.renderFrames(
            std::span<float>(output.data() + static_cast<std::size_t>(rendered) * 2u,
                             static_cast<std::size_t>(step) * 2u),
            step);
        rendered += step;
    }
    return output;
}

void testDeterministicChunkInvariance() {
    const auto out64 = renderDeterministicScenario(64u);
    const auto out128 = renderDeterministicScenario(128u);
    const auto out511 = renderDeterministicScenario(511u);

    const std::uint64_t h64 = hashFloatBuffer(out64);
    const std::uint64_t h128 = hashFloatBuffer(out128);
    const std::uint64_t h511 = hashFloatBuffer(out511);

    require(h64 == h128 && h64 == h511, "Deterministic digest must match across 64/128/511 chunks");
    require(out64 == out128 && out64 == out511, "Samples must be bit-identical across chunk sizes");
}

void testSubBlockStartDelayAccuracy() {
    AudioMixer mixer;
    AudioClip impulse = makeDcClip(16u, 0.0f, 0.0f);
    impulse.samples[0] = 0.8f;
    impulse.samples[1] = 0.8f;
    const ClipId id = mixer.registerClip(std::move(impulse));

    mixer.play(id, PlayOptions{AudioBus::Sfx, 1.0f, 0.0f, 1.0f, false, 37u, 128u});
    mixer.play(id, PlayOptions{AudioBus::Ui, 1.0f, -1.0f, 1.0f, false, 193u, 128u});

    std::vector<float> buf(256u * 2u, 0.0f);
    for (std::uint32_t offset = 0u; offset < 256u; offset += 64u) {
        mixer.renderFrames(std::span<float>(buf.data() + offset * 2u, 64u * 2u), 64u);
    }

    const float expectedCenter = 0.8f * std::sqrt(0.5f);
    for (std::uint32_t f = 0u; f < 256u; ++f) {
        const float l = buf[f * 2u];
        const float r = buf[f * 2u + 1u];
        if (f == 37u) {
            require(near(l, expectedCenter) && near(r, expectedCenter), "Delayed frame 37 mismatch");
        } else if (f == 193u) {
            require(near(l, 0.8f) && near(r, 0.0f), "Delayed frame 193 hard-left mismatch");
        } else {
            require(l == 0.0f && r == 0.0f, "Non-impulse frames must remain exact zero");
        }
    }
}

void testAntiClickMuteRamp() {
    AudioMixer mixer;
    const ClipId dc = mixer.registerClip(makeDcClip(64u, 0.6f, 0.6f));
    mixer.play(dc, PlayOptions{AudioBus::Sfx, 1.0f, -1.0f, 1.0f, true, 0u, 128u});

    std::vector<float> pre(16u * 2u, 0.0f);
    mixer.renderFrames(pre, 16u);
    const float steady = pre[30];
    require(near(steady, 0.6f), "Steady DC pre-mute level");

    mixer.setBusMuted(AudioBus::Sfx, true);
    std::vector<float> muted(80u * 2u, 0.0f);
    mixer.renderFrames(muted, 80u);

    float prev = steady;
    const float maxStep = steady / static_cast<float>(kRampFrames) + 1e-5f;
    for (std::uint32_t f = 0u; f < kRampFrames; ++f) {
        const float cur = muted[f * 2u];
        require(cur < prev, "Mute ramp must decrease strictly");
        require((prev - cur) <= maxStep, "Mute ramp step must stay click-free");
        prev = cur;
    }
    for (std::uint32_t f = kRampFrames - 1u; f < 80u; ++f) {
        require(muted[f * 2u] == 0.0f && muted[f * 2u + 1u] == 0.0f, "Post-ramp silence");
    }

    mixer.setBusMuted(AudioBus::Sfx, false);
    std::vector<float> unmuted(80u * 2u, 0.0f);
    mixer.renderFrames(unmuted, 80u);
    require(unmuted[0] > 0.0f && unmuted[0] < steady, "Unmute ramp starts smoothly");
    require(near(unmuted[(kRampFrames - 1u) * 2u], steady), "Unmute ramp reaches steady level");
}

void testSoftLimiterAndSaturation() {
    require(AudioMixer::softLimit(0.0f) == 0.0f, "softLimit zero");
    require(AudioMixer::softLimit(0.85f) == 0.85f, "softLimit linear threshold +0.85");
    require(AudioMixer::softLimit(-0.85f) == -0.85f, "softLimit linear threshold -0.85");
    require(AudioMixer::softLimit(0.5f) == 0.5f, "softLimit linear interior");
    require(near(AudioMixer::softLimit(-1.2f), -AudioMixer::softLimit(1.2f)), "softLimit odd");
    require(AudioMixer::softLimit(1.2f) > 0.85f && AudioMixer::softLimit(1.2f) < 1.0f, "softLimit knee");
    require(AudioMixer::softLimit(1000.0f) <= 1.0f && AudioMixer::softLimit(-1000.0f) >= -1.0f,
            "softLimit bounded");
    require(AudioMixer::softLimit(std::numeric_limits<float>::quiet_NaN()) == 0.0f, "softLimit NaN");

    AudioMixer mixer;
    const ClipId hot = mixer.registerClip(makeDcClip(128u, 1.0f, -1.0f));
    for (std::size_t i = 0u; i < kMaxVoices; ++i) {
        const VoiceId v = mixer.play(hot, PlayOptions{AudioBus::Sfx, 1.0f, 0.0f, 1.0f, true, 0u, 128u});
        require(v != kInvalidVoiceId, "32-voice spawn");
    }

    std::vector<float> buf(256u * 2u, 0.0f);
    mixer.renderFrames(buf, 256u);
    require(mixer.activeVoiceCount() == kMaxVoices, "All 32 voices active");

    float peak = 0.0f;
    for (float s : buf) {
        require(std::isfinite(s), "Saturated mix must stay finite");
        peak = std::max(peak, std::fabs(s));
    }
    require(peak > 0.95f && peak <= 1.0f, "32-voice saturation limited cleanly <= 1.0");
}

void testVoiceStealingAndRegistryLimits() {
    AudioMixer mixer;
    const ClipId lowClip = mixer.registerClip(makeDcClip(256u, 0.1f, 0.1f));
    const ClipId highClip = mixer.registerClip(makeDcClip(256u, 0.5f, 0.5f));
    const ClipId stealClip = mixer.registerClip(makeDcClip(256u, -0.8f, -0.8f));

    for (std::size_t i = 0u; i < 30u; ++i) {
        mixer.play(highClip, PlayOptions{AudioBus::Sfx, 0.0f, 0.0f, 1.0f, true, 0u, 200u});
    }
    mixer.play(lowClip, PlayOptions{AudioBus::Sfx, 1.0f, -1.0f, 1.0f, true, 0u, 40u}); // oldest low
    mixer.play(lowClip, PlayOptions{AudioBus::Sfx, 1.0f, 1.0f, 1.0f, true, 0u, 40u});  // newer low

    std::vector<float> before(16u * 2u, 0.0f);
    mixer.renderFrames(before, 16u);
    require(near(before[0], 0.1f) && near(before[1], 0.1f), "Both low-priority voices audible");

    // Steal oldest low-priority voice (hard-left) with stealClip (hard-left -0.8).
    mixer.play(stealClip, PlayOptions{AudioBus::Sfx, 1.0f, -1.0f, 1.0f, true, 0u, 100u});
    std::vector<float> after(16u * 2u, 0.0f);
    mixer.renderFrames(after, 16u);
    require(mixer.activeVoiceCount() == kMaxVoices, "Voice count capped at 32");
    require(near(after[0], -0.8f) && near(after[1], 0.1f), "Oldest lowest-priority voice stolen");

    // Verify 256-slot clip registry cap.
    AudioMixer capMixer;
    for (std::size_t i = 0u; i < kMaxClips; ++i) {
        require(capMixer.registerClip(makeDcClip(4u, 0.25f, 0.25f)) != kInvalidClipId, "Clip slot ok");
    }
    require(capMixer.registerClip(makeDcClip(4u, 0.25f, 0.25f)) == kInvalidClipId, "257th clip rejected");
}

void setEnvVar(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value ? value : "");
#else
    if (value != nullptr) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

void testNullEngineLifecycle() {
    setEnvVar("NUSKI_AUDIO_BACKEND", "null");
    {
        AudioEngine engine(AudioEngineOptions{AudioBackendKind::Auto, 256u, "TestApp", "Test", true});
        require(engine.isRunning(), "Engine auto-started");
        require(engine.activeBackend() == AudioBackendKind::Null, "NUSKI_AUDIO_BACKEND=null honored");

        const ClipId clip = engine.registerClip(makeSineClip(1024u, 440.0f, 0.4f));
        require(clip != kInvalidClipId, "Engine clip registration");
        const VoiceId voice = engine.play(clip, PlayOptions{AudioBus::Ui, 0.8f, 0.0f, 1.0f, true});
        require(voice != kInvalidVoiceId, "Engine voice play");

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        require(engine.activeVoiceCount() >= 1u, "Null background thread drains SPSC ring");

        engine.setBusMuted(AudioBus::Master, true);
        engine.stopVoice(voice);
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        engine.stop();
        require(!engine.isRunning(), "Engine stopped cleanly");
        require(engine.start(), "Engine restart succeeded");
        require(engine.isRunning(), "Engine running after restart");
    }

    setEnvVar("NUSKI_AUDIO_BACKEND", nullptr);
    setEnvVar("SDL_AUDIO_DRIVER", "dummy");
    {
        AudioEngine engine(AudioEngineOptions{AudioBackendKind::Auto, 256u, "TestApp", "Test", true});
        require(engine.isRunning(), "SDL dummy auto-start");
        require(engine.activeBackend() == AudioBackendKind::Null, "SDL_AUDIO_DRIVER=dummy honored");
    }
    setEnvVar("NUSKI_AUDIO_BACKEND", "null");
}

} // namespace

int main() {
    testWavPcm8And16();
    testWavPcm24And32AndFloat();
    testWavResampleAndFileLoad();
    testWavMalformedRejection();
    testDeterministicChunkInvariance();
    testSubBlockStartDelayAccuracy();
    testAntiClickMuteRamp();
    testSoftLimiterAndSaturation();
    testVoiceStealingAndRegistryLimits();
    testNullEngineLifecycle();
    return 0;
}
