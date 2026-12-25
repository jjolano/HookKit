# HookKit 3.0 Public C ABI

Status: **implemented**. The normative declarations are the headers under
`include/HookKit/`. The compile tests in `tests/host/test_header_compile.c`,
`tests/host/test_header_compile.cpp`, `tests/host/test_header_compile.m` and
`tests/host/test_header_compile.mm` check them in C, C++ and Objective-C. See
`IMPLEMENTATION_STATUS.md` for the release checks.

Companion docs: `ARCHITECTURE.md` and `ENGINE_CONTRACT.md`.

## Headers

| Header | Declares |
| --- | --- |
| `HookKit/HookKit.h` | C umbrella; includes the C headers below, not `HookKitObjC.h` or the 2.x ones |
| `HookKit/HookKitBase.h` | `HK_STRUCT_HEADER`, `HK_ABI_VERSION_3_0`, `hk_id_t`, `hk_status_t`, string and byte views |
| `HookKit/HookKitTargets.h` | target kinds, image selectors, and symbol, address, Objective-C and memory targets |
| `HookKit/HookKitRuntime.h` | runtime configuration, creation, backend enumeration, image refresh and pending drain |
| `HookKit/HookKitPlan.h` | plans, domains, hook specs, plan steps, original slots and installed handles |
| `HookKit/HookKitResults.h` | original requirements, continuation policies, reach and effect masks, constraints, outcomes and hook results |
| `HookKit/HookKitArtifacts.h` | artifact kinds, states, records and snapshots |
| `HookKit/HookKitResolver.h` | symbol lookup, dispatch-slot resolution and slot-index helpers |
| `HookKit/HookKitObjC.h` | typed `Class`/`SEL` target and spec helpers; opt-in |
| `HookKit/HookKitSwift.h` | Swift vtable target and prepare/commit API |
| `HookKit.h`, `HookKit/HookKitLegacyTypes.h` | retained Objective-C `HKSubstitutor` contract; see `LEGACY_ABI.md` |

`HookKitObjC.h` needs the Objective-C runtime and is not part of the C umbrella.
`HookKitSwift.h` covers Swift vtables separately from the plan engines.
`HookKitArtifacts.h` mirrors `metadata/schemas/hookkit-artifact.schema.json`.

The rules below are the ones the headers do not state.

## Original requirement and continuation policy

- `HK_ORIGINAL_NONE`: the replacement never calls prior behavior.
- `HK_ORIGINAL_DIRECT_PREDECESSOR`: an existing predecessor is acceptable: an
  untouched function body after rebinding, a previous IMP, a previous Swift
  slot.
- `HK_ORIGINAL_CALLABLE_CONTINUATION`: a callable ABI-compatible path must
  execute the displaced behavior and continue through the original body. This
  and `DIRECT_PREDECESSOR` are never interchangeable.
- `HK_CONTINUATION_ANY`: direct, static, dynamic or inspected provider-internal
  continuations may be considered.
- `HK_CONTINUATION_NO_DYNAMIC_EXECUTABLE_MEMORY`: only direct or proven-static
  continuations; anonymous or generated executable mappings are forbidden.
- `HK_CONTINUATION_FORBIDDEN`: no relocated stub, static continuation slot,
  branch island, generated trampoline, or provider-internal equivalent.

## Reachability

All required reach bits must be achieved. Never claim entrypoint or saved-pointer
reach from import rebinding, future-image reach without an active future-image
mechanism, or exact image scope when the engine mutates a broader set. If an
engine excludes the replacement-defining image to prevent recursion,
`achieved_reach` reflects that exclusion.

Resolving a C++ vtable or Swift witness slot and hooking that implementation as
an address target achieves `HK_REACH_ENTRYPOINT`, not the table's dispatch
reach. HookKit reports that and never writes those tables.

## Effects and constraints

`HK_CONTINUATION_NO_DYNAMIC_EXECUTABLE_MEMORY` also forbids
`HK_EFFECT_EXECUTABLE_ALLOCATION`, including branch islands. It says nothing about
how the target itself is written: where the kernel refuses to make a code page
writable, HookKit replaces that page with a patched copy.

## Targets

`HK_SYMBOL_NAME_C` tries the supplied spelling first, then the linker-prefixed
form.

An address target that resolves outside its expected image is refused when the
runtime has an image catalog.

The default Objective-C request uses `HK_REACH_OBJC_DISPATCH` and the
metadata-only `objc` engine. Requiring `HK_REACH_ENTRYPOINT` routes to
`objc-entry`, or `objc-entry-static` when new executable memory is forbidden.
That route resolves the same class and selector to the current IMP and hooks the
implementation entry through the relocating engine, covering direct IMP calls
that bypass `objc_msgSend`. Dispatch lookup and method metadata are unchanged,
so the achieved reach is `HK_REACH_ENTRYPOINT`, never `HK_REACH_OBJC_DISPATCH`.
The dispatch and entry routes own the same target and do not chain. Entry mode
refuses inherited methods even with `HK_OBJC_ALLOW_INHERITED_OVERRIDE`, because
the ancestor IMP is shared by every subclass.

## Plan stages

`hk_plan_analyze` accepts only `HK_PLAN_DRAFT`, `hk_plan_prepare` only
`HK_PLAN_ANALYZED`, and `hk_plan_commit` only `HK_PLAN_PREPARED` or
`HK_PLAN_PARTIAL`. A partly prepared plan commits the hooks that did prepare.
Any other state returns `HK_STATUS_INVALID_STATE`.

`hk_hook_copy_result()` returns the hook's current result after any stage.

A successor for a target already installed by an earlier plan must commit after
that predecessor. Preparation only captures the current target state, so a
successor prepared before the predecessor commits is refused at commit when the
state no longer matches.

## Artifacts

`metadata/schemas/hookkit-artifact.schema.json` defines the serialized artifact
fields. The C declaration is `include/HookKit/HookKitArtifacts.h`. Reports,
runtime histories and process snapshots hold independent copies.
