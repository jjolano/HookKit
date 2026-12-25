// Runs the real native writer on host buffers with Mach/VM operations replaced.
// The fixture <mach/mach.h> must come first: on macOS pthread.h pulls in the
// real mach headers, whose types would otherwise win and break the stubs.
#define _DEFAULT_SOURCE 1
#ifndef __aarch64__
#define __aarch64__ 1
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <mach/mach.h>
#include <libkern/OSCacheControl.h>
#include <pthread.h>
mach_port_t hk_test_pthread_mach_thread_np(pthread_t);
#define pthread_mach_thread_np hk_test_pthread_mach_thread_np
#include "../../src/native/hk_native.c"
#include "../../src/engines/HKRelocInlineEngine.h"
#include "../../src/engines/HKInlineEngine.h"
#include "../../src/engines/HKMemoryEngine.h"
#include "../../src/engines/HKRebindEngine.h"
#include "../../src/core/HKArtifactLedger.h"

enum failure { OK, PROBE, RESTORE, ALLOCATE, TEMP_SEAL, REMAP, REMAP_OK };
static enum failure failure;
static bool writes_code; // as opposed to a pointer, which pauses nobody
static unsigned restores, remaps, frees;
static unsigned restore_failure_call = 1;
static uintptr_t temporary;
static bool region_submap;
static vm_prot_t leaf_protection = VM_PROT_READ | VM_PROT_EXECUTE;
static vm_prot_t last_restore;

// Thread 1 is the caller. The last one only starts once the others have been
// listed, as if a thread created it just before being paused.
enum { SELF = 1, THREADS = 4 };
static unsigned suspended[THREADS + 1], visible_threads, thread_refs, thread_lists, pauses;
static unsigned failing_list; // which listing of the threads fails, 0 for none
static bool no_self;

static void assert_only_caller_runs(void) {
    for (int i = 1; i <= THREADS; i++) assert(suspended[i] == (i != SELF));
}
static void assert_all_run(void) {
    for (int i = 1; i <= THREADS; i++) assert(suspended[i] == 0);
    assert(thread_refs == 0 && thread_lists == 0);
}
thread_act_t hk_test_pthread_mach_thread_np(pthread_t thread) {
    (void)thread;
    if (no_self) return MACH_PORT_NULL;
    visible_threads = THREADS - 1;
    return SELF;
}
kern_return_t task_threads(mach_port_t task, thread_act_array_t *list, mach_msg_type_number_t *count) {
    (void)task;
    if (failing_list && --failing_list == 0) return KERN_INVALID_ADDRESS;
    *count = visible_threads;
    *list = malloc(visible_threads * sizeof(**list));
    assert(*list);
    for (unsigned i = 0; i < visible_threads; i++) (*list)[i] = (thread_act_t)i + 1;
    thread_refs += visible_threads;
    thread_lists++;
    visible_threads = THREADS;
    return KERN_SUCCESS;
}
kern_return_t thread_suspend(thread_act_t thread) {
    assert(thread != SELF);
    suspended[thread]++; pauses++;
    return KERN_SUCCESS;
}
kern_return_t thread_resume(thread_act_t thread) {
    assert(suspended[thread]);
    suspended[thread]--;
    return KERN_SUCCESS;
}

kern_return_t vm_region_recurse_64(mach_port_t task, vm_address_t *address,
    vm_size_t *size, natural_t *depth, vm_region_recurse_info_t info,
    mach_msg_type_number_t *count) {
    (void)task; (void)address; (void)count;
    if (failure == PROBE) return KERN_INVALID_ADDRESS;
    vm_region_submap_info_data_64_t *region = (void *)info;
    if (region_submap && *depth == 0) {
        region->protection = VM_PROT_READ;
        region->is_submap = 1;
        *size = (vm_size_t)getpagesize() * 4u;
        return KERN_SUCCESS;
    }
    region->protection = leaf_protection;
    region->is_submap = 0;
    *size = (vm_size_t)getpagesize();
    return KERN_SUCCESS;
}
kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t port) {
    (void)task;
    if (port != MACH_PORT_NULL) { assert(thread_refs); thread_refs--; }
    return KERN_SUCCESS;
}
kern_return_t vm_protect(mach_port_t task, vm_address_t address, vm_size_t size,
                         int maximum, vm_prot_t protection) {
    (void)task; (void)size; (void)maximum;
    if (writes_code) assert_only_caller_runs();
    if (!(protection & VM_PROT_WRITE)) last_restore = protection;
    if (protection & VM_PROT_WRITE) {
        if (failure >= ALLOCATE) return KERN_INVALID_ADDRESS;
    } else if (address == temporary) {
        if (failure == TEMP_SEAL) return KERN_INVALID_ADDRESS;
    } else if (++restores == restore_failure_call && failure == RESTORE) {
        return KERN_INVALID_ADDRESS;
    }
    return KERN_SUCCESS;
}
kern_return_t vm_allocate(mach_port_t task, vm_address_t *address, vm_size_t size, int flags) {
    (void)task; (void)flags;
    if (failure == ALLOCATE) return KERN_INVALID_ADDRESS;
    *address = temporary = (uintptr_t)aligned_alloc((size_t)getpagesize(), size);
    assert(*address);
    return KERN_SUCCESS;
}
kern_return_t vm_deallocate(mach_port_t task, vm_address_t address, vm_size_t size) {
    (void)task; (void)size;
    if (address == temporary) temporary = 0;
    else { assert(thread_lists); thread_lists--; }
    free((void *)address);
    return KERN_SUCCESS;
}
kern_return_t vm_remap(mach_port_t task, vm_address_t *dst, vm_size_t size,
    vm_address_t mask, int flags, mach_port_t source_task, vm_address_t src,
    int copy, vm_prot_t *cur, vm_prot_t *max, int inherit) {
    (void)task; (void)mask; (void)flags; (void)source_task; (void)copy;
    (void)cur; (void)max; (void)inherit;
    assert_only_caller_runs();
    remaps++;
    if (failure == REMAP) return KERN_INVALID_ADDRESS;
    memcpy((void *)*dst, (void *)src, size);
    return KERN_SUCCESS;
}
void sys_icache_invalidate(void *address, size_t size) { (void)address; (void)size; }

