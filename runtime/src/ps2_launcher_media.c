#include "ps2_runtime.h"
#include "ps2_i18n.h"
#include "ps2_launcher_media.h"
#include "ps2_game.h"
#include "ps2_settings.h"
#include "ps2_vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

void ps2_lmedia_start(const char *es_disc) {}
void ps2_lmedia_stop(void) {}
int  ps2_lmedia_state(void) { return PS2_MEDIA_NO_FFMPEG; }
int  ps2_lmedia_take_frame(uint8_t *rgba, unsigned *serial, float *fade) { return 0; }
int  ps2_lmedia_take_logo(uint8_t **rgba, int *w, int *h) { return 0; }
int  ps2_lmedia_prepare(const char *es_disc, const char *jp_disc, const char *overlay) { return -1; }
int  ps2_lmedia_build_status(char *line, size_t cap, float *progress) { return PS2_BUILD_IDLE; }
void ps2_lmedia_build_cancel(void) {}

#else

#include <errno.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#define FRAME_BYTES ((size_t)PS2_LMEDIA_W * PS2_LMEDIA_H * 4u)
#define FEED_SECTORS 32u
#define FRAME_NS 40000000ull
#define FADE_FRAMES 25.0f

typedef struct {
    const char *disc;
    u32 lba, size;
    int fd;
} feed_job;

static pthread_t media_thread;
static int media_live;
static volatile int media_stop;
static volatile int media_no_ffmpeg;
static pthread_mutex_t media_lock = PTHREAD_MUTEX_INITIALIZER;
static pid_t media_child = -1;
static char media_disc[1024];
static u8 *front;
static unsigned front_serial;
static float front_fade;
static u8 *logo;
static int logo_w, logo_h;

static pthread_t build_thread;
static int build_live;
static pthread_mutex_t build_lock = PTHREAD_MUTEX_INITIALIZER;
static pid_t build_child = -1;
static atomic_int build_cancelled;
static int build_state = PS2_BUILD_IDLE;
static char build_line[256];
static float build_progress;
static char build_es[1024], build_jp[1024], build_out[1024];

static u64 mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
}

static void sleep_until(u64 deadline) {
    u64 now = mono_ns();
    struct timespec ts;
    if (now >= deadline) return;
    ts.tv_sec = (time_t)((deadline - now) / 1000000000ull);
    ts.tv_nsec = (long)((deadline - now) % 1000000000ull);
    nanosleep(&ts, NULL);
}

static int write_all(int fd, const u8 *p, size_t n) {
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static size_t read_full(int fd, u8 *p, size_t n) {
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    return got;
}

static int read_disc(FILE *fp, u32 lba, u32 sectors, u8 *dst) {
    if (fseeko(fp, (off_t)lba * PS2_VFS_SECTOR, SEEK_SET) != 0) return -1;
    return fread(dst, PS2_VFS_SECTOR, sectors, fp) == sectors ? 0 : -1;
}

static void *feed_main(void *arg) {
    feed_job *job = (feed_job *)arg;
    sigset_t block;
    FILE *fp = fopen(job->disc, "rb");
    u8 *buf = (u8 *)malloc((size_t)FEED_SECTORS * PS2_VFS_SECTOR);
    u32 sectors = (job->size + PS2_VFS_SECTOR - 1u) / PS2_VFS_SECTOR;
    sigemptyset(&block);
    sigaddset(&block, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &block, NULL);
    for (u32 k = 0; fp && buf && k < sectors && !media_stop; k += FEED_SECTORS) {
        u32 n = sectors - k < FEED_SECTORS ? sectors - k : FEED_SECTORS;
        size_t len = (size_t)n * PS2_VFS_SECTOR;
        if (k + n == sectors) len -= (size_t)sectors * PS2_VFS_SECTOR - job->size;
        if (read_disc(fp, job->lba + k, n, buf) != 0) break;
        if (write_all(job->fd, buf, len) != 0) break;
    }
    if (fp) fclose(fp);
    free(buf);
    close(job->fd);
    return NULL;
}

static int cloexec_pipe(int fd[2]) {
    if (pipe(fd) != 0) return -1;
    fcntl(fd[0], F_SETFD, FD_CLOEXEC);
    fcntl(fd[1], F_SETFD, FD_CLOEXEC);
    return 0;
}

static int spawn(const char *prog, char *const argv[], int *to_child, int *from_child, pid_t *pid,
                 int worker) {
    int in[2] = { -1, -1 }, out[2], r;
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    if (to_child && cloexec_pipe(in) != 0) return -1;
    if (cloexec_pipe(out) != 0) {
        if (to_child) {
            close(in[0]);
            close(in[1]);
        }
        return -1;
    }
    posix_spawn_file_actions_init(&fa);
    if (to_child) posix_spawn_file_actions_adddup2(&fa, in[0], 0);
    else posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    if (worker) posix_spawn_file_actions_adddup2(&fa, out[1], 2);
    else posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawnattr_init(&attr);
    if (worker) {
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attr, 0);
    }
    r = posix_spawnp(pid, prog, &fa, &attr, argv, environ);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&fa);
    if (to_child) close(in[0]);
    close(out[1]);
    if (r != 0) {
        if (to_child) close(in[1]);
        close(out[0]);
        return -1;
    }
    if (to_child) *to_child = in[1];
    *from_child = out[0];
    return 0;
}

