#pragma once

#include "playerbot/strategy/Strategy.h"

namespace ai
{
    class SteamvaultDungeonStrategy : public Strategy
    {
    public:
        SteamvaultDungeonStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "steamvault"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
    };

    class MekgineerSteamriggerFightStrategy : public Strategy
    {
    public:
        MekgineerSteamriggerFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "mekgineer steamrigger"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
    };

    class WarlordKalithreshFightStrategy : public Strategy
    {
    public:
        WarlordKalithreshFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "warlord kalithresh"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
    };
}
