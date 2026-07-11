/*
 * Binding-phrase provisioning — SoftAP captive portal (see firmware/security.md → Provisioning).
 *
 * Brings up an open Wi-Fi AP + captive portal so a phone can set the binding phrase, which is
 * stored to NVS. Open AP is the accepted §3 procedural tradeoff (provisioning is a brief,
 * supervised, at-rest, ideally at-home operation) — no hardcoded shared password.
 *
 * The stored phrase is later fed to omi_group_derive (core) to make the group key.
 */
#ifndef OMI_PROVISIONING_H
#define OMI_PROVISIONING_H

#include <stddef.h>
#include <stdbool.h>

/* True if a binding phrase is stored in NVS. */
bool omi_prov_is_configured(void);

/* Load the stored phrase (NUL-terminated) into buf. Returns length (>=0), or <0 if none/error.
 * No default/placeholder phrase is ever returned — an unconfigured node reports it. */
int omi_prov_load_phrase(char *buf, size_t buf_cap);

/* Start the SoftAP + captive portal and run it until a phrase is submitted (then reboots).
 * Blocks the calling task. NVS and the default event loop must be initialized first. */
void omi_prov_start(void);

#endif /* OMI_PROVISIONING_H */
