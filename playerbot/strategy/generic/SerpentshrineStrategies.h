#pragma once

#include "playerbot/strategy/Strategy.h"
#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/ChangeStrategyAction.h"
#include "playerbot/strategy/actions/MovementActions.h"

namespace ai
{
    // Hydross the Unstable (21216, Serpentshrine Cavern): resistance tanks trade
    // him over the Cleansing Field line at 100% marks, threat-reset pickup,
    // DPS hold and spawn focus, Water Tomb spread. Server_Commands/Hydross_Raid_Strategy.md.
    class HydrossFightStrategy : public Strategy
    {
    public:
        HydrossFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "hydross"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
    };

    class HydrossStartFightTrigger : public Trigger
    {
    public:
        HydrossStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start hydross fight", 1) {}
        bool IsActive() override;
    };
    class HydrossEndFightTrigger : public Trigger
    {
    public:
        HydrossEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end hydross fight", 1) {}
        bool IsActive() override;
    };
    class HydrossCoordinateTrigger : public Trigger
    {
    public:
        HydrossCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "hydross coordinate", 1) {}
        bool IsActive() override;
    };
    class HydrossTankTrigger : public Trigger
    {
    public:
        HydrossTankTrigger(PlayerbotAI* ai) : Trigger(ai, "hydross tank", 0) {}
        bool IsActive() override;
    };
    class HydrossPickupTrigger : public Trigger
    {
    public:
        HydrossPickupTrigger(PlayerbotAI* ai) : Trigger(ai, "hydross pickup", 0) {}
        bool IsActive() override;
    };
    class HydrossPositionTrigger : public Trigger
    {
    public:
        HydrossPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "hydross position", 1) {}
        bool IsActive() override;
    };

    class HydrossPullTrigger : public Trigger
    {
    public:
        HydrossPullTrigger(PlayerbotAI* ai) : Trigger(ai, "hydross pull", 1) {}
        bool IsActive() override;
    };

    class HydrossEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        HydrossEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable hydross fight strategy", "+hydross") {}
        bool Execute(Event& event) override;
    };
    class HydrossDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        HydrossDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable hydross fight strategy", "-hydross") {}
        bool Execute(Event& event) override;
    };

    // Target ownership: spawns first, boss when allowed, otherwise stop damage.
    class HydrossCoordinateAction : public AttackAction
    {
    public:
        HydrossCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "hydross coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    // Elected tanks: hold anchor, drag over the line, wait at the next anchor.
    class HydrossTankAction : public MovementAction
    {
    public:
        HydrossTankAction(PlayerbotAI* ai) : MovementAction(ai, "hydross tank") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    // Tank of the current form: taunt him (or a loose spawn) / close in.
    class HydrossPickupAction : public MovementAction
    {
    public:
        HydrossPickupAction(PlayerbotAI* ai) : MovementAction(ai, "hydross pickup") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        // 2026-11-28: was true. The walk-in is re-found every second while the tank runs, and
        // PlayerbotAI::UpdateAIReaction called StopMoving() on each find, cutting the leg. The
        // close step replaces the motion itself (MoveTo, or Clear + StopMoving + MovePoint).
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    // "pull": the frost tank runs in and starts swinging.
    class HydrossPullAction : public MovementAction
    {
    public:
        HydrossPullAction(PlayerbotAI* ai) : MovementAction(ai, "hydross pull") {}
        bool Execute(Event& event) override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    // Water Tomb spacing while he is Clean.
    class HydrossPositionAction : public MovementAction
    {
    public:
        HydrossPositionAction(PlayerbotAI* ai) : MovementAction(ai, "hydross position") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };

    // The Lurker Below (21217, Serpentshrine Cavern): Spout dodge in deep water,
    // Geyser spread, submerge add focus and the boss tank's return before the emerge.
    // Server_Commands/Lurker_Below_Raid_Strategy.md.
    class LurkerFightStrategy : public Strategy
    {
    public:
        LurkerFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "lurker"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
    };

    class LurkerStartFightTrigger : public Trigger
    {
    public:
        LurkerStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start lurker fight", 1) {}
        bool IsActive() override;
    };
    class LurkerEndFightTrigger : public Trigger
    {
    public:
        LurkerEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end lurker fight", 1) {}
        bool IsActive() override;
    };
    class LurkerCoordinateTrigger : public Trigger
    {
    public:
        LurkerCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "lurker coordinate", 1) {}
        bool IsActive() override;
    };
    class LurkerWaterTrigger : public Trigger
    {
    public:
        LurkerWaterTrigger(PlayerbotAI* ai) : Trigger(ai, "lurker water", 0) {}
        bool IsActive() override;
    };
    class LurkerTankTrigger : public Trigger
    {
    public:
        LurkerTankTrigger(PlayerbotAI* ai) : Trigger(ai, "lurker tank", 1) {}
        bool IsActive() override;
    };
    class LurkerRingTrigger : public Trigger
    {
    public:
        LurkerRingTrigger(PlayerbotAI* ai) : Trigger(ai, "lurker ring", 0) {}
        bool IsActive() override;
    };
    class LurkerAddTrigger : public Trigger
    {
    public:
        LurkerAddTrigger(PlayerbotAI* ai) : Trigger(ai, "lurker add", 1) {}
        bool IsActive() override;
    };
    class LurkerPositionTrigger : public Trigger
    {
    public:
        LurkerPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "lurker position", 1) {}
        bool IsActive() override;
    };

    class LurkerEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        LurkerEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable lurker fight strategy", "+lurker") {}
        bool Execute(Event& event) override;
    };
    class LurkerDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        LurkerDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable lurker fight strategy", "-lurker") {}
        bool Execute(Event& event) override;
    };
    class LurkerCoordinateAction : public AttackAction
    {
    public:
        LurkerCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "lurker coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    // Into deep water ahead of the Spout beam, back out once it passed.
    class LurkerWaterAction : public MovementAction
    {
    public:
        LurkerWaterAction(PlayerbotAI* ai) : MovementAction(ai, "lurker water") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return true; }
        // 2026-11-28 fifth pass: true made PlayerbotAI::UpdateAIReaction call StopMoving() right
        // after this reaction issued its own MovePoint (legs crawled ~1.6 yd/s). It clears and
        // stops the old motion itself before moving.
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    class LurkerTankAction : public MovementAction
    {
    public:
        LurkerTankAction(PlayerbotAI* ai) : MovementAction(ai, "lurker tank") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
    };
    class LurkerPositionAction : public MovementAction
    {
    public:
        LurkerPositionAction(PlayerbotAI* ai) : MovementAction(ai, "lurker position") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    // Spout (2026-11-28): run the inner ring ahead of the beam, like the player's laps.
    class LurkerRingAction : public MovementAction
    {
    public:
        LurkerRingAction(PlayerbotAI* ai) : MovementAction(ai, "lurker ring") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return true; }
        // 2026-11-28 fifth pass: true made PlayerbotAI::UpdateAIReaction call StopMoving() right
        // after this reaction issued its own MovePoint (legs crawled ~1.6 yd/s). It clears and
        // stops the old motion itself before moving.
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    // Submerge (2026-11-28): tank to its planned Guardian pickup, healers between
    // two pickups, ranged to the outer edge in range of the Ambusher being killed.
    class LurkerAddAction : public MovementAction
    {
    public:
        LurkerAddAction(PlayerbotAI* ai) : MovementAction(ai, "lurker add") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };

    class MorogrimFightStrategy : public Strategy
    {
    public:
        MorogrimFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "morogrim"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
    };

    class MorogrimFightTrigger : public Trigger
    {
    public:
        MorogrimFightTrigger(PlayerbotAI* ai, bool start)
            : Trigger(ai, start ? "start morogrim fight" : "end morogrim fight", 1), start(start) {}
        bool IsActive() override;
    private:
        bool const start;
    };

    class MorogrimChangeStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MorogrimChangeStrategyAction(PlayerbotAI* ai, bool enable)
            : ChangeAllStrategyAction(ai, enable ? "enable morogrim fight strategy" : "disable morogrim fight strategy",
                  enable ? "+morogrim" : "-morogrim"), enable(enable) {}
        bool Execute(Event& event) override;
    private:
        bool const enable;
    };

    class MorogrimCoordinateAction : public AttackAction
    {
    public:
        MorogrimCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "morogrim coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class MorogrimPositionAction : public MovementAction
    {
    public:
        MorogrimPositionAction(PlayerbotAI* ai, bool emergency)
            : MovementAction(ai, emergency ? "morogrim escape" : "morogrim position"), emergency(emergency) {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override { return emergency; }
        // 2026-11-28: was `emergency`. The globule escape is re-found every 0.9 s while the bot
        // runs, and PlayerbotAI::UpdateAIReaction called StopMoving() on each find, cutting the
        // escape path. Execute clears and stops the old motion itself before MovePath.
        bool ShouldReactionInterruptMovement() const override { return false; }
    private:
        bool const emergency;
    };

    class MorogrimEscapeTrigger : public Trigger
    {
    public:
        MorogrimEscapeTrigger(PlayerbotAI* ai) : Trigger(ai, "morogrim escape", 0) {}
        bool IsActive() override;
    };

    class MorogrimPackTrigger : public Trigger
    {
    public:
        MorogrimPackTrigger(PlayerbotAI* ai, bool tank)
            : Trigger(ai, tank ? "morogrim tank pack" : "morogrim damage pack", 1), tank(tank) {}
        bool IsActive() override;
    private:
        bool const tank;
    };

    class MorogrimBurnTrigger : public Trigger
    {
    public:
        MorogrimBurnTrigger(PlayerbotAI* ai) : Trigger(ai, "morogrim burn", 1) {}
        bool IsActive() override;
    };

    // 2026-11-30: shaman Magma Totem / hunter Explosive Trap on a held murloc pack, once per wave.
    class MorogrimPackDropTrigger : public Trigger
    {
    public:
        MorogrimPackDropTrigger(PlayerbotAI* ai) : Trigger(ai, "morogrim pack drop", 1) {}
        bool IsActive() override;
    };

    class MorogrimPackDropAction : public MovementAction
    {
    public:
        MorogrimPackDropAction(PlayerbotAI* ai) : MovementAction(ai, "morogrim pack drop") {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
    };

    class MorogrimSeedAction : public CastSpellAction
    {
    public:
        MorogrimSeedAction(PlayerbotAI* ai) : CastSpellAction(ai, "seed of corruption") { name = "morogrim seed"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        bool Execute(Event& event) override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
        NextAction** getPrerequisites() override { return nullptr; }
    };

    // 2026-11-30: Morogrim pre-pull staging ("positions" walks every bot to its layout spot and
    // holds it; "pull" sends a hunter with Misdirection, else the boss tank, at him).
    class MorogrimPrepullStrategy : public Strategy
    {
    public:
        MorogrimPrepullStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "morogrim prepull"; }
    private:
        NextAction** GetDefaultNonCombatActions() override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
    };
    class MorogrimPrepullPositionAction : public MovementAction
    {
    public:
        MorogrimPrepullPositionAction(PlayerbotAI* ai) : MovementAction(ai, "morogrim prepull position") {}
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool Execute(Event&) override;
    };
    class MorogrimPrepullAttackAction : public AttackAction
    {
    public:
        MorogrimPrepullAttackAction(PlayerbotAI* ai) : AttackAction(ai, "morogrim prepull attack") {}
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool Execute(Event& event) override;
    };

    class KarathressFightStrategy : public Strategy
    {
    public:
        KarathressFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "karathress"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
    };

    class KarathressTrigger : public Trigger
    {
    public:
        enum Kind { Start, End, Coordinate, Interrupt, Escape };
        KarathressTrigger(PlayerbotAI* ai, Kind kind, char const* name) : Trigger(ai, name, 0), kind(kind) {}
        bool IsActive() override;
    private:
        Kind const kind;
    };

    class KarathressChangeAction : public ChangeAllStrategyAction
    {
    public:
        KarathressChangeAction(PlayerbotAI* ai, bool enabled)
            : ChangeAllStrategyAction(ai, enabled ? "enable karathress fight strategy" : "disable karathress fight strategy",
                enabled ? "+karathress" : "-karathress"), enabled(enabled) {}
        bool Execute(Event& event) override;
    private:
        bool const enabled;
    };

    class KarathressCoordinateAction : public AttackAction
    {
    public:
        KarathressCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "karathress coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class KarathressMoveAction : public MovementAction
    {
    public:
        KarathressMoveAction(PlayerbotAI* ai, bool urgent)
            : MovementAction(ai, urgent ? "karathress escape" : "karathress position"), urgent(urgent) {}
        bool isUseful() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    private:
        bool const urgent;
    };

    class CaribdisInterruptAction : public Action
    {
    public:
        CaribdisInterruptAction(PlayerbotAI* ai) : Action(ai, "karathress interrupt") {}
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override { return false; }
    };

    // Lady Vashj (21212, Serpentshrine Cavern): phase 1 / 3 spread, Static Charge,
    // Toxic Spores and Coilfang Strider avoidance, phase 2 kill assignments and the
    // Tainted Core relay to the Shield Generators. Server_Commands/Lady_Vashj_Raid_Strategy.md.
    class VashjFightStrategy : public Strategy
    {
    public:
        VashjFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "vashj"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
    };

    class VashjTrigger : public Trigger
    {
    public:
        enum Kind { Start, End, Coordinate, Core, Escape, Slow, Burn };
        VashjTrigger(PlayerbotAI* ai, Kind kind, char const* name) : Trigger(ai, name, 0), kind(kind) {}
        bool IsActive() override;
    private:
        Kind const kind;
    };

    class VashjChangeAction : public ChangeAllStrategyAction
    {
    public:
        VashjChangeAction(PlayerbotAI* ai, bool enabled)
            : ChangeAllStrategyAction(ai, enabled ? "enable vashj fight strategy" : "disable vashj fight strategy",
                enabled ? "+vashj" : "-vashj"), enabled(enabled) {}
        bool Execute(Event& event) override;
    private:
        bool const enabled;
    };

    // Target ownership: kill assignments by role, boss only once the main tank holds her.
    class VashjCoordinateAction : public AttackAction
    {
    public:
        VashjCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "vashj coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    // Out of Static Charge / Toxic Spores / a Strider's Panic, or to the role's standing spot.
    class VashjMoveAction : public MovementAction
    {
    public:
        VashjMoveAction(PlayerbotAI* ai, bool urgent)
            : MovementAction(ai, urgent ? "vashj escape" : "vashj position"), urgent(urgent) {}
        bool isUseful() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    private:
        bool const urgent;
    };

    // Tainted Core relay: walk to the relay spot, loot the core, throw it on, open the generator.
    class VashjCoreAction : public MovementAction
    {
    public:
        VashjCoreAction(PlayerbotAI* ai) : MovementAction(ai, "vashj core") {}
        bool isUseful() override;
        bool Execute(Event&) override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
}

namespace ai
{
    class LeotherasFightStrategy : public Strategy
    {
    public:
        explicit LeotherasFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "leotheras"; }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
    };

    // 2026-12-03 (tenth pass): `co +leo pet recall` keeps this bot's pet on its owner for the whole Leotheras
    // fight (no triggers; Serpentshrine::LeotherasPetAllowed reads it). Without it pets are recalled only around
    // Whirlwind, in Demon form and below half health.
    class LeotherasPetRecallStrategy : public Strategy
    {
    public:
        explicit LeotherasPetRecallStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "leo pet recall"; }
    };

    class LeotherasTrigger : public Trigger
    {
    public:
        enum Kind { Start, End, Coordinate, Escape };
        LeotherasTrigger(PlayerbotAI* ai, Kind kind, char const* name)
            : Trigger(ai, name, kind == Start || kind == End ? 1 : 0), kind(kind) {}
        bool IsActive() override;
    private:
        Kind kind;
    };

    class LeotherasChangeAction : public ChangeAllStrategyAction
    {
    public:
        LeotherasChangeAction(PlayerbotAI* ai, bool enable) : ChangeAllStrategyAction(ai,
            enable ? "enable leotheras fight strategy" : "disable leotheras fight strategy",
            enable ? "+leotheras" : "-leotheras"), enable(enable) {}
        bool Execute(Event& event) override;
    private:
        bool enable;
    };

    class LeotherasCoordinateAction : public AttackAction
    {
    public:
        explicit LeotherasCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "leotheras coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class LeotherasMoveAction : public MovementAction
    {
    public:
        LeotherasMoveAction(PlayerbotAI* ai, bool urgent)
            : MovementAction(ai, urgent ? "leotheras escape" : "leotheras position"), urgent(urgent) {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    private:
        bool urgent;
    };

    class LeotherasCastAction : public Action
    {
    public:
        explicit LeotherasCastAction(PlayerbotAI* ai) : Action(ai, "leotheras cast") {}
        bool Execute(Event&) override;
        bool isUseful() override;
    };

    // Underbog Colossus (21251) & Rancid Mushroom (22250) Serpentshrine Cavern trash:
    // Acid Geyser / Acid Spray frontal cone avoidance, Spore Quake ranged/healer spacing,
    // post-death Toxic Pool (38718), and Rancid Mushroom (22250) / Spore Cloud (38652)
    // escape in both combat and non-combat.
    class UnderbogColossusAoeTrigger : public Trigger
    {
    public:
        UnderbogColossusAoeTrigger(PlayerbotAI* ai) : Trigger(ai, "underbog colossus aoe escape", 1) {}
        bool IsActive() override;
    };

    class UnderbogColossusAoeAction : public MovementAction
    {
    public:
        UnderbogColossusAoeAction(PlayerbotAI* ai) : MovementAction(ai, "underbog colossus aoe escape") {}
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptMovement() const override;
    };
}
