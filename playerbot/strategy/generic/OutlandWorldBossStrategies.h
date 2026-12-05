#pragma once

#include "playerbot/strategy/Strategy.h"
#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/ChangeStrategyAction.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "playerbot/strategy/actions/MovementActions.h"

namespace ai
{
    // Doomwalker (17711, Shadowmoon Valley): Overrun dodge, Mark of Death
    // run-out / revive guard, Lightning Wrath spread, threat hold after resets.
    class DoomwalkerFightStrategy : public Strategy
    {
    public:
        DoomwalkerFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "doomwalker"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
        void InitDeadMultipliers(std::list<Multiplier*>&) override;
    };
    // Doom Lord Kazzak (18728, Hellfire Peninsula): Thunderclap band, melee
    // behind (Cleave), Mark of Kazzak isolation, Twisted Reflection dispel.
    class KazzakFightStrategy : public Strategy
    {
    public:
        KazzakFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "kazzak"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
    };

    class DoomwalkerStartFightTrigger : public Trigger
    {
    public:
        DoomwalkerStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start doomwalker fight", 1) {}
        bool IsActive() override;
    };
    class DoomwalkerEndFightTrigger : public Trigger
    {
    public:
        DoomwalkerEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end doomwalker fight", 1) {}
        bool IsActive() override;
    };
    class KazzakStartFightTrigger : public Trigger
    {
    public:
        KazzakStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start kazzak fight", 1) {}
        bool IsActive() override;
    };
    class KazzakEndFightTrigger : public Trigger
    {
    public:
        KazzakEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end kazzak fight", 1) {}
        bool IsActive() override;
    };
    class WorldBossCoordinateTrigger : public Trigger
    {
    public:
        WorldBossCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "world boss coordinate", 1) {}
        bool IsActive() override;
    };
    class WorldBossPositionTrigger : public Trigger
    {
    public:
        WorldBossPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "world boss position", 1) {}
        bool IsActive() override;
    };
    class WorldBossEscapeTrigger : public Trigger
    {
    public:
        WorldBossEscapeTrigger(PlayerbotAI* ai) : Trigger(ai, "world boss escape", 0) {}
        bool IsActive() override;
    };
    class KazzakDispelTrigger : public Trigger
    {
    public:
        KazzakDispelTrigger(PlayerbotAI* ai) : Trigger(ai, "kazzak dispel", 1) {}
        bool IsActive() override;
    };
    // Healers: keep heals landing on the tank the boss is hitting.
    class WorldBossTankHealTrigger : public Trigger
    {
    public:
        WorldBossTankHealTrigger(PlayerbotAI* ai) : Trigger(ai, "world boss tank heal", 1) {}
        bool IsActive() override;
    };
    class WorldBossTankHealAction : public Action
    {
    public:
        WorldBossTankHealAction(PlayerbotAI* ai) : Action(ai, "world boss tank heal") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };

    // Doomwalker Earthquake survival: healer top-ups before / rescue heals during a quake.
    class WorldBossQuakeHealTrigger : public Trigger
    {
    public:
        WorldBossQuakeHealTrigger(PlayerbotAI* ai) : Trigger(ai, "world boss quake heal", 1) {}
        bool IsActive() override;
    };
    class WorldBossQuakeHealAction : public Action
    {
    public:
        WorldBossQuakeHealAction(PlayerbotAI* ai) : Action(ai, "world boss quake heal") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };
    // The remaining Earthquake ticks would kill this bot: own defensive, then healthstone / potion.
    class WorldBossQuakeDefensiveTrigger : public Trigger
    {
    public:
        WorldBossQuakeDefensiveTrigger(PlayerbotAI* ai) : Trigger(ai, "world boss quake defensive", 1) {}
        bool IsActive() override;
    };
    class WorldBossQuakeDefensiveAction : public Action
    {
    public:
        WorldBossQuakeDefensiveAction(PlayerbotAI* ai) : Action(ai, "world boss quake defensive") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };
    // Doomwalker is on a non-tank: the tank that can land a taunt now takes him, the rest close
    // in. Runs in the reaction engine too: a tank chasing him decides only every ~3 s otherwise.
    class WorldBossTankPickupTrigger : public Trigger
    {
    public:
        WorldBossTankPickupTrigger(PlayerbotAI* ai) : Trigger(ai, "world boss tank pickup", 0) {}
        bool IsActive() override;
    };
    class WorldBossTankPickupAction : public MovementAction
    {
    public:
        WorldBossTankPickupAction(PlayerbotAI* ai) : MovementAction(ai, "world boss tank pickup") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        // 2026-11-28: was true. The walk-in is re-found every second while the tank runs, and
        // PlayerbotAI::UpdateAIReaction called StopMoving() on each find, cutting the leg. The
        // close step replaces the motion itself (MoveTo, or Clear + StopMoving + MovePoint).
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    // Aspect of the Wild (hunters) / Nature Resistance Totem (one shaman per party).
    class WorldBossNatureResistTrigger : public Trigger
    {
    public:
        WorldBossNatureResistTrigger(PlayerbotAI* ai) : Trigger(ai, "world boss nature resist", 2) {}
        bool IsActive() override;
    };
    class WorldBossNatureResistAction : public Action
    {
    public:
        WorldBossNatureResistAction(PlayerbotAI* ai) : Action(ai, "world boss nature resist") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };

    class DoomwalkerEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        DoomwalkerEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable doomwalker fight strategy", "+doomwalker") {}
        bool Execute(Event& event) override;
    };
    class DoomwalkerDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        DoomwalkerDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable doomwalker fight strategy", "-doomwalker") {}
        bool Execute(Event& event) override;
        bool isUsefulWhenStunned() override { return true; }
    };
    class KazzakEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        KazzakEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable kazzak fight strategy", "+kazzak") {}
        bool Execute(Event& event) override;
    };
    class KazzakDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        KazzakDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable kazzak fight strategy", "-kazzak") {}
        bool Execute(Event& event) override;
    };

    // Boss focus with the main-tank threat hold (Maiden pattern).
    // Does not interrupt casts/movement or hold CombatEngine on target-focus ticks.
    class WorldBossCoordinateAction : public AttackAction
    {
    public:
        WorldBossCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "world boss coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    // Support band / melee slots between casts.
    class WorldBossPositionAction : public MovementAction
    {
    public:
        WorldBossPositionAction(PlayerbotAI* ai) : MovementAction(ai, "world boss position") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    // Overrun dodge, Mark of Death run-out, Mark of Kazzak isolation.
    class WorldBossEscapeAction : public MovementAction
    {
    public:
        WorldBossEscapeAction(PlayerbotAI* ai) : MovementAction(ai, "world boss escape") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override;
        bool ShouldReactionInterruptCast() const override { return true; }
        bool ShouldReactionInterruptMovement() const override;
    };
    class KazzakDispelAction : public CastSpellAction
    {
    public:
        KazzakDispelAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_PRIEST ? "dispel magic" : "cleanse") { name = "kazzak dispel"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    protected:
        std::string GetReachActionName() override { return ""; }
    };
}
