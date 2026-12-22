#ifndef PS2_VK_TEXSTORE_H
#define PS2_VK_TEXSTORE_H

#include "ps2_runtime.h"

typedef struct {
    u32 rec_seq;
    u32 bytes;
    u32 live;
} ps2_vk_tex_age;

u32 ps2_vk_tex_pick(const ps2_vk_tex_age *tex, u32 n, u32 now_seq, u32 margin,
                    u64 need, u32 *out, u32 max_out);
int ps2_vk_tex_reclaimable(u32 rec_seq, u32 gpu_done_seq);
int ps2_vk_texstore_selftest(void);

#endif
