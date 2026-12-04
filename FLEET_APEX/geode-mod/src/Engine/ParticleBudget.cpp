#include "ParticleBudget.h"

namespace fleetapex {

bool particleBudgetActive(const ParticleBudgetConfig& config) {
    return config.enabled && config.maxParticles > 0;
}

size_t applyParticleBudget(size_t requested, const ParticleBudgetConfig& config) {
    if (!config.enabled) return requested;
    // A zero or out-of-range cap is a misconfiguration, not "remove every
    // particle". Fail open so a corrupt saved value cannot silently delete an
    // effect.
    const size_t cap = sanitiseParticleBudgetCap(config.maxParticles);
    if (config.maxParticles == 0) return requested;
    return requested < cap ? requested : cap;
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
