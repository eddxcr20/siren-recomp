#include "ps2_runtime.h"
#include "ps2_game.h"
#include "ps2_iopx.h"
#include "ps2_vk_texstore.h"
#include "ps2_settings.h"
#include "ps2_hle.h"
#include "ps2_statecap.h"
#include "ps2_capture.h"
#include "ps2_vk.h"
#include "ps2_gfxq.h"
#include "ps2_vfs.h"
#include "ps2_subs.h"
#include "ps2_ui.h"
#include "ps2_i18n.h"
#include "ps2_launcher_media.h"
#include "ps2_vk_handoff.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#ifdef _WIN32
#include <windows.h>
#endif

void ps2_build_dispatch(void);
void ps2_gs_init(void);
void ps2_vu1_init(void);
void ps2_sif_init(void);
void ps2_kernel_init(void);
void ps2_kernel_vblank(ps2_ctx *ctx);
u64  ps2_kernel_vblank_count(void);
void ps2_kernel_report(void);
void ps2_gs_display_report(void);
void ps2_gs_stats(u64 *prims, u64 *pixels, u64 *regs);
void ps2_gs_trx_stats(u64 *transfers, u64 *pixels);
void ps2_gs_trx_census_report(void);
void ps2_gs_tex_census_report(void);
void ps2_gs_texovl_report(void);
void ps2_gs_fill_report(void);
void ps2_gs_draw_census_report(void);
void ps2_gs_rt_report(void);
void ps2_gs_reg_hist_report(void);
void ps2_gif_tag_report(void);
void ps2_vu_stats(u32 *unknown_lower_ops);
void ps2_vu_counters(u64 *mpg, u64 *mscal, u64 *xgkick, u64 *unpack);
void ps2_vu_lower_hist_report(void);
void ps2_vu_micro_report(void);
void ps2_gs_tex_cache_report(void);
void ps2_gif_kick_report(void);
void ps2_vu_branch_report(void);
int  ps2_vif_selftest(void);
int  ps2_gs_selftest(void);
int  ps2_vu_selftest(void);
int  ps2_vu_bench(const char *path, u32 reps);
void ps2_vu_dump(void);
void ps2_vif_hist_report(void);
const u8 *ps2_gs_framebuffer(u32 *w, u32 *h, u32 *stride);

static const char *image_path = "ps2_image.bin";

static int load_image(const char *dir) {
    char path[1024];
    FILE *fp;
    long n;
    u8 *dst;
    snprintf(path, sizeof(path), "%s%s%s", dir ? dir : "",
             (dir && *dir) ? "/" : "", image_path);
    fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "cannot open memory image '%s'\n", path);
        return -1;
    }
    fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if ((u32)n != ps2_game_code->image_size)
        ps2_log("warning: image is %ld bytes, generator recorded %u",
                n, ps2_game_code->image_size);
    dst = ps2_ram + (ps2_game_code->image_base & (PS2_RAM_SIZE - 1u));
    if (fread(dst, 1, (size_t)n, fp) != (size_t)n) {
        fclose(fp);
        fprintf(stderr, "short read on memory image\n");
        return -1;
    }
    fclose(fp);
    ps2_log("image: %ld bytes loaded at %08X", n, ps2_game_code->image_base);
    return 0;
}

static int start_game_code(void) {
    if (ps2_game_load() != 0) {
        fprintf(stderr, "the game is not prepared in '%s': open the launcher, or run ./compilar.sh\n",
                ps2_game_dir());
        return -1;
    }
    ps2_build_dispatch();
    return load_image(ps2_game_dir());
}

static void dump_framebuffer(const char *path) {
    u32 w, h, stride;
    const u8 *fb = ps2_gs_framebuffer(&w, &h, &stride);
    FILE *fp;
    if (!fb) return;
    fp = fopen(path, "wb");
    if (!fp) return;
    fprintf(fp, "P6\n%u %u\n255\n", w, h);
    for (u32 y = 0; y < h; y++) {
        const u8 *row = fb + (size_t)y * stride;
        for (u32 x = 0; x < w; x++) {
            fputc(row[x * 4 + 0], fp);
            fputc(row[x * 4 + 1], fp);
            fputc(row[x * 4 + 2], fp);
        }
    }
    fclose(fp);
    ps2_log("framebuffer written to %s (%ux%u)", path, w, h);
}

