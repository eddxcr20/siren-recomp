#include "ps2_runtime.h"
#include "ps2_settings.h"
#include "ps2_i18n.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

ps2_settings ps2_cfg;

static atomic_int cfg_dirty;
static atomic_int cfg_save_pending;
static int cfg_file_disabled;
static char cfg_path[1024];

static const char *const act_keys[PS2_ACT_COUNT] = {
    "select", "l3", "r3", "start", "up", "right", "down", "left",
    "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square",
    "lstick_up", "lstick_down", "lstick_left", "lstick_right",
    "rstick_up", "rstick_down", "rstick_left", "rstick_right",
};

#define PAD_NAMED_BUTTONS (S_PADBTN_MISC6 - S_PADBTN_SOUTH + 1)

const char *ps2_action_name(int act) {
    return act >= 0 && act < PS2_ACT_COUNT ? ps2_tr((ps2_str)(S_ACT_SELECT + act)) : "?";
}

const char *ps2_key_name(int scancode) {
    static const struct { int sc; ps2_str name; } SPANISH[] = {
        { SDL_SCANCODE_UP, S_KEY_UP }, { SDL_SCANCODE_DOWN, S_KEY_DOWN },
        { SDL_SCANCODE_LEFT, S_KEY_LEFT }, { SDL_SCANCODE_RIGHT, S_KEY_RIGHT },
        { SDL_SCANCODE_RETURN, S_KEY_RETURN }, { SDL_SCANCODE_SPACE, S_KEY_SPACE },
        { SDL_SCANCODE_ESCAPE, S_KEY_ESCAPE }, { SDL_SCANCODE_BACKSPACE, S_KEY_BACKSPACE },
        { SDL_SCANCODE_TAB, S_KEY_TAB }, { SDL_SCANCODE_LSHIFT, S_KEY_LSHIFT },
        { SDL_SCANCODE_RSHIFT, S_KEY_RSHIFT }, { SDL_SCANCODE_LCTRL, S_KEY_LCTRL },
        { SDL_SCANCODE_RCTRL, S_KEY_RCTRL }, { SDL_SCANCODE_LALT, S_KEY_LALT },
        { SDL_SCANCODE_RALT, S_KEY_RALT }, { SDL_SCANCODE_CAPSLOCK, S_KEY_CAPSLOCK },
        { SDL_SCANCODE_DELETE, S_KEY_DELETE }, { SDL_SCANCODE_INSERT, S_KEY_INSERT },
        { SDL_SCANCODE_HOME, S_KEY_HOME }, { SDL_SCANCODE_END, S_KEY_END },
        { SDL_SCANCODE_PAGEUP, S_KEY_PAGEUP }, { SDL_SCANCODE_PAGEDOWN, S_KEY_PAGEDOWN },
        { SDL_SCANCODE_KP_ENTER, S_KEY_KP_ENTER },
    };
    static char buf[4][48];
    static unsigned next;
    const char *n;
    if (scancode <= 0) return "-";
    if (PS2_KEYBIND_IS_MOUSE(scancode)) {
        static const ps2_str MOUSE[4] = { S_MOUSE_LEFT, S_MOUSE_RIGHT, S_MOUSE_UP, S_MOUSE_DOWN };
        return ps2_tr(MOUSE[scancode & 3]);
    }
    if (PS2_KEYBIND_IS_MOUSEBTN(scancode)) {
        static const ps2_str BUTTON[5] = { S_MOUSE_BTN_LEFT, S_MOUSE_BTN_MIDDLE, S_MOUSE_BTN_RIGHT,
                                           S_MOUSE_BTN_4, S_MOUSE_BTN_5 };
        return ps2_tr(BUTTON[scancode - PS2_KEYBIND_MOUSE_BUTTON - 1]);
    }
    for (size_t i = 0; i < sizeof SPANISH / sizeof SPANISH[0]; i++)
        if (SPANISH[i].sc == scancode) return ps2_tr(SPANISH[i].name);
    n = SDL_GetScancodeName((SDL_Scancode)scancode);
    if (!n || !*n) return ps2_tr(S_KEY_UNKNOWN);
    if (!strncmp(n, "Keypad ", 7)) {
        char *out = buf[next++ % 4];
        snprintf(out, 48, ps2_tr(S_KEY_KEYPAD), n + 7);
        return out;
    }
    return n;
}

const char *ps2_padbind_name(int code) {
    static char buf[4][48];
    static unsigned next;
    char *out = buf[next++ % 4];
    if (code <= 0) return "-";
    if (code & PS2_PADBIND_AXIS) {
        int axis = (code & 0xFF) >> 1, pos = code & 1;
        switch (axis) {
        case SDL_GAMEPAD_AXIS_LEFTX:  return ps2_tr(pos ? S_AXIS_LS_RIGHT : S_AXIS_LS_LEFT);
        case SDL_GAMEPAD_AXIS_LEFTY:  return ps2_tr(pos ? S_AXIS_LS_DOWN : S_AXIS_LS_UP);
        case SDL_GAMEPAD_AXIS_RIGHTX: return ps2_tr(pos ? S_AXIS_RS_RIGHT : S_AXIS_RS_LEFT);
        case SDL_GAMEPAD_AXIS_RIGHTY: return ps2_tr(pos ? S_AXIS_RS_DOWN : S_AXIS_RS_UP);
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:  return ps2_tr(S_AXIS_LTRIGGER);
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: return ps2_tr(S_AXIS_RTRIGGER);
        default: snprintf(out, 48, ps2_tr(S_AXIS_OTHER), axis, pos ? '+' : '-'); return out;
        }
    }
    if (code - 1 < PAD_NAMED_BUTTONS) return ps2_tr((ps2_str)(S_PADBTN_SOUTH + code - 1));
    snprintf(out, 48, ps2_tr(S_PADBTN_OTHER), code - 1);
    return out;
}

