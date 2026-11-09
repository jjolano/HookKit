// Shared host-test harness. The process-global ownership registry must be
// reset between cases; keeping that convention in one macro stops a new suite
// from silently omitting it and becoming order-dependent.

#ifndef HK_TEST_HARNESS_H
#define HK_TEST_HARNESS_H

#include "../../src/core/HKOwnership.h"

#define RUN_TEST(test) do { hk_ownership_reset_for_testing(); test(); } while (0)

#endif // HK_TEST_HARNESS_H
