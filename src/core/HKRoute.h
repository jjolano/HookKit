// Chooses the engine for a request. Reads state only; never touches a target or
// activates a provider.

#ifndef HK_CORE_ROUTE_H
#define HK_CORE_ROUTE_H

#include "HKRuntimeInternal.h"

// Certified for this runtime's platform and present in this process.
bool hk_route_engine_usable(const hk_runtime_t *runtime,
                            const hk_registered_engine_t *registered);

// The eligible engine achieving the most preferred reach; registration order
// breaks ties. NULL when none is eligible, else *out_reach is what it achieves.
const hk_registered_engine_t *hk_route_select(const hk_runtime_t *runtime,
                                              const hk_hook_spec_t *spec,
                                              hk_reachability_t *out_reach);

#endif // HK_CORE_ROUTE_H
