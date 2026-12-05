#include "playerbot/playerbot.h"
#include "MogorDungeonActions.h"
#include "playerbot/strategy/generic/MogorDungeonHelpers.h"

using namespace ai;
using namespace ai::Mogor;

bool MogorEnableFightStrategyAction::Execute(Event& event)
{
    bool const result = ChangeAllStrategyAction::Execute(event);
    sLog.outString("[MogorAI] bot=%s event=strategy_enabled map=%u zone=%u result=%u",
        bot->GetName(), bot->GetMapId(), bot->GetZoneId(), result ? 1u : 0u);
    return result;
}

bool MogorDisableFightStrategyAction::Execute(Event& event)
{
    bool const result = ChangeAllStrategyAction::Execute(event);
    sLog.outString("[MogorAI] bot=%s event=strategy_disabled map=%u zone=%u result=%u",
        bot->GetName(), bot->GetMapId(), bot->GetZoneId(), result ? 1u : 0u);
    return result;
}

bool MogorMoveOutOfChainLightningAction::Execute(Event& /*event*/)
{
    Unit* mogor = FindCreature(ai, NPC_MOGOR);
    if (!mogor)
    {
        sLog.outString("[MogorAI] bot=%s event=move_failed reason=mogor_not_found", bot->GetName());
        return false;
    }

    Unit* chainTarget = GetChainLightningTarget(mogor);
    if (!chainTarget)
    {
        sLog.outString("[MogorAI] bot=%s event=move_cancelled reason=cast_or_target_missing", bot->GetName());
        return false;
    }

    float const currentDistance = GetDistanceToChainTarget(bot, chainTarget);
    if (currentDistance < 0.0f || currentDistance >= MOGOR_CHAIN_LIGHTNING_SPREAD_RADIUS ||
        chainTarget->GetObjectGuid() == bot->GetObjectGuid())
    {
        sLog.outString("[MogorAI] bot=%s event=move_cancelled target=%s distance=%.2f reason=no_longer_in_danger",
            bot->GetName(), chainTarget->GetName(), currentDistance);
        return false;
    }

    // Interrupt any cast so the bot can move out and spread out.
    ai->InterruptSpell();

    // Move radially away from the selected Chain Lightning target. This makes a
    // following healer leave the tank instead of choosing another nearby group member.
    float repulsionX = bot->GetPositionX() - chainTarget->GetPositionX();
    float repulsionY = bot->GetPositionY() - chainTarget->GetPositionY();

    // Normalise the repulsion direction and choose the configured safe distance.
    const float magnitude = sqrt(repulsionX * repulsionX + repulsionY * repulsionY);
    if (magnitude < 0.01f)
    {
        // Exact overlap: use Mogor as a stable fallback direction.
        repulsionX = bot->GetPositionX() - mogor->GetPositionX();
        repulsionY = bot->GetPositionY() - mogor->GetPositionY();
    }

    const float finalMagnitude = sqrt(repulsionX * repulsionX + repulsionY * repulsionY);
    if (finalMagnitude < 0.01f)
    {
        sLog.outString("[MogorAI] bot=%s event=move_failed target=%s reason=no_escape_vector",
            bot->GetName(), chainTarget->GetName());
        return false;
    }

    // Destination is measured from the cast target, guaranteeing the bot ends
    // outside the safety radius rather than merely moving a fixed amount.
    const float targetX = chainTarget->GetPositionX() +
        (repulsionX / finalMagnitude) * MOGOR_CHAIN_LIGHTNING_SAFE_DISTANCE;
    const float targetY = chainTarget->GetPositionY() +
        (repulsionY / finalMagnitude) * MOGOR_CHAIN_LIGHTNING_SAFE_DISTANCE;
    const float targetZ = bot->GetPositionZ();

    sLog.outString("[MogorAI] bot=%s event=move_attempt chain_target=%s from_distance=%.2f destination=(%.2f,%.2f,%.2f) safe_distance=%.2f",
        bot->GetName(), chainTarget->GetName(), currentDistance, targetX, targetY, targetZ,
        MOGOR_CHAIN_LIGHTNING_SAFE_DISTANCE);

    bool const moved = MoveTo(bot->GetMapId(), targetX, targetY, targetZ, false, false, false, true);
    sLog.outString("[MogorAI] bot=%s event=move_result chain_target=%s result=%s",
        bot->GetName(), chainTarget->GetName(), moved ? "accepted" : "rejected");
    return moved;
}