void ps2_settings_default_bindings(ps2_settings *s, int keyboard, int pad) {
    if (keyboard) {
        memset(s->key, 0, sizeof s->key);
        s->key[PS2_ACT_START][0]    = SDL_SCANCODE_RETURN;
        s->key[PS2_ACT_START][1]    = SDL_SCANCODE_ESCAPE;
        s->key[PS2_ACT_SELECT][0]   = SDL_SCANCODE_RSHIFT;
        s->key[PS2_ACT_UP][0]       = SDL_SCANCODE_UP;
        s->key[PS2_ACT_DOWN][0]     = SDL_SCANCODE_DOWN;
        s->key[PS2_ACT_LEFT][0]     = SDL_SCANCODE_LEFT;
        s->key[PS2_ACT_RIGHT][0]    = SDL_SCANCODE_RIGHT;
        s->key[PS2_ACT_CROSS][0]    = SDL_SCANCODE_X;
        s->key[PS2_ACT_SQUARE][0]   = SDL_SCANCODE_Z;
        s->key[PS2_ACT_CIRCLE][0]   = SDL_SCANCODE_S;
        s->key[PS2_ACT_TRIANGLE][0] = SDL_SCANCODE_A;
        s->key[PS2_ACT_L1][0]       = SDL_SCANCODE_Q;
        s->key[PS2_ACT_R1][0]       = SDL_SCANCODE_E;
        s->key[PS2_ACT_L2][0]       = SDL_SCANCODE_1;
        s->key[PS2_ACT_R2][0]       = SDL_SCANCODE_3;
        s->key[PS2_ACT_LS_UP][0]    = SDL_SCANCODE_W;
        s->key[PS2_ACT_LS_UP][1]    = SDL_SCANCODE_KP_8;
        s->key[PS2_ACT_LS_DOWN][0]  = SDL_SCANCODE_KP_2;
        s->key[PS2_ACT_LS_LEFT][0]  = SDL_SCANCODE_KP_4;
        s->key[PS2_ACT_LS_RIGHT][0] = SDL_SCANCODE_KP_6;
        s->key[PS2_ACT_RS_UP][0]    = PS2_KEYBIND_MOUSEDIR(PS2_MOUSE_Y, 0);
        s->key[PS2_ACT_RS_DOWN][0]  = PS2_KEYBIND_MOUSEDIR(PS2_MOUSE_Y, 1);
        s->key[PS2_ACT_RS_LEFT][0]  = PS2_KEYBIND_MOUSEDIR(PS2_MOUSE_X, 0);
        s->key[PS2_ACT_RS_RIGHT][0] = PS2_KEYBIND_MOUSEDIR(PS2_MOUSE_X, 1);
    }
    if (pad) {
        memset(s->pad, 0, sizeof s->pad);
        s->pad[PS2_ACT_CROSS][0]    = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_SOUTH);
        s->pad[PS2_ACT_CIRCLE][0]   = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_EAST);
        s->pad[PS2_ACT_SQUARE][0]   = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_WEST);
        s->pad[PS2_ACT_TRIANGLE][0] = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_NORTH);
        s->pad[PS2_ACT_SELECT][0]   = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_BACK);
        s->pad[PS2_ACT_START][0]    = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_START);
        s->pad[PS2_ACT_L3][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_LEFT_STICK);
        s->pad[PS2_ACT_R3][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
        s->pad[PS2_ACT_L1][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        s->pad[PS2_ACT_R1][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        s->pad[PS2_ACT_UP][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_UP);
        s->pad[PS2_ACT_DOWN][0]     = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        s->pad[PS2_ACT_LEFT][0]     = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        s->pad[PS2_ACT_RIGHT][0]    = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
        s->pad[PS2_ACT_L2][0] = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 1);
        s->pad[PS2_ACT_R2][0] = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 1);
        s->pad[PS2_ACT_LS_UP][0]    = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFTY, 0);
        s->pad[PS2_ACT_LS_DOWN][0]  = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFTY, 1);
        s->pad[PS2_ACT_LS_LEFT][0]  = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFTX, 0);
        s->pad[PS2_ACT_LS_RIGHT][0] = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFTX, 1);
        s->pad[PS2_ACT_RS_UP][0]    = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHTY, 0);
        s->pad[PS2_ACT_RS_DOWN][0]  = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHTY, 1);
        s->pad[PS2_ACT_RS_LEFT][0]  = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHTX, 0);
        s->pad[PS2_ACT_RS_RIGHT][0] = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHTX, 1);
    }
}

