#include "hk_native.h"

#include "../internal/HKPointerAuth.h"

#if defined(__arm64__) || defined(__aarch64__)

#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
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

// The first region that ends after `address`. False when there is none.
static bool region_at(vm_address_t address, region_t *out) {
    vm_size_t size = 0;
    vm_region_basic_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    const kern_return_t result =
        vm_region_64(mach_task_self(), &address, &size, VM_REGION_BASIC_INFO_64,
                     (vm_region_info_t)&info, &count, &object);
    if (object != MACH_PORT_NULL) {
        mach_port_deallocate(mach_task_self(), object);
    }
    if (result != KERN_SUCCESS) {
        return false;
    }
    *out = (region_t){ address, address + size, info.protection };
    return true;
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

// ---- Patching ----

static bool protect(vm_address_t start, vm_size_t size, vm_prot_t protection) {
    return vm_protect(mach_task_self(), start, size, FALSE, protection) == KERN_SUCCESS;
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

// arm64e under PPL refuses to make some executable pages writable.
static hk_mutation_state_t replace_pages(page_range_t range, vm_prot_t protection,
                                         void *target, const void *data, size_t size) {
    const mach_port_t task = mach_task_self();
    const vm_size_t length = range.end - range.start;
    vm_address_t copy = 0;
    if (vm_allocate(task, &copy, length, VM_FLAGS_ANYWHERE) != KERN_SUCCESS) {
        return HK_MUTATION_NONE;
    }
    memcpy((void *)copy, (const void *)range.start, length);
    memcpy((void *)(copy + ((vm_address_t)target - range.start)), data, size);

    hk_mutation_state_t mutation = HK_MUTATION_NONE;
    if (protect(copy, length, protection)) {
        vm_address_t destination = range.start;
        vm_prot_t current, maximum;
        // A failure does not say whether the old mapping is still there.
        mutation = vm_remap(task, &destination, length, 0,
                            VM_FLAGS_OVERWRITE | VM_FLAGS_FIXED, task, copy, FALSE,
                            &current, &maximum, VM_INHERIT_NONE) == KERN_SUCCESS
            ? HK_MUTATION_COMPLETE : HK_MUTATION_UNKNOWN;
        sys_icache_invalidate(target, size);
    }
    vm_deallocate(task, copy, length);
    return mutation;
}

hk_mutation_state_t hk_native_patch_memory(void *target, const void *data, size_t size) {
    target = (void *)hk_pac_strip_code((uintptr_t)target);
    page_range_t range;
    vm_prot_t protection;
    if (!patchable_range(target, size, &range, &protection)) {
        return HK_MUTATION_NONE;
    }
    const vm_size_t length = range.end - range.start;
    if (!make_writable(range.start, length)) {
        return replace_pages(range, protection, target, data, size);
    }
    memcpy(target, data, size);
    sys_icache_invalidate(target, size);
    return protect(range.start, length, protection) ? HK_MUTATION_COMPLETE
                                                    : HK_MUTATION_UNKNOWN;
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

uintptr_t hk_native_reloc_alloc(size_t size, uintptr_t near, size_t *mapped_size) {
    const vm_size_t page = (vm_size_t)getpagesize();
    if (size > page) {
        return 0;
    }
    *mapped_size = page;
    // ponytail: only looks above the target. Images and the shared cache leave
    // gaps there; search below too if a target ever has 128 MB of solid
    // mappings above it.
    const vm_address_t limit = near + HK_A64_BRANCH_REACH_BYTES;
    vm_address_t at = (near + page - 1) & ~(page - 1);
    while (at >= near && at < limit && limit - at >= page) {
        region_t region;
        if (region_at(at, &region) && region.start < at + page) {
            at = region.end;
        } else if (vm_allocate(mach_task_self(), &at, page, VM_FLAGS_FIXED | PAGE_TAG) ==
                   KERN_SUCCESS) {
            return at;
        } else {
            at += page;
        }
    }
    at = 0;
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
