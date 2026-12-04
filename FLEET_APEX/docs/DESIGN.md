# FLEET APEX Architecture (v0.7.2)

This document describes the **C++ / Geode** mod as it exists at v0.7.2. Earlier
revisions of this file described a Python prototype and a roadmap that the code no
longer follows; that description was wrong and has been replaced.

Target: Geometry Dash 2.2081, Geode SDK 5.11.1, Windows x64, macOS, Android
arm64 and arm32, and iOS arm64. Located in `FLEET_APEX/geode-mod/`.

## Principles

1. Measure before claiming anything, and measure again only with a verified
   producer.
2. Never present a missing measurement as a number.
3. Never report an optimisation that was not applied.
4. Never change gameplay in a diagnostics release.
5. Separate measurement, analysis and actuation, and keep them separated in code.

## Component map

```
PlayLayer::init ─┐                           ┌─ Profiler (frame intervals)
                 ├─► FleetCore (session) ────┤
GJBaseGameLayer ─┘         │                 ├─ LevelAnalyzer (structure)
  ::update  ────────────────┤                 ├─ BottleneckClassifier
  destroyObject ────────────┤                 └─ AdaptiveEngine (passive)
  addObject ────────────────┘                          │
                                                      ▼
                                        Presentation (Geode-free models)
                                                      │
                              ┌───────────────────────┴──────────────┐
                              ▼                                      ▼
                     PerformanceHUD (in-scene)            PerformanceDashboard
```

### FleetCore — session owner

`FleetCore` owns the session identity and the measurement gates. A session moves
`NONE → LOADING → ACTIVE → NONE`; `onLevelExit` is idempotent and a repeated
load notification is ignored. The profiler window and the timestamp baseline are
discarded on load, pause and resume, so no interval can span a discontinuity.

It also owns the **callback pairing**: `beginCallbackMeasurement()` succeeds only
when the engine is ready, the session is ACTIVE, gameplay is not paused, profiling
is enabled and no measurement is in flight. `endCallbackMeasurement()` ends
exactly the measurement that was started. A duplicated, nested or unbalanced call
therefore cannot commit a duration that was never started, or commit one twice.

The version string is compiled from `FLEET_APEX_VERSION`, which CMake defines from
the `project()` version, so it cannot drift from the package metadata.

### Profiler — measurement

- `onFrameObserved()` is the **only** frame-interval producer in production. It
  is called once per `CCDirector::drawScene`, reads the injected `FrameClock`,
  validates the delta and commits it. This measures the interval **between**
  frames: not the duration of that hook, and not GPU time.
- `beginFrame()` / `endFrame()` measure a bracketed callback's CPU duration only.
  They never write frame-interval history. The result is reported as a callback
  duration, never as total CPU usage.
- `FrameMetrics` carries an explicit validity flag per metric. Unavailable
  measurements are `0` **and** flagged invalid, so they can never be read as a
  measured zero.
- Ordered statistics (median, P99, worst) are exact while the window grows and
  cadence-bound once it is full. `orderedStatisticsFresh` and
  `samplesSinceOrderedRecompute` make that age explicit, so no consumer has to
  guess whether a figure is current.

### LevelAnalyzer — structure

Objects are keyed by `m_uniqueID`, the stable per-object identity GD assigns,
and counted once per id. `addObject`, `updateObjectPosition` and `removeObject`
each maintain the object list **and** an incremental spatial bucket grid, so the
region distribution stays current without a rescan. Removing an unknown or already
removed object is a no-op and cannot underflow a count.

A moved object is no longer static; the static/dynamic counters are derived from
the per-object flags rather than adjusted in place, so they cannot drift.
`estimatedTotalCost` is a dimensionless structural weight – never milliseconds.

Objects without a positive unique id are not tracked individually; the profile
therefore describes identified objects only.

### BottleneckClassifier — interpretation

Consumes measured evidence only. Level structure is not an input. A classification
is `classificationValid` only when enough valid samples exist and a rule actually
fired; `INSUFFICIENT_DATA` / `UNKNOWN` are never treated as healthy.
`GPU_BOUND` is unreachable in production because no GPU timer exists.

### AdaptiveEngine — passive analysis

