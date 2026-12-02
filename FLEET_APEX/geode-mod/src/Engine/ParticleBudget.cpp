#include "ParticleBudget.h"

namespace fleetapex {

bool particleBudgetActive(const ParticleBudgetConfig& config) {
    return config.enabled && config.maxParticles > 0;
}

size_t applyParticleBudget(size_t requested, const ParticleBudgetConfig& config) {
    if (!config.enabled) return requested;
    // A zero cap is a misconfiguration, not "remove every particle". Fail open
    // so a corrupt saved value cannot silently delete an effect.
    if (config.maxParticles == 0) return requested;
    return requested < config.maxParticles ? requested : config.maxParticles;
}

bool particleBudgetReducesDensity(size_t requested, const ParticleBudgetConfig& config) {
    return applyParticleBudget(requested, config) < requested;
}

} // namespace fleetapex
