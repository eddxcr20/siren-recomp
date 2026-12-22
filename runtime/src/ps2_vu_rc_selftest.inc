/* vumicro selftest: programas de los contratos del VU1 recompilado en --vu-test */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"

static const u32 vu_rc_stop_words[8] = {
    0x8000033Cu, 0x01E208E8u, 0x10050007u, 0x400002FFu,
    0x10060003u, 0x000002FFu, 0x8000033Cu, 0x000002FFu,
};
static const u16 vu_rc_stop_entries[2] = {0x0000u, 0x0018u};

static void vu_rc_stop_run(ps2_vu *rc_vu, ps2_vu_exit *rc_st, u32 rc_limit) {
    static void *const rc_tab[4] = {
        &&v0, &&rc_none, &&rc_none, &&v1,
    };
    u32 rc_g = rc_st->guard;
    s64 rc_br = -1, rc_tk = -1;
    PS2_VU_RC_FMAC_VAR(e0);
    PS2_VU_RC_FMAC_VAR(v0p0);
    if (!ps2_vu_rc_idle(rc_vu)) goto rc_none;
    goto *rc_tab[rc_st->pc >> 3];
rc_none:
    goto rc_exit;
v0:
    if (PS2_UNLIKELY(rc_g + 3u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0000u);
    }
    rc_g += 3u;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x01E208E8u);
    PS2_VU_RC_SNAP_FMAC(v0p0);
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x400002FFu);
    (void)vu_lower(rc_vu, 0x10050007u, 0x0010u);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10060003u, 0x0018u);
    PS2_VU_RC_MOVE_FMAC(e0, v0p0);
    PS2_VU_RC_RING(1u);
    PS2_VU_RC_FMAC(0u, e0, 2u, 0x20000u, 3u, 15u, 0u, 0u);
    PS2_VU_RC_STOP(0x0018u);
v1:
    if (PS2_UNLIKELY(rc_g + 1u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0018u);
    }
    rc_g += 1u;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x000002FFu);
    PS2_VU_RC_LEAVE(0x0020u);
rc_exit:
    rc_st->guard = rc_g;
    (void)rc_br;
    (void)rc_tk;
}

static const u32 vu_rc_loop_words[6] = {
    0x10010801u, 0x000002FFu, 0x400007FEu, 0x000002FFu,
    0x8000033Cu, 0x01E12128u,
};
static const u16 vu_rc_loop_entries[1] = {0x0000u};

static void vu_rc_loop_run(ps2_vu *rc_vu, ps2_vu_exit *rc_st, u32 rc_limit) {
    static void *const rc_tab[3] = {
        &&v0, &&rc_none, &&rc_none,
    };
    u32 rc_g = rc_st->guard;
    s64 rc_br = -1, rc_tk = -1;
    PS2_VU_RC_FMAC_VAR(e0);
    PS2_VU_RC_FMAC_VAR(v0p2);
    PS2_VU_RC_FMAC_VAR(v1p2);
    if (!ps2_vu_rc_idle(rc_vu)) goto rc_none;
    goto *rc_tab[rc_st->pc >> 3];
rc_none:
    goto rc_exit;
v0:
    if (PS2_UNLIKELY(rc_g + 3u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0000u);
    }
    rc_g += 3u;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10010801u, 0x0008u);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x400007FEu, 0x0010u);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 0u;
    vu_upper(rc_vu, 0x01E12128u);
    PS2_VU_RC_SNAP_FMAC(v0p2);
    PS2_VU_RC_MOVE_FMAC(e0, v0p2);
    goto v1;
v1:
    if (PS2_UNLIKELY(rc_g + 3u > rc_limit)) {
        PS2_VU_RC_RING(1u);
        PS2_VU_RC_FMAC(0u, e0, 0u, 0x20000u, 4u, 15u, 0u, 0u);
        PS2_VU_RC_LEAVE(0x0000u);
    }
    rc_g += 3u;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10010801u, 0x0008u);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x400007FEu, 0x0010u);
    rc_vu->cycle += 2u;
    rc_vu->vib_cycles = 0u;
    PS2_VU_RC_PUBLISH_MAC(e0);
    vu_upper(rc_vu, 0x01E12128u);
    PS2_VU_RC_SNAP_FMAC(v1p2);
    PS2_VU_RC_MOVE_FMAC(e0, v1p2);
    goto v1;
