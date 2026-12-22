#ifndef PS2_VU_EXEC_H
#define PS2_VU_EXEC_H

#include "ps2_runtime.h"
#include <math.h>
#include <string.h>

#ifndef VU_EXEC_FN
#define VU_EXEC_FN static
#endif

void ps2_vu_xgkick(ps2_vu *vu, u32 vi);
void ps2_vu_lower_diag(u32 ins);
void ps2_vu_lower_unknown(u32 op, u32 ins);
void ps2_vu_branch_seen(u32 pc, int taken);

VU_EXEC_FN float ps2_sqrtf(float a)  { return sqrtf(a); }
VU_EXEC_FN float ps2_sinf(float a)   { return sinf(a); }
VU_EXEC_FN float ps2_atanf(float a)  { return atanf(a); }
VU_EXEC_FN float ps2_atan2f(float y, float x) { return atan2f(y, x); }
VU_EXEC_FN float ps2_expf(float a)   { return expf(a); }

#if !defined(PS2_VU_SCALAR) \
    && (defined(__SSE2__) || defined(__x86_64__) || defined(_M_X64))
#  include <emmintrin.h>
#  define VU_SIMD 1
typedef __m128 vu_f4;
#else
#  define VU_SIMD 0
typedef struct { float f[4]; } vu_f4;
#endif

static const u32 vu_dest_mask[16][4] __attribute__((aligned(16))) = {
    {0,0,0,0},                   {0,0,0,~0u},
    {0,0,~0u,0},                 {0,0,~0u,~0u},
    {0,~0u,0,0},                 {0,~0u,0,~0u},
    {0,~0u,~0u,0},               {0,~0u,~0u,~0u},
    {~0u,0,0,0},                 {~0u,0,0,~0u},
    {~0u,0,~0u,0},               {~0u,0,~0u,~0u},
    {~0u,~0u,0,0},               {~0u,~0u,0,~0u},
    {~0u,~0u,~0u,0},             {~0u,~0u,~0u,~0u}
};

static const u8 vu_rev4[16] = {
    0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15
};

#if VU_SIMD

#define VU_EXP  0x7F800000u
#define VU_SIGN 0x80000000u
#define VU_ABS  0x7FFFFFFFu
#define VU_FMAX 0x7F7FFFFFu

PS2_INLINE __m128 vu_ftz4(__m128 x) {
    __m128i xi = _mm_castps_si128(x);
    __m128i den = _mm_cmpeq_epi32(_mm_and_si128(xi, _mm_set1_epi32((int)VU_EXP)),
                                  _mm_setzero_si128());
    return _mm_castsi128_ps(
        _mm_andnot_si128(_mm_and_si128(den, _mm_set1_epi32((int)VU_ABS)), xi));
}

PS2_INLINE __m128 vu_clamp4(__m128 r) {
    __m128i ri = _mm_castps_si128(r);
    __m128i ab = _mm_and_si128(ri, _mm_set1_epi32((int)VU_ABS));
    __m128i big = _mm_cmpgt_epi32(ab, _mm_set1_epi32((int)VU_FMAX));
    __m128i nan = _mm_cmpgt_epi32(ab, _mm_set1_epi32((int)VU_EXP));
    __m128i sgn = _mm_and_si128(ri, _mm_set1_epi32((int)VU_SIGN));
    __m128i sat = _mm_or_si128(_mm_andnot_si128(nan, sgn),
                               _mm_set1_epi32((int)VU_FMAX));
    return _mm_castsi128_ps(
        _mm_or_si128(_mm_and_si128(big, sat), _mm_andnot_si128(big, ri)));
}

PS2_INLINE vu_f4 vu_ld(const ps2_vf *v) {
    return _mm_load_ps(v->f);
}
PS2_INLINE vu_f4 vu_set1(float f)      { return _mm_set1_ps(f); }
PS2_INLINE vu_f4 vu_add4(vu_f4 a, vu_f4 b) {
    return vu_clamp4(_mm_add_ps(vu_ftz4(a), vu_ftz4(b)));
}
PS2_INLINE vu_f4 vu_sub4(vu_f4 a, vu_f4 b) {
    return vu_clamp4(_mm_sub_ps(vu_ftz4(a), vu_ftz4(b)));
}
PS2_INLINE vu_f4 vu_mul4(vu_f4 a, vu_f4 b) {
    return vu_clamp4(_mm_mul_ps(vu_ftz4(a), vu_ftz4(b)));
}
PS2_INLINE vu_f4 vu_select4(vu_f4 a, vu_f4 b, int minimum) {
    __m128i x = _mm_castps_si128(a), y = _mm_castps_si128(b);
    __m128i mask = _mm_set1_epi32(0x7FFFFFFF);
    __m128i kx = _mm_xor_si128(x, _mm_and_si128(_mm_srai_epi32(x, 31), mask));
    __m128i ky = _mm_xor_si128(y, _mm_and_si128(_mm_srai_epi32(y, 31), mask));
    __m128i take = minimum ? _mm_cmpgt_epi32(ky, kx) : _mm_cmpgt_epi32(kx, ky);
    return _mm_castsi128_ps(_mm_or_si128(_mm_and_si128(take, x), _mm_andnot_si128(take, y)));
}
PS2_INLINE vu_f4 vu_max4(vu_f4 a, vu_f4 b) { return vu_select4(a, b, 0); }
PS2_INLINE vu_f4 vu_min4(vu_f4 a, vu_f4 b) { return vu_select4(a, b, 1); }

PS2_INLINE vu_f4 vu_madd4(vu_f4 acc, vu_f4 a, vu_f4 b) {
    return vu_clamp4(_mm_add_ps(acc, vu_mul4(a, b)));
}
PS2_INLINE vu_f4 vu_msub4(vu_f4 acc, vu_f4 a, vu_f4 b) {
    return vu_clamp4(_mm_sub_ps(acc, vu_mul4(a, b)));
}

PS2_INLINE vu_f4 vu_itof4(const ps2_vf *s, int sh) {
    return _mm_mul_ps(_mm_cvtepi32_ps(_mm_load_si128((const __m128i *)s->u)),
                      _mm_set1_ps(1.0f / (float)(1u << sh)));
}

PS2_INLINE vu_f4 vu_ftoi4(const ps2_vf *s, int sh) {
    __m128 x = _mm_mul_ps(_mm_load_ps(s->f), _mm_set1_ps((float)(1u << sh)));
    __m128i t = _mm_cvttps_epi32(x);
    __m128i bad = _mm_cmpeq_epi32(t, _mm_set1_epi32((int)0x80000000));
    __m128i neg = _mm_srai_epi32(_mm_castps_si128(x), 31);
    __m128i sat = _mm_or_si128(_mm_and_si128(neg, _mm_set1_epi32((int)0x80000000)),
                               _mm_andnot_si128(neg, _mm_set1_epi32(0x7FFFFFFF)));
    return _mm_castsi128_ps(_mm_or_si128(_mm_and_si128(bad, sat),
                                         _mm_andnot_si128(bad, t)));
}

PS2_INLINE vu_f4 vu_abs4(vu_f4 a) {
    return _mm_and_ps(a, _mm_castsi128_ps(_mm_set1_epi32((int)VU_ABS)));
}
PS2_INLINE vu_f4 vu_perm_yzx(vu_f4 v) {
    return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1));
}
PS2_INLINE vu_f4 vu_perm_zxy(vu_f4 v) {
    return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 1, 0, 2));
}

PS2_INLINE void vu_blend(ps2_vf *d, int dest, vu_f4 v) {
    if (dest == 0xF) { _mm_store_ps(d->f, v); return; }
    {
        __m128 m = _mm_load_ps((const float *)vu_dest_mask[dest]);
        _mm_store_ps(d->f, _mm_or_ps(_mm_and_ps(m, v),
                                     _mm_andnot_ps(m, _mm_load_ps(d->f))));
    }
}

