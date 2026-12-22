#include "ps2_runtime.h"
#include "ps2_hle.h"
#include <stdlib.h>

#define MEMTRACE_MAX 32

typedef struct { u32 addr, width, last; int seen; } memtrace_watch;

static memtrace_watch watches[MEMTRACE_MAX];
static unsigned nwatches;
static u32 until_addr, until_value;
static int until_armed;
static u32 changes;

static int parse_u32(const char *s, char **end, u32 *out) {
    unsigned long v = strtoul(s, end, 0);
    if (*end == s || v > 0xFFFFFFFFul) return -1;
    *out = (u32)v;
    return 0;
}

static u32 read_width(u32 addr, u32 width) {
    if (width == 1u) return ps2_r8(addr);
    if (width == 2u) return ps2_r16(addr);
    return ps2_r32(addr);
}

int ps2_memtrace_watch(const char *spec) {
    char *end;
    u32 addr, width = 4u;
    if (nwatches >= MEMTRACE_MAX || parse_u32(spec, &end, &addr)) return -1;
    if (*end == ':' && parse_u32(end + 1, &end, &width)) return -1;
    if (*end || (width != 1u && width != 2u && width != 4u)) return -1;
    if (addr & (width - 1u)) return -1;
    watches[nwatches].addr = addr;
    watches[nwatches].width = width;
    watches[nwatches].seen = 0;
    nwatches++;
    return 0;
}

int ps2_memtrace_until(const char *spec) {
    char *end;
    u32 addr, value;
    if (parse_u32(spec, &end, &addr) || *end != '=') return -1;
    if (parse_u32(end + 1, &end, &value) || *end || (addr & 3u)) return -1;
    until_addr = addr;
    until_value = value;
    until_armed = 1;
    return 0;
}

int ps2_memtrace_field(u64 field) {
    for (unsigned i = 0; i < nwatches; i++) {
        memtrace_watch *w = &watches[i];
        u32 v = read_width(w->addr, w->width);
        if (w->seen && v == w->last) continue;
        w->seen = 1;
        w->last = v;
        changes++;
        ps2_log("memtrace: field %llu 0x%X = 0x%X",
                (unsigned long long)field, w->addr, v);
    }
    if (!until_armed || ps2_r32(until_addr) != until_value) return 0;
    ps2_log("memtrace: field %llu until 0x%X = 0x%X reached",
            (unsigned long long)field, until_addr, until_value);
    return 1;
}

u32 ps2_memtrace_changes(void) { return changes; }
