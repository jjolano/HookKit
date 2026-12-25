// Which replacement currently owns each target in this process, so that a later
// commit on the same target can chain onto it or be refused as a conflict.

#ifndef HK_CORE_OWNERSHIP_H
#define HK_CORE_OWNERSHIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitPlan.h"

typedef struct {
    bool present;
    void *head_replacement;
    const char *engine_id;
    struct hk_ownership_record *record;
    uint32_t hash;
} hk_ownership_state_t;

// FNV-1a with the high bits folded in, for power-of-two tables.
uint32_t hk_hash_bytes(const void *data, size_t size);

// Held for every write to a target, and by plans across the owner lookup and
// update around it. Analysis and preparation do not take it.
void hk_ownership_lock(void);
void hk_ownership_unlock(void);

void hk_ownership_lookup_locked(const uint8_t *key, size_t key_size,
                                hk_ownership_state_t *out_state);

// `state` is the lookup for this key under the same lock hold. `engine_id` must
// have static lifetime. False when out of memory.
bool hk_ownership_record_locked(const hk_ownership_state_t *state,
                                const uint8_t *key, size_t key_size,
                                const char *engine_id, void *replacement);

// Encodes the target's identity, not the hook's id or replacement, so separate
// consumers of one target meet at the same record. Free *out_key with free().
bool hk_ownership_target_key_copy(const hk_hook_spec_t *spec, uint8_t **out_key,
                                  size_t *out_size);

// Records otherwise last until the process exits.
void hk_ownership_reset_for_testing(void);

#endif // HK_CORE_OWNERSHIP_H
