# FLEET APEX
### Geometry Dash performance measurement, analysis and conservative optimisation

**Measure the frame. Inspect the level. Follow the evidence. Change only what can be proven safe.**

v0.7.8 adds the **FLEET Render Core**: an independent object-rendering
architecture with sprite descriptors, a frozen draw order, bounded incremental
state, a CPU reference, a CPU/GPU parity gate, a GLES 3.1 compute backend and a
checked render-ownership state machine. It is **not bound to the game's draw
path** in this build, so the game still renders exactly as before; the renderer
is a tested subsystem waiting for device verification, not a running GPU
renderer. Nothing here claims an FPS gain.

v0.7.7 makes the mod itself lightweight and makes every switch honest. It adds
three **operational modes**, and the mode is a real runtime gate, not a label:

- **LIGHTWEIGHT (default, and what a fresh install gets).** Frame interval
  measurement, gameplay-callback timing and bounded runtime state. No structural
  level scan, no object-position sweep, no automatic optimisation, no
  experimental action, no per-frame graph work.
- **DIAGNOSTIC (explicit opt-in).** Adds the bounded structural scan, the
  position sweep, diagnostic counters and incident capture. It costs overhead,
  and the dashboard says so. Capture itself still has to be started explicitly.
- **EXPERIMENTAL (explicit opt-in).** Diagnostic plus permission to execute the
  experimental actions you individually consent to, and to let an optimisation
  automation consent take effect. Leaving this mode rolls the applied action
  back and clears the consent that can no longer execute.

What a mode does **not** do: it never turns an optimisation on by itself, it is
never selected by a measurement, a thermal state, a profile or a restart, and a
missing or corrupt saved mode is Lightweight. There is no silent promotion.

Benchmark work in v0.7.7 is about making a measurement trustworthy rather than
making one look good. Every run records who produced it, on what build, in which
mode, with which capabilities and thermal endpoints, and it exports `UNAVAILABLE`
for anything it could not read. Runs collect into bounded campaigns that refuse
overflow instead of deleting evidence, and an A/B comparison needs at least three
runs per side, matching conditions, and a difference larger than the spread before
it will call anything clear. Imported data is labelled EXTERNAL, and an
aggregate-only import cannot supply percentiles. A separate host benchmark
executable measures the pure C++ components; those are host timings, not phone
performance.

This release makes no performance claim. The sprite draw fast-path and the
particle budget need Experimental mode plus their own consent; the particle
budget exists only on macOS and iOS (the Android and Windows binding is
inlined, so those platforms report it unavailable); the batch render filter, GPU
compute filtering, draw-call counts, visible-object counts, particle counts and
continuous movement tracking are **not implemented**, and the GPU timer reports
unavailable until a real backend exists. No v0.7.7 device run has been performed.

v0.7.5-beta.1 is the first official beta over v0.7.4: it stops the dashboard heading from advertising an older release than the one installed (the heading now comes from the same build version the HUD footer uses), rejects a non-finite spike threshold that would have silently classified no frame as a spike for the rest of a session, and adds one `[APEX-UI]` lifecycle diagnostic line per load, pause, resume, exit and gameplay-frame session-generation change so an unexpected level restart can be traced. v0.7.4 never built on any platform: its deferred-open revision called `unscheduleAllCallbacks()`, which the Geometry Dash 2.2081 bindings do not declare, so every platform build failed in `src/main.cpp`. That call is now `unscheduleAllSelectors()`, and all five platform builds are verified in CI. No measurement, consent or capability rule is relaxed, and no interaction fix has been verified on a device. This is a prerelease.

v0.7.4 is a runtime verification and release-hardening update over v0.7.3: it fixes the dashboard being created inside the APEX entry's own touch callback (the new popup registers its own touch and keypad delegates, so the dispatcher's delegate list was mutated while it was dispatching that touch), adds the missing `beginSession()` / `endSession()` rollback regression test, carries the v0.7.3 analysis-pipeline fixes onto this branch, and adds the v0.7.4 device validation procedure. No measurement, consent or capability rule is relaxed, and no interaction fix has been verified on a device.

