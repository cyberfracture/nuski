// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>

namespace nuski::audio::linux_abi {

// Minimal hand-written ABI definitions for libpulse-simple.so.0 (zero external headers).
struct PaSimple;

constexpr int kPaSampleFloat32Le = 5;
constexpr int kPaSampleFloat32Be = 6;
constexpr int kPaSampleFloat32Ne =
    std::endian::native == std::endian::big ? kPaSampleFloat32Be : kPaSampleFloat32Le;
constexpr int kPaStreamPlayback = 1;
constexpr std::uint32_t kPaInvalidAttr = 0xFFFFFFFFu;

struct PaSampleSpec {
    int format;
    std::uint32_t rate;
    std::uint8_t channels;
};
static_assert(sizeof(PaSampleSpec) == 12u);

struct PaBufferAttr {
    std::uint32_t maxlength;
    std::uint32_t tlength;
    std::uint32_t prebuf;
    std::uint32_t minreq;
    std::uint32_t fragsize;
};
static_assert(sizeof(PaBufferAttr) == 20u);

using PaSimpleNewFn = PaSimple* (*)(
    const char* server,
    const char* name,
    int dir,
    const char* dev,
    const char* streamName,
    const PaSampleSpec* ss,
    const void* map,
    const PaBufferAttr* attr,
    int* error);
using PaSimpleWriteFn = int (*)(PaSimple* stream, const void* data, std::size_t bytes, int* error);
using PaSimpleFlushFn = int (*)(PaSimple* stream, int* error);
using PaSimpleFreeFn = void (*)(PaSimple* stream);

struct PulseSimpleApi {
    PaSimpleNewFn simpleNew{nullptr};
    PaSimpleWriteFn simpleWrite{nullptr};
    PaSimpleFlushFn simpleFlush{nullptr};
    PaSimpleFreeFn simpleFree{nullptr};
};

// Minimal hand-written ABI definitions for libasound.so.2 (zero external headers).
struct SndPcm;

constexpr int kSndPcmStreamPlayback = 0;
constexpr int kSndPcmAccessRwInterleaved = 3;
constexpr int kSndPcmFormatS16Le = 2;
constexpr int kSndPcmFormatS16Be = 3;
constexpr int kSndPcmFormatS16Ne =
    std::endian::native == std::endian::big ? kSndPcmFormatS16Be : kSndPcmFormatS16Le;

using SndPcmOpenFn = int (*)(SndPcm** pcm, const char* name, int stream, int mode);
using SndPcmCloseFn = int (*)(SndPcm* pcm);
using SndPcmSetParamsFn = int (*)(
    SndPcm* pcm,
    int format,
    int access,
    unsigned int channels,
    unsigned int rate,
    int softResample,
    unsigned int latencyUs);
using SndPcmWriteiFn = long (*)(SndPcm* pcm, const void* buffer, unsigned long frames);
using SndPcmRecoverFn = int (*)(SndPcm* pcm, int err, int silent);
using SndPcmDropFn = int (*)(SndPcm* pcm);

struct AlsaApi {
    SndPcmOpenFn pcmOpen{nullptr};
    SndPcmCloseFn pcmClose{nullptr};
    SndPcmSetParamsFn pcmSetParams{nullptr};
    SndPcmWriteiFn pcmWritei{nullptr};
    SndPcmRecoverFn pcmRecover{nullptr};
    SndPcmDropFn pcmDrop{nullptr};
};

} // namespace nuski::audio::linux_abi
