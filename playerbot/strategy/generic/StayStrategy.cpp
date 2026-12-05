
#include "playerbot/playerbot.h"
#include "playerbot/strategy/values/PositionValue.h"
#include "StayStrategy.h"

using namespace ai;

NextAction** StayStrategy::GetDefaultNonCombatActions()
{
    return NextAction::array(0, new NextAction("stay", 1.0f), NULL);
}

ai::NextAction** StayStrategy::GetDefaultCombatActions()
{
    return GetDefaultNonCombatActions();
}

void StayStrategy::OnStrategyAdded(BotState state)
{
    if (state == ai->GetState() && ai->GetBot()->GetMotionMaster()->GetCurrentMovementGeneratorType() != IDLE_MOTION_TYPE)
    {
        ai->StopMoving();
    }
}

void StayStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "return to stay position",
        NextAction::array(0, new NextAction("return to stay position", ACTION_NORMAL + 8), NULL)));

    triggers.push_back(new TriggerNode(
        "critical health",
        NextAction::array(0, new NextAction("food", ACTION_NORMAL + 7), NULL)));

    triggers.push_back(new TriggerNode(
        "low health",
        NextAction::array(0, new NextAction("food", ACTION_NORMAL + 6), NULL)));

    triggers.push_back(new TriggerNode(
        "low mana",
        NextAction::array(0, new NextAction("drink", 3.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "medium mana",
        NextAction::array(0, new NextAction("drink", 3.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "should rest drink",
        NextAction::array(0, new NextAction("drink", 2.5f), NULL)));

    triggers.push_back(new TriggerNode(
        "should rest eat",
        NextAction::array(0, new NextAction("food", ACTION_NORMAL + 3), NULL)));
}

void StayStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "return to stay position",
        NextAction::array(0, new NextAction("return to stay position", 1.5f), NULL)));
}

void SitStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode(
        "sit",
        NextAction::array(0, new NextAction("sit", 1.5f), NULL)));
}
