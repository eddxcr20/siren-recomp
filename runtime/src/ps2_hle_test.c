#include "ps2_runtime.h"
#include "ps2_hle.h"
#include "ps2_vfs.h"
#include "ps2_iopx.h"
#include "ps2_audio.h"
#include "ps2_capture.h"
#include "ps2_settings.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

void hle_sceSifAllocIopHeap(ps2_ctx *);
void hle_sceSifFreeIopHeap(ps2_ctx *);
void hle_sceSifAllocSysMemory(ps2_ctx *);
void hle_sceSifQueryMaxFreeMemSize(ps2_ctx *);
void hle_sceSifQueryTotalFreeMemSize(ps2_ctx *);
void hle_scePad2Init(ps2_ctx *);
void hle_scePad2End(ps2_ctx *);
void hle_scePad2CreateSocket(ps2_ctx *);
void hle_scePad2DeleteSocket(ps2_ctx *);
void hle_sceVibGetProfile(ps2_ctx *);
void hle_sceCdCallback(ps2_ctx *);
void hle_sceCdRead(ps2_ctx *);
void hle_sceCdStInit(ps2_ctx *);
void hle_sceCdStStart(ps2_ctx *);
void hle_sceCdStSeekF(ps2_ctx *);
void hle_sceCdStStop(ps2_ctx *);
void hle_sceCdStRead(ps2_ctx *);
void hle_scePadInit(ps2_ctx *);
void hle_scePadPortOpen(ps2_ctx *);
void hle_scePadGetState(ps2_ctx *);
void hle_scePadInfoMode(ps2_ctx *);
void hle_scePadSetMainMode(ps2_ctx *);
void hle_scePadGetReqState(ps2_ctx *);
void hle_scePadInfoAct(ps2_ctx *);
void hle_scePadSetActAlign(ps2_ctx *);
void hle_scePadInfoPressMode(ps2_ctx *);
void hle_scePadEnterPressMode(ps2_ctx *);
void hle_scePadRead(ps2_ctx *);
void hle_sceSifGetOtherData(ps2_ctx *);
void hle_sceSifLoadModule(ps2_ctx *);
void hle_sceCdReadIOPm(ps2_ctx *);
void ps2_iop_services_register(void);
void ps2_build_dispatch(void);
void ps2_kernel_run_intc(ps2_ctx *ctx, int cause);
void ps2_kernel_run_dmac(ps2_ctx *ctx, int cause);
void ps2_kernel_main_thread_init(void);

static u32 invoke4(void (*fn)(ps2_ctx *), u32 a, u32 b, u32 c, u32 d) {
    ps2_ctx ctx = {0};
    ctx.r[4].ud[0] = a;
    ctx.r[5].ud[0] = b;
    ctx.r[6].ud[0] = c;
    ctx.r[7].ud[0] = d;
    fn(&ctx);
    return ctx.r[2].uw[0];
}

static u32 invoke(void (*fn)(ps2_ctx *), u32 a, u32 b, u32 c) {
    return invoke4(fn, a, b, c, 0);
}

#define SIREN_GP          0x002B8D70u
#define SIREN_CD_CALLBACK 0x001D8D80u
#define SIREN_CD_BUSY     0x002B1200u
#define SIREN_TBL_LBN     15000u

static int cd_callback_runs_after_the_read_returns(void) {
    const u32 buf = 0x00012000u;
    int fail = 0;
    ps2_ctx game = {0};
    ps2_ctx intr = {0};
    game.r[28].ud[0] = SIREN_GP;
    game.r[29].ud[0] = 0x01ff0000u;
    intr.r[29].ud[0] = 0x01ff8000u;
    game.r[4].ud[0] = SIREN_CD_CALLBACK;
    hle_sceCdCallback(&game);
    ps2_w32(SIREN_CD_BUSY, 1);
    game.r[4].ud[0] = SIREN_TBL_LBN;
    game.r[5].ud[0] = 1;
    game.r[6].ud[0] = buf;
    game.r[7].ud[0] = 0;
    hle_sceCdRead(&game);
    fail += game.r[2].uw[0] != 1;
    fail += ps2_r32(SIREN_CD_BUSY) != 1;
    ps2_cdvd_deliver_callbacks(&intr);
    fail += ps2_r32(SIREN_CD_BUSY) != 0;
    ps2_w32(SIREN_CD_BUSY, 1);
    ps2_cdvd_deliver_callbacks(&intr);
    fail += ps2_r32(SIREN_CD_BUSY) != 1;
    ps2_log("CD callback deferred past sceCdRead: %s", fail ? "FAILED" : "passed");
    return fail;
}

static int cd_read_returns_the_disc_sectors(const char *disc, u32 lbn, u32 sectors) {
    const u32 buf = 0x00200000u;
    u8 want[PS2_VFS_SECTOR], got[PS2_VFS_SECTOR];
    ps2_ctx ctx = {0};
    int fail = 0;
    FILE *fp = fopen(disc, "rb");
    if (!fp) return 1;
    ctx.r[4].ud[0] = lbn;
    ctx.r[5].ud[0] = sectors;
    ctx.r[6].ud[0] = buf;
    hle_sceCdRead(&ctx);
    fail += ctx.r[2].uw[0] != 1;
    for (u32 s = 0; s < sectors; s++) {
        fail += fseek(fp, (long)(lbn + s) * (long)PS2_VFS_SECTOR, SEEK_SET) != 0;
        fail += fread(want, 1, sizeof want, fp) != sizeof want;
        ps2_get_mem(got, buf + s * PS2_VFS_SECTOR, sizeof got);
        fail += memcmp(want, got, sizeof want) != 0;
    }
    fclose(fp);
    ps2_log("CD read of sectors %u..%u matches the disc image: %s",
            lbn, lbn + sectors - 1u, fail ? "FAILED" : "passed");
    return fail;
}

#define OPENING_PSS_LSN 698976u
#define CDST_BLOCKING   1u
#define CDST_BUF        0x00200000u
#define CDST_ERR        0x0001F000u
#define CDST_MODE       0x0001F100u
#define CDST_IOP_BUF    0x000A0000u

static int guest_holds_disc_sectors(FILE *fp, u32 lsn, u32 sectors) {
    u8 want[PS2_VFS_SECTOR], got[PS2_VFS_SECTOR];
    int fail = 0;
    for (u32 s = 0; s < sectors; s++) {
        fail += fseek(fp, (long)(lsn + s) * (long)PS2_VFS_SECTOR, SEEK_SET) != 0;
        fail += fread(want, 1, sizeof want, fp) != sizeof want;
        ps2_get_mem(got, CDST_BUF + s * PS2_VFS_SECTOR, sizeof got);
        fail += memcmp(want, got, sizeof want) != 0;
    }
    return fail;
}

static u32 stream_read(u32 sectors) {
    ps2_w32(CDST_ERR, 0xFFFFFFFFu);
    return invoke4(hle_sceCdStRead, sectors, CDST_BUF, CDST_BLOCKING, CDST_ERR);
}

static int stream_reads_the_disc_in_order_from_start_and_seek(const char *disc) {
    int fail = 0;
    FILE *fp = fopen(disc, "rb");
    if (!fp) return 1;
    fail += stream_read(1) != 0;
    fail += invoke(hle_sceCdStInit, 80, 5, CDST_IOP_BUF) != 1;
    fail += invoke(hle_sceCdStStart, OPENING_PSS_LSN, CDST_MODE, 0) != 1;
    fail += stream_read(16) != 16;
    fail += ps2_r32(CDST_ERR) != 0;
    fail += guest_holds_disc_sectors(fp, OPENING_PSS_LSN, 16);
    fail += stream_read(3) != 3;
    fail += guest_holds_disc_sectors(fp, OPENING_PSS_LSN + 16u, 3);
    fail += invoke(hle_sceCdStSeekF, SIREN_TBL_LBN, 0, 0) != 1;
    fail += stream_read(15) != 15;
    fail += guest_holds_disc_sectors(fp, SIREN_TBL_LBN, 15);
    fail += invoke4(hle_sceCdStRead, 1, CDST_BUF, CDST_BLOCKING, 0) != 1;
    fail += invoke(hle_sceCdStStop, 0, 0, 0) != 1;
    fail += stream_read(1) != 0;
    fclose(fp);
    ps2_log("sceCdSt* streams the disc in order from StStart and StSeekF: %s",
            fail ? "FAILED" : "passed");
    return fail;
}

#define SIREN_VBLANK_WAKER  0x001C23E0u
#define INTC_VBLANK_START   2u
#define DMAC_GIF            2u
#define SYS_ADD_INTC        16u
#define SYS_REMOVE_INTC     17u
#define SYS_ADD_DMAC        18u
#define SYS_REMOVE_DMAC     19u
#define SYS_ENABLE_INTC     20u
#define SYS_DISABLE_INTC    21u
#define SYS_ENABLE_DMAC     22u
#define SYS_DISABLE_DMAC    23u

static u32 probed_gp;

