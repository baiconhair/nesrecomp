/*
 * keybinds.c — Configurable keyboard bindings for NES controllers
 *
 * Reads/writes an INI file next to the game executable.
 * Auto-generates with defaults if the file doesn't exist.
 */
#include "keybinds.h"
#include "logical_input.h"
#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

/* ── Default bindings ─────────────────────────────────────────────────────── */

static const KeyBinds s_defaults = {
    .p1 = {
        .a      = SDL_SCANCODE_Z,
        .b      = SDL_SCANCODE_X,
        .select = SDL_SCANCODE_BACKSLASH,
        .start  = SDL_SCANCODE_RETURN,
        .up     = SDL_SCANCODE_UP,
        .down   = SDL_SCANCODE_DOWN,
        .left   = SDL_SCANCODE_LEFT,
        .right  = SDL_SCANCODE_RIGHT,
    },
    .zapper = {
        /* Default ON: a Zapper game (g_zapper_enabled) has no other input on a
         * PC, so the mouse IS the light gun.  Every consumer is gated on
         * g_zapper_enabled, so this is inert for non-Zapper games.  Users can
         * still set mouse/crosshair = false in keybinds.ini to override. */
        .mouse_enabled = 1,
        .crosshair = 1,
    },
    /* Default gamepad mapping is deliberately forgiving: the two right-hand
     * face buttons both act as A, the two left-hand both act as B, and the
     * left analog stick mirrors the d-pad. All of it is remappable below. */
    .pad1 = {
        .btn_mask = {
            [0] = (1u << SDL_CONTROLLER_BUTTON_A) | (1u << SDL_CONTROLLER_BUTTON_B), /* A */
            [1] = (1u << SDL_CONTROLLER_BUTTON_X) | (1u << SDL_CONTROLLER_BUTTON_Y), /* B */
            [2] = (1u << SDL_CONTROLLER_BUTTON_BACK),                                /* Select */
            [3] = (1u << SDL_CONTROLLER_BUTTON_START),                               /* Start */
            [4] = (1u << SDL_CONTROLLER_BUTTON_DPAD_UP),
            [5] = (1u << SDL_CONTROLLER_BUTTON_DPAD_DOWN),
            [6] = (1u << SDL_CONTROLLER_BUTTON_DPAD_LEFT),
            [7] = (1u << SDL_CONTROLLER_BUTTON_DPAD_RIGHT),
        },
        .deadzone = 16000,
        .analog_dpad = 1,
    },
    .pad2 = {
        .btn_mask = {
            [0] = (1u << SDL_CONTROLLER_BUTTON_A) | (1u << SDL_CONTROLLER_BUTTON_B),
            [1] = (1u << SDL_CONTROLLER_BUTTON_X) | (1u << SDL_CONTROLLER_BUTTON_Y),
            [2] = (1u << SDL_CONTROLLER_BUTTON_BACK),
            [3] = (1u << SDL_CONTROLLER_BUTTON_START),
            [4] = (1u << SDL_CONTROLLER_BUTTON_DPAD_UP),
            [5] = (1u << SDL_CONTROLLER_BUTTON_DPAD_DOWN),
            [6] = (1u << SDL_CONTROLLER_BUTTON_DPAD_LEFT),
            [7] = (1u << SDL_CONTROLLER_BUTTON_DPAD_RIGHT),
        },
        .deadzone = 16000,
        .analog_dpad = 1,
    },
    .camera = {
        [NES_CAMERA_LOOK_UP] = SDL_SCANCODE_KP_8,
        [NES_CAMERA_LOOK_DOWN] = SDL_SCANCODE_KP_2,
        [NES_CAMERA_LOOK_LEFT] = SDL_SCANCODE_KP_4,
        [NES_CAMERA_LOOK_RIGHT] = SDL_SCANCODE_KP_6,
        [NES_CAMERA_ROLL_LEFT] = SDL_SCANCODE_KP_7,
        [NES_CAMERA_ROLL_RIGHT] = SDL_SCANCODE_KP_9,
        [NES_CAMERA_ZOOM_IN] = SDL_SCANCODE_KP_PLUS,
        [NES_CAMERA_ZOOM_OUT] = SDL_SCANCODE_KP_MINUS,
        [NES_CAMERA_SPRITE_SMALLER] = SDL_SCANCODE_KP_1,
        [NES_CAMERA_SPRITE_LARGER] = SDL_SCANCODE_KP_3,
        [NES_CAMERA_RESET] = SDL_SCANCODE_KP_5,
        [NES_CAMERA_TOGGLE] = SDL_SCANCODE_KP_0,
    },
};

static KeyBinds s_binds;

/* ── Button name mapping ──────────────────────────────────────────────────── */

typedef struct {
    const char *name;
    size_t offset;  /* offset into PlayerBinds */
} ButtonDef;

static const ButtonDef s_buttons[] = {
    { "a",      offsetof(PlayerBinds, a) },
    { "b",      offsetof(PlayerBinds, b) },
    { "select", offsetof(PlayerBinds, select) },
    { "start",  offsetof(PlayerBinds, start) },
    { "up",     offsetof(PlayerBinds, up) },
    { "down",   offsetof(PlayerBinds, down) },
    { "left",   offsetof(PlayerBinds, left) },
    { "right",  offsetof(PlayerBinds, right) },
    { NULL, 0 }
};

