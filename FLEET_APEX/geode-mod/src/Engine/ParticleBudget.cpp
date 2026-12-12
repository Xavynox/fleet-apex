#include "ParticleBudget.h"

namespace fleetapex {

bool particleBudgetActive(const ParticleBudgetConfig& config) {
    if (!config.enabled) return false;
    // The same validity rule as applyParticleBudget(): an out-of-range cap
    // (including zero) does nothing, so the budget is not active. Reporting
    // it as active would claim a change that applyParticleBudget() refuses.
    return config.maxParticles >= kMinParticleBudgetCap &&
           config.maxParticles <= kMaxParticleBudgetCap;
}

size_t applyParticleBudget(size_t requested, const ParticleBudgetConfig& config) {
    if (!config.enabled) return requested;
    // An out-of-range cap, including zero, is a misconfiguration, not
    // "remove every particle". The documented contract fails open: the
    // request is returned unchanged. Clamping it to an unrelated default
    // would silently change the visible density, which is exactly what the
    // validation pass is meant to prevent.
    if (config.maxParticles < kMinParticleBudgetCap ||
        config.maxParticles > kMaxParticleBudgetCap) {
        return requested;
    }
    return requested < config.maxParticles ? requested : config.maxParticles;
}

bool particleBudgetReducesDensity(size_t requested, const ParticleBudgetConfig& config) {
    return applyParticleBudget(requested, config) < requested;
}

size_t nextParticleBudgetCap(size_t current) {
    if (current < kMinParticleBudgetCap || current > kMaxParticleBudgetCap) {
        return kDefaultParticleBudget;
    }
    for (size_t i = 0; i < kParticleBudgetOptionCount; ++i) {
        if (kParticleBudgetOptions[i] == current) {
            return kParticleBudgetOptions[(i + 1) % kParticleBudgetOptionCount];
        }
    }
    // A valid but non-listed value advances to the first larger bounded option,
    // wrapping to the first option when it is already the largest.
    for (size_t i = 0; i < kParticleBudgetOptionCount; ++i) {
        if (kParticleBudgetOptions[i] > current) return kParticleBudgetOptions[i];
    }
    return kParticleBudgetOptions[0];
}

} // namespace fleetapex
