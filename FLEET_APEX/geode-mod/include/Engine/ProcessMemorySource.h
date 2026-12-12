/**
 * FLEET APEX v0.5 - ProcessMemorySource
 *
 * The platform implementation of MemorySource: it reads THIS PROCESS's resident
 * set using the operating system's own accounting.
 *
 *   Linux / Android   /proc/self/statm resident pages * sysconf(_SC_PAGESIZE)
 *   Windows           K32GetProcessMemoryInfo(...).WorkingSetSize
 *   macOS             task_info(MACH_TASK_BASIC_INFO).resident_size
 *
 * It is process memory, not the Geometry Dash heap, not a texture accounting
 * and not the ART heap. Every label in the UI says "process memory" for exactly
 * that reason.
 *
 * The text parsing is a portable inline helper so the rules - reject empty,
 * non-numeric, overflowing or zero input - are tested on the desktop compiler
 * rather than only on a device.
 */

#ifndef FLEET_APEX_PROCESS_MEMORY_SOURCE_H
#define FLEET_APEX_PROCESS_MEMORY_SOURCE_H

#include "MemoryProbe.h"

#include <cstddef>
#include <cstdint>

namespace fleetapex {

/// Parse the resident field (the second) of /proc/self/statm, in pages.
/// Returns false for empty text, a missing second field, a non-numeric field or
/// a value that would overflow. A false return means "no measurement", never
/// "0 MB".
inline bool parseStatmResidentPages(const char* text, uint64_t& outPages) {
    if (text == nullptr) return false;

    size_t index = 0;
    // Field 1 (total program size) is not used; skip to the first separator.
    while (text[index] != '\0' && text[index] != ' ') ++index;
    if (text[index] != ' ') return false;
    while (text[index] == ' ') ++index;

    uint64_t value = 0;
    bool anyDigit = false;
    while (text[index] >= '0' && text[index] <= '9') {
        const uint64_t digit = static_cast<uint64_t>(text[index] - '0');
        if (value > (UINT64_MAX - digit) / 10ull) return false;
        value = value * 10ull + digit;
        anyDigit = true;
        ++index;
    }
    if (!anyDigit) return false;

    outPages = value;
    return true;
}

/// Convert a page count to bytes. False when either input is zero or the
/// multiplication would overflow, so an impossible value is never reported.
inline bool residentBytesFromPages(uint64_t pages, uint64_t pageSize,
                                   uint64_t& outBytes) {
    if (pages == 0 || pageSize == 0) return false;
    if (pages > UINT64_MAX / pageSize) return false;
    outBytes = pages * pageSize;
    return true;
}

class ProcessMemorySource : public MemorySource {
public:
    /// True only on platforms with a real resident-set API compiled in.
    bool supported() const override;
    /// Read this process's resident set in bytes. False when it cannot be read
    /// right now, so the caller keeps the metric unavailable.
    bool readResidentBytes(uint64_t& outBytes) override;
};

} // namespace fleetapex

#endif // FLEET_APEX_PROCESS_MEMORY_SOURCE_H
