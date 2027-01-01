/*
 * config.c — config.ini load/save (see config.h).
 */
#include "config.h"
#include "logical_input.h"
#include "pillarbox_border.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <SDL.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#elif defined(__APPLE__)
#  include <mach-o/dyld.h>
#  include <unistd.h>
#else
#  include <unistd.h>
#endif

void nesrecomp_exe_dir(char *out, size_t max_len) {
    if (!out || max_len == 0) return;
    /* RecompLauncher sets RECOMPLAUNCHER_DATA to the persistent per-game data
     * folder ({data}). When set, it takes precedence over $APPIMAGE and the
     * executable path so config.ini, saves, savestates, and logs stay in {data}. */
    const char *rl_data = getenv("RECOMPLAUNCHER_DATA");
    if (rl_data && rl_data[0]) {
        size_t len = strlen(rl_data);
        int has_sep = (rl_data[len - 1] == '/' || rl_data[len - 1] == '\\');
        snprintf(out, max_len, has_sep ? "%s" : "%s/", rl_data);
        return;
    }

    char exe[1024];
    int got = 0;
#if defined(_WIN32)
    DWORD n = GetModuleFileNameA(NULL, exe, (DWORD)sizeof(exe));
    got = (n > 0 && n < sizeof(exe));
#elif defined(__APPLE__)
    uint32_t size = (uint32_t)sizeof(exe);
    got = (_NSGetExecutablePath(exe, &size) == 0);
#elif defined(__ANDROID__)
    char *pref = SDL_GetPrefPath("KirbyRecomp", "KirbyRecomp");
    if (pref) {
        snprintf(out, max_len, "%s", pref);
        SDL_free(pref);
        return;
    }
#else /* Linux and other Unix */
    /* Inside an AppImage /proc/self/exe is the read-only mount, not where
     * the user's .AppImage + config.ini live; $APPIMAGE is the .AppImage. */
    const char *appimg = getenv("APPIMAGE");
    if (appimg && appimg[0] && strlen(appimg) < sizeof(exe)) {
        strcpy(exe, appimg);
        got = 1;
    } else {
        ssize_t r = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        if (r > 0) { exe[r] = '\0'; got = 1; }
    }
#endif
    if (got) {
        char *sep = strrchr(exe, '/');
        char *bsep = strrchr(exe, '\\');
        if (bsep && (!sep || bsep > sep)) sep = bsep;
        if (sep) { sep[1] = '\0'; snprintf(out, max_len, "%s", exe); return; }
    }
    snprintf(out, max_len, "./");
}

/* Defaults: P1 keyboard + gamepad, P2 gamepad; 3x window; nearest, integer-scaled. */
NesConfig g_nes_config = {
    /*window_scale*/ 3, /*fullscreen*/ 0, /*integer_scale*/ 1, /*linear_filter*/ 0,
    /*renderer*/ 0, /*widescreen*/ 0,
    /*aspect_mode*/ 0, /*zoom_mode*/ 0, /*crt_aspect*/ 0, /*overscan_crop*/ 0, /*palette*/ 0,
    /*pillarbox_border*/ 0, /*border_intensity*/ 50,
    /*volume*/ 100, /*stereo_sfx*/ 0, /*stereo_sfx_width*/ 75,
    /*player_src*/ { 3, 2, 2, 2 }, /*deadzone*/ { 30, 30, 30, 30 },
    /*skip_launcher*/ 0, /*overlay_hint_shown*/ 0,
    /*netplay*/ "Player", "ws://netplay.technicallycomputers.ca:8765",
    /*hdpack_enabled*/ 1, /*hdpack_dir*/ "",  /* on by default; loads <exe>/hdpack if present */
    {{0}}, {-1, -1, -1, -1},
    /*no_slowdown*/ 0, /*overclock_pct*/ 100,
    /*smooth_sprites*/ 0, /*wide_actors*/ 0, /*reflections*/ 0,
    /*underwater_translucency*/ 0, /*emissive_lights*/ 0,
    /*env_effects*/ 0, /*env_wind_currents*/ 1, /*env_water_caustics*/ 1,
    /*env_snowfall*/ 1, /*env_ice_aurora*/ 1, /*env_starfield*/ 1,
    /*ability_colors*/ 0,
    /*animated_stars*/ 0,
    /*clean_scrolling*/ 1, /*expand_hud*/ 1, /*margin_style*/ 1,
    /*jump_buffer_frames*/ 0, /*coyote_time_frames*/ 0, /*hover_button_mode*/ 0,
    /*keep_ability_on_hit*/ 0,
};

