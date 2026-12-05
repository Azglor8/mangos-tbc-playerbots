#pragma once

#include "playerbot/strategy/Strategy.h"
#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/ChangeStrategyAction.h"
#include "playerbot/strategy/actions/MovementActions.h"
#include "TempestKeepHelpers.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"

namespace ai
{
    // Tempest Keep: The Eye. "alar" (Al'ar 19514: platform tanks, Flame Quills
    // refuge, Rebirth ring, phase 2 Flame Patch / Melt Armor / Dive Bomb),
    // "void reaver" (Void Reaver 19516: ranged rings, Arcane Orb dodge, Knock Away
    // threat margin) and "solarian" (High Astromancer Solarian 18805: Wrath run-out,
    // split-phase agents and priests, void-form fear). See
    // Server_Commands/Alar_Raid_Strategy.md, Void_Reaver_Raid_Strategy.md and
    // High_Astromancer_Solarian_Raid_Strategy.md. "kaelthas" (Kael'thas Sunstrider 19622:
    // advisor / weapon / council kill orders and tanks, Capernian and Thaladred spacing,
    // Flame Strike / Phoenix / Nether Vapor avoidance, kicks, west arc; see
    // Kaelthas_Sunstrider_Raid_Strategy.md).
    class TempestKeepFightStrategy : public Strategy
    {
    public:
        TempestKeepFightStrategy(PlayerbotAI* ai, TempestKeep::Boss kind) : Strategy(ai), kind(kind) {}
        std::string getName() override { return TempestKeep::BossName(kind); }
    private:
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitReactionTriggers(std::list<TriggerNode*>&) override;
        void InitDeadTriggers(std::list<TriggerNode*>&) override;
        void InitCombatMultipliers(std::list<Multiplier*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
        void InitReactionMultipliers(std::list<Multiplier*>&) override;
        TempestKeep::Boss const kind;
    };

    class TempestKeepTrigger : public Trigger
    {
    public:
        // 2026-12-01: CapernianTank (warlock Searing Pain), Weapons (legendary loot / wear),
        // RestoreWeapons (put the stored set back once the encounter is over).
        // 2026-12-01 (later): WeaponUse (Staff Mental Protection Field, Bulwark Arcane Barrier).
        // Before: enum Kind { Start, End, Coordinate, Escape, Interrupt, HealTriage, MissileRescue, CapernianTank, Weapons, RestoreWeapons, WeaponUse };
        enum Kind { Start, End, Coordinate, Escape, Interrupt, HealTriage, MissileRescue, CapernianTank, Weapons, RestoreWeapons, WeaponUse, WeaponCombat };
        TempestKeepTrigger(PlayerbotAI* ai, TempestKeep::Boss boss, Kind kind, char const* name)
            : Trigger(ai, name, kind == Start || kind == End ? 1 : 0), boss(boss), kind(kind) {}
        bool IsActive() override;
    private:
        TempestKeep::Boss const boss;
        Kind const kind;
    };

    class TempestKeepChangeAction : public ChangeAllStrategyAction
    {
    public:
        TempestKeepChangeAction(PlayerbotAI* ai, TempestKeep::Boss boss, bool enable, char const* name, char const* strategies)
            : ChangeAllStrategyAction(ai, name, strategies), boss(boss), enable(enable) {}
        bool Execute(Event& event) override;
    private:
        TempestKeep::Boss const boss;
        bool const enable;
    };

    // Target ownership: taunts, kill assignments, boss damage only once the tank holds.
    class TempestKeepCoordinateAction : public AttackAction
    {
    public:
        TempestKeepCoordinateAction(PlayerbotAI* ai, TempestKeep::Boss boss, char const* name) : AttackAction(ai, name), boss(boss) {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    private:
        TempestKeep::Boss const boss;
    };

    // Non-Fire filler is eligible only when the active Al'ar is the assigned target.
    class AlarCasterFillerAction : public CastSpellAction
    {
    public:
        AlarCasterFillerAction(PlayerbotAI* ai, char const* spell, uint8 casterClass)
            : CastSpellAction(ai, spell), casterClass(casterClass) {}
        bool isUseful() override;
    private:
        uint8 const casterClass;
    };

    // Out of a hazard (urgent) or to the role's spot.
    class TempestKeepMoveAction : public MovementAction
    {
    public:
        TempestKeepMoveAction(PlayerbotAI* ai, TempestKeep::Boss boss, bool urgent, char const* name)
            : MovementAction(ai, name), boss(boss), urgent(urgent) {}
        bool isUseful() override;
        bool Execute(Event&) override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    private:
        TempestKeep::Boss const boss;
        bool const urgent;
    };

    // Kicks (Solarium Priest Great Heal, Kael / Capernian Fireball, Pyroblast) and Fear Ward.
    class TempestKeepInterruptAction : public Action
    {
    public:
        TempestKeepInterruptAction(PlayerbotAI* ai, TempestKeep::Boss boss, char const* name) : Action(ai, name), boss(boss) {}
        bool Execute(Event&) override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
    private:
        TempestKeep::Boss const boss;
    };

    // Kael'thas (2026-12-01): Capernian's warlock casts Searing Pain ("kaelthas capernian tank"),
    // bots loot and wear their legendary weapon ("kaelthas weapons") and put their stored
    // set back after the encounter ("kaelthas restore weapons").
    class KaelthasDutyAction : public Action
    {
    public:
        // Before: enum Duty { CapernianTank, Weapons, RestoreWeapons, WeaponUse };
        enum Duty { CapernianTank, Weapons, RestoreWeapons, WeaponUse, WeaponCombat };
        KaelthasDutyAction(PlayerbotAI* ai, Duty duty, char const* name) : Action(ai, name), duty(duty) {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    private:
        Duty const duty;
    };

    class SolarianMissileRescueAction : public Action
    {
    public:
        SolarianMissileRescueAction(PlayerbotAI* ai) : Action(ai, "solarian missile rescue") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };

    // Al'ar pre-pull staging (2026-11-22): "positions" walks each bot to its phase 1
    // platform 0 spot and holds it there; "pull" sends the elected puller at him.
    class AlarPrepullStrategy : public Strategy
    {
    public:
        AlarPrepullStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "alar prepull"; }
    private:
        NextAction** GetDefaultNonCombatActions() override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
    };
    class AlarPrepullPositionAction : public MovementAction
    {
    public:
        AlarPrepullPositionAction(PlayerbotAI* ai) : MovementAction(ai, "alar prepull position") {}
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool Execute(Event&) override;
    };
    class AlarPrepullAttackAction : public AttackAction
    {
    public:
        AlarPrepullAttackAction(PlayerbotAI* ai) : AttackAction(ai, "alar prepull attack") {}
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool Execute(Event& event) override;
    };
}
