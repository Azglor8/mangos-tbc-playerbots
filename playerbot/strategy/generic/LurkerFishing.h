#pragma once
#include "playerbot/strategy/Strategy.h"
#include "playerbot/strategy/Value.h"
#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/actions/MovementActions.h"

// "fishlurker" (2026-11-28): bot chat command in Serpentshrine Cavern. Near the
// Strange Pool, four bots of the raid (random among the best candidates) walk to
// separate platform spots facing the pool and fish until The Lurker Below comes up, then
// put their weapons back. "fishlurker stop" cancels. Rules: LurkerPolicy.h.
// Doc: Server_Commands/Lurker_Below_Raid_Strategy.md.
namespace ai
{
    struct LurkerFishPlan
    {
        bool armed = false;
        bool stop = false;             // "fishlurker stop": finish on the next tick
        bool hasSpot = false;
        float x = 0.0f, y = 0.0f, z = 0.0f;
        uint32 issued = 0;             // ms
        uint32 casts = 0;
        uint32 failures = 0;           // failed casts in a row
        uint32 lastSpotSearch = 0;
        ObjectGuid requester;
        ObjectGuid weapon;             // main hand to put back after fishing
        ObjectGuid offhand;            // shield / off-hand: the two-handed pole unequips it
        uint32 index = 0;              // 0 = lead fisher: the only one that speaks for the group
    };

    class LurkerFishPlanValue : public ManualSetValue<LurkerFishPlan>
    {
    public:
        LurkerFishPlanValue(PlayerbotAI* ai) : ManualSetValue<LurkerFishPlan>(ai, LurkerFishPlan(), "lurker fishing") {}
    };

    // Chat command "fishlurker" / "fishlurker stop" (every bot hears it; the first
    // one elects the fisher for the raid, the others see the election and do nothing).
    class FishLurkerCommandAction : public Action
    {
    public:
        FishLurkerCommandAction(PlayerbotAI* ai) : Action(ai, "fishlurker") {}
        bool Execute(Event& event) override;
        bool isPossible() override { return true; }
        bool isUseful() override { return true; }
    };

    // Fires every tick while the bot holds a fishing plan. A trigger, not a default
    // action: the engine pushes default actions at relevance - 200, so any buff or
    // drink trigger outranked them and the bot never cast (2026-11-28 live test).
    class LurkerFishTrigger : public Trigger
    {
    public:
        LurkerFishTrigger(PlayerbotAI* ai) : Trigger(ai, "lurker fishing", 1) {}
        bool IsActive() override;
    };

    // Added to the elected fisher (non-combat and combat engines).
    class LurkerFishingStrategy : public Strategy
    {
    public:
        LurkerFishingStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "lurker fishing"; }
    private:
        void InitNonCombatTriggers(std::list<TriggerNode*>&) override;
        void InitCombatTriggers(std::list<TriggerNode*>&) override;
        void InitNonCombatMultipliers(std::list<Multiplier*>&) override;
    };

    class LurkerFishAction : public MovementAction
    {
    public:
        LurkerFishAction(PlayerbotAI* ai) : MovementAction(ai, "lurker fish") {}
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool Execute(Event&) override;
    };
}