typedef struct {
    int internal_res, tex_filter, anisotropy, deinterlace, fxaa, scale_filter;
    float sharpen;
} preset_def;

static const preset_def presets[4] = {
     { 1, PS2_TEXFILTER_GAME,  0, 1, 0, PS2_SCALE_BILINEAR, 0.00f },
     { 2, PS2_TEXFILTER_GAME,  4, 1, 0, PS2_SCALE_BILINEAR, 0.00f },
     { 3, PS2_TEXFILTER_GAME,  8, 1, 0, PS2_SCALE_SHARP,    0.20f },
     { 4, PS2_TEXFILTER_GAME, 16, 1, 0, PS2_SCALE_SHARP,    0.20f },
};

void ps2_settings_apply_preset(ps2_settings *s, int preset) {
    const preset_def *p;
    if (preset < 0 || preset > PS2_PRESET_ULTRA) return;
    p = &presets[preset];
    s->preset       = preset;
    s->internal_res = p->internal_res;
    s->tex_filter   = p->tex_filter;
    s->anisotropy   = p->anisotropy;
    s->deinterlace  = p->deinterlace;
    s->fxaa         = p->fxaa;
    s->scale_filter = p->scale_filter;
    s->sharpen      = p->sharpen;
}

int ps2_settings_preset_matches(const ps2_settings *s) {
    for (int i = 0; i <= PS2_PRESET_ULTRA; i++) {
        const preset_def *p = &presets[i];
        if (s->internal_res == p->internal_res
            && s->tex_filter == p->tex_filter && s->anisotropy == p->anisotropy
            && s->deinterlace == p->deinterlace
            && s->fxaa == p->fxaa && s->scale_filter == p->scale_filter
            && fabsf(s->sharpen - p->sharpen) < 0.005f)
            return i;
    }
    return PS2_PRESET_CUSTOM;
}

