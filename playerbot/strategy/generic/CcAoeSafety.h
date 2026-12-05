#pragma once

#include "playerbot/strategy/Multiplier.h"

namespace ai
{
    bool IsCasterDamageAoeAction(Action* action);
    // Suppresses harmful AoE actions when their footprint could hit a raid-icon
    // CC assignment or a hostile unit which is already crowd controlled.
    class CrowdControlAoeSafetyMultiplier : public Multiplier
    {
    public:
        CrowdControlAoeSafetyMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "crowd control aoe safety") {}

        float GetValue(Action* action) override;

    private:
        // Before:
        // bool IsProtectedTargetInRadius(float x, float y, float z, float radius) const;
        // bool IsProtectedTarget(Unit* unit) const;
        bool IsProtectedTargetInRadius(float x, float y, float z, float radius, bool markerProtects = true) const;
        bool IsProtectedTarget(Unit* unit, bool markerProtects = true) const;
    };

    // While an assigned CC target is uncontrolled (or a Polymorph/Fear is
    // about to expire), prevents the controller's damage rotation from filling
    // failed/retry windows and promotes the actual CC action.
    class CrowdControlPriorityMultiplier : public Multiplier
    {
    public:
        CrowdControlPriorityMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "crowd control priority") {}

        float GetValue(Action* action) override;

    private:
        bool NeedsImmediateControl(Unit* target) const;
        bool IsControlAction(std::string const& actionName) const;
        // True when this bot knows a CC spell that can legitimately land on the
        // target (right creature type, not vetoed by the offtank rules). Cached
        // briefly because the multiplier runs once per queued action.
        bool CanControlTarget(Unit* target);

        ObjectGuid cachedTarget;
        uint32 cachedAtMs = 0;
        bool cachedResult = false;
    };
}
