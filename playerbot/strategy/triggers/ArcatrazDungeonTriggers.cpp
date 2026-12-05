#include "playerbot/playerbot.h"
#include "ArcatrazDungeonTriggers.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/generic/ArcatrazDungeonHelpers.h"

using namespace ai;
using namespace ai::Arcatraz;

ZerekethVoidZoneTrigger::ZerekethVoidZoneTrigger(PlayerbotAI* ai) : Trigger(ai, "zereketh void zone", 1) {}

bool ZerekethVoidZoneTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !FindZereketh(ai))
        return false;

    Unit* zone = FindNearestUnboundVoidZone(ai, VOID_ZONE_DANGER_DISTANCE);
    if (!zone)
        return false;

    // The regular combat/reaction action queue can continue selecting a spell
    // while this trigger remains true.  Void Zones kill stationary casters too
    // quickly for that delayed arbitration, so dispatch the already-registered
    // movement action immediately.  If it cannot move, return true and retain
    // the normal queue as a fallback for the next engine decision.
    bool const moved = ai->DoSpecificAction("zereketh escape void zone", Event("zereketh void zone"), true);
    sLog.outString("[ArcatrazAI] bot=%s mechanic=zereketh_void_zone phase=trigger distance=%.2f result=%s",
        bot->GetName(), sServerFacade.GetDistance2d(bot, zone), moved ? "forced_escape" : "queue_escape_fallback");
    return !moved;
}

ZerekethRangedSpreadTrigger::ZerekethRangedSpreadTrigger(PlayerbotAI* ai) : Trigger(ai, "zereketh ranged spread", 1) {}

bool ZerekethRangedSpreadTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !FindZereketh(ai) || !IsRangedOrHealer(ai, bot))
        return false;

    Player* neighbour = FindNearestRangedOrHealerGroupMember(ai, RANGED_SPREAD_MIN_DISTANCE);
    if (!neighbour)
        return false;

    sLog.outString("[ArcatrazAI] bot=%s mechanic=zereketh_ranged_spread phase=trigger neighbour=%s distance=%.2f result=queue_spread",
        bot->GetName(), neighbour->GetName(), sServerFacade.GetDistance2d(bot, neighbour));
    return true;
}

SoccothratesFelfireTrigger::SoccothratesFelfireTrigger(PlayerbotAI* ai) : Trigger(ai, "soccothrates felfire", 1) {}

bool SoccothratesFelfireTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !FindSoccothrates(ai))
        return false;

    Unit* felfire = FindNearestSoccothratesFelfire(ai, SOCCOTHRATES_FELFIRE_DANGER_DISTANCE);
    if (!felfire)
        return false;

    // Felfire can be placed beneath a stationary healer or ranged DPS. Dispatch
    // immediately so the normal combat action scheduler cannot keep a spell cast
    // alive while the bot remains in the damage area.
    bool const moved = ai->DoSpecificAction("soccothrates escape felfire", Event("soccothrates felfire"), true);
    sLog.outString("[ArcatrazAI] bot=%s mechanic=soccothrates_felfire phase=trigger distance=%.2f result=%s",
        bot->GetName(), sServerFacade.GetDistance2d(bot, felfire), moved ? "forced_escape" : "queue_escape_fallback");
    return !moved;
}

SoccothratesRangedSpreadTrigger::SoccothratesRangedSpreadTrigger(PlayerbotAI* ai) : Trigger(ai, "soccothrates ranged spread", 1) {}

bool SoccothratesRangedSpreadTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !FindSoccothrates(ai) || !IsRangedOrHealer(ai, bot))
        return false;

    Player* neighbour = FindNearestRangedOrHealerGroupMember(ai, SOCCOTHRATES_SPREAD_MIN_DISTANCE);
    if (!neighbour)
        return false;

    sLog.outString("[ArcatrazAI] bot=%s mechanic=soccothrates_ranged_spread phase=trigger neighbour=%s distance=%.2f result=queue_spread",
        bot->GetName(), neighbour->GetName(), sServerFacade.GetDistance2d(bot, neighbour));
    return true;
}

GargantuanAbyssalMeteorTrigger::GargantuanAbyssalMeteorTrigger(PlayerbotAI* ai) : Trigger(ai, "gargantuan abyssal meteor", 1) {}

bool GargantuanAbyssalMeteorTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;

    Unit* abyssal = FindGargantuanAbyssal(ai);
    if (!IsGargantuanMeteorCasting(abyssal))
        return false;

    // Force the movement now instead of relying on the ordinary rotation
    // queue: Meteor's cast is only three seconds and a delayed ranged cast
    // would otherwise leave a player alone inside the ten-yard impact radius.
    bool const moved = ai->DoSpecificAction("gargantuan abyssal stack for meteor", Event("gargantuan abyssal meteor"), true);
    sLog.outString("[ArcatrazAI] bot=%s mechanic=gargantuan_abyssal_meteor phase=trigger anchor=%s result=%s",
        bot->GetName(), FindGargantuanMeteorStackAnchor(ai)->GetName(), moved ? "forced_stack" : "queue_stack_fallback");
    return !moved;
}

ArcatrazSentinelRetreatTrigger::ArcatrazSentinelRetreatTrigger(PlayerbotAI* ai) : Trigger(ai, "arcatraz sentinel retreat", 1) {}

bool ArcatrazSentinelRetreatTrigger::IsActive()
{
    // Active in both combat and non-combat: the Destroyed Sentinel keeps
    // pulsing Energy Discharge even after combat drops, so bots must finish
    // retreating out of its radius.
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) &&
        !ai->IsStateActive(BotState::BOT_STATE_NON_COMBAT))
        return false;

    if (!sServerFacade.IsAlive(bot))
        return false;

    Unit* sentinel = FindNearestDestroyedSentinel(ai, DESTROYED_SENTINEL_DANGER_DISTANCE);
    if (!sentinel)
        return false;

    // The retreat anchors on a real (non-bot) player, matching the action's
    // isUseful().  Without this guard the trigger would fire every combat tick
    // near a Sentinel even when no real player is present.
    Player* master = ai->GetMaster();
    if (!master || master == bot || master->GetPlayerbotAI() || !sServerFacade.IsAlive(master) ||
        bot->GetMapId() != master->GetMapId())
    {
        return false;
    }

    // There is nothing to fight (the source is untargetable), so dispatch the
    // retreat immediately rather than letting ordinary combat actions keep the
    // bot standing in the lightning.
    bool const moved = ai->DoSpecificAction("arcatraz sentinel retreat", Event("arcatraz sentinel retreat"), true);
    sLog.outString("[ArcatrazAI] bot=%s mechanic=destroyed_sentinel phase=trigger distance=%.2f result=%s",
        bot->GetName(), sServerFacade.GetDistance2d(bot, sentinel), moved ? "forced_retreat" : "queue_retreat_fallback");
    return !moved;
}
