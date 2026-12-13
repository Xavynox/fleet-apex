## v0.7.10 - functional recovery: real controls, honest probes, trustworthy capture

**Functionality repair, not a feature release.** No new renderer architecture,
no new diagnostic subsystem, no performance claim, and nothing new is enabled by
default.

- **CPU sprite fast-path now has a control.** The executor, the policy and the
  live `CCSprite::draw` hook already existed, but the dashboard never exposed
  the consent that drives them, so an Android player could not turn the one
  real game-workload action on. There is now a `CPU SPRITE FAST-PATH` toggle in
  a `GAME WORKLOAD OPTIMISATIONS` section. It persists the player's explicit
  consent, requires Experimental mode, starts OFF, shows the CONFIRMED runtime
  state (not the checkbox), and logs apply and rollback. Leaving Experimental
  clears the consent and the engine rolls the hook back. It stays labelled
  EXPERIMENTAL and UNMEASURED: it skips only sprites that cannot draw a pixel,
  it cannot touch the batched level-object path, and no device measurement shows
  a net win.
- **FLEET APEX overhead is separated from game optimisation.** The diagnostics
  workload switch (the mod's own analysis cadence and slice size) now has its
  own toggle under `FLEET APEX OVERHEAD (NOT A GAME OPTIMISATION)`. It never
  changes Geometry Dash's work and the UI and the log both say so.
- **Unsupported particle budget cannot look usable.** On Android the toggle was
  already disabled but the cap selector still accepted changes. Both controls
  are now disabled with a stated reason, and a build with no verified particle
  hook no longer persists the consent it cannot execute. The Apple hook is
  unchanged.
- **Android GL probe state machine.** A probe no longer fails on the first frame
  without a context. It is retained in `WAITING FOR GAME RENDER CONTEXT`, the
  render thread re-checks the thread-local EGL context once per frame with no GL
  query, and the request either runs when the context is current or reaches
  `TIMED OUT (NO GL CONTEXT)` after a bounded 120 frames. Every terminal failure
  writes an exportable report with the platform line, the resolved EGL entry
  points, whether a context was current, and the exact reason. Automatic
  detection is marked finished only after a real result.
- **Context identification is EGL-only.** The wait path used to fall through to
  `glGetString(GL_VERSION)` when `eglGetCurrentContext` returned no context,
  which issues a GL call with no current context. That fallback is removed. A
  null EGL answer is `NO CONTEXT`, a missing `eglGetCurrentContext` is
  `UNSUPPORTED` and fails at once, and neither case runs a GL function. The
  bounded 120-frame wait, the failure report and the export behaviour are
  unchanged. The boundary in `EglContextQuery.h` is host-tested with injected
  EGL and GL counters, not only through a fake runtime.
- **Benchmark capture is honest about waiting.** A running capture with zero
  frames now reads `ARMED - WAITING FOR GAMEPLAY`, and a running capture reports
  its frame count. A stopped capture with zero accepted gameplay frames is
  `EMPTY CAPTURE`: EXPORT is disabled, the export handler refuses it, and it is
  never a result.
- **Stale preset text removed.** The preset identity is built from
  `FLEET_APEX_VERSION`, so it cannot advertise an older release again, and
  `GD ONLY` became `NO MOD (EXTERNAL)` with conditions that say a true mod-off
  baseline needs the mod disabled.

## v0.7.9 - renderer verification, hardening and universal compatibility

**Verification release, not a feature release.** No device test, no performance
claim, and nothing new is enabled by default.

- **Version numbering.** This milestone was written as `0.7.8.1`, which Geode
  rejects: its version parser takes `major.minor.patch`, an optional
  `-alpha`/`-beta`/`-prerelease` tag, and nothing after it, so a fourth numeric
  component stops every platform build at CMake configure time. A patch release
  after 0.7.8 is `0.7.9` in SemVer, so the package, the CMake project version,
  the compiled `FLEET_APEX_VERSION` and the changelog now all say `0.7.9`. The
  earlier `v0.7.8.1` working name stays in the `V0.7.8.1_*.md` reports, which
  describe the same work. GD 2.2081 and Geode 5.11.1 are unchanged.
- **Metadata gate in CI.** `FLEET_APEX/validate_mod_metadata.py` mirrors the
  loader's `VersionInfo::parse` rules and checks that mod.json, the CMake
  project version, the compiled fallback, the changelog heading and the CI
  artifact names agree. It runs before the five platform build jobs, so bad
  metadata now fails once instead of five times.

- **Real GLES graphics harness** (`tests/gpu_harness_egl.cpp`,
  `run_gpu_harness.sh`, `setup_egl_environment.sh`): compiles the project's own
  shader strings in a real EGL context, dispatches a real compute shader,
  compares the bytes, draws real pixels through the shadow pass and compares
  them with the CPU reference, and compares 15 GL state fields before and after
  the pass. 65 checks on Mesa llvmpipe (GLES 3.2). A software rasteriser on a
  host CPU, never device evidence.
- **Defects it and the audit found, all fixed:** a compute shader variable named
  `out` (a GLSL reserved word, so the program could never compile); the
  blend-equation alpha enum (0x800A is GL_FUNC_SUBTRACT, not a query); the
  compute shader-storage-block enum; the work-group limits read with a
  non-indexed query; a readback path that needed GLES 3.2 on a 3.1-capable
  backend; `glAttachShader(program, 0)`; the diagnostic leaving its own deleted
  program bound; the unit-0 texture binding not restored; a batch with a zero
  texture accepted when premultiplied; an unbounded `glGetError` drain that could
  hang the render thread; a full batch copy on every commit; a missing
  per-frame dropped counter; ownership slots held by dead sessions; and the CPU
  reference advertised as a visible backend.
- **Vertex-stage storage-block gate:** the draw shader needs a vertex-stage
  shader storage block, and Mali drivers report zero of them, so compute is now
  refused with that exact reason instead of failing later.
- **Sanitizers:** `run_host_sanitizers.sh` runs the render core under
  AddressSanitizer and UndefinedBehaviorSanitizer (2,957 checks, clean).
- **Host tests:** 19 suites, 8,398 checks, 0 failures. No test was removed.

## v0.7.8 (candidate) — FLEET Render Core, GPU compute backend

**Architecture work, not a performance release.** No FPS claim, no device test, no
shader compiled by a driver.

- **Phases 2-6, Cocos2d batch integration (all off by default):**
  - observation-only hooks on `CCSpriteBatchNode::draw()` and
    `CCTextureAtlas::drawQuads()` that copy a bounded, owned snapshot of the
    active quads plus texture, blend, program and matrices, and record one
    fixed-size line per batch;
  - a `CocosBatchAdapter` that preserves the native vertex order, UVs, RGBA
    bytes and atlas ordering, and applies the camera projection exactly once
    (`projection * modelView`), never a second sprite transform;
  - a per-batch ownership table (`VANILLA_OWNED`, `SHADOW_OWNED`,
    `CUSTOM_OWNED`) that refuses a second owner and every unknown configuration
    with a named reason;
  - an offscreen shadow pass in GLSL ES 3.00 with full GL state save/restore, a
    bounded fence and a 4-pixel self test, so verification never touches the
    visible frame;
  - a single-batch visible replacement that needs Experimental mode, a passed
    shadow self test and every eligibility gate, and replaces exactly one batch
    per session when enabled;
  - capability-based backend selection and a benchmark model with p50/p95/p99
    thresholds, which refuses to accept a path that only looks faster;
  - an automatic one-shot capability probe on the render thread, so a player
    never has to press a button to get an honest answer about the device.
  - **No device evidence exists for any of the above.** No batch has been
    captured, no shadow frame drawn, no replacement made and no benchmark
    measured.

- **New `fleetapex::renderer` subsystem:** stable handles with generations,
  validated sprite descriptors, a deterministic batch layout, a bounded dirty-state
  journal with overflow → resynchronization, a CPU reference renderer, a CPU/GPU
  parity checker, a capability probe, a GLES 3.1 backend, a hybrid scheduler and a
  checked ownership state machine.
- **GLES backend:** two dispatches (transform/visibility/colour, then ordered
  per-batch compaction) and one instanced draw per batch with GPU-written counts.
  No readback, no `glFinish`, no CPU wait; a busy frame slot fails over instead of
  blocking.
- **Honest capability model:** GLES 2/3.0 contexts, missing entry points, zero SSBO
  bindings and a missing instanced draw path are all refusals with a reason. A
  Mali-G52 name is not evidence.
- **Live binding is NOT implemented.** No Geometry Dash sprite is collected, no
  vanilla draw is suppressed and no frame is submitted, so ownership stays
  `VANILLA_OWNED` and the game renders exactly as in v0.7.7.
- **Dashboard:** read-only `FLEET GPU RENDERER` section reports the owner, tier,
  context state, pipeline state, parity result and the exact blocker. It never
  shows GPU ACTIVE while vanilla draws.
- **Runtime GL device diagnostic (new):** `RUN GL PROBE` in the dashboard asks
  the game's own GL context, on the game's render thread after a frame, for its
  real version, vendor, renderer, GLSL version, extensions, compute and SSBO
  limits and resolved entry points. It compiles the renderer's three real
  programs, runs one bounded compute dispatch on an 8-element buffer with a
  250 ms fence, reads the result back once and verifies every value. Each step
  keeps the driver's own words; a step that cannot run says why. The report is
  written to `gl-diagnostics/fleet-gl-diagnostics.txt` in the mod save folder and
  can be exported from the dashboard. Results are cached per GL context and a
  different context invalidates them. The probe grants no renderer ownership:
  the owner stays `VANILLA_OWNED` and nothing is drawn.
- **Android ARM64 package:** built for Geode 5.11.1 / GD 2.2081. The probe inside
  it has NOT been executed on a device yet; see `docs/V0.7.8_DEVICE_PROBE.md`.
- **Tests:** new `render_core` suite with 2,502 checks, including a mock-driver
  backend and the runtime diagnostic (strings, limits, entry points, program
  compile, bounded dispatch, readback check, per-context cache, export and the
  ownership-untouched rule). Host total: 19 suites, 7,943 checks, 0 failures.

---

## v0.7.7 (candidate) — operational modes, honest capability taxonomy

**Phase 3 of v0.7.7 (real optimisation audit).** No new optimisation was invented.
The audit that made the old claims honest is in
`docs/V0.7.7_REAL_OPTIMIZATION_AUDIT.md`; the report is
`docs/V0.7.7_RUNTIME_OPTIMIZATION_REPORT.md`.

- **Capabilities are categorised.** Every entry is `game.workload`,
  `mod.overhead`, `measurement` or `unsupported`. A measurement and a mod-overhead
  control can no longer be shown, counted or selected as a game optimisation.
- **Live-path reporting.** `OptimizationLayer::hasLiveRuntimePath()` says which
  entries a production path really consumes — the sprite fast-path, the
  diagnostics gate, and the particle budget on Apple platforms only.
- **The GPU timer left the automatic decision path.** Starting instrumentation is
  not an optimisation.
- **The structural proposal list is gone.** It offered seven actions the executor
  refuses. `analyze()` keeps its observations and reports
  `visibility_measured: false`: the old `visible_objects` count was a UI-element
  classification, not a visibility measurement.
- **GPU compute is reported as unsupported by the active game context**, with the
  reason, instead of appearing as a disabled GPU acceleration checkbox. A new
  read-only dashboard block states the backend, workload and execution path.
- **Sprite fast-path:** now uses cascaded opacity (a sprite hidden by a faded
  parent is skipped) and its disabled path is one confirmed-flag read plus one
  branch. Still Experimental, still consented, still unbenchmarked.
- **Tests:** new `real_optimization` suite. Host total: 18 suites, 5,441 checks,
  0 failures. No device ran this build; nothing is tagged or published.

---

## v0.7.7 (candidate) — operational modes, lightweight default

Not tagged, published or merged. No device was available, so every statement
below is a host-test or CI result. Report: `docs/V0.7.7_IMPLEMENTATION_REPORT.md`;
per-feature truth: `docs/V0.7.7_CAPABILITY_AUDIT.md`.

- **Per-run metadata (schema 2).** Every capture records its provenance (internal
  or imported external), build and environment, effective mode, profile and
  workload, confirmed-active optimisations, capability flags, thermal endpoints,
  UTC timestamps, monotonic duration and completeness counters. A value that
  could not be obtained exports as `null`/`UNAVAILABLE`, never as `0`.
- **Incident attribution.** Spikes carry a type, a severity (3x/6x the frame
  budget) and an attribution: `Confirmed` when a measured subsystem's duration
  explains the overshoot, `Correlated` when something was timed, `Unknown` when
  nothing was. In LIGHTWEIGHT it is normally `Unknown`, and it says so.
- **Bounded campaigns.** A campaign holds up to 64 runs (24 campaigns, 4 MiB).
  At a limit the store refuses with a reason rather than evicting a run. Saves are
  atomic (temporary file + rename), duplicate run ids are rejected, and an
  unreadable store disables writes instead of being overwritten.
- **A/B comparison engine.** Needs 3 usable runs per side. A required metadata
  mismatch is `INCOMPATIBLE` with no metrics; a device/OS/graphics/thermal
  difference is `CONDITIONALLY COMPATIBLE`; "clear" needs a delta beyond the
  spread and at least 1%; conflicting primary metrics are `NO CLEAR DIFFERENCE`.
- **External baselines.** A record dropped at `benchmarks/import.json` is parsed
  by a bounded strict JSON reader and labelled EXTERNAL. Aggregate-only imports
  cannot supply percentiles or incident rates.
- **Dashboard campaign section.** Select/create, ADD RUN, COMPARE, EXPORT,
  IMPORT and DELETE, with in-place labels at the panel's refresh rate.
- **Host microbenchmarks.** A separate host executable (`run_host_benchmarks.sh`)
  times the pure C++ components with warm-up excluded and median/P95/min/max
  reported. It is not part of the mod and its numbers are never presented as
  Android performance.
- **Tests.** Host suite is now 17 suites and 5,320 checks (was 4,784): metadata
  172, campaign 174, comparison 88, host microbenchmarks 102. No existing check
  was removed or weakened.

- **Three real operational modes.** LIGHTWEIGHT (default), DIAGNOSTIC and
  EXPERIMENTAL are runtime workload gates in `Engine/OperatingMode.h`, read by
  `FleetCore`. Lightweight keeps essential frame timing and bounded adaptive
  analysis only: no structural level scan, no object-position sweep, no
  automation, no experimental action. `Config::enableLevelAnalysis` now defaults
  to false, so a fresh install does not scan the level.
- **No silent promotion.** The mode changes only when the player cycles the new
  dashboard control, takes effect in the same call, and is persisted as that
  explicit selection. A missing or corrupt saved value loads as Lightweight, and
  no measurement, thermal state, profile or restart selects a heavier mode.
- **Permission is not consent.** The sprite draw fast-path and the particle
  budget now additionally require the EXPERIMENTAL mode; their own consent flag
  is still required, and is cleared when the mode is left. Leaving the mode
  rolls the applied action back through the executor, so the runtime change is
  undone rather than only un-recorded.
- **Automation needs the mode too.** `enableAutoOptimization` is honoured only in
  EXPERIMENTAL mode, so the default installation cannot apply an optimisation on
  its own even if a preference file says so.
- **Position sweep gated.** `FleetCore::positionRescanEnabled()` now guards the
  gameplay-callback sweep, so Lightweight does not walk the level object list at
  all. An explicitly saved level-analysis preference is still honoured; only the
  automatic sweep is mode-gated.
- **Capture records its mode.** A benchmark capture appends `mode=<id>` to its
  conditions, because the same build produces different numbers in Diagnostic
  and Lightweight.
- **Version metadata synchronised.** CMake, `mod.json`, the About page, the
  README and the default benchmark preset all report v0.7.7; the About page no
  longer advertises v0.7.5-beta.1.
- **Tests.** New `operating_mode` host suite: 111 checks. The full host suite is
  4,784 checks, 0 failures.

## v0.7.6 hotfix 2 — consecutive benchmark captures shared subsystem state

Isolation fix for the recorder. Nothing is tagged, published or merged; no device
was available, so this is a host-test and CI result only. Report:
`docs/V0.7.6_EMERGENCY_HOTFIX.md` §L.

- **A second capture inherited the first capture's subsystem aggregates.**
  `BenchmarkRecorder::begin()` cleared frames, callbacks, incidents, sums and
  overhead, but never `m_subsystemStored`, `m_subsystemHead`, `m_subsystemTotal`,
  `m_subsystemSum` or `m_subsystemMax`. Only `reset()` cleared those, and the
  dashboard's START → STOP → START path (`FleetCore::startBenchmarkCapture` →
  `begin()`) never calls `reset()`. A capture that followed an earlier one
  therefore reported the previous run's counts, cumulative averages, maxima and
  percentile-ring contents, which silently contaminated every A/B comparison.
  The buggy build reports a 7-sample profiler average of 1.140841 ms — exactly
  `(100 x 1.01 + 7 x 3.01) / 107` — where the correct answer is 3.010 ms.
