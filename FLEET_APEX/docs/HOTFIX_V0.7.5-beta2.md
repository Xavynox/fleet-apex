# FLEET APEX v0.7.5 Beta 2 (hotfix candidate)

Branch: `hotfix/v0.7.5-beta2-performance`
Base: `fdd9df3ad402fc9e183fcfaa02f772aa0c140527` (docs-only commit after
the Beta 1 tag)
Beta 1 remains published at
<https://github.com/Xavynox/fleet-apex/releases/tag/v0.7.5-beta.1> on `ebac96e`;
it is neither modified nor replaced.

This document is a candidate record. Nothing here has been published, tagged or
measured on a device.

## Reported regressions

1. Profiler HUD freezes after gameplay has run for a while, showing a stale FPS
   (~30.7), frame time (~32.54 ms) and CPU callback (~22.04 ms) while level
   progress advances.
2. The APEX dashboard flickers and its scrolling/content presentation is
   unstable.
3. FLEET APEX appears to make Geometry Dash slower, with severe frame-time
   spikes (peaks around 386 ms and 318 ms in the user's recording).

The recording is treated as runtime evidence about *what* is happening, not as
proof of a specific code cause.

## Root causes found in the v0.7.5 Beta 1 source

### 1. HUD freeze - update callback stopped for good

`PerformanceHUD::onExit()` called `unscheduleUpdate()`, and
`PerformanceHUD::onEnter()` did **not** schedule again: the callback was armed
only once in `init()`. Cocos2d does not restore an update callback on re-entry,
so any scene exit/re-entry cycle (a level restart, a new level, any
detach/attach) left the HUD visible with no callback at all. It then kept
drawing its last metric strings while gameplay continued, which is exactly the
frozen readout in the recording.

Fix: the callback is owned by `onEnter()`/`onExit()` only.
`ui::UpdateLifecycle` (new, host-testable) makes each transition idempotent:
- `onEnter()` re-arms exactly one `scheduleUpdate()` (after
  `unscheduleUpdate()`), resets the refresh accumulator and refreshes once;
- `onExit()` unschedules exactly when a callback is armed;
- `init()` no longer schedules anything.

### 2. Stale values presented as live

The HUD had no notion of "no new samples". Even with the callback fixed, a
profiler that stops producing samples would still show the last numbers as if
they were current.

Fix: `ui::SampleFreshness` (new, host-testable) tracks the profiler's monotonic
`acceptedSamples` counter. While a session is live and no new sample arrives for
2.0 s, the HUD footer changes to
`FLEET APEX V<version> - NO NEW SAMPLES <n>.nS` in the warning colour and one
rate-limited log line records the transition. New samples restore the footer and
log recovery once. This is separate from `orderedStatisticsFresh`, which only
describes the cached median/P99/worst window.

### 3. Unproven CPU sprite fast-path on by default

`config.enableSpriteFastPath` was `true` in `FleetCore::Config`, in the
`@on_mod` fresh-install configuration, and in the BALANCED, PERFORMANCE and
AUTO profile presets. The `CCSprite::draw()` hook then spends, for every
eligible sprite, a budget acquisition, a content-size lookup, two scale lookups,
an opacity lookup and a skip decision - while its own comment states that the
batched level-object path it cannot affect is what draws most of a level. That
is added CPU work for little or no saved work, and it is the "two actions
applied" the recording reports while automatic optimisation is off.

Fix: `CpuSpriteFastPath` is now experimental and **off by default**
everywhere: the config default, the fresh-install configuration, and the
BALANCED/PERFORMANCE/AUTO presets. Automation no longer selects it either:
`OptimizationLayer::evaluate()` only reduces FLEET APEX's own diagnostics
workload. The implementation and its runtime switch are preserved, so a player's
explicit setting can still enable it; no speed-up is claimed either way.

### 4. Unbounded per-frame position sweep

`GJBaseGameLayer::update(float)` re-read position fields for up to **192
objects on every gameplay frame** and handed each to the level analyzer. On a
large level that is unbounded derived-analysis work inside the gameplay
callback, and it is not needed for frame measurements.

Fix: the sweep is bounded and cadenced - a slice of at most 48 objects every
4th gameplay frame (16 objects every 12th frame when the diagnostics workload is
reduced). Frame-interval measurement is untouched: every frame is still
recorded by the profiler.

Coverage arithmetic (corrected 2026-12-06): the previous wording said a
10,000-object level is covered "in fewer than 1,000 frames". That is true only
for the **full** workload - `ceil(10000 / 48) x 4 = 836` frames, about 14 s at
60 FPS. The **reduced** workload is deliberately slower:
`ceil(10000 / 16) x 12 = 7,500` frames, about 125 s at 60 FPS. The reduced
cadence is a diagnostic-workload response to slow frames, not a claim of
full-speed coverage, and it is now stated that way here and asserted in
`tests/hotfix_performance_tests.cpp`.

### 5. Dashboard plot cleared and redrawn every refresh

`PerformanceDashboard::drawGraph()` cleared the `CCDrawNode` and rebuilt every
segment on each refresh (4 Hz by default), and rewrote every label with
`CCLabelBMFont::setString()` - which rebuilds a label's texture - even when the
text was identical. This is repeated work and repeated visual churn on an
unchanged plot.

Fix: `ui::GraphRedraw` (new, host-testable) computes a bounded 64-bit digest
over exactly the plotted points plus the scale. The plot is cleared and redrawn
only when that signature changes (new sample, eviction, spike change, scale
change, or the plot appearing/disappearing). Labels are rewritten only when
their text changes. A structural rebuild resets the signature so the next draw
is never skipped by stale state.

Also: the dashboard's update callback is now armed in `onEnter()` (and re-armed
on re-entry), the same lifecycle rule as the HUD.

