#include "ps2_runtime.h"
#include "ps2_hle.h"
#include "ps2_iopx.h"
#include <stdio.h>
#include <string.h>

u64 ps2_kernel_vblank_count(void);

#define CD_PADDR    0
#define CD_PID      4
#define CD_TID      8
#define CD_MODE    12
#define CD_COMMAND 16
#define CD_BUFF    20
#define CD_GP      24
#define CD_FUNC    28
#define CD_PARA    32
#define CD_SERVE   36

#define SIF_RPCM_NOWAIT 0x01
#define SIF_RPCM_NOWBDC 0x02

#define SIF_RPCE_GETP   1
#define SIF_RPCE_SENDP  2
#define SIF_RPCE_CSEMA  3

#define MAX_SERVICES 32

typedef struct {
    u32 sid;
    ps2_rpc_fn fn;
    const char *name;
    u64 calls;
} rpc_service;

static rpc_service services[MAX_SERVICES];
static unsigned nservices;

static u64 bind_count, call_count, unknown_calls;

#define MAX_UNKNOWN 64
static u32 unknown_sids[MAX_UNKNOWN];
static unsigned nunknown;

static int seen_unknown(u32 sid) {
    for (unsigned i = 0; i < nunknown; i++)
        if (unknown_sids[i] == sid) return 1;
    if (nunknown < MAX_UNKNOWN) unknown_sids[nunknown++] = sid;
    return 0;
}

#define MAX_IOPX_SIDS 8
#define IOPX_BIND_SLICES 50
#define IOPX_BIND_SLICE_EE_CYCLES (294912000ull / 1000ull)
static struct { u32 sid; u64 calls; } iopx_sids[MAX_IOPX_SIDS];
static unsigned niopx_sids;

static int iopx_call(u32 sid, u32 fno, u32 mode, u32 send, int ssize, u32 recv, int rsize) {
    unsigned i;
    if (!ps2_iopx_serves(sid)) return -1;
    if (ps2_iopx_call(sid, fno, mode, send, ssize > 0 ? (u32)ssize : 0u,
                      recv, rsize > 0 ? (u32)rsize : 0u) != 0)
        return -1;
    for (i = 0; i < niopx_sids && iopx_sids[i].sid != sid; i++) {}
    if (i == niopx_sids && niopx_sids < MAX_IOPX_SIDS) iopx_sids[niopx_sids++].sid = sid;
    if (i < niopx_sids) iopx_sids[i].calls++;
    return 0;
}

int ps2_rpc_call(u32 sid, u32 fno, u32 send, int ssize, u32 recv, int rsize) {
    unsigned i;
    for (i = 0; i < nservices; i++)
        if (services[i].sid == sid)
            return services[i].fn(NULL, fno, send, ssize, recv, rsize);
    return iopx_call(sid, fno, 0, send, ssize, recv, rsize);
}

void ps2_rpc_register(u32 sid, ps2_rpc_fn fn, const char *name) {
    if (nservices >= MAX_SERVICES) {
        ps2_log("rpc: service table full, dropping %08X (%s)", sid, name);
        return;
    }
    services[nservices].sid = sid;
    services[nservices].fn = fn;
    services[nservices].name = name;
    services[nservices].calls = 0;
    nservices++;
}

static rpc_service *find_service(u32 sid) {
    for (unsigned i = 0; i < nservices; i++)
        if (services[i].sid == sid) return &services[i];
    return NULL;
}

