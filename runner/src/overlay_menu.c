/*
 * overlay_menu.c — lightweight SDL2 in-game pause/settings overlay.
 *
 * See overlay_menu.h for the declarative NesOverlayOption contract.
 */
#include "overlay_menu.h"

#if defined(__ANDROID__) || (defined(NESRECOMP_HEADLESS) && NESRECOMP_HEADLESS)

void overlay_menu_reset_session(void) {
}

OverlayResult overlay_menu_run(const OverlayContext *ctx) {
    (void)ctx;
    return OVERLAY_RESULT_RESUME;
}

#else

#include "config.h"
#include "controller.h"
#include "game_extras.h"
#include "keybinds.h"
#include "logical_input.h"
#include "nes_runtime.h"
#include "nes_video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ---- Palette ---- */
static const SDL_Color C_BG_DIM     = {   0,   0,   0, 165 };
static const SDL_Color C_PANEL_BG   = {  18,  20,  31, 240 };
static const SDL_Color C_PANEL_HDR  = {  24,  28,  43, 255 };
static const SDL_Color C_BORDER     = {  84,  99, 138, 220 };
static const SDL_Color C_DIVIDER    = {  46,  54,  78, 255 };
static const SDL_Color C_ACCENT     = {  88, 166, 255, 255 };
static const SDL_Color C_ROW_SEL    = {  36,  49,  76, 255 };
static const SDL_Color C_ROW_HOVER  = {  28,  34,  54, 255 };
static const SDL_Color C_TEXT       = { 232, 237, 247, 255 };
static const SDL_Color C_TEXT_DIM   = { 148, 160, 188, 255 };
static const SDL_Color C_TEXT_MUTED = { 106, 118, 146, 255 };
static const SDL_Color C_ON         = {  52, 211, 153, 255 };
static const SDL_Color C_OFF        = { 130, 140, 162, 255 };
static const SDL_Color C_WARN       = { 251, 191,  36, 255 };
static const SDL_Color C_DANGER     = { 248, 113, 113, 255 };
static const SDL_Color C_TRACK_BG   = {  38,  44,  64, 255 };
static const SDL_Color C_PILL_ON_BG = {  22,  74,  60, 255 };
static const SDL_Color C_PILL_OF_BG = {  40,  46,  64, 255 };
static const SDL_Color C_PILL_OF_BD = {  76,  88, 114, 255 };

static const SDL_Color C_WARN_BG    = {  62,  46,  14, 230 };
static const SDL_Color C_KEY_BG     = {  34,  40,  60, 255 };
static const SDL_Color C_KEY_BORDER = {  92, 108, 148, 200 };

/* ---- Declarative Engine Options ---- */
static const char *const s_aspect_choices[] = { "Stock", "16:9", "21:9", "32:9", "Fit" };
static const char *const s_pal_choices[]    = { "Raw", "2C02", "FBX" };
static const char *const s_border_choices[] = { "Off", "Blur", "Color Match", "Bezel" };
static const char *const s_fs_choices[]     = { "Off", "Borderless", "Exclusive" };
static const char *const s_rend_choices[]   = { "Accelerated", "Software" };
static const char *const s_p1_src_choices[] = { "None", "Keyboard", "Gamepad", "Both" };
#if NESRECOMP_INPUT_SEATS == 2
static const char *const s_p2_src_choices[] = { "None", "Gamepad" };
static const int         s_p2_src_values[]  = { 0, 2 };
#else
static const char *const s_px_src_choices[] = { "None", "Keyboard", "Gamepad" };
#endif

static void apply_aspect_mode(int mode) {
    int ws = (mode != NES_ASPECT_STOCK) ? 1 : 0;
    g_nes_config.widescreen = ws;
    config_set_persisted_field(offsetof(NesConfig, widescreen), sizeof(int), &ws);
    runner_set_aspect_mode(mode);
}

static void apply_p1_source(int val) { g_nes_config.player_src[0] = val; controller_refresh_seats(); }
static void apply_p2_source(int val) { g_nes_config.player_src[1] = val; controller_refresh_seats(); }
#if NESRECOMP_INPUT_SEATS > 2
static void apply_p3_source(int val) { g_nes_config.player_src[2] = val; controller_refresh_seats(); }
static void apply_p4_source(int val) { g_nes_config.player_src[3] = val; controller_refresh_seats(); }
#endif

static const NesOverlayOption s_engine_options[] = {
    /* Video */
    { "aspect_mode", NES_OVERLAY_TAB_VIDEO, "Aspect Ratio",
      "Expand viewport width (Stock 4:3, Widescreen, or Fit window).",
      NES_OPT_ENUM, offsetof(NesConfig, aspect_mode), 0, 4, 1, s_aspect_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, apply_aspect_mode, NULL, NULL },
    { "crt_aspect", NES_OVERLAY_TAB_VIDEO, "CRT 4:3 Aspect",
      "Stretch pixels to authentic CRT 8:7 pixel aspect ratio.",
      NES_OPT_BOOL, offsetof(NesConfig, crt_aspect), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_crt_aspect, NULL, NULL },
    { "overscan_crop", NES_OVERLAY_TAB_VIDEO, "Overscan Crop",
      "Crop 8px from top and bottom (240p -> 224p).",
      NES_OPT_BOOL, offsetof(NesConfig, overscan_crop), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_overscan_crop, NULL, NULL },
    { "palette", NES_OVERLAY_TAB_VIDEO, "Palette",
      "Select NES color lookup table (Raw, 2C02, or FBX).",
      NES_OPT_ENUM, offsetof(NesConfig, palette), 0, 2, 1, s_pal_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_palette, NULL, NULL },
    { "pillarbox_border", NES_OVERLAY_TAB_VIDEO, "Pillarbox Border",
      "Fill black side bars when image is narrower than window.",
      NES_OPT_ENUM, offsetof(NesConfig, pillarbox_border), 0, 3, 1, s_border_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_pillarbox_border, NULL, NULL },
    { "border_intensity", NES_OVERLAY_TAB_VIDEO, "Border Intensity",
      "Brightness/strength of procedural pillarbox borders.",
      NES_OPT_INT, offsetof(NesConfig, border_intensity), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, runner_set_border_intensity, NULL, NULL },
    { "window_scale", NES_OVERLAY_TAB_VIDEO, "Window Scale",
      "Base windowed integer scale (applied when not fullscreen).",
      NES_OPT_INT, offsetof(NesConfig, window_scale), 1, 8, 1, NULL, NULL, "x",
      NES_OPT_FLAG_NONE, runner_set_window_scale, NULL, NULL },
    { "fullscreen", NES_OVERLAY_TAB_VIDEO, "Fullscreen",
      "Switch between Windowed, Borderless Desktop, or Exclusive.",
      NES_OPT_ENUM, offsetof(NesConfig, fullscreen), 0, 2, 1, s_fs_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_fullscreen, NULL, NULL },
    { "integer_scale", NES_OVERLAY_TAB_VIDEO, "Integer Scale",
      "Snap output to whole-pixel multiples for uniform pixels.",
      NES_OPT_BOOL, offsetof(NesConfig, integer_scale), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_integer_scale, NULL, NULL },
    { "linear_filter", NES_OVERLAY_TAB_VIDEO, "Linear Filter",
      "Bilinear smoothing (ON) vs crisp nearest-neighbor (OFF).",
      NES_OPT_BOOL, offsetof(NesConfig, linear_filter), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_linear_filter, NULL, NULL },
    { "renderer", NES_OVERLAY_TAB_VIDEO, "Renderer",
      "SDL2 backend: hardware Accelerated or CPU Software.",
      NES_OPT_ENUM, offsetof(NesConfig, renderer), 0, 1, 1, s_rend_choices, NULL, NULL,
      NES_OPT_FLAG_RESTART, NULL, NULL, NULL },
    { "hdpack_enabled", NES_OVERLAY_TAB_VIDEO, "HD Texture Pack",
      "Enable Mesen HD Pack loading from hdpack/ folder.",
      NES_OPT_BOOL, offsetof(NesConfig, hdpack_enabled), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_RESTART, NULL, NULL, NULL },

    /* Audio */
    { "volume", NES_OVERLAY_TAB_AUDIO, "Volume",
      "Master output volume (APU and mod audio).",
      NES_OPT_INT, offsetof(NesConfig, volume), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL, NULL },

    /* Controls (Player 1 — always shown) */
    { "p1_source", NES_OVERLAY_TAB_CONTROLS, "P1 Input Source",
      "Device(s) bound to Player 1.",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[0]), 0, 3, 1, s_p1_src_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, apply_p1_source, NULL, NULL },
    { "p1_deadzone", NES_OVERLAY_TAB_CONTROLS, "P1 Stick Deadzone",
      "Analog stick deadzone threshold for Player 1.",
      NES_OPT_INT, offsetof(NesConfig, deadzone[0]), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL, NULL },
};

static const NesOverlayOption s_p2_options[] = {
#if NESRECOMP_INPUT_SEATS == 2
    { "p2_source", NES_OVERLAY_TAB_CONTROLS, "P2 Input Source",
      "Device bound to Player 2 (Gamepad or disabled).",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[1]), 0, 1, 1, s_p2_src_choices, s_p2_src_values, NULL,
      NES_OPT_FLAG_NONE, apply_p2_source, NULL, NULL },
#else
    { "p2_source", NES_OVERLAY_TAB_CONTROLS, "P2 Input Source",
      "Device bound to Player 2.",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[1]), 0, 2, 1, s_px_src_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, apply_p2_source, NULL, NULL },
#endif
    { "p2_deadzone", NES_OVERLAY_TAB_CONTROLS, "P2 Stick Deadzone",
      "Analog stick deadzone threshold for Player 2.",
      NES_OPT_INT, offsetof(NesConfig, deadzone[1]), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL, NULL },
};