`AnalysisResult` copies provenance from the profiler (freshness, callback
validity, sample counts) instead of recomputing or inventing it. `shouldOptimize`
is always false and `isOptimized()` is always false: the engine observes and
explains, it does not act. Analysis is driven by a throttled `update()` and can be
forced with `analyze()`.

### OptimizationLayer — actuation

`OptimizationLayer` owns which optimisation is **applied**. It holds a fixed
capability table (`spec()`) that says whether code exists for each feature, and
a player `Policy` that says what is permitted. A feature is only ever reported
as applied after `canApply()` passes, which requires an implementation **and**
payer permission, and a rendering feature additionally requires device
verification.

`evaluate()` consumes measured `Evidence` only. It requires sufficient samples,
sustained over-target frames, a cooldown, and a per-session action limit, and
it rolls back a previously applied action when frame time becomes materially
worse. `apply()`/`rollback()` record an explanation and, when measured, the
before/after frame time. `endSession()` rolls everything back; `beginSession()`
restarts the per-session counters without touching the saved policy.

The layer owns the decision and the record; an `OptimizationExecutor` owns the
runtime change. `FleetCore` is that executor: `available()` says whether a
capability can really be switched on now, `apply()`/`rollback()` perform the
change and `active()` confirms it. `apply()` records APPLIED only after the
executor confirmed the change, and rollback restores the previous runtime
behaviour before clearing state, so bookkeeping alone is never reported. The
`CCSprite::draw` hook and the rescan slice read this confirmed state, so a
manual setting, an automatic apply and a rollback all have one effect.

Automatic decisions are evidence-gated: `Evidence` carries the measured
`BottleneckEvidence` and its confidence. A CPU action needs a confident CPU or
hybrid classification, a GPU action needs a confident GPU or hybrid
classification, and an over-target frame with no valid cause may only reduce
FLEET APEX's own diagnostics workload.

### RenderFilter, ParticleBudget, GpuTimer, Benchmark, MemoryProbe

- **RenderFilter** holds the fail-open sprite and quad predicates plus the
  strict per-frame budget. The budget is reset each frame; past it the hook
  falls back to the stock path.
- **ParticleBudget** clamps a requested particle count before buffers would
  be allocated and fails open on an invalid cap. It is wired into
  `CCParticleSystemQuad::initWithTotalParticles` on macOS and iOS, where the
  Geode 5.11.1 binding has a real, non-inlined address. On Android and
  Windows the binding is inlined, so the capability is **unavailable** there,
  the dashboard control is disabled and the reason is shown. Compiled support
  is not device verification: no hardware run has confirmed the hook yet.
- **GpuTimerRing** issues at most one query per frame behind a
  `GpuQueryBackend` seam, polls instead of waiting, and rejects disjoint or
  invalid results. Samples feed `Profiler::recordGpuTime`, a metric separate
  from the frame interval.
- **Benchmark** keeps fixed-capacity buffers so the per-frame path does not
  allocate, computes ordered statistics on demand, and refuses to call one pair
  of runs a proven improvement.
- **MemoryProbe** reads the process resident set through a `MemorySource`
  seam; an unsupported platform or a zero reading marks the metric
  unavailable rather than reporting 0 MB. `ProcessMemorySource` is the platform
  implementation: `/proc/self/statm` resident pages on Android/Linux,
  `K32GetProcessMemoryInfo` working set on Windows, and `task_info` resident
  size on macOS. Its text parsing and the page-to-byte conversion are pure
  functions, so the reject-empty/reject-non-numeric/reject-overflow rules are
  unit-tested on the host compiler.

### ThermalSource, ThermalProbe — device thermal condition

- **`ThermalSource`** is the platform seam for the device thermal condition.
  States are `Unavailable`, `Unknown`, `Nominal`, `Fair`, `Moderate`, `Severe`,
  `Critical` and `Emergency`. `Unavailable` and `Unknown` are distinct from
  `Nominal`, so missing telemetry is never read as a healthy device. It reports
  a **condition, not a temperature**, so no temperature is invented.
