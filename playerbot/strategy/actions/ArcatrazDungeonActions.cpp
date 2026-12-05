#include "playerbot/playerbot.h"
#include "ArcatrazDungeonActions.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/generic/ArcatrazDungeonHelpers.h"

using namespace ai;
using namespace ai::Arcatraz;

bool ZerekethEscapeVoidZoneAction::isUseful()
{
    // Ground-effect evacuation is a survival override.  In particular, do not
    // let the generic "stay" strategy suppress movement while the bot is in an
    // Unbound Void Zone.
    Unit* zone = FindNearestUnboundVoidZone(ai, VOID_ZONE_DANGER_DISTANCE);
    if (!zone)
        return false;

    // Cooldown: after a successful escape move, wait before re-triggering.
    // Without this the trigger fires every tick, the action calculates the
    // same destination, and MoveTo() returns false because the bot is already
    // near it — creating a stuck-in-place loop.
    if (m_lastEscapeTime && WorldTimer::getMSTimeDiff(m_lastEscapeTime, WorldTimer::getMSTime()) < ESCAPE_COOLDOWN_MS)
        return false;

    return true;
}

bool ZerekethEscapeVoidZoneAction::Execute(Event&)
{
    Unit* zone = FindNearestUnboundVoidZone(ai, VOID_ZONE_DANGER_DISTANCE);
    if (!zone)
        return false;

    float baseAngle;
    float dx = bot->GetPositionX() - zone->GetPositionX();
    float dy = bot->GetPositionY() - zone->GetPositionY();
    float length = std::sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        // Standing directly on the spawn point.  Try several radial directions
        // so a single blocked angle does not trap the bot.
        baseAngle = (bot->GetObjectGuid().GetCounter() % 628u) / 100.0f;
        dx = std::cos(baseAngle);
        dy = std::sin(baseAngle);
        length = 1.0f;
    }
    else
    {
        baseAngle = std::atan2(dy, dx);
    }

    // Try up to 4 escape directions (forward, ±45°, 90°) so a wall or pillar
    // in one direction does not prevent evacuation.  This is a survival
    // mechanic — attempting movement is better than failing the LoS check.
    static constexpr float ANGLE_OFFSETS[4] = { 0.0f, 0.79f, -0.79f, 1.57f };
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        float const angle = baseAngle + ANGLE_OFFSETS[attempt];
        float const ex = zone->GetPositionX() + std::cos(angle) * VOID_ZONE_SAFE_DISTANCE;
        float const ey = zone->GetPositionY() + std::sin(angle) * VOID_ZONE_SAFE_DISTANCE;
        float ez = bot->GetPositionZ();
        bot->UpdateAllowedPositionZ(ex, ey, ez);
        if (!bot->IsWithinLOS(ex, ey, ez, true))
            continue;

        ai->InterruptSpell();
        bool const moved = MoveTo(bot->GetMapId(), ex, ey, ez, false, false, false, true);
        if (moved)
            m_lastEscapeTime = WorldTimer::getMSTime();
        sLog.outString("[ArcatrazAI] bot=%s mechanic=zereketh_void_zone phase=escape distance=%.2f destination=(%.2f,%.2f,%.2f) attempt=%d move=%u",
            bot->GetName(), sServerFacade.GetDistance2d(bot, zone), ex, ey, ez, attempt, moved ? 1u : 0u);
        return moved;
    }

    // Every radial direction failed LoS.  Try a short raw move away from the
    // zone centre without LoS validation — any movement is better than none.
    {
        float const rawX = bot->GetPositionX() + std::cos(baseAngle) * 4.0f;
        float const rawY = bot->GetPositionY() + std::sin(baseAngle) * 4.0f;
        float rawZ = bot->GetPositionZ();
        bot->UpdateAllowedPositionZ(rawX, rawY, rawZ);
        ai->InterruptSpell();
        bool const moved = MoveTo(bot->GetMapId(), rawX, rawY, rawZ, false, false, false, true);
        if (moved)
            m_lastEscapeTime = WorldTimer::getMSTime();
        sLog.outString("[ArcatrazAI] bot=%s mechanic=zereketh_void_zone phase=escape_raw distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
            bot->GetName(), sServerFacade.GetDistance2d(bot, zone), rawX, rawY, rawZ, moved ? 1u : 0u);
        return moved;
    }
}

bool ZerekethSpreadRangedAction::isUseful()
{
    // Do not interrupt a cast in progress.  The bot finishes its heal or
    // damage spell first; the trigger re-fires on the next engine tick.
    if (bot->IsNonMeleeSpellCasted(true, false, true))
        return false;

    // Do not re-trigger within the cooldown window.  This prevents a
    // rapid interrupt/move loop when the group stays packed after a
    // spread move.
    if (m_lastSpreadTime && WorldTimer::getMSTimeDiff(m_lastSpreadTime, WorldTimer::getMSTime()) < SPREAD_COOLDOWN_MS)
        return false;

    // If the bot is already executing a movement, do not interrupt again.
    return !sServerFacade.isMoving(bot);
}