static void reap(pthread_mutex_t *lock, pid_t *slot, int *status) {
    pid_t pid;
    int st = -1;
    pthread_mutex_lock(lock);
    pid = *slot;
    *slot = -1;
    pthread_mutex_unlock(lock);
    if (pid > 0)
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (status) *status = st;
}

typedef int (*frame_sink)(const u8 *rgba, u32 index);

static int decode(const u8 *tbl, const char *name, const char *seek, u32 max_frames, frame_sink sink) {
    char *argv[32];
    int argc = 0, to_child, from_child;
    u32 frames = 0;
    pid_t pid;
    pthread_t feeder;
    feed_job job;
    u8 *frame;
    job.disc = media_disc;
    if (ps2_siren_tbl_lookup(tbl, name, &job.lba, &job.size) != 0) {
        ps2_log("launcher: %s is not in SIREN.TBL", name);
        return -1;
    }
    argv[argc++] = "ffmpeg";
    argv[argc++] = "-hide_banner";
    argv[argc++] = "-loglevel";
    argv[argc++] = "error";
    argv[argc++] = "-f";
    argv[argc++] = "mpeg";
    argv[argc++] = "-i";
    argv[argc++] = "pipe:0";
    if (seek) {
        argv[argc++] = "-ss";
        argv[argc++] = (char *)seek;
    }
    argv[argc++] = "-an";
    argv[argc++] = "-sn";
    argv[argc++] = "-vf";
    argv[argc++] = "fps=25,scale=640:480:flags=bicubic";
    argv[argc++] = "-f";
    argv[argc++] = "rawvideo";
    argv[argc++] = "-pix_fmt";
    argv[argc++] = "rgba";
    argv[argc++] = "pipe:1";
    argv[argc] = NULL;
    if (spawn("ffmpeg", argv, &to_child, &from_child, &pid, 0) != 0) return -2;
    pthread_mutex_lock(&media_lock);
    media_child = pid;
    pthread_mutex_unlock(&media_lock);
    job.fd = to_child;
    if (pthread_create(&feeder, NULL, feed_main, &job) != 0) {
        close(to_child);
        close(from_child);
        kill(pid, SIGTERM);
        reap(&media_lock, &media_child, NULL);
        return -1;
    }
    frame = (u8 *)malloc(FRAME_BYTES);
    while (frame && !media_stop && (!max_frames || frames < max_frames)
           && read_full(from_child, frame, FRAME_BYTES) == FRAME_BYTES) {
        if (sink(frame, frames) != 0) break;
        frames++;
    }
    free(frame);
    close(from_child);
    pthread_mutex_lock(&media_lock);
    if (media_child > 0) kill(media_child, SIGTERM);
    pthread_mutex_unlock(&media_lock);
    reap(&media_lock, &media_child, NULL);
    pthread_join(feeder, NULL);
    return (int)frames;
}

static int logo_sink(const u8 *px, u32 index) {
    int x0 = PS2_LMEDIA_W, y0 = PS2_LMEDIA_H, x1 = -1, y1 = -1;
    const int margin = 16;
    (void)index;
    for (int y = 100; y < 380; y++)
        for (int x = 40; x < 600; x++) {
            const u8 *p = px + ((size_t)y * PS2_LMEDIA_W + (size_t)x) * 4u;
            u8 m = p[0] > p[1] ? p[0] : p[1];
            if (p[2] > m) m = p[2];
            if (m <= 120) continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
    if (x1 < 0) return 1;
    x0 = x0 - margin < 0 ? 0 : x0 - margin;
    y0 = y0 - margin < 0 ? 0 : y0 - margin;
    x1 = x1 + margin >= PS2_LMEDIA_W ? PS2_LMEDIA_W - 1 : x1 + margin;
    y1 = y1 + margin >= PS2_LMEDIA_H ? PS2_LMEDIA_H - 1 : y1 + margin;
    int w = x1 - x0 + 1, h = y1 - y0 + 1;
    u8 *out = (u8 *)malloc((size_t)w * (size_t)h * 4u);
    if (!out) return 1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const u8 *p = px + ((size_t)(y0 + y) * PS2_LMEDIA_W + (size_t)(x0 + x)) * 4u;
            u8 *o = out + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            int m = p[0] > p[1] ? p[0] : p[1];
            if (p[2] > m) m = p[2];
            float a = ((float)m - 34.0f) / 110.0f;
            a = a < 0.0f ? 0.0f : a > 1.0f ? 1.0f : a;
            for (int c = 0; c < 3; c++) {
                float v = a > 0.0f ? (float)p[c] / a : 0.0f;
                o[c] = (u8)(v > 255.0f ? 255.0f : v);
            }
            o[3] = (u8)(a * 255.0f + 0.5f);
        }
    pthread_mutex_lock(&media_lock);
    free(logo);
    logo = out;
    logo_w = w;
    logo_h = h;
    pthread_mutex_unlock(&media_lock);
    return 1;
}

