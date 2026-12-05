#pragma once

#include "playerbot/strategy/Strategy.h"

namespace ai
{
    // Map-level strategy for The Shattered Halls (map 540). Enabled by the
    // enter/leave triggers wired into DungeonStrategy.cpp; it starts the three
    // boss fight strategies and owns the shadow-fissure hazard response.
    class ShatteredHallsDungeonStrategy : public Strategy
    {
    public:
        ShatteredHallsDungeonStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "shattered halls"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
    };

    class NethekurseFightStrategy : public Strategy
    {
    public:
        NethekurseFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "nethekurse"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
    };

    class WarbringerOmroggFightStrategy : public Strategy
    {
    public:
        WarbringerOmroggFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "omrogg"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
    };

    class WarchiefKargathFightStrategy : public Strategy
    {
    public:
        WarchiefKargathFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "kargath"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
    };
}
