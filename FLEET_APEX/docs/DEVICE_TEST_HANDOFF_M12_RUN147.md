# FLEET APEX v0.7.10 - Galaxy M12 device-test handoff (CI run #147)

This handoff is for one tester with a Samsung Galaxy M12 (SM-M127G), Android 13,
Exynos 850, Mali-G52. It uses the **arm64** package from CI run #147. You do not need
root. You do not need a PC to run the tests; a PC only helps with the download and
checksum.

Use this document for the package and evidence list. Use
`docs/DEVICE_TEST_PROTOCOL_M12.md` for the detailed PASS/FAIL rules, and
`docs/DEVICE_TEST_QUICKCARD_M12.md` for the one-page T0-T2 route.

## 1. Package to install

| Item | Value |
|---|---|
| CI run | #147, run ID `49682368309`, result `success` |
| Run page | `https://github.com/Xavynox/fleet-apex/actions/runs/49682368309` |
| Commit | `729fa0f6d0f8b8b2e61468f203d8f7de72e20655` |
| Branch | `audit/v0.7.10-layer2` |
| Artifact | `fleet-apex-v0.7.10-android64` (artifact ID `16947337123`) |
| Package inside | `xavynox.fleet-apex.geode` |
| Package size | `1,451,615` bytes |
| Package SHA-256 | `f388d9cc57a3cb0e5d26572a20eeeed53cea63e6dadc3f2ae1bba0b835ecbd4a` |
| Expected GL report label | `android arm64/aarch64` |
| Required game | Geometry Dash `2.2081` |
| Required loader | Geode `5.11.1` |

The arm32 artifact from the same run is `fleet-apex-v0.7.10-android32`. Its package
SHA-256 is
`c4f1822101b456fd4e765dc8ae47e25e224fed010e93928a192bb6f39e93c51c`,
and its GL report label is `android arm32/armeabi-v7a`. **Do not install the arm32
package on this phone.**

## 2. Before the test

Record this in `environment.md`:

1. Phone model, build number, Android version, and Geode launcher version.
2. Geometry Dash version from the game's main menu. It must be `2.2081`.
3. Battery percentage, charging state, screen brightness, refresh-rate setting, and
   Geometry Dash FPS cap.
4. Set Power saving to OFF.
5. On the phone, open a file manager with "All files access" and make a copy folder,
   for example `Pictures/M12-run147/`.

## 3. Install the arm64 package

### 3.1 Download and verify on the PC

1. Open the run #147 page. In the **Artifacts** section, download
   `fleet-apex-v0.7.10-android64`. GitHub may ask you to sign in.
2. Extract the downloaded zip. It must contain exactly these two files:
   - `xavynox.fleet-apex.geode`
   - `xavynox.fleet-apex.geode.sha256`
3. Check the package hash:
   - Linux/macOS: `sha256sum -c xavynox.fleet-apex.geode.sha256`
   - Windows PowerShell: `Get-FileHash .\xavynox.fleet-apex.geode -Algorithm SHA256`
   The result must be:
   ```
   f388d9cc57a3cb0e5d26572a20eeeed53cea63e6dadc3f2ae1bba0b835ecbd4a
   ```
   If it differs, stop and report both values.
4. Optional package check:
   ```
   unzip -p xavynox.fleet-apex.geode mod.json
   ```
   Check `"id": "xavynox.fleet-apex"`, `"version": "v0.7.10"`, `"geode": "5.11.1"`,
   and `"android": "2.2081"`. Check that the package contains
   `xavynox.fleet-apex.android64.so`, not the arm32 library.

### 3.2 Remove old state on the phone

Do this once, before T1. It gives the shipped defaults.

1. Open the Geode launcher and launch Geometry Dash.
2. On the Geometry Dash main menu, tap the **Geode** button in the bottom row.
3. Open **Installed** and remove any older FLEET APEX package.
4. Close Geometry Dash.
5. With the file manager, delete the old save folder:
   `/storage/emulated/0/Android/media/com.geode.launcher/save/geode/mods/xavynox.fleet-apex/`
   and any old `.geode` file for FLEET APEX in:
   `/storage/emulated/0/Android/media/com.geode.launcher/game/geode/mods/`
   Do not delete other mods or game files. If you cannot delete the save folder,
   write `not a fresh install` in the notes.

