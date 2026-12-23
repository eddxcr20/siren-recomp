#include "ps2_runtime.h"
#include "ps2_hle.h"
#include "ps2_capture.h"
#include <stdlib.h>

void ps2_gif_transfer(const ps2_reg128 *data, u32 qwc);
u32  ps2_gif_transfer_eop(const ps2_reg128 *data, u32 max);
u32  ps2_gif_kick(const u8 *vumem, u32 mem_size, u32 addr_qw);
extern int ps2_gif_path;
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <time.h>

u8 *ps2_vu1_memory(void);
u8 *ps2_vu1_microcode(void);
void ps2_gs_write_reg(u32 reg, u64 val);
void ps2_intc_raise(int irq);
#define PS2_INTC_VIF0 4
#define PS2_INTC_VIF1 5

typedef struct {
    u32 code;
    u32 num, cmd, imm;
    u32 cycle_cl, cycle_wl;
    u32 offset, base, itop, itops, top, tops;
    u32 dbf;
    u32 mode, mask;
    u32 row[4], col[4];
    u32 wait;
    u32 addr;
    u32 unpack_vn, unpack_vl, unpack_m, unpack_usn;
    u64 bits;
    u32 nbits;
    u32 elem[4];
    u32 elem_n;
    u32 unpack_num;
    u32 unpack_written;
    u32 unpack_base;
    u32 unpack_cl, unpack_wl;
    u32 mpg_addr;
    u32 acc[4];
    u32 accn;
    u32 direct_left;
    u32 mark, err, stat;
    u32 err_stall;
    int is_vif1;
    u32 word_lane, unpack_align, unpack_index;
} ps2_vif;

static ps2_vif vif[2];
static ps2_vu vu1;
static int vu1_ready;
static int vu1_test_kicks;

void ps2_vu_control_stop(ps2_ctx *ctx, u32 val) {
    void ps2_gfxq_drain(void);
    if (!(val & 0x303u)) return;
    ps2_gfxq_drain();
    if (val & 3u) { ctx->vu0.running = 0; vif[0].stat &= ~4u; }
    if (val & 0x300u) { vu1.running = 0; vif[1].stat &= ~4u; }
}

static u64 vu_stat_mpg, vu_stat_mscal, vu_stat_xgkick, vu_stat_unpack;
static u64 vu_stat_xgkick_qw;
static u64 vu_stat_insns, vu_stat_guard_hits;
static u64 speed_vu1_runs, speed_vu1_insns, speed_vu1_guards;
void ps2_vu1_speed_counters(u64 *runs, u64 *insns, u64 *guards) {
    *runs=speed_vu1_runs; *insns=speed_vu1_insns; *guards=speed_vu1_guards;
}
#define VU_RUN_LIMIT_DEFAULT 1048576u
static u32 vu_run_limit = VU_RUN_LIMIT_DEFAULT;
static u32 vu0_run_limit = 20000u;
static u64 vu_mpg_at[64];
static u64 vu_mscal_at[64];
static u64 vu_mscnt_n;
static u32 vu_mpg_lo = 0xFFFFFFFFu, vu_mpg_hi;

#define VU_PROG_N 256
typedef struct {
    u64 crc;
    u32 lo, hi;
    u64 activations;
    u64 insns;
    u64 kicks;
    u32 entries[32];
    u64 entry_n[32];
    u32 n_entries;
    u8 *image;
    u32 image_size;
} vu_prog;
static vu_prog vu_progs[VU_PROG_N];
static u32 vu_prog_n;
static u64 vu_prog_dropped;
static int vu_census_on = -1;
static int vu_prog_dirty = 1;
static u64 vu_prog_crc;

static int vu_census_enabled(void) {
    if (vu_census_on < 0) {
        const char *e = getenv("PS2_VU_CENSUS");
        vu_census_on = (e && *e && *e != '0') ? 1 : 0;
        if (vu_census_on)
            ps2_log("vu1: microprogram census armed (PS2_VU_CENSUS) -- "
                    "distinct images and entry points will be written to "
                    "out/vu_programs/");
    }
    return vu_census_on;
}