void hle_sceSifBindRpc(ps2_ctx *ctx) {
    u32 cd = ps2_arg(ctx, 0);
    u32 sid = ps2_arg(ctx, 1);
    u32 mode = ps2_arg(ctx, 2);
    rpc_service *s = find_service(sid);

    bind_count++;
    for (int slice = 0; !s && !ps2_iopx_serves(sid) && slice < IOPX_BIND_SLICES; slice++)
        ps2_iopx_run(IOPX_BIND_SLICE_EE_CYCLES);
    if (!s && !ps2_iopx_serves(sid) && !seen_unknown(sid))
        ps2_log("rpc: bind to unserviced id %08X -- answering with an empty "
                "server; calls on it will return zero-filled replies", sid);

    ps2_w32(cd + CD_SERVE, sid ? sid : 1u);
    ps2_w32(cd + CD_COMMAND, sid);
    ps2_w32(cd + CD_PADDR, 0);
    ps2_w32(cd + CD_PID, 0);
    ps2_w32(cd + CD_TID, (u32)-1);
    ps2_w32(cd + CD_MODE, mode);
    HRET(0);
}

void hle_sceSifCallRpc(ps2_ctx *ctx) {
    u32 cd     = ps2_arg(ctx, 0);
    u32 fno    = ps2_arg(ctx, 1);
    u32 mode   = ps2_arg(ctx, 2);
    u32 send   = ps2_arg(ctx, 3);
    s32 ssize  = (s32)ps2_arg(ctx, 4);
    u32 recv   = ps2_arg(ctx, 5);
    s32 rsize  = (s32)ps2_arg(ctx, 6);
    u32 endfn  = ps2_arg(ctx, 7);
    u32 para   = ps2_arg(ctx, 8);
    u32 sid    = ps2_r32(cd + CD_COMMAND);
    rpc_service *s = find_service(sid);
    int rc;

    call_count++;
    { static int tr = -1;
      static u32 only_sid;
      if (tr < 0) {
          const char *e = getenv("PS2_TRACE_RPC");
          const char *f = getenv("PS2_TRACE_RPC_SID");
          tr = e ? (int)strtol(e, NULL, 0) : 0;
          only_sid = f ? (u32)strtoul(f, NULL, 16) : 0u;
      }
      if (tr && (!only_sid || sid == only_sid))
          ps2_log("rpc call field=%llu sid=%08X fno=%u mode=%08X endfn=%08X para=%08X "
                  "ssize=%d rsize=%d", (unsigned long long)ps2_kernel_vblank_count(),
                  sid, fno, mode, endfn, para, ssize, rsize);
      if (tr > 1 && send && ssize > 0 && (!only_sid || sid == only_sid)) {
          char line[400];
          int n = 0, w = ssize / 4;
          if (w > 12 && tr < 3) w = 12;
          if (w > 36) w = 36;
          for (int i = 0; i < w && n < (int)sizeof(line) - 10; i++)
              n += snprintf(line + n, sizeof line - (size_t)n, " %08X",
                            ps2_r32(send + (u32)i * 4u));
          line[n] = 0;
          ps2_log("    send@%08X%s", send, line);
      }
    }
    ps2_w32(cd + CD_GP, (u32)ctx->r[28].ud[0]);
    ps2_w32(cd + CD_FUNC, endfn);
    ps2_w32(cd + CD_PARA, para);
    ps2_w32(cd + CD_TID, (u32)-1);
    ps2_w32(cd + CD_MODE, mode);
    ps2_w32(cd + CD_PADDR, 0);

    if (s) {
        s->calls++;
        rc = s->fn(ctx, fno, send, ssize, recv, rsize);
    } else if (iopx_call(sid, fno, mode, send, ssize, recv, rsize) == 0) {
        rc = 0;
    } else {
        unknown_calls++;
        if (!seen_unknown(sid))
            ps2_log("rpc: call on unserviced id %08X fno=%u ssize=%d rsize=%d",
                    sid, fno, ssize, rsize);
        if (recv && rsize > 0)
            for (s32 i = 0; i < rsize; i++) ps2_w8(recv + (u32)i, 0);
        rc = 0;
    }

    if ((mode & SIF_RPCM_NOWAIT) && endfn) {
        ps2_ctx sub = *ctx;
        sub.r[4].ud[0] = para;
        ps2_dispatch(&sub, endfn);
    }
    HRET(rc);
}

