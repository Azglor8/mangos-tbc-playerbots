#pragma once
#include "playerbot/strategy/Strategy.h"
#include "playerbot/strategy/Trigger.h"
#include <functional>

struct SpellEntry;

namespace ai
{
    bool IsOfftankEligible(PlayerbotAI* ai);
    bool IsOfftank(PlayerbotAI* ai);
    bool IsOfftank2(PlayerbotAI* ai);
    bool IsMaintank(PlayerbotAI* ai);
    bool IsOfftankOverridden(PlayerbotAI* ai);
    bool IsOfftankGeneralCombat(PlayerbotAI* ai);
    bool IsOfftankSupportVictim(PlayerbotAI* ai, Unit* target);
    bool OfftankAllowsControlSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool IsOfftankSkullTarget(PlayerbotAI* ai, Unit* target);

    // AiPlayerbot.TankPullLogic (2026-10-16): a real player's attack/pull command
    // splits tank-specialisation bots across the commanded pack. Only the
    // .maintank takes the skull; other tanks take random free, non-CC-marked
    // mobs within AiPlayerbot.TankPullLogicRadius of the commanded mob.
    bool IsTankPullLogicActive(PlayerbotAI* ai);
    // Returns the unit this tank should attack/pull for a command on `anchor`
    // (may be `anchor` itself), or nullptr when no free target exists.
    // `usable` is the caller's own validation (range, pullability, etc.).
    Unit* SelectTankPullLogicTarget(PlayerbotAI* ai, Unit* anchor, std::function<bool(Unit*)> const& usable,
        char const* command);

    class OfftankStrategy : public Strategy
    {
    public:
        OfftankStrategy(PlayerbotAI* ai, std::string role = "offtank") : Strategy(ai), role(role) {}
        std::string getName() override { return role; }
        // This augments an existing tank specialization; it cannot confer the tank role.
        int GetType() override { return STRATEGY_TYPE_GENERIC; }
    private:
        std::string role;
        void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*>& multipliers) override;
    };

    class MaintankStrategy : public Strategy
    {
    public:
        MaintankStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "maintank"; }
    };

    // An encounter can explicitly suspend the generic offtank policy in combat.
    class OfftankOverrideStrategy : public Strategy
    {
    public:
        OfftankOverrideStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "offtank override"; }
    };

    class OfftankAssistTrigger : public Trigger
    {
    public:
        OfftankAssistTrigger(PlayerbotAI* ai) : Trigger(ai, "offtank assist", 1) {}
        bool IsActive() override;
    };

    class OfftankRescueControlTrigger : public Trigger
    {
    public:
        OfftankRescueControlTrigger(PlayerbotAI* ai) : Trigger(ai, "offtank rescue control", 1) {}
        bool IsActive() override;
    };
}
