/**
 * FLEET APEX v0.7.5-beta.2 - Update callback lifecycle
 *
 * Pure bookkeeping for the Cocos2d scheduleUpdate()/unscheduleUpdate() pair.
 * It contains no Cocos2d calls, so the transition rules can be tested on a
 * host compiler. The tests are simulations of the lifecycle contract, not
 * evidence about Cocos2d's own scheduler.
 *
 * CONTRACT
 *   enter()  true  - the caller must schedule the update callback now.
 *   exit()   true  - the caller must unschedule the update callback now.
 *
 * Both are idempotent: a second enter() without an exit() returns false, so
 * a duplicate registration cannot be requested, and a second exit() returns
 * false instead of unscheduling a callback twice.
 */

#ifndef FLEET_APEX_UI_UPDATE_LIFECYCLE_H
#define FLEET_APEX_UI_UPDATE_LIFECYCLE_H

#include <cstdint>

namespace fleetapex {
namespace ui {

class UpdateLifecycle {
public:
    /// The node entered its scene. True when the caller must schedule.
    bool enter() {
        if (m_scheduled) return false;
        m_scheduled = true;
        ++m_schedules;
        return true;
    }

    /// The node left its scene. True when the caller must unschedule.
    bool exit() {
        if (!m_scheduled) return false;
        m_scheduled = false;
        ++m_unschedules;
        return true;
    }

    bool scheduled() const { return m_scheduled; }
    uint64_t schedules() const { return m_schedules; }
    uint64_t unschedules() const { return m_unschedules; }

private:
    bool m_scheduled = false;
    uint64_t m_schedules = 0;
    uint64_t m_unschedules = 0;
};

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_UPDATE_LIFECYCLE_H
