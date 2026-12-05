#pragma once

#include "playerbot/strategy/Strategy.h"

namespace ai
{
    class ZerekethFightStrategy : public Strategy
    {
    public:
        ZerekethFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "zereketh"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
    };

    class SoccothratesFightStrategy : public Strategy
    {
    public:
        SoccothratesFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "soccothrates"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
    };

    class GargantuanAbyssalFightStrategy : public Strategy
    {
    public:
        GargantuanAbyssalFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "gargantuan abyssal"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
    };
}
