#include "ps2_runtime.h"
#include "ps2_subs.h"
#include "ps2_vfs.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

u64 ps2_kernel_vblank_count(void);

enum {
    SUBS_MAX_ACTIVE = 8,
    SUBS_TBL_LBA = 15000,
    SUBS_TBL_BYTES = 0x7800,
    SUBS_SECTOR = 2048
};

#define SUBS_FIELDS_PER_SECOND 50.0
#define SUBS_CLIP_TAIL 0.5
#define SUBS_CLIP_STALL 2.0
#define SUBS_MOVIE_DELAY 0.2

typedef struct {
    float start, end;
    char *text;
} sub_line;

typedef struct {
    char *file;
    int movie;
    u32 sector, sectors;
    float seconds;
    u32 lba;
    int bound;
    u32 first, count;
} sub_entry;

typedef struct {
    u32 entry;
    double started, last_read;
    u32 read_end;
} sub_active;

static sub_line *lines;
static u32 nlines, cap_lines;
static sub_entry *entries;
static u32 nentries, cap_entries;
static int resolved;
static ps2_subs_lookup lookup_fn;
static sub_active active[SUBS_MAX_ACTIVE];
static int nactive;
static int movie = -1;
static double movie_started;
static double movie_delay = SUBS_MOVIE_DELAY, clip_delay;
static int trace;
static char shown[512];
static u8 *tbl;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static char *dup_range(const char *s, size_t n) {
    char *out = (char *)malloc(n + 1);
    if (!out) ps2_fatal("subs: out of memory");
    memcpy(out, s, n);
    out[n] = 0;
    return out;
}

static void push_line(float start, float end, const char *text, size_t n) {
    if (nlines == cap_lines) {
        cap_lines = cap_lines ? cap_lines * 2u : 1024u;
        lines = (sub_line *)realloc(lines, cap_lines * sizeof *lines);
        if (!lines) ps2_fatal("subs: out of memory");
    }
    lines[nlines].start = start;
    lines[nlines].end = end;
    lines[nlines].text = dup_range(text, n);
    nlines++;
}

static sub_entry *entry_for(const char *file, size_t file_len, int is_movie, u32 sector, u32 sectors,
                            float seconds) {
    sub_entry *last = nentries ? &entries[nentries - 1] : NULL;
    if (last && last->movie == is_movie && last->sector == sector && strlen(last->file) == file_len
        && !memcmp(last->file, file, file_len))
        return last;
    if (nentries == cap_entries) {
        cap_entries = cap_entries ? cap_entries * 2u : 512u;
        entries = (sub_entry *)realloc(entries, cap_entries * sizeof *entries);
        if (!entries) ps2_fatal("subs: out of memory");
    }
    sub_entry *e = &entries[nentries++];
    memset(e, 0, sizeof *e);
    e->file = dup_range(file, file_len);
    e->movie = is_movie;
    e->sector = sector;
    e->sectors = sectors;
    e->seconds = seconds;
    e->first = nlines;
    return e;
}

static int split_fields(const char *row, const char *end, const char **field, size_t *len, int want) {
    int n = 0;
    const char *p = row;
    while (n < want) {
        const char *tab = n + 1 < want ? memchr(p, '\t', (size_t)(end - p)) : NULL;
        const char *stop = tab ? tab : end;
        field[n] = p;
        len[n] = (size_t)(stop - p);
        n++;
        if (!tab) break;
        p = tab + 1;
    }
    return n;
}

static float num(const char *s, size_t n) {
    char buf[32];
    if (n >= sizeof buf) n = sizeof buf - 1;
    memcpy(buf, s, n);
    buf[n] = 0;
    return strtof(buf, NULL);
}

