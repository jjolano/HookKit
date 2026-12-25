#ifndef HOOKKIT_BASE_H
#define HOOKKIT_BASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HK_ABI_VERSION_3_0 0x00030000u

// Starts every public structure that may gain fields later. Callers set
// struct_size to the sizeof they were compiled with and struct_version to
// HK_ABI_VERSION_3_0. A structure too small is an invalid argument; fields a
// newer caller has at the end are ignored.
#define HK_STRUCT_HEADER \
    uint32_t struct_size; \
    uint32_t struct_version

// Names a runtime, plan, request, installed hook, mapping or artifact for the
// lifetime of the process. To recognize a hook across launches,
// use its stable_hook_id.
typedef struct {
    uint64_t high;
    uint64_t low;
} hk_id_t;

// Whether the call itself worked, not whether any hook is active: for that, read
// each hook's outcome.
typedef enum {
    HK_STATUS_OK = 0,
    HK_STATUS_INVALID_ARGUMENT,
    HK_STATUS_INVALID_STATE,
    HK_STATUS_OUT_OF_MEMORY,
    HK_STATUS_UNAVAILABLE,
    HK_STATUS_INTERNAL_ERROR,
    HK_STATUS_SHUTTING_DOWN,
} hk_status_t;

// Views passed in are copied, so they need not outlive the call. Views handed
// out belong to the result, report or snapshot they came from.
typedef struct {
    const char *data;
    size_t length;
} hk_string_view_t;

typedef struct {
    const uint8_t *data;
    size_t size;
} hk_bytes_view_t;

#ifdef __cplusplus
}
#endif

#endif // HOOKKIT_BASE_H
