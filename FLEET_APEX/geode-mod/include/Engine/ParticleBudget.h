/**
 * FLEET APEX v0.5 - ParticleBudget
 *
 * A conservative, reversible cap on how many particles a newly created
 * particle system may allocate.
 *
 * ---------------------------------------------------------------------------
 * SAFETY CONTRACT
 * ---------------------------------------------------------------------------
 *   - Disabled by default. A disabled budget returns the requested count
 *     unchanged.
 *   - Applied BEFORE the particle buffers are allocated (see the creation hook),
 *     so the engine never allocates a larger buffer than it will use.
 *   - Never stops simulation. Fewer particles are simulated, emitted and
 *     updated; the system keeps running.
 *   - Never returns a count above the request, and never returns zero for a
 *     non-zero request unless the configured cap is zero AND the caller asked
 *     for zero. An invalid configuration fails open.
 *   - Reduces visual density. That is a visible change, so the caller must
 *     disclose it (`particleBudgetReducesDensity`) and it is only enabled by
 *     explicit player consent.
 */

#ifndef FLEET_APEX_PARTICLE_BUDGET_H
#define FLEET_APEX_PARTICLE_BUDGET_H

#include <cstddef>

namespace fleetapex {

/// Default cap. Generous enough for ordinary effects, low enough to matter for
/// degenerate emitters.
constexpr size_t kDefaultParticleBudget = 1500;

struct ParticleBudgetConfig {
    /// Disabled by default: no player opted in.
    bool enabled = false;
    size_t maxParticles = kDefaultParticleBudget;
};

/// Requested count after the budget.
///
/// Disabled -> `requested` unchanged. Enabled -> min(requested, cap), but a
/// zero cap fails open (returns `requested`) instead of deleting the effect.
size_t applyParticleBudget(size_t requested, const ParticleBudgetConfig& config);

/// True when `applyParticleBudget` would actually reduce the request, so the
/// interface can say that visual density changes.
bool particleBudgetReducesDensity(size_t requested, const ParticleBudgetConfig& config);

/// True when the configuration would do anything at all.
bool particleBudgetActive(const ParticleBudgetConfig& config);

} // namespace fleetapex

#endif // FLEET_APEX_PARTICLE_BUDGET_H
