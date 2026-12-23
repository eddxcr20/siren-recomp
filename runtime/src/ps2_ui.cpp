#define IMGUI_DEFINE_MATH_OPERATORS
#include "ps2_ui.h"
#include "ps2_launcher_media.h"
#include "ps2_settings.h"
#include "ps2_subs.h"
#include "ps2_vfs.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" void ps2_log(const char *fmt, ...);

namespace {

bool g_init, g_visible;
SDL_Window *g_window;
float g_max_aniso;
float g_dpi = 1.0f;
VkFormat g_color_format;

enum { CAP_NONE, CAP_KEY, CAP_PAD };
int g_cap = CAP_NONE, g_cap_act, g_cap_slot;
bool g_cap_armed;
Uint64 g_cap_start;
Sint16 g_cap_base[SDL_GAMEPAD_AXIS_COUNT];

enum Page { PAGE_PLAY, PAGE_GRAPHICS, PAGE_SUBTITLES, PAGE_CONTROLS, PAGE_GAME, PAGE_COUNT };
const char *const PAGE_NAMES[PAGE_COUNT] = { "Play", "Graphics", "Subtitles", "Controls", "Game files" };
int g_page = PAGE_PLAY;
int g_menu_page = PAGE_GRAPHICS;
enum { CTRL_KEYBOARD, CTRL_CONTROLLER, CTRL_ANALOG };
int g_ctrl_tab = CTRL_KEYBOARD;

std::atomic<int> g_launch{PS2_LAUNCH_OFF};
bool g_launch_wanted, g_launch_focus;

struct DiscCheck { char path[PS2_PATH_MAX]; int rc = 1; char serial[16]; };
DiscCheck g_es_check, g_jp_check;
char g_ovl_key[3 * PS2_PATH_MAX + 16];
bool g_ovl_ok;
int g_build_seen = PS2_BUILD_IDLE;
const char *const ES_SERIAL = "SCES_523.30";
const char *const JP_SERIAL = "SCPS_150.53";

enum { PICK_ES = 1, PICK_JP = 2 };
std::atomic<int> g_pick_ready{0};
std::atomic<int> g_pick_target{0};
char g_pick_path[PS2_PATH_MAX];
bool g_pick_open;
char g_pick_error[256];

const char *g_help_title, *g_help;
bool g_sub_preview;

ImFont *g_ui_font, *g_serif_font, *g_sub_font;
const float UI_FONT_PX = 17.0f;

ImTextureData *g_video_tex, *g_logo_tex;
unsigned g_video_serial;
float g_video_fade;

const ImVec4 TEXT(0.91f, 0.90f, 0.88f, 1.0f);
const ImVec4 MUTED(0.56f, 0.55f, 0.53f, 1.0f);
const ImVec4 FAINT(0.36f, 0.35f, 0.34f, 1.0f);
const ImVec4 ACCENT(0.70f, 0.15f, 0.12f, 1.0f);
const ImVec4 ACCENT_HI(0.80f, 0.20f, 0.16f, 1.0f);
const ImVec4 ACCENT_LO(0.56f, 0.11f, 0.09f, 1.0f);
const ImVec4 WARN(0.95f, 0.66f, 0.30f, 1.0f);
const ImU32 COL_BG = IM_COL32(16, 16, 17, 255);
const ImU32 COL_SIDEBAR = IM_COL32(21, 21, 22, 255);
const ImU32 COL_LINE = IM_COL32(44, 43, 43, 255);
const ImU32 COL_FIELD = IM_COL32(29, 29, 30, 255);
const ImU32 COL_FIELD_HI = IM_COL32(37, 36, 36, 255);
const ImU32 COL_KNOB_OFF = IM_COL32(58, 57, 57, 255);
const ImU32 COL_SELECTED = IM_COL32(66, 22, 18, 255);

float em() { return ImGui::GetFontSize(); }
ImU32 u32(const ImVec4 &c, float a = 1.0f) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * a)); }
float scaled(float px) { return px * ImGui::GetStyle().FontScaleMain * ImGui::GetStyle().FontScaleDpi; }

void check_vk(VkResult r) {
    if (r < 0) ps2_log("ui: Vulkan call failed (%d)", (int)r);
}

void changed(int dirty) { ps2_settings_touch(dirty | PS2_CFG_SAVE); }

void gfx_changed(int dirty) {
    ps2_cfg.preset = ps2_settings_preset_matches(&ps2_cfg);
    changed(dirty);
}

void apply_style() {
    ImGui::StyleColorsDark();
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowRounding = 0.0f;
    s.ChildRounding = 0.0f;
    s.FrameRounding = 4.0f;
    s.PopupRounding = 4.0f;
    s.GrabRounding = 3.0f;
    s.ScrollbarRounding = 4.0f;
    s.ScrollbarSize = 10.0f;
    s.WindowPadding = ImVec2(0.0f, 0.0f);
    s.FramePadding = ImVec2(11.0f, 7.0f);
    s.ItemSpacing = ImVec2(10.0f, 6.0f);
    s.ItemInnerSpacing = ImVec2(8.0f, 6.0f);
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 0.0f;
    s.PopupBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    ImVec4 *c = s.Colors;
    c[ImGuiCol_Text]                 = TEXT;
    c[ImGuiCol_TextDisabled]         = MUTED;
    c[ImGuiCol_WindowBg]             = ImGui::ColorConvertU32ToFloat4(COL_BG);
    c[ImGuiCol_ChildBg]              = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_PopupBg]              = ImVec4(0.10f, 0.10f, 0.10f, 0.99f);
    c[ImGuiCol_Border]               = ImVec4(0.24f, 0.23f, 0.23f, 1.0f);
    c[ImGuiCol_FrameBg]              = ImGui::ColorConvertU32ToFloat4(COL_FIELD);
    c[ImGuiCol_FrameBgHovered]       = ImGui::ColorConvertU32ToFloat4(COL_FIELD_HI);
    c[ImGuiCol_FrameBgActive]        = ImVec4(0.17f, 0.16f, 0.16f, 1.0f);
    c[ImGuiCol_Button]               = ImGui::ColorConvertU32ToFloat4(COL_FIELD);
    c[ImGuiCol_ButtonHovered]        = ImGui::ColorConvertU32ToFloat4(COL_FIELD_HI);
    c[ImGuiCol_ButtonActive]         = ImVec4(0.19f, 0.18f, 0.18f, 1.0f);
    c[ImGuiCol_Header]               = ImVec4(0.26f, 0.09f, 0.07f, 1.0f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(0.20f, 0.19f, 0.19f, 1.0f);
    c[ImGuiCol_HeaderActive]         = ImVec4(0.32f, 0.11f, 0.09f, 1.0f);
    c[ImGuiCol_CheckMark]            = ACCENT_HI;
    c[ImGuiCol_SliderGrab]           = ACCENT;
    c[ImGuiCol_SliderGrabActive]     = ACCENT_HI;
    c[ImGuiCol_Separator]            = ImGui::ColorConvertU32ToFloat4(COL_LINE);
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.22f, 0.22f, 0.22f, 1.0f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.30f, 0.30f, 0.30f, 1.0f);
    c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.36f, 0.36f, 0.36f, 1.0f);
    c[ImGuiCol_TextSelectedBg]       = ImVec4(0.70f, 0.15f, 0.12f, 0.40f);
    c[ImGuiCol_NavCursor]            = ACCENT_HI;
    c[ImGuiCol_ModalWindowDimBg]     = ImVec4(0.0f, 0.0f, 0.0f, 0.60f);
    c[ImGuiCol_PlotHistogram]        = ACCENT;
}

template <size_t N>
ImFont *load_first_font(const char *const (&paths)[N], const char *env, float px, const char *what) {
    ImGuiIO &io = ImGui::GetIO();
    for (int i = -1; i < (int)N; i++) {
        const char *path = i < 0 ? getenv(env) : paths[i];
        FILE *fp = path && *path ? fopen(path, "rb") : nullptr;
        if (!fp) continue;
        fclose(fp);
        ImFont *f = io.Fonts->AddFontFromFileTTF(path, px);
        if (!f) continue;
        ps2_log("ui: %s in %s", what, path);
        return f;
    }
    return nullptr;
}

void load_fonts() {
    static const char *const UI[] = {
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "C:\\Windows\\Fonts\\segoeui.ttf",
    };
    static const char *const SERIF[] = {
        "/usr/share/fonts/noto/NotoSerif-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSerif-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSerif.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
        "/usr/share/fonts/liberation/LiberationSerif-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSerif-Regular.ttf",
        "C:\\Windows\\Fonts\\georgia.ttf",
    };
    static const char *const SUBS[] = {
        "/usr/share/fonts/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "C:\\Windows\\Fonts\\arialbd.ttf",
    };
    g_ui_font = load_first_font(UI, "PS2_UI_FONT", UI_FONT_PX, "menus");
    if (!g_ui_font) g_ui_font = ImGui::GetIO().Fonts->AddFontDefault();
    g_serif_font = load_first_font(SERIF, "PS2_UI_SERIF_FONT", 32.0f, "headings");
    if (!g_serif_font) g_serif_font = g_ui_font;
    g_sub_font = load_first_font(SUBS, "PS2_SUBS_FONT", 32.0f, "subtitles");
    if (!g_sub_font) g_sub_font = g_ui_font;
    ImGui::GetStyle().FontSizeBase = UI_FONT_PX;
}

ImTextureData *make_texture(int w, int h, const uint8_t *rgba) {
    ImTextureData *t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, w, h);
    if (rgba) memcpy(t->GetPixels(), rgba, (size_t)w * (size_t)h * 4u);
    ImGui::RegisterUserTexture(t);
    return t;
}

void poll_media() {
    uint8_t *logo;
    int lw, lh;
    if (!g_logo_tex && ps2_lmedia_take_logo(&logo, &lw, &lh)) {
        g_logo_tex = make_texture(lw, lh, logo);
        free(logo);
    }
    if (!g_video_tex) g_video_tex = make_texture(PS2_LMEDIA_W, PS2_LMEDIA_H, nullptr);
    if (ps2_lmedia_take_frame((uint8_t *)g_video_tex->GetPixels(), &g_video_serial, &g_video_fade)
        && g_video_tex->Status == ImTextureStatus_OK) {
        g_video_tex->UpdateRect.x = g_video_tex->UpdateRect.y = 0;
        g_video_tex->UpdateRect.w = (unsigned short)PS2_LMEDIA_W;
        g_video_tex->UpdateRect.h = (unsigned short)PS2_LMEDIA_H;
        g_video_tex->SetStatus(ImTextureStatus_WantUpdates);
    }
}

bool video_ready() { return g_video_tex && g_video_serial != 0; }

void draw_video_cover(ImDrawList *dl, ImVec2 a, ImVec2 b, float bright) {
    if (!video_ready()) return;
    const float ra = (b.x - a.x) / std::fmax(1.0f, b.y - a.y), src = 4.0f / 3.0f;
    ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
    if (ra > src) {
        const float k = src / ra;
        uv0.y = 0.5f - k * 0.5f;
        uv1.y = 0.5f + k * 0.5f;
    } else {
        const float k = ra / src;
        uv0.x = 0.5f - k * 0.5f;
        uv1.x = 0.5f + k * 0.5f;
    }
    const int v = (int)(bright * 255.0f);
    dl->AddImage(g_video_tex->GetTexRef(), a, b, uv0, uv1, IM_COL32(v, v, v, (int)(255.0f * g_video_fade)));
}

