#ifndef PS2_SETTINGS_H
#define PS2_SETTINGS_H

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS2_ACT_SELECT = 0, PS2_ACT_L3, PS2_ACT_R3, PS2_ACT_START,
    PS2_ACT_UP, PS2_ACT_RIGHT, PS2_ACT_DOWN, PS2_ACT_LEFT,
    PS2_ACT_L2, PS2_ACT_R2, PS2_ACT_L1, PS2_ACT_R1,
    PS2_ACT_TRIANGLE, PS2_ACT_CIRCLE, PS2_ACT_CROSS, PS2_ACT_SQUARE,
    PS2_ACT_LS_UP, PS2_ACT_LS_DOWN, PS2_ACT_LS_LEFT, PS2_ACT_LS_RIGHT,
    PS2_ACT_RS_UP, PS2_ACT_RS_DOWN, PS2_ACT_RS_LEFT, PS2_ACT_RS_RIGHT,
    PS2_ACT_COUNT
};
#define PS2_ACT_BUTTONS 16
#define PS2_BIND_SLOTS  2

#define PS2_PADBIND_AXIS          0x100
#define PS2_PADBIND_BUTTON(b)     ((int)(b) + 1)
#define PS2_PADBIND_AXISDIR(a, p) (PS2_PADBIND_AXIS | ((int)(a) << 1) | ((p) ? 1 : 0))

enum { PS2_MOUSE_X, PS2_MOUSE_Y };
#define PS2_KEYBIND_MOUSE          0x400
#define PS2_KEYBIND_MOUSEDIR(a, p) (PS2_KEYBIND_MOUSE | ((int)(a) << 1) | ((p) ? 1 : 0))
#define PS2_KEYBIND_IS_MOUSE(c)    (((c) & ~3) == PS2_KEYBIND_MOUSE)
#define PS2_KEYBIND_MOUSE_BUTTON   0x500
#define PS2_KEYBIND_MOUSEBTN(b)    (PS2_KEYBIND_MOUSE_BUTTON + (int)(b))
#define PS2_KEYBIND_IS_MOUSEBTN(c) ((c) > PS2_KEYBIND_MOUSE_BUTTON && (c) <= PS2_KEYBIND_MOUSEBTN(5))
#define PS2_MOUSE_FULL_TRAVEL      500.0f
#define PS2_MOUSE_REST             0.02f

enum { PS2_PRESET_LOW, PS2_PRESET_MEDIUM, PS2_PRESET_HIGH, PS2_PRESET_ULTRA,
       PS2_PRESET_CUSTOM };
enum { PS2_TEXFILTER_GAME, PS2_TEXFILTER_NEAREST, PS2_TEXFILTER_BILINEAR };
enum { PS2_SCALE_NEAREST, PS2_SCALE_BILINEAR, PS2_SCALE_SHARP };
enum { PS2_WIN_WINDOWED, PS2_WIN_BORDERLESS, PS2_WIN_EXCLUSIVE };
enum { PS2_ASPECT_STRETCH, PS2_ASPECT_AUTO, PS2_ASPECT_4_3, PS2_ASPECT_16_9,
       PS2_ASPECT_CUSTOM };
enum { PS2_PRESENT_MAILBOX, PS2_PRESENT_FIFO, PS2_PRESENT_IMMEDIATE,
       PS2_PRESENT_FIFO_RELAXED };
#define PS2_INTERNAL_RES_MAX 8
#define PS2_PATH_MAX 1024
enum { PS2_VOICES_SPANISH, PS2_VOICES_JAPANESE };
enum { PS2_RENDER_GPU, PS2_RENDER_CPU };
enum { PS2_INPUT_CONTROLLER, PS2_INPUT_KEYBOARD };

typedef struct ps2_settings {
    int   renderer;
    int   preset;
    int   internal_res;
    int   tex_filter;
    int   anisotropy;
    int   deinterlace;
    int   fxaa;
    float sharpen;
    int   scale_filter;
    float brightness;
    float contrast;
    float gamma;
    float saturation;
    int   window_mode;
    int   fullscreen_type;
    int   window_w, window_h;
    int   fs_w, fs_h;
    float fs_hz;
    int   aspect;
    float aspect_custom;
    int   integer_scale;
    int   present_mode;
    int   fps_limit;
    int   show_fps;
    float ui_scale;
    int   block_input_in_menu;
    int   input_device;
    int   key[PS2_ACT_COUNT][PS2_BIND_SLOTS];
    int   pad[PS2_ACT_COUNT][PS2_BIND_SLOTS];
    float deadzone;
    float axis_scale;
    float button_deadzone;
    int   invert[2];
    float mouse_sens;
    float mouse_min;
    int   subs_on;
    float subs_scale;
    int   voices;
    char  es_disc[PS2_PATH_MAX];
    char  jp_disc[PS2_PATH_MAX];
    char  overlay[PS2_PATH_MAX];
    char  subs_file[PS2_PATH_MAX];
    char  language[16];
} ps2_settings;

extern ps2_settings ps2_cfg;

enum { PS2_CFG_SWAPCHAIN = 1, PS2_CFG_WINDOW = 2, PS2_CFG_SAMPLER = 4,
       PS2_CFG_FPS = 8, PS2_CFG_SAVE = 16 };

void ps2_settings_defaults(ps2_settings *s);
void ps2_settings_default_bindings(ps2_settings *s, int keyboard, int pad);
void ps2_settings_apply_preset(ps2_settings *s, int preset);
int  ps2_settings_preset_matches(const ps2_settings *s);
void ps2_settings_load(void);
void ps2_settings_save(void);
int  ps2_settings_save_pending(void);
void ps2_settings_disable_file(void);
const char *ps2_settings_path(void);
const char *ps2_settings_overlay_path(void);
const char *ps2_settings_subs_path(void);
const char *ps2_share_dir(void);
void ps2_settings_set_path(char *dst, const char *src);
void ps2_settings_touch(int dirty);
int  ps2_settings_take_dirty(void);

const char *ps2_action_name(int act);
const char *ps2_key_name(int scancode);
const char *ps2_padbind_name(int code);

float ps2_pad_axis_value(int raw, int positive);
void  ps2_pad_stick(float deadzone, float axis_scale, int invert, const float v[4],
                    unsigned char *x, unsigned char *y);
int   ps2_pad_trigger(float button_deadzone, float value, unsigned char *pressure);
int   ps2_pad_button(float button_deadzone, float value);
void  ps2_mouse_look_move(float pos[2], float dx, float dy, float sensitivity);
float ps2_mouse_axis_value(float pos, int positive, float min_response);
int   ps2_settings_mouse_bound(const ps2_settings *s);
int   ps2_input_selftest(void);

#ifdef __cplusplus
}
#endif

#endif