static void probe_gp(ps2_ctx *ctx) {
    probed_gp = (u32)ctx->r[28].ud[0];
    HRET(0);
}

static s32 syscall_as(u32 gp, u32 num, u32 a0, u32 a1) {
    ps2_ctx ctx = {0};
    ctx.r[28].ud[0] = gp;
    ctx.r[3].ud[0] = num;
    ctx.r[4].ud[0] = a0;
    ctx.r[5].ud[0] = a1;
    ps2_syscall(&ctx);
    return ctx.r[2].sw[0];
}

#define SYS_CHANGE_THREAD_PRIORITY 41u
#define SYS_GET_THREAD_ID          47u
#define TH_SELF                    0u
#define MAIN_THREAD_PRIO           64
#define SIREN_MOVIE_PRIO           37u

static int the_main_thread_can_change_its_own_priority(void) {
    int fail = 0;
    ps2_kernel_main_thread_init();
    u32 self = (u32)syscall_as(SIREN_GP, SYS_GET_THREAD_ID, 0, 0);
    fail += syscall_as(SIREN_GP, SYS_CHANGE_THREAD_PRIORITY, self,
                       SIREN_MOVIE_PRIO) != MAIN_THREAD_PRIO;
    fail += syscall_as(SIREN_GP, SYS_CHANGE_THREAD_PRIORITY, TH_SELF,
                       MAIN_THREAD_PRIO) != (s32)SIREN_MOVIE_PRIO;
    fail += syscall_as(SIREN_GP, SYS_CHANGE_THREAD_PRIORITY, 0xFFu, 1) != -1;
    ps2_log("ChangeThreadPriority(GetThreadId() or TH_SELF) on the main "
            "thread: %s", fail ? "FAILED" : "passed");
    return fail;
}

#define SYS_CREATE_THREAD  32u
#define SYS_DELETE_THREAD  33u
#define SYS_START_THREAD   34u
#define FPU_PROBE_PARAM    0x00014000u
#define FPU_PROBE_STACK    0x01F00000u
#define FPU_PROBE_PRIO     32u
#define PCSX2_EE_MXCSR     0xFFC0u

enum {
    FP_FPU_DIV, FP_VU0_DIV, FP_MUL, FP_FPU_ADD, FP_VU_ADD, FP_FPU_SUB, FP_VU_SUB,
    FP_FPU_SQRT, FP_VU0_SQRT, FP_FPU_RSQRT, FP_VU0_RSQRT, FP_CVT_S_W, FP_COUNT
};

static const struct { const char *what; u32 want; } fpu_expect[FP_COUNT] = {
    [FP_FPU_DIV]   = { "FPU DIV 1/3 rounds to nearest (FPUDiv.Roundmode 0)", 0x3EAAAAABu },
    [FP_VU0_DIV]   = { "VU0 DIV 1/3 truncates", 0x3EAAAAAAu },
    [FP_MUL]       = { "MUL 3FCA264E*404D4748 truncates", 0x40A218F5u },
    [FP_FPU_ADD]   = { "FPU ADD 3F81332A+BA2C0146 drops the guard bits", 0x3F811DAAu },
    [FP_VU_ADD]    = { "VU ADD 3F81332A+BA2C0146 truncates", 0x3F811DA9u },
    [FP_FPU_SUB]   = { "FPU SUB 3F823C41-3A7B382E drops the guard bits", 0x3F821CDAu },
    [FP_VU_SUB]    = { "VU SUB 3F823C41-3A7B382E truncates", 0x3F821CD9u },
    [FP_FPU_SQRT]  = { "FPU SQRT 3FD95A94 rounds to nearest", 0x3FA6CC12u },
    [FP_VU0_SQRT]  = { "VU0 SQRT 3FD95A94 truncates", 0x3FA6CC11u },
    [FP_FPU_RSQRT] = { "FPU RSQRT 3F1E43BB/sqrt(40218325) truncates twice", 0x3EC7404Eu },
    [FP_VU0_RSQRT] = { "VU0 RSQRT 3F1E43BB/sqrt(40218325) truncates twice", 0x3EC7404Eu },
    [FP_CVT_S_W]   = { "CVT.S.W 7FFFFFFF truncates", 0x4EFFFFFFu },
};

static u32 fpu_seen[FP_COUNT];
static u32 fpu_seen_mxcsr;
static int fpu_probe_ran;

static float fbits(u32 u) {
    volatile u32 v = u;
    u32 w = v;
    float f;
    memcpy(&f, &w, 4);
    return f;
}

static u32 ubits(float f) {
    u32 u;
    memcpy(&u, &f, 4);
    return u;
}

static u32 vu0_q(ps2_ctx *ctx, int op, u32 a, u32 b) {
    ctx->vu0.vf[1].f[0] = fbits(a);
    ctx->vu0.vf[2].f[0] = fbits(b);
    if (op == 0) ps2_vu0_div(ctx, 1, 0, 2, 0);
    if (op == 1) ps2_vu0_sqrt(ctx, 2, 0);
    if (op == 2) ps2_vu0_rsqrt(ctx, 1, 0, 2, 0);
    return ubits(ctx->vu0.q);
}

static void probe_ee_fpu(ps2_ctx *ctx) {
    volatile u32 int_max = 0x7FFFFFFFu;
    fpu_seen_mxcsr = ps2_fpu_mxcsr();
    fpu_seen[FP_FPU_DIV]   = ubits(ps2_fpu_div(fbits(0x3F800000u), fbits(0x40400000u)));
    fpu_seen[FP_VU0_DIV]   = vu0_q(ctx, 0, 0x3F800000u, 0x40400000u);
    fpu_seen[FP_MUL]       = ubits(ps2_fmul(fbits(0x3FCA264Eu), fbits(0x404D4748u)));
    fpu_seen[FP_FPU_ADD]   = ubits(ps2_fpu_add(fbits(0x3F81332Au), fbits(0xBA2C0146u)));
    fpu_seen[FP_VU_ADD]    = ubits(ps2_fadd(fbits(0x3F81332Au), fbits(0xBA2C0146u)));
    fpu_seen[FP_FPU_SUB]   = ubits(ps2_fpu_sub(fbits(0x3F823C41u), fbits(0x3A7B382Eu)));
    fpu_seen[FP_VU_SUB]    = ubits(ps2_fsub(fbits(0x3F823C41u), fbits(0x3A7B382Eu)));
    fpu_seen[FP_FPU_SQRT]  = ubits(ps2_fpu_sqrt(fbits(0x3FD95A94u)));
    fpu_seen[FP_VU0_SQRT]  = vu0_q(ctx, 1, 0, 0x3FD95A94u);
    fpu_seen[FP_FPU_RSQRT] = ubits(ps2_fpu_rsqrt(fbits(0x3F1E43BBu), fbits(0x40218325u)));
    fpu_seen[FP_VU0_RSQRT] = vu0_q(ctx, 2, 0x3F1E43BBu, 0x40218325u);
    fpu_seen[FP_CVT_S_W]   = ubits(ps2_cvt_s_w(int_max));
    fpu_probe_ran = 1;
    HRET(0);
}

static int guest_threads_round_like_the_pcsx2_ee(void) {
    ps2_fn saved = ps2_dispatch_lookup(SIREN_VBLANK_WAKER);
    int fail = 0, i;
    s32 id;
    ps2_kernel_main_thread_init();
    fail += ps2_dispatch_redirect(SIREN_VBLANK_WAKER, probe_ee_fpu) != 0;
    memset(fpu_seen, 0, sizeof fpu_seen);
    fpu_seen_mxcsr = 0;
    fpu_probe_ran = 0;
    for (i = 0; i < 12; i++) ps2_w32(FPU_PROBE_PARAM + 4u * (u32)i, 0);
    ps2_w32(FPU_PROBE_PARAM + 4, SIREN_VBLANK_WAKER);
    ps2_w32(FPU_PROBE_PARAM + 8, FPU_PROBE_STACK);
    ps2_w32(FPU_PROBE_PARAM + 12, 0x1000u);
    ps2_w32(FPU_PROBE_PARAM + 16, SIREN_GP);
    ps2_w32(FPU_PROBE_PARAM + 20, FPU_PROBE_PRIO);
    id = syscall_as(SIREN_GP, SYS_CREATE_THREAD, FPU_PROBE_PARAM, 0);
    fail += id <= 0;
    fail += syscall_as(SIREN_GP, SYS_START_THREAD, (u32)id, 0) != id;
    syscall_as(SIREN_GP, SYS_CHANGE_THREAD_PRIORITY, TH_SELF, MAIN_THREAD_PRIO);
    fail += !fpu_probe_ran;
    fail += syscall_as(SIREN_GP, SYS_DELETE_THREAD, (u32)id, 0) != 0;
    ps2_dispatch_redirect(SIREN_VBLANK_WAKER, saved);
    if (fpu_seen_mxcsr != PCSX2_EE_MXCSR) {
        ps2_log("guest thread MXCSR %04X, want %04X (round to zero, DAZ, FTZ)",
                fpu_seen_mxcsr, PCSX2_EE_MXCSR);
        fail++;
    }
    for (i = 0; i < FP_COUNT; i++) {
        if (fpu_seen[i] == fpu_expect[i].want) continue;
        ps2_log("%s: got %08X, want %08X", fpu_expect[i].what, fpu_seen[i], fpu_expect[i].want);
        fail++;
    }
    ps2_log("a guest thread computes like the EE of PCSX2 (FPU and VU0): %s",
            fail ? "FAILED" : "passed");
    return fail;
}

