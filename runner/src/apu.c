/*
 * apu.c — NES APU emulation (NTSC)
 *
 * Channels: pulse1, pulse2, triangle, noise, DMC (output-level only).
 * Frame counter: 4-step mode, ticking quarter/half-frame clocks at
 * approximately 240 Hz by distributing 4 ticks across each audio frame.
 *
 * Audio synthesis uses a fractional timer accumulator: each sample
 * advances the timer by (CPU_FREQ / SAMPLE_RATE) ~= 40.58 CPU cycles.
 * Pulse timers clock every 2 CPU cycles; triangle every 1 CPU cycle.
 */
#include "apu.h"
#include "apu_shadow.h"
#include "recomp_audio_debug.h"
#include <math.h>
#include <string.h>
#include <stdbool.h>

#define CPU_FREQ        1789773.0f
#define SAMPLE_RATE     44100

/* ---- Look-up tables ---- */

static const uint8_t LENGTH_TABLE[32] = {
    10,254, 20,  2, 40,  4, 80,  6,160,  8, 60, 10, 14, 12, 26, 14,
    12, 16, 24, 18, 48, 20, 96, 22,192, 24, 72, 26, 16, 28, 32, 30
};

static const uint8_t DUTY_TABLE[4][8] = {
    {0,1,0,0,0,0,0,0},   /* 12.5% */
    {0,1,1,0,0,0,0,0},   /* 25%   */
    {0,1,1,1,1,0,0,0},   /* 50%   */
    {1,0,0,1,1,1,1,1},   /* 75%   */
};

static const uint8_t TRI_TABLE[32] = {
    15,14,13,12,11,10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0,
     0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15
};

/* NTSC noise timer periods in CPU cycles */
static const uint16_t NOISE_PERIOD[16] = {
    4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068
};

/* NTSC DMC period table — CPU cycles per output-bit clock */
static const uint16_t DMC_RATE[16] = {
    428, 380, 340, 320, 286, 254, 226, 214,
    190, 160, 142, 128, 106,  84,  72,  54
};

/* ---- Channel state ---- */

typedef struct {
    uint8_t  duty;
    bool     halt;        /* length-counter halt + envelope loop */
    bool     const_vol;
    uint8_t  vol;         /* 4-bit: volume (const_vol=1) or envelope period */

    bool     sweep_en;
    uint8_t  sweep_period;
    bool     sweep_neg;
    uint8_t  sweep_shift;
    bool     sweep_reload;
    uint8_t  sweep_div;
    bool     sweep_mute;

    uint16_t timer;       /* 11-bit period register */
    int32_t  timer_acc;   /* exact integer CPU-cycle accumulator */
    int32_t  timer_period;
    uint8_t  seq;         /* duty sequencer pos 0-7 */

    uint8_t  env_div;
    uint8_t  env_vol;     /* decay level 0-15 */
    bool     env_start;

    uint8_t  length;
    bool     enabled;
    int      which;       /* 1 or 2, affects sweep negation */
} Pulse;

typedef struct {
    bool     halt;        /* also linear-counter control flag */
    uint8_t  linear_load;
    uint8_t  linear;
    bool     linear_reload;

    uint16_t timer;       /* 11-bit */
    int32_t  timer_acc;
    int32_t  timer_period;
    uint8_t  seq;         /* 0-31 */

    uint8_t  length;
    bool     enabled;
} Triangle;

typedef struct {
    bool     halt;
    bool     const_vol;
    uint8_t  vol;
    bool     mode;
    uint8_t  period_idx;
    int32_t  timer_acc;
    int32_t  timer_period;
    uint16_t lfsr;        /* 15-bit, initialised to 1 */

    uint8_t  env_div;
    uint8_t  env_vol;
    bool     env_start;

    uint8_t  length;
    bool     enabled;
} Noise;

/* DMC: DPCM sample playback ($4010/$4012/$4013) + direct load ($4011). */
typedef struct {
    /* Config (from $4010/$4012/$4013) */
    bool     loop;
    bool     irq_en;
    bool     irq_flag;     /* DMC interrupt flag; set on sample-end if irq_en (NESdev $4015 bit 7) */
    uint8_t  rate_idx;
    uint16_t start_addr;   /* $4012: $C000 + (val<<6)  */
    uint16_t start_len;    /* $4013: (val<<4) + 1      */

    /* Memory reader / sample fetch */
    uint16_t cur_addr;
    uint16_t bytes_left;
    uint8_t  sample_buf;
    bool     buf_empty;

    /* Output unit */
    uint8_t  shift;        /* 8-bit shift register   */
    uint8_t  bits_left;    /* bits remaining in cycle */
    bool     silence;
    uint8_t  output;       /* 7-bit DAC level, 0-127  */
    int32_t  timer_acc;    /* exact integer CPU-cycle accumulator */
    int32_t  timer_period;
    bool     enabled;      /* $4015 bit 4             */
} DMC;

static Pulse    s_p1, s_p2;
static Triangle s_tri;
static Noise    s_noise;
static DMC      s_dmc;

/* DMC DMA cycle-steal accumulator: each sample-byte fetch halts the CPU ~4
 * cycles while the APU's DMA unit reads from CPU memory. Accumulated here and
 * drained by apu_take_dmc_stall() into the CPU frame budget. */
static int s_dmc_stall = 0;
int apu_take_dmc_stall(void) { int s = s_dmc_stall; s_dmc_stall = 0; return s; }

static bool s_fc_mode;    /* 0=4-step  1=5-step */
static bool s_fc_irq_inh;
static bool s_fc_irq_flag; /* frame-counter interrupt flag ($4015 bit 6); set
                            * each 4-step sequence unless inhibited, cleared by
                            * a $4015 read or by setting the inhibit bit. */
static int  s_fc_cycle_acc; /* CPU-cycle accumulator for the cycle-driven frame
                             * sequencer (apu_clock_cycles); NMI-independent. */
static int  s_fc_next_event;
static int32_t s_apu_pending = 0;
static int32_t s_apu_next_cpu_event = 0;
static void update_fc_next_event(void);
static void apu_recompute_next_cpu_event(void);
static void apu_flush(void);

/* Precomputed IEEE-754 APU mixer LUTs */
static float s_pulse_lut[31];
static float s_tnd_lut[16][16][128];
static bool  s_luts_inited = false;

static void init_mixer_luts(void) {
    s_pulse_lut[0] = 0.0f;
    for (int psum = 1; psum <= 30; psum++) {
        s_pulse_lut[psum] = 95.88f / (8128.0f / (float)psum + 100.0f);
    }
    for (int tri = 0; tri < 16; tri++) {
        for (int nse = 0; nse < 16; nse++) {
            for (int dmc = 0; dmc < 128; dmc++) {
                float tnd_acc = (float)tri / 8227.0f + (float)nse / 12241.0f + (float)dmc / 22638.0f;
                s_tnd_lut[tri][nse][dmc] = (tnd_acc != 0.0f) ? (159.79f / (1.0f / tnd_acc + 100.0f)) : 0.0f;
            }
        }
    }
}

/* Sample-accurate engine (Option B): output ring + per-sample integration state.
 * Declared here (before apu_init) — defined/used by the engine below. */
#define APU_RING_SIZE 8192               /* power of two; ~185 ms at 44.1 kHz */
#define CYC_PER_SAMPLE ((float)CPU_FREQ / (float)SAMPLE_RATE)
static int16_t s_ring[APU_RING_SIZE];
static int16_t s_ring_l[APU_RING_SIZE];
static int16_t s_ring_r[APU_RING_SIZE];
static int     s_ring_head;              /* write index */
static int     s_ring_tail;              /* read index  */
static float   s_out_acc;                /* fractional CPU cycles toward next sample */
static float   s_mix_acc;                /* running sum of the mix over this window  */
static float   s_mix_acc_l;              /* stereo left mix sum */
static float   s_mix_acc_r;              /* stereo right mix sum */
static int     s_mix_n;
static ApuChannelLevels s_lv_last;
static int     s_shadow_cached = -1;

/* Host-only per-channel stereo panning state (excluded from co-sim state blob). */
static float   s_pan[5]        = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
static float   s_pan_gain_l[5] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
static float   s_pan_gain_r[5] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
static bool    s_pan_active    = false;

/* ---- T0 per-channel debug taps (recomp_audio_debug five-tap model) ----
 * Side rings written in lockstep with s_ring at the same head slot, drained by
 * apu_generate into per-frame staging buffers that main_runner pushes as the
 * t0_* taps. Each entry is the sample-window average of the channel's raw DAC
 * input (the same per-cycle levels the canon mixer consumed), linearly rescaled
 * to int16 so per-channel waveform shape survives in the dumped WAVs:
 * pulse/triangle/noise 0..15 -> x2184, dmc 0..127 -> x258. Env-gated on
 * RECOMP_AUDIO_DEBUG via recomp_audio_debug_enabled(): zero extra work per
 * cycle when capture is off. */
#define APU_T0_CHANNELS  5
#define APU_T0_FRAME_MAX 1024
static int     s_t0_cached = -1;      /* -1 unqueried; 0 off; 1 capturing */
static float   s_t0_acc[APU_T0_CHANNELS];
static int16_t s_t0_ring[APU_T0_CHANNELS][APU_RING_SIZE];
static int16_t s_t0_frame[APU_T0_CHANNELS][APU_T0_FRAME_MAX];
static int     s_timer_periods_ready;

/* Authentic NES hardware RC filter chain:
 *   90 Hz 1st-order HPF:  a1 = exp(-2*pi*90/44100)       ~= 0.9872584f
 *   440 Hz 1st-order HPF: a2 = exp(-2*pi*440/44100)      ~= 0.9392334f
 *   14 kHz 1st-order LPF: b  = 1 - exp(-2*pi*14000/44100) ~= 0.8639324f */