#if NESRECOMP_INPUT_SEATS > 2
static const NesOverlayOption s_p34_options[] = {
    { "p3_source", NES_OVERLAY_TAB_CONTROLS, "P3 Input Source",
      "Device bound to Player 3.",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[2]), 0, 2, 1, s_px_src_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, apply_p3_source, NULL, NULL },
    { "p3_deadzone", NES_OVERLAY_TAB_CONTROLS, "P3 Stick Deadzone",
      "Analog stick deadzone threshold for Player 3.",
      NES_OPT_INT, offsetof(NesConfig, deadzone[2]), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL, NULL },
    { "p4_source", NES_OVERLAY_TAB_CONTROLS, "P4 Input Source",
      "Device bound to Player 4.",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[3]), 0, 2, 1, s_px_src_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, apply_p4_source, NULL, NULL },
    { "p4_deadzone", NES_OVERLAY_TAB_CONTROLS, "P4 Stick Deadzone",
      "Analog stick deadzone threshold for Player 4.",
      NES_OPT_INT, offsetof(NesConfig, deadzone[3]), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL, NULL },
};
#endif

static const char *const s_tab_names[NES_OVERLAY_TAB_COUNT] = {
    "Main", "Video", "Audio", "Controls", "Game"
};

enum {
    MAIN_ACT_RESUME = 0,
    MAIN_ACT_SLOT,
    MAIN_ACT_SAVE_STATE,
    MAIN_ACT_LOAD_STATE,
    MAIN_ACT_QUIT,
    MAIN_ACT_COUNT
};

#define MAX_TAB_OPTS 32
#define MAX_RESTART_TRACK 16
#define STICK_PRESS_TH   18000
#define STICK_RELEASE_TH 10000
#define REPEAT_DELAY_MS  380
#define REPEAT_RATE_MS    85

/* Session-initial values for NES_OPT_FLAG_RESTART options so the "*" badge
 * only appears after the user actually changes one during this process. */
static int         s_restart_boot_captured = 0;
static const char *s_restart_boot_keys[MAX_RESTART_TRACK];
static int         s_restart_boot_vals[MAX_RESTART_TRACK];
static int         s_restart_boot_count = 0;

void overlay_menu_reset_session(void) {
    s_restart_boot_captured = 0;
    s_restart_boot_count = 0;
}

/* Proportional horizontal metrics derived once from runner_get_font8(). */
static int     s_glyph_init = 0;
static uint8_t s_glyph_min_x[96];
static uint8_t s_glyph_adv[96];

typedef struct {
    SDL_Rect tab_rects[NES_OVERLAY_TAB_COUNT];
    SDL_Rect row_rects[MAX_TAB_OPTS];
    SDL_Rect dec_rects[MAX_TAB_OPTS];
    SDL_Rect inc_rects[MAX_TAB_OPTS];
    SDL_Rect slider_rects[MAX_TAB_OPTS];
    int      row_visible_count;
    int      first_row_index;
    int      row_h;
    int      font_scale;
    SDL_Rect panel;
} OverlayLayout;

typedef struct {
    const NesOverlayOption *opts[NES_OVERLAY_TAB_COUNT][MAX_TAB_OPTS];
    char                    opt_hk[NES_OVERLAY_TAB_COUNT][MAX_TAB_OPTS][48];
    int                     opt_count[NES_OVERLAY_TAB_COUNT];
    int                     tab_present[NES_OVERLAY_TAB_COUNT];
    int                     cur_tab;
    int                     cur_row;
    int                     scroll;
    int                     state_slot;
    int                     cached_slot_num;
    int                     cached_slot_exists;
    int                     confirm_quit;
    char                    status_msg[96];
    SDL_Color               status_col;
    uint64_t                status_until_ms;
    const NesOverlayOption *dragging_opt;
    SDL_Rect                dragging_track;
    int                     config_flush_pending;
    int                     hover_tab;
    int                     hover_row;
    /* Held repeat state for left stick / D-pad */
    int                     axis_dir_x;
    int                     axis_dir_y;
    SDL_JoystickID          axis_which_x;
    SDL_JoystickID          axis_which_y;
    int                     dpad_dir_x;
    int                     dpad_dir_y;
    SDL_JoystickID          dpad_which_x;
    SDL_JoystickID          dpad_which_y;
    uint64_t                next_rep_x_ms;
    uint64_t                next_rep_y_ms;
    /* Built-in defaults snapshot for per-option reset */
    NesConfig               defaults;
} OverlayState;

/* ---- Small helpers ---- */
static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static int opt_get_int(const NesOverlayOption *opt) {
    int v = 0;
    if (opt->field_offset + sizeof(int) <= sizeof(NesConfig)) {
        memcpy(&v, (const uint8_t *)&g_nes_config + opt->field_offset, sizeof(int));
    }
    return v;
}

static int opt_get_default_int(const OverlayState *st, const NesOverlayOption *opt) {
    int v = 0;
    if (opt->field_offset + sizeof(int) <= sizeof(NesConfig)) {
        memcpy(&v, (const uint8_t *)&st->defaults + opt->field_offset, sizeof(int));
    }
    return v;
}

static int opt_is_default(const OverlayState *st, const NesOverlayOption *opt) {
    return opt_get_int(opt) == opt_get_default_int(st, opt);
}

static int opt_needs_restart(const NesOverlayOption *opt) {
    if (!(opt->flags & NES_OPT_FLAG_RESTART)) return 0;
    for (int i = 0; i < s_restart_boot_count; i++) {
        if (s_restart_boot_keys[i] && strcmp(s_restart_boot_keys[i], opt->key) == 0) {
            return opt_get_int(opt) != s_restart_boot_vals[i];
        }
    }
    return 0;
}

static int any_option_needs_restart(const OverlayState *st) {
    for (int t = 0; t < NES_OVERLAY_TAB_COUNT; t++) {
        for (int i = 0; i < st->opt_count[t]; i++) {
            if (opt_needs_restart(st->opts[t][i])) return 1;
        }
    }
    return 0;
}

static void capture_restart_boot_vals(const OverlayState *st) {
    if (s_restart_boot_captured) return;
    s_restart_boot_count = 0;
    for (int t = 0; t < NES_OVERLAY_TAB_COUNT; t++) {
        for (int i = 0; i < st->opt_count[t]; i++) {
            const NesOverlayOption *o = st->opts[t][i];
            if ((o->flags & NES_OPT_FLAG_RESTART) && s_restart_boot_count < MAX_RESTART_TRACK) {
                s_restart_boot_keys[s_restart_boot_count] = o->key;
                s_restart_boot_vals[s_restart_boot_count] = opt_get_int(o);
                s_restart_boot_count++;
            }
        }
    }
    s_restart_boot_captured = 1;
}

static int opt_choice_count(const NesOverlayOption *opt) {
    int n = opt->max_val - opt->min_val + 1;
    return n > 0 ? n : 1;
}

static int opt_value_to_index(const NesOverlayOption *opt, int val) {
    int n = opt_choice_count(opt);
    if (!opt->values) {
        int idx = val - opt->min_val;
        if (idx < 0) idx = 0;
        if (idx >= n) idx = n - 1;
        return idx;
    }
    for (int i = 0; i < n; i++) {
        if (opt->values[i] == val) return i;
    }
    return 0;
}

static int opt_index_to_value(const NesOverlayOption *opt, int idx) {
    int n = opt_choice_count(opt);
    if (idx < 0) idx = 0;
    if (idx >= n) idx = n - 1;
    return opt->values ? opt->values[idx] : (opt->min_val + idx);
}

static void set_status_col(OverlayState *st, const char *msg, uint64_t ms, SDL_Color col) {
    snprintf(st->status_msg, sizeof(st->status_msg), "%s", msg ? msg : "");
    st->status_col = col;
    st->status_until_ms = SDL_GetTicks64() + ms;
}

static void set_status(OverlayState *st, const char *msg, uint64_t ms) {
    set_status_col(st, msg, ms, C_ON);
}

static int opt_is_enabled(const NesOverlayOption *opt) {
    return (!opt || !opt->is_enabled || opt->is_enabled()) ? 1 : 0;
}

static void show_disabled_reason(OverlayState *st, const NesOverlayOption *opt) {
    const char *reason = (opt && opt->disabled_reason && opt->disabled_reason[0])
        ? opt->disabled_reason
        : "Unavailable in current mode";
    set_status_col(st, reason, 2800, C_WARN);
}

static void flush_pending_config(OverlayState *st) {
    if (st->config_flush_pending) {
        config_save_persisted(config_path());
        st->config_flush_pending = 0;
    }
}

static void cancel_drag(OverlayState *st) {
    if (st->dragging_opt) {
        st->dragging_opt = NULL;
    }
    flush_pending_config(st);
}

static int opt_apply_value(OverlayState *st, const NesOverlayOption *opt, int new_val, int flush_disk) {
    int old_val = opt_get_int(opt);
    if (new_val == old_val) return 0;
    /* Call on_apply before mutating g_nes_config so helpers that diff against
     * the previous value (e.g. runner_set_pillarbox_border) detect the change. */
    if (opt->on_apply) {
        opt->on_apply(new_val);
    }
    if (opt->field_offset + sizeof(int) <= sizeof(NesConfig)) {
        memcpy((uint8_t *)&g_nes_config + opt->field_offset, &new_val, sizeof(int));
    }
    config_set_persisted_field(opt->field_offset, sizeof(int), &new_val);
    if (flush_disk) {
        config_save_persisted(config_path());
        if (st) st->config_flush_pending = 0;
    } else if (st) {
        st->config_flush_pending = 1;
    }
    return 1;
}