void config_set_defaults(NesConfig *c) {
    NesConfig d = {
        3, 0, 1, 0,
        0, 0,
        0, 0, 0, 0, 0,
        0, 50,
        100, 0, 75,
        { 3, 2, 2, 2 }, { 30, 30, 30, 30 },
        0, 0,
        "Player", "ws://netplay.technicallycomputers.ca:8765",
        1, "",
        {{0}}, {-1, -1, -1, -1},
        0, 100,
        0, 0, 0, 0, 0,
        0, 1, 1, 1, 1, 1,
        0,
        0,
        1, 1, 1,
        0, 0, 0, 0,
    };
#ifdef __ANDROID__
    d.widescreen = 1;
    d.aspect_mode = 4;
    d.zoom_mode = 1;
    d.no_slowdown = 1;
    d.overclock_pct = 100;
    d.wide_actors = 1;
    d.reflections = 0;
    d.underwater_translucency = 0;
    d.emissive_lights = 0;
    d.ability_colors = 0;
    d.animated_stars = 0;
    d.smooth_sprites = 0;
    d.clean_scrolling = 1;
    d.expand_hud = 1;
    d.margin_style = 1;
    d.linear_filter = 0;
    d.player_src[0] = 2;
    d.skip_launcher = 1;
#endif
    if (c) *c = d;
}

const char *config_path(void) {
    static char path[1040];
    char dir[1024];
    /* config.ini lives next to the exe (next to the .AppImage on Linux) —
     * one location, no directory walk-up, no alternate-name search. */
    nesrecomp_exe_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%sconfig.ini", dir);
    return path;
}

/* trim leading/trailing whitespace in place; returns s. */
static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = '\0';
    return s;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static int parse_frames_val(const char *valstr, int default_frames) {
    if (!strcasecmp(valstr, "true") || !strcasecmp(valstr, "yes") || !strcasecmp(valstr, "on"))
        return default_frames;
    if (!strcasecmp(valstr, "false") || !strcasecmp(valstr, "no") || !strcasecmp(valstr, "off"))
        return 0;
    return clampi(atoi(valstr), 0, 15);
}

static NesConfig s_persisted_config;
static int       s_has_persisted_config = 0;

