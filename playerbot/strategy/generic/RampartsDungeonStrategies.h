#pragma once
#include "playerbot/strategy/Strategy.h"

namespace ai
{
    class RampartsFightStrategy : public Strategy
    {
    public:
        RampartsFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "ramparts"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
    };
}
