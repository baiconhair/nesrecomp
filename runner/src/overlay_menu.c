/*
 * overlay_menu.c — lightweight SDL2 in-game pause/settings overlay.
 *
 * See overlay_menu.h for the declarative NesOverlayOption contract.
 */
#include "overlay_menu.h"

#if defined(__ANDROID__) || (defined(NESRECOMP_HEADLESS) && NESRECOMP_HEADLESS)

OverlayResult overlay_menu_run(const OverlayContext *ctx) {
    (void)ctx;
    return OVERLAY_RESULT_RESUME;
}

#else

#include "config.h"
#include "game_extras.h"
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

/* ---- Declarative Engine Options ---- */
static const char *const s_aspect_choices[] = { "Stock", "16:9", "21:9", "32:9", "Fit" };
static const char *const s_zoom_choices[]   = { "100%", "115%", "125%" };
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

static const NesOverlayOption s_engine_options[] = {
    /* Video */
    { "aspect_mode", NES_OVERLAY_TAB_VIDEO, "Aspect Ratio",
      "Expand viewport width (Stock 4:3, Widescreen, or Fit window).",
      NES_OPT_ENUM, offsetof(NesConfig, aspect_mode), 0, 4, 1, s_aspect_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, apply_aspect_mode, NULL },
    { "zoom_mode", NES_OVERLAY_TAB_VIDEO, "Zoom Mode",
      "Crop vertical scanlines to zoom the playfield.",
      NES_OPT_ENUM, offsetof(NesConfig, zoom_mode), 0, 2, 1, s_zoom_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_zoom_mode, NULL },
    { "crt_aspect", NES_OVERLAY_TAB_VIDEO, "CRT 4:3 Aspect",
      "Stretch pixels to authentic CRT 8:7 pixel aspect ratio.",
      NES_OPT_BOOL, offsetof(NesConfig, crt_aspect), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_crt_aspect, NULL },
    { "overscan_crop", NES_OVERLAY_TAB_VIDEO, "Overscan Crop",
      "Crop 8px from top and bottom (240p -> 224p).",
      NES_OPT_BOOL, offsetof(NesConfig, overscan_crop), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_overscan_crop, NULL },
    { "palette", NES_OVERLAY_TAB_VIDEO, "Palette",
      "Select NES color lookup table (Raw, 2C02, or FBX).",
      NES_OPT_ENUM, offsetof(NesConfig, palette), 0, 2, 1, s_pal_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_palette, NULL },
    { "pillarbox_border", NES_OVERLAY_TAB_VIDEO, "Pillarbox Border",
      "Fill black side bars when image is narrower than window.",
      NES_OPT_ENUM, offsetof(NesConfig, pillarbox_border), 0, 3, 1, s_border_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_pillarbox_border, NULL },
    { "border_intensity", NES_OVERLAY_TAB_VIDEO, "Border Intensity",
      "Brightness/strength of procedural pillarbox borders.",
      NES_OPT_INT, offsetof(NesConfig, border_intensity), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, runner_set_border_intensity, NULL },
    { "window_scale", NES_OVERLAY_TAB_VIDEO, "Window Scale",
      "Base windowed integer scale (applied when not fullscreen).",
      NES_OPT_INT, offsetof(NesConfig, window_scale), 1, 8, 1, NULL, NULL, "x",
      NES_OPT_FLAG_NONE, runner_set_window_scale, NULL },
    { "fullscreen", NES_OVERLAY_TAB_VIDEO, "Fullscreen",
      "Switch between Windowed, Borderless Desktop, or Exclusive.",
      NES_OPT_ENUM, offsetof(NesConfig, fullscreen), 0, 2, 1, s_fs_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_fullscreen, NULL },
    { "integer_scale", NES_OVERLAY_TAB_VIDEO, "Integer Scale",
      "Snap output to whole-pixel multiples for uniform pixels.",
      NES_OPT_BOOL, offsetof(NesConfig, integer_scale), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_integer_scale, NULL },
    { "linear_filter", NES_OVERLAY_TAB_VIDEO, "Linear Filter",
      "Bilinear smoothing (ON) vs crisp nearest-neighbor (OFF).",
      NES_OPT_BOOL, offsetof(NesConfig, linear_filter), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_NONE, runner_set_linear_filter, NULL },
    { "renderer", NES_OVERLAY_TAB_VIDEO, "Renderer",
      "SDL2 backend: hardware Accelerated or CPU Software.",
      NES_OPT_ENUM, offsetof(NesConfig, renderer), 0, 1, 1, s_rend_choices, NULL, NULL,
      NES_OPT_FLAG_RESTART, NULL, NULL },
    { "hdpack_enabled", NES_OVERLAY_TAB_VIDEO, "HD Texture Pack",
      "Enable Mesen HD Pack loading from hdpack/ folder.",
      NES_OPT_BOOL, offsetof(NesConfig, hdpack_enabled), 0, 1, 1, NULL, NULL, NULL,
      NES_OPT_FLAG_RESTART, NULL, NULL },

    /* Audio */
    { "volume", NES_OVERLAY_TAB_AUDIO, "Volume",
      "Master output volume (APU and mod audio).",
      NES_OPT_INT, offsetof(NesConfig, volume), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL },

    /* Controls */
    { "p1_source", NES_OVERLAY_TAB_CONTROLS, "P1 Input Source",
      "Device(s) bound to Player 1.",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[0]), 0, 3, 1, s_p1_src_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, NULL, NULL },