static hk_mutation_state_t native_write(void *ctx, uintptr_t dst, const uint8_t *src, size_t size) {
    (void)ctx;
    writes_code = true;
    hk_mutation_state_t mutation = hk_native_patch_memory((void *)dst, src, size);
    writes_code = false;
    assert_all_run();
    return mutation;
}
static hk_mutation_state_t native_pointer(void *ctx, uintptr_t dst, uint64_t value) {
    (void)ctx;
    return hk_native_patch_pointer((void *)dst, (void *)(uintptr_t)value);
}
static uintptr_t alloc_backing(void *ctx, size_t size, uintptr_t near, hk_artifact_mapping_t *mapping) {
    (void)near;
    size_t page_size = (size_t)getpagesize();
    assert(size <= page_size);
    uintptr_t page = (uintptr_t)aligned_alloc(page_size, page_size);
    assert(page);
    mapping->kind = *(bool *)ctx ? HK_MAPPING_STATIC_HOOKKIT_SECTION : HK_MAPPING_ANONYMOUS;
    mapping->base = page; mapping->size = page_size;
    return page;
}
static bool seal_backing(void *ctx, uintptr_t page, size_t size) {
    (void)ctx; (void)page; (void)size; return true;
}
static void free_backing(void *ctx, uintptr_t page, size_t size) {
    (void)ctx; (void)size; frees++; free((void *)page);
}

