/*
 * overlay_menu.h — lightweight SDL2 in-game pause/settings overlay.
 *
 * Uses a single declarative NesOverlayOption table for engine options plus an
 * optional game_get_overlay_options() table supplied by extras.c. Renders
 * directly in renderer output pixels using the runner's built-in 8x8 bitmap
 * font (no external dependencies).
 *
 * Desktop only: compiles as a no-op stub on Android and headless builds.
 */
#pragma once

#include <stddef.h>
#include <SDL.h>

typedef enum {
    NES_OVERLAY_TAB_MAIN = 0,
    NES_OVERLAY_TAB_VIDEO,
    NES_OVERLAY_TAB_AUDIO,
    NES_OVERLAY_TAB_CONTROLS,
    NES_OVERLAY_TAB_GAME,
    NES_OVERLAY_TAB_COUNT
} NesOverlayTab;

typedef enum {
    NES_OPT_BOOL = 0,
    NES_OPT_ENUM,
    NES_OPT_INT
} NesOverlayOptType;

enum {
    NES_OPT_FLAG_NONE    = 0,
    NES_OPT_FLAG_RESTART = 1 << 0, /* shows [Restart] badge & footer note */
    NES_OPT_FLAG_HIDE    = 1 << 1, /* conditionally skipped */
    NES_OPT_FLAG_SUB     = 1 << 2, /* visually indented sub-option with tree connector */
};

typedef struct NesOverlayOption {
    const char        *key;          /* short identifier */
    NesOverlayTab      tab;
    const char        *label;        /* English display label */
    const char        *help;         /* concise 1-line description */
    NesOverlayOptType  type;
    size_t             field_offset; /* offsetof(NesConfig, ...) */
    int                min_val;
    int                max_val;
    int                step;
    const char *const *choices;      /* NES_OPT_ENUM labels (max_val - min_val + 1) */
    const int         *values;       /* optional non-contiguous enum values (same len as choices) */
    const char        *suffix;       /* optional unit suffix ("%", "f", "x") */
    int                flags;        /* NES_OPT_FLAG_* */
    void             (*on_apply)(int new_val);   /* live apply callback (may be NULL) */
    int              (*is_enabled)(void);        /* optional dim/disable gate */
    const char        *disabled_reason;          /* optional reason shown when is_enabled() == 0 */
} NesOverlayOption;

typedef enum {
    OVERLAY_RESULT_RESUME = 0,
    OVERLAY_RESULT_QUIT
} OverlayResult;

typedef struct {
    SDL_Window   *window;
    SDL_Renderer *renderer;
    void        (*present_background)(void);
    void        (*on_event_passthrough)(const SDL_Event *ev);
} OverlayContext;

/* Reset session-scoped restart-dirty tracking (for in-process session relaunches). */
void overlay_menu_reset_session(void);

/* Enter the modal overlay loop. Returns OVERLAY_RESULT_QUIT if the user
 * confirmed Quit or closed the window, otherwise OVERLAY_RESULT_RESUME. */
OverlayResult overlay_menu_run(const OverlayContext *ctx);