void bind_key(int act, int slot, int sc) {
    if (sc > 0)
        for (int a = 0; a < PS2_ACT_COUNT; a++)
            for (int k = 0; k < PS2_BIND_SLOTS; k++)
                if (ps2_cfg.key[a][k] == sc) ps2_cfg.key[a][k] = 0;
    ps2_cfg.key[act][slot] = sc;
    changed(0);
}

void bind_pad(int act, int slot, int code) {
    if (code > 0)
        for (int a = 0; a < PS2_ACT_COUNT; a++)
            for (int k = 0; k < PS2_BIND_SLOTS; k++)
                if (ps2_cfg.pad[a][k] == code) ps2_cfg.pad[a][k] = 0;
    ps2_cfg.pad[act][slot] = code;
    changed(0);
}

void start_capture(int kind, int act, int slot) {
    g_cap = kind;
    g_cap_act = act;
    g_cap_slot = slot;
    g_cap_armed = false;
    g_cap_start = SDL_GetTicks();
}

void end_capture() { g_cap = CAP_NONE; }

void update_capture_arming() {
    if (g_cap == CAP_NONE || g_cap_armed) return;
    if (SDL_GetTicks() - g_cap_start < 150) return;
    int nk = 0;
    const bool *ks = SDL_GetKeyboardState(&nk);
    for (int i = 0; ks && i < nk; i++)
        if (ks[i]) return;
    SDL_Gamepad *g = ps2_video_gamepad();
    memset(g_cap_base, 0, sizeof g_cap_base);
    if (g) {
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++)
            if (SDL_GetGamepadButton(g, (SDL_GamepadButton)b)) return;
        for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; a++)
            g_cap_base[a] = SDL_GetGamepadAxis(g, (SDL_GamepadAxis)a);
    }
    g_cap_armed = true;
}

bool capture_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN: {
        if (e->key.repeat || !g_cap_armed) return true;
        SDL_Scancode sc = e->key.scancode;
        if (sc == SDL_SCANCODE_ESCAPE) { end_capture(); return true; }
        bool clear = sc == SDL_SCANCODE_BACKSPACE || sc == SDL_SCANCODE_DELETE;
        if (g_cap == CAP_KEY) bind_key(g_cap_act, g_cap_slot, clear ? 0 : (int)sc);
        else if (clear) bind_pad(g_cap_act, g_cap_slot, 0);
        else return true;
        end_capture();
        return true;
    }
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (g_cap == CAP_PAD && g_cap_armed) {
            bind_pad(g_cap_act, g_cap_slot, PS2_PADBIND_BUTTON(e->gbutton.button));
            end_capture();
        }
        return true;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (g_cap == CAP_PAD && g_cap_armed && e->gaxis.axis < SDL_GAMEPAD_AXIS_COUNT) {
            int axis = e->gaxis.axis;
            int d = (int)e->gaxis.value - (int)g_cap_base[axis];
            bool trig = axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER
                     || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
            if (d > 16000 || d < -16000) {
                bind_pad(g_cap_act, g_cap_slot,
                         PS2_PADBIND_AXISDIR(axis, trig ? 1 : d > 0));
                end_capture();
            }
        }
        return true;
    default:
        return false;
    }
}

void page_title(const char *text) {
    ImGui::PushFont(g_serif_font, UI_FONT_PX * 1.75f);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, em() * 0.2f));
}

bool section(const char *title, const char *button = nullptr, bool first = false) {
    const float w = ImGui::GetContentRegionAvail().x;
    if (!first) {
        ImGui::Dummy(ImVec2(0.0f, em() * 0.5f));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(p, ImVec2(p.x + w, p.y), COL_LINE);
        ImGui::Dummy(ImVec2(0.0f, em() * 0.6f));
    }
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushFont(nullptr, UI_FONT_PX * 0.80f);
    ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    bool pressed = false;
    if (button) {
        const ImVec2 back = ImGui::GetCursorScreenPos();
        ImGui::PushFont(nullptr, UI_FONT_PX * 0.85f);
        const float bw = ImGui::CalcTextSize(button).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - bw, p.y - em() * 0.3f));
        ImGui::PushID(title);
        pressed = ImGui::Button(button);
        ImGui::PopID();
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(back);
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
    }
    ImGui::Dummy(ImVec2(0.0f, em() * 0.15f));
    return pressed;
}

void set_help(const char *title, const char *text, ImVec2 a, ImVec2 b, bool focused) {
    if (text && (focused || ImGui::IsMouseHoveringRect(a, b))) {
        g_help_title = title;
        g_help = text;
    }
}

float control_width(float avail) { return std::fmin(em() * 13.5f, avail * 0.55f); }

template <typename F>
bool row(const char *label, const char *help, F &&control, float width = 0.0f) {
    const float w = ImGui::GetContentRegionAvail().x;
    const float cw = width > 0.0f ? width : control_width(w);
    const float fh = ImGui::GetFrameHeight();
    const float h = fh + em() * 0.5f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f));
    ImGui::TextUnformatted(label);
    ImGui::SetCursorScreenPos(ImVec2(p.x + w - cw, p.y + (h - fh) * 0.5f));
    ImGui::SetNextItemWidth(cw);
    const bool r = control(cw);
    const bool focused = ImGui::IsItemFocused();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, h));
    set_help(label, help, p, ImVec2(p.x + w, p.y + h), focused);
    ImGui::PopID();
    return r;
}

bool toggle(bool *v, float width) {
    const float fh = ImGui::GetFrameHeight();
    const float th = fh * 0.72f, tw = th * 1.85f;
    const float tx = ImGui::CalcTextSize("Off").x;
    const float gap = em() * 0.6f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p(p0.x + width - tw - gap - tx, p0.y);
    ImGui::SetCursorScreenPos(p);
    const bool pressed = ImGui::InvisibleButton("##toggle", ImVec2(tw + gap + tx, fh), ImGuiButtonFlags_EnableNav);
    if (pressed) *v = !*v;
    const float t = *v ? 1.0f : 0.0f;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 a(p.x, p.y + (fh - th) * 0.5f), b(a.x + tw, a.y + th);
    const bool hot = ImGui::IsItemHovered();
    dl->AddRectFilled(a, b, *v ? u32(hot ? ACCENT_HI : ACCENT) : (hot ? COL_FIELD_HI : COL_KNOB_OFF), th * 0.5f);
    const float r = th * 0.5f - 3.0f;
    dl->AddCircleFilled(ImVec2(a.x + th * 0.5f + (tw - th) * t, a.y + th * 0.5f), r, IM_COL32(238, 236, 232, 255), 24);
    dl->AddText(ImVec2(b.x + gap, p.y + (fh - ImGui::GetTextLineHeight()) * 0.5f),
                u32(*v ? TEXT : MUTED), *v ? "On" : "Off");
    return pressed;
}

bool toggle_row(const char *label, const char *help, int *setting) {
    bool v = *setting != 0;
    if (!row(label, help, [&](float w) { return toggle(&v, w); })) return false;
    *setting = v;
    return true;
}

bool combo(const char *id, int *value, const char *const *items, int n) {
    bool done = false;
    if (ImGui::BeginCombo(id, items[*value < n && *value >= 0 ? *value : 0])) {
        for (int i = 0; i < n; i++) {
            const bool sel = i == *value;
            if (ImGui::Selectable(items[i], sel)) {
                *value = i;
                done = true;
            }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return done;
}

bool combo_row(const char *label, const char *help, int *value, const char *const *items, int n) {
    return row(label, help, [&](float) { return combo("##c", value, items, n); });
}

bool adjust_keys(ImGuiID id, float *v, float lo, float hi, float step) {
    static const ImGuiKey DOWN[] = { ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft };
    static const ImGuiKey UP[] = { ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight };
    bool moved = false;
    for (int i = 0; i < 3; i++) {
        ImGui::SetKeyOwner(DOWN[i], id);
        ImGui::SetKeyOwner(UP[i], id);
        if (ImGui::IsKeyPressed(DOWN[i], ImGuiInputFlags_Repeat, id)) { *v -= step; moved = true; }
        if (ImGui::IsKeyPressed(UP[i], ImGuiInputFlags_Repeat, id)) { *v += step; moved = true; }
    }
    if (moved) *v = std::fmin(hi, std::fmax(lo, std::round(*v / step) * step));
    return moved;
}

bool slider_row(const char *label, const char *help, const char *value_text,
                float *v, float lo, float hi, float step) {
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float line = ImGui::GetTextLineHeight();
    const float bar_h = em() * 0.62f;
    const float h = line + em() * 0.45f + bar_h + em() * 0.6f;
    ImGui::PushID(label);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddText(ImVec2(p.x, p.y + em() * 0.25f), u32(TEXT), label);
    const float vw = ImGui::CalcTextSize(value_text).x;
    dl->AddText(ImVec2(p.x + w - vw, p.y + em() * 0.25f), u32(TEXT), value_text);
    const ImVec2 a(p.x, p.y + em() * 0.25f + line + em() * 0.45f);
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y - em() * 0.3f));
    ImGui::InvisibleButton("##bar", ImVec2(w, bar_h + em() * 0.6f), ImGuiButtonFlags_EnableNav);
    const ImGuiID id = ImGui::GetItemID();
    const bool focused = ImGui::IsItemFocused();
    bool moved = false;
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        float f = (ImGui::GetIO().MousePos.x - a.x) / w;
        f = std::fmin(1.0f, std::fmax(0.0f, f));
        float nv = std::round((lo + f * (hi - lo)) / step) * step;
        nv = std::fmin(hi, std::fmax(lo, nv));
        if (nv != *v) { *v = nv; moved = true; }
    }
    if (focused) moved |= adjust_keys(id, v, lo, hi, step);
    const int segs = std::max(12, (int)(w / (em() * 0.72f)));
    const float seg_w = w / (float)segs;
    const float f = (*v - lo) / (hi - lo);
    const int lit = (int)std::lround(f * (float)segs);
    const bool hot = ImGui::IsItemHovered() || focused;
    for (int i = 0; i < segs; i++) {
        const ImVec2 s0(a.x + seg_w * (float)i, a.y), s1(a.x + seg_w * (float)(i + 1) - 3.0f, a.y + bar_h);
        dl->AddRectFilled(s0, s1, i < lit ? u32(hot ? ACCENT_HI : ACCENT) : COL_KNOB_OFF, 1.0f);
    }
    const float kx = a.x + std::fmin(w - 3.0f, f * w);
    dl->AddRectFilled(ImVec2(kx - 1.5f, a.y - 4.0f), ImVec2(kx + 1.5f, a.y + bar_h + 4.0f), IM_COL32(240, 238, 234, 255));
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, h));
    set_help(label, help, p, ImVec2(p.x + w, p.y + h), focused);
    ImGui::PopID();
    return moved;
}

bool card(const char *title, const char *sub, bool selected, ImVec2 size) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(title);
    const bool pressed = ImGui::InvisibleButton("##card", size, ImGuiButtonFlags_EnableNav);
    const bool hot = ImGui::IsItemHovered();
    ImGui::PopID();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, p + size, selected ? COL_SELECTED : hot ? COL_FIELD_HI : COL_FIELD, 3.0f);
    if (selected) dl->AddRectFilled(p, ImVec2(p.x + 3.0f, p.y + size.y), u32(ACCENT_HI));
    const float pad = em() * 0.9f;
    const float line = ImGui::GetTextLineHeight();
    const float sub_size = scaled(UI_FONT_PX * 0.82f);
    const float top = p.y + (size.y - line - sub_size * 1.2f) * 0.5f;
    dl->AddText(ImVec2(p.x + pad, top), u32(TEXT), title);
    if (sub) {
        dl->PushClipRect(p, p + size, true);
        dl->AddText(nullptr, sub_size, ImVec2(p.x + pad, top + line + 1.0f), u32(MUTED), sub);
        dl->PopClipRect();
    }
    return pressed;
}

