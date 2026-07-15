#include "omi/crypto.h"
#include "check.h"
#include <string.h>

int main(void)
{
    omi_group g1, g2, other;
    CHECK(omi_group_derive("red-garage-42", 13, &g1) == 0);
    CHECK(omi_group_derive("red-garage-42", 13, &g2) == 0);
    CHECK(omi_group_derive("some-other-phrase", 17, &other) == 0);

    /* Deterministic: same phrase → same uid + key on every node. */
    CHECK(g1.uid == g2.uid);
    CHECK(memcmp(g1.key, g2.key, OMI_GROUP_KEY_BYTES) == 0);
    /* Different phrase → different group (overwhelmingly). */
    CHECK(g1.uid != other.uid);
    CHECK(memcmp(g1.key, other.key, OMI_GROUP_KEY_BYTES) != 0);

    /* No default key: empty/NULL phrase errors out. */
    omi_group junk;
    CHECK(omi_group_derive("", 0, &junk) < 0);
    CHECK(omi_group_derive(NULL, 5, &junk) < 0);

    /* Seal → open roundtrip. */
    uint8_t pt[40];
    for (int i = 0; i < 40; i++) {
        pt[i] = (uint8_t)(i * 3 + 5);
    }
    uint8_t ct[40 + OMI_AEAD_TAG_BYTES];
    int n = omi_crypto_seal(&g1, 3, 0x1234, 100, pt, sizeof(pt), ct, sizeof(ct));
    CHECK(n == (int)sizeof(pt) + OMI_AEAD_TAG_BYTES);

    uint8_t out[40];
    int m = omi_crypto_open(&g1, 3, 0x1234, 100, ct, (size_t)n, out, sizeof(out));
    CHECK(m == (int)sizeof(pt));
    CHECK(memcmp(out, pt, sizeof(pt)) == 0);

    /* Tampered ciphertext → auth failure (the anti-injection property). */
    uint8_t tampered[sizeof(ct)];
    memcpy(tampered, ct, sizeof(ct));
    tampered[0] ^= 0x01;
    CHECK(omi_crypto_open(&g1, 3, 0x1234, 100, tampered, (size_t)n, out, sizeof(out)) < 0);

    /* Wrong nonce (seq, originator, or session) → auth failure. */
    CHECK(omi_crypto_open(&g1, 3, 0x1234, 101, ct, (size_t)n, out, sizeof(out)) < 0);
    CHECK(omi_crypto_open(&g1, 4, 0x1234, 100, ct, (size_t)n, out, sizeof(out)) < 0);
    CHECK(omi_crypto_open(&g1, 3, 0x1235, 100, ct, (size_t)n, out, sizeof(out)) < 0);

    /* Wrong group key → auth failure (rejects a stranger not in the group). */
    CHECK(omi_crypto_open(&other, 3, 0x1234, 100, ct, (size_t)n, out, sizeof(out)) < 0);

    /* The session is IN the nonce: the same (originator, seq) across two boots must not produce
     * the same ciphertext — that reuse is exactly what a restarted seq would otherwise cause. */
    uint8_t ct2[40 + OMI_AEAD_TAG_BYTES];
    int n2 = omi_crypto_seal(&g1, 3, 0x9999, 100, pt, sizeof(pt), ct2, sizeof(ct2));
    CHECK(n2 == n);
    CHECK(memcmp(ct, ct2, (size_t)n) != 0);

    return TEST_RESULT();
}
