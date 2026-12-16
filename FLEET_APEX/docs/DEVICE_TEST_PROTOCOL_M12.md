# FLEET APEX v0.7.10 - Samsung Galaxy M12 device test protocol

Purpose: turn "not verified on a device" into evidence that a maintainer can read.
One person with the phone alone can run every step. No root. No PC. Every adb step is
OPTIONAL and marked so.

The protocol does not claim any performance result. It records behaviour: which states
appear, which files are written, and what the phone shows.

Target build: FLEET APEX `v0.7.10`, Geode `5.11.1`, Geometry Dash `2.2081`, Android.
Reference device: Samsung Galaxy M12 (SM-M127G), Android 13, Exynos 850, Mali-G52.

---

## 0. Rules for the tester

1. Run the tests in order. Start with T0. Then T1, because T2 compares against T1.
2. Write down what you see. A screenshot is better than a memory.
3. Do not change a setting in the middle of a test. If you must, stop the test and start it again.
4. Use the words PASS or FAIL only against the stated PASS/FAIL criteria. If you did not run it, write NOT RUN.
5. Record every surprise, even when the test passed.
6. The mod writes files into its own save folder. Find that folder once (T0) and keep a second folder for your copies.
7. A one-page version of T0, T1 and T2 is in `docs/DEVICE_TEST_QUICKCARD_M12.md`.

---

## T0 - Reach the files on the phone (do this before T1)

Purpose: prove that you can read the mod's files on a non-rooted phone. If T0 fails, stop.
Without a file you have a memory, not a record.

### T0.1 Routes to the files

Try these routes in order. Write down which one worked.

1. **The full path printed in the log.** The mod prints its export path once at load
   (`src/main.cpp:240-241`, line `GL diagnostic log directory=<path>/gl-diagnostics`). This
   route confirms the path. It does not open the folder by itself.
2. **A file manager with "All files access".** On Android 13, `Android/data` is closed to
   file managers. `Android/media` stays open, and the Geode launcher keeps its base folder
   there. Expected paths:
   - base folder: `/storage/emulated/0/Android/media/com.geode.launcher/` (Geode docs,
     "Creating and building a new mod", give this base for the mods folder)
   - log folder: base + `game/geode/logs/` (launcher `LaunchUtils.kt`,
     `getGeodeLogsDirectory`)
   - crash logs: base + `game/geode/crashlogs/` (same file, `getCrashDirectory`)
   - this mod's save folder: base + `save/geode/mods/xavynox.fleet-apex/`
     (`getSaveDir()` = base + `save`; `getModsSaveDir()` = `getGeodeSaveDir()` + `mods`,
     from Geode `Dirs.hpp`)
   - GL report: `.../xavynox.fleet-apex/gl-diagnostics/fleet-gl-diagnostics.txt`
   - benchmark export: `.../xavynox.fleet-apex/benchmarks/<run-id>.json` and `.txt`
   The name of the log file inside `game/geode/logs/`: UNVERIFIED.
3. **The launcher's own viewers.** The launcher README lists the intents
   `geode-launcher://logs` and `geode-launcher://crashes`. Whether each opens a folder or
   only shows text: UNVERIFIED.
4. **The launcher's "Open file manager" button.** Seen in a launcher issue thread. Whether
   this launcher build has it: UNVERIFIED.
5. **ADB.** It needs a PC and developer options. Not a route for this test. Skip it.

Then make a second folder for your copies, for example `Pictures/M12-T1`, and copy every
produced file there after each test. The GL report has one fixed file name and is
overwritten on every write, so a copy is the only record.

### T0.2 Screenshot fallback for every dashboard row

A screenshot is evidence. Take one for each block below when you cannot show a file.

| Block or row | Screenshot to take |
|---|---|
| `GL PROBE`, `GL_VERSION`, `GL_RENDERER`, `GLSL`, `COMPUTE TEST`, `PROBE FAILURE`, `REPORT FILE` | after each probe, and after `EXPORT LOG` |
| `BENCHMARK CAPTURE (DIAGNOSTIC)` block | before `START`, after `STOP`, after `EXPORT` |
| `GAME WORKLOAD OPTIMISATIONS` block | in each operating mode |
| `PARTICLE BUDGET` and `PARTICLE CAP` | in each operating mode |
| dashboard footer `FLEET APEX V0.7.10` | one shot at the start |
| `THERMAL STATUS` | before each test |

### T0.3 Result

PASS: at least one route in T0.1 shows you the mod's save folder and the log folder.
FAIL: no route works. Write `T0 FAIL`, list what you tried, and stop here.

---

## 1. Preconditions to record

Copy this table into your notes and fill it in before T1.

