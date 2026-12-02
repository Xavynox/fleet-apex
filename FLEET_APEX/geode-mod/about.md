# FLEET APEX
### Geometry Dash performance diagnostics

**Measure the frame. Inspect the level. Follow the evidence.**

FLEET APEX is an experimental diagnostics mod for Geometry Dash. It provides an in-game view of frame pacing, the cost of the gameplay callback, and a structural picture of the loaded level as it changes. Its purpose is to help players understand the information the game exposes—not to promise an FPS boost or silently alter gameplay.

## What v0.4 includes

### Frame-time monitoring
- Frame intervals observed during active gameplay, with FPS derived from valid intervals.
- A retained frame history with average frame time, variance, spike count, and ordered statistics such as median, 99th percentile, and worst frame.
- Freshness information for ordered statistics, so an older cached value is not presented as current.
- Session-aware measurement: menu/loading time is not attributed to a level, and pause/resume resets the interval baseline to avoid counting the pause duration as a frame.

### Gameplay callback timing
- The per-frame gameplay callback (`GJBaseGameLayer::update`, inherited by `PlayLayer`) is bracketed with a scoped timer.
- The reported figure is the CPU duration of that one callback. It is **not** the frame interval and **not** total CPU usage, and the interface never presents it as either.
- A callback is measured at most once: a nested entry, a duplicated end, or an unbalanced end cannot produce or double-count a duration.

### Level structure and object lifecycle
- A scan of the level objects present after `PlayLayer::init`, giving object totals, a heuristic static/dynamic split, and spatial distribution across occupied regions.
- Objects are identified by their own unique id, so a repeated notification updates an object instead of counting it twice.
- Objects added after the level loads (spawners, triggers) are tracked, and objects the game verifiably destroys are removed from the profile and from the spatial grid.
- Spatial regions are maintained incrementally, and nothing is retained across a level exit.
- A dimensionless structural-weight estimate derived from level content.

The structural-weight estimate is a heuristic, **not** CPU time, GPU time, a measured rendering cost, or an FPS prediction.

### In-game interface
- A compact performance HUD during gameplay, with a dedicated **CPU CALLBACK** line.
- A scrollable dashboard with frame-timing, level-structure, session, and display information.
- An optional frame-time graph and controls for HUD visibility, graph visibility, level details, engine status, HUD position, and refresh rate.
- A draggable APEX entry in the pause menu, with its position saved relative to the screen.
- Dashboard refreshes preserve the current scroll position when its contents change.

## Measurement limitations

FLEET APEX deliberately distinguishes measured values from unavailable ones. Every value says which it is:

- **missing** — nothing produced it in this build;
- **stale** — a real value from an earlier state of the window;
- **insufficient** — a real value on too few samples for a settled figure;
- **valid** — measured and current.

Unavailable in this build:

- **GPU execution time:** not measured.
- **Process memory and draw calls:** no verified runtime collector is connected.
- **Visible-object and particle counts:** no verified runtime collector is connected.
- **Movement:** GD 2.2081 exposes no hookable per-object movement callback, so positions are re-read in bounded slices a fraction of a second apart. A spatial bucket is not a continuous trace.
- **Objects without a stable unique id:** not tracked individually.

Unavailable measurements must remain marked unavailable. They must not be replaced with plausible-looking zeroes or estimates presented as real measurements.

## Optimization status

v0.4 is a passive-diagnostics release. CPU Liberation, GPU Assist, and active automatic optimization are **not implemented as working gameplay optimizations**. They remain disabled. Their action entry points report failure rather than success, their status is readable from the dashboard, and the mod does not claim to apply optimization actions or guarantee improved performance.

## Compatibility

- Geometry Dash 2.2081
- Geode SDK target 5.11.1
- CI build targets: Android ARM64, Android ARM32, Windows x64, and macOS

FLEET APEX is under active development. Interpret each result using its validity, freshness, and measurement notes in the dashboard.

---

**FLEET APEX — Understand the bottleneck before attempting to change it.**