static int parse_row(const char *row, const char *end) {
    const char *f[8];
    size_t n[8];
    if (end > row && end[-1] == '\r') end--;
    if (end == row) return 0;
    if (row[0] == 'M') {
        if (split_fields(row, end, f, n, 5) != 5) return -1;
        sub_entry *e = entry_for(f[1], n[1], 1, 0, 0, 0.0f);
        push_line(num(f[2], n[2]), num(f[3], n[3]), f[4], n[4]);
        e->count++;
        return 0;
    }
    if (row[0] == 'S') {
        if (split_fields(row, end, f, n, 8) != 8) return -1;
        sub_entry *e = entry_for(f[1], n[1], 0, (u32)num(f[2], n[2]), (u32)num(f[3], n[3]), num(f[4], n[4]));
        push_line(num(f[5], n[5]), num(f[6], n[6]), f[7], n[7]);
        e->count++;
        return 0;
    }
    return -1;
}

int ps2_subs_parse(const char *text, size_t len) {
    const char *p = text, *end = text + len;
    int bad = 0;
    pthread_mutex_lock(&lock);
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *stop = nl ? nl : end;
        if (parse_row(p, stop) != 0) bad++;
        p = stop + 1;
    }
    resolved = 0;
    nactive = 0;
    movie = -1;
    pthread_mutex_unlock(&lock);
    return bad ? -bad : (int)nentries;
}

static int tbl_lookup(const char *name, u32 *lba) {
    if (!tbl) {
        tbl = (u8 *)malloc(SUBS_TBL_BYTES);
        if (!tbl || ps2_vfs_read_sectors(SUBS_TBL_LBA, SUBS_TBL_BYTES / SUBS_SECTOR, tbl) < 0) {
            free(tbl);
            tbl = NULL;
            return -1;
        }
        for (u32 i = 0; i < SUBS_TBL_BYTES; i++) tbl[i] ^= 0xFFu;
    }
    u32 count, entries_off, names_off;
    memcpy(&count, tbl + 4, 4);
    memcpy(&entries_off, tbl + 16, 4);
    memcpy(&names_off, tbl + 20, 4);
    if (!count || names_off <= entries_off || names_off >= SUBS_TBL_BYTES) return -1;
    u32 entry_size = (names_off - entries_off) / count;
    for (u32 i = 0; i < count; i++) {
        u32 at, name_off;
        memcpy(&at, tbl + entries_off + i * entry_size, 4);
        memcpy(&name_off, tbl + entries_off + i * entry_size + 8, 4);
        if (names_off + name_off >= SUBS_TBL_BYTES) continue;
        if (!strncasecmp((const char *)tbl + names_off + name_off, name, SUBS_TBL_BYTES - names_off - name_off)) {
            *lba = at;
            return 0;
        }
    }
    return -1;
}

static void resolve(void) {
    ps2_subs_lookup fn = lookup_fn ? lookup_fn : tbl_lookup;
    u32 missing = 0;
    if (resolved || (!lookup_fn && !ps2_vfs_ready())) return;
    for (u32 i = 0; i < nentries; i++) {
        u32 base;
        entries[i].bound = fn(entries[i].file, &base) == 0;
        if (entries[i].bound) entries[i].lba = base + entries[i].sector;
        else missing++;
    }
    resolved = 1;
    if (missing) ps2_log("subs: %u of %u subtitled files are not on the disc", missing, nentries);
}

static void drop_active(int i) {
    active[i] = active[--nactive];
}

static int clip_at(u32 lbn) {
    for (u32 i = 0; i < nentries; i++)
        if (!entries[i].movie && entries[i].bound && entries[i].lba == lbn) return (int)i;
    return -1;
}

void ps2_subs_cd_read_at(u32 lbn, u32 sectors, double now) {
    if (!nentries) return;
    pthread_mutex_lock(&lock);
    resolve();
    for (int i = 0; i < nactive; i++) {
        sub_entry *e = &entries[active[i].entry];
        if (lbn >= e->lba && lbn < e->lba + e->sectors) {
            active[i].last_read = now;
            if (lbn + sectors - e->lba > active[i].read_end) active[i].read_end = lbn + sectors - e->lba;
        }
    }
    int hit = clip_at(lbn);
    if (hit >= 0) {
        for (int i = 0; i < nactive; i++)
            if (active[i].entry == (u32)hit) drop_active(i--);
        if (nactive == SUBS_MAX_ACTIVE) {
            int oldest = 0;
            for (int i = 1; i < nactive; i++)
                if (active[i].started < active[oldest].started) oldest = i;
            drop_active(oldest);
        }
        active[nactive].entry = (u32)hit;
        active[nactive].started = now;
        active[nactive].last_read = now;
        active[nactive].read_end = sectors;
        nactive++;
        if (trace) ps2_log("subs: %.2f s clip %s sector %u starts (%u lines)", now, entries[hit].file,
                           entries[hit].sector, entries[hit].count);
    }
    pthread_mutex_unlock(&lock);
}