bool primary_button(const char *label, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_Button, ACCENT);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ACCENT_HI);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ACCENT_LO);
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushFont(nullptr, UI_FONT_PX * 1.1f);
    const bool r = ImGui::Button(label, size);
    ImGui::PopFont();
    ImGui::PopStyleColor(4);
    return r;
}

void muted_wrapped(const char *text) {
    ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void env_note(const char *var, const char *what) {
    const char *v = getenv(var);
    if (v && *v) ImGui::TextColored(WARN, "%s=%s is set and %s.", var, v, what);
}

const char *const WINDOW_MODES[] = { "Windowed", "Borderless fullscreen", "Exclusive fullscreen" };

struct WinSize { int w, h; const char *tag; };
const WinSize WIN_SIZES[] = {
    { 640, 448, "1x, native" }, { 1280, 896, "2x" }, { 1920, 1344, "3x" }, { 2560, 1792, "4x" },
    { 1280, 720, "720p" }, { 1600, 900, "" }, { 1920, 1080, "1080p" },
    { 2560, 1440, "1440p" }, { 3840, 2160, "4K" },
};

void window_rows() {
    if (combo_row("Window mode",
                  "Borderless covers the screen at the desktop resolution and switches instantly. "
                  "Exclusive changes the display mode itself. F11 or Alt+Enter toggles fullscreen "
                  "with whichever of the two you picked last.",
                  &ps2_cfg.window_mode, WINDOW_MODES, 3)) {
        if (ps2_cfg.window_mode != PS2_WIN_WINDOWED) ps2_cfg.fullscreen_type = ps2_cfg.window_mode;
        changed(PS2_CFG_WINDOW);
    }
    if (ps2_cfg.window_mode == PS2_WIN_WINDOWED) {
        row("Window size", "The window's size in pixels. Dragging its edge also works and is remembered.",
            [](float) {
                char preview[48];
                snprintf(preview, sizeof preview, "%d \xC3\x97 %d", ps2_cfg.window_w, ps2_cfg.window_h);
                if (!ImGui::BeginCombo("##ws", preview)) return false;
                bool done = false;
                for (const WinSize &s : WIN_SIZES) {
                    char label[64];
                    if (s.tag[0]) snprintf(label, sizeof label, "%d \xC3\x97 %d  (%s)", s.w, s.h, s.tag);
                    else snprintf(label, sizeof label, "%d \xC3\x97 %d", s.w, s.h);
                    const bool sel = ps2_cfg.window_w == s.w && ps2_cfg.window_h == s.h;
                    if (ImGui::Selectable(label, sel)) {
                        ps2_cfg.window_w = s.w;
                        ps2_cfg.window_h = s.h;
                        changed(PS2_CFG_WINDOW);
                        done = true;
                    }
                    if (sel) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
                return done;
            });
    } else if (ps2_cfg.window_mode == PS2_WIN_EXCLUSIVE) {
        row("Fullscreen resolution", "The display mode exclusive fullscreen switches to.", [](float) {
            SDL_DisplayID d = SDL_GetDisplayForWindow(g_window);
            char preview[64];
            if (ps2_cfg.fs_w <= 0) snprintf(preview, sizeof preview, "Desktop resolution");
            else snprintf(preview, sizeof preview, "%d \xC3\x97 %d @ %.0f Hz", ps2_cfg.fs_w, ps2_cfg.fs_h,
                          (double)ps2_cfg.fs_hz);
            if (!ImGui::BeginCombo("##fs", preview)) return false;
            bool done = false;
            if (ImGui::Selectable("Desktop resolution", ps2_cfg.fs_w <= 0)) {
                ps2_cfg.fs_w = ps2_cfg.fs_h = 0;
                ps2_cfg.fs_hz = 0.0f;
                done = true;
            }
            int n = 0;
            SDL_DisplayMode **modes = d ? SDL_GetFullscreenDisplayModes(d, &n) : nullptr;
            for (int i = 0; modes && i < n; i++) {
                const SDL_DisplayMode *m = modes[i];
                if (m->pixel_density != 1.0f) continue;
                char label[64];
                snprintf(label, sizeof label, "%d \xC3\x97 %d @ %.0f Hz", m->w, m->h, (double)m->refresh_rate);
                const bool sel = ps2_cfg.fs_w == m->w && ps2_cfg.fs_h == m->h
                              && std::fabs(ps2_cfg.fs_hz - m->refresh_rate) < 0.5f;
                ImGui::PushID(i);
                if (ImGui::Selectable(label, sel)) {
                    ps2_cfg.fs_w = m->w;
                    ps2_cfg.fs_h = m->h;
                    ps2_cfg.fs_hz = m->refresh_rate;
                    done = true;
                }
                ImGui::PopID();
            }
            SDL_free(modes);
            ImGui::EndCombo();
            if (done) changed(PS2_CFG_WINDOW);
            return done;
        });
    }
}

const char *const ASPECTS[] = { "Stretch to window", "Auto (4:3)", "4:3", "16:9", "Custom" };
const char *const SCALE_FILTERS[] = { "Nearest", "Bilinear", "Sharp bilinear" };
const char *const PRESENT_MODES[] = { "Mailbox", "VSync", "Immediate", "Adaptive VSync" };
const char *const TEX_FILTERS[] = { "As the game asks", "Force nearest", "Force bilinear" };

void frame_limit_row() {
    static const int VALUES[] = { 0, 25, 30, 50, 60, 120, 144, 240 };
    row("Frame rate limit",
        "Shows fewer frames, skipped evenly, while the game keeps running at the PS2's 50 fields "
        "a second underneath. It only saves presentation work, so it cannot make a slow machine "
        "run the game faster.",
        [](float) {
            char preview[32];
            if (ps2_cfg.fps_limit <= 0) snprintf(preview, sizeof preview, "Off");
            else snprintf(preview, sizeof preview, "%d FPS", ps2_cfg.fps_limit);
            if (!ImGui::BeginCombo("##fps", preview)) return false;
            bool done = false;
            for (int v : VALUES) {
                char label[32];
                if (v) snprintf(label, sizeof label, "%d FPS", v);
                else snprintf(label, sizeof label, "Off");
                if (ImGui::Selectable(label, ps2_cfg.fps_limit == v)) {
                    ps2_cfg.fps_limit = v;
                    changed(PS2_CFG_FPS);
                    done = true;
                }
            }
            ImGui::EndCombo();
            return done;
        });
    env_note("PS2_FPS_CAP", "overrides the frame-rate limit");
}

void internal_res_status() {
    ps2_render_info ri;
    ps2_video_render_info(&ri);
    char text[160];
    snprintf(text, sizeof text, "Drawing at %u \xC3\x97 %u, %ux the PS2's %u \xC3\x97 %u, about %.0f MB of video memory.",
             ri.guest_w * ri.scale, ri.guest_h * ri.scale, ri.scale, ri.guest_w, ri.guest_h,
             (double)(ri.bytes_at_1x * ri.scale * ri.scale) / (1024.0 * 1024.0));
    muted_wrapped(text);
    if (ri.failed_scale)
        ImGui::TextColored(WARN, "%ux did not fit in video memory, so it stays at %ux.", ri.failed_scale, ri.scale);
}

void internal_res_row() {
    row("Internal resolution",
        "How many pixels each frame is drawn with before it is scaled to the window. Native is "
        "the PS2's own 640\xC3\x97" "448. 2x and up draw the same frame with that many times the pixels "
        "in each direction, so edges and the effects the game draws into its own buffers come out "
        "sharp; textures keep the game's resolution. Video memory and GPU time grow with the square "
        "of the factor. Auto picks the smallest factor that covers the window.",
        [](float) {
            ps2_render_info ri;
            ps2_video_render_info(&ri);
            static const int VALUES[] = { 0, 1, 2, 3, 4, 5, 6, 8 };
            auto label = [&ri](int v, char *buf, size_t n) {
                if (v <= 0)
                    snprintf(buf, n, "Auto (%ux)", ri.auto_scale < ri.max_scale ? ri.auto_scale : ri.max_scale);
                else if (v == 1)
                    snprintf(buf, n, "Native");
                else
                    snprintf(buf, n, "%dx  (%u \xC3\x97 %u)", v, ri.guest_w * v, ri.guest_h * v);
            };
            char preview[64];
            label(ps2_cfg.internal_res, preview, sizeof preview);
            if (!ImGui::BeginCombo("##ir", preview)) return false;
            bool done = false;
            for (int v : VALUES) {
                char buf[64];
                label(v, buf, sizeof buf);
                const bool too_big = v > (int)ri.max_scale;
                if (too_big) ImGui::BeginDisabled();
                if (ImGui::Selectable(buf, ps2_cfg.internal_res == v)) {
                    ps2_cfg.internal_res = v;
                    gfx_changed(0);
                    done = true;
                }
                if (too_big) ImGui::EndDisabled();
            }
            ImGui::EndCombo();
            return done;
        });
    env_note("PS2_UPSCALE", "overrides the internal resolution");
}

void anisotropy_row() {
    static const int VALUES[] = { 0, 2, 4, 8, 16 };
    static const char *const NAMES[] = { "Off", "2x", "4x", "8x", "16x" };
    const bool unsupported = g_max_aniso < 2.0f;
    row("Anisotropic filtering",
        unsupported ? "This GPU does not support anisotropic filtering."
                    : "Sharpens textures seen at a steep angle, such as roads and floors running "
                      "away from the camera. Costs a little GPU time.",
        [&](float) {
            int idx = 0;
            for (int i = 0; i < 5; i++)
                if (VALUES[i] == ps2_cfg.anisotropy) idx = i;
            if (unsupported) ImGui::BeginDisabled();
            bool done = false;
            if (ImGui::BeginCombo("##af", NAMES[idx])) {
                for (int i = 0; i < 5; i++) {
                    if (VALUES[i] > 0 && (float)VALUES[i] > g_max_aniso) continue;
                    if (ImGui::Selectable(NAMES[i], i == idx)) {
                        ps2_cfg.anisotropy = VALUES[i];
                        gfx_changed(PS2_CFG_SAMPLER);
                        done = true;
                    }
                }
                ImGui::EndCombo();
            }
            if (unsupported) ImGui::EndDisabled();
            return done;
        });
}

struct PresetInfo { const char *name, *sub, *help; };
const PresetInfo PRESETS[4] = {
    { "Low", "Native 640\xC3\x97" "448",
      "The PS2's native 640\xC3\x97" "448 with plain bilinear scaling to the window. Lightest on the GPU; "
      "the one for integrated graphics." },
    { "Medium", "2x  \xC2\xB7  AF 4x",
      "2x internal resolution (1280\xC3\x97" "896) for clean edges and effects, and 4x anisotropic filtering." },
    { "High", "3x  \xC2\xB7  AF 8x",
      "3x internal resolution (1920\xC3\x97" "1344), 8x anisotropic filtering, sharp-bilinear scaling and "
      "light sharpening." },
    { "Ultra", "4x  \xC2\xB7  AF 16x",
      "4x internal resolution (2560\xC3\x97" "1792), averaged down to the window for anti-aliasing, 16x "
      "anisotropic filtering and light sharpening. Uses the most video memory." },
};

void preset_cards() {
    const float gap = em() * 0.6f;
    const float w = (ImGui::GetContentRegionAvail().x - gap * 3.0f) / 4.0f;
    for (int i = 0; i < 4; i++) {
        if (i) ImGui::SameLine(0.0f, gap);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (card(PRESETS[i].name, PRESETS[i].sub, ps2_cfg.preset == i, ImVec2(w, em() * 3.3f))) {
            ps2_settings_apply_preset(&ps2_cfg, i);
            changed(PS2_CFG_SAMPLER);
        }
        set_help(PRESETS[i].name, PRESETS[i].help, p, p + ImVec2(w, em() * 3.3f), ImGui::IsItemFocused());
    }
    ImGui::Dummy(ImVec2(0.0f, em() * 0.2f));
    if (ps2_cfg.preset == PS2_PRESET_CUSTOM)
        muted_wrapped("Custom: options below have been changed one by one.");
    internal_res_status();
}

void page_graphics() {
    page_title("Picture configuration");
    section("QUALITY", nullptr, true);
    preset_cards();

    section("DISPLAY");
    window_rows();
    if (combo_row("Aspect ratio",
                  "The shape of the picture inside the window. Auto keeps the PS2's 4:3 picture "
                  "undistorted, with bars at the sides on a wide screen. Stretch fills the window "
                  "whatever its shape.",
                  &ps2_cfg.aspect, ASPECTS, 5))
        changed(0);
    env_note("PS2_ASPECT", "overrides the aspect ratio");
    if (ps2_cfg.aspect == PS2_ASPECT_CUSTOM) {
        char v[32];
        snprintf(v, sizeof v, "%.2f : 1", (double)ps2_cfg.aspect_custom);
        if (slider_row("Custom ratio", "Width divided by height.", v, &ps2_cfg.aspect_custom, 1.0f, 3.0f, 0.01f))
            changed(0);
    }
    if (toggle_row("Integer scaling",
                   "Scales only by whole multiples of the game's 448 lines and leaves a border "
                   "instead of resampling unevenly. Pair it with Nearest for exact pixels.",
                   &ps2_cfg.integer_scale))
        changed(0);
    if (combo_row("Image scaling",
                  "How the finished picture is resized to the window. Sharp bilinear keeps pixels "
                  "crisp at any size without the uneven widths of Nearest.",
                  &ps2_cfg.scale_filter, SCALE_FILTERS, 3))
        gfx_changed(0);
    if (combo_row("Presentation",
                  "The game always runs at the PS2's 50 fields a second; this only decides how "
                  "finished frames reach the screen. Mailbox has no tearing and little latency. A "
                  "mode the display does not offer falls back to VSync.",
                  &ps2_cfg.present_mode, PRESENT_MODES, 4))
        changed(PS2_CFG_SWAPCHAIN);
    env_note("PS2_PRESENT_MODE", "overrides the presentation mode");
    frame_limit_row();
    if (toggle_row("FPS counter", "Shows the frame rate in the top-left corner.", &ps2_cfg.show_fps))
        changed(0);
    {
        char v[32];
        snprintf(v, sizeof v, "%.0f%%", (double)(ps2_cfg.ui_scale * 100.0f));
        if (slider_row("Menu text size", "The size of the text in this launcher and in the F4 menu.",
                       v, &ps2_cfg.ui_scale, 0.75f, 2.0f, 0.05f))
            changed(0);
    }

    section("RENDERING");
    internal_res_row();
    if (combo_row("Texture filtering",
                  "The PS2 picks nearest or bilinear filtering per draw. Forcing one applies to the "
                  "3D world; menus, text and the map keep what the game asked for, since smoothing "
                  "them pulls in neighbouring pictures.",
                  &ps2_cfg.tex_filter, TEX_FILTERS, 3))
        gfx_changed(0);
    anisotropy_row();
    env_note("PS2_NO_MIP", "turns the game's mipmaps off, which garbles distant ground");
    if (toggle_row("Deinterlace",
                   "Menus, title cards and movies are drawn as alternate fields, as an interlaced "
                   "TV expects. On weaves them into steady frames; off shows the raw fields, which "
                   "bob by a line.",
                   &ps2_cfg.deinterlace))
        gfx_changed(0);

    if (section("PICTURE", "Reset")) {
        ps2_cfg.brightness = 0.0f;
        ps2_cfg.contrast = 1.0f;
        ps2_cfg.gamma = 1.0f;
        ps2_cfg.saturation = 1.0f;
        ps2_cfg.sharpen = 0.0f;
        ps2_cfg.fxaa = 0;
        gfx_changed(0);
    }
    if (toggle_row("FXAA",
                   "Fast approximate anti-aliasing on the final picture. Softens jagged edges, and "
                   "fine text a little.",
                   &ps2_cfg.fxaa))
        gfx_changed(0);
    char v[32];
    snprintf(v, sizeof v, "%.0f%%", (double)(ps2_cfg.sharpen * 100.0f));
    if (slider_row("Sharpening",
                   "Contrast-limited sharpening of the final picture. Counteracts the softness of "
                   "scaling 640\xC3\x97" "448 up to a large window.",
                   v, &ps2_cfg.sharpen, 0.0f, 1.0f, 0.05f))
        gfx_changed(0);
    const char *dark = "Adjusts the final picture. Siren is meant to be dark: raise it only if you "
                       "cannot make out the scene.";
    snprintf(v, sizeof v, "%+.0f%%", (double)(ps2_cfg.brightness * 100.0f));
    if (slider_row("Brightness", dark, v, &ps2_cfg.brightness, -0.5f, 0.5f, 0.01f)) changed(0);
    snprintf(v, sizeof v, "%.0f%%", (double)(ps2_cfg.contrast * 100.0f));
    if (slider_row("Contrast", "Adjusts the final picture.", v, &ps2_cfg.contrast, 0.5f, 1.5f, 0.01f)) changed(0);
    snprintf(v, sizeof v, "%.2f", (double)ps2_cfg.gamma);
    if (slider_row("Gamma", dark, v, &ps2_cfg.gamma, 0.5f, 2.0f, 0.01f)) changed(0);
    snprintf(v, sizeof v, "%.0f%%", (double)(ps2_cfg.saturation * 100.0f));
    if (slider_row("Saturation", "Adjusts the final picture.", v, &ps2_cfg.saturation, 0.0f, 2.0f, 0.01f)) changed(0);
    ImGui::Dummy(ImVec2(0.0f, em()));
}

void page_subtitles() {
    page_title("Subtitles");
    const bool have = ps2_subs_enabled() != 0;
    if (!have)
        ImGui::TextColored(WARN, "No subtitles are loaded: start the game with --subs FILE.");
    if (section("SUBTITLES", "Default size", true)) {
        ps2_cfg.subs_scale = 1.0f;
        changed(0);
    }
    if (!have) ImGui::BeginDisabled();
    if (toggle_row("Show subtitles",
                   "Draws the Spanish line being spoken at the bottom of the picture. Off keeps the "
                   "voices only; the file stays loaded, so turning it back on is instant.",
                   &ps2_cfg.subs_on))
        changed(0);
    char v[32];
    snprintf(v, sizeof v, "%.0f%%", (double)(ps2_cfg.subs_scale * 100.0f));
    if (slider_row("Size",
                   "100% is a line 4.8% of the window's height, so the text keeps its size relative "
                   "to the picture in a window or in fullscreen. Long lines wrap onto two rows.",
                   v, &ps2_cfg.subs_scale, 0.5f, 2.0f, 0.05f))
        changed(0);
    if (!have) ImGui::EndDisabled();
    if (have && !ps2_ui_launcher_active()) {
        g_sub_preview = ps2_cfg.subs_on != 0;
        ImGui::Dummy(ImVec2(0.0f, em() * 0.4f));
        muted_wrapped("While this page is open, a sample line shows over the game at the size chosen.");
    }
}

struct Group { const char *title; int acts[4]; };
const Group GROUPS[] = {
    { "FACE BUTTONS", { PS2_ACT_CROSS, PS2_ACT_CIRCLE, PS2_ACT_SQUARE, PS2_ACT_TRIANGLE } },
    { "D-PAD", { PS2_ACT_UP, PS2_ACT_DOWN, PS2_ACT_LEFT, PS2_ACT_RIGHT } },
    { "SHOULDERS", { PS2_ACT_L1, PS2_ACT_R1, PS2_ACT_L2, PS2_ACT_R2 } },
    { "START, SELECT AND STICK CLICKS", { PS2_ACT_START, PS2_ACT_SELECT, PS2_ACT_L3, PS2_ACT_R3 } },
    { "LEFT STICK", { PS2_ACT_LS_UP, PS2_ACT_LS_DOWN, PS2_ACT_LS_LEFT, PS2_ACT_LS_RIGHT } },
    { "RIGHT STICK", { PS2_ACT_RS_UP, PS2_ACT_RS_DOWN, PS2_ACT_RS_LEFT, PS2_ACT_RS_RIGHT } },
};

void binding_rows(bool pad) {
    const char *help = pad
        ? "Select a binding, then press a button or push a stick or trigger. Backspace or a "
          "right-click clears it; each input drives one action."
        : "Select a binding, then press a key. Esc cancels; Backspace or a right-click clears "
          "it. Each key drives one action, so binding it again moves it here.";
    for (const Group &grp : GROUPS) {
        section(grp.title);
        ImGui::PushID(grp.title);
        for (int act : grp.acts) {
            const float w = ImGui::GetContentRegionAvail().x;
            const float slot_w = std::fmin(em() * 10.0f, w * 0.3f);
            row(ps2_action_name(act), help,
                [&](float) {
                    const ImVec2 base = ImGui::GetCursorScreenPos();
                    bool focused = false;
                    for (int slot = 0; slot < PS2_BIND_SLOTS; slot++) {
                        ImGui::SetCursorScreenPos(ImVec2(base.x + (slot_w + em() * 0.5f) * (float)slot, base.y));
                        ImGui::PushID(act * 4 + slot);
                        const int code = pad ? ps2_cfg.pad[act][slot] : ps2_cfg.key[act][slot];
                        const bool capturing = g_cap == (pad ? CAP_PAD : CAP_KEY) && g_cap_act == act
                                            && g_cap_slot == slot;
                        const char *label = capturing ? "\xE2\x80\xA6" : pad ? ps2_padbind_name(code) : ps2_key_name(code);
                        if (!code && !capturing) ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
                        if (ImGui::Button(label, ImVec2(slot_w, 0.0f)))
                            start_capture(pad ? CAP_PAD : CAP_KEY, act, slot);
                        if (!code && !capturing) ImGui::PopStyleColor();
                        focused |= ImGui::IsItemFocused();
                        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                            if (pad) bind_pad(act, slot, 0);
                            else bind_key(act, slot, 0);
                        }
                        ImGui::PopID();
                    }
                    return focused;
                },
                slot_w * 2.0f + em() * 0.5f);
        }
        ImGui::PopID();
    }
}

void stick_view(int s, float size) {
    SDL_Gamepad *g = ps2_video_gamepad();
    int ax = 0, ay = 0;
    if (g) {
        ax = SDL_GetGamepadAxis(g, s ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX);
        ay = SDL_GetGamepadAxis(g, s ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY);
    }
    const float v[4] = { ps2_pad_axis_value(ay, 0), ps2_pad_axis_value(ay, 1),
                         ps2_pad_axis_value(ax, 0), ps2_pad_axis_value(ax, 1) };
    unsigned char bx, by;
    ps2_pad_stick(ps2_cfg.deadzone, ps2_cfg.axis_scale, ps2_cfg.invert[s], v, &bx, &by);
    const float rx = v[3] - v[2], ry = v[1] - v[0];
    const float ox = bx < 127 ? -(127 - bx) / 127.0f : (bx - 127) / 128.0f;
    const float oy = by < 127 ? -(127 - by) / 127.0f : (by - 127) / 128.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(size, size));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float r = size * 0.5f - 4.0f;
    const ImVec2 ctr = p + ImVec2(size * 0.5f, size * 0.5f);
    dl->AddRectFilled(p, p + ImVec2(size, size), COL_FIELD, 4.0f);
    const float scale = ps2_cfg.axis_scale > 0.01f ? ps2_cfg.axis_scale : 0.01f;
    const float dzr = ps2_cfg.deadzone / scale;
    if (dzr > 0.0f) dl->AddCircleFilled(ctr, r * (dzr < 1.0f ? dzr : 1.0f), u32(ACCENT, 0.35f), 48);
    dl->AddLine(ctr - ImVec2(r, 0.0f), ctr + ImVec2(r, 0.0f), COL_LINE);
    dl->AddLine(ctr - ImVec2(0.0f, r), ctr + ImVec2(0.0f, r), COL_LINE);
    dl->AddCircle(ctr, r, u32(MUTED), 64, 1.5f);
    if (scale > 1.0f) dl->AddCircle(ctr, r / scale, u32(FAINT), 64, 1.0f);
    dl->AddCircleFilled(ctr + ImVec2(rx * r, ry * r), 4.0f, u32(MUTED));
    dl->AddCircleFilled(ctr + ImVec2(ox * r, oy * r), 5.5f, u32(ACCENT_HI));
}

