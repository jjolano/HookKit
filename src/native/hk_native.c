#include "hk_native.h"

#include "../internal/HKPointerAuth.h"

#if defined(__arm64__) || defined(__aarch64__)

#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>

bool hk_native_supported(void) {
    return true;
}

// ---- Regions ----

typedef struct {
    vm_address_t start;
    vm_address_t end;
} page_range_t;

// The pages holding [address, address + size). False when empty or when it
// wraps around the address space.
static bool pages_of(const void *address, size_t size, page_range_t *out) {
    const vm_address_t page_mask = (vm_address_t)getpagesize() - 1;
    vm_address_t end;
    if (!address || size == 0 ||
        __builtin_add_overflow((vm_address_t)address, size, &end) ||
        __builtin_add_overflow(end, page_mask, &end)) {
        return false;
    }
    out->start = (vm_address_t)address & ~page_mask;
    out->end = end & ~page_mask;
    return true;
}

typedef struct {
    vm_address_t start;
    vm_address_t end;
    vm_prot_t protection;
} region_t;

// The leaf region that ends after `address`. False when there is none. The
// dyld shared cache is a submap whose parent reports read-only while its leaf
// pages are executable, so descend to the region holding the pages.
static bool region_at(vm_address_t address, region_t *out) {
    natural_t depth = 0;
    for (;;) {
        vm_address_t at = address;
        vm_size_t size = 0;
        vm_region_submap_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
        const kern_return_t result =
            vm_region_recurse_64(mach_task_self(), &at, &size, &depth,
                                 (vm_region_recurse_info_t)&info, &count);
        if (result != KERN_SUCCESS) {
            return false;
        }
        if (!info.is_submap) {
            *out = (region_t){ at, at + size, info.protection };
            return true;
        }
        if (depth >= 64) {
            return false;
        }
        depth++;
    }
}

// The protections every region in the range has. `out_uniform` is whether the
// regions have the same ones. False when part of the range is not mapped.
static bool protection_of(page_range_t range, vm_prot_t *out_common, bool *out_uniform) {
    region_t region;
    if (!region_at(range.start, &region)) {
        return false;
    }
    *out_common = region.protection;
    *out_uniform = true;
    vm_address_t at = range.start;
    while (region.start <= at) {
        *out_uniform &= region.protection == *out_common;
        *out_common &= region.protection;
        at = region.end;
        if (at >= range.end) {
            return true;
        }
        if (!region_at(at, &region)) {
            return false;
        }
    }
    return false;
}

static bool range_has(const void *address, size_t size, vm_prot_t wanted) {
    page_range_t range;
    vm_prot_t common;
    bool uniform;
    return pages_of(address, size, &range) &&
           protection_of(range, &common, &uniform) && (common & wanted) == wanted;
}

bool hk_native_range_readable(const void *address, size_t size) {
    return range_has(address, size, VM_PROT_READ);
}

bool hk_native_range_executable(const void *address, size_t size) {
    return range_has(address, size, VM_PROT_EXECUTE);
}

bool hk_native_range_readable_executable(const void *address, size_t size) {
    return range_has(address, size, VM_PROT_READ | VM_PROT_EXECUTE);
}

// ---- Other threads ----

// Everything called while other threads are paused. dyld binds a function on its
// first call and takes a lock to do so, which a paused thread may be holding.
// Pointers in data are bound when HookKit loads; volatile keeps the compiler
// from calling the function directly after all.
static const volatile struct {
    __typeof__(&task_threads) task_threads;
    __typeof__(&thread_suspend) thread_suspend;
    __typeof__(&thread_resume) thread_resume;
    __typeof__(&mach_port_deallocate) mach_port_deallocate;
    __typeof__(&vm_allocate) vm_allocate;
    __typeof__(&vm_deallocate) vm_deallocate;
    __typeof__(&vm_protect) vm_protect;
    __typeof__(&vm_remap) vm_remap;
    __typeof__(&sys_icache_invalidate) flush_code;
    void *(*copy)(void *, const void *, size_t);
} bound = {
    task_threads, thread_suspend, thread_resume, mach_port_deallocate,
    vm_allocate, vm_deallocate, vm_protect, vm_remap, sys_icache_invalidate, memcpy,
};

typedef struct {
    thread_act_array_t items;
    mach_msg_type_number_t count;
} thread_list_t;

static bool contains(thread_list_t list, thread_act_t thread) {
    for (mach_msg_type_number_t i = 0; i < list.count; i++) {
        if (list.items[i] == thread) {
            return true;
        }
    }
    return false;
}

static void free_threads(thread_list_t list) {
    for (mach_msg_type_number_t i = 0; i < list.count; i++) {
        (void)bound.mach_port_deallocate(mach_task_self(), list.items[i]);
    }
    if (list.items) {
        (void)bound.vm_deallocate(mach_task_self(), (vm_address_t)list.items,
                                  list.count * sizeof(list.items[0]));
    }
}