FLEET APEX is a performance mod for Geometry Dash. v0.7.3 is a runtime reliability release over v0.7.2: it fixes the retained-window spike index, a benchmark run that could span two levels, GPU-timer state left recording across shutdown, a misconfigured particle cap that was silently clamped instead of failing open, statistics that described dropped samples after a window resize, a HUD whose row set could not change after the engine became ready, and stale version claims in the HUD, the engine-status section and the planned section title. A second stage then removes a pause-menu touch interception (the entry could cover RESUME), a two-finger double activation, and a rebuild performed inside a control's own touch callback. Nothing in the measurement, consent or capability rules is relaxed, and none of the interaction fixes has been verified on a device.

v0.7.1 makes the v0.7.0 particle allocation budget genuinely usable and consent-controlled: the performance dashboard now has a particle-budget toggle, a validated cap selector, requested/effective diagnostics and an explicit platform availability message. The feature is OFF on a fresh install, requires an explicit player action that discloses the visual-density trade-off, persists across dashboard close, level exit and restart, and is never enabled by a profile, by AUTO optimisation or by thermal pressure.

v0.6.1 made iOS a first-class target: the mod builds as an iOS arm64 `.geode` package, `NSProcessInfo` provides the thermal condition, and benchmark metadata reports the platform as `iOS` rather than `macOS`.

Nothing in this build claims to make Geometry Dash faster in general. Each optimisation says what it changes, what it costs, and whether it is actually applied.

## What v0.7.2 fixes

### Measurement accuracy
- **Spike attribution.** The recorded spike index now follows the retained window: evicting the oldest sample shifts it, evicting the recorded spike clears it, and changing the spike threshold recomputes it. A spike correlation can no longer point at an ordinary frame.
- **Window resize.** Resizing the retained window republishes the exact mean, variance, spike count and ordered-statistics freshness for the samples that are actually retained, instead of leaving the pre-resize values on screen.

### Lifecycle
- **Benchmark runs are per level.** A level load, including a restart that does not go through `onLevelExit()`, ends the recording run, so two levels' frames cannot be merged into one reported run.
- **GPU timer teardown.** Shutdown stops the asynchronous timer and frees its ring slots. Before, the timer stayed recording, so the next session could neither re-confirm the applied state nor issue new queries. The destructor deliberately touches no externally owned object, because Geode has no unload event and static destruction order cannot guarantee that the ring outlives the core.

### Dashboard and HUD interaction
- **Pause-menu touches are no longer stolen.** The APEX entry claims touches above the pause menu's own buttons, so a position overlapping that column made RESUME / RESTART / SETTINGS unreachable. The placement now tries every escape and accepts only a centre whose button is actually clear of the column, for both a tap-drop and a drag; on a window too small to clear it, the clamped position is kept rather than a made-up "clear" one.
- **Two-finger taps.** A second touch on the entry is refused while one gesture is tracked, so both releases can no longer open the dashboard.
- **Toggles no longer rebuild the panel from inside their own callback.** The rebuild is deferred to the next update tick, so the menu that is dispatching the press is not deleted underneath Cocos2d.

### Honesty
- **Particle cap contract.** An out-of-range nonzero cap is a misconfiguration and now fails open exactly as documented, instead of being silently clamped to an unrelated default.
- **Interface claims.** The HUD footer, the ENGINE STATUS optimisation-layer row and the planned-section title no longer report an older release or claim that the implemented actuation layer does not exist. A measured GPU sample is shown as measured instead of unavailable.

## What v0.7.1 adds: runtime controls and truthful status

### Particle budget control
- A dedicated **PARTICLE BUDGET** toggle and **PARTICLE CAP** selector in the existing performance dashboard, reachable through the normal pause-menu APEX entry.
- It shows the configured cap, the cap the runtime is using, the number of particle systems whose creation was actually clamped, the requested/effective totals, and the platform support message.
- It distinguishes: unavailable on this platform, available but disabled, offered by PERFORMANCE with consent still required, consented but not confirmed, and applied with executor confirmation. These are never collapsed into AVAILABLE/UNAVAILABLE.
- The cap is validated to a bounded range (default 1,500). A zero, negative or out-of-range saved value is rejected and replaced with the default; it is never applied.
- The player's explicit consent and cap are stored through Geode saved values and survive dashboard close, level exit/restart, game restart and mod reload.

