#include "omi/crypto.h"

#include <psa/crypto.h>
#include <string.h>

/* Fail the build loudly if the PSA algorithms this module needs aren't compiled in. Turns a
 * runtime PSA_ERROR_NOT_SUPPORTED (invisible without a board) into a clear compile error. */
#if !defined(PSA_WANT_ALG_PBKDF2_HMAC)
#error "omi crypto needs PSA PBKDF2-HMAC (enable it in the mbedtls PSA config)"
#endif
#if !defined(PSA_WANT_ALG_CCM)
#error "omi crypto needs PSA AES-CCM (enable MBEDTLS_CCM_C / PSA_WANT_ALG_CCM)"
#endif
#if !defined(PSA_WANT_KEY_TYPE_AES)
#error "omi crypto needs PSA AES key type"
#endif

#define OMI_NONCE_BYTES 12
#define OMI_CCM_ALG     PSA_ALG_AEAD_WITH_SHORTENED_TAG(PSA_ALG_CCM, OMI_AEAD_TAG_BYTES)

/* SHA-256 of a domain-separation string followed by the phrase. */
static int sha256_domain(const char *domain, const uint8_t *msg, size_t msg_len, uint8_t out[32])
{
    psa_hash_operation_t h = PSA_HASH_OPERATION_INIT;
    size_t olen = 0;
    if (psa_hash_setup(&h, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        return -1;
    }
    if (psa_hash_update(&h, (const uint8_t *)domain, strlen(domain)) != PSA_SUCCESS ||
        psa_hash_update(&h, msg, msg_len) != PSA_SUCCESS ||
        psa_hash_finish(&h, out, 32, &olen) != PSA_SUCCESS) {
        psa_hash_abort(&h);
        return -1;
    }
    return 0;
}

/* nonce = originator || seq || session, zero-padded. The session (random per boot) is what keeps
 * (key, nonce) unique across reboots: seq restarts at 0 every boot, so without it a rebooted node
 * would re-seal fresh audio under nonces it already used. See omi/crypto.h. */
static void build_nonce(uint8_t originator, uint16_t session, uint32_t seq,
                        uint8_t nonce[OMI_NONCE_BYTES])
{
    memset(nonce, 0, OMI_NONCE_BYTES);
    nonce[0] = originator;
    nonce[1] = (uint8_t)(seq & 0xFFu);
    nonce[2] = (uint8_t)((seq >> 8) & 0xFFu);
    nonce[3] = (uint8_t)((seq >> 16) & 0xFFu);
    nonce[4] = (uint8_t)((seq >> 24) & 0xFFu);
    nonce[5] = (uint8_t)(session & 0xFFu);
    nonce[6] = (uint8_t)((session >> 8) & 0xFFu);
}

/* Import the group key as a volatile PSA key usable for CCM. Device firmware should cache
 * this per group rather than re-import per packet. */
static int import_key(const omi_group *g, psa_key_id_t *kid)
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, OMI_CCM_ALG);
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, OMI_GROUP_KEY_BYTES * 8);
    psa_status_t s = psa_import_key(&attr, g->key, OMI_GROUP_KEY_BYTES, kid);
    psa_reset_key_attributes(&attr);
    return (s == PSA_SUCCESS) ? 0 : -1;
}

int omi_group_derive(const char *phrase, size_t phrase_len, omi_group *out)
{
    if (phrase == NULL || phrase_len == 0 || out == NULL) {
        return -1;
    }
    if (psa_crypto_init() != PSA_SUCCESS) {
        return -2;
    }

    uint8_t salt[32];
    uint8_t uid_hash[32];
    if (sha256_domain("open-mesh-intercom/group-salt/v1", (const uint8_t *)phrase, phrase_len, salt) != 0 ||
        sha256_domain("open-mesh-intercom/group-uid/v1", (const uint8_t *)phrase, phrase_len, uid_hash) != 0) {
        return -3;
    }
    out->uid = (uint32_t)uid_hash[0]
             | ((uint32_t)uid_hash[1] << 8)
             | ((uint32_t)uid_hash[2] << 16)
             | ((uint32_t)uid_hash[3] << 24);

    psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
    psa_status_t s = psa_key_derivation_setup(&op, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_256));
    if (s == PSA_SUCCESS) {
        s = psa_key_derivation_input_integer(&op, PSA_KEY_DERIVATION_INPUT_COST, OMI_KDF_ITERATIONS);
    }
    if (s == PSA_SUCCESS) {
        s = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, salt, sizeof(salt));
    }
    if (s == PSA_SUCCESS) {
        s = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_PASSWORD,
                                           (const uint8_t *)phrase, phrase_len);
    }
    if (s == PSA_SUCCESS) {
        s = psa_key_derivation_output_bytes(&op, out->key, OMI_GROUP_KEY_BYTES);
    }
    psa_key_derivation_abort(&op);
    return (s == PSA_SUCCESS) ? 0 : -4;
}

int omi_crypto_seal(const omi_group *g, uint8_t originator, uint16_t session, uint32_t seq,
                    const uint8_t *plaintext, size_t len, uint8_t *out, size_t out_cap)
{
    if (g == NULL || out == NULL || (len > 0 && plaintext == NULL)) {
        return -1;
    }
    if (out_cap < len + OMI_AEAD_TAG_BYTES) {
        return -2;
    }
    if (psa_crypto_init() != PSA_SUCCESS) {
        return -3;
    }

    psa_key_id_t kid = 0;
    if (import_key(g, &kid) != 0) {
        return -4;
    }

    uint8_t nonce[OMI_NONCE_BYTES];
    build_nonce(originator, session, seq, nonce);

    size_t out_len = 0;
    psa_status_t s = psa_aead_encrypt(kid, OMI_CCM_ALG, nonce, sizeof(nonce),
                                      NULL, 0, plaintext, len, out, out_cap, &out_len);
    psa_destroy_key(kid);
    if (s != PSA_SUCCESS) {
        return -5;
    }
    return (int)out_len;
}

int omi_crypto_open(const omi_group *g, uint8_t originator, uint16_t session, uint32_t seq,
                    const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap)
{
    if (g == NULL || in == NULL || out == NULL) {
        return -1;
    }
    if (in_len < OMI_AEAD_TAG_BYTES) {
        return -2;
    }
    if (out_cap < in_len - OMI_AEAD_TAG_BYTES) {
        return -3;
    }
    if (psa_crypto_init() != PSA_SUCCESS) {
        return -4;
    }

    psa_key_id_t kid = 0;
    if (import_key(g, &kid) != 0) {
        return -5;
    }

    uint8_t nonce[OMI_NONCE_BYTES];
    build_nonce(originator, session, seq, nonce);

    size_t out_len = 0;
    psa_status_t s = psa_aead_decrypt(kid, OMI_CCM_ALG, nonce, sizeof(nonce),
                                      NULL, 0, in, in_len, out, out_cap, &out_len);
    psa_destroy_key(kid);
    if (s != PSA_SUCCESS) {
        return -6;  /* includes PSA_ERROR_INVALID_SIGNATURE — auth failure */
    }
    return (int)out_len;
}
