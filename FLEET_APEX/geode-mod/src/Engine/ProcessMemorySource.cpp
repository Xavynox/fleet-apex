#include "ProcessMemorySource.h"

// Platform headers are confined to this translation unit, so the engine and the
// tests stay free of them.
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__linux__) || defined(__ANDROID__)
#include <unistd.h>
#include <cstdio>
#endif

namespace fleetapex {

namespace {

#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__) || \
    defined(__ANDROID__)
constexpr bool kPlatformSupported = true;
#else
constexpr bool kPlatformSupported = false;
#endif

} // namespace

bool ProcessMemorySource::supported() const {
    return kPlatformSupported;
}

bool ProcessMemorySource::readResidentBytes(uint64_t& outBytes) {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (!K32GetProcessMemoryInfo(
            GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
            static_cast<DWORD>(sizeof(counters)))) {
        return false;
    }
    if (counters.WorkingSetSize == 0) return false;
    outBytes = static_cast<uint64_t>(counters.WorkingSetSize);
    return true;
#elif defined(__APPLE__)
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info),
                  &count) != KERN_SUCCESS) {
        return false;
    }
    if (info.resident_size == 0) return false;
    outBytes = static_cast<uint64_t>(info.resident_size);
    return true;
#elif defined(__linux__) || defined(__ANDROID__)
    std::FILE* file = std::fopen("/proc/self/statm", "r");
    if (file == nullptr) return false;
    char buffer[128] = {};
    const size_t read = std::fread(buffer, 1, sizeof(buffer) - 1, file);
    std::fclose(file);
    if (read == 0) return false;

    uint64_t pages = 0;
    if (!parseStatmResidentPages(buffer, pages)) return false;

    const long pageSize = sysconf(_SC_PAGESIZE);
    if (pageSize <= 0) return false;
    return residentBytesFromPages(pages, static_cast<uint64_t>(pageSize),
                                  outBytes);
#else
    // No supported API on this target: report unavailable rather than a guess.
    (void)outBytes;
    return false;
#endif
}

} // namespace fleetapex
