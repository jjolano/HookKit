// The A64 instructions inline hooking has to understand: branches it emits, and
// those that stop meaning the same when moved to another address.

#ifndef hk_arm64_h
#define hk_arm64_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HK_INTERNAL __attribute__((visibility("hidden")))

// The most one instruction grows to when relocated, and a branch when emitted.
#define HK_A64_MAX_RELOC_BYTES  24
#define HK_A64_MAX_BRANCH_BYTES 16

// How far a single B reaches, in either direction.
#define HK_A64_BRANCH_REACH_BYTES (1ULL << 27)

// Execution never continues past it: RET, BR, their authenticated forms, and B.
HK_INTERNAL bool hk_arm64_is_terminator(uint32_t insn);

// BRK, HLT or UDF. The shared cache fills in private functions with these.
HK_INTERNAL bool hk_arm64_insn_is_trap(uint32_t insn);

// Window scans look at whole instructions only.
HK_INTERNAL bool hk_arm64_has_early_terminator(const void *window, size_t size);
// The same without the last instruction, for a window that will be overwritten:
// ending there, the function still owns every byte of it.
HK_INTERNAL bool hk_arm64_has_patch_terminator(const void *window, size_t size);
// ADR, ADRP, and loads from a literal.
HK_INTERNAL bool hk_arm64_has_literal(const void *window, size_t size);

// Emits a branch that will sit at `address`: one B when it reaches, else 16
// bytes that go through x16 or x17. Both return the size.
HK_INTERNAL size_t hk_arm64_branch_size(uint64_t address, uint64_t destination);
HK_INTERNAL size_t hk_arm64_emit_branch(uint32_t *out, uint64_t address,
                                        uint64_t destination);

// Rewrites `count` instructions from `address` so that they do the same from
// anywhere. Returns the bytes written, or 0 if that is impossible, they do not
// fit, or one branches back into the originals, which are about to be replaced.
HK_INTERNAL size_t hk_arm64_relocate(const uint32_t *insns, uint64_t address,
                                     size_t count, uint32_t *out, size_t capacity);

#endif