void analog_rows() {
    static const char *const INVERT[] = { "Not inverted", "Left/right", "Up/down", "Both" };
    if (section("ANALOG STICKS", "PCSX2 defaults", true)) {
        ps2_settings d;
        ps2_settings_defaults(&d);
        ps2_cfg.deadzone = d.deadzone;
        ps2_cfg.axis_scale = d.axis_scale;
        ps2_cfg.button_deadzone = d.button_deadzone;
        ps2_cfg.invert[0] = d.invert[0];
        ps2_cfg.invert[1] = d.invert[1];
        changed(0);
    }
    env_note("PS2_PAD_DEADZONE", "overrides the analog dead zone");
    char v[32];
    snprintf(v, sizeof v, "%.0f%%", (double)(ps2_cfg.deadzone * 100.0f));
    if (slider_row("Dead zone",
                   "PCSX2's Analog Deadzone: the part of the stick's travel that is ignored, for "
                   "both sticks. It is a circle measured after sensitivity. Raise it if the camera "
                   "or the character drifts with the stick released.",
                   v, &ps2_cfg.deadzone, 0.0f, 1.0f, 0.01f))
        changed(0);
    snprintf(v, sizeof v, "%.0f%%", (double)(ps2_cfg.axis_scale * 100.0f));
    if (slider_row("Sensitivity",
                   "PCSX2's Analog Sensitivity, the stick scaling factor. PCSX2 recommends 130% to "
                   "140% for recent controllers such as the DualShock 4 or the Xbox One pad.",
                   v, &ps2_cfg.axis_scale, 0.01f, 2.0f, 0.01f))
        changed(0);
    snprintf(v, sizeof v, "%.0f%%", (double)(ps2_cfg.button_deadzone * 100.0f));
    if (slider_row("Button and trigger dead zone",
                   "How far a trigger, or a stick bound to a button, travels before it counts as "
                   "pressed.",
                   v, &ps2_cfg.button_deadzone, 0.0f, 1.0f, 0.01f))
        changed(0);
    if (combo_row("Invert left stick", "Mirrors the left stick's axes.", &ps2_cfg.invert[0], INVERT, 4)) changed(0);
    if (combo_row("Invert right stick", "Mirrors the right stick's axes.", &ps2_cfg.invert[1], INVERT, 4)) changed(0);
}

