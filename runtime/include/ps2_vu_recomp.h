#ifndef PS2_VU_RECOMP_H
#define PS2_VU_RECOMP_H

#include "ps2_runtime.h"

typedef struct {
    u32 pc;
    u32 guard;
    u32 stop;
} ps2_vu_exit;

typedef void (*ps2_vu_recomp_fn)(ps2_vu *vu, ps2_vu_exit *st, u32 limit);

typedef struct {
    const char *name;
    const u8 *image;
    u32 size;
    ps2_vu_recomp_fn run;
    const u16 *entries;
    u32 n_entries;
} ps2_vu_recomp_prog;

void ps2_vu1_recomp_register(const ps2_vu_recomp_prog *prog);

#define PS2_VU_RC_MASK (PS2_VU1_MICRO_SIZE - 8u)

static inline int ps2_vu_rc_idle(const ps2_vu *vu) {
    return !vu->fmac_n && !vu->fdiv.on && !vu->efu.on && !vu->ialu_n
           && !vu->vib_cycles;
}

#define PS2_VU_RC_FMAC_VAR(T) u32 m_##T = 0, s_##T = 0, c_##T = 0
#define PS2_VU_RC_Q_VAR(T)    float q_##T = 0.0f; u32 qs_##T = 0
#define PS2_VU_RC_P_VAR(T)    float p_##T = 0.0f

#define PS2_VU_RC_SNAP_FMAC(T)                                                \
    do {                                                                      \
        m_##T = rc_vu->mac_i;                                                 \
        s_##T = rc_vu->status_i;                                              \
        c_##T = rc_vu->clip_i;                                                \
    } while (0)
#define PS2_VU_RC_SNAP_Q(T) do { q_##T = rc_vu->q_i; qs_##T = rc_vu->status_i; } while (0)
#define PS2_VU_RC_SNAP_P(T) do { p_##T = rc_vu->p_i; } while (0)

#define PS2_VU_RC_PUBLISH_CLIP(T) do { rc_vu->clip = c_##T; } while (0)
#define PS2_VU_RC_PUBLISH_STATUS(T)                                           \
    do {                                                                      \
        rc_vu->status = (rc_vu->status & 0x30u) | (s_##T & 0xFC0u)            \
                        | (s_##T & 0xFu);                                     \
        rc_vu->mac = m_##T;                                                   \
    } while (0)
#define PS2_VU_RC_PUBLISH_MAC(T)                                              \
    do {                                                                      \
        rc_vu->status = (rc_vu->status & 0xFF0u) | (s_##T & 0xFu)             \
                        | ((s_##T & 0xFu) << 6);                              \
        rc_vu->mac = m_##T;                                                   \
    } while (0)
#define PS2_VU_RC_PUBLISH_PLAIN(T) do { rc_vu->mac = m_##T; } while (0)
#define PS2_VU_RC_PUBLISH_Q(T)                                                \
    do {                                                                      \
        rc_vu->q = q_##T;                                                     \
        rc_vu->status = (rc_vu->status & 0xFCFu) | (qs_##T & 0xC30u);         \
    } while (0)
#define PS2_VU_RC_PUBLISH_P(T) do { rc_vu->p = p_##T; } while (0)

#define PS2_VU_RC_MOVE_FMAC(TO, FROM)                                         \
    do { m_##TO = m_##FROM; s_##TO = s_##FROM; c_##TO = c_##FROM; } while (0)
#define PS2_VU_RC_MOVE_Q(TO, FROM) do { q_##TO = q_##FROM; qs_##TO = qs_##FROM; } while (0)
#define PS2_VU_RC_MOVE_P(TO, FROM) do { p_##TO = p_##FROM; } while (0)

#define PS2_VU_RC_LOI(UP, LO)                                                 \
    do {                                                                      \
        u32 rc_imm = (LO);                                                    \
        vu_upper(rc_vu, (UP));                                                \
        memcpy(&rc_vu->i, &rc_imm, 4);                                        \
    } while (0)

#define PS2_VU_RC_SAVED(REG, UP, LO, PC, BR)                                  \
    do {                                                                      \
        ps2_vf rc_old = rc_vu->vf[REG], rc_res;                               \
        vu_upper(rc_vu, (UP));                                                \
        rc_res = rc_vu->vf[REG];                                              \
        rc_vu->vf[REG] = rc_old;                                              \
        BR = vu_lower(rc_vu, (LO), (PC));                                     \
        rc_vu->vf[REG] = rc_res;                                              \
    } while (0)

#define PS2_VU_RC_RING(N)                                                     \
    do {                                                                      \
        rc_vu->fmac_rd = 0u;                                                  \
        rc_vu->fmac_wr = (N) & 3u;                                            \
        rc_vu->fmac_n = (N);                                                  \
    } while (0)
#define PS2_VU_RC_FMAC(K, T, AGE, FLAGS, RU, MU, RL, ML)                      \
    do {                                                                      \
        rc_vu->fmac[K].start = rc_vu->cycle - (AGE);                          \
        rc_vu->fmac[K].flagreg = (FLAGS);                                     \
        rc_vu->fmac[K].mac = m_##T;                                           \
        rc_vu->fmac[K].status = s_##T;                                        \
        rc_vu->fmac[K].clip = c_##T;                                          \
        rc_vu->fmac[K].reg_up = (u8)(RU);                                     \
        rc_vu->fmac[K].mask_up = (u8)(MU);                                    \
        rc_vu->fmac[K].reg_lo = (u8)(RL);                                     \
        rc_vu->fmac[K].mask_lo = (u8)(ML);                                    \
    } while (0)
#define PS2_VU_RC_FDIV(T, LEFT)                                               \
    do {                                                                      \
        rc_vu->fdiv.on = 1u;                                                  \
        rc_vu->fdiv.start = rc_vu->cycle;                                     \
        rc_vu->fdiv.lat = (LEFT);                                             \
        rc_vu->fdiv.q = q_##T;                                                \
        rc_vu->fdiv.status = qs_##T;                                          \
    } while (0)
#define PS2_VU_RC_EFU(T, LEFT)                                                \
    do {                                                                      \
        rc_vu->efu.on = 1u;                                                   \
        rc_vu->efu.start = rc_vu->cycle;                                      \
        rc_vu->efu.lat = (LEFT);                                              \
        rc_vu->efu.p = p_##T;                                                 \
    } while (0)
#define PS2_VU_RC_IALU_RING(N)                                                \
    do {                                                                      \
        rc_vu->ialu_rd = 0u;                                                  \
        rc_vu->ialu_wr = (N) & 3u;                                            \
        rc_vu->ialu_n = (N);                                                  \
    } while (0)
#define PS2_VU_RC_IALU(K, LEFT, VI)                                           \
    do {                                                                      \
        rc_vu->ialu[K].start = rc_vu->cycle;                                  \
        rc_vu->ialu[K].lat = (LEFT);                                          \
        rc_vu->ialu[K].vi = (VI);                                             \
    } while (0)

#define PS2_VU_RC_LEAVE(PC)                                                   \
    do {                                                                      \
        rc_st->pc = (PC);                                                     \
        goto rc_exit;                                                         \
    } while (0)

#define PS2_VU_RC_STOP(PC)                                                    \
    do {                                                                      \
        rc_st->pc = (PC);                                                     \
        rc_st->stop = 1u;                                                     \
        goto rc_exit;                                                         \
    } while (0)

#endif
