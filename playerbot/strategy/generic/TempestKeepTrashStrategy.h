#pragma once

#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/Multiplier.h"
#include "playerbot/strategy/Value.h"
#include "playerbot/strategy/actions/MovementActions.h"
#include "TempestKeepTrashPolicy.h"

// Tempest Keep: The Eye trash (2026-11-22): ranged bots and healers keep out of the
// Phoenix-Hawk Hatchling Silence / Wing Buffet radius and the Tempest Falconer
// Knockback radius. Pure rules: TempestKeepTrashPolicy.h. No fight strategy to toggle:
// the trigger lives in the "dungeon" strategy and early-outs outside map 550.
namespace ai
{
    namespace TempestKeepTrash
    {
        struct SpacingState
        {
            // Before 2026-12-01: uint32 lastMove = 0, legUntil = 0, noSpotUntil = 0, lastWallMove = 0, holdExplosionUntil = 0;
            uint32 lastMove = 0, legUntil = 0, noSpotUntil = 0, lastWallMove = 0, holdExplosionUntil = 0,
                holdSpinUntil = 0;   // near a Whirlwind / Arcane Flurry: movement actions wait
            float x = 0.0f, y = 0.0f, z = 0.0f;
            ObjectGuid hatchlingPickup;
            uint32 hatchlingAttemptAt = 0;
            bool hatchlingPending = false, hatchlingUsedTaunt = false;
        };
        class SpacingStateValue : public ManualSetValue<SpacingState>
        {
        public:
            SpacingStateValue(PlayerbotAI* ai) : ManualSetValue<SpacingState>(ai, SpacingState(), "tempest keep trash state") {}
        };

        // Worst clearance (yd, negative = inside a radius) of a point from the counted
        // hatchlings / falconers / tempest-smiths; +1000 when none are near.
        float Clearance(PlayerbotAI* ai, float x, float y, float z);
        bool NeedsMove(PlayerbotAI* ai);
        bool HoldRoutineRange(PlayerbotAI* ai, Unit* target);
        // A spacing leg is running (other actions wait so a cast does not stop it).
        bool LegActive(PlayerbotAI* ai);
        // An instant, non-channelled spell action: castable without ending a running leg.
        bool IsMobileCast(PlayerbotAI* ai, Action* action);
        bool Move(PlayerbotAI* ai);

        // Priest Mind Control on Tempest-Smith (20042) while nearby Crystalcore Golems
        // (20040 / 20041) are alive in combat.
        bool IsSmithClaimedForMindControl(PlayerbotAI* ai, Unit const* unit);
        bool IsMindControlPriest(PlayerbotAI* ai);
        bool IsChannelingMindControl(PlayerbotAI* ai);
        bool NeedsMindControl(PlayerbotAI* ai);

        // Stun / CC interruption for Tempest-Smith channeling Power Up (37112).
        bool NeedsPowerUpStop(PlayerbotAI* ai);

        // Tank outer-wall dragging when tanking Tempest-Smiths or Crystalcore Golems.
        bool NeedsTankWallMove(PlayerbotAI* ai);
        bool MoveTankToWall(PlayerbotAI* ai);

        // Swarm caster adds (Apprentice Star Scryer / Novice Astromancer) and
        // Tempest Keep trash kill-order priority (Star/Nether Scryer & swarm casters first).
        bool IsSwarmCasterThreatExempt(PlayerbotAI* ai, Unit* target);
        bool IsPhoenixHawkThreatExempt(PlayerbotAI* ai, Unit* target);
        Unit* SelectTrashPriorityTarget(PlayerbotAI* ai, bool aoe);
    }

    class TempestKeepTrashSpacingTrigger : public Trigger
    {
    public:
        TempestKeepTrashSpacingTrigger(PlayerbotAI* ai) : Trigger(ai, "tempest keep trash spacing", 1) {}
        bool IsActive() override;
    };

    class TempestKeepTrashSpacingAction : public MovementAction
    {
    public:
        TempestKeepTrashSpacingAction(PlayerbotAI* ai) : MovementAction(ai, "tempest keep trash spacing") {}
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };

    class TempestKeepMindControlTrigger : public Trigger
    {
    public:
        TempestKeepMindControlTrigger(PlayerbotAI* ai) : Trigger(ai, "tempest keep mind control", 1) {}
        bool IsActive() override;
    };

    class TempestKeepMindControlAction : public MovementAction
    {
    public:
        TempestKeepMindControlAction(PlayerbotAI* ai) : MovementAction(ai, "tempest keep mind control") {}
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };

    class TempestKeepPowerUpStopTrigger : public Trigger
    {
    public:
        TempestKeepPowerUpStopTrigger(PlayerbotAI* ai) : Trigger(ai, "tempest keep power up stop", 1) {}
        bool IsActive() override;
    };

    class TempestKeepPowerUpStopAction : public MovementAction
    {
    public:
        TempestKeepPowerUpStopAction(PlayerbotAI* ai) : MovementAction(ai, "tempest keep power up stop") {}
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };

    class TempestKeepHatchlingPickupTrigger : public Trigger
    {
    public:
        TempestKeepHatchlingPickupTrigger(PlayerbotAI* ai) : Trigger(ai, "tempest keep hatchling pickup", 1) {}
        bool IsActive() override;
    };

    class TempestKeepHatchlingPickupAction : public Action
    {
    public:
        TempestKeepHatchlingPickupAction(PlayerbotAI* ai) : Action(ai, "tempest keep hatchling pickup") {}
        bool Execute(Event&) override;
    };

    class TempestKeepTankWallTrigger : public Trigger
    {
    public:
        TempestKeepTankWallTrigger(PlayerbotAI* ai) : Trigger(ai, "tempest keep tank wall", 1) {}
        bool IsActive() override;
    };

    class TempestKeepTankWallAction : public MovementAction
    {
    public:
        TempestKeepTankWallAction(PlayerbotAI* ai) : MovementAction(ai, "tempest keep tank wall") {}
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };

    // While a short leg runs, everything else waits (Hellfire Warder rain pattern).
    class TempestKeepTrashLegMultiplier : public Multiplier
    {
    public:
        TempestKeepTrashLegMultiplier(PlayerbotAI* ai) : Multiplier(ai, "tempest keep trash leg") {}
        float GetValue(Action* action) override;
    };
}
