// Backends as callers see them: enumerating the usable ones and restricting a
// runtime to a caller's list. A backend is one or more engines that share a
// group token.

#include <limits.h>
#include <string.h>
#include <strings.h>

#include "HKRoute.h"
#include "HKRuntimeInternal.h"

static const char *group_token(const hk_engine_capabilities_t *caps) {
    return caps->backend_group ? caps->backend_group : caps->engine_id;
}

hk_status_t hk_runtime_enumerate_backends(hk_runtime_t *runtime,
                                          hk_backend_enumerator_fn enumerator,
                                          void *context) {
    if (!runtime || !enumerator) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    const char *seen[HK_RUNTIME_MAX_ENGINES];
    size_t seen_count = 0;
    for (size_t i = 0; i < runtime->engine_count; i++) {
        const hk_registered_engine_t *registered = &runtime->engines[i];
        const hk_engine_capabilities_t *caps = &registered->engine->capabilities;
        const char *group = group_token(caps);
        size_t s = 0;
        while (s < seen_count && strcmp(seen[s], group) != 0) {
            s++;
        }
        if (s < seen_count || !hk_route_engine_usable(runtime, registered)) {
            continue;
        }
        seen[seen_count++] = group;
        const char *label = caps->display_name ? caps->display_name : group;
        if (!enumerator(context, hk_string_view(group), hk_string_view(label))) {
            break;
        }
    }
    return HK_STATUS_OK;
}

static bool token_names(const char *token, size_t length, const char *name) {
    return strlen(name) == length && strncasecmp(token, name, length) == 0;
}

// Position of the first token naming the engine by group or id, or -1.
static int list_position(const char *list, const hk_engine_capabilities_t *caps) {
    static const char separators[] = ", \t";
    int position = 0;
    for (const char *token = list + strspn(list, separators); *token; position++) {
        const size_t length = strcspn(token, separators);
        // "native" is what 2.x callers still pass for the built-in engines.
        const bool native = token_names(token, length, "native");
        const char *name = native ? "HookKit" : token;
        const size_t name_length = native ? strlen(name) : length;
        if (token_names(name, name_length, group_token(caps)) ||
            token_names(name, name_length, caps->engine_id)) {
            return position;
        }
        token += length;
        token += strspn(token, separators);
    }
    return -1;
}

void hk_runtime_apply_backend_override(hk_runtime_t *runtime,
                                       const char *backend_ids) {
    int positions[HK_RUNTIME_MAX_ENGINES];
    size_t kept = 0;
    for (size_t i = 0; i < runtime->engine_count; i++) {
        const hk_registered_engine_t engine = runtime->engines[i];
        int position = list_position(backend_ids, &engine.engine->capabilities);
        if (position < 0) {
            if (!engine.engine->capabilities.always_eligible) {
                continue;
            }
            position = INT_MAX;
        }
        size_t at = kept++;
        for (; at > 0 && positions[at - 1] > position; at--) {
            positions[at] = positions[at - 1];
            runtime->engines[at] = runtime->engines[at - 1];
        }
        positions[at] = position;
        runtime->engines[at] = engine;
    }
    runtime->engine_count = kept;
}
