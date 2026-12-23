#include "ps2_game.h"

extern const u32 ps2_image_base;
extern const u32 ps2_image_size;
extern const ps2_func_entry ps2_func_table[];
extern const unsigned ps2_func_count;
extern const u32 ps2_entry_point;
extern const ps2_symbol ps2_symbols[];
extern const unsigned ps2_symbol_count;

__attribute__((visibility("default"))) const ps2_game *ps2_game_module(void) {
    static ps2_game game;
    game.id = PS2_GAME_ID;
    game.entry_point = ps2_entry_point;
    game.image_base = ps2_image_base;
    game.image_size = ps2_image_size;
    game.funcs = ps2_func_table;
    game.func_count = ps2_func_count;
    game.symbols = ps2_symbols;
    game.symbol_count = ps2_symbol_count;
    return &game;
}