- **`PlatformThermalSource`** uses the documented Android NDK thermal entry
  points (`AThermal_acquireManager`, `AThermal_getCurrentThermalStatus`,
  `AThermal_releaseManager`). They only exist from API 30 while the mod is
  built with a lower minimum SDK, so they are resolved at runtime from
  `libandroid.so` after an `android_get_device_api_level() >= 30` check: an
  API 30+ device reports a real condition, an older one reports unsupported,
  and neither breaks the build. **iOS** reads the public
  `NSProcessInfo.thermalState` through a small Objective-C++ bridge
  (`src/Engine/IOSThermalBridge.mm`) that is added to `APEX_CORE_SOURCES`
  together with `enable_language(OBJCXX)` only when `GEODE_TARGET_PLATFORM` is
  `iOS`; it reports the condition, never a temperature, and
  `NSProcessInfoThermalStateDidChangeNotification` keeps the cached value
  fresh between polls. Windows has no documented, non-invasive per-application
  thermal API; macOS could read the same property, but the bridge belongs to
  the iOS target. Both report unsupported rather than a guessed value. No root,
  vendor SDK, shell command or undocumented symbol is used.
- **`ThermalProbe`** polls at most once per 1.5 s of monotonic time. The
  per-frame call is O(1) and allocation-free when the interval has not
  elapsed. A reading older than 5 s is **stale** and never used as current; a
  failed read leaves the condition `Unknown` and increments a failure counter;
  a backwards clock forces a read instead of stalling the cadence.
- **`ThermalPolicy`** holds the only thermal rule: a real constraint limits
  automation to the diagnostics workload and never enables an experiment that
  could add heat. `OptimizationLayer::observeThermal()` reduces only FLEET
  APEX's own analysis work under pressure, and recovery follows the frame-time
  rule so a single cool reading does not oscillate the cadence. The player's
  `diagnosticsWorkload` switch always wins.

**Classification.** `BottleneckClassifier::classify(ThermalCondition)` turns an
over-target frame time under real thermal pressure into `THERMALLY_CONSTRAINED`
only when no measured CPU/GPU share dominates. A measured share is kept, with
the thermal condition stated alongside it, so throttling is never reported as
workload and heat never overrides a measurement.

**Benchmark environment.** A run records platform, architecture, mod and game
version, target, start/end thermal condition, measurement sources and the
player's conditions — never a serial number, account or other personal data.
`Benchmark::compare` rejects a pair with materially different thermal
conditions and qualifies a pair whose thermal condition is unknown; every
percentile delta (average, median, P95, P99, worst, 1% low, CPU callback) is
reported only for a comparable pair.

### Presentation — Geode-free display models

`Presentation.h/.cpp`, `UIPreferences`, `UIInteraction` and `EngineView` contain
no Geode types and are unit-tested on a desktop compiler against the production
engine. `ValueState` distinguishes **measured**, **unavailable** (missing),
**stale**, **insufficient**, **collecting**, **inactive**, **warning** and
**problem**. Every metric carries one of them, and the renderer maps state to
colour, never value to colour.

### Geode layer

`main.cpp` wires the hooks and the pause-menu entry; `PerformanceHUD.cpp` and
`PerformanceDashboard.cpp` render the models; `GeodePreferences.cpp` persists
settings. The HUD is a child of the `PlayLayer`, so it dies with the scene, and
`PerformanceHUD::onExit()` clears the global handle.

## Implemented and tested

Verified by the host suites (all compiled with `-Wall -Wextra -Werror`):

- frame-interval measurement, limits and pause/resume policy;
- statistics, including freshness of ordered statistics;
- session lifecycle and idempotency;
- level structure, spatial distribution, add/duplicate/move/remove;
- classification and its validity rules;
- analysis and its provenance;
- actuation: capability table, executor-confirmed apply/rollback, sustained
  decisions, evidence gating, cooldowns and per-session limits;
- adaptive diagnostics workload with hysteresis;
- render-filter predicates and the per-frame processing budget;
- particle-cap clamping, the GPU query ring, benchmark statistics and the
  process-memory platform source with its parsing rules;
- thermal status mapping, bounded polling and staleness, failed reads staying
  unknown, thermal-aware classification and automation restriction, benchmark
  environment metadata and comparability rules, and the thermal and benchmark
  dashboard sections;
- presentation of every measurement state and every optimisation state;
- HUD suppression, draggable entry and dashboard scroll restoration.

## Stability fixes in v0.7.2