void config_load(const char *path) {
    config_set_defaults(&g_nes_config);
    s_persisted_config = g_nes_config;
    s_has_persisted_config = 1;
    if (!path || !path[0]) return;
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        if (!strchr(line, '\n')) {
            int ch;
            while ((ch = fgetc(f)) != EOF && ch != '\n') {}
        }
        char *s = trim(line);
        if (*s == '\0' || *s == '#' || *s == ';' || *s == '[') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim(s);
        char *valstr = trim(eq + 1);
        int   val = atoi(valstr);
        if (strlen(key) == 13 && !strncmp(key, "Player", 6) &&
            key[6] >= '1' && key[6] < '1' + NESRECOMP_INPUT_SEATS &&
            !strcmp(key+7, "Device")) {
            snprintf(g_nes_config.player_gamepad_guid[key[6]-'1'], 40, "%s", valstr);
            continue;
        }
        if      (!strcmp(key, "WindowScale"))   g_nes_config.window_scale  = clampi(val, 1, 8);
        else if (!strcmp(key, "Fullscreen"))
            /* Tri-state (launcher vocabulary): 0 off, 1 borderless, 2 exclusive. */
            g_nes_config.fullscreen = clampi(val, 0, 2);
        else if (!strcmp(key, "IntegerScale"))  g_nes_config.integer_scale = val ? 1 : 0;
        else if (!strcmp(key, "LinearFilter"))  g_nes_config.linear_filter = val ? 1 : 0;
        else if (!strcmp(key, "Renderer"))      g_nes_config.renderer      = clampi(val, 0, 1);
        else if (!strcmp(key, "Widescreen"))    g_nes_config.widescreen    = val ? 1 : 0;
        else if (!strcmp(key, "AspectMode"))    g_nes_config.aspect_mode   = clampi(val, 0, 4);
        else if (!strcmp(key, "ZoomMode"))      g_nes_config.zoom_mode     = clampi(val, 0, 2);
        else if (!strcmp(key, "CrtAspect"))     g_nes_config.crt_aspect    = val ? 1 : 0;
        else if (!strcmp(key, "OverscanCrop"))  g_nes_config.overscan_crop = val ? 1 : 0;
        else if (!strcmp(key, "Palette")) {
            if (!strcasecmp(valstr, "raw"))       g_nes_config.palette = 0;
            else if (!strcasecmp(valstr, "2c02")) g_nes_config.palette = 1;
            else if (!strcasecmp(valstr, "fbx"))  g_nes_config.palette = 2;
            else                                  g_nes_config.palette = clampi(val, 0, 2);
        }
        else if (!strcmp(key, "PillarboxBorder")) {
            int parsed = 0;
            if (pillarbox_border_from_name(valstr, &parsed))
                g_nes_config.pillarbox_border = parsed;
        }
        else if (!strcmp(key, "BorderIntensity")) {
            char *end = NULL;
            long v = strtol(valstr, &end, 10);
            if (end != valstr && *end == '\0') {
                g_nes_config.border_intensity = (v < 0) ? 0 : (v > 100 ? 100 : (int)v);
            } else {
                fprintf(stderr, "[Config] Invalid BorderIntensity '%s'; keeping %d\n",
                        valstr, g_nes_config.border_intensity);
            }
        }
        else if (!strcmp(key, "Volume"))        g_nes_config.volume        = clampi(val, 0, 100);
        else if (!strcmp(key, "StereoSfx"))     g_nes_config.stereo_sfx    = val ? 1 : 0;
        else if (!strcmp(key, "StereoSfxWidth")) g_nes_config.stereo_sfx_width = clampi(val, 0, 100);
        else if (!strcmp(key, "Player1Source")) g_nes_config.player_src[0] = clampi(val, 0, 3);
        else if (!strcmp(key, "Player2Source")) g_nes_config.player_src[1] = clampi(val, 0, 2);
        else if (!strcmp(key, "Player3Source")) g_nes_config.player_src[2] = clampi(val, 0, 2);
        else if (!strcmp(key, "Player4Source")) g_nes_config.player_src[3] = clampi(val, 0, 2);
        else if (!strcmp(key, "Player3Deadzone")) g_nes_config.deadzone[2] = clampi(val, 0, 100);
        else if (!strcmp(key, "Player4Deadzone")) g_nes_config.deadzone[3] = clampi(val, 0, 100);
        else if (!strcmp(key, "Player1Deadzone")) g_nes_config.deadzone[0] = clampi(val, 0, 100);
        else if (!strcmp(key, "Player2Deadzone")) g_nes_config.deadzone[1] = clampi(val, 0, 100);
        else if (!strcmp(key, "SkipLauncher"))  g_nes_config.skip_launcher = val ? 1 : 0;
        else if (!strcmp(key, "OverlayHintShown")) g_nes_config.overlay_hint_shown = val ? 1 : 0;
        else if (!strcmp(key, "NetplayPlayerName"))
            snprintf(g_nes_config.netplay_player_name, sizeof(g_nes_config.netplay_player_name), "%s", valstr);
        else if (!strcmp(key, "NetplayLobbyUrl"))
            snprintf(g_nes_config.netplay_lobby_url, sizeof(g_nes_config.netplay_lobby_url), "%s", valstr);
        else if (!strcmp(key, "HdPackEnabled")) g_nes_config.hdpack_enabled = val ? 1 : 0;
        else if (!strcmp(key, "HdPackDir"))
            snprintf(g_nes_config.hdpack_dir, sizeof(g_nes_config.hdpack_dir), "%s", valstr);
        else if (!strcmp(key, "NoSlowdown"))       g_nes_config.no_slowdown   = val ? 1 : 0;
        else if (!strcmp(key, "OverclockPercent")) g_nes_config.overclock_pct = clampi(val, 0, 400);
        else if (!strcmp(key, "SmoothSprites"))    g_nes_config.smooth_sprites = val ? 1 : 0;
        else if (!strcmp(key, "WideActors"))       g_nes_config.wide_actors    = val ? 1 : 0;
        else if (!strcmp(key, "Reflections") || !strcmp(key, "WaterReflections"))
            g_nes_config.reflections = val ? 1 : 0;
        else if (!strcmp(key, "UnderwaterTranslucency") || !strcmp(key, "WaterTransparency"))
            g_nes_config.underwater_translucency = val ? 1 : 0;
        else if (!strcmp(key, "EmissiveLights"))
            g_nes_config.emissive_lights = val ? 1 : 0;
        else if (!strcasecmp(key, "EnvEffects") || !strcasecmp(key, "EnvironmentalEffects"))
            g_nes_config.env_effects = val ? 1 : 0;
        else if (!strcasecmp(key, "EnvWindCurrents"))
            g_nes_config.env_wind_currents = val ? 1 : 0;
        else if (!strcasecmp(key, "EnvWaterCaustics"))
            g_nes_config.env_water_caustics = val ? 1 : 0;
        else if (!strcasecmp(key, "EnvSnowfall"))
            g_nes_config.env_snowfall = val ? 1 : 0;
        else if (!strcasecmp(key, "EnvIceAurora"))
            g_nes_config.env_ice_aurora = val ? 1 : 0;
        else if (!strcasecmp(key, "EnvStarfield"))
            g_nes_config.env_starfield = val ? 1 : 0;
        else if (!strcasecmp(key, "AbilityColors") || !strcasecmp(key, "KirbyAbilityColors")) {
            if (!strcasecmp(valstr, "off") || !strcasecmp(valstr, "none") || !strcasecmp(valstr, "vanilla"))
                g_nes_config.ability_colors = 0;
            else if (!strcasecmp(valstr, "nes"))
                g_nes_config.ability_colors = 1;
            else if (!strcasecmp(valstr, "rgb") || !strcasecmp(valstr, "expanded"))
                g_nes_config.ability_colors = 2;
            else
                g_nes_config.ability_colors = clampi(val, 0, 2);
        }
        else if (!strcmp(key, "AnimatedStars"))
            g_nes_config.animated_stars = val ? 1 : 0;
        else if (!strcmp(key, "CleanScrolling"))   g_nes_config.clean_scrolling = val ? 1 : 0;
        else if (!strcmp(key, "ExpandHud"))        g_nes_config.expand_hud      = val ? 1 : 0;
        else if (!strcmp(key, "MarginStyle")) {
            if (!strcasecmp(valstr, "off"))         g_nes_config.margin_style = 0;
            else if (!strcasecmp(valstr, "fade"))   g_nes_config.margin_style = 1;
            else if (!strcasecmp(valstr, "border")) g_nes_config.margin_style = 2;
            else if (!strcasecmp(valstr, "mist"))   g_nes_config.margin_style = 3;
            else if (!strcasecmp(valstr, "raw"))    g_nes_config.margin_style = 4;
            else                                    g_nes_config.margin_style = clampi(val, 0, 4);
        }
        else if (!strcasecmp(key, "JumpBuffer") || !strcasecmp(key, "jump_buffer"))
            g_nes_config.jump_buffer_frames = parse_frames_val(valstr, 6);
        else if (!strcasecmp(key, "CoyoteTime") || !strcasecmp(key, "coyote_time"))
            g_nes_config.coyote_time_frames = parse_frames_val(valstr, 6);
        else if (!strcasecmp(key, "HoverButton") || !strcasecmp(key, "hover_button")) {
            if (!strcasecmp(valstr, "up") || !strcasecmp(valstr, "off") || !strcasecmp(valstr, "nes"))
                g_nes_config.hover_button_mode = 0;
            else if (!strcasecmp(valstr, "both") || !strcasecmp(valstr, "a+up") || !strcasecmp(valstr, "up+a"))
                g_nes_config.hover_button_mode = 1;
            else if (!strcasecmp(valstr, "jump") || !strcasecmp(valstr, "a") || !strcasecmp(valstr, "a-only") || !strcasecmp(valstr, "jump-only"))
                g_nes_config.hover_button_mode = 2;
            else
                g_nes_config.hover_button_mode = clampi(val, 0, 2);
        }
        else if (!strcasecmp(key, "KeepAbilityOnHit") || !strcasecmp(key, "keep_ability_on_hit")) {
            if (!strcasecmp(valstr, "off") || !strcasecmp(valstr, "none") || !strcasecmp(valstr, "vanilla") || !strcasecmp(valstr, "nes") || !strcasecmp(valstr, "false"))
                g_nes_config.keep_ability_on_hit = 0;
            else if (!strcasecmp(valstr, "modern") || !strcasecmp(valstr, "chance") || !strcasecmp(valstr, "on") || !strcasecmp(valstr, "true"))
                g_nes_config.keep_ability_on_hit = 1;
            else if (!strcasecmp(valstr, "always") || !strcasecmp(valstr, "keep") || !strcasecmp(valstr, "never"))
                g_nes_config.keep_ability_on_hit = 2;
            else
                g_nes_config.keep_ability_on_hit = clampi(val, 0, 2);
        }
    }
    fclose(f);
    /* Player 2 no longer has a second keyboard layout. Treat legacy keyboard
     * selections as disabled; P2 is assigned explicitly to a gamepad/netplay. */
    if (NESRECOMP_INPUT_SEATS == 2 && g_nes_config.player_src[1] == 1)
        g_nes_config.player_src[1] = 0;
    s_persisted_config = g_nes_config;
    s_has_persisted_config = 1;
}

