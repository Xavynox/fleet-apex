# FLEET APEX v0.7.5-beta.1 — device validation

**Status: NOT PERFORMED.** The five platform packages were built and verified
in CI run 47481592339 on `ebac96e`, but no Android device and no `adb` were
available, so none of the in-game checks below has been run. Every item is
therefore **unverified**, and none of them may be reported as passing on the
basis of the host suite or the platform builds.

## Target environment

| Item | Value |
| --- | --- |
| Device | Samsung Galaxy M12 (or available Android test device) |
| Android | 13 |
| Game | Geometry Dash **2.2081** (do not update to 2.209) |
| Mod package | `xavynox.fleet-apex.geode`, version `v0.7.5` |
| Geode SDK | 5.11.1 |

## Procedure

Install the beta package, enable `[APEX-UI]` log capture, and record the build
commit next to every observation.

| # | Check | Result |
| --- | --- | --- |
| 1 | Game launches with the mod enabled | not performed |
| 2 | Mod loads without initialisation errors | not performed |
| 3 | APEX HUD entry appears on a level | not performed |
| 4 | Pause-menu APEX entry appears and can be dragged | not performed |
| 5 | A normal tap opens the dashboard exactly once | not performed |
| 6 | A drag moves the entry and does **not** open the dashboard | not performed |
| 7 | Two-finger interaction does not open it twice | not performed |
| 8 | Dashboard scrolls in both directions | not performed |
| 9 | Scroll position survives a structural rebuild | not performed |
| 10 | Dashboard controls stay inside the popup borders | not performed |
| 11 | Dashboard opens and closes repeatedly without accumulating delegates | not performed |
| 12 | Pause-menu buttons (resume/restart/settings/exit) receive their input | not performed |
| 13 | The APEX entry does not block essential pause controls | not performed |
| 14 | Resume returns to normal gameplay | not performed |
| 15 | Dashboard interaction never resets player progress | not performed |
| 16 | Legitimate death and restart still work | not performed |
| 17 | Level transitions leak no state into the next level | not performed |
| 18 | Profiler output remains accurate (median/P99/spike count) | not performed |
| 19 | Optimisation rollback leaves the runtime as it was | not performed |
| 20 | No crash during normal use | not performed |

## v0.7.5 specific checks

| # | Check | Result |
| --- | --- | --- |
| 21 | The dashboard's planned heading names the **installed** build | not performed |
| 22 | One `[APEX-UI] lifecycle:` line per load/pause/resume/exit, none per frame | not performed |
| 23 | A gameplay-frame session-generation change logs once, with its generation | not performed |
| 24 | No stray `session generation changed` line during ordinary dashboard use | not performed |
| 25 | Spike count still rises after a settings change | not performed |

## Claim policy

- Host tests prove the engine and presentation logic only: they do not prove
  Cocos2d touch delivery, popup ownership, dashboard layout on a device, or any
  on-device measurement.
- The unexpected level reset reported earlier is **not** reproduced here and is
  **not** claimed fixed. Items 15–17 and 23–24 are what would confirm or refute
  it with a real log.
- If a check cannot be run, it stays "not performed"; it is never written up as
  a pass.
