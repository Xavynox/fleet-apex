#include "MemoryProbe.h"

namespace fleetapex {

bool MemoryProbe::poll(uint64_t& outMb) {
    if (!available()) return false;

    uint64_t bytes = 0;
    if (!m_source->readResidentBytes(bytes)) return false;
    // A zero value from a "supported" source is not a real measurement of an
    // empty process; treat it as unavailable rather than showing 0 MB.
    if (bytes == 0) return false;

    outMb = bytes / (1024ull * 1024ull);
    ++m_samples;
    return true;
}

} // namespace fleetapex