static volatile unsigned watchdog_seconds = 10;
static volatile int watchdog_armed = 1;

static void *watchdog_main(void *arg) {
    unsigned quiet = 0;
    u64 last = 0;
    (void)arg;
    if (watchdog_seconds == 0) return NULL;
    while (watchdog_armed) {
        u64 now;
        sleep(1);
        now = ps2_kernel_vblank_count();
        if (now != last) { last = now; quiet = 0; continue; }
        if (++quiet < watchdog_seconds) continue;
        if (!watchdog_armed) return NULL;
        ps2_log("");
        ps2_log("==== WATCHDOG: the guest delivered no field for %u seconds "
                "(%llu so far) ====", quiet, (unsigned long long)now);
        ps2_dump_trace("watchdog");
        ps2_kernel_report();
        exit(2);
    }
    return NULL;
}

static unsigned max_vblanks;
static int video_active;

void ps2_audio_start(void);
void ps2_audio_stop(void);
void ps2_audio_report(void);
void ps2_finish(const char *why) {
    static volatile int finishing;
    u64 prims, pixels, regs, vf, vd, vv, vt;
    if (__atomic_test_and_set(&finishing, __ATOMIC_SEQ_CST)) {
        for (;;) sleep(1);
    }
    u32 vu_unknown;
    watchdog_armed = 0;
    ps2_iopx_clock_stop();
    ps2_gfxq_drain();
    ps2_gs_stats(&prims, &pixels, &regs);
    ps2_vu_stats(&vu_unknown);
    ps2_vk_stats(&vf, &vd, &vv, &vt);
    ps2_log("---- run summary (%s) ----", why);
    ps2_log("GS register writes  : %llu", (unsigned long long)regs);
    ps2_log("GS primitives drawn : %llu", (unsigned long long)prims);
    ps2_log("GS pixels written   : %llu", (unsigned long long)pixels);
    {
        u64 ntrx, ntrxpix;
        ps2_gs_trx_stats(&ntrx, &ntrxpix);
        ps2_log("GS host->local xfers: %llu (%llu pixels)",
                (unsigned long long)ntrx, (unsigned long long)ntrxpix);
        ps2_gs_tex_cache_report();
        ps2_gs_reg_hist_report();
        ps2_gif_tag_report();
        if (ps2_verbose || getenv("PS2_CENSUS")) {
            ps2_gs_trx_census_report();
            ps2_gs_tex_census_report();
            ps2_gs_texovl_report();
            ps2_gs_fill_report();
            ps2_gs_draw_census_report();
        }
        ps2_gs_rt_report();
    }
    ps2_log("VU lower opcodes unimplemented: %u", vu_unknown);
    {
        u64 mpg, mscal, xgk, unp;
        ps2_vu_counters(&mpg, &mscal, &xgk, &unp);
        ps2_log("VU microprogram uploads/starts/xgkicks: %llu / %llu / %llu",
                (unsigned long long)mpg, (unsigned long long)mscal,
                (unsigned long long)xgk);
        ps2_vif_hist_report();
        ps2_vu_micro_report();
        ps2_gif_kick_report();
        ps2_vu_branch_report();
    }
    ps2_gfxq_report();
    ps2_sif_hle_report();
    ps2_cdvd_report();
    ps2_audio_report();
    ps2_pad_report();
    ps2_pad_io_report();
    ps2_ipu_report();
    ps2_video_report();
    ps2_unknown_report();
    ps2_kernel_report();
    ps2_gs_display_report();
    {
#ifdef _WIN32
        FILETIME c, e, k, u;
        if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) {
            u64 kt = ((u64)k.dwHighDateTime << 32) | k.dwLowDateTime;
            u64 ut = ((u64)u.dwHighDateTime << 32) | u.dwLowDateTime;
            double cpu = (double)(kt + ut) / 1e7;
            double wall = ps2_wall_seconds();
            ps2_log("cpu: %.1f s of CPU over %.1f s wall = %.2f cores busy "
                    "(the guest spin-waits, so this is not headroom)",
                    cpu, wall, wall > 0.0 ? cpu / wall : 0.0);
        }
#endif
    }
    ps2_phase_report(ps2_kernel_vblank_count());
    ps2_sampler_report(24);
    ps2_host_prof_report();
    ps2_prof_report(30);
    ps2_dump_trace("run summary");
    if (video_active) {
        ps2_video_shutdown();
        ps2_vk_screenshot("ps2_frame.ppm");
    } else {
        dump_framebuffer("ps2_framebuffer.ppm");
    }
    ps2_cap_report();
    ps2_state_dump_if_armed();
    fflush(stdout);
    _exit(0);
}

