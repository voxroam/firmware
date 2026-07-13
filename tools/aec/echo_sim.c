#include "echo_sim.h"

#include <math.h>
#include <string.h>

#define OMI_ECHO_SIM_FS 16000.0f     /* the AEC path runs at 16 kHz */

/* Deterministic LCG — a repeatable "random" dense tail without Math.random. */
static uint32_t lcg(uint32_t *st)
{
    *st = *st * 1664525u + 1013904223u;
    return *st;
}

/* --- Transducer coloring: RBJ biquads normalized to a0, Direct Form I. --- */
static float biquad_run(omi_biquad *f, float x)
{
    float y = f->b0 * x + f->b1 * f->x1 + f->b2 * f->x2 - f->a1 * f->y1 - f->a2 * f->y2;
    f->x2 = f->x1; f->x1 = x;
    f->y2 = f->y1; f->y1 = y;
    return y;
}

static void bq_set(omi_biquad *f, double b0, double b1, double b2, double a0, double a1, double a2)
{
    f->b0 = (float)(b0 / a0); f->b1 = (float)(b1 / a0); f->b2 = (float)(b2 / a0);
    f->a1 = (float)(a1 / a0); f->a2 = (float)(a2 / a0);
    f->x1 = f->x2 = f->y1 = f->y2 = 0.0f;
}

static void bq_hpf(omi_biquad *f, double f0, double q)
{
    double w = 2.0 * M_PI * f0 / OMI_ECHO_SIM_FS, c = cos(w), a = sin(w) / (2.0 * q);
    bq_set(f, (1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + a, -2 * c, 1 - a);
}

static void bq_lpf(omi_biquad *f, double f0, double q)
{
    double w = 2.0 * M_PI * f0 / OMI_ECHO_SIM_FS, c = cos(w), a = sin(w) / (2.0 * q);
    bq_set(f, (1 - c) / 2, 1 - c, (1 - c) / 2, 1 + a, -2 * c, 1 - a);
}

static void bq_peak(omi_biquad *f, double f0, double q, double db)
{
    double A = pow(10.0, db / 40.0);
    double w = 2.0 * M_PI * f0 / OMI_ECHO_SIM_FS, c = cos(w), a = sin(w) / (2.0 * q);
    bq_set(f, 1 + a * A, -2 * c, 1 - a * A, 1 + a / A, -2 * c, 1 - a / A);
}

void omi_echo_sim_init(omi_echo_sim *s, int delay_samples, int rir_len_samples,
                       float coupling_db, float nl_ceiling, int color)
{
    memset(s, 0, sizeof(*s));
    if (rir_len_samples > OMI_ECHO_SIM_MAX_RIR) rir_len_samples = OMI_ECHO_SIM_MAX_RIR;
    if (rir_len_samples < 1) rir_len_samples = 1;
    if (delay_samples < 0) delay_samples = 0;

    s->delay = delay_samples;
    s->rir_len = rir_len_samples;
    s->nl_ceiling = nl_ceiling;
    s->color = color;

    /* Small cheap speaker + mic in a shell: no bass, no crisp highs, a resonant midrange honk.
     * HPF ~450 Hz -> +6 dB peak ~2 kHz -> LPF ~3.6 kHz. Turns hi-fi echo into "through a tin". */
    bq_hpf(&s->bq[0], 450.0, 0.7);
    bq_peak(&s->bq[1], 2000.0, 1.6, 6.0);
    bq_lpf(&s->bq[2], 3600.0, 0.7);

    /* Dense, exponentially decaying tail with a strong direct tap: models close speaker->mic
     * coupling in a small hard cavity. Deterministic pseudo-random signs give a reverb-like
     * (not single-echo) response. Energy-normalized, then scaled to the requested coupling. */
    uint32_t seed = 0xA5F00D5Du;
    double energy = 0.0;
    const double tau = rir_len_samples / 3.0;   /* ~3 time-constants across the tail */
    for (int k = 0; k < rir_len_samples; k++) {
        double env = exp(-(double)k / tau);
        double sign = (lcg(&seed) & 1u) ? 1.0 : -1.0;
        double mag = 0.5 + (double)(lcg(&seed) % 1000u) / 1000.0;  /* 0.5..1.5 */
        double tap = env * sign * mag;
        if (k == 0) tap = 2.0;                   /* dominant direct path (> any reflection: env*mag <= 1.5) */
        s->rir[k] = (float)tap;
        energy += tap * tap;
    }
    /* Normalize to unit RMS energy, then apply linear coupling gain from dB. */
    double norm = (energy > 0.0) ? 1.0 / sqrt(energy) : 1.0;
    double gain = pow(10.0, coupling_db / 20.0);
    for (int k = 0; k < rir_len_samples; k++) {
        s->rir[k] = (float)(s->rir[k] * norm);
    }
    s->gain = (float)gain;
}

void omi_echo_sim_process(omi_echo_sim *s, const int16_t *ref, int16_t *echo, int n)
{
    for (int i = 0; i < n; i++) {
        /* push this reference sample into the history ring */
        s->hist[s->hpos] = (float)ref[i];
        s->hpos = (s->hpos + 1) % OMI_ECHO_SIM_HIST;

        /* convolve the RIR against the delayed history */
        float acc = 0.0f;
        for (int k = 0; k < s->rir_len; k++) {
            int idx = s->hpos - 1 - s->delay - k;
            idx %= OMI_ECHO_SIM_HIST;
            if (idx < 0) idx += OMI_ECHO_SIM_HIST;
            acc += s->rir[k] * s->hist[idx];
        }
        acc *= s->gain;

        /* transducer band-shaping (cheap speaker/mic): the dominant reason a real echo sounds
         * degraded rather than hi-fi. Linear, so AEC still cancels it — but it lengthens the
         * effective echo response and makes the sim audibly realistic. */
        if (s->color) {
            acc = biquad_run(&s->bq[0], acc);
            acc = biquad_run(&s->bq[1], acc);
            acc = biquad_run(&s->bq[2], acc);
        }

        /* memoryless soft saturation (speaker/amp distortion) — the nonlinear part linear AEC
         * cannot remove, so the test exercises esp-sr's residual-echo suppression, not just the
         * linear filter. nl_ceiling <= 0 keeps the echo purely linear. */
        if (s->nl_ceiling > 0.0f) {
            acc = s->nl_ceiling * tanhf(acc / s->nl_ceiling);
        }

        if (acc > 32767.0f) acc = 32767.0f;
        else if (acc < -32768.0f) acc = -32768.0f;
        echo[i] = (int16_t)lrintf(acc);
    }
}