PS2_INLINE u32 vu_mac4(vu_f4 v, u32 dest) {
    __m128i vi = _mm_castps_si128(v);
    u32 z = vu_rev4[_mm_movemask_ps(_mm_castsi128_ps(
                _mm_cmpeq_epi32(_mm_and_si128(vi, _mm_set1_epi32((int)VU_ABS)),
                                _mm_setzero_si128())))];
    u32 s = vu_rev4[_mm_movemask_ps(v)];
    return (z & dest) | ((s & dest) << 4);
}

PS2_INLINE float vu_lane(vu_f4 v, int i) {
    ps2_vf t;
    _mm_store_ps(t.f, v);
    return t.f[i];
}

#else

PS2_INLINE vu_f4 vu_ld(const ps2_vf *v) {
    vu_f4 r; int i; for (i = 0; i < 4; i++) r.f[i] = v->f[i]; return r;
}
PS2_INLINE vu_f4 vu_set1(float f) {
    vu_f4 r; int i; for (i = 0; i < 4; i++) r.f[i] = f; return r;
}
#define VU_BIN(name, expr) \
    PS2_INLINE vu_f4 name(vu_f4 a, vu_f4 b) { \
        vu_f4 r; int i; for (i = 0; i < 4; i++) { \
            float x = a.f[i], y = b.f[i]; r.f[i] = (expr); } return r; }
VU_BIN(vu_add4, ps2_fadd(x, y))
VU_BIN(vu_sub4, ps2_fsub(x, y))
VU_BIN(vu_mul4, ps2_fmul(x, y))
VU_BIN(vu_max4, ps2_vu_select(x, y, 0))
VU_BIN(vu_min4, ps2_vu_select(x, y, 1))
#undef VU_BIN
PS2_INLINE vu_f4 vu_madd4(vu_f4 acc, vu_f4 a, vu_f4 b) {
    return vu_add4(acc, vu_mul4(a, b));
}
PS2_INLINE vu_f4 vu_msub4(vu_f4 acc, vu_f4 a, vu_f4 b) {
    return vu_sub4(acc, vu_mul4(a, b));
}
PS2_INLINE vu_f4 vu_itof4(const ps2_vf *s, int sh) {
    vu_f4 r; int i;
    float sc = 1.0f / (float)(1u << sh);
    for (i = 0; i < 4; i++) r.f[i] = (float)s->s[i] * sc;
    return r;
}
PS2_INLINE vu_f4 vu_ftoi4(const ps2_vf *s, int sh) {
    vu_f4 r; int i;
    float sc = (float)(1u << sh);
    for (i = 0; i < 4; i++) {
        s32 v = ps2_cvt_w_s(s->f[i] * sc);
        memcpy(&r.f[i], &v, 4);
    }
    return r;
}
PS2_INLINE vu_f4 vu_abs4(vu_f4 a) {
    vu_f4 r; int i;
    for (i = 0; i < 4; i++) { u32 u; memcpy(&u, &a.f[i], 4); u &= 0x7FFFFFFFu;
                              memcpy(&r.f[i], &u, 4); }
    return r;
}
PS2_INLINE void vu_blend(ps2_vf *d, int dest, vu_f4 v) {
    int i;
    for (i = 0; i < 4; i++) if ((dest >> (3 - i)) & 1) d->f[i] = v.f[i];
}
PS2_INLINE u32 vu_mac4(vu_f4 v, u32 dest) {
    u32 mac = 0; int i;
    for (i = 0; i < 4; i++) {
        u32 u, bit = (u32)(3 - i);
        if (!((dest >> (3 - i)) & 1)) continue;
        memcpy(&u, &v.f[i], 4);
        if ((u & 0x7FFFFFFFu) == 0u) mac |= 1u << bit;
        if (u & 0x80000000u)         mac |= 1u << (4u + bit);
    }
    return mac;
}
PS2_INLINE float vu_lane(vu_f4 v, int i) { return v.f[i]; }
PS2_INLINE vu_f4 vu_perm_yzx(vu_f4 v) {
    vu_f4 r; r.f[0] = v.f[1]; r.f[1] = v.f[2]; r.f[2] = v.f[0]; r.f[3] = v.f[3];
    return r;
}
PS2_INLINE vu_f4 vu_perm_zxy(vu_f4 v) {
    vu_f4 r; r.f[0] = v.f[2]; r.f[1] = v.f[0]; r.f[2] = v.f[1]; r.f[3] = v.f[3];
    return r;
}

#endif

PS2_INLINE void vu_wr(ps2_vu *vu, int reg, int dest, vu_f4 v) {
    if (reg == 0) return;
    vu_blend(&vu->vf[reg], dest, v);
}

VU_EXEC_FN void vu_store(ps2_vu *vu, int reg, int dest, const float v[4]) {
    ps2_vf *d;
    if (reg == 0) return;
    d = &vu->vf[reg];
    if (dest & 8) d->f[0] = v[0];
    if (dest & 4) d->f[1] = v[1];
    if (dest & 2) d->f[2] = v[2];
    if (dest & 1) d->f[3] = v[3];
}

VU_EXEC_FN void vu_flags_from_mac(ps2_vu *vu, u32 mac) {
    u32 st = 0;
    if (mac & 0x000Fu) st |= 1u << 0;
    if (mac & 0x00F0u) st |= 1u << 1;
    if (mac & 0x0F00u) st |= 1u << 2;
    if (mac & 0xF000u) st |= 1u << 3;
    vu->mac_i = mac;
    vu->status_i = st;
}

VU_EXEC_FN void vu_set_flags(ps2_vu *vu, u32 dest, vu_f4 r) {
    vu_flags_from_mac(vu, vu_mac4(r, dest));
}

VU_EXEC_FN void vu_set_flags_xyz(ps2_vu *vu, vu_f4 r) {
    vu_flags_from_mac(vu, (vu->mac_i & 0x1111u) | vu_mac4(r, 0xEu));
}

VU_EXEC_FN void vu_clip(ps2_vu *vu, int fs, int ft) {
    s32 w = vu->vf[ft].s[3];
    s32 lim = (w & 0x7F800000) ? (w & 0x7FFFFFFF) : 0x007FFFFF;
    u32 c = vu->clip_i << 6;
    int i;
    for (i = 0; i < 3; i++) {
        s32 v = vu->vf[fs].s[i];
        if (v > lim) c |= 1u << (i * 2);
        if ((s32)((u32)v ^ 0x80000000u) > lim) c |= 1u << (i * 2 + 1);
    }
    vu->clip_i = c & 0xFFFFFFu;
}