unsigned ps2_vblank_budget(void) { return max_vblanks; }

volatile int ps2_capture_request;
static u64 capture_n;

void ps2_capture_report(const char *why) {
    u64 prims, pixels, regs, mpg, mscal, xgk, unp;
    u32 vu_unknown;
    capture_n++;
    ps2_log("");
    ps2_log("======== CAPTURE %llu (%s) ========",
            (unsigned long long)capture_n, why ? why : "?");
    ps2_gs_stats(&prims, &pixels, &regs);
    ps2_log("GS register writes  : %llu", (unsigned long long)regs);
    ps2_log("GS primitives drawn : %llu", (unsigned long long)prims);
    {
        u64 ntrx, ntrxpix;
        ps2_gs_trx_stats(&ntrx, &ntrxpix);
        ps2_log("GS host->local xfers: %llu (%llu pixels)",
                (unsigned long long)ntrx, (unsigned long long)ntrxpix);
    }
    ps2_gs_reg_hist_report();
    ps2_gif_tag_report();
    ps2_gs_trx_census_report();
    ps2_gs_tex_census_report();
    ps2_gs_texovl_report();
    ps2_gs_fill_report();
    ps2_gs_draw_census_report();
    ps2_gs_rt_report();
    ps2_vu_stats(&vu_unknown);
    ps2_vu_counters(&mpg, &mscal, &xgk, &unp);
    ps2_log("VU microprogram uploads/starts/xgkicks/unpacks: "
            "%llu / %llu / %llu / %llu",
            (unsigned long long)mpg, (unsigned long long)mscal,
            (unsigned long long)xgk, (unsigned long long)unp);
    ps2_log("VU lower opcodes unimplemented: %u", vu_unknown);
    ps2_vu_micro_report();
    ps2_vu_dump();
    ps2_vu_lower_hist_report();
    ps2_vif_hist_report();
    ps2_video_report();
    ps2_unknown_report();
    ps2_dump_trace("capture");
    {
        char nm[64];
        snprintf(nm, sizeof nm, "capture_%llu.ppm",
                 (unsigned long long)capture_n);
        if (video_active) ps2_vk_screenshot(nm);
        else dump_framebuffer(nm);
    }
    ps2_log("======== END CAPTURE %llu ========",
            (unsigned long long)capture_n);
    ps2_log("");
    printf("[F9] capture %llu written (capture_%llu.ppm); "
           "keep playing or press Esc\n",
           (unsigned long long)capture_n, (unsigned long long)capture_n);
    fflush(stdout);
    fflush(stderr);
}

#ifdef _WIN32
static LONG WINAPI ps2_crash_filter(EXCEPTION_POINTERS *ep) {
    unsigned long code = ep && ep->ExceptionRecord
                       ? (unsigned long)ep->ExceptionRecord->ExceptionCode : 0;
    void *at = ep && ep->ExceptionRecord
             ? ep->ExceptionRecord->ExceptionAddress : NULL;
    {
        HMODULE base = GetModuleHandleA(NULL);
        ps2_log("crash: exception %08lX at %p  (image %p, rva %08llX)",
                code, at, (void *)base,
                (unsigned long long)((char *)at - (char *)base));
    }
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        ps2_log("crash: %s address %p",
                ep->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
                (void *)ep->ExceptionRecord->ExceptionInformation[1]);
    {
        void *fr[32];
        USHORT n = RtlCaptureStackBackTrace(0, 32, fr, NULL);
        HMODULE self = GetModuleHandleA(NULL);
        USHORT i;
        for (i = 0; i < n; i++) {
            HMODULE m = NULL;
            char nm[MAX_PATH];
            const char *base = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                   | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)fr[i], &m)
                && GetModuleFileNameA(m, nm, sizeof nm)) {
                const char *sl = strrchr(nm, '\\');
                base = sl ? sl + 1 : nm;
            }
            ps2_log("crash:   frame %2u  %p  %s+%08llX%s", i, fr[i], base,
                    (unsigned long long)((char *)fr[i] - (char *)m),
                    m == self ? "   <-- ours" : "");
        }
    }
    ps2_dump_trace("crash");
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