static int opt_step(OverlayState *st, const NesOverlayOption *opt, int dir) {
    if (!opt_is_enabled(opt)) {
        show_disabled_reason(st, opt);
        return 1;
    }
    int cur = opt_get_int(opt);
    int step = opt->step > 0 ? opt->step : 1;
    if (opt->type == NES_OPT_BOOL) {
        return opt_apply_value(st, opt, cur ? 0 : 1, 1);
    } else if (opt->type == NES_OPT_ENUM) {
        int n = opt_choice_count(opt);
        int idx = opt_value_to_index(opt, cur);
        idx = (idx + dir + n) % n;
        return opt_apply_value(st, opt, opt_index_to_value(opt, idx), 1);
    } else {
        int nv = cur + dir * step;
        if (nv < opt->min_val) nv = opt->min_val;
        if (nv > opt->max_val) nv = opt->max_val;
        return opt_apply_value(st, opt, nv, 1);
    }
}

static int opt_set_from_slider_x(OverlayState *st, const NesOverlayOption *opt,
                                 const SDL_Rect *track, int px, int flush_disk) {
    if (!opt_is_enabled(opt)) {
        show_disabled_reason(st, opt);
        return 1;
    }
    if (opt->type != NES_OPT_INT || track->w <= 0) return 0;
    int step = opt->step > 0 ? opt->step : 1;
    int range = opt->max_val - opt->min_val;
    if (range <= 0) return 0;
    int rel = px - track->x;
    if (rel < 0) rel = 0;
    if (rel > track->w) rel = track->w;
    int raw = opt->min_val + (int)(((int64_t)rel * range + track->w / 2) / track->w);
    int snapped = opt->min_val + ((raw - opt->min_val + step / 2) / step) * step;
    if (snapped < opt->min_val) snapped = opt->min_val;
    if (snapped > opt->max_val) snapped = opt->max_val;
    return opt_apply_value(st, opt, snapped, flush_disk);
}

static void opt_reset_to_default(OverlayState *st, const NesOverlayOption *opt) {
    if (!opt_is_enabled(opt)) {
        show_disabled_reason(st, opt);
        return;
    }
    int def_val = opt_get_default_int(st, opt);
    int cur_val = opt_get_int(opt);
    char msg[96];
    if (cur_val == def_val) {
        snprintf(msg, sizeof(msg), "Already default");
        set_status(st, msg, 1800);
        return;
    }
    opt_apply_value(st, opt, def_val, 1);
    snprintf(msg, sizeof(msg), "Reset: %s", opt->label ? opt->label : opt->key);
    set_status(st, msg, 2200);
}

static int opt_hotkey_label(const NesOverlayOption *opt, char *out, size_t out_len) {
    if (!out || out_len == 0) return 0;
    out[0] = '\0';
    if (!opt || !opt->key) return 0;
    if (keybinds_hotkey_format_by_key(opt->key, out, out_len)) return 1;
    if (strcmp(opt->key, "fullscreen") == 0) {
        snprintf(out, out_len, "Alt+Enter");
        return 1;
    }
    return 0;
}

static int tab_item_count(const OverlayState *st, int tab) {
    if (tab == NES_OVERLAY_TAB_MAIN) return MAIN_ACT_COUNT;
    return st->opt_count[tab];
}

static void register_opt_list(OverlayState *st, const NesOverlayOption *list, int count) {
    if (!list || count <= 0) return;
    for (int i = 0; i < count; i++) {
        const NesOverlayOption *o = &list[i];
        if (o->flags & NES_OPT_FLAG_HIDE) continue;
        int t = (int)o->tab;
        if (t >= 0 && t < NES_OVERLAY_TAB_COUNT && st->opt_count[t] < MAX_TAB_OPTS) {
            int idx = st->opt_count[t]++;
            st->opts[t][idx] = o;
            opt_hotkey_label(o, st->opt_hk[t][idx], sizeof(st->opt_hk[t][idx]));
            st->tab_present[t] = 1;
        }
    }
}

static int main_slot_exists(OverlayState *st) {
    if (st->cached_slot_num != st->state_slot) {
        char slot_path[1100];
        runner_savestate_slot_path(st->state_slot, slot_path, sizeof(slot_path));
        st->cached_slot_exists = file_exists(slot_path);
        st->cached_slot_num = st->state_slot;
    }
    return st->cached_slot_exists;
}

static void collect_options(OverlayState *st) {
    memset(st->opt_count, 0, sizeof(st->opt_count));
    memset(st->tab_present, 0, sizeof(st->tab_present));
    st->tab_present[NES_OVERLAY_TAB_MAIN] = 1;

    int max_players = game_get_max_players();
    if (max_players <= 0) max_players = NESRECOMP_INPUT_SEATS;

    register_opt_list(st, s_engine_options,
                      (int)(sizeof(s_engine_options) / sizeof(s_engine_options[0])));
    if (max_players >= 2) {
        register_opt_list(st, s_p2_options,
                          (int)(sizeof(s_p2_options) / sizeof(s_p2_options[0])));
    }
#if NESRECOMP_INPUT_SEATS > 2
    if (max_players >= 3) {
        register_opt_list(st, s_p34_options,
                          (int)(sizeof(s_p34_options) / sizeof(s_p34_options[0])));
    }
#endif

    int game_n = 0;
    const NesOverlayOption *game_opts = game_get_overlay_options(&game_n);
    register_opt_list(st, game_opts, game_n);
    capture_restart_boot_vals(st);
}

static void switch_tab(OverlayState *st, int dir) {
    int t = st->cur_tab;
    for (int i = 0; i < NES_OVERLAY_TAB_COUNT; i++) {
        t = (t + dir + NES_OVERLAY_TAB_COUNT) % NES_OVERLAY_TAB_COUNT;
        if (st->tab_present[t]) break;
    }
    if (t != st->cur_tab) {
        cancel_drag(st);
        st->cur_tab = t;
        st->cur_row = 0;
        st->scroll = 0;
        st->confirm_quit = 0;
    }
}

static void set_tab_direct(OverlayState *st, int tab) {
    if (tab < 0 || tab >= NES_OVERLAY_TAB_COUNT || !st->tab_present[tab]) return;
    if (tab != st->cur_tab) {
        cancel_drag(st);
        st->cur_tab = tab;
        st->cur_row = 0;
        st->scroll = 0;
        st->confirm_quit = 0;
    }
}

static void move_row(OverlayState *st, int dir) {
    int n = tab_item_count(st, st->cur_tab);
    if (n <= 0) return;
    cancel_drag(st);
    st->cur_row = (st->cur_row + dir + n) % n;
    st->confirm_quit = 0;
}

/* ---- Rendering primitives ---- */
static void init_glyph_metrics(void) {
    if (s_glyph_init) return;
    const uint8_t (*font)[8] = runner_get_font8();
    int digit_adv = 6;
    for (int i = 0; i < 96; i++) {
        char c = (char)(i + 0x20);
        if (c == ' ') {
            s_glyph_min_x[i] = 0;
            s_glyph_adv[i] = 4;
            continue;
        }
        int min_x = 8, max_x = -1;
        for (int gy = 0; gy < 8; gy++) {
            uint8_t row = font[i][gy];
            for (int gx = 0; gx < 8; gx++) {
                if (row & (1u << gx)) {
                    if (gx < min_x) min_x = gx;
                    if (gx > max_x) max_x = gx;
                }
            }
        }
        if (max_x < 0) {
            s_glyph_min_x[i] = 0;
            s_glyph_adv[i] = 4;
        } else {
            s_glyph_min_x[i] = (uint8_t)min_x;
            s_glyph_adv[i] = (uint8_t)((max_x - min_x + 1) + 1);
            if (c >= '0' && c <= '9' && s_glyph_adv[i] > digit_adv) {
                digit_adv = s_glyph_adv[i];
            }
        }
    }
    /* Keep digits tabular so sliders and percentages do not jitter. */
    for (int d = '0'; d <= '9'; d++) {
        int idx = d - 0x20;
        if (s_glyph_adv[idx] < digit_adv) s_glyph_adv[idx] = (uint8_t)digit_adv;
    }
    s_glyph_init = 1;
}

static int glyph_idx(char c) {
    unsigned char uc = (unsigned char)c;
    if (uc < 0x20 || uc > 0x7F) return '?' - 0x20;
    return (int)uc - 0x20;
}

static int text_w(const char *s, int sc) {
    if (!s || !*s) return 0;
    init_glyph_metrics();
    int w = 0;
    for (; *s; s++) w += s_glyph_adv[glyph_idx(*s)] * sc;
    return w > 0 ? (w - sc) : 0; /* drop trailing 1px gap */
}

static void draw_str(SDL_Renderer *r, int x, int y, const char *s, int sc, SDL_Color col) {
    if (!s || !*s) return;
    init_glyph_metrics();
    const uint8_t (*font)[8] = runner_get_font8();
    SDL_SetRenderDrawColor(r, col.r, col.g, col.b, col.a);
    SDL_Rect batch[256];
    int n = 0;
    int cx = x;
    for (; *s; s++) {
        int idx = glyph_idx(*s);
        int adv = s_glyph_adv[idx] * sc;
        if (*s != ' ') {
            int ox = s_glyph_min_x[idx];
            const uint8_t *glyph = font[idx];
            for (int gy = 0; gy < 8; gy++) {
                uint8_t row = glyph[gy];
                if (!row) continue;
                int gx = ox;
                while (gx < 8) {
                    while (gx < 8 && !(row & (1u << gx))) gx++;
                    if (gx >= 8) break;
                    int start = gx;
                    while (gx < 8 && (row & (1u << gx))) gx++;
                    if (n == (int)(sizeof(batch) / sizeof(batch[0]))) {
                        SDL_RenderFillRects(r, batch, n);
                        n = 0;
                    }
                    batch[n++] = (SDL_Rect){ cx + (start - ox) * sc, y + gy * sc, (gx - start) * sc, sc };
                }
            }
        }
        cx += adv;
    }
    if (n > 0) SDL_RenderFillRects(r, batch, n);
}

