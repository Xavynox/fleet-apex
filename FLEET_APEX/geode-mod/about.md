FLEET APEX — Performance Diagnostics for Geometry Dash

**Measure. Analyse. Explain.** — not modify.

FLEET APEX is a diagnostics mod for Geometry Dash. It measures what the game
actually does on your device, describes the level's structure, and reports the
difference. It does not change how the game runs, and it never claims a change
it did not make.

## What it measures

**Frame intervals.** A hook on `CCDirector::drawScene` observes one interval per
frame. Statistics are exact for the window of samples it retains (mean, variance,
spikes); median, P99 and worst are computed at a bounded cadence and state
plainly when they are behind the current window. Pausing discards the window and
the timestamp baseline, so a pause can never appear as a multi-second frame.

**Gameplay callback duration.** The per-frame gameplay callback is bracketed to
measure how long it spends in CPU time. That number is the duration of one
callback. It is **not** the frame interval and **not** total CPU usage, and the
interface never presents it as either. A measurement starts and ends at most once
per callback.

## What it analyses

The level itself: object counts by type, static and dynamic objects, spatial
distribution across the level, and a structural weight. Structural weight is a
**dimensionless heuristic** describing level composition; it is not milliseconds,
not GPU work, and not a measured bottleneck.

Objects are tracked by their own unique id, so a repeated notification updates an
object instead of counting it twice. Objects added by spawners or triggers after
the level loads are tracked, and objects the game verifiably destroys are removed.

## What it does not do

- **No optimisation is applied.** CPU Liberation, GPU Assist and automatic
  optimisation are **NOT IMPLEMENTED**. Their configuration flags can be stored,
  but nothing acts on them. The dashboard says so.
- **GPU time, process memory, draw calls, visible-object count and particle
  count are unavailable.** No verified producer exists for them in this build, so
  they are shown as `UNAVAILABLE` rather than as zero.
- **Movement is sampled.** GD 2.2081 exposes no hookable per-object movement
  callback, so positions are re-read in bounded slices a fraction of a second
  apart. A one-second-old spatial bucket is not a continuous trace.

## How to read a value

Every displayed value states which of these it is:

- **missing** — nothing produced it in this build;
- **stale** — a real value from an earlier state of the window;
- **insufficient** — a real value on too few samples for a settled figure;
- **valid** — measured and current.

A number is never invented to fill a gap. Zero samples is reported as a real
count of zero, but the FPS derived from it is not reported as zero FPS.

## Status

FLEET APEX v0.4 is an observation release. It is built and tested against
Geometry Dash 2.2081 and Geode SDK 5.11.1 for Windows x64, macOS and Android
arm64/arm32. Runtime behaviour on a specific device is exactly what the HUD is
there to tell you; the mod does not assert it in advance.

---

**FLEET APEX — understand the bottleneck before attempting to remove it.**

Target: Geometry Dash 2.2081 · Geode SDK 5.11.1 · Windows x64, macOS, Android arm64 and arm32.
