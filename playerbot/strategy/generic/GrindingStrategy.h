#pragma once
#include "NonCombatStrategy.h"

namespace ai
{
    class GrindingStrategy : public NonCombatStrategy
    {
    public:
        GrindingStrategy(PlayerbotAI* ai) : NonCombatStrategy(ai) {}
        std::string getName() override { return "grind"; }
        int GetType() override { return STRATEGY_TYPE_DPS; }

    private:
        void InitNonCombatTriggers(std::list<TriggerNode*> &triggers) override;
    };

    // Player-directed, close-range clearing mode. Unlike generic grind travel,
    // its target selection remains anchored to the real group member who
    // issued the command.
    class AggroStrategy : public NonCombatStrategy
    {
    public:
        AggroStrategy(PlayerbotAI* ai) : NonCombatStrategy(ai) {}
        std::string getName() override { return "aggro"; }
        int GetType() override { return STRATEGY_TYPE_DPS; }

    private:
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
    };
}