static void draw_rect_fill(SDL_Renderer *r, const SDL_Rect *rc, SDL_Color col) {
    SDL_SetRenderDrawColor(r, col.r, col.g, col.b, col.a);
    SDL_RenderFillRect(r, rc);
}

static void draw_rect_outline(SDL_Renderer *r, const SDL_Rect *rc, SDL_Color col) {
    SDL_SetRenderDrawColor(r, col.r, col.g, col.b, col.a);
    SDL_RenderDrawRect(r, rc);
}

static int pt_in(int x, int y, const SDL_Rect *rc) {
    return rc->w > 0 && rc->h > 0 &&
           x >= rc->x && x < rc->x + rc->w &&
           y >= rc->y && y < rc->y + rc->h;
}

static void format_clipped_px(char *dst, size_t dst_len, const char *src, int max_px, int sc) {
    if (dst_len == 0) return;
    dst[0] = '\0';
    if (!src || !*src || max_px <= 0) return;
    init_glyph_metrics();

    size_t max_chars = dst_len - 1;
    int cur_w = 0;
    size_t len = 0;
    int fits = 1;
    for (; src[len] && len < max_chars; len++) {
        int adv = s_glyph_adv[glyph_idx(src[len])] * sc;
        int next_w = (len == 0) ? (adv - sc) : (cur_w + adv);
        if (next_w > max_px) {
            fits = 0;
            break;
        }
        cur_w = next_w;
    }
    if (fits) {
        memcpy(dst, src, len);
        dst[len] = '\0';
        return;
    }

    if (max_chars < 2) return;
    int ell_w = text_w("..", sc);
    if (ell_w > max_px) return;

    size_t best = 0;
    int prefix_w = 0;
    size_t limit = max_chars - 2;
    for (size_t i = 0; src[i] && i < limit; i++) {
        int adv = s_glyph_adv[glyph_idx(src[i])] * sc;
        if (prefix_w + adv + ell_w > max_px) break;
        prefix_w += adv;
        best = i + 1;
    }
    if (best > 0) memcpy(dst, src, best);
    dst[best] = '.';
    dst[best + 1] = '.';
    dst[best + 2] = '\0';
}

static int wrap_two_lines(const char *src, int max_px, int sc,
                          char *l1, size_t l1_len, char *l2, size_t l2_len) {
    if (l1_len) l1[0] = '\0';
    if (l2_len) l2[0] = '\0';
    if (!src || !*src || max_px <= 0 || l1_len == 0) return 0;
    init_glyph_metrics();

    int cur_w = 0;
    const char *best_split = NULL;
    const char *p = src;
    int fits_all = 1;
    while (*p) {
        int adv = s_glyph_adv[glyph_idx(*p)] * sc;
        int next_w = (p == src) ? (adv - sc) : (cur_w + adv);
        if (*p == ' ' && p > src && cur_w <= max_px && (size_t)(p - src) < l1_len) {
            best_split = p;
        }
        if (next_w > max_px) {
            fits_all = 0;
            break;
        }
        cur_w = next_w;
        p++;
    }
    if (fits_all) {
        snprintf(l1, l1_len, "%s", src);
        return 1;
    }
    if (!best_split) {
        format_clipped_px(l1, l1_len, src, max_px, sc);
        return 1;
    }
    size_t n1 = (size_t)(best_split - src);
    if (n1 >= l1_len) n1 = l1_len - 1;
    memcpy(l1, src, n1);
    l1[n1] = '\0';
    const char *rest = best_split + 1;
    while (*rest == ' ') rest++;
    if (*rest && l2_len > 0) {
        format_clipped_px(l2, l2_len, rest, max_px, sc);
        return 2;
    }
    return 1;
}

/* ---- Layout + Render ---- */
static int compute_font_scale(int out_w, int out_h) {
    if (out_w >= 2040 && out_h >= 1260) return 4;
    if (out_w >= 1360 && out_h >= 840)  return 3;
    if (out_w >= 680  && out_h >= 420)  return 2;
    return 1;
}

static void ensure_scroll_visible(OverlayState *st, int visible_rows) {
    if (visible_rows < 1) visible_rows = 1;
    if (st->cur_row < st->scroll) st->scroll = st->cur_row;
    if (st->cur_row >= st->scroll + visible_rows)
        st->scroll = st->cur_row - visible_rows + 1;
    int total = tab_item_count(st, st->cur_tab);
    int max_scroll = total - visible_rows;
    if (max_scroll < 0) max_scroll = 0;
    if (st->scroll > max_scroll) st->scroll = max_scroll;
    if (st->scroll < 0) st->scroll = 0;
}

