
#include "playerbot.h"
#include "FleeManager.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "Groups/Group.h"
#include "strategy/values/MoveStyleValue.h"
#include "playerbot/ServerFacade.h"

using namespace ai;

void FleeManager::calculateDistanceToCreatures(FleePoint *point)
{
    point->minDistance = -1.0f;
    point->sumDistance = 0.0f;
    std::list<ObjectGuid> units = *bot->GetPlayerbotAI()->GetAiObjectContext()->GetValue<std::list<ObjectGuid> >("possible targets no los");
	for (std::list<ObjectGuid>::iterator i = units.begin(); i != units.end(); ++i)
    {
		Unit* unit = bot->GetPlayerbotAI()->GetUnit(*i);
		if (!unit)
		    continue;

        // do not count non-LOS mobs
        if (!unit->IsWithinLOS(point->x, point->y, point->z + unit->GetCollisionHeight(), true))
            continue;

		float d = sServerFacade.GetDistance2d(unit, point->x, point->y);
        point->sumDistance += d;
        if (point->minDistance < 0 || point->minDistance > d) point->minDistance = d;
    }
}

bool FleeManager::isUnpulledHostile(Unit* unit) const
{
    if (!unit || !unit->IsCreature() || unit == bot->GetPlayerbotAI()->GetAiObjectContext()->GetValue<Unit*>("current target")->Get())
        return false;

    Creature* creature = static_cast<Creature*>(unit);
    if (creature->IsPet() || creature->IsTotem() || creature->HasCharmer() || !creature->CanAttackOnSight(bot))
        return false;

    Group* group = bot->GetGroup();
    if (!group)
        return !creature->IsInCombat() && !creature->GetVictim();

    for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
    {
        Player* member = reference->getSource();
        if (!member || !member->IsAlive() || member->GetMapId() != bot->GetMapId())
            continue;

        if (creature->GetVictim() == member || creature->getThreatManager().getThreat(member) > 0.0f)
            return false;

        if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
        {
            Unit* memberTarget = memberAi->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
            if (memberTarget && memberTarget->GetObjectGuid() == creature->GetObjectGuid())
                return false;
        }
    }

    return true;
}

bool FleeManager::isRouteSafeFromUnpulledHostiles(float x, float y, float z) const
{
    std::list<ObjectGuid> const units = bot->GetPlayerbotAI()->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get();
    float const startX = startPosition.getX();
    float const startY = startPosition.getY();
    bool const inDungeonOrRaid = bot->GetMap()->IsDungeon() || bot->GetMap()->IsRaid();
    float const safetyMargin = inDungeonOrRaid ? 8.0f : 4.0f;
    uint8 const routeSamples = 8;

    for (ObjectGuid const& guid : units)
    {
        Unit* unit = bot->GetPlayerbotAI()->GetUnit(guid);
        if (!isUnpulledHostile(unit))
            continue;

        float const dangerRadius = unit->GetAttackDistance(bot) + safetyMargin;
        for (uint8 sample = 1; sample <= routeSamples; ++sample)
        {
            float const progress = float(sample) / float(routeSamples);
            float const sampleX = startX + (x - startX) * progress;
            float const sampleY = startY + (y - startY) * progress;
            if (sServerFacade.GetDistance2d(unit, sampleX, sampleY) <= dangerRadius)
                return false;
        }

        // Destination safety check: never move closer to an unpulled hostile that is nearby
        float const startDist = sServerFacade.GetDistance2d(unit, startX, startY);
        float const destDist = sServerFacade.GetDistance2d(unit, x, y);
        if (destDist <= dangerRadius + 4.0f)
            return false;

        if (destDist < startDist && startDist <= dangerRadius + 10.0f)
            return false;
    }

    return true;
}

bool intersectsOri(float angle, std::list<float>& angles, float angleIncrement)
{
    for (std::list<float>::iterator i = angles.begin(); i != angles.end(); ++i)
    {
        float ori = *i;
        if (abs(angle - ori) < angleIncrement) return true;
    }

    return false;
}