### Profile and consent rules
- BALANCED keeps visual-density reduction disabled; selecting BALANCED explicitly clears a previously granted budget consent, and the dashboard discloses that.
- PERFORMANCE **offers** the budget but does not grant consent; enabling it remains a separate explicit player action.
- CUSTOM preserves individual saved settings. AUTO never enables the budget.
- Thermal pressure never grants visual-quality consent and never enables the budget.
- Automatic optimisation never applies the particle budget.

### Platform truth
- macOS and iOS compile the `CCParticleSystemQuad::initWithTotalParticles` hook, but device verification is still outstanding.
- Android ARM64/ARM32 and Windows x64 report the feature **UNAVAILABLE** because the binding is inlined there. The control is disabled and the dashboard states the reason.

### Corrected claims
- The mod description and the dashboard no longer say the particle-creation clamp is "NOT WIRED" or universally unavailable.

## What v0.6 adds: thermal intelligence

### Device thermal condition
- A dedicated thermal probe reads the device's thermal condition behind a platform seam, on a bounded cadence (1.5 s), never on the render thread's critical path and never on every frame.
- States are explicit: `nominal`, `fair`, `moderate`, `severe`, `critical`, `emergency`, plus `unknown` and `unavailable`. Missing telemetry is never mistaken for a healthy device.
- A reading older than 5 s is reported **stale** and is never used as current. A failed read leaves the metric unknown, never nominal.
- **Android** uses the documented NDK thermal entry points, resolved at runtime from `libandroid.so` after a device API-level check: Android 11 (API 30) and newer report a real condition, older devices report unsupported, and the build keeps its existing minimum SDK.
- **iOS** uses the public `NSProcessInfo.thermalState` (nominal, fair, serious, critical) through an Objective-C++ bridge compiled only for the iOS arm64 target, and `NSProcessInfoThermalStateDidChangeNotification` keeps the cached value current between the bounded polls. It is a condition, not a temperature.
- **Windows** has no dependable non-invasive API and reports unsupported. **macOS** could read the same `NSProcessInfo` property, but the bridge is compiled by the iOS target only, so this build reports unsupported there too.
- No root, vendor SDK, shell command or undocumented symbol is used. The platforms here report a **thermal status, not a temperature**, so no temperature is shown where none is reported.

### Thermal-aware classification
- An over-target frame time under thermal pressure, with no measured CPU/GPU share, is classified **thermally constrained** instead of being guessed as CPU- or GPU-bound.
- A measured CPU/GPU share is never overridden by heat; the thermal condition is stated alongside it so the slowdown is not attributed to workload alone.
- Thermal pressure never constrains automation beyond the diagnostics workload: an experiment that could add heat is not attempted, while a rollback stays allowed.
- The dashboard’s **THERMAL INTELLIGENCE** section reports the condition, data availability, freshness, platform source, temperature (or N/A), automation restriction and the thermal policy.

### Benchmark environment and comparability
- Every run records platform, architecture, mod version, game version, frame-time target, start/end thermal condition, measurement sources and the player's conditions. No serial number, account or other personal data is recorded.
- Two runs are only compared when both hold enough samples, share the target, and their thermal conditions are compatible. A materially different thermal condition **rejects** the pair; an unknown one qualifies it.
- The **BENCHMARK COMPARISON** section reports the retained run, its environment, and average/P95/P99/worst/1% low/CPU-callback deltas. A single pair is still never presented as proven improvement.

## What v0.6 measures

### Frame timing
- Frame intervals observed during active gameplay, with FPS derived from valid intervals only.
- Average, variance, spike count, median, P99 and worst frame, with explicit freshness information for the ordered statistics so an older cached figure is never presented as current.
- Session-aware measurement: menu and loading frames are never attributed to a level, and a pause/resume discards the interval baseline so the pause duration cannot be counted as a frame.

### Gameplay callback timing
- The per-frame gameplay callback (`GJBaseGameLayer::update`, inherited by `PlayLayer`) is bracketed with a scoped timer.
- The figure reported is the CPU duration of that callback. It is **not** the frame interval and **not** total CPU usage.
- A callback is measured at most once: a nested entry, a duplicated end, or an unbalanced end cannot commit a duration that was never started.

