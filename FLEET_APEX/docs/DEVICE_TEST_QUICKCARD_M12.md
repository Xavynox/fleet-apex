# FLEET APEX v0.7.10 - Galaxy M12 quick card

One page. Full detail: `docs/DEVICE_TEST_PROTOCOL_M12.md`.
Install handoff: `docs/DEVICE_TEST_HANDOFF_M12_RUN147.md`.
Source: CI run #147 (`49682368309`), commit `729fa0f`, artifact
`fleet-apex-v0.7.10-android64`.
Package: `xavynox.fleet-apex.geode`, SHA-256
`f388d9cc57a3cb0e5d26572a20eeeed53cea63e6dadc3f2ae1bba0b835ecbd4a`.
Geometry Dash must be `2.2081`. No root. No PC.

---

## T0 - Reach the files (do this first, stop if it fails)

1. Install the `.geode` from the CI run #147 archive. Read its SHA-256 and write it down.
   Stop if it differs from the value above.
2. Open a file manager with "All files access". Go to
   `/storage/emulated/0/Android/media/com.geode.launcher/`.
   - mod save folder: `save/geode/mods/xavynox.fleet-apex/`
   - log folder: `game/geode/logs/`
3. Make a second folder for copies, for example `Pictures/M12-T1`.
4. PASS: you can see both folders. FAIL: no route works - write `T0 FAIL` and stop.

Every dashboard row you cannot show on a file: take a screenshot.

---

## T1 - GL probe from a cold start

1. Force-stop Geometry Dash. Start it. Enter a level. Pause. Tap `APEX`.
2. Find the `GL PROBE` rows. Write down every value before you touch a button.
3. Tap `RUN GL PROBE` once. Watch `GL PROBE` for 10 seconds. Note each value.
4. Wait for `COMPLETE`, `FAILED` or `TIMED_OUT`. Then tap `EXPORT LOG`.
5. Copy `gl-diagnostics/fleet-gl-diagnostics.txt` to your copy folder as `T1-cold.txt`.
6. In the file, check `CONTEXT CURRENT: 1`, `RESULT:`, `REPORT TIME:` and the
   `PLATFORM:` line. The arm64 package must show `android arm64/aarch64`; the arm32
   package shows `android arm32/armeabi-v7a`. Also check
   `eglGetCurrentContext=RESOLVED`.
7. PASS: a final state is reached and the file exists. FAIL: the probe waits more than 10
   seconds, or no file appears and no failure text appears.

---

## T2 - GL context across Home and screen lock

The report has one fixed file name. Copy it after each probe, or you lose the comparison.

1. Press Home. Wait 5 seconds. Return, resume, pause, open the dashboard.
2. Tap `RUN GL PROBE`. Wait for a final state. Tap `EXPORT LOG`. Copy as `T2a-after-home.txt`.
3. Lock the screen. Wait 10 seconds. Unlock. Return, resume, pause, open the dashboard.
4. Tap `RUN GL PROBE`. Wait. Tap `EXPORT LOG`. Copy as `T2b-after-lock.txt`.
5. Compare `CONTEXT:` in the three files. It is `display:context:surface`, three hex values.

| Field | Meaning | Change means |
|---|---|---|
| 1st, display | EGLDisplay | a new display object (rare) |
| 2nd, context | EGLContext | the context changed |
| 3rd, surface | EGLSurface | the surface changed; normal after backgrounding |

Only the 2nd field is about the context. Android usually destroys the surface when the app
goes to the background.

6. Write the case you saw: (a) whole line the same and `REPORT TIME:` unchanged = cache hit;
   (c) whole line different = fresh run. Case (b), same line and a fresh run, cannot happen in
   this build: a fresh run on the same context needs `requestRefresh()`, and no dashboard
   button calls it.
7. PASS: three files exist, the game does not crash, every probe reaches a final state.
8. FAIL: a crash, a freeze, a probe that never finishes, or a missing file.

---

## Results line (fill in and send back)

```
model=<...> build=<...> android=<...> abi=<... or UNVERIFIED> gd=<...> launcher=<...>
sha256=<...> battery=<...>% charging=<yes/no> thermal_start=<...> thermal_end=<...>
brightness=<...> power_saving=off refresh=<...> gd_fps_cap=<...>

T0=<PASS/FAIL/NOT RUN> T1=<PASS/FAIL/NOT RUN> T2=<PASS/FAIL/NOT RUN> T2_state=<a/c>
notes:
```
