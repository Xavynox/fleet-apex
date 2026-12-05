# FLEET APEX v0.7.4 — device validation

This is the manual procedure for the release-readiness checks that cannot be
performed by the host test suite or by CI. It does **not** claim that any of
them has been performed.

No device run has been performed for v0.7.4 at the time this document was
written. The target environment is:

- Samsung Galaxy M12, Android 13, arm64-v8a
- Geometry Dash 2.2081
- Geode SDK 5.11.1 (the `mod.json` target for `android64`)

The v0.7.1 procedure (`DEVICE_VALIDATION_V0.7.1.md`) and the v0.7.3 notes
still apply to the measurement, thermal and particle-budget checks. This
document covers the interaction and lifecycle checks that v0.7.2 changed and
v0.7.4 re-audited.

## What host tests do and do not prove

Host tests compile and run the production decision logic: the drag threshold,
the placement escapes, the scroll offset conversion, the deferred-open state
machine and the `OptimizationLayer` session rules. They do **not** prove that
Cocos2d delivers the touch to this node, that `ScrollLayer` clamps and reports
the content position as documented on the device, that the popup clips at these
coordinates, or that a level is not reset by any of it. Those are the runtime
concerns below.

## Prerequisites

1. Install the CI artifact `fleet-apex-v0.7.4-android64` (the `.geode` package)
   on the device with the Geode installer.
2. Enable Geode's log overlay, or keep `adb logcat` open filtered on
   `[APEX-UI]`. Every step below has a log line.
3. Start Geometry Dash and load any level (e.g. Stereo Madness).

## Checklist

### Pause menu and the APEX entry

1. Launch Geometry Dash and load a level. Confirm the HUD is visible.
2. Pause the game. Confirm the **APEX** entry appears.
3. Drag the entry to several positions, including the centre of the screen and
   each corner, releasing each time.
4. Tap the entry and confirm the dashboard opens exactly once (one
   `dashboard: create returned a panel` line, not two).
5. Confirm every essential pause-menu button still works: RESUME, RESTART,
   SETTINGS, EXIT. No button may be covered by the entry at any position.
6. Attempt a two-finger tap on the entry: the dashboard must open at most
   once.

### Dashboard

7. Scroll through the entire dashboard in both directions, slowly and with
   flings. Content must follow the finger and stop at both ends.
8. Toggle a dashboard control (e.g. FRAME-TIME GRAPH) while scrolled to the
   middle. The scroll position must stay where it was, and the rebuild line in
   the log must report `scroll N -> N` with the same offset.
9. Scroll to the bottom, then close and reopen the dashboard. It must open at
   the top (a fresh panel) and stay responsive.
10. Verify the dashboard cannot obstruct pause-menu controls while open, and
    that closing it returns to the pause menu with no stale touch ownership
    (every pause button responds afterwards).

### Level lifecycle

11. Resume gameplay and confirm input works normally (no spurious jump or
    pause).
12. Open and close the dashboard repeatedly during gameplay pauses. The player
    must never be returned to the start of the level and progress must not
    reset.
13. Confirm that a legitimate death, a manual restart and a level transition
    still work as Geometry Dash intends them to.
14. Exit the level and load another one. Confirm the HUD and dashboard describe
    the new level (new context line, new session generation).
15. Check that profiler and optimisation state does not leak across levels:
    the session counters restart, and no optimisation stays applied from the
    previous level.
16. Confirm the in-game APEX log shows no `hook`/`delegate` errors and no
    post-teardown callback (no `APEX-UI` line after `hud: detached`).
17. Restart Geometry Dash. Confirm the entry keeps its saved position and the
    dashboard/HUD preferences are exactly as saved.

## Recording

For each step record: pass / fail, the device build, the `[APEX-UI]` log lines
and, for a failure, whether the level restarted, the dashboard opened twice or
a pause button lost its touch. Do not record a step as passed from reading the
code or from a host test.

## Claim policy

Until this checklist has been run on a device, the release is reported as
**HOST-TESTED — PLATFORM BUILDS NOT VERIFIED — DEVICE TESTING OUTSTANDING**
(if no platform build was produced here) or **HOST-TESTED — PLATFORM BUILDS
VERIFIED — DEVICE TESTING OUTSTANDING** (if the CI matrix produced and verified
every package). The device-related items in the changelog stay unverified.
