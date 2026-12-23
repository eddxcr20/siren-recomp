#include "ps2_game.h"
#include "ps2_game_id.h"

#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>

static const ps2_game no_game = { .id = "" };
const ps2_game *ps2_game_code = &no_game;
static char game_dir[1024];

void ps2_game_set_dir(const char *dir) {
    snprintf(game_dir, sizeof game_dir, "%s", dir);
}

const char *ps2_game_dir(void) {
    const char *e;
    if (game_dir[0]) return game_dir;
    e = getenv("PS2_GAME_DIR");
    if (e && *e) snprintf(game_dir, sizeof game_dir, "%s", e);
    else if ((e = getenv("XDG_DATA_HOME")) && *e == '/')
        snprintf(game_dir, sizeof game_dir, "%s/siren-recomp/juego", e);
    else snprintf(game_dir, sizeof game_dir, "%s/.local/share/siren-recomp/juego", (e = getenv("HOME")) ? e : "");
    return game_dir;
}

static void file_path(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s%s/%s", ps2_game_dir()[0] == '/' ? "" : "./", ps2_game_dir(), name);
}

int ps2_game_ready(void) {
    char path[1200], id[80] = "";
    FILE *f;
    file_path(path, sizeof path, PS2_GAME_LIB ".id");
    f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(id, sizeof id, f)) id[0] = 0;
    fclose(f);
    if (strcmp(id, PS2_GAME_ID)) return 0;
    file_path(path, sizeof path, PS2_GAME_LIB);
    if (access(path, R_OK)) return 0;
    file_path(path, sizeof path, "ps2_image.bin");
    return access(path, R_OK) == 0;
}

int ps2_game_loaded(void) { return ps2_game_code != &no_game; }

int ps2_game_load(void) {
    char path[1200];
    void *lib;
    ps2_game_module_fn module;
    const ps2_game *game;
    if (ps2_game_loaded()) return 0;
    if (!ps2_game_ready()) return -1;
    file_path(path, sizeof path, PS2_GAME_LIB);
    lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        ps2_log("game: %s", dlerror());
        return -1;
    }
    module = (ps2_game_module_fn)dlsym(lib, "ps2_game_module");
    game = module ? module() : NULL;
    if (!game || strcmp(game->id, PS2_GAME_ID)) {
        ps2_log("game: %s was made by another version", path);
        dlclose(lib);
        return -1;
    }
    ps2_game_code = game;
    ps2_log("game: %s, %u recompiled functions, entry %08X", path, game->func_count, game->entry_point);
    return 0;
}
