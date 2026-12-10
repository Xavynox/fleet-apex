# FLEET APEX

A Geometry Dash performance mod for Geode: it measures the frame, inspects the
level, follows the evidence and changes only what can be proven safe.

The mod lives in `FLEET_APEX/geode-mod/` and targets **Geometry Dash 2.2081**
with **Geode SDK 5.11.1**. Documentation is in `FLEET_APEX/docs/DESIGN.md`;
per-release notes are in `FLEET_APEX/geode-mod/changelog.md`.

Current candidate: **v0.7.7** on `feature/v0.7.7-measured-optimization`.
It is **not released, tagged or published**. It builds on the verified v0.7.6
hotfix (dashboard structural-signature fix, benchmark capture isolation) and
adds three real operational modes: **LIGHTWEIGHT** is the fresh-install default
and runs essential frame timing only, **DIAGNOSTIC** is an explicit opt-in that
adds bounded analysis and states its overhead, and **EXPERIMENTAL** additionally
permits individually-consented experimental actions. A mode grants permission,
never consent, and nothing auto-promotes it.

The previous released beta remains **v0.7.5-beta.1** on `feature/v0.7.5-beta`
(CI run 47481592339 on `ebac96e`); Beta 1 is untouched by this work.

**No device measurement exists for v0.7.7.** No FPS gain, ANR fix or budget
reduction is claimed anywhere; the capability audit in
`FLEET_APEX/docs/V0.7.7_CAPABILITY_AUDIT.md` states the truth per feature, and
`FLEET_APEX/docs/V0.7.7_IMPLEMENTATION_REPORT.md` records what was and was not
done.

## Render architecture work (v0.7.8)

Branch `feature/v0.7.8-gpu-object-renderer` supersedes the v0.7.7 candidate and
adds the **FLEET Render Core**: stable object handles, validated sprite
descriptors, a frozen batch order, bounded incremental state with resynchronization,
a CPU reference renderer, a CPU/GPU parity gate, a rule-based context capability
probe, a GLES 3.1 compute backend that takes its entry points from a function
table, a hybrid scheduler and a checked render-ownership state machine. The
pause-menu dashboard gains a read-only **FLEET GPU RENDERER** section.

**Nothing claims a GPU renderer is running.** In this build the renderer is not
bound to the game's live draw path: no sprite descriptor is collected, no vanilla
draw is suppressed and no frame is submitted. The owner is `VANILLA_OWNED`, so
Geometry Dash renders exactly as before. No device ran this build, no shader was
compiled by a driver and no frame-time comparison exists. Status:
**GPU RENDERER IMPLEMENTED - DEVICE VERIFICATION PENDING**. See
`FLEET_APEX/docs/V0.7.8_RENDERER_IMPLEMENTATION_REPORT.md` for the exact blockers.

Phases 2-6 add the geometry side: observation-only Cocos2d batch hooks, an owned
atlas adapter, a per-batch ownership table, an offscreen shadow pass and one
opt-in single-batch replacement. Every one of those paths is OFF by default, the
visible frame stays the game's own, and no device evidence exists for any of them.
The six phase reports start at `FLEET_APEX/docs/V0.7.8_EVIDENCE_LEDGER.md`.

A runtime **GL device diagnostic** is now part of that section: `RUN GL PROBE`
runs on the game's render thread, reads the real driver strings, extensions,
compute/SSBO limits and resolved entry points, compiles the renderer's three
programs, runs one bounded compute dispatch with a verified readback and writes
`gl-diagnostics/fleet-gl-diagnostics.txt` in the mod save folder. It changes no
renderer ownership. An Android ARM64 package is built at
`FLEET_APEX/release/fleet-apex-v0.7.8-android64.geode`; the probe has **not**
run on a phone yet, so no device result exists. Install and trigger steps are in
`FLEET_APEX/docs/V0.7.8_DEVICE_PROBE.md`.

## Real optimisation audit (v0.7.7 phase 3)

Every capability is now sorted into one fixed category — **game workload** (it
removes work Geometry Dash really does), **mod overhead** (it removes FLEET
APEX's own work), **measurement** (it produces data) or **unsupported**. Only the
first is ever called an optimisation, and only two entries in it have a live
path: `cpu.spriteFastPath` on every platform and `cpu.particleBudget` on macOS
iOS. A measurement can no longer be selected as an optimisation, the GPU timer
left the automatic decision path, the structural proposal list that the executor
refused is retired, and `analyze()` no longer derives a visibility optimisation
from a UI-element count.

GPU compute offloading is **not implemented**, and the reason is stated instead
of hidden: the game renders through a GLES2-class cocos2d-x context, which has no
compute shaders; reaching one would need a second context or renderer replacement
with interop this binding does not provide. The dashboard reports
`BACKEND UNAVAILABLE` and shows no GPU utilisation figure.

The release status is **RELEASE CANDIDATE READY — DEVICE VALIDATION PENDING**:
one experimental game-workload action exists and is executor-confirmed, consented
and reversible, but no phone has run it and no A/B campaign exists.

- `FLEET_APEX/docs/V0.7.7_REAL_OPTIMIZATION_AUDIT.md` — per-feature truth
- `FLEET_APEX/docs/V0.7.7_REAL_OPTIMIZATION_DESIGN.md` — feasibility matrix and rejections
- `FLEET_APEX/docs/V0.7.7_RUNTIME_OPTIMIZATION_REPORT.md` — report, GPU report, status

## Benchmarking (v0.7.7)

v0.7.7 adds a measurement system whose job is to be trustworthy, not flattering:
per-run metadata (schema 2) with provenance, effective mode, capabilities and
thermal endpoints; incident severity and attribution; bounded multi-run campaigns
that refuse overflow instead of deleting runs; an A/B comparison that needs three
runs per side and a delta beyond the spread before calling anything clear; strict
import validation that labels imported data EXTERNAL; and a dashboard campaign
section with add/compare/export/import/delete.

A separate host executable measures the pure C++ components:

```bash
bash FLEET_APEX/run_host_tests.sh "$PWD/FLEET_APEX/geode-mod"   # 18 suites, 5,441 checks
bash FLEET_APEX/run_host_benchmarks.sh                          # host microbenchmarks
```

Host numbers are host numbers: they are not Android performance and never
replace a device run. The device procedure is
`FLEET_APEX/docs/V0.7.7_DEVICE_VALIDATION.md`; the system reference is
`FLEET_APEX/docs/V0.7.7_BENCHMARK_SYSTEM.md`.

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
