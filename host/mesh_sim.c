/*
 * Multi-node mesh simulator — clock sync (1) + slot claiming (2) + self-heal (3). Host only.
 *
 * Cold-boot: nodes discipline clocks to the master's beacon and claim distinct TDMA slots.
 * Then at FAIL_MS the master (uid1) leaves. The remaining nodes detect the beacon silence,
 * the lowest present UID (uid2) takes over (staggered election), inherits the slot map from
 * its last cached beacon (survivors keep their slots), and the followers re-lock their clocks
 * to the new master. Passes (exit 0) only if, after recovery, exactly the expected master
 * emerged, all survivors are seated in their original slots, the departed node's slot was
 * freed, and clock sync re-converged within bound.
 *
 * Any node can be master, so master logic runs per-node (as it will on device).
 */
#include "omi/beacon.h"
#include "omi/timesync.h"
#include "omi/slotmap.h"
#include "omi/election.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define NODES          4
#define SIM_MS         8000
#define FAIL_MS        4000    /* master uid1 leaves here */
#define BEACON_MS      100
#define BEACON_LOSS    0.10
#define JITTER_US      500
#define P_CLAIM        0.50
#define SLOT_TIMEOUT   3       /* superframes of silence before a slot is freed */
#define ELECT_TIMEOUT  5       /* base beacon-silence superframes before takeover */
#define ELECT_BACKOFF  2       /* per-UID stagger */
#define MEASURE_MS     1000
#define ERR_BOUND_US   2000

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
    int          present;
    omi_timesync ts;
    int          is_master;
    uint32_t     silence;             /* superframes since a beacon was heard */
    uint32_t     epoch;               /* own (master) or last adopted (follower) */
    uint8_t      adopted_master;      /* UID of the master a follower is tracking */
    uint8_t      last_map[OMI_MAX_SLOTS];  /* cached slot owners from last beacon */
    omi_slotmap  map;                 /* authoritative, used when master */
    int          my_slot;
} node_t;

static uint64_t local_clock(const node_t *n, uint64_t t_us)
{
    int64_t drift = (int64_t)t_us * n->skew_ppm / 1000000;
    return (uint64_t)((int64_t)t_us + drift + n->offset_us);
}

static int current_master(const node_t *nodes)
{
    for (int i = 0; i < NODES; i++) {
        if (nodes[i].present && nodes[i].is_master) {
            return i;
        }
    }
    return -1;
}

