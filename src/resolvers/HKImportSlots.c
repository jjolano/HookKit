#include "HKImportSlots.h"

#include "HKByteOrder.h"

#define POINTER_SIZE 8u
// Entries for slots that need no symbol.
#define INDIRECT_SYMBOL_LOCAL 0x80000000u
#define INDIRECT_SYMBOL_ABS   0x40000000u

typedef struct {
    const uint8_t *indirect;
    uint32_t indirect_count;
    hk_symbol_table_view_t symbols;
    uintptr_t slide;
    hk_import_slot_visit_fn visit;
    void *ctx;
    bool malformed;
} walk_t;

static bool visit_section(void *opaque, uint8_t n_sect,
                          const hk_macho_section_t *section) {
    (void)n_sect;
    walk_t *walk = opaque;
    const uint32_t type = section->flags & HK_SECTION_TYPE;
    if (type != HK_S_NON_LAZY_SYMBOL_POINTERS && type != HK_S_LAZY_SYMBOL_POINTERS) {
        return true;
    }
    const uint64_t slot_count = section->size / POINTER_SIZE;
    if (section->size % POINTER_SIZE != 0 ||
        section->reserved1 > walk->indirect_count ||
        slot_count > walk->indirect_count - section->reserved1) {
        walk->malformed = true;
        return false;
    }
    const uint8_t *entries =
        walk->indirect + (size_t)section->reserved1 * sizeof(uint32_t);
    for (uint64_t i = 0; i < slot_count; i++) {
        const uint32_t index = hk_read_u32(entries + (size_t)i * sizeof(uint32_t));
        if ((index & (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS)) != 0) {
            continue;
        }
        hk_import_slot_t slot = {
            .address = (uintptr_t)(section->addr + i * POINTER_SIZE) + walk->slide,
            .symbol_name = hk_symbol_table_name(&walk->symbols, index),
        };
        if (!slot.symbol_name) {
            walk->malformed = true;
            return false;
        }
        memcpy(slot.sectname, section->sectname, sizeof(slot.sectname));
        if (!walk->visit(walk->ctx, &slot)) {
            return false;
        }
    }
    return true;
}

hk_macho_status_t hk_import_slots_iterate(const hk_macho_image_t *image,
                                          hk_import_slot_visit_fn visit, void *ctx) {
    walk_t walk = { .slide = image->slide, .visit = visit, .ctx = ctx };
    hk_macho_status_t status = hk_macho_symbol_table(image, &walk.symbols);
    if (status == HK_MACHO_OK) {
        status = hk_macho_indirect_symbols(image, &walk.indirect, &walk.indirect_count);
    }
    if (status != HK_MACHO_OK) {
        return status == HK_MACHO_NOT_FOUND ? HK_MACHO_OK : status;
    }
    status = hk_macho_iterate_sections(image, visit_section, &walk);
    return walk.malformed ? HK_MACHO_MALFORMED : status;
}
