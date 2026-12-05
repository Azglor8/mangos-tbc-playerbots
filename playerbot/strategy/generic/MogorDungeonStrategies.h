#pragma once

#include "playerbot/strategy/Strategy.h"

namespace ai
{
    class MogorFightStrategy : public Strategy
    {
    public:
        MogorFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "mogor"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
    };
}
