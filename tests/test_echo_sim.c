#include "echo_sim.h"
#include "check.h"

#include <math.h>
#include <string.h>

/* An impulse in the reference should produce no echo before the bulk delay, and the strongest
 * output right at the delay (the dominant direct tap). */
static void test_delay(void)
{
    omi_echo_sim s;
    omi_echo_sim_init(&s, 64, 128, 0.0 /* 0 dB */, 0.0 /* linear */, 0 /* no color */);

    int16_t ref[512], echo[512];
    memset(ref, 0, sizeof(ref));
    ref[0] = 10000;
    omi_echo_sim_process(&s, ref, echo, 512);

    for (int i = 0; i < 64; i++) CHECK(echo[i] == 0);     /* silent until the delay */
    CHECK(echo[64] != 0);                                  /* direct tap lands at the delay */

    int argmax = 0, peak = 0;
    for (int i = 0; i < 512; i++) {
        int a = echo[i] < 0 ? -echo[i] : echo[i];
        if (a > peak) { peak = a; argmax = i; }
    }
    CHECK(argmax == 64);                                   /* direct path is the loudest */
}

/* A unit-energy RIR scaled by coupling_dB should reproduce that coupling on a broadband ref. */
static void test_coupling(void)
{
    omi_echo_sim s;
    omi_echo_sim_init(&s, 32, 256, -6.0, 0.0 /* linear */, 0 /* no color */);

    uint32_t seed = 12345;
    int16_t ref[8000], echo[8000];
    for (int i = 0; i < 8000; i++) {
        seed = seed * 1664525u + 1013904223u;
        ref[i] = (int16_t)((int)(seed % 20000u) - 10000);  /* broadband ~+/-10000 */
    }
    omi_echo_sim_process(&s, ref, echo, 8000);

    double er = 0, rr = 0;
    for (int i = 2000; i < 8000; i++) {  /* skip fill-in transient */
        er += (double)echo[i] * echo[i];
        rr += (double)ref[i] * ref[i];
    }
    double db = 20.0 * log10(sqrt(er) / sqrt(rr));
    CHECK(db < -3.0 && db > -9.0);       /* ~-6 dB, generous band */
}

/* Nonlinearity must bound the echo to roughly the soft-clip ceiling on a loud reference. */
static void test_nonlinearity(void)
{
    omi_echo_sim s;
    omi_echo_sim_init(&s, 0, 64, 12.0 /* +12 dB, drives it hard */, 8000.0 /* clip */, 0 /* no color */);

    int16_t ref[2000], echo[2000];
    for (int i = 0; i < 2000; i++) ref[i] = (int16_t)((i % 40 < 20) ? 30000 : -30000);
    omi_echo_sim_process(&s, ref, echo, 2000);

    int peak = 0;
    for (int i = 0; i < 2000; i++) {
        int a = echo[i] < 0 ? -echo[i] : echo[i];
        if (a > peak) peak = a;
    }
    CHECK(peak <= 8200);   /* held near the ceiling despite +12 dB drive */
}

int main(void)
{
    test_delay();
    test_coupling();
    test_nonlinearity();
    return TEST_RESULT();
}
