#pragma once

#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"

namespace ai
{
    class HellfireWarderRainTrigger : public Trigger
    {
    public:
        HellfireWarderRainTrigger(PlayerbotAI* ai) : Trigger(ai, "hellfire warder rain escape", 1) {}
        bool IsActive() override;
    };
    class HellfireWarderRainAction : public MovementAction
    {
    public:
        HellfireWarderRainAction(PlayerbotAI* ai) : MovementAction(ai, "hellfire warder rain escape") {}
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptMovement() const override;
    };
    // Magtheridon's Lair trash: Hellfire Warder Shadow Bolt Volley interrupts.
    // No fight strategy to toggle; the helpers early-out outside map 544.
    class HellfireWarderInterruptTrigger : public Trigger
    {
    public:
        HellfireWarderInterruptTrigger(PlayerbotAI* ai) : Trigger(ai, "hellfire warder interrupt", 1) {}
        bool IsActive() override;
    };
    class HellfireWarderFocusTrigger : public Trigger
    {
    public:
        HellfireWarderFocusTrigger(PlayerbotAI* ai) : Trigger(ai, "hellfire warder focus", 1) {}
        bool IsActive() override;
    };

    class HellfireWarderStageTrigger : public Trigger
    {
    public:
        HellfireWarderStageTrigger(PlayerbotAI* ai) : Trigger(ai, "hellfire warder stage", 2) {}
        bool IsActive() override;
    };

    // Casts this bot's interrupt on the Warder whose Volley it was chosen for.
    class HellfireWarderInterruptAction : public CastSpellAction
    {
    public:
        HellfireWarderInterruptAction(PlayerbotAI* ai);
        Unit* GetTarget() override;
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event& event) override;
        // The Felhunter casts Spell Lock: its warlock keeps its own cast (Banish/Fear).
        bool ShouldReactionInterruptCast() const override;
        NextAction** getPrerequisites() override { return nullptr; }
    };
    // Walks a ranged interrupter (and healer-shaman backups, overriding their
    // long heal distance) inside its spell's range of the Warder it owns.
    class HellfireWarderStageAction : public MovementAction
    {
    public:
        HellfireWarderStageAction(PlayerbotAI* ai) : MovementAction(ai, "hellfire warder stage") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool ShouldReactionInterruptCast() const override { return false; }
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    // Keeps melee interrupters (warrior, rogue) on the Warder they own.
    class HellfireWarderFocusAction : public AttackAction
    {
    public:
        HellfireWarderFocusAction(PlayerbotAI* ai) : AttackAction(ai, "hellfire warder focus") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
}