static int interrupt_handlers_run_with_the_gp_they_were_added_with(void) {
    ps2_fn saved = ps2_dispatch_lookup(SIREN_VBLANK_WAKER);
    ps2_ctx intr = {0};
    s32 intc, dmac;
    int fail = 0;
    fail += ps2_dispatch_redirect(SIREN_VBLANK_WAKER, probe_gp) != 0;
    intc = syscall_as(SIREN_GP, SYS_ADD_INTC, INTC_VBLANK_START, SIREN_VBLANK_WAKER);
    syscall_as(SIREN_GP, SYS_ENABLE_INTC, INTC_VBLANK_START, 0);
    probed_gp = 0;
    ps2_kernel_run_intc(&intr, (int)INTC_VBLANK_START);
    fail += probed_gp != SIREN_GP;
    syscall_as(SIREN_GP, SYS_DISABLE_INTC, INTC_VBLANK_START, 0);
    fail += syscall_as(SIREN_GP, SYS_REMOVE_INTC, INTC_VBLANK_START, (u32)intc) != 0;
    dmac = syscall_as(SIREN_GP, SYS_ADD_DMAC, DMAC_GIF, SIREN_VBLANK_WAKER);
    syscall_as(SIREN_GP, SYS_ENABLE_DMAC, DMAC_GIF, 0);
    probed_gp = 0;
    ps2_kernel_run_dmac(&intr, (int)DMAC_GIF);
    fail += probed_gp != SIREN_GP;
    syscall_as(SIREN_GP, SYS_DISABLE_DMAC, DMAC_GIF, 0);
    fail += syscall_as(SIREN_GP, SYS_REMOVE_DMAC, DMAC_GIF, (u32)dmac) != 0;
    ps2_dispatch_redirect(SIREN_VBLANK_WAKER, saved);
    ps2_log("INTC and DMAC handlers run with the gp of AddIntcHandler/AddDmacHandler: %s",
            fail ? "FAILED" : "passed");
    return fail;
}

static int search_reports_the_disc_lsn(void) {
    const ps2_disc_file *f = ps2_vfs_find("\\SIREN.TBL;1");
    int fail = !f || f->lsn != SIREN_TBL_LBN;
    ps2_log("SIREN.TBL found at its disc sector %u: %s",
            f ? f->lsn : 0u, fail ? "FAILED" : "passed");
    return fail;
}

#define SIREN_PAD_DMA0       0x002CB180u
#define SIREN_PAD_DMA1       0x002CB280u
#define PAD_STATE_DISCONN    0u
#define PAD_STATE_STABLE     6u
#define PAD_REQ_COMPLETE     0u
#define PAD_INFO_CUR_ID      1u
#define PAD_INFO_CUR_EXID    2u
#define PAD_INFO_ID_TABLE    4u
#define PAD_ID_DIGITAL       4u
#define PAD_ID_ANALOG        7u
#define PAD_MODE_ANALOG      1u
#define PAD_MODE_DIGITAL     0u
#define PAD_MODE_LOCK        3u

static int libpad_brings_a_dualshock2_to_pressure_mode(void) {
    const u32 align = 0x00013000u;
    int fail = 0;
    fail += invoke(hle_scePadInit, 0, 0, 0) != 1;
    fail += invoke(hle_scePadPortOpen, 0, 0, SIREN_PAD_DMA0) != 1;
    fail += invoke(hle_scePadPortOpen, 1, 0, SIREN_PAD_DMA1) != 1;
    fail += invoke(hle_scePadGetState, 0, 0, 0) != PAD_STATE_STABLE;
    fail += invoke(hle_scePadGetState, 1, 0, 0) != PAD_STATE_DISCONN;
    fail += invoke4(hle_scePadInfoMode, 0, 0, PAD_INFO_CUR_ID, 0) != PAD_ID_DIGITAL;
    fail += invoke4(hle_scePadInfoMode, 0, 0, PAD_INFO_CUR_EXID, 0) != PAD_ID_DIGITAL;
    fail += invoke4(hle_scePadInfoMode, 0, 0, PAD_INFO_ID_TABLE, (u32)-1) != 2;
    fail += invoke4(hle_scePadInfoMode, 0, 0, PAD_INFO_ID_TABLE, 0) != PAD_ID_DIGITAL;
    fail += invoke4(hle_scePadInfoMode, 0, 0, PAD_INFO_ID_TABLE, 1) != PAD_ID_ANALOG;
    fail += invoke4(hle_scePadInfoMode, 1, 0, PAD_INFO_CUR_ID, 0) != 0;
    fail += invoke4(hle_scePadSetMainMode, 1, 0, PAD_MODE_ANALOG, PAD_MODE_LOCK) != 0;
    fail += invoke4(hle_scePadSetMainMode, 0, 0, PAD_MODE_ANALOG, PAD_MODE_LOCK) != 1;
    fail += invoke(hle_scePadGetReqState, 0, 0, 0) != PAD_REQ_COMPLETE;
    fail += invoke4(hle_scePadInfoMode, 0, 0, PAD_INFO_CUR_ID, 0) != PAD_ID_ANALOG;
    fail += invoke4(hle_scePadInfoMode, 0, 0, PAD_INFO_CUR_EXID, 0) != PAD_ID_ANALOG;
    fail += invoke4(hle_scePadInfoAct, 0, 0, (u32)-1, 0) != 2;
    fail += invoke(hle_scePadSetActAlign, 0, 0, align) != 1;
    fail += invoke(hle_scePadGetReqState, 0, 0, 0) != PAD_REQ_COMPLETE;
    fail += invoke(hle_scePadInfoPressMode, 0, 0, 0) != 1;
    fail += invoke(hle_scePadEnterPressMode, 0, 0, 0) != 1;
    fail += invoke(hle_scePadGetReqState, 0, 0, 0) != PAD_REQ_COMPLETE;
    fail += invoke(hle_scePadGetState, 0, 0, 0) != PAD_STATE_STABLE;
    ps2_log("libpad takes a DualShock 2 from digital to analog pressure mode: %s",
            fail ? "FAILED" : "passed");
    return fail;
}

static int libpad_read_reports_the_host_pad(void) {
    const u32 buf = 0x00013100u;
    const ps2_pad_state saved = ps2_pad_host[0];
    int fail = 0;
    ps2_pad_host[0].buttons = (u16)((1u << 3) | (1u << 14));
    ps2_pad_host[0].rx = 0x10;
    ps2_pad_host[0].ry = 0x20;
    ps2_pad_host[0].lx = 0x30;
    ps2_pad_host[0].ly = 0x40;
    fail += invoke(hle_scePadRead, 0, 0, buf) != 20;
    fail += ps2_r8(buf + 0) != 0x00;
    fail += ps2_r8(buf + 1) != 0x79;
    fail += ps2_r8(buf + 2) != 0xF7;
    fail += ps2_r8(buf + 3) != 0xBF;
    fail += ps2_r8(buf + 4) != 0x10 || ps2_r8(buf + 5) != 0x20;
    fail += ps2_r8(buf + 6) != 0x30 || ps2_r8(buf + 7) != 0x40;
    fail += ps2_r8(buf + 8) != 0;
    fail += ps2_r8(buf + 14) != 0xFF;
    fail += invoke(hle_scePadRead, 1, 0, buf + 0x20) != 0;
    fail += invoke4(hle_scePadSetMainMode, 0, 0, PAD_MODE_DIGITAL, PAD_MODE_LOCK) != 1;
    fail += invoke(hle_scePadRead, 0, 0, buf) != 4;
    fail += ps2_r8(buf + 1) != 0x41;
    fail += ps2_r8(buf + 2) != 0xF7;
    ps2_pad_host[0].connected = 0;
    fail += invoke(hle_scePadGetState, 0, 0, 0) != PAD_STATE_DISCONN;
    fail += invoke(hle_scePadRead, 0, 0, buf) != 0;
    ps2_pad_host[0] = saved;
    ps2_log("libpad read returns the host pad in libpad's layout: %s",
            fail ? "FAILED" : "passed");
    return fail;
}

#define SIREN_STATE_PTR 0x002CD804u
#define SIREN_BOOT_STEP 0x003D99C0u