| Item | How to read it | Value |
|---|---|---|
| Phone model and build | Settings > About phone | |
| Android version | Settings > About phone | |
| Which ABI the game runs in | see 1.4 (OPTIONAL) | |
| Mod version shown in the dashboard | see 1.6 |
| Geometry Dash version (must be `2.2081`) | the game's main menu, bottom corner |
| Geode launcher version | the launcher's main screen |
| SHA-256 of the installed package | see 1.1 | |
| Battery percentage | Settings, or the game HUD | |
| Charging state | cable in or out | |
| Screen brightness | fix it, and note the level | |
| Power saving | Settings > Battery > Power saving = OFF | |
| Display refresh rate setting | Settings > Display > Motion smoothness (or the device equivalent) | |
| Geometry Dash FPS cap | the game's own setting, or "not set" | |
| Mod thermal reading | the `THERMAL STATUS` row, see 1.8 | |

### 1.1 Install the correct package

Download the CI artifact `fleet-apex-v0.7.10-android64` from CI run #147
(`49682368309`, commit `729fa0f`) in workflow `.github/workflows/build.yml`, job
`build-android64` (upload name at line 968). It holds `xavynox.fleet-apex.geode` and
`xavynox.fleet-apex.geode.sha256`.

Install the `.geode` file from that archive. Do not install the `android32` package on this
phone.

The package file name is `xavynox.fleet-apex.geode`.

The arm64 package from run #147 has size `1,451,615` bytes and must have this SHA-256:

```
f388d9cc57a3cb0e5d26572a20eeeed53cea63e6dadc3f2ae1bba0b835ecbd4a
```

The arm32 package from the same run has SHA-256
`c4f1822101b456fd4e765dc8ae47e25e224fed010e93928a192bb6f39e93c51c`.

Read the hash on the phone with any hash app, or read the `.sha256` file inside the archive,
and write the value in your notes. These values were measured from the CI run #147
artifacts. If your value differs, stop and report both values. Do not continue with a
package you cannot identify.

The game must be Geometry Dash `2.2081`. Another version is not a supported target for this
test.

### 1.2 Clear old state (do this once, before T1)

Remove the mod, delete its save folder if you can find it, and install it again. A fresh
install is the only way to see the shipped defaults. If you cannot remove the save folder,
say so in your notes: T3 then reports "not a fresh install".

### 1.3 Start Geometry Dash and open the dashboard

Open Geometry Dash. Enter any level, then pause. The pause menu shows an `APEX` button at
the top-right corner on a fresh install. Tap it once.

Expected: the APEX panel opens over the pause menu.

### 1.4 Which ABI the game runs in - OPTIONAL

The reliable way without root comes from the mod's own output.

- The GL diagnostic report's `PLATFORM` line names the compile-time architecture:
  `android arm64/aarch64` on an arm64 build and `android arm32/armeabi-v7a` on an
  arm32 build. The Galaxy M12 arm64 test must show `android arm64/aarch64`; any
  `android arm32/armeabi-v7a` label means the wrong package is installed. It describes
  the library build, not the running game process, so do not use it as runtime ABI
  evidence.
- The startup log line `Running on Android platform` also does not name the ABI.
- A benchmark campaign export contains an `architecture` field, which the mod fills from
  the compile-time architecture of the library that is actually loaded. If that field
  says `arm32`, you installed the android32 package on a 64-bit game, or the game itself
  runs 32-bit. Use the campaign export if you make one. Otherwise write UNVERIFIED.

### 1.5 Find the export folder

The mod writes two kinds of files:

- GL diagnostic report: one file named `fleet-gl-diagnostics.txt` inside a `gl-diagnostics` folder.
- Benchmark exports: `<run-id>.json` and `<run-id>.txt` inside a `benchmarks` folder.

Both live under the mod's save folder. The game log prints the full path once at load:

```
[APEX-UI] mod: GL diagnostic log directory=<path>/gl-diagnostics
```

The note under the GL buttons does not print the folder. After an export it reads `SAVED`, and
after a benchmark export it names the file only: `saved <run-id>.json and <run-id>.txt
(benchmarks/)` (`src/UI/PerformanceDashboard.cpp:1293`). The full folder comes from the log
line above, or from the known paths in T0.1.

How to open the folder on the phone: use a file manager and go to
`Android/data/<Geometry Dash package>/files/`. The exact package name and the rest of the
path depend on the Geode loader and the game build. UNVERIFIED: the exact path on this
device was not observed. Write down the path the log prints, and copy every produced file
to a second folder immediately, because many probes overwrite the same file name.

### 1.6 Confirm the mod version

The dashboard footer shows `FLEET APEX V<version>`. It must read `FLEET APEX V0.7.10`.

Expected: `V0.7.10`. A different number means the wrong package is installed. Stop and
report.

### 1.7 Confirm the mod loaded

In the game log, expect these lines in this order:

