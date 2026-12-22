#ifndef PS2_VK_HANDOFF_H
#define PS2_VK_HANDOFF_H

#include "ps2_runtime.h"

typedef enum {
    PS2_VK_HANDOFF_PUBLISH = 0,
    PS2_VK_HANDOFF_COALESCE,
    PS2_VK_HANDOFF_WAIT
} ps2_vk_handoff;

typedef struct {
    u32 used;
    u32 capacity;
} ps2_vk_handoff_fill;

#define PS2_VK_HANDOFF_FILLS 5

typedef struct {
    int pending;
    int lockstep;
    ps2_vk_handoff_fill fill[PS2_VK_HANDOFF_FILLS];
} ps2_vk_handoff_in;

ps2_vk_handoff ps2_vk_handoff_decide(const ps2_vk_handoff_in *in);
int ps2_vk_handoff_selftest(void);

#endif