static int open_disc(int required) {
    const ps2_settings *c = &ps2_cfg;
    int japanese = c->voices == PS2_VOICES_JAPANESE;
    if (japanese && !required
        && !ps2_vfs_overlay_matches(ps2_settings_overlay_path(), c->es_disc, c->jp_disc)) {
        ps2_log("warning: the Japanese voices are not ready for these discs (no matching "
                "overlay at '%s'); playing with the Spanish voices", ps2_settings_overlay_path());
        japanese = 0;
    }
    if (japanese) ps2_vfs_set_overlay(ps2_settings_overlay_path(), c->jp_disc);
    if (!c->es_disc[0]) {
        ps2_log("warning: no disc given; CDVD requests will fail");
        return 0;
    }
    if (ps2_vfs_open(c->es_disc) == 0) return 0;
    if (japanese) {
        ps2_log("error: the disc and the undub overlay could not be opened");
        return -1;
    }
    ps2_log("warning: no disc at '%s'; CDVD requests will fail", c->es_disc);
    return 0;
}

static int relaunch_without_launcher(int argc, char **argv) {
    const int cpu = ps2_cfg.renderer == PS2_RENDER_CPU;
    char **nargv = (char **)calloc((size_t)argc + 4u, sizeof *nargv);
    DIR *d;
    int n = 0;
    if (!nargv) return 1;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--renderer") && i + 1 < argc) { i++; continue; }
        nargv[n++] = argv[i];
    }
    nargv[n++] = (char *)"--renderer";
    nargv[n++] = (char *)(cpu ? "cpu" : "gpu");
    nargv[n++] = (char *)"--no-launcher";
    nargv[n] = NULL;
    d = opendir("/proc/self/fd");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            int fd = atoi(e->d_name);
            if (fd > 2) fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
        closedir(d);
    }
    fflush(NULL);
    execv("/proc/self/exe", nargv);
    ps2_log("launcher: could not start again (%s); open the game again to draw on the %s",
            strerror(errno), cpu ? "processor" : "GPU");
    free(nargv);
    return 1;
}

static int dump_disc_sectors(const char *spec) {
    unsigned long lba, count;
    char *end;
    const char *path;
    FILE *fp;
    u8 *buf;
    int ok;
    lba = strtoul(spec, &end, 0);
    if (*end != ':') goto bad;
    count = strtoul(end + 1, &end, 0);
    if (*end != ':' || !count) goto bad;
    path = end + 1;
    if (!ps2_vfs_ready()) {
        fprintf(stderr, "--read-sectors: no disc\n");
        return 1;
    }
    buf = (u8 *)malloc(PS2_VFS_SECTOR);
    fp = fopen(path, "wb");
    ok = buf && fp;
    for (unsigned long k = 0; ok && k < count; k++)
        ok = ps2_vfs_read_sectors((u32)(lba + k), 1, buf) == 1
             && fwrite(buf, 1, PS2_VFS_SECTOR, fp) == PS2_VFS_SECTOR;
    if (fp) fclose(fp);
    free(buf);
    if (!ok) {
        fprintf(stderr, "--read-sectors: could not write %s\n", path);
        return 1;
    }
    ps2_log("read-sectors: %lu sector(s) from %lu to %s", count, lba, path);
    return 0;
bad:
    fprintf(stderr, "bad --read-sectors '%s' (LBA:COUNT:FILE)\n", spec);
    return 1;
}

