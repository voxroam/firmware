/*
 * TDMA slot assignment — master-arbitrated.
 *
 * The master (which already provides the beacon/timing) holds the authoritative map: one
 * owner UID per slot. Unseated nodes request a slot in a contention window; the master assigns
 * the lowest free slot and advertises ownership in the beacon. A node learns its slot by
 * finding its UID in the advertised map.
 *
 * Fully-distributed claim-and-defend (lower-UID-wins, no master) is an alternative not needed
 * at the 2-8 node scale — the master arbitrating is simpler and deterministic.
 *
 * Liveness: the master resets a slot's idle counter when it hears the owner transmit, and
 * frees a slot whose owner has gone silent past a timeout — the self-heal of membership. A
 * full map rejects a further join explicitly (returns "full"), never silently shares a slot.
 */
#ifndef OMI_SLOTMAP_H
#define OMI_SLOTMAP_H

#include "omi/beacon.h"  /* OMI_MAX_SLOTS */
#include <stdint.h>

#define OMI_SLOT_FREE 0  /* owner value for an unassigned slot (UID 0 is reserved/invalid) */

typedef struct {
    uint8_t  owner[OMI_MAX_SLOTS];
    uint16_t idle[OMI_MAX_SLOTS];  /* superframes since the owner was last heard */
} omi_slotmap;

void omi_slotmap_init(omi_slotmap *m);

/* Master: assign a slot to uid. Returns the slot index (>=0), -1 if the map is full, or
 * -2 if uid is already seated (idempotent). uid must be non-zero. */
int omi_slotmap_assign(omi_slotmap *m, uint8_t uid);

/* Any node: find uid's slot in a map (e.g. one carried by a beacon). Returns index or -1. */
int omi_slotmap_find(const omi_slotmap *m, uint8_t uid);

/* Master: the owner of uid's slot was just heard — reset its idle counter. */
void omi_slotmap_mark_alive(omi_slotmap *m, uint8_t uid);

/* Master: age all owned slots by one superframe; free any idle longer than timeout.
 * Returns the number of slots freed. */
int omi_slotmap_age(omi_slotmap *m, uint16_t timeout);

#endif /* OMI_SLOTMAP_H */
