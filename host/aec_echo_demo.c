/*
 * Host demo: synthesize the acoustic echo in software and mix it into a recording, so the
 * simulated mic signal can be *heard* and sanity-checked before any speaker exists.
 *
 *   aec_echo_demo <near.wav> <far.wav> <out_mic.wav> [coupling_dB]
 *
 * near.wav = local rider's voice (the near-end we must preserve).
 * far.wav  = remote voice that would be played to the speaker (the reference; its echo we must
 *            cancel). Inputs are the bench 8 kHz recordings; upsampled to the 16 kHz AEC rate.
 * out_mic  = near + echo(far)  — what the mic would capture. Feed this + the reference to the
 *            AEC. This host tool has NO AEC (esp-sr is device-only); it only builds/plays the
 *            echo so a human can confirm the simulation is plausible.
 */
#include "wav.h"
#include "../tools/aec/echo_sim.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>

/* 8 kHz -> 16 kHz linear-interpolation upsample. Returns new sample count; *out malloc'd. */
static long upsample2x(const int16_t *in, long n, int16_t **out)
{
    int16_t *o = malloc((size_t)n * 2 * sizeof(int16_t));
    for (long i = 0; i < n; i++) {
        o[2 * i] = in[i];
        int16_t nxt = (i + 1 < n) ? in[i + 1] : in[i];
        o[2 * i + 1] = (int16_t)(((int)in[i] + nxt) / 2);
    }
    *out = o;
    return n * 2;
}

static double rms(const int16_t *x, long n)
{
    double s = 0.0;
    for (long i = 0; i < n; i++) s += (double)x[i] * x[i];
    return sqrt(s / (double)n);
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s <near.wav> <far.wav> <out_mic.wav> [coupling_dB]\n", argv[0]);
        return 2;
    }
    double coupling_db = (argc > 4) ? atof(argv[4]) : -3.0;

    int16_t *near8 = NULL, *far8 = NULL;
    uint32_t r1 = 0, r2 = 0;
    long nn8 = omi_wav_read(argv[1], &near8, &r1);
    long nf8 = omi_wav_read(argv[2], &far8, &r2);
    if (nn8 < 0 || nf8 < 0) { fprintf(stderr, "read failed\n"); return 1; }

    int16_t *near = NULL, *far = NULL;
    long nn = upsample2x(near8, nn8, &near);
    long nf = upsample2x(far8, nf8, &far);
    long n = nn < nf ? nn : nf;

    /* delay 8 ms (128 @16k), 16 ms tail (256). Linear path here, then post-scaled to the exact
     * requested coupling (a passive echo path attenuates → coupling_dB must be <= 0). The
     * soft-clip nonlinearity is exercised in the ON-DEVICE ERLE test, not this listen-demo. */
    omi_echo_sim sim;
    omi_echo_sim_init(&sim, 128, 256, 0.0f /* unit gain */, 0.0f /* linear */);

    int16_t *echo = malloc((size_t)n * sizeof(int16_t));
    int16_t *mic  = malloc((size_t)n * sizeof(int16_t));
    omi_echo_sim_process(&sim, far, echo, (int)n);

    /* rescale echo so RMS(echo)/RMS(ref) == requested coupling exactly */
    double raw = 0.0, rr0 = 0.0;
    for (long i = 0; i < n; i++) { raw += (double)echo[i]*echo[i]; rr0 += (double)far[i]*far[i]; }
    double raw_coupling = sqrt(raw / (rr0 > 0 ? rr0 : 1));
    double scale = pow(10.0, coupling_db / 20.0) / (raw_coupling > 0 ? raw_coupling : 1);
    for (long i = 0; i < n; i++) {
        double e = (double)echo[i] * scale;
        echo[i] = (int16_t)(e > 32767 ? 32767 : e < -32768 ? -32768 : e);
        int v = (int)near[i] + (int)echo[i];
        if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
        mic[i] = (int16_t)v;
    }

    if (omi_wav_write(argv[3], mic, (size_t)n, 16000) != 0) {
        fprintf(stderr, "write failed\n"); return 1;
    }

    double r_near = rms(near, n), r_far = rms(far, n), r_echo = rms(echo, n);
    printf("frames=%ld (%.1fs @16k)\n", n, n / 16000.0);
    printf("RMS  near=%.0f  far/ref=%.0f  echo=%.0f\n", r_near, r_far, r_echo);
    printf("echo-vs-reference coupling = %.1f dB (requested %.1f)\n",
           20.0 * log10(r_echo / r_far), coupling_db);
    printf("echo-vs-near (mic SER)     = %.1f dB  <- lower = harder for the AEC\n",
           20.0 * log10(r_near / r_echo));
    printf("wrote %s (near + echo) — listen to confirm the echo is plausible\n", argv[3]);

    free(near8); free(far8); free(near); free(far); free(echo); free(mic);
    return 0;
}