static void render_overlay(SDL_Renderer *r, OverlayState *st, OverlayLayout *lay,
                           int out_w, int out_h) {
    memset(lay, 0, sizeof(*lay));
    int sc = compute_font_scale(out_w, out_h);
    lay->font_scale = sc;
    int ch = 8 * sc;

    int pad_x = 8 * sc;
    int panel_w = out_w - 16;
    int want_w = 54 * ch;
    if (panel_w > want_w) panel_w = want_w;
    if (panel_w < 300) panel_w = out_w > 300 ? 300 : out_w;

    int hdr_h = ch + 8 * sc;
    int tab_h = ch + 7 * sc;
    int foot_h = ch * 3 + 16 * sc; /* 2 wrapped help lines + legend/restart bar */
    int row_h = ch + 6 * sc;
    int max_panel_h = out_h - 16;
    int panel_h = max_panel_h > 680 * sc / 2 ? 680 * sc / 2 : max_panel_h;
    if (panel_h < hdr_h + tab_h + foot_h + row_h * 4)
        panel_h = max_panel_h;

    lay->panel = (SDL_Rect){
        (out_w - panel_w) / 2,
        (out_h - panel_h) / 2,
        panel_w,
        panel_h
    };
    lay->row_h = row_h;

    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);

    /* Dimmed full-screen backdrop */
    SDL_Rect full = { 0, 0, out_w, out_h };
    draw_rect_fill(r, &full, C_BG_DIM);

    /* Panel shell + header */
    draw_rect_fill(r, &lay->panel, C_PANEL_BG);
    SDL_Rect hdr = { lay->panel.x, lay->panel.y, lay->panel.w, hdr_h };
    draw_rect_fill(r, &hdr, C_PANEL_HDR);
    SDL_Rect accent_top = { lay->panel.x, lay->panel.y, lay->panel.w, sc > 1 ? 2 * sc / 2 : 1 };
    draw_rect_fill(r, &accent_top, C_ACCENT);
    draw_rect_outline(r, &lay->panel, C_BORDER);

    draw_str(r, lay->panel.x + pad_x, lay->panel.y + (hdr_h - ch) / 2,
             "PAUSE MENU", sc, C_TEXT);

    uint64_t now = SDL_GetTicks64();
    if (st->status_msg[0] && now < st->status_until_ms) {
        int title_w = text_w("PAUSE MENU", sc);
        int max_status_px = lay->panel.w - pad_x * 2 - title_w - 2 * ch;
        if (max_status_px > 0) {
            char sbuf[96];
            format_clipped_px(sbuf, sizeof(sbuf), st->status_msg, max_status_px, sc);
            int sw = text_w(sbuf, sc);
            draw_str(r, lay->panel.x + lay->panel.w - pad_x - sw,
                     lay->panel.y + (hdr_h - ch) / 2,
                     sbuf, sc, st->status_col);
        }
    } else {
        if (st->status_msg[0] && now >= st->status_until_ms) {
            st->status_msg[0] = '\0';
        }
        const char *badge = game_get_overlay_badge();
        if (badge && badge[0]) {
            int title_w = text_w("PAUSE MENU", sc);
            int max_badge_px = lay->panel.w - pad_x * 2 - title_w - 2 * ch;
            if (max_badge_px > 0) {
                char bbuf[48];
                format_clipped_px(bbuf, sizeof(bbuf), badge, max_badge_px, sc);
                int bw = text_w(bbuf, sc);
                draw_str(r, lay->panel.x + lay->panel.w - pad_x - bw,
                         lay->panel.y + (hdr_h - ch) / 2,
                         bbuf, sc, C_TEXT_MUTED);
            }
        }
    }

    /* Tab bar */
    int tab_y = lay->panel.y + hdr_h;
    SDL_Rect tab_div = { lay->panel.x + 1, tab_y + tab_h - 1, lay->panel.w - 2, 1 };
    draw_rect_fill(r, &tab_div, C_DIVIDER);

    int vis_tabs = 0;
    for (int t = 0; t < NES_OVERLAY_TAB_COUNT; t++)
        if (st->tab_present[t]) vis_tabs++;
    if (vis_tabs < 1) vis_tabs = 1;
    int tx = lay->panel.x + 1;
    int tw_base = (lay->panel.w - 2) / vis_tabs;
    int t_idx = 0;
    for (int t = 0; t < NES_OVERLAY_TAB_COUNT; t++) {
        if (!st->tab_present[t]) continue;
        int tw = (t_idx == vis_tabs - 1) ? (lay->panel.x + lay->panel.w - 1 - tx) : tw_base;
        SDL_Rect tr = { tx, tab_y, tw, tab_h - 1 };
        lay->tab_rects[t] = tr;
        int active = (t == st->cur_tab);
        int hovered = (t == st->hover_tab);
        if (active) {
            draw_rect_fill(r, &tr, C_ROW_SEL);
            SDL_Rect ul = { tr.x + 2, tr.y + tr.h - (sc >= 2 ? 3 : 2), tr.w - 4, (sc >= 2 ? 3 : 2) };
            draw_rect_fill(r, &ul, C_ACCENT);
        } else if (hovered) {
            draw_rect_fill(r, &tr, C_ROW_HOVER);
        }
        int lw = text_w(s_tab_names[t], sc);
        draw_str(r, tr.x + (tr.w - lw) / 2, tr.y + (tr.h - ch) / 2,
                 s_tab_names[t], sc,
                 (active || hovered) ? C_TEXT : C_TEXT_DIM);
        tx += tw;
        t_idx++;
    }

    /* Content area */
    int content_y = tab_y + tab_h + 4 * sc;
    int foot_y = lay->panel.y + lay->panel.h - foot_h;
    int content_h = foot_y - content_y - 2 * sc;
    int visible_rows = content_h / row_h;
    if (visible_rows < 1) visible_rows = 1;

    int total = tab_item_count(st, st->cur_tab);
    ensure_scroll_visible(st, visible_rows);
    lay->first_row_index = st->scroll;

    int ctrl_zone_w = text_w("Color Match", sc) + 6 * ch;
    int min_ctrl_w = 14 * ch;
    if (ctrl_zone_w < min_ctrl_w) ctrl_zone_w = min_ctrl_w;
    int max_ctrl_w = (lay->panel.w - pad_x * 2) * 38 / 100;
    if (ctrl_zone_w > max_ctrl_w) ctrl_zone_w = max_ctrl_w;
    int row_x = lay->panel.x + pad_x / 2;
    int row_w = lay->panel.w - pad_x;
    if (total > visible_rows) row_w -= 4 * sc; /* scrollbar room */

    int pending_restart = any_option_needs_restart(st);
    int slot_exists_cached = (st->cur_tab == NES_OVERLAY_TAB_MAIN) ? main_slot_exists(st) : 0;

    char footer_help_buf[192];
    const char *footer_help = "";
    int drawn = 0;
    for (int i = st->scroll; i < total && drawn < visible_rows; i++, drawn++) {
        SDL_Rect rr = { row_x, content_y + drawn * row_h, row_w, row_h - sc };
        lay->row_rects[drawn] = rr;
        int sel = (i == st->cur_row);
        int hov = (i == st->hover_row);
        if (sel) {
            draw_rect_fill(r, &rr, C_ROW_SEL);
            SDL_Rect bar = { rr.x, rr.y, sc > 1 ? 3 : 2, rr.h };
            draw_rect_fill(r, &bar, C_ACCENT);
        } else if (hov) {
            draw_rect_fill(r, &rr, C_ROW_HOVER);
        }

        int ty = rr.y + (rr.h - ch) / 2;
        int lx = rr.x + pad_x / 2;

        if (st->cur_tab == NES_OVERLAY_TAB_MAIN) {
            int slot_exists = slot_exists_cached;
            if (i == MAIN_ACT_RESUME) {
                draw_str(r, lx, ty, "Resume", sc, C_TEXT);
                if (sel) footer_help = "Close the menu and continue playing.";
            } else if (i == MAIN_ACT_SLOT) {
                draw_str(r, lx, ty, "State Slot", sc, C_TEXT);
                char val_buf[32];
                snprintf(val_buf, sizeof(val_buf), "%d (%s)", st->state_slot,
                         slot_exists ? "Saved" : "Empty");
                SDL_Rect dr = { rr.x + rr.w - ctrl_zone_w, rr.y, 2 * ch, rr.h };
                SDL_Rect ir = { rr.x + rr.w - 2 * ch, rr.y, 2 * ch, rr.h };
                lay->dec_rects[drawn] = dr;
                lay->inc_rects[drawn] = ir;
                draw_str(r, dr.x + (dr.w - ch) / 2, ty, "<", sc, sel ? C_ACCENT : C_TEXT_DIM);
                draw_str(r, ir.x + (ir.w - ch) / 2, ty, ">", sc, sel ? C_ACCENT : C_TEXT_DIM);
                int vw = text_w(val_buf, sc);
                int mid_x = dr.x + dr.w;
                int mid_w = ir.x - mid_x;
                draw_str(r, mid_x + (mid_w - vw) / 2, ty, val_buf, sc,
                         slot_exists ? C_ON : C_TEXT_DIM);
                if (sel) footer_help = "Select save state slot (1-12, matches F1-F12).";
            } else if (i == MAIN_ACT_SAVE_STATE) {
                draw_str(r, lx, ty, "Save State", sc, C_TEXT);
                char tag[24];
                snprintf(tag, sizeof(tag), "Slot %d", st->state_slot);
                int tw = text_w(tag, sc);
                draw_str(r, rr.x + rr.w - pad_x / 2 - tw, ty, tag, sc, C_TEXT_DIM);
                if (sel) footer_help = "Save current progress to the selected slot.";
            } else if (i == MAIN_ACT_LOAD_STATE) {
                draw_str(r, lx, ty, "Load State", sc, slot_exists ? C_TEXT : C_TEXT_MUTED);
                const char *tag = slot_exists ? "Ready" : "Empty";
                int tw = text_w(tag, sc);
                draw_str(r, rr.x + rr.w - pad_x / 2 - tw, ty, tag, sc,
                         slot_exists ? C_ON : C_TEXT_MUTED);
                if (sel) footer_help = slot_exists
                    ? "Restore the selected save state and resume."
                    : "Selected slot has no saved state yet.";
            } else if (i == MAIN_ACT_QUIT) {
                const char *ql = st->confirm_quit ? "Confirm Quit? (Press again)" : "Quit";
                draw_str(r, lx, ty, ql, sc, st->confirm_quit ? C_WARN : C_DANGER);
                if (sel) footer_help = st->confirm_quit
                    ? "Press Enter/A/Click again to exit, or Esc/B to cancel."
                    : "Exit the game (asks for confirmation).";
            }
        } else {
            const NesOverlayOption *opt = st->opts[st->cur_tab][i];
            int enabled = opt_is_enabled(opt);
            int restart = opt_needs_restart(opt);
            int modified = !opt_is_default(st, opt);
            if (sel) {
                if (!enabled && opt->disabled_reason && opt->disabled_reason[0]) {
                    if (opt->help && opt->help[0]) {
                        snprintf(footer_help_buf, sizeof(footer_help_buf), "%s - %s",
                                 opt->disabled_reason, opt->help);
                    } else {
                        snprintf(footer_help_buf, sizeof(footer_help_buf), "%s",
                                 opt->disabled_reason);
                    }
                    footer_help = footer_help_buf;
                } else {
                    footer_help = opt->help ? opt->help : "";
                }
            }

            const char *hk_buf = st->opt_hk[st->cur_tab][i];
            int has_hk = (hk_buf[0] != '\0');
            int badge_w = restart ? (ch + sc * 4) : (modified ? sc * 6 : 0);
            int hk_pill_w = has_hk ? (text_w(hk_buf, sc) + sc * 6) : 0;
            int hk_reserve = has_hk ? (hk_pill_w + sc * 4) : 0;

            int is_sub = (opt->flags & NES_OPT_FLAG_SUB) != 0;
            int sub_indent = is_sub ? (2 * ch) : 0;
            int draw_lx = lx + sub_indent;
            if (is_sub) {
                int line_t = sc >= 2 ? 2 : 1;
                int stem_x = lx + ch / 2;
                int mid_y  = rr.y + rr.h / 2;
                int next_is_sub = (i + 1 < total) &&
                    ((st->opts[st->cur_tab][i + 1]->flags & NES_OPT_FLAG_SUB) != 0);
                int stem_top = rr.y - sc;
                int stem_bot = next_is_sub ? (rr.y + row_h - sc) : (mid_y + line_t);
                SDL_Color tree_col = (sel && enabled) ? C_ACCENT
                                   : (enabled ? C_TEXT_DIM : C_DIVIDER);
                SDL_Rect vline = { stem_x, stem_top, line_t, stem_bot - stem_top };
                draw_rect_fill(r, &vline, tree_col);
                int hlen = (draw_lx - sc * 3) - stem_x;
                if (hlen > 0) {
                    SDL_Rect hline = { stem_x, mid_y, hlen, line_t };
                    draw_rect_fill(r, &hline, tree_col);
                }
            }

            int label_area_w = rr.w - ctrl_zone_w - pad_x - sub_indent;
            if (has_hk && label_area_w - badge_w - hk_reserve < 4 * ch) {
                has_hk = 0;
                hk_pill_w = 0;
                hk_reserve = 0;
            }
            int max_lbl_px = label_area_w - badge_w - hk_reserve;
            char lbl[64];
            format_clipped_px(lbl, sizeof(lbl), opt->label, max_lbl_px, sc);
            draw_str(r, draw_lx, ty, lbl, sc, enabled ? C_TEXT : C_TEXT_MUTED);
            int after_lbl_x = draw_lx + text_w(lbl, sc) + sc * 3;
            if (restart) {
                draw_str(r, after_lbl_x, ty, "*", sc, C_WARN);
                after_lbl_x += text_w("*", sc) + sc * 3;
            } else if (modified) {
                int ds = sc >= 2 ? sc * 2 : 2;
                SDL_Rect dot = { after_lbl_x, rr.y + (rr.h - ds) / 2, ds, ds };
                draw_rect_fill(r, &dot, enabled ? C_ACCENT : C_TEXT_MUTED);
                after_lbl_x += ds + sc * 3;
            }
            if (has_hk) {
                int kp_h = ch + sc * 2;
                if (kp_h > rr.h - sc * 2) kp_h = rr.h - sc * 2;
                SDL_Rect kp = { after_lbl_x + sc, rr.y + (rr.h - kp_h) / 2, hk_pill_w, kp_h };
                draw_rect_fill(r, &kp, C_KEY_BG);
                draw_rect_outline(r, &kp, (sel && enabled) ? C_ACCENT : C_KEY_BORDER);
                int kw = text_w(hk_buf, sc);
                draw_str(r, kp.x + (kp.w - kw) / 2, kp.y + (kp.h - ch) / 2,
                         hk_buf, sc, !enabled ? C_TEXT_MUTED : (sel ? C_TEXT : C_TEXT_DIM));
            }

            int val = opt_get_int(opt);
            int ctrl_x = rr.x + rr.w - ctrl_zone_w;
            if (opt->type == NES_OPT_BOOL) {
                const char *txt = val ? "ON" : "OFF";
                int pill_w = text_w("OFF", sc) + 3 * ch;
                SDL_Rect pill = { rr.x + rr.w - pad_x / 2 - pill_w, rr.y + 2 * sc,
                                  pill_w, rr.h - 4 * sc };
                draw_rect_fill(r, &pill, (val && enabled) ? C_PILL_ON_BG : C_PILL_OF_BG);
                draw_rect_outline(r, &pill, (val && enabled) ? C_ON : C_PILL_OF_BD);
                int pw = text_w(txt, sc);
                draw_str(r, pill.x + (pill.w - pw) / 2, ty, txt, sc,
                         !enabled ? C_TEXT_MUTED : (val ? C_ON : C_OFF));
            } else if (opt->type == NES_OPT_ENUM) {
                int idx = opt_value_to_index(opt, val);
                const char *choice = opt->choices ? opt->choices[idx] : "?";
                int arr_w = 2 * ch;
                SDL_Rect dr = { ctrl_x, rr.y, arr_w, rr.h };
                SDL_Rect ir = { rr.x + rr.w - arr_w, rr.y, arr_w, rr.h };
                lay->dec_rects[drawn] = dr;
                lay->inc_rects[drawn] = ir;
                SDL_Color arr_col = !enabled ? C_TEXT_MUTED : (sel ? C_ACCENT : C_TEXT_DIM);
                draw_str(r, dr.x + (dr.w - text_w("<", sc)) / 2, ty, "<", sc, arr_col);
                draw_str(r, ir.x + (ir.w - text_w(">", sc)) / 2, ty, ">", sc, arr_col);
                int mid_x = dr.x + dr.w;
                int mid_w = ir.x - mid_x;
                char cbuf[32];
                format_clipped_px(cbuf, sizeof(cbuf), choice, mid_w - sc * 2, sc);
                int cw = text_w(cbuf, sc);
                draw_str(r, mid_x + (mid_w - cw) / 2, ty, cbuf, sc,
                         enabled ? C_TEXT : C_TEXT_MUTED);
            } else if (opt->type == NES_OPT_INT) {
                int arr_w = 2 * ch;
                SDL_Rect dr = { ctrl_x, rr.y, arr_w, rr.h };
                SDL_Rect ir = { rr.x + rr.w - arr_w, rr.y, arr_w, rr.h };
                lay->dec_rects[drawn] = dr;
                lay->inc_rects[drawn] = ir;
                SDL_Color arr_col = !enabled ? C_TEXT_MUTED : (sel ? C_ACCENT : C_TEXT_DIM);
                draw_str(r, dr.x + (dr.w - text_w("<", sc)) / 2, ty, "<", sc, arr_col);
                draw_str(r, ir.x + (ir.w - text_w(">", sc)) / 2, ty, ">", sc, arr_col);

                char vbuf[24];
                snprintf(vbuf, sizeof(vbuf), "%d%s", val, opt->suffix ? opt->suffix : "");
                int vw = text_w(vbuf, sc);
                int val_area_w = text_w("100%", sc) + sc * 2;
                int track_x = dr.x + dr.w + sc;
                int track_w = ir.x - val_area_w - track_x - sc * 2;
                if (track_w > ch) {
                    int track_h = ch / 2;
                    if (track_h < 4) track_h = 4;
                    SDL_Rect trk = { track_x, rr.y + (rr.h - track_h) / 2, track_w, track_h };
                    lay->slider_rects[drawn] = (SDL_Rect){ track_x, rr.y, track_w, rr.h };
                    draw_rect_fill(r, &trk, C_TRACK_BG);
                    int range = opt->max_val - opt->min_val;
                    int clamped_val = val < opt->min_val ? opt->min_val
                                    : (val > opt->max_val ? opt->max_val : val);
                    int fw = range > 0 ? (int)(((int64_t)(clamped_val - opt->min_val) * track_w) / range) : 0;
                    if (fw > track_w) fw = track_w;
                    if (fw > 0) {
                        SDL_Rect fill = { trk.x, trk.y, fw, trk.h };
                        draw_rect_fill(r, &fill, enabled ? C_ACCENT : C_TEXT_MUTED);
                    }
                    draw_rect_outline(r, &trk, C_BORDER);
                }
                draw_str(r, ir.x - vw - sc, ty, vbuf, sc, enabled ? C_TEXT : C_TEXT_MUTED);
            }
        }
    }
    lay->row_visible_count = drawn;

    /* Scrollbar when tab overflows */
    if (total > visible_rows) {
        int sb_x = lay->panel.x + lay->panel.w - pad_x / 2 - 2 * sc;
        int sb_h = visible_rows * row_h - sc;
        SDL_Rect sb_bg = { sb_x, content_y, 2 * sc, sb_h };
        draw_rect_fill(r, &sb_bg, C_TRACK_BG);
        int th = (sb_h * visible_rows) / total;
        if (th < 4 * sc) th = 4 * sc;
        int max_scroll = total - visible_rows;
        int ty = content_y + (max_scroll > 0 ? ((sb_h - th) * st->scroll) / max_scroll : 0);
        SDL_Rect sb_thumb = { sb_x, ty, 2 * sc, th };
        draw_rect_fill(r, &sb_thumb, C_ACCENT);
    }

    /* Footer: wrapped help text + highlighted restart notice or controls legend */
    SDL_Rect fdiv = { lay->panel.x + 1, foot_y, lay->panel.w - 2, 1 };
    draw_rect_fill(r, &fdiv, C_DIVIDER);

    int max_fpx = lay->panel.w - pad_x * 2;
    char hl1[128], hl2[128];
    wrap_two_lines(footer_help, max_fpx, sc, hl1, sizeof(hl1), hl2, sizeof(hl2));
    draw_str(r, lay->panel.x + pad_x, foot_y + 3 * sc, hl1, sc, C_TEXT_DIM);
    if (hl2[0]) {
        draw_str(r, lay->panel.x + pad_x, foot_y + 3 * sc + ch + 2 * sc, hl2, sc, C_TEXT_DIM);
    }

    int leg_y = foot_y + foot_h - ch - 4 * sc;
    if (pending_restart) {
        SDL_Rect rbar = { lay->panel.x + pad_x / 2, leg_y - 2 * sc,
                          lay->panel.w - pad_x, ch + 4 * sc };
        draw_rect_fill(r, &rbar, C_WARN_BG);
        draw_rect_outline(r, &rbar, C_WARN);
        const char *rmsg = "* Restart game to apply marked changes";
        char rbuf[96];
        format_clipped_px(rbuf, sizeof(rbuf), rmsg, max_fpx, sc);
        int rw = text_w(rbuf, sc);
        draw_str(r, lay->panel.x + (lay->panel.w - rw) / 2, leg_y, rbuf, sc, C_WARN);
    } else {
        const char *legend = (st->cur_tab == NES_OVERLAY_TAB_MAIN)
            ? "Arrows/Stick Move  |  Enter/A Select  |  Q/E LB/RB Tabs  |  Esc/B Back"
            : "Enter/A Edit  |  R/Y/RMB Reset  |  Q/E LB/RB Tabs  |  Esc/B Back";
        char leg_buf[128];
        format_clipped_px(leg_buf, sizeof(leg_buf), legend, max_fpx, sc);
        draw_str(r, lay->panel.x + pad_x, leg_y, leg_buf, sc, C_TEXT_MUTED);
    }
}

