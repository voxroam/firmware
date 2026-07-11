/*
 * Multi-node mesh simulator — clock sync (step 1) + slot claiming (step 2). Host only.
 *
 * Models N nodes with drifting local clocks, a shared broadcast medium with beacon loss and
 * reception jitter, and one elected master (lowest UID) that emits sync beacons AND arbitrates
 * TDMA slots. Each superframe:
 *   1. master beacons (carrying its clock + the authoritative slot map)
 *   2. non-masters discipline their clock (core omi_timesync) and read their slot from the map
 *   3. unseated nodes contend for a slot (slotted-ALOHA; one success/superframe); master
 *      assigns the lowest free slot (core omi_slotmap)
 *   4. master marks seated owners alive and ages out any that go silent
 *
 * Passes (exit 0) when every node is seated in a distinct slot AND the residual clock-sync
 * error is within bound. Registered as a ctest. Next: master-failover self-heal (step 3).
 */
#include "omi/beacon.h"
#include "omi/timesync.h"
#include "omi/slotmap.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define NODES        4
#define SIM_MS       5000
#define BEACON_MS    100
#define MASTER       0
#define BEACON_LOSS  0.10
#define JITTER_US    500
#define P_CLAIM      0.50    /* per-superframe claim probability for an unseated node */
#define SLOT_TIMEOUT 3       /* superframes of silence before a slot is freed */
#define MEASURE_MS   1000
#define ERR_BOUND_US 2000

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
    int64_t      offset_us;
    int64_t      skew_ppm;
    omi_timesync ts;
    int          my_slot;    /* from the latest beacon, -1 if unseated */
    int          seated_ms;  /* when first seated, -1 if never */
} node_t;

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
        nodes[i].offset_us = (int64_t)(xrand() % 40000u) - 20000;
        nodes[i].skew_ppm  = (int64_t)(xrand() % 101u) - 50;
        omi_timesync_init(&nodes[i].ts);
        nodes[i].my_slot = -1;
        nodes[i].seated_ms = -1;
    }

    /* Master seats itself and is its own time reference. */
    omi_slotmap map;
    omi_slotmap_init(&map);
    omi_slotmap_assign(&map, nodes[MASTER].uid);
    nodes[MASTER].my_slot = 0;
    nodes[MASTER].seated_ms = 0;

    int64_t max_err[NODES] = {0};

    for (int t_ms = 0; t_ms <= SIM_MS; t_ms++) {
        uint64_t t_us = (uint64_t)t_ms * 1000;

        if (t_ms % BEACON_MS == 0) {
            /* 1. Master beacon reflects the map as of the start of this superframe. */
            omi_beacon b;
            memset(&b, 0, sizeof(b));
            b.master_id = nodes[MASTER].uid;
            b.epoch = 0;
            b.master_time_us = local_clock(&nodes[MASTER], t_us);
            memcpy(b.slot_owner, map.owner, OMI_MAX_SLOTS);

            uint8_t wire[OMI_BEACON_WIRE_LEN];
            omi_beacon_encode(&b, wire, sizeof(wire));

            /* 2. Deliver: clock discipline + learn own slot. */
            for (int j = 0; j < NODES; j++) {
                if (j == MASTER || chance(BEACON_LOSS)) {
                    continue;
                }
                omi_beacon rb;
                if (omi_beacon_decode(wire, sizeof(wire), &rb) != 0) {
                    continue;
                }
                int64_t jitter = (int64_t)(xrand() % (2 * JITTER_US + 1)) - JITTER_US;
                uint64_t local_rx = (uint64_t)((int64_t)local_clock(&nodes[j], t_us) + jitter);
                omi_timesync_on_beacon(&nodes[j].ts, rb.master_time_us, local_rx);

                omi_slotmap view;
                omi_slotmap_init(&view);
                memcpy(view.owner, rb.slot_owner, OMI_MAX_SLOTS);
                int s = omi_slotmap_find(&view, nodes[j].uid);
                if (s >= 0 && nodes[j].my_slot < 0) {
                    nodes[j].seated_ms = t_ms;
                }
                nodes[j].my_slot = s;
            }

            /* 3. Contention: unseated synced nodes claim; exactly one success is heard. */
            int claimant = -1, nclaims = 0;
            for (int j = 0; j < NODES; j++) {
                if (j == MASTER || nodes[j].my_slot >= 0) {
                    continue;
                }
                if (omi_timesync_is_synced(&nodes[j].ts) && chance(P_CLAIM)) {
                    claimant = j;
                    nclaims++;
                }
            }
            if (nclaims == 1) {
                omi_slotmap_assign(&map, nodes[claimant].uid);
            }

            /* 4. Liveness: seated owners transmit this superframe; age out the silent. */
            for (int j = 0; j < NODES; j++) {
                omi_slotmap_mark_alive(&map, nodes[j].uid);
            }
            omi_slotmap_age(&map, SLOT_TIMEOUT);
        }

        if (t_ms >= SIM_MS - MEASURE_MS) {
            uint64_t ref = local_clock(&nodes[MASTER], t_us);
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

    printf("mesh sim: %d nodes, master=uid%u, %d ms, %.0f%% beacon loss, +/-%d us jitter\n",
           NODES, nodes[MASTER].uid, SIM_MS, BEACON_LOSS * 100.0, JITTER_US);

    int seated = 0;
    int64_t worst = 0;
    int slot_taken[OMI_MAX_SLOTS] = {0};
    int distinct = 1;
    for (int j = 0; j < NODES; j++) {
        const char *role = (j == MASTER) ? "MASTER" : "node  ";
        printf("  uid%u %s: slot=%d seated@%dms  offset=%+lld us skew=%+lld ppm",
               nodes[j].uid, role, nodes[j].my_slot, nodes[j].seated_ms,
               (long long)nodes[j].offset_us, (long long)nodes[j].skew_ppm);
        if (j != MASTER) {
            printf("  clk_err=%lld us", (long long)max_err[j]);
            if (max_err[j] > worst) {
                worst = max_err[j];
            }
        }
        printf("\n");

        if (nodes[j].my_slot >= 0) {
            seated++;
            if (slot_taken[nodes[j].my_slot]) {
                distinct = 0;
            }
            slot_taken[nodes[j].my_slot] = 1;
        }
    }

    int all_seated = (seated == NODES) && distinct;
    int clock_ok = (worst <= ERR_BOUND_US);
    printf("  seating: %d/%d seated, distinct=%d -> %s\n", seated, NODES, distinct,
           all_seated ? "PASS" : "FAIL");
    printf("  clock  : worst residual %lld us (bound %d) -> %s\n",
           (long long)worst, ERR_BOUND_US, clock_ok ? "PASS" : "FAIL");

    return (all_seated && clock_ok) ? 0 : 1;
}