- **One shared reset path.** All capture-scoped state now lives in
  `resetCaptureState()`, called by both `begin()` and `reset()`, so the two cannot
  drift apart again. It covers frame storage and sums, callback storage and sums,
  incidents and their dropped counter, recorder overhead, offered/rejected/
  overflow counts, result availability and every per-subsystem accumulator. Ring
  storage is not zeroed (only the valid range is restored) and the process-wide
  run-ID counter is preserved, so captures keep distinct ids.
- **Regression tests.** Six new host tests (223 checks) drive consecutive
  captures without `reset()`: mixed subsystem values, an empty second capture, a
dashboard-only capture after a gameplay capture, five consecutive cycles, a
  wrapped ring, and JSON/CSV/text export isolation.

## v0.7.6 hotfix — dashboard rebuilds, refresh cost, capture summaries

Emergency candidate for the dashboard instability and the "Geode isn't
responding" dialogs seen on the Galaxy M12 recording. No Android device was
available in the build environment, so nothing below is a device measurement and
no ANR is claimed fixed. Report: `docs/V0.7.6_EMERGENCY_HOTFIX.md`.

- **A number change rebuilt the whole panel.** `PerformanceDashboard` treated
  `metric.noteLines.size()` as structure (`appendMetrics`), so every FRESH/STALE/
  INSUFFICIENT transition changed the signature, deleted the body, recreated
  ~190 labels, recomputed the content height and re-applied the scroll offset.
  `rowHeight()` used the same dynamic count (`15 + 10 * noteLines.size()`), which
  is why rows disappeared, the content shrank and the panel jumped vertically.
  Context/footer text, the CLASSIFICATION slot width (2 → 3 lines at the first
  analysis pass), a conditional LAST ACTION row and three different benchmark
  row sets had the same effect.
