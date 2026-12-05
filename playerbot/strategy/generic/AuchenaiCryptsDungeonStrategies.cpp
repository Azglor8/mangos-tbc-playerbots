#include "playerbot/playerbot.h"
#include "AuchenaiCryptsDungeonStrategies.h"
#include "AuchenaiCryptsDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;

namespace
{
    // Fiery Blast is instant, so the escape has to own the bot's movement while
    // it runs. Without this the generic melee reach action fights it: the
    // 12:55 trace shows the shaman alternating
    //
    //   action=shirrak escape fiery blast  rel=98  tdist=9.594
    //   action=reach melee                 rel=30  tdist=11.365
    //   action=shirrak escape fiery blast  rel=98  tdist=6.360
    //   action=reach melee                 rel=30  tdist=6.444
    //
    // - the escape re-issues every 300 ms, and every tick in between is spent
    // being walked back towards the blast. He ended the 26 s fight on 11% health
    // having cast two stormstrikes and two earth shocks.
    //
    // This is a targeted suppression rather than an allow-list: healing, the
    // damage rotation and the escape itself are all untouched, only the
    // movement/target actions that would drag the bot back in are dropped.
    // Scope is narrow and short-lived - it is only live while a Focus Fire is
    // inside its ring, or while the bot is carrying the mark and still inside
    // the lead distance - so it can not starve the combat engine.
    class ShirrakBlastEvacuationMultiplier : public Multiplier
    {
    public:
        ShirrakBlastEvacuationMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "shirrak blast evacuation") {}

        float GetValue(Action* action) override
        {
            if (!action || !bot->IsAlive())
                return 1.0f;

            bool const blastEvacuation = !AuchenaiCrypts::IsClearOfFieryBlast(ai) ||
                (!AuchenaiCrypts::FindFocusFire(ai) && AuchenaiCrypts::IsFocusFireMarked(ai));

            // The bite retreat needs the same lock for the same reason: the
            // melee reach action would otherwise walk the bot straight back
            // into the bleed it just stepped out of, and it would never reach
            // the self-heal.
            bool biteRetreat = false;
            if (AuchenaiCrypts::IsMeleeSelfHealer(ai) &&
                AuchenaiCrypts::GetCarnivorousBiteStacks(ai) >= AuchenaiCrypts::SHIRRAK_BITE_HEAL_STACKS)
            {
                Unit* shirrak = AuchenaiCrypts::FindShirrak(ai);
                if (shirrak && shirrak->IsInCombat())
                {
                    float const biteRadius = AuchenaiCrypts::GetAuraRadius(
                        AuchenaiCrypts::SPELL_CARNIVOROUS_BITE,
                        AuchenaiCrypts::SHIRRAK_BITE_RADIUS_FALLBACK);
                    biteRetreat = sServerFacade.GetDistance2d(bot, shirrak) <
                        biteRadius + AuchenaiCrypts::SHIRRAK_BITE_SAFE_MARGIN;
                }
            }

            if (!blastEvacuation && !biteRetreat)
                return 1.0f;

            std::string const& name = action->getName();

            // Any "reach ..." action is the bot repositioning towards
            // something, and during the escape the escape is the only thing
            // allowed to own the movement. Matched by prefix rather than by an
            // explicit list because there are five registered variants
            // (reach melee / spell / shoot / pull / party member to heal /
            // party member for totem) and the healer's pull-in is a different
            // one from the caster's: the 12:56 trace shows the priest being
            // dragged from 39 yd back down to 18.9 yd by
            // "reach party member to heal" (28 uses) while only 8 uses of
            // "reach spell" appear, so suppressing just "reach spell" would
            // have missed the one that actually matters for a priest.
            if (name.compare(0, 6, "reach ") == 0)
                return 0.0f;

            if (name == "move out of enemy contact" ||
                name == "follow" || name == "dps assist" || name == "tank assist" ||
                name == "attack anything" || name == "select new target")
            {
                return 0.0f;
            }

            return 1.0f;
        }
    };
}

void AuchenaiCryptsFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // No melee escape. Carnivorous Bite is a 12 yd area bleed and the earlier
    // version made melee run out of it at 2 stacks, which cost far more damage
    // than the bleed did and repeatedly failed to work in this room. Melee stay
    // in melee for the whole fight and burn the boss; healers keep them up.
    //
    // Healers and ranged damage still come back out after Attract Magic (32265)
    // pulls them into melee. Registered at 95 on purpose: the previous value of
    // 45 lost to the healer's own heal rotation (renew 88, greater heal 70,
    // power word: shield), so the healer started walking and then stopped to
    // heal and never got clear. 95 sits above every ordinary heal but below the
    // critical-heal band, and the action's dead band makes it transient, so it
    // only ever wins while the bot is actually stuck in melee range.
    triggers.push_back(new TriggerNode("shirrak ranged spacing",
        NextAction::array(0, new NextAction("shirrak ranged spacing", 95.0f), NULL)));

    // Focus Fire detonation. Highest priority on the encounter: Fiery Blast is
    // an INSTANT 12 yd hit for 1585-1665 (3705-3895 heroic) with no cast to
    // react to, so a bot standing in it has to move on the first tick it sees
    // the Focus Fire. Applies to every role including the tank and melee; the
    // tank variant is direction-constrained in the action so running out of
    // the fire can never drag the boss towards the healer.
    triggers.push_back(new TriggerNode("shirrak fiery blast",
        NextAction::array(0, new NextAction("shirrak escape fiery blast", 98.0f), NULL)));

    // Tank: lead the boss away from the healer while the healer is inside 30 yd.
    // This is the lever that actually works in this tight room, because the
    // boss follows its victim. 55 is above routine movement and above the
    // tank's basic rotation, but the action is transient (dead band + boss
    // victim check), so the tank attacks normally as soon as it has led.
    triggers.push_back(new TriggerNode("shirrak tank spacing",
        NextAction::array(0, new NextAction("shirrak tank spacing", 55.0f), NULL)));

    // Priest: keep renew rolling on the whole party for the whole fight,
    // health not gated. Renew is instant, so it is refreshed on the move while
    // the priest is walking back out. 88 beats the reactive heal band so the
    // HoT lands before the bites and pulls do their damage, and stays below the
    // spacing move (95) so the priest is never stopped from getting clear.
    triggers.push_back(new TriggerNode("shirrak renew party",
        NextAction::array(0, new NextAction("shirrak renew party", 88.0f), NULL)));

    // Melee self-healers: at 3 bite stacks, leave the aura (97, just under the
    // 98 blast escape) and then heal up from outside it (92). The self-heal is
    // deliberately the fast one - Lesser Healing Wave / Flash of Light - since
    // a 3 s Healing Wave on top of a 450-per-stack-per-tick bleed is what got
    // the shaman killed at 13:17.
    triggers.push_back(new TriggerNode("shirrak bite retreat",
        NextAction::array(0, new NextAction("shirrak bite retreat", 97.0f), NULL)));
    triggers.push_back(new TriggerNode("shirrak self heal",
        NextAction::array(0, new NextAction("shirrak self heal", 92.0f), NULL)));

    triggers.push_back(new TriggerNode("end auchenai crypts fight",
        NextAction::array(0, new NextAction("disable auchenai crypts fight strategy", 100.0f), NULL)));
}

void AuchenaiCryptsFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // Nothing is registered here on purpose. Every mechanic on this encounter
    // is a damage-over-time or a reposition, not an instant lethal cast, and
    // the 2026-09-15 trace showed the cost of putting a reposition in the
    // reaction engine: an always-pending reaction starves UpdateAIInternal, so
    // the bot stops attacking entirely.
}

void AuchenaiCryptsFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end auchenai crypts fight",
        NextAction::array(0, new NextAction("disable auchenai crypts fight strategy", 100.0f), NULL)));
}

void AuchenaiCryptsFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end auchenai crypts fight",
        NextAction::array(0, new NextAction("disable auchenai crypts fight strategy", 100.0f), NULL)));
}

void AuchenaiCryptsFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new ShirrakBlastEvacuationMultiplier(ai));
}

void AuchenaiCryptsFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}