VU_EXEC_FN void vu_upper(ps2_vu *vu, u32 ins) {
    u32 funct = ins & 0x3Fu;
    u32 dest = (ins >> 21) & 0xFu;
    int ft = (int)((ins >> 16) & 0x1Fu);
    int fs = (int)((ins >> 11) & 0x1Fu);
    int fd = (int)((ins >> 6) & 0x1Fu);
    int bc = (int)(ins & 3u);
    vu_f4 r;
    int set_flags = 1;

    if ((funct & 0x3Cu) == 0x3Cu) {
        u32 sub = (ins & 3u) | ((ins >> 4) & 0x7Cu);
        switch (sub) {
        case 0x00: case 0x01: case 0x02: case 0x03:
            r = vu_add4(vu_ld(&vu->vf[fs]), vu_set1(vu->vf[ft].f[bc]));
            goto store_acc;
        case 0x04: case 0x05: case 0x06: case 0x07:
            r = vu_sub4(vu_ld(&vu->vf[fs]), vu_set1(vu->vf[ft].f[bc]));
            goto store_acc;
        case 0x08: case 0x09: case 0x0A: case 0x0B:
            r = vu_madd4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]),
                         vu_set1(vu->vf[ft].f[bc]));
            goto store_acc;
        case 0x0C: case 0x0D: case 0x0E: case 0x0F:
            r = vu_msub4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]),
                         vu_set1(vu->vf[ft].f[bc]));
            goto store_acc;
        case 0x10: case 0x11: case 0x12: case 0x13: {
            static const int sh[4] = {0, 4, 12, 15};
            vu_wr(vu, ft, (int)dest, vu_itof4(&vu->vf[fs], sh[sub & 3]));
            return;
        }
        case 0x14: case 0x15: case 0x16: case 0x17: {
            static const int sh[4] = {0, 4, 12, 15};
            vu_wr(vu, ft, (int)dest, vu_ftoi4(&vu->vf[fs], sh[sub & 3]));
            return;
        }
        case 0x18: case 0x19: case 0x1A: case 0x1B:
            r = vu_mul4(vu_ld(&vu->vf[fs]), vu_set1(vu->vf[ft].f[bc]));
            goto store_acc;
        case 0x1C:
            r = vu_mul4(vu_ld(&vu->vf[fs]), vu_set1(vu->q));
            goto store_acc;
        case 0x1D:
            vu_wr(vu, ft, (int)dest, vu_abs4(vu_ld(&vu->vf[fs])));
            return;
        case 0x1E:
            r = vu_mul4(vu_ld(&vu->vf[fs]), vu_set1(vu->i));
            goto store_acc;
        case 0x1F:
            vu_clip(vu, fs, ft);
            return;
        case 0x20: r = vu_add4(vu_ld(&vu->vf[fs]), vu_set1(vu->q)); goto store_acc;
        case 0x21: r = vu_madd4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_set1(vu->q)); goto store_acc;
        case 0x22: r = vu_add4(vu_ld(&vu->vf[fs]), vu_set1(vu->i)); goto store_acc;
        case 0x23: r = vu_madd4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_set1(vu->i)); goto store_acc;
        case 0x24: r = vu_sub4(vu_ld(&vu->vf[fs]), vu_set1(vu->q)); goto store_acc;
        case 0x25: r = vu_msub4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_set1(vu->q)); goto store_acc;
        case 0x26: r = vu_sub4(vu_ld(&vu->vf[fs]), vu_set1(vu->i)); goto store_acc;
        case 0x27: r = vu_msub4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_set1(vu->i)); goto store_acc;
        case 0x28: r = vu_add4(vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); goto store_acc;
        case 0x29: r = vu_madd4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); goto store_acc;
        case 0x2A: r = vu_mul4(vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); goto store_acc;
        case 0x2C: r = vu_sub4(vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); goto store_acc;
        case 0x2D: r = vu_msub4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); goto store_acc;
        case 0x2E:
            r = vu_mul4(vu_perm_yzx(vu_ld(&vu->vf[fs])),
                        vu_perm_zxy(vu_ld(&vu->vf[ft])));
            vu_set_flags_xyz(vu, r);
            vu_blend(&vu->acc, 0xE, r);
            return;
        case 0x2F:
            return;
        default:
            return;
        }
    store_acc:
        vu_set_flags(vu, dest, r);
        vu_blend(&vu->acc, (int)dest, r);
        return;
    }

    switch (funct) {
    case 0x00: case 0x01: case 0x02: case 0x03:
        r = vu_add4(vu_ld(&vu->vf[fs]), vu_set1(vu->vf[ft].f[bc]));
        break;
    case 0x04: case 0x05: case 0x06: case 0x07:
        r = vu_sub4(vu_ld(&vu->vf[fs]), vu_set1(vu->vf[ft].f[bc]));
        break;
    case 0x08: case 0x09: case 0x0A: case 0x0B:
        r = vu_madd4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]),
                     vu_set1(vu->vf[ft].f[bc]));
        break;
    case 0x0C: case 0x0D: case 0x0E: case 0x0F:
        r = vu_msub4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]),
                     vu_set1(vu->vf[ft].f[bc]));
        break;
    case 0x10: case 0x11: case 0x12: case 0x13:
        r = vu_max4(vu_ld(&vu->vf[fs]), vu_set1(vu->vf[ft].f[bc]));
        set_flags = 0;
        break;
    case 0x14: case 0x15: case 0x16: case 0x17:
        r = vu_min4(vu_ld(&vu->vf[fs]), vu_set1(vu->vf[ft].f[bc]));
        set_flags = 0;
        break;
    case 0x18: case 0x19: case 0x1A: case 0x1B:
        r = vu_mul4(vu_ld(&vu->vf[fs]), vu_set1(vu->vf[ft].f[bc]));
        break;
    case 0x1C: r = vu_mul4(vu_ld(&vu->vf[fs]), vu_set1(vu->q)); break;
    case 0x1D: r = vu_max4(vu_ld(&vu->vf[fs]), vu_set1(vu->i)); set_flags = 0; break;
    case 0x1E: r = vu_mul4(vu_ld(&vu->vf[fs]), vu_set1(vu->i)); break;
    case 0x1F: r = vu_min4(vu_ld(&vu->vf[fs]), vu_set1(vu->i)); set_flags = 0; break;
    case 0x20: r = vu_add4(vu_ld(&vu->vf[fs]), vu_set1(vu->q)); break;
    case 0x21: r = vu_madd4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_set1(vu->q)); break;
    case 0x22: r = vu_add4(vu_ld(&vu->vf[fs]), vu_set1(vu->i)); break;
    case 0x23: r = vu_madd4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_set1(vu->i)); break;
    case 0x24: r = vu_sub4(vu_ld(&vu->vf[fs]), vu_set1(vu->q)); break;
    case 0x25: r = vu_msub4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_set1(vu->q)); break;
    case 0x26: r = vu_sub4(vu_ld(&vu->vf[fs]), vu_set1(vu->i)); break;
    case 0x27: r = vu_msub4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_set1(vu->i)); break;
    case 0x28: r = vu_add4(vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); break;
    case 0x29: r = vu_madd4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); break;
    case 0x2A: r = vu_mul4(vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); break;
    case 0x2B: r = vu_max4(vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); set_flags = 0; break;
    case 0x2C: r = vu_sub4(vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); break;
    case 0x2D: r = vu_msub4(vu_ld(&vu->acc), vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); break;
    case 0x2E:
        r = vu_msub4(vu_ld(&vu->acc), vu_perm_yzx(vu_ld(&vu->vf[fs])),
                     vu_perm_zxy(vu_ld(&vu->vf[ft])));
        vu_set_flags_xyz(vu, r);
        vu_wr(vu, fd, 0xE, r);
        return;
    case 0x2F: r = vu_min4(vu_ld(&vu->vf[fs]), vu_ld(&vu->vf[ft])); break;
    default:
        return;
    }
    if (set_flags) vu_set_flags(vu, dest, r);
    vu_wr(vu, fd, (int)dest, r);
}

PS2_INLINE void vu_vib_backup(ps2_vu *vu, u32 reg) {
    if (vu->vib_cycles && reg == vu->vib_reg) { vu->vib_cycles = 2; return; }
    vu->vib_cycles = 2;
    vu->vib_reg = reg;
    vu->vib_old = vu->vi[reg & 15];
}

PS2_INLINE s16 vu_vib_read(const ps2_vu *vu, u32 reg) {
    if (vu->vib_cycles && reg == vu->vib_reg) return (s16)vu->vib_old;
    return (s16)vu->vi[reg & 15];
}