typedef struct {
    const char *name;
    NesCameraBindAction action;
} CameraDef;

static const CameraDef s_camera_buttons[] = {
    { "look_up", NES_CAMERA_LOOK_UP },
    { "look_down", NES_CAMERA_LOOK_DOWN },
    { "look_left", NES_CAMERA_LOOK_LEFT },
    { "look_right", NES_CAMERA_LOOK_RIGHT },
    { "roll_left", NES_CAMERA_ROLL_LEFT },
    { "roll_right", NES_CAMERA_ROLL_RIGHT },
    { "zoom_in", NES_CAMERA_ZOOM_IN },
    { "zoom_out", NES_CAMERA_ZOOM_OUT },
    { "sprite_smaller", NES_CAMERA_SPRITE_SMALLER },
    { "sprite_larger", NES_CAMERA_SPRITE_LARGER },
    { "reset", NES_CAMERA_RESET },
    { "toggle", NES_CAMERA_TOGGLE },
    { NULL, NES_CAMERA_BIND_COUNT },
};

/* ── INI parsing helpers ──────────────────────────────────────────────────── */

static void trim(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
}

static SDL_Scancode name_to_scancode(const char *name) {
    SDL_Scancode sc = SDL_GetScancodeFromName(name);
    if (sc != SDL_SCANCODE_UNKNOWN) return sc;
    /* Try common aliases */
    if (strcmp(name, "enter") == 0 || strcmp(name, "return") == 0) return SDL_SCANCODE_RETURN;
    if (strcmp(name, "tab") == 0) return SDL_SCANCODE_TAB;
    if (strcmp(name, "space") == 0) return SDL_SCANCODE_SPACE;
    if (strcmp(name, "lshift") == 0) return SDL_SCANCODE_LSHIFT;
    if (strcmp(name, "rshift") == 0) return SDL_SCANCODE_RSHIFT;
    if (strcmp(name, "backslash") == 0) return SDL_SCANCODE_BACKSLASH;
    if (strcmp(name, "escape") == 0) return SDL_SCANCODE_ESCAPE;
    return SDL_SCANCODE_UNKNOWN;
}

static const char *scancode_to_name(SDL_Scancode sc) {
    const char *name = SDL_GetScancodeName(sc);
    if (name && name[0]) return name;
    return "Unknown";
}

/* ── Gamepad button name <-> mask helpers ─────────────────────────────────── */

/* Parse a comma/space-separated list of SDL controller button names
 * (e.g. "a, b") into a bitmask of (1u << SDL_CONTROLLER_BUTTON_*). */