void ps2_settings_defaults(ps2_settings *s) {
    memset(s, 0, sizeof *s);
    ps2_settings_apply_preset(s, PS2_PRESET_LOW);
    s->brightness = 0.0f;
    s->contrast = 1.0f;
    s->gamma = 1.0f;
    s->saturation = 1.0f;
    s->window_mode = PS2_WIN_WINDOWED;
    s->fullscreen_type = PS2_WIN_BORDERLESS;
    s->window_w = 1280;
    s->window_h = 896;
    s->aspect = PS2_ASPECT_AUTO;
    s->aspect_custom = 16.0f / 9.0f;
    s->present_mode = PS2_PRESENT_MAILBOX;
    s->ui_scale = 1.0f;
    s->block_input_in_menu = 1;
    ps2_settings_default_bindings(s, 1, 1);
    s->deadzone = 0.0f;
    s->axis_scale = 1.33f;
    s->button_deadzone = 0.0f;
    s->mouse_sens = 1.0f;
    s->mouse_min = 0.0f;
    s->subs_on = 1;
    s->subs_scale = 1.0f;
    snprintf(s->language, sizeof s->language, "es");
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}
static int clampi(int v, int lo, int hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

static void sanitize(ps2_settings *s) {
    s->renderer = clampi(s->renderer, PS2_RENDER_GPU, PS2_RENDER_CPU);
    s->internal_res = clampi(s->internal_res, 0, PS2_INTERNAL_RES_MAX);
    s->tex_filter = clampi(s->tex_filter, 0, 2);
    if (s->anisotropy != 0 && s->anisotropy != 2 && s->anisotropy != 4
        && s->anisotropy != 8 && s->anisotropy != 16)
        s->anisotropy = 0;
    s->deinterlace = s->deinterlace != 0;
    s->fxaa = s->fxaa != 0;
    s->sharpen = clampf(s->sharpen, 0.0f, 1.0f);
    s->scale_filter = clampi(s->scale_filter, 0, 2);
    s->brightness = clampf(s->brightness, -0.5f, 0.5f);
    s->contrast = clampf(s->contrast, 0.5f, 1.5f);
    s->gamma = clampf(s->gamma, 0.5f, 2.0f);
    s->saturation = clampf(s->saturation, 0.0f, 2.0f);
    s->window_mode = clampi(s->window_mode, 0, 2);
    if (s->fullscreen_type != PS2_WIN_EXCLUSIVE) s->fullscreen_type = PS2_WIN_BORDERLESS;
    s->window_w = clampi(s->window_w, 320, 16384);
    s->window_h = clampi(s->window_h, 224, 16384);
    s->fs_w = clampi(s->fs_w, 0, 16384);
    s->fs_h = clampi(s->fs_h, 0, 16384);
    s->fs_hz = clampf(s->fs_hz, 0.0f, 1000.0f);
    s->aspect = clampi(s->aspect, 0, 4);
    s->aspect_custom = clampf(s->aspect_custom, 0.5f, 4.0f);
    s->integer_scale = s->integer_scale != 0;
    s->present_mode = clampi(s->present_mode, 0, 3);
    s->fps_limit = clampi(s->fps_limit, 0, 1000);
    s->show_fps = s->show_fps != 0;
    s->ui_scale = clampf(s->ui_scale, 0.5f, 3.0f);
    s->block_input_in_menu = s->block_input_in_menu != 0;
    s->input_device = clampi(s->input_device, PS2_INPUT_CONTROLLER, PS2_INPUT_KEYBOARD);
    for (int a = 0; a < PS2_ACT_COUNT; a++)
        for (int k = 0; k < PS2_BIND_SLOTS; k++) {
            if ((s->key[a][k] < 0 || s->key[a][k] >= SDL_SCANCODE_COUNT)
                && !PS2_KEYBIND_IS_MOUSE(s->key[a][k]) && !PS2_KEYBIND_IS_MOUSEBTN(s->key[a][k]))
                s->key[a][k] = 0;
            if (s->pad[a][k] < 0 || s->pad[a][k] > 0x1FF) s->pad[a][k] = 0;
        }
    s->deadzone = clampf(s->deadzone, 0.0f, 1.0f);
    s->axis_scale = clampf(s->axis_scale, 0.01f, 2.0f);
    s->button_deadzone = clampf(s->button_deadzone, 0.0f, 1.0f);
    s->invert[0] = clampi(s->invert[0], 0, 3);
    s->invert[1] = clampi(s->invert[1], 0, 3);
    s->mouse_sens = clampf(s->mouse_sens, 0.05f, 5.0f);
    s->mouse_min = clampf(s->mouse_min, 0.0f, 0.9f);
    s->subs_on = s->subs_on != 0;
    s->subs_scale = clampf(s->subs_scale, 0.5f, 2.0f);
    s->voices = clampi(s->voices, PS2_VOICES_SPANISH, PS2_VOICES_JAPANESE);
}

typedef struct {
    const char *section, *key;
    char type;
    size_t off;
    const char *comment;
} cfg_field;

#define FI(sec, k, m, c) { sec, k, 'i', offsetof(ps2_settings, m), c }
#define FF(sec, k, m, c) { sec, k, 'f', offsetof(ps2_settings, m), c }
#define FS(sec, k, m, c) { sec, k, 's', offsetof(ps2_settings, m), c }
#define FK(sec, k, m, c) { sec, k, 'k', offsetof(ps2_settings, m), c }

static const cfg_field fields[] = {
    FS("game", "spanish_disc", es_disc, "Forbidden Siren, PAL Spain (SCES-52330): an ISO or an extracted folder"),
    FI("game", "voices", voices, "0 Spanish, 1 Japanese (needs the Japanese disc and the overlay)"),
    FS("game", "japanese_disc", jp_disc, "SIREN, Japan (SCPS-15053) ISO"),
    FS("game", "undub_overlay", overlay, "written by the launcher (tools/overlay.py build); empty = undub.ovl next to this file"),
    FS("game", "subtitles", subs_file, "subtitle table; empty = subs/es.tsv of the repository"),
    FI("graphics", "renderer", renderer, "0 GPU, 1 CPU (Vulkan on the processor: Mesa's lavapipe)"),
    FI("graphics", "preset", preset, "0 low, 1 medium, 2 high, 3 ultra, 4 custom"),
    FI("graphics", "internal_resolution", internal_res, "0 auto (cover the window), 1 native 640x448, 2..8 times that"),
    FI("graphics", "texture_filter", tex_filter, "0 as the game asks, 1 force nearest, 2 force bilinear"),
    FI("graphics", "anisotropy", anisotropy, "0 off, 2, 4, 8 or 16"),
    FI("graphics", "deinterlace", deinterlace, "1 weave the two fields into whole frames"),
    FI("graphics", "scale_filter", scale_filter, "0 nearest, 1 bilinear, 2 sharp bilinear"),
    FI("postfx", "fxaa", fxaa, "1 on"),
    FF("postfx", "sharpen", sharpen, "0..1"),
    FF("postfx", "brightness", brightness, "-0.5..0.5"),
    FF("postfx", "contrast", contrast, "0.5..1.5"),
    FF("postfx", "gamma", gamma, "0.5..2.0"),
    FF("postfx", "saturation", saturation, "0..2"),
    FI("display", "window_mode", window_mode, "0 windowed, 1 borderless fullscreen, 2 exclusive fullscreen"),
    FI("display", "fullscreen_type", fullscreen_type, "what F11 enters: 1 borderless, 2 exclusive"),
    FI("display", "window_width", window_w, "windowed size in pixels"),
    FI("display", "window_height", window_h, ""),
    FI("display", "fullscreen_width", fs_w, "exclusive fullscreen; 0 = desktop resolution"),
    FI("display", "fullscreen_height", fs_h, ""),
    FF("display", "fullscreen_refresh", fs_hz, "Hz; 0 = desktop refresh rate"),
    FI("display", "aspect", aspect, "0 stretch to window, 1 auto (the game's 4:3), 2 4:3, 3 16:9, 4 custom"),
    FF("display", "aspect_custom", aspect_custom, "width / height"),
    FI("display", "integer_scale", integer_scale, "1 whole-number scaling only"),
    FI("display", "present_mode", present_mode, "0 mailbox, 1 vsync (fifo), 2 immediate, 3 adaptive vsync"),
    FI("display", "fps_limit", fps_limit, "0 off"),
    FI("display", "show_fps", show_fps, "1 on"),
    FF("display", "menu_scale", ui_scale, "0.5..3"),
    FI("input", "block_game_input_in_menu", block_input_in_menu, "1 on"),
    FI("input", "device", input_device, "the one that moves the game: 0 the chosen controller (keyboard and mouse while none is connected), 1 keyboard and mouse"),
    FF("analog", "deadzone", deadzone, "PCSX2 Analog Deadzone, both sticks, 0..1"),
    FF("analog", "axis_scale", axis_scale, "PCSX2 Analog Sensitivity, 0.01..2 (default 1.33)"),
    FF("analog", "button_deadzone", button_deadzone, "PCSX2 Button/Trigger Deadzone, 0..1"),
    FI("analog", "invert_left", invert[0], "0 none, 1 left/right, 2 up/down, 3 both"),
    FI("analog", "invert_right", invert[1], "0 none, 1 left/right, 2 up/down, 3 both"),
    FF("mouse", "sensitivity", mouse_sens, "0.05..5; 1 = full stick 500 counts from the centre"),
    FF("mouse", "min_response", mouse_min, "0..0.9; stick travel the mouse starts at once it leaves the centre"),
    FK("ui", "language", language, "es (Spanish, the only language for now)"),
    FI("subtitles", "enabled", subs_on, "1 draw the subtitles"),
    FF("subtitles", "size", subs_scale, "0.5..2; 1 = 4.8% of the window height"),
};

void ps2_settings_disable_file(void) {
    const char *e = getenv("PS2_SETTINGS_FILE");
    cfg_file_disabled = !(e && *e);
}

const char *ps2_settings_path(void) {
    if (!cfg_path[0]) {
        const char *e = getenv("PS2_SETTINGS_FILE");
        const char *base = SDL_GetBasePath();
        if (e && *e) snprintf(cfg_path, sizeof cfg_path, "%s", e);
        else snprintf(cfg_path, sizeof cfg_path, "%ssiren_settings.ini", base ? base : "");
    }
    return cfg_path;
}

static char *trim(char *p) {
    char *e;
    while (*p == ' ' || *p == '\t') p++;
    e = p + strlen(p);
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
        *--e = 0;
    return p;
}

static void log_summary(const char *source) {
    static const char *const presets_n[] = { "low", "medium", "high", "ultra", "custom" };
    static const char *const win_n[] = { "windowed", "borderless", "exclusive" };
    static const char *const present_n[] = { "mailbox", "fifo", "immediate", "fifo-relaxed" };
    ps2_log("settings: %s -- preset %s, internal resolution %s%d, texture filter %d, "
            "anisotropy %d, %s %dx%d, aspect %d, present %s, fps limit %d",
            source, presets_n[ps2_cfg.preset], ps2_cfg.internal_res ? "" : "auto ",
            ps2_cfg.internal_res, ps2_cfg.tex_filter, ps2_cfg.anisotropy,
            win_n[ps2_cfg.window_mode], ps2_cfg.window_w, ps2_cfg.window_h, ps2_cfg.aspect,
            present_n[ps2_cfg.present_mode], ps2_cfg.fps_limit);
}

void ps2_settings_load(void) {
    char line[PS2_PATH_MAX + 128], section[64] = "";
    FILE *f;
    ps2_settings_defaults(&ps2_cfg);
    if (cfg_file_disabled) return;
    f = fopen(ps2_settings_path(), "r");
    if (!f) {
        log_summary("no settings file, defaults");
        return;
    }
    while (fgets(line, sizeof line, f)) {
        char *p, *eq, *key, *val, *c;
        p = trim(line);
        if (*p == ';' || *p == '#') continue;
        for (c = p; *c; c++)
            if ((*c == ';' || *c == '#') && (c[-1] == ' ' || c[-1] == '\t')) {
                *c = 0;
                break;
            }
        p = trim(p);
        if (!*p) continue;
        if (*p == '[') {
            char *e = strchr(p, ']');
            if (e) { *e = 0; snprintf(section, sizeof section, "%s", p + 1); }
            continue;
        }
        eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        key = trim(p);
        val = trim(eq + 1);
        if (!strcmp(section, "keyboard") || !strcmp(section, "controller")) {
            int act, a = 0, b = 0;
            for (act = 0; act < PS2_ACT_COUNT; act++)
                if (!strcmp(key, act_keys[act])) break;
            if (act == PS2_ACT_COUNT) continue;
            if (sscanf(val, "%d %d", &a, &b) < 1) continue;
            if (section[0] == 'k') { ps2_cfg.key[act][0] = a; ps2_cfg.key[act][1] = b; }
            else                   { ps2_cfg.pad[act][0] = a; ps2_cfg.pad[act][1] = b; }
            continue;
        }
        if (!strcmp(section, "analog")) {
            static const char *const old_invert[4] = {
                "left_invert_x", "left_invert_y", "right_invert_x", "right_invert_y",
            };
            int i = 0;
            while (i < 4 && strcmp(key, old_invert[i])) i++;
            if (i < 4) {
                if (atoi(val)) ps2_cfg.invert[i / 2] |= 1 << (i % 2);
                continue;
            }
        }
        for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) {
            if (strcmp(fields[i].section, section) || strcmp(fields[i].key, key)) continue;
            if (fields[i].type == 'i') *(int *)((char *)&ps2_cfg + fields[i].off) = atoi(val);
            else if (fields[i].type == 's') ps2_settings_set_path((char *)&ps2_cfg + fields[i].off, val);
            else if (fields[i].type == 'k') snprintf((char *)&ps2_cfg + fields[i].off, sizeof ps2_cfg.language, "%s", val);
            else *(float *)((char *)&ps2_cfg + fields[i].off) = strtof(val, NULL);
            break;
        }
    }
    fclose(f);
    sanitize(&ps2_cfg);
    ps2_cfg.preset = ps2_settings_preset_matches(&ps2_cfg);
    ps2_log("settings: loaded %s", ps2_settings_path());
    log_summary("in use");
}

