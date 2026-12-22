#ifndef PS2_AUDIO_H
#define PS2_AUDIO_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PS2_AUDIO_RING_FRAMES      16384u
#define PS2_AUDIO_TARGET_FRAMES    3072u
#define PS2_AUDIO_HIGH_FRAMES      9600u
#define PS2_AUDIO_RATE_SPAN_FRAMES 1024u
#define PS2_AUDIO_MAX_ADJUST       0.005

typedef struct {
    uint64_t pushed;
    uint64_t overflow;
    uint64_t delivered;
    uint64_t consumed;
    uint64_t underrun;
    uint64_t dropped;
    uint64_t underrun_events;
    double   ratio_min;
    double   ratio_max;
    double   level;
} ps2_audio_ring_stats;

void ps2_audio_iop_push(const int16_t *samples, uint32_t frames);
void ps2_audio_fill(int16_t *out, uint32_t frames);
void ps2_audio_ring_reset(void);
ps2_audio_ring_stats ps2_audio_ring_get_stats(void);

#ifdef __cplusplus
}
#endif
#endif