static int memtrace_reports_changes_and_stops_at_the_until_value(void) {
    int fail = 0;
    ps2_w32(SIREN_STATE_PTR, 0);
    ps2_w32(SIREN_BOOT_STEP, 0);
    fail += ps2_memtrace_watch("0x2CD804") != 0;
    fail += ps2_memtrace_watch("0x3D99C0:2") != 0;
    fail += ps2_memtrace_watch("0x3D99C0:3") != -1;
    fail += ps2_memtrace_watch("state") != -1;
    fail += ps2_memtrace_until("0x2CD804") != -1;
    fail += ps2_memtrace_until("0x2CD804=0x18CA70") != 0;
    fail += ps2_memtrace_field(1) != 0;
    fail += ps2_memtrace_changes() != 2;
    ps2_w32(SIREN_STATE_PTR, 0x0018C0F0u);
    ps2_w32(SIREN_BOOT_STEP, 0xFFFF0000u);
    fail += ps2_memtrace_field(2) != 0;
    fail += ps2_memtrace_changes() != 3;
    ps2_w32(SIREN_STATE_PTR, 0x0018CA70u);
    fail += ps2_memtrace_field(3) != 1;
    fail += ps2_memtrace_changes() != 4;
    ps2_log("memtrace logs each change and stops at --until: %s",
            fail ? "FAILED" : "passed");
    return fail;
}

#define SYS_SIF_SET_DMA  119u
#define SIF_SDD          0x00013200u
#define SIF_EE_SRC       0x00013300u
#define SIF_EE_DST       0x00013400u
#define SIF_RD           0x00013500u

static int iop_memory_is_addressed_by_iop_physical_address(void) {
    u8 want[16], got[16];
    int fail = 0;
    u32 p = invoke(hle_sceSifAllocIopHeap, 0x1000u, 0, 0);
    fail += p == 0 || p >= PS2_IOP_RAM_SIZE;
    for (int i = 0; i < 16; i++) want[i] = (u8)(0xA0 + i);
    ps2_put_mem(SIF_EE_SRC, want, sizeof want);
    ps2_w32(SIF_SDD + 0, SIF_EE_SRC);
    ps2_w32(SIF_SDD + 4, p);
    ps2_w32(SIF_SDD + 8, sizeof want);
    ps2_w32(SIF_SDD + 12, 0);
    if (!fail) {
        memset(got, 0, sizeof got);
        fail += ps2_iopx_write(p, got, sizeof got) != 0;
        fail += syscall_as(SIREN_GP, SYS_SIF_SET_DMA, SIF_SDD, 1) == 0;
        fail += ps2_iopx_read(p, got, sizeof got) != 0;
        fail += memcmp(got, want, sizeof want) != 0;
        for (int i = 0; i < 16; i++) want[i] = (u8)(0x50 + i);
        fail += ps2_iopx_write(p, want, sizeof want) != 0;
        ps2_put_mem(SIF_EE_DST, (u8[16]){0}, 16);
        fail += invoke4(hle_sceSifGetOtherData, SIF_RD, p, SIF_EE_DST, sizeof want) != 0;
        ps2_get_mem(got, SIF_EE_DST, sizeof got);
        fail += memcmp(got, want, sizeof want) != 0;
        fail += ps2_iop_ea(p) - PS2_IOP_RAM_BASE != p;
        fail += memcmp(ps2_iop_ram + p, want, sizeof want) != 0;
    }
    fail += invoke(hle_sceSifFreeIopHeap, p, 0, 0) != 0;
    ps2_log("IOP heap hands out ps2xIOP addresses and SIF DMA and GetOtherData "
            "move bytes through ps2xIOP's RAM: %s",
            fail ? "FAILED" : "passed");
    return fail;
}

static int cd_read_iopm_lands_in_iop_ram(const char *disc) {
    static u8 want[PS2_VFS_SECTOR], got[PS2_VFS_SECTOR];
    int fail = 0;
    FILE *fp = fopen(disc, "rb");
    u32 p = invoke(hle_sceSifAllocIopHeap, PS2_VFS_SECTOR, 0, 0);
    if (!fp) return 1;
    fail += p == 0 || p >= PS2_IOP_RAM_SIZE;
    fail += fseek(fp, (long)SIREN_TBL_LBN * (long)PS2_VFS_SECTOR, SEEK_SET) != 0;
    fail += fread(want, 1, sizeof want, fp) != sizeof want;
    fclose(fp);
    if (!fail) {
        memset(got, 0, sizeof got);
        fail += ps2_iopx_write(p, got, sizeof got) != 0;
        fail += invoke(hle_sceCdReadIOPm, SIREN_TBL_LBN, 1, p) != 1;
        fail += ps2_iopx_read(p, got, sizeof got) != 0;
        fail += memcmp(got, want, sizeof want) != 0;
    }
    fail += invoke(hle_sceSifFreeIopHeap, p, 0, 0) != 0;
    ps2_log("sceCdReadIOPm writes the sectors into ps2xIOP's RAM: %s", fail ? "FAILED" : "passed");
    return fail;
}

#define SDR_INIT              0x8000u
#define SDR_SET_PARAM         0x8010u
#define SDR_BLOCK_TRANS       0x80E0u
#define SDR_BLOCK_STATUS      0x8100u
#define SD_P_MVOLL_CORE0      0x0980u
#define SD_P_BVOLL_CORE0      0x0F80u
#define SD_P_BVOLR_CORE0      0x1080u
#define SD_TRANS_WRITE        0u
#define SD_TRANS_STOP         2u
#define SD_BLOCK_LOOP         0x10u
#define ADMA_BLOCK            0x400u

static int mixed_frame_differs(const s16 *mix, u32 k, int l, int r) {
    return mix[2 * k] != l || mix[2 * k + 1] != r;
}

#define EE_FIELD_CYCLES   (294912000ull / 50ull)
#define IOP_FIELD_CYCLES  (EE_FIELD_CYCLES / 8ull)
#define IOP_SLICE_SLACK   4096ull

static int iop_time_follows_ee_time_and_run_ahead_is_deducted(void) {
    int fail = 0;
    ps2_iopx_advance(EE_FIELD_CYCLES);
    u64 c0 = ps2_iopx_cycles();
    ps2_iopx_run(EE_FIELD_CYCLES / 2ull);
    u64 c1 = ps2_iopx_cycles();
    ps2_iopx_advance(EE_FIELD_CYCLES);
    u64 c2 = ps2_iopx_cycles();
    ps2_iopx_advance(EE_FIELD_CYCLES);
    u64 c3 = ps2_iopx_cycles();
    fail += c1 - c0 + IOP_SLICE_SLACK < IOP_FIELD_CYCLES / 2ull;
    fail += c2 - c0 > IOP_FIELD_CYCLES + IOP_SLICE_SLACK;
    fail += c2 - c0 + IOP_SLICE_SLACK < IOP_FIELD_CYCLES;
    fail += c3 - c0 > 2ull * IOP_FIELD_CYCLES + IOP_SLICE_SLACK;
    fail += c3 - c0 + IOP_SLICE_SLACK < 2ull * IOP_FIELD_CYCLES;
    ps2_log("ps2xIOP time follows the VBlank clock and IOP cycles run ahead "
            "(RPC service, binds) come off the next field: %s "
            "(+%llu run ahead, +%llu and +%llu after two fields of %llu)",
            fail ? "FAILED" : "passed", (unsigned long long)(c1 - c0),
            (unsigned long long)(c2 - c0), (unsigned long long)(c3 - c0),
            (unsigned long long)IOP_FIELD_CYCLES);
    return fail;
}

static s16 ring_left(u32 frame)  { return (s16)((int)(frame % 4096u) - 2048); }
static s16 ring_right(u32 frame) { return (s16)(2048 - (int)(frame % 4096u)); }

static void push_ring_pattern(u32 first, u32 frames) {
    s16 buf[2 * 512];
    while (frames) {
        u32 n = frames < 512u ? frames : 512u;
        for (u32 i = 0; i < n; i++) {
            buf[2 * i] = ring_left(first + i);
            buf[2 * i + 1] = ring_right(first + i);
        }
        ps2_audio_iop_push(buf, n);
        first += n;
        frames -= n;
    }
}

#define SIREN_FREE_IOP_HEAP   0x00117260u
#define SIREN_FREE_SYS_MEMORY 0x001172D8u

static u32 invoke_guest(ps2_fn fn, u32 a) {
    ps2_ctx ctx = {0};
    ctx.r[4].ud[0] = a;
    ctx.r[28].ud[0] = SIREN_GP;
    ctx.r[29].ud[0] = 0x01FFE000u;
    fn(&ctx);
    return ctx.r[2].uw[0];
}

static int the_games_iop_heap_frees_return_the_memory(void) {
    int fail = 0;
    ps2_fn free_heap = ps2_dispatch_lookup(SIREN_FREE_IOP_HEAP);
    ps2_fn free_sys = ps2_dispatch_lookup(SIREN_FREE_SYS_MEMORY);
    u32 before = ps2_iopx_total_free();
    u32 a = invoke(hle_sceSifAllocIopHeap, 0x40000u, 0, 0);
    u32 b = invoke(hle_sceSifAllocIopHeap, 0x40000u, 0, 0);
    u32 after;
    fail += !free_heap || !free_sys || !a || !b;
    if (free_heap && a) fail += invoke_guest(free_heap, a) != 0;
    if (free_sys && b) fail += invoke_guest(free_sys, b) != 0;
    after = ps2_iopx_total_free();
    fail += after != before;
    ps2_log("the game's sceSifFreeIopHeap (%08X) and sceSifFreeSysMemory (%08X) give "
            "the block back to the IOP heap: %s (%u bytes free before, %u after)",
            SIREN_FREE_IOP_HEAP, SIREN_FREE_SYS_MEMORY, fail ? "FAILED" : "ok",
            before, after);
    return fail;
}