```
[APEX-UI] mod: engine ready; initial UI state hud=... anchor=... graph=... level=... engine=... rate=...Hz
[APEX-UI] mod: operating mode=LIGHTWEIGHT (...); analysis=off rescan=off automation-permitted=no
[APEX-UI] mod: particle budget consent=0 cap=... supported=0
[APEX-UI] mod: renderer consent gpu=off cpu=off; owner=VANILLA_OWNED; context=NOT PROBED; scene-binding=DISABLED
[APEX-UI] mod: GL diagnostic log directory=<path>
[APEX-UI] mod: engine initialized successfully
[APEX-UI] mod: thermal source supported=1
```

`thermal source supported=1` is the expected value on Android 13 (API 33), because the
mod asks the platform thermal API, which exists from API 30.

PASS: the log shows `engine initialized successfully` and the dashboard opens.
FAIL: the mod is absent from the mod list, or the log shows `engine failed to initialize`.

### 1.8 Read the thermal state

Open the dashboard and find the `THERMAL STATUS` row. The possible values are `nominal`,
`fair`, `moderate`, `severe`, `critical`, `emergency`, `unknown`, `unavailable`.

Record the value before every test. A hot phone is a different test condition.

---

## 2. T1 - GL probe from a cold start

Purpose: show what the probe does when the game has a GL context, and what it writes.

Steps:

1. Force-stop Geometry Dash. Start it again.
2. Go into a level and pause, so the game is rendering.
3. Open the dashboard. Find the `GL PROBE` rows: `GL PROBE`, `GL_VERSION`, `GL_RENDERER`,
   `GLSL`, `COMPUTE TEST`, `PROBE FAILURE`, `REPORT FILE`.
4. Record the value of every row before you press anything.
5. Tap `RUN GL PROBE` once.
6. Watch the `GL PROBE` row for up to 10 seconds. Note every value it passes through.
7. When it stops changing, tap `EXPORT LOG`.
8. Copy `fleet-gl-diagnostics.txt` out of the save folder and name the copy `T1-cold.txt`.

Expected states and strings. The `GL PROBE` row shows the state IDENTIFIER, not the prose
string, so expect these exact words:

- Before the tap: `NOT_RUN`.
- Directly after the tap: `PENDING` or `WAITING_FOR_CONTEXT`.
- After the context is current: `RUNNING`, then `COMPLETE`. A failure ends at `FAILED` or
  `TIMED_OUT`.
- `COMPUTE TEST` reads `PASSED <n> VALUES`, `FAILED`, `SKIPPED` or `NOT RUN`.
- `PROBE FAILURE` reads `NONE` when the probe passed.
- `REPORT FILE` reads `SAVED` when the file was written, `NOT SAVED` before that, or an
  error text.

Expected report content (the `PLATFORM` line is the important one):

```
FLEET APEX - OPENGL ES RUNTIME DIAGNOSTIC
REPORT TIME: <UTC>
PLATFORM: android arm64/aarch64 - libGLESv2 via dlopen, libEGL resolved, eglGetCurrentContext=RESOLVED, eglGetCurrentDisplay=RESOLVED, eglGetCurrentSurface=RESOLVED
(an arm32 build prints android arm32/armeabi-v7a in the same line)
RUNTIME: <loader status>
CONTEXT ID: Valid
CONTEXT: <display>:<context>:<surface>
CONTEXT CURRENT: 1
RESULT: PASSED
FAILURE: (empty string)
```

`PLATFORM` must show `eglGetCurrentContext=RESOLVED`. If it shows `MISSING`, the probe
fails at once with `CONTEXT IDENTIFICATION UNSUPPORTED: ...` and that is a real finding,
not a tester error.

Evidence to keep: screenshot of the GL rows after the probe, and `T1-cold.txt`.

PASS: a terminal state is reached, `fleet-gl-diagnostics.txt` exists, it shows
`CONTEXT CURRENT: 1`, and `RESULT` is `PASSED` or `FAILED` (either is a valid terminal
result; a FAILED with a stated reason is still a PASS for this test).
FAIL: the probe stays `PENDING` or `WAITING` for more than 10 seconds, the rows stay blank,
or no file is written and no failure text appears.

What this test proves: the probe ran on the game's render thread with a real context on
this device and driver. What it does NOT prove: anything about frame rate.

---

## 3. T2 - GL context lifecycle

Purpose: find out whether the game keeps or recreates its GL context across backgrounding
and screen lock, and whether the mod's report follows it.

Read this before you start: the mod keeps ONE file name for the report, so every write
overwrites the previous file. Copy the file after each probe, or you lose the comparison.

Second warning: if the context identity is unchanged, a second `RUN GL PROBE` answers from
the mod's cache and does NOT write a new file. So a file whose content did not change
means "same context, cache hit", not "the probe is broken".

