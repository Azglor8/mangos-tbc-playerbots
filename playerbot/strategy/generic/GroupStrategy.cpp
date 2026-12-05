
#include "playerbot/playerbot.h"
#include "GroupStrategy.h"
#include "playerbot/strategy/actions/PullCcActions.h"

using namespace ai;

void GroupStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    // GroupStrategy overrides NonCombatStrategy's trigger initializer, so the
    // generic PullCC retry must be registered here as well. This keeps the
    // elected controller casting while the marked pack is still out of combat.
    triggers.push_back(new TriggerNode(
        "pullcc retry",
        NextAction::array(0, new NextAction("pullcc retry", ACTION_EMERGENCY + 10), NULL)));

    triggers.push_back(new TriggerNode(
        "pullhunter retry",
        NextAction::array(0, new NextAction("pullhunter retry", ACTION_EMERGENCY + 10), NULL)));

    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("invite nearby", 4.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "random",
        NextAction::array(0, new NextAction("invite guild", 4.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "seldom",
        NextAction::array(0, new NextAction("leave far away", 4.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leader is afk",
        NextAction::array(0, new NextAction("leave far away", 4.0f), NULL)));

    /*triggers.push_back(new TriggerNode(
        "seldom",
        NextAction::array(0, new NextAction("reset instances", 1.0f), NULL)));*/
}

void GroupStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "seldom",
        NextAction::array(0, new NextAction("leave far away", 4.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leader is afk",
        NextAction::array(0, new NextAction("leave far away", 4.0f), NULL)));
}
