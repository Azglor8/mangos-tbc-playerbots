#include "playerbot/playerbot.h"
#include "SethekkDungeonActions.h"
#include "playerbot/strategy/generic/SethekkDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::Sethekk;

bool SethekkAttackCharmingTotemAction::isUseful()
{
    // Healers stay on healing duty; both tanks and damage bots switch targets.
    return !PlayerbotAI::IsHeal(bot) && FindCharmingTotem(ai) != nullptr;
}

bool SethekkAttackCharmingTotemAction::Execute(Event& event)
{
    if (!isUseful())
        return false;

    Unit* target = FindCharmingTotem(ai);
    // No totem, or we are already on it: report "no work done" (false).
    // Returning TRUE instead would be a regression on two counts:
    //  - the combat engine breaks out of its tick after a successful action
    //    (Engine::DoNextAction), so a no-op success at relevance 103 would end
    //    every tick and starve damage, heals and movement for as long as the
    //    totem lives;
    //  - in the reaction engine a successful execution becomes the ONGOING
    //    reaction (ReactionEngine::StartReaction / Update), which keeps
    //    UpdateAI skipping UpdateAIInternal, again for the totem's lifetime.
    // Keeping the bot on the totem is instead handled by the trigger standing
    // down in this state (SethekkCharmingTotemPriorityTrigger::IsActive) and
    // by SethekkTotemTargetControlMultiplier, which zeroes every action that
    // could pick a new target while a totem is alive.
    if (!target || AI_VALUE(Unit*, "current target") == target)
        return false;

    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    if (attacked)
        sLog.outString("[SethekkAI] bot=%s mechanic=charming_totem_switch target=%s guid=%u",
            bot->GetName(), target->GetName(), target->GetObjectGuid().GetCounter());
    return attacked;
}

bool SethekkIkissEscapeExplosionAction::isUseful()
{
    // Dead bots cannot run to cover; the trigger otherwise keeps queueing the
    // escape for corpses (visible in the log after Cish and Celsilla died).
    if (!bot->IsAlive())
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || !IsCastingArcaneExplosion(ikiss))
        return false;

    // Only bots inside the blast need to move. Ranged and healers that are
    // already at max range keep casting.
    float const blastRadius = GetArcaneExplosionRadius(GetCastingArcaneExplosionSpell(ikiss));
    if (sServerFacade.GetDistance2d(bot, ikiss) >= blastRadius + IKISS_EXPLOSION_MARGIN)
        return false;

    // Throttle so the trigger firing every tick does not restart the same move.
    return !m_lastEscapeTime ||
        WorldTimer::getMSTimeDiff(m_lastEscapeTime, WorldTimer::getMSTime()) >= ESCAPE_COOLDOWN_MS;
}

bool SethekkIkissEscapeExplosionAction::Execute(Event&)
{
    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || !IsCastingArcaneExplosion(ikiss))
        return false;

    uint32 const explosionSpell = GetCastingArcaneExplosionSpell(ikiss);
    float const blastRadius = GetArcaneExplosionRadius(explosionSpell);
    float const distance = sServerFacade.GetDistance2d(bot, ikiss);
    if (distance >= blastRadius + IKISS_EXPLOSION_MARGIN)
        return false;

    // Fixed safe spot (2026-09-23): run behind the pillar at the boss spawn
    // point (IKISS_SAFE_SPOT_X/Y/Z) to break line of sight before explosion finishes.
    ai->InterruptSpell();
    bool const moved = DispatchEscapeMove(IKISS_SAFE_SPOT_X, IKISS_SAFE_SPOT_Y, IKISS_SAFE_SPOT_Z);
    if (moved)
        m_lastEscapeTime = WorldTimer::getMSTime();

    sLog.outString("[SethekkAI] bot=%s mechanic=ikiss_arcane_explosion phase=fixed_safe_spot spell=%u distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), explosionSpell, distance, IKISS_SAFE_SPOT_X, IKISS_SAFE_SPOT_Y, IKISS_SAFE_SPOT_Z, moved ? 1u : 0u);
    return moved;
}

bool SethekkIkissEscapeExplosionAction::DispatchEscapeMove(float x, float y, float z)
{
    // 2026-09-14 escape-pipeline freeze fix: the escape move could fail
    // forever once the bot stopped mid-run. Observed live (13:29:30, map
    // 556): Alesthis (21.30yd) and Celsilla (18.00yd) froze mid-escape and
    // logged move=0 on every re-issue for the rest of the cast while the
    // still-moving tank and dps kept succeeding, and both died in the open.
    // The movement pipeline reuses the path committed for this same cast
    // (ResolveMovePath returns lastMove.lastPath for an unchanged
    // destination), and for a bot that is no longer moving that reused path
    // can no longer be resumed, so MoveTo returned false every tick and the
    // escape never resumed.
    //
    // The escape is a survival override: reset the stale path state so a
    // fresh path is built from the bot's current position, and if the
    // pipeline still refuses, drive the motion master directly so the escape
    // can never be starved by pipeline state. The committed cover point
    // itself is untouched.
    AI_VALUE(LastMovement&, "last movement").setPath(TravelPath());
    bool moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    if (!moved)
    {
        if (sServerFacade.GetDistance2d(bot, x, y) <= 0.5f)
        {
            bot->StopMoving();
            return true;
        }

        bot->HandleEmoteState(0);
        if (!bot->IsStandState())
            bot->SetStandState(UNIT_STAND_STATE_STAND);
        bot->GetMotionMaster()->Clear();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
        sLog.outString("[SethekkAI] bot=%s mechanic=ikiss_arcane_explosion phase=direct_move destination=(%.2f,%.2f,%.2f)",
            bot->GetName(), x, y, z);
        moved = true;
    }

    return moved;
}