static uint32_t names_to_mask(const char *val) {
    char buf[160];
    strncpy(buf, val, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    for (char *c = buf; *c; c++) *c = (char)tolower((unsigned char)*c);
    uint32_t mask = 0;
    for (char *tok = strtok(buf, ", \t"); tok; tok = strtok(NULL, ", \t")) {
        SDL_GameControllerButton b = SDL_GameControllerGetButtonFromString(tok);
        if (b != SDL_CONTROLLER_BUTTON_INVALID && b < 32)
            mask |= (1u << b);
    }
    return mask;
}

/* Render a button mask back to a "a,b" style name list. */
static void mask_to_names(uint32_t mask, char *out, size_t n) {
    if (!out || n == 0) return;
    out[0] = '\0';
    for (int bit = 0; bit < SDL_CONTROLLER_BUTTON_MAX && bit < 32; bit++) {
        if (!(mask & (1u << bit))) continue;
        const char *nm = SDL_GameControllerGetStringForButton((SDL_GameControllerButton)bit);
        if (!nm) continue;
        if (out[0]) strncat(out, ",", n - strlen(out) - 1);
        strncat(out, nm, n - strlen(out) - 1);
    }
    if (!out[0]) snprintf(out, n, "none");
}

/* ── File I/O ─────────────────────────────────────────────────────────────── */

static char s_ini_path[1024] = {0};

static void derive_ini_path(const char *exe_path) {
    const char *rl_data = getenv("RECOMPLAUNCHER_DATA");
    if (rl_data && rl_data[0]) {
        size_t len = strlen(rl_data);
        int has_sep = (rl_data[len - 1] == '/' || rl_data[len - 1] == '\\');
        snprintf(s_ini_path, sizeof(s_ini_path), has_sep ? "%skeybinds.ini" : "%s/keybinds.ini", rl_data);
        return;
    }
#ifdef __linux__
    /* Match the launcher's persistent AppImage directory, not the temporary
     * read-only mount containing argv[0]. NULL still means the caller's cwd. */
    const char *appimage = getenv("APPIMAGE");
    if (exe_path && appimage && appimage[0]) exe_path = appimage;
#endif
    if (!exe_path) {
        strcpy(s_ini_path, "keybinds.ini");
        return;
    }
    /* Find last separator */
    const char *slash = NULL, *p = exe_path;
    while (*p) { if (*p == '/' || *p == '\\') slash = p; p++; }
    if (slash) {
        size_t dir_len = (size_t)(slash - exe_path) + 1;
        if (dir_len + 13 < sizeof(s_ini_path)) {
            memcpy(s_ini_path, exe_path, dir_len);
            strcpy(s_ini_path + dir_len, "keybinds.ini");
        } else {
            strcpy(s_ini_path, "keybinds.ini");
        }
    } else {
        strcpy(s_ini_path, "keybinds.ini");
    }
}

static void write_player(FILE *f, const char *section, const PlayerBinds *pb) {
    fprintf(f, "[%s]\n", section);
    for (const ButtonDef *bd = s_buttons; bd->name; bd++) {
        SDL_Scancode sc = *(SDL_Scancode *)((char *)pb + bd->offset);
        fprintf(f, "%s = %s\n", bd->name, scancode_to_name(sc));
    }
    fprintf(f, "\n");
}

static void write_pad(FILE *f, const char *section, const GamepadBinds *gb) {
    fprintf(f, "[%s]\n", section);
    char names[160];
    for (const ButtonDef *bd = s_buttons; bd->name; bd++) {
        int idx = (int)(bd - s_buttons);  /* NES button index 0..7 */
        mask_to_names(gb->btn_mask[idx], names, sizeof(names));
        fprintf(f, "%s = %s\n", bd->name, names);
    }
    fprintf(f, "deadzone = %d\n", gb->deadzone);
    fprintf(f, "analog = %s\n", gb->analog_dpad ? "true" : "false");
    fprintf(f, "\n");
}

static void write_camera(FILE *f) {
    fprintf(f, "[camera]\n");
    fprintf(f, "# Optional Voxel/3D camera keys. Gamepad look defaults to the right stick.\n");
    for (const CameraDef *def = s_camera_buttons; def->name; def++)
        fprintf(f, "%s = %s\n", def->name,
                scancode_to_name(s_binds.camera[def->action]));
    fprintf(f, "\n");
}

static void write_defaults(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "# NES Controller Keybinds\n");
    fprintf(f, "# Edit key names to customize. Use SDL key names.\n");
    fprintf(f, "# Common keys: Z, X, Backslash, Return, Up, Down, Left, Right\n");
    fprintf(f, "# Tab and F1-F12 are reserved runtime hotkeys.\n\n");
    write_player(f, "player1", &s_binds.p1);
    if (NESRECOMP_INPUT_SEATS > 2) for (int p=2; p<=NESRECOMP_INPUT_SEATS; ++p) {
        char section[16]; snprintf(section,sizeof(section),"player%d",p);
        write_player(f,section,&s_binds.extra[p-2]);
    }
    write_camera(f);
    fprintf(f, "[zapper]\n");
    fprintf(f, "# Mouse as the Zapper light gun (default on for Zapper games):\n");
    fprintf(f, "# left click = trigger, mouse position = aim.  Set false to disable.\n");
    fprintf(f, "mouse = %s\n", s_binds.zapper.mouse_enabled ? "true" : "false");
    fprintf(f, "# Show a crosshair at the aim point (and hide the OS cursor).\n");
    fprintf(f, "crosshair = %s\n\n", s_binds.zapper.crosshair ? "true" : "false");
    fprintf(f, "# Gamepad bindings (SDL game-controller button names).\n");
    fprintf(f, "# Values may list multiple buttons separated by commas, e.g. \"a, b\".\n");
    fprintf(f, "# Valid names: a b x y back start guide leftshoulder rightshoulder\n");
    fprintf(f, "#   leftstick rightstick dpup dpdown dpleft dpright (use \"none\" to unbind).\n");
    fprintf(f, "# deadzone: left-stick threshold 0-32767.  analog: stick also moves the d-pad.\n");
    fprintf(f, "# Names are positional (a=bottom, b=right, x=left, y=top on an Xbox pad).\n\n");
    write_pad(f, "gamepad1", &s_binds.pad1);
    write_pad(f, "gamepad2", &s_binds.pad2);
    for (int p=3; p<=NESRECOMP_INPUT_SEATS; ++p) {
        char section[16]; snprintf(section,sizeof(section),"gamepad%d",p);
        write_pad(f,section,&s_binds.extra_pad[p-3]);
    }
    fclose(f);
    printf("[Keybinds] Generated %s\n", path);
}

