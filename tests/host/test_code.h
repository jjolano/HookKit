#ifndef HK_TEST_CODE_H
#define HK_TEST_CODE_H

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/engines/HKRelocInlineEngine.h"

#define A64_NOP 0xD503201Fu
#define A64_RET 0xD65F03C0u

__attribute__((unused)) static uint32_t *test_code(const uint32_t *insns, size_t count) {
    size_t size = (count * sizeof(*insns) + 15u) & ~(size_t)15u;
    uint32_t *code = aligned_alloc(16, size);
    assert(code);
    memcpy(code, insns, count * sizeof(*insns));
    return code;
}

__attribute__((unused)) static hk_mutation_state_t test_write(void *ctx, uintptr_t address, const uint8_t *data, size_t size) {
    (void)ctx;
    memcpy((void *)address, data, size);
    return HK_MUTATION_COMPLETE;
}
__attribute__((unused)) static hk_mutation_state_t test_refuse_write(void *ctx, uintptr_t address, const uint8_t *data, size_t size) {
    (void)ctx; (void)address; (void)data; (void)size;
    return HK_MUTATION_NONE;
}
typedef struct {
    uint8_t *page;
    uint8_t *supplied_page;
    unsigned alloc_calls, seal_calls, free_calls;
    bool refuse_alloc, refuse_seal;
    hk_mapping_kind_t kind;
} test_pages_t;

__attribute__((unused)) static uintptr_t test_page_alloc(void *ctx, size_t size, uintptr_t near, hk_artifact_mapping_t *mapping) {
    test_pages_t *p = ctx;
    (void)near;
    p->alloc_calls++;
    if (p->refuse_alloc) return 0;
    size_t rounded = (size + 15u) & ~(size_t)15u;
    p->page = p->supplied_page ? p->supplied_page : aligned_alloc(16, rounded);
    assert(p->page);
    memset(p->page, 0, size);
    mapping->kind = p->kind ? p->kind : HK_MAPPING_ANONYMOUS;
    mapping->base = (uintptr_t)p->page;
    mapping->size = rounded;
    return (uintptr_t)p->page;
}
__attribute__((unused)) static bool test_page_seal(void *ctx, uintptr_t page, size_t size) {
    test_pages_t *p = ctx;
    (void)page; (void)size;
    p->seal_calls++;
    return !p->refuse_seal;
}
__attribute__((unused)) static void test_page_free(void *ctx, uintptr_t page, size_t size) {
    test_pages_t *p = ctx;
    (void)size;
    p->free_calls++;
    if ((uint8_t *)page != p->supplied_page) free((void *)page);
    if ((uintptr_t)p->page == page) p->page = NULL;
}
__attribute__((unused)) static hk_reloc_pages_t test_pages(test_pages_t *p) {
    return (hk_reloc_pages_t){test_page_alloc, test_page_seal, test_page_free, p};
}

__attribute__((unused)) static void test_image(uint8_t *hdr, size_t size, uintptr_t base, uint64_t span) {
    memset(hdr, 0, size);
    memcpy(hdr, (uint32_t[]){0xFEEDFACFu}, 4);
    memcpy(hdr + 16, (uint32_t[]){1u, 72u}, 8);
    memcpy(hdr + 32, (uint32_t[]){0x19u, 72u}, 8);
    memcpy(hdr + 40, "__TEXT", 6);
    uint64_t vmaddr = base;
    memcpy(hdr + 56, &vmaddr, 8);
    memcpy(hdr + 64, &span, 8);
}
#endif