bool SethekkIkissTakeCoverAction::isUseful()
{
    // Only healers and ranged damage use a watch point. Melee and the tank stay
    // on the boss and rely on the escape action alone.
    if (!PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot))
        return false;

    // Never reposition during the explosion itself; the escape action owns that
    // window and the two must not fight over the bot's next move.
    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || IsCastingArcaneExplosion(ikiss))
        return false;

    // Only meaningful while actually fighting the boss.
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !ikiss->IsInCombat())
        return false;

    return !m_lastMoveTime ||
        WorldTimer::getMSTimeDiff(m_lastMoveTime, WorldTimer::getMSTime()) >= REPOSITION_COOLDOWN_MS;
}

bool SethekkIkissTakeCoverAction::Execute(Event&)
{
    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || IsCastingArcaneExplosion(ikiss))
        return false;

    // Fixed ranged/healer position (2026-09-23): healers and ranged DPS stand
    // at IKISS_RANGED_POS_X/Y/Z for the entire fight, overriding standard range checks.
    if (sServerFacade.GetDistance2d(bot, IKISS_RANGED_POS_X, IKISS_RANGED_POS_Y) <= REPOSITION_TOLERANCE)
        return false;

    AI_VALUE(LastMovement&, "last movement").setPath(TravelPath());
    bool moved = MoveTo(bot->GetMapId(), IKISS_RANGED_POS_X, IKISS_RANGED_POS_Y, IKISS_RANGED_POS_Z, false, false, false, true);
    if (!moved && sServerFacade.GetDistance2d(bot, IKISS_RANGED_POS_X, IKISS_RANGED_POS_Y) > 0.5f)
    {
        bot->HandleEmoteState(0);
        if (!bot->IsStandState())
            bot->SetStandState(UNIT_STAND_STATE_STAND);
        bot->GetMotionMaster()->Clear();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), IKISS_RANGED_POS_X, IKISS_RANGED_POS_Y, IKISS_RANGED_POS_Z, FORCED_MOVEMENT_RUN, true);
        moved = true;
    }
    if (moved)
        m_lastMoveTime = WorldTimer::getMSTime();
    sLog.outString("[SethekkAI] bot=%s mechanic=ikiss_ranged_position destination=(%.2f,%.2f,%.2f) distance=%.2f move=%u",
        bot->GetName(), IKISS_RANGED_POS_X, IKISS_RANGED_POS_Y, IKISS_RANGED_POS_Z,
        sServerFacade.GetDistance2d(bot, IKISS_RANGED_POS_X, IKISS_RANGED_POS_Y), moved ? 1u : 0u);
    return moved;
}

bool SethekkIkissReengageAction::isUseful()
{
    // Tanks only: their job is to be on the boss, not to admire the pillar.
    if (!PlayerbotAI::IsTank(bot))
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || !ikiss->IsAlive() || !ikiss->IsInCombat())
        return false;

    // Wait until the explosion is done. Moving back in mid-cast is exactly what
    // kills the tank.
    if (IsCastingArcaneExplosion(ikiss))
        return false;

    time_t combatStart = ai->GetCombatStartTime();
    bool const delayPassed = combatStart > 0 && (time(nullptr) - combatStart) >= 5;

    // Positional re-engage: if tank is out of melee reach, must close distance
    if (!bot->CanReachWithMeleeAttack(ikiss))
        return true;

    // After 5s initial aggro build, if tank has aggro, drag boss to fixed tank position
    if (delayPassed && ikiss->GetVictim() == bot &&
        sServerFacade.GetDistance2d(bot, IKISS_TANK_POS_X, IKISS_TANK_POS_Y) > ANCHOR_TOLERANCE)
        return true;

    return false;
}