### 3.3 Copy and install

1. Copy **only** `xavynox.fleet-apex.geode` to the phone's `Download/` folder.
   Do not copy the outer artifact zip.
2. Open the Geode launcher and tap **Launch**.
3. On the Geometry Dash main menu, tap **Geode**.
4. Open **Installed**, then tap the gear at the bottom left.
5. Tap **Install From File** and choose `xavynox.fleet-apex.geode`.
6. When **Mod Installed** appears, tap **Keep**.
7. If this launcher has no **Install From File** item, copy the file to:
   `/storage/emulated/0/Android/media/com.geode.launcher/game/geode/mods/xavynox.fleet-apex.geode`
   then force-stop Geometry Dash and launch it again from the Geode launcher.

### 3.4 Verify the install

1. Read the SHA-256 of the installed `xavynox.fleet-apex.geode` with a hash app.
   It must be `f388d9cc57a3cb0e5d26572a20eeeed53cea63e6dadc3f2ae1bba0b835ecbd4a`.
   If you cannot read the hash on the phone, record the verified PC hash and write
   `phone hash not checked` in the notes.
2. Start Geometry Dash through the Geode launcher. Enter any level, pause, and tap
   the `APEX` button at the top right. The dashboard must open over the pause menu.
3. Check the dashboard footer. It must read `FLEET APEX V0.7.10`.
4. If the footer shows another version, or the mod is absent, stop and report it.
5. Record the full path printed by the startup log line
   `[APEX-UI] mod: GL diagnostic log directory=<path>/gl-diagnostics`.

### 3.5 Check the architecture label

The GL diagnostic report must show this line for the arm64 package:

```
PLATFORM: android arm64/aarch64 - libGLESv2 via dlopen, libEGL resolved, eglGetCurrentContext=RESOLVED, eglGetCurrentDisplay=RESOLVED, eglGetCurrentSurface=RESOLVED
```

A note in parentheses may follow. The key string is `android arm64/aarch64`.

- If it says `android arm32/armeabi-v7a`, the wrong package is installed. Stop and
  report it.
- If it says `host x86_64` or another host label, the wrong build is installed.
- This label describes the package's compile-time architecture. It does not prove
  which ABI the running game process uses. If you export a benchmark capture, check
  `metadata.architecture` in the JSON. It must be `"arm64"`. Record it. If it says
  `"arm32"`, report it as a finding.

## 4. Files and copy folder

The expected folders under `/storage/emulated/0/Android/media/com.geode.launcher/`
are:

| Folder | Use |
|---|---|
| `save/geode/mods/xavynox.fleet-apex/` | Mod save folder |
| `save/geode/mods/xavynox.fleet-apex/gl-diagnostics/` | GL report |
| `save/geode/mods/xavynox.fleet-apex/benchmarks/` | Benchmark exports |
| `game/geode/logs/` | Geode game logs |
| `game/geode/crashlogs/` | Crash logs |
| `game/geode/mods/` | Installed mod packages |

If the startup log prints a different GL folder, use the printed path and record it.

Put the copies in this structure:

```
Pictures/M12-run147/
  environment.md
  T0-notes.txt
  logs/
    startup.log
    T2.log
    T3.log
    T4.log
    T5.log
    T6.log
  logcat/                 (optional, only if using ADB)
  screenshots/
  gl/
    T1-cold.txt
    T2a-after-home.txt
    T2b-after-lock.txt
  benchmarks/
    T4-<run-id>.json
    T4-<run-id>.txt
  crashlogs/              (only if a crash happens)
```

## 5. Logs to collect

Copy the **full** Geode game log after each test. Do not send only cropped lines.

1. **Startup log.** After the first load, copy the latest file from
   `game/geode/logs/` to `logs/startup.log`. Check that it contains these lines in
   this order:
   ```
   [APEX-UI] mod: engine ready; initial UI state ...
   [APEX-UI] mod: operating mode=LIGHTWEIGHT ...
   [APEX-UI] mod: particle budget consent=0 ...
   [APEX-UI] mod: renderer consent gpu=off cpu=off; owner=VANILLA_OWNED; context=NOT PROBED; scene-binding=DISABLED
   [APEX-UI] mod: GL diagnostic log directory=<path>/gl-diagnostics
   [APEX-UI] mod: engine initialized successfully
   [APEX-UI] mod: thermal source supported=1
   ```
   Also copy the `[APEX-UI] renderer: backend=...` line.