- **Retained-window provenance.** Evicting the oldest sample shifts the
  published spike index; evicting the recorded spike clears it; re-thresholding
  recomputes it. A window resize republishes the exact mean, variance, spike
  count and ordered-statistics freshness of the retained samples.
- **Session boundaries.** A level load ends an in-progress benchmark run, so a
  run always describes one level. Shutdown and destruction stop the GPU timer
  and free its ring slots, so the next session can re-confirm the applied state.
- **Configuration contract.** An out-of-range nonzero particle cap fails open
  (`applyParticleBudget` returns the request unchanged), matching the
  documented rule; it is not silently clamped to the default.
- **Presentation truth.** The HUD footer names the running version, the ENGINE
  STATUS optimisation-layer row reports the live actuation layer, a measured
  GPU sample is shown as measured, and the HUD rebuilds its row set when the
  line set changes.
- **Dashboard and pause-menu interaction.** The draggable APEX entry claims
  touches above the pause menu's own buttons (priority −500), so its placement
  and its drop must keep its button rectangle clear of the pause-menu column;
  the placement tries every escape and only accepts a clear centre. A second
  finger is refused while a gesture is tracked. A preference change defers the
  node rebuild to the next update tick, because rebuilding inside a `CCMenu`
  item callback deletes the menu that Cocos2d is still executing. All three
  are device-unverified: they are decisions made in code, not observed touch
  dispatch.

## Implemented in v0.6–v0.7.1

- **CPU Liberation sprite draw fast-path** (`CCSprite::draw`), enabled by
  default because it cannot change the visible frame.
- **Particle allocation budget**, wired into `CCParticleSystemQuad::initWithTotalParticles`
  on macOS and iOS (the binding is inlined on Android and Windows, so it is
  unavailable there and the control is disabled). OFF by default and requiring
  an explicit player consent, because it reduces visual density; a profile only
  offers it, and AUTO never enables it.
- **v0.7.1 particle-budget controls**: dashboard toggle and bounded cap
  selector, requested/effective diagnostics, persisted consent and cap, and
  executor-confirmed application. Session exit, shutdown and a cap change
  reconcile the runtime cap before reporting it.
- **Adaptive diagnostics workload**, reducing only FLEET APEX's own work.
- **Batch render filter predicate**, plus the GPU query ring and the process
  memory probe, behind seams that report unavailable when unsupported. Process
  memory is a real platform read on all four supported targets.
- **Automatic optimisation**, opt-in and off by default, with rollback, and
  restricted to the diagnostics workload under measured thermal pressure.
- **Thermal intelligence**: real Android (API 30+) and iOS thermal-condition
  sources, an honest unsupported result elsewhere, a bounded probe with
  staleness, thermal-aware classification and policy, and the
  `THERMAL INTELLIGENCE` dashboard section.
- **Benchmark intelligence**: environment metadata, thermal-compatible
  comparability rules and the `BENCHMARK COMPARISON` dashboard section.

## iOS platform (v0.6.1)

- **Build.** `build-ios` in `.github/workflows/build.yml` runs on a macOS
  runner and uses the official Geode iOS target, so the SDK sets the iPhoneOS
  sysroot, the 14.0 deployment target and the `.ios.dylib` package suffix. The
  mod pins `CMAKE_OSX_ARCHITECTURES` to `arm64`, links `Foundation` and
  compiles Objective-C++ only for iOS; `FLEET_APEX_IOS` reaches the engine
  through the core library's PUBLIC compile definitions.
- **Package.** The `.geode` contains exactly `xavynox.fleet-apex.ios.dylib`.
  `mod.json` declares `"gd": { "ios": "2.2081" }` next to the existing
  platforms, and deliberately declares no `requires-patching` key: Geode 5.11.1
  reads that key as "requires JIT" and refuses to load such a mod on a
  JIT-less loader.
