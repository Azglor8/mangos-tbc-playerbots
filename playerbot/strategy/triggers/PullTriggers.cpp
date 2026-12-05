
#include "playerbot/playerbot.h"
#include "playerbot/strategy/Action.h"
#include "playerbot/strategy/generic/PullStrategy.h"
#include "PullTriggers.h"
#include "playerbot/strategy/values/PositionValue.h"

using namespace ai;

bool PullStartTrigger::IsActive()
{
    const PullStrategy* strategy = PullStrategy::Get(ai);
    return strategy && strategy->IsPullPendingToStart();
}

bool PullEndTrigger::IsActive()
{
    PullStrategy* strategy = PullStrategy::Get(ai);
    if (strategy && strategy->HasPullStarted())
    {
        Unit* target = strategy->GetTarget();

        // A requested pull unit that died or vanished must not freeze the
        // tank until the pull timeout. Redirect the request to the nearest
        // valid living hostile once; only end the pull outright when the
        // stored unit is gone entirely and nothing can be recovered. A dead
        // but still present target with no replacement falls through to the
        // normal success checks below (which end the pull at melee range).
        if (!target || !target->IsAlive() || !target->IsInWorld())
        {
            Unit* fallback = strategy->ResolveLiveFallbackTarget(PullStrategy::GetFallbackSearchRange());
            if (fallback)
            {
                strategy->RequestPull(fallback);
                return false;
            }

            if (!target || !target->IsInWorld())
                return true;
        }

        if (target)
        {
            // Check if the pull is taking too long
            const time_t secondsSincePullStarted = time(0) - strategy->GetPullStartTime();
            if (secondsSincePullStarted >= strategy->GetMaxPullTime())
            {
                return true;
            }
            else
            {
                float distanceToPullTarget = target->GetDistance(ai->GetBot());
                // sometimes creatures can reach slightly more than normal attack distance
                float creatureMeleeRange = ATTACK_DISTANCE + BASE_MELEERANGE_OFFSET + 1;

                // If the pull target is already in combat with someone else,
                // ReturnToPullPositionAction::isPossible() refuses to move back
                // (it requires target->GetTarget() == bot). End the pull
                // immediately instead of deadlocking on pull-back distance so
                // the tank can taunt and rescue.
                if (target->IsInCombat() && target->GetTarget() && target->GetTarget() != bot)
                    return true;

                if (secondsSincePullStarted >= 10 && target->GetTarget() != bot)
                    return true;

                if (distanceToPullTarget <= creatureMeleeRange || (target->IsNonMeleeSpellCasted(true) && target->IsInCombat()) || (ai->IsRanged(bot) && distanceToPullTarget <= ai->GetRange("spell")))
                {
                    if (ai->HasStrategy("pull back", BotState::BOT_STATE_COMBAT))
                    {
                        PositionMap& posMap = AI_VALUE(PositionMap&, "position");
                        PositionEntry pullPosition = posMap["pull"];
                        if (pullPosition.isSet())
                        {
                            distanceToPullTarget = bot->GetDistance(pullPosition.x, pullPosition.y, pullPosition.z);
                            return distanceToPullTarget <= ai->GetRange("follow");
                        }
                    }

                    // Check if the pulled target has approached the bot
                    return true;
                }
            }
        }
    }

    return false;
}
