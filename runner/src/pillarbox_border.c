/*
 * pillarbox_border.c — procedural side borders (pillarbox) implementation.
 *
 * Pure C11, zero SDL2 dependency. See pillarbox_border.h.
 */
#include "pillarbox_border.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    PB_W = PILLARBOX_TEX_W,
    PB_H = PILLARBOX_TEX_H,
    PB_N = PILLARBOX_TEX_W * PILLARBOX_TEX_H,
    PB_BLUR_R = 3
};

static int streq_ci_local(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int parse_all_digits(const char *s, int *out_val) {
    if (!s || !*s || !out_val) return 0;
    long v = 0;
    for (const char *p = s; *p; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
        v = v * 10 + (*p - '0');
        if (v > 100000) return 0;
    }
    *out_val = (int)v;
    return 1;
}

const char *pillarbox_border_name(int style) {
    switch (style) {
    case PILLARBOX_BORDER_OFF:      return "off";
    case PILLARBOX_BORDER_BLUR:     return "blur";
    case PILLARBOX_BORDER_GRADIENT: return "gradient";
    case PILLARBOX_BORDER_BEZEL:    return "bezel";
    default:                        return "off";
    }
}

int pillarbox_border_from_name(const char *val, int *out_style) {
    if (!val || !*val || !out_style) return 0;
    if (streq_ci_local(val, "off") || streq_ci_local(val, "none") ||
        streq_ci_local(val, "black")) {
        *out_style = PILLARBOX_BORDER_OFF;
        return 1;
    }
    if (streq_ci_local(val, "blur") || streq_ci_local(val, "ambient") ||
        streq_ci_local(val, "ambient_blur")) {
        *out_style = PILLARBOX_BORDER_BLUR;
        return 1;
    }
    if (streq_ci_local(val, "gradient") || streq_ci_local(val, "color") ||
        streq_ci_local(val, "color_match") || streq_ci_local(val, "match")) {
        *out_style = PILLARBOX_BORDER_GRADIENT;
        return 1;
    }
    if (streq_ci_local(val, "bezel") || streq_ci_local(val, "crt") ||
        streq_ci_local(val, "frame")) {
        *out_style = PILLARBOX_BORDER_BEZEL;
        return 1;
    }
    int num = -1;
    if (parse_all_digits(val, &num) && num >= 0 && num < PILLARBOX_BORDER_COUNT) {
        *out_style = num;
        return 1;
    }
    return 0;
}

int pillarbox_border_clamp_intensity(int pct) {
    if (pct < 0) return 0;
    if (pct > 100) return 100;
    return pct;
}

static inline uint8_t clamp_u8_f(float v) {
    if (!(v > 0.0f)) return 0;
    if (v >= 255.0f) return 255;
    return (uint8_t)(v + 0.5f);
}

static inline uint32_t pack_argb(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

void pillarbox_compute_game_rect(int out_w, int out_h,
                                 int log_w, int log_h,
                                 int integer_scale,
                                 PillarboxRect *out_rect) {
    if (!out_rect) return;
    if (out_w <= 0 || out_h <= 0 || log_w <= 0 || log_h <= 0) {
        out_rect->x = 0;
        out_rect->y = 0;
        out_rect->w = out_w > 0 ? out_w : 0;
        out_rect->h = out_h > 0 ? out_h : 0;
        return;
    }

    float scale_x = (float)out_w / (float)log_w;
    float scale_y = (float)out_h / (float)log_h;
    float want_aspect = (float)log_w / (float)log_h;
    float real_aspect = (float)out_w / (float)out_h;

    int gw = out_w;
    int gh = out_h;

    if (integer_scale) {
        float scale = (scale_x < scale_y) ? scale_x : scale_y;
        if (scale >= 1.0f) {
            int int_scale = (int)floorf(scale);
            gw = log_w * int_scale;
            gh = log_h * int_scale;
        } else {
            /* Mirror SDL2: when output is smaller than logical size, fall back
             * to aspect-preserving fractional scale. */
            if (fabsf(want_aspect - real_aspect) < 0.0001f) {
                gw = out_w;
                gh = out_h;
            } else if (real_aspect > want_aspect) {
                gh = out_h;
                gw = (int)floorf((float)out_h * want_aspect + 0.5f);
            } else {
                gw = out_w;
                gh = (int)floorf((float)out_w / want_aspect + 0.5f);
            }
        }
    } else {
        if (fabsf(want_aspect - real_aspect) < 0.0001f) {
            gw = out_w;
            gh = out_h;
        } else if (real_aspect > want_aspect) {
            gh = out_h;
            gw = (int)floorf((float)out_h * want_aspect + 0.5f);
        } else {
            gw = out_w;
            gh = (int)floorf((float)out_w / want_aspect + 0.5f);
        }
    }

    if (gw < 1) gw = 1;
    if (gh < 1) gh = 1;
    if (gw > out_w) gw = out_w;
    if (gh > out_h) gh = out_h;

    out_rect->x = (out_w - gw) / 2;
    out_rect->y = (out_h - gh) / 2;
    out_rect->w = gw;
    out_rect->h = gh;
}

void pillarbox_border_reset(PillarboxBorderState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->last_style = PILLARBOX_BORDER_OFF;
    st->last_intensity = -1;
}

/* Cached downsample bounds and reciprocal block areas for (src_w, src_h). */
typedef struct {
    int   src_w;
    int   src_h;
    int   sx0[PB_W];
    int   sx1[PB_W];
    int   sy0[PB_H];
    int   sy1[PB_H];
    float inv_cnt[PB_N];
} DownsampleCache;

static DownsampleCache s_ds_cache;

static void ensure_downsample_cache(int src_w, int src_h) {
    if (s_ds_cache.src_w == src_w && s_ds_cache.src_h == src_h) return;
    s_ds_cache.src_w = src_w;
    s_ds_cache.src_h = src_h;
    for (int tx = 0; tx < PB_W; tx++) {
        int x0 = (int)(((int64_t)tx * src_w) / PB_W);
        int x1 = (int)(((int64_t)(tx + 1) * src_w) / PB_W);
        if (x1 <= x0) x1 = x0 + 1;
        if (x1 > src_w) x1 = src_w;
        s_ds_cache.sx0[tx] = x0;
        s_ds_cache.sx1[tx] = x1;
    }
    for (int ty = 0; ty < PB_H; ty++) {
        int y0 = (int)(((int64_t)ty * src_h) / PB_H);
        int y1 = (int)(((int64_t)(ty + 1) * src_h) / PB_H);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > src_h) y1 = src_h;
        s_ds_cache.sy0[ty] = y0;
        s_ds_cache.sy1[ty] = y1;
        int dy = y1 - y0;
        for (int tx = 0; tx < PB_W; tx++) {
            int dx = s_ds_cache.sx1[tx] - s_ds_cache.sx0[tx];
            int cnt = dy * dx;
            s_ds_cache.inv_cnt[ty * PB_W + tx] = (cnt > 0) ? (1.0f / (float)cnt) : 0.0f;
        }
    }
}

/* Cached vignette gain tables preserving exact (base_gain * v) * h order. */
static int   s_blur_gain_pct = -1;
static float s_blur_gain[PB_N];
static int   s_grad_gain_pct = -1;
static float s_grad_gain[PB_N];

static void ensure_blur_gain(int intensity_pct) {
    if (s_blur_gain_pct == intensity_pct) return;
    s_blur_gain_pct = intensity_pct;
    const float base_gain = ((float)intensity_pct / 100.0f) * 0.90f;
    for (int ty = 0; ty < PB_H; ty++) {
        float ny = ((float)ty + 0.5f) / (float)PB_H;
        float dy = (ny - 0.5f) * 2.0f;
        float v_vig = 1.0f - 0.18f * (dy * dy);
        float bv = base_gain * v_vig;
        for (int tx = 0; tx < PB_W; tx++) {
            float nx = ((float)tx + 0.5f) / (float)PB_W;
            float dx = (nx - 0.5f) * 2.0f;
            float h_vig = 1.0f - 0.30f * (dx * dx);
            s_blur_gain[ty * PB_W + tx] = bv * h_vig;
        }
    }
}

static void ensure_grad_gain(int intensity_pct) {
    if (s_grad_gain_pct == intensity_pct) return;
    s_grad_gain_pct = intensity_pct;
    const float base_gain = ((float)intensity_pct / 100.0f) * 0.85f;
    for (int ty = 0; ty < PB_H; ty++) {
        float ny = ((float)ty + 0.5f) / (float)PB_H;
        float dy = (ny - 0.5f) * 2.0f;
        float v_falloff = 1.0f - 0.42f * (dy * dy);
        float bv = base_gain * v_falloff;
        for (int tx = 0; tx < PB_W; tx++) {
            float nx = ((float)tx + 0.5f) / (float)PB_W;
            float dx = (nx - 0.5f) * 2.0f;
            float h_falloff = 1.0f - 0.45f * (dx * dx);
            s_grad_gain[ty * PB_W + tx] = bv * h_falloff;
        }
    }
}

/* Specialized separable box blur for PB_W x PB_H with radius 3 (7 taps).
 * Splits interior from borders and uses row pointers for vertical SIMD.
 * Strictly preserves exact summation order and / 7.0f rounding. */
static void box_blur_r3_fixed(float *buf, float *tmp) {
    /* Horizontal pass */
    for (int y = 0; y < PB_H; y++) {
        const float *src = buf + y * PB_W;
        float *dst = tmp + y * PB_W;
        for (int x = 0; x < PB_BLUR_R; x++) {
            float sum = 0.0f;
            for (int kx = x - PB_BLUR_R; kx <= x + PB_BLUR_R; kx++) {
                int cx = (kx < 0) ? 0 : kx;
                sum += src[cx];
            }
            dst[x] = sum / 7.0f;
        }
        for (int x = PB_BLUR_R; x < PB_W - PB_BLUR_R; x++) {
            float sum = ((((((src[x - 3] + src[x - 2]) + src[x - 1]) + src[x]) +
                            src[x + 1]) + src[x + 2]) + src[x + 3]);
            dst[x] = sum / 7.0f;
        }
        for (int x = PB_W - PB_BLUR_R; x < PB_W; x++) {
            float sum = 0.0f;
            for (int kx = x - PB_BLUR_R; kx <= x + PB_BLUR_R; kx++) {
                int cx = (kx >= PB_W) ? (PB_W - 1) : kx;
                sum += src[cx];
            }
            dst[x] = sum / 7.0f;
        }
    }
    /* Vertical pass (row-major x innermost for SIMD auto-vectorization) */
    for (int y = 0; y < PB_H; y++) {
        int y0 = y - 3; if (y0 < 0) y0 = 0;
        int y1 = y - 2; if (y1 < 0) y1 = 0;
        int y2 = y - 1; if (y2 < 0) y2 = 0;
        int y3 = y;
        int y4 = y + 1; if (y4 >= PB_H) y4 = PB_H - 1;
        int y5 = y + 2; if (y5 >= PB_H) y5 = PB_H - 1;
        int y6 = y + 3; if (y6 >= PB_H) y6 = PB_H - 1;

        const float *r0 = tmp + y0 * PB_W;
        const float *r1 = tmp + y1 * PB_W;
        const float *r2 = tmp + y2 * PB_W;
        const float *r3 = tmp + y3 * PB_W;
        const float *r4 = tmp + y4 * PB_W;
        const float *r5 = tmp + y5 * PB_W;
        const float *r6 = tmp + y6 * PB_W;
        float *dst = buf + y * PB_W;
        for (int x = 0; x < PB_W; x++) {
            float sum = ((((((r0[x] + r1[x]) + r2[x]) + r3[x]) +
                            r4[x]) + r5[x]) + r6[x]);
            dst[x] = sum / 7.0f;
        }
    }
}

static int render_blur(PillarboxBorderState *st,
                       const uint32_t *src_argb,
                       int src_w, int src_h,
                       int intensity_pct,
                       uint32_t *out_tex_argb) {
    float tmp_r[PB_N], tmp_g[PB_N], tmp_b[PB_N], scratch[PB_N];

    ensure_downsample_cache(src_w, src_h);
    ensure_blur_gain(intensity_pct);

    /* Row-major block-average downsample from src_argb into PB_W x PB_H. */
    for (int ty = 0; ty < PB_H; ty++) {
        uint32_t acc_r[PB_W] = {0};
        uint32_t acc_g[PB_W] = {0};
        uint32_t acc_b[PB_W] = {0};
        const int y0 = s_ds_cache.sy0[ty];
        const int y1 = s_ds_cache.sy1[ty];
        for (int y = y0; y < y1; y++) {
            const uint32_t *row = src_argb + (size_t)y * src_w;
            for (int tx = 0; tx < PB_W; tx++) {
                uint32_t sr = 0, sg = 0, sb = 0;
                const int x0 = s_ds_cache.sx0[tx];
                const int x1 = s_ds_cache.sx1[tx];
                for (int x = x0; x < x1; x++) {
                    uint32_t p = row[x];
                    sr += (p >> 16) & 0xFFu;
                    sg += (p >> 8) & 0xFFu;
                    sb += p & 0xFFu;
                }
                acc_r[tx] += sr;
                acc_g[tx] += sg;
                acc_b[tx] += sb;
            }
        }
        const int row_base = ty * PB_W;
        for (int tx = 0; tx < PB_W; tx++) {
            const int idx = row_base + tx;
            const float inv = s_ds_cache.inv_cnt[idx];
            tmp_r[idx] = (float)acc_r[tx] * inv;
            tmp_g[idx] = (float)acc_g[tx] * inv;
            tmp_b[idx] = (float)acc_b[tx] * inv;
        }
    }

    /* Two separable box-blur passes approximate a smooth Gaussian glow. */
    box_blur_r3_fixed(tmp_r, scratch);
    box_blur_r3_fixed(tmp_r, scratch);
    box_blur_r3_fixed(tmp_g, scratch);
    box_blur_r3_fixed(tmp_g, scratch);
    box_blur_r3_fixed(tmp_b, scratch);
    box_blur_r3_fixed(tmp_b, scratch);

    int changed = !st->initialized;
    if (!st->initialized) {
        /* Direct assignment avoids 0.0f * NaN poisoning on uninitialized state. */
        for (int i = 0; i < PB_N; i++) {
            float r = tmp_r[i], g = tmp_g[i], b = tmp_b[i];
            float gain = s_blur_gain[i];
            st->cur_r[i] = r;
            st->cur_g[i] = g;
            st->cur_b[i] = b;
            out_tex_argb[i] = pack_argb(
                clamp_u8_f(r * gain),
                clamp_u8_f(g * gain),
                clamp_u8_f(b * gain)
            );
        }
        return 1;
    }

    /* Gentle temporal smoothing (EMA) fused with output packing. */
    const float alpha = 0.14f;
    const float inv_alpha = 1.0f - alpha;
    const int stay_zero = (st->last_intensity == 0 && intensity_pct == 0);
    for (int i = 0; i < PB_N; i++) {
        float r = st->cur_r[i] * inv_alpha + tmp_r[i] * alpha;
        float g = st->cur_g[i] * inv_alpha + tmp_g[i] * alpha;
        float b = st->cur_b[i] * inv_alpha + tmp_b[i] * alpha;
        st->cur_r[i] = r;
        st->cur_g[i] = g;
        st->cur_b[i] = b;
        if (!stay_zero) {
            float gain = s_blur_gain[i];
            uint32_t px = pack_argb(
                clamp_u8_f(r * gain),
                clamp_u8_f(g * gain),
                clamp_u8_f(b * gain)
            );
            if (out_tex_argb[i] != px) {
                out_tex_argb[i] = px;
                changed = 1;
            }
        }
    }
    return stay_zero ? 0 : changed;
}

static int render_gradient(PillarboxBorderState *st,
                           const uint32_t *src_argb,
                           int src_w, int src_h,
                           int intensity_pct,
                           uint32_t *out_tex_argb) {
    int edge_w = src_w / 8;
    if (edge_w < 8) edge_w = 8;
    if (edge_w > src_w) edge_w = src_w;

    ensure_grad_gain(intensity_pct);

    uint32_t l_r = 0, l_g = 0, l_b = 0, l_cnt = 0;
    uint32_t r_r = 0, r_g = 0, r_b = 0, r_cnt = 0;
    uint32_t a_r = 0, a_g = 0, a_b = 0, a_cnt = 0;

    const int step_y = (src_h >= 64) ? 4 : 1;
    const int step_x = (src_w >= 64) ? 4 : 1;
    const int right_start = src_w - edge_w;

    if (edge_w < right_start) {
        /* Disjoint left/middle/right zones: branchless inner loops. */
        for (int y = 0; y < src_h; y += step_y) {
            const uint32_t *row = src_argb + (size_t)y * src_w;
            int x = 0;
            for (; x < edge_w; x += step_x) {
                uint32_t p = row[x];
                uint32_t pr = (p >> 16) & 0xFFu;
                uint32_t pg = (p >> 8) & 0xFFu;
                uint32_t pb = p & 0xFFu;
                l_r += pr; l_g += pg; l_b += pb; l_cnt++;
                a_r += pr; a_g += pg; a_b += pb; a_cnt++;
            }
            for (; x < right_start; x += step_x) {
                uint32_t p = row[x];
                a_r += (p >> 16) & 0xFFu;
                a_g += (p >> 8) & 0xFFu;
                a_b += p & 0xFFu;
                a_cnt++;
            }
            for (; x < src_w; x += step_x) {
                uint32_t p = row[x];
                uint32_t pr = (p >> 16) & 0xFFu;
                uint32_t pg = (p >> 8) & 0xFFu;
                uint32_t pb = p & 0xFFu;
                r_r += pr; r_g += pg; r_b += pb; r_cnt++;
                a_r += pr; a_g += pg; a_b += pb; a_cnt++;
            }
        }
    } else {
        /* Narrow source (src_w < 16): left and right edge bands may overlap. */
        for (int y = 0; y < src_h; y += step_y) {
            const uint32_t *row = src_argb + (size_t)y * src_w;
            for (int x = 0; x < src_w; x += step_x) {
                uint32_t p = row[x];
                uint32_t pr = (p >> 16) & 0xFFu;
                uint32_t pg = (p >> 8) & 0xFFu;
                uint32_t pb = p & 0xFFu;
                a_r += pr; a_g += pg; a_b += pb; a_cnt++;
                if (x < edge_w) {
                    l_r += pr; l_g += pg; l_b += pb; l_cnt++;
                }
                if (x >= right_start) {
                    r_r += pr; r_g += pg; r_b += pb; r_cnt++;
                }
            }
        }
    }

    float avg[3] = { 0.0f, 0.0f, 0.0f };
    if (a_cnt > 0) {
        float inv = 1.0f / (float)a_cnt;
        avg[0] = (float)a_r * inv;
        avg[1] = (float)a_g * inv;
        avg[2] = (float)a_b * inv;
    }
    float lr[2][3];
    if (l_cnt > 0) {
        float inv = 1.0f / (float)l_cnt;
        lr[0][0] = (float)l_r * inv;
        lr[0][1] = (float)l_g * inv;
        lr[0][2] = (float)l_b * inv;
    } else {
        lr[0][0] = avg[0]; lr[0][1] = avg[1]; lr[0][2] = avg[2];
    }
    if (r_cnt > 0) {
        float inv = 1.0f / (float)r_cnt;
        lr[1][0] = (float)r_r * inv;
        lr[1][1] = (float)r_g * inv;
        lr[1][2] = (float)r_b * inv;
    } else {
        lr[1][0] = avg[0]; lr[1][1] = avg[1]; lr[1][2] = avg[2];
    }

    const int was_init = st->initialized;
    if (!was_init) {
        /* Direct assignment avoids 0.0f * NaN poisoning on uninitialized state. */
        for (int c = 0; c < 3; c++) {
            st->avg_rgb[c] = avg[c];
            st->edge_lr[0][c] = lr[0][c];
            st->edge_lr[1][c] = lr[1][c];
        }
    } else {
        const float alpha = 0.14f;
        const float inv_alpha = 1.0f - alpha;
        for (int c = 0; c < 3; c++) {
            st->avg_rgb[c] = st->avg_rgb[c] * inv_alpha + avg[c] * alpha;
            st->edge_lr[0][c] = st->edge_lr[0][c] * inv_alpha + lr[0][c] * alpha;
            st->edge_lr[1][c] = st->edge_lr[1][c] * inv_alpha + lr[1][c] * alpha;
        }
    }

    if (was_init && st->last_intensity == 0 && intensity_pct == 0) {
        return 0;
    }

    /* Hoist horizontal color interpolation out of the ty loop. */
    float col_r[PB_W], col_g[PB_W], col_b[PB_W];
    for (int tx = 0; tx < PB_W; tx++) {
        float nx = ((float)tx + 0.5f) / (float)PB_W;
        if (nx < 0.5f) {
            float t = nx * 2.0f;
            col_r[tx] = st->edge_lr[0][0] * (1.0f - t) + st->avg_rgb[0] * t;
            col_g[tx] = st->edge_lr[0][1] * (1.0f - t) + st->avg_rgb[1] * t;
            col_b[tx] = st->edge_lr[0][2] * (1.0f - t) + st->avg_rgb[2] * t;
        } else {
            float t = (nx - 0.5f) * 2.0f;
            col_r[tx] = st->avg_rgb[0] * (1.0f - t) + st->edge_lr[1][0] * t;
            col_g[tx] = st->avg_rgb[1] * (1.0f - t) + st->edge_lr[1][1] * t;
            col_b[tx] = st->avg_rgb[2] * (1.0f - t) + st->edge_lr[1][2] * t;
        }
    }

    int changed = !was_init;
    for (int ty = 0; ty < PB_H; ty++) {
        const int base = ty * PB_W;
        for (int tx = 0; tx < PB_W; tx++) {
            const int idx = base + tx;
            const float gain = s_grad_gain[idx];
            uint32_t px = pack_argb(
                clamp_u8_f(col_r[tx] * gain),
                clamp_u8_f(col_g[tx] * gain),
                clamp_u8_f(col_b[tx] * gain)
            );
            if (!was_init || out_tex_argb[idx] != px) {
                out_tex_argb[idx] = px;
                changed = 1;
            }
        }
    }
    return changed;
}

static void render_bezel(int intensity_pct, uint32_t *out_tex_argb) {
    /* Subtle graphite/charcoal plastic monitor casing gradient.
     * Intensity scales luminance smoothly; 0% yields pure black. */
    const float scale = (float)intensity_pct / 100.0f;
    for (int ty = 0; ty < PB_H; ty++) {
        float ny = ((float)ty + 0.5f) / (float)PB_H;
        float dy = (ny - 0.5f) * 2.0f;
        float v_sheen = 1.0f - 0.35f * (dy * dy);
        /* Tiny alternating sheen band for a brushed/matte casing feel */
        float band = (ty & 1) ? 0.94f : 1.00f;
        for (int tx = 0; tx < PB_W; tx++) {
            float nx = ((float)tx + 0.5f) / (float)PB_W;
            float dx = (nx - 0.5f) * 2.0f;
            float h_sheen = 0.72f + 0.28f * (dx * dx);
            float lum = 52.0f * scale * v_sheen * h_sheen * band;
            /* Slight cool slate tint */
            out_tex_argb[ty * PB_W + tx] = pack_argb(
                clamp_u8_f(lum * 0.92f),
                clamp_u8_f(lum * 0.96f),
                clamp_u8_f(lum * 1.06f)
            );
        }
    }
}

int pillarbox_border_render(PillarboxBorderState *st,
                            const uint32_t *src_argb,
                            int src_w, int src_h,
                            int style, int intensity_pct,
                            uint32_t *out_tex_argb) {
    if (!st || !out_tex_argb) return 0;
    intensity_pct = pillarbox_border_clamp_intensity(intensity_pct);
    if (style <= PILLARBOX_BORDER_OFF || style >= PILLARBOX_BORDER_COUNT) {
        pillarbox_border_reset(st);
        return 0;
    }

    if (st->last_style != style) {
        pillarbox_border_reset(st);
        st->last_style = style;
    }

    if (style == PILLARBOX_BORDER_BEZEL) {
        if (st->initialized && st->last_intensity == intensity_pct) {
            return 0;
        }
        render_bezel(intensity_pct, out_tex_argb);
        st->initialized = 1;
        st->last_intensity = intensity_pct;
        return 1;
    }

    if (!src_argb || src_w <= 0 || src_h <= 0) {
        return 0;
    }

    int changed = 0;
    if (style == PILLARBOX_BORDER_BLUR) {
        changed = render_blur(st, src_argb, src_w, src_h, intensity_pct, out_tex_argb);
    } else if (style == PILLARBOX_BORDER_GRADIENT) {
        changed = render_gradient(st, src_argb, src_w, src_h, intensity_pct, out_tex_argb);
    }

    st->initialized = 1;
    st->last_intensity = intensity_pct;
    return changed;
}
