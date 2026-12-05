#pragma once
#include "playerbot/strategy/Strategy.h"

namespace ai
{
    class SkarlocFightStrategy : public Strategy
    {
    public:
        SkarlocFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "skarloc"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
    };
}
