# FLEET APEX v0.7.1 — Device Validation Procedure

This document is a manual test plan. **No device test has been performed for
v0.7.1.** CI compilation, package inspection and host tests are not device
testing, and nothing below may be reported as verified until a real device run
produces the evidence described in the recording template.

## Scope

- Android arm64 is the first runtime-validation target.
- macOS and iOS runtime verification are kept separate; they are the only
  platforms where the particle-creation hook compiles.
- Android arm32 and Windows x64 must continue to report the particle budget
  **UNAVAILABLE**; no unsafe hook, guessed address or binary patch is allowed.
- GPU timing remains UNAVAILABLE without a verified backend. Batch filtering
  and particle render assist remain disabled and verification-gated.

## Prerequisites

- A device matching the target (Android arm64, a Mac, or an iOS arm64 device).
- Geometry Dash 2.2081 installed.
- Geode 5.11.1 installed.
- The `fleet-apex-v0.7.1-<platform>` `.geode` for that platform, installed
  through Geode.
- A way to capture logs (Geode log file / `adb logcat` on Android; Console on
  macOS/iOS).

## Procedure — every platform

Run each step in order and record the outcome in the template below.

1. **Installation and loading.** Install the `.geode`, launch Geometry Dash,
   and open the Geode mods list. FLEET APEX must appear, load without an
   error, and report version `v0.7.1`.
2. **HUD and pause access.** Enter a level. The compact HUD must appear (or
   follow a saved preference). Pause; the APEX entry must be present and the
   dashboard must open from it. No crash, and specifically no Android arm64
   pause crash (`PauseLayer::setupProgressBars` must not be hooked).
3. **Existing controls.** Drag the APEX entry: it must move, stay inside the
   window, and a drag must not open the dashboard. Open the dashboard and
   scroll: scrolling must work. Toggle HUD OVERLAY, FRAME-TIME GRAPH, LEVEL
   DETAILS, ENGINE STATUS, and cycle HUD POSITION and REFRESH RATE. Each must
   change the display, persist after closing and reopening the dashboard, and
   must not move the APEX entry or start gameplay input.
4. **Fresh-install default OFF.** With saved values cleared, open the
   dashboard. PARTICLE BUDGET must read **AVAILABLE - DISABLED** (or
   **UNAVAILABLE** where noted below), never APPLIED. The cap must read
   `1500`, and `BUDGET CLAMPS` must read `0`.
5. **Explicit consent.** Enable PARTICLE BUDGET with a single explicit action.
   The explanation that it lowers visual particle density must be visible
   before or at the moment of activation. After enabling, the status must move
   to **APPLIED** only if the executor confirms it; otherwise it must read
   **CONSENTED, NOT APPLIED**, never APPLIED.
6. **Persistence.** Close and reopen the dashboard; exit and re-enter the
   level; restart the game; reload the mod. The ON/OFF choice and the selected
   cap must survive every one of these. Unrelated dashboard preferences must
   not change the particle-budget choice.
7. **Cap selection and validation.** Cycle PARTICLE CAP and observe the
   configured cap and the cap in runtime. Change the cap while the feature is
   applied: the runtime cap must follow only after the executor confirms the
   re-application, never before. A zero, negative or absurd saved value must
   be replaced by `1500` rather than applied.
8. **Profiles.** Select BALANCED: the budget must be disabled (a previously
   granted consent is cleared and the dashboard discloses that). Select
   PERFORMANCE: the budget must be **offered**, not enabled; it still needs the
   explicit toggle. Select CUSTOM: the individual saved choice must be
   preserved. Select AUTO: the budget must never be enabled by automation.
   Thermal pressure must never enable it either.
9. **Actual clamping (macOS/iOS only).** With the budget applied, enter a
   level with a heavy particle effect and create new particle systems. The
   dashboard must show a non-zero `BUDGET CLAMPS` and a requested total at or
   above the effective total. The effect must keep running (fewer particles,
   not no effect), and no crash or visual corruption may occur. Existing
   systems must not be retroactively changed.
10. **Disabling restores allocation.** Disable the budget. Newly created
    particle systems must return to their requested particle count. The status
    must read **AVAILABLE - DISABLED**, and the runtime cap must no longer be
    reported as active.
11. **Optimisation apply/rollback.** Trigger another optimisation apply
    (manual or automatic with valid evidence) and confirm APPLIED. Force a
    rollback and confirm the previous runtime behaviour is restored before the
    applied state is cleared.
12. **Thermal and memory reporting.** On Android, the thermal condition must
    reflect the device (or report unavailable on older API levels). Process
    memory must be a real OS reading, labelled process memory. Where no thermal
    source exists, the status must say unavailable.
13. **Longer session.** Play for an extended session. No crash, no stuck GPU
    query, no unbounded log growth, no repeated initialisation, and no
    drift between the configured cap and the runtime cap.

## Platform-specific expectations

### Android arm64 / arm32

- Mod loads, HUD appears, pause menu works, dashboard opens.
- PARTICLE BUDGET must report **UNAVAILABLE** and its control must be
  disabled; the OPTIMISATION section must name the inlined binding. It must
  never claim APPLIED, and enabling it must not execute.
- Thermal and process-memory reporting must remain truthful.
- The pause menu must not crash (no `PauseLayer::setupProgressBars` hook).

### macOS

- Mod loads, the particle control is accessible, and explicit activation works.
- The selected cap must affect only newly created particle systems; disabling
  must restore the requested count for new systems.
- Dashboard counters must update after real creation events; ordinary frames
  must not increment them.
- No crash or visual corruption may occur.
- Hook delivery and visuals remain device-unverified until this run is
  recorded.

### iOS arm64

- Keep iOS verification separate from Android and macOS.
- Mod loads, the particle control is accessible, and explicit activation
  works.
- Allocation behaviour and the clamped counters must match the selected cap.
- Touch input, the dashboard and the pause menu must remain stable; no
  observer or lifecycle regression may occur.
- No crash or visual corruption may occur.
- Hardware verification remains outstanding until this run is recorded.

## Recording template

For each run, record:

- Device and OS (model, Android/iOS/macOS version).
- Game and Geode versions (GD 2.2081, Geode 5.11.1).
- Mod version (`v0.7.1`).
- Platform architecture (arm64 / arm32 / x86_64).
- Enabled settings (profile, particle budget consent and cap, automation,
  diagnostics workload).
- Test outcome per step (pass / fail / not applicable), with the step number.
- Particle-budget observations: enabled/disabled, cap, status label,
  `BUDGET CLAMPS`, requested/effective totals, and whether new effects still
  ran.
- Relevant logs (Geode log excerpt or `adb logcat` excerpt).
- Known issues.

## Claim policy

CI compilation and package inspection are not device testing. A feature is
runtime-verified only when a completed recording template with real device
evidence exists. Until then, the dashboard and documentation must report the
particle budget as unverified on hardware, and no device result may be
invented.