static int iop_runs_on_its_own_clock_while_the_ee_takes_no_vblank(void) {
    int fail = 0;
    u8 got[16], want[16];
    u32 p, i, waited = 0;
    u64 c0, c1, c2;
    struct timespec ms = {0, 1000000};
    ps2_iopx_clock_start();
    c0 = ps2_iopx_cycles();
    for (i = 0; i < 3; i++) ps2_iopx_clock_tick(EE_FIELD_CYCLES);
    p = ps2_iopx_alloc(PS2_IOPX_ALLOC_FIRST, sizeof want, 0);
    for (i = 0; i < sizeof want; i++) want[i] = (u8)(0x5Au ^ i);
    fail += p == 0;
    fail += ps2_iopx_write(p, want, sizeof want) != 0;
    fail += ps2_iopx_read(p, got, sizeof got) != 0;
    fail += memcmp(got, want, sizeof want) != 0;
    fail += ps2_iopx_free(p) != 0;
    while ((c1 = ps2_iopx_cycles()) - c0 + IOP_SLICE_SLACK < 3ull * IOP_FIELD_CYCLES
           && waited++ < 2000u)
        nanosleep(&ms, NULL);
    ps2_iopx_clock_stop();
    c2 = ps2_iopx_cycles();
    fail += c1 - c0 + IOP_SLICE_SLACK < 3ull * IOP_FIELD_CYCLES;
    fail += c2 - c0 > 3ull * IOP_FIELD_CYCLES + IOP_SLICE_SLACK;
    ps2_log("ps2xIOP runs on its own clock while the EE takes no VBlank, and the "
            "EE thread uses it meanwhile: %s (+%llu IOP cycles for three fields "
            "of %llu, after %u ms)", fail ? "FAILED" : "ok",
            (unsigned long long)(c2 - c0), (unsigned long long)IOP_FIELD_CYCLES,
            waited);
    return fail;
}

static int filled_frames_differ(const s16 *out, u32 n, u32 first) {
    for (u32 k = 0; k < n; k++)
        if (mixed_frame_differs(out, k, ring_left(first + k), ring_right(first + k))) return 1;
    return 0;
}

#define IOP_FIELD_FRAMES 1920u

#define RATE_PROBE_FRAMES 1000u

static u64 consumed_by_one_fill(u32 level, s16 *out) {
    ps2_audio_ring_reset();
    push_ring_pattern(0, level);
    ps2_audio_fill(out, RATE_PROBE_FRAMES);
    return ps2_audio_ring_get_stats().consumed;
}

static int the_consumer_follows_the_ring_level_within_half_a_percent(void) {
    static s16 out[2 * RATE_PROBE_FRAMES];
    const u64 at_target = consumed_by_one_fill(PS2_AUDIO_TARGET_FRAMES, out);
    const u64 above = consumed_by_one_fill(PS2_AUDIO_TARGET_FRAMES + PS2_AUDIO_RATE_SPAN_FRAMES, out);
    const u64 far_above = consumed_by_one_fill(PS2_AUDIO_HIGH_FRAMES - 1u, out);
    int fail = 0;
    fail += at_target != RATE_PROBE_FRAMES;
    fail += above < RATE_PROBE_FRAMES + 4u || above > RATE_PROBE_FRAMES + 6u;
    fail += far_above < RATE_PROBE_FRAMES + 4u || far_above > RATE_PROBE_FRAMES + 6u;
    ps2_audio_ring_reset();
    push_ring_pattern(0, PS2_AUDIO_TARGET_FRAMES);
    ps2_audio_fill(out, PS2_AUDIO_TARGET_FRAMES / 2u);
    ps2_audio_fill(out, RATE_PROBE_FRAMES);
    {
        ps2_audio_ring_stats st = ps2_audio_ring_get_stats();
        u64 second = st.consumed - PS2_AUDIO_TARGET_FRAMES / 2u;
        fail += second >= RATE_PROBE_FRAMES || second + 6u < RATE_PROBE_FRAMES;
        fail += st.ratio_min < 1.0 - PS2_AUDIO_MAX_ADJUST - 1e-9;
        fail += st.ratio_max > 1.0 + 1e-9;
    }
    ps2_audio_ring_reset();
    return fail;
}

#define DRIFT_FIELDS          3600u
#define DRIFT_PRODUCED        800u
#define DRIFT_DEVICE_PER_FIELD 803.0
#define DRIFT_CALL_FRAMES     512u
#define DRIFT_LEVEL_TOLERANCE 256.0

static int a_steady_device_drift_keeps_the_level_at_target(void) {
    static s16 silence[2 * DRIFT_PRODUCED];
    static s16 out[2 * DRIFT_CALL_FRAMES];
    double demand = 0.0;
    ps2_audio_ring_stats st;
    int fail = 0;
    memset(silence, 0, sizeof silence);
    ps2_audio_ring_reset();
    for (u32 f = 0; f < DRIFT_FIELDS; f++) {
        ps2_audio_iop_push(silence, DRIFT_PRODUCED);
        demand += DRIFT_DEVICE_PER_FIELD;
        while (demand >= (double)DRIFT_CALL_FRAMES) {
            ps2_audio_fill(out, DRIFT_CALL_FRAMES);
            demand -= (double)DRIFT_CALL_FRAMES;
        }
    }
    st = ps2_audio_ring_get_stats();
    fail += st.underrun_events != 0 || st.dropped != 0;
    fail += st.level < (double)PS2_AUDIO_TARGET_FRAMES - DRIFT_LEVEL_TOLERANCE;
    fail += st.level > (double)PS2_AUDIO_TARGET_FRAMES + DRIFT_LEVEL_TOLERANCE;
    ps2_log("a device 0.375%% faster than the EE clock: level %.0f of %u, "
            "rate %.4f..%.4f, %llu underruns",
            st.level, PS2_AUDIO_TARGET_FRAMES, st.ratio_min, st.ratio_max,
            (unsigned long long)st.underrun_events);
    ps2_audio_ring_reset();
    return fail;
}

#define NOT_SILENCE 0x5A5A

static void scribble(s16 *out, u32 frames) {
    for (u32 i = 0; i < 2u * frames; i++) out[i] = NOT_SILENCE;
}

static int frames_are_silent(const s16 *out, u32 frames) {
    for (u32 k = 0; k < frames; k++)
        if (mixed_frame_differs(out, k, 0, 0)) return 0;
    return 1;
}

static int iop_audio_reaches_the_output_ring(void) {
    static s16 out[2 * PS2_AUDIO_TARGET_FRAMES];
    ps2_audio_ring_stats st;
    int fail = 0;
    ps2_audio_ring_reset();
    push_ring_pattern(0, PS2_AUDIO_TARGET_FRAMES - 1u);
    scribble(out, 256);
    ps2_audio_fill(out, 256);
    fail += !frames_are_silent(out, 256);
    st = ps2_audio_ring_get_stats();
    fail += st.delivered != 0 || st.underrun != 0;
    push_ring_pattern(PS2_AUDIO_TARGET_FRAMES - 1u, 1);
    scribble(out, PS2_AUDIO_TARGET_FRAMES);
    ps2_audio_fill(out, PS2_AUDIO_TARGET_FRAMES);
    fail += filled_frames_differ(out, PS2_AUDIO_TARGET_FRAMES, 0);
    scribble(out, 16);
    ps2_audio_fill(out, 16);
    fail += !frames_are_silent(out, 16);
    st = ps2_audio_ring_get_stats();
    fail += st.pushed != PS2_AUDIO_TARGET_FRAMES || st.delivered != PS2_AUDIO_TARGET_FRAMES;
    fail += st.consumed != PS2_AUDIO_TARGET_FRAMES;
    fail += st.underrun != 16 || st.underrun_events != 1;

    ps2_audio_ring_reset();
    push_ring_pattern(0, PS2_AUDIO_HIGH_FRAMES + 100u);
    ps2_audio_fill(out, 1);
    fail += filled_frames_differ(out, 1, PS2_AUDIO_HIGH_FRAMES + 100u - PS2_AUDIO_TARGET_FRAMES);
    st = ps2_audio_ring_get_stats();
    fail += st.dropped != PS2_AUDIO_HIGH_FRAMES + 100u - PS2_AUDIO_TARGET_FRAMES;

    ps2_audio_ring_reset();
    push_ring_pattern(0, PS2_AUDIO_RING_FRAMES + 10u);
    st = ps2_audio_ring_get_stats();
    fail += st.pushed != PS2_AUDIO_RING_FRAMES || st.overflow != 10;

    fail += the_consumer_follows_the_ring_level_within_half_a_percent();
    fail += a_steady_device_drift_keeps_the_level_at_target();

    ps2_audio_ring_reset();
    ps2_iopx_advance(294912000ull / 25ull);
    st = ps2_audio_ring_get_stats();
    fail += st.pushed < IOP_FIELD_FRAMES / 2u || st.pushed > IOP_FIELD_FRAMES + 512u;
    ps2_audio_ring_reset();
    ps2_log("ps2xIOP's SPU2 output is all the device hears "
            "(silence until primed and on underrun, order, latency trim, "
            "overflow, rate control within 0.5%%): %s",
            fail ? "FAILED" : "passed");
    return fail;
}

