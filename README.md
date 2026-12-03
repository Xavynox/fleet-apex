# FLEET APEX

A Geometry Dash performance mod for Geode: it measures the frame, inspects the
level, follows the evidence and changes only what can be proven safe.

The mod lives in `FLEET_APEX/geode-mod/` and targets **Geometry Dash 2.2081**
with **Geode SDK 5.11.1**. Documentation is in `FLEET_APEX/docs/DESIGN.md`;
per-release notes are in `FLEET_APEX/geode-mod/changelog.md`.

## Platforms

| Platform | Package binary | Status |
| --- | --- | --- |
| Android arm64 | `xavynox.fleet-apex.android64.so` | Built and verified in CI |
| Android arm32 | `xavynox.fleet-apex.android32.so` | Built and verified in CI |
| Windows x64 | `xavynox.fleet-apex.dll` | Built and verified in CI |
| macOS (arm64 / x86_64) | `xavynox.fleet-apex.dylib` | Built and verified in CI |
| iOS arm64 | `xavynox.fleet-apex.ios.dylib` | Built and verified in CI |

"Verified" here means the build job inspected the `.geode` package it produced:
its contents, the architecture of the binary it contains (`lipo -archs`), the
Mach-O build platform and minimum version on Apple targets, and the packaged
`mod.json`. It does **not** mean the mod was run on a device.

## What works where

- **Thermal condition.** Android 11 (API 30) and newer read the documented NDK
  thermal status; iOS reads `NSProcessInfo.thermalState`. Both report a
  **condition, not a temperature**. Windows and macOS report
  `THERMAL STATUS: UNAVAILABLE` rather than a guessed value.
- **Process memory.** Read from the OS on Android/Linux (`/proc/self/statm`),
  Windows (`K32GetProcessMemoryInfo`) and Apple targets (`task_info`). It is
  process memory, never Geometry Dash heap memory.
- **GPU time.** Unavailable everywhere until a verified timer backend exists.
- **Unimplemented features are stated, not simulated:** GPU compute filtering,
  batch-filter and particle-render-assist activation, and the particle-allocation
  budget on Android and Windows (the binding is inlined there, so there is no
  safe interception point). The budget is wired on macOS and iOS.

## Builds

CI (`.github/workflows/build.yml`) runs on push:

- host test suites: `profiler`, `level_analyzer`, `bottleneck_classifier`,
  `adaptive_engine`, `performance_engine`, `thermal`, `pipeline_integration`,
  `ui_presentation`, `ui_interaction`, `observability`;
- the engine syntax gate: 16 translation units, `-Wall -Wextra -Werror`;
- platform builds: Android arm64, Android arm32, Windows x64, macOS and iOS
  arm64, each verifying the package it produced;
- a classification job that fails the run when a required job did not succeed.

The iOS job installs the Geode SDK for the exact `mod.json` version, builds
with the documented `-DCMAKE_SYSTEM_NAME=iOS -DGEODE_TARGET_PLATFORM=iOS`
target, and fails unless the package, its binary and its metadata all check
out. It also carries one small, iOS-only workaround: the bindings generated for
GD 2.2081 declare the standalone FMOD entry points on iOS only and never
include `<fmod.hpp>`, so `CMakeLists.txt` force-includes `Geode/Bindings.hpp`
for the bindings target on iOS.

Unverified or unimplemented behaviour is always reported as such: compilation
and package verification are not runtime validation, and no device, GPU-API,
rendering or touch behaviour is claimed by CI.

## Limitations

- No device or in-game verification is performed by CI. Hook delivery,
  notification observers, GPU timing and visual equivalence are runtime
  concerns.
- Object movement is sampled in bounded slices rather than hooked per object.
- Only the diagnostics workload can be reduced under measured thermal pressure;
  nothing that changes the visible frame is automated by default.
