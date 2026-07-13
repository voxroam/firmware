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

/* Synthesized motorcycle-at-speed noise bed: wind (gusting low-passed brown noise) + engine
 * (low harmonic rumble). Scaled to target_rms. Deterministic. This is a *plausible* bed, not a
 * measured one — a real helmet-at-speed recording is strictly better (see the demo notes). */
static void make_noise(int16_t *out, long n, double target_rms, uint32_t seed)
{
    const double PI = 3.14159265358979;
    double brown = 0, lp = 0, gust = 0.7;
    double ph1 = 0, ph2 = 0, ph3 = 0;
    double f0 = 2 * PI * 115.0 / 16000.0;   /* engine fundamental ~115 Hz */
    double *tmp = malloc((size_t)n * sizeof(double));
    for (long i = 0; i < n; i++) {
        seed = seed * 1664525u + 1013904223u;
        double w = ((double)((seed >> 9) & 0xFFFF) - 32768.0) / 32768.0;
        brown = 0.98 * brown + 0.05 * w;                 /* leaky-integrated white -> brown */
        lp += 0.06 * (brown - lp);                        /* low-pass -> wind rumble */
        if ((i % 1600) == 0) {                            /* slow gust update ~10 Hz */
            seed = seed * 1664525u + 1013904223u;
            gust = 0.5 + 0.5 * (double)((seed >> 16) & 0xFF) / 255.0;
        }
        double wind = lp * gust;
        double eng = 0.6 * sin(ph1) + 0.3 * sin(ph2) + 0.15 * sin(ph3);
        ph1 += f0; ph2 += 2 * f0; ph3 += 3 * f0;
        tmp[i] = 0.8 * wind + 0.12 * eng;
    }
    double r = 0; for (long i = 0; i < n; i++) r += tmp[i] * tmp[i];
    r = sqrt(r / (double)n);
    double scale = (r > 0) ? target_rms / r : 0;
    for (long i = 0; i < n; i++) {
        double v = tmp[i] * scale;
        out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    free(tmp);
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s <near.wav> <far.wav> <out_mic.wav> [coupling_dB] "
                        "[noise_SNR_dB] [noise_out.wav]\n", argv[0]);
        return 2;
    }
    double coupling_db = (argc > 4) ? atof(argv[4]) : -3.0;
    int    add_noise   = (argc > 5);
    double snr_db      = add_noise ? atof(argv[5]) : 0.0;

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
    omi_echo_sim_init(&sim, 128, 256, 0.0f /* unit gain */, 0.0f /* linear */, 1 /* color */);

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

    /* Optional motorcycle noise bed added to the mic (local environment; NOT in the reference,
     * so AEC cannot cancel it — only the noise-suppression stage can attenuate it). */
    int16_t *noise = NULL;
    if (add_noise) {
        double r_near0 = rms(near, n);
        double noise_rms = r_near0 / pow(10.0, snr_db / 20.0);
        noise = malloc((size_t)n * sizeof(int16_t));
        /* OMI_NOISE_WAV=<file> uses a REAL 16 kHz mono noise recording (e.g. GoPro riding audio)
         * tiled to length; otherwise the synthesized bed. No silent resample — a wrong rate errors. */
        const char *nwav = getenv("OMI_NOISE_WAV");
        if (nwav) {
            int16_t *src = NULL; uint32_t nr = 0;
            long m = omi_wav_read(nwav, &src, &nr);
            if (m <= 0)        { fprintf(stderr, "noise wav read failed: %s\n", nwav); return 1; }
            if (nr != 16000)   { fprintf(stderr, "noise wav must be 16 kHz mono (got %u Hz)\n", nr); return 1; }
            for (long i = 0; i < n; i++) noise[i] = src[i % m];  /* tile */
            double r = rms(noise, n), sc = (r > 0) ? noise_rms / r : 0;
            for (long i = 0; i < n; i++) {
                double v = noise[i] * sc;
                noise[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            }
            free(src);
            printf("noise source: %s (real recording, tiled to length)\n", nwav);
        } else {
            make_noise(noise, n, noise_rms, 0xC0FFEEu);
        }
        for (long i = 0; i < n; i++) {
            int v = (int)mic[i] + (int)noise[i];
            if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
            mic[i] = (int16_t)v;
        }
        if (argc > 6 && omi_wav_write(argv[6], noise, (size_t)n, 16000) != 0)
            fprintf(stderr, "noise write failed\n");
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
    if (add_noise) {
        printf("noise bed: SNR(voice-over-noise) = %.1f dB (added to mic, not the reference)\n", snr_db);
    }
    printf("wrote %s (near + echo%s)\n", argv[3], add_noise ? " + noise" : "");

    free(near8); free(far8); free(near); free(far); free(echo); free(mic); free(noise);
    return 0;
}