void controller_rows() {
    section("CONTROLLER", nullptr, true);
    row("Controller", "The controller the game reads. Controllers can be plugged in at any time.", [](float) {
        SDL_Gamepad *cur = ps2_video_gamepad();
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n);
        const char *preview = cur ? SDL_GetGamepadName(cur) : "None connected";
        if (!preview) preview = "Controller";
        bool done = false;
        if (ImGui::BeginCombo("##pad", preview)) {
            for (int i = 0; ids && i < n; i++) {
                const char *name = SDL_GetGamepadNameForID(ids[i]);
                char label[192];
                snprintf(label, sizeof label, "%s##%u", name ? name : "Controller", (unsigned)ids[i]);
                const bool sel = cur && SDL_GetGamepadID(cur) == ids[i];
                if (ImGui::Selectable(label, sel)) {
                    ps2_video_select_gamepad(ids[i]);
                    done = true;
                }
            }
            ImGui::EndCombo();
        }
        SDL_free(ids);
        return done;
    });
    if (toggle_row("Hold the game while in this menu",
                   "While the settings are open during play, the game receives no input, so the "
                   "pad can move through the menu without moving the character.",
                   &ps2_cfg.block_input_in_menu))
        changed(0);
}

void page_controls() {
    page_title("Controls");
    const float gap = em() * 0.6f;
    const float w = (ImGui::GetContentRegionAvail().x - gap * 2.0f) / 3.0f;
    SDL_Gamepad *pad = ps2_video_gamepad();
    const char *pad_name = pad ? SDL_GetGamepadName(pad) : nullptr;
    const char *const titles[] = { "Keyboard", "Controller", "Analog sticks" };
    const char *const subs[] = { "Keys for every button", pad_name ? pad_name : "None connected",
                                 "Dead zones and sensitivity" };
    for (int i = 0; i < 3; i++) {
        if (i) ImGui::SameLine(0.0f, gap);
        if (card(titles[i], subs[i], g_ctrl_tab == i, ImVec2(w, em() * 3.3f))) g_ctrl_tab = i;
    }
    ImGui::Dummy(ImVec2(0.0f, em() * 0.4f));
    if (g_ctrl_tab == CTRL_KEYBOARD) {
        if (section("KEYBOARD", "Reset keyboard", true)) {
            ps2_settings_default_bindings(&ps2_cfg, 1, 0);
            changed(0);
        }
        muted_wrapped("Select a binding and press the key you want. Esc cancels; Backspace or a right-click clears it.");
        binding_rows(false);
    } else if (g_ctrl_tab == CTRL_CONTROLLER) {
        controller_rows();
        if (section("BUTTONS", "Reset controller")) {
            ps2_settings_default_bindings(&ps2_cfg, 0, 1);
            changed(0);
        }
        muted_wrapped("Select a binding, then press a button or push a stick or trigger the way you want.");
        binding_rows(true);
    } else {
        analog_rows();
    }
    ImGui::Dummy(ImVec2(0.0f, em()));
}

const char *base_name(const char *path) {
    const char *slash = std::strrchr(path, '/');
    const char *back = std::strrchr(path, '\\');
    if (back > slash) slash = back;
    return slash ? slash + 1 : path;
}

void check_disc(DiscCheck &c, const char *path) {
    if (c.rc != 1 && !strcmp(c.path, path)) return;
    snprintf(c.path, sizeof c.path, "%s", path);
    c.serial[0] = 0;
    c.rc = path[0] ? ps2_disc_identify(path, c.serial, sizeof c.serial) : -1;
}

bool es_ok() { return g_es_check.rc == -2 || (g_es_check.rc == 0 && !strcmp(g_es_check.serial, ES_SERIAL)); }
bool es_is_image() { return g_es_check.rc == 0; }
bool jp_ok() { return g_jp_check.rc == 0 && !strcmp(g_jp_check.serial, JP_SERIAL); }
bool japanese() { return ps2_cfg.voices == PS2_VOICES_JAPANESE; }

void refresh_checks() {
    check_disc(g_es_check, ps2_cfg.es_disc);
    check_disc(g_jp_check, ps2_cfg.jp_disc);
    const int build = ps2_lmedia_build_status(nullptr, 0, nullptr);
    char key[sizeof g_ovl_key];
    snprintf(key, sizeof key, "%s|%s|%s", ps2_cfg.es_disc, ps2_cfg.jp_disc, ps2_settings_overlay_path());
    if (strcmp(key, g_ovl_key) || (build == PS2_BUILD_DONE && g_build_seen != PS2_BUILD_DONE)) {
        snprintf(g_ovl_key, sizeof g_ovl_key, "%s", key);
        g_ovl_ok = es_is_image() && jp_ok()
                && ps2_vfs_overlay_matches(ps2_settings_overlay_path(), ps2_cfg.es_disc, ps2_cfg.jp_disc);
    }
    g_build_seen = build;
}

void SDLCALL pick_done(void *userdata, const char *const *files, int filter) {
    (void)filter;
    if (files && files[0]) {
        snprintf(g_pick_path, sizeof g_pick_path, "%s", files[0]);
        g_pick_target.store((int)(intptr_t)userdata);
        g_pick_ready.store(1);
        return;
    }
    if (!files) snprintf(g_pick_error, sizeof g_pick_error, "The file dialog failed: %s", SDL_GetError());
    g_pick_ready.store(2);
}

void browse(int target, const char *current) {
    static const SDL_DialogFileFilter FILTERS[] = {
        { "PlayStation 2 disc images", "iso;img;bin" }, { "All files", "*" },
    };
    g_pick_open = true;
    g_pick_error[0] = 0;
    SDL_ShowOpenFileDialog(pick_done, (void *)(intptr_t)target, g_window, FILTERS, 2,
                           current[0] ? current : nullptr, false);
}

void poll_pick() {
    const int r = g_pick_ready.exchange(0);
    if (!r) return;
    g_pick_open = false;
    if (r != 1) return;
    const int target = g_pick_target.load();
    ps2_settings_set_path(target == PICK_ES ? ps2_cfg.es_disc : ps2_cfg.jp_disc, g_pick_path);
    changed(0);
    ps2_log("launcher: %s disc set to '%s'", target == PICK_ES ? "Spanish" : "Japanese", g_pick_path);
    if (target == PICK_ES) {
        ps2_lmedia_stop();
        ps2_lmedia_start(ps2_cfg.es_disc);
    }
}

void info_row(const char *label, const char *value, const char *tip) {
    row(label, tip, [&](float cw) {
        ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
        const float tw = ImGui::CalcTextSize(value).x;
        if (tw < cw) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + cw - tw);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cw);
        ImGui::TextUnformatted(value);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        return false;
    }, ImGui::GetContentRegionAvail().x * 0.62f);
}

const ImVec4 GOOD(0.56f, 0.80f, 0.56f, 1.0f);

void status_line(bool good, const char *text) {
    ImGui::PushStyleColor(ImGuiCol_Text, good ? GOOD : WARN);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0.0f, em() * 0.3f));
}

void path_row(const char *label, const char *help, const char *path, int target) {
    row(label, help, [&](float cw) {
        const float bw = em() * 6.0f, fh = ImGui::GetFrameHeight();
        const float room = cw - bw - em() * 0.8f;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const char *shown = path[0] ? base_name(path) : "None chosen";
        const float tw = ImGui::CalcTextSize(shown).x;
        ImGui::GetWindowDrawList()->PushClipRect(p, ImVec2(p.x + room, p.y + fh), true);
        ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + std::fmax(0.0f, room - tw), p.y + (fh - ImGui::GetTextLineHeight()) * 0.5f),
                                            u32(path[0] ? TEXT : MUTED), shown);
        ImGui::GetWindowDrawList()->PopClipRect();
        ImGui::SetCursorScreenPos(ImVec2(p.x + cw - bw, p.y));
        if (g_pick_open) ImGui::BeginDisabled();
        const bool pressed = ImGui::Button("Browse\xE2\x80\xA6", ImVec2(bw, 0.0f));
        if (g_pick_open) ImGui::EndDisabled();
        if (path[0]) ImGui::SetItemTooltip("%s", path);
        if (pressed) browse(target, path);
        return pressed;
    }, ImGui::GetContentRegionAvail().x * 0.62f);
}