### GPU execution time (new)
- Asynchronous GPU timer queries, when the platform's graphics API supports them.
- Queries are polled, never waited on: a pending query reports **pending**, not a fabricated number.
- Disjoint or invalid results are rejected instead of being folded into a statistic.
- GPU time is a separate metric: it is never added to, or confused with, the frame interval or the callback duration.
- Where the platform has no timer support, GPU time is reported **unavailable**.

### Process memory (new)
- The process's resident set (working set / RSS), read from the platform.
- It is labelled **process memory**, and it is **not** the Geometry Dash heap, not texture-memory accounting, and not the Java/ART heap.
- Read from the operating system's own accounting: `/proc/self/statm` on Android/Linux, `K32GetProcessMemoryInfo` on Windows, `task_info` on macOS.
- Read on a bounded cadence, and marked unavailable when the platform cannot provide it.

### Level structure and object lifecycle
- A scan of the level objects present after `PlayLayer::init`: totals, a heuristic static/dynamic split, and the spatial distribution across occupied regions.
- Objects are identified by their own unique id, so a repeated notification updates an object instead of counting it twice.
- Objects added later (spawners, triggers) are tracked, and objects the game verifiably destroys are removed from the profile and the spatial grid.
- A dimensionless structural-weight estimate derived from level content. It is a heuristic, never CPU time, GPU time or a rendering measurement.

### Benchmark mode (new)
- An explicit, repeatable in-game benchmark. Recording starts on the first active gameplay frame, never in the pause menu.
- Fixed-capacity buffers, so the per-frame path does not allocate.
- Average, median, P95, P99, worst and 1% low frame times, plus the CPU callback duration and GPU time when measured.
- A before/after comparison that is only offered when both runs hold enough samples and share a frame-time target. A single pair of runs is reported as a comparison, **not** as proven improvement.

## What v0.6 optimises

### CPU Liberation — sprite draw fast-path
A sprite is not drawn when its draw provably cannot produce a pixel: an empty drawable, a zero scale on either axis, or fully transparent output.

- Only affects sprites that reach `CCSprite::draw`. Level objects drawn by a sprite batch node are untouched.
- `visit()` is never intercepted, so children still update and render.
- No object state is written; the hook only decides whether to call the original draw.
- Every uncertain case (NaN, infinity, unexpected state) fails open.
- A strict per-frame budget falls back to the stock path for the rest of the frame.
- The hook consults the **confirmed applied state**, not a configuration flag: a manual setting, an automatic apply and a rollback all take effect.
- Enabled by default because it cannot change the visible frame.

### CPU Liberation — particle budget (wired in v0.7 on macOS and iOS)
- The clamp rule is implemented and unit-tested: a requested particle count can be reduced before buffers would be allocated, and an invalid cap fails open instead of deleting an effect.
- It is wired into `CCParticleSystemQuad::initWithTotalParticles` on macOS and iOS, where the binding exposes a real, non-inlined address. On Android and Windows the binding is inlined, so there is no safe interception point and the capability reports **unavailable** there; the dashboard control is disabled and says why.
- OFF by default. Enabling it requires the player's explicit dashboard action, which discloses that newly created systems may show fewer particles. A profile never grants that consent: PERFORMANCE only offers it, BALANCED clears it when selected, and AUTO never enables it. Thermal pressure never grants it.
- The player's choice and cap persist across dashboard close, level exit/restart, game restart and mod reload. Automatic optimisation never enables it independently.
- Only newly created systems are affected; existing systems are not retroactively modified, and simulation, emission, motion and gameplay are untouched.

### Adaptive diagnostics workload
- When frame intervals deteriorate, FLEET APEX slows **its own** analysis cadence and position-rescan slice, and restores them when performance recovers.
- Hysteresis prevents it from reacting to a single slow frame.
- It is labelled a **diagnostics workload** policy. It is not an FPS improvement guarantee, and it never discards an authoritative frame measurement.
- It is a real switch: clearing the player's diagnostics-workload preference stops it, and the live rescan slice and analysis cadence come from the engine.

### GPU Assist — batch render filter (verification-gated)
- A conservative, independently tested clipping predicate over quad bounds and the clipped viewport, with a strict per-frame processing budget.
- Counting candidates never modifies the atlas: ordering, z-order, blending, texture bindings and vertex data are untouched.
- Activation needs a verified vertex-buffer path and device verification. Until that exists, the filter never replaces the draw path, and reporting says so.