bool SethekkIkissReengageAction::Execute(Event& event)
{
    if (!isUseful())
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss)
        return false;

    bool const wasLoose = ikiss->GetVictim() != bot;
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), ikiss);
    if (!attacked)
        return false;

    time_t combatStart = ai->GetCombatStartTime();
    bool const delayPassed = combatStart > 0 && (time(nullptr) - combatStart) >= 5;

    // For the first 5 seconds, tank engages boss where boss is to build initial threat
    if (!delayPassed)
    {
        sLog.outString("[SethekkAI] bot=%s mechanic=ikiss_reengage phase=engage_delay distance=%.2f",
            bot->GetName(), sServerFacade.GetDistance2d(bot, ikiss));
        return true;
    }

    // After 5 seconds:
    // If tank has aggro: move to fixed tank position (dragging boss along).
    // If boss is loose (aggro reset or non-tank pulled): chase boss to re-establish melee aggro.
    bool const dragToTankPos = !wasLoose;
    float destX, destY, destZ;
    if (dragToTankPos)
    {
        destX = IKISS_TANK_POS_X;
        destY = IKISS_TANK_POS_Y;
        destZ = IKISS_TANK_POS_Z;
    }
    else
    {
        destX = ikiss->GetPositionX();
        destY = ikiss->GetPositionY();
        destZ = ikiss->GetPositionZ();
    }

    if ((!bot->CanReachWithMeleeAttack(ikiss) || dragToTankPos) &&
        (!m_lastReengageMoveTime ||
         WorldTimer::getMSTimeDiff(m_lastReengageMoveTime, WorldTimer::getMSTime()) >= REENGAGE_MOVE_COOLDOWN_MS))
    {
        AI_VALUE(LastMovement&, "last movement").setPath(TravelPath());
        bool moved = MoveTo(bot->GetMapId(), destX, destY, destZ, false, false, false, true);
        if (!moved && sServerFacade.GetDistance2d(bot, destX, destY) > 0.5f)
        {
            bot->HandleEmoteState(0);
            if (!bot->IsStandState())
                bot->SetStandState(UNIT_STAND_STATE_STAND);
            bot->GetMotionMaster()->Clear();
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(), destX, destY, destZ, FORCED_MOVEMENT_RUN, true);
            moved = true;
        }
        if (moved)
            m_lastReengageMoveTime = WorldTimer::getMSTime();
    }

    sLog.outString("[SethekkAI] bot=%s mechanic=ikiss_reengage phase=%s distance=%.2f dest=%s",
        bot->GetName(), dragToTankPos ? "move_to_tank_pos" : "chase_boss",
        sServerFacade.GetDistance2d(bot, ikiss), dragToTankPos ? "tank_pos" : "boss");
    return true;
}

bool SethekkIkissAggroDropAction::isUseful()
{
    if (!bot->IsAlive() || PlayerbotAI::IsTank(bot))
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss || !ikiss->IsAlive() || !ikiss->IsInCombat())
        return false;

    // Escape action takes precedence during explosion cast
    if (IsCastingArcaneExplosion(ikiss))
        return false;

    // Active if this non-tank bot currently has aggro from Ikiss
    if (ikiss->GetVictim() != bot)
        return false;

    return !m_lastMoveTime ||
        WorldTimer::getMSTimeDiff(m_lastMoveTime, WorldTimer::getMSTime()) >= MOVE_COOLDOWN_MS;
}

bool SethekkIkissAggroDropAction::Execute(Event&)
{
    if (!isUseful())
        return false;

    Unit* ikiss = FindIkiss(ai);
    if (!ikiss)
        return false;

    Player* tank = FindGroupTank(ai);
    float destX, destY, destZ;
    if (tank && tank->IsAlive())
    {
        destX = tank->GetPositionX();
        destY = tank->GetPositionY();
        destZ = tank->GetPositionZ();
    }
    else
    {
        destX = IKISS_TANK_POS_X;
        destY = IKISS_TANK_POS_Y;
        destZ = IKISS_TANK_POS_Z;
    }

    // Stop current casting/attacks, reset path, and sprint to tank
    ai->InterruptSpell();
    AI_VALUE(LastMovement&, "last movement").setPath(TravelPath());
    bool moved = MoveTo(bot->GetMapId(), destX, destY, destZ, false, false, false, true);
    if (!moved && sServerFacade.GetDistance2d(bot, destX, destY) > 0.5f)
    {
        bot->HandleEmoteState(0);
        if (!bot->IsStandState())
            bot->SetStandState(UNIT_STAND_STATE_STAND);
        bot->GetMotionMaster()->Clear();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), destX, destY, destZ, FORCED_MOVEMENT_RUN, true);
        moved = true;
    }

    if (moved)
        m_lastMoveTime = WorldTimer::getMSTime();

    sLog.outString("[SethekkAI] bot=%s mechanic=ikiss_aggro_drop target=%s distance=%.2f move=%u",
        bot->GetName(), tank ? tank->GetName() : "tank_pos",
        sServerFacade.GetDistance2d(bot, destX, destY), moved ? 1u : 0u);
    return moved;
}

Unit* SethekkIkissRenewPartyAction::GetTarget()
{
    return FindPartyMemberToRenew(ai);
}

Unit* SethekkIkissShieldPartyAction::GetTarget()
{
    return FindPartyMemberToShield(ai);
}
