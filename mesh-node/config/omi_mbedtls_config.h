/*
 * Project mbedtls additions — included as MBEDTLS_USER_CONFIG_FILE at the end of ESP-IDF's
 * esp_config.h.
 *
 * Enables the explicit PSA crypto config (stock psa/crypto_config.h), which compiles in PSA
 * PBKDF2-HMAC, AES-CCM, and the AES key type. ESP-IDF's default legacy-derived PSA config
 * omits PBKDF2-HMAC, which core/src/crypto.c requires for binding-phrase key derivation
 * (see firmware/security.md). Verified at compile time by the PSA_WANT guards in crypto.c.
 */
#ifndef OMI_MBEDTLS_CONFIG_H
#define OMI_MBEDTLS_CONFIG_H

#define MBEDTLS_PSA_CRYPTO_CONFIG

#endif /* OMI_MBEDTLS_CONFIG_H */
