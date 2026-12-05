#include "playerbot/playerbot.h"
#include "AuchenaiCryptsDungeonActions.h"
#include "playerbot/strategy/generic/AuchenaiCryptsDungeonHelpers.h"
#include "playerbot/ServerFacade.h"
#include <cmath>

using namespace ai;
using namespace ai::AuchenaiCrypts;

bool ShirrakRangedSpacingAction::isUseful()
{
    if (!bot->IsAlive())
        return false;

    // Healers and ranged damage. Melee damage stays in and burns the boss.
    if (!PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot))
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak || !shirrak->IsInCombat())
        return false;

    if (sServerFacade.GetDistance2d(bot, shirrak) >=
        GetPreferredStandOffDistance(ai) - SHIRRAK_RANGED_SPACING_TOLERANCE)
        return false;

    return !m_lastMoveTime ||
        WorldTimer::getMSTimeDiff(m_lastMoveTime, WorldTimer::getMSTime()) >= REPOSITION_COOLDOWN_MS;
}

bool ShirrakRangedSpacingAction::Execute(Event&)
{
    Unit* shirrak = FindShirrak(ai);
    if (!shirrak || !shirrak->IsInCombat())
        return false;

    float const distance = sServerFacade.GetDistance2d(bot, shirrak);
    float const standOff = GetPreferredStandOffDistance(ai);
    if (distance >= standOff - REPOSITION_TOLERANCE)
        return false;

    float x, y, z;
    // No unchecked fallback: a bot handed an unreachable point walks into the
    // wall and stands there, which is precisely the "did not move out after
    // being pulled in" behaviour the trace shows.
    if (!FindRetreatStep(bot, shirrak, standOff, SHIRRAK_RETREAT_STEP, x, y, z))
    {
        sLog.outString("[AuchenaiCryptsAI] bot=%s mechanic=shirrak_inhibit_magic_spacing bite_stacks=%d distance=%.2f standoff=%.2f result=no_reachable_step",
            bot->GetName(), GetCarnivorousBiteStacks(ai), distance, standOff);
        return false;
    }

    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    if (moved)
        m_lastMoveTime = WorldTimer::getMSTime();

    sLog.outString("[AuchenaiCryptsAI] bot=%s mechanic=shirrak_inhibit_magic_spacing bite_stacks=%d distance=%.2f standoff=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), GetCarnivorousBiteStacks(ai), distance, standOff, x, y, z, moved ? 1u : 0u);
    return moved;
}

bool ShirrakTankSpacingAction::isUseful()
{
    if (!bot->IsAlive() || !PlayerbotAI::IsTank(bot))
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak || !shirrak->IsAlive() || !shirrak->IsInCombat())
        return false;

    // Dragging only works while the boss is actually following this bot. If the
    // healer holds aggro, re-establishing it is the generic tank logic's job
    // ("lose aggro" -> growl), not this action's.
    if (shirrak->GetVictim() != bot)
        return false;

    Unit* healer = FindGroupHealer(ai, shirrak);
    if (!healer)
        return false;

    // Trigger condition: the healer is inside the tight-room danger band.
    if (sServerFacade.GetDistance2d(healer, shirrak) >= SHIRRAK_TANK_SPACING_TRIGGER)
        return false;

    // Only lead while the boss is still with the tank. Without this the tank
    // simply kites the boss across the room and out of the fight.
    if (sServerFacade.GetDistance2d(bot, shirrak) > SHIRRAK_TANK_LEAD_MAX_BOSS_DISTANCE)
        return false;

    // Deliberately no pathfinding here. isUseful() runs on every combat tick,
    // and the retreat search pathfinds; that happens in Execute() instead.
    return !m_lastMoveTime ||
        WorldTimer::getMSTimeDiff(m_lastMoveTime, WorldTimer::getMSTime()) >= REPOSITION_COOLDOWN_MS;
}

