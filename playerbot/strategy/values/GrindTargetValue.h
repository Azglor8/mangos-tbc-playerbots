#pragma once
#include "playerbot/strategy/Value.h"
#include "TargetValue.h"

namespace ai
{
   
    class GrindTargetValue : public TargetValue
	{
	public:
        GrindTargetValue(PlayerbotAI* ai, std::string name = "grind target") : TargetValue(ai, name, 2) {}

    public:
        Unit* Calculate() override;

    private:
        int GetTargetingPlayerCount(Unit* unit);
        Unit* FindTargetForGrinding(int assistCount);
    };

    class AggroTargetValue : public TargetValue
    {
    public:
        AggroTargetValue(PlayerbotAI* ai, std::string name = "aggro target") : TargetValue(ai, name, 1) {}
        Unit* Calculate() override;
    };
}
