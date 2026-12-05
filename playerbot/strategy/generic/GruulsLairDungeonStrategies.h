#pragma once

#include "playerbot/strategy/Strategy.h"

namespace ai
{
    class GruulFightStrategy : public Strategy
    {
    public:
        GruulFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "gruul"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
    };
    class GruulsLairDungeonStrategy : public Strategy
    {
      public:
        GruulsLairDungeonStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "gruul's lair"; }

      private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
    };

    class HighKingMaulgarFightStrategy : public Strategy
    {
      public:
        HighKingMaulgarFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "high king maulgar"; }

      private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) override;
    };
} // namespace ai
