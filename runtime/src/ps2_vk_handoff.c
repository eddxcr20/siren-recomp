#include "ps2_vk_handoff.h"

ps2_vk_handoff ps2_vk_handoff_decide(const ps2_vk_handoff_in *in) {
    u32 i;
    if (!in->pending) return PS2_VK_HANDOFF_PUBLISH;
    if (in->lockstep) return PS2_VK_HANDOFF_WAIT;
    for (i = 0; i < PS2_VK_HANDOFF_FILLS; i++)
        if (in->fill[i].used > in->fill[i].capacity / 2u)
            return PS2_VK_HANDOFF_WAIT;
    return PS2_VK_HANDOFF_COALESCE;
}

static int handoff_fail;

static void handoff_expect(const char *what, ps2_vk_handoff got,
                           ps2_vk_handoff want) {
    static const char *names[] = { "publish", "coalesce", "wait" };
    if (got == want) {
        ps2_log("  ok   %s", what);
        return;
    }
    handoff_fail = 1;
    ps2_log("  FAIL %s: got %s, want %s", what, names[got], names[want]);
}

static ps2_vk_handoff_in handoff_in(int pending, int lockstep) {
    ps2_vk_handoff_in in;
    u32 i;
    in.pending = pending;
    in.lockstep = lockstep;
    for (i = 0; i < PS2_VK_HANDOFF_FILLS; i++) {
        in.fill[i].used = 0;
        in.fill[i].capacity = 1000;
    }
    return in;
}

int ps2_vk_handoff_selftest(void) {
    ps2_vk_handoff_in in;
    handoff_fail = 0;
    ps2_log("---- display-list handoff self-test ----");

    in = handoff_in(0, 0);
    in.fill[0].used = 900;
    handoff_expect("renderer idle: the field is published",
                   ps2_vk_handoff_decide(&in), PS2_VK_HANDOFF_PUBLISH);

    in = handoff_in(1, 0);
    in.fill[0].used = 300;
    in.fill[1].used = 500;
    handoff_expect("renderer behind, list half full or less: the field joins "
                   "the open list instead of replacing the pending one",
                   ps2_vk_handoff_decide(&in), PS2_VK_HANDOFF_COALESCE);

    in = handoff_in(1, 0);
    in.fill[1].used = 501;
    handoff_expect("renderer behind, vertex store past half: wait for the "
                   "renderer so the next field cannot overflow",
                   ps2_vk_handoff_decide(&in), PS2_VK_HANDOFF_WAIT);

    in = handoff_in(1, 0);
    in.fill[PS2_VK_HANDOFF_FILLS - 1].used = 999;
    handoff_expect("renderer behind, any store past half: wait",
                   ps2_vk_handoff_decide(&in), PS2_VK_HANDOFF_WAIT);

    in = handoff_in(1, 0);
    in.fill[2].capacity = 0;
    handoff_expect("a store that does not exist does not force a wait",
                   ps2_vk_handoff_decide(&in), PS2_VK_HANDOFF_COALESCE);

    in = handoff_in(1, 1);
    handoff_expect("lockstep: always wait for the renderer",
                   ps2_vk_handoff_decide(&in), PS2_VK_HANDOFF_WAIT);

    in = handoff_in(0, 1);
    handoff_expect("lockstep with the renderer idle: publish",
                   ps2_vk_handoff_decide(&in), PS2_VK_HANDOFF_PUBLISH);

    ps2_log("display-list handoff self-test: %s",
            handoff_fail ? "FAILED" : "passed");
    return handoff_fail;
}
