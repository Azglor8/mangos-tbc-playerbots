#include "playerbot/playerbot.h"
#include "BotanicaDungeonActions.h"
#include "playerbot/strategy/generic/BotanicaDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::Botanica;

bool ThorngrinEscapeHellfireAction::Execute(Event&)
{
    Unit* thorngrin = FindThorngrin(ai);
    if (!IsCastingHellfire(thorngrin))
        return false;

    float const distance = sServerFacade.GetDistance2d(bot, thorngrin);
    if (distance >= HELLFIRE_DANGER_DISTANCE)
        return false;

    float dx = bot->GetPositionX() - thorngrin->GetPositionX();
    float dy = bot->GetPositionY() - thorngrin->GetPositionY();
    float length = sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        // A deterministic fallback avoids failing when bot and boss positions
        // are effectively identical.
        dx = cos(bot->GetOrientation());
        dy = sin(bot->GetOrientation());
        length = 1.0f;
    }

    float const x = thorngrin->GetPositionX() + dx / length * HELLFIRE_SAFE_DISTANCE;
    float const y = thorngrin->GetPositionY() + dy / length * HELLFIRE_SAFE_DISTANCE;

    ai->InterruptSpell();
    bool const moved = MoveTo(bot->GetMapId(), x, y, bot->GetPositionZ(), false, false, false, true);
    sLog.outString("[BotanicaAI] bot=%s mechanic=thorngrin_hellfire distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), distance, x, y, bot->GetPositionZ(), moved ? 1u : 0u);
    return moved;
}

bool WarpSplinterMaintainDistanceAction::isUseful()
{
    return IsHealerOrRanged(ai) && FindWarpSplinter(ai);
}

bool WarpSplinterMaintainDistanceAction::Execute(Event&)
{
    Unit* warpSplinter = FindWarpSplinter(ai);
    if (!warpSplinter || !IsHealerOrRanged(ai))
        return false;

    float const distance = sServerFacade.GetDistance2d(bot, warpSplinter);
    if (distance >= WARP_SPLINTER_MIN_DISTANCE)
        return false;

    // Reposition radially away from Warp Splinter to a point beyond the 30-yard
    // threshold. The destination is a few yards past the limit so the trigger
    // stops firing once the bot crosses 30 yards, which prevents oscillation
    // around the boundary.
    float dx = bot->GetPositionX() - warpSplinter->GetPositionX();
    float dy = bot->GetPositionY() - warpSplinter->GetPositionY();
    float length = sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        float const angle = frand(0.0f, M_PI_F * 2.0f);
        dx = cos(angle);
        dy = sin(angle);
        length = 1.0f;
    }

    float const x = warpSplinter->GetPositionX() + dx / length * WARP_SPLINTER_SAFE_DISTANCE;
    float const y = warpSplinter->GetPositionY() + dy / length * WARP_SPLINTER_SAFE_DISTANCE;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);

    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    sLog.outString("[BotanicaAI] bot=%s mechanic=warp_splinter_distance distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), distance, x, y, z, moved ? 1u : 0u);
    return moved;
}

bool WarpSplinterAttackTreantAction::isUseful()
{
    return IsDps(ai) && FindTreant(ai);
}

bool WarpSplinterAttackTreantAction::Execute(Event& event)
{
    if (!isUseful())
        return false;

    Unit* treant = FindTreant(ai);
    if (!treant || AI_VALUE(Unit*, "current target") == treant)
        return false;

    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), treant);
    if (attacked)
        sLog.outString("[BotanicaAI] bot=%s mechanic=warp_splinter_treant target=%s guid=%u",
            bot->GetName(), treant->GetName(), treant->GetObjectGuid().GetCounter());
    return attacked;
}

bool WarpSplinterTankBossAction::Execute(Event& event)
{
    if (!PlayerbotAI::IsTank(bot))
        return false;

    Unit* warpSplinter = FindWarpSplinter(ai);
    if (!warpSplinter || AI_VALUE(Unit*, "current target") == warpSplinter)
        return false;

    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), warpSplinter);
    if (attacked)
        sLog.outString("[BotanicaAI] bot=%s mechanic=warp_splinter_tank target=%s guid=%u",
            bot->GetName(), warpSplinter->GetName(), warpSplinter->GetObjectGuid().GetCounter());
    return attacked;
}