void FleeManager::calculatePossibleDestinations(std::list<FleePoint*> &points)
{
    PlayerbotAI* ai = bot->GetPlayerbotAI();
    Unit *target = *ai->GetAiObjectContext()->GetValue<Unit*>("current target");
    bool const isHealer = ai->IsHeal(bot);
    bool const isRanged = ai->IsRanged(bot);
    Player* const master = ai->GetMaster();

    float botPosX = startPosition.getX();
    float botPosY = startPosition.getY();
    float botPosZ = startPosition.getZ();
    
    FleePoint start(bot->GetPlayerbotAI(), botPosX, botPosY, botPosZ);
    calculateDistanceToCreatures(&start);

    std::list<float> enemyOri;
    std::list<ObjectGuid> units = *bot->GetPlayerbotAI()->GetAiObjectContext()->GetValue<std::list<ObjectGuid> >("possible targets no los");
    for (std::list<ObjectGuid>::iterator i = units.begin(); i != units.end(); ++i)
    {
        Unit* unit = bot->GetPlayerbotAI()->GetUnit(*i);
        if (!unit)
            continue;

        float ori = bot->GetAngle(unit);
        enemyOri.push_back(ori);
    }

    float distIncrement = std::max(sPlayerbotAIConfig.followDistance, (maxAllowedDistance - sPlayerbotAIConfig.tooCloseDistance) / 10.0f);
    for (float dist = maxAllowedDistance; dist >= sPlayerbotAIConfig.tooCloseDistance; dist -= distIncrement)
    {
        float angleIncrement = std::max(M_PI / 20, M_PI / 4 / (1.0 + dist - sPlayerbotAIConfig.tooCloseDistance));
        for (float add = 0.0f; add < M_PI / 4 + angleIncrement; add += angleIncrement)
        {
            for (float angle = add; angle < add + 2 * M_PI_F + angleIncrement; angle += M_PI_F / 4)
            {
                if (intersectsOri(angle, enemyOri, angleIncrement)) continue;

                float x = botPosX + cos(angle) * dist, y = botPosY + sin(angle) * dist, z = botPosZ + CONTACT_DISTANCE;
                if (MoveStyleValue::CheckForEdges(bot->GetPlayerbotAI()) && isTooCloseToEdge(x, y, z, angle)) continue;

                if (forceMaxDistance && sServerFacade.IsDistanceLessThan(sServerFacade.GetDistance2d(bot, x, y), maxAllowedDistance - sPlayerbotAIConfig.tooCloseDistance))
                    continue;

                bot->UpdateAllowedPositionZ(x, y, z);

                const TerrainInfo* terrain = startPosition.getTerrain();
                if (terrain && terrain->IsInWater(x, y, z))
                    continue;

                if (!bot->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true) || (target && !target->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true)))
                    continue;

                if (!isRouteSafeFromUnpulledHostiles(x, y, z))
                    continue;

                if (isHealer)
                {
                    float const maxHealDistance = std::max(25.0f, ai->GetRange("heal") - 5.0f);
                    if (master && master->IsAlive() && master->GetMapId() == bot->GetMapId())
                    {
                        if (sServerFacade.GetDistance2d(master, x, y) > maxHealDistance || !master->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true))
                            continue;
                    }

                    Group* group = bot->GetGroup();
                    if (group)
                    {
                        Player* tank = nullptr;
                        for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
                        {
                            Player* member = gref->getSource();
                            if (member && member->IsAlive() && member->GetMapId() == bot->GetMapId() && ai->IsTank(member))
                            {
                                tank = member;
                                break;
                            }
                        }
                        if (tank && tank != master)
                        {
                            if (sServerFacade.GetDistance2d(tank, x, y) > maxHealDistance || !tank->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true))
                                continue;
                        }
                    }
                }
                else if (isRanged)
                {
                    float const maxSpellDistance = ai->GetRange("spell");
                    // Ranged DPS must not flee beyond spell range of their target
                    if (target && sServerFacade.GetDistance2d(target, x, y) > maxSpellDistance)
                        continue;

                    // In group, stay within spell range and LoS of tank and master
                    if (master && master->IsAlive() && master->GetMapId() == bot->GetMapId())
                    {
                        if (sServerFacade.GetDistance2d(master, x, y) > maxSpellDistance + 5.0f || !master->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true))
                            continue;
                    }

                    Group* group = bot->GetGroup();
                    if (group)
                    {
                        Player* tank = nullptr;
                        for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
                        {
                            Player* member = gref->getSource();
                            if (member && member->IsAlive() && member->GetMapId() == bot->GetMapId() && ai->IsTank(member))
                            {
                                tank = member;
                                break;
                            }
                        }
                        if (tank && tank != master)
                        {
                            if (sServerFacade.GetDistance2d(tank, x, y) > maxSpellDistance + 5.0f || !tank->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true))
                                continue;
                        }
                    }
                }

                FleePoint *point = new FleePoint(bot->GetPlayerbotAI(), x, y, z);
                calculateDistanceToCreatures(point);

                bool improvesSafety = sServerFacade.IsDistanceGreaterOrEqualThan(point->minDistance - start.minDistance, sPlayerbotAIConfig.followDistance);
                if (isHealer && target)
                {
                    float const startTargetDistance = sServerFacade.GetDistance2d(target, botPosX, botPosY);
                    float const pointTargetDistance = sServerFacade.GetDistance2d(target, x, y);
                    improvesSafety = pointTargetDistance >= startTargetDistance + 1.0f;
                }
                else if (isRanged && target)
                {
                    float const startTargetDistance = sServerFacade.GetDistance2d(target, botPosX, botPosY);
                    float const pointTargetDistance = sServerFacade.GetDistance2d(target, x, y);
                    improvesSafety = pointTargetDistance >= startTargetDistance + 1.0f && pointTargetDistance <= ai->GetRange("spell");
                }

                if (improvesSafety)
                    points.push_back(point);
                else
                    delete point;
            }
        }
	}
}

