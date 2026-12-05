
#include "playerbot/playerbot.h"
#include "AttackerWithoutAuraTargetValue.h"
#include "AoeValues.h"
#include "playerbot/PlayerbotAIConfig.h"

using namespace ai;

Unit* AttackerWithoutAuraTargetValue::Calculate()
{
    std::list<ObjectGuid> attackers = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    float const spellRange = ai->GetRange("spell");

    if (qualifier == "seed of corruption")
    {
        Unit* best = nullptr;
        uint32 bestNeighbors = 0;
        bool bestIsOffTarget = false;
        for (ObjectGuid const& guid : attackers)
        {
            Unit* unit = ai->GetUnit(guid);
            if (!unit || bot->GetDistance(unit) > spellRange || !bot->IsWithinLOSInMap(unit, true))
                continue;
            if (ai->HasAura(qualifier, unit))
                continue;

            uint32 neighbors = 0;
            for (ObjectGuid const& otherGuid : attackers)
            {
                Unit* other = ai->GetUnit(otherGuid);
                if (IsGroupEngagedAoeTarget(ai, other) && unit->GetDistance(other) <= 15.0f)
                    ++neighbors;
            }
            bool const offTarget = (unit != target);
            if (!best || neighbors > bestNeighbors ||
                (neighbors == bestNeighbors && offTarget && !bestIsOffTarget))
            {
                best = unit;
                bestNeighbors = neighbors;
                bestIsOffTarget = offTarget;
            }
        }
        return best;
    }

    for (std::list<ObjectGuid>::iterator i = attackers.begin(); i != attackers.end(); ++i)
    {
        Unit* unit = ai->GetUnit(*i);
        if (!unit || unit == target)
            continue;

        if (bot->GetDistance(unit) > spellRange || !bot->IsWithinLOSInMap(unit, true))
            continue;

        if (!ai->HasAura(qualifier, unit))
            return unit;
    }

    return NULL;
}
