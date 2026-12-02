# Changelog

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