PS2_INLINE int vu_fzero(float f) {
    u32 u;
    memcpy(&u, &f, 4);
    return (u & 0x7F800000u) == 0u;
}

PS2_INLINE u32 vu_fbits(float f) {
    u32 u;
    memcpy(&u, &f, 4);
    return u;
}

PS2_INLINE float vu_ffrom(u32 u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}

VU_EXEC_FN void vu_div(ps2_vu *vu, float fs, float ft) {
    vu->status_i &= ~0x30u;
    if (vu_fzero(ft)) {
        vu->status_i |= vu_fzero(fs) ? 0x10u : 0x20u;
        vu->q_i = vu_ffrom(((vu_fbits(fs) ^ vu_fbits(ft)) & 0x80000000u)
                           | 0x7F7FFFFFu);
        return;
    }
    vu->q_i = ps2_fdiv(fs, ft);
}

VU_EXEC_FN void vu_sqrt(ps2_vu *vu, float ft) {
    vu->status_i &= ~0x30u;
    if (vu_fbits(ft) & 0x80000000u) vu->status_i |= 0x10u;
    vu->q_i = ps2_fsqrt(ft);
}

VU_EXEC_FN void vu_rsqrt(ps2_vu *vu, float fs, float ft) {
    vu->status_i &= ~0x30u;
    if (vu_fbits(ft) & 0x80000000u) vu->status_i |= 0x10u;
    if (vu_fzero(ft)) {
        vu->status_i |= vu_fzero(fs) ? 0x10u : 0x20u;
        vu->q_i = vu_ffrom((vu_fbits(fs) & 0x80000000u) | 0x7F7FFFFFu);
        return;
    }
    vu->q_i = ps2_frsqrt(fs, ft);
}