/* ---- Actions ---- */
static OverlayResult activate_row(OverlayState *st, int *should_close) {
    if (st->cur_tab == NES_OVERLAY_TAB_MAIN) {
        if (st->cur_row == MAIN_ACT_RESUME) {
            *should_close = 1;
        } else if (st->cur_row == MAIN_ACT_SLOT) {
            st->state_slot = (st->state_slot % 12) + 1;
            st->confirm_quit = 0;
        } else if (st->cur_row == MAIN_ACT_SAVE_STATE) {
            char msg[64];
            if (runner_savestate_save_slot(st->state_slot)) {
                snprintf(msg, sizeof(msg), "Saved Slot %d", st->state_slot);
                set_status(st, msg, 2500);
                st->cached_slot_num = -1;
            } else {
                snprintf(msg, sizeof(msg), "Save failed (%d)", st->state_slot);
                set_status_col(st, msg, 2500, C_WARN);
            }
            st->confirm_quit = 0;
        } else if (st->cur_row == MAIN_ACT_LOAD_STATE) {
            char msg[64];
            if (!main_slot_exists(st)) {
                snprintf(msg, sizeof(msg), "Slot %d empty", st->state_slot);
                set_status_col(st, msg, 2200, C_WARN);
            } else if (runner_savestate_load_slot(st->state_slot)) {
                *should_close = 1;
            } else {
                snprintf(msg, sizeof(msg), "Load failed (%d)", st->state_slot);
                set_status_col(st, msg, 2500, C_WARN);
            }
            st->confirm_quit = 0;
        } else if (st->cur_row == MAIN_ACT_QUIT) {
            if (st->confirm_quit) return OVERLAY_RESULT_QUIT;
            st->confirm_quit = 1;
        }
        return OVERLAY_RESULT_RESUME;
    }

    const NesOverlayOption *opt = st->opts[st->cur_tab][st->cur_row];
    opt_step(st, opt, 1);
    return OVERLAY_RESULT_RESUME;
}