2. **T1 and T2 logs.** After each GL probe, copy the latest game log to
   `logs/T2.log`. Keep the lines around:
   ```
   [APEX-UI] gl-probe: ...
   [APEX-UI] renderer: backend=...
   [APEX-UI] gl-probe: dispatch=...
   ```
   After Home or screen lock, record whether an automatic probe runs and whether
   `shadow-selftest=CONTEXT CHANGED` appears. A crash, freeze, black screen, or
   missing fresh report is a finding.
3. **T3 logs.** Copy `logs/T3.log` after the gating, consent, rollback, and restart
   checks. Keep the lines with:
   ```
   cpu sprite fast-path consent -> granted
   cpu sprite fast-path APPLIED (confirmed runtime state ON)
   cpu sprite fast-path ... ROLLED BACK ...
   ```
   Also keep any refusal line that contains `requested=true but the runtime state is
   false`, and the operating-mode description lines.
4. **T4 logs.** Copy `logs/T4.log` after the capture checks. Keep any lines around
   the capture start, stop, and export. The export note is on screen; take a
   screenshot too.
5. **T5 and T6 logs.** Copy `logs/T5.log` and `logs/T6.log` at the end of those
   tests.
6. **Crash logs.** If the game crashes, copy all files from `game/geode/crashlogs/`
   to `crashlogs/`.

### Optional ADB log capture

ADB is optional and is not needed for a valid test. If a PC and USB debugging are
available, run this before each test:

```
adb logcat -c
```

Then after the test:

```
adb logcat -d -v threadtime > M12-run147-logcat-<test>.txt
adb logcat -b crash -d > M12-run147-crash-<test>.txt
```

You can also collect the device facts:

```
adb shell getprop ro.product.model
adb shell getprop ro.build.version.release
adb shell getprop ro.product.cpu.abilist
adb shell getprop ro.build.fingerprint
```

Save those four values in `environment.md`.

## 6. Diagnostics to collect

1. **Cold GL report.** After T1, copy
   `gl-diagnostics/fleet-gl-diagnostics.txt` to `gl/T1-cold.txt` immediately.
   The file is overwritten on each write.
2. **After Home.** After T2 step 5, copy the report to
   `gl/T2a-after-home.txt`.
3. **After screen lock.** After T2 step 8, copy the report to
   `gl/T2b-after-lock.txt`.
4. Keep the complete report text. Do not edit it. Check and record:
   - `REPORT TIME`
   - `PLATFORM`: must contain `android arm64/aarch64` and
     `eglGetCurrentContext=RESOLVED`
   - `RUNTIME`
   - `CONTEXT ID: Valid`
   - `CONTEXT: <display>:<context>:<surface>`
   - `CONTEXT CURRENT: 1`
   - `RESULT: PASSED` or `RESULT: FAILED`
   - `FAILURE`
   - `GL_VERSION`, `GL_VENDOR`, `GL_RENDERER`,
     `GL_SHADING_LANGUAGE_VERSION`
   - `GL_NUM_EXTENSIONS`, limits, and the compute dispatch result
5. **Benchmark exports.** After T4 step 10, copy both
   `benchmarks/<run-id>.json` and `benchmarks/<run-id>.txt` to
   `benchmarks/T4-<run-id>.json` and `benchmarks/T4-<run-id>.txt`. Check in the JSON:
   - `metadata.apex_version` is `"v0.7.10"`.
   - `metadata.package_sha256` matches the arm64 package hash, or record
     `UNAVAILABLE` if the field is empty.
   - `metadata.architecture` is `"arm64"`.
   - `metadata.complete`, `metadata.truncated`, and `metadata.frames` are recorded.
6. **Results table.** Fill in section 8 of `DEVICE_TEST_PROTOCOL_M12.md` and paste
   it into `T0-notes.txt` or `environment.md`.

## 7. Screenshots to collect

Take clear screenshots in portrait or landscape, as the game shows them. Do not crop
out the dashboard footer or the row labels.

