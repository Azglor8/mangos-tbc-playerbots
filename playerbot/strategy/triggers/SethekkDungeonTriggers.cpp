#include "playerbot/playerbot.h"
#include "SethekkDungeonTriggers.h"
#include "playerbot/strategy/generic/SethekkDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::Sethekk;

SethekkStartFightTrigger::SethekkStartFightTrigger(PlayerbotAI* ai)
    : Trigger(ai, "start sethekk fight", 1) {}

bool SethekkStartFightTrigger::IsActive()
{
    // The strategy covers both Sethekk encounter mechanics: the Charming Totem
    // (trash casters) and Talon King Ikiss' arcane explosion evacuation. It must
    // arm on either condition, because no totem exists during the Ikiss fight
    // and the strategy would otherwise be inactive for the whole encounter.
    return !ai->HasStrategy("sethekk", BotState::BOT_STATE_COMBAT) &&
        (FindCharmingTotem(ai) || FindIkiss(ai));
}

SethekkEndFightTrigger::SethekkEndFightTrigger(PlayerbotAI* ai)
    : Trigger(ai, "end sethekk fight", 3) {}

bool SethekkEndFightTrigger::IsActive()
{
    return ai->HasStrategy("sethekk", BotState::BOT_STATE_COMBAT) &&
        !FindCharmingTotem(ai) && !FindIkiss(ai);
}

SethekkCharmingTotemPriorityTrigger::SethekkCharmingTotemPriorityTrigger(PlayerbotAI* ai)
    : Trigger(ai, "charming totem priority", 1) {}

bool SethekkCharmingTotemPriorityTrigger::IsActive()
{
    // Healers keep healing; tanks and damage bots both switch.
    if (PlayerbotAI::IsHeal(bot))
        return false;

    Unit* totem = FindCharmingTotem(ai);
    if (!totem)
        return false;

    // Already on the totem: stand down instead of re-arming every tick.
    // While armed, "attack charming totem" (relevance 103) has no work left
    // and reports "failed" on every update; in the reaction engine each failed
    // execution is retried after every reactDelay and every retry consumes one
    // AI update that the combat engine then does not get (UpdateAI skips
    // UpdateAIInternal while a reaction is pending). The trigger re-arms by
    // itself the moment anything moves the bot off the totem, so the switch
    // stays at most one update late - the same pattern as
    // WarpSplinterTankBossTrigger and the Steamrigger tank triggers.
    return AI_VALUE(Unit*, "current target") != totem;
}

SethekkIkissExplosionTrigger::SethekkIkissExplosionTrigger(PlayerbotAI* ai)
    : Trigger(ai, "ikiss arcane explosion", 1) {}

bool SethekkIkissExplosionTrigger::IsActive()
{
    // Dead bots cannot run; without this check corpses keep queueing the
    // escape (the log shows both dead members spamming queue_escape after the
    // cast that killed them).
    if (!bot->IsAlive())
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || !IsCastingArcaneExplosion(ikiss))
        return false;

    // Only bots that are actually inside the blast need to move. Everyone else
    // (normally the ranged and healers already at max range) keeps casting.
    float const safeDistance = GetArcaneExplosionRadius(GetCastingArcaneExplosionSpell(ikiss)) +
        IKISS_EXPLOSION_MARGIN;
    if (sServerFacade.GetDistance2d(bot, ikiss) >= safeDistance)
        return false;

    sLog.outString("[SethekkAI] bot=%s mechanic=ikiss_arcane_explosion distance=%.2f safe=%.2f result=queue_escape",
        bot->GetName(), sServerFacade.GetDistance2d(bot, ikiss), safeDistance);
    return true;
}

SethekkIkissWatchPointTrigger::SethekkIkissWatchPointTrigger(PlayerbotAI* ai)
    : Trigger(ai, "ikiss watch point", 1) {}

bool SethekkIkissWatchPointTrigger::IsActive()
{
    // Healers and ranged damage only: they stand at the fixed ranged position
    if (!PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot))
        return false;

    if (!bot->IsAlive())
        return false;

    // The escape action owns the cast window; never compete with it.
    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || IsCastingArcaneExplosion(ikiss) || !ikiss->IsInCombat())
        return false;

    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;

    // Active while the bot is not yet standing at the designated ranged position
    return sServerFacade.GetDistance2d(bot, IKISS_RANGED_POS_X, IKISS_RANGED_POS_Y) > IKISS_WATCH_POINT_TOLERANCE;
}

SethekkIkissReengageTrigger::SethekkIkissReengageTrigger(PlayerbotAI* ai)
    : Trigger(ai, "ikiss reengage", 1) {}