void ps2_settings_save(void) {
    char tmp[1100];
    const char *path;
    const char *last = "";
    FILE *f;
    if (cfg_file_disabled) return;
    atomic_store(&cfg_save_pending, 0);
    path = ps2_settings_path();
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "w");
    if (!f) { ps2_log("settings: cannot write %s", tmp); return; }
    fprintf(f, "# Forbidden Siren recompiled -- settings.\n"
               "# Written by the launcher and the in-game menu (F4).  Hand edits are\n"
               "# kept as long as each line stays key = value; unknown keys are ignored.\n");
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) {
        const cfg_field *fd = &fields[i];
        char val[32];
        if (strcmp(last, fd->section)) {
            fprintf(f, "\n[%s]\n", fd->section);
            last = fd->section;
        }
        if (fd->type == 's') {
            fprintf(f, "; %s\n%-26s = %s\n", fd->comment, fd->key, (const char *)&ps2_cfg + fd->off);
            continue;
        }
        if (fd->type == 'k') snprintf(val, sizeof val, "%s", (const char *)&ps2_cfg + fd->off);
        else if (fd->type == 'i') snprintf(val, sizeof val, "%d", *(int *)((char *)&ps2_cfg + fd->off));
        else snprintf(val, sizeof val, "%.6f", (double)*(float *)((char *)&ps2_cfg + fd->off));
        if (fd->comment[0]) fprintf(f, "%-26s = %-10s ; %s\n", fd->key, val, fd->comment);
        else fprintf(f, "%-26s = %s\n", fd->key, val);
    }
    fprintf(f, "\n[keyboard]\n; action = primary secondary: SDL scancode, 1024 | axis << 1 | positive"
               " for mouse motion (axis 0 x, 1 y), or 1280 + mouse button (1 left, 2 middle, 3 right,"
               " 4 and 5 the side ones); 0 = unbound\n");
    for (int a = 0; a < PS2_ACT_COUNT; a++)
        fprintf(f, "%-26s = %3d %3d    ; %s, %s\n", act_keys[a], ps2_cfg.key[a][0],
                ps2_cfg.key[a][1], ps2_key_name(ps2_cfg.key[a][0]),
                ps2_key_name(ps2_cfg.key[a][1]));
    fprintf(f, "\n[controller]\n; action = primary secondary: 1 + SDL button, or 256 | axis << 1 | positive\n");
    for (int a = 0; a < PS2_ACT_COUNT; a++)
        fprintf(f, "%-26s = %3d %3d    ; %s, %s\n", act_keys[a], ps2_cfg.pad[a][0],
                ps2_cfg.pad[a][1], ps2_padbind_name(ps2_cfg.pad[a][0]),
                ps2_padbind_name(ps2_cfg.pad[a][1]));
    if (fclose(f) != 0) { ps2_log("settings: write to %s failed", tmp); return; }
    remove(path);
    if (rename(tmp, path) != 0) ps2_log("settings: cannot replace %s", path);
}