- **Fixed row geometry.** `ui::Metric::noteSlots` reserves explanation slots from
  the row schema (`kNoteSlotsStandard = 2`, `kNoteSlotsWide = 3`), always; rows
  create one note node per slot and `refreshRows()` rewrites text in place,
  clearing empty slots without reclaiming space. `rowHeightForSlots()` is
  constant per schema. A note longer than its slots is clipped to the last line
  with an ellipsis instead of overlapping the next row.
- **Identity-only signature.** The rule moved to `include/UI/DashboardStructure.h`
  and now contains section/metric identity, reserved slots, graph visibility and
  control captions only. Context, footer and version text are fixed slots updated
  in place.
- **Benchmark section schema fixed.** It emits the same 14 rows idle, recording
  and retained, so starting or stopping a capture no longer rebuilds the panel.
- **Refresh cost and cadence.** Default dashboard refresh is now 2 Hz (4 Hz
  maximum; 8 Hz removed, and a saved 8 Hz is sanitised to 4). `update()` returns
  when the panel is not in a running scene, and `refreshBenchmarkBlock()` runs on
  the refresh tick instead of all ~60 ticks per second.
- **Stall diagnostics.** The refresh measures itself (pause panel only), logs
  `[APEX-UI] dashboard: slow refresh …` when it exceeds 25 ms, rate-limited to one
  line per 2 s, and exposes structural-rebuild, graph-redraw and max-refresh
  counters for the device session.
