#include "playerbot/playerbot.h"
#include "RampartsDungeonTriggers.h"
#include "playerbot/strategy/generic/RampartsDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::Ramparts;

RampartsStartFightTrigger::RampartsStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start ramparts fight", 1) {}
bool RampartsStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("ramparts", BotState::BOT_STATE_COMBAT) &&
        ai->IsStateActive(BotState::BOT_STATE_COMBAT) && FindBoss(ai);
}

RampartsEndFightTrigger::RampartsEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end ramparts fight", 3) {}
bool RampartsEndFightTrigger::IsActive()
{
    return ai->HasStrategy("ramparts", BotState::BOT_STATE_COMBAT) &&
        (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !FindBoss(ai));
}

RampartsBaneDangerTrigger::RampartsBaneDangerTrigger(PlayerbotAI* ai) : Trigger(ai, "ramparts bane danger", 1) {}
bool RampartsBaneDangerTrigger::IsActive()
{
    // This bot carries the debuff: its pulse damages FRIENDS within 15 yards
    // of itself, so it must create distance from the rest of the group. Use
    // the safe distance (with hysteresis) so a bot that just escaped does not
    // immediately re-trigger while members are 15-17 yards away.
    if (!HasBaneOfTreachery(bot))
        return false;

    Player* nearest = FindNearestOtherGroupMember(bot, BANE_SAFE_DISTANCE);
    if (nearest)
    {
        sLog.outString("[RampartsAI] bot=%s mechanic=bane_of_treachery nearest=%s distance=%.2f result=queue_flee",
            bot->GetName(), nearest->GetName(), bot->GetDistance(nearest, false));
        return true;
    }
    return false;
}

RampartsBaneClusterTrigger::RampartsBaneClusterTrigger(PlayerbotAI* ai) : Trigger(ai, "ramparts bane cluster", 1) {}
bool RampartsBaneClusterTrigger::IsActive()
{
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) &&
        !PlayerbotAI::IsTank(bot) && FindNearestBaneCarrier(bot, BANE_CLUSTER_DISTANCE);
}