static u64 vu_hash(const u8 *p, u32 n) {
    u64 h = 1469598103934665603ull;
    u32 i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
static u64 vu_top_hist[66];
static u64 vu_runlen_hist[24];
static u64 vu_runs_with_kick;
static u64 vu_low_hist[128];

#define VU_PROF_SLOTS (PS2_VU1_MICRO_SIZE / 8u)
static u64 vu_pc_hist[VU_PROF_SLOTS];
static u64 vu_prog_insns[VU_PROF_SLOTS];
static u64 vu_prog_runs[VU_PROF_SLOTS];
static u64 vu_up_hist[256];
static u64 vu_lo_sub_hist[2048];
static int vu_profile = -1;

static int vu_profile_on(void) {
    if (vu_profile < 0) vu_profile = getenv("PS2_VU_PROFILE") ? 1 : 0;
    return vu_profile;
}
#define VU_BR_N 256
typedef struct { u32 pc; u64 taken, not_taken; } vu_branch_rec;
static vu_branch_rec vu_br[VU_BR_N];
static unsigned vu_br_n;

void ps2_vu_branch_seen(u32 pc, int taken) {
    unsigned i;
    for (i = 0; i < vu_br_n; i++)
        if (vu_br[i].pc == pc) { if (taken) vu_br[i].taken++; else vu_br[i].not_taken++; return; }
    if (vu_br_n >= VU_BR_N) return;
    i = vu_br_n++;
    vu_br[i].pc = pc;
    vu_br[i].taken = taken ? 1u : 0u;
    vu_br[i].not_taken = taken ? 0u : 1u;
}

void ps2_vu_branch_report(void) {
    unsigned i, j;
    if (!vu_br_n) return;
    ps2_log("VU1 branch outcomes (%u distinct), by instruction:", vu_br_n);
    for (i = 0; i < vu_br_n; i++) {
        unsigned best = i;
        for (j = i + 1; j < vu_br_n; j++)
            if (vu_br[j].pc < vu_br[best].pc) best = j;
        if (best != i) {
            vu_branch_rec t = vu_br[i];
            vu_br[i] = vu_br[best]; vu_br[best] = t;
        }
        ps2_log("   instr %-5u  taken %-10llu  fell through %-10llu",
                vu_br[i].pc / 8u, (unsigned long long)vu_br[i].taken,
                (unsigned long long)vu_br[i].not_taken);
    }
}
static u64 vu_sp_lo6[64];
static u64 vu_sp_hi5[32];
static u64 vu_sp_pair[64][32];
static u64 vif_cmd_hist[2][256];
static u32 vu_unknown_lower[64];
static u32 vu_unknown_n;

#define VIF_RING_N 160
enum { VIF_EV_CODE = 0, VIF_EV_TAG };
typedef struct { u8 kind, ch; u32 a, b, c; } vif_ring_ent;
static vif_ring_ent vif_ring[VIF_RING_N];
static u64 vif_ring_seq;
static u64 vif_bad_cmd, vif_bad_mscal, vif_irq_codes, vif_desync_reports;
static u64 vif_stalls;

static void vif_ring_push(u8 kind, int ch, u32 a, u32 b, u32 c) {
    vif_ring_ent *e = &vif_ring[vif_ring_seq++ % VIF_RING_N];
    e->kind = kind; e->ch = (u8)ch; e->a = a; e->b = b; e->c = c;
}

static void vif_ring_setwait(u32 words) {
    if (!vif_ring_seq) return;
    vif_ring[(vif_ring_seq - 1u) % VIF_RING_N].b = words;
}

void ps2_vif_note_tag(int ch, u32 tadr, u32 tag_lo, u32 tag_hi) {
    if (ch != 0 && ch != 1) return;
    vif_ring_push(VIF_EV_TAG, ch, tadr, tag_lo, tag_hi);
}

static const char *vif_cmd_name(u32 cmd) {
    switch (cmd) {
    case 0x00: return "NOP";      case 0x01: return "STCYCL";
    case 0x02: return "OFFSET";   case 0x03: return "BASE";
    case 0x04: return "ITOP";     case 0x05: return "STMOD";
    case 0x06: return "MSKPATH3"; case 0x07: return "MARK";
    case 0x10: return "FLUSHE";   case 0x11: return "FLUSH";
    case 0x13: return "FLUSHA";   case 0x14: return "MSCAL";
    case 0x15: return "MSCALF";   case 0x17: return "MSCNT";
    case 0x20: return "STMASK";   case 0x30: return "STROW";
    case 0x31: return "STCOL";    case 0x4A: return "MPG";
    case 0x50: return "DIRECT";   case 0x51: return "DIRECTHL";
    default:   return cmd >= 0x60u ? "UNPACK" : "?INVALID";
    }
}

static int vif_cmd_valid(u32 cmd) {
    switch (cmd) {
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05:
    case 0x06: case 0x07: case 0x10: case 0x11: case 0x13: case 0x14:
    case 0x15: case 0x17: case 0x20: case 0x30: case 0x31: case 0x4A:
    case 0x50: case 0x51:
        return 1;
    default:
        if (cmd < 0x60u) return 0;
        return (cmd & 3u) != 3u || (cmd & 0xCu) == 0xCu;
    }
}

static void vif_desync_report(const char *why, int ch, u32 code) {
    u32 n = vif_ring_seq < (u64)VIF_RING_N ? (u32)vif_ring_seq : VIF_RING_N;
    u32 i;
    if (vif_desync_reports++ >= 6u) return;
    ps2_log("==== VIF%d STREAM DESYNC (%llu): %s -- code %08X ====", ch,
            (unsigned long long)vif_desync_reports, why, code);
    ps2_log("   last %u events, oldest first:", n);
    for (i = 0; i < n; i++) {
        const vif_ring_ent *e =
            &vif_ring[(u32)((vif_ring_seq - n + i) % (u64)VIF_RING_N)];
        if (e->kind == VIF_EV_TAG) {
            u32 qwc = e->b & 0xFFFFu, id = (e->b >> 28) & 7u;
            static const char *idn[8] = { "refe", "cnt", "next", "ref",
                                          "refs", "call", "ret", "end" };
            ps2_log("   -- ch%u DMAtag @%08X  %s qwc=%u addr=%08X",
                    e->ch, e->a, idn[id], qwc, e->c & 0xFFFFFFF0u);
        } else {
            u32 c = (e->a >> 24) & 0x7Fu;
            ps2_log("      ch%u code %08X  %-8s num=%-3u imm=%04X  "
                    "cl=%u wl=%u -> %u payload words%s",
                    e->ch, e->a, vif_cmd_name(c), (e->a >> 16) & 0xFFu,
                    e->a & 0xFFFFu, (e->c >> 8) & 0xFFu, e->c & 0xFFu, e->b,
                    (e->a >> 31) ? "  [i]" : "");
        }
    }
    ps2_log("==== end of VIF%d desync report ====", ch);
}

void ps2_vif_sync_report(void) {
    if (!vif_bad_cmd && !vif_bad_mscal && !vif_irq_codes) return;
    ps2_log("VIF stream: %llu undefined VIFcodes, %llu MSCALs rejected as "
            "out of micro memory, %llu codes carried the interrupt bit",
            (unsigned long long)vif_bad_cmd,
            (unsigned long long)vif_bad_mscal,
            (unsigned long long)vif_irq_codes);
    if (vif_stalls)
        ps2_log("VIF stream: %llu transfer(s) abandoned on VIF_STAT.ER1 "
                "(the rest of each was discarded, not executed)",
                (unsigned long long)vif_stalls);
}

ps2_vu *ps2_vu1_test_vu(void) { return &vu1; }
static void vu_run(ps2_vu *vu, u32 start);
void ps2_vu1_test_run(u32 start) {
    vu1_test_kicks = 1;
    vu_run(&vu1, start);
    vu1_test_kicks = 0;
}

void ps2_vu1_init(void) {
    { const char *e = getenv("PS2_VU_LIMIT");
      if (e) { unsigned long v = strtoul(e, NULL, 0);
               if (v >= 1000ul) vu_run_limit = vu0_run_limit = (u32)v; } }
    vu1.mem = ps2_vu1_memory();
    vu1.micro = ps2_vu1_microcode();
    vu1.mem_size = PS2_VU1_MEM_SIZE;
    vu1.micro_size = PS2_VU1_MICRO_SIZE;
    vu1.vf[0].f[0] = 0.0f;
    vu1.vf[0].f[1] = 0.0f;
    vu1.vf[0].f[2] = 0.0f;
    vu1.vf[0].f[3] = 1.0f;
    vif[1].is_vif1 = 1;
    vu1_ready = 1;
}

#include "ps2_vu_exec.h"
#include "ps2_vu_recomp.h"
#include <stddef.h>

static vu_dec vu1_dec[PS2_VU1_MICRO_SIZE / 8u];
static vu_dec vu0_dec[PS2_VU0_MICRO_SIZE / 8u];

enum { VU_RC_OFF, VU_RC_ON, VU_RC_SHADOW };
#define VU_RC_MAX 8
#define VU_KLOG_N 64
typedef struct {
    u32 n;
    u32 vi[VU_KLOG_N];
    u32 qw[VU_KLOG_N];
    u64 hash[VU_KLOG_N];
} vu_klog;
static const ps2_vu_recomp_prog *vu_rc_progs[VU_RC_MAX];
static u32 vu_rc_n;
static const ps2_vu_recomp_prog *vu_rc_live;
static int vu_rc_dirty = 1;
static int vu_rc_mode = -1;
static u64 vu_rc_runs, vu_rc_pairs, vu_rc_leaves;
#define VU_RC_LEAVE_PCS 8u
static struct { u32 pc; u64 n; } vu_rc_leave_at[VU_RC_LEAVE_PCS];

static void vu_rc_leave_note(u32 pc) {
    u32 i, low = 0;
    for (i = 0; i < VU_RC_LEAVE_PCS; i++) {
        if (vu_rc_leave_at[i].n && vu_rc_leave_at[i].pc == pc) {
            vu_rc_leave_at[i].n++;
            return;
        }
        if (vu_rc_leave_at[i].n < vu_rc_leave_at[low].n) low = i;
    }
    if (!vu_rc_leave_at[low].n) {
        vu_rc_leave_at[low].pc = pc;
        vu_rc_leave_at[low].n = 1;
    }
}
static u64 vu_rc_shadow_runs, vu_rc_shadow_bad;
static u32 vu_rc_reported;
static u32 vu_rc_last_stop, vu_rc_last_kicks;
static vu_klog *vu_klog_rec;
static int vu_kick_mute;
static void vu_klog_add(vu_klog *log, const ps2_vu *vu, u32 vi);
static void vu_pipe_reset(ps2_vu *vu);

void ps2_vu1_recomp_register(const ps2_vu_recomp_prog *prog) {
    if (vu_rc_n < VU_RC_MAX) vu_rc_progs[vu_rc_n++] = prog;
    vu_rc_dirty = 1;
}

static int vu_rc_mode_get(void) {
    if (vu_rc_mode < 0) {
        const char *off = getenv("PS2_VU_RECOMP");
        const char *shadow = getenv("PS2_VU_SHADOW");
        vu_rc_mode = (off && *off == '0') ? VU_RC_OFF
                   : (shadow && *shadow && *shadow != '0') ? VU_RC_SHADOW
                   : VU_RC_ON;
    }
    return vu_rc_mode;
}

static const ps2_vu_recomp_prog *vu_rc_match(const ps2_vu *vu) {
    u32 k;
    if (vu_rc_mode_get() == VU_RC_OFF) return NULL;
    if (!vu_rc_dirty) return vu_rc_live;
    vu_rc_dirty = 0;
    vu_rc_live = NULL;
    for (k = 0; k < vu_rc_n; k++) {
        const ps2_vu_recomp_prog *p = vu_rc_progs[k];
        static const ps2_vu_recomp_prog *announced[VU_RC_MAX];
        if (p->size > vu->micro_size || memcmp(vu->micro, p->image, p->size))
            continue;
        vu_rc_live = p;
        if (announced[k] != p) {
            announced[k] = p;
            ps2_log("vu1: micro memory holds %s (%u pairs): it runs recompiled%s",
                    p->name, p->size / 8u,
                    vu_rc_mode == VU_RC_SHADOW
                        ? ", each run checked against the interpreter "
                          "(PS2_VU_SHADOW)" : "");
        }
        break;
    }
    return vu_rc_live;
}

void ps2_vu_xgkick(ps2_vu *vu, u32 vi) {
    if (!vu->mem) return;
    if (PS2_UNLIKELY(vu_klog_rec != NULL)) vu_klog_add(vu_klog_rec, vu, vi);
    if (PS2_UNLIKELY(vu1_test_kicks || vu_kick_mute)) return;
    vu_stat_xgkick++;
    vu_stat_xgkick_qw += ps2_gif_kick(vu->mem, vu->mem_size, vi);
}

void ps2_vu_lower_diag(u32 ins) {
    u32 op = (ins >> 25) & 0x7Fu;
    vu_low_hist[op]++;
    if (op == 0x40) {
        u32 l6 = ins & 0x3Fu, h5 = (ins >> 6) & 0x1Fu;
        vu_sp_lo6[l6]++;
        vu_sp_hi5[h5]++;
        vu_sp_pair[l6][h5]++;
    }
}

void ps2_vu_lower_unknown(u32 op, u32 ins) {
    for (u32 k = 0; k < vu_unknown_n; k++)
        if (vu_unknown_lower[k] == op) return;
    if (vu_unknown_n < 64) {
        vu_unknown_lower[vu_unknown_n++] = op;
        ps2_log("vu: unimplemented lower opcode 0x%02X (insn %08X)", op, ins);
    }
}

static u32 vu_watch_pc = 0xFFFFFFFFu;
static u32 vu_watch_left;
static void vu_watch_init(void) {
    static int done;
    const char *e;
    if (done) return;
    done = 1;
    e = getenv("PS2_VU_WATCH");
    if (!e) return;
    vu_watch_pc = (u32)strtoul(e, NULL, 0) * 8u;
    { const char *c = strchr(e, ','); vu_watch_left = c ? (u32)strtoul(c + 1, NULL, 0) : 24u; }
    ps2_log("vu1: watching instruction %u (%u times)", vu_watch_pc / 8u, vu_watch_left);
}

static void vu_watch_hit(const ps2_vu *vu, u32 pc) {
    char line[256];
    int n = 0, i;
    for (i = 0; i < 16; i++)
        n += snprintf(line + n, sizeof line - (size_t)n, " %u:%u", i, vu->vi[i]);
    line[n] = 0;
    ps2_log("vu1 watch @%u  MAC=%04X STATUS=%03X CLIP=%06X  VF01=%g %g %g %g",
            pc / 8u, vu->mac, vu->status, vu->clip,
            (double)vu->vf[1].f[0], (double)vu->vf[1].f[1],
            (double)vu->vf[1].f[2], (double)vu->vf[1].f[3]);
    ps2_log("            VI:%s", line);
}

static void vu_prog_hash_update(ps2_vu *vu) {
    vu_prog_crc = vu_hash(vu->micro, vu->micro_size);
    vu_prog_dirty = 0;
}

static vu_prog *vu_census_enter(ps2_vu *vu, u32 start) {
    vu_prog *p;
    u32 i;
    if (!vu_census_enabled() || vu != &vu1 || !vu->micro) return NULL;
    if (vu_prog_dirty) vu_prog_hash_update(vu);
    for (i = 0; i < vu_prog_n; i++)
        if (vu_progs[i].crc == vu_prog_crc) { p = &vu_progs[i]; goto found; }
    if (vu_prog_n >= VU_PROG_N) { vu_prog_dropped++; return NULL; }
    p = &vu_progs[vu_prog_n++];
    p->crc = vu_prog_crc;
    p->image_size = vu->micro_size;
    p->image = (u8 *)malloc(vu->micro_size);
    if (!p->image) { vu_prog_n--; vu_prog_dropped++; return NULL; }
    memcpy(p->image, vu->micro, vu->micro_size);
    p->lo = vu->micro_size; p->hi = 0;
    for (i = 0; i < vu->micro_size; i += 8) {
        u64 pair;
        memcpy(&pair, p->image + i, 8);
        if (!pair) continue;
        if (i < p->lo) p->lo = i;
        if (i + 8u > p->hi) p->hi = i + 8u;
    }
    if (p->lo > p->hi) p->lo = p->hi = 0;
found:
    p->activations++;
    for (i = 0; i < p->n_entries; i++)
        if (p->entries[i] == start) { p->entry_n[i]++; return p; }
    if (p->n_entries < 32) {
        p->entries[p->n_entries] = start;
        p->entry_n[p->n_entries] = 1;
        p->n_entries++;
    }
    return p;
}

static void vu_interp(ps2_vu *vu, vu_dec *tab, ps2_vu_exit *st, u32 limit,
                      int watch, int prof, int trace, int diag) {
    s64 br = -1;
    s64 pending = -1;
    int ebit = 0;
    int stop = 0;
    u32 pc = st->pc;
    u32 guard = st->guard;
    const u8 *micro = vu->micro;
    u32 pcmask = vu->micro_size - 8u;
    while (!stop && guard < limit) {
        u32 lo, up;
        const vu_dec *d;
        guard++;
        vu->cycle++;
        if (PS2_UNLIKELY(watch) && pc == vu_watch_pc && vu_watch_left) {
            vu_watch_left--;
            watch = vu_watch_left != 0u;
            vu_watch_hit(vu, pc);
        }
        memcpy(&lo, micro + pc, 4);
        memcpy(&up, micro + pc + 4, 4);
        d = vu_fetch(tab, pc, lo, up);
        if (PS2_UNLIKELY(prof)) {
            u32 f = up & 0x3Fu;
            vu_pc_hist[(pc >> 3) & (VU_PROF_SLOTS - 1u)]++;
            vu_up_hist[((f & 0x3Cu) == 0x3Cu)
                       ? (0x80u | ((up & 3u) | ((up >> 4) & 0x7Cu)))
                       : f]++;
            if (!(up & 0x80000000u) && ((lo >> 25) & 0x7Fu) == 0x40u)
                vu_lo_sub_hist[lo & 0x7FFu]++;
        }
        if (PS2_UNLIKELY(trace) && guard <= 64)
            ps2_log("vu1:   %04X  lo=%08X up=%08X  lo_op=%02X lo11=%03X%s%s",
                    pc, lo, up, (lo >> 25) & 0x7Fu, lo & 0x7FFu,
                    (up & 0x40000000u) ? "  [E]" : "",
                    (up & 0x80000000u) ? "  [I]" : "");
        pc = (pc + 8) & pcmask;
        br = vu_exec_pair(vu, d, lo, up, pc, diag);
        if (ebit) { if (--ebit == 0) stop = 1; }
        else if (up & 0x40000000u) ebit = 1;
        if (pending >= 0) {
            pc = (u32)pending & pcmask;
            pending = -1;
        }
        if (br >= 0) pending = br;
    }
    st->pc = pc;
    st->guard = guard;
    st->stop = (u32)stop;
}

static void vu_exec(ps2_vu *vu, vu_dec *tab, ps2_vu_exit *st, u32 limit,
                    const ps2_vu_recomp_prog *prog, int watch, int prof,
                    int trace, int diag) {
    if (prog && st->pc < prog->size) {
        u32 g0 = st->guard;
        prog->run(vu, st, limit);
        vu_rc_runs++;
        vu_rc_pairs += st->guard - g0;
        if (st->stop || st->guard >= limit) return;
        vu_rc_leaves++;
        vu_rc_leave_note(st->pc);
    }
    vu_interp(vu, tab, st, limit, watch, prof, trace, diag);
}

static void vu_klog_add(vu_klog *log, const ps2_vu *vu, u32 vi) {
    u32 qwords = vu->mem_size / 16u, n = 0, i;
    u64 h = 1469598103934665603ull;
    while (n < qwords) {
        u64 tag;
        u32 nloop, nreg, flg;
        memcpy(&tag, vu->mem + ((vi + n) % qwords) * 16u, 8);
        nloop = (u32)(tag & 0x7FFFu);
        flg = (u32)((tag >> 58) & 3u);
        nreg = (u32)((tag >> 60) & 0xFu);
        if (!nreg) nreg = 16u;
        n += 1u + (flg == 0u ? nloop * nreg
                   : flg == 1u ? (nloop * nreg + 1u) / 2u : nloop);
        if ((tag >> 15) & 1u) break;
    }
    if (n > qwords) n = qwords;
    for (i = 0; i < n; i++) h = (h ^ vu_hash(vu->mem + ((vi + i) % qwords) * 16u, 16u))
                                * 1099511628211ull;
    if (log->n < VU_KLOG_N) {
        log->vi[log->n] = vi;
        log->qw[log->n] = n;
        log->hash[log->n] = h;
    }
    log->n++;
}

static int vu_pipe_live_same(const ps2_vu *a, const ps2_vu *b) {
    u32 i;
    if (a->fmac_n != b->fmac_n || a->fdiv.on != b->fdiv.on
        || a->efu.on != b->efu.on || a->ialu_n != b->ialu_n
        || a->vib_cycles != b->vib_cycles)
        return 0;
    for (i = 0; i < a->fmac_n; i++) {
        u32 x = (a->fmac_rd + i) & 3u, y = (b->fmac_rd + i) & 3u;
        if (a->fmac[x].start != b->fmac[y].start
            || a->fmac[x].flagreg != b->fmac[y].flagreg
            || a->fmac[x].mac != b->fmac[y].mac
            || a->fmac[x].status != b->fmac[y].status
            || a->fmac[x].clip != b->fmac[y].clip
            || a->fmac[x].reg_up != b->fmac[y].reg_up
            || a->fmac[x].mask_up != b->fmac[y].mask_up
            || a->fmac[x].reg_lo != b->fmac[y].reg_lo
            || a->fmac[x].mask_lo != b->fmac[y].mask_lo)
            return 0;
    }
    if (a->fdiv.on && (a->fdiv.start + a->fdiv.lat != b->fdiv.start + b->fdiv.lat
                       || memcmp(&a->fdiv.q, &b->fdiv.q, 4)
                       || a->fdiv.status != b->fdiv.status))
        return 0;
    if (a->efu.on && (a->efu.start + a->efu.lat != b->efu.start + b->efu.lat
                      || memcmp(&a->efu.p, &b->efu.p, 4)))
        return 0;
    for (i = 0; i < a->ialu_n; i++) {
        u32 x = (a->ialu_rd + i) & 3u, y = (b->ialu_rd + i) & 3u;
        if (a->ialu[x].start + a->ialu[x].lat != b->ialu[y].start + b->ialu[y].lat
            || a->ialu[x].vi != b->ialu[y].vi)
            return 0;
    }
    return !a->vib_cycles
           || (a->vib_reg == b->vib_reg && a->vib_old == b->vib_old);
}

static int vu_rc_diff(const ps2_vu *a, const ps2_vu_exit *sa, const vu_klog *la,
                      const ps2_vu *b, const ps2_vu_exit *sb, const vu_klog *lb,
                      u32 start, const char *what) {
    char why[160];
    u32 i, n;
    why[0] = 0;
    if (sa->pc != sb->pc || sa->stop != sb->stop || sa->guard != sb->guard)
        snprintf(why, sizeof why, "exit pc %04X/%04X stop %u/%u pairs %u/%u",
                 sa->pc, sb->pc, sa->stop, sb->stop, sa->guard, sb->guard);
    for (i = 0; !why[0] && i < 32; i++)
        if (memcmp(&a->vf[i], &b->vf[i], 16))
            snprintf(why, sizeof why, "vf%02u %08X %08X %08X %08X / %08X %08X %08X %08X",
                     i, a->vf[i].u[0], a->vf[i].u[1], a->vf[i].u[2], a->vf[i].u[3],
                     b->vf[i].u[0], b->vf[i].u[1], b->vf[i].u[2], b->vf[i].u[3]);
    if (!why[0] && memcmp(&a->acc, &b->acc, 16))
        snprintf(why, sizeof why, "ACC");
    for (i = 0; !why[0] && i < 16; i++)
        if (a->vi[i] != b->vi[i])
            snprintf(why, sizeof why, "vi%02u %04X / %04X", i, a->vi[i], b->vi[i]);
    if (!why[0] && (memcmp(&a->q, &b->q, 4) || memcmp(&a->p, &b->p, 4)
                    || memcmp(&a->i, &b->i, 4) || a->r != b->r
                    || memcmp(&a->q_i, &b->q_i, 4) || memcmp(&a->p_i, &b->p_i, 4)))
        snprintf(why, sizeof why, "Q/P/I/R");
    if (!why[0] && (a->status != b->status || a->mac != b->mac || a->clip != b->clip
                    || a->status_i != b->status_i || a->mac_i != b->mac_i
                    || a->clip_i != b->clip_i))
        snprintf(why, sizeof why, "flags status %03X/%03X mac %04X/%04X clip %06X/%06X",
                 a->status, b->status, a->mac, b->mac, a->clip, b->clip);
    if (!why[0] && a->cycle != b->cycle)
        snprintf(why, sizeof why, "cycle %llu/%llu", (unsigned long long)a->cycle,
                 (unsigned long long)b->cycle);
    if (!why[0] && (!vu_pipe_live_same(a, b) || a->top != b->top
                    || a->itop != b->itop))
        snprintf(why, sizeof why, "pipeline state");
    for (i = 0; !why[0] && i < a->mem_size; i += 16u)
        if (memcmp(a->mem + i, b->mem + i, 16))
            snprintf(why, sizeof why, "memory at qw %u", i / 16u);
    if (!why[0] && la->n != lb->n)
        snprintf(why, sizeof why, "XGKICK count %u/%u", la->n, lb->n);
    n = la->n < VU_KLOG_N ? la->n : VU_KLOG_N;
    for (i = 0; !why[0] && i < n; i++)
        if (la->vi[i] != lb->vi[i] || la->qw[i] != lb->qw[i]
            || la->hash[i] != lb->hash[i])
            snprintf(why, sizeof why, "XGKICK %u: qw %u+%u / %u+%u%s", i,
                     la->vi[i], la->qw[i], lb->vi[i], lb->qw[i],
                     la->hash[i] != lb->hash[i] ? ", other data" : "");
    if (!why[0]) return 0;
    if (vu_rc_reported++ < 8)
        ps2_log("vu1: recompiled %s from %04X differs from the interpreter: %s",
                what, start, why);
    return 1;
}

static u32 vu_rc_check(const ps2_vu_recomp_prog *prog, const ps2_vu *in,
                       const u8 *mem, u32 start, u32 limit, const char *what) {
    static u8 mem_a[PS2_VU1_MEM_SIZE] __attribute__((aligned(16)));
    static u8 mem_b[PS2_VU1_MEM_SIZE] __attribute__((aligned(16)));
    static vu_klog log_a, log_b;
    ps2_vu a = *in, b = *in;
    ps2_vu_exit sa = {start, 0, 0}, sb = {start, 0, 0};
#if VU_SIMD
    u32 mxcsr = _mm_getcsr();
    _mm_setcsr(PS2_EE_MXCSR);
#endif
    memcpy(mem_a, mem, in->mem_size);
    memcpy(mem_b, mem, in->mem_size);
    a.mem = mem_a;
    b.mem = mem_b;
    log_a.n = log_b.n = 0;
    vu_kick_mute = 1;
    vu_klog_rec = &log_a;
    vu_exec(&a, vu1_dec, &sa, limit, prog, 0, 0, 0, 0);
    vu_flush_all(&a);
    vu_klog_rec = &log_b;
    vu_exec(&b, vu1_dec, &sb, limit, NULL, 0, 0, 0, 0);
    vu_flush_all(&b);
    vu_klog_rec = NULL;
    vu_kick_mute = 0;
#if VU_SIMD
    _mm_setcsr(mxcsr);
#endif
    vu_rc_last_stop = sb.stop;
    vu_rc_last_kicks = log_b.n;
    return (u32)vu_rc_diff(&a, &sa, &log_a, &b, &sb, &log_b, start, what);
}

static ps2_vu vu_sh_in;
static u8 vu_sh_mem[PS2_VU1_MEM_SIZE] __attribute__((aligned(16)));
static vu_klog vu_sh_log_real, vu_sh_log_copy;

static void vu_shadow_begin(const ps2_vu *vu) {
    vu_sh_in = *vu;
    memcpy(vu_sh_mem, vu->mem, vu->mem_size);
    vu_sh_log_real.n = 0;
    vu_klog_rec = &vu_sh_log_real;
}

static void vu_shadow_end(const ps2_vu *vu, const ps2_vu_recomp_prog *prog,
                          u32 start, const ps2_vu_exit *st, u32 limit) {
    ps2_vu copy = vu_sh_in;
    ps2_vu_exit cst = {start, 0, 0};
    copy.mem = vu_sh_mem;
    vu_sh_log_copy.n = 0;
    vu_klog_rec = &vu_sh_log_copy;
    vu_kick_mute = 1;
    vu_exec(&copy, vu1_dec, &cst, limit, NULL, 0, 0, 0, 0);
    vu_flush_all(&copy);
    vu_kick_mute = 0;
    vu_klog_rec = NULL;
    vu_rc_shadow_runs++;
    if (vu_rc_diff(vu, st, &vu_sh_log_real, &copy, &cst, &vu_sh_log_copy, start,
                   prog->name))
        vu_rc_shadow_bad++;
}

#define VU_CAP_MAGIC "VUCAP1\0\0"

typedef struct {
    u32 start, pad;
    ps2_vu vu;
} vu_cap_rec;

static FILE *vu_cap_file;
static u32 vu_cap_left;
static u64 vu_cap_from;
static int vu_cap_state = -1;

u64 ps2_kernel_vblank_count(void);

static void vu_capture(const ps2_vu *vu, u32 start) {
    vu_cap_rec rec;
    if (vu_cap_state < 0) {
        const char *e = getenv("PS2_VU_CAPTURE");
        char path[512];
        const char *colon;
        size_t n;
        vu_cap_state = 0;
        if (!e || !*e) return;
        colon = strchr(e, ':');
        n = colon ? (size_t)(colon - e) : strlen(e);
        if (n >= sizeof path) n = sizeof path - 1u;
        memcpy(path, e, n);
        path[n] = 0;
        vu_cap_left = 2000u;
        if (colon) {
            char *end;
            vu_cap_left = (u32)strtoul(colon + 1, &end, 0);
            if (*end == ':') vu_cap_from = strtoull(end + 1, NULL, 0);
        }
        vu_cap_file = fopen(path, "wb");
        if (!vu_cap_file) { ps2_log("vu1: cannot write the capture %s", path); return; }
        fwrite(VU_CAP_MAGIC, 1, 8, vu_cap_file);
        fwrite(&vu->micro_size, 4, 1, vu_cap_file);
        fwrite(&vu->mem_size, 4, 1, vu_cap_file);
        fwrite(vu->micro, 1, vu->micro_size, vu_cap_file);
        vu_cap_state = 1;
        ps2_log("vu1: capturing %u runs from field %llu into %s (PS2_VU_CAPTURE)",
                vu_cap_left, (unsigned long long)vu_cap_from, path);
    }
    if (vu_cap_state != 1 || ps2_kernel_vblank_count() < vu_cap_from) return;
    memset(&rec, 0, sizeof rec);
    rec.start = start;
    rec.vu = *vu;
    rec.vu.mem = NULL;
    rec.vu.micro = NULL;
    fwrite(&rec, sizeof rec, 1, vu_cap_file);
    fwrite(vu->mem, 1, vu->mem_size, vu_cap_file);
    if (--vu_cap_left == 0) {
        fclose(vu_cap_file);
        vu_cap_file = NULL;
        vu_cap_state = 2;
        ps2_log("vu1: capture complete");
    }
}

static double vu_bench_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static double vu_bench_pass(const vu_cap_rec *recs, const u8 *mems, u32 n,
                            u32 reps, const ps2_vu_recomp_prog *prog, int exec,
                            u64 *pairs) {
    static u8 mem[PS2_VU1_MEM_SIZE] __attribute__((aligned(16)));
    double t0 = vu_bench_now();
    u32 r, k;
    *pairs = 0;
    for (r = 0; r < reps; r++)
        for (k = 0; k < n; k++) {
            ps2_vu v = recs[k].vu;
            ps2_vu_exit st = {recs[k].start, 0, 0};
            memcpy(mem, mems + (size_t)k * v.mem_size, v.mem_size);
            v.mem = mem;
            v.micro = vu1.micro;
            if (!exec) continue;
            vu_exec(&v, vu1_dec, &st, vu_run_limit, prog, 0, 0, 0, 0);
            vu_flush_all(&v);
            *pairs += st.guard;
        }
    return vu_bench_now() - t0;
}

int ps2_vu_bench(const char *path, u32 reps) {
    FILE *f = fopen(path, "rb");
    char magic[8];
    u32 micro_size, mem_size, n = 0, cap = 0, k, bad = 0;
    vu_cap_rec *recs = NULL;
    u8 *mems = NULL;
    const ps2_vu_recomp_prog *prog;
    u64 pairs_rc, pairs_in, pairs_copy;
    double t_copy, t_rc, t_in;
#if VU_SIMD
    u32 mxcsr = _mm_getcsr();
#endif
    if (!f) { ps2_log("vu bench: cannot open %s", path); return 1; }
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, VU_CAP_MAGIC, 8)
        || fread(&micro_size, 4, 1, f) != 1 || fread(&mem_size, 4, 1, f) != 1
        || micro_size != vu1.micro_size || mem_size != vu1.mem_size
        || fread(vu1.micro, 1, micro_size, f) != micro_size) {
        ps2_log("vu bench: %s is not a VU1 capture of this build", path);
        fclose(f);
        return 1;
    }
    for (;;) {
        vu_cap_rec rec;
        if (fread(&rec, sizeof rec, 1, f) != 1) break;
        if (n == cap) {
            cap = cap ? cap * 2u : 256u;
            recs = (vu_cap_rec *)realloc(recs, cap * sizeof *recs);
            mems = (u8 *)realloc(mems, (size_t)cap * mem_size);
            if (!recs || !mems) { ps2_log("vu bench: out of memory"); fclose(f); return 1; }
        }
        recs[n] = rec;
        recs[n].vu.micro = vu1.micro;
        if (fread(mems + (size_t)n * mem_size, 1, mem_size, f) != mem_size) break;
        n++;
    }
    fclose(f);
    vu_rc_dirty = 1;
    prog = vu_rc_match(&vu1);
    ps2_log("vu bench: %u captured runs from %s, %s", n, path,
            prog ? prog->name : "no recompiled program matches the image");
    if (!n || !prog) { free(recs); free(mems); return 1; }
    for (k = 0; k < n; k++) {
        bad += vu_rc_check(prog, &recs[k].vu, mems + (size_t)k * mem_size,
                           recs[k].start, vu_run_limit, prog->name);
    }
    ps2_log("vu bench: recompiled and interpreter agree on %u of %u runs", n - bad, n);
    vu_kick_mute = 1;
