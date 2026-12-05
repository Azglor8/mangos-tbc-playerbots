#pragma once

#include "ChangeStrategyAction.h"
#include "MovementActions.h"
#include "AttackAction.h"

namespace ai
{
    class ShatteredHallsEnableDungeonStrategyAction : public ChangeAllStrategyAction
    {
    public:
        ShatteredHallsEnableDungeonStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable shattered halls strategy", "+shattered halls") {}
    };

    class ShatteredHallsDisableDungeonStrategyAction : public ChangeAllStrategyAction
    {
    public:
        ShatteredHallsDisableDungeonStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable shattered halls strategy",
                "-shattered halls,-nethekurse,-omrogg,-kargath") {}
    };

    class NethekurseEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        NethekurseEnableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable nethekurse fight strategy", "+nethekurse") {}
    };

    class NethekurseDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        NethekurseDisableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable nethekurse fight strategy", "-nethekurse") {}
    };

    class OmroggEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        OmroggEnableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable omrogg fight strategy", "+omrogg") {}
    };

    class OmroggDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        OmroggDisableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable omrogg fight strategy", "-omrogg") {}
    };

    class KargathEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        KargathEnableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable kargath fight strategy", "+kargath") {}
    };

    class KargathDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        KargathDisableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable kargath fight strategy", "-kargath") {}
    };

    // Shared radial evacuation movement for all Shattered Halls escapes.
    class ShatteredHallsRadialEscapeAction : public MovementAction
    {
    public:
        ShatteredHallsRadialEscapeAction(PlayerbotAI* ai, std::string name)
            : MovementAction(ai, name) {}

    protected:
        // Moves radially away from origin to safeDistance, interrupts any
        // current cast first and logs the decision. Returns false when no
        // movement was needed or the move could not be started.
        bool EscapeFrom(Unit* origin, float safeDistance, float currentDistance,
            char const* mechanic);
    };

    class NethekurseEscapeShadowFissureAction : public ShatteredHallsRadialEscapeAction
    {
    public:
        NethekurseEscapeShadowFissureAction(PlayerbotAI* ai)
            : ShatteredHallsRadialEscapeAction(ai, "nethekurse escape shadow fissure") {}
        bool Execute(Event& event) override;
    };

    class NethekurseEscapeDarkSpinAction : public ShatteredHallsRadialEscapeAction
    {
    public:
        NethekurseEscapeDarkSpinAction(PlayerbotAI* ai)
            : ShatteredHallsRadialEscapeAction(ai, "nethekurse escape dark spin") {}
        bool Execute(Event& event) override;
    };

    class OmroggEscapeBurningMaulAction : public ShatteredHallsRadialEscapeAction
    {
    public:
        OmroggEscapeBurningMaulAction(PlayerbotAI* ai)
            : ShatteredHallsRadialEscapeAction(ai, "omrogg escape burning maul") {}
        bool Execute(Event& event) override;
    };

    class KargathEscapeBladeDanceAction : public ShatteredHallsRadialEscapeAction
    {
    public:
        KargathEscapeBladeDanceAction(PlayerbotAI* ai)
            : ShatteredHallsRadialEscapeAction(ai, "kargath escape blade dance") {}
        bool Execute(Event& event) override;
    };

    class KargathPositionAction : public MovementAction
    {
    public:
        KargathPositionAction(PlayerbotAI* ai) : MovementAction(ai, "kargath hold arena") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool ShouldReactionInterruptCast() const override;
    };

    class KargathFocusAction : public AttackAction
    {
    public:
        KargathFocusAction(PlayerbotAI* ai) : AttackAction(ai, "kargath focus target") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };

    class KargathReachCcAction : public MovementAction, public Qualified
    {
    public:
        KargathReachCcAction(PlayerbotAI* ai) : MovementAction(ai, "kargath reach cc") {}
        Unit* GetTarget() override;
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool ShouldReactionInterruptCast() const override { return false; }
    };

    class KargathPauseDpsAction : public Action
    {
    public:
        KargathPauseDpsAction(PlayerbotAI* ai) : Action(ai, "kargath pause dps") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
}