static int adjust_row(OverlayState *st, int dir) {
    if (st->cur_tab == NES_OVERLAY_TAB_MAIN) {
        if (st->cur_row == MAIN_ACT_SLOT) {
            st->state_slot = ((st->state_slot - 1 + dir + 12) % 12) + 1;
            return 1;
        }
        return 0;
    }
    const NesOverlayOption *opt = st->opts[st->cur_tab][st->cur_row];
    return opt_step(st, opt, dir);
}

static void mouse_to_output_px(SDL_Window *win, SDL_Renderer *r,
                               int *ox, int *oy) {
    /* Read raw window coordinates via SDL_GetMouseState() instead of
     * ev.motion/ev.button: when the renderer has a non-zero logical size
     * (e.g. 256x240), SDL2's internal RendererEventWatch rewrites mouse event
     * coordinates into quantized logical/viewport space, breaking hit-testing
     * against full-output overlay rects. */
    int wx = 0, wy = 0;
    SDL_GetMouseState(&wx, &wy);
    int win_w = 1, win_h = 1, out_w = 1, out_h = 1;
    SDL_GetWindowSize(win, &win_w, &win_h);
    SDL_GetRendererOutputSize(r, &out_w, &out_h);
    if (win_w < 1) win_w = 1;
    if (win_h < 1) win_h = 1;
    *ox = (int)((int64_t)wx * out_w / win_w);
    *oy = (int)((int64_t)wy * out_h / win_h);
}

static int handle_mouse_move(OverlayState *st, const OverlayLayout *lay,
                             SDL_Window *win, SDL_Renderer *r) {
    int px = 0, py = 0;
    mouse_to_output_px(win, r, &px, &py);

    if (st->dragging_opt && st->cur_tab != NES_OVERLAY_TAB_MAIN) {
        return opt_set_from_slider_x(st, st->dragging_opt, &st->dragging_track, px, 0);
    }

    int prev_tab = st->hover_tab;
    int prev_row = st->hover_row;
    int prev_cur = st->cur_row;
    int prev_quit = st->confirm_quit;

    st->hover_tab = -1;
    st->hover_row = -1;
    for (int t = 0; t < NES_OVERLAY_TAB_COUNT; t++) {
        if (st->tab_present[t] && pt_in(px, py, &lay->tab_rects[t])) {
            st->hover_tab = t;
            break;
        }
    }
    if (st->hover_tab < 0) {
        for (int i = 0; i < lay->row_visible_count; i++) {
            if (pt_in(px, py, &lay->row_rects[i])) {
                int abs_idx = lay->first_row_index + i;
                st->hover_row = abs_idx;
                if (st->cur_row != abs_idx) {
                    st->cur_row = abs_idx;
                    st->confirm_quit = 0;
                }
                break;
            }
        }
    }

    return (st->hover_tab != prev_tab || st->hover_row != prev_row ||
            st->cur_row != prev_cur || st->confirm_quit != prev_quit);
}

static OverlayResult handle_mouse_down(OverlayState *st, const OverlayLayout *lay,
                                       SDL_Window *win, SDL_Renderer *r,
                                       Uint8 button, int *should_close,
                                       int *changed_out) {
    int px = 0, py = 0;
    mouse_to_output_px(win, r, &px, &py);

    if (button == SDL_BUTTON_RIGHT) {
        if (st->cur_tab != NES_OVERLAY_TAB_MAIN) {
            for (int i = 0; i < lay->row_visible_count; i++) {
                if (!pt_in(px, py, &lay->row_rects[i])) continue;
                int abs_idx = lay->first_row_index + i;
                st->cur_row = abs_idx;
                opt_reset_to_default(st, st->opts[st->cur_tab][abs_idx]);
                if (changed_out) *changed_out = 1;
                break;
            }
        }
        return OVERLAY_RESULT_RESUME;
    }

    if (button != SDL_BUTTON_LEFT) return OVERLAY_RESULT_RESUME;

    for (int t = 0; t < NES_OVERLAY_TAB_COUNT; t++) {
        if (st->tab_present[t] && pt_in(px, py, &lay->tab_rects[t])) {
            if (st->cur_tab != t) {
                set_tab_direct(st, t);
                if (changed_out) *changed_out = 1;
            }
            return OVERLAY_RESULT_RESUME;
        }
    }
    for (int i = 0; i < lay->row_visible_count; i++) {
        if (!pt_in(px, py, &lay->row_rects[i])) continue;
        int abs_idx = lay->first_row_index + i;
        if (st->cur_row != abs_idx) {
            st->cur_row = abs_idx;
            st->confirm_quit = 0;
        }
        if (changed_out) *changed_out = 1;
        if (st->cur_tab == NES_OVERLAY_TAB_MAIN) {
            if (abs_idx == MAIN_ACT_SLOT) {
                if (pt_in(px, py, &lay->dec_rects[i])) { adjust_row(st, -1); return OVERLAY_RESULT_RESUME; }
                if (pt_in(px, py, &lay->inc_rects[i])) { adjust_row(st,  1); return OVERLAY_RESULT_RESUME; }
            }
            return activate_row(st, should_close);
        }
        const NesOverlayOption *opt = st->opts[st->cur_tab][abs_idx];
        if (pt_in(px, py, &lay->dec_rects[i])) { opt_step(st, opt, -1); return OVERLAY_RESULT_RESUME; }
        if (pt_in(px, py, &lay->inc_rects[i])) { opt_step(st, opt,  1); return OVERLAY_RESULT_RESUME; }
        if (opt->type == NES_OPT_INT && pt_in(px, py, &lay->slider_rects[i])) {
            /* Window Scale resizes and recenters the OS window under the cursor,
             * so treat clicks as single jumps instead of arming a continuous drag. */
            int no_drag = (opt->key && strcmp(opt->key, "window_scale") == 0);
            opt_set_from_slider_x(st, opt, &lay->slider_rects[i], px, no_drag ? 1 : 0);
            if (!no_drag && opt_is_enabled(opt)) {
                st->dragging_opt = opt;
                st->dragging_track = lay->slider_rects[i];
            }
            return OVERLAY_RESULT_RESUME;
        }
        return activate_row(st, should_close);
    }
    return OVERLAY_RESULT_RESUME;
}

static void handle_back(OverlayState *st, int *should_close) {
    if (st->confirm_quit) {
        st->confirm_quit = 0;
        return;
    }
    *should_close = 1;
}

