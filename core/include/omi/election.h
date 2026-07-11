/*
 * Master election — staggered by UID.
 *
 * When the beacon goes silent (master lost), each node waits base_timeout + uid*uid_backoff
 * superframes before taking over. The lowest present UID reaches its (shorter) threshold first
 * and starts beaconing; higher-UID candidates hear that beacon, reset their silence counter,
 * and never reach their (longer) threshold — so exactly one master emerges without a
 * negotiation round. A higher-UID node that did take over stands down when it hears a
 * lower-UID master (handled by the caller on beacon receipt).
 *
 * Header-only: the rule is pure arithmetic, shared by device and simulator.
 */
#ifndef OMI_ELECTION_H
#define OMI_ELECTION_H

#include <stdint.h>
#include <stdbool.h>

static inline uint32_t omi_election_threshold(uint8_t self_uid, uint32_t base_timeout,
                                              uint32_t uid_backoff)
{
    return base_timeout + (uint32_t)self_uid * uid_backoff;
}

static inline bool omi_election_should_take_over(uint8_t self_uid, uint32_t silence,
                                                 uint32_t base_timeout, uint32_t uid_backoff)
{
    return silence >= omi_election_threshold(self_uid, base_timeout, uid_backoff);
}

#endif /* OMI_ELECTION_H */