static void load_ini(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;

    PlayerBinds *current = NULL;
    GamepadBinds *cur_pad = NULL;
    int in_zapper = 0;
    int in_camera = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        trim(line);
        if (!line[0] || line[0] == '#' || line[0] == ';') continue;

        /* Section header */
        if (line[0] == '[') {
            char *end = strchr(line, ']');
            if (end) *end = '\0';
            char *section = line + 1;
            in_zapper = 0;
            in_camera = 0;
            current = NULL;
            cur_pad = NULL;
            if (strcmp(section, "player1") == 0) current = &s_binds.p1;
            /* Legacy [player2] keyboard sections are intentionally ignored.
             * P2 is now assigned explicitly to a gamepad or netplay peer. */
            else if (strcmp(section, "zapper") == 0) in_zapper = 1;
            else if (strcmp(section, "camera") == 0) in_camera = 1;
            else if (strcmp(section, "gamepad1") == 0) cur_pad = &s_binds.pad1;
            else if (strcmp(section, "gamepad2") == 0) cur_pad = &s_binds.pad2;
            else if (NESRECOMP_INPUT_SEATS > 2 && strlen(section)==7 && !strncmp(section,"player",6) && section[6]>='2' && section[6]<='4') current=&s_binds.extra[section[6]-'2'];
            else if (NESRECOMP_INPUT_SEATS > 2 && strlen(section)==8 && !strncmp(section,"gamepad",7) && section[7]>='3' && section[7]<='4') cur_pad=&s_binds.extra_pad[section[7]-'3'];
            continue;
        }

        /* key = value */
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line, *val = eq + 1;
        trim(key); trim(val);

        /* Convert key to lowercase for matching */
        for (char *c = key; *c; c++) *c = (char)tolower((unsigned char)*c);

        if (in_zapper) {
            /* Accept true/false/1/0/yes/no for boolean zapper keys */
            for (char *c = val; *c; c++) *c = (char)tolower((unsigned char)*c);
            int bval = (strcmp(val, "true") == 0 || strcmp(val, "1") == 0 || strcmp(val, "yes") == 0);
            if (strcmp(key, "mouse") == 0)
                s_binds.zapper.mouse_enabled = bval;
            else if (strcmp(key, "crosshair") == 0)
                s_binds.zapper.crosshair = bval;
            continue;
        }

        if (in_camera) {
            for (const CameraDef *def = s_camera_buttons;
                 def->name; def++) {
                if (strcmp(key, def->name) == 0) {
                    SDL_Scancode sc = name_to_scancode(val);
                    /* "None" is an intentional unbind. */
                    if (sc != SDL_SCANCODE_UNKNOWN ||
                        strcmp(val, "None") == 0 ||
                        strcmp(val, "none") == 0)
                        s_binds.camera[def->action] = sc;
                    break;
                }
            }
            continue;
        }

        if (cur_pad) {
            if (strcmp(key, "deadzone") == 0) {
                int dz = atoi(val);
                if (dz < 0) dz = 0;
                if (dz > 32767) dz = 32767;
                cur_pad->deadzone = dz;
            } else if (strcmp(key, "analog") == 0) {
                char vb[16]; size_t i = 0;
                for (char *c = val; *c && i < sizeof(vb) - 1; c++) vb[i++] = (char)tolower((unsigned char)*c);
                vb[i] = '\0';
                cur_pad->analog_dpad =
                    (strcmp(vb, "true") == 0 || strcmp(vb, "1") == 0 || strcmp(vb, "yes") == 0);
            } else {
                for (const ButtonDef *bd = s_buttons; bd->name; bd++) {
                    if (strcmp(key, bd->name) == 0) {
                        cur_pad->btn_mask[(int)(bd - s_buttons)] = names_to_mask(val);
                        break;
                    }
                }
            }
            continue;
        }

        if (!current) continue;

        for (const ButtonDef *bd = s_buttons; bd->name; bd++) {
            if (strcmp(key, bd->name) == 0) {
                SDL_Scancode sc = name_to_scancode(val);
                if (sc == SDL_SCANCODE_UNKNOWN) {
                    /* Try SDL's own lookup */
                    sc = SDL_GetScancodeFromName(val);
                }
                if (sc != SDL_SCANCODE_UNKNOWN || !strcmp(val,"None") || !strcmp(val,"none")) {
                    *(SDL_Scancode *)((char *)current + bd->offset) = sc;
                }
                break;
            }
        }
    }
    fclose(f);
    /* Tab became the hold-to-turbo hotkey. Migrate the former P1 Select default
     * in memory so existing generated keybinds.ini files adopt Backslash too. */
    if (s_binds.p1.select == SDL_SCANCODE_TAB) {
        s_binds.p1.select = SDL_SCANCODE_BACKSLASH;
        printf("[Keybinds] Migrated Player 1 Select from Tab to Backslash\n");
    }
    printf("[Keybinds] Loaded %s\n", path);
}

/* ── Public API ───────────────────────────────────────────────────────────── */

void keybinds_init(const char *exe_path) {
    s_binds = s_defaults;
    /* Match the launcher's established second keyboard layout. Extra seats
       remain unbound until assigned; two-seat titles retain legacy behavior. */
    if (NESRECOMP_INPUT_SEATS > 2) {
        s_binds.extra[0] = (PlayerBinds){
            .a=SDL_SCANCODE_K, .b=SDL_SCANCODE_L,
            .select=SDL_SCANCODE_RSHIFT, .start=SDL_SCANCODE_BACKSLASH,
            .up=SDL_SCANCODE_W, .down=SDL_SCANCODE_S,
            .left=SDL_SCANCODE_A, .right=SDL_SCANCODE_D
        };
    }
    s_binds.extra_pad[0] = s_binds.extra_pad[1] = s_binds.pad2;
    derive_ini_path(exe_path);

    FILE *test = fopen(s_ini_path, "r");
    if (test) {
        fclose(test);
        load_ini(s_ini_path);
    } else {
        write_defaults(s_ini_path);
    }
}

const KeyBinds *keybinds_get(void) {
    return &s_binds;
}

static int is_runtime_hotkey(SDL_Scancode sc) {
    return sc <= SDL_SCANCODE_UNKNOWN || sc >= SDL_NUM_SCANCODES || sc == SDL_SCANCODE_TAB ||
           (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12);
}

