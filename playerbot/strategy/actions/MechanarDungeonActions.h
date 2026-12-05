#pragma once
#include "DungeonActions.h"
#include "ChangeStrategyAction.h"
#include "UseItemAction.h"
#include "MovementActions.h"
#include "AttackAction.h"

namespace ai
{
    class MechanarEnableDungeonStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MechanarEnableDungeonStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable mechanar strategy", "+mechanar") {}
    };

    class MechanarDisableDungeonStrategyAction : public ChangeAllStrategyAction
    {
    public:
        // Before: ChangeAllStrategyAction(ai, "disable mechanar strategy", "-mechanar")
        // The child boss strategies must also be removed when a bot leaves map 554.
        MechanarDisableDungeonStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable mechanar strategy", "-mechanar,-nethermancer sepethrea,-mechano-lord capacitus,-pathaleon the calculator") {}
    };

    class NethermancerSepethreaEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        NethermancerSepethreaEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable nethermancer sepethrea fight strategy", "+nethermancer sepethrea") {}
    };

    class NethermancerSepethreaDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        NethermancerSepethreaDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable nethermancer sepethrea fight strategy", "-nethermancer sepethrea") {}
        bool Execute(Event& event) override;
    };

    class PathaleonEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        PathaleonEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable pathaleon the calculator fight strategy", "+pathaleon the calculator") {}
    };

    class PathaleonDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        PathaleonDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable pathaleon the calculator fight strategy", "-pathaleon the calculator") {}
    };

    // Radial escape past 33y for ranged/healers while Arcane Explosion casts.
    class PathaleonExplosionEscapeAction : public MovementAction
    {
    public:
        PathaleonExplosionEscapeAction(PlayerbotAI* ai) : MovementAction(ai, "move away from pathaleon explosion") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };

    // Ring maintenance for ranged/healers: out below 27y, back in above 31y.
    class PathaleonDistanceAction : public MovementAction
    {
    public:
        PathaleonDistanceAction(PlayerbotAI* ai) : MovementAction(ai, "move to pathaleon distance") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };

    class SepethreaFocusBossAction : public AttackAction
    {
    public:
        SepethreaFocusBossAction(PlayerbotAI* ai) : AttackAction(ai, "sepethrea focus boss") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
    };
    class SepethreaInstantDamageAction : public Action
    {
    public:
        SepethreaInstantDamageAction(PlayerbotAI* ai) : Action(ai, "sepethrea instant damage") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
    private:
        uint32 SelectSpell();
    };

    class RagingFlamesMoveAwayAction : public MoveAwayFromCreature
    {
    public:
        RagingFlamesMoveAwayAction(PlayerbotAI* ai) : MoveAwayFromCreature(ai, "move away from raging flames", 20481, 20.0f) {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        // A selected replan must not kill a safe spline/cast before Execute can inspect it.
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
        void Reset() override;
    private:
        uint32 lastCheck = 0;
        uint32 lastAttempt = 0;
        bool useful = false;

    };

    class SepethreaHealerSupportAction : public Action
    {
    public:
        SepethreaHealerSupportAction(PlayerbotAI* ai) : Action(ai, "sepethrea healer support") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
    private:
        bool SelectSpell(ObjectGuid& target, uint32& spell);
    };

    class MechanoLordCapacitusEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MechanoLordCapacitusEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable mechano-lord capacitus fight strategy", "+mechano-lord capacitus") {}
    };

    class MechanoLordCapacitusDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MechanoLordCapacitusDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable mechano-lord capacitus fight strategy", "-mechano-lord capacitus") {}
    };

    class CapacitusMoveAwayFromNetherChargeAction : public MoveAwayFromCreature
    {
    public:
        CapacitusMoveAwayFromNetherChargeAction(PlayerbotAI* ai) : MoveAwayFromCreature(ai, "move away from capacitus nether charge", 20405, 12.0f) {}
    };

    class CapacitusSeparatePolarityAction : public MovementAction
    {
    public:
        CapacitusSeparatePolarityAction(PlayerbotAI* ai) : MovementAction(ai, "capacitus separate polarity") {}
        bool Execute(Event& event) override;
    };

    class CapacitusStopReflectedCastAction : public Action
    {
    public:
        CapacitusStopReflectedCastAction(PlayerbotAI* ai) : Action(ai, "stop casting at reflected capacitus") {}
        bool Execute(Event& event) override;
    };
}
