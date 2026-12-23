#include "ps2_i18n.h"

#include <stdio.h>
#include <string.h>

extern const char *const ps2_lang_es[S_COUNT];

typedef struct {
    const char *code;
    const char *name;
    const char *const *table;
} ps2_lang;

static const ps2_lang LANGS[] = {
    { "es", "Español", ps2_lang_es },
};

#define LANG_COUNT ((int)(sizeof LANGS / sizeof LANGS[0]))

static int current;

const char *ps2_tr(ps2_str id) {
    const char *s = id >= 0 && id < S_COUNT ? LANGS[current].table[id] : NULL;
    return s ? s : "?";
}

int ps2_lang_count(void) { return LANG_COUNT; }

const char *ps2_lang_code(int lang) { return lang >= 0 && lang < LANG_COUNT ? LANGS[lang].code : ""; }

const char *ps2_lang_name(int lang) { return lang >= 0 && lang < LANG_COUNT ? LANGS[lang].name : ""; }

int ps2_lang_find(const char *code) {
    for (int i = 0; code && i < LANG_COUNT; i++)
        if (!strcmp(code, LANGS[i].code)) return i;
    return 0;
}

void ps2_lang_use(int lang) { current = lang >= 0 && lang < LANG_COUNT ? lang : 0; }

int ps2_lang_current(void) { return current; }

static int format_signature(const char *s, char *out, size_t cap) {
    size_t n = 0;
    for (; *s; s++) {
        if (*s != '%') continue;
        s++;
        if (*s == '%') continue;
        while (*s && strchr("+-#0 .123456789", *s)) s++;
        while (*s && strchr("hlLzjt", *s)) s++;
        if (!*s || n + 1 >= cap) return -1;
        out[n++] = *s;
    }
    out[n] = 0;
    return 0;
}

int ps2_i18n_selftest(void) {
    int bad = 0;
    for (int l = 0; l < LANG_COUNT; l++)
        for (int i = 0; i < S_COUNT; i++) {
            char a[16], b[16];
            if (!LANGS[l].table[i]) {
                printf("i18n-test: %s has no text for string %d\n", LANGS[l].code, i);
                bad++;
                continue;
            }
            if (format_signature(LANGS[l].table[i], a, sizeof a) != 0
                || format_signature(LANGS[0].table[i], b, sizeof b) != 0 || strcmp(a, b)) {
                printf("i18n-test: %s string %d has other format arguments than %s\n",
                       LANGS[l].code, i, LANGS[0].code);
                bad++;
            }
        }
    printf("i18n-test: %d language(s), %d strings, %s\n", LANG_COUNT, (int)S_COUNT, bad ? "FAILED" : "ok");
    return bad != 0;
}
