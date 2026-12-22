#ifndef PS2_IOPX_H
#define PS2_IOPX_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PS2_IOPX_ALLOC_FIRST 0u
#define PS2_IOPX_ALLOC_LAST  1u
#define PS2_IOPX_ALLOC_ADDR  2u

typedef struct {
    uint64_t frames;
    uint64_t audible;
} ps2_iopx_audio_stats;

uint8_t *ps2_iopx_init(void);
void     ps2_iopx_reset(void);
uint8_t *ps2_iopx_ram(void);
uint32_t ps2_iopx_alloc(uint32_t mode, uint32_t size, uint32_t address);
int      ps2_iopx_free(uint32_t address);
uint32_t ps2_iopx_max_free(void);
uint32_t ps2_iopx_total_free(void);
int      ps2_iopx_read(uint32_t iop_addr, void *dst, uint32_t size);
int      ps2_iopx_write(uint32_t iop_addr, const void *src, uint32_t size);
int      ps2_iopx_wants(const char *module_path);
int      ps2_iopx_load(const char *module_path);
int      ps2_iopx_serves(uint32_t sid);
int      ps2_iopx_call(uint32_t sid, uint32_t fno, uint32_t mode,
                       uint32_t send, uint32_t ssize,
                       uint32_t recv, uint32_t rsize);
void     ps2_iopx_advance(uint64_t ee_cycles);
void     ps2_iopx_run(uint64_t ee_cycles);
void     ps2_iopx_clock_start(void);
void     ps2_iopx_clock_tick(uint64_t ee_cycles);
void     ps2_iopx_clock_stop(void);
uint64_t ps2_iopx_cycles(void);
ps2_iopx_audio_stats ps2_iopx_audio(void);
void     ps2_iopx_report(void);

#ifdef __cplusplus
}
#endif
#endif
