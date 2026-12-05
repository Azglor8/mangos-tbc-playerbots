#pragma once
#include "playerbot/strategy/Strategy.h"

namespace ai
{
    class MechanarDungeonStrategy : public Strategy
    {
    public:
        MechanarDungeonStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "mechanar"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
    };

    class NethermancerSepethreaFightStrategy : public Strategy
    {
    public:
        NethermancerSepethreaFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "nethermancer sepethrea"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) override;
    };
    class MechanoLordCapacitusFightStrategy : public Strategy
    {
    public:
        MechanoLordCapacitusFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "mechano-lord capacitus"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
    };

    // Pathaleon the Calculator: Domination (35280) mind-controls group members.
    // The charm is undispellable (Dispel=0), so the strategy's job is purely
    // protective: no bot may attack a dominated ally. Target selection guards
    // (PossibleAttackTargetsValue, tank rescue) do the primary exclusion; the
    // multiplier below covers forced/commanded attacks.
    class PathaleonFightStrategy : public Strategy
    {
    public:
        PathaleonFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "pathaleon the calculator"; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
        void InitReactionMultipliers(std::list<Multiplier*>& multipliers) override;
    };
}