int main(void) {
    const uint32_t body[] = {0xD503201F, 0xD503201F, 0xD503201F, 0xD503201F, 0xD65F03C0};
    uint32_t *target = aligned_alloc((size_t)getpagesize(), (size_t)getpagesize());
    assert(target);
    memset(target, 0, (size_t)getpagesize());
    region_submap = true;
    assert(hk_native_range_readable_executable(target, 4));
    leaf_protection = VM_PROT_READ;
    assert(!hk_native_range_readable_executable(target, 4));
    leaf_protection = VM_PROT_READ | VM_PROT_EXECUTE;
    region_submap = false;
    for (unsigned backing = 0; backing < 2; backing++) {
        bool is_static = backing != 0;
        hk_reloc_engine_ctx_t ctx = {
            .pages = {.alloc = alloc_backing, .seal = seal_backing,
                      .free_page = free_backing, .ctx = &is_static},
            .write = native_write};
        const hk_engine_vtable_t *vtable = is_static ? &hk_static_inline_engine : &hk_reloc_inline_engine;
        for (failure = OK; failure <= REMAP_OK; failure++) {
            region_submap = !is_static && failure == OK;
            memcpy(target, body, sizeof(body)); restores = remaps = frees = 0;
            hk_hook_spec_t spec = {.target_kind = HK_TARGET_FUNCTION_ADDRESS,
                .replacement = (void *)((uintptr_t)target + 64)};
            spec.target.address.address = (uintptr_t)target;
            void *prepared = NULL;
            hk_prepare_diag_t diag = {0};
            assert(vtable->prepare(&ctx, &spec, &prepared, &diag) == HK_PREPARE_OK);
            hk_artifact_ledger_t *ledger = hk_artifact_ledger_create();
            hk_artifact_sink_t sink = {.ledger = ledger};
            assert(vtable->inspect_continuation(&ctx, prepared, &sink.continuation));
            uintptr_t page = sink.continuation.mapping_base;
            hk_mutation_state_t expected = failure == OK || failure == REMAP_OK ? HK_MUTATION_COMPLETE :
                failure == RESTORE || failure == REMAP ? HK_MUTATION_UNKNOWN : HK_MUTATION_NONE;
            assert(vtable->commit(&ctx, &spec, prepared, &sink) == expected);
            if (region_submap) {
                assert(last_restore == (VM_PROT_READ | VM_PROT_EXECUTE));
            }
            assert(temporary == 0);
            assert((target[0] != body[0]) == (failure == OK || failure == RESTORE || failure == REMAP_OK));
            assert(hk_artifact_ledger_count(ledger) == (expected == HK_MUTATION_NONE ? 0u : 2u));
            assert(sink.continuation.readable);
            vtable->release(&ctx, prepared);
            assert(frees == (expected == HK_MUTATION_NONE ? 1u : 0u));
            if (expected != HK_MUTATION_NONE) free((void *)page);
            hk_artifact_ledger_destroy(ledger);
        }
    }
    // Threads that cannot all be paused leave the target alone.
    failure = OK; memcpy(target, body, sizeof(body));
    region_submap = false;
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        failing_list = attempt; no_self = attempt == 0;
        assert(native_write(NULL, (uintptr_t)target, (const uint8_t *)"\1\2\3\4", 4) == HK_MUTATION_NONE);
        assert(memcmp(target, body, sizeof(body)) == 0);
    }
    failing_list = 0; no_self = false;
    // The same real post-store failure must not become NONE in sibling engines.
    failure = RESTORE; restores = 0; memcpy(target, body, sizeof(body));
    hk_inline_plan_t inline_plan;
    assert(hk_inline_prepare((uintptr_t)target, (uintptr_t)target + 64,
        NULL, 0, &inline_plan) == HK_INLINE_OK);
    assert(hk_inline_commit(&inline_plan, native_write, NULL, NULL) == HK_MUTATION_UNKNOWN);
    restores = 0; memcpy(target, body, sizeof(body));
    hk_mempatch_plan_t memory_plan;
    assert(hk_mempatch_prepare((uintptr_t)target, 4, (hk_bytes_view_t){(uint8_t *)body, 4},
        (hk_bytes_view_t){0}, &memory_plan) == HK_MEMPATCH_OK);
    uint32_t replacement = 123;
    assert(hk_mempatch_commit(&memory_plan,
        (hk_bytes_view_t){(uint8_t *)&replacement, 4}, native_write, NULL, NULL) == HK_MUTATION_UNKNOWN);
    assert(target[0] == replacement);
    restores = 0;
    void **slot = (void **)target;
    *slot = NULL;
    pauses = 0;
    assert(hk_native_patch_pointer(slot, target) == HK_MUTATION_UNKNOWN && *slot == target);
    assert(pauses == 0);
    failure = ALLOCATE; restores = 0;
    assert(hk_native_patch_pointer(slot, NULL) == HK_MUTATION_NONE && *slot == target);
    // UNKNOWN on either the first or a later rebind slot cannot be flattened
    // to NONE/PARTIAL, and no following slot may be attempted.
    for (unsigned first = 0; first < 2; first++) {
        failure = RESTORE; restores = 0; restore_failure_call = first ? 1 : 2;
        memset(slot, 0, 3 * sizeof(void *));
        hk_rebind_plan_t *plan = calloc(1, sizeof(*plan) + 3 * sizeof(plan->sites[0]));
        assert(plan);
        plan->count = 3;
        for (unsigned i = 0; i < 3; i++) plan->sites[i].use.address = (uintptr_t)&slot[i];
        hk_artifact_ledger_t *ledger = hk_artifact_ledger_create();
        hk_artifact_sink_t sink = {.ledger = ledger};
        unsigned written = first ? 0u : 1u;
        assert(hk_rebind_commit(plan, target, native_pointer, NULL, &sink) == HK_MUTATION_UNKNOWN);
        assert(slot[0] == target && slot[2] == NULL);
        assert(hk_artifact_ledger_count(ledger) == (first ? 1u : 2u));
        hk_artifact_snapshot_t *snapshot = NULL;
        assert(hk_artifact_snapshot_from_ledger(ledger, &snapshot) == HK_STATUS_OK);
        hk_artifact_t artifact;
        assert(hk_artifact_snapshot_copy_at(snapshot, written, &artifact) == HK_STATUS_OK);
        assert(artifact.state == HK_ARTIFACT_PARTIALLY_APPLIED && !artifact.verified);
        hk_artifact_snapshot_release(snapshot);
        hk_artifact_ledger_destroy(ledger);
        free(plan);
    }
    free(target);
    puts("native write: real store/restore failure, remap uncertainty, no-store refusal, retention, paused threads: PASS");
    return 0;
}
