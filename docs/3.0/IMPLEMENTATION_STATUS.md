# HookKit 3.0 — Implementation Status

HookKit 3 ships the native `hk_*` runtime API and a reduced Objective-C
compatibility facade. `HKSubstitutor` remains exported with exactly the
surface Shadow 3.7.6 uses: type discovery/selection, `initLibraries`,
batching, message/function hooks, and image/symbol lookup. Current Shadow
uses the C 3.0 API directly. The v1 module classes, Modulous loading,
category/strategy routing, memory and Swift facade selectors, and the old
provider-call compatibility shim are removed. Historical ABI snapshot
fixtures and comparison tooling are intentionally absent.

Supported release lanes remain independent of that API cleanup:

- `rootful-legacy`: iOS 9–13, armv7/armv7s/arm64/old-ABI arm64e.
- `rootful-modern`: iOS 14+, arm64/arm64e.
- `rootless` and `roothide`: iOS 15+, arm64/arm64e.

The release checks are `make test`, each `./build.sh` lane, and
`tools/release/check_exports.sh`. They cover current public-header compilation,
package/linker compatibility, and exact current exports; compatibility device
smokes live in `tests/device/`. No release check claims to compare historical
selector or type-encoding snapshots. Historical milestone detail lives in Git.