VU_EXEC_FN s64 vu_lower(ps2_vu *vu, u32 ins, u32 pc) {
    u32 op = (ins >> 25) & 0x7Fu;
    s64 br = -1;
    if (ps2_diag_armed) ps2_vu_lower_diag(ins);
    int itv = (int)((ins >> 16) & 0x1Fu);
    int isv = (int)((ins >> 11) & 0x1Fu);
    int it = itv & 15;
    int is = isv & 15;
    int id = (int)((ins >> 6) & 0xFu);
    u32 dest = (ins >> 21) & 0xFu;
    u32 imm12 = (((ins >> 21) & 1u) << 11) | (ins & 0x7FFu);
    s32 imm11 = (s32)(ins & 0x7FFu);
    if (imm11 & 0x400) imm11 -= 0x800;

    switch (op) {
    case 0x00: {
        u32 addr = ((u32)vu->vi[is & 15] + (u32)imm11) * 16u;
        float r[4];
        memcpy(r, vu->mem + (addr & (vu->mem_size - 16u)), 16);
        vu_store(vu, itv, dest, r);
        return br;
    }
    case 0x01: {
        u32 addr = ((u32)vu->vi[it & 15] + (u32)imm11) * 16u;
        u32 off = addr & (vu->mem_size - 16u);
        for (int i = 0; i < 4; i++)
            if ((dest >> (3 - i)) & 1)
                memcpy(vu->mem + off + i * 4, &vu->vf[isv].f[i], 4);
        return br;
    }
    case 0x04: {
        u32 addr = ((u32)vu->vi[is & 15] + (u32)imm11) * 16u;
        int lane = (dest & 8) ? 0 : (dest & 4) ? 1 : (dest & 2) ? 2 : 3;
        u16 v;
        memcpy(&v, vu->mem + ((addr + lane * 4u) & (vu->mem_size - 4u)), 2);
        if (it) vu->vi[it & 15] = v;
        return br;
    }
    case 0x05: {
        u32 addr = ((u32)vu->vi[is & 15] + (u32)imm11) * 16u;
        u32 v = vu->vi[it & 15];
        for (int i = 0; i < 4; i++)
            if ((dest >> (3 - i)) & 1)
                memcpy(vu->mem + ((addr + i * 4u) & (vu->mem_size - 4u)), &v, 4);
        return br;
    }
    case 0x08:
        if (it) {
            vu_vib_backup(vu, (u32)it);
            vu->vi[it & 15] = (u16)(vu->vi[is & 15] +
                (u16)(((ins >> 10) & 0x7800u) | (ins & 0x7FFu)));
        }
        return br;
    case 0x09:
        if (it) {
            vu_vib_backup(vu, (u32)it);
            vu->vi[it & 15] = (u16)(vu->vi[is & 15] -
                (u16)(((ins >> 10) & 0x7800u) | (ins & 0x7FFu)));
        }
        return br;
    case 0x10:
        vu->vi[1] =
            (u16)((vu->clip & 0xFFFFFFu) == (ins & 0xFFFFFFu) ? 1u : 0u);
        return br;
    case 0x11:
        vu->clip_i = ins & 0xFFFFFFu;
        return br;
    case 0x12:
        vu->vi[1] =
            (u16)((vu->clip & (ins & 0xFFFFFFu)) ? 1u : 0u);
        return br;
    case 0x13:
        vu->vi[1] =
            (u16)(((vu->clip | (ins & 0xFFFFFFu)) & 0xFFFFFFu) == 0xFFFFFFu
                  ? 1u : 0u);
        return br;
    case 0x14:
        if (it) vu->vi[it & 15] =
            (u16)((vu->status & 0xFFFu) == imm12 ? 1u : 0u);
        return br;
    case 0x15:
        vu->status_i = (imm12 & 0xFC0u) | (vu->status_i & 0x3Fu);
        return br;
    case 0x16:
        if (it) vu->vi[it & 15] = (u16)(vu->status & 0xFFFu & imm12);
        return br;
    case 0x17:
        if (it) vu->vi[it & 15] = (u16)((vu->status & 0xFFFu) | imm12);
        return br;
    case 0x18:
        if (it) vu->vi[it & 15] =
            (u16)((vu->mac & 0xFFFFu) == vu->vi[is & 15] ? 1u : 0u);
        return br;
    case 0x1A:
        if (it) vu->vi[it & 15] = (u16)(vu->mac & vu->vi[is & 15]);
        return br;
    case 0x1B:
        if (it) vu->vi[it & 15] = (u16)(vu->mac | vu->vi[is & 15]);
        return br;
    case 0x1C:
        if (it) vu->vi[it & 15] = (u16)(vu->clip & 0xFFFu);
        return br;
    case 0x20:
        br = (s64)(pc + (u32)(imm11 * 8));
        if (ps2_diag_armed) ps2_vu_branch_seen(pc - 8u, 1);
        return br;
    case 0x21:
        if (it) vu->vi[it & 15] = (u16)(((pc + 8u) / 8u) & 0xFFFFu);
        br = (s64)(pc + (u32)(imm11 * 8));
        return br;
    case 0x24:
        br = (s64)((u32)vu->vi[is & 15] * 8u);
        return br;
    case 0x25:
        br = (s64)((u32)vu->vi[is & 15] * 8u);
        if (it) vu->vi[it & 15] = (u16)(((pc + 8u) / 8u) & 0xFFFFu);
        return br;
    case 0x28:
        { int t = (vu_vib_read(vu, (u32)it) == vu_vib_read(vu, (u32)is)) ? 1 : 0;
          if (t) br = (s64)(pc + (u32)(imm11 * 8));
          if (ps2_diag_armed) ps2_vu_branch_seen(pc - 8u, t); }
        return br;
    case 0x29:
        { int t = (vu_vib_read(vu, (u32)it) != vu_vib_read(vu, (u32)is)) ? 1 : 0;
          if (t) br = (s64)(pc + (u32)(imm11 * 8));
          if (ps2_diag_armed) ps2_vu_branch_seen(pc - 8u, t); }
        return br;
    case 0x2C:
        { int t = (vu_vib_read(vu, (u32)is) < 0) ? 1 : 0;
          if (t) br = (s64)(pc + (u32)(imm11 * 8));
          if (ps2_diag_armed) ps2_vu_branch_seen(pc - 8u, t); }
        return br;
    case 0x2D:
        { int t = (vu_vib_read(vu, (u32)is) > 0) ? 1 : 0;
          if (t) br = (s64)(pc + (u32)(imm11 * 8));
          if (ps2_diag_armed) ps2_vu_branch_seen(pc - 8u, t); }
        return br;
    case 0x2E:
        { int t = (vu_vib_read(vu, (u32)is) <= 0) ? 1 : 0;
          if (t) br = (s64)(pc + (u32)(imm11 * 8));
          if (ps2_diag_armed) ps2_vu_branch_seen(pc - 8u, t); }
        return br;
    case 0x2F:
        { int t = (vu_vib_read(vu, (u32)is) >= 0) ? 1 : 0;
          if (t) br = (s64)(pc + (u32)(imm11 * 8));
          if (ps2_diag_armed) ps2_vu_branch_seen(pc - 8u, t); }
        return br;
    default:
        break;
    }
    if (op == 0x40) {
        u32 low6 = ins & 0x3Fu;
        u32 sub  = ins & 0x7FFu;
        switch (low6) {
        case 0x30: case 0x31: case 0x34: case 0x35: {
            u16 a = vu->vi[is & 15], b = vu->vi[it & 15], r;
            if (!id) return br;
            r = low6 == 0x30 ? (u16)(a + b) : low6 == 0x31 ? (u16)(a - b)
              : low6 == 0x34 ? (u16)(a & b) : (u16)(a | b);
            vu_vib_backup(vu, (u32)id);
            vu->vi[id & 15] = r;
            return br;
        }
        case 0x32: {
            s32 imm5 = (s32)((ins >> 6) & 0x1Fu);
            if (imm5 & 0x10) imm5 -= 0x20;
            if (it) {
                vu_vib_backup(vu, (u32)it);
                vu->vi[it & 15] = (u16)(vu->vi[is & 15] + (u16)(s16)imm5);
            }
            return br;
        }
        default: break;
        }
        switch (sub) {
        case 0x33C: {
            float r[4];
            for (int i = 0; i < 4; i++) r[i] = vu->vf[isv].f[i];
            vu_store(vu, itv, dest, r);
            return br;
        }
        case 0x33D: {
            float r[4];
            r[0] = vu->vf[isv].f[1]; r[1] = vu->vf[isv].f[2];
            r[2] = vu->vf[isv].f[3]; r[3] = vu->vf[isv].f[0];
            vu_store(vu, itv, dest, r);
            return br;
        }
        case 0x37C:
        case 0x37E: {
            u32 a;
            float r[4];
            vu_vib_backup(vu, (u32)is);
            if (sub == 0x37E && is) vu->vi[is & 15] = (u16)(vu->vi[is & 15] - 1u);
            a = ((u32)vu->vi[is & 15] * 16u) & (vu->mem_size - 16u);
            memcpy(r, vu->mem + a, 16);
            vu_store(vu, itv, dest, r);
            if (sub == 0x37C && is) vu->vi[is & 15] = (u16)(vu->vi[is & 15] + 1u);
            return br;
        }
        case 0x37D:
        case 0x37F: {
            u32 a;
            int i;
            vu_vib_backup(vu, (u32)it);
            if (sub == 0x37F && it) vu->vi[it & 15] = (u16)(vu->vi[it & 15] - 1u);
            a = ((u32)vu->vi[it & 15] * 16u) & (vu->mem_size - 16u);
            for (i = 0; i < 4; i++)
                if ((dest >> (3 - i)) & 1)
                    memcpy(vu->mem + a + i * 4, &vu->vf[isv].f[i], 4);
            if (sub == 0x37D && it) vu->vi[it & 15] = (u16)(vu->vi[it & 15] + 1u);
            return br;
        }
        case 0x3BC:
            vu_div(vu, vu->vf[isv].f[(ins >> 21) & 3u],
                   vu->vf[itv].f[(ins >> 23) & 3u]);
            return br;
        case 0x3BD:
            vu_sqrt(vu, vu->vf[itv].f[(ins >> 23) & 3u]);
            return br;
        case 0x3BE:
            vu_rsqrt(vu, vu->vf[isv].f[(ins >> 21) & 3u],
                     vu->vf[itv].f[(ins >> 23) & 3u]);
            return br;
        case 0x3BF:
            return br;
        case 0x3FC:
            if (it) {
                vu_vib_backup(vu, (u32)it);
                vu->vi[it & 15] = (u16)(vu->vf[isv].u[(ins >> 21) & 3u] & 0xFFFFu);
            }
            return br;
        case 0x3FD: {
            float r[4];
            s32 v = (s32)(s16)vu->vi[is & 15];
            int i;
            for (i = 0; i < 4; i++) memcpy(&r[i], &v, 4);
            vu_store(vu, itv, dest, r);
            return br;
        }
        case 0x3FE: {
            u32 a = ((u32)vu->vi[is & 15] * 16u) & (vu->mem_size - 16u);
            int lane = (dest & 8) ? 0 : (dest & 4) ? 1 : (dest & 2) ? 2 : 3;
            u16 v;
            memcpy(&v, vu->mem + a + (u32)lane * 4u, 2);
            if (it) vu->vi[it & 15] = v;
            return br;
        }
        case 0x3FF: {
            u32 a = ((u32)vu->vi[is & 15] * 16u) & (vu->mem_size - 16u);
            u32 v = vu->vi[it & 15];
            int i;
            for (i = 0; i < 4; i++)
                if ((dest >> (3 - i)) & 1) memcpy(vu->mem + a + i * 4, &v, 4);
            return br;
        }
        case 0x43C:
            vu->r = ((vu->r << 1) | (((vu->r >> 22) ^ (vu->r >> 21)) & 1u))
                    & 0x7FFFFFu;
            __attribute__((fallthrough));
        case 0x43D: {
            float r[4];
            u32 bits = 0x3F800000u | (vu->r & 0x7FFFFFu);
            int i;
            for (i = 0; i < 4; i++) memcpy(&r[i], &bits, 4);
            vu_store(vu, itv, dest, r);
            return br;
        }
        case 0x43E:
            vu->r = vu->vf[isv].u[(ins >> 21) & 3u] & 0x7FFFFFu;
            return br;
        case 0x43F:
            vu->r = (vu->r ^ vu->vf[isv].u[(ins >> 21) & 3u]) & 0x7FFFFFu;
            return br;
        case 0x67C: {
            float r[4];
            int i;
            for (i = 0; i < 4; i++) r[i] = vu->p;
            vu_store(vu, itv, dest, r);
            return br;
        }
        case 0x6BC:
            if (it) vu->vi[it & 15] = (u16)vu->top;
            return br;
        case 0x6BD:
            if (it) vu->vi[it & 15] = (u16)vu->itop;
            return br;
        case 0x6FC:
            ps2_vu_xgkick(vu, (u32)vu->vi[is & 15]);
            return br;
        case 0x73C: case 0x73D: {
            float x = vu->vf[isv].f[0], y = vu->vf[isv].f[1], z = vu->vf[isv].f[2];
            float t = x * x + y * y + z * z;
            vu->p_i = (sub == 0x73D) ? (t == 0.0f ? 3.4028235e38f : 1.0f / t) : t;
            return br;
        }
        case 0x73E: case 0x73F: {
            float x = vu->vf[isv].f[0], y = vu->vf[isv].f[1], z = vu->vf[isv].f[2];
            float t = ps2_sqrtf(x * x + y * y + z * z);
            vu->p_i = (sub == 0x73F) ? (t == 0.0f ? 3.4028235e38f : 1.0f / t) : t;
            return br;
        }
        case 0x77C:
            vu->p_i = ps2_atan2f(vu->vf[isv].f[1], vu->vf[isv].f[0]);
            return br;
        case 0x77D:
            vu->p_i = ps2_atan2f(vu->vf[isv].f[2], vu->vf[isv].f[0]);
            return br;
        case 0x77E:
            vu->p_i = vu->vf[isv].f[0] + vu->vf[isv].f[1]
                    + vu->vf[isv].f[2] + vu->vf[isv].f[3];
            return br;
        case 0x7BC: {
            float a = vu->vf[isv].f[(ins >> 21) & 3u];
            vu->p_i = ps2_sqrtf(a < 0.0f ? -a : a);
            return br;
        }
        case 0x7BD: {
            float a = vu->vf[isv].f[(ins >> 21) & 3u];
            float r = ps2_sqrtf(a < 0.0f ? -a : a);
            vu->p_i = (r == 0.0f) ? 3.4028235e38f : 1.0f / r;
            return br;
        }
        case 0x7BE: {
            float a = vu->vf[isv].f[(ins >> 21) & 3u];
            vu->p_i = (a == 0.0f) ? 3.4028235e38f : 1.0f / a;
            return br;
        }
        case 0x7BF:
            return br;
        case 0x7FC:
            vu->p_i = ps2_sinf(vu->vf[isv].f[(ins >> 21) & 3u]);
            return br;
        case 0x7FD:
            vu->p_i = ps2_atanf(vu->vf[isv].f[(ins >> 21) & 3u]);
            return br;
        case 0x7FE:
            vu->p_i = ps2_expf(-vu->vf[isv].f[(ins >> 21) & 3u]);
            return br;
        default:
            break;
        }
    }
    ps2_vu_lower_unknown(op, ins);
    return br;
}

