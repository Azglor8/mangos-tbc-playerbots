#include "playerbot/playerbot.h"
#include "BotanicaDungeonTriggers.h"
#include "playerbot/strategy/generic/BotanicaDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::Botanica;

ThorngrinStartFightTrigger::ThorngrinStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start thorngrin fight", 1) {}
bool ThorngrinStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("thorngrin", BotState::BOT_STATE_COMBAT) &&
        ai->IsStateActive(BotState::BOT_STATE_COMBAT) && FindThorngrin(ai);
}

ThorngrinEndFightTrigger::ThorngrinEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end thorngrin fight", 3) {}
bool ThorngrinEndFightTrigger::IsActive()
{
    return ai->HasStrategy("thorngrin", BotState::BOT_STATE_COMBAT) &&
        (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !FindThorngrin(ai));
}

ThorngrinHellfireTrigger::ThorngrinHellfireTrigger(PlayerbotAI* ai) : Trigger(ai, "thorngrin hellfire", 1) {}
bool ThorngrinHellfireTrigger::IsActive()
{
    Unit* thorngrin = FindThorngrin(ai);
    if (!IsCastingHellfire(thorngrin))
        return false;

    float const distance = sServerFacade.GetDistance2d(bot, thorngrin);
    bool const danger = distance < HELLFIRE_DANGER_DISTANCE;
    sLog.outString("[BotanicaAI] bot=%s phase=hellfire_trigger distance=%.2f threshold=%.2f result=%s",
        bot->GetName(), distance, HELLFIRE_DANGER_DISTANCE, danger ? "queue_escape" : "already_safe");
    return danger;
}

WarpSplinterStartFightTrigger::WarpSplinterStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start warp splinter fight", 1) {}
bool WarpSplinterStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("warp splinter", BotState::BOT_STATE_COMBAT) &&
        ai->IsStateActive(BotState::BOT_STATE_COMBAT) && FindWarpSplinter(ai);
}

WarpSplinterEndFightTrigger::WarpSplinterEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end warp splinter fight", 3) {}
bool WarpSplinterEndFightTrigger::IsActive()
{
    return ai->HasStrategy("warp splinter", BotState::BOT_STATE_COMBAT) &&
        (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !FindWarpSplinter(ai));
}

WarpSplinterMaintainDistanceTrigger::WarpSplinterMaintainDistanceTrigger(PlayerbotAI* ai)
    : Trigger(ai, "warp splinter maintain distance", 1) {}
bool WarpSplinterMaintainDistanceTrigger::IsActive()
{
    if (!IsHealerOrRanged(ai) || !ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;

    Unit* warpSplinter = FindWarpSplinter(ai);
    if (!warpSplinter)
        return false;

    float const distance = sServerFacade.GetDistance2d(bot, warpSplinter);
    bool const tooClose = distance < WARP_SPLINTER_MIN_DISTANCE;
    if (tooClose)
        sLog.outString("[BotanicaAI] bot=%s phase=warp_splinter_distance_trigger distance=%.2f threshold=%.2f result=queue_reposition",
            bot->GetName(), distance, WARP_SPLINTER_MIN_DISTANCE);
    return tooClose;
}

WarpSplinterTreantPriorityTrigger::WarpSplinterTreantPriorityTrigger(PlayerbotAI* ai)
    : Trigger(ai, "warp splinter treant priority", 1) {}
bool WarpSplinterTreantPriorityTrigger::IsActive()
{
    if (!IsDps(ai) || !ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;

    Unit* treant = FindTreant(ai);
    if (treant)
        sLog.outString("[BotanicaAI] bot=%s phase=warp_splinter_treant_trigger result=queue_switch",
            bot->GetName());
    return treant != nullptr;
}

WarpSplinterTankBossTrigger::WarpSplinterTankBossTrigger(PlayerbotAI* ai)
    : Trigger(ai, "warp splinter tank boss", 1) {}
bool WarpSplinterTankBossTrigger::IsActive()
{
    Unit* warpSplinter = FindWarpSplinter(ai);
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && PlayerbotAI::IsTank(bot) &&
           warpSplinter && sServerFacade.GetDistance2d(bot, warpSplinter) <= sPlayerbotAIConfig.sightDistance &&
           AI_VALUE(Unit*, "current target") != warpSplinter;
}