static void resume_threads(thread_list_t paused, thread_act_t self) {
    for (mach_msg_type_number_t i = 0; i < paused.count; i++) {
        if (paused.items[i] != self) {
            (void)bound.thread_resume(paused.items[i]);
        }
    }
    free_threads(paused);
}

// Until resume_threads, the caller must not take any lock, which rules out
// malloc, logging and calling anything that is not in `bound`. False leaves
// every thread running.
static bool pause_other_threads(thread_act_t self, thread_list_t *out) {
    thread_list_t paused = {0};
    bool found_new = true;
    // A thread that was still running may have started another one meanwhile.
    while (found_new) {
        thread_list_t now = {0};
        if (bound.task_threads(mach_task_self(), &now.items, &now.count) != KERN_SUCCESS) {
            resume_threads(paused, self);
            return false;
        }
        found_new = false;
        // Pausing only fails for a thread that has ended, and so does resuming.
        for (mach_msg_type_number_t i = 0; i < now.count; i++) {
            if (now.items[i] != self && !contains(paused, now.items[i]) &&
                bound.thread_suspend(now.items[i]) == KERN_SUCCESS) {
                found_new = true;
            }
        }
        free_threads(paused);
        paused = now;
    }
    *out = paused;
    return true;
}

// ---- Patching ----

static bool protect(vm_address_t start, vm_size_t size, vm_prot_t protection) {
    return bound.vm_protect(mach_task_self(), start, size, FALSE, protection) ==
           KERN_SUCCESS;
}

