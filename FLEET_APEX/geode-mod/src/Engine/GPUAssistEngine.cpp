#include "GPUAssistEngine.h"

namespace fleetapex {

GPUAssistEngine::GPUAssistEngine(Profiler& profiler, LevelAnalyzer& analyzer)
    : m_profiler(profiler), m_analyzer(analyzer) {
}

void GPUAssistEngine::enable() {
    m_isActive = true;
    // NOTE: GPU assist optimizations are disabled by default in this
    // diagnostic-only release. They will be implemented in Phase 2.
}

void GPUAssistEngine::disable() {
    m_isActive = false;
}

bool GPUAssistEngine::isActive() const {
    return m_isActive;
}

std::vector<GPUAssistEngine::GPUOffloadCandidate> GPUAssistEngine::analyze() {
    // NOT IMPLEMENTED: no platform / rendering-pipeline feasibility audit has
    // been performed, so no candidate can be verified. The empty result means
    // "no verifiable candidate", not "nothing to optimise". Use
    // implementationStatus() / isImplemented() to report that distinction.
    return {};
}

bool GPUAssistEngine::executeCandidate(GPUOffloadCandidate) {
    return false;
}

std::vector<std::string> GPUAssistEngine::getHistory() const {
    return {};
}

std::string GPUAssistEngine::getStatus() const {
    // Never "ENABLED": enabling records a configuration flag only.
    return implementationStatus();
}

void GPUAssistEngine::clearHistory() {
}

} // namespace fleetapex