#define D4_CHCR        0x1000B400u
#define D4_MADR        0x1000B410u
#define D4_QWC         0x1000B420u
#define D4_TADR        0x1000B430u
#define IPU_CTRL       0x10002010u
#define IPU_RESET      (1u << 30)
#define CHCR_FROM_MEM  0x01u
#define CHCR_CHAIN     0x04u
#define CHCR_TIE       0x80u
#define CHCR_STR       0x100u
#define CHCR_TAG_ID    0x70000000u
#define CHCR_TAG_IRQ   0x80000000u
#define DMA_REFE       0u
#define DMA_REF        3u
#define RING_TAGS      0x01000000u
#define RING_DATA      0x01001000u

static void put_dma_tag(u32 at, u32 irq, u32 id, u32 qwc, u32 addr) {
    ps2_w64(at, (u64)addr << 32 | (u64)irq << 31 | (u64)id << 28 | qwc);
}

static void ipu_takes_its_fifo(int times) {
    for (int i = 0; i < times; i++) {
        ps2_w32(IPU_CTRL, IPU_RESET);
        ps2_dmac_ipu_pull();
    }
}

#define SYS_SET_GS_CRT    2u
#define GS_PMODE          0x12000000u
#define GS_SMODE2         0x12000020u
#define GS_DISPLAY2       0x120000A0u
#define CRT_INTERLACE     1u
#define CRT_PAL           3u
#define CRT_FRAME         0u
#define CRT_FIELD         1u
#define PMODE_CIRCUIT2    2ull
#define SIREN_DISPLAY2    0x001FF9FF01848290ull
#define PAL_LINES         512u

static void set_gs_crt(u32 inter, u32 mode, u32 field) {
    ps2_ctx ctx = {0};
    ctx.r[3].ud[0] = SYS_SET_GS_CRT;
    ctx.r[4].ud[0] = inter;
    ctx.r[5].ud[0] = mode;
    ctx.r[6].ud[0] = field;
    ps2_syscall(&ctx);
}

static int set_gs_crt_field_mode_shows_half_the_lines(void) {
    u64 pmode = ps2_gs_priv_read(GS_PMODE), smode2 = ps2_gs_priv_read(GS_SMODE2);
    u64 display = ps2_gs_priv_read(GS_DISPLAY2);
    int fail = 0;
    ps2_gs_priv_write(GS_PMODE, PMODE_CIRCUIT2);
    ps2_gs_priv_write(GS_DISPLAY2, SIREN_DISPLAY2);
    set_gs_crt(CRT_INTERLACE, CRT_PAL, CRT_FIELD);
    fail += ps2_gs_priv_read(GS_SMODE2) != 3u;
    fail += ps2_gs_display_height() != PAL_LINES / 2u;
    set_gs_crt(CRT_INTERLACE, CRT_PAL, CRT_FRAME);
    fail += ps2_gs_priv_read(GS_SMODE2) != 1u;
    fail += ps2_gs_display_height() != PAL_LINES;
    ps2_gs_priv_write(GS_SMODE2, 2u);
    fail += ps2_gs_display_height() != PAL_LINES;
    ps2_gs_priv_write(GS_PMODE, pmode);
    ps2_gs_priv_write(GS_SMODE2, smode2);
    ps2_gs_priv_write(GS_DISPLAY2, display);
    ps2_log("SetGsCrt writes SMODE2 and field mode shows half the DISPLAY lines: %s",
            fail ? "FAILED" : "passed");
    return fail;
}

#define GS_DISPFB2        0x12000090u
#define SIREN_FIELD_FB    0x0000000000001450ull
#define SMODE2_FIELD_MODE 3u
#define SMODE2_FRAME_MODE 1u
#define EVEN_FIELD        0u
#define ODD_FIELD         1u

#define SIREN_OTHER_FB    0x0000000000001400ull

static int field_mode_shows_the_odd_field_half_a_line_lower(void) {
    u64 smode2 = ps2_gs_priv_read(GS_SMODE2), fb = ps2_gs_priv_read(GS_DISPFB2);
    u32 parity = ps2_gs_field_parity();
    int deinterlace = ps2_cfg.deinterlace;
    int fail = 0;
    ps2_cfg.deinterlace = 1;
    ps2_gs_priv_write(GS_SMODE2, SMODE2_FIELD_MODE);
    ps2_gs_set_field_parity(EVEN_FIELD);
    ps2_gs_priv_write(GS_DISPFB2, SIREN_OTHER_FB);
    ps2_gs_set_field_parity(ODD_FIELD);
    ps2_gs_priv_write(GS_DISPFB2, SIREN_FIELD_FB);
    fail += ps2_gs_present_half_line() != 1u;
    ps2_gs_set_field_parity(EVEN_FIELD);
    ps2_gs_priv_write(GS_DISPFB2, SIREN_FIELD_FB);
    fail += ps2_gs_present_half_line() != 1u;
    ps2_gs_priv_write(GS_DISPFB2, SIREN_OTHER_FB);
    fail += ps2_gs_present_half_line() != 0u;
    ps2_gs_set_field_parity(ODD_FIELD);
    ps2_gs_priv_write(GS_DISPFB2, SIREN_FIELD_FB);
    ps2_cfg.deinterlace = 0;
    fail += ps2_gs_present_half_line() != 0u;
    ps2_cfg.deinterlace = 1;
    ps2_gs_priv_write(GS_SMODE2, SMODE2_FRAME_MODE);
    fail += ps2_gs_present_half_line() != 0u;
    ps2_cfg.deinterlace = deinterlace;
    ps2_gs_priv_write(GS_SMODE2, smode2);
    ps2_gs_priv_write(GS_DISPFB2, fb);
    ps2_gs_set_field_parity(parity);
    ps2_log("field mode shows the buffer flipped to in odd parity half a line lower, "
            "also while the game holds it: %s", fail ? "FAILED" : "passed");
    return fail;
}

#define CRT_NTSC          2u
#define NTSC_FIELD_NS     16683333ull
#define PAL_FIELD_NS      20000000ull
#define EE_CLOCK          294912000ull

static int set_gs_crt_sets_the_field_rate_of_the_video_mode(void) {
    u64 smode2 = ps2_gs_priv_read(GS_SMODE2);
    int fail = 0;
    set_gs_crt(CRT_INTERLACE, CRT_PAL, CRT_FIELD);
    fail += ps2_kernel_field_ns() != PAL_FIELD_NS;
    fail += ps2_kernel_field_ee_cycles() != EE_CLOCK / 50ull;
    set_gs_crt(CRT_INTERLACE, CRT_NTSC, CRT_FIELD);
    fail += ps2_kernel_field_ns() != NTSC_FIELD_NS;
    fail += ps2_kernel_field_ee_cycles() != EE_CLOCK * NTSC_FIELD_NS / 1000000000ull;
    ps2_gs_priv_write(GS_SMODE2, smode2);
    ps2_log("SetGsCrt PAL runs 20 ms fields (%llu EE cycles each) and NTSC 16.68 ms: %s",
            (unsigned long long)(EE_CLOCK / 50ull), fail ? "FAILED" : "passed");
    return fail;
}