int ps2_settings_save_pending(void) { return atomic_load(&cfg_save_pending); }

void ps2_settings_set_path(char *dst, const char *src) {
    snprintf(dst, PS2_PATH_MAX, "%s", src ? src : "");
}

const char *ps2_settings_overlay_path(void) {
    static char path[PS2_PATH_MAX + 16];
    const char *cfg = ps2_settings_path();
    const char *slash;
    if (ps2_cfg.overlay[0]) return ps2_cfg.overlay;
    slash = strrchr(cfg, '/');
    if (!slash) return "undub.ovl";
    snprintf(path, sizeof path, "%.*sundub.ovl", (int)(slash - cfg + 1), cfg);
    return path;
}

const char *ps2_share_dir(void) {
    const char *e = getenv("PS2_SHARE_DIR");
    return e && *e ? e : PS2_REPO_DIR;
}

const char *ps2_settings_subs_path(void) {
    static char path[PS2_PATH_MAX + 16];
    if (ps2_cfg.subs_file[0]) return ps2_cfg.subs_file;
    snprintf(path, sizeof path, "%s/subs/es.tsv", ps2_share_dir());
    return path;
}

void ps2_settings_touch(int dirty) {
    if (dirty & PS2_CFG_SAVE) atomic_store(&cfg_save_pending, 1);
    atomic_fetch_or(&cfg_dirty, dirty);
}

