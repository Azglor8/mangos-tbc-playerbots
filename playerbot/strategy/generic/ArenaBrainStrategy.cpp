#include "playerbot/playerbot.h"
#include "ArenaBrainStrategy.h"
#include "playerbot/strategy/Strategy.h"

using namespace ai;

bool ArenaDecisionTrigger::IsActive()
{
    ArenaBrain::Decision decision;
    return finder(ai, decision);
}

bool ArenaDecisionAction::isUseful()
{
    ArenaBrain::Decision decision;
    return finder(ai, decision);
}

bool ArenaDecisionAction::Execute(Event& /*event*/)
{
    ArenaBrain::Decision decision;
    if (!finder(ai, decision))
        return false;
    // 10 Nov 2026: the action keeps the wait of its last move (Action::duration). A cast, or a straight
    // leg below, then put the engine to sleep for that old wait (up to 1.2 s). Start from the react delay;
    // MoveTo and the straight leg set their own wait, a cast bar is waited out by PlayerbotAI::UpdateAI.
    SetDuration(sPlayerbotAIConfig.reactDelay);
    if (!decision.move)
        return ArenaBrain::ExecuteCast(ai, decision, event);
    if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT))
    {
        ArenaBrain::Log(ai, "attempt", std::string("kind=") + event + ";result=movement_blocked;to=" +
            std::to_string(decision.x) + "," + std::to_string(decision.y) + "," + std::to_string(decision.z) +
            ";rooted=" + (bot->hasUnitState(UNIT_STAT_ROOT) ? "1" : "0"));
        return false;
    }
    // 7 Nov 2026 (Lessons L4): no navmesh route starts from the bot's spot; the straight leg was checked
    // (walkable, LoS at knee height, healer lane, melee clearance) by the finder. Native spline, no path.
    if (decision.direct)
    {
        if (bot->IsNonMeleeSpellCasted(false, false, true)) bot->InterruptNonMeleeSpells(false);
        ai->StopMoving();
        // Before: always one straight MovePoint leg.
        // 9 Nov 2026 (P18 drop): stepping off a raised edge runs to the edge, a point beyond it, then the landing.
        if (decision.viaCount > 0)
        {
            std::vector<G3D::Vector3> points;
            points.push_back(G3D::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()));
            for (int i = 0; i < decision.viaCount && i < 2; ++i)
                points.push_back(G3D::Vector3(decision.via[i][0], decision.via[i][1], decision.via[i][2]));
            points.push_back(G3D::Vector3(decision.x, decision.y, decision.z));
            bot->GetMotionMaster()->MovePath(points, FORCED_MOVEMENT_RUN, false, false);
        }
        else
            bot->GetMotionMaster()->MovePoint(0, decision.x, decision.y, decision.z, FORCED_MOVEMENT_RUN, false);
        WaitForReach(bot->GetDistance(decision.x, decision.y, decision.z)); // capped by ArenaBrain.MoveWaitMs
        ArenaBrain::OnMoved(ai, decision, event, hold);
        return true;
    }
    if (!MoveTo(bot->GetMapId(), decision.x, decision.y, decision.z))
    {
        ArenaBrain::Log(ai, "attempt", std::string("kind=") + event + ";result=path_rejected;to=" +
            std::to_string(decision.x) + "," + std::to_string(decision.y) + "," + std::to_string(decision.z));
        return false;
    }
    ArenaBrain::OnMoved(ai, decision, std::string(event) == "cc" ? "cc_chase" : event, hold);
    return true;
}

float ArenaBrainGateMultiplier::GetValue(Action* action)
{
    if (!action) return 1.0f;
    if (ArenaBrain::MutesGenericAction(ai, action->getName())) return 0.0f;
    // P4: lane recovery beats ordinary cover, below emergency survival.
    if (action->getName() == "arena leash" && ArenaBrain::HealingLaneRecoveryNeeded(ai))
        return (static_cast<float>(ACTION_EMERGENCY) - 3.0f) / (static_cast<float>(ACTION_INTERRUPT) + 20.0f);
    if (action->getName() == "arena healer kite" && ArenaBrain::HealerEscapeUrgent(ai)) return 1.3f;
    return 1.0f;
}