rc_exit:
    rc_st->guard = rc_g;
    (void)rc_br;
    (void)rc_tk;
}

static const u32 vu_rc_leave_words[4] = {
    0x8000033Cu, 0x01E208E8u, 0x10050007u, 0x000002FFu,
};
static const u16 vu_rc_leave_entries[1] = {0x0000u};

static void vu_rc_leave_run(ps2_vu *rc_vu, ps2_vu_exit *rc_st, u32 rc_limit) {
    static void *const rc_tab[2] = {
        &&v0, &&rc_none,
    };
    u32 rc_g = rc_st->guard;
    s64 rc_br = -1, rc_tk = -1;
    PS2_VU_RC_FMAC_VAR(e0);
    PS2_VU_RC_FMAC_VAR(v0p0);
    if (!ps2_vu_rc_idle(rc_vu)) goto rc_none;
    goto *rc_tab[rc_st->pc >> 3];
rc_none:
    goto rc_exit;
v0:
    if (PS2_UNLIKELY(rc_g + 2u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0000u);
    }
    rc_g += 2u;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x01E208E8u);
    PS2_VU_RC_SNAP_FMAC(v0p0);
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10050007u, 0x0010u);
    PS2_VU_RC_MOVE_FMAC(e0, v0p0);
    PS2_VU_RC_RING(1u);
    PS2_VU_RC_FMAC(0u, e0, 1u, 0x20000u, 3u, 15u, 0u, 0u);
    PS2_VU_RC_LEAVE(0x0010u);
rc_exit:
    rc_st->guard = rc_g;
    (void)rc_br;
    (void)rc_tk;
}

static const u32 vu_rc_call_words[14] = {
    0x420F0003u, 0x000002FFu, 0x10020005u, 0x000002FFu,
    0x10031001u, 0x400002FFu, 0x8000033Cu, 0x000002FFu,
    0x10040009u, 0x01E2096Au, 0x48007800u, 0x000002FFu,
    0x10042001u, 0x000002FFu,
};
static const u16 vu_rc_call_entries[2] = {0x0000u, 0x0020u};

static void vu_rc_call_run(ps2_vu *rc_vu, ps2_vu_exit *rc_st, u32 rc_limit) {
    static void *const rc_tab[7] = {
        &&v0, &&rc_none, &&rc_none, &&rc_none, &&v1, &&rc_none, &&rc_none,
    };
    u32 rc_g = rc_st->guard;
    s64 rc_br = -1, rc_tk = -1;
    PS2_VU_RC_FMAC_VAR(e0);
    PS2_VU_RC_FMAC_VAR(v1p0);
    PS2_VU_RC_FMAC_VAR(v2p0);
    if (!ps2_vu_rc_idle(rc_vu)) goto rc_none;
    goto *rc_tab[rc_st->pc >> 3];
rc_none:
    goto rc_exit;
v0:
    if (PS2_UNLIKELY(rc_g + 2u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0000u);
    }
    rc_g += 2u;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x420F0003u, 0x0008u);
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10020005u, 0x0010u);
    goto v2;
v1:
    if (PS2_UNLIKELY(rc_g + 3u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0020u);
    }
    rc_g += 3u;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x01E2096Au);
    (void)vu_lower(rc_vu, 0x10040009u, 0x0028u);
    PS2_VU_RC_SNAP_FMAC(v1p0);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    rc_br = vu_lower(rc_vu, 0x48007800u, 0x0030u);
    rc_tk = rc_br;
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 0u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10042001u, 0x0038u);
    PS2_VU_RC_MOVE_FMAC(e0, v1p0);
    switch ((u32)rc_tk & PS2_VU_RC_MASK) {
    case 0x0010u: goto v3;
    default: break;
    }
    PS2_VU_RC_RING(1u);
    PS2_VU_RC_FMAC(0u, e0, 2u, 0x20000u, 5u, 15u, 0u, 0u);
    PS2_VU_RC_LEAVE((u32)rc_tk & PS2_VU_RC_MASK);
