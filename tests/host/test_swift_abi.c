// _GNU_SOURCE must precede every include: glibc's dlfcn.h only declares
// dladdr/Dl_info under it (Darwin declares them always; inert there).
#define _GNU_SOURCE

// Host-side unit test for the Swift vtable engine (src/native/hk_swift.c)
// against hand-built fake Swift class metadata.
//
// HK_PTRAUTH_TEST supplies simulated PAC on hosts without PAC hardware.

#include "../../src/native/hk_swift.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/native/hk_swift.c"

#define hk_blend_disc(p, x) hk_pac_blend((uintptr_t)(p), (uintptr_t)(x))
#define hk_sign_code(p, d) ((void *)hk_pac_sign_key((uintptr_t)(p), HK_PAC_KEY_IA, (d)))

static bool test_hook_slot(Class cls, uint32_t index, void *replacement, void **original) {
    hk_swift_slot_plan_t plan;
    return hk_swift_prepare_slot(cls, index, &plan) &&
           hk_swift_commit_slot(&plan, replacement, original);
}

static int g_failures = 0;

#define CHECK(cond) do { \
    if(!(cond)) { \
        printf("  FAIL: %s (line %d)\n", #cond, __LINE__); \
        g_failures += 1; \
    } \
} while(0)

static int g_patch_calls = 0;
static void *g_patch_dst = NULL;
static uint8_t g_patch_bytes[8];
static hk_mutation_state_t g_patch_result = HK_MUTATION_COMPLETE;

// Fake hk_native_patch_pointer: records the store instead of touching memory.
hk_mutation_state_t hk_native_patch_pointer(void *slot, void *value) {
    g_patch_calls += 1;
    g_patch_dst = slot;
    memset(g_patch_bytes, 0, sizeof(g_patch_bytes));
    memcpy(g_patch_bytes, &value, sizeof(value) < sizeof(g_patch_bytes) ? sizeof(value) : sizeof(g_patch_bytes));
    return g_patch_result;
}

// Fake swift_demangle: identity copy (the real one returns NULL for
// non-mangled input; identity lets the substring path be driven with ordinary
// C symbol names).
static char *identity_demangle(const char *mangled, size_t length, char *out, size_t *out_size, uint32_t flags) {
    (void)flags;

    if(!mangled || length == 0) {
        return NULL;
    }

    if(out) {
        memcpy(out, mangled, length);
        out[length] = '\0';

        if(out_size) {
            *out_size = length + 1;
        }

        return out;
    }

    char *copy = malloc(length + 1);

    if(!copy) {
        return NULL;
    }

    memcpy(copy, mangled, length);
    copy[length] = '\0';
    return copy;
}

// Global functions so dladdr resolves them through .dynsym. g_code[i] is the
// address the engine signs, stores and compares for slot i.
int fake_a(void);
int fake_b(void);
int fake_c(void);
int fake_d(void);

int fake_a(void) { return 1; }
int fake_b(void) { return 2; }
int fake_c(void) { return 3; }
int fake_d(void) { return 4; }

// Mangled symbol name for the exact-match path.
extern int fake_swift_thing(void) __asm__("$s4test7fakeThingyyF");
int fake_swift_thing(void) { return 9; }

// TargetClassDescriptor replica (offsets must match the engine's constants:
// VTableDescriptorHeader at 0x2C, method descriptors at 0x34).
typedef struct {
    uint32_t flags;             // 0x00
    uint32_t parent;            // 0x04
    uint32_t name;              // 0x08
    uint32_t access_fn;         // 0x0C
    uint32_t metadata_access;   // 0x10
    uint32_t superclass_type;   // 0x14
    uint32_t neg_size;          // 0x18
    uint32_t pos_size;          // 0x1C
    uint32_t num_immediate;     // 0x20
    uint32_t num_fields;        // 0x24
    uint32_t field_vec;         // 0x28
    uint32_t vtable_offset;     // 0x2C
    uint32_t vtable_size;       // 0x30
    struct {
        uint32_t flags;         // 0x00: kind/instance/dynamic/async/extra
        int32_t impl;           // 0x04: self-relative
    } methods[4];               // 0x34
} fake_descriptor_t;