#if NESRECOMP_INPUT_SEATS == 2
    { "p2_source", NES_OVERLAY_TAB_CONTROLS, "P2 Input Source",
      "Device bound to Player 2 (Gamepad or disabled).",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[1]), 0, 1, 1, s_p2_src_choices, s_p2_src_values, NULL,
      NES_OPT_FLAG_NONE, NULL, NULL },
#else
    { "p2_source", NES_OVERLAY_TAB_CONTROLS, "P2 Input Source",
      "Device bound to Player 2.",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[1]), 0, 2, 1, s_px_src_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, NULL, NULL },
    { "p3_source", NES_OVERLAY_TAB_CONTROLS, "P3 Input Source",
      "Device bound to Player 3.",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[2]), 0, 2, 1, s_px_src_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, NULL, NULL },
    { "p4_source", NES_OVERLAY_TAB_CONTROLS, "P4 Input Source",
      "Device bound to Player 4.",
      NES_OPT_ENUM, offsetof(NesConfig, player_src[3]), 0, 2, 1, s_px_src_choices, NULL, NULL,
      NES_OPT_FLAG_NONE, NULL, NULL },
#endif
    { "p1_deadzone", NES_OVERLAY_TAB_CONTROLS, "P1 Stick Deadzone",
      "Analog stick deadzone threshold for Player 1.",
      NES_OPT_INT, offsetof(NesConfig, deadzone[0]), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL },
    { "p2_deadzone", NES_OVERLAY_TAB_CONTROLS, "P2 Stick Deadzone",
      "Analog stick deadzone threshold for Player 2.",
      NES_OPT_INT, offsetof(NesConfig, deadzone[1]), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL },
#if NESRECOMP_INPUT_SEATS > 2
    { "p3_deadzone", NES_OVERLAY_TAB_CONTROLS, "P3 Stick Deadzone",
      "Analog stick deadzone threshold for Player 3.",
      NES_OPT_INT, offsetof(NesConfig, deadzone[2]), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL },
    { "p4_deadzone", NES_OVERLAY_TAB_CONTROLS, "P4 Stick Deadzone",
      "Analog stick deadzone threshold for Player 4.",
      NES_OPT_INT, offsetof(NesConfig, deadzone[3]), 0, 100, 5, NULL, NULL, "%",
      NES_OPT_FLAG_NONE, NULL, NULL },
#endif
};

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
#define STICK_PRESS_TH   18000
#define STICK_RELEASE_TH 10000
#define REPEAT_DELAY_MS  380
#define REPEAT_RATE_MS    85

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
    int                     opt_count[NES_OVERLAY_TAB_COUNT];
    int                     tab_present[NES_OVERLAY_TAB_COUNT];
    int                     cur_tab;
    int                     cur_row;
    int                     scroll;
    int                     state_slot;
    int                     confirm_quit;
    char                    status_msg[96];
    uint64_t                status_until_ms;
    int                     dragging_row;
    int                     hover_tab;
    int                     hover_row;
    /* Held repeat state for left stick / D-pad / arrow keys */
    int                     axis_dir_x;
    int                     axis_dir_y;
    uint64_t                next_rep_x_ms;
    uint64_t                next_rep_y_ms;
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

