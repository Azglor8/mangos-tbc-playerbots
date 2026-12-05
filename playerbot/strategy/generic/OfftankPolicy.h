#pragma once
#include <algorithm>

namespace ai
{
    namespace OfftankPolicy
    {
        struct Threat
        {
            float own = 0.0f;
            float otherTank = 0.0f;
            float supportPressure = 0.0f; // Support threat divided by its 110%/130% pull threshold.
            bool attackingSupport = false;
            bool attackingHealer = false;
        };

        inline int Urgency(Threat const& threat)
        {
            if (threat.attackingSupport) return threat.attackingHealer ? 3 : 2;
            float const cover = std::max(threat.own, threat.otherTank);
            return threat.supportPressure > 0.0f && threat.supportPressure >= cover * 0.85f ? 1 : 0;
        }

        inline bool Prefer(Threat const& candidate, Threat const& incumbent)
        {
            if (Urgency(candidate) != Urgency(incumbent))
                return Urgency(candidate) > Urgency(incumbent);
            // Compare the strongest OTHER tank, not the weakest (usually zero).
            if (candidate.otherTank + 0.1f < incumbent.otherTank) return true;
            if (incumbent.otherTank + 0.1f < candidate.otherTank) return false;
            return candidate.own - candidate.supportPressure < incumbent.own - incumbent.supportPressure - 0.1f;
        }
    }
}