static const float s_hpf_a1 = 0.9872584f;
static const float s_hpf_a2 = 0.9392334f;
static const float s_lpf_b  = 0.8639324f;
static float s_hpf_x1 = 0.0f;
static float s_hpf_y1 = 0.0f;
static float s_hpf_y2 = 0.0f;
static float s_lpf_y  = 0.0f;
static float s_hpf_x1_l = 0.0f, s_hpf_y1_l = 0.0f, s_hpf_y2_l = 0.0f, s_lpf_y_l = 0.0f;
static float s_hpf_x1_r = 0.0f, s_hpf_y1_r = 0.0f, s_hpf_y2_r = 0.0f, s_lpf_y_r = 0.0f;

static bool s_output_active = false;
void apu_set_output_active(bool active) {
    if (active == s_output_active) return;
    apu_flush();
    if (active && !s_output_active) {
        s_out_acc = 0.0f;
        s_mix_acc = s_mix_acc_l = s_mix_acc_r = 0.0f;
        s_mix_n = 0;
        s_hpf_x1 = s_hpf_y1 = s_hpf_y2 = s_lpf_y = 0.0f;
        s_hpf_x1_l = s_hpf_y1_l = s_hpf_y2_l = s_lpf_y_l = 0.0f;
        s_hpf_x1_r = s_hpf_y1_r = s_hpf_y2_r = s_lpf_y_r = 0.0f;
    }
    s_output_active = active;
    apu_recompute_next_cpu_event();
}

static bool s_fast_apu = false;
static int  s_fast_cycles = 0;
void apu_set_fast_mode(bool fast) {
    if (fast == s_fast_apu) return;
    apu_flush();
    s_fast_apu = fast;
}
bool apu_get_fast_mode(void) {
    return s_fast_apu;
}

/* Phase 0 diagnostics: apu_generate starvation counters */
static uint64_t s_apu_starve_events  = 0;
static uint64_t s_apu_starve_samples = 0;
uint64_t apu_get_starve_events(void)  { return s_apu_starve_events; }
uint64_t apu_get_starve_samples(void) { return s_apu_starve_samples; }

static inline void update_pulse_sweep_mute(Pulse *p) {
    uint16_t tgt = p->timer;
    if (!p->sweep_neg) tgt += (p->timer >> p->sweep_shift);
    p->sweep_mute = (p->timer < 8 || tgt > 0x7FF);
}

static void refresh_pulse_period(Pulse *p) {
    p->timer_period = (int32_t)((p->timer + 1) * 2);
    update_pulse_sweep_mute(p);
}

static void refresh_triangle_period(void) {
    s_tri.timer_period = (int32_t)(s_tri.timer + 1);
}

static void refresh_noise_period(void) {
    s_noise.timer_period = (int32_t)NOISE_PERIOD[s_noise.period_idx];
}

static void refresh_dmc_period(void) {
    s_dmc.timer_period = (int32_t)DMC_RATE[s_dmc.rate_idx];
}

static void refresh_timer_periods(void) {
    refresh_pulse_period(&s_p1);
    refresh_pulse_period(&s_p2);
    refresh_triangle_period();
    refresh_noise_period();
    refresh_dmc_period();
}

/* ---- Envelope ---- */
static void tick_envelope(uint8_t *div, uint8_t *vol, bool *start,
                           bool loop, uint8_t period) {
    if (*start) {
        *start = false;
        *vol   = 15;
        *div   = period;
    } else {
        if (*div > 0) {
            (*div)--;
        } else {
            *div = period;
            if (*vol > 0)    (*vol)--;
            else if (loop)    *vol = 15;
        }
    }
}

/* ---- Quarter-frame: envelopes + triangle linear counter ---- */
static void quarter_frame(void) {
    tick_envelope(&s_p1.env_div,    &s_p1.env_vol,    &s_p1.env_start,    s_p1.halt,    s_p1.vol);
    tick_envelope(&s_p2.env_div,    &s_p2.env_vol,    &s_p2.env_start,    s_p2.halt,    s_p2.vol);
    tick_envelope(&s_noise.env_div, &s_noise.env_vol, &s_noise.env_start, s_noise.halt, s_noise.vol);

    if (s_tri.linear_reload) {
        s_tri.linear = s_tri.linear_load;
    } else if (s_tri.linear > 0) {
        s_tri.linear--;
    }
    if (!s_tri.halt) s_tri.linear_reload = false;
}

/* ---- Half-frame: length counters + sweep ---- */
static void tick_sweep(Pulse *p) {
    /* Compute sweep target */
    uint16_t shift = p->timer >> p->sweep_shift;
    uint16_t tgt;
    if (p->sweep_neg) {
        tgt = p->timer - shift;
        if (p->which == 1) tgt--;  /* pulse 1 uses 1's complement */
    } else {
        tgt = p->timer + shift;
    }

    /* Apply if conditions met */
    if (p->sweep_div == 0 && p->sweep_en && p->sweep_shift > 0
            && tgt <= 0x7FF && p->timer >= 8) {
        p->timer = tgt;
        refresh_pulse_period(p);
    }

    if (p->sweep_div == 0 || p->sweep_reload) {
        p->sweep_div    = p->sweep_period;
        p->sweep_reload = false;
    } else {
        p->sweep_div--;
    }
}

static void half_frame(void) {
    if (!s_p1.halt    && s_p1.length    > 0) s_p1.length--;
    if (!s_p2.halt    && s_p2.length    > 0) s_p2.length--;
    if (!s_tri.halt   && s_tri.length   > 0) s_tri.length--;
    if (!s_noise.halt && s_noise.length > 0) s_noise.length--;
    tick_sweep(&s_p1);
    tick_sweep(&s_p2);
}

/* ---- Noise LFSR ---- */
static void clock_noise(void) {
    uint16_t fb = ((s_noise.lfsr >> 0) ^ (s_noise.lfsr >> (s_noise.mode ? 6 : 1))) & 1;
    s_noise.lfsr = (s_noise.lfsr >> 1) | (uint16_t)(fb << 14);
}

/* ---- DMC DPCM sample playback ---- */

/* Side-effect-free PRG/SRAM read (implemented in runtime.c). */
extern uint8_t apu_dmc_read(uint16_t addr);

/* Fetch the next sample byte from memory into the sample buffer. */
static void dmc_refill(void) {
    if (!s_dmc.buf_empty || s_dmc.bytes_left == 0) return;
    s_dmc.sample_buf = apu_dmc_read(s_dmc.cur_addr);
    s_dmc.buf_empty  = false;
    s_dmc_stall += 4;   /* DMC DMA halts the CPU ~4 cycles for the sample fetch */
    /* Address wraps from $FFFF back to $8000. */
    s_dmc.cur_addr   = (uint16_t)((s_dmc.cur_addr + 1) | 0x8000);
    if (--s_dmc.bytes_left == 0) {
        if (s_dmc.loop) {
            s_dmc.cur_addr   = s_dmc.start_addr;
            s_dmc.bytes_left = s_dmc.start_len;
        } else if (s_dmc.irq_en) {
            /* Sample finished, no loop: assert the DMC interrupt flag (NESdev
             * "APU DMC"). Observable via $4015 bit 7 — polling games work now.
             * NOTE: actual IRQ-VECTOR delivery is not yet wired — the static
             * recomp has no general pending-IRQ path (only the MMC3 scanline
             * IRQ is delivered, via the renderer). Vector-driven DMC IRQ needs
             * the pending-IRQ delivery hook (separate, deferred). */
            s_dmc.irq_flag = true;
        }
    }
}

/* Clock the DMC output unit once (one bit). */
static void dmc_clock(void) {
    if (s_dmc.bits_left == 0) {
        s_dmc.bits_left = 8;
        if (s_dmc.buf_empty) {
            s_dmc.silence = true;
        } else {
            s_dmc.silence   = false;
            s_dmc.shift     = s_dmc.sample_buf;
            s_dmc.buf_empty = true;
            dmc_refill();
        }
    }
    if (!s_dmc.silence) {
        if (s_dmc.shift & 1) { if (s_dmc.output <= 125) s_dmc.output += 2; }
        else                 { if (s_dmc.output >=   2) s_dmc.output -= 2; }
    }
    s_dmc.shift >>= 1;
    s_dmc.bits_left--;
}

/* ---- Channel outputs (0-15 each) ---- */
static uint8_t pulse_out(const Pulse *p) {
    if (!p->enabled || p->length == 0 || p->sweep_mute) return 0;
    if (!DUTY_TABLE[p->duty][p->seq]) return 0;
    return p->const_vol ? p->vol : p->env_vol;
}

static uint8_t triangle_out(const Triangle *t) {
    return TRI_TABLE[t->seq];
}

static uint8_t noise_out(const Noise *n) {
    if (!n->enabled || n->length == 0 || (n->lfsr & 1)) return 0;
    return n->const_vol ? n->vol : n->env_vol;
}

/* ---- NES mixer (linear approximation) ----
 * This is the CANON, authoritative mixer. It also captures the per-channel
 * levels it used into *lv (when non-NULL) so the verified-enhancement audio
 * shadow (apu_shadow.c) can re-render the SAME state in float through the
 * hardware's nonlinear DAC curve and diff itself against this stream. The
 * canon int16 returned here is unchanged and remains the verify oracle. */
static float mix_sample_f(ApuChannelLevels *lv) {
    uint8_t l_p1  = pulse_out(&s_p1);
    uint8_t l_p2  = pulse_out(&s_p2);
    uint8_t l_tri = triangle_out(&s_tri);
    uint8_t l_nse = noise_out(&s_noise);
    uint8_t l_dmc = s_dmc.output;
    if (lv) {
        lv->pulse1   = l_p1;
        lv->pulse2   = l_p2;
        lv->triangle = l_tri;
        lv->noise    = l_nse;
        lv->dmc      = l_dmc;
    }

    float pulse = s_pulse_lut[l_p1 + l_p2];
    float tnd   = s_tnd_lut[l_tri][l_nse][l_dmc];

    /* (pulse+tnd) spans ~[0,1] with the all-channels-max ceiling at ~1.0, so map
     * full-scale 1:1 to int16 — no extra gain (the prior linear path's 2x is what
     * made it run hot and clip). Returned pre-clamp so the oversampler can average. */
    return (pulse + tnd) * 32767.0f;
}

