
#include "playerbot/playerbot.h"
#include "RTSCStrategy.h"

using namespace ai;

void RTSCSJumptrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "rtsc jump active",
        NextAction::array(0, new NextAction("jump::rtsc", ACTION_MOVE), NULL)));
}

void RTSCMoveStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Above healing and attacking, below chat commands and boss escapes.
    triggers.push_back(new TriggerNode(
        "rtsc active move",
        NextAction::array(0, new NextAction("rtsc active move", ACTION_EMERGENCY + 5), NULL)));
}

void RTSCMoveStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitCombatTriggers(triggers);
}