_Static_assert(offsetof(fake_descriptor_t, vtable_offset) == 0x2C, "descriptor VTableOffset at 0x2C");
_Static_assert(offsetof(fake_descriptor_t, vtable_size) == 0x30, "descriptor VTableSize at 0x30");
_Static_assert(offsetof(fake_descriptor_t, methods) == 0x34, "descriptor method array at 0x34");

#define FAKE_METADATA_SIZE  0x100
#define FAKE_VTABLE_WORDS   0x10        // vtable at metadata + 0x80

static uint8_t g_metadata[FAKE_METADATA_SIZE] __attribute__((aligned(16)));
static fake_descriptor_t g_desc;

// Distinct addresses used as slot implementations.
static uint8_t g_code_base[64] __attribute__((aligned(16)));
static void *hk_code_addr(unsigned i) {
    return (void *)(g_code_base + (size_t)i * 16);
}
#define g_code_a hk_code_addr(0)
#define g_code_b hk_code_addr(1)
#define g_code_c hk_code_addr(2)
#define g_code_d hk_code_addr(3)

// The methods each slot points at; slot i <-> methods[i].
static void *const g_fns[4] = { (void *)&fake_a, (void *)&fake_b, (void *)&fake_c, (void *)&fake_d };

static void *slot_ptr(uint32_t index) {
    return (void *)(g_metadata + FAKE_VTABLE_WORDS * 8 + (size_t)index * 8);
}

// Fake hk_native_range_readable: the real one walks Mach VM regions
// (src/native/hk_native.c, iOS-only). mincore(2) reports unmapped pages as
// ENOMEM on Linux but as zero residency bytes on Darwin, so the fake answers
// from the test's own blobs instead.
bool hk_native_range_readable(const void *addr, size_t len) {
    if(!addr || len == 0) {
        return false;
    }

    const char *start = (const char *)addr;
    const char *end = start + len;

    if(end < start) {
        return false;   // overflow
    }

    return (start >= (const char *)g_metadata && end <= (const char *)g_metadata + sizeof(g_metadata))
        || (start >= (const char *)&g_desc && end <= (const char *)&g_desc + sizeof(g_desc));
}

// Build a well-formed blob: a Swift class whose 4 own methods land in slots
// 0..3, each signed with disc = blend(slot, extra) where extra = index + 1.
static void blob_setup(void) {
    memset(g_metadata, 0, sizeof(g_metadata));
    memset(&g_desc, 0, sizeof(g_desc));

    *(uintptr_t *)(g_metadata + 0x20) = 0x2;   // Data
    *(uint32_t *)(g_metadata + 0x3C) = 0x18;                              // ClassAddressPoint (root class)
    *(uintptr_t *)(g_metadata + 0x40) = (uintptr_t)&g_desc;               // Description

    g_desc.flags = 0x80000010u;  // a class with a vtable
    g_desc.vtable_offset = FAKE_VTABLE_WORDS;
    g_desc.vtable_size = 4;

    for(int i = 0; i < 4; i++) {
        g_desc.methods[i].flags = 0x10u | (uint32_t)(i + 1) << 16;
        g_desc.methods[i].impl = (int32_t)((char *)g_fns[i] - (char *)&g_desc.methods[i].impl);

        uintptr_t disc = hk_blend_disc(slot_ptr(i), (uintptr_t)(i + 1));
        *(void **)slot_ptr(i) = hk_sign_code(hk_code_addr((unsigned)i), disc);
    }
}

static void expect_error(int want_errno) {
    CHECK(hk_swift_last_error() == want_errno);
}

