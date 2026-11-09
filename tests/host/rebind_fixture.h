// Shared synthetic rebind image: load commands, a __got with two slots both
// binding "_malloc", and __LINKEDIT holding the symbol/indirect tables at
// translated offsets.
//
//   commands   [32,360)
//   __got      img+0x180, 2 slots            (__DATA vmaddr V+0x180)
//   nlist      img+0x240   strings img+0x260   indirect img+0x280

#ifndef HK_TEST_REBIND_FIXTURE_H
#define HK_TEST_REBIND_FIXTURE_H

#include <stdint.h>
#include <string.h>

#include "../../src/resolvers/HKMachO.h"
#include "test_fixtures.h"

#define V_BASE      0x100000000ull
#define IMG_SIZE    0x600u
#define GOT_OFF     0x180u
#define NLIST_OFF   0x240u
#define STR_OFF     0x260u
#define INDIR_OFF   0x280u
#define ORIGINAL    0xAAAA0001ull

static inline void hk_test_build_rebind_image(uint8_t *img) {
    memset(img, 0, IMG_SIZE);
    const uint32_t seg_data = 32, sect = 104, seg_le = 184;
    const uint32_t symtab = 256, dysym = 280;

    put_u32(img, 0, HK_MH_MAGIC_64);
    put_u32(img, 16, 4);
    put_u32(img, 20, 152 + 72 + 24 + 80);

    put_u32(img, seg_data, HK_LC_SEGMENT_64);
    put_u32(img, seg_data + 4, 152);
    memcpy(img + seg_data + 8, "__DATA", 6);
    put_u64(img, seg_data + 24, V_BASE + GOT_OFF);
    put_u32(img, seg_data + 64, 1);

    memcpy(img + sect, "__got", 5);
    memcpy(img + sect + 16, "__DATA", 6);
    put_u64(img, sect + 32, V_BASE + GOT_OFF);
    put_u64(img, sect + 40, 16);
    put_u32(img, sect + 64, HK_S_NON_LAZY_SYMBOL_POINTERS);
    put_u32(img, sect + 68, 0);

    // __LINKEDIT vmaddr - fileoff = V+0x240-0x40, so linkedit_base = img+0x200
    // and the table offsets below land where they are written.
    put_u32(img, seg_le, HK_LC_SEGMENT_64);
    put_u32(img, seg_le + 4, 72);
    memcpy(img + seg_le + 8, "__LINKEDIT", 10);
    put_u64(img, seg_le + 24, V_BASE + 0x240);
    put_u64(img, seg_le + 32, 0x400);
    put_u64(img, seg_le + 40, 0x40);
    put_u64(img, seg_le + 48, 0x400);

    put_u32(img, symtab, HK_LC_SYMTAB);
    put_u32(img, symtab + 4, HK_SYMTAB_COMMAND_SIZE);
    put_u32(img, symtab + 8, 0x40);
    put_u32(img, symtab + 12, 2);
    put_u32(img, symtab + 16, 0x60);
    put_u32(img, symtab + 20, 32);

    put_u32(img, dysym, HK_LC_DYSYMTAB);
    put_u32(img, dysym + 4, HK_DYSYMTAB_COMMAND_SIZE);
    put_u32(img, dysym + 56, 0x80);
    put_u32(img, dysym + 60, 2);

    put_u32(img, NLIST_OFF, 1);
    img[NLIST_OFF + 4] = 0x01;   // "_malloc", N_UNDF|N_EXT
    put_u32(img, NLIST_OFF + 16, 9);
    img[NLIST_OFF + 20] = 0x01;  // "_free"
    memcpy(img + STR_OFF, "\0_malloc\0_free", 15);

    // Both slots bind the same symbol, so one rebind rewrites two sites.
    put_u32(img, INDIR_OFF, 0);
    put_u32(img, INDIR_OFF + 4, 0);

    put_u64(img, GOT_OFF, ORIGINAL);
    put_u64(img, GOT_OFF + 8, ORIGINAL);
}

#endif // HK_TEST_REBIND_FIXTURE_H