static float mix_stereo_sample_f(ApuChannelLevels *lv, float *out_l, float *out_r) {
    uint8_t l_p1  = pulse_out(&s_p1);
    uint8_t l_p2  = pulse_out(&s_p2);
    uint8_t l_tri = triangle_out(&s_tri);
    uint8_t l_nse = noise_out(&s_noise);
    uint8_t l_dmc = s_dmc.output;
    if (lv) {
        lv->pulse1   = l_p1;
        lv->pulse2   = l_p2;
        lv->triangle = l_tri;
        lv->noise    = l_nse;
        lv->dmc      = l_dmc;
    }

    float pulse = s_pulse_lut[l_p1 + l_p2];
    float tnd   = s_tnd_lut[l_tri][l_nse][l_dmc];
    float c0 = 0.0f, c1 = 0.0f, c2 = 0.0f, c3 = 0.0f, c4 = 0.0f;

    if (l_p1 + l_p2 > 0) {
        if (l_p2 == 0) {
            c0 = pulse;
        } else if (l_p1 == 0) {
            c1 = pulse;
        } else {
            float w1 = s_pulse_lut[l_p1];
            float w2 = s_pulse_lut[l_p2];
            float inv = pulse / (w1 + w2);
            c0 = w1 * inv;
            c1 = w2 * inv;
        }
    }

    if (l_tri != 0 || l_nse != 0 || l_dmc != 0) {
        float wt = s_tnd_lut[l_tri][0][0];
        float wn = s_tnd_lut[0][l_nse][0];
        float wd = s_tnd_lut[0][0][l_dmc];
        float wsum = wt + wn + wd;
        if (wsum > 0.0f) {
            float inv = tnd / wsum;
            c2 = wt * inv;
            c3 = wn * inv;
            c4 = wd * inv;
        }
    }

    float l = c0 * s_pan_gain_l[0] + c1 * s_pan_gain_l[1] + c2 * s_pan_gain_l[2]
            + c3 * s_pan_gain_l[3] + c4 * s_pan_gain_l[4];
    float r = c0 * s_pan_gain_r[0] + c1 * s_pan_gain_r[1] + c2 * s_pan_gain_r[2]
            + c3 * s_pan_gain_r[3] + c4 * s_pan_gain_r[4];
    *out_l = l * 32767.0f;
    *out_r = r * 32767.0f;
    return (pulse + tnd) * 32767.0f;
}

static int16_t mix_sample(ApuChannelLevels *lv) {
    float out = mix_sample_f(lv);
    if (out >  32767.0f) out =  32767.0f;
    if (out < -32767.0f) out = -32767.0f;
    return (int16_t)out;
}

/* ---- Public API ---- */

void apu_init(void) {
    memset(&s_p1,    0, sizeof(s_p1));
    memset(&s_p2,    0, sizeof(s_p2));
    memset(&s_tri,   0, sizeof(s_tri));
    memset(&s_noise, 0, sizeof(s_noise));
    memset(&s_dmc,   0, sizeof(s_dmc));
    s_p1.which     = 1;
    s_p2.which     = 2;
    s_noise.lfsr   = 1;  /* LFSR must not be all zeros */
    s_dmc.buf_empty = true;
    s_dmc.silence   = true;
    s_fc_mode    = false;
    s_fc_irq_inh = false;
    s_fc_irq_flag = false;
    s_fc_cycle_acc = 0;
    update_fc_next_event();
    if (!s_luts_inited) {
        init_mixer_luts();
        s_luts_inited = true;
    }
    refresh_timer_periods();
    s_timer_periods_ready = 1;

    /* sample-accurate engine state (ring + integration accumulators) */
    s_ring_head = s_ring_tail = 0;
    s_out_acc = 0.0f; s_mix_acc = s_mix_acc_l = s_mix_acc_r = 0.0f; s_mix_n = 0;
    s_shadow_cached = -1;
    s_t0_cached = -1;
    memset(s_t0_acc, 0, sizeof(s_t0_acc));
    s_hpf_x1 = s_hpf_y1 = s_hpf_y2 = s_lpf_y = 0.0f;
    s_hpf_x1_l = s_hpf_y1_l = s_hpf_y2_l = s_lpf_y_l = 0.0f;
    s_hpf_x1_r = s_hpf_y1_r = s_hpf_y2_r = s_lpf_y_r = 0.0f;
    s_apu_pending = 0;
    s_fast_cycles = 0;
    apu_reset_channel_pans();
    s_apu_starve_events = 0; s_apu_starve_samples = 0;
    s_output_active = false;
    apu_recompute_next_cpu_event();

    /* Arm the (default-OFF) verified-enhancement audio shadow. */
    apu_shadow_init();
}

void apu_set_channel_pan(int ch, float pan) {
    if (ch < 0 || ch >= 5) return;
    if (isnan(pan)) pan = 0.0f;
    if (pan < -1.0f) pan = -1.0f;
    if (pan >  1.0f) pan =  1.0f;
    if (fabsf(pan) < 1e-5f) pan = 0.0f;
    if (pan == s_pan[ch]) return;
    apu_flush();
    if (pan == 0.0f) {
        s_pan[ch]        = 0.0f;
        s_pan_gain_l[ch] = 1.0f;
        s_pan_gain_r[ch] = 1.0f;
    } else {
        /* Constant-power panning law normalized so center (pan=0) has gain 1.0 */
        const float SQRT2   = 1.41421356237309504880f;
        const float QUARTER = 0.78539816339744830962f; /* pi/4 */
        float angle = (pan + 1.0f) * QUARTER;
        s_pan[ch]        = pan;
        s_pan_gain_l[ch] = SQRT2 * cosf(angle);
        s_pan_gain_r[ch] = SQRT2 * sinf(angle);
    }
    bool any = false;
    for (int i = 0; i < 5; i++) {
        if (s_pan[i] != 0.0f) { any = true; break; }
    }
    s_pan_active = any;
}

void apu_reset_channel_pans(void) {
    if (s_pan_active) apu_flush();
    for (int i = 0; i < 5; i++) {
        s_pan[i]        = 0.0f;
        s_pan_gain_l[i] = 1.0f;
        s_pan_gain_r[i] = 1.0f;
    }
    s_pan_active = false;
}

void apu_write(uint16_t addr, uint8_t val) {
    apu_flush();
    Pulse *p = (addr < 0x4004) ? &s_p1 : &s_p2;

    switch (addr) {
    /* ---- Pulse 1 ($4000-$4003) and Pulse 2 ($4004-$4007) ---- */
    case 0x4000: case 0x4004:
        p->duty      = (val >> 6) & 3;
        p->halt      = (val >> 5) & 1;
        p->const_vol = (val >> 4) & 1;
        p->vol       =  val & 0x0F;
        break;
    case 0x4001: case 0x4005:
        p->sweep_en     = (val >> 7) & 1;
        p->sweep_period = (val >> 4) & 7;
        p->sweep_neg    = (val >> 3) & 1;
        p->sweep_shift  =  val & 7;
        p->sweep_reload = true;
        update_pulse_sweep_mute(p);
        break;
    case 0x4002: case 0x4006:
        p->timer = (p->timer & 0x700) | val;
        refresh_pulse_period(p);
        break;
    case 0x4003: case 0x4007:
        p->timer      = (p->timer & 0x00FF) | ((uint16_t)(val & 7) << 8);
        refresh_pulse_period(p);
        if (p->enabled) p->length = LENGTH_TABLE[val >> 3];
        p->env_start  = true;
        p->seq        = 0;
        break;

    /* ---- Triangle ($4008-$400B) ---- */
    case 0x4008:
        s_tri.halt        = (val >> 7) & 1;
        s_tri.linear_load =  val & 0x7F;
        break;
    case 0x400A:
        s_tri.timer = (s_tri.timer & 0x700) | val;
        refresh_triangle_period();
        break;
    case 0x400B:
        s_tri.timer         = (s_tri.timer & 0x00FF) | ((uint16_t)(val & 7) << 8);
        refresh_triangle_period();
        if (s_tri.enabled)  s_tri.length = LENGTH_TABLE[val >> 3];
        s_tri.linear_reload = true;
        break;

    /* ---- Noise ($400C-$400F) ---- */
    case 0x400C:
        s_noise.halt      = (val >> 5) & 1;
        s_noise.const_vol = (val >> 4) & 1;
        s_noise.vol       =  val & 0x0F;
        break;
    case 0x400E:
        s_noise.mode       = (val >> 7) & 1;
        s_noise.period_idx =  val & 0x0F;
        refresh_noise_period();
        break;
    case 0x400F:
        if (s_noise.enabled) s_noise.length = LENGTH_TABLE[val >> 3];
        s_noise.env_start = true;
        break;

    /* ---- DMC ($4010-$4013) ---- */
    case 0x4010:
        s_dmc.irq_en   = (val >> 7) & 1;
        s_dmc.loop     = (val >> 6) & 1;
        s_dmc.rate_idx =  val & 0x0F;
        refresh_dmc_period();
        if (!s_dmc.irq_en) s_dmc.irq_flag = false;  /* clearing IRQ enable clears the flag */
        break;
    case 0x4011:
        s_dmc.output = val & 0x7F;   /* direct DAC load */
        break;
    case 0x4012:
        s_dmc.start_addr = (uint16_t)(0xC000 + ((uint16_t)val << 6));
        break;
    case 0x4013:
        s_dmc.start_len  = (uint16_t)(((uint16_t)val << 4) + 1);
        break;

    /* ---- Status ($4015) ---- */
    case 0x4015:
        s_dmc.irq_flag = false;   /* writing $4015 clears the DMC interrupt flag (NESdev) */
        s_p1.enabled    = (val >> 0) & 1;
        s_p2.enabled    = (val >> 1) & 1;
        s_tri.enabled   = (val >> 2) & 1;
        s_noise.enabled = (val >> 3) & 1;
        s_dmc.enabled   = (val >> 4) & 1;
        if (!s_p1.enabled)    s_p1.length    = 0;
        if (!s_p2.enabled)    s_p2.length    = 0;
        if (!s_tri.enabled)   s_tri.length   = 0;
        if (!s_noise.enabled) s_noise.length = 0;
        /* DMC: clearing bit 4 stops playback; setting it (re)starts the
         * sample only when none is currently playing. */
        if (!s_dmc.enabled) {
            s_dmc.bytes_left = 0;
        } else if (s_dmc.bytes_left == 0) {
            s_dmc.cur_addr   = s_dmc.start_addr;
            s_dmc.bytes_left = s_dmc.start_len;
            s_dmc.buf_empty  = true;
            dmc_refill();
        }
        break;

    /* ---- Frame counter ($4017) ---- */
    case 0x4017:
        s_fc_mode    = (val >> 7) & 1;
        s_fc_irq_inh = (val >> 6) & 1;
        /* Writing $4017 resets the frame sequencer phase (after a few cycles on
         * hardware; modelled here as an immediate restart of the cycle clock). */
        s_fc_cycle_acc = 0;
        update_fc_next_event();
        /* Setting the inhibit bit clears the frame interrupt flag (NESdev). */
        if (s_fc_irq_inh) s_fc_irq_flag = false;
        /* 5-step mode immediately fires a half-frame clock */
        if (s_fc_mode) { quarter_frame(); half_frame(); }
        break;

    default:
        break;
    }
    apu_recompute_next_cpu_event();
}