uint8_t keybinds_read_player(const uint8_t *keys, int player) {
    if (player < 1 || player > NESRECOMP_INPUT_SEATS || (NESRECOMP_INPUT_SEATS == 2 && player != 1)) return 0;
    const PlayerBinds *pb = player == 1 ? &s_binds.p1 : &s_binds.extra[player-2];
    uint8_t btn = 0;
    if (!is_runtime_hotkey(pb->a)      && keys[pb->a])      btn |= 0x80;
    if (!is_runtime_hotkey(pb->b)      && keys[pb->b])      btn |= 0x40;
    if (!is_runtime_hotkey(pb->select) && keys[pb->select]) btn |= 0x20;
    if (!is_runtime_hotkey(pb->start)  && keys[pb->start])  btn |= 0x10;
    if (!is_runtime_hotkey(pb->up)     && keys[pb->up])     btn |= 0x08;
    if (!is_runtime_hotkey(pb->down)   && keys[pb->down])   btn |= 0x04;
    if (!is_runtime_hotkey(pb->left)   && keys[pb->left])   btn |= 0x02;
    if (!is_runtime_hotkey(pb->right)  && keys[pb->right])  btn |= 0x01;
    return btn;
}

const GamepadBinds *keybinds_get_pad(int player) {
    static const GamepadBinds empty = {0};
    if (player < 1 || player > NESRECOMP_INPUT_SEATS) return &empty;
    return player == 1 ? &s_binds.pad1 : player == 2 ? &s_binds.pad2 : &s_binds.extra_pad[player-3];
}

int keybinds_zapper_mouse(void) {
    return s_binds.zapper.mouse_enabled;
}

int keybinds_zapper_crosshair(void) {
    return s_binds.zapper.crosshair;
}

SDL_Scancode keybinds_camera_key(NesCameraBindAction action) {
    if (action < 0 || action >= NES_CAMERA_BIND_COUNT)
        return SDL_SCANCODE_UNKNOWN;
    return s_binds.camera[action];
}

int keybinds_camera_action_for_scancode(SDL_Scancode scancode) {
    if (scancode == SDL_SCANCODE_UNKNOWN) return -1;
    for (int action = 0; action < NES_CAMERA_BIND_COUNT; action++) {
        if (s_binds.camera[action] == scancode) return action;
    }
    return -1;
}

/* ── Optional Game Runtime Hotkeys ([hotkeys]) ────────────────────────────── */

static int              s_hotkey_count = 0;
static NesGameHotkeyDef s_hotkey_defs[NES_MAX_GAME_HOTKEYS];
static NesHotkeyBinding s_hotkey_bindings[NES_MAX_GAME_HOTKEYS];

static int streq_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static uint8_t normalize_sdl_mods(SDL_Keymod sdl_mods) {
    uint8_t m = NES_HK_MOD_NONE;
    if (sdl_mods & KMOD_SHIFT) m |= NES_HK_MOD_SHIFT;
    if (sdl_mods & KMOD_CTRL)  m |= NES_HK_MOD_CTRL;
    if (sdl_mods & KMOD_ALT)   m |= NES_HK_MOD_ALT;
    return m;
}

static int is_reserved_hotkey_combo(SDL_Scancode sc, uint8_t mods) {
    if (sc == SDL_SCANCODE_TAB || sc == SDL_SCANCODE_ESCAPE) return 1;
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return 1;
    if (sc == SDL_SCANCODE_RETURN && (mods & NES_HK_MOD_ALT)) return 1;
    if (sc == SDL_SCANCODE_Z && (mods & NES_HK_MOD_CTRL) && !(mods & NES_HK_MOD_SHIFT)) return 1;
    return 0;
}

static int is_modifier_scancode(SDL_Scancode sc) {
    return sc == SDL_SCANCODE_LCTRL  || sc == SDL_SCANCODE_RCTRL  ||
           sc == SDL_SCANCODE_LSHIFT || sc == SDL_SCANCODE_RSHIFT ||
           sc == SDL_SCANCODE_LALT   || sc == SDL_SCANCODE_RALT   ||
           sc == SDL_SCANCODE_LGUI   || sc == SDL_SCANCODE_RGUI;
}

static const char *p1_button_name_for_scancode(SDL_Scancode sc) {
    if (sc == SDL_SCANCODE_UNKNOWN) return NULL;
    if (s_binds.p1.a      == sc) return "a";
    if (s_binds.p1.b      == sc) return "b";
    if (s_binds.p1.select == sc) return "select";
    if (s_binds.p1.start  == sc) return "start";
    if (s_binds.p1.up     == sc) return "up";
    if (s_binds.p1.down   == sc) return "down";
    if (s_binds.p1.left   == sc) return "left";
    if (s_binds.p1.right  == sc) return "right";
    return NULL;
}

int keybinds_is_p1_key(SDL_Scancode scancode) {
    return p1_button_name_for_scancode(scancode) != NULL;
}

static SDL_Scancode parse_key_token(const char *name) {
    SDL_Scancode sc = SDL_GetScancodeFromName(name);
    if (sc != SDL_SCANCODE_UNKNOWN) return sc;
    if (streq_ci(name, "enter") || streq_ci(name, "return")) return SDL_SCANCODE_RETURN;
    if (streq_ci(name, "tab")) return SDL_SCANCODE_TAB;
    if (streq_ci(name, "space")) return SDL_SCANCODE_SPACE;
    if (streq_ci(name, "lshift")) return SDL_SCANCODE_LSHIFT;
    if (streq_ci(name, "rshift")) return SDL_SCANCODE_RSHIFT;
    if (streq_ci(name, "lctrl")) return SDL_SCANCODE_LCTRL;
    if (streq_ci(name, "rctrl")) return SDL_SCANCODE_RCTRL;
    if (streq_ci(name, "lalt")) return SDL_SCANCODE_LALT;
    if (streq_ci(name, "ralt")) return SDL_SCANCODE_RALT;
    if (streq_ci(name, "backslash")) return SDL_SCANCODE_BACKSLASH;
    if (streq_ci(name, "escape") || streq_ci(name, "esc")) return SDL_SCANCODE_ESCAPE;
    return SDL_SCANCODE_UNKNOWN;
}