enum { VP_NONE, VP_FMAC, VP_FDIV, VP_EFU, VP_IALU, VP_BRANCH };
#define VU_FL_STATUS (1u << 16)
#define VU_FL_MAC    (1u << 17)
#define VU_FL_CLIP   (1u << 18)

typedef struct {
    u32 lo, up;
    u8 ok;
    u8 u_pipe, u_w, u_wm, u_r0, u_r0m, u_r1, u_r1m, u_clip;
    u8 l_pipe, l_w, l_wm, l_r0, l_r0m, l_r1, l_r1m, l_clip;
    u8 l_cycles, l_q, l_p, l_nop;
    u32 u_flags, l_flags;
    u32 l_vir, l_viw;
} vu_dec;

VU_EXEC_FN void vu_dec_upper(vu_dec *d, u32 up) {
    u32 f = up & 0x3Fu, dest = (up >> 21) & 0xFu;
    u8 ft = (u8)((up >> 16) & 0x1Fu), fs = (u8)((up >> 11) & 0x1Fu);
    u8 fd = (u8)((up >> 6) & 0x1Fu);
    u8 bcm = (u8)(8u >> (up & 3u));
    d->u_pipe = VP_FMAC;
    d->u_flags = VU_FL_MAC;
    if ((f & 0x3Cu) == 0x3Cu) {
        u32 sub = (up & 3u) | ((up >> 4) & 0x7Cu);
        if (sub < 0x10u || (sub >= 0x18u && sub < 0x1Cu)) {
            d->u_r0 = fs; d->u_r0m = (u8)dest; d->u_r1 = ft; d->u_r1m = bcm;
            return;
        }
        if (sub < 0x18u || sub == 0x1Du) {
            d->u_w = ft; d->u_wm = (u8)dest; d->u_r0 = fs; d->u_r0m = (u8)dest;
            d->u_flags = 0;
            return;
        }
        if (sub == 0x1Fu) {
            d->u_r0 = fs; d->u_r0m = 0xE; d->u_r1 = ft; d->u_r1m = 1;
            d->u_flags = VU_FL_CLIP; d->u_clip = 1;
            return;
        }
        if (sub == 0x1Cu || sub == 0x1Eu || (sub >= 0x20u && sub < 0x28u)) {
            d->u_r0 = fs; d->u_r0m = (u8)dest;
            return;
        }
        if (sub == 0x28u || sub == 0x29u || sub == 0x2Au || sub == 0x2Cu
            || sub == 0x2Du) {
            d->u_r0 = fs; d->u_r0m = (u8)dest; d->u_r1 = ft; d->u_r1m = (u8)dest;
            return;
        }
        if (sub == 0x2Eu) {
            d->u_r0 = fs; d->u_r0m = 0xE; d->u_r1 = ft; d->u_r1m = 0xE;
            return;
        }
        d->u_pipe = VP_NONE;
        d->u_flags = 0;
        return;
    }
    if (f >= 0x30u) { d->u_pipe = VP_NONE; d->u_flags = 0; return; }
    d->u_w = fd; d->u_wm = (u8)dest; d->u_r0 = fs; d->u_r0m = (u8)dest;
    if (f < 0x1Cu) {
        d->u_r1 = ft; d->u_r1m = bcm;
        if ((f & 0x1Cu) == 0x10u || (f & 0x1Cu) == 0x14u) d->u_flags = 0;
        return;
    }
    if (f == 0x1Du || f == 0x1Fu || f == 0x2Bu || f == 0x2Fu) d->u_flags = 0;
    if (f == 0x2Eu) {
        d->u_wm = 0xE; d->u_r0m = 0xE; d->u_r1 = ft; d->u_r1m = 0xE;
        return;
    }
    if (f >= 0x28u) { d->u_r1 = ft; d->u_r1m = (u8)dest; }
}

VU_EXEC_FN void vu_dec_efu(vu_dec *d, u8 fs, u8 m, u8 cycles) {
    d->l_pipe = VP_EFU; d->l_r0 = fs; d->l_r0m = m; d->l_cycles = cycles;
    d->l_p = 1;
}

