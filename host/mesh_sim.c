/*
 * Multi-node mesh simulator — clock sync (step 1 of the full-mesh R&D track). Host only.
 *
 * Models N nodes each with its own drifting local clock (fixed offset + skew), a shared
 * broadcast medium with per-beacon loss and reception jitter (the ESP-NOW/802.11 "soft TDMA"
 * effect), and one elected master (lowest UID) emitting sync beacons. Every non-master
 * disciplines its clock via the core omi_timesync filter. Reports the worst-case residual
 * sync error over the final second and exits non-zero if it exceeds the bound — so it doubles
 * as a regression check (registered as a ctest).
 *
 * Next steps on this harness: slot claiming, then master-failover self-heal.
 */
#include "omi/beacon.h"
#include "omi/timesync.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

#define NODES        4
#define SIM_MS       5000
#define BEACON_MS    100
#define MASTER       0        /* index of the lowest-UID node */
#define BEACON_LOSS  0.10
#define JITTER_US    500      /* +/- reception jitter */
#define MEASURE_MS   1000     /* measure error over the final second */
#define ERR_BOUND_US 2000     /* pass threshold */

static uint32_t g_rng = 0xC0FFEEu;

static uint32_t xrand(void)
{
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static int chance(double p)
{
    return ((double)(xrand() % 100000u) / 100000.0) < p;
}

typedef struct {
    uint8_t      uid;
    int64_t      offset_us;   /* fixed clock offset from true time */
    int64_t      skew_ppm;    /* clock drift */
    omi_timesync ts;
} node_t;

/* This node's local clock reading at true time t_us. */
static uint64_t local_clock(const node_t *n, uint64_t t_us)
{
    int64_t drift = (int64_t)t_us * n->skew_ppm / 1000000;
    return (uint64_t)((int64_t)t_us + drift + n->offset_us);
}

int main(void)
{
    node_t nodes[NODES];
    for (int i = 0; i < NODES; i++) {
        nodes[i].uid = (uint8_t)(i + 1);
        nodes[i].offset_us = (int64_t)(xrand() % 40000u) - 20000;  /* +/-20 ms */
        nodes[i].skew_ppm  = (int64_t)(xrand() % 101u) - 50;       /* +/-50 ppm */
        omi_timesync_init(&nodes[i].ts);
    }

    int64_t max_err[NODES] = {0};

    for (int t_ms = 0; t_ms <= SIM_MS; t_ms++) {
        uint64_t t_us = (uint64_t)t_ms * 1000;

        if (t_ms % BEACON_MS == 0) {
            omi_beacon b = {
                .master_id = nodes[MASTER].uid,
                .epoch = 0,
                .master_time_us = local_clock(&nodes[MASTER], t_us),
            };
            uint8_t wire[OMI_BEACON_WIRE_LEN];
            omi_beacon_encode(&b, wire, sizeof(wire));

            for (int j = 0; j < NODES; j++) {
                if (j == MASTER) {
                    continue;
                }
                if (chance(BEACON_LOSS)) {
                    continue;  /* beacon lost */
                }
                omi_beacon rb;
                if (omi_beacon_decode(wire, sizeof(wire), &rb) != 0) {
                    continue;
                }
                int64_t jitter = (int64_t)(xrand() % (2 * JITTER_US + 1)) - JITTER_US;
                uint64_t local_rx = (uint64_t)((int64_t)local_clock(&nodes[j], t_us) + jitter);
                omi_timesync_on_beacon(&nodes[j].ts, rb.master_time_us, local_rx);
            }
        }

        if (t_ms >= SIM_MS - MEASURE_MS) {
            uint64_t ref = local_clock(&nodes[MASTER], t_us);  /* master's clock is the reference */
            for (int j = 0; j < NODES; j++) {
                if (j == MASTER) {
                    continue;
                }
                uint64_t disc = omi_timesync_now(&nodes[j].ts, local_clock(&nodes[j], t_us));
                int64_t err = (int64_t)disc - (int64_t)ref;
                if (err < 0) {
                    err = -err;
                }
                if (err > max_err[j]) {
                    max_err[j] = err;
                }
            }
        }
    }

    printf("mesh clock-sync: %d nodes, master=uid%u, %d ms, %.0f%% beacon loss, +/-%d us jitter\n",
           NODES, nodes[MASTER].uid, SIM_MS, BEACON_LOSS * 100.0, JITTER_US);

    int64_t worst = 0;
    for (int j = 0; j < NODES; j++) {
        if (j == MASTER) {
            printf("  uid%u: MASTER (reference)\n", nodes[j].uid);
            continue;
        }
        printf("  uid%u: offset=%+lld us skew=%+lld ppm  synced=%d  max_err=%lld us\n",
               nodes[j].uid, (long long)nodes[j].offset_us, (long long)nodes[j].skew_ppm,
               (int)omi_timesync_is_synced(&nodes[j].ts), (long long)max_err[j]);
        if (max_err[j] > worst) {
            worst = max_err[j];
        }
    }

    printf("  worst residual sync error over final %d ms: %lld us (bound %d us) -> %s\n",
           MEASURE_MS, (long long)worst, ERR_BOUND_US, (worst <= ERR_BOUND_US) ? "PASS" : "FAIL");

    return (worst <= ERR_BOUND_US) ? 0 : 1;
}