bool ZerekethSpreadRangedAction::Execute(Event&)
{
    if (FindNearestUnboundVoidZone(ai, VOID_ZONE_SAFE_DISTANCE))
        return false;

    Player* neighbour = FindNearestRangedOrHealerGroupMember(ai, RANGED_SPREAD_MIN_DISTANCE);
    if (!neighbour)
        return false;

    float dx = bot->GetPositionX() - neighbour->GetPositionX();
    float dy = bot->GetPositionY() - neighbour->GetPositionY();
    float length = std::sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        float const angle = bot->GetObjectGuid().GetCounter() % 628u / 100.0f;
        dx = std::cos(angle);
        dy = std::sin(angle);
        length = 1.0f;
    }

    float const x = neighbour->GetPositionX() + dx / length * RANGED_SPREAD_SAFE_DISTANCE;
    float const y = neighbour->GetPositionY() + dy / length * RANGED_SPREAD_SAFE_DISTANCE;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);
    if (!bot->IsWithinLOS(x, y, z, true))
        return false;

    // Spread is a positioning preference, not a survival emergency.
    // MoveTo internally interrupts spells, but the isUseful() guard
    // ensures this only fires between casts and respects the cooldown,
    // so the bot does not lose healing or damage uptime to spreading.
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    if (moved)
        m_lastSpreadTime = WorldTimer::getMSTime();
    sLog.outString("[ArcatrazAI] bot=%s mechanic=zereketh_ranged_spread phase=move neighbour=%s destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), neighbour->GetName(), x, y, z, moved ? 1u : 0u);
    return moved;
}

bool SoccothratesEscapeFelfireAction::isUseful()
{
    Unit* felfire = FindNearestSoccothratesFelfire(ai, SOCCOTHRATES_FELFIRE_DANGER_DISTANCE);
    if (!felfire)
        return false;

    return !m_lastEscapeTime || WorldTimer::getMSTimeDiff(m_lastEscapeTime, WorldTimer::getMSTime()) >= ESCAPE_COOLDOWN_MS;
}

bool SoccothratesEscapeFelfireAction::Execute(Event&)
{
    Unit* felfire = FindNearestSoccothratesFelfire(ai, SOCCOTHRATES_FELFIRE_DANGER_DISTANCE);
    if (!felfire)
        return false;

    float dx = bot->GetPositionX() - felfire->GetPositionX();
    float dy = bot->GetPositionY() - felfire->GetPositionY();
    float length = std::sqrt(dx * dx + dy * dy);
    float baseAngle = 0.0f;
    if (length < 0.01f)
    {
        baseAngle = (bot->GetObjectGuid().GetCounter() % 628u) / 100.0f;
    }
    else
    {
        baseAngle = std::atan2(dy, dx);
    }

    // Felfire is a line/ground hazard. Try several directions away from its
    // nearest point so a wall or another felfire line does not leave the bot
    // standing in damage.
    static constexpr float ANGLE_OFFSETS[4] = { 0.0f, 0.79f, -0.79f, 1.57f };
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        float const angle = baseAngle + ANGLE_OFFSETS[attempt];
        float const x = felfire->GetPositionX() + std::cos(angle) * SOCCOTHRATES_FELFIRE_SAFE_DISTANCE;
        float const y = felfire->GetPositionY() + std::sin(angle) * SOCCOTHRATES_FELFIRE_SAFE_DISTANCE;
        float z = bot->GetPositionZ();
        bot->UpdateAllowedPositionZ(x, y, z);
        if (!bot->IsWithinLOS(x, y, z, true))
            continue;

        ai->InterruptSpell();
        bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
        if (moved)
            m_lastEscapeTime = WorldTimer::getMSTime();
        sLog.outString("[ArcatrazAI] bot=%s mechanic=soccothrates_felfire phase=escape distance=%.2f destination=(%.2f,%.2f,%.2f) attempt=%d move=%u",
            bot->GetName(), sServerFacade.GetDistance2d(bot, felfire), x, y, z, attempt, moved ? 1u : 0u);
        return moved;
    }

    float const rawX = bot->GetPositionX() + std::cos(baseAngle) * 4.0f;
    float const rawY = bot->GetPositionY() + std::sin(baseAngle) * 4.0f;
    float rawZ = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(rawX, rawY, rawZ);
    ai->InterruptSpell();
    bool const moved = MoveTo(bot->GetMapId(), rawX, rawY, rawZ, false, false, false, true);
    if (moved)
        m_lastEscapeTime = WorldTimer::getMSTime();
    sLog.outString("[ArcatrazAI] bot=%s mechanic=soccothrates_felfire phase=escape_raw distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), sServerFacade.GetDistance2d(bot, felfire), rawX, rawY, rawZ, moved ? 1u : 0u);
    return moved;
}

bool SoccothratesSpreadRangedAction::isUseful()
{
    if (bot->IsNonMeleeSpellCasted(true, false, true) || sServerFacade.isMoving(bot))
        return false;

    return !m_lastSpreadTime || WorldTimer::getMSTimeDiff(m_lastSpreadTime, WorldTimer::getMSTime()) >= SPREAD_COOLDOWN_MS;
}