static void test_validation(void) {
    printf("validation sequence:\n");

    // Not a Swift class (stable-ABI Data bit 1 clear).
    blob_setup();
    *(uintptr_t *)(g_metadata + 0x20) = 0;
    CHECK(!test_hook_slot((Class)g_metadata, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_NOT_SWIFT);

    // The pre-stable marker alone is not a current Swift class tag.
    blob_setup();
    *(uintptr_t *)(g_metadata + 0x20) = 1;
    CHECK(!test_hook_slot((Class)g_metadata, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_NOT_SWIFT);

    // Artificial/KVO subclass (null Description).
    blob_setup();
    *(uintptr_t *)(g_metadata + 0x40) = 0;
    CHECK(!test_hook_slot((Class)g_metadata, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_NOT_SWIFT);

    // Description not a class descriptor (struct kind).
    blob_setup();
    g_desc.flags = (g_desc.flags & ~0x1Fu) | 17;   // Struct
    CHECK(!test_hook_slot((Class)g_metadata, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_NOT_CLASS_DESCRIPTOR);

    // No vtable.
    blob_setup();
    g_desc.flags &= ~0x80000000u;
    CHECK(!test_hook_slot((Class)g_metadata, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_NO_VTABLE);

    // Generic class.
    blob_setup();
    g_desc.flags |= 0x80;
    CHECK(!test_hook_slot((Class)g_metadata, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_UNSUPPORTED_LAYOUT);

    // Resilient superclass.
    blob_setup();
    g_desc.flags |= 0x20000000;
    CHECK(!test_hook_slot((Class)g_metadata, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_UNSUPPORTED_LAYOUT);

    // Singleton/foreign metadata initialization (shifts the vtable header).
    blob_setup();
    g_desc.flags |= (1u << 16);     // kind-specific bits 0-1 = init kind 1
    CHECK(!test_hook_slot((Class)g_metadata, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_UNSUPPORTED_LAYOUT);

    // Index out of bounds.
    blob_setup();
    CHECK(!test_hook_slot((Class)g_metadata, 4, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_INVALID_INDEX);

    // Async slot.
    blob_setup();
    g_desc.methods[1].flags |= 0x40;
    CHECK(!test_hook_slot((Class)g_metadata, 1, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_UNSUPPORTED_LAYOUT);

    // None of the failures above may have written anything.
    CHECK(g_patch_calls == 0);

    printf("  PASS\n");
}

static void test_hook_by_index(void) {
    printf("hook by index (vtable-base formula + relative impl decode):\n");

    // Hook slot 1; the write must land exactly on (char*)cls + VTableOffset*8
    // + 1*8, and carry the replacement re-signed with blend(slot, extra=2).
    blob_setup();
    g_patch_calls = 0;
    void *orig = NULL;

    CHECK(test_hook_slot((Class)g_metadata, 1, g_code_c, &orig));
    CHECK(g_patch_calls == 1);
    CHECK(g_patch_dst == slot_ptr(1));
    CHECK(orig == hk_sign_code(g_code_b, 0));

    uintptr_t disc = hk_blend_disc(slot_ptr(1), 2);
    void *want = hk_sign_code(g_code_c, disc);
    CHECK(memcmp(g_patch_bytes, &want, sizeof(want)) == 0);

    // The engine must not have touched the other slots.
    CHECK(*(void **)slot_ptr(0) == hk_sign_code(g_code_a, hk_blend_disc(slot_ptr(0), 1)));
    CHECK(*(void **)slot_ptr(2) == hk_sign_code(g_code_c, hk_blend_disc(slot_ptr(2), 3)));

    // Hook slot 0 as well (multiple independent hooks in one class).
    g_patch_calls = 0;
    orig = NULL;

    CHECK(test_hook_slot((Class)g_metadata, 0, g_code_d, &orig));
    CHECK(g_patch_calls == 1);
    CHECK(g_patch_dst == slot_ptr(0));
    CHECK(orig == hk_sign_code(g_code_a, 0));

    for (g_patch_result = HK_MUTATION_NONE; g_patch_result <= HK_MUTATION_UNKNOWN; g_patch_result++) {
        blob_setup();
        hk_swift_slot_plan_t plan;
        CHECK(hk_swift_prepare_slot((Class)g_metadata, 1, &plan));
        g_patch_calls = 0;
        CHECK(hk_swift_commit_slot(&plan, g_code_c, &orig) ==
              (g_patch_result == HK_MUTATION_COMPLETE));
        CHECK(orig == hk_sign_code(g_code_b, 0) && g_patch_calls == 1);
        CHECK(!hk_swift_commit_slot(&plan, g_code_c, &orig));
        CHECK(g_patch_calls == (g_patch_result == HK_MUTATION_NONE ? 2 : 1));
    }
    g_patch_result = HK_MUTATION_COMPLETE;
    printf("  PASS\n");
}

static void test_self_check(void) {
    printf("pre-write PAC self-check:\n");

    // Tampered discriminator must be refused before writing.
    blob_setup();
    uintptr_t tampered = hk_blend_disc(slot_ptr(1), 2 ^ 1);
    *(void **)slot_ptr(1) = hk_sign_code(g_code_b, tampered);
    g_patch_calls = 0;

    CHECK(!test_hook_slot((Class)g_metadata, 1, g_code_c, NULL));
    expect_error(HK_SWIFT_ERR_PAC_MISMATCH);
    CHECK(g_patch_calls == 0);

    printf("  PASS\n");
}

static void test_unreadable(void) {
    printf("unreadable class/descriptor ranges:\n");

    // Bogus non-NULL class pointer must fail before any dereference.
    blob_setup();
    CHECK(!test_hook_slot((Class)(uintptr_t)0x1, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_UNREADABLE);

    uint32_t index = 99;
    CHECK(!hk_swift_find_slot((Class)(uintptr_t)0x1, "fake_a", HK_SWIFT_NAME_MANGLED_EXACT,
                              true, &index));
    expect_error(HK_SWIFT_ERR_UNREADABLE);

    // Unmapped Description fails on the descriptor path.
    blob_setup();
    *(uintptr_t *)(g_metadata + 0x40) = 0x1;
    CHECK(!test_hook_slot((Class)g_metadata, 0, g_code_a, NULL));
    expect_error(HK_SWIFT_ERR_UNREADABLE);

    // None of the failures above may have written anything.
    CHECK(g_patch_calls == 0);

    printf("  PASS\n");
}

static void share_implementation(uint32_t slot, int (*function)(void)) {
    g_desc.methods[slot].impl =
        (int32_t)((char *)function - (char *)&g_desc.methods[slot].impl);
}

// The slot found, or -1.
static int find(const char *name, hk_swift_name_kind_t kind, bool require_unique) {
    uint32_t index = 99;
    return hk_swift_find_slot((Class)g_metadata, name, kind, require_unique, &index)
        ? (int)index : -1;
}

static void test_find_by_name(void) {
    printf("find slot by name:\n");
    const hk_swift_name_kind_t exact = HK_SWIFT_NAME_MANGLED_EXACT;
    const hk_swift_name_kind_t part = HK_SWIFT_NAME_DEMANGLED_SUBSTRING;

    blob_setup();
    share_implementation(3, fake_swift_thing);
    CHECK(find("ake_c", part, true) == 2);
    CHECK(find("no_such_method", part, true) == -1);
    expect_error(HK_SWIFT_ERR_NOT_FOUND);

    CHECK(find("$s4test7fakeThingyyF", exact, true) == 3);
    CHECK(find("_$s4test7fakeThingyyF", exact, true) == 3);
    CHECK(find("$s4test7noSuchThingyyF", exact, true) == -1);
    expect_error(HK_SWIFT_ERR_NOT_FOUND);

    // The kind decides, whatever the name looks like.
    CHECK(find("$s4test", part, true) == 3);
    CHECK(find("$s4test", exact, true) == -1);
    CHECK(find("ake_c", exact, true) == -1);

    // Only a demangled name needs the demangler. On Apple the process may have one.
    hk_swift_demangle = NULL;
#if !defined(__APPLE__)
    CHECK(find("ake_c", part, true) == -1);
    expect_error(HK_SWIFT_ERR_UNSUPPORTED);
#endif
    CHECK(find("$s4test7fakeThingyyF", exact, true) == 3);
    hk_swift_demangle = identity_demangle;

    // Several matches, of either kind.
    blob_setup();
    share_implementation(3, fake_b);
    CHECK(find("fake_b", part, true) == -1);
    expect_error(HK_SWIFT_ERR_AMBIGUOUS);
    CHECK(find("fake_b", exact, true) == -1);
    expect_error(HK_SWIFT_ERR_AMBIGUOUS);
    CHECK(find("fake_b", part, false) == 1);
    CHECK(find("fake_b", exact, false) == 1);
    CHECK(find("no_such_method", part, false) == -1);
    expect_error(HK_SWIFT_ERR_NOT_FOUND);

    printf("  PASS\n");
}

int main(void) {
    hk_swift_demangle = identity_demangle;

    test_validation();
    test_unreadable();
    test_hook_by_index();
    test_self_check();
    test_find_by_name();

    if(g_failures) {
        printf("%d check(s) FAILED\n", g_failures);
        return 1;
    }

    printf("all swift ABI tests passed\n");
    return 0;
}
