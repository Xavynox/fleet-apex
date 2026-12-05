/**
 * FLEET APEX v0.7.5-beta.2 - Profiler sample freshness
 *
 * Decides whether the numbers the HUD shows still come from new accepted
 * samples. It is pure (no Cocos2d, no engine), so it is tested on a host
 * compiler. This is the health of the profiler's *published sample store*, and
 * it is separate from FrameMetrics::orderedStatisticsFresh, which only says
 * whether the cached median/P99/worst describe the current window.
 *
 * RULES
 *   - A change in the monotonic accepted-sample counter resets the age and
 *     clears staleness: new data is arriving.
 *   - While the session is live and the counter does not move, the age grows
 *     by the caller's refresh interval.
 *   - The HUD is stale once the age reaches kStaleAfterSeconds, so it never
 *     keeps presenting the last sample as if it were live.
 *   - A session that is not live (loading, no session) is never stale: there
 *     are simply no samples expected yet.
 */

#ifndef FLEET_APEX_UI_HUD_FRESHNESS_H
#define FLEET_APEX_UI_HUD_FRESHNESS_H

#include <cstdint>

namespace fleetapex {
namespace ui {

class SampleFreshness {
public:
    static constexpr double kStaleAfterSeconds = 2.0;

    /// Feed one refresh. Returns true when the displayed state changed.
    bool observe(uint64_t acceptedSamples, double secondsSinceRefresh, bool liveSession) {
        bool changed = false;

        if (acceptedSamples != m_lastAccepted) {
            m_lastAccepted = acceptedSamples;
            m_secondsSinceSample = 0.0;
        } else if (secondsSinceRefresh > 0.0) {
            m_secondsSinceSample += secondsSinceRefresh;
        }

        const bool stale = liveSession && m_secondsSinceSample >= kStaleAfterSeconds;
        if (stale != m_stale) {
            m_stale = stale;
            changed = true;
        }
        return changed;
    }

    bool stale() const { return m_stale; }
    double secondsSinceSample() const { return m_secondsSinceSample; }
    uint64_t acceptedSamples() const { return m_lastAccepted; }

private:
    uint64_t m_lastAccepted = 0;
    double m_secondsSinceSample = 0.0;
    bool m_stale = false;
};

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_HUD_FRESHNESS_H