#if VU_SIMD
    _mm_setcsr(PS2_EE_MXCSR);
#endif
    t_copy = vu_bench_pass(recs, mems, n, reps, NULL, 0, &pairs_copy);
    t_rc = vu_bench_pass(recs, mems, n, reps, prog, 1, &pairs_rc);
    t_in = vu_bench_pass(recs, mems, n, reps, NULL, 1, &pairs_in);
#if VU_SIMD
    _mm_setcsr(mxcsr);
#endif
    vu_kick_mute = 0;
    ps2_log("vu bench: %u reps x %u runs; state restore %.2f ms in all",
            reps, n, t_copy * 1e3);
    ps2_log("vu bench: recompiled  %llu pairs in %.1f ms = %.2f ns/pair "
            "(%.2f without the restore)", (unsigned long long)pairs_rc,
            t_rc * 1e3, t_rc * 1e9 / (double)pairs_rc,
            (t_rc - t_copy) * 1e9 / (double)pairs_rc);
    ps2_log("vu bench: interpreter %llu pairs in %.1f ms = %.2f ns/pair "
            "(%.2f without the restore)", (unsigned long long)pairs_in,
            t_in * 1e3, t_in * 1e9 / (double)pairs_in,
            (t_in - t_copy) * 1e9 / (double)pairs_in);
    free(recs);
    free(mems);
    return bad ? 1 : 0;
}

static void vu_run(ps2_vu *vu, u32 start) {
    u32 pc = start & (vu->micro_size - 8u);
    vu_prog *census = vu_census_enter(vu, pc);
    vu_watch_init();
    u32 guard;
    u64 kicks_before = vu_stat_xgkick;
    int stop;
    int trace = 0;
    ps2_vu_exit st = {pc, 0, 0};
    static int budget = -1;
    static u64 traced;
    if (budget < 0) {
        const char *e = getenv("PS2_TRACE_VU");
        budget = e ? (int)strtol(e, NULL, 0) : 0;
    }
    if (budget > 0 && ps2_diag_armed && vu != &ps2_cpu.vu0
        && traced < (u64)budget) {
        traced++;
        trace = 1;
        ps2_log("vu1: run %llu starts at %04X (instruction %u)",
                (unsigned long long)traced, start, start / 8u);
    }
    vu->running = 1;
    { PS2_PHASE_BEGIN(PS2_PH_VU);
    {
        u32 limit = vu == &ps2_cpu.vu0 ? vu0_run_limit : vu_run_limit;
        vu_dec *tab = vu == &vu1 ? vu1_dec : vu0_dec;
        int watch = (vu_watch_left != 0u) && ps2_diag_armed;
        int prof = vu_profile_on() && vu != &ps2_cpu.vu0;
        int diag = ps2_diag_armed;
        const ps2_vu_recomp_prog *prog = NULL;
        int shadow = 0;
#if VU_SIMD
        u32 mxcsr = _mm_getcsr();
        _mm_setcsr(PS2_EE_MXCSR);
#endif
        if (vu != &vu1) {
            vu->mac_i = vu->mac;
            vu->status_i = vu->status;
            vu->clip_i = vu->clip;
            vu->q_i = vu->q;
            vu->p_i = vu->p;
        }
        if (vu == &vu1 && !watch && !prof && !trace) prog = vu_rc_match(vu);
        if (prog) vu_capture(vu, st.pc);
        if (prog && prog->size > st.pc && vu_rc_mode == VU_RC_SHADOW) {
            shadow = 1;
            vu_shadow_begin(vu);
        }
        vu_exec(vu, tab, &st, limit, prog, watch, prof, trace, diag);
        vu_flush_all(vu);
        if (shadow) vu_shadow_end(vu, prog, pc, &st, limit);
#if VU_SIMD
        _mm_setcsr(mxcsr);
#endif
    }
    pc = st.pc;
    guard = st.guard;
    stop = (int)st.stop;
    vu->tpc = pc;
    if (census) {
        census->insns += guard;
        census->kicks += vu_stat_xgkick - kicks_before;
    }
    vu_stat_insns += guard;
    if (vu == &vu1) {
        speed_vu1_runs++; speed_vu1_insns+=guard;
        if (!stop) speed_vu1_guards++;
    }
    if (PS2_UNLIKELY(vu_profile == 1) && vu != &ps2_cpu.vu0) {
        u32 slot = (start >> 3) & (VU_PROF_SLOTS - 1u);
        vu_prog_insns[slot] += guard;
        vu_prog_runs[slot]++;
    }
    if (vu != &ps2_cpu.vu0) {
        u32 b = 0, g = guard;
        while (g > 1u && b < 23u) { g >>= 1; b++; }
        vu_runlen_hist[b]++;
        if (vu_stat_xgkick != kicks_before) vu_runs_with_kick++;
    }
    if (!stop) {
        vu->tpc = 0;
        vu_stat_guard_hits++;
        if (vu_stat_guard_hits <= 4) {
            u32 a;
            ps2_log("vu1: RUNAWAY run started at %04X, still at %04X after "
                    "%u instructions and was stopped", start, pc, guard);
            for (a = (pc >= 48u ? pc - 48u : 0u); a <= pc + 24u
                 && a + 8u <= vu->micro_size; a += 8u) {
                u32 l, u;
                memcpy(&l, vu->micro + a, 4);
                memcpy(&u, vu->micro + a + 4, 4);
                ps2_log("   %04X lo=%08X up=%08X  lo_prim=%02X lo11=%03X%s%s%s",
                        a, l, u, (l >> 25) & 0x7Fu, l & 0x7FFu,
                        a == pc ? "   <-- here" : "",
                        (u & 0x40000000u) ? "  [E]" : "",
                        (u & 0x80000000u) ? "  [I]" : "");
            }
        }
    }
    if (trace)
        ps2_log("vu1: run ended after %u instructions (%s), tpc=%04X", guard,
                stop ? "stopped" : "hit the instruction guard", pc);
    PS2_PHASE_END(PS2_PH_VU); }
    vu->running = 0;
}

static u32 vu_rc_rand(u64 *s) {
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return (u32)(*s >> 16);
}

static u32 vu_rc_rand_float(u64 *s) {
    static const float pick[8] = {0.0f, 1.0f, -1.0f, 0.5f, 2.0f, -3.25f,
                                  100.0f, 1.0e-3f};
    u32 r = vu_rc_rand(s), u;
    float f;
    if (r & 1u) {
        f = pick[(r >> 1) & 7u];
        memcpy(&u, &f, 4);
        return u;
    }
    return (vu_rc_rand(s) & 0x807FFFFFu) | ((120u + (r >> 4) % 16u) << 23);
}

static void vu_rc_random_state(ps2_vu *vu, u8 *mem, u64 *s) {
    u32 i, k;
    for (i = 1; i < 32; i++)
        for (k = 0; k < 4; k++) vu->vf[i].u[k] = vu_rc_rand_float(s);
    for (k = 0; k < 4; k++) vu->acc.u[k] = vu_rc_rand_float(s);
    vu->vi[0] = 0;
    for (i = 1; i < 16; i++) vu->vi[i] = (u16)(vu_rc_rand(s) & 0x3FFu);
    for (i = 0; i < vu->mem_size; i += 4) {
        u32 r = vu_rc_rand(s);
        u32 w = (r & 3u) ? vu_rc_rand_float(s) : (vu_rc_rand(s) & 0x3FFu);
        memcpy(mem + i, &w, 4);
    }
    memcpy(&vu->q, (u32[]){vu_rc_rand_float(s)}, 4);
    memcpy(&vu->p, (u32[]){vu_rc_rand_float(s)}, 4);
    memcpy(&vu->i, (u32[]){vu_rc_rand_float(s)}, 4);
    vu->r = vu_rc_rand(s) & 0x7FFFFFu;
    vu->status = vu_rc_rand(s) & 0xFFFu;
    vu->mac = vu_rc_rand(s) & 0xFFFFu;
    vu->clip = vu_rc_rand(s) & 0xFFFFFFu;
    vu->top = vu_rc_rand(s) & 0x3FFu;
    vu->itop = vu_rc_rand(s) & 0x3FFu;
    vu->cycle = vu_rc_rand(s);
}

static u32 vu_rc_random_contract(void) {
    static u8 mem[PS2_VU1_MEM_SIZE] __attribute__((aligned(16)));
    u32 k, bad = 0;
    if (!vu_rc_n) {
        ps2_log("  no recompiled VU1 program is linked into this build: the "
                "random-state contract has nothing to check");
        return 0;
    }
    for (k = 0; k < vu_rc_n; k++) {
        const ps2_vu_recomp_prog *p = vu_rc_progs[k];
        u64 seed = 0x9E3779B97F4A7C15ull + k, pairs0 = vu_rc_pairs;
        u64 leaves0 = vu_rc_leaves;
        u32 i, kicks = 0, stops = 0, found = 0;
        memset(vu1.micro, 0, vu1.micro_size);
        memcpy(vu1.micro, p->image, p->size);
        vu_rc_dirty = 1;
        for (i = 0; i < 512; i++) {
            ps2_vu in = vu1;
            u32 pick = vu_rc_rand(&seed);
            u32 start = (p->n_entries && (i & 1u))
                ? p->entries[pick % p->n_entries]
                : (pick % (p->size / 8u)) * 8u;
            vu_rc_random_state(&in, mem, &seed);
            vu_pipe_reset(&in);
            found = vu_rc_check(p, &in, mem, start, 4096u, p->name);
            bad += found;
            if (!found && vu_rc_last_stop) stops++;
            kicks += vu_rc_last_kicks;
        }
        ps2_log("  %s: 512 runs from random states and entry points, %llu "
                "recompiled pairs, %u stopped by an E bit, %u XGKICKs, %llu "
                "left for the interpreter, %u differences", p->name,
                (unsigned long long)(vu_rc_pairs - pairs0), stops, kicks,
                (unsigned long long)(vu_rc_leaves - leaves0), bad);
    }
    memset(vu1.micro, 0, vu1.micro_size);
    vu_rc_dirty = 1;
    return bad;
}

void ps2_vu0_callms(ps2_ctx *ctx, u32 addr) {
    ps2_vu0_advance(ctx, 5);
    vu_run(&ctx->vu0, addr);
}

#define VIF_UNPACK_CENSUS_N 48
static struct {
    u32 cmd, cl, wl, num, m, flg, addr;
    u64 n;
} vif_unpack_cens[VIF_UNPACK_CENSUS_N];
static unsigned vif_unpack_cens_n;

static void vif_unpack_census(u32 cmd, u32 cl, u32 wl, u32 num, u32 m,
                              u32 flg, u32 addr) {
    unsigned i;
    for (i = 0; i < vif_unpack_cens_n; i++) {
        if (vif_unpack_cens[i].cmd == cmd && vif_unpack_cens[i].cl == cl
            && vif_unpack_cens[i].wl == wl && vif_unpack_cens[i].num == num
            && vif_unpack_cens[i].m == m && vif_unpack_cens[i].flg == flg
            && vif_unpack_cens[i].addr == addr) {
            vif_unpack_cens[i].n++;
            return;
        }
    }
    if (vif_unpack_cens_n >= VIF_UNPACK_CENSUS_N) return;
    i = vif_unpack_cens_n++;
    vif_unpack_cens[i].cmd = cmd; vif_unpack_cens[i].cl = cl;
    vif_unpack_cens[i].wl = wl;   vif_unpack_cens[i].num = num;
    vif_unpack_cens[i].m = m;     vif_unpack_cens[i].flg = flg;
    vif_unpack_cens[i].addr = addr;
    vif_unpack_cens[i].n = 1;
}

void ps2_vif_unpack_report(void) {
    static const char *fmt[16] = {
        "S-32", "S-16", "S-8", "?", "V2-32", "V2-16", "V2-8", "?",
        "V3-32", "V3-16", "V3-8", "?", "V4-32", "V4-16", "V4-8", "V4-5"
    };
    unsigned i;
    if (!vif_unpack_cens_n) return;
    ps2_log("VIF1 UNPACK census (%u distinct):", vif_unpack_cens_n);
    for (i = 0; i < vif_unpack_cens_n; i++)
        ps2_log("   %-6s cmd=%02X num=%-3u cl=%-3u wl=%-3u %s %s addr=%u  x%llu",
                fmt[vif_unpack_cens[i].cmd & 15u], vif_unpack_cens[i].cmd,
                vif_unpack_cens[i].num, vif_unpack_cens[i].cl,
                vif_unpack_cens[i].wl,
                vif_unpack_cens[i].m ? "mask" : "----",
                vif_unpack_cens[i].flg ? "+TOPS" : "     ",
                vif_unpack_cens[i].addr,
                (unsigned long long)vif_unpack_cens[i].n);
}

static u32 vif_unpack_bits(const ps2_vif *v) {
    return (32u >> v->unpack_vl) * (v->unpack_vn + 1u);
}

static int vif_unpack_is_fill(const ps2_vif *v) {
    u32 cl = v->unpack_cl, wl = v->unpack_wl;
    if (cl >= wl) return 0;
    return (v->unpack_written % wl) >= cl;
}

static int vif_bench_slow;

static u32 vif_unpack_dest(const ps2_vif *v) {
    u32 n = v->unpack_written, cl = v->unpack_cl, wl = v->unpack_wl;
    if (cl == wl && !vif_bench_slow) return v->unpack_base + n;
    if (cl >= wl) return v->unpack_base + cl * (n / wl) + (n % wl);
    return v->unpack_base + n;
}

static void vif_unpack_emit(ps2_vif *v, ps2_vu *vu, const u32 *data, int have) {
    u32 addr = (vif_unpack_dest(v) * 16u) & (vu->mem_size - 16u);
    u32 cycle;
    if (have == 4 && !v->unpack_m && (!v->mode || v->unpack_vl == 3u) && !vif_bench_slow) {
        memcpy(vu->mem + addr, data, 16);
        v->unpack_written++;
        if (v->unpack_num) v->unpack_num--;
        if (v->num) v->num--;
        return;
    }
    cycle = v->unpack_written % (v->unpack_wl ? v->unpack_wl : 1u);
    u32 row_sel = cycle < 3u ? cycle : 3u;
    int i;
    for (i = 0; i < 4; i++) {
        u32 m = v->unpack_m ? ((v->mask >> (row_sel * 8u + (u32)i * 2u)) & 3u) : 0u;
        u32 val;
        if (m == 3u) continue;
        if (m == 1u) { val = v->row[i]; }
        else if (m == 2u) { val = v->col[row_sel]; }
        else {
            if (i >= have) continue;
            val = data[i];
            if (v->mode && v->unpack_vl != 3u) {
                val = val + v->row[i];
                if (v->mode == 2u) v->row[i] = val;
            }
        }
        memcpy(vu->mem + addr + (u32)i * 4u, &val, 4);
    }
    v->unpack_written++;
    if (v->unpack_num) v->unpack_num--;
    if (v->num) v->num--;
}

static void vif_unpack_fill(ps2_vif *v, ps2_vu *vu) {
    static const u32 none[4] = {0, 0, 0, 0};
    vif_unpack_emit(v, vu, none, 0);
}

static void vif_unpack_element(ps2_vif *v, ps2_vu *vu) {
    u32 out[4] = {0, 0, 0, 0};
    u32 comps = v->unpack_vn + 1u;
    u32 i;
    int have;
    if (v->unpack_vl == 3u) {
        u32 h = v->elem[0] & 0xFFFFu;
        out[0] = (h & 0x1Fu) << 3;
        out[1] = ((h >> 5) & 0x1Fu) << 3;
        out[2] = ((h >> 10) & 0x1Fu) << 3;
        out[3] = ((h >> 15) & 1u) << 7;
        have = 4;
    } else {
        for (i = 0; i < (comps == 3u ? 4u : comps); i++) {
            u32 raw = v->elem[i];
            switch (v->unpack_vl) {
            case 0: out[i] = raw; break;
            case 1: out[i] = v->unpack_usn ? (raw & 0xFFFFu)
                                           : (u32)(s32)(s16)(u16)raw; break;
            default: out[i] = v->unpack_usn ? (raw & 0xFFu)
                                            : (u32)(s32)(s8)(u8)raw; break;
            }
        }
        if (comps == 1u) { out[1] = out[2] = out[3] = out[0]; have = 4; }
        else if (comps == 2u) {
            out[2] = out[0];
            out[3] = v->unpack_vl == 0u && (v->unpack_align & 1u) ? 0u : out[1];
            have = 4;
        } else have = 4;
    }
    vif_unpack_emit(v, vu, out, have);
}