uint8_t apu_read_status(void) {
    apu_flush();
    uint8_t s = 0;
    if (s_p1.length    > 0) s |= 0x01;
    if (s_p2.length    > 0) s |= 0x02;
    if (s_tri.length   > 0) s |= 0x04;
    if (s_noise.length > 0) s |= 0x08;
    if (s_dmc.bytes_left > 0) s |= 0x10;   /* DMC active = sample bytes remain */
    if (s_fc_irq_flag)        s |= 0x40;   /* frame-counter interrupt flag ($4015 bit 6) */
    if (s_dmc.irq_flag)       s |= 0x80;   /* DMC interrupt flag (NESdev $4015 bit 7) */
    /* Reading $4015 clears the frame-counter interrupt flag (bit 6) but NOT the
     * DMC flag (bit 7).  The DMC flag is cleared only by a $4015 write or by
     * disabling DMC IRQ via $4010. */
    s_fc_irq_flag = false;
    apu_recompute_next_cpu_event();
    return s;
}

/* ---- Sample-accurate APU engine (Option B) -------------------------------
 * apu_clock_cycles() is THE APU engine, driven on the CPU-cycle stream (from
 * maybe_trigger_vblank, per instruction). Per CPU cycle it advances the frame
 * sequencer + all channel timers + DMC at their true offsets AND integrates the
 * band-limited nonlinear-DAC mix into one output sample per CPU_FREQ/SAMPLE_RATE
 * cycles, pushed to a ring buffer. apu_generate() now DRAINS that ring
 * (main_runner unchanged). Intra-frame envelope/sweep/length/DMC therefore land
 * at their real sub-frame times (vs the old per-frame batched apu_generate), and
 * the frame + DMC IRQs are cycle-accurate and NMI-independent.
 * (ring + integration state declared above apu_init.) */

static uint64_t s_apu_samples_pushed = 0;
uint64_t apu_get_samples_pushed(void) { apu_flush(); return s_apu_samples_pushed; }

static void ring_push_stereo(int16_t s_m, int16_t s_l, int16_t s_r) {
    s_apu_samples_pushed++;
    int nh = (s_ring_head + 1) & (APU_RING_SIZE - 1);
    if (nh == s_ring_tail)               /* full: drop oldest (smoke/turbo never drain) */
        s_ring_tail = (s_ring_tail + 1) & (APU_RING_SIZE - 1);
    s_ring[s_ring_head]   = s_m;
    s_ring_l[s_ring_head] = s_l;
    s_ring_r[s_ring_head] = s_r;
    s_ring_head = nh;
}

static inline float apply_nes_filter_clamp(float x, float *x1, float *y1, float *y2, float *ylp) {
    float oy1 = s_hpf_a1 * (*y1 + x - *x1);
    float oy2 = s_hpf_a2 * (*y2 + oy1 - *y1);
    float olp = *ylp + s_lpf_b * (oy2 - *ylp);
    *x1  = x;
    *y1  = oy1;
    *y2  = oy2;
    *ylp = olp;
    if (olp >  32767.0f) olp =  32767.0f;
    if (olp < -32767.0f) olp = -32767.0f;
    return olp;
}

/* Advance all five channel timers by `dc` exact integer CPU cycles.
 * Pulse1/Pulse2/Triangle advance in O(1); Noise advances its LFSR only on
 * actual timer reloads; idle DMC advances in O(1). Bit-exact with the
 * 1-cycle-at-a-time loop as long as no frame-sequencer event occurs inside dc. */
static inline void apu_step_channels_int(int32_t dc) {
    {
        int32_t acc = s_p1.timer_acc + dc;
        int32_t per = s_p1.timer_period;
        if (acc >= per) {
            int32_t steps = (acc < per + per) ? 1 : (acc / per);
            acc -= steps * per;
            s_p1.seq = (uint8_t)((s_p1.seq + steps) & 7);
        }
        s_p1.timer_acc = acc;
    }
    {
        int32_t acc = s_p2.timer_acc + dc;
        int32_t per = s_p2.timer_period;
        if (acc >= per) {
            int32_t steps = (acc < per + per) ? 1 : (acc / per);
            acc -= steps * per;
            s_p2.seq = (uint8_t)((s_p2.seq + steps) & 7);
        }
        s_p2.timer_acc = acc;
    }
    {
        int32_t acc = s_tri.timer_acc + dc;
        int32_t per = s_tri.timer_period;
        if (acc >= per) {
            int32_t steps = (acc < per + per) ? 1 : (acc / per);
            acc -= steps * per;
            if (s_tri.length > 0 && s_tri.linear > 0)
                s_tri.seq = (uint8_t)((s_tri.seq + steps) & 31);
        }
        s_tri.timer_acc = acc;
    }
    {
        int32_t acc = s_noise.timer_acc + dc;
        int32_t per = s_noise.timer_period;
        if (acc >= per) {
            int32_t steps = (acc < per + per) ? 1 : (acc / per);
            acc -= steps * per;
            uint16_t lfsr = s_noise.lfsr;
            unsigned tap = s_noise.mode ? 6u : 1u;
            while (steps-- > 0) {
                uint16_t fb = (uint16_t)((lfsr ^ (lfsr >> tap)) & 1u);
                lfsr = (uint16_t)((lfsr >> 1) | (fb << 14));
            }
            s_noise.lfsr = lfsr;
        }
        s_noise.timer_acc = acc;
    }
    {
        int32_t acc = s_dmc.timer_acc + dc;
        int32_t per = s_dmc.timer_period;
        if (acc >= per) {
            int32_t steps = (acc < per + per) ? 1 : (acc / per);
            acc -= steps * per;
            if (s_dmc.buf_empty && s_dmc.bytes_left == 0 && s_dmc.silence) {
                if (steps >= 8) s_dmc.shift = 0;
                else            s_dmc.shift >>= steps;
                s_dmc.bits_left = (uint8_t)((s_dmc.bits_left - steps) & 7);
            } else {
                while (steps-- > 0) dmc_clock();
            }
        }
        s_dmc.timer_acc = acc;
    }
}

/* Cycle-accurate frame sequencer: fire quarter/half-frame clocks + the frame IRQ
 * at their exact NTSC CPU-cycle offsets. 4-step: 7457/14913/22371/29829
 * (qf; qf+hf; qf; qf+hf+IRQ), wrap 29830. 5-step: +37281 (qf+hf), wrap 37282, no
 * IRQ. Phase anchored to the last $4017 write (which zeroes s_fc_cycle_acc). */
static void update_fc_next_event(void) {
    if (!s_fc_mode) {
        if (s_fc_cycle_acc < 7457) s_fc_next_event = 7457;
        else if (s_fc_cycle_acc < 14913) s_fc_next_event = 14913;
        else if (s_fc_cycle_acc < 22371) s_fc_next_event = 22371;
        else if (s_fc_cycle_acc < 29829) s_fc_next_event = 29829;
        else if (s_fc_cycle_acc < 29830) s_fc_next_event = 29830;
        else { s_fc_cycle_acc = 0; s_fc_next_event = 7457; }
    } else {
        if (s_fc_cycle_acc < 7457) s_fc_next_event = 7457;
        else if (s_fc_cycle_acc < 14913) s_fc_next_event = 14913;
        else if (s_fc_cycle_acc < 22371) s_fc_next_event = 22371;
        else if (s_fc_cycle_acc < 37281) s_fc_next_event = 37281;
        else if (s_fc_cycle_acc < 37282) s_fc_next_event = 37282;
        else { s_fc_cycle_acc = 0; s_fc_next_event = 7457; }
    }
}

