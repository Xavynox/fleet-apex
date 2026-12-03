#include "GpuTimer.h"

#include <cmath>

namespace fleetapex {

void GpuTimerRing::reset() {
    for (size_t i = 0; i < kRingSize; ++i) m_state[i] = kFree;
    m_nextSlot = 0;
    m_recordingSlot = kRingSize;
    m_samples = 0;
    m_disjoints = 0;
    m_dropped = 0;
    m_invalid = 0;
}

void GpuTimerRing::beginFrame() {
    // No support, a disabled timer capability, or a query is still open:
    // never issue a second one.
    if (!available()) return;
    if (!m_recording) return;
    if (m_recordingSlot != kRingSize) return;

    // Find a free slot. If every slot is ready-but-unpolled the ring is full;
    // drop this frame's sample rather than waiting for the GPU.
    size_t slot = kRingSize;
    for (size_t i = 0; i < kRingSize; ++i) {
        const size_t candidate = (m_nextSlot + i) % kRingSize;
        if (m_state[candidate] == kFree) {
            slot = candidate;
            break;
        }
    }
    if (slot == kRingSize) {
        ++m_dropped;
        return;
    }

    if (!m_backend->beginQuery()) {
        ++m_dropped;
        return;
    }

    m_state[slot] = kRecording;
    m_recordingSlot = slot;
}

void GpuTimerRing::endFrame() {
    if (m_recordingSlot == kRingSize) return;
    const size_t slot = m_recordingSlot;
    m_recordingSlot = kRingSize;

    if (!m_backend || !m_backend->endQuery()) {
        m_state[slot] = kFree;
        ++m_dropped;
        return;
    }

    m_state[slot] = kReady;
    m_nextSlot = (slot + 1) % kRingSize;
}

GpuTimerRing::Status GpuTimerRing::poll(double& outMs) {
    if (!available()) return Status::Unavailable;

    bool anyPending = false;
    for (size_t i = 0; i < kRingSize; ++i) {
        const size_t slot = (m_nextSlot + i) % kRingSize;
        if (m_state[slot] != kReady) continue;

        double value = 0.0;
        const GpuQueryBackend::Poll result = m_backend->poll(value);

        switch (result) {
            case GpuQueryBackend::Poll::Sample:
                m_state[slot] = kFree;
                if (!std::isfinite(value) || value < 0.0 ||
                    value > kMaxPlausibleGpuMs) {
                    ++m_invalid;
                    return Status::Disjoint;
                }
                outMs = value;
                ++m_samples;
                return Status::Sample;
            case GpuQueryBackend::Poll::Disjoint:
                m_state[slot] = kFree;
                ++m_disjoints;
                return Status::Disjoint;
            case GpuQueryBackend::Poll::Invalid:
                m_state[slot] = kFree;
                ++m_invalid;
                return Status::Disjoint;
            case GpuQueryBackend::Poll::Unavailable:
                // Support disappeared mid-session: free the slot and report.
                m_state[slot] = kFree;
                return Status::Unavailable;
            case GpuQueryBackend::Poll::Pending:
                anyPending = true;
                break;
        }
    }

    (void)anyPending;
    return Status::Pending;
}

} // namespace fleetapex