OverlayResult overlay_menu_run(const OverlayContext *ctx) {
    if (!ctx || !ctx->window || !ctx->renderer) return OVERLAY_RESULT_RESUME;

    OverlayState st;
    memset(&st, 0, sizeof(st));
    st.state_slot = 1;
    st.cached_slot_num = -1;
    st.status_col = C_ON;
    st.hover_tab = -1;
    st.hover_row = -1;
    st.axis_which_x = -1;
    st.axis_which_y = -1;
    st.dpad_which_x = -1;
    st.dpad_which_y = -1;
    config_set_defaults(&st.defaults);
    collect_options(&st);

    OverlayLayout lay;
    memset(&lay, 0, sizeof(lay));

    int should_close = 0;
    int dirty = 1;
    OverlayResult result = OVERLAY_RESULT_RESUME;
    SDL_Renderer *r = ctx->renderer;

    while (!should_close && result == OVERLAY_RESULT_RESUME) {
        if (dirty) {
            if (ctx->present_background) {
                ctx->present_background();
            }
            int saved_lw = 0, saved_lh = 0;
            SDL_bool saved_int = SDL_RenderGetIntegerScale(r);
            SDL_RenderGetLogicalSize(r, &saved_lw, &saved_lh);
            SDL_BlendMode saved_blend = SDL_BLENDMODE_NONE;
            SDL_GetRenderDrawBlendMode(r, &saved_blend);
            uint8_t sr = 0, sg = 0, sb = 0, sa = 255;
            SDL_GetRenderDrawColor(r, &sr, &sg, &sb, &sa);

            SDL_RenderSetIntegerScale(r, SDL_FALSE);
            SDL_RenderSetLogicalSize(r, 0, 0);

            int out_w = 0, out_h = 0;
            SDL_GetRendererOutputSize(r, &out_w, &out_h);
            if (out_w > 0 && out_h > 0) {
                render_overlay(r, &st, &lay, out_w, out_h);
            }

            SDL_SetRenderDrawColor(r, sr, sg, sb, sa);
            SDL_SetRenderDrawBlendMode(r, saved_blend);
            SDL_RenderSetLogicalSize(r, saved_lw, saved_lh);
            SDL_RenderSetIntegerScale(r, saved_int);
            SDL_RenderPresent(r);
            dirty = 0;
        }

        SDL_Event ev;
        int eff_y = st.axis_dir_y ? st.axis_dir_y : st.dpad_dir_y;
        int eff_x = st.axis_dir_x ? st.axis_dir_x : st.dpad_dir_x;
        int has_event = 0;
        if (eff_y == 0 && eff_x == 0 && !st.status_msg[0]) {
            has_event = SDL_WaitEvent(&ev);
        } else {
            uint64_t now_wait = SDL_GetTicks64();
            uint64_t next_dl = UINT64_MAX;
            if (eff_y != 0 && st.next_rep_y_ms < next_dl) next_dl = st.next_rep_y_ms;
            if (eff_x != 0 && st.next_rep_x_ms < next_dl) next_dl = st.next_rep_x_ms;
            if (st.status_msg[0] && st.status_until_ms < next_dl) next_dl = st.status_until_ms;
            int timeout_ms = (next_dl <= now_wait) ? 1
                           : (next_dl - now_wait > 1000u ? 1000 : (int)(next_dl - now_wait));
            has_event = SDL_WaitEventTimeout(&ev, timeout_ms);
        }

        if (has_event) {
            do {
                if (ctx->on_event_passthrough) {
                    ctx->on_event_passthrough(&ev);
                }
                if (ev.type == SDL_QUIT ||
                    (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE)) {
                    result = OVERLAY_RESULT_QUIT;
                    break;
                }
                if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
                    SDL_JoystickID rem = ev.cdevice.which;
                    if (st.axis_dir_x != 0 && st.axis_which_x == rem) st.axis_dir_x = 0;
                    if (st.axis_dir_y != 0 && st.axis_which_y == rem) st.axis_dir_y = 0;
                    if (st.dpad_dir_x != 0 && st.dpad_which_x == rem) st.dpad_dir_x = 0;
                    if (st.dpad_dir_y != 0 && st.dpad_which_y == rem) st.dpad_dir_y = 0;
                } else if (ev.type == SDL_WINDOWEVENT &&
                    (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                     ev.window.event == SDL_WINDOWEVENT_EXPOSED ||
                     ev.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED)) {
                    if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                        cancel_drag(&st);
                    }
                    dirty = 1;
                } else if (ev.type == SDL_KEYDOWN) {
                    SDL_Keycode sym = ev.key.keysym.sym;
                    SDL_Keymod mod = (SDL_Keymod)ev.key.keysym.mod;
                    if (sym == SDLK_ESCAPE && !ev.key.repeat) {
                        handle_back(&st, &should_close);
                        dirty = 1;
                    } else if (sym == SDLK_UP) {
                        move_row(&st, -1);
                        dirty = 1;
                    } else if (sym == SDLK_DOWN) {
                        move_row(&st, 1);
                        dirty = 1;
                    } else if (sym == SDLK_LEFT) {
                        if (adjust_row(&st, -1)) dirty = 1;
                    } else if (sym == SDLK_RIGHT) {
                        if (adjust_row(&st, 1)) dirty = 1;
                    } else if ((sym == SDLK_RETURN || sym == SDLK_KP_ENTER || sym == SDLK_SPACE) && !ev.key.repeat) {
                        if ((sym == SDLK_RETURN || sym == SDLK_KP_ENTER) && (mod & KMOD_ALT)) {
                            runner_toggle_fullscreen_hotkey();
                        } else {
                            result = activate_row(&st, &should_close);
                        }
                        dirty = 1;
                    } else if (sym == SDLK_q && !ev.key.repeat) {
                        switch_tab(&st, -1);
                        dirty = 1;
                    } else if (sym == SDLK_e && !ev.key.repeat) {
                        switch_tab(&st, 1);
                        dirty = 1;
                    } else if (sym == SDLK_TAB && !ev.key.repeat) {
                        switch_tab(&st, (mod & KMOD_SHIFT) ? -1 : 1);
                        dirty = 1;
                    } else if ((sym == SDLK_r || sym == SDLK_BACKSPACE || sym == SDLK_DELETE) &&
                               !ev.key.repeat && st.cur_tab != NES_OVERLAY_TAB_MAIN) {
                        opt_reset_to_default(&st, st.opts[st.cur_tab][st.cur_row]);
                        dirty = 1;
                    }
                } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                    Uint8 btn = ev.cbutton.button;
                    SDL_JoystickID which = ev.cbutton.which;
                    uint64_t now = SDL_GetTicks64();
                    if (btn == SDL_CONTROLLER_BUTTON_GUIDE) {
                        should_close = 1;
                        dirty = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_B) {
                        handle_back(&st, &should_close);
                        dirty = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_A) {
                        result = activate_row(&st, &should_close);
                        dirty = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_Y && st.cur_tab != NES_OVERLAY_TAB_MAIN) {
                        opt_reset_to_default(&st, st.opts[st.cur_tab][st.cur_row]);
                        dirty = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
                        st.dpad_dir_y = -1;
                        st.dpad_which_y = which;
                        st.next_rep_y_ms = now + REPEAT_DELAY_MS;
                        move_row(&st, -1);
                        dirty = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
                        st.dpad_dir_y = 1;
                        st.dpad_which_y = which;
                        st.next_rep_y_ms = now + REPEAT_DELAY_MS;
                        move_row(&st, 1);
                        dirty = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
                        st.dpad_dir_x = -1;
                        st.dpad_which_x = which;
                        st.next_rep_x_ms = now + REPEAT_DELAY_MS;
                        if (adjust_row(&st, -1)) dirty = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
                        st.dpad_dir_x = 1;
                        st.dpad_which_x = which;
                        st.next_rep_x_ms = now + REPEAT_DELAY_MS;
                        if (adjust_row(&st, 1)) dirty = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
                        switch_tab(&st, -1);
                        dirty = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                        switch_tab(&st, 1);
                        dirty = 1;
                    }
                } else if (ev.type == SDL_CONTROLLERBUTTONUP) {
                    Uint8 btn = ev.cbutton.button;
                    SDL_JoystickID which = ev.cbutton.which;
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP && st.dpad_dir_y == -1 && st.dpad_which_y == which) {
                        st.dpad_dir_y = 0;
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN && st.dpad_dir_y == 1 && st.dpad_which_y == which) {
                        st.dpad_dir_y = 0;
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT && st.dpad_dir_x == -1 && st.dpad_which_x == which) {
                        st.dpad_dir_x = 0;
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT && st.dpad_dir_x == 1 && st.dpad_which_x == which) {
                        st.dpad_dir_x = 0;
                    }
                } else if (ev.type == SDL_CONTROLLERAXISMOTION) {
                    uint64_t now = SDL_GetTicks64();
                    SDL_JoystickID which = ev.caxis.which;
                    if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                        int val = ev.caxis.value;
                        if (val < -STICK_PRESS_TH && st.axis_dir_y != -1) {
                            st.axis_dir_y = -1;
                            st.axis_which_y = which;
                            st.next_rep_y_ms = now + REPEAT_DELAY_MS;
                            move_row(&st, -1);
                            dirty = 1;
                        } else if (val > STICK_PRESS_TH && st.axis_dir_y != 1) {
                            st.axis_dir_y = 1;
                            st.axis_which_y = which;
                            st.next_rep_y_ms = now + REPEAT_DELAY_MS;
                            move_row(&st, 1);
                            dirty = 1;
                        } else if (val > -STICK_RELEASE_TH && val < STICK_RELEASE_TH &&
                                   st.axis_dir_y != 0 && st.axis_which_y == which) {
                            st.axis_dir_y = 0;
                        }
                    } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                        int val = ev.caxis.value;
                        if (val < -STICK_PRESS_TH && st.axis_dir_x != -1) {
                            st.axis_dir_x = -1;
                            st.axis_which_x = which;
                            st.next_rep_x_ms = now + REPEAT_DELAY_MS;
                            if (adjust_row(&st, -1)) dirty = 1;
                        } else if (val > STICK_PRESS_TH && st.axis_dir_x != 1) {
                            st.axis_dir_x = 1;
                            st.axis_which_x = which;
                            st.next_rep_x_ms = now + REPEAT_DELAY_MS;
                            if (adjust_row(&st, 1)) dirty = 1;
                        } else if (val > -STICK_RELEASE_TH && val < STICK_RELEASE_TH &&
                                   st.axis_dir_x != 0 && st.axis_which_x == which) {
                            st.axis_dir_x = 0;
                        }
                    }
                } else if (ev.type == SDL_MOUSEMOTION) {
                    if (handle_mouse_move(&st, &lay, ctx->window, r)) {
                        dirty = 1;
                    }
                } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
                    int changed = 0;
                    result = handle_mouse_down(&st, &lay, ctx->window, r,
                                               ev.button.button, &should_close, &changed);
                    if (changed) dirty = 1;
                } else if (ev.type == SDL_MOUSEBUTTONUP) {
                    if (ev.button.button == SDL_BUTTON_LEFT) cancel_drag(&st);
                } else if (ev.type == SDL_MOUSEWHEEL) {
                    int wy = (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -ev.wheel.y : ev.wheel.y;
                    if (wy > 0) { move_row(&st, -1); dirty = 1; }
                    else if (wy < 0) { move_row(&st, 1); dirty = 1; }
                }
            } while (!should_close && result == OVERLAY_RESULT_RESUME && SDL_PollEvent(&ev));
        }

        uint64_t now = SDL_GetTicks64();
        int rep_y = st.axis_dir_y ? st.axis_dir_y : st.dpad_dir_y;
        int rep_x = st.axis_dir_x ? st.axis_dir_x : st.dpad_dir_x;
        if (rep_y != 0 && now >= st.next_rep_y_ms) {
            move_row(&st, rep_y);
            st.next_rep_y_ms = now + REPEAT_RATE_MS;
            dirty = 1;
        }
        if (rep_x != 0 && now >= st.next_rep_x_ms) {
            if (adjust_row(&st, rep_x)) dirty = 1;
            st.next_rep_x_ms = now + REPEAT_RATE_MS;
        }
        if (st.status_msg[0] && now >= st.status_until_ms) {
            st.status_msg[0] = '\0';
            dirty = 1;
        }
    }

    cancel_drag(&st);
    return result;
}

#endif /* !__ANDROID__ && !NESRECOMP_HEADLESS */
