/*
 * nes_video.c — live-resizable output geometry (see nes_video.h).
 *
 * Owns the requested/pending geometry only. The SDL objects and the pixel
 * buffers live in main_runner.c, which polls nes_video_take_pending() once per
 * frame at the safe point (after present, before the next render).
 */
#include "nes_video.h"
#include "nes_runtime.h"
#include "config.h"
#include "../../common/nes_video_geometry.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static NesAspectMode s_mode = NES_ASPECT_STOCK;
static NesZoomMode   s_zoom = NES_ZOOM_100;
static int s_window_ready = 0;
static int s_pending = 0;
static int s_pending_left = 0, s_pending_right = 0;
static int s_last_out_w = 0, s_last_out_h = 0;

/* The numbers are common/nes_video_geometry.h's, shared with the cycle host
 * (runner/cyc/cyc_video.c); this file keeps only the function-level runner's
 * request/apply state. */
typedef char nes_video_one_width_limit[NES_MAX_RENDER_WIDTH == NES_VIDEO_MAX_WIDTH ? 1 : -1];
typedef char nes_video_one_mode_list[((int)NES_ASPECT_STOCK == (int)NES_VIDEO_STOCK && (int)NES_ASPECT_16_9 == (int)NES_VIDEO_16_9 &&
                                      (int)NES_ASPECT_21_9 == (int)NES_VIDEO_21_9 && (int)NES_ASPECT_32_9 == (int)NES_VIDEO_32_9 &&
                                      (int)NES_ASPECT_FIT == (int)NES_VIDEO_FIT && (int)NES_ASPECT_COUNT == (int)NES_VIDEO_MODE_COUNT)
                                     ? 1 : -1];

static int clamp_even_width(int w) { return nes_video_geometry_clamp_width(w); }

int nes_video_visible_height(void) {
    if (s_mode == NES_ASPECT_STOCK || s_zoom == NES_ZOOM_100) return 240;
    if (s_zoom == NES_ZOOM_115) return 208;
    if (s_zoom == NES_ZOOM_125) return 192;
    return 240;
}

int nes_video_width_for_aspect(double aspect) {
    if (!(aspect > 0.0) || !isfinite(aspect)) return 256;
    if (aspect > 32.0) aspect = 32.0;
    if (g_nes_config.crt_aspect) {
        /* CRT 4:3 pixel aspect: 256 native columns fill 4:3, so wider
         * target aspects need proportionally fewer columns (16:9 -> 342, 21:9 -> 448). */
        int w = 2 * (int)floor((256.0 * aspect / (4.0 / 3.0)) / 2.0 + 0.5);
        return clamp_even_width(w);
    }
    int vis_h = nes_video_visible_height();
    int w = 2 * (int)floor(((double)vis_h * aspect) / 2.0 + 0.5);
    return clamp_even_width(w);
}

int nes_video_width_for(NesAspectMode mode, int out_w, int out_h) {
    if (mode == NES_ASPECT_STOCK) return 256;
    double aspect;
    double min_aspect = g_nes_config.crt_aspect ? (4.0 / 3.0) : NES_STOCK_ASPECT;
    switch (mode) {
    case NES_ASPECT_16_9: aspect = 16.0 / 9.0; break;
    case NES_ASPECT_21_9: aspect = 21.0 / 9.0; break;
    case NES_ASPECT_32_9: aspect = 32.0 / 9.0; break;
    case NES_ASPECT_FIT:
        if (out_w > 0 && out_h > 0) {
            aspect = (double)out_w / (double)out_h;
            if (aspect < min_aspect) aspect = min_aspect;
            if (aspect > 32.0 / 9.0) aspect = 32.0 / 9.0;
        } else {
            aspect = min_aspect;
        }
        break;
    default:
        return 256;
    }
    return nes_video_width_for_aspect(aspect);
}

const char *nes_video_aspect_name(NesAspectMode mode) { return nes_video_geometry_name((int)mode); }

int nes_video_aspect_from_name(const char *name, NesAspectMode *out) {
    int mode;
    if (!out || !nes_video_geometry_parse(name, &mode)) return 0;
    *out = (NesAspectMode)mode;
    return 1;
}

void nes_video_request_margins(int left, int right) {
    const int max_total = NES_MAX_RENDER_WIDTH - 256;
    if (left < 0) left = 0;
    if (right < 0) right = 0;
    if (left > max_total) left = max_total;
    if (right > max_total) right = max_total;
    if (left + right > max_total) {
        /* Shrink the larger margin first; keep the request satisfiable. */
        int over = left + right - max_total;
        if (left >= right) { left -= over; if (left < 0) { right += left; left = 0; } }
        else               { right -= over; if (right < 0) { left += right; right = 0; } }
    }
    if (!s_window_ready) {
        /* Pre-window: apply now, exactly as the old game_on_init() assignments
         * did, so the first SDL texture is created at the right size. */
        nes_video_commit(left, right);
        s_pending = 0;
        return;
    }
    if (left == g_widescreen_left && right == g_widescreen_right) {
        s_pending = 0;
        return;
    }
    s_pending = 1;
    s_pending_left = left;
    s_pending_right = right;
}

void nes_video_request_width(int width) {
    int w = clamp_even_width(width);
    int m = (w - 256) / 2;
    nes_video_request_margins(m, m);
}

void nes_video_set_aspect_mode(NesAspectMode mode) {
    if (mode < 0 || mode >= NES_ASPECT_COUNT) return;
    s_mode = mode;
    nes_video_request_width(nes_video_width_for(mode, s_last_out_w, s_last_out_h));
}

NesAspectMode nes_video_aspect_mode(void) { return s_mode; }

void nes_video_set_zoom_mode(NesZoomMode zoom) {
    if (zoom < 0 || zoom >= NES_ZOOM_COUNT) return;
    s_zoom = zoom;
    nes_video_request_width(nes_video_width_for(s_mode, s_last_out_w, s_last_out_h));
}

NesZoomMode nes_video_zoom_mode(void) { return s_zoom; }

void nes_video_on_window_resized(int out_w, int out_h) {
    s_last_out_w = out_w;
    s_last_out_h = out_h;
    if (s_mode == NES_ASPECT_FIT)
        nes_video_request_width(nes_video_width_for(s_mode, out_w, out_h));
}

int nes_video_take_pending(int *left, int *right) {
    if (!s_pending) return 0;
    if (left) *left = s_pending_left;
    if (right) *right = s_pending_right;
    s_pending = 0;
    return 1;
}

void nes_video_commit(int left, int right) {
    g_widescreen_left  = left;
    g_widescreen_right = right;
    g_render_width     = 256 + left + right;
}

void nes_video_mark_window_ready(void) { s_window_ready = 1; }
int  nes_video_window_ready(void)      { return s_window_ready; }