int ps2_settings_take_dirty(void) { return atomic_exchange(&cfg_dirty, 0); }

float ps2_pad_axis_value(int raw, int positive) {
    float v = (float)raw / (raw < 0 ? 32768.0f : 32767.0f);
    return clampf(positive ? v : -v, 0.0f, 1.0f);
}

void ps2_pad_stick(float deadzone, float axis_scale, int invert, const float v[4],
                   unsigned char *x, unsigned char *y) {
    unsigned raw[4], px, nx, py, ny;
    int dx, dy;
    for (int i = 0; i < 4; i++)
        raw[i] = (unsigned char)clampf(v[i] * axis_scale * 255.0f, 0.0f, 255.0f);
    px = raw[invert & 1 ? 2 : 3];
    nx = raw[invert & 1 ? 3 : 2];
    py = raw[invert & 2 ? 0 : 1];
    ny = raw[invert & 2 ? 1 : 0];
    dx = (int)px - (int)nx;
    dy = (int)py - (int)ny;
#define MERGE(d) ((d) > 0 ? 127u + ((unsigned)(d) + 1u) / 2u : 127u - (unsigned)(-(d)) / 2u)
    *x = (unsigned char)MERGE(dx);
    *y = (unsigned char)MERGE(dy);
#undef MERGE
    if (deadzone > 0.0f) {
        float fx = (float)dx / 255.0f;
        float fy = (float)dy / 255.0f;
        if (fx != 0.0f || fy != 0.0f) {
            float theta = atan2f(fy, fx);
            float dzx = cosf(theta) * deadzone, dzy = sinf(theta) * deadzone;
            int in_x = fx < 0.0f ? fx > dzx : fx <= dzx;
            int in_y = fy < 0.0f ? fy > dzy : fy <= dzy;
            if (in_x && in_y) *x = *y = 127;
        }
    }
}

int ps2_pad_trigger(float button_deadzone, float value, unsigned char *pressure) {
    float s = clampf(value, 0.0f, 1.0f);
    float d = button_deadzone > 0.0f && s < button_deadzone ? 0.0f : s;
    *pressure = (unsigned char)(d * 255.0f);
    return d > 0.0f;
}

int ps2_pad_button(float button_deadzone, float value) {
    return (value < button_deadzone ? 0.0f : value) > 0.0f;
}

void ps2_mouse_look_move(float pos[2], float dx, float dy, float sensitivity) {
    const float k = sensitivity / PS2_MOUSE_FULL_TRAVEL;
    float x = pos[0] + dx * k, y = pos[1] + dy * k;
    const float r = sqrtf(x * x + y * y);
    if (r > 1.0f) { x /= r; y /= r; }
    pos[0] = x;
    pos[1] = y;
}

float ps2_mouse_axis_value(float pos, int positive, float min_response) {
    const float s = positive ? pos : -pos;
    if (s < PS2_MOUSE_REST) return 0.0f;
    return clampf(min_response + (1.0f - min_response) * s, 0.0f, 1.0f);
}

int ps2_settings_mouse_bound(const ps2_settings *s) {
    for (int a = 0; a < PS2_ACT_COUNT; a++)
        for (int k = 0; k < PS2_BIND_SLOTS; k++)
            if (PS2_KEYBIND_IS_MOUSE(s->key[a][k])) return 1;
    return 0;
}

static unsigned stick_single_source(unsigned pos, unsigned neg) {
    return pos != 0 ? 127u + (pos + 1u) / 2u : 127u - neg / 2u;
}

