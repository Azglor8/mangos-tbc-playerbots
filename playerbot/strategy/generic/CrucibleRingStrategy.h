#pragma once

#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/Multiplier.h"
#include "playerbot/strategy/Value.h"
#include "playerbot/strategy/actions/MovementActions.h"
#include "CrucibleRingPolicy.h"
#include <vector>

// The Crucible (Void Reaver's room, The Eye) outer ring (2026-11-27): out of combat, a
// following bot inside the room walks only on the outer ring (z 20.2, r >= 84) towards
// the master's angle, in legs of <= 12 deg, picking per angle the ring radius that keeps
// it outside the aggro radius (+2.5 yd) of every idle Crystalcore Mechanic / Sentinel /
// Devastator, Tempest-Smith and Void Reaver. Follow and loot runs are held while this
// rule owns the bot; it releases once the bot is on the ring next to an on-ring (or
// departed) master, or once no idle Crucible mob is left. Bots told to "stay" and bots
// in combat are not touched. Pure rules: CrucibleRingPolicy.h. Lives in the "dungeon"
// strategy's non-combat triggers; early-outs outside map 550.
namespace ai
{
    namespace CrucibleRing
    {
        struct RingState
        {
            uint32 lastScan = 0, legUntil = 0, noLegUntil = 0;
            std::vector<ObjectGuid> idle;   // idle Crucible mobs from the last scan
        };
        class RingStateValue : public ManualSetValue<RingState>
        {
        public:
            RingStateValue(PlayerbotAI* ai) : ManualSetValue<RingState>(ai, RingState(), "crucible ring state") {}
        };

        // The rule owns this bot's out-of-combat movement (follow / loot are held).
        bool Holding(PlayerbotAI* ai);
        // Holding and a leg is due (off the ring, away from the goal, or inside an aggro radius).
        bool NeedsLeg(PlayerbotAI* ai);
        bool Move(PlayerbotAI* ai);
    }

    class CrucibleRingTrigger : public Trigger
    {
    public:
        CrucibleRingTrigger(PlayerbotAI* ai) : Trigger(ai, "crucible outer ring", 1) {}
        bool IsActive() override;
    };

    class CrucibleRingAction : public MovementAction
    {
    public:
        CrucibleRingAction(PlayerbotAI* ai) : MovementAction(ai, "crucible outer ring") {}
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event&) override;
    };

    // While the ring rule owns the bot, follow and loot runs (which path across the room)
    // are held; everything else (attack orders, pulls, buffs, drink) is untouched.
    class CrucibleRingMultiplier : public Multiplier
    {
    public:
        CrucibleRingMultiplier(PlayerbotAI* ai) : Multiplier(ai, "crucible outer ring") {}
        float GetValue(Action* action) override;
    };
}