void disc_status(const DiscCheck &c, const char *want, const char *name, const char *choose) {
    char text[256];
    if (!c.path[0]) {
        status_line(false, choose);
    } else if (c.rc == 0 && !strcmp(c.serial, want)) {
        snprintf(text, sizeof text, "%s (%s).", name, c.serial);
        status_line(true, text);
    } else if (c.rc == 0) {
        snprintf(text, sizeof text, "This disc is %s, not %s (%s).", c.serial, name, want);
        status_line(false, text);
    } else if (c.rc == -2) {
        status_line(!strcmp(want, ES_SERIAL), !strcmp(want, ES_SERIAL)
                    ? "An extracted copy of the disc (a folder)."
                    : "This is a folder; choose the disc image (.iso).");
    } else if (c.rc == -1) {
        status_line(false, "The file is not there any more.");
    } else {
        status_line(false, "This is not a PlayStation 2 disc image.");
    }
}

void overlay_status() {
    char line[256];
    float progress = 0.0f;
    const int build = ps2_lmedia_build_status(line, sizeof line, &progress);
    if (build == PS2_BUILD_RUNNING) {
        char overlay[64];
        snprintf(overlay, sizeof overlay, "Preparing the Japanese voices  %.0f%%", (double)(progress * 100.0f));
        ImGui::ProgressBar(progress, ImVec2(-FLT_MIN, 0.0f), overlay);
        muted_wrapped(line);
        return;
    }
    if (g_ovl_ok) {
        char text[PS2_PATH_MAX + 64];
        snprintf(text, sizeof text, "Ready: %s", base_name(ps2_settings_overlay_path()));
        status_line(true, text);
        return;
    }
    if (build == PS2_BUILD_FAILED) status_line(false, line);
    if (!es_is_image()) {
        status_line(false, "The Japanese voices need the Spanish disc as an image (.iso), not a folder.");
        return;
    }
    if (!jp_ok()) return;
    muted_wrapped("Not prepared for these discs yet. Preparing reads both discs once and writes a small "
                  "file (about 11 MB) that says which bytes come from each; it takes about three minutes.");
    if (ImGui::Button("Prepare the Japanese voices"))
        ps2_lmedia_build_overlay(ps2_cfg.es_disc, ps2_cfg.jp_disc, ps2_settings_overlay_path());
}

void page_game() {
    page_title("Game files");
    section("SPANISH DISC", nullptr, true);
    path_row("Disc image",
             "Forbidden Siren for PlayStation 2, PAL Spain (SCES-52330). The game always runs from "
             "this disc; it is only read.",
             ps2_cfg.es_disc, PICK_ES);
    disc_status(g_es_check, ES_SERIAL, "Forbidden Siren, PAL Spain",
                "Choose the disc image of Forbidden Siren (PAL Spain).");
    if (g_pick_error[0]) status_line(false, g_pick_error);

    section("VOICES");
    const float gap = em() * 0.6f;
    const float w = (ImGui::GetContentRegionAvail().x - gap) / 2.0f;
    if (card("Spanish", "The PAL release's own dub", !japanese(), ImVec2(w, em() * 3.3f))) {
        ps2_cfg.voices = PS2_VOICES_SPANISH;
        changed(0);
    }
    ImGui::SameLine(0.0f, gap);
    if (card("Japanese", "From SIREN (Japan): needs that disc", japanese(), ImVec2(w, em() * 3.3f))) {
        ps2_cfg.voices = PS2_VOICES_JAPANESE;
        changed(0);
    }
    ImGui::Dummy(ImVec2(0.0f, em() * 0.3f));
    if (japanese()) {
        path_row("Japanese disc",
                 "SIREN for PlayStation 2, Japan (SCPS-15053). The voices of the movies, cutscenes "
                 "and characters are read from it while you play; it is only read.",
                 ps2_cfg.jp_disc, PICK_JP);
        disc_status(g_jp_check, JP_SERIAL, "SIREN, Japan", "Choose the disc image of SIREN (Japan).");
        overlay_status();
    } else {
        muted_wrapped("The game plays exactly as released in Spain. Choose Japanese for the original "
                      "voices with the Spanish text kept.");
    }

    section("SUBTITLES");
    info_row("Subtitle file", ps2_cfg.subs_file[0] ? ps2_cfg.subs_file : "None",
             "Written by tools/subtitles.py build from the Spanish dub and timed to the Japanese voices.");
    if (ps2_subs_enabled()) {
        char lines[64];
        snprintf(lines, sizeof lines, "%zu", ps2_subs_line_count());
        info_row("Lines", lines, nullptr);
    }
    section("SETTINGS AND SAVES");
    info_row("Settings file", ps2_settings_path(), "Written as you change anything here or in game (F4).");
    const char *saves = getenv("PS2_SAVE_DIR");
    info_row("Memory card", saves && *saves ? saves : "saves/ in the working folder",
             "The memory card file. PS2_SAVE_DIR keeps it elsewhere.");
    ImGui::Dummy(ImVec2(0.0f, em()));
}

const char *play_blocker() {
    static char text[96];
    if (!ps2_cfg.es_disc[0]) return "Choose the Spanish disc in Game files.";
    if (!es_ok()) return "The Spanish disc is not Forbidden Siren (PAL Spain): see Game files.";
    if (!japanese()) return nullptr;
    if (!es_is_image()) return "The Japanese voices need the Spanish disc as an image: see Game files.";
    if (!jp_ok()) return "Choose the Japanese disc in Game files.";
    float progress = 0.0f;
    if (ps2_lmedia_build_status(nullptr, 0, &progress) == PS2_BUILD_RUNNING) {
        snprintf(text, sizeof text, "Preparing the Japanese voices\xE2\x80\xA6 %.0f%%", (double)(progress * 100.0f));
        return text;
    }
    return nullptr;
}

void subtitle_sample(ImDrawList *dl, ImVec2 p, float w, float h) {
    static const char *const SAMPLE = "As\xC3\xAD se ver\xC3\xA1n los subt\xC3\xADtulos mientras juegas.";
    const float size = std::fmax(8.0f, h * 0.048f * ps2_cfg.subs_scale);
    const float wrap = w * 0.86f;
    const ImVec2 dim = g_sub_font->CalcTextSizeA(size, FLT_MAX, wrap, SAMPLE);
    const ImVec2 at(p.x + (w - dim.x) * 0.5f, p.y + h * 0.94f - dim.y);
    const float edge = std::fmax(1.0f, size * 0.07f);
    for (int dx = -1; dx <= 1; dx++)
        for (int dy = -1; dy <= 1; dy++)
            if (dx || dy)
                dl->AddText(g_sub_font, size, ImVec2(at.x + dx * edge, at.y + dy * edge), IM_COL32(0, 0, 0, 230),
                            SAMPLE, nullptr, wrap);
    dl->AddText(g_sub_font, size, at, IM_COL32(255, 255, 255, 255), SAMPLE, nullptr, wrap);
}

void help_panel(bool preview, bool sample, const char *fallback_title, const char *fallback) {
    const float w = ImGui::GetContentRegionAvail().x;
    if (preview && video_ready()) {
        section("PREVIEW", nullptr, true);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = w * 0.75f;
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, p + ImVec2(w, h), IM_COL32(0, 0, 0, 255));
        draw_video_cover(dl, p, p + ImVec2(w, h), 1.0f);
        if (sample && ps2_subs_enabled() && ps2_cfg.subs_on) subtitle_sample(dl, p, w, h);
        ImGui::Dummy(ImVec2(w, h));
        ImGui::Dummy(ImVec2(0.0f, em() * 0.8f));
    }
    section("ABOUT THIS SETTING", nullptr, true);
    const char *title = g_help ? g_help_title : fallback_title;
    const char *text = g_help ? g_help : fallback;
    if (title) {
        ImGui::PushFont(nullptr, UI_FONT_PX * 1.12f);
        ImGui::TextUnformatted(title);
        ImGui::PopFont();
    }
    if (text) muted_wrapped(text);
}

void sticks_panel() {
    section("LIVE PREVIEW", nullptr, true);
    if (!ps2_video_gamepad()) {
        muted_wrapped("Connect a controller to see what the game receives from each stick.");
        return;
    }
    muted_wrapped("Grey is the raw stick; red is what the game receives.");
    const float w = ImGui::GetContentRegionAvail().x;
    const float size = std::fmin(em() * 9.0f, (w - em()) * 0.5f);
    for (int s = 0; s < 2; s++) {
        if (s) ImGui::SameLine(0.0f, em());
        ImGui::BeginGroup();
        ImGui::PushID(s);
        ImGui::TextUnformatted(s ? "Right" : "Left");
        stick_view(s, size);
        ImGui::PopID();
        ImGui::EndGroup();
    }
    SDL_Gamepad *g = ps2_video_gamepad();
    for (int t = 0; t < 2; t++) {
        const int raw = SDL_GetGamepadAxis(g, t ? SDL_GAMEPAD_AXIS_RIGHT_TRIGGER : SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
        const float v = ps2_pad_axis_value(raw, 1);
        unsigned char pressure;
        const int held = ps2_pad_trigger(ps2_cfg.button_deadzone, v, &pressure);
        char overlay[48];
        snprintf(overlay, sizeof overlay, "%s  %s, pressure %u", t ? "R2" : "L2", held ? "held" : "released",
                 (unsigned)pressure);
        ImGui::ProgressBar(v, ImVec2(-FLT_MIN, 0.0f), overlay);
    }
}

void settings_page(int page, bool launcher) {
    const float total = ImGui::GetContentRegionAvail().x;
    const float gap = em() * 3.0f;
    const bool two = total > em() * 44.0f;
    const float right = two ? std::fmin(em() * 24.0f, total * 0.36f) : 0.0f;
    const float left = two ? std::fmin(total - right - gap, em() * 40.0f) : 0.0f;
    const ImGuiChildFlags cf = ImGuiChildFlags_NavFlattened;
    if (ImGui::BeginChild("left", ImVec2(left, 0.0f), cf)) {
        if (page == PAGE_GRAPHICS) page_graphics();
        else if (page == PAGE_SUBTITLES) page_subtitles();
        else if (page == PAGE_CONTROLS) page_controls();
        else page_game();
    }
    ImGui::EndChild();
    if (!two) return;
    ImGui::SameLine(0.0f, gap);
    if (ImGui::BeginChild("right", ImVec2(right, 0.0f), cf, ImGuiWindowFlags_NoScrollbar)) {
        ImGui::Dummy(ImVec2(0.0f, em() * 3.1f));
        if (page == PAGE_GRAPHICS)
            help_panel(launcher, false, "Picture configuration",
                       "Changes apply at once and are kept for the next time. Point at a setting to "
                       "read what it does.");
        else if (page == PAGE_SUBTITLES)
            help_panel(launcher, true, "Subtitles",
                       "The Spanish dub's lines, timed to the Japanese voices. The preview shows "
                       "them at the size chosen, against the picture.");
        else if (page == PAGE_CONTROLS && g_ctrl_tab == CTRL_ANALOG)
            sticks_panel();
        else if (page == PAGE_CONTROLS)
            help_panel(false, false, "Controls",
                       "Each action can have two keys and two controller inputs. The defaults "
                       "follow the PS2 pad's layout.");
        else
            help_panel(false, false, "Game files", "What this launcher will start. The discs are only read.");
    }
    ImGui::EndChild();
}

bool nav_item(const char *label, bool selected, float width) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size(width, em() * 2.35f);
    ImGui::PushID(label);
    const bool pressed = ImGui::InvisibleButton("##nav", size, ImGuiButtonFlags_EnableNav);
    const bool hot = ImGui::IsItemHovered();
    ImGui::PopID();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (selected) dl->AddRectFilled(p, p + size, COL_SELECTED, 4.0f);
    else if (hot) dl->AddRectFilled(p, p + size, COL_FIELD, 4.0f);
    dl->AddText(ImVec2(p.x + em() * 0.75f, p.y + (size.y - ImGui::GetTextLineHeight()) * 0.5f),
                u32(selected || hot ? TEXT : ImVec4(0.78f, 0.77f, 0.75f, 1.0f)), label);
    ImGui::Dummy(ImVec2(0.0f, em() * 0.1f));
    return pressed;
}