VU_EXEC_FN void vu_dec_lower(vu_dec *d, u32 lo) {
    u32 op = (lo >> 25) & 0x7Fu, dest = (lo >> 21) & 0xFu;
    u8 ft = (u8)((lo >> 16) & 0x1Fu), fs = (u8)((lo >> 11) & 0x1Fu);
    u8 fsm = (u8)(8u >> ((lo >> 21) & 3u)), ftm = (u8)(8u >> ((lo >> 23) & 3u));
    u32 it = 1u << (ft & 15u), is = 1u << (fs & 15u);
    u32 low6, sub;
    switch (op) {
    case 0x00: d->l_pipe = VP_FMAC; d->l_w = ft; d->l_wm = (u8)dest; d->l_vir = is; return;
    case 0x01: d->l_pipe = VP_FMAC; d->l_r0 = fs; d->l_r0m = (u8)dest; d->l_vir = it; return;
    case 0x04: d->l_pipe = VP_IALU; d->l_cycles = 4; d->l_viw = it; d->l_vir = is; return;
    case 0x05: d->l_pipe = VP_IALU; d->l_vir = is | it; return;
    case 0x08: case 0x09: d->l_pipe = VP_IALU; d->l_viw = it; d->l_vir = is; return;
    case 0x10: case 0x12: case 0x13: d->l_pipe = VP_FMAC; d->l_viw = 1u << 1; return;
    case 0x11: d->l_pipe = VP_FMAC; d->l_flags = VU_FL_CLIP; d->l_clip = 1; return;
    case 0x14: case 0x16: case 0x17: case 0x1C:
        d->l_pipe = VP_FMAC; d->l_viw = it; return;
    case 0x15: d->l_pipe = VP_FMAC; d->l_flags = VU_FL_STATUS; return;
    case 0x18: case 0x1A: case 0x1B:
        d->l_pipe = VP_FMAC; d->l_viw = it; d->l_vir = is; return;
    case 0x20: d->l_pipe = VP_BRANCH; return;
    case 0x21: d->l_pipe = VP_BRANCH; d->l_viw = it; return;
    case 0x24: d->l_pipe = VP_BRANCH; d->l_vir = is; return;
    case 0x25: d->l_pipe = VP_BRANCH; d->l_vir = is; d->l_viw = it; return;
    case 0x28: case 0x29: d->l_pipe = VP_BRANCH; d->l_vir = is | it; return;
    case 0x2C: case 0x2D: case 0x2E: case 0x2F:
        d->l_pipe = VP_BRANCH; d->l_vir = is; return;
    case 0x40: break;
    default: return;
    }
    low6 = lo & 0x3Fu;
    sub = lo & 0x7FFu;
    if (low6 == 0x30u || low6 == 0x31u || low6 == 0x34u || low6 == 0x35u) {
        d->l_pipe = VP_IALU; d->l_viw = 1u << ((lo >> 6) & 15u); d->l_vir = is | it;
        return;
    }
    if (low6 == 0x32u) { d->l_pipe = VP_IALU; d->l_viw = it; d->l_vir = is; return; }
    switch (sub) {
    case 0x33C:
        d->l_pipe = ft ? VP_FMAC : VP_NONE; d->l_w = ft; d->l_wm = (u8)dest;
        d->l_r0 = fs; d->l_r0m = (u8)dest;
        d->l_nop = (u8)(dest == 0u);
        return;
    case 0x33D:
        d->l_pipe = VP_FMAC; d->l_w = ft; d->l_wm = (u8)dest;
        d->l_r0 = fs; d->l_r0m = (u8)(((dest >> 1) | (dest << 3)) & 0xFu);
        return;
    case 0x37C: case 0x37E:
        d->l_pipe = VP_FMAC; d->l_w = ft; d->l_wm = (u8)dest; d->l_vir = d->l_viw = is;
        return;
    case 0x37D: case 0x37F:
        d->l_pipe = VP_FMAC; d->l_r0 = fs; d->l_r0m = (u8)dest; d->l_vir = d->l_viw = it;
        return;
    case 0x3BC:
        d->l_pipe = VP_FDIV; d->l_r0 = fs; d->l_r0m = fsm; d->l_r1 = ft; d->l_r1m = ftm;
        d->l_cycles = 7; d->l_q = 1;
        return;
    case 0x3BD:
        d->l_pipe = VP_FDIV; d->l_r1 = ft; d->l_r1m = ftm; d->l_cycles = 7; d->l_q = 1;
        return;
    case 0x3BE:
        d->l_pipe = VP_FDIV; d->l_r0 = fs; d->l_r0m = fsm; d->l_r1 = ft; d->l_r1m = ftm;
        d->l_cycles = 13; d->l_q = 1;
        return;
    case 0x3BF: d->l_pipe = VP_FDIV; return;
    case 0x3FC: d->l_pipe = VP_FMAC; d->l_r0 = fs; d->l_r0m = fsm; d->l_viw = it; return;
    case 0x3FD: d->l_pipe = VP_FMAC; d->l_w = ft; d->l_wm = (u8)dest; d->l_vir = is; return;
    case 0x3FE: d->l_pipe = VP_IALU; d->l_cycles = 4; d->l_viw = it; d->l_vir = is; return;
    case 0x3FF: d->l_pipe = VP_IALU; d->l_vir = is | it; return;
    case 0x43C: case 0x43D: case 0x67C:
        d->l_pipe = VP_FMAC; d->l_w = ft; d->l_wm = (u8)dest; return;
    case 0x43E: case 0x43F: d->l_pipe = VP_FMAC; d->l_r0 = fs; d->l_r0m = fsm; return;
    case 0x6BC: case 0x6BD: d->l_pipe = VP_IALU; d->l_viw = it; return;
    case 0x73C: vu_dec_efu(d, fs, (u8)dest, 11); return;
    case 0x73D: vu_dec_efu(d, fs, (u8)dest, 18); return;
    case 0x73E: vu_dec_efu(d, fs, (u8)dest, 18); return;
    case 0x73F: vu_dec_efu(d, fs, (u8)dest, 24); return;
    case 0x77C: vu_dec_efu(d, fs, (u8)dest, 54); return;
    case 0x77D: vu_dec_efu(d, fs, (u8)dest, 54); return;
    case 0x77E: vu_dec_efu(d, fs, (u8)dest, 12); return;
    case 0x7BC: vu_dec_efu(d, fs, fsm, 12); return;
    case 0x7BD: vu_dec_efu(d, fs, fsm, 18); return;
    case 0x7BE: vu_dec_efu(d, fs, fsm, 12); return;
    case 0x7FC: vu_dec_efu(d, fs, fsm, 29); return;
    case 0x7FD: vu_dec_efu(d, fs, fsm, 54); return;
    case 0x7FE: vu_dec_efu(d, fs, fsm, 44); return;
    case 0x7BF: d->l_pipe = VP_EFU; return;
    default: return;
    }
}

PS2_INLINE void vu_decode(vu_dec *d, u32 lo, u32 up) {
    memset(d, 0, sizeof *d);
    d->lo = lo;
    d->up = up;
    d->ok = 1;
    vu_dec_upper(d, up);
    if (!(up & 0x80000000u)) vu_dec_lower(d, lo);
}

PS2_INLINE const vu_dec *vu_fetch(vu_dec *tab, u32 pc, u32 lo, u32 up) {
    vu_dec *d = &tab[pc >> 3];
    if (PS2_UNLIKELY(!d->ok || d->lo != lo || d->up != up)) vu_decode(d, lo, up);
    return d;
}

VU_EXEC_FN void vu_fmac_stall(ps2_vu *vu, u32 reg, u32 mask) {
    u32 i, k = vu->fmac_rd;
    for (i = 0; i < vu->fmac_n; i++, k = (k + 1u) & 3u) {
        u64 done = vu->fmac[k].start + 4u;
        if (vu->cycle >= done) continue;
        if ((vu->fmac[k].reg_up == reg && (vu->fmac[k].mask_up & mask))
            || (vu->fmac[k].reg_lo == reg && (vu->fmac[k].mask_lo & mask)))
            vu->cycle = done;
    }
}

VU_EXEC_FN void vu_ialu_stall(ps2_vu *vu, u32 vir) {
    u32 i, k = vu->ialu_rd;
    for (i = 0; i < vu->ialu_n; i++, k = (k + 1u) & 3u) {
        u64 done = vu->ialu[k].start + vu->ialu[k].lat;
        if (vu->cycle >= done) continue;
        if (vu->ialu[k].vi & vir) vu->cycle = done;
    }
}

VU_EXEC_FN void vu_fmac_publish(ps2_vu *vu, u32 k, int at_end) {
    u32 fr = vu->fmac[k].flagreg, st = vu->fmac[k].status;
    if (fr & VU_FL_CLIP) vu->clip = vu->fmac[k].clip;
    if (fr & VU_FL_STATUS)
        vu->status = (vu->status & 0x30u) | (st & 0xFC0u) | (st & 0xFu);
    else if (at_end || (fr & VU_FL_MAC))
        vu->status = (vu->status & 0xFF0u) | (st & 0xFu) | ((st & 0xFu) << 6);
    vu->mac = vu->fmac[k].mac;
}

VU_EXEC_FN void vu_fdiv_publish(ps2_vu *vu) {
    vu->fdiv.on = 0;
    vu->q = vu->fdiv.q;
    vu->status = (vu->status & 0xFCFu) | (vu->fdiv.status & 0xC30u);
}

