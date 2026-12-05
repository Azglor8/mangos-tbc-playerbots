#include "playerbot/playerbot.h"
#include "RampartsDungeonActions.h"
#include "playerbot/strategy/generic/RampartsDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::Ramparts;

bool RampartsFleeFromBaneAction::Execute(Event&)
{
    // Re-validate at action time: the debuff may have expired and the nearest
    // member may have moved since the trigger queued the escape.
    if (!HasBaneOfTreachery(bot))
        return false;

    Player* nearest = FindNearestOtherGroupMember(bot, BANE_SAFE_DISTANCE);
    Player* carrier = FindNearestBaneCarrier(bot, BANE_CLUSTER_DISTANCE);
    if (!nearest && !carrier)
        return false;

    // Flee direction away from ALL living members inside the danger band, not
    // just the nearest one: a pure radial escape from the closest player can
    // steer the carrier straight into another member standing on the opposite
    // side (observed: shaman carrying Bane fled 4yd next to the warlock).
    // Sum away-vectors from each member, weighted by proximity so the closest
    // players dominate; normalize, and fall back to away-from-nearest if the
    // vectors cancel out (bot centered in a symmetric ring).
    float dirX = 0.0f, dirY = 0.0f;
    if (carrier)
    {
        dirX = bot->GetPositionX() - carrier->GetPositionX();
        dirY = bot->GetPositionY() - carrier->GetPositionY();
    }
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || member == bot || !member->IsAlive() || member->GetMapId() != bot->GetMapId())
            continue;

        float dx = bot->GetPositionX() - member->GetPositionX();
        float dy = bot->GetPositionY() - member->GetPositionY();
        float const d = sqrt(dx * dx + dy * dy);
        if (d >= BANE_SAFE_DISTANCE || d < 0.01f)
            continue;

        float const weight = (BANE_SAFE_DISTANCE - d) / BANE_SAFE_DISTANCE;
        dirX += (dx / d) * weight;
        dirY += (dy / d) * weight;
    }

    float const dirLength = sqrt(dirX * dirX + dirY * dirY);
    if (dirLength < 0.01f)
    {
        Player* fallback = carrier ? carrier : nearest;
        dirX = bot->GetPositionX() - fallback->GetPositionX();
        dirY = bot->GetPositionY() - fallback->GetPositionY();
    }

    // A fixed destination keeps the escape stable: once everyone is beyond
    // BANE_SAFE_DISTANCE the trigger deactivates, so the bot cannot drift
    // indefinitely for the remainder of the 15-second debuff. The step is
    // large enough (10yd) to clear the whole band in 1-2 moves - small steps
    // left the bot straddling the 15yd pulse radius while allies took ticks.
    float const length = sqrt(dirX * dirX + dirY * dirY);
    float x = bot->GetPositionX();
    float y = bot->GetPositionY();
    if (length >= 0.01f)
    {
        x = bot->GetPositionX() + dirX / length * 10.0f;
        y = bot->GetPositionY() + dirY / length * 10.0f;
    }
    ai->InterruptSpell();
    bool const moved = MoveTo(bot->GetMapId(), x, y, bot->GetPositionZ(), false, false, false, true);
    sLog.outString("[RampartsAI] bot=%s mechanic=bane_of_treachery nearest=%s distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), nearest->GetName(), bot->GetDistance(nearest, false), x, y, bot->GetPositionZ(), moved ? 1u : 0u);
    return moved;
}

bool RampartsFleeFromCarrierAction::Execute(Event&)
{
    // Re-validate: the carrier's debuff may have expired or they may have
    // already moved far enough away since the trigger queued this action.
    Player* carrier = FindNearestBaneCarrier(bot, BANE_CLUSTER_DISTANCE);
    if (!carrier)
        return false;

    // Move directly away from the carrier. A 10-yard step clears the
    // 15-yard pulse radius; BANE_CLUSTER_DISTANCE (18yd) ensures we only flee
    // while in range of the AoE damage pulse (plus safety margin).
    float dx = bot->GetPositionX() - carrier->GetPositionX();
    float dy = bot->GetPositionY() - carrier->GetPositionY();
    float const d = sqrt(dx * dx + dy * dy);
    if (d < 0.01f)
        return false;

    float const stepSize = 10.0f;
    float x = bot->GetPositionX() + (dx / d) * stepSize;
    float y = bot->GetPositionY() + (dy / d) * stepSize;

    ai->InterruptSpell();
    bool const moved = MoveTo(bot->GetMapId(), x, y, bot->GetPositionZ(), false, false, false, true);
    sLog.outString("[RampartsAI] bot=%s mechanic=bane_cluster carrier=%s distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), carrier->GetName(), d, x, y, bot->GetPositionZ(), moved ? 1u : 0u);
    return moved;
}
