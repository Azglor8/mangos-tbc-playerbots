#include "playerbot/playerbot.h"
#include "MogorDungeonStrategies.h"
#include "playerbot/strategy/actions/MogorDungeonActions.h"

using namespace ai;

void MogorFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // When Mogor is casting Chain Lightning, every non-target bot inside jump
    // range moves away from the primary target. This is an
    // emergency-priority avoidance action so it overrides normal combat movement,
    // and it stops firing once the cast ends.
    //
    // NOTE: The "start mogor fight" bootstrap trigger intentionally does NOT live
    // here. Triggers inside this strategy are only evaluated once the strategy is
    // already active, so enabling it from within itself would never fire. That
    // bootstrap lives in the always-active DungeonStrategy instead.
    triggers.push_back(new TriggerNode(
        "mogor chain lightning",
        NextAction::array(0, new NextAction("mogor move out of chain lightning", 102.0f), NULL)));
}

void MogorFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "end mogor fight",
        NextAction::array(0, new NextAction("disable mogor fight strategy", 100.0f), NULL)));
}

void MogorFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "end mogor fight",
        NextAction::array(0, new NextAction("disable mogor fight strategy", 100.0f), NULL)));
}
