/**
 * FLEET APEX v0.5 - GpuTimer
 *
 * Asynchronous GPU execution-time measurement, isolated behind a backend
 * interface so the ring logic is testable without a graphics API.
 *
 * ---------------------------------------------------------------------------
 * CONTRACT
 * ---------------------------------------------------------------------------
 *   - GPU execution time is only reported when the platform actually supports
 *     timer queries (`GpuQueryBackend::supportsTimerQueries()`). Otherwise the
 *     ring reports Unavailable and nothing is invented.
 *   - Queries are polled; the ring NEVER blocks waiting for the GPU. A query
 *     that is still pending is simply reported as Pending.
 *   - A disjoint result (the GPU timer was reset or the frame was preempted) is
 *     rejected and counted, never folded into a sample.
 *   - Samples are validated: a non-finite or negative duration is discarded.
 *   - GPU time is a separate metric. It is never added to, subtracted from or
 *     conflated with the frame interval or the CPU callback duration.
 */

#ifndef FLEET_APEX_GPU_TIMER_H
#define FLEET_APEX_GPU_TIMER_H

#include <cstddef>
#include <cstdint>

namespace fleetapex {

/// The graphics-API seam. Production supplies a GLES/desktop implementation
/// when the extension is present; tests supply a deterministic fake.
class GpuQueryBackend {
public:
    enum class Poll {
        /// The backend has no usable timer support right now.
        Unavailable,
        /// The query has not finished on the GPU.
        Pending,
        /// A valid sample was returned in outMs.
        Sample,
        /// The result was disjoint (timer reset / preemption) and is invalid.
        Disjoint,
        /// The result was unusable (nan, negative, out of range).
        Invalid
    };

    virtual ~GpuQueryBackend() = default;

    /// True only when the platform really supports GPU timer queries.
    virtual bool supportsTimerQueries() const = 0;
    /// Issue a begin query. False when it cannot be issued now.
    virtual bool beginQuery() = 0;
    /// Issue the matching end query. False when it cannot be issued.
    virtual bool endQuery() = 0;
    /// Poll the most recently completed query without blocking.
    virtual Poll poll(double& outMs) = 0;
};

/**
 * A small ring of in-flight queries.
 *
 * One query is issued per frame at most, and only after the previous one has
 * been polled, so the ring never grows without bound and never waits on the
 * GPU. Every slot is either free, recording, or ready-to-poll.
 */
class GpuTimerRing {
public:
    enum class Status {
        /// No backend, or the backend has no timer support.
        Unavailable,
        /// A query is in flight or nothing completed yet.
        Pending,
        /// A valid sample was returned.
        Sample,
        /// A result was rejected as disjoint.
        Disjoint
    };

    static constexpr size_t kRingSize = 4;
    static constexpr double kMaxPlausibleGpuMs = 1000.0;

    /// The backend is NOT owned and must outlive the ring.
    void setBackend(GpuQueryBackend* backend) { m_backend = backend; }

    bool available() const {
        return m_backend != nullptr && m_backend->supportsTimerQueries();
    }

    /// Issue at most one query for this frame. Never blocks.
    void beginFrame();
    /// Close the query opened by beginFrame(), if any.
    void endFrame();

    /// Poll completed queries. Returns at most one committed sample.
    Status poll(double& outMs);

    /// True while GPU samples are being recorded. Applying the GPU timer
    /// capability turns this on; rolling it back turns it off. The ring keeps
    /// working either way, it simply records nothing while off.
    bool recording() const { return m_recording; }
    void setRecording(bool on) { m_recording = on; }

    uint64_t samples() const { return m_samples; }
    uint64_t disjoints() const { return m_disjoints; }
    uint64_t dropped() const { return m_dropped; }
    uint64_t invalid() const { return m_invalid; }

    void reset();

private:
    enum SlotState : int8_t { kFree = 0, kRecording = 1, kReady = 2 };

    GpuQueryBackend* m_backend = nullptr;
    SlotState m_state[kRingSize] = {kFree, kFree, kFree, kFree};
    size_t m_nextSlot = 0;
    size_t m_recordingSlot = kRingSize;   // kRingSize == none
    uint64_t m_samples = 0;
    uint64_t m_disjoints = 0;
    uint64_t m_dropped = 0;
    uint64_t m_invalid = 0;

    /// On by default: the ring only measures when a backend is installed.
    bool m_recording = true;
};

} // namespace fleetapex

#endif // FLEET_APEX_GPU_TIMER_H
