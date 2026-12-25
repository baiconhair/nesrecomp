/*
 * pillarbox_border.h — procedural side borders (pillarbox) for any aspect mode.
 *
 * Pure C11 with zero SDL2 dependency so it builds cleanly into both SDL and
 * headless runners and can be unit-tested standalone.
 *
 * Styles:
 *   PILLARBOX_BORDER_OFF      (0) — pure black bars (default; zero overhead)
 *   PILLARBOX_BORDER_BLUR     (1) — Ambient Blur: downsampled, 2-pass blurred,
 *                                   temporally smoothed live frame
 *   PILLARBOX_BORDER_GRADIENT (2) — Color Match: smooth gradient/vignette from
 *                                   left/right edge & scene average colors
 *   PILLARBOX_BORDER_BEZEL    (3) — CRT Bezel: procedural dark graphite/brushed
 *                                   side background (crisp bevel/shadow lines
 *                                   are drawn at output resolution by the host)
 */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PILLARBOX_TEX_W 64
#define PILLARBOX_TEX_H 36

typedef enum {
    PILLARBOX_BORDER_OFF = 0,
    PILLARBOX_BORDER_BLUR = 1,
    PILLARBOX_BORDER_GRADIENT = 2,
    PILLARBOX_BORDER_BEZEL = 3,
    PILLARBOX_BORDER_COUNT
} PillarboxBorderStyle;

typedef struct {
    int x, y, w, h;
} PillarboxRect;

typedef struct {
    float cur_r[PILLARBOX_TEX_W * PILLARBOX_TEX_H];
    float cur_g[PILLARBOX_TEX_W * PILLARBOX_TEX_H];
    float cur_b[PILLARBOX_TEX_W * PILLARBOX_TEX_H];
    float edge_lr[2][3];   /* EMA-smoothed left/right border RGB (0..255) */
    float avg_rgb[3];      /* EMA-smoothed frame average RGB (0..255) */
    int   initialized;
    int   last_style;
    int   last_intensity;
} PillarboxBorderState;

const char *pillarbox_border_name(int style);
int         pillarbox_border_from_name(const char *val, int *out_style);
int         pillarbox_border_clamp_intensity(int pct);

/* Compute the exact destination rectangle of the game frame inside an
 * (out_w x out_h) drawable, mirroring SDL_RenderSetLogicalSize + IntegerScale. */
void pillarbox_compute_game_rect(int out_w, int out_h,
                                 int log_w, int log_h,
                                 int integer_scale,
                                 PillarboxRect *out_rect);

void pillarbox_border_reset(PillarboxBorderState *st);

/* Generate/update a PILLARBOX_TEX_W x PILLARBOX_TEX_H ARGB8888 texture buffer.
 * Returns 1 if out_tex_argb was updated and should be uploaded to SDL_Texture,
 * or 0 if unchanged (e.g. static bezel with unchanged intensity). */
int pillarbox_border_render(PillarboxBorderState *st,
                            const uint32_t *src_argb,
                            int src_w, int src_h,
                            int style, int intensity_pct,
                            uint32_t *out_tex_argb);

#ifdef __cplusplus
}
#endif
