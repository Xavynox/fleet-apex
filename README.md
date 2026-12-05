# FLEET APEX

A Geometry Dash performance mod for Geode: it measures the frame, inspects the
level, follows the evidence and changes only what can be proven safe.

The mod lives in `FLEET_APEX/geode-mod/` and targets **Geometry Dash 2.2081**
with **Geode SDK 5.11.1**. Documentation is in `FLEET_APEX/docs/DESIGN.md`;
per-release notes are in `FLEET_APEX/geode-mod/changelog.md`.

Current release: **v0.7.5-beta.1** on `feature/v0.7.5-beta`. This is the
project's first official beta, over the verified v0.7.4 checkpoint. It fixes the
dashboard heading advertising an older release than the installed package (it now
comes from the single build version the HUD footer uses), rejects a non-finite
spike threshold that silently stopped spike classification, and adds one
`[APEX-UI] lifecycle:` diagnostic line per load, pause, resume, exit and
gameplay-frame session-generation change so an unexpected level restart can be
traced. The full host suite is green and all five platform builds are verified in CI
(run 47481592339 on `ebac96e`); no device run has been performed for this
beta, and the release notes say so. The v0.7.5 device validation procedure is
in `FLEET_APEX/docs/DEVICE_VALIDATION_V0.7.5.md`.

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
- **Particle allocation budget.** Wired into
  `CCParticleSystemQuad::initWithTotalParticles` on macOS and iOS; **unavailable**
  on Android and Windows, where the binding is inlined and there is no safe
  interception point. It is OFF on a fresh install, needs an explicit dashboard
  action that discloses the lower visual particle density, and never follows a
  profile, AUTO optimisation or thermal pressure. The dashboard shows the
  configured and runtime cap, the clamped-system count and the requested /
  effective particle totals. Device verification is still outstanding.
- **Unimplemented features are stated, not simulated:** GPU compute filtering,
  batch-filter and particle-render-assist activation.

## Builds

CI (`.github/workflows/build.yml`) runs on push:

- host test suites: `profiler`, `level_analyzer`, `bottleneck_classifier`,
  `adaptive_engine`, `performance_engine`, `thermal`, `pipeline_integration`,
  `ui_presentation`, `ui_interaction`, `observability`;
- the engine syntax gate: 16 translation units, `-Wall -Wextra -Werror`;
- platform builds: Android arm64, Android arm32, Windows x64, macOS and iOS
  arm64, each verifying the package it produced and recording its SHA-256;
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
- The macOS/iOS particle hook compiles, but no device test has verified hook
  delivery or visual density on hardware. The v0.7.1 procedure in
  `FLEET_APEX/docs/DEVICE_VALIDATION_V0.7.1.md` still applies; no device run
  was performed for v0.7.2, v0.7.3 or v0.7.4.
- **Dashboard scrolling and HUD interaction are device-unverified.** Host tests
  prove the placement and gesture decisions (the APEX entry can no longer cover
  the pause-menu column, a second finger is refused, a toggle's rebuild and the
  dashboard open are deferred out of the entry's own touch callback), but no
  Geometry Dash 2.2081 device run has confirmed scroll drag, touch delivery,
  repeated open/close or HUD dragging on hardware. The 17-point in-game
  checklist is `FLEET_APEX/docs/DEVICE_VALIDATION_V0.7.4.md`.
- **No Android ARM64/ARM32, Windows x64 or macOS build was produced in this
  environment.** No Geode SDK, platform toolchain or network is available, so
  the Geode-dependent UI sources were edited but not compiled; only the
  host-compilable engine and pure-logic sources are built and tested here.