static void opt_apply_and_persist(const NesOverlayOption *opt, int new_val) {
    int old_val = opt_get_int(opt);
    if (new_val == old_val) return;
    /* Call on_apply before mutating g_nes_config so helpers that diff against
     * the previous value (e.g. runner_set_pillarbox_border) detect the change. */
    if (opt->on_apply) {
        opt->on_apply(new_val);
    }
    if (opt->field_offset + sizeof(int) <= sizeof(NesConfig)) {
        memcpy((uint8_t *)&g_nes_config + opt->field_offset, &new_val, sizeof(int));
    }
    config_set_persisted_field(opt->field_offset, sizeof(int), &new_val);
    config_save_persisted(config_path());
}

static void opt_step(const NesOverlayOption *opt, int dir) {
    int cur = opt_get_int(opt);
    int step = opt->step > 0 ? opt->step : 1;
    if (opt->type == NES_OPT_BOOL) {
        opt_apply_and_persist(opt, cur ? 0 : 1);
    } else if (opt->type == NES_OPT_ENUM) {
        int n = opt_choice_count(opt);
        int idx = opt_value_to_index(opt, cur);
        idx = (idx + dir + n) % n;
        opt_apply_and_persist(opt, opt_index_to_value(opt, idx));
    } else {
        int nv = cur + dir * step;
        if (nv < opt->min_val) nv = opt->min_val;
        if (nv > opt->max_val) nv = opt->max_val;
        opt_apply_and_persist(opt, nv);
    }
}

static void opt_set_from_slider_x(const NesOverlayOption *opt, const SDL_Rect *track, int px) {
    if (opt->type != NES_OPT_INT || track->w <= 0) return;
    int step = opt->step > 0 ? opt->step : 1;
    int range = opt->max_val - opt->min_val;
    if (range <= 0) return;
    int rel = px - track->x;
    if (rel < 0) rel = 0;
    if (rel > track->w) rel = track->w;
    int raw = opt->min_val + (int)(((int64_t)rel * range + track->w / 2) / track->w);
    int snapped = opt->min_val + ((raw - opt->min_val + step / 2) / step) * step;
    if (snapped < opt->min_val) snapped = opt->min_val;
    if (snapped > opt->max_val) snapped = opt->max_val;
    opt_apply_and_persist(opt, snapped);
}

static void set_status(OverlayState *st, const char *msg, uint64_t ms) {
    snprintf(st->status_msg, sizeof(st->status_msg), "%s", msg ? msg : "");
    st->status_until_ms = SDL_GetTicks64() + ms;
}

static int tab_item_count(const OverlayState *st, int tab) {
    if (tab == NES_OVERLAY_TAB_MAIN) return MAIN_ACT_COUNT;
    return st->opt_count[tab];
}

static void collect_options(OverlayState *st) {
    memset(st->opt_count, 0, sizeof(st->opt_count));
    memset(st->tab_present, 0, sizeof(st->tab_present));
    st->tab_present[NES_OVERLAY_TAB_MAIN] = 1;

    int eng_n = (int)(sizeof(s_engine_options) / sizeof(s_engine_options[0]));
    for (int i = 0; i < eng_n; i++) {
        const NesOverlayOption *o = &s_engine_options[i];
        if (o->flags & NES_OPT_FLAG_HIDE) continue;
        int t = (int)o->tab;
        if (t >= 0 && t < NES_OVERLAY_TAB_COUNT && st->opt_count[t] < MAX_TAB_OPTS) {
            st->opts[t][st->opt_count[t]++] = o;
            st->tab_present[t] = 1;
        }
    }

    int game_n = 0;
    const NesOverlayOption *game_opts = game_get_overlay_options(&game_n);
    if (game_opts && game_n > 0) {
        for (int i = 0; i < game_n; i++) {
            const NesOverlayOption *o = &game_opts[i];
            if (o->flags & NES_OPT_FLAG_HIDE) continue;
            int t = (int)o->tab;
            if (t >= 0 && t < NES_OVERLAY_TAB_COUNT && st->opt_count[t] < MAX_TAB_OPTS) {
                st->opts[t][st->opt_count[t]++] = o;
                st->tab_present[t] = 1;
            }
        }
    }
}

static void switch_tab(OverlayState *st, int dir) {
    int t = st->cur_tab;
    for (int i = 0; i < NES_OVERLAY_TAB_COUNT; i++) {
        t = (t + dir + NES_OVERLAY_TAB_COUNT) % NES_OVERLAY_TAB_COUNT;
        if (st->tab_present[t]) break;
    }
    if (t != st->cur_tab) {
        st->cur_tab = t;
        st->cur_row = 0;
        st->scroll = 0;
        st->confirm_quit = 0;
        st->dragging_row = -1;
    }
}