static void fire_frame_seq_event(void) {
    if (!s_fc_mode) {
        switch (s_fc_cycle_acc) {
            case 7457:  quarter_frame(); s_fc_next_event = 14913; break;
            case 14913: quarter_frame(); half_frame(); s_fc_next_event = 22371; break;
            case 22371: quarter_frame(); s_fc_next_event = 29829; break;
            case 29829: quarter_frame(); half_frame();
                        if (!s_fc_irq_inh) s_fc_irq_flag = true;
                        s_fc_next_event = 29830; break;
            case 29830: s_fc_cycle_acc = 0; s_fc_next_event = 7457; break;
            default:    update_fc_next_event(); break;
        }
    } else {
        switch (s_fc_cycle_acc) {
            case 7457:  quarter_frame(); s_fc_next_event = 14913; break;
            case 14913: quarter_frame(); half_frame(); s_fc_next_event = 22371; break;
            case 22371: quarter_frame(); s_fc_next_event = 37281; break;
            case 37281: quarter_frame(); half_frame(); s_fc_next_event = 37282; break;
            case 37282: s_fc_cycle_acc = 0; s_fc_next_event = 7457; break;
            default:    update_fc_next_event(); break;
        }
    }
}

static inline void advance_frame_seq(void) {
    s_fc_cycle_acc++;
    if (__builtin_expect(s_fc_cycle_acc == s_fc_next_event, 0)) {
        fire_frame_seq_event();
    }
}

static void apu_recompute_next_cpu_event(void) {
    if (!s_timer_periods_ready) {
        refresh_timer_periods();
        s_timer_periods_ready = 1;
    }
    if (s_shadow_cached < 0) s_shadow_cached = apu_shadow_enabled();
    if (s_t0_cached < 0)     s_t0_cached = recomp_audio_debug_enabled() ? 1 : 0;

    int32_t next = 1000000;

    /* Frame-counter IRQ: fires at cycle 29829 in 4-step mode when not inhibited. */
    if (!s_fc_mode && !s_fc_irq_inh && !s_fc_irq_flag) {
        int32_t to_fc_irq = (s_fc_cycle_acc < 29829)
            ? (29829 - s_fc_cycle_acc)
            : (29830 - s_fc_cycle_acc + 29829);
        if (to_fc_irq < next) next = to_fc_irq;
    }

    /* DMC DMA stall (+4 cyc) & DMC IRQ: can only happen on dmc_refill() when bytes_left > 0. */
    if (s_dmc.bytes_left > 0) {
        int32_t c1 = s_dmc.timer_period - s_dmc.timer_acc;
        if (c1 < 1) c1 = 1;
        int32_t to_dmc = s_dmc.buf_empty
            ? c1
            : (c1 + (int32_t)s_dmc.bits_left * s_dmc.timer_period);
        if (to_dmc < next) next = to_dmc;
    }

    if (next < 1) next = 1;
    s_apu_next_cpu_event = next;
}

static void apu_emit_integrated_sample(void) {
    s_out_acc -= CYC_PER_SAMPLE;
    float avg = (s_mix_n > 0) ? s_mix_acc / (float)s_mix_n : 0.0f;
    if (avg >  32767.0f) avg =  32767.0f;
    if (avg < -32767.0f) avg = -32767.0f;

    /* Authentic NES hardware RC filter chain: 90 Hz HPF -> 440 Hz HPF -> 14 kHz LPF */
    float y2 = apply_nes_filter_clamp(avg, &s_hpf_x1, &s_hpf_y1, &s_hpf_y2, &s_lpf_y);
    int16_t canon = (int16_t)y2;

    int16_t out_l = canon, out_r = canon;
    if (!s_pan_active) {
        s_hpf_x1_l = s_hpf_x1_r = s_hpf_x1;
        s_hpf_y1_l = s_hpf_y1_r = s_hpf_y1;
        s_hpf_y2_l = s_hpf_y2_r = s_hpf_y2;
        s_lpf_y_l  = s_lpf_y_r  = s_lpf_y;
    } else {
        float avg_l = (s_mix_n > 0) ? s_mix_acc_l / (float)s_mix_n : 0.0f;
        float avg_r = (s_mix_n > 0) ? s_mix_acc_r / (float)s_mix_n : 0.0f;
        if (avg_l >  32767.0f) avg_l =  32767.0f;
        if (avg_l < -32767.0f) avg_l = -32767.0f;
        if (avg_r >  32767.0f) avg_r =  32767.0f;
        if (avg_r < -32767.0f) avg_r = -32767.0f;
        out_l = (int16_t)apply_nes_filter_clamp(avg_l, &s_hpf_x1_l, &s_hpf_y1_l, &s_hpf_y2_l, &s_lpf_y_l);
        out_r = (int16_t)apply_nes_filter_clamp(avg_r, &s_hpf_x1_r, &s_hpf_y1_r, &s_hpf_y2_r, &s_lpf_y_r);
    }

    if (s_t0_cached) {
        float inv = (s_mix_n > 0) ? 1.0f / (float)s_mix_n : 0.0f;
        int h = s_ring_head;
        s_t0_ring[0][h] = (int16_t)(s_t0_acc[0] * inv * 2184.0f);
        s_t0_ring[1][h] = (int16_t)(s_t0_acc[1] * inv * 2184.0f);
        s_t0_ring[2][h] = (int16_t)(s_t0_acc[2] * inv * 2184.0f);
        s_t0_ring[3][h] = (int16_t)(s_t0_acc[3] * inv * 2184.0f);
        s_t0_ring[4][h] = (int16_t)(s_t0_acc[4] * inv * 258.0f);
        memset(s_t0_acc, 0, sizeof(s_t0_acc));
    }
    if (s_shadow_cached) {
        int16_t sh = apu_shadow_sample(canon, &s_lv_last);
        int32_t diff = (int32_t)sh - (int32_t)canon;
        int32_t sl = (int32_t)out_l + diff;
        int32_t sr = (int32_t)out_r + diff;
        if (sl >  32767) sl =  32767;
        if (sl < -32767) sl = -32767;
        if (sr >  32767) sr =  32767;
        if (sr < -32767) sr = -32767;
        ring_push_stereo(sh, (int16_t)sl, (int16_t)sr);
    } else {
        ring_push_stereo(canon, out_l, out_r);
    }
    s_mix_acc = s_mix_acc_l = s_mix_acc_r = 0.0f;
    s_mix_n = 0;
}

/* Silent/headless path: jump directly between Frame Sequencer milestones in O(1),
 * preserving exact ordering (fire_frame_seq_event BEFORE the milestone cycle's channel tick). */
static void apu_advance_silent(int32_t rem) {
    while (rem > 0) {
        int32_t to_fc = s_fc_next_event - s_fc_cycle_acc;
        if (to_fc <= 0) {
            update_fc_next_event();
            to_fc = s_fc_next_event - s_fc_cycle_acc;
        }
        if (rem < to_fc) {
            s_fc_cycle_acc += rem;
            apu_step_channels_int(rem);
            break;
        }
        if (to_fc > 1) {
            apu_step_channels_int(to_fc - 1);
        }
        s_fc_cycle_acc = s_fc_next_event;
        fire_frame_seq_event();
        apu_step_channels_int(1);
        rem -= to_fc;
    }
}

/* Fast-APU path: jump frame sequencer in O(1) chunks and sample at 44.1 kHz rate.
 * Only flushes leftover s_fast_cycles at the end of a lazy flush batch (register I/O,
 * frame boundary, or savestate), not on every 6502 instruction. */
static void apu_advance_fast(int32_t rem) {
    while (rem > 0) {
        int32_t to_fc = s_fc_next_event - s_fc_cycle_acc;
        if (to_fc <= 0) {
            update_fc_next_event();
            to_fc = s_fc_next_event - s_fc_cycle_acc;
        }
        int32_t chunk = (rem < to_fc) ? rem : to_fc;
        bool hit_fc = (chunk == to_fc);
        if (hit_fc) {
            if (chunk > 1) {
                s_fast_cycles += chunk - 1;
                s_out_acc += (float)(chunk - 1);
                while (s_out_acc >= CYC_PER_SAMPLE) {
                    s_out_acc -= CYC_PER_SAMPLE;
                    if (s_fast_cycles > 0) { apu_step_channels_int(s_fast_cycles); s_fast_cycles = 0; }
                    if (!s_pan_active) {
                        float sample = mix_sample_f(NULL);
                        float y2 = apply_nes_filter_clamp(sample, &s_hpf_x1, &s_hpf_y1, &s_hpf_y2, &s_lpf_y);
                        s_hpf_x1_l = s_hpf_x1_r = s_hpf_x1; s_hpf_y1_l = s_hpf_y1_r = s_hpf_y1;
                        s_hpf_y2_l = s_hpf_y2_r = s_hpf_y2; s_lpf_y_l  = s_lpf_y_r  = s_lpf_y;
                        int16_t m = (int16_t)y2;
                        ring_push_stereo(m, m, m);
                    } else {
                        float sl = 0.0f, sr = 0.0f;
                        float sample = mix_stereo_sample_f(NULL, &sl, &sr);
                        float ym = apply_nes_filter_clamp(sample, &s_hpf_x1,   &s_hpf_y1,   &s_hpf_y2,   &s_lpf_y);
                        float yl = apply_nes_filter_clamp(sl,     &s_hpf_x1_l, &s_hpf_y1_l, &s_hpf_y2_l, &s_lpf_y_l);
                        float yr = apply_nes_filter_clamp(sr,     &s_hpf_x1_r, &s_hpf_y1_r, &s_hpf_y2_r, &s_lpf_y_r);
                        ring_push_stereo((int16_t)ym, (int16_t)yl, (int16_t)yr);
                    }
                }
                if (s_fast_cycles > 0) { apu_step_channels_int(s_fast_cycles); s_fast_cycles = 0; }
            }
            s_fc_cycle_acc = s_fc_next_event;
            fire_frame_seq_event();
            s_fast_cycles += 1;
            s_out_acc += 1.0f;
        } else {
            s_fc_cycle_acc += chunk;
            s_fast_cycles += chunk;
            s_out_acc += (float)chunk;
        }
        while (s_out_acc >= CYC_PER_SAMPLE) {
            s_out_acc -= CYC_PER_SAMPLE;
            if (s_fast_cycles > 0) { apu_step_channels_int(s_fast_cycles); s_fast_cycles = 0; }
            if (!s_pan_active) {
                float sample = mix_sample_f(NULL);
                float y2 = apply_nes_filter_clamp(sample, &s_hpf_x1, &s_hpf_y1, &s_hpf_y2, &s_lpf_y);
                s_hpf_x1_l = s_hpf_x1_r = s_hpf_x1; s_hpf_y1_l = s_hpf_y1_r = s_hpf_y1;
                s_hpf_y2_l = s_hpf_y2_r = s_hpf_y2; s_lpf_y_l  = s_lpf_y_r  = s_lpf_y;
                int16_t m = (int16_t)y2;
                ring_push_stereo(m, m, m);
            } else {
                float sl = 0.0f, sr = 0.0f;
                float sample = mix_stereo_sample_f(NULL, &sl, &sr);
                float ym = apply_nes_filter_clamp(sample, &s_hpf_x1,   &s_hpf_y1,   &s_hpf_y2,   &s_lpf_y);
                float yl = apply_nes_filter_clamp(sl,     &s_hpf_x1_l, &s_hpf_y1_l, &s_hpf_y2_l, &s_lpf_y_l);
                float yr = apply_nes_filter_clamp(sr,     &s_hpf_x1_r, &s_hpf_y1_r, &s_hpf_y2_r, &s_lpf_y_r);
                ring_push_stereo((int16_t)ym, (int16_t)yl, (int16_t)yr);
            }
        }
        rem -= chunk;
    }
    if (s_fast_cycles > 0) {
        apu_step_channels_int(s_fast_cycles);
        s_fast_cycles = 0;
    }
}

