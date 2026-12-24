// wiikit runtime — the host's audio: what the AI DMA plays goes to an SDL3
// audio stream.
//
// The AI's pace comes from the clock thread (hw.cpp: one block per period of
// host time), the device's from its own crystal; the two drift apart slowly,
// and the guest can be late with a frame. The stream starts, and restarts
// after running dry, only with kTarget of sound queued, a cushion against
// that jitter; after that the stream's playback speed is nudged to hold the
// queue at kTarget: at most 0.5% near it (the clocks drift by far less, and
// more is heard as pitch), up to 2% when a stall has left it 10 ms away. What is heard stays about
// kTarget behind what the game counts: that matters for the rhythm game,
// whose beats come from the audio clock. Past kMaxQueue a block is dropped.
//
// WIIKIT_AUDIODBG=1 reports the queue and the speed every few seconds.
//
// WIIKIT_AUDIODUMP=file.wav writes everything played, for checking the mix
// without ears.
#include "rt.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

double kTarget = 0.02, kMaxQueue = 0.1;   // seconds; Vulkan uses a larger jitter cushion
bool native_audio_perf=false;
uint64_t audio_gap_max_us=0, audio_gap_count=0;
std::chrono::steady_clock::time_point audio_prev;
SDL_AudioStream* stream = nullptr;
bool dbg = std::getenv("WIIKIT_AUDIODBG") != nullptr;
double smoothed = 0;                                 // queued seconds, low-passed
bool playing = false;
uint64_t underruns = 0;
uint32_t stream_rate = 0;
uint64_t dropped = 0;
FILE* dump = nullptr;
uint32_t dump_rate = 0, dump_bytes = 0;
// TLS-STABILITY-V06: host output health (not individual dialogue decoding).
const bool tls_stability_diag = std::getenv("TLS_STABILITY_DIAG") != nullptr;
uint64_t tls_audio_blocks = 0, tls_audio_frames = 0, tls_audio_silent_blocks = 0;
std::chrono::steady_clock::time_point tls_audio_last_report = std::chrono::steady_clock::now();
std::chrono::steady_clock::time_point tls_audio_prev_block;
uint64_t tls_audio_gap_max_us = 0, tls_audio_gaps_20ms = 0, tls_audio_gaps_50ms = 0;


void wav_header(FILE* f, uint32_t rate, uint32_t bytes) {
    auto u32 = [&](uint32_t v) { uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; std::fwrite(b, 1, 4, f); };
    auto u16 = [&](uint16_t v) { uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; std::fwrite(b, 1, 2, f); };
    std::fseek(f, 0, SEEK_SET);
    std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(bytes);
    std::fseek(f, 0, SEEK_END);
}

void close_dump() {
    if (!dump) return;
    wav_header(dump, dump_rate, dump_bytes);
    std::fclose(dump);
    dump = nullptr;
}

}  // namespace

void audio_init(bool enabled) {
    if (const char* p = std::getenv("WIIKIT_AUDIODUMP")) {
        dump = std::fopen(p, "wb");
        if (dump) { wav_header(dump, 32000, 0); std::atexit(close_dump); }
    }
    if (!enabled) return;
    const char* api=std::getenv("TLS_GRAPHICS_API");
    native_audio_perf=api && std::strcmp(api,"vulkan")==0;
    if(native_audio_perf){kTarget=0.04;kMaxQueue=0.16;rt_log("[TLS Vulkan perf] audio target=40ms max=160ms");}
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "256");   // a small device buffer: ~5 ms
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { rt_log("audio: %s", SDL_GetError()); return; }
    SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, 32000};
    // TLS-AUDIO-V085: optional output device and whole-game gain.
    // Physical device IDs are process-local: resolve the user's preference by name
    // for every new launch. If absent/unavailable, use the system default.
    SDL_AudioDeviceID playback = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (const char* wanted = std::getenv("TLS_AUDIO_DEVICE"); wanted && *wanted) {
        int count = 0;
        SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&count);
        bool found = false;
        if (ids) {
            for (int i = 0; i < count; ++i) {
                const char* name = SDL_GetAudioDeviceName(ids[i]);
                if (name && std::strcmp(wanted, name) == 0) {
                    playback = ids[i];
                    found = true;
                    break;
                }
            }
            SDL_free(ids);
        }
        if (!found) rt_log("audio: requested device unavailable: %s (using default)", wanted);
    }
    stream = SDL_OpenAudioDeviceStream(playback, &spec, nullptr, nullptr);
    if (!stream && playback != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        rt_log("audio: selected device failed: %s (trying default)", SDL_GetError());
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    }
    if (!stream) { rt_log("audio: no device: %s", SDL_GetError()); return; }
    int volume = 100;
    if (const char* value = std::getenv("TLS_MASTER_VOLUME")) {
        char* end = nullptr;
        long parsed = std::strtol(value, &end, 10);
        if (end != value && *end == '\0') volume = (int)std::clamp(parsed, 0L, 100L);
    }
    if (!SDL_SetAudioStreamGain(stream, volume / 100.0f)) {
        rt_log("audio: setting gain failed: %s", SDL_GetError());
    }
    rt_log("audio: master volume %d%%", volume);
    if (!stream) { rt_log("audio: no device: %s", SDL_GetError()); return; }
    stream_rate = 32000;                             // paused until kTarget is queued
    rt_log("audio: %s", SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(stream)));
}