static void set_tab_direct(OverlayState *st, int tab) {
    if (tab < 0 || tab >= NES_OVERLAY_TAB_COUNT || !st->tab_present[tab]) return;
    if (tab != st->cur_tab) {
        st->cur_tab = tab;
        st->cur_row = 0;
        st->scroll = 0;
        st->confirm_quit = 0;
        st->dragging_row = -1;
    }
}

static void move_row(OverlayState *st, int dir) {
    int n = tab_item_count(st, st->cur_tab);
    if (n <= 0) return;
    st->cur_row = (st->cur_row + dir + n) % n;
    st->confirm_quit = 0;
}

/* ---- Rendering primitives ---- */
static void draw_str(SDL_Renderer *r, int x, int y, const char *s, int sc, SDL_Color col) {
    if (!s || !*s) return;
    const uint8_t (*font)[8] = runner_get_font8();
    SDL_SetRenderDrawColor(r, col.r, col.g, col.b, col.a);
    int cx = x;
    for (; *s; s++, cx += 8 * sc) {
        unsigned char uc = (unsigned char)*s;
        if (uc == ' ') continue;
        if (uc < 0x20 || uc > 0x7F) uc = '?';
        const uint8_t *glyph = font[uc - 0x20];
        for (int gy = 0; gy < 8; gy++) {
            uint8_t row = glyph[gy];
            if (!row) continue;
            int gx = 0;
            while (gx < 8) {
                while (gx < 8 && !(row & (1u << gx))) gx++;
                if (gx >= 8) break;
                int start = gx;
                while (gx < 8 && (row & (1u << gx))) gx++;
                SDL_Rect px = { cx + start * sc, y + gy * sc, (gx - start) * sc, sc };
                SDL_RenderFillRect(r, &px);
            }
        }
    }
}

