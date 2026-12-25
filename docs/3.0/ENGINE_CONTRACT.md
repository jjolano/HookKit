# HookKit 3.0 Engine Contract

The executable contract lives in `src/core/HKEngineInternal.h` and is
enforced by `src/core/HKPlan.c` and `src/core/HKRoute.c`.

Each engine has one `const hk_engine_vtable_t`. `hk_runtime_register_engine` is
the only registration function; the platform in
`src/platform/HKPlatformEngines.c` registers the engines each runtime carries.

- Analysis is read-only.
- Preparation may reserve resources but never mutates the requested target.
  Every successful preparation has exactly one `release` call.
- `revalidate` re-reads the target without writing and reports whether
  it still holds what preparation captured. The core calls it for every
  mandatory member before a domain's first write, and refuses the whole domain
  if one changed. Commit still makes the same check before its own write. Leave
  it NULL only when preparation captures nothing that can go stale.
- Commit publishes the original with `hk_artifact_sink_publish_original` before
  its first write. That fills the cell the replacement reads; the core clears it
  again after `HK_MUTATION_NONE`.
- Commit reports the real mutation state: `HK_MUTATION_NONE`, `COMPLETE`,
  `PARTIAL`, or `UNKNOWN`.
- Another route may be tried only after `HK_MUTATION_NONE`. `PARTIAL` and
  `UNKNOWN` are terminal.
- Engines declare target kinds, reachability, installation context, effects,
  and certified architectures. The planner rejects a candidate that cannot
  satisfy the request.

Automatic routing selects one eligible engine during analysis and commits that
selection. A caller that implements higher-level retry policy must use the
per-hook mutation result, never a generic status code, as its safety gate.

The Objective-C entry route (`objc-entry` / `objc-entry-static`) is a composed
engine: it resolves and revalidates the class/selector, then delegates to the
relocating engine on the resolved IMP. It declares `NONE` and
`CALLABLE_CONTINUATION` originals only, never `DIRECT_PREDECESSOR`, and never
declares an Objective-C metadata mutation. It refuses inherited methods because
the ancestor IMP is shared by every subclass.
