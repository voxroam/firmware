/*
 * Sync beacon — the timing reference AND the authoritative slot map.
 *
 * The elected master (lowest present UID) broadcasts this periodically. Nodes discipline their
 * clock to master_time_us (omi/timesync.h) and read slot_owner[] to learn which TDMA slot they
 * own (omi/slotmap.h). epoch increments on a master change so receivers detect a takeover.
 */
#ifndef OMI_BEACON_H
#define OMI_BEACON_H

#include <stdint.h>
#include <stddef.h>

#define OMI_MAX_SLOTS 8   /* one per node, matching the 2-8 node scope */

#define OMI_BEACON_WIRE_LEN (13u + OMI_MAX_SLOTS)  /* master_id(1)+epoch(4)+time(8)+slot_owner(8) */

typedef struct {
    uint8_t  master_id;                  /* UID of the beaconing master */
    uint32_t epoch;                      /* increments on master change */
    uint64_t master_time_us;             /* master's local clock at send */
    uint8_t  slot_owner[OMI_MAX_SLOTS];  /* owner UID per slot, 0 = free */
} omi_beacon;

/* Serialize (little-endian). Returns OMI_BEACON_WIRE_LEN, or <0 on error. */
int omi_beacon_encode(const omi_beacon *b, uint8_t *buf, size_t cap);

/* Parse. Returns 0 on success, <0 on error (short buffer / null args). */
int omi_beacon_decode(const uint8_t *buf, size_t len, omi_beacon *out);

#endif /* OMI_BEACON_H */