- **Full-run subsystem statistics.** `BenchmarkRecorder` aggregates profiler,
  adaptive analysis, object scan, level analysis, dashboard refresh, graph redraw
  and CPU callback cost across the run (count, average, P95, P99, max) in a fixed
  512-entry ring per subsystem, exported in JSON and text. Dashboard timings have
  their own channel (`addUiSample`) because the game is paused while the panel is
  open; they are no longer lost when a capture stops.
- **Capture target is explicit.** The dashboard no longer hard-codes 60 FPS: it
  reads the engine's animation interval and otherwise uses the new TARGET FPS
  selection (30/60/90/120). The capture block states that "GD ONLY" is a label,
  not a mode, because FLEET APEX remains active while recording.
- Tests: **3,979 → 4,450 checks**, 0 failures; new signature-invariance, note-slot,
  fixed-schema, 60-second simulation, refresh-policy, subsystem-summary and
  UI-channel tests. CI run #118 (`47739359280`) passed every job.

## v0.7.6 — performance stability, bounded analysis work and a benchmark recorder

No device measurement was performed for this candidate: there is no Galaxy M12 or
Android toolchain in the build environment. Everything below is a code change
tested on the host; the device benchmark campaign in
`docs/V0.7.6_PERFORMANCE_STABILITY.md` is outstanding.

- **A moved object cost a full-object scan.** `LevelAnalyzer::updateObjectPosition()`
  cleared an object's static flag and then called `recalcCounters()`, which walks
  every stored object; the bounded position sweep calls that once per object in
  the slice, so the first sweep after a level start or restart could spend
  `slice x objects` work inside a few gameplay frames (up to ~480,000 iterations
  on   a 10,000-object level). `markAsStatic()`, `markAsGameplayCritical()` and
  `invalidateStaticCache()` had the same shape. The static population is now
  maintained incrementally and published in O(1); the full scan remains only in
  `endLevelScan()`, off the frame path. Regression test:
  `test_movementKeepsCountersExact`.
- **Object destruction also recounted the whole level.** `destroyObject()` is a
  live hook and its chain reached `removeObject() -> recalcCounters()`, a
  full-object scan per destroyed object in active gameplay, plus a linear erase
  through `staticObjectIds` and an `ObjectInfo` copy that duplicated the
  metadata string. Removal now decrements the maintained static count (O(1)),
  publishes the counters without a scan, swap-removes the static-id entry
  through a reverse index, and reads the object in place instead of copying it.
  `getFullRecountCount()` exposes the scan count, and the new removal tests
  assert it does not move. Regression tests: `test_removalHotPath`,
  `test_removalKeepsMembershipAndGrid`.
- **The recorder now receives real subsystem timings.** The object-position
  sweep, the analyzer work, the adaptive analysis pass, profiler publication,
  the dashboard refresh, the graph redraw and the rescan cursor/object count are
  measured around the work they name, and attached to the next recorded frame.
  Every timer is gated on `benchmarkCaptureActive()`, so a build with capture off
  pays one branch and no clock reads. Unavailable measurements are exported as
  `null`, never as zero.
- **The capture is usable from the installed mod.** A diagnostics-only block in
  the dashboard (pause menu -> APEX -> BENCHMARK CAPTURE) provides a run preset
  (label and conditions), START, STOP, EXPORT, the live recording state, the
  frame count and whether the last capture is complete, truncated or
  incomplete. Export writes JSON and a readable summary into the mod's save
  directory, on a button press, never inside a gameplay callback. Recording is
  still off by default and a preset choice never enables it.
- **The HUD rebuilt its whole presentation model for unchanged values.** Every
  refresh rebuilt the engine view and the HUD model, even when no new sample had
  been committed - the dominant case during a pause, a loading screen or a stale
  session. A refresh now skips the model when the `(acceptedSamples,
  sessionGeneration, isPaused, isReady)` tuple it rendered from is unchanged.
  Freshness is evaluated first, so a stale panel is still repainted; a node
  rebuild resets the tuple so a new panel is always filled.
- **The dashboard re-applied every row colour on every refresh.**
  `CCLabelBMFont::setColor()` walks the label's glyph quads, so re-applying an
  unchanged state was per-refresh work with no visible effect. A row colour is
  now written only when its state changes. The Beta 2 plot-redraw gate is
  unchanged.