static int ipu_dma_restart_follows_the_tag_left_in_chcr(void) {
    int fail = 0;
    u32 chcr;
    ps2_ipu_init();
    put_dma_tag(RING_TAGS + 0x00, 1, DMA_REF,  2,  RING_DATA);
    put_dma_tag(RING_TAGS + 0x10, 1, DMA_REFE, 16, RING_DATA + 0x100);
    put_dma_tag(RING_TAGS + 0x20, 0, DMA_REF,  16, RING_DATA + 0x200);
    put_dma_tag(RING_TAGS + 0x30, 0, DMA_REFE, 4,  RING_DATA + 0x300);
    ps2_w32(D4_QWC, 0);
    ps2_w32(D4_TADR, RING_TAGS);
    ps2_w32(D4_CHCR, CHCR_STR | CHCR_CHAIN | CHCR_FROM_MEM);
    ps2_w32(D4_CHCR, CHCR_CHAIN | CHCR_FROM_MEM);
    chcr = ps2_r32(D4_CHCR);
    fail += (chcr & CHCR_STR) != 0;
    fail += (chcr & (CHCR_TAG_ID | CHCR_TAG_IRQ)) != (CHCR_TAG_IRQ | DMA_REFE << 28);
    fail += ps2_r32(D4_QWC) != 10u;
    ps2_w32(D4_CHCR, chcr | CHCR_STR);
    ipu_takes_its_fifo(8);
    fail += (ps2_r32(D4_CHCR) & CHCR_STR) != 0;
    fail += ps2_r32(D4_TADR) != RING_TAGS + 0x20u;
    fail += ps2_r32(D4_MADR) != RING_DATA + 0x200u;
    chcr = ps2_r32(D4_CHCR);
    ps2_w32(D4_CHCR, (chcr & ~(CHCR_TAG_ID | CHCR_TAG_IRQ)) | DMA_REF << 28 | CHCR_STR);
    ipu_takes_its_fifo(8);
    fail += (ps2_r32(D4_CHCR) & CHCR_STR) != 0;
    fail += ps2_r32(D4_TADR) != RING_TAGS + 0x40u;
    fail += ps2_r32(D4_MADR) != RING_DATA + 0x340u;
    put_dma_tag(RING_TAGS + 0x00, 1, DMA_REF, 2, RING_DATA);
    ps2_w32(D4_QWC, 0);
    ps2_w32(D4_TADR, RING_TAGS);
    ps2_w32(D4_CHCR, CHCR_STR | CHCR_TIE | CHCR_CHAIN | CHCR_FROM_MEM);
    ipu_takes_its_fifo(8);
    fail += (ps2_r32(D4_CHCR) & CHCR_STR) != 0;
    fail += ps2_r32(D4_TADR) != RING_TAGS + 0x10u;
    ps2_dmac_ack(4);
    ps2_ipu_init();
    ps2_log("toIPU chain restart keeps the last tag's REFE/IRQ in CHCR and only "
            "a TIE ends on a tag IRQ: %s", fail ? "FAILED" : "passed");
    return fail;
}

#define IOPX_HEAP_BASE 0x00010000u
#define IOPX_HEAP_LIMIT 0x001F0000u
#define SG2IOPM0_SID   0x11223344u
#define SG2IOPM0_POLL  448

static int sg2iopm0_answers_its_rpc_from_ps2xiop(void) {
    char path[] = "cdrom0:\\IOP\\SG2IOPM0.IRX;1";
    const u32 name = 0x00013600u, recv = 0x00013800u;
    int fail = 0;
    fail += !ps2_iopx_wants("cdrom0:\\IOP\\LIBSD.IRX;1");
    fail += !ps2_iopx_wants(path);
    fail += ps2_iopx_wants("cdrom0:\\IOP\\PADMAN.IRX;1");
    fail += ps2_iopx_serves(SG2IOPM0_SID);
    ps2_put_mem(name, "cdrom0:\\IOP\\LIBSD.IRX;1", sizeof "cdrom0:\\IOP\\LIBSD.IRX;1");
    fail += (s32)invoke(hle_sceSifLoadModule, name, 0, 0) <= 0;
    ps2_put_mem(name, path, sizeof path);
    fail += (s32)invoke(hle_sceSifLoadModule, name, 0, 0) <= 0;
    ps2_iopx_advance(294912000ull / 50ull);
    fail += !ps2_iopx_serves(SG2IOPM0_SID);
    for (int i = 0; i < SG2IOPM0_POLL; i += 4) ps2_w32(recv + (u32)i, 0xDEADBEEFu);
    fail += ps2_rpc_call(SG2IOPM0_SID, 0, 0, 0, recv, SG2IOPM0_POLL) != 0;
    fail += ps2_r32(recv) == 0xDEADBEEFu;
    ps2_log("SG2IOPM0 loads into ps2xIOP through sceSifLoadModule and answers "
            "SID %08X: %s", SG2IOPM0_SID, fail ? "FAILED" : "passed");
    return fail;
}

#define SDR_SID          0x80000701u
#define SDR_SEND         0x00013A00u
#define SDR_RECV         0x00013C00u
#define SDR_PACKET       64
#define SDR_REPLY        16
#define SDR_NO_REPLY     0xDEADBEEFu
#define SDR_GAME_RING    0x6000u
#define SDR_POSITION     0x00FFFFFFu
#define SD_P_MVOLR_CORE0 0x0A80u
#define SD_P_CORE1       1u
#define SD_MASTER_VOLUME 0x3FFFu
#define SD_FULL_VOLUME   0x7FFFu
#define SDR_PCM_LEFT     0x4000
#define SDR_PCM_RIGHT    (-0x4000)
#define SDR_PCM_LOSS     8
#define SDR_FIELDS       5u
#define SDR_EE_FIELD     (294912000ull / 50ull)
#define SDR_FIELD_BYTES  (48000u / 50u * 4u)
#define SDR_LEAD_FRAMES  1024u

static u32 sdr_rpc(u32 cmd, u32 a0, u32 a1, u32 a2, u32 a3, u32 a4) {
    const u32 args[5] = { a0, a1, a2, a3, a4 };
    for (u32 i = 0; i < SDR_PACKET; i += 4) ps2_w32(SDR_SEND + i, 0);
    ps2_w32(SDR_SEND, SDR_SEND);
    for (u32 i = 0; i < 5; i++) ps2_w32(SDR_SEND + 4u + 4u * i, args[i]);
    ps2_w32(SDR_RECV, SDR_NO_REPLY);
    if (ps2_rpc_call(SDR_SID, cmd, SDR_SEND, SDR_PACKET, SDR_RECV, SDR_REPLY) != 0) return SDR_NO_REPLY;
    return ps2_r32(SDR_RECV);
}

static u32 sdr_position(void) {
    return sdr_rpc(SDR_BLOCK_STATUS, 0, 0, 0, 0, 0) & SDR_POSITION;
}

static int sdr_pcm_frame(const s16 *out, u32 k) {
    return out[2 * k] <= SDR_PCM_LEFT && out[2 * k] >= SDR_PCM_LEFT - SDR_PCM_LOSS &&
           out[2 * k + 1] >= SDR_PCM_RIGHT && out[2 * k + 1] <= SDR_PCM_RIGHT + SDR_PCM_LOSS;
}

static int sdrdrv_plays_the_iop_ring_through_ps2xiop(void) {
    static s16 out[2 * PS2_AUDIO_TARGET_FRAMES];
    char libsd[] = "cdrom0:\\IOP\\LIBSD.IRX;1", sdrdrv[] = "cdrom0:\\IOP\\SDRDRV.IRX;1";
    const u32 name = 0x00013600u;
    const s16 left = SDR_PCM_LEFT, right = SDR_PCM_RIGHT;
    u32 base, at, moved = 0, pcm = 0, silent = 0, after_stop = 0;
    ps2_iopx_audio_stats before, played;
    int fail = 0;
    ps2_sif_hle_init();
    ps2_put_mem(name, libsd, sizeof libsd);
    fail += (s32)invoke(hle_sceSifLoadModule, name, 0, 0) <= 0;
    ps2_put_mem(name, sdrdrv, sizeof sdrdrv);
    fail += (s32)invoke(hle_sceSifLoadModule, name, 0, 0) <= 0;
    ps2_iopx_advance(SDR_EE_FIELD);
    fail += !ps2_iopx_serves(SDR_SID);
    base = invoke(hle_sceSifAllocSysMemory, 0, SDR_GAME_RING, 0);
    fail += base == 0 || base >= PS2_IOP_RAM_SIZE;
    if (fail) return fail;
    for (u32 off = 0; off < SDR_GAME_RING; off += 2)
        fail += ps2_iopx_write(base + off, off % ADMA_BLOCK < ADMA_BLOCK / 2u ? &left : &right, 2) != 0;
    fail += sdr_rpc(SDR_INIT, 0, 0, 0, 0, 0) != 0;
    fail += sdr_rpc(SDR_SET_PARAM, SD_P_MVOLL_CORE0, SD_MASTER_VOLUME, 0, 0, 0) != 0;
    fail += sdr_rpc(SDR_SET_PARAM, SD_P_MVOLR_CORE0, SD_MASTER_VOLUME, 0, 0, 0) != 0;
    fail += sdr_rpc(SDR_SET_PARAM, SD_P_MVOLL_CORE0 | SD_P_CORE1, SD_MASTER_VOLUME, 0, 0, 0) != 0;
    fail += sdr_rpc(SDR_SET_PARAM, SD_P_MVOLR_CORE0 | SD_P_CORE1, SD_MASTER_VOLUME, 0, 0, 0) != 0;
    fail += sdr_rpc(SDR_SET_PARAM, SD_P_BVOLL_CORE0, SD_FULL_VOLUME, 0, 0, 0) != 0;
    fail += sdr_rpc(SDR_SET_PARAM, SD_P_BVOLR_CORE0, SD_FULL_VOLUME, 0, 0, 0) != 0;
    fail += sdr_rpc(SDR_BLOCK_TRANS, 0, SD_TRANS_WRITE | SD_BLOCK_LOOP, base, SDR_GAME_RING, 0)
            != SDR_GAME_RING / 2u;
    at = sdr_position();
    fail += at < base || at >= base + SDR_GAME_RING;
    ps2_audio_ring_reset();
    before = ps2_iopx_audio();
    for (u32 f = 0; f < SDR_FIELDS; f++) {
        u32 now;
        ps2_iopx_advance(SDR_EE_FIELD);
        now = sdr_position();
        fail += now < base || now >= base + SDR_GAME_RING;
        moved += (now + SDR_GAME_RING - at) % SDR_GAME_RING;
        at = now;
    }
    fail += moved + 2u * ADMA_BLOCK < SDR_FIELDS * SDR_FIELD_BYTES;
    fail += moved > SDR_FIELDS * SDR_FIELD_BYTES + 2u * ADMA_BLOCK;
    played = ps2_iopx_audio();
    played.frames -= before.frames;
    played.audible -= before.audible;
    fail += played.audible + SDR_LEAD_FRAMES < played.frames || played.audible > played.frames;
    ps2_audio_fill(out, PS2_AUDIO_TARGET_FRAMES);
    for (u32 k = 0; k < PS2_AUDIO_TARGET_FRAMES; k++) {
        pcm += (u32)sdr_pcm_frame(out, k);
        silent += !mixed_frame_differs(out, k, 0, 0);
    }
    fail += pcm + SDR_LEAD_FRAMES < PS2_AUDIO_TARGET_FRAMES;
    fail += pcm + silent + 2u < PS2_AUDIO_TARGET_FRAMES;
    fail += sdr_rpc(SDR_BLOCK_TRANS, 0, SD_TRANS_STOP, 0, 0, 0) == SDR_NO_REPLY;
    ps2_audio_ring_reset();
    for (u32 f = 0; f < SDR_FIELDS; f++) ps2_iopx_advance(SDR_EE_FIELD);
    ps2_audio_fill(out, PS2_AUDIO_TARGET_FRAMES);
    for (u32 k = SDR_LEAD_FRAMES; k < PS2_AUDIO_TARGET_FRAMES; k++)
        after_stop += (u32)mixed_frame_differs(out, k, 0, 0);
    fail += after_stop != 0;
    fail += invoke(hle_sceSifFreeIopHeap, base, 0, 0) != 0;
    ps2_audio_ring_reset();
    ps2_log("SDRDRV in ps2xIOP serves SID %08X: BlockTrans plays the IOP ring through "
            "ps2xIOP's SPU2 into the audio ring (%u of %u frames carry the PCM, %u silent), "
            "%llu of %llu SPU2 frames counted audible, BlockTransStatus moves %u bytes "
            "in %u fields and STOP silences it (%u sounding frames after the lead-in): %s",
            SDR_SID, pcm, PS2_AUDIO_TARGET_FRAMES, silent,
            (unsigned long long)played.audible, (unsigned long long)played.frames,
            moved, SDR_FIELDS, after_stop, fail ? "FAILED" : "passed");
    return fail;
}