static int vif_v3_zero_w(const ps2_vif *v) {
    u32 n = v->unpack_index, a = v->unpack_align;
    if (v->unpack_vl == 0u) return (n & 1u) != (a & 1u);
    if (v->unpack_vl == 1u)
        return !((n + 1u) & 1u) && ((((n + 1u) / 4u + 1u + 4u - a) & 3u) == 0);
    return n + 1u != (a & 1u);
}
static void vif_unpack_drain(ps2_vif *v, ps2_vu *vu) {
    u32 cbits = (v->unpack_vl == 3u) ? 16u : (32u >> v->unpack_vl);
    u32 need = (v->unpack_vl == 3u) ? 1u : (v->unpack_vn + 1u);
    while (v->unpack_num) {
        if (v->elem_n == 0 && vif_unpack_is_fill(v)) { vif_unpack_fill(v, vu); continue; }
        if (v->elem_n == need) {
            if (need == 3u) {
                if (!vif_v3_zero_w(v) && v->nbits < cbits) return;
                v->elem[3] = vif_v3_zero_w(v) ? 0u : (u32)v->bits;
            }
            v->elem_n = 0;
            vif_unpack_element(v, vu);
            v->unpack_index++;
            continue;
        }
        if (v->nbits < cbits) return;
        v->elem[v->elem_n++] = (u32)v->bits;
        v->bits >>= cbits;
        v->nbits -= cbits;
    }
}

static void vif_unpack_stream(ps2_vif *v, ps2_vu *vu, u32 w) {
    v->bits |= (u64)w << v->nbits;
    v->nbits += 32u;
    vif_unpack_drain(v, vu);
    if (!v->wait) {
        if (v->nbits && v->elem_n == 0) { v->bits = 0; v->nbits = 0; }
        while (v->unpack_num && vif_unpack_is_fill(v)) vif_unpack_fill(v, vu);
    }
}

static void vif_unpack_word(ps2_vif *v, ps2_vu *vu, u32 w) {
    PS2_PHASE_BEGIN(PS2_PH_UNPACK);
    vif_unpack_stream(v, vu, w);
    PS2_PHASE_END(PS2_PH_UNPACK);
}

static void vif_activate(ps2_vif *v, ps2_vu *vu) {
    v->itop = v->itops;
    v->top = v->tops;
    v->dbf ^= 1u;
    v->tops = v->base + (v->dbf ? v->offset : 0u);
    vu->top = v->top;
    vu->itop = v->itop;
    if (v->is_vif1) {
        u32 hdr[4] = {0, 0, 0, 0};
        if (vu->mem)
            memcpy(hdr, vu->mem + ((v->top * 16u) & (vu->mem_size - 16u)), 16);
        vu_top_hist[hdr[0] & 0xFFFFu ? (hdr[0] & 0xFFFFu) < 64u
                                     ? (hdr[0] & 0xFFFFu) : 64u : 0u]++;
        if (ps2_diag_armed) {
            static u64 shown;
            if (shown++ < 16)
                ps2_log("vif1: activate  TOP=%u TOPS=%u BASE=%u OFST=%u DBF=%u "
                        "ITOP=%u | header %08X %08X %08X %08X  (word0 low half "
                        "%u -- NOT a vertex count, see ps2_vu.c)",
                        v->top, v->tops, v->base, v->offset, v->dbf, v->itop,
                        hdr[0], hdr[1], hdr[2], hdr[3], hdr[0] & 0xFFFFu);
        }
    }
}

static void vif_exec_code(ps2_vif *v, u32 code) {
    u32 irq = code >> 31;
    u32 cmd = (code >> 24) & 0x7Fu;
    {
        static int budget = -1;
        static u64 nseen[2];
        static int was_armed;
        if (budget < 0) {
            const char *e = getenv("PS2_TRACE_VIF");
            budget = e ? (int)strtol(e, NULL, 0) : 0;
        }
        if (budget > 0) {
            if (ps2_diag_armed && !was_armed) nseen[0] = nseen[1] = 0;
            was_armed = ps2_diag_armed;
            if (ps2_diag_armed
                && nseen[v->is_vif1 ? 1 : 0]++ < (u64)budget)
                ps2_log("vif%d: code %08X  cmd=%02X num=%u imm=%04X  %s%s",
                        v->is_vif1 ? 1 : 0, code, cmd,
                        (code >> 16) & 0xFFu, code & 0xFFFFu,
                        vif_cmd_name(cmd), (code >> 31) ? "  [i]" : "");
        }
    }
    u32 num = (code >> 16) & 0xFFu;
    u32 imm = code & 0xFFFFu;
    ps2_vu *vu = v->is_vif1 ? &vu1 : &ps2_cpu.vu0;

    vif_cmd_hist[v->is_vif1 ? 1 : 0][cmd]++;
    v->code = code;
    v->cmd = cmd;
    v->num = num;
    v->imm = imm;
    v->wait = 0;

    vif_ring_push(VIF_EV_CODE, v->is_vif1 ? 1 : 0, code, 0,
                  ((v->cycle_cl & 0xFFu) << 8) | (v->cycle_wl & 0xFFu));
    if (irq) {
        vif_irq_codes++;
        ps2_intc_raise(v->is_vif1 ? PS2_INTC_VIF1 : PS2_INTC_VIF0);
    }
    if (!vif_cmd_valid(cmd)) {
        vif_bad_cmd++;
        if (!v->err_stall) vif_stalls++;
        v->err_stall = 1;
        vif_desync_report("undefined VIFcode", v->is_vif1 ? 1 : 0, code);
        return;
    }

    if (cmd >= 0x60) {
        u32 elems = num ? num : 256u;
        u32 cl, wl, read_elems, ebits;
        v->unpack_vl = cmd & 3u;
        v->unpack_vn = (cmd >> 2) & 3u;
        v->unpack_m = (cmd >> 4) & 1u;
        v->unpack_usn = (imm >> 14) & 1u;
        v->unpack_base = (imm & 0x3FFu)
                       + ((v->is_vif1 && ((imm >> 15) & 1u)) ? v->tops : 0u);
        v->addr = v->unpack_base;
        v->unpack_num = elems;
        v->unpack_written = 0;
        v->unpack_index = 0;
        v->unpack_align = v->word_lane ? v->word_lane : 4u;
        v->bits = 0; v->nbits = 0; v->elem_n = 0;
        cl = v->cycle_cl ? v->cycle_cl : 256u;
        wl = v->cycle_wl ? v->cycle_wl : 256u;
        v->unpack_cl = cl;
        v->unpack_wl = wl;
        if (wl > cl) {
            u32 rem = elems % wl;
            read_elems = cl * (elems / wl) + (rem > cl ? cl : rem);
        } else {
            read_elems = elems;
        }
        ebits = vif_unpack_bits(v);
        v->wait = (read_elems * ebits + 31u) / 32u;
        if (v->is_vif1) vif_unpack_census(cmd, cl, wl, elems, v->unpack_m,
                                          (imm >> 15) & 1u, imm & 0x3FFu);
        if (!v->wait) {
            ps2_vu *tvu = v->is_vif1 ? &vu1 : &ps2_cpu.vu0;
            while (v->unpack_num && vif_unpack_is_fill(v)) vif_unpack_fill(v, tvu);
        }
        return;
    }
    switch (cmd) {
    case 0x00: break;
    case 0x01: v->cycle_cl = imm & 0xFFu; v->cycle_wl = (imm >> 8) & 0xFFu; break;
    case 0x02:
        v->offset = imm & 0x3FFu;
        v->dbf = 0;
        v->tops = v->base;
        break;
    case 0x03:
        v->base = imm & 0x3FFu;
        v->tops = v->base + (v->dbf ? v->offset : 0u);
        break;
    case 0x04: v->itops = imm & 0x3FFu; break;
    case 0x05: v->mode = imm & 3u; break;
    case 0x06: break;
    case 0x07: v->mark = imm; break;
    case 0x10: case 0x11: case 0x13: break;
    case 0x14:
    case 0x15:
        if (imm * 8u >= vu->micro_size) {
            vif_bad_mscal++;
            vif_desync_report("MSCAL outside micro memory", v->is_vif1 ? 1 : 0,
                              code);
            break;
        }
        vif_activate(v, vu);
        vu_stat_mscal++;
        if (v->is_vif1) {
            vu_mscal_at[((imm * 8u) >> 10) & 63u]++;
            if (ps2_diag_armed) {
                static u64 shown;
                if (shown++ < 12)
                    ps2_log("vu1: MSCAL imm=%04X -> byte %04X (instruction %u)",
                            imm, imm * 8u, imm);
            }
        }
        if (vu1_ready || !v->is_vif1) vu_run(vu, imm * 8u);
        break;
    case 0x17:
        vif_activate(v, vu);
        vu_stat_mscal++;
        if (v->is_vif1) vu_mscnt_n++;
        if (vu1_ready || !v->is_vif1) vu_run(vu, vu->tpc);
        break;
    case 0x20: v->wait = 1; break;
    case 0x30: v->wait = 4; break;
    case 0x31: v->wait = 4; break;
    case 0x4A: {
        u32 insns = num ? num : 256u;
        u32 base = (imm & 0xFFFFu) * 8u;
        if (base + insns * 8u > vu->micro_size) {
            vif_bad_cmd++;
            if (!v->err_stall) vif_stalls++;
            v->err_stall = 1;
            vif_desync_report("MPG outside micro memory",
                              v->is_vif1 ? 1 : 0, code);
            break;
        }
        v->mpg_addr = base;
        v->wait = insns * 2u;
        break;
    }
    case 0x50:
    case 0x51:
        v->direct_left = imm ? imm : 65536u;
        v->wait = v->direct_left * 4u;
        break;
    default:
        break;
    }
}

static void vif_data_qw(ps2_vif *v, const ps2_reg128 *q) {
    ps2_vu *vu = v->is_vif1 ? &vu1 : &ps2_cpu.vu0;
    switch (v->cmd) {
    case 0x20: v->mask = q->uw[0]; break;
    case 0x30: memcpy(v->row, q->uw, 16); break;
    case 0x31: memcpy(v->col, q->uw, 16); break;
    case 0x4A: {
        u32 off = v->mpg_addr;
        if (off + 16u > vu->micro_size) break;
        vu_stat_mpg++;
        if (memcmp(vu->micro + off, q, 16) != 0) {
            memcpy(vu->micro + off, q, 16);
            vu_prog_dirty = 1;
            vu_rc_dirty = 1;
        }
        if (v->is_vif1) {
            vu_mpg_at[(off >> 10) & 63u]++;
            if (off < vu_mpg_lo) vu_mpg_lo = off;
            if (off + 16u > vu_mpg_hi) vu_mpg_hi = off + 16u;
        }
        v->mpg_addr += 16;
        break;
    }
    case 0x50:
    case 0x51:
        ps2_gif_path = 2;
        ps2_gif_transfer(q, 1);
        ps2_gif_path = 0;
        break;
    default:
        break;
    }
}

static void vif_word(ps2_vif *v, u32 w) {
    v->word_lane = (v->word_lane + 1u) & 3u;
    if (!v->wait && v->unpack_num && v->elem_n == 3u) {
        v->bits = w; v->nbits = 32;
        vif_unpack_drain(v, v->is_vif1 ? &vu1 : &ps2_cpu.vu0);
        v->bits = 0; v->nbits = 0;
    }
    if (v->err_stall) return;
    if (!v->wait) {
        vif_exec_code(v, w);
        vif_ring_setwait(v->wait);
        v->accn = 0;
        return;
    }
    v->wait--;
    if (v->cmd >= 0x60) {
        vu_stat_unpack++;
        vif_unpack_word(v, v->is_vif1 ? &vu1 : &ps2_cpu.vu0, w);
        return;
    }
    v->acc[v->accn++] = w;
    if (v->accn == 4 || v->wait == 0) {
        ps2_reg128 q;
        while (v->accn < 4) v->acc[v->accn++] = 0;
        memcpy(&q, v->acc, 16);
        v->accn = 0;
        vif_data_qw(v, &q);
    }
}

static void vif_quadword(ps2_vif *v, const u32 *words) {
    u32 lane = 0;
    v->word_lane = 0;
    while (lane < 4u) {
        if (v->wait && v->cmd >= 0x60u && !v->err_stall) {
            u32 avail = 4u - lane;
            u32 n = v->wait < avail ? v->wait : avail;
            ps2_vu *vu = v->is_vif1 ? &vu1 : &ps2_cpu.vu0;
            u32 k;
            PS2_PHASE_BEGIN(PS2_PH_UNPACK);
            for (k = 0; k < n; k++) {
                v->wait--;
                vif_unpack_stream(v, vu, words[lane + k]);
            }
            PS2_PHASE_END(PS2_PH_UNPACK);
            vu_stat_unpack += n;
            lane += n;
            v->word_lane = lane & 3u;
            continue;
        }
        vif_word(v, words[lane]);
        lane++;
    }
}

static int vif_unpack_bulk_ok(const ps2_vif *v) {
    if (v->nbits || v->elem_n || v->unpack_m || v->mode || vif_bench_slow
        || v->unpack_cl != v->unpack_wl)
        return 0;
    switch (v->unpack_vn * 4u + v->unpack_vl) {
    case 0: case 8: case 12: case 5: case 13: case 14: return 1;
    default: return 0;
    }
}

static u32 vif_unpack_bulk(ps2_vif *v, ps2_vu *vu, const u8 *src, u32 avail) {
    const u32 vn = v->unpack_vn, vl = v->unpack_vl, usn = v->unpack_usn;
    const u32 wpe = vl == 0u ? vn + 1u : vl == 1u ? (vn + 1u) / 2u : 1u;
    const u32 wrap = vu->mem_size - 16u;
    u32 n, used = 0;
    n = vn == 2u ? (avail > 3u ? (avail - 1u) / 3u : 0u) : avail / wpe;
    if (n > v->unpack_num) n = v->unpack_num;
    for (u32 j = 0; j < n; j++, used += wpe) {
        const u8 *s = src + (size_t)used * 4u;
        u32 out[4], w0, w1;
        switch (vn * 4u + vl) {
        case 0:
            memcpy(out, s, 4);
            out[1] = out[2] = out[3] = out[0];
            break;
        case 8:
            memcpy(out, s, 12);
            memcpy(&w0, s + 12, 4);
            out[3] = vif_v3_zero_w(v) ? 0u : w0;
            break;
        case 12:
            memcpy(out, s, 16);
            break;
        case 5:
            memcpy(&w0, s, 4);
            out[0] = usn ? (w0 & 0xFFFFu) : (u32)(s32)(s16)(u16)w0;
            out[1] = usn ? (w0 >> 16) : (u32)(s32)(s16)(u16)(w0 >> 16);
            out[2] = out[0];
            out[3] = out[1];
            break;
        case 13:
            memcpy(&w0, s, 4);
            memcpy(&w1, s + 4, 4);
            out[0] = usn ? (w0 & 0xFFFFu) : (u32)(s32)(s16)(u16)w0;
            out[1] = usn ? (w0 >> 16) : (u32)(s32)(s16)(u16)(w0 >> 16);
            out[2] = usn ? (w1 & 0xFFFFu) : (u32)(s32)(s16)(u16)w1;
            out[3] = usn ? (w1 >> 16) : (u32)(s32)(s16)(u16)(w1 >> 16);
            break;
        default:
            memcpy(&w0, s, 4);
            for (u32 c = 0; c < 4u; c++) {
                const u32 b = (w0 >> (c * 8u)) & 0xFFu;
                out[c] = usn ? b : (u32)(s32)(s8)(u8)b;
            }
            break;
        }
        memcpy(vu->mem + (((v->unpack_base + v->unpack_written) * 16u) & wrap), out, 16);
        v->unpack_written++;
        v->unpack_num--;
        if (v->num) v->num--;
        v->unpack_index++;
    }
    v->wait -= used;
    return used;
}

static u32 vif_stream_qwords(ps2_vif *v, const u8 *src, u32 qi, u32 qwc) {
    u32 lane = 0;
    v->word_lane = 0;
    while (lane < 4u) {
        if (v->wait && v->cmd >= 0x60u && !v->err_stall) {
            ps2_vu *vu = v->is_vif1 ? &vu1 : &ps2_cpu.vu0;
            u32 words[4], avail, n, k;
            if (vif_unpack_bulk_ok(v)) {
                u32 used;
                avail = (qwc - qi) * 4u - lane;
                if (avail > v->wait) avail = v->wait;
                PS2_PHASE_BEGIN(PS2_PH_UNPACK);
                used = vif_unpack_bulk(v, vu, src + (size_t)qi * 16u + lane * 4u, avail);
                if (used && !v->wait)
                    while (v->unpack_num && vif_unpack_is_fill(v)) vif_unpack_fill(v, vu);
                PS2_PHASE_END(PS2_PH_UNPACK);
                if (used) {
                    vu_stat_unpack += used;
                    qi += (lane + used) / 4u;
                    lane = (lane + used) & 3u;
                    v->word_lane = lane;
                    if (qi >= qwc) return qwc;
                    continue;
                }
            }
            memcpy(words, src + (size_t)qi * 16u, 16);
            avail = 4u - lane;
            n = v->wait < avail ? v->wait : avail;
            PS2_PHASE_BEGIN(PS2_PH_UNPACK);
            for (k = 0; k < n; k++) {
                v->wait--;
                vif_unpack_stream(v, vu, words[lane + k]);
            }
            PS2_PHASE_END(PS2_PH_UNPACK);
            vu_stat_unpack += n;
            lane += n;
            v->word_lane = lane & 3u;
            continue;
        }
        {
            u32 w;
            memcpy(&w, src + (size_t)qi * 16u + lane * 4u, 4);
            vif_word(v, w);
        }
        lane++;
    }
    return qi + 1u;
}

void ps2_vif_fifo(int which, const ps2_reg128 *q) {
    ps2_vif *v = &vif[which & 1];
    PS2_PHASE_BEGIN(PS2_PH_VIF);
    vif_quadword(v, q->uw);
    PS2_PHASE_END(PS2_PH_VIF);
}

void ps2_vif_transfer(int which, const ps2_reg128 *q, u32 qwc) {
    ps2_vif *v = &vif[which & 1];
    const u8 *src = (const u8 *)q;
    PS2_PHASE_BEGIN(PS2_PH_VIF);
    for (u32 i = 0; i < qwc && !v->err_stall;) {
        if ((v->cmd == 0x50u || v->cmd == 0x51u) && v->wait >= 4u
            && !v->accn && !ps2_diag_armed && !g_cap_shallow && !g_cap_deep) {
            u32 n = v->wait / 4u;
            if (n > qwc - i) n = qwc - i;
            v->wait -= n * 4u;
            v->word_lane = 0;
            memcpy(v->acc, src + (size_t)(i + n - 1u) * 16u, 16);
            ps2_gif_path = 2;
            ps2_gif_transfer((const ps2_reg128 *)(src + (size_t)i * 16u), n);
            ps2_gif_path = 0;
            i += n;
            continue;
        }
        if (ps2_diag_armed || g_cap_shallow || g_cap_deep) {
            u32 words[4];
            memcpy(words, src + (size_t)i * 16u, sizeof(words));
            vif_quadword(v, words);
            i++;
            continue;
        }
        i = vif_stream_qwords(v, src, i, qwc);
    }
    PS2_PHASE_END(PS2_PH_VIF);
}

