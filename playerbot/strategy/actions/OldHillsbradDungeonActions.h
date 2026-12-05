#pragma once

#include "ChangeStrategyAction.h"
#include "MovementActions.h"
#include "AttackAction.h"

namespace ai
{
    class SkarlocEnableFightStrategyAction : public ChangeAllStrategyAction
    { public: SkarlocEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable skarloc fight strategy", "+skarloc") {} };
    class SkarlocDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        SkarlocDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable skarloc fight strategy", "-skarloc") {}
        bool Execute(Event&) override;
    };
    class SkarlocFocusTargetAction : public AttackAction
    {
    public:
        SkarlocFocusTargetAction(PlayerbotAI* ai) : AttackAction(ai, "skarloc focus target") {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool ConfigurePet(bool apply);
        void RestorePet();
    private:
        ObjectGuid petGuid;
        std::vector<uint32> disabledPetSpells;
    };
    class SkarlocMoveOutOfConsecrationAction : public MovementAction
    {
    public:
        SkarlocMoveOutOfConsecrationAction(PlayerbotAI* ai) : MovementAction(ai, "skarloc move out of consecration") {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool IsRetreating();
        bool ShouldReactionInterruptCast() const override { return true; }
        void Reset() override { retreatUntil = 0; }
    private:
        uint32 retreatUntil = 0;
        float retreatX = 0.0f, retreatY = 0.0f, retreatZ = 0.0f;
    };
    class SkarlocRescueHealerAction : public MovementAction
    {
    public:
        SkarlocRescueHealerAction(PlayerbotAI* ai) : MovementAction(ai, "skarloc rescue healer") {}
        bool Execute(Event&) override;
        bool isUseful() override;
    };
    class SkarlocHoldDpsAction : public Action
    {
    public:
        SkarlocHoldDpsAction(PlayerbotAI* ai) : Action(ai, "skarloc hold dps") {}
        bool Execute(Event&) override;
        bool isUseful() override;
    };
    class SkarlocDispelHammerOfJusticeAction : public Action
    {
    public:
        SkarlocDispelHammerOfJusticeAction(PlayerbotAI* ai) : Action(ai, "skarloc dispel hammer of justice") {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override { return true; }
    };
}
