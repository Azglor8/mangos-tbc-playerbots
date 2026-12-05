
#include "playerbot/playerbot.h"
#include "InvalidTargetValue.h"
#include "PossibleAttackTargetsValue.h"
#include "EnemyPlayerValue.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/generic/ArenaBrain.h"

using namespace ai;

bool InvalidTargetValue::Calculate()
{
    Unit* target = AI_VALUE(Unit*, qualifier);
    if (!target || !target->IsInWorld() || target->GetMapId() != bot->GetMapId())
    {
        return true;
    }

    // Arena (2026-10-19): the generic rule below treats stunned, rooted and feared
    // units as invalid (a PvE "don't break CC" rule). In arena that made a rogue
    // AttackStop right after its own Cheap Shot. An enemy arena player stays a
    // valid target unless it is immune or under our team's damage-breakable CC.
    if (qualifier == "current target" && target->IsPlayer() && ArenaBrain::Active(ai))
    {
        if (target->GetObjectGuid() != bot->GetSelectionGuid())
            return true;
        return !ArenaBrain::AttackableEnemy(ai, target);
    }

    Unit* duelTarget = AI_VALUE(Unit*, "duel target");
    if (duelTarget && duelTarget == target)
    {
        return false;
    }

    if (qualifier == "current target")
    {
        if (target->GetObjectGuid() != bot->GetSelectionGuid())
        {
            return true;
        }
    }

    const bool validTarget = PossibleAttackTargetsValue::IsValid(target, bot);
    if (!validTarget)
    {
        // A mind-controlled (or otherwise hostile-flagged) group member is
        // never a valid target even while it is attacking us: disengage
        // (select new target AttackStops) instead of fighting back. Checked
        // before the attackers-list fallback below, which a dominated
        // attacker would otherwise satisfy.
        if (PlayerbotAI::IsGroupMember(bot, target))
            return true;

        std::list<ObjectGuid> attackers = AI_VALUE(std::list<ObjectGuid>, "possible attack targets");
        if (std::find(attackers.begin(), attackers.end(), target->GetObjectGuid()) != attackers.end())
        {
            return false;
        }
    }

    return !validTarget;
}