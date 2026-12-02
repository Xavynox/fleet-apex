# FLEET APEX Architecture (v0.4)

This document describes the **C++ / Geode** mod as it exists at v0.4.0. Earlier
revisions of this file described a Python prototype and a roadmap that the code no
longer follows; that description was wrong and has been replaced.

Target: Geometry Dash 2.2081, Geode SDK 5.11.1, Windows x64, macOS, Android
arm64 and arm32. Located in `FLEET_APEX/geode-mod/`.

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
- passive analysis and its provenance;
- presentation of every measurement state;
- HUD suppression, draggable entry and dashboard scroll restoration.

## Not implemented (stated, not simulated)

- **CPU Liberation.** `executeAction` reports NOT IMPLEMENTED and returns
  `false`; it never claims success. Analysis of opportunities still exists.
- **GPU Assist.** `isImplemented()` is false, `implementationStatus()` says not
  implemented, and the empty analysis means "no verified candidate".
- **Automatic optimisation.** Passive only; `shouldOptimize` is always false.
- **GPU time, memory, draw calls, visible objects, particles.** No verified
  producer, so they stay unavailable.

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

## Roadmap (separate milestones, not started)

- **Stage 5 — CPU Liberation.** Real, conservative, reversible CPU-side
  optimisations, one independently testable feature at a time, with before/after
  measurements and gameplay-integrity tests.
- **Stage 6 — GPU Assist.** Platform/API feasibility audit first; only
  GPU-side work the real pipeline and APIs permit. No CPU-side change may be
  relabelled as GPU offloading.
- **Stage 7 — Adaptive optimisation.** Evidence-based decisions over verified
  CPU/GPU capabilities, opt-in only, with rollback and default-disabled.
- **Stage 8 — Mobile diagnostics.** Thermal awareness and sustained-
  performance reporting through supported platform APIs.

None of Stages 5–8 is implemented, and v0.4 does not pretend otherwise.

## Tests

Host suites (no Geode, no device): `profiler`, `level_analyzer`,
`bottleneck_classifier`, `adaptive_engine`, `pipeline_integration`,
`ui_presentation`, `ui_interaction` and `observability`. CI builds and runs each
one, plus the engine syntax gate and the four platform builds.
