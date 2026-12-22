#include "ps2_vk_texstore.h"
#include <stdlib.h>

typedef struct {
    u32 age;
    u32 index;
} tex_victim;

static int older_first(const void *a, const void *b) {
    u32 x = ((const tex_victim *)a)->age, y = ((const tex_victim *)b)->age;
    if (x != y) return x < y ? 1 : -1;
    return ((const tex_victim *)a)->index < ((const tex_victim *)b)->index ? -1 : 1;
}

u32 ps2_vk_tex_pick(const ps2_vk_tex_age *tex, u32 n, u32 now_seq, u32 margin,
                    u64 need, u32 *out, u32 max_out) {
    tex_victim *list;
    u32 i, found = 0, picked = 0;
    u64 freed = 0;
    if (!n || !max_out) return 0;
    list = (tex_victim *)malloc((size_t)n * sizeof *list);
    if (!list) return 0;
    for (i = 0; i < n; i++) {
        u32 age = now_seq - tex[i].rec_seq;
        if (!tex[i].live || age < margin || age >= 0x80000000u) continue;
        list[found].age = age;
        list[found].index = i;
        found++;
    }
    qsort(list, found, sizeof *list, older_first);
    for (i = 0; i < found && picked < max_out && freed < need; i++) {
        out[picked++] = list[i].index;
        freed += tex[list[i].index].bytes;
    }
    free(list);
    return picked;
}

int ps2_vk_tex_reclaimable(u32 rec_seq, u32 gpu_done_seq) {
    return (s32)(gpu_done_seq - rec_seq) >= 0;
}

static int texstore_fail;

static void texstore_expect(const char *what, u32 got, u32 want) {
    if (got == want) {
        ps2_log("  ok   %s", what);
        return;
    }
    texstore_fail = 1;
    ps2_log("  FAIL %s: got %u, want %u", what, got, want);
}

static ps2_vk_tex_age tex_age(u32 rec_seq, u32 bytes, u32 live) {
    ps2_vk_tex_age t;
    t.rec_seq = rec_seq;
    t.bytes = bytes;
    t.live = live;
    return t;
}

int ps2_vk_texstore_selftest(void) {
    ps2_vk_tex_age tex[6];
    u32 out[6], n;
    texstore_fail = 0;
    ps2_log("---- decoded-texture store eviction self-test ----");

    tex[0] = tex_age(10, 100, 1);
    tex[1] = tex_age(4, 100, 1);
    tex[2] = tex_age(7, 100, 1);
    tex[3] = tex_age(19, 100, 1);
    tex[4] = tex_age(2, 100, 0);
    tex[5] = tex_age(5, 100, 1);
    n = ps2_vk_tex_pick(tex, 6, 20, 4, 250, out, 6);
    texstore_expect("the least recently used go first, until the bytes asked "
                    "for are free: three of 100 bytes for 250", n, 3);
    texstore_expect("  first the one last used in list 4", n > 0 ? out[0] : 99, 1);
    texstore_expect("  then list 5", n > 1 ? out[1] : 99, 5);
    texstore_expect("  then list 7", n > 2 ? out[2] : 99, 2);

    n = ps2_vk_tex_pick(tex, 6, 20, 4, 10000, out, 6);
    texstore_expect("a texture used in the last lists stays: list 19 is "
                    "inside the margin of 4 from list 20, and list 10 is not",
                    n, 4);

    n = ps2_vk_tex_pick(tex, 6, 20, 4, 10000, out, 2);
    texstore_expect("no more victims than the caller has room for", n, 2);

    n = ps2_vk_tex_pick(tex, 6, 8, 4, 100, out, 6);
    texstore_expect("a texture already retired is not picked again", n, 1);
    texstore_expect("  the oldest live one is", n ? out[0] : 99, 1);

    n = ps2_vk_tex_pick(tex, 6, 5, 4, 100, out, 6);
    texstore_expect("nothing old enough: nothing is picked", n, 0);

    tex[0] = tex_age(0xFFFFFFF0u, 100, 1);
    n = ps2_vk_tex_pick(tex, 1, 0x10u, 4, 100, out, 6);
    texstore_expect("ages survive the sequence wrapping around", n, 1);

    texstore_expect("a texture whose last list the GPU finished can be freed",
                    (u32)ps2_vk_tex_reclaimable(30, 30), 1);
    texstore_expect("one a list the GPU has not finished still uses cannot",
                    (u32)ps2_vk_tex_reclaimable(31, 30), 0);
    texstore_expect("reclaiming also survives the sequence wrapping around",
                    (u32)ps2_vk_tex_reclaimable(0xFFFFFFFEu, 3u), 1);

    ps2_log("decoded-texture store eviction self-test: %s",
            texstore_fail ? "FAILED" : "passed");
    return texstore_fail;
}
