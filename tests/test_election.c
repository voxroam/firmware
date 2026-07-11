#include "omi/election.h"
#include "check.h"

int main(void)
{
    /* Lower UID has the shorter threshold, so it takes over first. */
    CHECK(omi_election_threshold(2, 5, 2) == 9);
    CHECK(omi_election_threshold(3, 5, 2) == 11);
    CHECK(omi_election_threshold(2, 5, 2) < omi_election_threshold(3, 5, 2));

    CHECK(omi_election_should_take_over(2, 9, 5, 2) == true);
    CHECK(omi_election_should_take_over(2, 8, 5, 2) == false);

    /* At the moment uid2 fires (silence 9), uid3 has not yet reached its threshold (11) —
     * it will hear uid2's beacon and stand down. */
    CHECK(omi_election_should_take_over(3, 9, 5, 2) == false);

    return TEST_RESULT();
}