bool SoccothratesSpreadRangedAction::Execute(Event&)
{
    if (FindNearestSoccothratesFelfire(ai, SOCCOTHRATES_FELFIRE_SAFE_DISTANCE))
        return false;

    Player* neighbour = FindNearestRangedOrHealerGroupMember(ai, SOCCOTHRATES_SPREAD_MIN_DISTANCE);
    if (!neighbour)
        return false;

    float dx = bot->GetPositionX() - neighbour->GetPositionX();
    float dy = bot->GetPositionY() - neighbour->GetPositionY();
    float length = std::sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        float const angle = bot->GetObjectGuid().GetCounter() % 628u / 100.0f;
        dx = std::cos(angle);
        dy = std::sin(angle);
        length = 1.0f;
    }

    float const x = neighbour->GetPositionX() + dx / length * SOCCOTHRATES_SPREAD_SAFE_DISTANCE;
    float const y = neighbour->GetPositionY() + dy / length * SOCCOTHRATES_SPREAD_SAFE_DISTANCE;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);
    if (!bot->IsWithinLOS(x, y, z, true))
        return false;

    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    if (moved)
        m_lastSpreadTime = WorldTimer::getMSTime();
    sLog.outString("[ArcatrazAI] bot=%s mechanic=soccothrates_ranged_spread phase=move neighbour=%s destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), neighbour->GetName(), x, y, z, moved ? 1u : 0u);
    return moved;
}

bool GargantuanAbyssalMeteorStackAction::isUseful()
{
    Unit* abyssal = FindGargantuanAbyssal(ai);
    return IsGargantuanMeteorCasting(abyssal);
}

bool GargantuanAbyssalMeteorStackAction::Execute(Event&)
{
    Unit* abyssal = FindGargantuanAbyssal(ai);
    Player* anchor = FindGargantuanMeteorStackAnchor(ai);
    if (!IsGargantuanMeteorCasting(abyssal) || !anchor)
        return false;

    float const distance = sServerFacade.GetDistance2d(bot, anchor);
    if (distance <= GARGANTUAN_METEOR_STACK_DISTANCE)
        return true;

    // The stack is a short reaction to the live cast. Interrupt any normal
    // cast so the bot begins moving before the split-damage impact resolves.
    ai->InterruptSpell();
    bool const moved = MoveTo(anchor, GARGANTUAN_METEOR_STACK_DISTANCE);
    sLog.outString("[ArcatrazAI] bot=%s mechanic=gargantuan_abyssal_meteor phase=stack anchor=%s distance=%.2f move=%u",
        bot->GetName(), anchor->GetName(), distance, moved ? 1u : 0u);
    return moved;
}

bool ArcatrazSentinelRetreatAction::isUseful()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) &&
        !ai->IsStateActive(BotState::BOT_STATE_NON_COMBAT))
        return false;

    if (!sServerFacade.IsAlive(bot))
        return false;

    Unit* sentinel = FindNearestDestroyedSentinel(ai, DESTROYED_SENTINEL_DANGER_DISTANCE);
    if (!sentinel)
        return false;

    // A real (non-bot) player is the safest retreat anchor: they are outside
    // the fight and the bot can drop combat by reaching them.
    Player* master = ai->GetMaster();
    return master && master != bot && !master->GetPlayerbotAI() && sServerFacade.IsAlive(master) &&
           bot->GetMapId() == master->GetMapId();
}

bool ArcatrazSentinelRetreatAction::Execute(Event&)
{
    // Throttle repeated dispatch while the bot is still closing the distance.
    uint32 const now = WorldTimer::getMSTime();
    if (now - m_lastRetreatTime < RETREAT_COOLDOWN_MS)
        return true;
    m_lastRetreatTime = now;

    Unit* sentinel = FindNearestDestroyedSentinel(ai, DESTROYED_SENTINEL_DANGER_DISTANCE);
    if (!sentinel)
        return true;

    // If the bot had "stay" active in non-combat (e.g. from an earlier rtsc go),
    // return to "follow" so it does not stay inside or walk back into the
    // Destroyed Sentinel's Energy Discharge after combat ends.
    if (ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT))
        ai->ChangeStrategy("+follow,-passive,-stay,-wander", BotState::BOT_STATE_NON_COMBAT);

    // Stop attacking (there is nothing targetable) and cancel any cast so the
    // bot actually moves instead of standing in the lightning.
    bot->AttackStop();
    ai->InterruptSpell();

    Player* master = ai->GetMaster();
    if (!master || master == bot || !sServerFacade.IsAlive(master))
        return false;

    float const distance = sServerFacade.GetDistance2d(bot, sentinel);

    // Keep walking toward the player until safely outside the discharge radius.
    bool const moved = (distance <= DESTROYED_SENTINEL_SAFE_DISTANCE) ? MoveNear(master, 5.0f) : true;
    sLog.outString("[ArcatrazAI] bot=%s mechanic=destroyed_sentinel phase=retreat distance=%.2f move=%u",
        bot->GetName(), distance, moved ? 1u : 0u);
    return moved;
}
