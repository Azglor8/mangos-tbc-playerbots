
#include "playerbot/playerbot.h"
#include "CurrentTargetValue.h"

#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/generic/OutlandWorldBossHelpers.h"
using namespace ai;

Unit* CurrentTargetValue::Get()
{
    if (selection.IsEmpty())
        return NULL;

    Unit* unit = sObjectAccessor.GetUnit(*bot, selection);
    if (!unit || !unit->IsAlive())
    {
        // Never keep a dead or despawned unit selected. A stale corpse
        // target resolved "valid" here, so assist/attack triggers queued
        // switch actions whose isUseful() kept failing against the dead
        // target - the combat loop then produced nothing visible and the
        // bot stood still ignoring commands until it died.
        selection = ObjectGuid();
        return NULL;
    }

    // 2026-11-26 (Doomwalker 20:23:06): AttackAction::IsTargetValid allowed engaged world bosses out to
    // ExplicitAttackDistance (150 yd), but CurrentTargetValue::Get() still dropped them past SightDistance
    // (60 yd). After Overrun carried Doomwalker ~86 yd away, WorldBossCoordinateAction kept firing in
    // ReactionEngine on every tick, freezing CombatEngine for 27 s until Doomwalker walked back in.
    float const maxDist = OutlandWorldBoss::IsEngagedBoss(ai, unit) ?
        sPlayerbotAIConfig.explicitAttackDistance : sPlayerbotAIConfig.sightDistance;
    if (!bot->IsWithinDistInMap(unit, maxDist))
        return NULL;

    return unit;
}

void CurrentTargetValue::Set(Unit* target)
{
    selection = target ? target->GetObjectGuid() : ObjectGuid();
}