void audio_play(const uint8_t* be_rl, uint32_t frames, uint32_t rate) {
    if (!frames || (!stream && !dump)) return;
    if(native_audio_perf){
        const auto now=std::chrono::steady_clock::now();
        if(audio_prev!=std::chrono::steady_clock::time_point{}){
            const auto gap=std::chrono::duration_cast<std::chrono::microseconds>(now-audio_prev).count();
            if(gap>0){audio_gap_max_us=std::max(audio_gap_max_us,uint64_t(gap));if(gap>=40000)++audio_gap_count;}
        }
        audio_prev=now;
    }
    static std::vector<int16_t> lr;
    lr.resize(2 * (size_t)frames);
    for (uint32_t i = 0; i < frames; ++i) {
        const uint8_t* p = be_rl + 4 * i;
        lr[2 * i + 1] = (int16_t)(p[0] << 8 | p[1]);  // right
        lr[2 * i] = (int16_t)(p[2] << 8 | p[3]);      // left
    }
    if (tls_stability_diag) {
        ++tls_audio_blocks;
        const auto tls_block_now = std::chrono::steady_clock::now();
        if (tls_audio_prev_block != std::chrono::steady_clock::time_point{}) {
            const auto gap = std::chrono::duration_cast<std::chrono::microseconds>(tls_block_now - tls_audio_prev_block).count();
            if (gap > 0) {
                tls_audio_gap_max_us = std::max<uint64_t>(tls_audio_gap_max_us, (uint64_t)gap);
                if (gap >= 20000) ++tls_audio_gaps_20ms;
                if (gap >= 50000) ++tls_audio_gaps_50ms;
            }
        }
        tls_audio_prev_block = tls_block_now;
        tls_audio_frames += frames;
        bool nonzero = false;
        for (size_t i = 0; i < lr.size(); i += 32) {
            if (lr[i] != 0) { nonzero = true; break; }
        }
        if (!nonzero) ++tls_audio_silent_blocks;
        const auto now = std::chrono::steady_clock::now();
        if (now - tls_audio_last_report >= std::chrono::seconds(10)) {
            tls_audio_last_report = now;
            const int qbytes = stream ? SDL_GetAudioStreamQueued(stream) : -1;
            rt_log("tlsv06: audio blocks=%llu frames=%llu sampled_silent_blocks=%llu queued_bytes=%d playing=%d rate=%u underruns=%llu dropped=%llu",
                (unsigned long long)tls_audio_blocks, (unsigned long long)tls_audio_frames,
                (unsigned long long)tls_audio_silent_blocks, qbytes, (int)playing, stream_rate,
                (unsigned long long)underruns, (unsigned long long)dropped);
            rt_log("tlsv061: audio_timing max_interblock_us=%llu gaps20ms=%llu gaps50ms=%llu",
                (unsigned long long)tls_audio_gap_max_us,
                (unsigned long long)tls_audio_gaps_20ms,
                (unsigned long long)tls_audio_gaps_50ms);
            tls_audio_gap_max_us = 0;
            tls_audio_gaps_20ms = tls_audio_gaps_50ms = 0;
        }
    }
    if (dump) {
        if (!dump_rate) dump_rate = rate;
        std::fwrite(lr.data(), 2, lr.size(), dump);  // little-endian hosts
        uint32_t before = dump_bytes;
        dump_bytes += (uint32_t)(lr.size() * 2);
        if (dump_bytes / (dump_rate * 4) != before / (dump_rate * 4)) {  // each second: the runtime
            wav_header(dump, dump_rate, dump_bytes);                     // quits with _Exit, no atexit
            std::fflush(dump);
        }
    }
    if (!stream) return;
    if (rate != stream_rate) {
        SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, (int)rate};
        SDL_SetAudioStreamFormat(stream, &spec, nullptr);
        stream_rate = rate;
    }
    int queued = SDL_GetAudioStreamQueued(stream);
    if (playing && queued == 0) {                    // ran dry: wait for the cushion again
        SDL_PauseAudioStreamDevice(stream);
        playing = false;
        if (++underruns % 20 == 1) rt_log("audio: %llu underruns", (unsigned long long)underruns);
    }
    if (queued > (int)(kMaxQueue * rate * 4)) {
        if (++dropped % 100 == 1) rt_log("audio: %llu blocks dropped (the device is behind)", (unsigned long long)dropped);
        return;
    }
    SDL_PutAudioStreamData(stream, lr.data(), (int)(lr.size() * 2));
    double q = (double)queued / (rate * 4.0);
    if (!playing) {
        if (q + (double)frames / rate >= kTarget) {
            SDL_ResumeAudioStreamDevice(stream);
            playing = true;
            smoothed = kTarget;
        }
        return;
    }
    // hold the queue at kTarget: play faster when it grows, slower when it shrinks
    smoothed += (q - smoothed) * 0.01;
    double off = smoothed - kTarget, limit = std::fabs(off) > 0.01 ? 0.02 : 0.005;
    float ratio = (float)std::clamp(1.0 + off * 0.25, 1.0 - limit, 1.0 + limit);
    SDL_SetAudioStreamFrequencyRatio(stream, ratio);
    static uint64_t n = 0;
    if ((dbg || native_audio_perf) && ++n % 1000 == 0) {
        rt_log("audio: queue %.1f ms (smoothed %.1f), speed %.4f", q * 1000, smoothed * 1000, ratio);
        if(native_audio_perf){rt_log("[TLS Vulkan perf] audio health: underruns=%llu dropped=%llu max_gap_us=%llu gaps40ms=%llu",(unsigned long long)underruns,(unsigned long long)dropped,(unsigned long long)audio_gap_max_us,(unsigned long long)audio_gap_count);audio_gap_max_us=0;audio_gap_count=0;}
    }
}
