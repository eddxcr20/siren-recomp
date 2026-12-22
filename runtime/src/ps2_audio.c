#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ps2_runtime.h"
#include "ps2_audio.h"

#define AUDIO_RATE      48000
#define AUDIO_CHANNELS  2
#define AUDIO_CHUNK     512

static SDL_AudioStream *audio_stream;
static u64 audio_bytes;
static int audio_started;
static FILE *wav_fp;
static u32 wav_bytes;

static void wav_open(void) {
    const char *path = getenv("PS2_AUDIO_WAV");
    u8 hdr[44];
    if (!path) return;
    wav_fp = fopen(path, "wb");
    if (!wav_fp) { ps2_log("audio: cannot open %s", path); return; }
    memset(hdr, 0, sizeof hdr);
    fwrite(hdr, 1, sizeof hdr, wav_fp);
    ps2_log("audio: tapping the mix to %s", path);
}

static void wav_put(const void *buf, int len) {
    if (!wav_fp) return;
    fwrite(buf, 1, (size_t)len, wav_fp);
    wav_bytes += (u32)len;
}

static void wav_close(void) {
    u8 h[44];
    u32 v;
    if (!wav_fp) return;
    memcpy(h, "RIFF", 4);   v = 36u + wav_bytes;      memcpy(h + 4, &v, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    v = 16;                 memcpy(h + 16, &v, 4);
    { u16 t = 1;            memcpy(h + 20, &t, 2);
      t = AUDIO_CHANNELS;   memcpy(h + 22, &t, 2); }
    v = AUDIO_RATE;         memcpy(h + 24, &v, 4);
    v = AUDIO_RATE * AUDIO_CHANNELS * 2u; memcpy(h + 28, &v, 4);
    { u16 t = AUDIO_CHANNELS * 2u; memcpy(h + 32, &t, 2);
      t = 16;               memcpy(h + 34, &t, 2); }
    memcpy(h + 36, "data", 4);            memcpy(h + 40, &wav_bytes, 4);
    fseek(wav_fp, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, wav_fp);
    fclose(wav_fp);
    wav_fp = NULL;
}

static s16 ring[PS2_AUDIO_RING_FRAMES * AUDIO_CHANNELS];
static u64 ring_head, ring_tail;
static int ring_primed;
static ps2_audio_ring_stats ring_stats;
static double ring_level, ring_frac, ring_integral;
#define RING_LEVEL_SMOOTHING 0.05
#define RING_RATE_INTEGRAL   0.00002
#define UNDERRUN_LOG 24u
static u64 fill_frames;
static u64 underrun_at[UNDERRUN_LOG];

void ps2_audio_ring_reset(void) {
    ring_head = ring_tail = 0;
    ring_primed = 0;
    ring_level = ring_frac = ring_integral = 0.0;
    fill_frames = 0;
    memset(&ring_stats, 0, sizeof ring_stats);
    ring_stats.ratio_min = ring_stats.ratio_max = 1.0;
}

ps2_audio_ring_stats ps2_audio_ring_get_stats(void) {
    ps2_audio_ring_stats st = ring_stats;
    st.level = ring_level;
    return st;
}

void ps2_audio_iop_push(const int16_t *samples, uint32_t frames) {
    u64 head = ring_head;
    u64 tail = __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE);
    u64 room = PS2_AUDIO_RING_FRAMES - (head - tail);
    u32 take = frames < room ? frames : (u32)room;
    for (u32 i = 0; i < take; i++) {
        u32 at = (u32)((head + i) % PS2_AUDIO_RING_FRAMES) * AUDIO_CHANNELS;
        ring[at] = samples[i * AUDIO_CHANNELS];
        ring[at + 1] = samples[i * AUDIO_CHANNELS + 1];
    }
    __atomic_store_n(&ring_head, head + take, __ATOMIC_RELEASE);
    ring_stats.pushed += take;
    ring_stats.overflow += frames - take;
}

static s16 lerp16(s16 a, s16 b, double frac) {
    double x = (double)a + ((double)b - (double)a) * frac;
    return (s16)(x < 0.0 ? x - 0.5 : x + 0.5);
}

static double clamp_adjust(double v) {
    if (v > PS2_AUDIO_MAX_ADJUST) return PS2_AUDIO_MAX_ADJUST;
    if (v < -PS2_AUDIO_MAX_ADJUST) return -PS2_AUDIO_MAX_ADJUST;
    return v;
}

static double rate_for_level(double level) {
    double error = (level - (double)PS2_AUDIO_TARGET_FRAMES)
                 / (double)PS2_AUDIO_RATE_SPAN_FRAMES;
    ring_integral = clamp_adjust(ring_integral + error * RING_RATE_INTEGRAL);
    return 1.0 + clamp_adjust(error * PS2_AUDIO_MAX_ADJUST + ring_integral);
}