## What is NOT claimed

- No device run was performed. The HUD resume, the plot stability and the
  frame-time improvement are **unverified on hardware**.
- The unexpected level restart is not reproduced and **not** claimed fixed; the
  lifecycle log lines exist to trace it.
- No frame measurement was dropped or smoothed to make numbers look better, and
  no threshold was lowered to hide overhead.
- No new optimisation feature was added.
- Beta 2 is **not** published or tagged.

## Test results (host)

Authoritative runner, `g++ 13.3.0`, `-std=c++17 -Wall -Wextra -Werror`.

| Suite | Checks | Failures |
| --- | --- | --- |
| profiler | 1,188 | 0 |
| performance_engine | 287 | 0 |
| thermal | 268 | 0 |
| level_analyzer | 153 | 0 |
| bottleneck_classifier | 90 | 0 |
| adaptive_engine | 89 | 0 |
| pipeline_integration | 170 | 0 |
| ui_presentation | 827 | 0 |
| ui_interaction | 123 | 0 |
| observability | 138 | 0 |
| hotfix_performance (new) | 74 | 0 |
| **Total** | **3,407** | **0** |

Baseline was 3,330. Changes: performance_engine +1 (default-refuses-followup
assertion), thermal +2 (new reasons/not-applied assertions), new hotfix suite
+74. Existing assertions were updated only where they encoded the old
"fast-path on by default" contract; none was removed or weakened.

New coverage (`tests/hotfix_performance_tests.cpp`):
- update callback: enter schedules once, duplicate enter does not double,
  exit unschedules, duplicate exit does not, re-entry re-arms (the Beta 1
  defect), repeated cycles stay balanced;
- sample freshness: new samples are fresh, age grows without samples, stale after
  2 s exactly once, new sample clears, loading sessions are never stale, a
  repeated accepted count is not a new sample;
- graph redraw: identical history never redraws, a new sample does, a spike flag
  change does, a rescale does, appearing/disappearing does, an eviction does;
- sprite fast-path: policy default off, BALANCED/PERFORMANCE/AUTO off, no
  profile activates it through the executor, the implementation is preserved
  and an explicit player setting still applies/rolls it back;
- rescan budget: bounded slice, bounded cadence, a 10,000-object level covered
  in 836 frames at the full workload and 7,500 frames at the reduced workload
  (both asserted exactly), plus workload reduction and recovery.

The update-callback and graph helpers contain no Cocos2d calls; their tests are
**simulations of the lifecycle contract**, not evidence about Cocos2d's
scheduler. The HUD itself needs a device to verify.

## Required runtime tests (not performed)

None of these has been run. The candidate is **not** verified on hardware.

1. Load a demanding level and let it run for several minutes.
2. Observe the HUD continuously: FPS and frame time must keep changing as
   new samples arrive.
3. Confirm the footer only shows `NO NEW SAMPLES` when sampling really stops.
4. Open the dashboard; scroll repeatedly top to bottom and back while samples
   keep arriving.
5. Confirm the plot does not flash and the scroll position does not jump.
6. Change dashboard settings (graph, level details, engine status, rate).
7. Close and reopen the dashboard several times.
8. Pause and resume; restart the level; load a second level.
9. Confirm no stale HUD data or dashboard numbers leak across sessions.
10. Confirm the applied count drops to 1 (diagnostics workload only) and that
    the sprite fast-path shows as DISABLED BY POLICY unless explicitly set.

### A/B protocol on the Samsung Galaxy M12

Samsung Galaxy M12, Android 13, Exynos 850, Mali-G52, Geometry Dash 2.2081,
Geode 5.11.1, Android arm64. Same level, same game version, same graphics
settings and comparable session length, at least three runs each:

- **A** Geometry Dash without FLEET APEX.
- **B** FLEET APEX installed, sprite fast-path disabled (the new default).
- **C** Sprite fast-path enabled explicitly, experimental comparison only.

Record average FPS, median, P95, P99 and worst frame time, the number of
severe frame spikes, CPU callback duration, process memory if a trustworthy
source exists, dashboard refresh overhead and HUD refresh behaviour. CPU callback
duration is **not** total CPU utilisation; no GPU metrics may be reported when
the platform has no GPU timer.

No performance gain may be claimed unless the repeated measurements support it.

## Evaluation of Beta 1's version metadata

The published Beta 1 package declares `"version": "v0.7.5"` with the prerelease
identity carried by the Git tag. Any Beta 2 package must be evaluated the same
way unless Geode's prerelease parsing is verified; an invalid manifest would
stop the mod loading.
