/**
 * FLEET APEX v0.5 - MemoryProbe
 *
 * Cross-platform process-memory collection behind a seam, so the measurement
 * rules are testable without a platform API.
 *
 * ---------------------------------------------------------------------------
 * WHAT IT IS (AND IS NOT)
 * ---------------------------------------------------------------------------
 * The value is the PROCESS's resident memory (RSS / working set), read from the
 * platform:
 *
 *   Linux / Android   /proc/self/statm (resident pages * page size)
 *   Windows           GetProcessMemoryInfo(...).WorkingSetSize
 *   macOS             task_info(TASK_BASIC_INFO).resident_size
 *
 * It is NOT the Geometry Dash heap, NOT a texture-memory accounting and NOT the
 * Java/ART heap. The dashboard labels it "process memory" for exactly that
 * reason.
 *
 * A source that cannot read the value reports `supported() == false` or returns
 * false, and the metric stays unavailable rather than showing a stale zero.
 */

#ifndef FLEET_APEX_MEMORY_PROBE_H
#define FLEET_APEX_MEMORY_PROBE_H

#include <cstdint>

namespace fleetapex {

/// The metric name shown everywhere, so it can never be described as the game's
/// heap.
constexpr const char* kProcessMemoryLabel = "process memory";

class MemorySource {
public:
    virtual ~MemorySource() = default;
    /// True only when this platform really exposes a resident-set value.
    virtual bool supported() const = 0;
    /// Read the resident set in bytes. False when it cannot be read now.
    virtual bool readResidentBytes(uint64_t& outBytes) = 0;
};

class MemoryProbe {
public:
    /// The source is NOT owned and must outlive the probe.
    void setSource(MemorySource* source) { m_source = source; }

    bool available() const { return m_source != nullptr && m_source->supported(); }

    /// Read the resident set in megabytes. False when unavailable or invalid,
    /// in which case the caller must mark the metric unavailable.
    bool poll(uint64_t& outMb);

    uint64_t samples() const { return m_samples; }

private:
    MemorySource* m_source = nullptr;
    uint64_t m_samples = 0;
};

} // namespace fleetapex

#endif // FLEET_APEX_MEMORY_PROBE_H
