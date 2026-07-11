#include "omi/beacon.h"
#include "omi/timesync.h"
#include "check.h"

static void test_beacon_roundtrip(void)
{
    omi_beacon b = {
        .master_id = 2,
        .epoch = 7,
        .master_time_us = 0x0102030405060708ull,
        .slot_owner = { 2, 3, 0, 5, 0, 0, 0, 0 },
    };
    uint8_t wire[OMI_BEACON_WIRE_LEN];
    CHECK(omi_beacon_encode(&b, wire, sizeof(wire)) == (int)OMI_BEACON_WIRE_LEN);

    omi_beacon out;
    CHECK(omi_beacon_decode(wire, sizeof(wire), &out) == 0);
    CHECK(out.master_id == b.master_id);
    CHECK(out.epoch == b.epoch);
    CHECK(out.master_time_us == b.master_time_us);
    for (int i = 0; i < OMI_MAX_SLOTS; i++) {
        CHECK(out.slot_owner[i] == b.slot_owner[i]);
    }

    CHECK(omi_beacon_decode(wire, 5, &out) == -2);  /* short buffer rejected */
}

static void test_lock_on_first(void)
{
    omi_timesync ts;
    omi_timesync_init(&ts);
    CHECK(!omi_timesync_is_synced(&ts));

    /* master is 100 ms ahead of local */
    omi_timesync_on_beacon(&ts, 1000000, 900000);
    CHECK(omi_timesync_is_synced(&ts));
    CHECK(omi_timesync_now(&ts, 900000) == 1000000);
}

static void test_converges_under_jitter(void)
{
    omi_timesync ts;
    omi_timesync_init(&ts);

    /* True offset is +100000 us; each beacon carries +/-300 us reception jitter. The EMA
     * should settle near the true offset despite the noise. */
    const int64_t true_offset = 100000;
    for (int i = 0; i < 100; i++) {
        uint64_t local = 900000 + (uint64_t)i * 100000;
        int64_t jitter = (i % 2 == 0) ? 300 : -300;
        uint64_t master = (uint64_t)((int64_t)local + true_offset + jitter);
        omi_timesync_on_beacon(&ts, master, local);
    }

    int64_t est = (int64_t)omi_timesync_now(&ts, 1000000) - 1000000;
    int64_t err = est - true_offset;
    if (err < 0) {
        err = -err;
    }
    CHECK(err < 500);  /* within 500 us of truth after smoothing */
}

int main(void)
{
    test_beacon_roundtrip();
    test_lock_on_first();
    test_converges_under_jitter();
    return TEST_RESULT();
}