Third warning: the mod's change counter (`contextChanges`) is not written into the report.
You cannot read it. Compare the `CONTEXT:` line instead.

Steps:

1. Continue from T1. Keep `T1-cold.txt`.
2. Press the Home button. Wait 5 seconds.
3. Return to Geometry Dash. Resume the level, then pause again, then open the dashboard.
4. Tap `RUN GL PROBE` again. Wait for a terminal state.
5. Tap `EXPORT LOG`. Copy the file as `T2a-after-home.txt`.
6. Lock the screen with the power button. Wait 10 seconds. Unlock.
7. Return to the game, resume the level, pause, open the dashboard.
8. Tap `RUN GL PROBE` again. Wait for a terminal state. Copy the file as `T2b-after-lock.txt`.
9. Compare the three files: `CONTEXT:`, `CONTEXT ID:`, `REPORT TIME:`, `GL_RENDERER`,
   `GL_VERSION`, and `RESULT`.

Read the `CONTEXT:` line in three parts. The value is `display:context:surface`, three
handle values in hex (`GlContextIdentity::key`, `src/Engine/Renderer/GlesDiagnostics.cpp:181-186`;
the line is written at `:740-742`).

| Field in `CONTEXT:` | What it is | What a change means |
|---|---|---|
| 1st (display) | the `EGLDisplay` handle | a new display object. Rare on one device |
| 2nd (context) | the `EGLContext` handle | the GL context changed |
| 3rd (surface) | the `EGLSurface` handle | the window surface changed. Android normally destroys the surface when the app goes to the background, even when the context survives (INFERRED: platform behaviour, not proven on this phone) |

Only the 2nd field says anything about the context. A new 3rd field with an equal 2nd field
is the normal background case. It is not a new context, but it makes the whole key different,
so the mod writes a fresh report.

How to read the result:

- If the whole `CONTEXT:` line is the same in all three files and `REPORT TIME:` did not
  change from T1, the cache answered. That means the mod believes the context is the same. It
  does NOT prove the driver kept the same context, because an `EGLContext` handle value can
  be reused after the old context is destroyed.
- If the 2nd field is the same and the 3rd field differs, the surface was recreated and the
  context may be the same. The mod must then have produced a fresh report, because the key
  changed. That is the behaviour the code intends.
- If the 2nd field differs, the context changed.
- A crash, a black screen, or the game reloading are findings. Record them and stop.

Evidence to keep: the three report files and a screenshot of the GL rows after step 8.

PASS: all three steps reach a terminal state, the game does not crash, and every file
exists. A changed or unchanged `CONTEXT:` is a result, not a failure.
FAIL: the game crashes, the UI freezes, the probe never reaches a terminal state, or a file
cannot be found.

State in your notes which of these you saw, because they mean different things:
(a) same key, cache hit; (c) different key, fresh run.

There is no third case in this build. A fresh run on the SAME key needs `requestRefresh()`
(`include/Engine/Renderer/GlesDiagnostics.h:348`), and no dashboard control calls it: the two
GL buttons are `RUN GL PROBE` and `EXPORT LOG` (`src/UI/PerformanceDashboard.cpp:2128-2131`),
and a run on an unchanged key is answered from the cache
(`src/Engine/Renderer/GlesDiagnostics.cpp:987-995`). So do not wait for case (b). A newer
`REPORT TIME:` with a byte-identical `CONTEXT:` line is a finding: report it, because this
protocol does not predict it.

---

## 4. T3 - Controls and defaults

Purpose: check every control against its documented default and its documented gating.

Record the panel exactly as it appears on a fresh install, then change things.

### 4.1 Defaults on a fresh install

Read every row of the dashboard and fill in this table. The "expected" column is what the
code ships; a difference is a finding.

| Control | Type | Expected on a fresh install |
|---|---|---|
| `HUD OVERLAY` | toggle | ON |
| `FRAME-TIME GRAPH` | toggle | ON |
| `LEVEL DETAILS` | toggle | ON |
| `ENGINE STATUS` | toggle | ON |
| `HUD POSITION` | cycle | `BOTTOM LEFT` |
| `REFRESH RATE` | cycle | `2 Hz` |
| `OPERATING MODE` | cycle | `LIGHTWEIGHT` |
| `CPU SPRITE FAST-PATH` | toggle | OFF, and disabled |
| note under it | text | `UNAVAILABLE: REQUIRES EXPERIMENTAL MODE` |
| `PARTICLE BUDGET` | toggle | OFF, and disabled |
| `PARTICLE CAP` | cycle | shows a number, and disabled |
| note under particle rows | text | `UNAVAILABLE ON THIS PLATFORM: no verified particle hook` |
| `DIAGNOSTICS WORKLOAD` | toggle | ON |
| note under it | text | `Reduces the mod's own analysis cadence and slice size; game work is unchanged` |