void sidebar(int *page, const int *pages, int n, const char *subtitle) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    dl->AddRectFilled(wp, wp + ws, COL_SIDEBAR);
    dl->AddLine(ImVec2(wp.x + ws.x - 1.0f, wp.y), ImVec2(wp.x + ws.x - 1.0f, wp.y + ws.y), COL_LINE);
    const float pad = em();
    ImGui::SetCursorPos(ImVec2(pad * 1.5f, pad * 2.0f));
    ImGui::PushFont(g_serif_font, UI_FONT_PX * 1.4f);
    ImGui::TextUnformatted("Forbidden Siren");
    ImGui::PopFont();
    ImGui::SetCursorPosX(pad * 1.5f);
    ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
    ImGui::TextUnformatted(subtitle);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0.0f, em() * 1.6f));
    for (int i = 0; i < n; i++) {
        ImGui::SetCursorPosX(pad);
        if (nav_item(PAGE_NAMES[pages[i]], *page == pages[i], ws.x - pad * 2.0f)) *page = pages[i];
    }
}

const char *const SYNOPSIS =
    "Hanuda, August 2003. On the night of a secret rite, an earthquake shakes the mountain "
    "village. When the siren sounds, red water rises, and the villagers who drink it become "
    "shibito, the living dead. Over three days the survivors try to escape, seeing through the "
    "eyes of those who hunt them.";

void summary_item(const char *label, const char *value, float x, float y, float w) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddText(nullptr, scaled(UI_FONT_PX * 0.8f), ImVec2(x, y), u32(MUTED), label);
    dl->AddText(nullptr, 0.0f, ImVec2(x, y + em() * 1.25f), u32(TEXT), value, nullptr, w - em());
}

void page_play(ImVec2 a, ImVec2 b) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float w = b.x - a.x, h = b.y - a.y;
    draw_video_cover(dl, a, b, 0.9f);
    const ImU32 solid = COL_BG, clear = COL_BG & 0x00FFFFFFu, half = clear | 0x90000000u;
    const ImU32 strong = clear | 0xE6000000u;
    dl->AddRectFilled(a, ImVec2(a.x + w * 0.18f, b.y), strong);
    dl->AddRectFilledMultiColor(ImVec2(a.x + w * 0.18f, a.y), ImVec2(a.x + w * 0.55f, b.y), strong, clear, clear, strong);
    dl->AddRectFilledMultiColor(ImVec2(a.x, b.y - h * 0.34f), b, clear, clear, solid, solid);
    dl->AddRectFilledMultiColor(a, ImVec2(b.x, a.y + h * 0.12f), half, half, clear, clear);

    const float left = a.x + em() * 3.5f;
    float y = a.y + em() * 3.2f;
    if (g_logo_tex) {
        const float lw = std::fmin(em() * 30.0f, w * 0.48f);
        const float lh = lw * (float)g_logo_tex->Height / (float)g_logo_tex->Width;
        dl->AddImage(g_logo_tex->GetTexRef(), ImVec2(left - lw * 0.03f, y), ImVec2(left + lw * 0.97f, y + lh));
        y += lh + em() * 0.8f;
    } else {
        const float size = scaled(UI_FONT_PX * 3.2f);
        dl->AddText(g_serif_font, size, ImVec2(left, y), u32(TEXT), "FORBIDDEN SIREN");
        y += size * 1.3f;
    }
    char tag[128];
    snprintf(tag, sizeof tag, "Static recompilation for PC%s%s",
             japanese() ? "   \xC2\xB7   Japanese voices" : "",
             ps2_subs_enabled() ? "   \xC2\xB7   Spanish subtitles" : "");
    dl->AddText(ImVec2(left, y), u32(MUTED), tag);
    y += em() * 2.4f;
    const float wrap = std::fmin(em() * 32.0f, w * 0.5f);
    dl->AddText(nullptr, 0.0f, ImVec2(left, y), u32(TEXT, 0.92f), SYNOPSIS, nullptr, wrap);

    char voices[32], subs[48], display[96], render[48], pad[96];
    snprintf(voices, sizeof voices, "%s", japanese() ? "Japanese" : "Spanish");
    if (!ps2_subs_enabled()) snprintf(subs, sizeof subs, "None");
    else if (!ps2_cfg.subs_on) snprintf(subs, sizeof subs, "Off");
    else snprintf(subs, sizeof subs, "Spanish, %.0f%%", (double)(ps2_cfg.subs_scale * 100.0f));
    if (ps2_cfg.window_mode == PS2_WIN_WINDOWED)
        snprintf(display, sizeof display, "Windowed %d \xC3\x97 %d\n%s", ps2_cfg.window_w, ps2_cfg.window_h,
                 ASPECTS[ps2_cfg.aspect]);
    else
        snprintf(display, sizeof display, "%s\n%s", WINDOW_MODES[ps2_cfg.window_mode], ASPECTS[ps2_cfg.aspect]);
    {
        ps2_render_info ri;
        ps2_video_render_info(&ri);
        snprintf(render, sizeof render, "%s\n%u \xC3\x97 %u",
                 ps2_cfg.preset < 4 ? PRESETS[ps2_cfg.preset].name : "Custom",
                 ri.guest_w * ri.scale, ri.guest_h * ri.scale);
    }
    SDL_Gamepad *g = ps2_video_gamepad();
    const char *pn = g ? SDL_GetGamepadName(g) : nullptr;
    snprintf(pad, sizeof pad, "%s", pn ? pn : "Keyboard");
    const char *labels[] = { "VOICES", "SUBTITLES", "DISPLAY", "QUALITY", "CONTROLLER" };
    const char *values[] = { voices, subs, display, render, pad };
    const float col = (w - em() * 7.0f) / 5.0f;
    const float sy = b.y - em() * 10.5f;
    for (int i = 0; i < 5; i++) summary_item(labels[i], values[i], left + col * (float)i, sy, col);
}

void play_bar(ImVec2 b, bool launcher) {
    const float bw = em() * 11.0f, bh = em() * 2.6f, qw = em() * 6.5f;
    const float x = b.x - em() * 2.0f - bw, y = b.y - em() * 1.2f - bh;
    ImGui::SetCursorScreenPos(ImVec2(x - qw - em() * 0.8f, y));
    if (launcher && ImGui::Button("Quit", ImVec2(qw, bh))) {
        if (ps2_settings_save_pending()) ps2_settings_save();
        g_launch.store(PS2_LAUNCH_QUIT);
        ps2_log("launcher: quit");
    }
    const char *blocked = launcher ? play_blocker() : nullptr;
    const bool prepare = launcher && !blocked && japanese() && !g_ovl_ok;
    if (blocked) {
        const float tw = ImGui::CalcTextSize(blocked).x;
        ImGui::GetWindowDrawList()->AddText(ImVec2(x - qw - em() * 1.8f - tw, y + (bh - ImGui::GetTextLineHeight()) * 0.5f),
                                            u32(WARN), blocked);
    }
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (launcher && g_launch_focus) {
        ImGui::SetKeyboardFocusHere();
        g_launch_focus = false;
    }
    if (blocked) ImGui::BeginDisabled();
    bool play = primary_button(!launcher ? "Resume" : prepare ? "Prepare voices" : "Play", ImVec2(bw, bh));
    if (blocked) ImGui::EndDisabled();
    static int frames;
    const char *autoplay = getenv("PS2_LAUNCHER_PLAY");
    if (launcher && autoplay && ++frames >= atoi(autoplay) && !blocked && ps2_lmedia_build_status(nullptr, 0, nullptr) != PS2_BUILD_FAILED) play = true;
    if (!play) return;
    if (!launcher) {
        ps2_ui_set_visible(0);
        return;
    }
    if (prepare) {
        ps2_lmedia_build_overlay(ps2_cfg.es_disc, ps2_cfg.jp_disc, ps2_settings_overlay_path());
        g_page = PAGE_GAME;
        return;
    }
    if (ps2_settings_save_pending()) ps2_settings_save();
    ImGuiIO &io = ImGui::GetIO();
    io.ClearEventsQueue();
    io.ClearInputKeys();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    g_launch.store(PS2_LAUNCH_PLAY);
    ps2_log("launcher: play");
}

void shell(bool launcher, ImVec2 pos, ImVec2 size) {
    static const int LAUNCHER_PAGES[] = { PAGE_PLAY, PAGE_GRAPHICS, PAGE_SUBTITLES, PAGE_CONTROLS, PAGE_GAME };
    static const int MENU_PAGES[] = { PAGE_GRAPHICS, PAGE_SUBTITLES, PAGE_CONTROLS };
    int *page = launcher ? &g_page : &g_menu_page;
    g_help = g_help_title = nullptr;
    const float side = em() * 13.5f;
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    const ImGuiWindowFlags wf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                              | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar
                              | ImGuiWindowFlags_NoScrollWithMouse
                              | (launcher ? ImGuiWindowFlags_NoBringToFrontOnFocus : 0);
    if (!launcher) ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    const bool open = ImGui::Begin(launcher ? "##launcher" : "##settings", nullptr, wf);
    if (!launcher) ImGui::PopStyleVar();
    if (open) {
        if (ImGui::BeginChild("side", ImVec2(side, 0.0f), ImGuiChildFlags_NavFlattened))
            sidebar(page, launcher ? LAUNCHER_PAGES : MENU_PAGES, launcher ? 5 : 3,
                    launcher ? "Recompiled for PC" : "Settings");
        ImGui::EndChild();
        const ImVec2 a(pos.x + side, pos.y), b(pos.x + size.x, pos.y + size.y);
        const float bar = em() * 5.0f;
        if (*page == PAGE_PLAY) {
            page_play(a, b);
        } else {
            const float pad_x = em() * 3.0f, pad_y = em() * 2.0f;
            ImGui::SetCursorScreenPos(ImVec2(a.x + pad_x, a.y + pad_y));
            if (ImGui::BeginChild("page", ImVec2(b.x - a.x - pad_x * 2.0f, b.y - a.y - pad_y - bar),
                                  ImGuiChildFlags_NavFlattened))
                settings_page(*page, launcher);
            ImGui::EndChild();
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->AddLine(ImVec2(a.x, b.y - bar), ImVec2(b.x, b.y - bar), COL_LINE);
            dl->AddText(ImVec2(a.x + pad_x, b.y - bar * 0.5f - ImGui::GetTextLineHeight() * 0.5f), u32(FAINT),
                        launcher ? "Settings are saved as you change them.   F11 toggles fullscreen."
                                 : "F4 or Esc closes.   F11 toggles fullscreen.   Settings are saved as you change them.");
        }
        play_bar(b, launcher);
    }
    ImGui::End();
}