bool SethekkIkissReengageTrigger::IsActive()
{
    // Tank only, alive, and only once the explosion is finished.
    if (!PlayerbotAI::IsTank(bot) || !bot->IsAlive())
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || !ikiss->IsAlive() || !ikiss->IsInCombat() || IsCastingArcaneExplosion(ikiss))
        return false;

    // Positional re-engage: tank is out of melee reach
    if (!bot->CanReachWithMeleeAttack(ikiss))
        return true;

    // Drag to tank position: after 5s initial aggro build, if tank has aggro and is not yet at tank spot
    time_t combatStart = ai->GetCombatStartTime();
    bool const delayPassed = combatStart > 0 && (time(nullptr) - combatStart) >= 5;
    if (delayPassed && ikiss->GetVictim() == bot &&
        sServerFacade.GetDistance2d(bot, IKISS_TANK_POS_X, IKISS_TANK_POS_Y) > IKISS_WATCH_POINT_TOLERANCE)
    {
        return true;
    }

    return false;
}

SethekkIkissRenewPartyTrigger::SethekkIkissRenewPartyTrigger(PlayerbotAI* ai)
    : Trigger(ai, "ikiss renew party", 1) {}

bool SethekkIkissRenewPartyTrigger::IsActive()
{
    // The priest is the only class with a HoT implemented here; a shadowform
    // priest cannot cast renew either.
    if (!PlayerbotAI::IsHeal(bot) || bot->getClass() != CLASS_PRIEST || !bot->IsAlive())
        return false;

    if (ai->HasAura("shadowform", bot))
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || !ikiss->IsAlive() || !ikiss->IsInCombat())
        return false;

    // Before (2026-09-14): never active during the explosion cast.
    // if (IsCastingArcaneExplosion(ikiss))
    //     return false;
    //
    // After (2026-09-14): the 12:06:15 wipe trace (Celsilla, map 556) showed
    // the fight's ONLY renews landed at pull (12:04:55/12:04:58) and the HoT
    // had expired long before the first explosion impact (~12:05:33). The
    // 8s cast window is exactly the time to spread renews for the blast, and
    // a healer already OUTSIDE the blast+margin does not need the escape
    // (SethekkIkissEscapeExplosionAction::isUseful returns false for it, and
    // the evacuation multiplier only suppresses bots inside the blast), so
    // pre-casting during the cast is free for exactly those bots. Bots inside
    // the blast keep the old gate: the escape owns their window.
    if (IsCastingArcaneExplosion(ikiss))
    {
        float const blastRadius = GetArcaneExplosionRadius(GetCastingArcaneExplosionSpell(ikiss));
        if (sServerFacade.GetDistance2d(bot, ikiss) < blastRadius + IKISS_EXPLOSION_MARGIN)
            return false;
    }

    return FindPartyMemberToRenew(ai) != nullptr;
}

SethekkIkissShieldPartyTrigger::SethekkIkissShieldPartyTrigger(PlayerbotAI* ai)
    : Trigger(ai, "ikiss shield party", 1) {}

bool SethekkIkissShieldPartyTrigger::IsActive()
{
    // Only the healer priest pre-casts shields; the fight healer is the
    // combat priest, shadowform check not needed (PW:S is Discipline).
    if (!PlayerbotAI::IsHeal(bot) || bot->getClass() != CLASS_PRIEST || !bot->IsAlive())
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || !ikiss->IsAlive() || !ikiss->IsInCombat())
        return false;

    // Active ONLY during the cast: between casts the generic low-health
    // shields handle reactions, and pre-casting Weakened Soul early would
    // burn the recast window before the blast. Only priests already outside
    // the blast (safe, same condition as the during-cast renew) qualify;
    // the escape owns bots inside it.
    if (!IsCastingArcaneExplosion(ikiss))
        return false;

    float const blastRadius = GetArcaneExplosionRadius(GetCastingArcaneExplosionSpell(ikiss));
    if (sServerFacade.GetDistance2d(bot, ikiss) < blastRadius + IKISS_EXPLOSION_MARGIN)
        return false;

    return FindPartyMemberToShield(ai) != nullptr;
}

SethekkIkissAggroDropTrigger::SethekkIkissAggroDropTrigger(PlayerbotAI* ai)
    : Trigger(ai, "ikiss aggro drop", 1) {}

bool SethekkIkissAggroDropTrigger::IsActive()
{
    if (!bot->IsAlive() || PlayerbotAI::IsTank(bot))
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || !ikiss->IsAlive() || !ikiss->IsInCombat())
        return false;

    // Do not activate while Arcane Explosion is being cast; escape takes priority
    if (IsCastingArcaneExplosion(ikiss))
        return false;

    return ikiss->GetVictim() == bot;
}