bool ShirrakTankSpacingAction::Execute(Event& event)
{
    if (!isUseful())
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak)
        return false;

    Unit* healer = FindGroupHealer(ai, shirrak);
    if (!healer)
        return false;

    // 2026-09-15 rework: this used to be a one-shot anchor 8 yd past the boss.
    // The dead band meant "once the tank is at the anchor, stop", and because
    // the boss only moves while the tank moves, the geometry went static and
    // the drag could never progress - which is why the 11:58 fight produced
    // exactly ONE tank spacing line while the healer sat at 22.9 yd.
    //
    // It is now a continuous lead: step directly away from the healer each
    // cycle, which pulls the boss (the boss follows its victim) further from
    // the healer every step. The trigger's 30 yd band and the
    // SHIRRAK_TANK_LEAD_MAX_BOSS_DISTANCE guard above bound the drag.
    float x, y, z;
    float const healerDistanceToBoss = sServerFacade.GetDistance2d(healer, shirrak);
    float const desired = healerDistanceToBoss + SHIRRAK_TANK_LEAD_STEP;
    if (!FindRetreatStep(bot, healer, desired, SHIRRAK_TANK_LEAD_STEP, x, y, z))
    {
        sLog.outString("[AuchenaiCryptsAI] bot=%s mechanic=shirrak_tank_spacing healer=%s healer_distance=%.2f result=no_reachable_step",
            bot->GetName(), healer->GetName(), healerDistanceToBoss);
        return false;
    }

    // Keep the boss targeted so it stays on the tank and follows it across.
    Attack(event.getOwner() ? event.getOwner() : GetMaster(), shirrak);

    // Reset the committed path before re-issuing: the destination moves as the
    // boss is dragged, and a bot that stopped mid-run can not resume a reused
    // path (the same failure the Sethekk escape documents).
    AI_VALUE(LastMovement&, "last movement").setPath(TravelPath());
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    if (moved)
        m_lastMoveTime = WorldTimer::getMSTime();

    sLog.outString("[AuchenaiCryptsAI] bot=%s mechanic=shirrak_tank_spacing healer=%s healer_distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), healer->GetName(), healerDistanceToBoss, x, y, z, moved ? 1u : 0u);
    return moved;
}

bool ShirrakEscapeFieryBlastAction::isUseful()
{
    if (!bot->IsAlive())
        return false;

    Unit* focusFire = FindFocusFire(ai);
    if (focusFire)
    {
        float const radius = GetFieryBlastRadius();
        if (sServerFacade.GetDistance2d(bot, focusFire) >= radius + SHIRRAK_FIERY_BLAST_MARGIN)
            return false;
    }
    else if (!IsFocusFireMarked(ai))
    {
        return false;
    }
    else
    {
        // Mark only: bounded lead away from the boss. Once the bot is clear of
        // the pile there is nothing left to do - chasing further just walks it
        // out of the fight (and produced the repeated
        // `result=no_reachable_step` spam on bots that were already 40 yd out).
        Unit* shirrak = FindShirrak(ai);
        if (!shirrak)
            return false;

        if (sServerFacade.GetDistance2d(bot, shirrak) >= SHIRRAK_FIERY_BLAST_MARK_LEAD_MAX)
            return false;
    }

    return !m_lastEscapeTime ||
        WorldTimer::getMSTimeDiff(m_lastEscapeTime, WorldTimer::getMSTime()) >= ESCAPE_COOLDOWN_MS;
}