bool FleeManager::isTooCloseToEdge(float x, float y, float z, float angle)
{
    Map* map = bot->GetMap();
    const TerrainInfo* terrain = map->GetTerrain();
    for (double a = angle; a <= angle + 2*M_PI; a += M_PI / 4)
    {
        float dist = sPlayerbotAIConfig.followDistance;
        float tx = x + cos(a) * dist;
        float ty = y + sin(a) * dist;
        float tz = z;
        bot->UpdateAllowedPositionZ(tx, ty, tz);

        if (terrain && terrain->IsInWater(tx, ty, tz))
            return true;

        if (!bot->IsWithinLOS(tx, ty, tz))
            return true;
    }

    return false;
}

void FleeManager::cleanup(std::list<FleePoint*> &points)
{
	for (std::list<FleePoint*>::iterator i = points.begin(); i != points.end(); i++)
    {
		FleePoint* point = *i;
		delete point;
	}
	points.clear();
}

bool FleeManager::isBetterThan(FleePoint* point, FleePoint* other)
{
    return point->sumDistance - other->sumDistance > 0;
}

FleePoint* FleeManager::selectOptimalDestination(std::list<FleePoint*> &points)
{
	FleePoint* best = NULL;
	for (std::list<FleePoint*>::iterator i = points.begin(); i != points.end(); i++)
    {
		FleePoint* point = *i;
        if (!best || isBetterThan(point, best))
            best = point;
	}

	return best;
}

bool FleeManager::CalculateDestination(float* rx, float* ry, float* rz)
{
    std::list<FleePoint*> points;
	calculatePossibleDestinations(points);

    FleePoint* point = selectOptimalDestination(points);
    if (!point)
    {
        cleanup(points);
        return false;
    }

	*rx = point->x;
	*ry = point->y;
	*rz = point->z;

    cleanup(points);
	return true;
}

bool FleeManager::isUseful()
{
    // If the bot is a victim of an aoe attack it should move no matter the target attack distance
    bool const inAoe = bot->GetPlayerbotAI()->GetAiObjectContext()->GetValue<bool>("has area debuff", "self target")->Get();
    if (!inAoe)
    {
        PlayerbotAI* ai = bot->GetPlayerbotAI();
        bool const isHealer = ai->IsHeal(bot);
        bool const isRanged = ai->IsRanged(bot);
        // Ranged DPS maintain 15yd standoff; Healers maintain 10yd standoff.
        float const safeDistance = isRanged ? 15.0f : (isHealer ? 10.0f : 0.0f);

        std::list<ObjectGuid> units = *bot->GetPlayerbotAI()->GetAiObjectContext()->GetValue<std::list<ObjectGuid> >("possible targets no los");
        for (std::list<ObjectGuid>::iterator i = units.begin(); i != units.end(); ++i)
        {
            Unit* unit = bot->GetPlayerbotAI()->GetUnit(*i);
            if (unit)
            {
                float const distanceSquared = startPosition.sqDistance(WorldPosition(unit));
                float attackDistance = unit->GetAttackDistance(bot);
                if (safeDistance > attackDistance)
                    attackDistance = safeDistance;
                float attackDistanceSquared = attackDistance * attackDistance;
                if (distanceSquared < attackDistanceSquared)
                {
                    return true;
                }

                //float d = sServerFacade.GetDistance2d(unit, bot);
                //if (sServerFacade.IsDistanceLessThan(d, sPlayerbotAIConfig.aggroDistance)) return true;
            }
        }

        return false;
    }

    return true;
}
