/*
 * Sync beacon — the timing reference the group's TDMA schedule is built on.
 *
 * The elected master (lowest present UID) broadcasts this periodically; every node disciplines
 * its clock to master_time_us (see omi/timesync.h). epoch increments on a master change so
 * receivers can detect a takeover. The occupancy bitmap (slot ownership) will be added when
 * slot claiming lands — this is the timing-only first cut.
 */
#ifndef OMI_BEACON_H
#define OMI_BEACON_H

#include <stdint.h>
#include <stddef.h>

#define OMI_BEACON_WIRE_LEN 13u  /* master_id(1) + epoch(4) + master_time_us(8) */

typedef struct {
    uint8_t  master_id;       /* UID of the beaconing master */
    uint32_t epoch;           /* increments on master change */
    uint64_t master_time_us;  /* master's local clock at send */
} omi_beacon;

/* Serialize (little-endian). Returns OMI_BEACON_WIRE_LEN, or <0 on error. */
int omi_beacon_encode(const omi_beacon *b, uint8_t *buf, size_t cap);

/* Parse. Returns 0 on success, <0 on error (short buffer / null args). */
int omi_beacon_decode(const uint8_t *buf, size_t len, omi_beacon *out);

#endif /* OMI_BEACON_H */