int main(void)
{
    node_t nodes[NODES];
    for (int i = 0; i < NODES; i++) {
        memset(&nodes[i], 0, sizeof(nodes[i]));
        nodes[i].uid = (uint8_t)(i + 1);
        nodes[i].offset_us = (int64_t)(xrand() % 40000u) - 20000;
        nodes[i].skew_ppm  = (int64_t)(xrand() % 101u) - 50;
        nodes[i].present = 1;
        omi_timesync_init(&nodes[i].ts);
        nodes[i].my_slot = -1;
    }

    /* uid1 starts as master and seats itself. */
    nodes[0].is_master = 1;
    nodes[0].epoch = 0;
    omi_slotmap_init(&nodes[0].map);
    omi_slotmap_assign(&nodes[0].map, nodes[0].uid);
    nodes[0].my_slot = 0;

    int  pre_fail_slot[NODES];
    for (int i = 0; i < NODES; i++) {
        pre_fail_slot[i] = -1;
    }
    int failed = 0;
    int64_t max_err = 0;
    uint8_t recovered_master = 0;

    for (int t_ms = 0; t_ms <= SIM_MS; t_ms++) {
        if (t_ms == FAIL_MS && !failed) {
            for (int i = 0; i < NODES; i++) {
                pre_fail_slot[i] = nodes[i].my_slot;   /* snapshot before the master leaves */
            }
            nodes[0].present = 0;                       /* uid1 departs */
            nodes[0].is_master = 0;
            failed = 1;
        }

        uint64_t t_us = (uint64_t)t_ms * 1000;

        if (t_ms % BEACON_MS == 0) {
            /* 1. Silence tick + staggered election. */
            for (int i = 0; i < NODES; i++) {
                if (!nodes[i].present) {
                    continue;
                }
                if (nodes[i].is_master) {
                    nodes[i].silence = 0;
                    continue;
                }
                nodes[i].silence++;
                if (omi_election_should_take_over(nodes[i].uid, nodes[i].silence,
                                                  ELECT_TIMEOUT, ELECT_BACKOFF)) {
                    nodes[i].is_master = 1;
                    nodes[i].epoch += 1;                       /* new epoch on takeover */
                    omi_slotmap_init(&nodes[i].map);
                    memcpy(nodes[i].map.owner, nodes[i].last_map, OMI_MAX_SLOTS);  /* inherit */
                    if (omi_slotmap_find(&nodes[i].map, nodes[i].uid) < 0) {
                        omi_slotmap_assign(&nodes[i].map, nodes[i].uid);
                    }
                    nodes[i].my_slot = omi_slotmap_find(&nodes[i].map, nodes[i].uid);
                }
            }

            /* 2. Every present master beacons; collect the lowest-UID beacon each node hears. */
            omi_beacon best[NODES];
            int got[NODES];
            for (int j = 0; j < NODES; j++) {
                got[j] = 0;
            }
            for (int m = 0; m < NODES; m++) {
                if (!nodes[m].present || !nodes[m].is_master) {
                    continue;
                }
                omi_beacon b;
                memset(&b, 0, sizeof(b));
                b.master_id = nodes[m].uid;
                b.epoch = nodes[m].epoch;
                b.master_time_us = local_clock(&nodes[m], t_us);
                memcpy(b.slot_owner, nodes[m].map.owner, OMI_MAX_SLOTS);
                uint8_t wire[OMI_BEACON_WIRE_LEN];
                omi_beacon_encode(&b, wire, sizeof(wire));

                for (int j = 0; j < NODES; j++) {
                    if (j == m || !nodes[j].present) {
                        continue;
                    }
                    if (chance(BEACON_LOSS)) {
                        continue;
                    }
                    omi_beacon rb;
                    if (omi_beacon_decode(wire, sizeof(wire), &rb) != 0) {
                        continue;
                    }
                    if (!got[j] || rb.master_id < best[j].master_id) {
                        best[j] = rb;
                        got[j] = 1;
                    }
                }
            }

            /* 3. Adoption: stand down to a lower master, re-lock on a new reference, learn slot. */
            for (int j = 0; j < NODES; j++) {
                if (!nodes[j].present || !got[j]) {
                    continue;
                }
                if (nodes[j].is_master && best[j].master_id < nodes[j].uid) {
                    nodes[j].is_master = 0;  /* a lower UID is master — yield */
                }
                if (nodes[j].is_master) {
                    continue;  /* the master does not discipline to anyone */
                }
                if (best[j].master_id != nodes[j].adopted_master || best[j].epoch != nodes[j].epoch) {
                    omi_timesync_init(&nodes[j].ts);   /* new timeline → re-lock */
                    nodes[j].adopted_master = best[j].master_id;
                    nodes[j].epoch = best[j].epoch;
                }
                int64_t jitter = (int64_t)(xrand() % (2 * JITTER_US + 1)) - JITTER_US;
                uint64_t local_rx = (uint64_t)((int64_t)local_clock(&nodes[j], t_us) + jitter);
                omi_timesync_on_beacon(&nodes[j].ts, best[j].master_time_us, local_rx);

                memcpy(nodes[j].last_map, best[j].slot_owner, OMI_MAX_SLOTS);
                omi_slotmap view;
                omi_slotmap_init(&view);
                memcpy(view.owner, best[j].slot_owner, OMI_MAX_SLOTS);
                nodes[j].my_slot = omi_slotmap_find(&view, nodes[j].uid);
                nodes[j].silence = 0;
            }

            /* 4. Each present master: contention assignment + liveness aging. */
            for (int m = 0; m < NODES; m++) {
                if (!nodes[m].present || !nodes[m].is_master) {
                    continue;
                }
                int claimant = -1, nclaims = 0;
                for (int j = 0; j < NODES; j++) {
                    if (j == m || !nodes[j].present || nodes[j].my_slot >= 0) {
                        continue;
                    }
                    if (omi_timesync_is_synced(&nodes[j].ts) && chance(P_CLAIM)) {
                        claimant = j;
                        nclaims++;
                    }
                }
                if (nclaims == 1) {
                    omi_slotmap_assign(&nodes[m].map, nodes[claimant].uid);
                }
                for (int j = 0; j < NODES; j++) {
                    if (nodes[j].present) {
                        omi_slotmap_mark_alive(&nodes[m].map, nodes[j].uid);
                    }
                }
                omi_slotmap_age(&nodes[m].map, SLOT_TIMEOUT);
            }
        }

        /* Measure survivor clock error against the current master over the final window. */
        if (t_ms >= SIM_MS - MEASURE_MS) {
            int mi = current_master(nodes);
            if (mi >= 0) {
                recovered_master = nodes[mi].uid;
                uint64_t ref = local_clock(&nodes[mi], t_us);
                for (int j = 0; j < NODES; j++) {
                    if (!nodes[j].present || j == mi) {
                        continue;
                    }
                    uint64_t disc = omi_timesync_now(&nodes[j].ts, local_clock(&nodes[j], t_us));
                    int64_t err = (int64_t)disc - (int64_t)ref;
                    if (err < 0) {
                        err = -err;
                    }
                    if (err > max_err) {
                        max_err = err;
                    }
                }
            }
        }
    }

    printf("mesh self-heal sim: %d nodes, master uid1 leaves at %d ms\n", NODES, FAIL_MS);

    int mi = current_master(nodes);
    int survivors_seated = 1, kept_slots = 1;
    for (int j = 0; j < NODES; j++) {
        if (j == 0) {
            printf("  uid%u: DEPARTED (was slot %d)\n", nodes[j].uid, pre_fail_slot[j]);
            continue;
        }
        const char *role = nodes[j].is_master ? "MASTER" : "node  ";
        printf("  uid%u %s: slot=%d (pre-fail %d)  synced=%d\n",
               nodes[j].uid, role, nodes[j].my_slot, pre_fail_slot[j],
               (int)omi_timesync_is_synced(&nodes[j].ts));
        if (nodes[j].present && nodes[j].my_slot < 0) {
            survivors_seated = 0;
        }
        if (nodes[j].present && !nodes[j].is_master && nodes[j].my_slot != pre_fail_slot[j]) {
            kept_slots = 0;  /* survivor should keep its original slot through the handover */
        }
    }

    int uid1_freed = (mi >= 0) && (omi_slotmap_find(&nodes[mi].map, 1) < 0);
    int right_master = (recovered_master == 2);   /* lowest present UID */
    int clock_ok = (max_err <= ERR_BOUND_US);

    printf("  recovery: new master uid%u (expect uid2) -> %s\n", recovered_master,
           right_master ? "PASS" : "FAIL");
    printf("  slots   : survivors seated=%d kept=%d, uid1 slot freed=%d -> %s\n",
           survivors_seated, kept_slots, uid1_freed,
           (survivors_seated && kept_slots && uid1_freed) ? "PASS" : "FAIL");
    printf("  clock   : worst residual after re-lock %lld us (bound %d) -> %s\n",
           (long long)max_err, ERR_BOUND_US, clock_ok ? "PASS" : "FAIL");

    int ok = right_master && survivors_seated && kept_slots && uid1_freed && clock_ok;
    return ok ? 0 : 1;
}