static int parse_hotkey_binding(const char *raw, NesHotkeyBinding *out) {
    if (!raw || !out) return 0;
    char buf[128];
    strncpy(buf, raw, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    trim(buf);

    if (!buf[0] || streq_ci(buf, "none") || streq_ci(buf, "off") || streq_ci(buf, "disabled")) {
        out->scancode = SDL_SCANCODE_UNKNOWN;
        out->mods = NES_HK_MOD_NONE;
        return 1;
    }

    uint8_t mods = NES_HK_MOD_NONE;
    char key_part[64];
    key_part[0] = '\0';

    char *p = buf;
    while (*p) {
        char *plus = strchr(p, '+');
        if (plus) {
            /* Preserve literal '+' key names like "Keypad +" or standalone "+" */
            size_t seg_len = (size_t)(plus - p);
            char seg[64];
            if (seg_len >= sizeof(seg)) seg_len = sizeof(seg) - 1;
            memcpy(seg, p, seg_len);
            seg[seg_len] = '\0';
            trim(seg);

            if (streq_ci(seg, "ctrl") || streq_ci(seg, "control") ||
                streq_ci(seg, "lctrl") || streq_ci(seg, "rctrl")) {
                mods |= NES_HK_MOD_CTRL;
                p = plus + 1;
                continue;
            }
            if (streq_ci(seg, "shift") || streq_ci(seg, "lshift") || streq_ci(seg, "rshift")) {
                mods |= NES_HK_MOD_SHIFT;
                p = plus + 1;
                continue;
            }
            if (streq_ci(seg, "alt") || streq_ci(seg, "lalt") || streq_ci(seg, "ralt")) {
                mods |= NES_HK_MOD_ALT;
                p = plus + 1;
                continue;
            }
            /* Not a modifier prefix: treat the remainder (including '+') as the key name */
            strncpy(key_part, p, sizeof(key_part) - 1);
            key_part[sizeof(key_part) - 1] = '\0';
            trim(key_part);
            break;
        } else {
            strncpy(key_part, p, sizeof(key_part) - 1);
            key_part[sizeof(key_part) - 1] = '\0';
            trim(key_part);
            break;
        }
    }

    if (!key_part[0]) return 0;
    SDL_Scancode sc = parse_key_token(key_part);
    if (sc == SDL_SCANCODE_UNKNOWN || is_modifier_scancode(sc)) return 0;

    out->scancode = sc;
    out->mods = mods;
    return 1;
}

static void format_hotkey_binding(SDL_Scancode sc, uint8_t mods, char *out, size_t n) {
    if (!out || n == 0) return;
    if (sc == SDL_SCANCODE_UNKNOWN) {
        snprintf(out, n, "none");
        return;
    }
    out[0] = '\0';
    if (mods & NES_HK_MOD_CTRL)  strncat(out, "Ctrl+",  n - strlen(out) - 1);
    if (mods & NES_HK_MOD_ALT)   strncat(out, "Alt+",   n - strlen(out) - 1);
    if (mods & NES_HK_MOD_SHIFT) strncat(out, "Shift+", n - strlen(out) - 1);
    strncat(out, scancode_to_name(sc), n - strlen(out) - 1);
}

static void append_hotkeys_section(const char *path) {
    if (!path || !path[0] || s_hotkey_count <= 0) return;
    int need_leading_nl = 0;
    FILE *check = fopen(path, "rb");
    if (check) {
        if (fseek(check, -1, SEEK_END) == 0) {
            int ch = fgetc(check);
            if (ch != EOF && ch != '\n') need_leading_nl = 1;
        }
        fclose(check);
    }

    FILE *f = fopen(path, "a");
    if (!f) {
        fprintf(stderr, "[Keybinds] Warning: cannot append [hotkeys] to %s\n", path);
        return;
    }
    if (need_leading_nl) fputc('\n', f);
    fprintf(f, "\n[hotkeys]\n");
    fprintf(f, "# Optional game runtime hotkeys (SDL key names, combos like Ctrl+M/Shift+L, or \"none\" to disable).\n");
    fprintf(f, "# Reserved: Tab, Escape, F1-F12, Alt+Enter, Ctrl+Z.\n");
    for (int i = 0; i < s_hotkey_count; i++) {
        char val[96];
        if (s_hotkey_defs[i].comment && s_hotkey_defs[i].comment[0]) {
            fprintf(f, "# %s\n", s_hotkey_defs[i].comment);
        }
        format_hotkey_binding(s_hotkey_defs[i].default_sc, s_hotkey_defs[i].default_mods,
                              val, sizeof(val));
        fprintf(f, "%s = %s\n", s_hotkey_defs[i].key, val);
    }
    fclose(f);
    printf("[Keybinds] Added [hotkeys] section to %s\n", path);
}

/* Insert any registered hotkey keys missing from an existing [hotkeys] section,
 * preserving all user edits, ordering, comments, and line endings. Writes
 * atomically via a temporary file so I/O failures cannot corrupt keybinds.ini. */
static void append_missing_hotkey_keys(const char *path, const uint8_t *seen, int count) {
    if (!path || !path[0] || !seen || count <= 0) return;
    int missing = 0;
    for (int i = 0; i < count; i++) {
        if (!seen[i] && s_hotkey_defs[i].key && s_hotkey_defs[i].key[0]) missing++;
    }
    if (!missing) return;

    FILE *f = fopen(path, "rb");
    if (!f) return;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return; }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return; }
    size_t nread = fread(buf, 1, (size_t)sz, f);
    int read_err = ferror(f);
    fclose(f);
    if (read_err || nread != (size_t)sz) {
        fprintf(stderr, "[Keybinds] Warning: failed reading %s; skipping [hotkeys] update\n", path);
        free(buf);
        return;
    }
    buf[nread] = '\0';

    /* Detect dominant CRLF vs LF style. */
    const char *eol = "\n";
    for (size_t i = 0; i + 1 < nread; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n') { eol = "\r\n"; break; }
    }

    /* Find the end of the [hotkeys] section (just before next '[section]' or EOF). */
    size_t insert_pos = nread;
    int in_hotkeys = 0;
    size_t pos = 0;
    while (pos < nread) {
        size_t line_start = pos;
        while (pos < nread && buf[pos] != '\n') pos++;
        size_t line_end = pos;
        if (pos < nread) pos++;

        size_t t = line_start;
        while (t < line_end && (buf[t] == ' ' || buf[t] == '\t')) t++;
        if (t < line_end && buf[t] == '[') {
            if (in_hotkeys) {
                insert_pos = line_start;
                break;
            }
            size_t e = t + 1;
            while (e < line_end && buf[e] != ']') e++;
            if (e < line_end) {
                size_t len = e - (t + 1);
                char sec[64];
                if (len > 0 && len < sizeof(sec)) {
                    memcpy(sec, buf + t + 1, len);
                    sec[len] = '\0';
                    trim(sec);
                    if (streq_ci(sec, "hotkeys")) in_hotkeys = 1;
                }
            }
        }
    }
    if (!in_hotkeys) {
        free(buf);
        return;
    }

    /* Trim backwards over trailing blank or whitespace-only lines so newly
     * appended keys sit immediately after the last entry in [hotkeys]. */
    size_t trim_pos = insert_pos;
    while (trim_pos > 0) {
        size_t ls = trim_pos;
        while (ls > 0 && buf[ls - 1] != '\n') ls--;
        size_t k = ls;
        while (k < trim_pos && (buf[k] == ' ' || buf[k] == '\t' || buf[k] == '\r')) k++;
        if (k == trim_pos) {
            if (ls > 0) { trim_pos = ls - 1; continue; }
            trim_pos = 0;
            break;
        }
        break;
    }
    /* Keep the newline separating the last non-blank line from new entries. */
    if (trim_pos < insert_pos && buf[trim_pos] == '\r') trim_pos++;
    if (trim_pos < insert_pos && buf[trim_pos] == '\n') trim_pos++;

    char tmp_path[1100];
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) {
        free(buf);
        return;
    }

    FILE *out = fopen(tmp_path, "wb");
    if (!out) {
        fprintf(stderr, "[Keybinds] Warning: cannot create temp file for %s\n", path);
        free(buf);
        return;
    }
    int ok = 1;
    if (trim_pos > 0 && fwrite(buf, 1, trim_pos, out) != trim_pos) ok = 0;
    if (ok && trim_pos > 0 && buf[trim_pos - 1] != '\n') {
        if (fputs(eol, out) == EOF) ok = 0;
    }
    for (int i = 0; ok && i < count; i++) {
        if (seen[i] || !s_hotkey_defs[i].key || !s_hotkey_defs[i].key[0]) continue;
        char val[96];
        if (s_hotkey_defs[i].comment && s_hotkey_defs[i].comment[0]) {
            if (fprintf(out, "# %s%s", s_hotkey_defs[i].comment, eol) < 0) { ok = 0; break; }
        }
        format_hotkey_binding(s_hotkey_defs[i].default_sc, s_hotkey_defs[i].default_mods,
                              val, sizeof(val));
        if (fprintf(out, "%s = %s%s", s_hotkey_defs[i].key, val, eol) < 0) { ok = 0; break; }
    }
    if (ok && insert_pos < nread) {
        if (fputs(eol, out) == EOF) ok = 0;
        if (ok && fwrite(buf + insert_pos, 1, nread - insert_pos, out) != (nread - insert_pos)) ok = 0;
    }
    if (ferror(out)) ok = 0;
    if (fclose(out) != 0) ok = 0;
    free(buf);

    if (!ok) {
        remove(tmp_path);
        fprintf(stderr, "[Keybinds] Warning: failed updating [hotkeys] in %s\n", path);
        return;
    }
