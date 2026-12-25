// The pointer slots an image without chained fixups reaches its imports
// through. LC_DYSYMTAB's indirect symbol table names the symbol of each slot in
// the symbol-pointer sections (__got, __auth_got, __la_symbol_ptr).

#ifndef HK_RESOLVERS_IMPORT_SLOTS_H
#define HK_RESOLVERS_IMPORT_SLOTS_H

#include "HKMachO.h"

typedef struct {
    char sectname[17];
    uintptr_t address;        // of the slot, slide applied
    const char *symbol_name;
} hk_import_slot_t;

// Visits every slot that names a symbol; false stops early. OK without visiting
// any when the image has no such table.
typedef bool (*hk_import_slot_visit_fn)(void *ctx, const hk_import_slot_t *slot);
hk_macho_status_t hk_import_slots_iterate(const hk_macho_image_t *image,
                                          hk_import_slot_visit_fn visit, void *ctx);

#endif // HK_RESOLVERS_IMPORT_SLOTS_H
