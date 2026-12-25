// Keep live patch targets in a separate image from the test runner. HookKit
// temporarily removes execute permission from a target page while writing it and
// pauses every thread but the installer, whose own code must not be on that page.

__attribute__((visibility("default"), noinline))
int hk_live_terminal_target(int value) {
    volatile int result = value;
    result += 5;
    result += 6;
    result += 7;
    result += 8;
    return result;
}

// Separate target for the relocating engine: its entry patch displaces the
// prologue into a trampoline. The branch-free adds keep the patch window in
// the verbatim-copy class the relocator never refuses.
__attribute__((visibility("default"), noinline))
int hk_live_reloc_target(int value) {
    volatile int result = value;
    result += 11; result += 12; result += 13; result += 14;
    result += 15; result += 16; result += 17; result += 18;
    result += 19; result += 20; result += 21; result += 22;
    result += 23; result += 24; result += 25; result += 26;
    return result;
}
