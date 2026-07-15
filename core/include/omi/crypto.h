/*
 * Group authentication + payload encryption (see firmware/security.md).
 *
 * The binding phrase derives a group identity (UID) and an AES-128 group key via PBKDF2.
 * The key's primary job is AUTHENTICATION / admission control on a public protocol — the
 * AEAD tag is what rejects an injected or tampered packet; confidentiality is secondary.
 *
 * Right-sized to that threat model: static PSK from the phrase, AES-CCM with a truncated
 * (8-byte) tag, no forward secrecy. Uses the PSA Crypto API (mbedTLS 4.x on host, and PSA is
 * available in ESP-IDF's mbedTLS too, so host and device share this code).
 *
 * No fallbacks: a missing/empty phrase or a failed tag returns an error — never a default
 * key, never accepted-unverified data.
 */
#ifndef OMI_CRYPTO_H
#define OMI_CRYPTO_H

#include <stdint.h>
#include <stddef.h>

#define OMI_GROUP_KEY_BYTES 16     /* AES-128 */
#define OMI_AEAD_TAG_BYTES  8      /* truncated CCM tag: payload vs forgery-resistance tradeoff */
#define OMI_KDF_ITERATIONS  10000  /* PBKDF2 stretch — moderate; one-time at join */

typedef struct {
    uint32_t uid;                       /* group identity (collision avoidance, like the ELRS hash) */
    uint8_t  key[OMI_GROUP_KEY_BYTES];  /* AES-128 group key from the binding phrase */
} omi_group;

/* Derive group identity + key from a binding phrase (PBKDF2-HMAC-SHA256 with a deterministic
 * salt, so every node with the same phrase reaches the same key). Returns 0, or <0 on error
 * (empty/NULL phrase, crypto failure). Never yields a default/zero key on error. */
int omi_group_derive(const char *phrase, size_t phrase_len, omi_group *out);

/* Seal (encrypt + authenticate) a payload. AEAD nonce = originator || seq || session, unique
 * per (key, originator, session, seq) — refines security.md's "nonce = seq" twice over: with
 * one shared group key across senders the originator MUST be in the nonce, and with seq
 * restarting at every boot the per-boot session MUST be in it too, or a rebooted node would
 * reuse (key, nonce) pairs. Writes ciphertext||tag to out.
 * Returns len+OMI_AEAD_TAG_BYTES, <0 on error. */
int omi_crypto_seal(const omi_group *g, uint8_t originator, uint16_t session, uint32_t seq,
                    const uint8_t *plaintext, size_t len, uint8_t *out, size_t out_cap);

/* Open (verify + decrypt) ciphertext||tag. Returns plaintext length (>=0), or <0 on
 * authentication failure or error — a failed tag is the caller's signal to count and drop. */
int omi_crypto_open(const omi_group *g, uint8_t originator, uint16_t session, uint32_t seq,
                    const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap);

#endif /* OMI_CRYPTO_H */