int ps2_input_selftest(void) {
    int bad = 0;
    for (int i = 0; i <= 255; i++) {
        const float f = (float)i / 255.0f;
        for (int dir = 0; dir < 4; dir++) {
            float v[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            unsigned char x, y;
            unsigned raw = (unsigned char)clampf(f * 255.0f, 0.0f, 255.0f);
            v[dir] = f;
            ps2_pad_stick(0.0f, 1.0f, 0, v, &x, &y);
            const unsigned want_x = dir == 2 ? stick_single_source(0, raw)
                                  : dir == 3 ? stick_single_source(raw, 0) : 127u;
            const unsigned want_y = dir == 0 ? stick_single_source(0, raw)
                                  : dir == 1 ? stick_single_source(raw, 0) : 127u;
            if (x != want_x || y != want_y) {
                if (bad++ < 8)
                    printf("input-test: one source, direction %d at %d gives (%u,%u), not (%u,%u)\n",
                           dir, i, x, y, want_x, want_y);
            }
        }
    }
    {
        const float rest = 128.0f / 32767.0f;
        float v[4] = { 1.0f, rest, 1.0f, rest };
        unsigned char x, y;
        ps2_pad_stick(0.0f, 1.33f, 0, v, &x, &y);
        if (x > 1 || y > 1) {
            printf("input-test: a key held against a resting stick gives (%u,%u), not about (0,0)\n", x, y);
            bad++;
        }
        v[0] = v[2] = rest;
        v[1] = v[3] = 1.0f;
        ps2_pad_stick(0.0f, 1.33f, 0, v, &x, &y);
        if (x < 254 || y < 254) {
            printf("input-test: the opposite keys give (%u,%u), not about (255,255)\n", x, y);
            bad++;
        }
    }
    {
        static const struct { float dx, dy, sens, x, y; } M[] = {
            {  250.0f,    0.0f, 1.0f,  0.5f,     0.0f     },
            {    0.0f,    0.0f, 1.0f,  0.5f,     0.0f     },
            {  750.0f,    0.0f, 1.0f,  1.0f,     0.0f     },
            { -500.0f,    0.0f, 1.0f,  0.0f,     0.0f     },
            {    0.0f, -250.0f, 2.0f,  0.0f,    -1.0f     },
            {    0.0f,  500.0f, 1.0f,  0.0f,     0.0f     },
            { 1000.0f, 1000.0f, 1.0f,  0.70711f, 0.70711f },
            { -353.553f, -353.553f, 1.0f, 0.0f,  0.0f     },
        };
        float pos[2] = { 0.0f, 0.0f };
        for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) {
            ps2_mouse_look_move(pos, M[i].dx, M[i].dy, M[i].sens);
            if (fabsf(pos[0] - M[i].x) > 1e-3f || fabsf(pos[1] - M[i].y) > 1e-3f) {
                printf("input-test: mouse step %zu leaves the stick at (%.4f,%.4f), not (%.4f,%.4f)\n",
                       i, (double)pos[0], (double)pos[1], (double)M[i].x, (double)M[i].y);
                bad++;
            }
        }
        static const struct { float pos; int positive; float min, want; } C[] = {
            {  0.0f,  1, 0.0f, 0.0f },
            {  0.0f,  1, 0.3f, 0.0f },
            {  0.01f, 1, 0.3f, 0.0f },
            {  0.5f,  1, 0.0f, 0.5f },
            {  0.5f,  0, 0.0f, 0.0f },
            { -0.5f,  0, 0.0f, 0.5f },
            {  0.5f,  1, 0.2f, 0.6f },
            {  1.0f,  1, 0.5f, 1.0f },
        };
        for (size_t i = 0; i < sizeof C / sizeof C[0]; i++) {
            const float got = ps2_mouse_axis_value(C[i].pos, C[i].positive, C[i].min);
            if (fabsf(got - C[i].want) > 1e-5f) {
                printf("input-test: mouse stick at %.2f (%s side, minimum %.2f) gives %.5f, not %.5f\n",
                       (double)C[i].pos, C[i].positive ? "positive" : "negative",
                       (double)C[i].min, (double)got, (double)C[i].want);
                bad++;
            }
        }
    }
    {
        ps2_settings s;
        ps2_settings_defaults(&s);
        if (!ps2_settings_mouse_bound(&s)
            || s.key[PS2_ACT_RS_LEFT][0] != PS2_KEYBIND_MOUSEDIR(PS2_MOUSE_X, 0)
            || s.key[PS2_ACT_RS_DOWN][0] != PS2_KEYBIND_MOUSEDIR(PS2_MOUSE_Y, 1)) {
            printf("input-test: the default keyboard does not move the right stick with the mouse\n");
            bad++;
        }
        if (s.key[PS2_ACT_START][1] != SDL_SCANCODE_ESCAPE) {
            printf("input-test: Esc is not Start on the default keyboard\n");
            bad++;
        }
        s.key[PS2_ACT_RS_UP][1] = PS2_KEYBIND_MOUSEDIR(PS2_MOUSE_Y, 1);
        s.key[PS2_ACT_CROSS][1] = 0x404;
        s.key[PS2_ACT_SQUARE][1] = SDL_SCANCODE_COUNT;
        s.key[PS2_ACT_R1][1] = PS2_KEYBIND_MOUSEBTN(SDL_BUTTON_LEFT);
        s.key[PS2_ACT_L1][1] = PS2_KEYBIND_MOUSEBTN(SDL_BUTTON_X2);
        s.key[PS2_ACT_R2][1] = PS2_KEYBIND_MOUSE_BUTTON;
        s.key[PS2_ACT_L2][1] = PS2_KEYBIND_MOUSEBTN(6);
        sanitize(&s);
        if (s.key[PS2_ACT_RS_UP][1] != PS2_KEYBIND_MOUSEDIR(PS2_MOUSE_Y, 1)
            || s.key[PS2_ACT_R1][1] != PS2_KEYBIND_MOUSEBTN(SDL_BUTTON_LEFT)
            || s.key[PS2_ACT_L1][1] != PS2_KEYBIND_MOUSEBTN(SDL_BUTTON_X2)
            || s.key[PS2_ACT_R2][1] != 0 || s.key[PS2_ACT_L2][1] != 0
            || s.key[PS2_ACT_CROSS][1] != 0 || s.key[PS2_ACT_SQUARE][1] != 0) {
            printf("input-test: sanitize keeps a bad code or drops a mouse binding\n");
            bad++;
        }
        for (int a = 0; a < PS2_ACT_COUNT; a++)
            for (int k = 0; k < PS2_BIND_SLOTS; k++) s.key[a][k] = 0;
        if (ps2_settings_mouse_bound(&s)) {
            printf("input-test: an empty keyboard still counts as using the mouse\n");
            bad++;
        }
    }
    printf("input-test: %s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