v2:
    if (PS2_UNLIKELY(rc_g + 3u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0020u);
    }
    rc_g += 3u;
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x01E2096Au);
    (void)vu_lower(rc_vu, 0x10040009u, 0x0028u);
    PS2_VU_RC_SNAP_FMAC(v2p0);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    rc_br = vu_lower(rc_vu, 0x48007800u, 0x0030u);
    rc_tk = rc_br;
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 0u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10042001u, 0x0038u);
    PS2_VU_RC_MOVE_FMAC(e0, v2p0);
    switch ((u32)rc_tk & PS2_VU_RC_MASK) {
    case 0x0010u: goto v3;
    default: break;
    }
    PS2_VU_RC_RING(1u);
    PS2_VU_RC_FMAC(0u, e0, 2u, 0x20000u, 5u, 15u, 0u, 0u);
    PS2_VU_RC_LEAVE((u32)rc_tk & PS2_VU_RC_MASK);
v3:
    if (PS2_UNLIKELY(rc_g + 2u > rc_limit)) {
        PS2_VU_RC_RING(1u);
        PS2_VU_RC_FMAC(0u, e0, 2u, 0x20000u, 5u, 15u, 0u, 0u);
        PS2_VU_RC_LEAVE(0x0010u);
    }
    rc_g += 2u;
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x400002FFu);
    (void)vu_lower(rc_vu, 0x10031001u, 0x0018u);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    PS2_VU_RC_PUBLISH_MAC(e0);
    vu_upper(rc_vu, 0x000002FFu);
    PS2_VU_RC_STOP(0x0020u);
rc_exit:
    rc_st->guard = rc_g;
    (void)rc_br;
    (void)rc_tk;
}

static const u32 vu_rc_count_words[14] = {
    0x10010003u, 0x000002FFu, 0x12010801u, 0x000002FFu,
    0x8000033Cu, 0x000002FFu, 0x52000FFDu, 0x000002FFu,
    0x10021001u, 0x000002FFu, 0x10030001u, 0x400002FFu,
    0x8000033Cu, 0x000002FFu,
};
static const u16 vu_rc_count_entries[1] = {0x0000u};

static void vu_rc_count_run(ps2_vu *rc_vu, ps2_vu_exit *rc_st, u32 rc_limit) {
    static void *const rc_tab[7] = {
        &&v0, &&rc_none, &&rc_none, &&rc_none, &&rc_none, &&rc_none, &&rc_none,
    };
    u32 rc_g = rc_st->guard;
    s64 rc_br = -1, rc_tk = -1;
    if (!ps2_vu_rc_idle(rc_vu)) goto rc_none;
    goto *rc_tab[rc_st->pc >> 3];
rc_none:
    goto rc_exit;
v0:
    if (PS2_UNLIKELY(rc_g + 5u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0000u);
    }
    rc_g += 5u;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10010003u, 0x0008u);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x12010801u, 0x0010u);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 0u;
    vu_upper(rc_vu, 0x000002FFu);
    rc_br = vu_lower(rc_vu, 0x52000FFDu, 0x0020u);
    rc_tk = rc_br;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10021001u, 0x0028u);
    if (rc_tk >= 0) goto v1;
    goto v2;
v1:
    if (PS2_UNLIKELY(rc_g + 4u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0008u);
    }
    rc_g += 4u;
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x12010801u, 0x0010u);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 0u;
    vu_upper(rc_vu, 0x000002FFu);
    rc_br = vu_lower(rc_vu, 0x52000FFDu, 0x0020u);
    rc_tk = rc_br;
    rc_vu->cycle += 1u;
    vu_upper(rc_vu, 0x000002FFu);
    (void)vu_lower(rc_vu, 0x10021001u, 0x0028u);
    if (rc_tk >= 0) goto v1;
    goto v2;
v2:
    if (PS2_UNLIKELY(rc_g + 2u > rc_limit)) {
        PS2_VU_RC_LEAVE(0x0028u);
    }
    rc_g += 2u;
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x400002FFu);
    (void)vu_lower(rc_vu, 0x10030001u, 0x0030u);
    rc_vu->cycle += 1u;
    rc_vu->vib_cycles = 1u;
    vu_upper(rc_vu, 0x000002FFu);
    PS2_VU_RC_STOP(0x0038u);
rc_exit:
    rc_st->guard = rc_g;
    (void)rc_br;
    (void)rc_tk;
}

#pragma GCC diagnostic pop
