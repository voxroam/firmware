#include "omi/jitter_buffer.h"
#include "check.h"

static void test_in_order(void)
{
    omi_jitter_buffer jb;
    omi_jitter_init(&jb);

    uint8_t a = 0xAA, b = 0xBB;
    CHECK(omi_jitter_push(&jb, 10, &a, 1) == true);
    CHECK(omi_jitter_push(&jb, 11, &b, 1) == true);

    uint8_t out[OMI_VOICE_MAX_PAYLOAD];
    uint8_t out_len = 0;
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_OK);
    CHECK(out_len == 1 && out[0] == 0xAA);
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_OK);
    CHECK(out[0] == 0xBB);
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_UNDERRUN);
}

static void test_reorder(void)
{
    omi_jitter_buffer jb;
    omi_jitter_init(&jb);

    uint8_t v10 = 10, v11 = 11, v12 = 12;
    CHECK(omi_jitter_push(&jb, 10, &v10, 1) == true);  /* locks next_seq = 10 */
    CHECK(omi_jitter_push(&jb, 12, &v12, 1) == true);  /* arrives before 11 */
    CHECK(omi_jitter_push(&jb, 11, &v11, 1) == true);

    uint8_t out[OMI_VOICE_MAX_PAYLOAD];
    uint8_t out_len = 0;
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_OK && out[0] == 10);
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_OK && out[0] == 11);
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_OK && out[0] == 12);
}

static void test_loss(void)
{
    omi_jitter_buffer jb;
    omi_jitter_init(&jb);

    uint8_t v10 = 10, v12 = 12;
    CHECK(omi_jitter_push(&jb, 10, &v10, 1) == true);
    CHECK(omi_jitter_push(&jb, 12, &v12, 1) == true);  /* 11 never arrives */

    uint8_t out[OMI_VOICE_MAX_PAYLOAD];
    uint8_t out_len = 0;
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_OK && out[0] == 10);
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_LOSS);   /* gap at 11 → conceal */
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_OK && out[0] == 12);
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_UNDERRUN);
}

static void test_reject(void)
{
    omi_jitter_buffer jb;
    omi_jitter_init(&jb);

    uint8_t x = 1;
    uint8_t out[OMI_VOICE_MAX_PAYLOAD];
    uint8_t out_len = 0;

    CHECK(omi_jitter_push(&jb, 10, &x, 1) == true);
    CHECK(omi_jitter_pop(&jb, out, &out_len) == OMI_JB_OK);      /* next_seq now 11 */
    CHECK(omi_jitter_push(&jb, 10, &x, 1) == false);            /* already played */
    CHECK(omi_jitter_push(&jb, 11 + OMI_JB_CAPACITY, &x, 1) == false); /* beyond window */
    CHECK(omi_jitter_push(&jb, 10 + OMI_JB_CAPACITY, &x, 1) == true);  /* last in-window slot */
}

int main(void)
{
    test_in_order();
    test_reorder();
    test_loss();
    test_reject();
    return TEST_RESULT();
}
