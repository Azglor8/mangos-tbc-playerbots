#include "playerbot/playerbot.h"
#include "MurmurDungeonTriggers.h"
#include "playerbot/strategy/generic/MurmurDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::Murmur;

MurmurStartFightTrigger::MurmurStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start murmur fight", 1) {}
bool MurmurStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("murmur", BotState::BOT_STATE_COMBAT) &&
        ai->IsStateActive(BotState::BOT_STATE_COMBAT) && FindBoss(ai);
}

MurmurEndFightTrigger::MurmurEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end murmur fight", 3) {}
bool MurmurEndFightTrigger::IsActive()
{
    return ai->HasStrategy("murmur", BotState::BOT_STATE_COMBAT) &&
        (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !FindBoss(ai));
}

MurmurSonicBoomTrigger::MurmurSonicBoomTrigger(PlayerbotAI* ai) : Trigger(ai, "murmur sonic boom", 1) {}
bool MurmurSonicBoomTrigger::IsActive()
{
    Unit* murmur = FindBoss(ai);
    if (!IsCastingSonicBoom(murmur))
        return false;

    float const distance = sServerFacade.GetDistance2d(bot, murmur);
    bool const danger = distance < SONIC_BOOM_DANGER_DISTANCE;
    // Sonic Boom lasts long enough for a few evaluations. This narrow record is
    // deliberately limited to the cast window and identifies a missed bot before
    // its normal combat movement can obscure the cause.
    sLog.outString("[MurmurAI] bot=%s phase=sonic_boom_trigger distance=%.2f threshold=%.2f result=%s",
        bot->GetName(), distance, SONIC_BOOM_DANGER_DISTANCE, danger ? "queue_escape" : "already_safe");
    return danger;
}

MurmurTouchDangerTrigger::MurmurTouchDangerTrigger(PlayerbotAI* ai) : Trigger(ai, "murmur touch danger", 1) {}
bool MurmurTouchDangerTrigger::IsActive()
{
    Player* carrier = FindTouchCarrier(bot);
    // The carrier holds its normal position. Moving it repeatedly can send a
    // tank or melee bot progressively farther from Murmur. Only nearby group
    // members need to create local spacing around the carrier.
    return carrier && carrier != bot &&
        sServerFacade.GetDistance2d(bot, carrier) < TOUCH_SPREAD_DISTANCE;
}