static u64 clip_deadline;

static int video_sink(const u8 *px, u32 index) {
    if (index == 0) clip_deadline = mono_ns();
    sleep_until(clip_deadline);
    clip_deadline += FRAME_NS;
    pthread_mutex_lock(&media_lock);
    memcpy(front, px, FRAME_BYTES);
    front_serial++;
    front_fade = (float)index < FADE_FRAMES ? (float)index / FADE_FRAMES : 1.0f;
    pthread_mutex_unlock(&media_lock);
    return 0;
}

static void *media_main(void *arg) {
    static const char *const CLIPS[] = { "movie\\demo1.pss", "movie\\demo2.pss" };
    u8 *tbl = (u8 *)malloc(PS2_SIREN_TBL_BYTES);
    FILE *fp = fopen(media_disc, "rb");
    int dead = 0;
    (void)arg;
    if (!tbl || !fp || read_disc(fp, PS2_SIREN_TBL_LBA, PS2_SIREN_TBL_BYTES / PS2_VFS_SECTOR, tbl) != 0) {
        if (fp) fclose(fp);
        free(tbl);
        ps2_log("launcher: no SIREN.TBL in '%s', so no title art", media_disc);
        return NULL;
    }
    fclose(fp);
    for (u32 i = 0; i < PS2_SIREN_TBL_BYTES; i++) tbl[i] ^= 0xFFu;
    if (decode(tbl, "movie\\title00.pss", "10", 1, logo_sink) == -2) {
        ps2_log("launcher: ffmpeg is not available, so there is no title art or background movie");
        media_no_ffmpeg = 1;
        free(tbl);
        return NULL;
    }
    for (unsigned k = 0; !media_stop && dead < 2; k++) {
        int n = decode(tbl, CLIPS[k % 2u], NULL, 0, video_sink);
        dead = n > 0 ? 0 : dead + 1;
    }
    free(tbl);
    return NULL;
}

void ps2_lmedia_start(const char *es_disc) {
    char serial[16];
    if (media_live || ps2_disc_identify(es_disc, serial, sizeof serial) != 0) return;
    snprintf(media_disc, sizeof media_disc, "%s", es_disc);
    pthread_mutex_lock(&media_lock);
    if (!front) front = (u8 *)calloc(1, FRAME_BYTES);
    pthread_mutex_unlock(&media_lock);
    if (!front) return;
    media_stop = 0;
    media_no_ffmpeg = 0;
    media_live = pthread_create(&media_thread, NULL, media_main, NULL) == 0;
    if (media_live) ps2_log("launcher: title art and background movies from '%s' (%s), decoded by ffmpeg",
                            es_disc, serial);
}

void ps2_lmedia_stop(void) {
    if (!media_live) return;
    media_stop = 1;
    pthread_mutex_lock(&media_lock);
    if (media_child > 0) kill(media_child, SIGTERM);
    pthread_mutex_unlock(&media_lock);
    pthread_join(media_thread, NULL);
    media_live = 0;
}

int ps2_lmedia_state(void) {
    if (media_no_ffmpeg) return PS2_MEDIA_NO_FFMPEG;
    return media_live ? PS2_MEDIA_RUNNING : PS2_MEDIA_NONE;
}

int ps2_lmedia_take_frame(uint8_t *rgba, unsigned *serial, float *fade) {
    int got = 0;
    pthread_mutex_lock(&media_lock);
    if (front && front_serial != *serial) {
        memcpy(rgba, front, FRAME_BYTES);
        *serial = front_serial;
        *fade = front_fade;
        got = 1;
    }
    pthread_mutex_unlock(&media_lock);
    return got;
}

int ps2_lmedia_take_logo(uint8_t **rgba, int *w, int *h) {
    int got = 0;
    pthread_mutex_lock(&media_lock);
    if (logo) {
        *rgba = logo;
        *w = logo_w;
        *h = logo_h;
        logo = NULL;
        got = 1;
    }
    pthread_mutex_unlock(&media_lock);
    return got;
}