void ps2_audio_fill(int16_t *out, uint32_t frames) {
    u64 head = __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE);
    u64 tail = ring_tail;
    u64 avail = head - tail;
    u64 start = tail;
    double ratio;
    u32 i;
    memset(out, 0, (size_t)frames * AUDIO_CHANNELS * sizeof *out);
    fill_frames += frames;
    if (!ring_primed && avail < PS2_AUDIO_TARGET_FRAMES) return;
    if (!ring_primed) {
        ring_primed = 1;
        ring_level = (double)avail;
        ring_frac = 0.0;
    }
    if (avail > PS2_AUDIO_HIGH_FRAMES) {
        ring_stats.dropped += avail - PS2_AUDIO_TARGET_FRAMES;
        tail += avail - PS2_AUDIO_TARGET_FRAMES;
        start = tail;
        avail = PS2_AUDIO_TARGET_FRAMES;
        ring_level = (double)avail;
    }
    ring_level += ((double)avail - ring_level) * RING_LEVEL_SMOOTHING;
    ratio = rate_for_level(ring_level);
    if (ratio < ring_stats.ratio_min) ring_stats.ratio_min = ratio;
    if (ratio > ring_stats.ratio_max) ring_stats.ratio_max = ratio;
    for (i = 0; i < frames; i++) {
        u32 at, next;
        if (!avail || (ring_frac > 0.0 && avail < 2)) break;
        at = (u32)(tail % PS2_AUDIO_RING_FRAMES) * AUDIO_CHANNELS;
        next = (u32)((tail + 1u) % PS2_AUDIO_RING_FRAMES) * AUDIO_CHANNELS;
        out[i * AUDIO_CHANNELS] = ring_frac > 0.0 ? lerp16(ring[at], ring[next], ring_frac) : ring[at];
        out[i * AUDIO_CHANNELS + 1] = ring_frac > 0.0 ? lerp16(ring[at + 1], ring[next + 1], ring_frac) : ring[at + 1];
        ring_frac += ratio;
        while (ring_frac >= 1.0 && avail) {
            ring_frac -= 1.0;
            tail++;
            avail--;
        }
    }
    __atomic_store_n(&ring_tail, tail, __ATOMIC_RELEASE);
    ring_stats.delivered += i;
    ring_stats.consumed += tail - start;
    if (i == frames) return;
    ring_stats.underrun += frames - i;
    if (ring_stats.underrun_events < UNDERRUN_LOG)
        underrun_at[ring_stats.underrun_events] = fill_frames;
    ring_stats.underrun_events++;
    ring_primed = 0;
    ring_frac = 0.0;
}

static void SDLCALL audio_cb(void *userdata, SDL_AudioStream *stream,
                             int additional_amount, int total_amount) {
    s16 buf[AUDIO_CHUNK * AUDIO_CHANNELS];
    (void)userdata;
    (void)total_amount;
    while (additional_amount > 0) {
        int want_bytes = additional_amount;
        int frames, bytes;
        if (want_bytes > (int)sizeof buf) want_bytes = (int)sizeof buf;
        frames = want_bytes / (int)(AUDIO_CHANNELS * sizeof(s16));
        if (frames <= 0) break;
        ps2_audio_fill(buf, (u32)frames);
        bytes = frames * (int)(AUDIO_CHANNELS * sizeof(s16));
        SDL_PutAudioStreamData(stream, buf, bytes);
        wav_put(buf, bytes);
        audio_bytes += (u64)bytes;
        additional_amount -= bytes;
    }
}

void ps2_audio_start(void) {
    SDL_AudioSpec spec;
    if (audio_started) return;
    if (getenv("PS2_NO_AUDIO")) {
        ps2_log("audio: disabled by PS2_NO_AUDIO");
        return;
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        ps2_log("audio: SDL_InitSubSystem(AUDIO): %s", SDL_GetError());
        return;
    }
    ps2_audio_ring_reset();
    spec.format = SDL_AUDIO_S16LE;
    spec.channels = AUDIO_CHANNELS;
    spec.freq = AUDIO_RATE;
    audio_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                             &spec, audio_cb, NULL);
    if (!audio_stream) {
        ps2_log("audio: SDL_OpenAudioDeviceStream: %s", SDL_GetError());
        return;
    }
    SDL_ResumeAudioStreamDevice(audio_stream);
    wav_open();
    audio_started = 1;
    ps2_log("audio: %u Hz %u-channel s16 device open, fed by ps2xIOP's SPU2",
            AUDIO_RATE, AUDIO_CHANNELS);
}

int ps2_audio_running(void) { return audio_started; }
void ps2_audio_stop(void) {
    if (!audio_started) return;
    SDL_DestroyAudioStream(audio_stream);
    audio_stream = NULL;
    audio_started = 0;
    wav_close();
}

void ps2_audio_report(void) {
    if (!audio_started && !audio_bytes) return;
    ps2_log("audio: %llu bytes drained by the device (%.1f s at %u Hz)",
            (unsigned long long)audio_bytes,
            (double)audio_bytes / (double)(AUDIO_RATE * AUDIO_CHANNELS
                                           * (int)sizeof(s16)),
            AUDIO_RATE);
    ps2_log("audio: ps2xIOP SPU2 ring -- %llu frames in, %llu read into %llu "
            "device frames (rate %.4f..%.4f, level %.0f of %u), %llu dropped "
            "to cap latency, %llu lost to a full ring; %llu underruns (%llu "
            "frames of silence)",
            (unsigned long long)ring_stats.pushed,
            (unsigned long long)ring_stats.consumed,
            (unsigned long long)ring_stats.delivered,
            ring_stats.ratio_min, ring_stats.ratio_max, ring_level,
            PS2_AUDIO_TARGET_FRAMES,
            (unsigned long long)ring_stats.dropped,
            (unsigned long long)ring_stats.overflow,
            (unsigned long long)ring_stats.underrun_events,
            (unsigned long long)ring_stats.underrun);
    if (ring_stats.underrun_events) {
        char line[UNDERRUN_LOG * 10 + 1];
        int n = 0;
        for (u64 i = 0; i < ring_stats.underrun_events && i < UNDERRUN_LOG; i++)
            n += snprintf(line + n, sizeof line - (size_t)n, " %.2f",
                          (double)underrun_at[i] / AUDIO_RATE);
        ps2_log("audio: underruns at (s of device time):%s", line);
    }
}