/* Full-accuracy active audio path: exact 1.79 MHz hardware oversampling using
 * event-driven run-length integration. Between active channel ticks, frame-seq
 * milestones, and sample boundaries, all 5 DAC levels are constant, so one mixer
 * call integrates the entire constant run `step` cycles at once. */
static void apu_advance_active(int32_t rem) {
    while (rem > 0) {
        int32_t to_fc = s_fc_next_event - s_fc_cycle_acc;
        if (to_fc <= 0) {
            update_fc_next_event();
            to_fc = s_fc_next_event - s_fc_cycle_acc;
        }

        /* On the exact milestone cycle, fire_frame_seq_event() runs BEFORE
         * apu_step_channels_int(1) and mixing — step 1 cycle cleanly. */
        if (to_fc == 1) {
            s_fc_cycle_acc = s_fc_next_event;
            fire_frame_seq_event();
            apu_step_channels_int(1);
            if (!s_pan_active) {
                float m = mix_sample_f(NULL);
                s_mix_acc += m; s_mix_acc_l += m; s_mix_acc_r += m;
            } else {
                float sl = 0.0f, sr = 0.0f;
                s_mix_acc += mix_stereo_sample_f(NULL, &sl, &sr);
                s_mix_acc_l += sl; s_mix_acc_r += sr;
            }
            s_mix_n++;
            s_out_acc += 1.0f;
            if (s_out_acc >= CYC_PER_SAMPLE) apu_emit_integrated_sample();
            rem--;
            continue;
        }

        /* Maximum cycles before the next frame-seq event. */
        int32_t step = (rem < to_fc - 1) ? rem : (to_fc - 1);

        /* Maximum cycles until the next output sample emits (inclusive). */
        float need = CYC_PER_SAMPLE - s_out_acc;
        int32_t to_sample = (need <= 1.0f) ? 1 : (int32_t)need;
        if (to_sample > 1 && s_out_acc + (float)to_sample < CYC_PER_SAMPLE) to_sample++;
        if (to_sample < step) step = to_sample;

        /* Minimum cycles until ANY audible channel's output can change.
         * Since apu_step_channels_int runs BEFORE mix on each cycle, a channel
         * with remaining == 1 changes on THIS cycle (force step = 1); otherwise
         * it stays constant for (remaining - 1) cycles. */
        int32_t max_const = step;
        if (s_p1.enabled && s_p1.length > 0 && !s_p1.sweep_mute &&
            (s_p1.const_vol ? s_p1.vol : s_p1.env_vol) > 0) {
            int32_t d = s_p1.timer_period - s_p1.timer_acc;
            if (d <= 1) max_const = 1;
            else if (d - 1 < max_const) max_const = d - 1;
        }
        if (max_const > 1 && s_p2.enabled && s_p2.length > 0 && !s_p2.sweep_mute &&
            (s_p2.const_vol ? s_p2.vol : s_p2.env_vol) > 0) {
            int32_t d = s_p2.timer_period - s_p2.timer_acc;
            if (d <= 1) max_const = 1;
            else if (d - 1 < max_const) max_const = d - 1;
        }
        if (max_const > 1 && s_tri.length > 0 && s_tri.linear > 0) {
            int32_t d = s_tri.timer_period - s_tri.timer_acc;
            if (d <= 1) max_const = 1;
            else if (d - 1 < max_const) max_const = d - 1;
        }
        if (max_const > 1 && s_noise.enabled && s_noise.length > 0 &&
            (s_noise.const_vol ? s_noise.vol : s_noise.env_vol) > 0) {
            int32_t d = s_noise.timer_period - s_noise.timer_acc;
            if (d <= 1) max_const = 1;
            else if (d - 1 < max_const) max_const = d - 1;
        }
        if (max_const > 1 && (!s_dmc.silence || !s_dmc.buf_empty || s_dmc.bytes_left > 0)) {
            int32_t d = s_dmc.timer_period - s_dmc.timer_acc;
            if (d <= 1) max_const = 1;
            else if (d - 1 < max_const) max_const = d - 1;
        }
        step = max_const;

        s_fc_cycle_acc += step;
        apu_step_channels_int(step);

        float fs = (float)step;
        if (!s_pan_active) {
            float m = mix_sample_f(NULL) * fs;
            s_mix_acc += m; s_mix_acc_l += m; s_mix_acc_r += m;
        } else {
            float sl = 0.0f, sr = 0.0f;
            float m = mix_stereo_sample_f(NULL, &sl, &sr);
            s_mix_acc   += m  * fs;
            s_mix_acc_l += sl * fs;
            s_mix_acc_r += sr * fs;
        }
        s_mix_n += step;
        s_out_acc += fs;
        if (s_out_acc >= CYC_PER_SAMPLE) apu_emit_integrated_sample();
        rem -= step;
    }
}

