#include "ps2_runtime.h"
#include "ps2_launcher_media.h"
#include "ps2_vfs.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

void ps2_lmedia_start(void) {}
void ps2_lmedia_stop(void) {}
int  ps2_lmedia_take_frame(uint8_t *rgba, unsigned *serial, float *fade) { return 0; }
int  ps2_lmedia_take_logo(uint8_t **rgba, int *w, int *h) { return 0; }

#else

#include <errno.h>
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
    u32 lba, size;
    int fd;
} feed_job;

static pthread_t media_thread;
static int media_live;
static volatile int media_stop;
static pthread_mutex_t media_lock = PTHREAD_MUTEX_INITIALIZER;
static pid_t media_child = -1;
static u8 *front;
static unsigned front_serial;
static float front_fade;
static u8 *logo;
static int logo_w, logo_h;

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

static void *feed_main(void *arg) {
    feed_job *job = (feed_job *)arg;
    sigset_t block;
    u8 *buf = (u8 *)malloc((size_t)FEED_SECTORS * PS2_VFS_SECTOR);
    u32 sectors = (job->size + PS2_VFS_SECTOR - 1u) / PS2_VFS_SECTOR;
    sigemptyset(&block);
    sigaddset(&block, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &block, NULL);
    for (u32 k = 0; buf && k < sectors && !media_stop; k += FEED_SECTORS) {
        u32 n = sectors - k < FEED_SECTORS ? sectors - k : FEED_SECTORS;
        size_t len = (size_t)n * PS2_VFS_SECTOR;
        if (k + n == sectors) len -= (size_t)sectors * PS2_VFS_SECTOR - job->size;
        if (ps2_vfs_read_sectors(job->lba + k, n, buf) < 0) break;
        if (write_all(job->fd, buf, len) != 0) break;
    }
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

static int spawn_decoder(char *const argv[], int *to_child, int *from_child) {
    int in[2], out[2], r;
    pid_t pid;
    posix_spawn_file_actions_t fa;
    if (cloexec_pipe(in) != 0) return -1;
    if (cloexec_pipe(out) != 0) {
        close(in[0]);
        close(in[1]);
        return -1;
    }
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, in[0], 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    r = posix_spawnp(&pid, "ffmpeg", &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(in[0]);
    close(out[1]);
    if (r != 0) {
        close(in[1]);
        close(out[0]);
        return -1;
    }
    pthread_mutex_lock(&media_lock);
    media_child = pid;
    pthread_mutex_unlock(&media_lock);
    *to_child = in[1];
    *from_child = out[0];
    return 0;
}

static void reap_decoder(void) {
    pid_t pid;
    pthread_mutex_lock(&media_lock);
    pid = media_child;
    media_child = -1;
    pthread_mutex_unlock(&media_lock);
    if (pid <= 0) return;
    kill(pid, SIGTERM);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

typedef int (*frame_sink)(const u8 *rgba, u32 index);

static int decode(const char *name, const char *seek, u32 max_frames, frame_sink sink) {
    char *argv[32];
    int argc = 0, to_child, from_child;
    u32 lba, size, frames = 0;
    pthread_t feeder;
    feed_job job;
    u8 *frame;
    if (ps2_vfs_siren_tbl_find(name, &lba, &size) != 0) {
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
    if (spawn_decoder(argv, &to_child, &from_child) != 0) return -2;
    job.lba = lba;
    job.size = size;
    job.fd = to_child;
    if (pthread_create(&feeder, NULL, feed_main, &job) != 0) {
        close(to_child);
        close(from_child);
        reap_decoder();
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
    reap_decoder();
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
    int dead = 0;
    (void)arg;
    if (decode("movie\\title00.pss", "10", 1, logo_sink) == -2) {
        ps2_log("launcher: ffmpeg is not available, so there is no title art or background movie");
        return NULL;
    }
    for (unsigned k = 0; !media_stop && dead < 2; k++) {
        int n = decode(CLIPS[k % 2u], NULL, 0, video_sink);
        dead = n > 0 ? 0 : dead + 1;
    }
    return NULL;
}

void ps2_lmedia_start(void) {
    if (media_live || !ps2_vfs_ready()) return;
    front = (u8 *)calloc(1, FRAME_BYTES);
    if (!front) return;
    media_stop = 0;
    media_live = pthread_create(&media_thread, NULL, media_main, NULL) == 0;
    if (media_live) ps2_log("launcher: title art and background movies from the disc, decoded by ffmpeg");
}

void ps2_lmedia_stop(void) {
    if (!media_live) return;
    media_stop = 1;
    pthread_mutex_lock(&media_lock);
    if (media_child > 0) kill(media_child, SIGTERM);
    pthread_mutex_unlock(&media_lock);
    pthread_join(media_thread, NULL);
    media_live = 0;
    pthread_mutex_lock(&media_lock);
    free(front);
    front = NULL;
    free(logo);
    logo = NULL;
    pthread_mutex_unlock(&media_lock);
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

#endif