| File name | When to take it |
|---|---|
| `00-dashboard-version.png` | First dashboard open, including footer `FLEET APEX V0.7.10` |
| `T1-gl-before.png` | GL probe rows before tapping `RUN GL PROBE` |
| `T1-gl-after.png` | GL probe rows after the terminal state, including `REPORT FILE` |
| `T2a-gl-after-home.png` | GL probe rows after returning from Home |
| `T2b-gl-after-lock.png` | GL probe rows after returning from screen lock |
| `T3a-defaults-*.png` | Every part of the fresh-install panel; scroll and take overlapping shots |
| `T3b-experimental-gating.png` | `EXPERIMENTAL` mode with `CPU SPRITE FAST-PATH` OFF and its note |
| `T3c-consent-on.png` | Fast-path ON with the confirmation note or confirmed state |
| `T3d-rollback.png` | Mode back to `LIGHTWEIGHT`, fast-path OFF and disabled |
| `T3e-particles-disabled.png` | Disabled `PARTICLE BUDGET` and `PARTICLE CAP` with the reason note |
| `T4-empty-refusal.png` | Export refused for the empty capture, with the note visible |
| `T4-recording.png` | `CAPTURE STATE` shows `RECORDING - <n> FRAMES` with `n` above 0 |
| `T4-export-saved.png` | Export note `saved <run-id>.json and <run-id>.txt (benchmarks/)` |
| `thermal-before-<test>.png` | `THERMAL STATUS` before each test, or record the value in notes |
| `failure-*.png` | Any crash, freeze, black screen, missing sprite, or other surprise |

Also take screenshots for any dashboard row you cannot show with a file.

## 8. Test order and evidence map

Run the tests in this order. Write `PASS`, `FAIL`, or `NOT RUN` only against the
criteria in `docs/DEVICE_TEST_PROTOCOL_M12.md`.

| Step | Action | Evidence to keep |
|---|---|---|
| T0 | Reach the save and log folders. | `T0-notes.txt`; list the route that worked. |
| T1 | Cold-start GL probe. | `gl/T1-cold.txt`, `T1-gl-before.png`, `T1-gl-after.png`, `logs/T1.log` or `logs/T2.log`. |
| T2 | Home and screen-lock lifecycle. | `gl/T1-cold.txt`, `gl/T2a-after-home.txt`, `gl/T2b-after-lock.txt`, `T2a-gl-after-home.png`, `T2b-gl-after-lock.png`, `logs/T2.log`. |
| T3 | Defaults, gating, consent, rollback, particles, restart. | `T3a`-`T3e` screenshots and `logs/T3.log`. |
| T4 | Empty capture refusal and real capture export. | `T4-empty-refusal.png`, `T4-recording.png`, `T4-export-saved.png`, `benchmarks/T4-<run-id>.json`, `benchmarks/T4-<run-id>.txt`, `logs/T4.log`. |
| T5 | Gameplay and touch regression. | `logs/T5.log`, notes per row, `failure-*.png` if any row fails. |
| T6 | Two 15-minute soak runs. | `logs/T6.log`, thermal values every 5 minutes, battery start/end, `failure-*.png` if any issue. |

## 9. Stop and report rules

Stop the test and report the finding if any of these happens:

- The package hash does not match the arm64 SHA-256 above.
- The GL report `PLATFORM` line does not contain `android arm64/aarch64`.
- The dashboard footer does not show `FLEET APEX V0.7.10`.
- The game crashes, freezes for more than 2 seconds, shows a black screen, or loses
  touch response and does not recover.
- A probe stays `PENDING` or `WAITING` for more than 10 seconds, and no failure text
  or report file appears.
- After Home or screen lock, the report is missing, the game reloads unexpectedly,
  or the context-loss recovery does not produce a usable dashboard.

Record the exact time, test step, screenshot, full log, and full GL report for every
stop condition.

## 10. Return package checklist

Send back the `Pictures/M12-run147/` folder as a zip, or send these items:

- [ ] `environment.md` with the filled environment line and results table
- [ ] `T0-notes.txt`
- [ ] Full game logs for startup, T2, T3, T4, T5, and T6
- [ ] `gl/T1-cold.txt`, `gl/T2a-after-home.txt`, `gl/T2b-after-lock.txt`
- [ ] `benchmarks/T4-<run-id>.json` and `.txt`
- [ ] All screenshots listed in section 7
- [ ] Crash logs and ADB logcat files, if any
- [ ] Clear notes for every `FAIL`, `NOT RUN`, or surprise