void draw_launcher() {
    poll_pick();
    refresh_checks();
    poll_media();
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    shell(true, vp->WorkPos, vp->WorkSize);
}

void draw_menu() {
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const ImVec2 size(std::fmin(vp->WorkSize.x * 0.92f, em() * 66.0f), std::fmin(vp->WorkSize.y * 0.9f, em() * 44.0f));
    shell(false, vp->WorkPos + (vp->WorkSize - size) * 0.5f, size);
}

void draw_capture_popup() {
    const char *id = "Rebind###capture";
    bool open = ImGui::IsPopupOpen(id);
    if (g_cap == CAP_NONE && !open) return;
    if (g_cap != CAP_NONE && !open) ImGui::OpenPopup(id);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em() * 1.5f, em() * 1.2f));
    const bool shown = ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove
                                              | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar);
    ImGui::PopStyleVar();
    if (!shown) return;
    if (g_cap == CAP_NONE) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::PushFont(g_serif_font, UI_FONT_PX * 1.3f);
    ImGui::Text("%s", ps2_action_name(g_cap_act));
    ImGui::PopFont();
    ImGui::TextDisabled("%s binding", g_cap_slot ? "Secondary" : "Primary");
    ImGui::Spacing();
    ImGui::TextColored(ACCENT_HI, "%s", g_cap == CAP_KEY ? "Press a key\xE2\x80\xA6"
                                                        : "Press a button, or push a stick or trigger\xE2\x80\xA6");
    if (!g_cap_armed) ImGui::TextDisabled("Release all keys and buttons first.");
    ImGui::TextDisabled("Esc cancels, Backspace clears.");
    ImGui::Spacing();
    if (ImGui::Button("Clear binding")) {
        if (g_cap == CAP_KEY) bind_key(g_cap_act, g_cap_slot, 0);
        else bind_pad(g_cap_act, g_cap_slot, 0);
        end_capture();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) end_capture();
    if (g_cap == CAP_NONE) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void draw_fps() {
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(10.0f * g_dpi, 10.0f * g_dpi), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
    const ImGuiWindowFlags f = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
                             | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing
                             | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##fps", nullptr, f))
        ImGui::Text("%.0f FPS  %.1f ms", (double)io.Framerate,
                    io.Framerate > 0.0f ? 1000.0 / (double)io.Framerate : 0.0);
    ImGui::End();
    ImGui::PopStyleVar();
}

char g_sub_text[2048];

bool after_punctuation(const char *begin, const char *at) {
    if (at - begin >= 3 && !std::memcmp(at - 3, "\xE2\x80\xA6", 3)) return true;
    return at > begin && std::strchr(",.;:?!", at[-1]);
}

const char *sub_row_end(ImFont *font, float size, const char *p, const char *end, float wrap) {
    const float total = font->CalcTextSizeA(size, FLT_MAX, 0.0f, p, end).x;
    if (total <= wrap) return end;
    const char *greedy = font->CalcWordWrapPosition(size, p, end, wrap);
    if (total > 2.0f * wrap) return greedy;
    const char *best = greedy;
    float best_cost = FLT_MAX;
    for (const char *s = p; s < end; s++) {
        if (*s != ' ') continue;
        const float left = font->CalcTextSizeA(size, FLT_MAX, 0.0f, p, s).x;
        const float right = font->CalcTextSizeA(size, FLT_MAX, 0.0f, s + 1, end).x;
        if (left > wrap || right > wrap) continue;
        const float cost = std::fmax(left, right) - (after_punctuation(p, s) ? total * 0.12f : 0.0f);
        if (cost >= best_cost) continue;
        best_cost = cost;
        best = s;
    }
    return best;
}

void draw_subs() {
    if (g_sub_preview)
        snprintf(g_sub_text, sizeof g_sub_text, "%s", "As\xC3\xAD se ver\xC3\xA1n los subt\xC3\xADtulos mientras juegas.");
    else if (!ps2_subs_text(g_sub_text, sizeof g_sub_text))
        return;
    ImGuiIO &io = ImGui::GetIO();
    ImFont *font = g_sub_font;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const float size = std::fmax(12.0f, io.DisplaySize.y * 0.048f * ps2_cfg.subs_scale);
    const float wrap = io.DisplaySize.x * 0.86f;
    const float edge = std::fmax(1.0f, size * 0.07f);
    const char *rows[16][2];
    int nrows = 0;
    for (const char *p = g_sub_text; *p && nrows < 16; ) {
        const char *end = std::strchr(p, '\n');
        if (!end) end = p + std::strlen(p);
        while (p < end && nrows < 16) {
            const char *cut = sub_row_end(font, size, p, end, wrap);
            if (cut <= p) cut = end;
            rows[nrows][0] = p;
            rows[nrows][1] = cut;
            nrows++;
            p = cut;
            while (p < end && *p == ' ') p++;
        }
        p = *end ? end + 1 : end;
    }
    float y = io.DisplaySize.y * 0.94f - (float)nrows * size * 1.15f;
    for (int r = 0; r < nrows; r++, y += size * 1.15f) {
        ImVec2 dim = font->CalcTextSizeA(size, FLT_MAX, 0.0f, rows[r][0], rows[r][1]);
        ImVec2 at((io.DisplaySize.x - dim.x) * 0.5f, y);
        for (int dx = -1; dx <= 1; dx++)
            for (int dy = -1; dy <= 1; dy++)
                if (dx || dy)
                    dl->AddText(font, size, ImVec2(at.x + dx * edge, at.y + dy * edge), IM_COL32(0, 0, 0, 230),
                                rows[r][0], rows[r][1]);
        dl->AddText(font, size, at, IM_COL32(255, 255, 255, 255), rows[r][0], rows[r][1]);
    }
}

}

int ps2_ui_init(const ps2_ui_init_info *info) {
    if (g_init) return 0;
    if (!info || !info->window) return -1;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad
                    | ImGuiConfigFlags_NoMouseCursorChange;
    g_window = info->window;
    g_max_aniso = info->max_anisotropy;
    g_dpi = SDL_GetWindowDisplayScale(info->window);
    if (!(g_dpi > 0.0f)) g_dpi = 1.0f;
    apply_style();
    load_fonts();
    ImGui::GetStyle().ScaleAllSizes(g_dpi);
    ImGui::GetStyle().FontScaleDpi = g_dpi;

    if (!ImGui_ImplSDL3_InitForVulkan(info->window)) {
        ps2_log("ui: the Dear ImGui SDL3 backend did not initialise");
        ImGui::DestroyContext();
        return -1;
    }
    g_color_format = info->color_format;
    ImGui_ImplVulkan_InitInfo vi = {};
    vi.ApiVersion = VK_API_VERSION_1_3;
    vi.Instance = info->instance;
    vi.PhysicalDevice = info->phys;
    vi.Device = info->device;
    vi.QueueFamily = info->queue_family;
    vi.Queue = info->queue;
    vi.DescriptorPoolSize = 32;
    vi.MinImageCount = info->image_count >= 2 ? info->image_count : 2;
    vi.ImageCount = vi.MinImageCount;
    vi.UseDynamicRendering = true;
    vi.PipelineInfoMain.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    vi.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    vi.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_color_format;
    vi.CheckVkResultFn = check_vk;
    if (!ImGui_ImplVulkan_Init(&vi)) {
        ps2_log("ui: the Dear ImGui Vulkan backend did not initialise");
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        return -1;
    }
    g_init = true;
    ps2_log("ui: Dear ImGui %s ready -- F4 opens the settings menu", IMGUI_VERSION);
    if (g_launch_wanted) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        g_launch_focus = true;
        g_launch.store(PS2_LAUNCH_SHOWN);
        ps2_log("launcher: shown");
    }
    if (const char *e = getenv("PS2_UI_OPEN")) {
        const int p = atoi(e);
        if (p > PAGE_PLAY && p < PAGE_COUNT) {
            g_page = p;
            if (p != PAGE_GAME) g_menu_page = p;
        }
        if (!g_launch_wanted) ps2_ui_set_visible(1);
    }
    return 0;
}

void ps2_ui_shutdown(void) {
    if (!g_init) return;
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    g_init = false;
    g_visible = false;
}

int ps2_ui_visible(void) { return g_init && g_visible; }

void ps2_ui_launcher_request(void) { g_launch_wanted = true; }

int ps2_ui_launcher_state(void) { return g_launch.load(); }

int ps2_ui_launcher_active(void) { return g_launch.load() == PS2_LAUNCH_SHOWN; }

void ps2_ui_set_visible(int on) {
    if (!g_init || (on != 0) == g_visible) return;
    g_visible = on != 0;
    ImGuiIO &io = ImGui::GetIO();
    io.ClearEventsQueue();
    io.ClearInputKeys();
    g_cap = CAP_NONE;
    if (g_visible) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        SDL_ShowCursor();
    } else {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    }
}

int ps2_ui_blocks_game_input(void) {
    return g_init && g_visible && ps2_cfg.block_input_in_menu;
}

int ps2_ui_event(const SDL_Event *e) {
    if (!g_init) return 0;
    if (ps2_ui_launcher_active()) {
        if (g_cap != CAP_NONE && capture_event(e)) return 1;
        const bool key = e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP;
        if (e->type == SDL_EVENT_KEY_DOWN
            && (e->key.key == SDLK_F11 || (e->key.key == SDLK_RETURN && (e->key.mod & SDL_KMOD_ALT))))
            return 0;
        ImGui_ImplSDL3_ProcessEvent(e);
        return key;
    }
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.key == SDLK_F4 && !e->key.repeat) {
        ps2_ui_set_visible(!g_visible);
        return 1;
    }
    if (g_cap != CAP_NONE && capture_event(e)) return 1;
    if (!g_visible) {
        if (e->type == SDL_EVENT_GAMEPAD_ADDED || e->type == SDL_EVENT_GAMEPAD_REMOVED)
            ImGui_ImplSDL3_ProcessEvent(e);
        return 0;
    }
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.key == SDLK_ESCAPE) {
        ps2_ui_set_visible(0);
        return 1;
    }
    ImGui_ImplSDL3_ProcessEvent(e);
    return 0;
}

void ps2_ui_draw(VkCommandBuffer cmd) {
    const bool launcher = ps2_ui_launcher_active() != 0;
    const bool subs = ps2_subs_enabled() && ps2_cfg.subs_on;
    if (!g_init || (!g_visible && !launcher && !ps2_cfg.show_fps && !subs)) return;
    ImGuiIO &io = ImGui::GetIO();
    if (g_cap == CAP_PAD) io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
    else io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    ImGui::GetStyle().FontScaleMain = ps2_cfg.ui_scale;
    update_capture_arming();

    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    g_sub_preview = false;
    if (launcher) {
        draw_launcher();
        draw_capture_popup();
    } else {
        if (ps2_cfg.show_fps) draw_fps();
        if (g_visible) {
            draw_menu();
            draw_capture_popup();
        }
        if (subs) draw_subs();
    }
    ImGui::Render();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
}

void ps2_ui_swapchain_changed(uint32_t image_count) {
    if (g_init && image_count >= 2) ImGui_ImplVulkan_SetMinImageCount(image_count);
}
