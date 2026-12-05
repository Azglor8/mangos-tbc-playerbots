
#include "playerbot/playerbot.h"
#include "FollowMasterStrategy.h"

using namespace ai;

void FollowMasterStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    // Before:
    // (no staged travel; a far bot without Outland flight-point knowledge could
    //  produce no travel-graph route at all and stand still - Cish, 2026-09-07)
    //
    // Staged Outland travel (2026-09-07): far party bot + real master in the
    // Outland overworld -> stage in Shattrath and taxi toward the player.
    // Sits above follow so it wins the tick when its trigger fires.
    triggers.push_back(new TriggerNode(
        "staged outland travel",
        NextAction::array(0, new NextAction("staged outland travel", ACTION_HIGH + 5), NULL)));

    triggers.push_back(new TriggerNode(
        "out of free move range",
        NextAction::array(0, new NextAction("check mount state", ACTION_HIGH), new NextAction("follow", ACTION_HIGH), NULL)));

    triggers.push_back(new TriggerNode(
        "update follow",
        NextAction::array(0, new NextAction("follow", ACTION_IDLE), NULL)));
}

void FollowMasterStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Before:
    // InitNonCombatTriggers(triggers);
    //
    // Do NOT call InitNonCombatTriggers here. Non-combat follow triggers
    // ("out of free move range", "update follow") fire at close range (<10y)
    // and would break normal combat positioning.
    // During combat, follow/retreat to master is only active when far away
    // (>= 200 yards) and outside of dungeons via "party retreat".
    triggers.push_back(new TriggerNode(
        "party retreat",
        NextAction::array(0, new NextAction("party flee to master", ACTION_EMERGENCY + 5), NULL)));
}

void FollowMasterStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void FollowMasterStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "stop follow",
        NextAction::array(0, new NextAction("stop follow", ACTION_PASSTROUGH), NULL)));
}

void FollowMasterStrategy::OnStrategyAdded(BotState state)
{
    if (state == BotState::BOT_STATE_NON_COMBAT)
    {
        ai->ChangeStrategy("+" + getName(), BotState::BOT_STATE_COMBAT);
    }

    if (state != BotState::BOT_STATE_REACTION)
    {
        ai->ChangeStrategy("+" + getName(), BotState::BOT_STATE_REACTION);
    }
}

void FollowMasterStrategy::OnStrategyRemoved(BotState state)
{
    if (state == ai->GetState() && ai->GetBot()->GetMotionMaster()->GetCurrentMovementGeneratorType() == FOLLOW_MOTION_TYPE)
    {
        ai->StopMoving();
    }

    if (state == BotState::BOT_STATE_NON_COMBAT)
    {
        ai->ChangeStrategy("-" + getName(), BotState::BOT_STATE_COMBAT);
    }

    if (state == BotState::BOT_STATE_REACTION)
        return;

    bool hasFollow = false;

    for (uint8 checkState = (uint8)BotState::BOT_STATE_COMBAT; checkState < (uint8)BotState::BOT_STATE_REACTION; checkState++)
    {
        if (ai->HasStrategy(getName(), BotState(checkState)))
        {
            hasFollow = true;
            break;
        }
    }

    if (!hasFollow)
    {
        ai->ChangeStrategy("-" + getName(), BotState::BOT_STATE_REACTION);
    }
}