### GPU Assist — particle render assist (verification-gated)
- A render-only skip for particle systems whose bounds cannot reach the visible area. Simulation, emission and motion continue.
- Gated on device verification, and off by default.

## Automatic optimisation (opt-in)

- Off on a fresh install. Selecting it in the profile is the player's consent.
- Decisions use valid measurements only: frame-interval statistics **and a confident classification of the cause**. A slow frame alone is never turned into a CPU or GPU decision; when the cause is not identified, only FLEET APEX's own diagnostics workload may react.
- Missing GPU data is never treated as a GPU bottleneck.
- Requires sustained evidence (several consecutive over-target passes), a minimum sample basis, a cooldown after each action, and a per-session action limit.
- Every action passes a capability check first. An unimplemented feature can never be applied, a feature with no real executor cannot be applied, and a rendering feature needs verification.
- An action is reported **APPLIED** only after the executor confirms the runtime change. A rollback restores the previous runtime behaviour.
- Every action is recorded with an explanation and, where measured, the before/after frame time.
- A materially worse frame time after an action rolls that action back.
- The level session ending, the mod shutting down, or the player disabling automation rolls everything back. A temporary automatic decision never overwrites saved preferences.

## Profiles

- **BALANCED** — normal visual quality, only optimisations with no visible change.
- **PERFORMANCE** — permits the disclosed particle budget (on macOS and iOS) and, once device-verified, the rendering filters.
- **CUSTOM** — individual feature controls.
- **AUTO** — selects supported actions from valid runtime evidence, with every safety check intact.

## In-game interface

- A compact performance HUD with dedicated **FPS**, **FRAME**, **STATE**, **CPU CALLBACK**, **GPU** and **STATS** lines.
- A scrollable dashboard with frame timing, level structure, session, engine, **THERMAL INTELLIGENCE**, **BENCHMARK COMPARISON** and **OPTIMISATION** sections showing the profile, automation state and restriction, applied actions, per-session actions and rollbacks, diagnostics workload, GPU timer availability, process-memory availability, benchmark state and per-feature status.
- Every feature reports one of **APPLIED**, **AVAILABLE**, **DISABLED BY POLICY** or **NOT IMPLEMENTED**. ENABLED is never shown for code that does not exist.
- Controls for HUD visibility, graph visibility, level details, engine status, HUD position and refresh rate, plus a draggable APEX entry in the pause menu whose position is saved.

## Measurement limitations

Every value says which it is: **missing**, **stale**, **insufficient**, **collecting**, **inactive**, or **valid**. Unavailable measurements stay unavailable; they are never replaced with plausible zeroes.

Still unavailable in this build:
- GPU compute filtering: no verified compute-shader path on the supported platforms.
- GPU batch-filter activation and particle render-assist activation: require device verification.
- Draw-call and visible-object counters, and particle counts: no verified runtime collector.
- Continuous per-object movement: GD 2.2081 exposes no hookable movement callback, so positions are re-read in bounded slices.
- Objects without a stable unique id are not tracked individually.

## What is and is not an optimisation

Every capability this build reports is sorted into one of four categories:
**game workload** (it removes work Geometry Dash really does), **mod overhead**
(it removes FLEET APEX's own work), **measurement** (it produces data) or
**unsupported** (it has no implementation). Only the first category is ever
called an optimisation, and only two entries in it have a live path: the sprite
draw fast-path on every platform, and the particle allocation budget on macOS and
iOS.

The GPU timer is instrumentation, not acceleration. GPU compute offloading is not
implemented, because the game's own render context exposes no compute path this
binding can reach; the dashboard says so instead of offering a switch.

Not implemented: batch render culling without a verified vertex source, off-screen
culling without a verified world-to-screen mapping, GPU compute, draw-call and
visible-object counts, and every structural "optimisation" of the game's own
objects. Those are not disabled features — they do not exist in this build.

- Geometry Dash 2.2081 (no 2.209 support)
- Geode SDK target 5.11.1
- CI build targets: Android ARM64, Android ARM32, Windows x64, macOS

Compilation and host tests are not device validation. No in-game visual equivalence, hook delivery or GPU timing on a device is claimed by this release.

---

**FLEET APEX — understand the bottleneck before changing it, then change only what you can prove safe.**
