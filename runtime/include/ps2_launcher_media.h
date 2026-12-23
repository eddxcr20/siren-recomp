#ifndef PS2_LAUNCHER_MEDIA_H
#define PS2_LAUNCHER_MEDIA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PS2_LMEDIA_W = 640, PS2_LMEDIA_H = 480 };

void ps2_lmedia_start(void);
void ps2_lmedia_stop(void);
int  ps2_lmedia_take_frame(uint8_t *rgba, unsigned *serial, float *fade);
int  ps2_lmedia_take_logo(uint8_t **rgba, int *w, int *h);

#ifdef __cplusplus
}
#endif

#endif