void hle_sceSifCheckStatRpc(ps2_ctx *ctx) {
    HRET(0);
}

void hle_sceSifInitRpc(ps2_ctx *ctx) {
    static int done;
    if (!done) { ps2_log("rpc: sceSifInitRpc -- native RPC layer active"); done = 1; }
    HRET(0);
}

void hle_sceSifExitRpc(ps2_ctx *ctx) { HRET(0); }

void hle_sceSifSetRpcQueue(ps2_ctx *ctx) {
    u32 q = ps2_arg(ctx, 0);
    ps2_w32(q + 0, (u32)ps2_arg(ctx, 1));
    ps2_w32(q + 4, 0);
    ps2_w32(q + 8, 0);
    ps2_w32(q + 12, 0);
    ps2_w32(q + 16, 0);
    ps2_w32(q + 20, 0);
    HRET(0);
}

void hle_sceSifGetOtherData(ps2_ctx *ctx) {
    u32 rd   = ps2_arg(ctx, 0);
    u32 src  = ps2_arg(ctx, 1);
    u32 dest = ps2_arg(ctx, 2);
    s32 size = (s32)ps2_arg(ctx, 3);
    u8 chunk[256];
    for (s32 done = 0; done < size; ) {
        u32 n = (u32)(size - done) < sizeof chunk ? (u32)(size - done) : (u32)sizeof chunk;
        if (ps2_iopx_read(src + (u32)done, chunk, n) != 0) memset(chunk, 0, n);
        ps2_put_mem(dest + (u32)done, chunk, n);
        done += (s32)n;
    }
    ps2_w32(rd + CD_PADDR, 0);
    ps2_w32(rd + CD_TID, (u32)-1);
    HRET(0);
}

void hle_sceSifResetIop(ps2_ctx *ctx)   { HRET(1); }
void hle_sceSifSyncIop(ps2_ctx *ctx)    { HRET(1); }
void hle_sceSifIsAliveIop(ps2_ctx *ctx) { HRET(1); }
void hle_sceSifRebootIop(ps2_ctx *ctx)  { HRET(1); }
void hle_sceSifInitCmd(ps2_ctx *ctx)    { HRET(0); }
void hle_sceSifExitCmd(ps2_ctx *ctx)    { HRET(0); }
void hle_sceSifInitIopHeap(ps2_ctx *ctx){ HRET(0); }

void hle_sceSifAllocIopHeap(ps2_ctx *ctx) {
    HRET(ps2_iopx_alloc(PS2_IOPX_ALLOC_FIRST, ps2_arg(ctx, 0), 0));
}
void hle_sceSifFreeIopHeap(ps2_ctx *ctx) { HRET(ps2_iopx_free(ps2_arg(ctx, 0))); }
void hle_sceSifAllocSysMemory(ps2_ctx *ctx) {
    HRET(ps2_iopx_alloc(ps2_arg(ctx, 0), ps2_arg(ctx, 1), ps2_arg(ctx, 2)));
}
void hle_sceSifFreeSysMemory(ps2_ctx *ctx) { HRET(ps2_iopx_free(ps2_arg(ctx, 0))); }
void hle_sceSifQueryMemSize(ps2_ctx *ctx) { HRET(PS2_IOP_RAM_SIZE); }
void hle_sceSifQueryMaxFreeMemSize(ps2_ctx *ctx) { HRET(ps2_iopx_max_free()); }
void hle_sceSifQueryTotalFreeMemSize(ps2_ctx *ctx) { HRET(ps2_iopx_total_free()); }

static int next_module_id = 3;

