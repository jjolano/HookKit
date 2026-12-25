#include "hk_arm64.h"

#include <string.h>

#define NOP 0xD503201Fu

// Calls may clobber x16 and x17, so no function relies on them at its entry.
#define JUMP_REGISTER 16u
#define LOAD_REGISTER 17u

typedef struct {
    uint32_t mask;
    uint32_t value;
} pattern_t;

static bool matches(uint32_t insn, const pattern_t *patterns, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if ((insn & patterns[i].mask) == patterns[i].value) {
            return true;
        }
    }
    return false;
}

bool hk_arm64_is_terminator(uint32_t insn) {
    static const pattern_t patterns[] = {
        { 0xFFFFFC1Fu, 0xD65F0000u },  // RET Xn
        { 0xFFFFFFFFu, 0xD65F0BFFu },  // RETAA
        { 0xFFFFFFFFu, 0xD65F0FFFu },  // RETAB
        { 0xFFFFFC1Fu, 0xD61F0000u },  // BR Xn
        { 0xFFFFFC1Fu, 0xD61F081Fu },  // BRAAZ Xn
        { 0xFFFFFC1Fu, 0xD61F0C1Fu },  // BRABZ Xn
        { 0xFFFFFC00u, 0xD71F0800u },  // BRAA Xn, Xm
        { 0xFFFFFC00u, 0xD71F0C00u },  // BRAB Xn, Xm
        { 0xFC000000u, 0x14000000u },  // B
    };
    return matches(insn, patterns, sizeof(patterns) / sizeof(patterns[0]));
}

bool hk_arm64_insn_is_trap(uint32_t insn) {
    static const pattern_t patterns[] = {
        { 0xFFE0001Fu, 0xD4200000u },  // BRK
        { 0xFFE0001Fu, 0xD4400000u },  // HLT
        { 0xFFFF0000u, 0x00000000u },  // UDF
    };
    return matches(insn, patterns, sizeof(patterns) / sizeof(patterns[0]));
}

static bool is_adr(uint32_t insn) {
    return (insn & 0x1F000000u) == 0x10000000u;  // ADR or ADRP
}

static bool is_literal_load(uint32_t insn) {
    return (insn & 0x3B000000u) == 0x18000000u;
}

static bool is_literal(uint32_t insn) {
    return is_adr(insn) || is_literal_load(insn);
}

static bool any_insn(const void *window, size_t size, bool (*test)(uint32_t)) {
    const uint32_t *insns = window;
    for (size_t i = 0; i < size / 4; i++) {
        if (test(insns[i])) {
            return true;
        }
    }
    return false;
}

bool hk_arm64_has_early_terminator(const void *window, size_t size) {
    return any_insn(window, size, hk_arm64_is_terminator);
}

bool hk_arm64_has_patch_terminator(const void *window, size_t size) {
    return size > 4 && hk_arm64_has_early_terminator(window, size - 4);
}

bool hk_arm64_has_literal(const void *window, size_t size) {
    return any_insn(window, size, is_literal);
}

// ---- Encoding ----

static uint32_t encode_b(int64_t delta) {
    return 0x14000000u | ((uint32_t)(delta >> 2) & 0x03FFFFFFu);
}

// LDR Xt, #delta
static uint32_t encode_ldr_literal(uint32_t rt, uint32_t delta) {
    return 0x58000000u | (delta / 4u) << 5 | rt;
}

// The value is embedded after two instructions, the second of which must step
// over it.
static size_t emit_literal(uint32_t *out, uint32_t rt, uint32_t second, uint64_t value) {
    out[0] = encode_ldr_literal(rt, 8);
    out[1] = second;
    memcpy(&out[2], &value, sizeof(value));
    return 16;
}

static size_t emit_load(uint32_t *out, uint32_t rt, uint64_t value) {
    return emit_literal(out, rt, encode_b(12), value);
}

static size_t emit_jump(uint32_t *out, uint64_t destination) {
    // Alternating registers keeps the two instructions from being one fixed
    // signature. Chosen by destination, so preparing twice gives the same bytes.
    const uint32_t rn = (destination >> 2) & 1u ? LOAD_REGISTER : JUMP_REGISTER;
    return emit_literal(out, rn, 0xD61F0000u | rn << 5, destination);  // BR Xn
}

size_t hk_arm64_branch_size(uint64_t address, uint64_t destination) {
    const uint64_t delta = destination - address;
    return delta + HK_A64_BRANCH_REACH_BYTES < 2 * HK_A64_BRANCH_REACH_BYTES
        ? 4 : HK_A64_MAX_BRANCH_BYTES;
}

