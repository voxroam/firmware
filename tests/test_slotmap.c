#include "omi/slotmap.h"
#include "check.h"

static void test_assign_and_find(void)
{
    omi_slotmap m;
    omi_slotmap_init(&m);

    CHECK(omi_slotmap_find(&m, 5) == -1);   /* nothing seated yet */
    CHECK(omi_slotmap_assign(&m, 5) == 0);  /* lowest free slot */
    CHECK(omi_slotmap_assign(&m, 6) == 1);
    CHECK(omi_slotmap_find(&m, 5) == 0);
    CHECK(omi_slotmap_find(&m, 6) == 1);
    CHECK(omi_slotmap_assign(&m, 5) == -2); /* already seated: idempotent */
    CHECK(omi_slotmap_assign(&m, 0) == -1); /* UID 0 is invalid */
}

static void test_full(void)
{
    omi_slotmap m;
    omi_slotmap_init(&m);
    for (int i = 0; i < OMI_MAX_SLOTS; i++) {
        CHECK(omi_slotmap_assign(&m, (uint8_t)(i + 1)) == i);
    }
    CHECK(omi_slotmap_assign(&m, 99) == -1);  /* full → surfaced, not silently shared */
    CHECK(omi_slotmap_find(&m, 99) == -1);
}

static void test_aging_frees_silent_owner(void)
{
    omi_slotmap m;
    omi_slotmap_init(&m);
    CHECK(omi_slotmap_assign(&m, 7) == 0);

    /* Owner stays alive while heard. */
    for (int i = 0; i < 10; i++) {
        omi_slotmap_mark_alive(&m, 7);
        CHECK(omi_slotmap_age(&m, 3) == 0);
    }
    CHECK(omi_slotmap_find(&m, 7) == 0);

    /* Goes silent → freed after the timeout, and the slot is reusable. */
    int freed = 0;
    for (int i = 0; i < 5; i++) {
        freed += omi_slotmap_age(&m, 3);
    }
    CHECK(freed == 1);
    CHECK(omi_slotmap_find(&m, 7) == -1);
    CHECK(omi_slotmap_assign(&m, 8) == 0);  /* freed slot reused */
}

int main(void)
{
    test_assign_and_find();
    test_full();
    test_aging_frees_silent_owner();
    return TEST_RESULT();
}