Note for the maintainer: the HUD and its three sub-toggles start ON, and the diagnostics
workload switch starts ON. Only the two optimisation consents start OFF. A document that
says "every toggle starts OFF" is wrong.

### 4.2 Experimental gating

1. Tap `OPERATING MODE` once. Expected: `DIAGNOSTIC`.
2. Tap it again. Expected: `EXPERIMENTAL`. The log must show the mode and its one-line
   description.
3. Look at `CPU SPRITE FAST-PATH`. Expected: still OFF, now enabled, note reads
   `EXPERIMENTAL, UNMEASURED: skips only sprites that cannot draw a pixel`.
4. Enter a level, play 10 seconds, pause, and look again. Expected: unchanged.

PASS: the toggle is disabled in LIGHTWEIGHT and DIAGNOSTIC, and enabled but OFF in
EXPERIMENTAL.
FAIL: the toggle can be switched on in LIGHTWEIGHT or DIAGNOSTIC, or it switches itself on.

### 4.3 Consent, confirmed state and rollback

1. With the mode on EXPERIMENTAL, tap `CPU SPRITE FAST-PATH` once.
2. Expected: the log shows `cpu sprite fast-path consent -> granted`, then
   `cpu sprite fast-path APPLIED (confirmed runtime state ON)`.
3. The toggle must show ON. If the log says `requested=true but the runtime state is
   false`, the executor refused: record that exact line and mark FAIL.
4. Resume the level and play 30 seconds. Watch for sprites that should be visible but are
   not (score labels, particle sprites, decorations).
5. Pause. Tap `OPERATING MODE` once. Expected: the mode wraps to `LIGHTWEIGHT`, the log
   shows `cpu sprite fast-path` rollback, and the toggle goes OFF and disabled again with
   the note `UNAVAILABLE: REQUIRES EXPERIMENTAL MODE`.
6. Cycle back to EXPERIMENTAL. Expected: the toggle is OFF. The consent is cleared by
   leaving Experimental; it does not come back by itself.

PASS: the feature applies only with consent in Experimental, reports the confirmed runtime
state, and rolls back when the mode leaves Experimental.
FAIL: it applies without consent, it stays on after leaving Experimental, or the toggle and
the log disagree without a warning line.

### 4.4 Particle controls on Android

1. Look at `PARTICLE BUDGET` and `PARTICLE CAP`. Expected: both disabled, with the reason
   note `UNAVAILABLE ON THIS PLATFORM: no verified particle hook`.
2. Try to tap them anyway, several times. Expected: nothing changes, no state moves, the
   log does not record a consent grant.
3. Force-stop and restart. Expected: unchanged.

PASS: both controls are dead and the reason is shown.
FAIL: either control accepts input, or the reason is missing.

### 4.5 Restart behaviour (last test in T3)

Run this after 4.4, because it leaves a consent switched on.

1. Set the mode to EXPERIMENTAL and switch the fast-path ON (log must say APPLIED).
2. Force-stop Geometry Dash and start it again.
3. Open the dashboard. Record the mode and the toggle.