- **New: `BenchmarkRecorder`** (`include/Engine/BenchmarkRecorder.h`,
  `src/Engine/BenchmarkRecorder.cpp`). Disabled by default and started only
  through an explicit consent flag. Frame intervals, CPU-callback duration,
  memory, thermal condition (when a source exists), session generation and active
  policy flags are recorded into preallocated, bounded storage; a spike incident
  ring preserves the context of individual hitches. Recording is O(1) per frame
  with no allocation, sort, formatting or I/O, and the recorder measures its own
  commit cost. Stopping produces average/median/P90/P95/P99/P99.9/worst/standard
  deviation, counts at >=33.3/50/100/250 ms and above 1.5x/3x/6x the configured
  frame budget, each normalised per 1,000 frames and per minute, plus JSON, CSV
  and human-readable exports. A full buffer or a full incident ring is reported
  as `truncated` with the dropped count; a measurement that was not taken is
  exported as `null`, never as zero. Test suite: 368 checks.
- **Corrected documentation and test: reduced-mode sweep coverage.** Beta 2's
  "a 10,000-object level is covered in fewer than 1,000 frames" described only the
  full workload (`ceil(10000/48) x 4 = 836` frames). The reduced workload is
  deliberately slower: `ceil(10000/16) x 12 = 7,500` frames. Both are now
  asserted exactly, and the Beta 2 note says which is which.
- **Version metadata.** `mod.json`, the CMake project version, the
  `FLEET_APEX_VERSION` fallback, CI artifact names and the CI metadata assertion
  report `0.7.6` / `v0.7.6`. Historical entries are unchanged.
- **Host tests: 3,795 checks, 0 failures** across twelve suites (baseline 3,407;
  +15 level analyzer, +5 hotfix coverage, +368 recorder). No assertion was
  removed, weakened or skipped.
- **Unchanged and still unverified:** the Beta 2 HUD lifecycle and dashboard
  redraw fixes have not been confirmed on hardware, and the remaining lag spikes
  are not reproduced or eliminated here.

## v0.7.5-beta.1 — first official beta: verification, reliability and release preparation