void ps2_subs_stream_start_at(u32 lbn, double now) {
    if (!nentries) return;
    pthread_mutex_lock(&lock);
    resolve();
    movie = -1;
    for (u32 i = 0; i < nentries; i++)
        if (entries[i].movie && entries[i].bound && entries[i].lba == lbn) movie = (int)i;
    movie_started = now;
    if (trace && movie >= 0) ps2_log("subs: %.2f s movie %s starts (%u lines)", now, entries[movie].file,
                                     entries[movie].count);
    pthread_mutex_unlock(&lock);
}

void ps2_subs_stream_stop_at(double now) {
    (void)now;
    pthread_mutex_lock(&lock);
    movie = -1;
    pthread_mutex_unlock(&lock);
}

static size_t append_lines(const sub_entry *e, double t, char *out, size_t used, size_t cap) {
    for (u32 k = e->first; k < e->first + e->count; k++) {
        const sub_line *l = &lines[k];
        if (t < l->start || t >= l->end) continue;
        size_t n = strlen(l->text);
        if (used && strstr(out, l->text)) continue;
        if (used + n + 2 > cap) break;
        if (used) out[used++] = '\n';
        memcpy(out + used, l->text, n);
        used += n;
        out[used] = 0;
    }
    return used;
}

size_t ps2_subs_text_at(double now, char *out, size_t cap) {
    size_t used = 0;
    if (!cap) return 0;
    out[0] = 0;
    if (!nentries) return 0;
    pthread_mutex_lock(&lock);
    if (movie >= 0) used = append_lines(&entries[movie], now - movie_started - movie_delay, out, used, cap);
    for (int i = 0; i < nactive; i++) {
        sub_entry *e = &entries[active[i].entry];
        double t = now - active[i].started - clip_delay;
        int finished = t > e->seconds + SUBS_CLIP_TAIL;
        int stalled = active[i].read_end < e->sectors && now - active[i].last_read > SUBS_CLIP_STALL;
        if (finished || stalled) {
            drop_active(i--);
            continue;
        }
        used = append_lines(e, t, out, used, cap);
    }
    if (trace && strncmp(shown, out, sizeof shown - 1)) {
        snprintf(shown, sizeof shown, "%s", out);
        ps2_log("subs: %.2f s shows '%s'", now, out);
    }
    pthread_mutex_unlock(&lock);
    return used;
}

static double now_seconds(void) {
    return (double)ps2_kernel_vblank_count() / SUBS_FIELDS_PER_SECOND;
}

void ps2_subs_cd_read(u32 lbn, u32 sectors) { ps2_subs_cd_read_at(lbn, sectors, now_seconds()); }
void ps2_subs_stream_start(u32 lbn) { ps2_subs_stream_start_at(lbn, now_seconds()); }
void ps2_subs_stream_stop(void) { ps2_subs_stream_stop_at(now_seconds()); }
size_t ps2_subs_text(char *out, size_t cap) { return ps2_subs_text_at(now_seconds(), out, cap); }
int ps2_subs_enabled(void) { return nentries != 0; }
size_t ps2_subs_line_count(void) { return nlines; }
void ps2_subs_set_lookup(ps2_subs_lookup lookup) { lookup_fn = lookup; resolved = 0; }

