# FLEET APEX v0.7.0 — Device Validation Procedure

> Historical: this plan describes v0.7.0. Use
> [`DEVICE_VALIDATION_V0.7.1.md`](DEVICE_VALIDATION_V0.7.1.md) for v0.7.1,
> which adds the dashboard particle-budget consent and cap procedure.

This document is a manual test plan. **No device test has been performed yet.**
CI compilation and package inspection are not device testing, and nothing below
may be reported as verified until a real device run produces the evidence
described in the recording template.

## Scope

- First runtime-validation target: **Android arm64**.
- iOS runtime verification is kept **separate** (see the iOS section).
- GPU timing and GPU/rendering optimisations remain **UNAVAILABLE** until a
  verified backend or draw path exists; they are not part of this plan.

## Prerequisites

- A device matching the target (Android arm64, or an iOS device for the iOS
  section).
- Geometry Dash 2.2081 installed.
- Geode 5.11.1 installed.
- The v0.7.0 `.geode` for the matching platform, installed through Geode.
- A way to capture logs (Geode log file / `adb logcat` on Android).

## Procedure

Run each step in order. Record the outcome in the template below.

1. **Installation and mod loading.** Install the `.geode`, launch Geometry
   Dash, open the Geode mods list. FLEET APEX must appear, load without an
   error, and report version `v0.7.0`.
2. **HUD visibility.** Enter a level. The compact HUD must be visible on a
   fresh install (or follow a saved preference). It must show FPS, FRAME,
   STATE, CPU CALLBACK, GPU and STATS lines, with `GPU` reporting unavailable
   rather than a number.
3. **Pause-menu access.** Pause the level. The APEX entry must be present and
   the dashboard must open from it. The game must not crash (in particular on
   Android arm64, where `PauseLayer::setupProgressBars` previously caused a
   SIGILL — that hook must not be present).
4. **HUD dragging.** Drag the APEX entry. It must move, stay inside the window,
   and a drag must not also open the dashboard. The position must persist
   across a restart.
5. **Dashboard scrolling.** Open the dashboard and scroll it. Scrolling must
   work and must not trigger gameplay input or alter the level state.
6. **Pause and resume.** Pause, wait, resume. Frame timing must not span the
   pause; no measurement may be taken across the pause/resume boundary.
7. **Level restart and exit.** Restart and exit the level. Active optimisations
   must roll back on exit; no dangling session or UI object may remain.
8. **Particle budget OFF versus ON.** With the budget OFF, particle counts must
   be unchanged. Enable it with the explicit dashboard action (PERFORMANCE only
   offers it and does not grant consent), enter a level with a heavy particle
   effect, and confirm the effect still runs with reduced density and no crash.
   The dashboard must report the budget as applied only after confirmation, and
   show requested/effective counts.
9. **Optimisation apply and rollback.** Trigger an apply (manual or automatic
   with valid evidence) and confirm the dashboard reports APPLIED. Force a
   rollback (materially worse frame time or manual) and confirm the previous
   runtime behaviour is restored before the applied state is cleared.
10. **Thermal and memory reporting.** On Android, the thermal condition must
    reflect the device (or report unavailable on older API levels). Process
    memory must be a real OS reading, labelled process memory, never a
    fabricated value. On platforms without a thermal source, the status must
    say unavailable.
11. **Runtime stability during a longer session.** Play for an extended
    session. No crash, no stuck GPU query, no unbounded log growth, no
    repeated initialisation.

## Recording template

For each run, record:

- Device and OS (model, Android/iOS version).
- Game and Geode versions (GD 2.2081, Geode 5.11.1).
- Mod version (v0.7.0).
- Platform architecture (arm64).
- Enabled settings (profile, particle budget cap, automation, etc.).
- Test outcome per step (pass / fail / not applicable), with the step number.
- Relevant logs (Geode log excerpt or `adb logcat` excerpt).
- Known issues.

## Platform notes

- **Android arm64 (first target).** Thermal uses the documented NDK entry
  points on API 30+; older API levels report unsupported. Process memory uses
  `/proc/self/statm`. Particle budget is **unavailable** here because the
  binding is inlined.
- **iOS.** Keep runtime verification separate from Android. The particle
  budget is wired (the binding has a real address), thermal uses
  `NSProcessInfo.thermalState`, and process memory uses `task_info`. No
  device test has been performed.

## Claim policy

CI compilation and package inspection are not device testing. A feature is
only runtime-verified when a completed recording template with device evidence
exists. Until then, the dashboard and documentation must report the feature as
unverified on device.