// Without VM_PROT_COPY, pages of a signed image cannot become writable at all.
static bool make_writable(vm_address_t start, vm_size_t size) {
    return protect(start, size, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
}

// Regions with different protections could not all be put back by one call.
static bool patchable_range(const void *target, size_t size, page_range_t *out_range,
                            vm_prot_t *out_protection) {
    bool uniform;
    return pages_of(target, size, out_range) &&
           protection_of(*out_range, out_protection, &uniform) && uniform;
}

// arm64e under PPL refuses to make some executable pages writable. Not the first
// choice: it leaves anonymous executable memory in the middle of the image.
static hk_mutation_state_t replace_pages(page_range_t range, vm_prot_t protection,
                                         void *target, const void *data, size_t size) {
    const mach_port_t task = mach_task_self();
    const vm_size_t length = range.end - range.start;
    vm_address_t copy = 0;
    if (bound.vm_allocate(task, &copy, length, VM_FLAGS_ANYWHERE) != KERN_SUCCESS) {
        return HK_MUTATION_NONE;
    }
    bound.copy((void *)copy, (const void *)range.start, length);
    bound.copy((void *)(copy + ((vm_address_t)target - range.start)), data, size);

    hk_mutation_state_t mutation = HK_MUTATION_NONE;
    if (protect(copy, length, protection)) {
        vm_address_t destination = range.start;
        vm_prot_t current, maximum;
        // A failure does not say whether the old mapping is still there.
        mutation = bound.vm_remap(task, &destination, length, 0,
                                  VM_FLAGS_OVERWRITE | VM_FLAGS_FIXED, task, copy, FALSE,
                                  &current, &maximum, VM_INHERIT_NONE) == KERN_SUCCESS
            ? HK_MUTATION_COMPLETE : HK_MUTATION_UNKNOWN;
        // All of the page is new memory, not only the patched bytes.
        bound.flush_code((void *)range.start, length);
    }
    (void)bound.vm_deallocate(task, copy, length);
    return mutation;
}

static hk_mutation_state_t write_pages(page_range_t range, vm_prot_t protection,
                                       void *target, const void *data, size_t size) {
    const vm_size_t length = range.end - range.start;
    if (!make_writable(range.start, length)) {
        return replace_pages(range, protection, target, data, size);
    }
    bound.copy(target, data, size);
    bound.flush_code(target, size);
    return protect(range.start, length, protection) ? HK_MUTATION_COMPLETE
                                                    : HK_MUTATION_UNKNOWN;
}

hk_mutation_state_t hk_native_patch_memory(void *target, const void *data, size_t size) {
    target = (void *)hk_pac_strip_code((uintptr_t)target);
    page_range_t range;
    vm_prot_t protection;
    if (!patchable_range(target, size, &range, &protection)) {
        return HK_MUTATION_NONE;
    }
    // Borrowed from the pthread: no send right to deallocate.
    const thread_act_t self = pthread_mach_thread_np(pthread_self());
    if (self == MACH_PORT_NULL) {
        return HK_MUTATION_NONE;
    }
    hk_mutation_state_t mutation = HK_MUTATION_NONE;
    thread_list_t paused;
    if (pause_other_threads(self, &paused)) {
        mutation = write_pages(range, protection, target, data, size);
        resume_threads(paused, self);
    }
    return mutation;
}

hk_mutation_state_t hk_native_patch_pointer(void *slot, void *value) {
    page_range_t range;
    vm_prot_t protection;
    if ((uintptr_t)slot % sizeof(void *) != 0 ||
        !patchable_range(slot, sizeof(void *), &range, &protection) ||
        !make_writable(range.start, range.end - range.start)) {
        return HK_MUTATION_NONE;
    }
    __atomic_store_n((void **)slot, value, __ATOMIC_RELEASE);
    return protect(range.start, range.end - range.start, protection)
        ? HK_MUTATION_COMPLETE : HK_MUTATION_UNKNOWN;
}

// ---- Trampoline pages ----

// One page per trampoline, so that building one never makes another that is
// already in use writable. A page both writable and executable is no way out:
// vm_protect accepts it, then the first instruction fetch faults.
// ponytail: 16 KB per hook. If that ever matters, map an arena twice through one
// memory object, writable and executable, and test it on an A12 or later.

// Labels the page as belonging to a JIT, which is what a process legitimately
// has anonymous executable memory for.
#if defined(VM_MEMORY_JAVASCRIPT_JIT_EXECUTABLE_ALLOCATOR)
#define PAGE_TAG VM_MAKE_TAG(VM_MEMORY_JAVASCRIPT_JIT_EXECUTABLE_ALLOCATOR)
#else
#define PAGE_TAG VM_MAKE_TAG(VM_MEMORY_APPLICATION_SPECIFIC_1)
#endif

static uintptr_t alloc_page_in(vm_address_t at, vm_address_t end, vm_size_t page) {
    while (at <= end && end - at >= page) {
        region_t region;
        if (region_at(at, &region) && region.start < at + page) {
            if (region.end <= at) {
                return 0;
            }
            at = region.end;
        } else {
            vm_address_t candidate = at;
            if (vm_allocate(mach_task_self(), &candidate, page,
                            VM_FLAGS_FIXED | PAGE_TAG) == KERN_SUCCESS) {
                return candidate;
            }
            at += page;
        }
    }
    return 0;
}

uintptr_t hk_native_reloc_alloc(size_t size, uintptr_t near, size_t *mapped_size) {
    const vm_size_t page = (vm_size_t)getpagesize();
    if (size > page) {
        return 0;
    }
    *mapped_size = page;
    const vm_address_t reach = HK_A64_BRANCH_REACH_BYTES;
    const vm_address_t limit = near + reach;
    uintptr_t found = alloc_page_in((near + page - 1) & ~(page - 1), limit, page);
    if (!found && near > reach) {
        const vm_address_t lowest =
            (near - reach + page - 1) & ~(page - 1);
        const vm_address_t below = near & ~(page - 1);
        if (lowest < below) {
            found = alloc_page_in(lowest, below, page);
        }
    }
    if (found) {
        return found;
    }
    vm_address_t at = 0;
    return vm_allocate(mach_task_self(), &at, page, VM_FLAGS_ANYWHERE | PAGE_TAG) ==
                   KERN_SUCCESS
               ? at : 0;
}

bool hk_native_reloc_seal(uintptr_t page) {
    const vm_size_t size = (vm_size_t)getpagesize();
    if (!protect(page, size, VM_PROT_READ | VM_PROT_EXECUTE)) {
        return false;
    }
    sys_icache_invalidate((void *)page, size);
    return true;
}

bool hk_native_reloc_unprotect(uintptr_t page) {
    return make_writable(page, (vm_size_t)getpagesize());
}

void hk_native_reloc_free(uintptr_t page) {
    (void)vm_deallocate(mach_task_self(), page, (vm_size_t)getpagesize());
}

#else

bool hk_native_supported(void) {
    return false;
}

bool hk_native_range_readable(const void *address, size_t size) {
    (void)address; (void)size;
    return false;
}

bool hk_native_range_executable(const void *address, size_t size) {
    (void)address; (void)size;
    return false;
}

bool hk_native_range_readable_executable(const void *address, size_t size) {
    (void)address; (void)size;
    return false;
}

hk_mutation_state_t hk_native_patch_memory(void *target, const void *data, size_t size) {
    (void)target; (void)data; (void)size;
    return HK_MUTATION_NONE;
}

hk_mutation_state_t hk_native_patch_pointer(void *slot, void *value) {
    (void)slot; (void)value;
    return HK_MUTATION_NONE;
}

uintptr_t hk_native_reloc_alloc(size_t size, uintptr_t near, size_t *mapped_size) {
    (void)size; (void)near; (void)mapped_size;
    return 0;
}

bool hk_native_reloc_seal(uintptr_t page) {
    (void)page;
    return false;
}

bool hk_native_reloc_unprotect(uintptr_t page) {
    (void)page;
    return false;
}

void hk_native_reloc_free(uintptr_t page) {
    (void)page;
}

#endif