- **No platform build could ever succeed, so v0.7.4 never produced a package.** `ApexEntryButton::onExit()` called `unscheduleAllCallbacks()`, which Geometry Dash 2.2081's `CCNode` does not declare; the binding is `unscheduleAllSelectors()`. Every platform build of the v0.7.4 revision failed in `src/main.cpp` with `error: use of undeclared identifier 'unscheduleAllCallbacks'`, so the deferred-open fix had never been compiled. It is corrected, and the scheduled `openDeferred` callback is cancelled by the call in this SDK that exists.
- **The dashboard advertised an older release than the one running.** The planned-section heading was a hardcoded literal (`NOT IMPLEMENTED IN v0.7.4`) while the package reported the current version, so the panel could tell a player they were on v0.7.4 after installing v0.7.5. The heading is now derived from the single `FLEET_APEX_VERSION` that the HUD footer and the package metadata already use. The ui_presentation assertion now compares the heading against the build version instead of against a literal.
- **A non-finite spike threshold silently disabled spike reporting.** `Profiler::setSpikeThreshold()` stored whatever it was given. A NaN threshold compares false against every sample, so no frame is ever classified as a spike again and the dashboard publishes a permanent zero count with no indication that the classification stopped working. A non-finite value is now rejected and the previous threshold is kept. Regression test: `test_spikeThresholdRejectsNonFinite`.
- **Lifecycle transitions now emit one diagnostic line each.** Level load start/completion, pause, resume, exit, and any session-generation change observed on a gameplay frame each log exactly one `[APEX-UI] lifecycle:` line, never per frame. This is the ordering evidence the unexpected-level-restart report needs; the restart itself is not reproduced or claimed fixed.
- **A resume observed without a pause is now covered.** `test_resumeWithoutPauseIsInert` proves a resume that did not end a pause leaves the session's retained window untouched, so a future close-path change cannot discard live measurements.
- **Audit results with no new fix.** The pause-entry tap/drag state machine, the dashboard scroll-preservation arithmetic, the profiler ordered-statistics cadence and the optimisation rollback path were re-audited: no new reproducible defect was found, so they are unchanged and their existing tests are kept.
- **Version metadata.** `mod.json`, the CMake project version, the `FLEET_APEX_VERSION` fallback, CI artifact names and the CI metadata assertion report `0.7.5` / `v0.7.5`. The prerelease identity `0.7.5-beta.1` lives in the Git tag and the release notes: the Geode manifest uses the numeric release version because the installed SDK's prerelease parsing could not be verified here, and an invalid manifest would stop the mod loading. Historical v0.7.4 records are unchanged.
- **Platform builds verified; device verification still outstanding.** CI run [47481592339](https://github.com/Xavynox/fleet-apex/actions/runs/47481592339) built and verified all five targets (Android arm64, Android arm32, Windows x64, macOS arm64, iOS arm64) on commit `ebac96e`, and those packages are the release assets. The v0.7.4 failure above is what made this the first successful platform build. No Android device was available, so the in-game checks remain unperformed on hardware.

## v0.7.4 — runtime verification and release hardening

- **Dashboard opened inside the APEX entry's own touch callback.** `ccTouchEnded` called the handler synchronously, and that handler created a `geode::Popup`. A Popup installs its own targeted touch delegate and keypad handler, so the touch dispatcher's delegate list was mutated while it was iterating that same list to dispatch the release. The open is now deferred to the next tick; the pending open is cancelled if the pause layer goes away first. A drag still never opens and a tap still opens once. The deferred open itself needs Cocos2d and a device, so it is NOT host-tested; only the geometry and gesture rules remain covered by `testDefaultAndTap` and `testDragMovesAndClamps`.
- **Missing `beginSession()` rollback regression test.** The v0.7.3 fix that keeps an applied record when the executor cannot restore it had no test through the session path. `test_beginSessionRollbackConsistency` now proves: a failed restore keeps the applied record and does not count a rollback; a successful restore clears it; repeated session transitions neither duplicate nor corrupt the record; and `endSession()` has the same semantics as `beginSession()`.
- **v0.7.4 device validation note.** `FLEET_APEX/docs/DEVICE_VALIDATION_V0.7.4.md` adds the 17-point in-game checklist (pause entry, dashboard scroll, repeated open/close, level lifecycle, restart) and states plainly that it has not been run.
- **Analysis-pipeline fixes carried onto this branch.** The v0.7.3 branch's runtime fixes (post-window analysis cadence, live-session static/dynamic counters, classifier confidence) were authored after `bf6bf35`, so they are ported here rather than lost; this branch would otherwise ship older behaviour than v0.7.3.
- **Version metadata.** Metadata, CI artifact names, the planned-section title and the docs report `0.7.4` / `v0.7.4`; the historical v0.7.3 records are unchanged.
- **Device verification still outstanding.** No device run was performed for v0.7.4. Dashboard scrolling, HUD dragging, pause-menu touch delivery and the deferred open remain unverified on hardware.

## v0.7.3 — runtime reliability and deep stability

- **Version metadata.** All metadata, CI artifact names and planned-section title now report `0.7.3` / `v0.7.3`. Host test suites and engine syntax gate remain green.
- **Device verification still outstanding.** No device run was performed for v0.7.3; dashboard scrolling, HUD dragging, pause-menu touch routing and profiler runtime behaviour remain unverified.

### Fixed
- **Passive analysis froze once the frame window filled.** `AdaptiveEngine::update()` drove its cadence from `PerformanceSnapshot::frameSamples`, which is the retained-window size and stops growing at the 120-sample capacity. After the first full window the cadence comparison never fired again, so a whole session kept a stale analysis (a spawned object never appeared). The snapshot now carries a monotonic `acceptedSamples` counter, and the cadence and session-reset detection compare that instead. Regression test: `test_updateAfterWindowSaturates`.
- **Legacy report confidence did not come from the classifier.** `AdaptiveEngine::getReport()` reported `0.9` for STABLE and `0.6` for every other valid classification, so a LOW-confidence `FRAME_TIME_UNSTABLE` result was presented as medium confidence. The classifier's own confidence now travels with the analysis result and is reported (HIGH 0.9, MEDIUM 0.6, LOW 0.3, and 0.0 when nothing was classified). Regression test: `test_reportConfidenceMatchesClassification`.
- **Live level additions left the static/dynamic counts stale.** After `endLevelScan()` published the profile, `LevelAnalyzer::addObject()` and `addParticleSystem()` moved `totalObjectCount` without moving the derived `staticObjectCount`/`dynamicObjectCount`, and a reclassification that changed staticness was ignored, so `static + dynamic != total` and the dashboard's STATIC/DYNAMIC OBJECTS rows disagreed with LEVEL OBJECTS. The derived counters are now maintained incrementally once the profile is published; the documented pre-scan "not finalised yet" values are unchanged. Regression test: `test_liveSessionCounterConsistency`.

# Changelog

## v0.7.2 — stability and bug elimination

### Fixed
- **Spike attribution after eviction.** `Profiler::evictOldest()` now shifts `recentSpikeIndex` with the retained window and clears it when the recorded spike itself is evicted. Before, a long session could report an ordinary 10 ms frame as the most recent spike, because the index still pointed at the sample's old position (the retained history had moved under it). Regression test: `test_spikeIndexFollowsWindow`.
- **Spike attribution after re-thresholding.** `setSpikeThreshold()` recomputes the recorded spike index along with the window's spike count, so a threshold change cannot leave the index on a frame the new threshold does not classify as a spike.
- **Window resize statistics.** `setHistorySize()` now republishes the exact mean, variance, spike count and ordered-statistics freshness of the retained samples. Before, the published mean, variance and spike count still described the larger window that had just been dropped. Regression test: `test_historyResizeRepublishesStatistics`.
- **Benchmark runs spanning two levels.** `FleetCore::onLevelLoadStarted()` stops a recording benchmark, so a level load that does not pass through `onLevelExit()` can no longer append another level's frames to the retained run. Regression test: `test_benchmarkStopsAtLevelTransition`.
- **GPU timer left recording across teardown.** `shutdown()` now stops the timer and frees its ring slots. Before, the next session started with `recording` still set: `apply()` refused to re-enable the capability (so it could never be reported as applied while queries kept flowing) and unpolled ready slots quietly consumed the ring. `~FleetCore()` deliberately touches no externally owned object, because static destruction order cannot guarantee that the ring outlives the core; Geode 5.11.1 has no unload event, so statics live until process exit. Regression test: `test_shutdownReleasesGpuTimer`.
- **Feature list claimed an unexecutable capability was available.** `EngineView` now reports `UNAVAILABLE IN THIS BUILD` when the policy permits a feature this build cannot execute, matching the status rows; `CPULiberationEngine::capabilities()` exposes `executable` separately from `permitted`. Before, a policy-permitted GPU timer with no timer ring was listed as `AVAILABLE` while the GPU TIMER row said `UNAVAILABLE`. Regression test: `test_missingGpuTiming`.
- **Duplicate object notifications left the histograms stale.** `LevelAnalyzer::addObject()` now moves an object's `objectDistribution` / `effectDistribution` entry when a repeated notification changes its type or effect category. Before, the old classification stayed counted, so the distributions disagreed with the stored objects and `endLevelScan()` could miss a complex-trigger or particle fact. Regression test: `test_duplicateReclassification`.
- **GPU timer reported as not applied while it recorded.** `FleetCore::apply(GpuTimer)` now confirms an already-recording timer instead of refusing it, and the layer still requires `active()` before recording. Before, the timer recorded by default with a backend installed but the actuation layer reported it as "not applied", so the interface contradicted the runtime.
- **Invalid particle cap applied instead of failing open.** `applyParticleBudget()` returned a sanitised default for an out-of-range nonzero cap, contradicting the documented rule that an invalid configuration fails open. It now returns the request unchanged, and `particleBudgetActive()` reports the same validity rule. Regression test: extended `test_particleBudget`.
- **Stale interface claims.** The HUD footer names the running version instead of hard-coded `V0.4`; the ENGINE STATUS row reports the live actuation layer instead of `NOT IMPLEMENTED`; a measured GPU sample is presented as measured; the planned-section title names v0.7.2. Regression tests: `test_measuredGpuTiming`, extended `test_optimisationFeaturesUnavailable`.
- **HUD rows frozen at build time.** The HUD now rebuilds its node set when the model's labels change, instead of writing a different row set into the old nodes. This can happen when the engine was not ready at attach time and later gains analysis rows.

### Stage 2 — runtime validation
- **APEX entry could still cover the pause menu (touch interception).** `placeApexCentre()` tried one escape, and the final clamp could put the button straight back into the pause-menu column (a 240×400 window was reproduced). The entry claims touches above the pause-menu items at priority −500, so it stole RESUME / RESTART / SETTINGS touches and they became unreachable. It now tries every escape and accepts only a centre whose button rectangle is actually clear; a drag is placed by the same rule, and when the window is too small to be clear the clamped point is kept instead of a made-up position. Regression test: `testCloseWindowStillClearsPauseColumn`.
- **Two-finger tap on the APEX entry.** `ccTouchBegan` overwrote the tracked gesture, so a second finger reset the drag origin and both releases dispatched the handler (the dashboard could be created twice). A second touch is now refused while one is tracked.
- **Preference change rebuilt the node tree inside its own touch callback.** `applyPreferences()` called `refresh()` → `rebuild()` directly from a control's `CCMenu` callback, deleting the `CCMenu`/`CCMenuItem` that Cocos2d was still executing — a use-after-free on every toggle press. The rebuild is now deferred to the next `update()` tick; the toggle press is handled once the callback has returned.
- **Simulated runtime sequence coverage.** `test_simulatedRuntimeSequence` drives 60 steady frames, two spikes, a pause/resume, a level transition and a shutdown through the real `FleetCore` seam with the deterministic clock, and checks frame time, FPS, spike count/index, sample counts and cross-level isolation. This is a simulation of the runtime path, NOT a device run.

### Changed
- Version metadata is `0.7.2` / `v0.7.2` everywhere, including the CI artifact names `fleet-apex-v0.7.2-*`.

### Unchanged
- **Runtime rules.** Simulation, emission, particle motion, collision and gameplay logic remain untouched; no optimisation is enabled by any of these fixes, and no per-frame allocation is added.
- **Platform.** Geometry Dash 2.2081 and Geode 5.11.1 are unchanged; the five-platform matrix, `-Werror` gate and full host suites are preserved. No new platform or GPU path is claimed.
- **GPU timing.** Still unavailable without a verified backend; the ring's availability is unchanged and no measurement is invented.

### Unverified
- **No device test was performed for v0.7.2, including the Stage 2 work.** Dashboard scrolling, pause-menu touch delivery, dragging the entry on hardware, repeated dashboard open/close, the deferred preference rebuild and in-game visual density remain unverified. Host tests prove the decision logic and the state machine, not the on-device touch dispatch. macOS/iOS compilation is not runtime proof.
- **No Android ARM64/ARM32, Windows x64 or macOS build was produced in this environment.** No Geode SDK, platform toolchain or network is available here, so those builds are unverified; the Geode-dependent UI sources (`PerformanceDashboard.cpp`, `PerformanceHUD.cpp`, `main.cpp`) were not compiled here.

## v0.7.1 — runtime controls, capability accuracy and stability

### Added
- **Accessible particle-budget controls.** The existing performance dashboard now has a PARTICLE BUDGET toggle and a bounded PARTICLE CAP selector, plus the trade-off explanation, platform availability and requested/effective diagnostics next to them.
- **Explicit consent and persistence.** The budget is OFF on a fresh install; enabling it is an explicit player action that discloses the visual-density change. Consent and cap are stored in Geode saved values and survive dashboard close, level exit/restart, game restart and mod reload. Invalid, zero or out-of-range caps are replaced with the default (1,500) and never applied.
- **Truthful status states.** The dashboard distinguishes unavailable on this platform, available but disabled, offered by PERFORMANCE with consent required, consented but not confirmed, and applied after executor confirmation. The control is disabled on Android and Windows, where the creation binding is inlined.
- **Bounded diagnostics counters.** Clamped-system, requested-particle and effective-particle totals are counted once per clamped creation, not per frame, and use saturating arithmetic.
- **v0.7.1 device validation procedure.** `FLEET_APEX/docs/DEVICE_VALIDATION_V0.7.1.md` separates Android, macOS and iOS procedures and requires real device evidence.

### Changed
- **Profile semantics.** BALANCED clears a previously granted budget consent when selected and discloses that; PERFORMANCE offers the budget but no longer treats the profile as consent; CUSTOM preserves individual settings; AUTO never enables it. A profile change no longer rewrites unrelated preferences.
- **Session and shutdown cleanup.** Session exit, shutdown and a cap change reconcile the runtime cap with the configured cap only after executor confirmation, so the two cannot drift apart.
- **Corrected stale claims.** `mod.json` and the dashboard no longer describe the particle-creation clamp as NOT WIRED or universally unavailable; the platform difference and hardware-verification status are documented.

### Unchanged
- **Runtime rules.** Simulation, emission, particle motion, collision and gameplay logic remain untouched; existing systems are not retroactively modified; invalid conditions fail open; no per-frame allocations are added.
- **Pause menu.** `PauseLayer::setupProgressBars()` is still not hooked; `PauseLayer::customSetup()` remains the only pause entry point.
- **GPU timing and rendering.** GPU time remains UNAVAILABLE without a verified backend. Batch filtering and particle render assist remain disabled and verification-gated. No guessed GPU API or pointer trick is added.
- **Five-platform matrix.** Android arm64, Android arm32, Windows x64, macOS and iOS arm64 builds and all host test suites are preserved.

### Unverified
- No device test was performed for v0.7.1. macOS and iOS compile the hook, but hook delivery and in-game visual behaviour remain unverified on hardware.

## v0.7.0 — verified runtime optimization

### Added
- **Particle allocation budget, wired (macOS + iOS).** `CCParticleSystemQuad::initWithTotalParticles` is now intercepted on the platforms where the Geode 5.11.1 binding exposes a real, non-inlined address (macOS and iOS). The requested count is clamped before `allocMemory()` runs, so the engine never allocates a larger buffer than it uses; simulation, emission and motion are untouched, and only newly created systems are affected. OFF by default and consent-gated (PERFORMANCE profile) because it reduces visual density; automatic optimisation never enables it independently. On Android and Windows the binding is inlined, so there is no safe interception point and the capability reports unavailable there. Requested and effective counts are recorded for diagnostics without per-frame allocations.
- **Executor-confirmed particle budget.** `FleetCore::available/apply/rollback/active` now handle `CpuParticleBudget` instead of refusing it, syncing the allocation cap with the confirmed state, so an action is only recorded APPLIED after the runtime change is confirmed.
- **Capability reporting.** `CpuParticleBudget` is now `implemented`, with per-platform `available()` and a limitation that names the inlined binding on Android and Windows.
- **Device validation procedure.** `FLEET_APEX/docs/DEVICE_VALIDATION_V0.7.md` documents a repeatable manual test plan (Android arm64 first, iOS kept separate) and requires device evidence before any runtime claim.

### Changed
- Artifact names for v0.7.0 used `v0.7.0` (`fleet-apex-v0.7.0-*`); v0.7.1 uses `fleet-apex-v0.7.1-*`.
- Version metadata for v0.7.0 was `0.7.0` / `v0.7.0`; v0.7.1 is `0.7.1` / `v0.7.1` everywhere.

### Unchanged
- Android arm64, Android arm32, Windows x64, macOS and iOS ARM64 builds remain green; the particle-budget hook is compiled only on Apple platforms.
- GPU timing remains UNAVAILABLE: no verified disjoint-timer-query backend is integrated.

## v0.6.1 — iOS platform

### Added
- **iOS arm64 build target.** The CMake project pins `CMAKE_OSX_ARCHITECTURES` to `arm64` when the Geode target platform is iOS, enables Objective-C++ only there, and links `Foundation`. The package contains exactly `xavynox.fleet-apex.ios.dylib`, and `mod.json` declares `"gd": { "ios": "2.2081" }`.
- **iOS thermal condition source.** `NSProcessInfo.thermalState` (nominal, fair, serious, critical) behind a small Objective-C++ bridge (`src/Engine/IOSThermalBridge.mm`). It is a condition, never a temperature; an out-of-range or failed answer stays unknown/unavailable; `NSProcessInfoThermalStateDidChangeNotification` keeps the cached value fresh between the bounded 1.5 s polls; the observer is removed by the owner's destructor at unload. No private API, no root and no shell command.
- **iOS platform identity.** `FleetCore::Platform::IOS` and `getPlatformString()` report `iOS`, so a benchmark environment no longer labels an iOS run as `macOS`.
- **CI iOS job.** `build-ios` builds on a macOS runner and fails unless exactly one `.geode` is produced, it contains only `xavynox.fleet-apex.ios.dylib`, `lipo -archs` says `arm64`, `LC_BUILD_VERSION` names the iOS device platform with a 14.0 minimum, and the packaged `mod.json` declares the iOS GD version and no `requires-patching` key. It uploads `fleet-apex-v0.6-ios-arm64`.
- **Bindings workaround for iOS.** For GD 2.2081 the bindings bind the standalone FMOD entry points on iOS only and the generated `GeneratedSource.cpp` uses `FMOD_RESULT`, `FMOD_DEBUG_MODE` and `FMOD_DEBUG_CALLBACK` without including `<fmod.hpp>`; the SDK adds `Geode/Bindings.hpp` as an INTERFACE precompiled header, which does not reach the bindings library's own sources. `CMakeLists.txt` force-includes that header for `GeodeBindings` on iOS, and only on iOS.
- **iOS thermal tests.** The thermal suite covers the Apple status mapping including out-of-range values, an unsupported source staying unavailable, iOS-derived fair/serious/critical reaching the automation policy unchanged, and a failed iOS read staying unknown (266 checks in the suite).

### Verified
- iOS compilation, package contents, binary architecture and package metadata are CI-verified.
- A real-device runtime test was **not** performed: hook delivery, the Foundation observer and the in-game HUD remain unverified on hardware.

### Unchanged
- Android arm64, Android arm32, Windows x64 and macOS keep building with the same jobs and the same tests; the iOS-only bindings workaround does not touch them.
- `requires-patching` is deliberately absent: Geode 5.11.1 reads that key as "requires JIT" and refuses to load the mod on a JIT-less loader.

## v0.6.0 — thermal intelligence

### Added
- **Thermal condition source.** A platform seam behind the device thermal condition, with explicit `nominal`, `fair`, `moderate`, `severe`, `critical`, `emergency`, `unknown` and `unavailable` states. Missing telemetry is never a healthy device. Android resolves the documented NDK thermal entry points at runtime, so API 30+ devices report a real condition while older targets keep their existing minimum SDK and report unsupported; Windows and macOS report unsupported because this build has no dependable, non-invasive source.
- **Bounded thermal probe.** At most one read per 1.5 s of monotonic time, O(1) and allocation-free on frames that are not due. A reading older than 5 s is stale and never current; a failed read stays unknown; a backwards clock forces a read instead of stalling the cadence.
- **Thermal-aware classification.** An over-target frame time under real thermal pressure with no dominant measured CPU/GPU share is classified `THERMALLY_CONSTRAINED` instead of being guessed. A measured CPU/GPU share is kept, with the thermal condition stated alongside it, so throttling is never reported as workload.
- **Thermal-aware automation policy.** Under real thermal pressure automation may only reduce FLEET APEX's own diagnostics workload; it never runs a rendering experiment or changes the visible frame. Rollback stays permitted, the per-session limits still apply, and the player's diagnostics switch always wins.
- **Benchmark environment metadata.** Every run records platform, architecture, mod and game version, frame-time target, start/end thermal condition, measurement sources and the player's conditions. No serial number, account or unrelated personal data is recorded.
- **Benchmark comparability rules.** A pair is rejected when the thermal conditions differ materially, and qualified when one is unknown. Average, median, P95, P99, worst, 1% low and CPU-callback deltas are reported only for a comparable pair, and one pair is still never presented as proven improvement.
- **`THERMAL INTELLIGENCE` and `BENCHMARK COMPARISON` dashboard sections.** Unavailable metrics say UNAVAILABLE, a missing temperature says N/A, and a measured improvement in one pair is labelled as unconfirmed rather than APPLIED.
- **242-check thermal host suite** plus the two new translation units in the engine syntax gate (16 units).

### Improved
- The dashboard no longer states that thermal awareness is only planned; it reports the real condition, its data availability, freshness and platform source.
- The particle-creation clamp remains explicitly NOT WIRED, and the dashboard says so instead of leaving it ambiguous.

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