- **Verification.** The job fails unless one package is produced, it contains
  only the iOS binary, `lipo -archs` reports `arm64`, `LC_BUILD_VERSION`
  reports the iOS device platform (2, never the simulator's 7) with a 14.0
  minimum, and the packaged `mod.json` declares the iOS GD version.
- **Thermal.** `IOSThermalBridge` maps `NSProcessInfo` 0..3 to `Nominal`,
  `Fair`, `Severe` and `Critical` and rejects any other value, so a failed or
  stale read is `Unknown`/`UNAVAILABLE` and automation is never constrained by
  an invented condition.
- **Bindings gap, worked around.** For GD 2.2081 the bindings bind the
  standalone FMOD entry points on iOS only (`FMOD.bro` gives them `ios`
  addresses), so the generated `Geode/GeneratedSource.cpp` uses
  `FMOD_RESULT`, `FMOD_DEBUG_MODE` and `FMOD_DEBUG_CALLBACK` without
  including `<fmod.hpp>`. The SDK registers `Geode/Bindings.hpp` as an
  INTERFACE precompiled header, which reaches consumers but not the bindings
  library's own sources, so the iOS build stops there. `CMakeLists.txt`
  force-includes that header for `GeodeBindings` on iOS only, which is a no-op
  on the platforms whose generated source declares no FMOD function.
- **Not verified.** Nothing here is a device test. Hook delivery, the
  notification observer and the in-game HUD remain runtime concerns.

## Not implemented (stated, not simulated)

- **GPU compute filtering.** No verified compute-shader path exists on the
  supported platforms, so `GpuCompute` can never be applied.
- **Batch-filter and particle-render-assist activation.** The predicates are
  verified, but replacing the draw path needs a verified vertex-buffer
  interface and device verification; both features stay refused until then.
- **Structural legacy actions.** Object pooling, static caching and the other
  structural proposals still report NOT IMPLEMENTED and change nothing.
- **Draw calls, visible objects, particle counts.** No verified collector.
- **Particle creation hook on Android and Windows.** The binding is inlined on
  those targets, so there is no hookable allocation entry point; the budget is
  unavailable there and is never reported as applied.
- **Thermal telemetry on Windows and macOS.** Windows has no dependable,
  non-invasive per-application API, and the iOS-only Foundation bridge is not
  compiled into the macOS target, so both report
  `THERMAL STATUS: UNAVAILABLE` and automation is never restricted by an
  invented reading.

## Known limitations

- **Movement is sampled, not continuous.** GD 2.2081 exposes no hookable
  per-object movement callback (`GameObject::update` is inline on Windows), so
  positions are re-read in bounded slices of the live object list – a full pass
  per fraction of a second. A bucket can therefore be up to a slice-cycle old.
- **`PlayLayer::update(float)` does not exist** in the 2.2081 bindings. The
  gameplay callback that is instrumented is `GJBaseGameLayer::update(float)`.
- **The structural hint (`primaryBottleneck`) is computed at load** and is not
  recomputed for live additions; it remains a hint from level composition.
- **`PauseLayer::setupProgressBars()` is never hooked.** It once corrupted
  `PauseLayer::create` on Android arm64 (SIGILL); `PauseLayer::customSetup()`
  is the single pause-menu entry hook.
- No device or in-game verification is claimed by the test suites. Rendering,
  touch delivery and hook installation on a real device are runtime concerns.

## Roadmap (remaining, not started)

- **GPU compute.** Only if a compute-shader path can be verified on every
  supported platform.
- **Device verification for the rendering filters.** Until then they cannot
  replace the draw path.
- **Thermal sources for the remaining platforms.** Only if a documented,
  non-invasive API can be shown to work on the supported target.
- **Verified particle-creation interception on Android and Windows.** Only if a
  non-inlined binding appears in a future Geode release.
- **Device verification of the macOS/iOS particle hook.** It compiles and is
  off by default, but hook delivery and visual density on real hardware are
  unverified until a device run is recorded.

Stages 5–7 and v0.6 are implemented at the scope described above; nothing
remaining is claimed to exist.

## Tests

Host suites (no Geode, no device): `profiler`, `level_analyzer`,
`bottleneck_classifier`, `adaptive_engine`, `performance_engine`,
`thermal`, `pipeline_integration`, `ui_presentation`, `ui_interaction` and
`observability`. CI builds and runs each one, plus the engine syntax gate and
the five platform builds: Android arm64, Android arm32, Windows x64, macOS and
iOS arm64.

Compilation and host tests are not device validation: hook delivery, GPU timer
support and visual equivalence are runtime concerns not claimed by CI.
