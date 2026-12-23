#ifndef PS2_GAME_H
#define PS2_GAME_H

#include "ps2_runtime.h"

#define PS2_GAME_LIB "libsiren_juego.so"

typedef struct ps2_game {
    const char *id;
    u32 entry_point;
    u32 image_base, image_size;
    const ps2_func_entry *funcs;
    unsigned func_count;
    const ps2_symbol *symbols;
    unsigned symbol_count;
} ps2_game;

typedef const ps2_game *(*ps2_game_module_fn)(void);

#ifdef __cplusplus
extern "C" {
#endif

extern const ps2_game *ps2_game_code;

void ps2_game_set_dir(const char *dir);
const char *ps2_game_dir(void);
int  ps2_game_ready(void);
int  ps2_game_loaded(void);
int  ps2_game_load(void);

#ifdef __cplusplus
}
#endif

#endif
