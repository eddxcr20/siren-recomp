#ifndef PS2_LAUNCHER_MEDIA_H
#define PS2_LAUNCHER_MEDIA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PS2_LMEDIA_W = 640, PS2_LMEDIA_H = 480 };
enum { PS2_BUILD_IDLE, PS2_BUILD_RUNNING, PS2_BUILD_DONE, PS2_BUILD_FAILED };
enum { PS2_MEDIA_NONE, PS2_MEDIA_RUNNING, PS2_MEDIA_NO_FFMPEG };

void ps2_lmedia_start(const char *es_disc);
void ps2_lmedia_stop(void);
int  ps2_lmedia_state(void);
int  ps2_lmedia_take_frame(uint8_t *rgba, unsigned *serial, float *fade);
int  ps2_lmedia_take_logo(uint8_t **rgba, int *w, int *h);

int  ps2_lmedia_build_overlay(const char *es_disc, const char *jp_disc, const char *out);
int  ps2_lmedia_build_status(char *line, size_t cap, float *progress);
void ps2_lmedia_build_cancel(void);

#ifdef __cplusplus
}
#endif

#endif