size_t hk_arm64_emit_branch(uint32_t *out, uint64_t address, uint64_t destination) {
    if (hk_arm64_branch_size(address, destination) == 4) {
        out[0] = encode_b((int64_t)(destination - address));
        return 4;
    }
    return emit_jump(out, destination);
}

// ---- Relocation ----

// A signed field of `bits` bits at `shift`.
static uint64_t field(uint32_t insn, unsigned shift, unsigned bits) {
    const uint64_t sign = 1ULL << (bits - 1);
    return (((insn >> shift) & (2 * sign - 1)) ^ sign) - sign;
}

// Where a branch or literal load at `pc` points. False for other instructions.
static bool pc_relative_target(uint32_t insn, uint64_t pc, uint64_t *out_target) {
    uint64_t words;
    if ((insn & 0x7C000000u) == 0x14000000u) {         // B, BL
        words = field(insn, 0, 26);
    } else if ((insn & 0xFF000010u) == 0x54000000u ||  // B.cond
               (insn & 0x7E000000u) == 0x34000000u ||  // CBZ, CBNZ
               is_literal_load(insn)) {
        words = field(insn, 5, 19);
    } else if ((insn & 0x7E000000u) == 0x36000000u) {  // TBZ, TBNZ
        words = field(insn, 5, 14);
    } else {
        return false;
    }
    *out_target = pc + words * 4;
    return true;
}

static size_t relocate_literal_load(uint32_t insn, uint64_t target, uint32_t *out) {
    // By V and opc: the load from [Xn] with the same register and width.
    static const uint32_t loads[2][4] = {
        { 0xB9400000u, 0xF9400000u, 0xB9800000u, 0 },  // W, X, SW
        { 0xBD400000u, 0xFD400000u, 0x3DC00000u, 0 },  // S, D, Q
    };
    const uint32_t opc = insn >> 30;
    const uint32_t is_vector = (insn >> 26) & 1u;
    if (opc == 3 && !is_vector) {
        out[0] = NOP;  // PRFM, only a hint
        return 4;
    }
    if (loads[is_vector][opc] == 0) {
        return 0;
    }
    const size_t size = emit_load(out, LOAD_REGISTER, target);
    out[size / 4] = loads[is_vector][opc] | LOAD_REGISTER << 5 | (insn & 31u);
    return size + 4;
}

static size_t relocate_one(uint32_t insn, uint64_t pc, uint64_t start, uint64_t end,
                           uint32_t *out) {
    if (is_adr(insn)) {
        const uint64_t offset = field(insn, 5, 19) * 4 | ((insn >> 29) & 3u);
        const bool is_page = (insn >> 31) != 0;
        return emit_load(out, insn & 31u,
                         is_page ? (pc & ~0xFFFULL) + offset * 4096 : pc + offset);
    }
    uint64_t target;
    if (!pc_relative_target(insn, pc, &target)) {
        out[0] = insn;
        return 4;
    }
    if (is_literal_load(insn)) {
        return relocate_literal_load(insn, target, out);
    }
    if (target >= start && target < end) {
        return 0;
    }
    if ((insn & 0xFC000000u) == 0x14000000u) {  // B
        return emit_jump(out, target);
    }
    if ((insn & 0xFC000000u) == 0x94000000u) {  // BL
        // The call returns to the instruction that steps over the literal.
        out[0] = encode_ldr_literal(JUMP_REGISTER, 12);
        out[1] = 0xD63F0000u | JUMP_REGISTER << 5;  // BLR
        out[2] = encode_b(12);
        memcpy(&out[3], &target, sizeof(target));
        return 20;
    }
    // Conditional: when taken, skip over a B past the jump.
    const bool is_test = (insn & 0x7E000000u) == 0x36000000u;
    const uint32_t offset_mask = (is_test ? 0x3FFFu : 0x7FFFFu) << 5;
    out[0] = (insn & ~offset_mask) | 2u << 5;
    out[1] = encode_b(20);
    return 8 + emit_jump(&out[2], target);
}

size_t hk_arm64_relocate(const uint32_t *insns, uint64_t address, size_t count,
                         uint32_t *out, size_t capacity) {
    size_t written = 0;
    for (size_t i = 0; i < count; i++) {
        if (capacity - written < HK_A64_MAX_RELOC_BYTES) {
            return 0;
        }
        const size_t size = relocate_one(insns[i], address + i * 4, address,
                                         address + count * 4, out + written / 4);
        if (size == 0) {
            return 0;
        }
        written += size;
    }
    return written;
}
