# FLEET APEX v0.7.5 Beta 1

> **This is a prerelease.** It is the project's first official beta and it may
> contain bugs. It has not been run on a device. Read the known issues first.

Published: <https://github.com/Xavynox/fleet-apex/releases/tag/v0.7.5-beta.1>
(tag `v0.7.5-beta.1` → commit `ebac96e`).

## What this beta changes

- **The mod now builds at all.** v0.7.4 called `unscheduleAllCallbacks()`, which
  Geometry Dash 2.2081's `CCNode` does not declare, so every platform build of
  that revision failed in `src/main.cpp` and no package was ever produced. The
  call is now `unscheduleAllSelectors()`, the binding this SDK has.
- **Dashboard version label.** The planned-section heading is now derived from the
  single build version the HUD footer uses instead of a hardcoded literal.
- **Spike threshold validation.** A non-finite spike threshold is rejected rather
  than silently classifying no frame as a spike for the rest of a session.
- **Lifecycle diagnostics.** Load start/completion, pause, resume, exit and any
  session-generation change on a gameplay frame each emit one `[APEX-UI]
  lifecycle:` line, never per frame, so an unexpected level restart is traceable.
- **New regression tests.** A resume observed without a pause leaves the retained
  window untouched, and the dashboard-heading assertion is strengthened.

All v0.7.4 fixes are carried forward.

## Compatibility

| Item | Version |
| --- | --- |
| Geometry Dash | 2.2081 (Android, Windows, macOS, iOS) |
| Geode SDK | 5.11.1 |
| Architectures | Android arm64, Android arm32, Windows x64, macOS arm64, iOS arm64 |

Geometry Dash 2.209 is **not** supported.

## Verification

- **Host suite:** 3,330 checks, 0 failures across all ten suites; 16-TU engine
  syntax gate, 0 failures (`-Wall -Wextra -Werror`).
- **Platform builds:** all five targets built and verified in CI run
  [47481592339](https://github.com/Xavynox/fleet-apex/actions/runs/47481592339)
  on commit `ebac96e`. Binary architectures were checked: Android arm64 (ELF
  AArch64), Android arm32 (ELF ARM), Windows x64 (PE x64), macOS arm64 and iOS
  arm64 (Mach-O arm64).
- **Device testing:** **NOT PERFORMED.** Host tests and CI builds do not prove
  Cocos2d touch delivery, popup ownership, dashboard layout or on-device timing.

## Assets

Each release asset is the CI artifact archive for that target, uploaded
unmodified. It contains the installable `xavynox.fleet-apex.geode` package
(declaring `"version": "v0.7.5"` and `"geode": "5.11.1"`) and its `.sha256`
file. Extract the archive and install the `.geode` inside it.

| Asset (archive) | Size | SHA-256 of the archive |
| --- | --- | --- |
| `fleet-apex-v0.7.5-beta.1-android-arm64.zip` | 1,126,569 B | `105e7bc3052a07965a7907c4d29d03e151797cfaf4b1870b781e63ec2ee9325b` |
| `fleet-apex-v0.7.5-beta.1-android-arm32.zip` | 1,101,870 B | `64e86cc822c169377a44fa8fc66b81439b772c9ad8d66197100646bebced52c5` |
| `fleet-apex-v0.7.5-beta.1-windows-x64.zip` | 932,617 B | `b02dd83499238ac22db158e79e379c4c5388cc13e3ffc9ad07d3314cab477bec` |
| `fleet-apex-v0.7.5-beta.1-macos-arm64.zip` | 1,094,484 B | `69b233d7bb1c460dadd465b3e1f48cfc2d33298347a3979fd46f3cc9072706d9` |
| `fleet-apex-v0.7.5-beta.1-ios-arm64.zip` | 1,069,787 B | `709210a5733fd2d6009458cfee6e8dfff9c0fdff221fd6232365a91ddae771ec` |

The `.geode` package inside each archive hashes to:

| Package inside | SHA-256 of the `.geode` |
| --- | --- |
| Android arm64 | `557673e1b3574024007787fe45d683fa3ce637e55c8b8d72656f17fe056c4f32` |
| Android arm32 | `b1c0045d725568572da34a6a4c4fa13c51303a03669b0149394e899c2cdfa558` |
| Windows x64 | `e3570d261aa87fb398bcbc9087bb07722366ea7b2d3f6964439dd70cd3b68855` |
| macOS arm64 | `e867d2fbcd712e79021698fabaa234f8433c3f606e8fa7338ae6818696b1cb1a` |
| iOS arm64 | `091be209a57a28d09325109a7ca4cd79d6fde081dc62608e239c298a0f03b263` |

The prerelease identity `v0.7.5-beta.1` is the Git tag. The Geode manifest
keeps the numeric release version `v0.7.5` because the installed SDK's
prerelease parsing could not be verified here, and an invalid manifest would
stop the mod loading.

## Known issues

- **Untested on hardware.** Dashboard scrolling, entry dragging, pause-menu touch
  delivery and the deferred dashboard open remain unverified on a device.
- **Unexpected level restart is unresolved.** It is not reproduced and **not**
  claimed fixed. The new `[APEX-UI] lifecycle:` lines are what a device log
  needs to confirm or refute it.
- Cosmetic UI details may still change before a stable release.

## Install

1. Download the archive for your platform.
2. Extract it and install the `xavynox.fleet-apex.geode` inside through Geode.
3. Enable FLEET APEX. The particle budget stays off unless you enable it.