int ps2_hle_selftest(const char *disc) {
    int fail = 0;
    const u32 send = 0x10000, recv = 0x11000;
    ps2_build_dispatch();
    ps2_sif_hle_init();
    ps2_cdvd_init();
    ps2_cdvd_rpc_register();
    ps2_iop_services_register();
    ps2_pad_init();
    fail += ps2_iop_ram == NULL || ps2_iop_ram != ps2_iopx_ram();
    u32 capacity = invoke(hle_sceSifQueryTotalFreeMemSize, 0, 0, 0);
    fail += capacity != IOPX_HEAP_LIMIT - IOPX_HEAP_BASE;
    fail += invoke(hle_sceSifQueryMaxFreeMemSize, 0, 0, 0) != capacity;
    u32 first = invoke(hle_sceSifAllocIopHeap, 513, 0, 0);
    fail += first < IOPX_HEAP_BASE || first >= IOPX_HEAP_LIMIT;
    fail += ps2_iopx_alloc(PS2_IOPX_ALLOC_ADDR, 256, first) != 0;
    fail += invoke(hle_sceSifFreeIopHeap, first + 256, 0, 0) != (u32)-1;
    fail += invoke(hle_sceSifFreeIopHeap, first, 0, 0) != 0;
    fail += invoke(hle_sceSifFreeIopHeap, first, 0, 0) != (u32)-1;
    fail += ps2_iopx_alloc(PS2_IOPX_ALLOC_ADDR, 256, first) != first;
    fail += ps2_iopx_free(first) != 0;
    for (int i = 0; i < 64; i++) {
        u32 p = invoke(hle_sceSifAllocIopHeap, capacity, 0, 0);
        fail += p != first;
        fail += invoke(hle_sceSifAllocIopHeap, 1, 0, 0) != 0;
        fail += invoke(hle_sceSifFreeIopHeap, p, 0, 0) != 0;
    }
    fail += invoke(hle_sceSifAllocIopHeap, 0xffffffffu, 0, 0) != 0;
    u32 fixed = first + 512;
    fail += invoke(hle_sceSifAllocSysMemory, 2, 256, fixed) != fixed;
    fail += invoke(hle_sceSifAllocSysMemory, 2, 256, fixed) != 0;
    fail += invoke(hle_sceSifAllocSysMemory, 2, 256, fixed + 1) != 0;
    fail += invoke(hle_sceSifAllocSysMemory, 3, 256, 0) != 0;
    fail += invoke(hle_sceSifQueryMaxFreeMemSize, 0, 0, 0) != capacity - 768;
    fail += invoke(hle_sceSifQueryTotalFreeMemSize, 0, 0, 0) != capacity - 256;
    fail += invoke(hle_sceSifAllocSysMemory, 1, 256, 0) == 0;
    ps2_sif_hle_init();
    ps2_cdvd_rpc_register();
    ps2_iop_services_register();
    fail += invoke(hle_scePad2Init, 0, 0, 0) != 1;
    for (int i = 0; i < 16; i++)
        fail += invoke(hle_scePad2CreateSocket, 0, 0, 0) != (u32)i;
    fail += invoke(hle_scePad2CreateSocket, 0, 0, 0) != (u32)-1;
    fail += invoke(hle_scePad2End, 0, 0, 0) != 1;
    fail += invoke(hle_scePad2Init, 0, 0, 0) != 1;
    fail += invoke(hle_scePad2CreateSocket, 0, 0, 0) != 0;
    ps2_w8(recv, 0xff);
    fail += invoke(hle_sceVibGetProfile, 0, recv, 0) != 1;
    fail += ps2_r8(recv) != 3;
    fail += invoke(hle_scePad2DeleteSocket, 0, 0, 0) != 1;
    fail += invoke(hle_scePad2DeleteSocket, 0, 0, 0) != (u32)-1;
    ps2_w8(recv + 5, 0xa5);
    fail += ps2_rpc_call(0x80000001u, 0, 0, 0, recv, 5) != 0;
    fail += ps2_r8(recv + 5) != 0xa5;
    fail += ps2_rpc_call(0x80000593u, 3, 0, 0, recv, 5) != 0;
    fail += ps2_r32(recv) != 0 || ps2_r8(recv + 5) != 0xa5;
    fail += interrupt_handlers_run_with_the_gp_they_were_added_with();
    fail += the_main_thread_can_change_its_own_priority();
    fail += guest_threads_round_like_the_pcsx2_ee();
    fail += libpad_brings_a_dualshock2_to_pressure_mode();
    fail += libpad_read_reports_the_host_pad();
    fail += memtrace_reports_changes_and_stops_at_the_until_value();
    fail += iop_memory_is_addressed_by_iop_physical_address();
    fail += ipu_dma_restart_follows_the_tag_left_in_chcr();
    fail += set_gs_crt_field_mode_shows_half_the_lines();
    fail += field_mode_shows_the_odd_field_half_a_line_lower();
    fail += set_gs_crt_sets_the_field_rate_of_the_video_mode();
    fail += iop_audio_reaches_the_output_ring();
    fail += iop_time_follows_ee_time_and_run_ahead_is_deducted();
    fail += iop_runs_on_its_own_clock_while_the_ee_takes_no_vblank();
    fail += the_games_iop_heap_frees_return_the_memory();
    if (disc) {
        fail += ps2_vfs_open(disc) != 0;
        fail += ps2_rpc_call(0x80000593u, 3, 0, 0, recv, 4) != 0;
        fail += ps2_r32(recv) != 0x14;
        fail += cd_read_returns_the_disc_sectors(disc, SIREN_TBL_LBN, 15);
        fail += cd_read_returns_the_disc_sectors(disc, 16, 1);
        fail += search_reports_the_disc_lsn();
        fail += cd_callback_runs_after_the_read_returns();
        fail += stream_reads_the_disc_in_order_from_start_and_seek(disc);
        fail += cd_read_iopm_lands_in_iop_ram(disc);
        fail += sg2iopm0_answers_its_rpc_from_ps2xiop();
        fail += sdrdrv_plays_the_iop_ring_through_ps2xiop();
    }
    ps2_log("HLE contract regressions: %s (%d failures)", fail ? "FAILED" : "passed", fail);
    return fail != 0;
}