static int text_w(const char *s, int sc) {
    return s ? (int)strlen(s) * 8 * sc : 0;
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

static void format_clipped(char *dst, size_t dst_len, const char *src, int max_chars) {
    if (!src) { dst[0] = '\0'; return; }
    int len = (int)strlen(src);
    if (max_chars < 4 || len <= max_chars) {
        snprintf(dst, dst_len, "%s", src);
        return;
    }
    int keep = max_chars - 2;
    if (keep >= (int)dst_len - 3) keep = (int)dst_len - 4;
    if (keep < 0) keep = 0;
    memcpy(dst, src, (size_t)keep);
    dst[keep] = '.';
    dst[keep + 1] = '.';
    dst[keep + 2] = '\0';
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
    int panel_w = out_w - 24;
    int want_w = 46 * ch + pad_x * 2;
    if (panel_w > want_w) panel_w = want_w;
    if (panel_w < 300) panel_w = out_w > 300 ? 300 : out_w;

    int hdr_h = ch + 8 * sc;
    int tab_h = ch + 7 * sc;
    int foot_h = ch * 2 + 12 * sc;
    int row_h = ch + 6 * sc;
    int max_panel_h = out_h - 24;
    int panel_h = max_panel_h > 640 * sc / 2 ? 640 * sc / 2 : max_panel_h;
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
        int sw = text_w(st->status_msg, sc);
        draw_str(r, lay->panel.x + lay->panel.w - pad_x - sw,
                 lay->panel.y + (hdr_h - ch) / 2,
                 st->status_msg, sc, C_ON);
    } else if (st->status_msg[0] && now >= st->status_until_ms) {
        st->status_msg[0] = '\0';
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

    int ctrl_zone_w = 18 * ch;
    int max_ctrl_w = (lay->panel.w - pad_x * 2) * 44 / 100;
    if (ctrl_zone_w > max_ctrl_w) ctrl_zone_w = max_ctrl_w;
    int row_x = lay->panel.x + pad_x / 2;
    int row_w = lay->panel.w - pad_x;
    if (total > visible_rows) row_w -= 4 * sc; /* scrollbar room */

    int any_restart_on_tab = 0;
    for (int i = 0; i < total && st->cur_tab != NES_OVERLAY_TAB_MAIN; i++) {
        if (st->opts[st->cur_tab][i]->flags & NES_OPT_FLAG_RESTART)
            any_restart_on_tab = 1;
    }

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
            char slot_path[1100];
            runner_savestate_slot_path(st->state_slot, slot_path, sizeof(slot_path));
            int slot_exists = file_exists(slot_path);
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
            int enabled = opt->is_enabled ? opt->is_enabled() : 1;
            int restart = (opt->flags & NES_OPT_FLAG_RESTART) != 0;
            if (sel) footer_help = opt->help ? opt->help : "";

            int label_area_w = rr.w - ctrl_zone_w - pad_x;
            int max_lbl_chars = label_area_w / ch;
            if (restart) max_lbl_chars -= 2;
            char lbl[64];
            format_clipped(lbl, sizeof(lbl), opt->label, max_lbl_chars);
            draw_str(r, lx, ty, lbl, sc, enabled ? C_TEXT : C_TEXT_MUTED);
            if (restart) {
                draw_str(r, lx + text_w(lbl, sc) + sc * 2, ty, "*", sc, C_WARN);
            }

            int val = opt_get_int(opt);
            int ctrl_x = rr.x + rr.w - ctrl_zone_w;
            if (opt->type == NES_OPT_BOOL) {
                const char *txt = val ? "ON" : "OFF";
                int pill_w = 5 * ch;
                SDL_Rect pill = { rr.x + rr.w - pad_x / 2 - pill_w, rr.y + 2 * sc,
                                  pill_w, rr.h - 4 * sc };
                draw_rect_fill(r, &pill, val ? C_PILL_ON_BG : C_PILL_OF_BG);
                draw_rect_outline(r, &pill, val ? C_ON : C_PILL_OF_BD);
                int pw = text_w(txt, sc);
                draw_str(r, pill.x + (pill.w - pw) / 2, ty, txt, sc,
                         val ? C_ON : C_OFF);
            } else if (opt->type == NES_OPT_ENUM) {
                int idx = opt_value_to_index(opt, val);
                const char *choice = opt->choices ? opt->choices[idx] : "?";
                SDL_Rect dr = { ctrl_x, rr.y, 2 * ch, rr.h };
                SDL_Rect ir = { rr.x + rr.w - 2 * ch, rr.y, 2 * ch, rr.h };
                lay->dec_rects[drawn] = dr;
                lay->inc_rects[drawn] = ir;
                draw_str(r, dr.x + (dr.w - ch) / 2, ty, "<", sc, sel ? C_ACCENT : C_TEXT_DIM);
                draw_str(r, ir.x + (ir.w - ch) / 2, ty, ">", sc, sel ? C_ACCENT : C_TEXT_DIM);
                int mid_x = dr.x + dr.w;
                int mid_w = ir.x - mid_x;
                char cbuf[32];
                format_clipped(cbuf, sizeof(cbuf), choice, mid_w / ch);
                int cw = text_w(cbuf, sc);
                draw_str(r, mid_x + (mid_w - cw) / 2, ty, cbuf, sc,
                         enabled ? C_TEXT : C_TEXT_MUTED);
            } else if (opt->type == NES_OPT_INT) {
                SDL_Rect dr = { ctrl_x, rr.y, 2 * ch, rr.h };
                SDL_Rect ir = { rr.x + rr.w - 2 * ch, rr.y, 2 * ch, rr.h };
                lay->dec_rects[drawn] = dr;
                lay->inc_rects[drawn] = ir;
                draw_str(r, dr.x + (dr.w - ch) / 2, ty, "<", sc, sel ? C_ACCENT : C_TEXT_DIM);
                draw_str(r, ir.x + (ir.w - ch) / 2, ty, ">", sc, sel ? C_ACCENT : C_TEXT_DIM);

                char vbuf[24];
                snprintf(vbuf, sizeof(vbuf), "%d%s", val, opt->suffix ? opt->suffix : "");
                int vw = text_w(vbuf, sc);
                int val_area_w = 5 * ch;
                int track_x = dr.x + dr.w + sc;
                int track_w = ir.x - val_area_w - track_x - sc * 2;
                if (track_w > 2 * ch) {
                    int track_h = ch / 2;
                    if (track_h < 4) track_h = 4;
                    SDL_Rect trk = { track_x, rr.y + (rr.h - track_h) / 2, track_w, track_h };
                    lay->slider_rects[drawn] = (SDL_Rect){ track_x, rr.y, track_w, rr.h };
                    draw_rect_fill(r, &trk, C_TRACK_BG);
                    int range = opt->max_val - opt->min_val;
                    int fw = range > 0 ? (int)(((int64_t)(val - opt->min_val) * track_w) / range) : 0;
                    if (fw > 0) {
                        SDL_Rect fill = { trk.x, trk.y, fw, trk.h };
                        draw_rect_fill(r, &fill, C_ACCENT);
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

    /* Footer: help text + controls legend */
    SDL_Rect fdiv = { lay->panel.x + 1, foot_y, lay->panel.w - 2, 1 };
    draw_rect_fill(r, &fdiv, C_DIVIDER);

    char help_buf[96];
    int max_fc = (lay->panel.w - pad_x * 2) / ch;
    format_clipped(help_buf, sizeof(help_buf), footer_help, max_fc);
    draw_str(r, lay->panel.x + pad_x, foot_y + 3 * sc, help_buf, sc, C_TEXT_DIM);

    const char *legend = any_restart_on_tab
        ? "* Restart to apply  |  Q/E or LB/RB Tabs  |  Esc/B Back"
        : "Arrows/Stick Move  |  Enter/A Select  |  Q/E LB/RB Tabs  |  Esc/B Back";
    char leg_buf[96];
    format_clipped(leg_buf, sizeof(leg_buf), legend, max_fc);
    draw_str(r, lay->panel.x + pad_x, foot_y + 3 * sc + ch + 4 * sc,
             leg_buf, sc, C_TEXT_MUTED);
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
            if (runner_savestate_save_slot(st->state_slot))
                snprintf(msg, sizeof(msg), "Saved Slot %d", st->state_slot);
            else
                snprintf(msg, sizeof(msg), "Save failed (%d)", st->state_slot);
            set_status(st, msg, 2500);
            st->confirm_quit = 0;
        } else if (st->cur_row == MAIN_ACT_LOAD_STATE) {
            char path[1100];
            char msg[64];
            runner_savestate_slot_path(st->state_slot, path, sizeof(path));
            if (!file_exists(path)) {
                snprintf(msg, sizeof(msg), "Slot %d empty", st->state_slot);
                set_status(st, msg, 2200);
            } else if (runner_savestate_load_slot(st->state_slot)) {
                *should_close = 1;
            } else {
                snprintf(msg, sizeof(msg), "Load failed (%d)", st->state_slot);
                set_status(st, msg, 2500);
            }
            st->confirm_quit = 0;
        } else if (st->cur_row == MAIN_ACT_QUIT) {
            if (st->confirm_quit) return OVERLAY_RESULT_QUIT;
            st->confirm_quit = 1;
        }
        return OVERLAY_RESULT_RESUME;
    }

    const NesOverlayOption *opt = st->opts[st->cur_tab][st->cur_row];
    opt_step(opt, 1);
    return OVERLAY_RESULT_RESUME;
}

static void adjust_row(OverlayState *st, int dir) {
    if (st->cur_tab == NES_OVERLAY_TAB_MAIN) {
        if (st->cur_row == MAIN_ACT_SLOT) {
            st->state_slot = ((st->state_slot - 1 + dir + 12) % 12) + 1;
        }
        return;
    }
    const NesOverlayOption *opt = st->opts[st->cur_tab][st->cur_row];
    opt_step(opt, dir);
}

static void window_to_output_px(SDL_Window *win, SDL_Renderer *r,
                                int wx, int wy, int *ox, int *oy) {
    int win_w = 1, win_h = 1, out_w = 1, out_h = 1;
    SDL_GetWindowSize(win, &win_w, &win_h);
    SDL_GetRendererOutputSize(r, &out_w, &out_h);
    if (win_w < 1) win_w = 1;
    if (win_h < 1) win_h = 1;
    *ox = (int)((int64_t)wx * out_w / win_w);
    *oy = (int)((int64_t)wy * out_h / win_h);
}

static void handle_mouse_move(OverlayState *st, const OverlayLayout *lay,
                              SDL_Window *win, SDL_Renderer *r, int wx, int wy) {
    int px = 0, py = 0;
    window_to_output_px(win, r, wx, wy, &px, &py);

    if (st->dragging_row >= 0 && st->cur_tab != NES_OVERLAY_TAB_MAIN) {
        int abs_idx = lay->first_row_index + st->dragging_row;
        if (abs_idx >= 0 && abs_idx < st->opt_count[st->cur_tab]) {
            const NesOverlayOption *opt = st->opts[st->cur_tab][abs_idx];
            opt_set_from_slider_x(opt, &lay->slider_rects[st->dragging_row], px);
        }
        return;
    }

    st->hover_tab = -1;
    st->hover_row = -1;
    for (int t = 0; t < NES_OVERLAY_TAB_COUNT; t++) {
        if (st->tab_present[t] && pt_in(px, py, &lay->tab_rects[t])) {
            st->hover_tab = t;
            return;
        }
    }
    for (int i = 0; i < lay->row_visible_count; i++) {
        if (pt_in(px, py, &lay->row_rects[i])) {
            int abs_idx = lay->first_row_index + i;
            st->hover_row = abs_idx;
            if (st->cur_row != abs_idx) {
                st->cur_row = abs_idx;
                st->confirm_quit = 0;
            }
            return;
        }
    }
}

static OverlayResult handle_mouse_down(OverlayState *st, const OverlayLayout *lay,
                                       SDL_Window *win, SDL_Renderer *r,
                                       int wx, int wy, Uint8 button, int *should_close) {
    if (button != SDL_BUTTON_LEFT) return OVERLAY_RESULT_RESUME;
    int px = 0, py = 0;
    window_to_output_px(win, r, wx, wy, &px, &py);

    for (int t = 0; t < NES_OVERLAY_TAB_COUNT; t++) {
        if (st->tab_present[t] && pt_in(px, py, &lay->tab_rects[t])) {
            set_tab_direct(st, t);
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
        if (st->cur_tab == NES_OVERLAY_TAB_MAIN) {
            if (abs_idx == MAIN_ACT_SLOT) {
                if (pt_in(px, py, &lay->dec_rects[i])) { adjust_row(st, -1); return OVERLAY_RESULT_RESUME; }
                if (pt_in(px, py, &lay->inc_rects[i])) { adjust_row(st,  1); return OVERLAY_RESULT_RESUME; }
            }
            return activate_row(st, should_close);
        }
        const NesOverlayOption *opt = st->opts[st->cur_tab][abs_idx];
        if (pt_in(px, py, &lay->dec_rects[i])) { opt_step(opt, -1); return OVERLAY_RESULT_RESUME; }
        if (pt_in(px, py, &lay->inc_rects[i])) { opt_step(opt,  1); return OVERLAY_RESULT_RESUME; }
        if (opt->type == NES_OPT_INT && pt_in(px, py, &lay->slider_rects[i])) {
            opt_set_from_slider_x(opt, &lay->slider_rects[i], px);
            st->dragging_row = i;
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
    st.dragging_row = -1;
    st.hover_tab = -1;
    st.hover_row = -1;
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
        if (SDL_WaitEventTimeout(&ev, 16)) {
            do {
                if (ctx->on_event_passthrough) {
                    ctx->on_event_passthrough(&ev);
                }
                if (ev.type == SDL_QUIT ||
                    (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE)) {
                    result = OVERLAY_RESULT_QUIT;
                    break;
                }
                if (ev.type == SDL_WINDOWEVENT &&
                    (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                     ev.window.event == SDL_WINDOWEVENT_EXPOSED ||
                     ev.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED)) {
                    dirty = 1;
                } else if (ev.type == SDL_KEYDOWN) {
                    SDL_Keycode sym = ev.key.keysym.sym;
                    SDL_Keymod mod = (SDL_Keymod)ev.key.keysym.mod;
                    if (sym == SDLK_ESCAPE && !ev.key.repeat) {
                        handle_back(&st, &should_close);
                    } else if (sym == SDLK_UP) {
                        move_row(&st, -1);
                    } else if (sym == SDLK_DOWN) {
                        move_row(&st, 1);
                    } else if (sym == SDLK_LEFT) {
                        adjust_row(&st, -1);
                    } else if (sym == SDLK_RIGHT) {
                        adjust_row(&st, 1);
                    } else if ((sym == SDLK_RETURN || sym == SDLK_KP_ENTER || sym == SDLK_SPACE) && !ev.key.repeat) {
                        if (sym == SDLK_RETURN && (mod & KMOD_ALT)) {
                            int next_fs = (SDL_GetWindowFlags(ctx->window) & SDL_WINDOW_FULLSCREEN) ? 0
                                        : (g_nes_config.fullscreen == 2 ? 2 : 1);
                            runner_set_fullscreen(next_fs);
                        } else {
                            result = activate_row(&st, &should_close);
                        }
                    } else if (sym == SDLK_q && !ev.key.repeat) {
                        switch_tab(&st, -1);
                    } else if (sym == SDLK_e && !ev.key.repeat) {
                        switch_tab(&st, 1);
                    } else if (sym == SDLK_TAB && !ev.key.repeat) {
                        switch_tab(&st, (mod & KMOD_SHIFT) ? -1 : 1);
                    }
                    dirty = 1;
                } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                    Uint8 btn = ev.cbutton.button;
                    if (btn == SDL_CONTROLLER_BUTTON_GUIDE) {
                        should_close = 1;
                    } else if (btn == SDL_CONTROLLER_BUTTON_B) {
                        handle_back(&st, &should_close);
                    } else if (btn == SDL_CONTROLLER_BUTTON_A) {
                        result = activate_row(&st, &should_close);
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
                        move_row(&st, -1);
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
                        move_row(&st, 1);
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
                        adjust_row(&st, -1);
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
                        adjust_row(&st, 1);
                    } else if (btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
                        switch_tab(&st, -1);
                    } else if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                        switch_tab(&st, 1);
                    }
                    dirty = 1;
                } else if (ev.type == SDL_CONTROLLERAXISMOTION) {
                    uint64_t now = SDL_GetTicks64();
                    if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                        int val = ev.caxis.value;
                        if (val < -STICK_PRESS_TH && st.axis_dir_y != -1) {
                            st.axis_dir_y = -1;
                            st.next_rep_y_ms = now + REPEAT_DELAY_MS;
                            move_row(&st, -1);
                            dirty = 1;
                        } else if (val > STICK_PRESS_TH && st.axis_dir_y != 1) {
                            st.axis_dir_y = 1;
                            st.next_rep_y_ms = now + REPEAT_DELAY_MS;
                            move_row(&st, 1);
                            dirty = 1;
                        } else if (val > -STICK_RELEASE_TH && val < STICK_RELEASE_TH) {
                            st.axis_dir_y = 0;
                        }
                    } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                        int val = ev.caxis.value;
                        if (val < -STICK_PRESS_TH && st.axis_dir_x != -1) {
                            st.axis_dir_x = -1;
                            st.next_rep_x_ms = now + REPEAT_DELAY_MS;
                            adjust_row(&st, -1);
                            dirty = 1;
                        } else if (val > STICK_PRESS_TH && st.axis_dir_x != 1) {
                            st.axis_dir_x = 1;
                            st.next_rep_x_ms = now + REPEAT_DELAY_MS;
                            adjust_row(&st, 1);
                            dirty = 1;
                        } else if (val > -STICK_RELEASE_TH && val < STICK_RELEASE_TH) {
                            st.axis_dir_x = 0;
                        }
                    }
                } else if (ev.type == SDL_MOUSEMOTION) {
                    handle_mouse_move(&st, &lay, ctx->window, r, ev.motion.x, ev.motion.y);
                    dirty = 1;
                } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
                    result = handle_mouse_down(&st, &lay, ctx->window, r,
                                               ev.button.x, ev.button.y,
                                               ev.button.button, &should_close);
                    dirty = 1;
                } else if (ev.type == SDL_MOUSEBUTTONUP) {
                    if (ev.button.button == SDL_BUTTON_LEFT) st.dragging_row = -1;
                } else if (ev.type == SDL_MOUSEWHEEL) {
                    if (ev.wheel.y > 0) move_row(&st, -1);
                    else if (ev.wheel.y < 0) move_row(&st, 1);
                    dirty = 1;
                }
            } while (!should_close && result == OVERLAY_RESULT_RESUME && SDL_PollEvent(&ev));
        }

        uint64_t now = SDL_GetTicks64();
        if (st.axis_dir_y != 0 && now >= st.next_rep_y_ms) {
            move_row(&st, st.axis_dir_y);
            st.next_rep_y_ms = now + REPEAT_RATE_MS;
            dirty = 1;
        }
        if (st.axis_dir_x != 0 && now >= st.next_rep_x_ms) {
            adjust_row(&st, st.axis_dir_x);
            st.next_rep_x_ms = now + REPEAT_RATE_MS;
            dirty = 1;
        }
        if (st.status_msg[0] && now >= st.status_until_ms) {
            st.status_msg[0] = '\0';
            dirty = 1;
        }
    }

    return result;
}

#endif /* !__ANDROID__ && !NESRECOMP_HEADLESS */
