#pragma once

#include "playerbot/strategy/Strategy.h"
#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/ChangeStrategyAction.h"
#include "playerbot/strategy/actions/MovementActions.h"

namespace ai
{
    class MagtheridonPrepullStrategy : public Strategy
    {
    public:
        MagtheridonPrepullStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "magtheridon prepull"; }
    private:
        NextAction** GetDefaultNonCombatActions() override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
    };
    class MagtheridonPositionsAction : public Action
    {
    public:
        MagtheridonPositionsAction(PlayerbotAI* ai) : Action(ai, "positions") {}
        bool Execute(Event&) override;
    };
    class MagtheridonPrepullPositionAction : public MovementAction
    {
    public:
        MagtheridonPrepullPositionAction(PlayerbotAI* ai) : MovementAction(ai, "magtheridon prepull position") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };
    // 27 Oct: after a target-less "pull" every staged tank attacks its
    // nearest reserved channeler at once.
    class MagtheridonPrepullAttackAction : public AttackAction
    {
    public:
        MagtheridonPrepullAttackAction(PlayerbotAI* ai) : AttackAction(ai, "magtheridon prepull attack") {}
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool Execute(Event& event) override;
    };
    // Magtheridon's Lair (544): channelers, Blast Nova cubes, Blaze, Quake, Debris.
    class MagtheridonFightStrategy : public Strategy
    {
    public:
        MagtheridonFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "magtheridon"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
    };

    class MagtheridonStartFightTrigger : public Trigger
    {
    public:
        MagtheridonStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start magtheridon fight", 1) {}
        bool IsActive() override;
    };
    class MagtheridonEndFightTrigger : public Trigger
    {
    public:
        MagtheridonEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end magtheridon fight", 1) {}
        bool IsActive() override;
    };
    class MagtheridonActiveTrigger : public Trigger
    {
    public:
        MagtheridonActiveTrigger(PlayerbotAI* ai) : Trigger(ai, "magtheridon active", 0) {}
        bool IsActive() override;
    };

    class MagtheridonEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MagtheridonEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable magtheridon fight strategy", "+magtheridon") {}
        bool Execute(Event&) override;
    };
    class MagtheridonDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MagtheridonDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable magtheridon fight strategy", "-magtheridon") {}
        bool Execute(Event&) override;
    };
    // Clicks the assigned Manticron Cube once Blast Nova is being cast.
    class MagtheridonCubeAction : public Action
    {
    public:
        MagtheridonCubeAction(PlayerbotAI* ai) : Action(ai, "magtheridon cube") {}
        bool isUseful() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override { return true; }
        // True is right here (audited 2026-11-28): the click never moves and must start at rest.
        bool ShouldReactionInterruptMovement() const override { return true; }
    };
    class MagtheridonPositionAction : public MovementAction
    {
    public:
        MagtheridonPositionAction(PlayerbotAI* ai) : MovementAction(ai, "magtheridon position") { SetDuration(250); }
        bool isUseful() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    class MagtheridonCoordinateAction : public Action
    {
    public:
        MagtheridonCoordinateAction(PlayerbotAI* ai) : Action(ai, "magtheridon coordinate") {}
        bool isUseful() override;
        bool Execute(Event&) override;
        bool isUsefulWhenStunned() override { return true; }
    };
    // Channeler phase: keeps a health-ranked tank on the channelers it owns
    // (pick-ups first, then its thinnest threat lead).
    class MagtheridonChannelerTankAction : public AttackAction
    {
    public:
        MagtheridonChannelerTankAction(PlayerbotAI* ai) : AttackAction(ai, "magtheridon channeler tank") {}
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool Execute(Event& event) override;
    };
    // Channeler phase: Curse of Tongues spread over every channeler, one
    // warlock per channeler; walks into range when needed.
    class MagtheridonCurseAction : public MovementAction
    {
    public:
        MagtheridonCurseAction(PlayerbotAI* ai) : MovementAction(ai, "magtheridon curse of tongues") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
    };
    // Channeler separation (17 Oct): station tanks walk to and hold their
    // station; everyone else escapes off-group zones and takes a spot in
    // range of the kill group (healers: also in reach of their off-tank).
    class MagtheridonChannelerPositionAction : public MovementAction
    {
    public:
        MagtheridonChannelerPositionAction(PlayerbotAI* ai) : MovementAction(ai, "magtheridon channeler position") { SetDuration(250); }
        bool isUseful() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    // Released phase (17 Oct): healers top the main tank up before Quake and
    // Blast Nova, and heal him at once below 60%.
    class MagtheridonTankHealAction : public Action
    {
    public:
        MagtheridonTankHealAction(PlayerbotAI* ai) : Action(ai, "magtheridon tank heal") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };
    // 27 Oct (20:13 pull): healers keep the cube owners topped up in the Nova
    // window and heal a channeling clicker through Shadow Grasp (800/s).
    class MagtheridonCubeHealAction : public Action
    {
    public:
        MagtheridonCubeHealAction(PlayerbotAI* ai) : Action(ai, "magtheridon cube heal") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };
    // Burning Abyssal: the owning warlock's Banish (or Fear) — new abyssals,
    // broken control and timed refreshes. Reactions only cast in range.
    class MagtheridonInfernalAction : public MovementAction
    {
    public:
        MagtheridonInfernalAction(PlayerbotAI* ai) : MovementAction(ai, "magtheridon infernal cc") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool ShouldReactionInterruptCast() const override { return true; }
        // True is right here (audited 2026-11-28): as a reaction it only casts in range and
        // never walks (the walk-in is the combat-engine path), so stopping first is wanted.
        bool ShouldReactionInterruptMovement() const override { return true; }
    };
}
