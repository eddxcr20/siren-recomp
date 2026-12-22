#ifndef PS2_SUBS_H
#define PS2_SUBS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*ps2_subs_lookup)(const char *name, uint32_t *lba);

int    ps2_subs_load(const char *path);
int    ps2_subs_parse(const char *text, size_t len);
int    ps2_subs_enabled(void);
size_t ps2_subs_line_count(void);
void   ps2_subs_set_lookup(ps2_subs_lookup lookup);
void   ps2_subs_cd_read(uint32_t lbn, uint32_t sectors);
void   ps2_subs_stream_start(uint32_t lbn);
void   ps2_subs_stream_stop(void);
void   ps2_subs_cd_read_at(uint32_t lbn, uint32_t sectors, double now);
void   ps2_subs_stream_start_at(uint32_t lbn, double now);
void   ps2_subs_stream_stop_at(double now);
size_t ps2_subs_text_at(double now, char *out, size_t cap);
size_t ps2_subs_text(char *out, size_t cap);
int    ps2_subs_selftest(void);

#ifdef __cplusplus
}
#endif

#endif
