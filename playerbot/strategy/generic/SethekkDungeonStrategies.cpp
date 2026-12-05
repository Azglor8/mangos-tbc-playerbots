#include "playerbot/playerbot.h"
#include "SethekkDungeonStrategies.h"
#include "SethekkDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;

namespace
{
    // While a Charming Totem is alive, automatic target selection would race
    // the priority switch. The engine keeps working through the queue in the
    // SAME tick after an action reports no work done, so any action that picks
    // a NEW target flips the bot off the totem again. Observed live
    // 2026-09-23 (Sethekk Halls, totem guid 9000734 / 9000744): the always-on
    // pvp strategy's "attack enemy player" (relevance 90 - the totem's Charm
    // spell 35120 makes the charmed group member read as an enemy player)
    // retargeted the tank and both dps onto the charmed leader every other AI
    // update for the whole charm duration, while "attack charming totem"
    // pulled them back each time it ran.
    //
    // Suppression is by CAPABILITY, not by a hand-picked list: everything that
    // assigns a NEW target is zeroed while the totem lives, the priority
    // switch itself is always allowed, and everything that operates on the
    // CURRENT target (damage, heals, reach, movement) is untouched. The old
    // four-name list is what let "attack enemy player" through. Healers are
    // covered too: only attack/retarget actions are suppressed so healing is
    // unaffected - the previous healer exemption let the healer flip the same
    // way (trace seq 107903/107904, Celsilla ran "attack enemy player" onto
    // the charmed player while the totem was up).
    class SethekkTotemTargetControlMultiplier : public Multiplier
    {
    public:
        SethekkTotemTargetControlMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "sethekk totem target control") {}

        float GetValue(Action* action) override
        {
            if (!action || !Sethekk::FindCharmingTotem(ai))
                return 1.0f;

            const std::string& name = action->getName();

            // The priority switch itself must never be blocked.
            if (name == "attack charming totem")
                return 1.0f;

            // Group/aoe target selectors and the reset every other selector
            // runs through when the current target goes invalid.
            if (name == "dps assist" || name == "tank assist" ||
                name == "dps aoe" || name == "select new target")
            {
                return 0.0f;
            }

            // The rest of the selector family is registered as
            // "attack <x>" (attack anything / aggro target / least hp target /
            // enemy player / rti target / my target / duel opponent / arena
            // kill target / enemy flag carrier / ...), so the prefix rule
            // covers them all - including selectors added later, which is
            // precisely how "attack enemy player" was missed before. Actions
            // that keep working on the current target do not match:
            // "melee" and the encounter actions ("ikiss reengage boss", ...)
            // are unaffected.
            if (name.rfind("attack ", 0) == 0)
                return 0.0f;

            return 1.0f;
        }
    };

    // The arcane explosion is a survival override. Once the escape is queued,
    // attack, chase, heal and follow actions must not reclaim the bot before it
    // reaches cover or leaves the blast radius.
    class SethekkExplosionEvacuationMultiplier : public Multiplier
    {
    public:
        SethekkExplosionEvacuationMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "sethekk explosion evacuation") {}

        float GetValue(Action* action) override
        {
            Unit* ikiss = Sethekk::FindIkiss(ai);
            if (!action || !Sethekk::IsCastingArcaneExplosion(ikiss))
                return 1.0f;

            float const blastRadius = Sethekk::GetArcaneExplosionRadius(
                Sethekk::GetCastingArcaneExplosionSpell(ikiss));
            if (sServerFacade.GetDistance2d(bot, ikiss) >= blastRadius + Sethekk::IKISS_EXPLOSION_MARGIN)
                return 1.0f;

            std::string const& name = action->getName();
            return name == "ikiss escape arcane explosion" ||
                name == "disable sethekk fight strategy" ? 1.0f : 0.0f;
        }
    };
    // Healers and ranged damage stand at the user-specified position (5.09, 292.45, 26.69).
    // To prevent them from creeping towards boss/tank/party members, all "reach ..."
    // actions (reach spell, reach melee, reach party member to heal, etc.) and "follow"
    // are suppressed once they are in combat with Ikiss.
    class SethekkRangedPositionMultiplier : public Multiplier
    {
    public:
        SethekkRangedPositionMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "sethekk ranged position") {}

        float GetValue(Action* action) override
        {
            if (!action)
                return 1.0f;

            if (!PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot))
                return 1.0f;

            Unit* ikiss = Sethekk::FindIkiss(ai);
            if (!ikiss || !ikiss->IsAlive() || !ikiss->IsInCombat() || Sethekk::IsCastingArcaneExplosion(ikiss))
                return 1.0f;

            // If the bot has aggro from Ikiss, aggro-drop run to tank takes precedence
            if (ikiss->GetVictim() == bot)
                return 1.0f;

            std::string const& name = action->getName();
            if (name.compare(0, 6, "reach ") == 0 || name == "follow" || name == "chase")
                return 0.0f;

            return 1.0f;
        }
    };

    // After the threat reset (or anytime a non-tank pulls aggro from Ikiss),
    // stop DPS completely so the non-tank bot can run to the tank and allow
    // the tank to regain threat.
    class SethekkIkissAggroDropMultiplier : public Multiplier
    {
    public:
        SethekkIkissAggroDropMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "sethekk aggro drop") {}

        float GetValue(Action* action) override
        {
            if (!action || PlayerbotAI::IsTank(bot))
                return 1.0f;

            Unit* ikiss = Sethekk::FindIkiss(ai);
            if (!ikiss || !ikiss->IsAlive() || !ikiss->IsInCombat() || Sethekk::IsCastingArcaneExplosion(ikiss))
                return 1.0f;

            // Only active if this non-tank bot has aggro from Ikiss
            if (ikiss->GetVictim() != bot)
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "ikiss aggro drop run to tank" ||
                name == "ikiss escape arcane explosion" ||
                name == "disable sethekk fight strategy")
                return 1.0f;

            // Zero all attack/damage/retarget/reach actions
            if (name.rfind("attack ", 0) == 0 || name.compare(0, 6, "reach ") == 0 ||
                name == "melee" || name == "shoot" || name == "chase" ||
                name == "dps assist" || name == "tank assist" || name == "dps aoe" ||
                name == "select new target")
            {
                return 0.0f;
            }

            // Suppress offensive spells by threat type
            if (action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE ||
                action->getThreatType() == ActionThreatType::ACTION_THREAT_AOE)
            {
                return 0.0f;
            }

            return 1.0f;
        }
    };
}

void SethekkFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("charming totem priority",
        NextAction::array(0, new NextAction("attack charming totem", 103.0f), NULL)));
    // Combat-engine fallback for bots taking a normal combat update while the
    // explosion is already being cast.
    triggers.push_back(new TriggerNode("ikiss arcane explosion",
        NextAction::array(0, new NextAction("ikiss escape arcane explosion", 106.0f), NULL)));
    // Non-tank with aggro after threat reset stops DPS and runs to the tank.
    triggers.push_back(new TriggerNode("ikiss aggro drop",
        NextAction::array(0, new NextAction("ikiss aggro drop run to tank", 105.0f), NULL)));
    // Healers and ranged damage move to a fixed ranged position, so
    // the escape only costs a couple of yards instead of a sprint across the
    // room. Kept at 102.0f so bots move there promptly when out of position.
    triggers.push_back(new TriggerNode("ikiss watch point",
        NextAction::array(0, new NextAction("ikiss take cover", 102.0f), NULL)));
    // The priest pre-casts renew on every party member (even at full health)
    // so the HoT is ticking when the explosion lands, and since 2026-09-14
    // also spreads renews DURING the cast (safe healers keep casting; see the
    // trigger). Before: 50.0f - the 12:06:15 wipe trace (Celsilla, map 556)
    // showed the fight's only renews landed at pull because reactive heals
    // (70-99) outranked 50 for the entire rest of the fight, so the HoT was
    // long expired before the blast. 88.0f beats the reactive band so the
    // pre-cast lands inside the cast window, and stays below flash-heal
    // critical (~99), reengage (104) and escape (106). Scoped to this fight
    // strategy, so general dungeon healing is unaffected.
    triggers.push_back(new TriggerNode("ikiss renew party",
        NextAction::array(0, new NextAction("ikiss renew party", 88.0f), NULL)));
    // 2026-09-14: pre-cast absorb - shield the lowest-health in-range member
    // without Weakened Soul during the cast. One registered at 89 - above the
    // renew so the strongest mitigation lands first (8s window at 2s per
    // engine tick = 1 shield + 3 renews before impact), below escape (106).
    triggers.push_back(new TriggerNode("ikiss shield party",
        NextAction::array(0, new NextAction("ikiss shield party", 89.0f), NULL)));
    // Tank goes back onto the boss the moment the explosion ends.
    triggers.push_back(new TriggerNode("ikiss reengage",
        NextAction::array(0, new NextAction("ikiss reengage boss", 104.0f), NULL)));
    triggers.push_back(new TriggerNode("end sethekk fight",
        NextAction::array(0, new NextAction("disable sethekk fight strategy", 100.0f), NULL)));
}

void SethekkFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // Normal combat updates can be deferred while a bot is casting or executing
    // another action. The reaction engine is evaluated first and can interrupt
    // that work, so the totem switch must live here as well to stay instant.
    triggers.push_back(new TriggerNode("charming totem priority",
        NextAction::array(0, new NextAction("attack charming totem", 103.0f), NULL)));
    // The explosion escape is a survival mechanic and must be able to interrupt
    // an in-progress cast, so it is registered here too.
    triggers.push_back(new TriggerNode("ikiss arcane explosion",
        NextAction::array(0, new NextAction("ikiss escape arcane explosion", 106.0f), NULL)));
    // Aggro drop response must be instant: stop casting and run immediately.
    triggers.push_back(new TriggerNode("ikiss aggro drop",
        NextAction::array(0, new NextAction("ikiss aggro drop run to tank", 105.0f), NULL)));
    // Re-engaging after the explosion is also time-critical: the boss must not
    // be left loose while the cast has ended.
    triggers.push_back(new TriggerNode("ikiss reengage",
        NextAction::array(0, new NextAction("ikiss reengage boss", 104.0f), NULL)));
}

void SethekkFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Arm the switch before combat too, so the group targets the totem on the
    // first pull instead of one combat update later.
    triggers.push_back(new TriggerNode("charming totem priority",
        NextAction::array(0, new NextAction("attack charming totem", 103.0f), NULL)));
    triggers.push_back(new TriggerNode("end sethekk fight",
        NextAction::array(0, new NextAction("disable sethekk fight strategy", 100.0f), NULL)));
}

void SethekkFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end sethekk fight",
        NextAction::array(0, new NextAction("disable sethekk fight strategy", 100.0f), NULL)));
}

void SethekkFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new SethekkTotemTargetControlMultiplier(ai));
    multipliers.push_back(new SethekkExplosionEvacuationMultiplier(ai));
    multipliers.push_back(new SethekkRangedPositionMultiplier(ai));
    multipliers.push_back(new SethekkIkissAggroDropMultiplier(ai));
}

void SethekkFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}
