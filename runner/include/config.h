/*
 * config.h — persistent launcher/runtime settings (config.ini next to the exe).
 *
 * Seeded with sensible defaults, overlaid by config.ini if present, edited by the
 * pre-boot GUI launcher, and read by main_runner to size the window, pick render
 * scaling, gate audio, and route per-player input. One shared global, g_nes_config.
 */
#pragma once

#include <stddef.h>  /* size_t */

typedef struct {
    /* Display */
    int window_scale;     /* 1..N integer scale (native 256x240); default 3 */
    int fullscreen;       /* tri-state: 0 off, 1 borderless, 2 exclusive */
    int integer_scale;    /* snap to whole-pixel multiples; default 1 */
    int linear_filter;    /* bilinear (1) vs nearest (0); default 0 */
    int renderer;         /* game output: 0 accelerated, 1 software; default 0 */
    int widescreen;       /* experimental 16:9 (per-game; SMB); default 0 */
    int aspect_mode;      /* NesAspectMode: 0 STOCK, 1 16:9, 4 FIT */
    int zoom_mode;        /* NesZoomMode: 0 100%, 1 115%, 2 125% */
    int crt_aspect;       /* 0 pixel-perfect 1:1 (256x240), 1 4:3 CRT (320x240); default 0 */
    int overscan_crop;    /* 0 full 240p, 1 crop 8px top + 8px bottom (224p); default 0 */
    int palette;          /* NesPaletteKind: 0 raw, 1 2c02, 2 fbx; default 0 */
    int pillarbox_border; /* PillarboxBorderStyle: 0 off, 1 blur, 2 gradient, 3 bezel; default 0 */
    int border_intensity; /* 0..100 brightness/intensity for pillarbox borders; default 50 */

    /* Audio (always on) */
    int volume;           /* 0..100; default 100 */
    int stereo_sfx;       /* 0 off (mono, opt-in default), 1 directional stereo SFX */
    int stereo_sfx_width; /* 0..100 stereo separation width percentage; default 75 */

    /* Logical seats. Games opt into seats 3/4 via NESRECOMP_INPUT_SEATS. */
    int player_src[4];    /* 0 none, 1 keyboard, 2 gamepad */
    int deadzone[4];      /* 0..100 percent */

    /* Launcher behaviour */
    int skip_launcher;    /* boot straight to the game; default 0 */
    int overlay_hint_shown; /* 1 after first-launch overlay toast was shown */

    /* Netplay identity and matchmaking service. */
    char netplay_player_name[64];
    char netplay_lobby_url[256];

    /* HD texture packs (Mesen HD Pack format). On by default, but a pack only
     * loads if one is actually present, so no pack => byte-identical to stock.
     * hdpack_dir names the pack folder; EMPTY means "use the default location"
     * <exe_dir>/hdpack (resolved at load time so the build stays relocatable).
     * Persisted to config.ini [Display]; the launcher's "Enable HD pack" toggle
     * + folder picker write these. NESRECOMP_HDPACK env overrides both. */
    int  hdpack_enabled;   /* 0 off, 1 on; default 1 (master switch) */
    char hdpack_dir[512];  /* pack folder; "" = default <exe>/hdpack */
    char player_gamepad_guid[4][40]; /* persisted device preference */
    int player_gamepad_instance[4]; /* launcher selection, session only; -1 auto */

    /* Enhancements */
    int no_slowdown;                 /* 0 off, 1 on; default 0 */
    int overclock_pct;               /* 0..400 percent; default 100 */
    int smooth_sprites;              /* 0 off, 1 on; default 0 */
    int wide_actors;                 /* 0 off, 1 on; default 0 */
    int reflections;                 /* 0 off, 1 on; default 0 */
    int underwater_translucency;     /* 0 off, 1 on; default 0 */
    int emissive_lights;             /* 0 off, 1 on; default 0 */
    int env_effects;                 /* 0 off, 1 on; default 0 (master toggle) */
    int env_wind_currents;           /* 0 off, 1 on; default 1 (sub-option) */
    int env_water_caustics;          /* 0 off, 1 on; default 1 (sub-option) */
    int env_snowfall;                /* 0 off, 1 on; default 1 (sub-option) */
    int env_ice_aurora;              /* 0 off, 1 on; default 1 (sub-option) */
    int env_starfield;               /* 0 off, 1 on; default 1 (sub-option) */
    int ability_colors;              /* 0 off, 1 nes, 2 rgb; default 0 */
    int animated_stars;              /* 0 off, 1 on; default 0 */
    int clean_scrolling;             /* 0 off, 1 on; default 1 */
    int expand_hud;                  /* 0 off (black HUD margins), 1 on (extend HUD); default 1 */
    int margin_style;                /* 0 off, 1 fade, 2 border, 3 mist, 4 raw; default 1 */
    int jump_buffer_frames;          /* 0 off, 1..15 frames; default 0 */
    int coyote_time_frames;          /* 0 off, 1..15 frames; default 0 */
    int hover_button_mode;           /* 0=up (stock NES), 1=both (A+Up), 2=jump (A only); default 0 */
    int keep_ability_on_hit;         /* 0=off (stock NES), 1=modern (chance), 2=always; default 0 */
} NesConfig;

extern NesConfig g_nes_config;

/* Reset *c to built-in defaults. */
void config_set_defaults(NesConfig *c);

/* Directory containing the running executable, WITH trailing separator,
 * into `out`. On an AppImage, /proc/self/exe points into the read-only
 * squashfs mount, so $APPIMAGE (the .AppImage's path, exported by the
 * AppImage runtime) is preferred on Linux — config.ini / rom.cfg / saves
 * then anchor next to the .AppImage, as they do next to the .exe on
 * Windows. Falls back to "./" when the path can't be determined. */
void nesrecomp_exe_dir(char *out, size_t max_len);

/* Absolute <exe_dir>/config.ini path (static buffer). */
const char *config_path(void);

/* Load config.ini at `path` into g_nes_config (defaults first, then overlay any
 * keys found). Missing/unreadable file => pure defaults. */
void config_load(const char *path);

/* Write g_nes_config to config.ini at `path` (also refreshes the snapshot). */
void config_save(const char *path);

/* Update a single field inside the disk-backed snapshot without touching disk.
 * Used when two coupled keys (e.g. AspectMode + Widescreen) must be flushed
 * atomically with a single config_save_persisted() call. */
void config_set_persisted_field(size_t offset, size_t size, const void *value);

/* Write the disk-backed snapshot to `path` (preserving any keys whose live
 * values in g_nes_config were overridden by CLI flags or NESRECOMP_* env). */
void config_save_persisted(const char *path);

/* Update a single field in the disk-backed snapshot and flush it to `path`. */
void config_save_field(size_t offset, size_t size, const void *value, const char *path);

/* Convenience macro for persisting a single int field from g_nes_config. */
#define CONFIG_SAVE_INT_FIELD(field, val, path) \
    do { int _cfg_v = (val); \
         config_save_field(offsetof(NesConfig, field), sizeof(int), &_cfg_v, (path)); \
    } while (0)