bool ShirrakEscapeFieryBlastAction::Execute(Event&)
{
    if (!isUseful())
        return false;

    Unit* focusFire = FindFocusFire(ai);
    // The Focus Fire NPC is summoned at the marked player's feet, so before it
    // exists the only thing to run from is the boss / the melee pile the bot is
    // standing in. Moving on the mark is what buys the extra second.
    Unit* source = focusFire;
    if (!source && IsFocusFireMarked(ai))
        source = FindShirrak(ai);

    if (!source)
        return false;

    float const radius = GetFieryBlastRadius();
    float distance = sServerFacade.GetDistance2d(bot, source);

    // Two different targets depending on what the source is. A real Focus Fire
    // NPC has a ring to clear; the boss (mark-only case) just needs the bot
    // out of the pile, so the goal is one bounded step from where it stands.
    float desired;
    float maxStep;
    if (focusFire)
    {
        desired = radius + SHIRRAK_FIERY_BLAST_MARGIN;
        maxStep = SHIRRAK_FIERY_BLAST_STEP;
    }
    else
    {
        desired = distance + SHIRRAK_FIERY_BLAST_MARK_STEP;
        maxStep = SHIRRAK_FIERY_BLAST_MARK_STEP;
    }

    float const safeDistance = desired;

    // The tank must not run out of the fire towards the healer: the boss
    // follows the tank, so that would drag it straight onto the healer. If the
    // constraint leaves no reachable heading, the tank holds position.
    Unit* mustNotClose = nullptr;
    if (PlayerbotAI::IsTank(bot))
    {
        Unit* shirrak = FindShirrak(ai);
        if (shirrak)
            mustNotClose = FindGroupHealer(ai, shirrak);
    }

    float x, y, z;
    if (!FindRetreatStep(bot, source, desired, maxStep, x, y, z, mustNotClose))
    {
        sLog.outString("[AuchenaiCryptsAI] bot=%s mechanic=shirrak_fiery_blast source=%s distance=%.2f safe=%.2f constrained=%u result=no_reachable_step",
            bot->GetName(), focusFire ? "focus_fire" : "mark_only", distance, safeDistance, mustNotClose ? 1u : 0u);
        return false;
    }

    // Instant damage, so this interrupts whatever the bot is doing.
    ai->InterruptSpell();
    AI_VALUE(LastMovement&, "last movement").setPath(TravelPath());
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    if (moved)
        m_lastEscapeTime = WorldTimer::getMSTime();

    sLog.outString("[AuchenaiCryptsAI] bot=%s mechanic=shirrak_fiery_blast source=%s distance=%.2f safe=%.2f constrained=%u destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), focusFire ? "focus_fire" : "mark_only", distance, safeDistance, mustNotClose ? 1u : 0u, x, y, z, moved ? 1u : 0u);
    return moved;
}

Unit* ShirrakRenewPartyAction::GetTarget()
{
    return FindPartyMemberToRenew(ai);
}

bool ShirrakBiteRetreatAction::isUseful()
{
    if (!bot->IsAlive() || !IsMeleeSelfHealer(ai))
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak || !shirrak->IsInCombat())
        return false;

    if (GetCarnivorousBiteStacks(ai) < SHIRRAK_BITE_HEAL_STACKS)
        return false;

    // Stay out of the bleed, but never trade it for the fire.
    if (!IsClearOfFieryBlast(ai))
        return false;

    float const biteRadius = GetAuraRadius(SPELL_CARNIVOROUS_BITE, SHIRRAK_BITE_RADIUS_FALLBACK);
    if (sServerFacade.GetDistance2d(bot, shirrak) >= biteRadius + SHIRRAK_BITE_SAFE_MARGIN)
        return false;

    return !m_lastMoveTime ||
        WorldTimer::getMSTimeDiff(m_lastMoveTime, WorldTimer::getMSTime()) >= REPOSITION_COOLDOWN_MS;
}

bool ShirrakBiteRetreatAction::Execute(Event&)
{
    if (!isUseful())
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak)
        return false;

    float const biteRadius = GetAuraRadius(SPELL_CARNIVOROUS_BITE, SHIRRAK_BITE_RADIUS_FALLBACK);
    float const safeDistance = biteRadius + SHIRRAK_BITE_SAFE_MARGIN;
    float const distance = sServerFacade.GetDistance2d(bot, shirrak);

    float x, y, z;
    if (!FindRetreatStep(bot, shirrak, safeDistance, SHIRRAK_RETREAT_STEP, x, y, z))
    {
        sLog.outString("[AuchenaiCryptsAI] bot=%s mechanic=shirrak_bite_retreat bite_stacks=%d distance=%.2f result=no_reachable_step",
            bot->GetName(), GetCarnivorousBiteStacks(ai), distance);
        return false;
    }

    // The bleed is a DoT, so breaking the current cast to move is worth it.
    ai->InterruptSpell();
    AI_VALUE(LastMovement&, "last movement").setPath(TravelPath());
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    if (moved)
        m_lastMoveTime = WorldTimer::getMSTime();

    sLog.outString("[AuchenaiCryptsAI] bot=%s mechanic=shirrak_bite_retreat bite_stacks=%d health=%.1f distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), GetCarnivorousBiteStacks(ai), bot->GetHealthPercent(), distance, x, y, z, moved ? 1u : 0u);
    return moved;
}

ShirrakSelfHealAction::ShirrakSelfHealAction(PlayerbotAI* ai)
    : CastSpellAction(ai, "healing wave")
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return;

    // Fast self-heal per class. Healing Wave and Holy Light are 3 s casts and
    // are exactly what got the shaman killed on the last pull; Lesser Healing
    // Wave and Flash of Light are the 1.5 s versions.
    if (bot->getClass() == CLASS_SHAMAN)
        SetSpellName("lesser healing wave");
    else if (bot->getClass() == CLASS_PALADIN)
        SetSpellName("flash of light");
}