int ps2_subs_load(const char *path) {
    FILE *fp = fopen(path, "rb");
    char *text;
    long size;
    int rc;
    const char *env;
    if (!fp) {
        ps2_log("subs: cannot open '%s'", path);
        return -1;
    }
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    text = (char *)malloc((size_t)size + 1u);
    if (!text || fread(text, 1, (size_t)size, fp) != (size_t)size) {
        fclose(fp);
        free(text);
        ps2_log("subs: cannot read '%s'", path);
        return -1;
    }
    fclose(fp);
    rc = ps2_subs_parse(text, (size_t)size);
    free(text);
    if ((env = getenv("PS2_SUBS_MOVIE_DELAY"))) movie_delay = strtod(env, NULL);
    if ((env = getenv("PS2_SUBS_CLIP_DELAY"))) clip_delay = strtod(env, NULL);
    trace = getenv("PS2_TRACE_SUBS") != NULL;
    if (rc < 0) {
        ps2_log("subs: '%s' has %d malformed rows", path, -rc);
        return -1;
    }
    ps2_log("subs: %u lines for %u files and clips from '%s'", nlines, nentries, path);
    return 0;
}

static int test_lookup(const char *name, u32 *lba) {
    if (!strcasecmp(name, "movie\\data01.pss")) { *lba = 1000; return 0; }
    if (!strcasecmp(name, "str\\str01.bin")) { *lba = 5000; return 0; }
    return -1;
}

static int expect(const char *what, double now, const char *want) {
    char got[256];
    ps2_subs_text_at(now, got, sizeof got);
    if (strcmp(got, want)) {
        ps2_log("subs-test: %s at %.2f: got '%s', want '%s'", what, now, got, want);
        return 1;
    }
    return 0;
}

int ps2_subs_selftest(void) {
    static const char tsv[] =
        "M\tmovie\\data01.pss\t6.14\t8.00\t\xc2\xbfQu\xc3\xa9 est\xc3\xa1 haciendo todo el mundo?\n"
        "M\tmovie\\data01.pss\t8.00\t9.30\tEs plena noche.\n"
        "S\tstr\\str01.bin\t696\t71\t5.30\t0.00\t5.30\t\xc2\xa1Socorro!\n"
        "S\tstr\\str01.bin\t767\t127\t9.48\t1.00\t3.00\tUno.\n"
        "S\tstr\\str01.bin\t767\t127\t9.48\t3.00\t5.00\tDos.\n"
        "S\tmovie\\missing.pss\t0\t1\t1.00\t0.00\t1.00\tNada.\n";
    int fails = 0;
    if (ps2_subs_parse(tsv, sizeof tsv - 1) != 4) {
        ps2_log("subs-test: parse did not give 4 entries");
        return 1;
    }
    ps2_subs_set_lookup(test_lookup);
    ps2_subs_stream_start_at(1000, 100.0);
    fails += expect("before the first line", 105.0, "");
    fails += expect("movie line", 107.0, "\xc2\xbfQu\xc3\xa9 est\xc3\xa1 haciendo todo el mundo?");
    fails += expect("next movie line", 108.5, "Es plena noche.");
    ps2_subs_stream_stop_at(108.6);
    fails += expect("stopped movie", 108.7, "");
    ps2_subs_cd_read_at(5000 + 696, 32, 200.0);
    ps2_subs_cd_read_at(5000 + 767, 16, 200.5);
    fails += expect("voice and demo together", 201.6, "\xc2\xa1Socorro!\nUno.");
    ps2_subs_cd_read_at(5000 + 696 + 32, 8, 202.0);
    ps2_subs_cd_read_at(5000 + 696 + 40, 31, 203.0);
    fails += expect("demo stalls, voice goes on", 204.0, "\xc2\xa1Socorro!");
    fails += expect("voice ends", 206.5, "");
    ps2_subs_cd_read_at(5000 + 767, 16, 300.0);
    ps2_subs_cd_read_at(5000 + 767 + 16, 111, 300.5);
    fails += expect("restarted demo", 303.5, "Dos.");
    fails += expect("unknown read", 400.0, "");
    ps2_subs_set_lookup(NULL);
    ps2_log("subs-test: %s", fails ? "FAILED" : "ok");
    return fails;
}
