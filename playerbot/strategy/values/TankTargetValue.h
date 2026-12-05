#pragma once
#include "playerbot/strategy/Value.h"
#include "TargetValue.h"
#include "RtiTargetValue.h"

namespace ai
{
    class TankTargetValue : public RtiTargetValue
	{
	public:
        TankTargetValue(PlayerbotAI* ai, std::string type = "rti", std::string name = "tank target") : RtiTargetValue(ai, type, name) {}

    public:
        Unit* Calculate() override;
        static bool IsBuildingRescueThreat(PlayerbotAI* ai, Unit* target);
        void Reset() override
        {
            RtiTargetValue::Reset();
            rescueGuid = ObjectGuid();
            offtankGuid = ObjectGuid();
            offtankStartedMs = 0;
            rescueMemberGuid = ObjectGuid();
            rescueStartedMs = securedSinceMs = 0;
        }

    private:
        Unit* CalculateOfftankTarget();
        ObjectGuid offtankGuid;
        uint32 offtankStartedMs = 0;
        ObjectGuid rescueGuid;
        ObjectGuid rescueMemberGuid;
        uint32 rescueStartedMs = 0;
        uint32 securedSinceMs = 0;
    };
}