int ps2_vif_stalled(int which) { return vif[which & 1].err_stall != 0; }

void ps2_vu_state_save(ps2_state_put put, void *ud) {
    put(ud, "vu1_micro", vu1.micro, vu1.micro ? vu1.micro_size : 0);
    put(ud, "vu1_mem",   vu1.mem,   vu1.mem   ? vu1.mem_size   : 0);
    put(ud, "vu1_regs",  &vu1, sizeof vu1);
    put(ud, "vu0_micro", ps2_cpu.vu0.micro,
        ps2_cpu.vu0.micro ? ps2_cpu.vu0.micro_size : 0);
    put(ud, "vu0_mem",   ps2_cpu.vu0.mem,
        ps2_cpu.vu0.mem   ? ps2_cpu.vu0.mem_size   : 0);
    put(ud, "vu0_regs",  &ps2_cpu.vu0, sizeof ps2_cpu.vu0);
    put(ud, "vif0",      &vif[0], sizeof vif[0]);
    put(ud, "vif1",      &vif[1], sizeof vif[1]);
    put(ud, "vif_ring",  vif_ring, sizeof vif_ring);
    put(ud, "vif_ring_seq", &vif_ring_seq, sizeof vif_ring_seq);
}

_Static_assert(sizeof(ps2_vif) <= PS2_CAP_VIF_BLOB,
               "ps2_vif has outgrown the capture blob; raise PS2_CAP_VIF_BLOB");

void ps2_vu_cap_save(ps2_vu_capstate *st) {
    memset(st, 0, sizeof *st);
    st->vu1 = vu1;
    st->vu0 = ps2_cpu.vu0;
    st->vu1.mem = st->vu1.micro = NULL;
    st->vu0.mem = st->vu0.micro = NULL;
    st->vif_size = (u32)sizeof(ps2_vif);
    memcpy(st->vif[0], &vif[0], sizeof(ps2_vif));
    memcpy(st->vif[1], &vif[1], sizeof(ps2_vif));
}

void ps2_vu_cap_load(const ps2_vu_capstate *st) {
    u8 *mem, *micro;
    u32 msz, usz;
    if (st->vif_size != (u32)sizeof(ps2_vif) && st->vif_size != ((offsetof(ps2_vif, word_lane) + 7u) & ~7u)) {
        ps2_log("cap: VIF state is %u bytes in the capture and %u in this "
                "build -- VIF latches not restored", st->vif_size,
                (u32)sizeof(ps2_vif));
    } else {
        memset(vif, 0, sizeof(vif));
        memcpy(&vif[0], st->vif[0], st->vif_size);
        memcpy(&vif[1], st->vif[1], st->vif_size);
        if (st->vif_size != sizeof(ps2_vif)) {
            for (unsigned i=0;i<2;i++) vif[i].word_lane=vif[i].unpack_align=vif[i].unpack_index=0;
            ps2_log("cap: legacy VIF snapshot lacks source alignment; recapture for exact replay");
        }
        vif[1].is_vif1 = 1;
    }
    mem = vu1.mem; micro = vu1.micro; msz = vu1.mem_size; usz = vu1.micro_size;
    vu_prog_dirty = 1;
    vu_rc_dirty = 1;
    vu1 = st->vu1;
    vu1.mem = mem; vu1.micro = micro;
    vu1.mem_size = msz; vu1.micro_size = usz;
    mem = ps2_cpu.vu0.mem; micro = ps2_cpu.vu0.micro;
    msz = ps2_cpu.vu0.mem_size; usz = ps2_cpu.vu0.micro_size;
    ps2_cpu.vu0 = st->vu0;
    ps2_cpu.vu0.mem = mem; ps2_cpu.vu0.micro = micro;
    ps2_cpu.vu0.mem_size = msz; ps2_cpu.vu0.micro_size = usz;
}

u8 *ps2_vu_cap_mem(int which, u32 *size) {
    ps2_vu *v = which ? &vu1 : &ps2_cpu.vu0;
    if (size) *size = v->mem ? v->mem_size : 0u;
    return v->mem;
}

u8 *ps2_vu_cap_micro(int which, u32 *size) {
    ps2_vu *v = which ? &vu1 : &ps2_cpu.vu0;
    if (size) *size = v->micro ? v->micro_size : 0u;
    return v->micro;
}

void ps2_vif_clear_stall(int which) {
    ps2_vif *v = &vif[which & 1];
    if (!v->err_stall) return;
    v->err_stall = 0;
    v->wait = 0;
    v->accn = 0;
    v->direct_left = 0;
    v->unpack_num = 0;
    v->bits = 0;
    v->nbits = 0;
    v->elem_n = 0;
}

void ps2_vif_fbrst(int which, u32 val) {
    ps2_vif *v = &vif[which & 1];
    if (val & 1u) {
        v->err_stall = 0;
        v->wait = 0; v->accn = 0; v->direct_left = 0; v->unpack_num = 0;
        v->bits = 0; v->nbits = 0; v->elem_n = 0;
    }
    if (val & 8u) ps2_vif_clear_stall(which);
}

void ps2_vif_write(int which, u32 word) {
    PS2_PHASE_BEGIN(PS2_PH_VIF);
    if (which & 0x80) vif[which & 1].word_lane = ((u32)which >> 1) & 3u;
    vif_word(&vif[which & 1], word);
    PS2_PHASE_END(PS2_PH_VIF);
}

void ps2_vu_stats(u32 *unknown_lower_ops) { *unknown_lower_ops = vu_unknown_n; }

void ps2_vu_perf(u64 *insns, u64 *runs) {
    if (insns) *insns = vu_stat_insns;
    if (runs) *runs = vu_stat_mscal + vu_mscnt_n;
}

void ps2_vif_hist_report(void) {
    for (int w = 0; w < 2; w++) {
        char line[512];
        int n = 0;
        for (int c = 0; c < 256; c++) {
            if (!vif_cmd_hist[w][c]) continue;
            n += snprintf(line + n, sizeof(line) - (size_t)n, " %02X:%llu",
                          c, (unsigned long long)vif_cmd_hist[w][c]);
            if (n > 400) break;
        }
        if (n) ps2_log("vif%d codes:%s", w, line);
    }
    ps2_vif_sync_report();
}

void ps2_vu_census_dump(void) {
    char path[512];
    FILE *mf;
    u32 i, j;
    if (!vu_census_enabled() || !vu_prog_n) return;
    ps2_mkdir_p("out/vu_programs");
    snprintf(path, sizeof path, "out/vu_programs/manifest.json");
    mf = fopen(path, "wb");
    if (!mf) { ps2_log("vu1: cannot write %s", path); return; }
    fprintf(mf, "{\n  \"programs\": [\n");
    for (i = 0; i < vu_prog_n; i++) {
        vu_prog *p = &vu_progs[i];
        FILE *bf;
        snprintf(path, sizeof path, "out/vu_programs/vu1_%016llx.bin",
                 (unsigned long long)p->crc);
        bf = fopen(path, "wb");
        if (bf) { fwrite(p->image, 1, p->image_size, bf); fclose(bf); }
        fprintf(mf, "    {\n      \"crc\": \"%016llx\",\n"
                    "      \"image\": \"vu1_%016llx.bin\",\n"
                    "      \"bytes\": %u,\n"
                    "      \"code_lo\": %u,\n      \"code_hi\": %u,\n"
                    "      \"activations\": %llu,\n"
                    "      \"instructions\": %llu,\n"
                    "      \"xgkicks\": %llu,\n"
                    "      \"entries\": [",
                (unsigned long long)p->crc, (unsigned long long)p->crc,
                p->image_size, p->lo, p->hi,
                (unsigned long long)p->activations,
                (unsigned long long)p->insns,
                (unsigned long long)p->kicks);
        for (j = 0; j < p->n_entries; j++)
            fprintf(mf, "%s\n        {\"pc\": %u, \"count\": %llu}",
                    j ? "," : "", p->entries[j],
                    (unsigned long long)p->entry_n[j]);
        fprintf(mf, "\n      ]\n    }%s\n", i + 1 < vu_prog_n ? "," : "");
    }
    fprintf(mf, "  ],\n  \"dropped\": %llu\n}\n",
            (unsigned long long)vu_prog_dropped);
    fclose(mf);
    ps2_log("vu1: wrote out/vu_programs/manifest.json (%u images)", vu_prog_n);
}

void ps2_vu_census_report(void) {
    u32 i, j;
    if (!vu_census_enabled()) return;
    if (!vu_prog_n) { ps2_log("vu1 census: no microprogram ever ran"); return; }
    ps2_log("vu1 census: %u distinct microcode images%s", vu_prog_n,
            vu_prog_dropped ? "  (TABLE FULL -- some were not recorded)" : "");
    for (i = 0; i < vu_prog_n; i++) {
        vu_prog *p = &vu_progs[i];
        char line[400];
        int n = 0;
        for (j = 0; j < p->n_entries && n < 300; j++)
            n += snprintf(line + n, sizeof line - (size_t)n, " %04X(x%llu)",
                          p->entries[j], (unsigned long long)p->entry_n[j]);
        line[n] = 0;
        ps2_log("  %016llx  code %04X..%04X (%u pairs)  %llu runs, "
                "%llu insns, %llu kicks", (unsigned long long)p->crc,
                p->lo, p->hi, (p->hi - p->lo) / 8u,
                (unsigned long long)p->activations,
                (unsigned long long)p->insns,
                (unsigned long long)p->kicks);
        ps2_log("     entries:%s%s", line,
                p->n_entries >= 32 ? "  (32 shown, list full)" : "");
    }
    ps2_vu_census_dump();
}

void ps2_vu_micro_report(void) {
    unsigned i;
    u32 a;
    unsigned progs = 0, xgk = 0;
    ps2_vu_census_report();
    if (vu_mpg_lo == 0xFFFFFFFFu) { ps2_log("vu1: no microcode uploaded"); return; }
    ps2_log("vu1: microcode occupies %04X..%04X (instructions %u..%u)",
            vu_mpg_lo, vu_mpg_hi, vu_mpg_lo / 8u, vu_mpg_hi / 8u);
    ps2_log("vu1: MPG quadwords by 1 KB bucket:");
    for (i = 0; i < 64; i++)
        if (vu_mpg_at[i])
            ps2_log("   %04X..%04X  x%llu", i * 1024u, i * 1024u + 1023u,
                    (unsigned long long)vu_mpg_at[i]);
    ps2_log("vu1: MSCAL start addresses by 1 KB bucket (MSCNT x%llu, all at 0):",
            (unsigned long long)vu_mscnt_n);
    for (i = 0; i < 64; i++)
        if (vu_mscal_at[i])
            ps2_log("   %04X..%04X  x%llu", i * 1024u, i * 1024u + 1023u,
                    (unsigned long long)vu_mscal_at[i]);
    for (a = 0; a + 8u <= vu1.micro_size; a += 8u) {
        u32 lo, up;
        memcpy(&lo, vu1.micro + a, 4);
        memcpy(&up, vu1.micro + a + 4, 4);
        if (up & 0x40000000u) progs++;
        if (!(up & 0x80000000u) && ((lo >> 25) & 0x7Fu) == 0x40
            && (lo & 0x7FFu) == 0x6FCu) {
            if (xgk < 8)
                ps2_log("   XGKICK resident at %04X (instruction %u), Is=VI%02u",
                        a, a / 8u, (lo >> 11) & 0x1Fu);
            xgk++;
        }
    }
    ps2_log("vu1: %llu instructions executed, %llu runs hit the guard%s",
            (unsigned long long)vu_stat_insns,
            (unsigned long long)vu_stat_guard_hits,
            vu_stat_guard_hits ? "  (each reset the continue-PC to 0, so the "
                                 "next activation re-enters the program)" : "");
    if (vu_rc_runs)
        ps2_log("vu1: %llu runs entered recompiled code: %llu pairs (%.1f%% of "
                "all), %llu left it for the interpreter",
                (unsigned long long)vu_rc_runs, (unsigned long long)vu_rc_pairs,
                vu_stat_insns ? 100.0 * (double)vu_rc_pairs / (double)vu_stat_insns
                              : 0.0,
                (unsigned long long)vu_rc_leaves);
    if (vu_rc_leaves) {
        char line[256];
        int n = 0;
        u32 i;
        for (i = 0; i < VU_RC_LEAVE_PCS && n < (int)sizeof line - 24; i++)
            if (vu_rc_leave_at[i].n)
                n += snprintf(line + n, sizeof line - (size_t)n, " %04X(x%llu)",
                              vu_rc_leave_at[i].pc,
                              (unsigned long long)vu_rc_leave_at[i].n);
        line[n] = 0;
        ps2_log("vu1: the interpreter took over at:%s", line);
    }
    if (vu_rc_shadow_runs)
        ps2_log("vu1: PS2_VU_SHADOW compared %llu recompiled runs with the "
                "interpreter: %llu differ", (unsigned long long)vu_rc_shadow_runs,
                (unsigned long long)vu_rc_shadow_bad);
    {
        u64 tot = 0, zero = vu_top_hist[0];
        char line[512];
        int n = 0;
        unsigned i;
        for (i = 0; i < 66; i++) tot += vu_top_hist[i];
        for (i = 1; i < 66 && n < 400; i++)
            if (vu_top_hist[i])
                n += snprintf(line + n, sizeof line - (size_t)n, " %u:%llu",
                              i, (unsigned long long)vu_top_hist[i]);
        line[n] = 0;
        ps2_log("vu1: vertex counts at TOP -- %llu activations, %llu with a "
                "count of ZERO%s", (unsigned long long)tot,
                (unsigned long long)zero, tot && zero == tot
                ? "  <-- the double buffer is not advancing" : "");
        if (n) ps2_log("   counts (64 = 64 or more):%s", line);
    }
    {   char line[512];
        int n = 0;
        unsigned i;
        for (i = 0; i < 24 && n < 400; i++)
            if (vu_runlen_hist[i])
                n += snprintf(line + n, sizeof line - (size_t)n, " %u:%llu",
                              1u << i, (unsigned long long)vu_runlen_hist[i]);
        line[n] = 0;
        ps2_log("vu1: run lengths by power of two:%s", line);
        ps2_log("vu1: %llu of %llu runs reached an XGKICK",
                (unsigned long long)vu_runs_with_kick,
                (unsigned long long)vu_stat_mscal);
    }
    ps2_vif_unpack_report();
    ps2_log("vu1: XGKICK moved %llu quadwords in %llu kicks (%.1f qw each)",
            (unsigned long long)vu_stat_xgkick_qw,
            (unsigned long long)vu_stat_xgkick,
            vu_stat_xgkick ? (double)vu_stat_xgkick_qw / (double)vu_stat_xgkick
                           : 0.0);
    ps2_log("vu1: %u [E] markers and %u XGKICKs resident in micro memory",
            progs, xgk);
    {
        u32 k;
        for (k = 1370; k < 1392 && k * 8u + 8u <= vu1.micro_size; k++) {
            u32 lo, up;
            memcpy(&lo, vu1.micro + k * 8u, 4);
            memcpy(&up, vu1.micro + k * 8u + 4, 4);
            ps2_log("   tail[%u] lo=%08X up=%08X  lo11=%03X%s%s", k, lo, up,
                    lo & 0x7FFu, (up & 0x40000000u) ? "  [E]" : "",
                    (up & 0x80000000u) ? "  [I]" : "");
        }
    }
    {
        u32 k;
        for (k = 0; k < 6 && k * 8u + 8u <= vu1.micro_size; k++) {
            u32 lo, up;
            memcpy(&lo, vu1.micro + k * 8u, 4);
            memcpy(&up, vu1.micro + k * 8u + 4, 4);
            ps2_log("   micro[%u] lo=%08X up=%08X%s", k, lo, up,
                    (up & 0x40000000u) ? "  [E]" : "");
        }
    }
}

void ps2_vu_dump(void) {
    FILE *fp;
    if (!PS2_ENV("PS2_DUMP_VU1")) return;
    fp = fopen("vu1_micro.bin", "wb");
    if (fp) { fwrite(vu1.micro, 1, vu1.micro_size, fp); fclose(fp);
              ps2_log("vu1: micro memory written to vu1_micro.bin (%u bytes)",
                      vu1.micro_size); }
    fp = fopen("vu1_data.bin", "wb");
    if (fp) { fwrite(vu1.mem, 1, vu1.mem_size, fp); fclose(fp);
              ps2_log("vu1: data memory written to vu1_data.bin (%u bytes)",
                      vu1.mem_size); }
}

static const char *vu_up_name(u32 k) {
    static const char *bc = "xyzw";
    static char buf[24];
    static const char *base[8] = { "ADD", "SUB", "MADD", "MSUB",
                                   "MAX", "MINI", "MUL", "?" };
    if (k < 0x80u) {
        if (k < 0x1Cu) {
            snprintf(buf, sizeof buf, "%s%c", base[k >> 2], bc[k & 3]);
            return buf;
        }
        switch (k) {
        case 0x1C: return "MULq";   case 0x1D: return "MAXi";
        case 0x1E: return "MULi";   case 0x1F: return "MINIi";
        case 0x20: return "ADDq";   case 0x21: return "MADDq";
        case 0x22: return "ADDi";   case 0x23: return "MADDi";
        case 0x24: return "SUBq";   case 0x25: return "MSUBq";
        case 0x26: return "SUBi";   case 0x27: return "MSUBi";
        case 0x28: return "ADD";    case 0x29: return "MADD";
        case 0x2A: return "MUL";    case 0x2B: return "MAX";
        case 0x2C: return "SUB";    case 0x2D: return "MSUB";
        case 0x2E: return "OPMSUB"; case 0x2F: return "MINI";
        default: break;
        }
    } else {
        u32 sub = k & 0x7Fu;
        if (sub < 0x10u) {
            static const char *a[4] = { "ADDA", "SUBA", "MADDA", "MSUBA" };
            snprintf(buf, sizeof buf, "%s%c", a[sub >> 2], bc[sub & 3]);
            return buf;
        }
        switch (sub) {
        case 0x1D: return "ABS";    case 0x1F: return "CLIP";
        case 0x2A: return "MULA";   case 0x2E: return "OPMULA";
        case 0x2F: return "NOP";
        default: break;
        }
        if (sub >= 0x10u && sub <= 0x13u) return "ITOF";
        if (sub >= 0x14u && sub <= 0x17u) return "FTOI";
        if (sub >= 0x18u && sub <= 0x1Bu) return "MULAbc";
    }
    snprintf(buf, sizeof buf, "?%02X", k);
    return buf;
}

