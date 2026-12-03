# Changelog

## v0.5.0 — performance engine

### Added
- **CPU Liberation sprite draw fast-path.** A sprite is not drawn when its draw provably cannot produce a pixel: an empty drawable, a zero scale, or fully transparent output. Object state is never written, `visit()` is untouched, every uncertain case fails open, and a strict per-frame budget bounds the hook.
- **Particle allocation budget (clamp implemented and tested, not wired).** The rule that clamps a requested particle count before buffers are allocated exists and is unit-tested, including failing open on an invalid cap. It is NOT wired into particle creation in this build, because Geode 5.11.1 exposes no particle-creation binding verified on all four targets; it is therefore reported as NOT IMPLEMENTED.
- **GPU timer queries.** An asynchronous query ring behind a platform seam, reporting samples only when timer support exists. Queries are polled, never waited on, and disjoint or invalid results are rejected. GPU time is a separate metric and never touches the frame interval.
- **Batch render filter (verification-gated).** A conservative, host-tested clipping predicate over quad bounds and the clipped viewport, with a strict per-frame budget. Counting candidates never modifies the atlas, and activation is refused until device verification exists.
- **Particle render assist (verification-gated, off by default).** A render-only skip for particle systems whose bounds cannot reach the visible area. Simulation and emission continue.
- **Automatic optimisation (opt-in, off by default).** A real decision and actuation layer: capability check, sustained-evidence requirement, cooldown, per-session action limit, recorded explanation with before/after measurement, and automatic rollback when frame time becomes materially worse.
- **Performance profiles:** BALANCED, PERFORMANCE, CUSTOM and AUTO, with per-feature controls.
- **Adaptive diagnostics workload.** FLEET APEX's own analysis cadence and position-rescan slice shrink while frame intervals are slow and are restored after sustained recovery, with hysteresis.
- **Benchmark mode.** Fixed-capacity recording from the first active gameplay frame, with average, median, P95, P99, worst and 1% low frame times, plus CPU callback and GPU time when measured, and a before/after comparison that is only offered for comparable runs.
- **Process-memory collection.** The resident set of the process, read on a bounded cadence and labelled process memory, never the game's heap.
- **An OPTIMISATION dashboard section** reporting the profile, automation state, applied actions, per-session actions and rollbacks, diagnostics workload, GPU timer and process-memory availability, benchmark state, per-feature status and the last recorded action.
- **Platform process-memory source**: `/proc/self/statm` on Android/Linux, `K32GetProcessMemoryInfo` on Windows, `task_info` on macOS. Empty, non-numeric, overflowing and zero readings are rejected rather than shown.
- **A real actuation contract.** The optimisation layer no longer records bookkeeping-only state: an action is APPLIED only after a real executor confirms the runtime change, and a rollback restores the previous runtime behaviour, not a flag.
- **Effective sprite fast-path.** The `CCSprite::draw` hook consults the confirmed applied state, so a manual setting, an automatic apply and a rollback all take effect, and a switch that was never confirmed leaves the stock path in charge.
- **Evidence-gated automation.** An over-target frame time is no longer enough on its own: a CPU action needs a confident CPU or hybrid classification, a GPU action needs a confident GPU or hybrid classification, and only FLEET APEX's own diagnostics workload may react when the cause is not identified.
- **207-check performance-engine host suite** covering fail-open predicates, the processing budget, the particle cap, the query ring, benchmark statistics, the process-memory platform source and its parsing rules, the capability table, executor-confirmed apply/rollback, evidence-gated decisions and sustained conditions.

### Improved
- Every optimisation reports **APPLIED**, **AVAILABLE**, **DISABLED BY POLICY** or **NOT IMPLEMENTED** from the engine's own capability table, so a configuration flag can never make a missing feature look active.
- Session end, mod shutdown and disabled automation roll every applied optimisation back; a temporary automatic decision never overwrites saved preferences.

### Fixed
- A GPU sample is only published when a validated timer produced it; an unavailable platform still reports unavailable.
- Automatic optimisation no longer needs to be described as passive-only: it acts, but only when the player opts in and only on valid measured evidence.

### Not implemented in v0.5
- GPU compute filtering: no verified compute-shader path on the supported platforms.
- GPU batch-filter and particle render-assist activation: needs a verified vertex-buffer path and device verification.
- Draw-call and visible-object counters, and particle counts: no verified runtime collector.
- Continuous per-object movement tracking, and individual tracking of objects without a stable unique id.

### Compatibility
- Geometry Dash 2.2081 (no 2.209 support)
- Geode SDK target 5.11.1
- CI build targets: Android ARM64, Android ARM32, Windows x64, macOS

## v0.4.0

### Added
- Active-session frame-interval and FPS monitoring.
- Rolling frame-time statistics, including average, variance, spike count, median, P99, and worst-frame values, with freshness tracking for ordered statistics.
- Gameplay callback timing: the per-frame `GJBaseGameLayer::update` callback is bracketed once per call, reporting the callback's CPU duration separately from the frame interval.
- Live level-object lifecycle tracking: objects are identified by their unique id, added by `PlayLayer::addObject`, and removed when the game verifiably destroys them, with the spatial distribution maintained as objects are added, moved, and removed.
- An initial level-object snapshot with object totals, heuristic static/dynamic classification, occupied-region distribution, and structural-weight reporting.
- A compact in-game performance HUD, including a **CPU CALLBACK** line, and a scrollable diagnostics dashboard.
- An optional frame-time history graph.
- Dashboard controls for HUD visibility, graph visibility, level details, engine status, HUD position, and refresh rate.
- A draggable pause-menu APEX entry with a saved screen-relative position.

### Improved
- Measurements are labelled **missing**, **stale**, **insufficient** (real value below the classifier's minimum sample basis), or **valid**, in both the HUD and the dashboard.
- Dashboard cycle controls adapt to the available panel width.
- Dashboard refreshes preserve the player's scroll position when content changes.
- The gameplay HUD is temporarily suppressed while the dashboard is open without changing the saved HUD preference.
- Unavailable measurements are labelled as unavailable instead of being represented as measured zeroes.

### Fixed
- Removed the unsafe redundant `PauseLayer::setupProgressBars` hook that corrupted `PauseLayer::create` on Android ARM64.
- Corrected HUD panel sizing after row construction.
- Kept dashboard content visible throughout the scroll range.
- Preserved the dashboard's layout/culling structure while rebuilding its content.
- Kept the HUD and dashboard entry points available when diagnostic data is incomplete.

### Not implemented in v0.4
- GPU execution-time measurement, process-memory collection, draw-call collection, visible-object collection, and particle-count collection.
- Continuous per-object movement tracking: positions are sampled in bounded slices, because GD 2.2081 exposes no hookable movement callback.
- Individual tracking of objects that have no stable unique id.
- Working CPU Liberation, GPU Assist, or active automatic optimization. Their action entry points report failure instead of false success, and automatic optimization remains passive.

### Compatibility
- Geometry Dash 2.2081
- Geode SDK target 5.11.1
- CI build targets: Android ARM64, Android ARM32, Windows x64, and macOS