static void build_set(int state, const char *line, float progress) {
    pthread_mutex_lock(&build_lock);
    build_state = state;
    if (line) snprintf(build_line, sizeof build_line, "%.200s", line);
    if (progress >= 0.0f) build_progress = progress;
    pthread_mutex_unlock(&build_lock);
}

static void *build_main(void *arg) {
    char script[1100], line[512], why[300] = "";
    const char *python = getenv("PS2_PYTHON");
    char *argv[16];
    int argc = 0, from_child, status;
    size_t len = 0;
    pid_t pid;
    (void)arg;
    if (!python || !*python) python = "python3";
    snprintf(script, sizeof script, "%s/tools/port.py", ps2_share_dir());
    argv[argc++] = (char *)python;
    argv[argc++] = "-uB";
    argv[argc++] = script;
    argv[argc++] = "preparar";
    argv[argc++] = "--salida";
    argv[argc++] = (char *)ps2_game_dir();
    argv[argc++] = "--es";
    argv[argc++] = build_es;
    if (build_jp[0]) {
        argv[argc++] = "--jp";
        argv[argc++] = build_jp;
        argv[argc++] = "--overlay";
        argv[argc++] = build_out;
    }
    argv[argc] = NULL;
    if (spawn(python, argv, NULL, &from_child, &pid, 1) != 0) {
        build_set(PS2_BUILD_FAILED, ps2_tr(S_BUILD_NO_PYTHON), -1.0f);
        return NULL;
    }
    pthread_mutex_lock(&build_lock);
    build_child = pid;
    pthread_mutex_unlock(&build_lock);
    for (;;) {
        char c;
        ssize_t r = read(from_child, &c, 1);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        if (c != '\n') {
            if (len + 1 < sizeof line) line[len++] = c;
            continue;
        }
        line[len] = 0;
        len = 0;
        if (line[0] == '@') {
            char *text;
            float progress = strtof(line + 1, &text);
            build_set(PS2_BUILD_RUNNING, text + (*text == ' '), progress > 1.0f ? 1.0f : progress);
        } else if (line[0]) {
            ps2_log("launcher: prepare: %s", line);
            snprintf(why, sizeof why, "%.290s", line[0] == '!' ? line + 2 : line);
        }
    }
    close(from_child);
    reap(&build_lock, &build_child, &status);
    if (status == 0) {
        build_set(PS2_BUILD_DONE, ps2_tr(S_BUILD_READY), 1.0f);
        ps2_log("launcher: the game is ready in %s", ps2_game_dir());
    } else if (atomic_load(&build_cancelled)) {
        build_set(PS2_BUILD_IDLE, "", 0.0f);
        ps2_log("launcher: preparation cancelled");
    } else {
        char text[400];
        snprintf(text, sizeof text, ps2_tr(S_BUILD_FAILED), why);
        build_set(PS2_BUILD_FAILED, text, -1.0f);
        ps2_log("launcher: tools/port.py exited with status %d: %s", status, why);
    }
    return NULL;
}

int ps2_lmedia_prepare(const char *es_disc, const char *jp_disc, const char *overlay) {
    int state;
    pthread_mutex_lock(&build_lock);
    state = build_state;
    pthread_mutex_unlock(&build_lock);
    if (state == PS2_BUILD_RUNNING) return 0;
    if (build_live) pthread_join(build_thread, NULL);
    build_live = 0;
    atomic_store(&build_cancelled, 0);
    snprintf(build_es, sizeof build_es, "%s", es_disc);
    snprintf(build_jp, sizeof build_jp, "%s", jp_disc ? jp_disc : "");
    snprintf(build_out, sizeof build_out, "%s", overlay ? overlay : "");
    build_set(PS2_BUILD_RUNNING, ps2_tr(S_BUILD_READING), 0.0f);
    build_live = pthread_create(&build_thread, NULL, build_main, NULL) == 0;
    if (!build_live) build_set(PS2_BUILD_FAILED, ps2_tr(S_BUILD_NO_START), -1.0f);
    else ps2_log("launcher: preparing the game in %s from '%s'%s%s", ps2_game_dir(), es_disc,
                 build_jp[0] ? " and " : "", build_jp);
    return build_live ? 0 : -1;
}

int ps2_lmedia_build_status(char *line, size_t cap, float *progress) {
    int state;
    pthread_mutex_lock(&build_lock);
    state = build_state;
    if (line) snprintf(line, cap, "%s", build_line);
    if (progress) *progress = build_progress;
    pthread_mutex_unlock(&build_lock);
    return state;
}

void ps2_lmedia_build_cancel(void) {
    pthread_mutex_lock(&build_lock);
    atomic_store(&build_cancelled, 1);
    if (build_child > 0) kill(-build_child, SIGTERM);
    pthread_mutex_unlock(&build_lock);
    if (build_live) pthread_join(build_thread, NULL);
    build_live = 0;
}

#endif