static const char *vu_lo_name(u32 sub) {
    switch (sub) {
    case 0x33C: return "MOVE/NOP"; case 0x33D: return "MR32";
    case 0x37C: return "LQI";      case 0x37D: return "SQI";
    case 0x37E: return "LQD";      case 0x37F: return "SQD";
    case 0x3BC: return "DIV";      case 0x3BD: return "SQRT";
    case 0x3BE: return "RSQRT";    case 0x3BF: return "WAITQ";
    case 0x3FC: return "MTIR";     case 0x3FD: return "MFIR";
    case 0x3FE: return "ILWR";     case 0x3FF: return "ISWR";
    case 0x43C: return "RNEXT";    case 0x43D: return "RGET";
    case 0x43E: return "RINIT";    case 0x43F: return "RXOR";
    case 0x67C: return "MFP";      case 0x6BC: return "XTOP";
    case 0x6BD: return "XITOP";    case 0x6FC: return "XGKICK";
    default: break;
    }
    if ((sub & 0x3Fu) == 0x30u) return "IADD";
    if ((sub & 0x3Fu) == 0x31u) return "ISUB";
    if ((sub & 0x3Fu) == 0x32u) return "IADDI";
    if ((sub & 0x3Fu) == 0x34u) return "IAND";
    if ((sub & 0x3Fu) == 0x35u) return "IOR";
    return "?";
}

void ps2_vu_profile_report(void) {
    u64 tot = 0, ptot = 0;
    unsigned i, shown;
    if (vu_profile != 1) return;
    for (i = 0; i < VU_PROF_SLOTS; i++) tot += vu_pc_hist[i];
    if (!tot) { ps2_log("vu1 profile: nothing executed"); return; }
    for (i = 0; i < VU_PROF_SLOTS; i++) ptot += vu_prog_insns[i];

    ps2_log("---- VU1 execution profile (%llu instructions) ----",
            (unsigned long long)tot);
    ps2_log("  by microprogram (MSCAL entry point), instructions first:");
    for (shown = 0; shown < 12; shown++) {
        unsigned best = 0; u64 bv = 0;
        for (i = 0; i < VU_PROF_SLOTS; i++)
            if (vu_prog_insns[i] > bv) { bv = vu_prog_insns[i]; best = i; }
        if (!bv) break;
        ps2_log("    %04X  %6.2f%%  %12llu insns  %8llu runs  %6.0f insns/run",
                best * 8u, 100.0 * (double)bv / (double)ptot,
                (unsigned long long)bv,
                (unsigned long long)vu_prog_runs[best],
                (double)bv / (double)(vu_prog_runs[best] ? vu_prog_runs[best] : 1));
        vu_prog_insns[best] = 0;
    }
    ps2_log("  hottest instruction slots:");
    for (shown = 0; shown < 16; shown++) {
        unsigned best = 0; u64 bv = 0;
        for (i = 0; i < VU_PROF_SLOTS; i++)
            if (vu_pc_hist[i] > bv) { bv = vu_pc_hist[i]; best = i; }
        if (!bv) break;
        ps2_log("    %04X  %5.2f%%  x%llu", best * 8u,
                100.0 * (double)bv / (double)tot, (unsigned long long)bv);
        vu_pc_hist[best] = 0;
    }
    ps2_log("  upper opcodes as executed:");
    for (shown = 0; shown < 12; shown++) {
        unsigned best = 0; u64 bv = 0;
        for (i = 0; i < 256; i++)
            if (vu_up_hist[i] > bv) { bv = vu_up_hist[i]; best = i; }
        if (!bv) break;
        ps2_log("    %-10s %5.2f%%  x%llu", vu_up_name(best),
                100.0 * (double)bv / (double)tot, (unsigned long long)bv);
        vu_up_hist[best] = 0;
    }
    ps2_log("  lower special-group opcodes as executed:");
    for (shown = 0; shown < 12; shown++) {
        unsigned best = 0; u64 bv = 0;
        for (i = 0; i < 2048; i++)
            if (vu_lo_sub_hist[i] > bv) { bv = vu_lo_sub_hist[i]; best = i; }
        if (!bv) break;
        ps2_log("    %-10s %5.2f%%  x%llu  (%03X)", vu_lo_name(best),
                100.0 * (double)bv / (double)tot,
                (unsigned long long)bv, best);
        vu_lo_sub_hist[best] = 0;
    }
}

void ps2_vu_lower_hist_report(void) {
    unsigned i, j;
    u64 tot = 0;
    for (i = 0; i < 128; i++) tot += vu_low_hist[i];
    if (!tot) return;
    ps2_log("VU lower primary opcodes executed (%llu total):",
            (unsigned long long)tot);
    for (i = 0; i < 128; i++)
        if (vu_low_hist[i])
            ps2_log("   op %02X  x%llu", i, (unsigned long long)vu_low_hist[i]);
    ps2_log("VU lower special group (op 0x40), by (bits 5:0, bits 10:6):");
    for (i = 0; i < 64; i++)
        for (j = 0; j < 32; j++)
            if (vu_sp_pair[i][j])
                ps2_log("   lo6=%02X hi5=%02X  x%llu  [sub as decoded now=%02X]",
                        i, j, (unsigned long long)vu_sp_pair[i][j],
                        (unsigned)((i & 3u) | ((((i | (j << 6)) >> 4) & 0x7Cu))));
}

void ps2_vu_counters(u64 *mpg, u64 *mscal, u64 *xgkick, u64 *unpack) {
    if (mpg) *mpg = vu_stat_mpg;
    if (mscal) *mscal = vu_stat_mscal;
    if (xgkick) *xgkick = vu_stat_xgkick;
    if (unpack) *unpack = vu_stat_unpack;
}

static u32 vif_test_fail;

static void vif_test_expect(const char *name, unsigned qw,
                            u32 x, u32 y, u32 z, u32 w) {
    u32 got[4];
    memcpy(got, vu1.mem + qw * 16u, 16);
    if (got[0] == x && got[1] == y && got[2] == z && got[3] == w) return;
    vif_test_fail++;
    ps2_log("  FAIL %-28s qw%-3u  got %08X %08X %08X %08X",
            name, qw, got[0], got[1], got[2], got[3]);
    ps2_log("       %-28s        want %08X %08X %08X %08X", "", x, y, z, w);
}

static void vif_test_run(u32 cmd, u32 num, u32 imm,
                         const u32 *payload, unsigned nwords) {
    unsigned i;
    memset(vu1.mem, 0xCD, vu1.mem_size);
    vif[1].wait = 0;
    vif[1].accn = 0;
    vif[1].word_lane = 3;
    ps2_vif_write(1, (cmd << 24) | ((num & 0xFFu) << 16) | (imm & 0xFFFFu));
    for (i = 0; i < nwords; i++) ps2_vif_write(1, payload[i]);
    ps2_vif_write(1, 0);
}

static void vif_test_cycle(u32 cl, u32 wl) {
    ps2_vif_write(1, (0x01u << 24) | ((wl & 0xFFu) << 8) | (cl & 0xFFu));
}

int ps2_vif_bench(void) {
    static const struct { u32 cmd; const char *name; u32 words; } fm[] = {
        { 0x68, "V3-32", 3 }, { 0x6C, "V4-32", 4 }, { 0x65, "V2-16", 1 }, { 0x6E, "V4-8", 1 },
    };
    u32 seed = 0xBADC0DEu;
    if (!vu1.mem) { ps2_log("vif bench: VU1 not initialised"); return 1; }
    vif[1].mode = 0;
    vif[1].mask = 0;
    vif_test_cycle(4, 4);
    ps2_log("---- VIF bench: best of 7, nanoseconds per element (unpacks of 39) ----");
    for (u32 f = 0; f < sizeof fm / sizeof fm[0]; f++) {
        enum { RUNS = 2000, NUM = 39 };
        const u32 nwords = NUM * fm[f].words;
        u32 payload[NUM * 4];
        double best[2] = { 1e9, 1e9 };
        for (u32 k = 0; k < nwords; k++) {
            seed = seed * 1664525u + 1013904223u;
            payload[k] = seed;
        }
        for (int rep = 0; rep < 7; rep++)
            for (int way = 0; way < 2; way++) {
                struct timespec a, b;
                double dt;
                vif_bench_slow = way == 0;
                vif[1].wait = 0;
                vif[1].accn = 0;
                vif[1].word_lane = 3;
                clock_gettime(CLOCK_MONOTONIC, &a);
                for (u32 r = 0; r < RUNS; r++) {
                    u32 q[NUM * 4 + 8];
                    u32 n = 0;
                    q[n++] = (fm[f].cmd << 24) | ((u32)NUM << 16) | ((r * 7u) & 0x3FFu);
                    for (u32 k = 0; k < nwords; k++) q[n++] = payload[k];
                    while (n & 3u) q[n++] = 0;
                    ps2_vif_transfer(1, (const ps2_reg128 *)(const void *)q, n / 4u);
                }
                clock_gettime(CLOCK_MONOTONIC, &b);
                dt = (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) * 1e-9;
                if (dt < best[way]) best[way] = dt;
            }
        vif_bench_slow = 0;
        ps2_log("unpack %-6s generic %.2f, plain %.2f  (%.1fx)", fm[f].name,
                best[0] * 1e9 / (RUNS * NUM), best[1] * 1e9 / (RUNS * NUM), best[0] / best[1]);
    }
    return 0;
}

int ps2_vif_selftest(void) {
    u32 saved_mask = vif[1].mask, saved_mode = vif[1].mode;
    u32 saved_row[4], saved_col[4];
    memcpy(saved_row, vif[1].row, 16);
    memcpy(saved_col, vif[1].col, 16);
    vif_test_fail = 0;
    if (!vu1.mem) { ps2_log("vif selftest: VU1 not initialised"); return 1; }

    ps2_log("---- VIF UNPACK self-test (EE_Users_Manual.pdf 6.3.4-6.3.6) ----");

    vif[1].mode = 0;
    vif[1].mask = 0;
    vif[1].row[0] = 0x11111111u; vif[1].row[1] = 0x22222222u;
    vif[1].row[2] = 0x33333333u; vif[1].row[3] = 0x44444444u;
    vif[1].col[0] = 0xC0C0C0C0u; vif[1].col[1] = 0xC1C1C1C1u;
    vif[1].col[2] = 0xC2C2C2C2u; vif[1].col[3] = 0xC3C3C3C3u;
    vif_test_cycle(1, 1);

    {
        static const u32 pl[3] = {0xAAAA0001u, 0xAAAA0002u, 0xAAAA0003u};
        vif_test_run(0x60, 3, 0, pl, 3);
        vif_test_expect("S-32 broadcast", 0, 0xAAAA0001u, 0xAAAA0001u,
                        0xAAAA0001u, 0xAAAA0001u);
        vif_test_expect("S-32 broadcast", 2, 0xAAAA0003u, 0xAAAA0003u,
                        0xAAAA0003u, 0xAAAA0003u);
    }
    {
        static const u32 pl[2] = {0x8000FFFFu, 0x00007FFFu};
        vif_test_run(0x61, 3, 0, pl, 2);
        vif_test_expect("S-16 signed", 0, 0xFFFFFFFFu, 0xFFFFFFFFu,
                        0xFFFFFFFFu, 0xFFFFFFFFu);
        vif_test_expect("S-16 signed", 1, 0xFFFF8000u, 0xFFFF8000u,
                        0xFFFF8000u, 0xFFFF8000u);
        vif_test_expect("S-16 signed", 2, 0x00007FFFu, 0x00007FFFu,
                        0x00007FFFu, 0x00007FFFu);
    }
    {
        static const u32 pl[1] = {0x000080FFu};
        vif_test_run(0x62, 2, 1u << 14, pl, 1);
        vif_test_expect("S-8 unsigned", 0, 0xFFu, 0xFFu, 0xFFu, 0xFFu);
        vif_test_expect("S-8 unsigned", 1, 0x80u, 0x80u, 0x80u, 0x80u);
    }
    {
        static const u32 pl[6] = {0x1000u, 0x2000u, 0x1001u, 0x2001u,
                                  0x1002u, 0x2002u};
        vif_test_run(0x64, 3, 0, pl, 6);
        vif_test_expect("V2-32 elem 0", 0, 0x1000u, 0x2000u,
                        0x1000u, 0x2000u);
        vif_test_expect("V2-32 elem 1", 1, 0x1001u, 0x2001u,
                        0x1001u, 0x2001u);
        vif_test_expect("V2-32 elem 2", 2, 0x1002u, 0x2002u,
                        0x1002u, 0x2002u);
    }
    {
        static const u32 pl[6] = {1, 2, 3, 4, 5, 6};
        vif_test_run(0x68, 2, 0, pl, 6);
        vif_test_expect("V3-32 elem 0", 0, 1, 2, 3, 4);
        vif_test_expect("V3-32 elem 1", 1, 4, 5, 6, 0);
    }
    {
        static const u32 pl[5] = {0x00020001u, 0x00040003u, 0x00060005u,
                                  0x00080007u, 0x00000009u};
        vif_test_run(0x69, 3, 1u << 14, pl, 5);
        vif_test_expect("V3-16 elem 0", 0, 1, 2, 3, 4);
        vif_test_expect("V3-16 elem 1", 1, 4, 5, 6, 7);
        vif_test_expect("V3-16 elem 2", 2, 7, 8, 9, 0);
    }
    {
        static const u32 pl[3] = {0x04030201u, 0x08070605u, 0x0C0B0A09u};
        vif_test_run(0x6E, 3, 1u << 14, pl, 3);
        vif_test_expect("V4-8 elem 0", 0, 1, 2, 3, 4);
        vif_test_expect("V4-8 elem 1", 1, 5, 6, 7, 8);
        vif_test_expect("V4-8 elem 2", 2, 9, 10, 11, 12);
    }
    {
        static const u32 pl[1] = {0x0000FFFFu};
        vif_test_run(0x6F, 1, 0, pl, 1);
        vif_test_expect("V4-5 all ones", 0, 0x1Fu << 3, 0x1Fu << 3,
                        0x1Fu << 3, 1u << 7);
    }
    {
        static const u32 pl[3] = {0xE0u, 0xE1u, 0xE2u};
        vif_test_cycle(2, 1);
        vif_test_run(0x60, 3, 0, pl, 3);
        vif_test_expect("skip CL2 WL1 n0", 0, 0xE0u, 0xE0u, 0xE0u, 0xE0u);
        vif_test_expect("skip CL2 WL1 n1", 2, 0xE1u, 0xE1u, 0xE1u, 0xE1u);
        vif_test_expect("skip CL2 WL1 n2", 4, 0xE2u, 0xE2u, 0xE2u, 0xE2u);
        vif_test_expect("skip CL2 WL1 gap", 1, 0xCDCDCDCDu, 0xCDCDCDCDu,
                        0xCDCDCDCDu, 0xCDCDCDCDu);
        vif_test_cycle(1, 1);
    }
    {
        static const u32 pl[4] = {0xF0u, 0xF1u, 0xF2u, 0xF3u};
        vif_test_cycle(4, 2);
        vif_test_run(0x60, 4, 0, pl, 4);
        vif_test_expect("skip CL4 WL2 n0", 0, 0xF0u, 0xF0u, 0xF0u, 0xF0u);
        vif_test_expect("skip CL4 WL2 n1", 1, 0xF1u, 0xF1u, 0xF1u, 0xF1u);
        vif_test_expect("skip CL4 WL2 n2", 4, 0xF2u, 0xF2u, 0xF2u, 0xF2u);
        vif_test_expect("skip CL4 WL2 n3", 5, 0xF3u, 0xF3u, 0xF3u, 0xF3u);
        vif_test_cycle(1, 1);
    }
    {
        static const u32 pl[2] = {0xB0u, 0xB1u};
        vif[1].mask = 0x00005500u;
        vif_test_cycle(1, 2);
        vif_test_run(0x70, 4, 0, pl, 2);
        vif_test_expect("fill CL1 WL2 read0", 0, 0xB0u, 0xB0u, 0xB0u, 0xB0u);
        vif_test_expect("fill CL1 WL2 fill0", 1, 0x11111111u, 0x22222222u,
                        0x33333333u, 0x44444444u);
        vif_test_expect("fill CL1 WL2 read1", 2, 0xB1u, 0xB1u, 0xB1u, 0xB1u);
        vif_test_expect("fill CL1 WL2 fill1", 3, 0x11111111u, 0x22222222u,
                        0x33333333u, 0x44444444u);
        vif[1].mask = 0;
        vif_test_cycle(1, 1);
    }
    {
        static const u32 pl[4] = {0xA0u, 0xA1u, 0xA2u, 0xA3u};
        vif[1].mask = (0u << 0) | (1u << 2) | (2u << 4) | (3u << 6);
        vif_test_run(0x7C, 1, 0, pl, 4);
        vif_test_expect("mask data/ROW/COL/skip", 0,
                        0xA0u, 0x22222222u, 0xC0C0C0C0u, 0xCDCDCDCDu);
        vif[1].mask = 0;
    }
    {
        static const u32 pl[4] = {1, 1, 1, 1};
        vif[1].mode = 1;
        vif_test_run(0x6C, 1, 0, pl, 4);
        vif_test_expect("MODE1 offset", 0, 0x11111112u, 0x22222223u,
                        0x33333334u, 0x44444445u);
        if (vif[1].row[0] != 0x11111111u) {
            vif_test_fail++;
            ps2_log("  FAIL MODE1 must not update ROW (row0 = %08X)",
                    vif[1].row[0]);
        }
        vif[1].mode = 2;
        vif_test_run(0x6C, 1, 0, pl, 4);
        if (vif[1].row[0] != 0x11111112u) {
            vif_test_fail++;
            ps2_log("  FAIL MODE2 must accumulate into ROW (row0 = %08X, "
                    "want 11111112)", vif[1].row[0]);
        }
        vif[1].mode = 0;
        vif[1].row[0] = 0x11111111u;
    }
    {
        static const u32 pl[2] = {
            0xFFFEFFFFu, 0x00008000u
        };
        vif_test_run(0x69, 1, 0, pl, 2);
        vif_test_expect("V3-16 signed sign-extends", 0,
                        0xFFFFFFFFu, 0xFFFFFFFEu, 0xFFFF8000u, 0);
        vif_test_run(0x69, 1, 1u << 14, pl, 2);
        vif_test_expect("V3-16 unsigned zero-extends", 0,
                        0x0000FFFFu, 0x0000FFFEu, 0x00008000u, 0);
    }
    {
        static const u32 pl[1] = {0x7F80FEFFu};
        vif_test_run(0x6E, 1, 0, pl, 1);
        vif_test_expect("V4-8 signed sign-extends", 0,
                        0xFFFFFFFFu, 0xFFFFFFFEu, 0xFFFFFF80u, 0x0000007Fu);
        vif_test_run(0x6E, 1, 1u << 14, pl, 1);
        vif_test_expect("V4-8 unsigned zero-extends", 0,
                        0x000000FFu, 0x000000FEu, 0x00000080u, 0x0000007Fu);
    }
    {
        static const u32 pl[2] = {0x00020001u, 0x8000FFFFu};
        vif_test_run(0x6D, 1, 0, pl, 2);
        vif_test_expect("V4-16 signed", 0,
                        1u, 2u, 0xFFFFFFFFu, 0xFFFF8000u);
        vif_test_run(0x65, 1, 0, pl, 1);
        vif_test_expect("V2-16 duplicates X and Y", 0,
                        1u, 2u, 1u, 2u);
    }
    {
        static const u32 pl[2] = {0x04030201u, 0x08070605u};
        vif_test_run(0x6A, 2, 0, pl, 2);
        vif_test_expect("V3-8 elem 0", 0, 1u, 2u, 3u, 0);
        vif_test_expect("V3-8 elem 1 is byte-packed", 1,
                        4u, 5u, 6u, 0);
    }
    {
        static const u32 pl[1] = {0x5Au};
        u32 saved_tops = vif[1].tops;
        vif[1].tops = 8;
        vif_test_run(0x60, 1, 4u, pl, 1);
        vif_test_expect("FLG=0 ignores TOPS", 4, 0x5Au, 0x5Au, 0x5Au, 0x5Au);
        vif_test_run(0x60, 1, (1u << 15) | 4u, pl, 1);
        vif_test_expect("FLG=1 adds TOPS", 12, 0x5Au, 0x5Au, 0x5Au, 0x5Au);
        vif[1].tops = saved_tops;
    }

    {
        const u32 pl[] = {1,2,3,4};
        vif[1].mode=2; vif[1].mask=0;
        memset(vif[1].row,0,16);
        vif_test_run(0x64,2,0,pl,4);
        vif_test_expect("V2 MODE2 first",0,1,2,1,2);
        vif_test_expect("V2 MODE2 accumulated",1,4,6,4,6);
        if (vif[1].row[2]!=4 || vif[1].row[3]!=6) vif_test_fail++;
        vif[1].mode=0;
    }
    {
        memset(vu1.mem,0xCD,vu1.mem_size);
        ps2_vif_write(0x85,0x64010000);
        ps2_vif_write(0x87,10);
        ps2_reg128 q={{0}}; q.uw[0]=20;
        ps2_vif_fifo(1,&q);
        vif_test_expect("TTE V2-32 physical alignment",0,10,20,10,0);
    }
    {
        memset(vu1.mem,0xCD,vu1.mem_size);
        ps2_vif_write(0x87,0x68010000);
        ps2_vif_write(1,1); ps2_vif_write(1,2); ps2_vif_write(1,3);
        ps2_vif_write(1,0x07001234);
        vif_test_expect("V3-32 next-code lookahead",0,1,2,3,0x07001234);
        if (vif[1].mark!=0x1234) { vif_test_fail++; ps2_log("FAIL V3 swallowed MARK"); }
    }
    {
        static const u32 cmds[] = { 0x60, 0x6C, 0x68, 0x65, 0x6D, 0x6E, 0x64, 0x69, 0x6A, 0x61 };
        enum { WORDS = 16384 };
        u32 *stream = (u32 *)malloc(WORDS * 4u);
        u8 *mem_slow = (u8 *)malloc(vu1.mem_size);
        u64 *trail = (u64 *)malloc(WORDS * sizeof(u64));
        ps2_vif start, after_slow;
        memset(&after_slow, 0, sizeof after_slow);
        u32 seed = 0x5EED1234u, bad = 0;
        if (stream && mem_slow && trail) {
            vif[1].mode = 0;
            vif[1].mask = 0;
            vif[1].wait = 0;
            vif[1].accn = 0;
            vif[1].word_lane = 0;
            vif[1].cmd = 0;
            vif_test_cycle(4, 4);
            for (u32 trial = 0; trial < 40; trial++) {
                u32 nw = 0, qwc, at, gcl = 4, gwl = 4;
                vif[1].err_stall = 0;
                while (nw < WORDS - 1200u) {
                    u32 cmd, num, imm, bits, dw, read;
                    seed = seed * 1664525u + 1013904223u;
                    if ((seed >> 28) == 0) {
                        gcl = 1u + (seed >> 8) % 6u;
                        gwl = (seed >> 16) % 3u ? gcl : 1u + (seed >> 20) % 6u;
                        stream[nw++] = (0x01u << 24) | (gwl << 8) | gcl;
                        continue;
                    }
                    if ((seed >> 27) == 1) { stream[nw++] = 0; continue; }
                    cmd = cmds[(seed >> 8) % (sizeof cmds / sizeof cmds[0])];
                    seed = seed * 1664525u + 1013904223u;
                    num = 1u + (seed >> 24) % 64u;
                    imm = ((seed >> 4) & 0x3FFu) | (((seed >> 20) & 1u) << 14);
                    bits = (32u >> (cmd & 3u)) * (((cmd >> 2) & 3u) + 1u);
                    read = gwl > gcl ? gcl * (num / gwl) + (num % gwl > gcl ? gcl : num % gwl) : num;
                    dw = (read * bits + 31u) / 32u;
                    stream[nw++] = (cmd << 24) | (num << 16) | imm;
                    for (u32 k = 0; k < dw; k++) {
                        seed = seed * 1664525u + 1013904223u;
                        stream[nw++] = seed;
                    }
                    stream[nw++] = 0;
                }
                stream[nw++] = (0x01u << 24) | (4u << 8) | 4u;
                while (nw & 3u) stream[nw++] = 0;
                qwc = nw / 4u;
                start = vif[1];
                for (int way = 0; way < 2; way++) {
                    u32 s2 = seed, step = 0;
                    vif[1] = start;
                    vif_bench_slow = way == 0;
                    memset(vu1.mem, 0xA5, vu1.mem_size);
                    for (at = 0; at < qwc; ) {
                        u32 chunk;
                        s2 = s2 * 1664525u + 1013904223u;
                        chunk = 1u + (s2 >> 22) % 97u;
                        if (chunk > qwc - at) chunk = qwc - at;
                        ps2_vif_transfer(1, (const ps2_reg128 *)(const void *)(stream + at * 4u), chunk);
                        at += chunk;
                        {
                            u64 h = 0x9E3779B97F4A7C15ull;
                            for (u32 b = 0; b < vu1.mem_size; b += 8u) {
                                u64 x;
                                memcpy(&x, vu1.mem + b, 8);
                                h = (h ^ x) * 0xFF51AFD7ED558CCDull;
                            }
                            h ^= ((u64)vif[1].unpack_written << 32) ^ vif[1].wait ^ ((u64)vif[1].num << 16);
                            if (way == 0) trail[step] = h;
                            else if (trail[step] != h) bad += step == 0 || trail[step - 1] == h ? 1u : 0u;
                            step++;
                        }
                    }
                    if (way == 0) {
                        memcpy(mem_slow, vu1.mem, vu1.mem_size);
                        after_slow = vif[1];
                    }
                }
                vif_bench_slow = 0;
                if (memcmp(mem_slow, vu1.mem, vu1.mem_size)
                    || after_slow.unpack_written != vif[1].unpack_written
                    || after_slow.unpack_index != vif[1].unpack_index
                    || after_slow.wait != vif[1].wait || after_slow.num != vif[1].num
                    || after_slow.word_lane != vif[1].word_lane)
                    bad++;
            }
            if (bad) {
                vif_test_fail++;
                ps2_log("  FAIL bulk UNPACK differs from word by word (%u divergences in 40 streams)", bad);
            }
        }
        free(stream);
        free(mem_slow);
        free(trail);
    }
    vif[1].mask = saved_mask;
    vif[1].mode = saved_mode;
    memcpy(vif[1].row, saved_row, 16);
    memcpy(vif[1].col, saved_col, 16);
    memset(vu1.mem, 0, vu1.mem_size);
    vif[1].wait = 0;
    vif[1].accn = 0;
    if (vif_test_fail) ps2_log("---- VIF UNPACK self-test: %u FAILURES ----",
                               vif_test_fail);
    else ps2_log("---- VIF UNPACK self-test: all cases pass ----");
    return vif_test_fail ? 1 : 0;
}