/* Debug/shadow capture path (env-gated on RECOMP_AUDIO_DEBUG / NESRECOMP_APU_SHADOW). */
static void apu_advance_debug(int32_t rem) {
    for (int32_t c = 0; c < rem; c++) {
        advance_frame_seq();
        apu_step_channels_int(1);
        ApuChannelLevels *lv_ptr = &s_lv_last;
        if (!s_pan_active) {
            float m = mix_sample_f(lv_ptr);
            s_mix_acc   += m;
            s_mix_acc_l += m;
            s_mix_acc_r += m;
        } else {
            float sl = 0.0f, sr = 0.0f;
            s_mix_acc   += mix_stereo_sample_f(lv_ptr, &sl, &sr);
            s_mix_acc_l += sl;
            s_mix_acc_r += sr;
        }
        if (s_t0_cached) {
            s_t0_acc[0] += (float)s_lv_last.pulse1;
            s_t0_acc[1] += (float)s_lv_last.pulse2;
            s_t0_acc[2] += (float)s_lv_last.triangle;
            s_t0_acc[3] += (float)s_lv_last.noise;
            s_t0_acc[4] += (float)s_lv_last.dmc;
        }
        s_mix_n++;
        s_out_acc += 1.0f;
        if (s_out_acc >= CYC_PER_SAMPLE) {
            apu_emit_integrated_sample();
        }
    }
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static void apu_flush(void) {
    if (!s_timer_periods_ready) {
        refresh_timer_periods();
        s_timer_periods_ready = 1;
    }
    if (s_shadow_cached < 0) s_shadow_cached = apu_shadow_enabled();
    if (s_t0_cached < 0)     s_t0_cached = recomp_audio_debug_enabled() ? 1 : 0;

    int32_t rem = s_apu_pending;
    if (rem <= 0) {
        apu_recompute_next_cpu_event();
        return;
    }
    s_apu_pending = 0;

    if (!s_output_active && !s_shadow_cached && !s_t0_cached) {
        apu_advance_silent(rem);
    } else if (s_fast_apu && !s_shadow_cached && !s_t0_cached) {
        apu_advance_fast(rem);
    } else if (!s_shadow_cached && !s_t0_cached) {
        apu_advance_active(rem);
    } else {
        apu_advance_debug(rem);
    }
    apu_recompute_next_cpu_event();
}

void apu_clock_cycles(int cpu_cycles) {
    if (cpu_cycles <= 0) return;
    s_apu_pending += cpu_cycles;
    if (__builtin_expect(s_apu_pending >= s_apu_next_cpu_event, 0)) {
        apu_flush();
    }
}

/* CPU IRQ line state contributed by the APU: DMC sample-end or frame counter. */
bool apu_irq_asserted(void) {
    return s_dmc.irq_flag || s_fc_irq_flag;
}

int32_t apu_cycles_until_next_cpu_event(void) {
    if (!s_timer_periods_ready) {
        refresh_timer_periods();
        s_timer_periods_ready = 1;
        apu_recompute_next_cpu_event();
    }
    if (s_dmc_stall != 0 || s_dmc.irq_flag || s_fc_irq_flag) return 0;
    int32_t rem = s_apu_next_cpu_event - s_apu_pending;
    return (rem > 0) ? rem : 0;
}

/* Rollback resim: the output ring's producer position, and a rewind to it.
 * Only presentation -- the samples a replay would otherwise queue a second
 * time. No channel, timer or IRQ state is touched. */
int apu_output_ring_head(void) { apu_flush(); return s_ring_head; }
void apu_output_ring_rewind(int head) {
    apu_flush();
    head &= (APU_RING_SIZE - 1);
    /* Never rewind past what the consumer already took. */
    int queued_then = (head - s_ring_tail) & (APU_RING_SIZE - 1);
    int queued_now  = (s_ring_head - s_ring_tail) & (APU_RING_SIZE - 1);
    if (queued_then <= queued_now) s_ring_head = head;
}

/* Drain n samples from the cycle-driven ring (filled by apu_clock_cycles).
 * The APU is now run by the CPU-cycle stream, so this no longer synthesizes —
 * it pulls finished samples. Underrun (ring empty on a slow/odd frame) holds the
 * last sample; the DRC bridge's servo + stall-conceal absorb the slight jitter. */
void apu_generate(int16_t *buf, int n_samples) {
    if (!buf || n_samples <= 0) return;
    apu_flush();
    int16_t last = 0;
    int16_t lastc[APU_T0_CHANNELS] = {0, 0, 0, 0, 0};
    int cap = (s_t0_cached == 1);
    bool starved_in_call = false;
    int starved_count = 0;
    for (int i = 0; i < n_samples; i++) {
        if (s_ring_tail != s_ring_head) {
            last = s_ring[s_ring_tail];
            if (cap)
                for (int k = 0; k < APU_T0_CHANNELS; k++)
                    lastc[k] = s_t0_ring[k][s_ring_tail];
            s_ring_tail = (s_ring_tail + 1) & (APU_RING_SIZE - 1);
        } else {
            if (!starved_in_call) {
                s_apu_starve_events++;
                starved_in_call = true;
            }
            s_apu_starve_samples++;
            starved_count++;
        }
        buf[i] = last;
        if (cap && i < APU_T0_FRAME_MAX)
            for (int k = 0; k < APU_T0_CHANNELS; k++)
                s_t0_frame[k][i] = lastc[k];
    }
    if (starved_in_call) {
        recomp_audio_debug_eventf("apu_starve", "starved_samples=%d total_events=%llu total_samples=%llu",
                                  starved_count,
                                  (unsigned long long)s_apu_starve_events,
                                  (unsigned long long)s_apu_starve_samples);
    }
}

void apu_generate_stereo(int16_t *buf_lr, int n_frames) {
    if (!buf_lr || n_frames <= 0) return;
    apu_flush();
    int16_t last_l = 0, last_r = 0;
    int16_t lastc[APU_T0_CHANNELS] = {0, 0, 0, 0, 0};
    int cap = (s_t0_cached == 1);
    bool starved_in_call = false;
    int starved_count = 0;
    for (int i = 0; i < n_frames; i++) {
        if (s_ring_tail != s_ring_head) {
            last_l = s_ring_l[s_ring_tail];
            last_r = s_ring_r[s_ring_tail];
            if (cap)
                for (int k = 0; k < APU_T0_CHANNELS; k++)
                    lastc[k] = s_t0_ring[k][s_ring_tail];
            s_ring_tail = (s_ring_tail + 1) & (APU_RING_SIZE - 1);
        } else {
            if (!starved_in_call) {
                s_apu_starve_events++;
                starved_in_call = true;
            }
            s_apu_starve_samples++;
            starved_count++;
        }
        buf_lr[i * 2 + 0] = last_l;
        buf_lr[i * 2 + 1] = last_r;
        if (cap && i < APU_T0_FRAME_MAX)
            for (int k = 0; k < APU_T0_CHANNELS; k++)
                s_t0_frame[k][i] = lastc[k];
    }
    if (starved_in_call) {
        recomp_audio_debug_eventf("apu_starve", "starved_samples=%d total_events=%llu total_samples=%llu",
                                  starved_count,
                                  (unsigned long long)s_apu_starve_events,
                                  (unsigned long long)s_apu_starve_samples);
    }
}

/* Per-channel T0 staging buffer for the frame most recently drained by
 * apu_generate. ch: 0=pulse1 1=pulse2 2=triangle 3=noise 4=dmc. NULL when
 * RECOMP_AUDIO_DEBUG capture is off. Valid for the same sample count passed to
 * apu_generate (<= APU_T0_FRAME_MAX). */
const int16_t *apu_debug_t0(int ch) {
    if (s_t0_cached != 1 || ch < 0 || ch >= APU_T0_CHANNELS) return NULL;
    return s_t0_frame[ch];
}

/* ---- Co-sim full-APU-state serializer (see apu.h) ----
 * Explicit little-endian, fixed field order, no struct padding — so the blob is
 * deterministic across runs and (unlike a raw struct memcpy) comparable across
 * implementations later. Excludes the sample output ring (s_ring/head/tail) and
 * the mix accumulators: those are host-side audio-delivery bookkeeping, not
 * guest-architectural state (the guest cannot observe them), exactly the kind of
 * host-only field the co-sim doc says to exclude. Includes everything the guest
 * CAN observe or that decides future APU output: channel timers/sequencers,
 * envelopes, sweep, length, the DMC memory reader + output unit, and the frame
 * counter's mode/inhibit/flag/cycle-phase. */
static int cosim_put_u8 (uint8_t *b, int i, uint8_t v)  { b[i] = v; return i + 1; }
static int cosim_put_u16(uint8_t *b, int i, uint16_t v) { b[i]=(uint8_t)v; b[i+1]=(uint8_t)(v>>8); return i+2; }
static int cosim_put_u32(uint8_t *b, int i, uint32_t v) {
    b[i]=(uint8_t)v; b[i+1]=(uint8_t)(v>>8); b[i+2]=(uint8_t)(v>>16); b[i+3]=(uint8_t)(v>>24); return i+4;
}
static int cosim_put_f32(uint8_t *b, int i, float f) {
    uint32_t u; memcpy(&u, &f, sizeof(u)); return cosim_put_u32(b, i, u);
}

static int cosim_put_pulse(uint8_t *b, int i, const Pulse *p) {
    i = cosim_put_u8 (b, i, p->duty);
    i = cosim_put_u8 (b, i, (uint8_t)((p->halt?1:0) | (p->const_vol?2:0) | (p->sweep_en?4:0)
                                    | (p->sweep_neg?8:0) | (p->sweep_reload?16:0) | (p->enabled?32:0)));
    i = cosim_put_u8 (b, i, p->vol);
    i = cosim_put_u8 (b, i, p->sweep_period);
    i = cosim_put_u8 (b, i, p->sweep_shift);
    i = cosim_put_u8 (b, i, p->sweep_div);
    i = cosim_put_u16(b, i, p->timer);
    i = cosim_put_f32(b, i, (float)p->timer_acc);
    i = cosim_put_u8 (b, i, p->seq);
    i = cosim_put_u8 (b, i, p->env_div);
    i = cosim_put_u8 (b, i, p->env_vol);
    i = cosim_put_u8 (b, i, (uint8_t)(p->env_start?1:0));
    i = cosim_put_u8 (b, i, p->length);
    i = cosim_put_u8 (b, i, (uint8_t)p->which);
    return i;
}

int apu_get_state_blob(uint8_t *buf, int cap) {
    apu_flush();
    if (cap < 256) return 0;   /* current layout is ~120 bytes; guard generously */
    int i = 0;
    i = cosim_put_pulse(buf, i, &s_p1);
    i = cosim_put_pulse(buf, i, &s_p2);
    /* Triangle */
    i = cosim_put_u8 (buf, i, (uint8_t)((s_tri.halt?1:0)|(s_tri.linear_reload?2:0)|(s_tri.enabled?4:0)));
    i = cosim_put_u8 (buf, i, s_tri.linear_load);
    i = cosim_put_u8 (buf, i, s_tri.linear);
    i = cosim_put_u16(buf, i, s_tri.timer);
    i = cosim_put_f32(buf, i, (float)s_tri.timer_acc);
    i = cosim_put_u8 (buf, i, s_tri.seq);
    i = cosim_put_u8 (buf, i, s_tri.length);
    /* Noise */
    i = cosim_put_u8 (buf, i, (uint8_t)((s_noise.halt?1:0)|(s_noise.const_vol?2:0)
                                      |(s_noise.mode?4:0)|(s_noise.env_start?8:0)|(s_noise.enabled?16:0)));
    i = cosim_put_u8 (buf, i, s_noise.vol);
    i = cosim_put_u8 (buf, i, s_noise.period_idx);
    i = cosim_put_f32(buf, i, (float)s_noise.timer_acc);
    i = cosim_put_u16(buf, i, s_noise.lfsr);
    i = cosim_put_u8 (buf, i, s_noise.env_div);
    i = cosim_put_u8 (buf, i, s_noise.env_vol);
    i = cosim_put_u8 (buf, i, s_noise.length);
    /* DMC */
    i = cosim_put_u8 (buf, i, (uint8_t)((s_dmc.loop?1:0)|(s_dmc.irq_en?2:0)|(s_dmc.irq_flag?4:0)
                                      |(s_dmc.buf_empty?8:0)|(s_dmc.silence?16:0)|(s_dmc.enabled?32:0)));
    i = cosim_put_u8 (buf, i, s_dmc.rate_idx);
    i = cosim_put_u16(buf, i, s_dmc.start_addr);
    i = cosim_put_u16(buf, i, s_dmc.start_len);
    i = cosim_put_u16(buf, i, s_dmc.cur_addr);
    i = cosim_put_u16(buf, i, s_dmc.bytes_left);
    i = cosim_put_u8 (buf, i, s_dmc.sample_buf);
    i = cosim_put_u8 (buf, i, s_dmc.shift);
    i = cosim_put_u8 (buf, i, s_dmc.bits_left);
    i = cosim_put_u8 (buf, i, s_dmc.output);
    i = cosim_put_f32(buf, i, (float)s_dmc.timer_acc);
    /* Frame counter / sequencer phase */
    i = cosim_put_u8 (buf, i, (uint8_t)((s_fc_mode?1:0)|(s_fc_irq_inh?2:0)|(s_fc_irq_flag?4:0)));
    i = cosim_put_u32(buf, i, (uint32_t)s_fc_cycle_acc);
    i = cosim_put_u32(buf, i, (uint32_t)s_dmc_stall);
    return i;
}

static int state_get_u8(const uint8_t *b, int n, int *i, uint8_t *v) {
    if (*i + 1 > n) return 0;
    *v = b[(*i)++];
    return 1;
}

static int state_get_u16(const uint8_t *b, int n, int *i, uint16_t *v) {
    if (*i + 2 > n) return 0;
    *v = (uint16_t)(b[*i] | ((uint16_t)b[*i + 1] << 8));
    *i += 2;
    return 1;
}

static int state_get_u32(const uint8_t *b, int n, int *i, uint32_t *v) {
    if (*i + 4 > n) return 0;
    *v = (uint32_t)b[*i] |
         ((uint32_t)b[*i + 1] << 8) |
         ((uint32_t)b[*i + 2] << 16) |
         ((uint32_t)b[*i + 3] << 24);
    *i += 4;
    return 1;
}

static int state_get_f32(const uint8_t *b, int n, int *i, float *v) {
    uint32_t u;
    if (!state_get_u32(b, n, i, &u)) return 0;
    memcpy(v, &u, sizeof(u));
    return 1;
}

static int state_get_pulse(const uint8_t *b, int n, int *i, Pulse *p) {
    uint8_t flags, env_start, which;
    float timer_acc_f = 0.0f;
    memset(p, 0, sizeof(*p));
    if (!state_get_u8(b,n,i,&p->duty) || !state_get_u8(b,n,i,&flags) ||
        !state_get_u8(b,n,i,&p->vol) || !state_get_u8(b,n,i,&p->sweep_period) ||
        !state_get_u8(b,n,i,&p->sweep_shift) || !state_get_u8(b,n,i,&p->sweep_div) ||
        !state_get_u16(b,n,i,&p->timer) || !state_get_f32(b,n,i,&timer_acc_f) ||
        !state_get_u8(b,n,i,&p->seq) || !state_get_u8(b,n,i,&p->env_div) ||
        !state_get_u8(b,n,i,&p->env_vol) || !state_get_u8(b,n,i,&env_start) ||
        !state_get_u8(b,n,i,&p->length) || !state_get_u8(b,n,i,&which)) return 0;
    if (p->duty > 3 || p->vol > 15 || p->sweep_period > 7 || p->sweep_shift > 7 ||
        p->sweep_div > 7 || p->timer > 0x7FF || p->seq > 7 || p->env_div > 15 ||
        p->env_vol > 15 || (which != 1 && which != 2) ||
        !isfinite(timer_acc_f) || timer_acc_f < 0.0f || timer_acc_f > 8192.0f) {
        return 0;
    }
    p->timer_acc    = (int32_t)timer_acc_f;
    p->halt         = (flags & 1) != 0;
    p->const_vol    = (flags & 2) != 0;
    p->sweep_en     = (flags & 4) != 0;
    p->sweep_neg    = (flags & 8) != 0;
    p->sweep_reload = (flags & 16) != 0;
    p->enabled      = (flags & 32) != 0;
    p->env_start = env_start != 0;
    p->which = (int)which;
    return 1;
}

typedef struct {
    Pulse    p1, p2;
    Triangle tri;
    Noise    noise;
    DMC      dmc;
    bool     fc_mode;
    bool     fc_irq_inh;
    bool     fc_irq_flag;
    int      fc_cycle_acc;
    int      dmc_stall;
} ApuParsedState;

static int apu_parse_state_blob(const uint8_t *buf, int len, ApuParsedState *out) {
    int i = 0;
    uint8_t flags;
    uint32_t u32;
    float f32 = 0.0f;
    if (!buf || len <= 0 || !out) return 0;
    memset(out, 0, sizeof(*out));
    if (!state_get_pulse(buf, len, &i, &out->p1) ||
        !state_get_pulse(buf, len, &i, &out->p2)) return 0;

    if (!state_get_u8(buf, len, &i, &flags) ||
        !state_get_u8(buf, len, &i, &out->tri.linear_load) ||
        !state_get_u8(buf, len, &i, &out->tri.linear) ||
        !state_get_u16(buf, len, &i, &out->tri.timer) ||
        !state_get_f32(buf, len, &i, &f32) ||
        !state_get_u8(buf, len, &i, &out->tri.seq) ||
        !state_get_u8(buf, len, &i, &out->tri.length)) return 0;
    if (out->tri.linear_load > 0x7F || out->tri.linear > 0x7F ||
        out->tri.timer > 0x7FF || out->tri.seq > 31 ||
        !isfinite(f32) || f32 < 0.0f || f32 > 8192.0f) return 0;
    out->tri.timer_acc = (int32_t)f32;
    out->tri.halt = (flags & 1) != 0;
    out->tri.linear_reload = (flags & 2) != 0;
    out->tri.enabled = (flags & 4) != 0;

    if (!state_get_u8(buf, len, &i, &flags) ||
        !state_get_u8(buf, len, &i, &out->noise.vol) ||
        !state_get_u8(buf, len, &i, &out->noise.period_idx) ||
        !state_get_f32(buf, len, &i, &f32) ||
        !state_get_u16(buf, len, &i, &out->noise.lfsr) ||
        !state_get_u8(buf, len, &i, &out->noise.env_div) ||
        !state_get_u8(buf, len, &i, &out->noise.env_vol) ||
        !state_get_u8(buf, len, &i, &out->noise.length)) return 0;
    if (out->noise.vol > 15 || out->noise.period_idx > 15 ||
        out->noise.env_div > 15 || out->noise.env_vol > 15 ||
        !isfinite(f32) || f32 < 0.0f || f32 > 8192.0f) return 0;
    out->noise.timer_acc = (int32_t)f32;
    out->noise.halt = (flags & 1) != 0;
    out->noise.const_vol = (flags & 2) != 0;
    out->noise.mode = (flags & 4) != 0;
    out->noise.env_start = (flags & 8) != 0;
    out->noise.enabled = (flags & 16) != 0;

    if (!state_get_u8(buf, len, &i, &flags) ||
        !state_get_u8(buf, len, &i, &out->dmc.rate_idx) ||
        !state_get_u16(buf, len, &i, &out->dmc.start_addr) ||
        !state_get_u16(buf, len, &i, &out->dmc.start_len) ||
        !state_get_u16(buf, len, &i, &out->dmc.cur_addr) ||
        !state_get_u16(buf, len, &i, &out->dmc.bytes_left) ||
        !state_get_u8(buf, len, &i, &out->dmc.sample_buf) ||
        !state_get_u8(buf, len, &i, &out->dmc.shift) ||
        !state_get_u8(buf, len, &i, &out->dmc.bits_left) ||
        !state_get_u8(buf, len, &i, &out->dmc.output) ||
        !state_get_f32(buf, len, &i, &f32)) return 0;
    if (out->dmc.rate_idx > 15 || out->dmc.bits_left > 8 || out->dmc.output > 127 ||
        !isfinite(f32) || f32 < 0.0f || f32 > 8192.0f) return 0;
    out->dmc.timer_acc = (int32_t)f32;
    out->dmc.loop = (flags & 1) != 0;
    out->dmc.irq_en = (flags & 2) != 0;
    out->dmc.irq_flag = (flags & 4) != 0;
    out->dmc.buf_empty = (flags & 8) != 0;
    out->dmc.silence = (flags & 16) != 0;
    out->dmc.enabled = (flags & 32) != 0;

    if (!state_get_u8(buf, len, &i, &flags) || !state_get_u32(buf, len, &i, &u32)) return 0;
    if (u32 > 37282u) return 0;
    out->fc_mode = (flags & 1) != 0;
    out->fc_irq_inh = (flags & 2) != 0;
    out->fc_irq_flag = (flags & 4) != 0;
    out->fc_cycle_acc = (int)u32;

    if (!state_get_u32(buf, len, &i, &u32) || i != len) return 0;
    if (u32 > 0x7FFFFFFFu) return 0;
    out->dmc_stall = (int)u32;
    return 1;
}

int apu_validate_state_blob(const uint8_t *buf, int len) {
    ApuParsedState parsed;
    return apu_parse_state_blob(buf, len, &parsed);
}

int apu_set_state_blob(const uint8_t *buf, int len) {
    ApuParsedState parsed;
    if (!apu_parse_state_blob(buf, len, &parsed)) return 0;

    s_apu_pending = 0;
    s_fast_cycles = 0;
    s_p1 = parsed.p1;
    s_p2 = parsed.p2;
    s_tri = parsed.tri;
    s_noise = parsed.noise;
    s_dmc = parsed.dmc;
    s_fc_mode = parsed.fc_mode;
    s_fc_irq_inh = parsed.fc_irq_inh;
    s_fc_irq_flag = parsed.fc_irq_flag;
    s_fc_cycle_acc = parsed.fc_cycle_acc;
    s_dmc_stall = parsed.dmc_stall;
    update_fc_next_event();
    refresh_timer_periods();
    s_timer_periods_ready = 1;
    apu_recompute_next_cpu_event();

    /* Host delivery state is deliberately not serialized. Discard queued audio
     * from the abandoned timeline and begin a fresh integration window. */
    s_ring_head = s_ring_tail = 0;
    s_out_acc = s_mix_acc = s_mix_acc_l = s_mix_acc_r = 0.0f;
    s_mix_n = 0;
    memset(&s_lv_last, 0, sizeof(s_lv_last));
    s_hpf_x1 = s_hpf_y1 = s_hpf_y2 = s_lpf_y = 0.0f;
    s_hpf_x1_l = s_hpf_y1_l = s_hpf_y2_l = s_lpf_y_l = 0.0f;
    s_hpf_x1_r = s_hpf_y1_r = s_hpf_y2_r = s_lpf_y_r = 0.0f;
    return 1;
}
