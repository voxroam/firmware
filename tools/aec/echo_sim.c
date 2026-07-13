#include "echo_sim.h"

#include <math.h>
#include <string.h>

/* Deterministic LCG — a repeatable "random" dense tail without Math.random. */
static uint32_t lcg(uint32_t *st)
{
    *st = *st * 1664525u + 1013904223u;
    return *st;
}

void omi_echo_sim_init(omi_echo_sim *s, int delay_samples, int rir_len_samples,
                       float coupling_db, float nl_ceiling)
{
    memset(s, 0, sizeof(*s));
    if (rir_len_samples > OMI_ECHO_SIM_MAX_RIR) rir_len_samples = OMI_ECHO_SIM_MAX_RIR;
    if (rir_len_samples < 1) rir_len_samples = 1;
    if (delay_samples < 0) delay_samples = 0;

    s->delay = delay_samples;
    s->rir_len = rir_len_samples;
    s->nl_ceiling = nl_ceiling;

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