static u32 vu_test_fail;

static void vu_test_expect(const char *name, u32 got, u32 want) {
    if (got == want) return;
    vu_test_fail++;
    ps2_log("  FAIL %-42s got %u, want %u", name, got, want);
}

#define VU_UP_NOP 0x000002FFu
#define VU_LO_NOP 0x8000033Cu
static u32 vu_up_fmac(u32 funct, u32 dest, u32 fd, u32 fs, u32 ft) {
    return (dest << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct;
}
static u32 vu_lo_fmand(u32 it, u32 is) {
    return (0x1Au << 25) | (it << 16) | (is << 11);
}

#define VU_LO_SPECIAL 0x80000000u
#define VU_LO_WAITQ   (VU_LO_SPECIAL | 0x3BFu)
#define VU_LO_WAITP   (VU_LO_SPECIAL | 0x7BFu)
static u32 vu_lo_div(u32 fsf, u32 ftf, u32 fs, u32 ft) {
    return VU_LO_SPECIAL | (ftf << 23) | (fsf << 21)
         | (ft << 16) | (fs << 11) | 0x3BCu;
}
static u32 vu_lo_esqrt(u32 fsf, u32 fs) {
    return VU_LO_SPECIAL | (fsf << 21) | (fs << 11) | 0x7BCu;
}
static u32 vu_lo_mfp(u32 dest, u32 ft) {
    return VU_LO_SPECIAL | (dest << 21) | (ft << 16) | 0x67Cu;
}
static u32 vu_up_mulq(u32 dest, u32 fd, u32 fs) {
    return vu_up_fmac(0x1Cu, dest, fd, fs, 0);
}
static u32 vu_up_clip(u32 fs, u32 ft) {
    return (0xEu << 21) | (ft << 16) | (fs << 11) | 0x1FFu;
}
static u32 vu_lo_lq(u32 dest, u32 ft, u32 is, u32 imm) {
    return (dest << 21) | (ft << 16) | (is << 11) | (imm & 0x7FFu);
}
static u32 vu_lo_sq(u32 dest, u32 fs, u32 it, u32 imm) {
    return (0x01u << 25) | (dest << 21) | (it << 16) | (fs << 11) | (imm & 0x7FFu);
}
static u32 vu_lo_lqi(u32 dest, u32 ft, u32 is) {
    return VU_LO_SPECIAL | (dest << 21) | (ft << 16) | (is << 11) | 0x37Cu;
}
static u32 vu_lo_fcget(u32 it) {
    return (0x1Cu << 25) | (it << 16);
}
static u32 vu_lo_iaddi(u32 it, u32 is, int imm) {
    return VU_LO_SPECIAL | (it << 16) | (is << 11) | (((u32)imm & 0x1Fu) << 6) | 0x32u;
}
static u32 vu_lo_iaddiu(u32 it, u32 is, u32 imm) {
    return (0x08u << 25) | (it << 16) | (is << 11) | (imm & 0x7FFu);
}
static u32 vu_lo_ibeq(u32 it, u32 is, int off) {
    return (0x28u << 25) | (it << 16) | (is << 11) | ((u32)off & 0x7FFu);
}
static u32 vu_lo_fsand(u32 it, u32 imm12) {
    return (0x16u << 25) | (((imm12 >> 11) & 1u) << 21) | (it << 16) | (imm12 & 0x7FFu);
}

static void vu_test_prog(const u32 *lo, const u32 *up, unsigned n) {
    unsigned i;
    memset(vu1.micro, 0, vu1.micro_size);
    vu_rc_dirty = 1;
    for (i = 0; i < n; i++) {
        memcpy(vu1.micro + i * 8u, &lo[i], 4);
        memcpy(vu1.micro + i * 8u + 4u, &up[i], 4);
    }
}

static void vu_pipe_reset(ps2_vu *vu) {
    vu->mac_i = vu->mac;
    vu->status_i = vu->status;
    vu->clip_i = vu->clip;
    vu->q_i = vu->q;
    vu->p_i = vu->p;
    memset(vu->fmac, 0, sizeof vu->fmac);
    vu->fmac_rd = vu->fmac_wr = vu->fmac_n = 0;
    memset(&vu->fdiv, 0, sizeof vu->fdiv);
    memset(&vu->efu, 0, sizeof vu->efu);
    memset(vu->ialu, 0, sizeof vu->ialu);
    vu->ialu_rd = vu->ialu_wr = vu->ialu_n = 0;
    vu->vib_cycles = 0;
}

static void vu_test_reset(void) {
    memset(vu1.vi, 0, sizeof vu1.vi);
    vu1.mac = 0;
    vu1.status = 0;
    vu1.clip = 0;
    vu1.q = 0.0f; vu1.p = 0.0f;
    vu_pipe_reset(&vu1);
    vu1.vf[0].f[0] = 0.0f; vu1.vf[0].f[1] = 0.0f;
    vu1.vf[0].f[2] = 0.0f; vu1.vf[0].f[3] = 1.0f;
}

#include "ps2_vu_rc_selftest.inc"

#define VU_RC_TEST(name, words) \
    static const ps2_vu_recomp_prog name##_prog = { \
        #name, (const u8 *)words, sizeof words, name##_run, name##_entries, \
        sizeof name##_entries / sizeof name##_entries[0]}
VU_RC_TEST(vu_rc_stop, vu_rc_stop_words);
VU_RC_TEST(vu_rc_loop, vu_rc_loop_words);
VU_RC_TEST(vu_rc_leave, vu_rc_leave_words);
VU_RC_TEST(vu_rc_call, vu_rc_call_words);
VU_RC_TEST(vu_rc_count, vu_rc_count_words);

static void vu_rc_test_load(const ps2_vu_recomp_prog *p) {
    vu_test_prog(NULL, NULL, 0);
    memcpy(vu1.micro, p->image, p->size);
    vu_rc_dirty = 1;
}

static void vu_rc_test_inputs(void) {
    unsigned i;
    vu_test_reset();
    for (i = 0; i < 4; i++) {
        vu1.vf[1].f[i] = 1.5f + (float)i;
        vu1.vf[2].f[i] = -0.25f * (float)(i + 1);
        vu1.vf[4].f[i] = 10.0f;
    }
}

static u32 vu_rc_bits(float f) {
    u32 u;
    memcpy(&u, &f, 4);
    return u;
}

static void vu_rc_expect_same(const ps2_vu_recomp_prog *p, u32 start, u32 limit,
                              const char *name) {
    vu_rc_test_inputs();
    vu_test_expect(name, vu_rc_check(p, &vu1, vu1.mem, start, limit, p->name), 0u);
}

static void vu_rc_selftest(void) {
    const ps2_vu_recomp_prog *saved[VU_RC_MAX];
    u32 saved_n = vu_rc_n, saved_mode = vu_rc_mode_get();
    u64 runs, leaves, bad;
    memcpy(saved, vu_rc_progs, sizeof saved);
    vu_rc_mode = VU_RC_ON;

    vu_rc_progs[0] = &vu_rc_stop_prog;
    vu_rc_n = 1;
    vu_rc_test_load(&vu_rc_stop_prog);
    vu_rc_test_inputs();
    runs = vu_rc_runs;
    vu_run(&vu1, 0);
    vu_test_expect("stop: micro memory with its image runs recompiled",
                   (u32)(vu_rc_runs - runs), 1u);
    vu_test_expect("stop: ADD in the recompiled pair",
                   vu_rc_bits(vu1.vf[3].f[2]), vu_rc_bits(3.5f + -0.75f));
    vu_test_expect("stop: pair with the E bit", vu1.vi[5], 7u);
    vu_test_expect("stop: the pair after the E bit runs", vu1.vi[6], 3u);
    vu_test_expect("stop: TPC after the E bit", vu1.tpc, 0x18u);
    vu_rc_expect_same(&vu_rc_stop_prog, 0, vu_run_limit,
                      "stop: same state as the interpreter");
    vu_rc_expect_same(&vu_rc_stop_prog, 0x10, vu_run_limit,
                      "stop: entry inside the image, same state");

    vu_rc_test_load(&vu_rc_stop_prog);
    vu1.micro[0x1C] ^= 1u;
    vu_rc_test_inputs();
    runs = vu_rc_runs;
    vu_run(&vu1, 0);
    vu_test_expect("a micro image that differs runs in the interpreter",
                   (u32)(vu_rc_runs - runs), 0u);

    vu_rc_progs[0] = &vu_rc_leave_prog;
    vu_rc_test_load(&vu_rc_leave_prog);
    {
        u32 tail[4] = {vu_lo_iaddiu(6, 0, 3), VU_UP_NOP | 0x40000000u,
                       vu_lo_iaddiu(7, 0, 4), VU_UP_NOP};
        memcpy(vu1.micro + 0x10, tail, sizeof tail);
    }
    vu_rc_test_inputs();
    runs = vu_rc_runs;
    leaves = vu_rc_leaves;
    vu_run(&vu1, 0);
    vu_test_expect("leave: runs recompiled", (u32)(vu_rc_runs - runs), 1u);
    vu_test_expect("leave: continues in the interpreter after the image",
                   (u32)(vu_rc_leaves - leaves), 1u);
    vu_test_expect("leave: recompiled pair", vu1.vi[5], 7u);
    vu_test_expect("leave: interpreted E pair", vu1.vi[6], 3u);
    vu_test_expect("leave: interpreted pair after the E bit", vu1.vi[7], 4u);
    vu_test_expect("leave: TPC", vu1.tpc, 0x20u);
    vu_rc_expect_same(&vu_rc_leave_prog, 0, vu_run_limit,
                      "leave: same state as the interpreter");

    vu_rc_test_load(&vu_rc_loop_prog);
    vu_rc_expect_same(&vu_rc_loop_prog, 0, 1001u,
                      "loop: run limit stops both at the same pair");
    vu_rc_expect_same(&vu_rc_loop_prog, 0x10, 1000u,
                      "loop: entry in the delay slot, same state");

    vu_rc_progs[0] = &vu_rc_call_prog;
    vu_rc_test_load(&vu_rc_call_prog);
    vu_rc_test_inputs();
    vu_run(&vu1, 0);
    vu_test_expect("call: BAL links the pair after its slot", vu1.vi[15], 2u);
    vu_test_expect("call: BAL delay slot", vu1.vi[2], 5u);
    vu_test_expect("call: JR returns into the E pair", vu1.vi[3], 6u);
    vu_test_expect("call: subroutine and JR delay slot", vu1.vi[4], 10u);
    vu_test_expect("call: MUL in the subroutine",
                   vu_rc_bits(vu1.vf[5].f[0]), vu_rc_bits(1.5f * -0.25f));
    vu_test_expect("call: TPC", vu1.tpc, 0x20u);
    vu_rc_expect_same(&vu_rc_call_prog, 0, vu_run_limit,
                      "call: same state as the interpreter");

    vu_rc_progs[0] = &vu_rc_count_prog;
    vu_rc_test_load(&vu_rc_count_prog);
    vu_rc_test_inputs();
    vu_run(&vu1, 0);
    vu_test_expect("count: IBNE loops until the counter is zero", vu1.vi[1], 0u);
    vu_test_expect("count: delay slot runs every iteration", vu1.vi[2], 3u);
    vu_test_expect("count: falls through to the E pair", vu1.vi[3], 1u);
    vu_test_expect("count: TPC", vu1.tpc, 0x38u);
    vu_rc_expect_same(&vu_rc_count_prog, 0, vu_run_limit,
                      "count: same state as the interpreter");

    {
        static u32 wrong[8];
        static const ps2_vu_recomp_prog wrong_prog = {
            "wrong", (const u8 *)wrong, sizeof wrong, vu_rc_stop_run,
            vu_rc_stop_entries, 1u};
        u32 before = vu_rc_reported;
        memcpy(wrong, vu_rc_stop_words, sizeof wrong);
        wrong[1] = vu_up_fmac(0x2Cu, 0xFu, 3, 1, 2);
        vu_rc_progs[0] = &wrong_prog;
        vu_rc_test_load(&wrong_prog);
        vu_rc_test_inputs();
        vu_rc_mode = VU_RC_SHADOW;
        bad = vu_rc_shadow_bad;
        vu_run(&vu1, 0);
        vu_test_expect("shadow: a wrong recompiled program is reported",
                       (u32)(vu_rc_shadow_bad - bad), 1u);
        vu_rc_reported = before;
        vu_rc_mode = VU_RC_ON;
    }

    memcpy(vu_rc_progs, saved, sizeof saved);
    vu_rc_n = saved_n;
    vu_rc_mode = saved_mode;
    vu_rc_dirty = 1;
    vu_test_expect("registered programs agree with the interpreter on random "
                   "states", vu_rc_random_contract(), 0u);
}

int ps2_vu_selftest(void) {
    vu_test_fail = 0;
    if (!vu1.micro || !vu1.mem) { ps2_log("vu selftest: VU1 not initialised"); return 1; }
    {
        vu_test_reset();
        vu1.vi[15] = 0xBEEF;
        vu1.clip = 1;
        vu_lower(&vu1, 0x24000FFFu, 0);
        vu_test_expect("FCAND writes fixed VI01", vu1.vi[1], 1);
        vu_test_expect("FCAND preserves VI00", vu1.vi[0], 0);
        vu1.clip = 0x41;
        vu_lower(&vu1, 0x26FFFFBEu, 0);
        vu_test_expect("FCOR writes fixed VI01", vu1.vi[1], 1);
        vu_test_expect("FCOR preserves VI15", vu1.vi[15], 0xBEEF);
        vu_lower(&vu1, 0x20FFFFBEu, 0);
        vu_test_expect("FCEQ false", vu1.vi[1], 0);
        vu1.clip = 0xFFFFBE;
        vu_lower(&vu1, 0x20FFFFBEu, 0);
        vu_test_expect("FCEQ true", vu1.vi[1], 1);
        vu_test_expect("FCEQ preserves VI15", vu1.vi[15], 0xBEEF);
    }
    ps2_log("---- VU flag-pipeline self-test "
            "(VU_Users_Manual.pdf 3.4.8, figure 3-16) ----");

    {
        u32 lo[8], up[8];
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[1] = vu_up_fmac(0x2Cu, 0xEu, 3, 1, 2);
        lo[4] = vu_lo_fmand(5, 2);
        lo[5] = vu_lo_fmand(6, 2);
        up[6] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        vu1.vi[2] = 224;
        for (i = 0; i < 4; i++) { vu1.vf[1].f[i] = -1.0f; vu1.vf[2].f[i] = 1.0f; }
        vu_run(&vu1, 0);
        vu_test_expect("flag not visible 3 instructions later", vu1.vi[5], 0u);
        vu_test_expect("flag visible 4 instructions later", vu1.vi[6], 224u);
    }

    {
        u32 lo[16], up[16];
        unsigned i;
        for (i = 0; i < 16; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[1] = vu_up_fmac(0x28u, 0xEu, 3, 1, 2);
        up[3] = vu_up_fmac(0x2Cu, 0xEu, 4, 1, 2);
        lo[5] = vu_lo_fmand(5, 2);
        lo[9] = vu_lo_fmand(6, 2);
        up[10] |= 0x40000000u;
        vu_test_prog(lo, up, 16);
        vu_test_reset();
        vu1.vi[2] = 0xFFu;
        for (i = 0; i < 4; i++) { vu1.vf[1].f[i] = -1.0f; vu1.vf[2].f[i] = 1.0f; }
        vu_run(&vu1, 0);
        vu_test_expect("first FMAND reads the first FMAC", vu1.vi[5], 0x0Eu);
        vu_test_expect("second FMAND reads the second FMAC", vu1.vi[6], 0xE0u);
    }

    {
        u32 lo[8], up[8];
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[1] = vu_up_fmac(0x2Cu, 0xEu, 3, 1, 2);
        up[2] |= 0x40000000u;
        lo[5] = vu_lo_fmand(7, 2);
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        vu1.vi[2] = 224;
        for (i = 0; i < 4; i++) { vu1.vf[1].f[i] = -1.0f; vu1.vf[2].f[i] = 1.0f; }
        vu_run(&vu1, 0);
        vu_test_expect("pipeline drains at program end", vu1.mac & 0xE0u, 0xE0u);
    }

    {
        u32 lo[16], up[16];
        unsigned i;
        for (i = 0; i < 16; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[1] = vu_up_fmac(0x2Cu, 0xEu, 3, 1, 2);
        up[2] = vu_up_fmac(0x2Bu, 0xEu, 5, 2, 2);
        lo[5] = vu_lo_fmand(5, 2);
        up[6] |= 0x40000000u;
        vu_test_prog(lo, up, 16);
        vu_test_reset();
        vu1.vi[2] = 224;
        for (i = 0; i < 4; i++) { vu1.vf[1].f[i] = -1.0f; vu1.vf[2].f[i] = 1.0f; }
        vu_run(&vu1, 0);
        vu_test_expect("MAX between FMAC and FMAND changes nothing",
                       vu1.vi[5], 224u);
    }

    ps2_log("---- VU Q/P latency self-test "
            "(VU_Users_Manual.pdf 4.3, 4.4) ----");
    {
        static const float Q_OLD = 9.0f, Q_NEW = 0.5f;
        unsigned i;

        {
            u32 lo[16], up[16];
            for (i = 0; i < 16; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
            lo[1] = vu_lo_div(3, 3, 1, 2);
            up[7] = vu_up_mulq(0xFu, 5, 3);
            up[8] = vu_up_mulq(0xFu, 6, 3);
            up[10] |= 0x40000000u;
            vu_test_prog(lo, up, 16);
            vu_test_reset();
            vu1.q = Q_OLD;
            vu1.vf[1].f[3] = 1.0f;
            vu1.vf[2].f[3] = 2.0f;
            for (i = 0; i < 4; i++) vu1.vf[3].f[i] = 1.0f;
            vu_run(&vu1, 0);
            vu_test_expect("Q not visible 6 cycles after DIV",
                           (u32)vu1.vf[5].f[0], (u32)Q_OLD);
            vu_test_expect("Q visible 7 cycles after DIV",
                           (u32)(vu1.vf[6].f[0] * 10.0f), (u32)(Q_NEW * 10.0f));
        }

        {
            u32 lo[16], up[16];
            for (i = 0; i < 16; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
            lo[1] = vu_lo_div(3, 3, 1, 2);
            lo[3] = VU_LO_WAITQ;
            up[4] = vu_up_mulq(0xFu, 5, 3);
            up[6] |= 0x40000000u;
            vu_test_prog(lo, up, 16);
            vu_test_reset();
            vu1.q = Q_OLD;
            vu1.vf[1].f[3] = 1.0f;
            vu1.vf[2].f[3] = 2.0f;
            for (i = 0; i < 4; i++) vu1.vf[3].f[i] = 1.0f;
            vu_run(&vu1, 0);
            vu_test_expect("WAITQ makes Q visible immediately",
                           (u32)(vu1.vf[5].f[0] * 10.0f), (u32)(Q_NEW * 10.0f));
        }

        {
            u32 lo[8], up[8];
            for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
            lo[1] = vu_lo_div(3, 3, 1, 2);
            up[2] |= 0x40000000u;
            vu_test_prog(lo, up, 8);
            vu_test_reset();
            vu1.q = Q_OLD;
            vu1.vf[1].f[3] = 1.0f;
            vu1.vf[2].f[3] = 2.0f;
            vu_run(&vu1, 0);
            vu_test_expect("FDIV unit drains at program end",
                           (u32)(vu1.q * 10.0f), (u32)(Q_NEW * 10.0f));
        }

        {
            u32 lo[24], up[24];
            for (i = 0; i < 24; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
            lo[1] = vu_lo_esqrt(3, 1);
            lo[5] = vu_lo_mfp(0xFu, 5);
            lo[13] = vu_lo_mfp(0xFu, 6);
            up[15] |= 0x40000000u;
            vu_test_prog(lo, up, 24);
            vu_test_reset();
            vu1.p = 7.0f;
            vu1.vf[1].f[3] = 16.0f;
            vu_run(&vu1, 0);
            vu_test_expect("MFP does not wait for P", (u32)vu1.vf[5].f[0], 7u);
            vu_test_expect("P visible 12 cycles after ESQRT",
                           (u32)vu1.vf[6].f[0], 4u);
        }

        {
            u32 lo[16], up[16];
            for (i = 0; i < 16; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
            lo[1] = vu_lo_esqrt(3, 1);
            lo[3] = VU_LO_WAITP;
            lo[4] = vu_lo_mfp(0xFu, 5);
            up[6] |= 0x40000000u;
            vu_test_prog(lo, up, 16);
            vu_test_reset();
            vu1.p = 7.0f;
            vu1.vf[1].f[3] = 16.0f;
            vu_run(&vu1, 0);
            vu_test_expect("WAITP makes P visible immediately",
                           (u32)vu1.vf[5].f[0], 4u);
        }
    }

    ps2_log("---- VU pair order and pipeline self-test "
            "(PCSX2 VU1microInterp.cpp, VUops.cpp) ----");
    {
        u32 lo[8], up[8];
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[0] = vu_up_fmac(0x28u, 0xFu, 3, 1, 0);
        lo[0] = vu_lo_lq(0xFu, 1, 0, 0);
        up[1] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        for (i = 0; i < 4; i++) {
            vu1.vf[1].f[i] = (float)(i + 1);
            float m = (float)(10 * (i + 1));
            memcpy(vu1.mem + i * 4u, &m, 4);
        }
        vu_run(&vu1, 0);
        vu_test_expect("upper reads the VF its paired LQ loads",
                       (u32)vu1.vf[3].f[0], 1u);
        vu_test_expect("paired LQ still loads its VF", (u32)vu1.vf[1].f[0], 10u);
    }
    {
        u32 lo[8], up[8], got;
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[0] = vu_up_fmac(0x28u, 0xFu, 1, 2, 2);
        lo[0] = vu_lo_sq(0xFu, 1, 0, 0);
        up[1] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        for (i = 0; i < 4; i++) { vu1.vf[1].f[i] = 1.0f; vu1.vf[2].f[i] = 3.0f; }
        memset(vu1.mem, 0, 16);
        vu_run(&vu1, 0);
        memcpy(&got, vu1.mem, 4);
        vu_test_expect("paired SQ stores the VF before the upper writes it",
                       got, 0x3F800000u);
        vu_test_expect("upper result lands after the paired SQ",
                       (u32)vu1.vf[1].f[0], 6u);
    }
    {
        u32 lo[8], up[8];
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[0] = vu_up_fmac(0x28u, 0xFu, 1, 2, 2);
        lo[0] = vu_lo_lqi(0xFu, 1, 4);
        up[1] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        for (i = 0; i < 4; i++) vu1.vf[2].f[i] = 3.0f;
        memset(vu1.mem, 0, 16);
        vu_run(&vu1, 0);
        vu_test_expect("same VF written by both: upper wins",
                       (u32)vu1.vf[1].f[0], 6u);
        vu_test_expect("same VF written by both: LQI does not run",
                       vu1.vi[4], 0u);
    }
    {
        u32 lo[8], up[8];
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[1] = vu_up_clip(1, 2);
        lo[4] = vu_lo_fcget(5);
        lo[5] = vu_lo_fcget(6);
        up[6] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        for (i = 0; i < 4; i++) vu1.vf[1].f[i] = 0.0f;
        vu1.vf[1].f[0] = 2.0f;
        vu1.vf[2].f[3] = 1.0f;
        vu_run(&vu1, 0);
        vu_test_expect("CLIP flag not visible 3 cycles later", vu1.vi[5], 0u);
        vu_test_expect("CLIP flag visible 4 cycles later", vu1.vi[6], 1u);
    }
    {
        u32 lo[8], up[8];
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[1] = vu_up_fmac(0x2Cu, 0xEu, 3, 1, 2);
        up[2] = vu_up_fmac(0x28u, 0xEu, 4, 3, 0);
        lo[2] = vu_lo_fmand(5, 2);
        up[3] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        vu1.vi[2] = 0xFF;
        for (i = 0; i < 4; i++) { vu1.vf[1].f[i] = -1.0f; vu1.vf[2].f[i] = 1.0f; }
        vu_run(&vu1, 0);
        vu_test_expect("FMAC stall on VF03 publishes the SUB flags",
                       vu1.vi[5], 0xE0u);
    }
    {
        u32 lo[8], up[8];
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[1] = vu_up_fmac(0x2Au, 0x8u, 3, 1, 2);
        lo[5] = vu_lo_fmand(5, 2);
        up[6] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        vu1.vi[2] = 0xFF;
        vu1.vf[1].f[0] = -1.0f;
        vu1.vf[2].f[0] = 0.0f;
        vu_run(&vu1, 0);
        vu_test_expect("-0 result sets both Z and S in MAC", vu1.vi[5], 0x88u);
    }
    {
        u32 lo[8], up[8];
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        lo[1] = vu_lo_iaddi(1, 1, -1);
        lo[2] = vu_lo_ibeq(1, 0, 2);
        lo[4] = vu_lo_iaddiu(6, 0, 9);
        up[6] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        vu1.vi[1] = 1;
        vu_run(&vu1, 0);
        vu_test_expect("branch right after IADDI reads the old VI",
                       vu1.vi[6], 9u);
    }
    {
        u32 lo[8], up[8];
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        lo[1] = vu_lo_iaddi(1, 1, -1);
        lo[3] = vu_lo_ibeq(1, 0, 2);
        lo[5] = vu_lo_iaddiu(6, 0, 9);
        up[7] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        vu1.vi[1] = 1;
        vu_run(&vu1, 0);
        vu_test_expect("branch two instructions later reads the new VI",
                       vu1.vi[6], 0u);
    }
    {
        vu_test_reset();
        vu1.status = 0x800;
        vu_lower(&vu1, vu_lo_fsand(5, 0x800), 0);
        vu_test_expect("FSAND takes immediate bit 11 from bit 21",
                       vu1.vi[5], 0x800u);
    }

    ps2_log("---- VU1 rounding self-test (PCSX2 VU1.Roundmode = 3, "
            "round to zero, no guard-bit masking) ----");
    {
        u32 lo[8], up[8], bits;
        unsigned i;
        for (i = 0; i < 8; i++) { lo[i] = VU_LO_NOP; up[i] = VU_UP_NOP; }
        up[0] = vu_up_fmac(0x2Au, 0xFu, 3, 1, 2);
        lo[1] = vu_lo_div(0, 0, 7, 8);
        up[1] = vu_up_fmac(0x28u, 0xFu, 4, 5, 6);
        lo[2] = VU_LO_WAITQ;
        up[3] = vu_up_mulq(0xFu, 9, 10);
        up[4] |= 0x40000000u;
        vu_test_prog(lo, up, 8);
        vu_test_reset();
        for (i = 0; i < 4; i++) {
            bits = 0x3FCA264Eu; memcpy(&vu1.vf[1].f[i], &bits, 4);
            bits = 0x404D4748u; memcpy(&vu1.vf[2].f[i], &bits, 4);
            bits = 0x3F81332Au; memcpy(&vu1.vf[5].f[i], &bits, 4);
            bits = 0xBA2C0146u; memcpy(&vu1.vf[6].f[i], &bits, 4);
            vu1.vf[7].f[i] = 1.0f;
            vu1.vf[8].f[i] = 3.0f;
            vu1.vf[10].f[i] = 1.0f;
        }
        vu_run(&vu1, 0);
        memcpy(&bits, &vu1.vf[3].f[0], 4);
        vu_test_expect("MUL 3FCA264E*404D4748 = 40A218F5", bits, 0x40A218F5u);
        memcpy(&bits, &vu1.vf[4].f[0], 4);
        vu_test_expect("ADD 3F81332A+BA2C0146 = 3F811DA9", bits, 0x3F811DA9u);
        memcpy(&bits, &vu1.vf[9].f[0], 4);
        vu_test_expect("DIV 1/3 = 3EAAAAAA", bits, 0x3EAAAAAAu);
    }

    ps2_log("---- recompiled VU1 microprograms (vumicro recomp, "
            "same state as the interpreter) ----");
    vu_rc_selftest();

    memset(vu1.micro, 0, vu1.micro_size);
    vu_rc_dirty = 1;
    vu_test_reset();
    if (vu_test_fail) ps2_log("---- VU self-test: %u FAILURES ----",
                              vu_test_fail);
    else ps2_log("---- VU self-test: all cases pass ----");
    return vu_test_fail ? 1 : 0;
}