VU_EXEC_FN void vu_test_pipes(ps2_vu *vu) {
    while (vu->fmac_n && vu->cycle - vu->fmac[vu->fmac_rd].start >= 4u) {
        vu_fmac_publish(vu, vu->fmac_rd, 0);
        vu->fmac_rd = (vu->fmac_rd + 1u) & 3u;
        vu->fmac_n--;
    }
    if (vu->fdiv.on && vu->cycle - vu->fdiv.start >= vu->fdiv.lat)
        vu_fdiv_publish(vu);
    if (vu->efu.on && vu->cycle - vu->efu.start >= vu->efu.lat) {
        vu->efu.on = 0;
        vu->p = vu->efu.p;
    }
    while (vu->ialu_n
           && vu->cycle - vu->ialu[vu->ialu_rd].start >= vu->ialu[vu->ialu_rd].lat) {
        vu->ialu_rd = (vu->ialu_rd + 1u) & 3u;
        vu->ialu_n--;
    }
}

VU_EXEC_FN void vu_flush_all(ps2_vu *vu) {
    if (vu->fdiv.on) vu_fdiv_publish(vu);
    if (vu->efu.on) { vu->efu.on = 0; vu->p = vu->efu.p; }
    while (vu->fmac_n) {
        vu_fmac_publish(vu, vu->fmac_rd, 1);
        vu->fmac_rd = (vu->fmac_rd + 1u) & 3u;
        vu->fmac_n--;
    }
    vu->ialu_rd = vu->ialu_wr;
    vu->ialu_n = 0;
    vu->vib_cycles = 0;
}

VU_EXEC_FN void vu_fmac_add(ps2_vu *vu, u32 reg, u32 mask, u32 flags, int upper) {
    u32 k = vu->fmac_wr;
    vu->fmac[k].start = vu->cycle;
    if (upper) {
        vu->fmac[k].reg_up = (u8)reg;
        vu->fmac[k].mask_up = (u8)mask;
        vu->fmac[k].flagreg = flags;
    } else {
        vu->fmac[k].reg_lo = (u8)reg;
        vu->fmac[k].mask_lo = (u8)mask;
        vu->fmac[k].flagreg |= flags;
    }
    vu->fmac[k].mac = vu->mac_i;
    vu->fmac[k].status = vu->status_i;
    vu->fmac[k].clip = vu->clip_i;
}

PS2_INLINE void vu_lower_stalls(ps2_vu *vu, const vu_dec *d) {
    switch (d->l_pipe) {
    case VP_FMAC:
        if (d->l_r0) vu_fmac_stall(vu, d->l_r0, d->l_r0m);
        if (d->l_r1) vu_fmac_stall(vu, d->l_r1, d->l_r1m);
        return;
    case VP_FDIV:
        if (d->l_r0) vu_fmac_stall(vu, d->l_r0, d->l_r0m);
        if (d->l_r1) vu_fmac_stall(vu, d->l_r1, d->l_r1m);
        if (vu->fdiv.on && vu->fdiv.start + vu->fdiv.lat > vu->cycle)
            vu->cycle = vu->fdiv.start + vu->fdiv.lat;
        return;
    case VP_EFU:
        if (d->l_r0) vu_fmac_stall(vu, d->l_r0, d->l_r0m);
        if (!vu->efu.on) return;
        vu->efu.lat--;
        if (vu->efu.start + vu->efu.lat > vu->cycle)
            vu->cycle = vu->efu.start + vu->efu.lat;
        return;
    case VP_BRANCH:
        vu_ialu_stall(vu, d->l_vir);
        return;
    default:
        return;
    }
}

PS2_INLINE void vu_lower_issue(ps2_vu *vu, const vu_dec *d) {
    switch (d->l_pipe) {
    case VP_FMAC:
        vu_fmac_add(vu, d->l_w, d->l_wm, d->l_flags, 0);
        return;
    case VP_FDIV:
        if (!d->l_q) return;
        vu->fdiv.on = 1;
        vu->fdiv.start = vu->cycle;
        vu->fdiv.lat = d->l_cycles;
        vu->fdiv.q = vu->q_i;
        vu->fdiv.status = vu->status_i;
        return;
    case VP_EFU:
        if (!d->l_p) return;
        vu->efu.on = 1;
        vu->efu.start = vu->cycle;
        vu->efu.lat = d->l_cycles;
        vu->efu.p = vu->p_i;
        return;
    case VP_IALU:
        if (!d->l_cycles) return;
        vu->ialu[vu->ialu_wr].start = vu->cycle;
        vu->ialu[vu->ialu_wr].lat = d->l_cycles;
        vu->ialu[vu->ialu_wr].vi = d->l_viw;
        vu->ialu_wr = (vu->ialu_wr + 1u) & 3u;
        vu->ialu_n++;
        return;
    default:
        return;
    }
}

PS2_INLINE void vu_vib_step(ps2_vu *vu, u64 before) {
    u64 el;
    if (!vu->vib_cycles) return;
    el = vu->cycle - before;
    vu->vib_cycles = el >= vu->vib_cycles ? 0u : vu->vib_cycles - (u32)el;
}

VU_EXEC_FN s64 vu_exec_pair(ps2_vu *vu, const vu_dec *d, u32 lo, u32 up, u32 pc,
                        int diag) {
    u64 before = vu->cycle - 1u;
    s64 br = -1;
    int fm;
    if (d->u_pipe == VP_FMAC) {
        if (d->u_r0) vu_fmac_stall(vu, d->u_r0, d->u_r0m);
        if (d->u_r1) vu_fmac_stall(vu, d->u_r1, d->u_r1m);
    }
    if (up & 0x80000000u) {
        vu_test_pipes(vu);
        vu_vib_step(vu, before);
        vu_upper(vu, up & 0x7FFFFFFFu);
        memcpy(&vu->i, &lo, 4);
        fm = d->u_pipe == VP_FMAC;
        if (fm) {
            memset(&vu->fmac[vu->fmac_wr], 0, sizeof vu->fmac[0]);
            vu->fmac_n++;
            vu_fmac_add(vu, d->u_w, d->u_wm, d->u_flags, 1);
            vu->fmac_wr = (vu->fmac_wr + 1u) & 3u;
        }
        return br;
    }
    vu_lower_stalls(vu, d);
    vu_test_pipes(vu);
    vu_vib_step(vu, before);
    {
        int discard = 0, save = 0;
        ps2_vf old;
        if (d->u_w) {
            if (d->l_w == d->u_w) discard = 1;
            if (d->l_r0 == d->u_w || d->l_r1 == d->u_w) {
                old = vu->vf[d->u_w];
                save = 1;
            }
        }
        if (d->u_clip && d->l_clip) discard = 1;
        vu_upper(vu, up);
        if (!discard) {
            if (save) {
                ps2_vf res = vu->vf[d->u_w];
                vu->vf[d->u_w] = old;
                br = vu_lower(vu, lo, pc);
                vu->vf[d->u_w] = res;
            } else if (!d->l_nop || PS2_UNLIKELY(diag)) {
                br = vu_lower(vu, lo, pc);
            }
        }
    }
    fm = d->u_pipe == VP_FMAC || d->l_pipe == VP_FMAC;
    if (fm) {
        memset(&vu->fmac[vu->fmac_wr], 0, sizeof vu->fmac[0]);
        vu->fmac_n++;
    }
    if (d->u_pipe == VP_FMAC) vu_fmac_add(vu, d->u_w, d->u_wm, d->u_flags, 1);
    vu_lower_issue(vu, d);
    if (fm) vu->fmac_wr = (vu->fmac_wr + 1u) & 3u;
    return br;
}

#endif