Expected: the mode is `EXPERIMENTAL` (the player's selection is persisted) and the toggle
shows the confirmed runtime state after startup, which is ON, because the saved consent is
re-applied only when the startup mode permits experimental actions (`src/main.cpp:174`).

4. Now set the mode back to `LIGHTWEIGHT` and force-stop and restart again.
5. Open the dashboard. Expected: mode `LIGHTWEIGHT`, toggle OFF and disabled.

PASS: both restarts match.
FAIL: a mode or consent changes by itself, or the toggle shows ON while the engine refused.

#### Recovery note: where the consent is saved, and how to clear it

- The consent and the mode are Geode saved values, not `settings.json` entries
  (`src/UI/GeodePreferences.cpp:13-33`). The keys are `fleet-apex.mode` and
  `fleet-apex.opt.spriteFastPath` (`include/UI/UIPreferences.h:150-151`). They are read at
  every load (`src/UI/UIPreferences.cpp:104-107`) and written on every change (`:127-128`).
- A consent survives an unclean exit. There is **no crash-loop guard** in this mod: no marker
  clears the experimental consents after a crash (read-only finding a, section 11).
- To clear the consent with the mod running: cycle the operating mode out of `EXPERIMENTAL`.
  That clears both consents (`src/UI/PerformanceDashboard.cpp:2266-2269`). Then set the mode
  you want.
- If the game crashes at start while the consent is ON, the panel is unreachable. The
  in-mod route then does not exist. Remove the mod package (this removes its save folder), or
  clear the Geode launcher's app data, and install the package again. Treat this as a FAIL and
  report it.

---

## 5. T4 - Capture honesty

Purpose: check that a capture which recorded nothing cannot be passed off as a result.

Steps:

1. Open the dashboard from the pause menu. Find `BENCHMARK CAPTURE (DIAGNOSTIC)` with
   `RUN PRESET`, `TARGET FPS`, `CAPTURE STATE`, `FRAMES RECORDED`, `LAST CAPTURE`, and the
   buttons `START`, `STOP`, `EXPORT`.
2. Note `CAPTURE STATE` before you press anything. Expected: `IDLE`.
3. Tap `START` without resuming the level. Expected: `CAPTURE STATE` reads
   `ARMED - WAITING FOR GAMEPLAY` and `FRAMES RECORDED` stays at 0.
4. Tap `STOP` while still in the pause menu. Expected: `LAST CAPTURE` reads `EMPTY CAPTURE`.
5. Tap `EXPORT`. Expected: it refuses. The note reads
   `EMPTY CAPTURE - no gameplay frames were recorded; resume the level and retry`, and no
   file appears in `benchmarks/`.
6. Now tap `START`, resume the level, and play 60 seconds.
7. Pause and look at `CAPTURE STATE`. Expected: `RECORDING - <n> FRAMES`, with `n` above 0.
8. Tap `STOP`. Expected: `LAST CAPTURE` reads `COMPLETE`, `TRUNCATED` or `INCOMPLETE`.
9. Tap `EXPORT`. Expected: the note reads `saved <run-id>.json and <run-id>.txt (benchmarks/)`.
10. Copy both files out and name them `T4-<run-id>`.

PASS: step 5 refuses and writes nothing; step 9 writes both files.
FAIL: an empty capture exports, or a real capture cannot export.

---

## 6. T5 - Gameplay regression

Purpose: check that the mod did not break the game's own input and menus.

Run these in LIGHTWEIGHT mode with the HUD visible, then again in EXPERIMENTAL with the
sprite fast-path ON. Note which mode each result belongs to.

| # | Step | Expected |
|---|---|---|
| 1 | Pause the game | The pause menu opens normally, once, with all normal buttons |
| 2 | Tap the `APEX` button once | The dashboard opens |
| 3 | Close the dashboard, tap the game's resume button | The level resumes |
| 4 | Drag the `APEX` button across the pause menu | The button follows the finger and does not open the dashboard on release |
| 5 | Tap the `APEX` button after dragging | The dashboard opens and the button stays where you left it |
| 6 | Drag the `APEX` button to a screen corner, leave, pause again | The button is where you left it, fully on screen |
| 7 | Open the dashboard and scroll it | It scrolls smoothly; a drag on the panel does not press a control |
| 8 | Tap a toggle after scrolling | Exactly that toggle changes, once |
| 9 | Play a level for 60 seconds | No missing sprite, no flash, no stutter spike you can see |
| 10 | Die and restart the level | Nothing from the mod appears over the death screen |
| 11 | Press Home during a level, return | The game resumes and the HUD returns |

PASS: every row matches. FAIL: any row does not match; record the row number and what
happened.

---

## 7. T6 - Soak

Purpose: find crashes, ANRs and slow degradation that a short test hides.

Part A, default mode:

1. Set the mode to `LIGHTWEIGHT`. Leave every other control at its default.
2. Record the start time, battery percentage and thermal state.
3. Play normally for 15 minutes in one level. Do not pause for more than a few seconds.
4. Every 5 minutes, pause, open the dashboard, and record `THERMAL STATUS`,
   `FRAMES RECORDED` (if a capture is running) and anything that looks wrong.
5. At the end, record the battery percentage, thermal state, and whether the game still
   responds to touch normally.

Part B, Experimental with the sprite fast-path ON:

1. Set the mode to `EXPERIMENTAL` and switch `CPU SPRITE FAST-PATH` ON. The log must say
   APPLIED.
2. Record the start time, battery percentage and thermal state.
3. Play the same kind of level for 15 minutes.
4. Same recordings every 5 minutes.
5. Finish by leaving Experimental (cycle the mode to LIGHTWEIGHT) and confirm the rollback.

Record for both parts: crashes, ANRs ("Geometry Dash isn't responding"), freezes longer
than 2 seconds, visual glitches, and any place where a sprite vanished permanently.

PASS: no crash, no ANR, and the phone stays usable.
FAIL: a crash or an ANR. A visual glitch is a FAIL for Part B only.

Do not compare frame rates between the two parts and do not call one faster. This protocol
measures behaviour, not performance. A separate measurement plan covers performance.

---

## 8. Results table

Fill this in and paste it back.

| Test | Result (PASS / FAIL / NOT RUN) | Evidence file(s) | Notes |
|---|---|---|---|
| T0 Reach the files | | list of the routes that worked | |
| T1 GL probe, cold start | | `T1-cold.txt`, screenshot | |
| T2 GL context lifecycle | | `T1-cold.txt`, `T2a-after-home.txt`, `T2b-after-lock.txt` | state (a)/(b)/(c) |
| T3a Defaults | | screenshot of the panel | |
| T3b Experimental gating | | screenshot | |
| T3c Consent and rollback | | log excerpt | |
| T3d Particle controls | | screenshot | |
| T3e Restart behaviour | | log excerpt | |
| T4 Capture honesty | | `T4-<run-id>.json`, `.txt` | |
| T5 Gameplay regression | | notes per row | LIGHTWEIGHT / EXPERIMENTAL |
| T6a Soak, default mode | | notes | |
| T6b Soak, Experimental + fast-path | | notes | |

Environment line to repeat with every result:

```
model=<...> build=<...> android=<...> abi=<... or UNVERIFIED> battery=<...>% charging=<yes/no>
thermal_start=<...> thermal_end=<...> brightness=<...> power_saving=off refresh=<...> gd_fps_cap=<...>
```

---

## 9. Maintainer appendix - where every expected value comes from

This section is for the maintainer. The tester does not need it.

### 9.1 Version and startup

- Package version: `mod.json` `"version": "v0.7.10"`.
- HUD footer text `FLEET APEX V0.7.10 - PASSIVE ANALYSIS`: `src/Engine/PerformanceHUD.cpp:157-158`.
- Dashboard version label from `FleetCore::getFullVersion()`: `src/UI/PerformanceDashboard.cpp:807`.
- Startup log lines: `src/main.cpp:217`, `:221`, `:227`, `:235`, `:240`, `:252`.

### 9.2 Defaults

- `kHudVisibleOnFreshInstall = true`: `src/main.cpp:113`.
- Struct defaults `showGraph = true`, `showLevelDetails = true`, `showEngineStatus = true`,
  `refreshHz = 2` (line 81), `particleBudgetEnabled = false`, `spriteFastPathEnabled = false`,
  `diagnosticsWorkloadReduction = true` (line 104), `benchmarkPreset = 2`, `targetFps = 60`:
  `include/UI/UIPreferences.h:69-120`.
- `kDefaultOperatingMode = Lightweight`: `include/Engine/OperatingMode.h:124`.
- Anchor label `BOTTOM LEFT`: `src/UI/UIPreferences.cpp:163-171`.
- Refresh label `2 Hz`: `src/UI/UIPreferences.cpp:203-205`; allowed values `{2, 4}`:
  `include/UI/UIPreferences.h:127`.

### 9.3 Controls, notes and gating strings

- `GAME WORKLOAD OPTIMISATIONS` header: `src/UI/PerformanceDashboard.cpp:743`.
- `CPU SPRITE FAST-PATH` toggle: `:760`; disabled outside Experimental: `:761-763`.
- Note strings `EXPERIMENTAL, UNMEASURED: skips only sprites that cannot draw a pixel`
  (`:766`) and `UNAVAILABLE: REQUIRES EXPERIMENTAL MODE` (`:767`).
- `PARTICLE BUDGET` disabled and forced off: `:773-780`; `PARTICLE CAP` disabled: `:781-782`.
- Note `UNAVAILABLE ON THIS PLATFORM: no verified particle hook`: `:787`.
- `FLEET APEX OVERHEAD (NOT A GAME OPTIMISATION)` and `DIAGNOSTICS WORKLOAD`: `:792-794`;
  note `Reduces the mod's own analysis cadence and slice size; game work is unchanged`: `:795`.
- Mode labels `LIGHTWEIGHT` / `DIAGNOSTIC` / `EXPERIMENTAL`:
  `include/Engine/OperatingMode.h:135` (`operatingModeName`); cycle order: `nextOperatingMode`
  in the same file.
- Leaving Experimental clears both consents: `src/UI/PerformanceDashboard.cpp:2266-2269`.
- Sprite handler log lines `consent -> granted`, `APPLIED (confirmed runtime state ON)`,
  `ROLLED BACK (confirmed runtime state OFF)`, and the refusal warning:
  `src/UI/PerformanceDashboard.cpp:1881-1905`.
- Consent is re-applied at startup only when the experimental gate is on:
  `config.enableSpriteFastPath = ui::current().spriteFastPathEnabled && startupMode.experimentalActions;`
  in `src/main.cpp:173-174`.
- Saved-value keys `fleet-apex.mode` and `fleet-apex.opt.spriteFastPath`:
  `include/UI/UIPreferences.h:150-151`. Read and write: `src/UI/UIPreferences.cpp:104-107`,
  `:127-128`. Store over `Mod::getSaveDir()`: `src/UI/GeodePreferences.cpp:13-33`.
  No crash marker, no crash-loop guard.
- Export folder and file names: `gl-diagnostics/` (`src/main.cpp:213`),
  `benchmarks/` and the export note (`src/UI/PerformanceDashboard.cpp:1266-1293`).
- The row `REPORT FILE` shows `SAVED`, `NOT SAVED` or an error text, never the path:
  `src/UI/PerformanceDashboard.cpp:2201-2208` (row created at `:2117`).

### 9.4 GL probe

- Diagnostic state identifiers `NOT_RUN`, `PENDING`, `WAITING_FOR_CONTEXT`, `RUNNING`,
  `COMPLETE`, `FAILED`, `TIMED_OUT`: `src/Engine/Renderer/GlesDiagnostics.cpp:226-238`;
  the dashboard row uses this identifier form (`:2178` in
  `src/UI/PerformanceDashboard.cpp`). The prose state names (`NOT RUN`,
  `WAITING FOR GAME RENDER CONTEXT`, `TIMED OUT (NO GL CONTEXT)`) are at
  `src/Engine/Renderer/GlesDiagnostics.cpp:210-225` and appear in the exported report and
  the failure text, not in the row.
- Bounded wait text `WAITING FOR GAME RENDER CONTEXT (attempt N of 120)`:
  `src/Engine/Renderer/GlesDiagnostics.cpp:966-973`; timeout text: `:975-980`.
- Cache hit path (no new run, no new file): `:987-995`.
- `requestRefresh()` exists in the runner API (`include/Engine/Renderer/GlesDiagnostics.h:348`)
  but no dashboard control calls it. So the only way to force a fresh run today is a new
  context or a restart of the game.
- Report file name `fleet-gl-diagnostics.txt`: `include/Engine/Renderer/GlesDiagnostics.h:52`;
  folder `gl-diagnostics` under the mod save folder: `src/main.cpp:213`.
- Report header, `CONTEXT ID`, `CONTEXT`, `CONTEXT CURRENT` lines:
  `src/Engine/Renderer/GlesDiagnostics.cpp:740-742`.
- `CONTEXT` value format `display:context:surface` in hex: `GlContextIdentity::key`,
  `src/Engine/Renderer/GlesDiagnostics.cpp:181-186`.
- `contextChanges()` is a cache counter read only by tests; it is not written to the report
  and has no UI row. `include/Engine/Renderer/GlesDiagnostics.h:256`.
- `PLATFORM` line is built from the platform label plus
  `glesRuntimeArchitectureLabel()` (`android arm64/aarch64` or
  `android arm32/armeabi-v7a`) and the EGL entry-point states:
  `src/Engine/Renderer/PlatformGlesRuntime.cpp:331-365` and `:95-99`.
- Dashboard rows and buttons: `src/UI/PerformanceDashboard.cpp:2111-2117` (rows),
  `:2128-2131` (`RUN GL PROBE`, `EXPORT LOG`).

### 9.5 Capture

- `IDLE` (`:1279`), `ARMED - WAITING FOR GAMEPLAY` (`:1281`),
  `RECORDING - <n> FRAMES` (`:1283`), `EMPTY CAPTURE` (`:1296`), `TRUNCATED`, `COMPLETE`,
  `INCOMPLETE`, `NO CAPTURE` (`:1285-1300`), all in `src/UI/Presentation.cpp`;
  `describeBenchmarkCapture` starts at `:1263`.
- Export refusal text and the zero-frame guard: `src/UI/PerformanceDashboard.cpp:1240-1252`.
- Export paths `<run-id>.json` and `<run-id>.txt` under `benchmarks/`:
  `src/UI/PerformanceDashboard.cpp:1266-1293`.

### 9.6 Thermal

- State names `nominal`, `fair`, `moderate`, `severe`, `critical`, `emergency`, `unknown`,
  `unavailable`: `src/Engine/ThermalSource.cpp:25-36`.
- Android mapping from the platform thermal status: `src/Engine/ThermalSource.cpp:39-55`;
  the platform API is resolved at runtime and needs API 30 or newer: `:98`.
- `THERMAL STATUS` row: `src/UI/Presentation.cpp:694-702`.

### 9.7 APEX entry and input

- Entry created from `PauseLayer::customSetup`, tag `987641`, draggable, position persisted:
  `src/main.cpp:1276-1333`; the button itself is made at `:1315`.
- A drag must not open the dashboard; the entry claims its own touch:
  `src/main.cpp:1310-1314` (comment).

---

## 10. What this protocol cannot prove

1. It cannot prove any performance effect. No frame-time comparison is made here.
2. It cannot prove that the GL context was destroyed or kept, only whether the EGL handle
   values changed. Handle reuse makes an equal key inconclusive.
3. It cannot prove that the Mali driver behaves the same as any other driver.
4. It cannot prove that a PASS here transfers to other devices. Each device needs its own
   run.
5. The exact export folder path on this device is UNVERIFIED until a run records it.