static int config_replace_file_atomic(const char *src, const char *dst) {
#ifdef _WIN32
    return MoveFileExA(src, dst, MOVEFILE_REPLACE_EXISTING) ? 1 : 0;
#else
    return rename(src, dst) == 0 ? 1 : 0;
#endif
}

static int config_write_struct(const char *path, const NesConfig *c) {
    if (!path || !path[0] || !c) return 0;
    size_t path_len = strlen(path);
    char *tmp_path = (char *)malloc(path_len + 5u);
    if (!tmp_path) return 0;
    memcpy(tmp_path, path, path_len);
    memcpy(tmp_path + path_len, ".tmp", 5u);

    FILE *f = fopen(tmp_path, "w");
    if (!f) {
        fprintf(stderr, "[Config] Cannot write %s\n", path);
        free(tmp_path);
        return 0;
    }
    fprintf(f, "# NESRecomp settings — edited by the launcher's Settings view.\n");
    fprintf(f, "[Display]\n");
    fprintf(f, "WindowScale = %d\n",   c->window_scale);
    fprintf(f, "Fullscreen = %d\n",    c->fullscreen);  /* 0 off, 1 borderless, 2 exclusive */
    fprintf(f, "IntegerScale = %d\n",  c->integer_scale);
    fprintf(f, "LinearFilter = %d\n",  c->linear_filter);
    fprintf(f, "Renderer = %d\n",      c->renderer);
    fprintf(f, "Widescreen = %d\n",    c->widescreen);
    fprintf(f, "AspectMode = %d\n",    c->aspect_mode);
    fprintf(f, "ZoomMode = %d\n",      c->zoom_mode);
    fprintf(f, "CrtAspect = %d\n",     c->crt_aspect);
    fprintf(f, "OverscanCrop = %d\n",  c->overscan_crop);
    {
        const char *pal_name = (c->palette == 1) ? "2c02" : (c->palette == 2) ? "fbx" : "raw";
        fprintf(f, "Palette = %s\n",   pal_name);
    }
    fprintf(f, "PillarboxBorder = %s\n", pillarbox_border_name(c->pillarbox_border));
    fprintf(f, "BorderIntensity = %d\n", c->border_intensity);
    fprintf(f, "HdPackEnabled = %d\n", c->hdpack_enabled);
    fprintf(f, "HdPackDir = %s\n",     c->hdpack_dir);
    fprintf(f, "[Audio]\n");
    fprintf(f, "Volume = %d\n",         c->volume);
    fprintf(f, "StereoSfx = %d\n",      c->stereo_sfx);
    fprintf(f, "StereoSfxWidth = %d\n", c->stereo_sfx_width);
    fprintf(f, "[Input]\n");
    fprintf(f, "Player1Source = %d\n", c->player_src[0]);
    fprintf(f, "Player2Source = %d\n", c->player_src[1]);
    fprintf(f, "Player1Deadzone = %d\n", c->deadzone[0]);
    fprintf(f, "Player2Deadzone = %d\n", c->deadzone[1]);
    for (int p = 0; p < NESRECOMP_INPUT_SEATS; ++p)
        fprintf(f, "Player%dDevice = %s\n", p+1, c->player_gamepad_guid[p]);
    for (int p = 2; p < NESRECOMP_INPUT_SEATS; ++p) {
        fprintf(f, "Player%dSource = %d\nPlayer%dDeadzone = %d\n", p+1, c->player_src[p], p+1, c->deadzone[p]);
    }
    fprintf(f, "[Launcher]\n");
    fprintf(f, "SkipLauncher = %d\n",  c->skip_launcher);
    fprintf(f, "OverlayHintShown = %d\n", c->overlay_hint_shown);
    fprintf(f, "NetplayPlayerName = %s\n", c->netplay_player_name);
    fprintf(f, "NetplayLobbyUrl = %s\n", c->netplay_lobby_url);
    fprintf(f, "[Enhancements]\n");
    fprintf(f, "NoSlowdown = %d\n",       c->no_slowdown);
    fprintf(f, "OverclockPercent = %d\n", c->overclock_pct);
    fprintf(f, "SmoothSprites = %d\n",    c->smooth_sprites);
    fprintf(f, "WideActors = %d\n",       c->wide_actors);
    fprintf(f, "Reflections = %d\n",      c->reflections);
    fprintf(f, "UnderwaterTranslucency = %d\n", c->underwater_translucency);
    fprintf(f, "EmissiveLights = %d\n",   c->emissive_lights);
    fprintf(f, "EnvEffects = %d\n",       c->env_effects);
    fprintf(f, "EnvWindCurrents = %d\n",  c->env_wind_currents);
    fprintf(f, "EnvWaterCaustics = %d\n", c->env_water_caustics);
    fprintf(f, "EnvSnowfall = %d\n",      c->env_snowfall);
    fprintf(f, "EnvIceAurora = %d\n",     c->env_ice_aurora);
    fprintf(f, "EnvStarfield = %d\n",     c->env_starfield);
    {
        const char *ac_name = (c->ability_colors == 1) ? "nes"
                            : (c->ability_colors == 2) ? "rgb" : "off";
        fprintf(f, "AbilityColors = %s\n", ac_name);
    }
    fprintf(f, "AnimatedStars = %d\n",    c->animated_stars);
    fprintf(f, "CleanScrolling = %d\n",   c->clean_scrolling);
    fprintf(f, "ExpandHud = %d\n",        c->expand_hud);
    fprintf(f, "MarginStyle = %d\n",      c->margin_style);
    fprintf(f, "JumpBuffer = %d\n",       c->jump_buffer_frames);
    fprintf(f, "CoyoteTime = %d\n",       c->coyote_time_frames);
    {
        const char *hb_name = (c->hover_button_mode == 1) ? "both"
                            : (c->hover_button_mode == 2) ? "jump" : "up";
        fprintf(f, "HoverButton = %s\n",  hb_name);
    }
    {
        const char *ka_name = (c->keep_ability_on_hit == 1) ? "modern"
                            : (c->keep_ability_on_hit == 2) ? "always" : "off";
        fprintf(f, "KeepAbilityOnHit = %s\n", ka_name);
    }
    int err = ferror(f);
    if (fclose(f) != 0 || err) {
        remove(tmp_path);
        free(tmp_path);
        fprintf(stderr, "[Config] Failed to write %s\n", path);
        return 0;
    }
    if (!config_replace_file_atomic(tmp_path, path)) {
        remove(tmp_path);
        free(tmp_path);
        fprintf(stderr, "[Config] Failed to replace %s\n", path);
        return 0;
    }
    free(tmp_path);
    return 1;
}

void config_save(const char *path) {
    if (config_write_struct(path, &g_nes_config)) {
        s_persisted_config = g_nes_config;
        s_has_persisted_config = 1;
    }
}

void config_set_persisted_field(size_t offset, size_t size, const void *value) {
    if (!value || size == 0 || offset > sizeof(NesConfig) || size > sizeof(NesConfig) - offset)
        return;
    if (!s_has_persisted_config) {
        s_persisted_config = g_nes_config;
        s_has_persisted_config = 1;
    }
    memcpy((uint8_t *)&s_persisted_config + offset, value, size);
}

void config_save_persisted(const char *path) {
    if (!path) return;
    if (!s_has_persisted_config) {
        s_persisted_config = g_nes_config;
        s_has_persisted_config = 1;
    }
    config_write_struct(path, &s_persisted_config);
}

void config_save_field(size_t offset, size_t size, const void *value, const char *path) {
    config_set_persisted_field(offset, size, value);
    config_save_persisted(path);
}