int main(int argc, char **argv) {
    ps2_settings_defaults(&ps2_cfg);
    const char *disc = NULL;
    const char *undub = NULL, *jp_disc = NULL, *read_sectors = NULL, *subs = NULL;
    const char *renderer = NULL;
    int want_video = 1, want_profile = 0, want_vif_test = 0, want_vu_test = 0;
    const char *vu_bench = NULL;
    u32 vu_bench_reps = 5;
    int want_gs_test = 0, want_hle_test = 0, want_vk_test = 0;
    int want_autoplay = 0, want_deint = 1;
    int want_hidden = 0, want_launcher = 1;
    const char *cap_path = NULL;
    int cap_frames = -1, cap_level = -1;
    long cap_at = -1;
    const char *ipu_test_file = NULL;
    int ipu_test_frames = 0;
    unsigned frames = 0, max_frames = 0;
    double budget = 10.0;
    clock_t t0;
#ifdef _WIN32
    SetUnhandledExceptionFilter(ps2_crash_filter);
#endif

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) ps2_game_set_dir(argv[++i]);
        else if (!strcmp(argv[i], "--dump-state") && i + 1 < argc)
            ps2_state_dump_arm(argv[++i]);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            max_frames = (unsigned)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
            budget = strtod(argv[++i], NULL);
        else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc)
            watchdog_seconds = (unsigned)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--disc") && i + 1 < argc) disc = argv[++i];
        else if (!strcmp(argv[i], "--undub") && i + 1 < argc) undub = argv[++i];
        else if (!strcmp(argv[i], "--jp-disc") && i + 1 < argc) jp_disc = argv[++i];
        else if (!strcmp(argv[i], "--subs") && i + 1 < argc) subs = argv[++i];
        else if (!strcmp(argv[i], "--renderer") && i + 1 < argc) renderer = argv[++i];
        else if (!strcmp(argv[i], "--subs-test")) return ps2_subs_selftest() ? 1 : 0;
        else if (!strcmp(argv[i], "--i18n-test")) return ps2_i18n_selftest();
        else if (!strcmp(argv[i], "--input-test")) return ps2_input_selftest();
        else if (!strcmp(argv[i], "--read-sectors") && i + 1 < argc)
            read_sectors = argv[++i];
        else if (!strcmp(argv[i], "--novideo")) want_video = 0;
        else if (!strcmp(argv[i], "--hidden")) want_hidden = 1;
        else if (!strcmp(argv[i], "--no-launcher")) want_launcher = 0;
        else if (!strcmp(argv[i], "--gs-test")) want_gs_test = 1;
        else if (!strcmp(argv[i], "--gs-bench")) want_gs_test = 2;
        else if (!strcmp(argv[i], "--hle-test")) want_hle_test = 1;
        else if (!strcmp(argv[i], "--vif-test")) want_vif_test = 1;
        else if (!strcmp(argv[i], "--vu-test")) want_vu_test = 1;
        else if (!strcmp(argv[i], "--vu-bench") && i + 1 < argc)
            vu_bench = argv[++i];
        else if (!strcmp(argv[i], "--vu-bench-reps") && i + 1 < argc)
            vu_bench_reps = (u32)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--vk-test")) want_vk_test = 1;
        else if (!strcmp(argv[i], "--ipu-test") && i + 1 < argc)
            ipu_test_file = argv[++i];
        else if (!strcmp(argv[i], "--ipu-frames") && i + 1 < argc)
            ipu_test_frames = (int)strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--capture") && i + 1 < argc)
            cap_path = argv[++i];
        else if (!strcmp(argv[i], "--capture-frames") && i + 1 < argc)
            cap_frames = (int)strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--capture-seconds") && i + 1 < argc)
            cap_frames = (int)(strtod(argv[++i], NULL) * 59.94);
        else if (!strcmp(argv[i], "--capture-level") && i + 1 < argc) {
            const char *a = argv[++i];
            cap_level = !strcmp(a, "gs") ? PS2_CAP_LEVEL_GS
                                         : PS2_CAP_LEVEL_DMA;
        }
        else if (!strcmp(argv[i], "--capture-at") && i + 1 < argc)
            cap_at = strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--autoplay")) want_autoplay = 1;
        else if (!strcmp(argv[i], "--no-deinterlace")) want_deint = 0;
        else if (!strcmp(argv[i], "--verbose")) ps2_verbose = 1;
        else if (!strcmp(argv[i], "--profile")) want_profile = 1;
        else if (!strcmp(argv[i], "--trace-depth") && i + 1 < argc)
            ps2_trace_show = (unsigned)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--vblanks") && i + 1 < argc)
            max_vblanks = (unsigned)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--trace-mem") && i + 1 < argc) {
            if (ps2_memtrace_watch(argv[++i])) {
                fprintf(stderr, "bad --trace-mem '%s' (ADDR[:1|2|4])\n", argv[i]);
                return 1;
            }
        }
        else if (!strcmp(argv[i], "--until") && i + 1 < argc) {
            if (ps2_memtrace_until(argv[++i])) {
                fprintf(stderr, "bad --until '%s' (ADDR=VALUE)\n", argv[i]);
                return 1;
            }
        }
        else if (!strcmp(argv[i], "--help")) {
            printf("usage: %s [--data DIR] [--disc ISO-or-DIR]\n"
                   "          [--undub OVERLAY --jp-disc ISO] [--subs FILE]\n"
                   "          [--renderer gpu|cpu]\n"
                   "          [--read-sectors LBA:COUNT:FILE]\n"
                   "          [--vblanks N] [--watchdog N] [--seconds S]\n"
                   "          [--novideo] [--hidden] [--no-launcher] [--verbose] [--profile]\n"
                   "          [--autoplay] [--gs-test] [--hle-test] [--vk-test]\n"
                   "          [--ipu-test FILE.ipu [--ipu-frames N]]\n"
                   "          [--vu-test] [--vu-bench CAPTURE [--vu-bench-reps N]]\n"
                   "          [--no-deinterlace]\n"
                   "          [--capture FILE] [--capture-seconds S |"
                   " --capture-frames N]\n"
                   "          [--capture-level dma|gs] [--capture-at FIELD]\n"
                   "          [--trace-mem ADDR[:1|2|4]]... [--until ADDR=VALUE]\n"
                   "  --undub       play with the Japanese voices: an overlay from\n"
                   "                tools/overlay.py build, read with the Japanese\n"
                   "                disc given by --jp-disc\n"
                   "  --subs        draw the subtitles of FILE instead of the\n"
                   "                repository's subs/es.tsv; --subs-test checks\n"
                   "                the timing and exits\n"
                   "  --renderer    draw on the GPU or on the processor (Vulkan through\n"
                   "                Mesa's lavapipe); saved as [graphics] renderer\n"
                   "  --no-launcher start the game at once; the settings screen before\n"
                   "                it is also skipped with --hidden, --vblanks and a\n"
                   "                PS2_PAD_SCRIPT or PS2_PAD_PLAY run\n"
                   "  --i18n-test   check that every language has every text of the\n"
                   "                launcher and the F4 menu, and exit\n"
                   "  --input-test  check how keys, sticks and the mouse become the\n"
                   "                game's sticks, and exit\n"
                   "  --read-sectors  write sectors of the disc as the game sees\n"
                   "                it (overlay included) to FILE and exit\n"
                   "  --capture     where F6 writes; default out/capture.gscap\n"
                   "  --capture-*   length, level and an automatic start.\n"
                   "                level dma (default) replays the whole\n"
                   "                graphics machine, gs only the renderer.\n"
                   "  --vblanks 0   run until the window is closed (default)\n"
                   "  --watchdog N  give up if no field is delivered for N seconds\n"
                   "                (0 never gives up)\n"
                   "  --trace-mem   log each VBlank where the guest value changes\n"
                   "  --until       finish (and --dump-state) once the u32 at ADDR\n"
                   "                equals VALUE\n",
                   argv[0]);
            return 0;
        }
    }

    {   const char *w = getenv("PS2_WATCH_MEM");
#if !PS2_DIAG
        if (w)
            ps2_log("PS2_WATCH_MEM: the guest-store watch is not in this "
                    "build.  It is a test on every guest store and costs "
                    "16-18%% of the generated code, so it is a build option "
                    "now: cmake -B build -DPS2_DIAG=ON");
        w = NULL;
#endif
        if (w) {
            const char *colon = strchr(w, ':');
            ps2_watch_addr = (u32)strtoul(w, NULL, 0) & ~3u;
            ps2_watch_last = colon ? ((u32)strtoul(colon + 1, NULL, 0) & ~3u)
                                   : ps2_watch_addr;
            if (ps2_watch_last < ps2_watch_addr)
                ps2_watch_last = ps2_watch_addr;
            if (ps2_watch_last == ps2_watch_addr)
                ps2_log("watch: reporting every store to %08X",
                        ps2_watch_addr);
            else
                ps2_log("watch: reporting every store to %08X..%08X",
                        ps2_watch_addr, ps2_watch_last);
        } }
    if (ps2_game_ready()) ps2_game_load();
    if (want_profile) {
#if PS2_DIAG
        ps2_prof_enable(0x00100000u, 0x00300000u);
#else
        ps2_log("--profile: the entry histogram is not in this build.  It is a "
                "test on every recompiled function call and costs 5-11%% of the "
                "generated code, so it is a build option now: "
                "cmake -B build -DPS2_DIAG=ON");
#endif
    }
    if (ipu_test_file) {
        ps2_ipu_init();
        return ps2_ipu_selftest(ipu_test_file, ipu_test_frames);
    }
    {
        const char *census = getenv("PS2_CENSUS");
        ps2_diag_armed = (census && atoi(census) != 0) || ps2_verbose ||
            getenv("PS2_DUMP_TEX") || getenv("PS2_TEX_DETAIL") ||
            getenv("PS2_TRACE_VU") || getenv("PS2_VU_WATCH") ||
            getenv("PS2_VU_PROFILE");
        ps2_log("diag: per-primitive censuses %s (PS2_CENSUS=1 enables; captures can arm temporarily)",
                ps2_diag_armed ? "enabled" : "disabled");
    }
    ps2_phase_init();
    ps2_sampler_start();
    ps2_host_prof_attach("ee");
    ps2_wall_seconds();
    ps2_mem_init();
    ps2_statecap_init(ps2_ram, PS2_RAM_SIZE);
    ps2_gs_init();
    ps2_vu1_init();
    if (want_gs_test == 2) {
        extern int ps2_gs_bench(void);
        extern int ps2_vif_bench(void);
        return ps2_gs_bench() | ps2_vif_bench();
    }
    if (want_gs_test) return ps2_gs_selftest();
    if (want_hle_test) {
        extern int ps2_hle_selftest(const char *disc);
        return ps2_hle_selftest(disc);
    }
    if (want_vif_test) return ps2_vif_selftest();
    if (want_vu_test) return ps2_vu_selftest();
    if (vu_bench) return ps2_vu_bench(vu_bench, vu_bench_reps);
    if (want_vk_test)
        return ps2_vk_handoff_selftest() | ps2_vk_texstore_selftest()
             | ps2_video_device_selftest();
    ps2_ipu_init();
    ps2_sif_init();
    ps2_sif_hle_init();
    ps2_cdvd_init();
    ps2_cdvd_rpc_register();
    ps2_iop_services_register();
    ps2_pad_init();
    ps2_gs_deinterlace(!want_deint);
    if (cap_path || cap_frames >= 0 || cap_level >= 0 || cap_at >= 0) {
        ps2_mkdir_p("out");
        ps2_cap_configure(cap_path, cap_frames, cap_level);
        if (cap_at >= 0) ps2_cap_arm_at((u32)cap_at);
        ps2_gfxq_forbid("a capture is configured");
    }
    ps2_gfxq_init();
    ps2_mkdir_p("out");
    if ((undub || jp_disc) && (!undub || !jp_disc)) {
        fprintf(stderr, "--undub and --jp-disc go together\n");
        return 1;
    }
    ps2_settings_load();
    ps2_lang_use(ps2_lang_find(ps2_cfg.language));
    if (disc) ps2_settings_set_path(ps2_cfg.es_disc, disc);
    if (jp_disc) ps2_settings_set_path(ps2_cfg.jp_disc, jp_disc);
    if (undub) {
        ps2_settings_set_path(ps2_cfg.overlay, undub);
        ps2_cfg.voices = PS2_VOICES_JAPANESE;
    }
    if (subs) ps2_settings_set_path(ps2_cfg.subs_file, subs);
    if (renderer) {
        if (!strcmp(renderer, "cpu")) ps2_cfg.renderer = PS2_RENDER_CPU;
        else if (!strcmp(renderer, "gpu")) ps2_cfg.renderer = PS2_RENDER_GPU;
        else {
            fprintf(stderr, "--renderer takes gpu or cpu\n");
            return 1;
        }
    }
    if (ps2_subs_load(ps2_settings_subs_path()) != 0) {
        if (subs) return 1;
        ps2_log("warning: running without subtitles");
    }
    ps2_video_hidden(want_hidden);
    want_launcher = want_launcher && want_video && !want_hidden && !max_vblanks && !read_sectors
                 && !getenv("PS2_PAD_SCRIPT") && !getenv("PS2_PAD_PLAY");
    if (!want_launcher) {
        if (start_game_code() != 0) return 1;
        if (open_disc(undub != NULL) != 0) return 1;
        if (read_sectors) return dump_disc_sectors(read_sectors);
    } else {
        ps2_ui_launcher_request();
        ps2_lmedia_start(ps2_cfg.es_disc);
    }
    if (want_video && ps2_video_init("Forbidden Siren", 640, 448) != 0) {
        ps2_log("warning: no video output; running headless");
        want_video = 0;
    }
    video_active = want_video;
    if (want_launcher) {
        while (ps2_ui_launcher_active() && !ps2_vk_closed()) usleep(10000);
        ps2_lmedia_stop();
        ps2_lmedia_build_cancel();
        if (ps2_ui_launcher_state() == PS2_LAUNCH_QUIT || ps2_vk_closed()) {
            ps2_log("launcher: closed without starting the game");
            if (want_video) ps2_video_shutdown();
            return 0;
        }
        if (ps2_video_renderer_restart()) {
            ps2_log("launcher: starting again to draw on the %s",
                    ps2_cfg.renderer == PS2_RENDER_CPU ? "processor" : "GPU");
            ps2_video_shutdown();
            return relaunch_without_launcher(argc, argv);
        }
        if (start_game_code() != 0) {
            if (want_video) ps2_video_shutdown();
            return 1;
        }
        if (open_disc(ps2_ui_launcher_state() == PS2_LAUNCH_PLAY
                      && ps2_cfg.voices == PS2_VOICES_JAPANESE) != 0) {
            if (want_video) ps2_video_shutdown();
            return 1;
        }
    }
    ps2_kernel_init();
    ps2_pad_autoplay(want_autoplay);
    ps2_audio_start();

    ps2_cpu.r[29].ud[0] = 0x01FFFF00u;
    ps2_cpu.r[28].ud[0] = 0;
    ps2_cpu.r[4].ud[0] = 0;
    ps2_cpu.r[5].ud[0] = 0;
    ps2_cpu.r[31].ud[0] = 0;
    ps2_cpu.cop0[12] = 0x70000000u;

    {
        pthread_t wd;
        pthread_create(&wd, NULL, watchdog_main, NULL);
        pthread_detach(wd);
    }

    t0 = clock();
    ps2_log("entering recompiled guest at %08X", ps2_game_code->entry_point);
    ps2_fpu_ee_mode();
    ps2_dispatch(&ps2_cpu, ps2_game_code->entry_point);
    watchdog_armed = 0;
    ps2_log("guest entry returned after %.2fs",
            (double)(clock() - t0) / CLOCKS_PER_SEC);

    while ((max_frames == 0 || frames < max_frames)
           && (double)(clock() - t0) / CLOCKS_PER_SEC < budget) {
        ps2_kernel_vblank(&ps2_cpu);
        frames++;
        if (max_frames == 0 && frames > 100000) break;
    }

    {
        u64 prims, pixels, regs;
        u32 vu_unknown;
        ps2_gfxq_drain();
        ps2_gs_stats(&prims, &pixels, &regs);
        ps2_vu_stats(&vu_unknown);
        ps2_log("---- run summary ----");
        ps2_log("vblanks pumped      : %u", frames);
        ps2_log("GS register writes  : %llu", (unsigned long long)regs);
        ps2_log("GS primitives drawn : %llu", (unsigned long long)prims);
        ps2_log("GS pixels written   : %llu", (unsigned long long)pixels);
    {
        u64 ntrx, ntrxpix;
        ps2_gs_trx_stats(&ntrx, &ntrxpix);
        ps2_log("GS host->local xfers: %llu (%llu pixels)",
                (unsigned long long)ntrx, (unsigned long long)ntrxpix);
        ps2_gs_tex_cache_report();
        ps2_gs_reg_hist_report();
        ps2_gif_tag_report();
    }
        ps2_log("VU lower opcodes unimplemented: %u", vu_unknown);
    {
        u64 mpg, mscal, xgk, unp;
        ps2_vu_counters(&mpg, &mscal, &xgk, &unp);
        ps2_log("VU microprogram uploads/starts/xgkicks: %llu / %llu / %llu",
                (unsigned long long)mpg, (unsigned long long)mscal,
                (unsigned long long)xgk);
        ps2_vif_hist_report();
    }
        ps2_gfxq_report();
        ps2_sif_hle_report();
        ps2_cdvd_report();
        ps2_pad_report();
        ps2_video_report();
        ps2_kernel_report();
        ps2_dump_trace("end of run");
    }
    dump_framebuffer("ps2_framebuffer.ppm");
    ps2_gfxq_shutdown();
    ps2_audio_stop();
    if (want_video) ps2_video_shutdown();
    return 0;
}
