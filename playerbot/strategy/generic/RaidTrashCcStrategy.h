#pragma once
#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/Multiplier.h"
#include "playerbot/strategy/actions/MovementActions.h"
#include "playerbot/strategy/actions/AttackAction.h"

namespace ai
{
    // Combat trigger (DungeonStrategy): refreshes the shared SSC/TK raid trash CC
    // pool and fires when this bot needs to apply or refresh its assigned CC target.
    class RaidTrashCcTrigger : public Trigger
    {
    public:
        RaidTrashCcTrigger(PlayerbotAI* ai) : Trigger(ai, "raid trash cc", 1) {}
        bool IsActive() override;
    };

    // Non-combat / dead trigger (DungeonStrategy): guarantees temporary "-aoe"
    // suppression is restored to "+aoe" once combat ends, on wipe, or on zone change.
    class RaidTrashCcRestoreTrigger : public Trigger
    {
    public:
        RaidTrashCcRestoreTrigger(PlayerbotAI* ai) : Trigger(ai, "raid trash cc restore", 1) {}
        bool IsActive() override;
    };

    // Moves into range/LoS (or melee for Freezing Trap) and casts the bot's
    // assigned raid trash CC spell.
    class RaidTrashCcAction : public MovementAction
    {
    public:
        RaidTrashCcAction(PlayerbotAI* ai) : MovementAction(ai, "raid trash cc") {}
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event& event) override;
    };

    class RaidTrashCcRestoreAction : public Action
    {
    public:
        RaidTrashCcRestoreAction(PlayerbotAI* ai) : Action(ai, "raid trash cc restore") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
    };

    // 2026-12-03: tank bots, any dungeon or raid. Fires while a cleanup target exists
    // that this tank is not yet attacking or that does not carry the Skull.
    class RaidTrashCcCleanupTrigger : public Trigger
    {
    public:
        RaidTrashCcCleanupTrigger(PlayerbotAI* ai) : Trigger(ai, "raid trash cc cleanup", 1) {}
        bool IsActive() override;
    };

    // Marks the cleanup target with Skull and attacks it.
    class RaidTrashCcCleanupAction : public AttackAction
    {
    public:
        RaidTrashCcCleanupAction(PlayerbotAI* ai) : AttackAction(ai, "raid trash cc cleanup") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
    };

    // Combat multiplier (DungeonStrategy): while the shared raid trash CC pool is
    // active, suppresses all CC-breaking AoE/cleave/chain actions across the raid,
    // blocks offensive actions aimed at pool CC mobs, and prioritizes an assigned
    // controller's CC cast when its target needs immediate control.
    class RaidTrashCcControlMultiplier : public Multiplier
    {
    public:
        RaidTrashCcControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "raid trash cc control") {}
        float GetValue(Action* action) override;
    private:
        void RefreshCache();
        uint32 stamp = 0;
        bool active = false;
        bool needControlNow = false;
    };
}