static void load_module_common(ps2_ctx *ctx, const char *what, u32 name_addr) {
    char name[128];
    int id;
    if (name_addr) {
        ps2_get_str(name_addr, name, sizeof(name));
        if (ps2_iopx_wants(name)) {
            id = ps2_iopx_load(name);
            ps2_log("iop: %s '%s' -> id %d (IRX on ps2xIOP)", what, name, id);
            HRET(id);
            return;
        }
        id = next_module_id++;
        ps2_log("iop: %s '%s' -> id %d (serviced natively)", what, name, id);
    } else {
        id = next_module_id++;
        ps2_log("iop: %s <buffer> -> id %d (serviced natively)", what, id);
    }
    HRET(id);
}

void hle_sceSifLoadModule(ps2_ctx *ctx) {
    load_module_common(ctx, "LoadModule", ps2_arg(ctx, 0));
}
void hle_sceSifLoadStartModule(ps2_ctx *ctx) {
    load_module_common(ctx, "LoadStartModule", ps2_arg(ctx, 0));
}
void hle_sceSifLoadModuleBuffer(ps2_ctx *ctx) {
    load_module_common(ctx, "LoadModuleBuffer", 0);
}
void hle_sceSifLoadStartModuleBuffer(ps2_ctx *ctx) {
    load_module_common(ctx, "LoadStartModuleBuffer", 0);
}
void hle_sceSifLoadElf(ps2_ctx *ctx)      { HRET(0); }
void hle_sceSifLoadElfPart(ps2_ctx *ctx)  { HRET(0); }
void hle_sceSifStopModule(ps2_ctx *ctx)   { HRET(0); }
void hle_sceSifUnloadModule(ps2_ctx *ctx) { HRET(0); }
void hle_sceSifSearchModuleByName(ps2_ctx *ctx)    { HRET(-1); }
void hle_sceSifSearchModuleByAddress(ps2_ctx *ctx) { HRET(-1); }
void hle_sceSifLoadFileReset(ps2_ctx *ctx) { HRET(0); }

void hle_sceSifWriteBackDCache(ps2_ctx *ctx) { HRET(0); }

void hle_sceDeci2Poll(ps2_ctx *ctx)    { HRET(0); }
void hle_sceDeci2Open(ps2_ctx *ctx)    { HRET(-1); }
void hle_sceDeci2Close(ps2_ctx *ctx)   { HRET(0); }
void hle_sceDeci2ReqSend(ps2_ctx *ctx) { HRET(0); }
void hle_sceDeci2ExRecv(ps2_ctx *ctx)  { HRET(0); }
void hle_sceDeci2ExSend(ps2_ctx *ctx)  { HRET(0); }
void hle_sceDeci2ExReqSend(ps2_ctx *ctx) { HRET(0); }

void ps2_sif_hle_init(void) {
    nservices = 0;
    nunknown = 0;
    bind_count = call_count = unknown_calls = 0;
    niopx_sids = 0;
    memset(iopx_sids, 0, sizeof iopx_sids);
    ps2_iopx_reset();
    next_module_id = 3;
}

void ps2_sif_hle_report(void) {
    ps2_log("rpc: %llu binds, %llu calls (%llu on unserviced ids)",
            (unsigned long long)bind_count, (unsigned long long)call_count,
            (unsigned long long)unknown_calls);
    for (unsigned i = 0; i < nservices; i++)
        if (services[i].calls)
            ps2_log("   %08X %-12s %llu calls", services[i].sid,
                    services[i].name, (unsigned long long)services[i].calls);
    for (unsigned i = 0; i < niopx_sids; i++)
        ps2_log("   %08X %-12s %llu calls", iopx_sids[i].sid, "ps2xIOP",
                (unsigned long long)iopx_sids[i].calls);
    for (unsigned i = 0; i < nunknown; i++)
        if (!ps2_iopx_serves(unknown_sids[i]))
            ps2_log("   %08X <no service>", unknown_sids[i]);
    ps2_iopx_report();
}

void hle_kputs(ps2_ctx *ctx) {
    char line[512];
    size_t n;
    ps2_get_str(ps2_arg(ctx, 0), line, sizeof(line));
    n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    if (n) ps2_log("guest: %s", line);
    HRET(0);
}