#ifdef _WIN32
    remove(path);
#endif
    if (rename(tmp_path, path) != 0) {
        remove(tmp_path);
        fprintf(stderr, "[Keybinds] Warning: failed replacing %s\n", path);
        return;
    }
    printf("[Keybinds] Added %d missing key(s) to [hotkeys] in %s\n", missing, path);
}

void keybinds_register_hotkeys(const NesGameHotkeyDef *defs, int count) {
    s_hotkey_count = 0;
    if (!defs || count <= 0) return;
    if (count > NES_MAX_GAME_HOTKEYS) count = NES_MAX_GAME_HOTKEYS;

    uint8_t seen[NES_MAX_GAME_HOTKEYS];
    memset(seen, 0, sizeof(seen));

    for (int i = 0; i < count; i++) {
        s_hotkey_defs[i] = defs[i];
        s_hotkey_bindings[i].scancode = defs[i].default_sc;
        s_hotkey_bindings[i].mods     = defs[i].default_mods;
    }
    s_hotkey_count = count;

    int found_section = 0;
    if (s_ini_path[0]) {
        FILE *f = fopen(s_ini_path, "r");
        if (f) {
            int in_hotkeys = 0;
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                trim(line);
                if (!line[0] || line[0] == '#' || line[0] == ';') continue;
                if (line[0] == '[') {
                    char *end = strchr(line, ']');
                    if (end) *end = '\0';
                    char *sec = line + 1;
                    if (sec[0]) trim(sec);
                    in_hotkeys = streq_ci(sec, "hotkeys");
                    if (in_hotkeys) found_section = 1;
                    continue;
                }
                if (!in_hotkeys) continue;
                char *eq = strchr(line, '=');
                if (!eq) continue;
                *eq = '\0';
                char *key = line, *val = eq + 1;
                trim(key); trim(val);

                for (int i = 0; i < s_hotkey_count; i++) {
                    if (!s_hotkey_defs[i].key || !streq_ci(key, s_hotkey_defs[i].key)) continue;
                    seen[i] = 1;
                    NesHotkeyBinding parsed = { SDL_SCANCODE_UNKNOWN, NES_HK_MOD_NONE };
                    if (!parse_hotkey_binding(val, &parsed)) {
                        fprintf(stderr, "[Keybinds] Warning: invalid hotkey '%s' for '%s'; keeping default\n",
                                val, s_hotkey_defs[i].key);
                    } else if (parsed.scancode != SDL_SCANCODE_UNKNOWN &&
                               is_reserved_hotkey_combo(parsed.scancode, parsed.mods)) {
                        fprintf(stderr, "[Keybinds] Warning: '%s' is reserved by the runner (for '%s'); keeping default\n",
                                val, s_hotkey_defs[i].key);
                    } else {
                        s_hotkey_bindings[i] = parsed;
                    }
                    break;
                }
            }
            fclose(f);
        }

        if (!found_section) {
            append_hotkeys_section(s_ini_path);
        } else {
            append_missing_hotkey_keys(s_ini_path, seen, s_hotkey_count);
        }
    }

    for (int i = 0; i < s_hotkey_count; i++) {
        NesHotkeyBinding b = s_hotkey_bindings[i];
        if (b.scancode == SDL_SCANCODE_UNKNOWN) continue;
        if (b.mods == NES_HK_MOD_NONE) {
            const char *btn = p1_button_name_for_scancode(b.scancode);
            if (btn) {
                fprintf(stderr,
                        "[Keybinds] Warning: hotkey '%s' (%s) conflicts with Player 1 '%s'; hotkey will be ignored\n",
                        s_hotkey_defs[i].key, scancode_to_name(b.scancode), btn);
            }
        }
        for (int j = i + 1; j < s_hotkey_count; j++) {
            NesHotkeyBinding b2 = s_hotkey_bindings[j];
            if (b2.scancode == b.scancode && b2.mods == b.mods) {
                char fmt[96];
                format_hotkey_binding(b.scancode, b.mods, fmt, sizeof(fmt));
                fprintf(stderr,
                        "[Keybinds] Warning: hotkeys '%s' and '%s' share the same binding (%s)\n",
                        s_hotkey_defs[i].key, s_hotkey_defs[j].key, fmt);
            }
        }
    }
}

