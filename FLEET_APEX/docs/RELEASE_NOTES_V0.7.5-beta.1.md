# FLEET APEX v0.7.5 Beta 1

> **This is a prerelease.** It is the project's first official beta and it may
> contain bugs. Read the known issues before installing.

## What this beta changes

- **The mod now builds at all.** v0.7.4 called `unscheduleAllCallbacks()`, which
  Geometry Dash 2.2081's `CCNode` does not declare, so every platform build
  failed in `src/main.cpp` and no package was ever produced. The call is now
  `unscheduleAllSelectors()`, the binding this SDK actually has.
- **Dashboard version label.** The dashboard's planned-section heading was a
  hardcoded literal, so it could advertise an older release than the one
  installed. It is now derived from the single build version the HUD footer and
  the package metadata also use.
- **Spike threshold validation.** `Profiler::setSpikeThreshold()` no longer
  stores a non-finite value. A NaN threshold classified no frame as a spike for
  the rest of the session and published a permanent zero; the previous
  threshold is now kept.
- **Lifecycle diagnostics.** Level load start/completion, pause, resume, exit and
  any session-generation change seen on a gameplay frame each emit exactly one
  `[APEX-UI] lifecycle:` line. Nothing is logged per frame.
- **New regression tests.** `test_spikeThresholdRejectsNonFinite` and
  `test_resumeWithoutPauseIsInert`, plus the strengthened dashboard-heading
  assertion.

All v0.7.4 fixes are carried forward.

## Carried forward from v0.7.4 / v0.7.3

- The dashboard is no longer created inside the APEX entry's own touch callback
  (the popup's touch and keypad delegates mutated the dispatcher's delegate
  list mid-dispatch).
- The pause-menu entry never covers the pause menu's own control column, and a
  drag never opens the dashboard.
- Dashboard scrolling preserves its offset across a structural rebuild.
- The retained-window spike index, live-session static/dynamic counters,
  post-window analysis cadence, classifier confidence reporting, GPU-timer
  state across shutdown and window-resize statistics are all fixed and covered
  by regression tests.

## Compatibility

| Item | Version |
| --- | --- |
| Geometry Dash | 2.2081 (Android, Windows, macOS, iOS) |
| Geode SDK | 5.11.1 |
| Architectures | Android arm64, Android arm32, Windows x64, macOS, iOS arm64 |

Geometry Dash 2.209 is **not** supported.

## Fixes: what is and is not verified

- The full host suite is green (see the release build log and the checksums
  file). It proves the engine and presentation logic only.
- **No platform build was performed for this beta in the environment used to
  prepare it**, and **no device run was performed**. No `.geode` package is
  attached to this draft because no genuine build artifact exists.
- The unexpected return-to-start-of-level report is **not** reproduced and is
  **not** claimed fixed. The new `[APEX-UI] lifecycle:` lines exist to capture
  the ordering evidence needed to diagnose it on a device.

## Known issues

- Dashboard scrolling, HUD/entry dragging, pause-menu touch delivery and the
  deferred dashboard open are **unverified on hardware**.
- The unexpected level reset remains **unconfirmed**; it may still occur.
- No installable artifact is attached to this draft release. Do not install an
  unverified binary: publish only after the release CI produces and verifies a
  genuine Android arm64 `.geode` artifact from this commit.

## Installation

Deferred until a verified artifact exists. When it does, the package installs
through Geode like any other mod and is off by default where it changes what is
drawn (the particle budget is explicit opt-in).

## Validation

The manual checklist is in `FLEET_APEX/docs/DEVICE_VALIDATION_V0.7.5.md`. It has
not been run.
