# FLEET APEX Changelog

## v0.4.0 — Observation, not modification

This release is a diagnostics build. It measures and explains Geometry Dash's
frame pacing; it does not change how the game runs. No optimisation is applied
anywhere, by default or otherwise.

### Runtime instrumentation

- **Frame interval measurement.** `CCDirector::drawScene` is hooked to observe one
  frame interval per frame. The first observation only establishes the timestamp
  baseline; a pause discards the window and the baseline, so a pause can never be
  reported as a multi-second frame.
- **Gameplay callback duration.** The gameplay update
  (`GJBaseGameLayer::update`, the per-frame callback inherited by `PlayLayer`) is
  now bracketed. The reported number is the CPU execution time of that one
  callback. It is **not** the frame interval and **not** total CPU usage.
  Measured at most once per callback: a nested entry, a duplicated end or an
  unbalanced end cannot produce or double-count a duration.

### Level analysis

- Objects are identified by their own unique id, from the initial scan and from
  later additions alike, so a repeated notification updates an object instead of
  counting it twice.
- Objects added after the level has loaded (spawners, triggers) are now tracked.
- **Verified removal** is now tracked: an object destroyed by the game is removed
  from the profile and from the spatial grid, and a repeated removal is a no-op.
- Spatial regions are maintained incrementally as objects are added, moved and
  removed. No full rescan is needed to keep the distribution current.
- **Movement is sampled, not continuous.** GD 2.2081 exposes no hookable
  per-object movement callback, so positions are re-read from the live object
  list in bounded slices, a fraction of a second apart. Do not read a stale
  bucket as a continuous trace.
- Objects without a stable unique id are not tracked individually. That is a
  stated limitation, not a measurement.

### Honest status reporting

- **CPU Liberation** remains **NOT IMPLEMENTED**. Its action entry points now
  report failure and never claim success; previously they recorded an action and
  returned success while nothing had been applied.
- **GPU Assist** remains **NOT IMPLEMENTED**, and now says so through
  `isImplemented()` / `implementationStatus()`. Its empty analysis means "no
  verified candidate", not "nothing to optimise".
- **Automatic optimisation** stays passive: `shouldOptimize` is always false.
- GPU time, process memory, draw calls, visible-object count and particle count
  remain **unavailable**: no verified producer exists for any of them.
- Recommendations never claim that an optimisation was applied. The dashboard
  states plainly that no applied optimisation exists in this build.

### Interface

- The HUD's CPU line is now labelled **CPU CALLBACK** and shows the instrumented
  callback duration, or `NOT INSTRUMENTED`.
- Measurements are distinguished as **missing**, **stale**, **insufficient**
  (real value, below the classifier's minimum sample basis) and **valid**, in
  both the HUD and the dashboard.
- Structural weight remains a **dimensionless** heuristic and is never presented
  as a measured runtime bottleneck.

### Fixes carried over from Stage 4A

- The APEX pause-menu entry can be dragged, keeps its position as a fraction of
  the screen, and stays clear of the pause menu's own controls.
- Opening the dashboard hides the HUD without overwriting the saved preference.
- The dashboard restores its scroll offset after a rebuild instead of jumping.
- **`PauseLayer::setupProgressBars()` is not hooked.** It corrupted
  `PauseLayer::create` on Android arm64; `PauseLayer::customSetup()` is the
  single pause-menu entry hook.

### Compatibility

Geometry Dash 2.2081, Geode SDK 5.11.1, Windows x64, macOS, Android arm64 and
arm32. All features are disabled by default except passive measurement.