NesHotkeyBinding keybinds_hotkey_get(int index) {
    NesHotkeyBinding empty = { SDL_SCANCODE_UNKNOWN, NES_HK_MOD_NONE };
    if (index < 0 || index >= s_hotkey_count) return empty;
    return s_hotkey_bindings[index];
}

int keybinds_hotkey_down(int index, const uint8_t *keys, int numkeys, SDL_Keymod sdl_mods) {
    if (!keys || index < 0 || index >= s_hotkey_count) return 0;
    NesHotkeyBinding b = s_hotkey_bindings[index];
    if (b.scancode == SDL_SCANCODE_UNKNOWN || (int)b.scancode >= numkeys) return 0;
    if (b.mods == NES_HK_MOD_NONE && keybinds_is_p1_key(b.scancode)) return 0;
    if (normalize_sdl_mods(sdl_mods) != b.mods) return 0;
    return keys[b.scancode] ? 1 : 0;
}

int keybinds_hotkey_format_by_key(const char *key, char *out, size_t out_len) {
    if (!out || out_len == 0) return 0;
    out[0] = '\0';
    if (!key || !key[0]) return 0;
    for (int i = 0; i < s_hotkey_count; i++) {
        if (s_hotkey_defs[i].key && strcmp(s_hotkey_defs[i].key, key) == 0) {
            NesHotkeyBinding b = s_hotkey_bindings[i];
            if (b.scancode == SDL_SCANCODE_UNKNOWN) return 0;
            if (b.mods == NES_HK_MOD_NONE && keybinds_is_p1_key(b.scancode)) return 0;
            format_hotkey_binding(b.scancode, b.mods, out, out_len);
            return 1;
        }
    }
    return 0;
}
