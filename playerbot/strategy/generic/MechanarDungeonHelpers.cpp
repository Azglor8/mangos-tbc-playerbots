#include "playerbot/playerbot.h"
#include "MechanarDungeonHelpers.h"
#include "playerbot/strategy/values/PossibleTargetsValue.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Maps/Map.h"
#include "Entities/DynamicObject.h"
#include "MotionGenerators/PathFinder.h"
#include "Maps/GridMap.h"
#include "Spells/SpellAuras.h"
#include "playerbot/ServerFacade.h"
#include <map>
#include <mutex>
#include <sstream>

using namespace ai;
namespace Kiting = ai::Mechanar::Kiting;

namespace
{
    using Point3 = Mechanar::SepethreaRoutePoint;
    using CellKey = std::pair<int, int>;
    struct ReservedRoute
    {
        std::vector<Kiting::Point> path;
        uint32 issued = 0;
        float speed = 0;
        Kiting::Point progress{0,0};
        uint32 progressTime = 0;
    };
    struct RoomRoutes
    {
        ObjectGuid boss;
        uint32 touched = 0;
        std::map<CellKey, Point3> nodes;
        std::map<std::pair<CellKey, CellKey>, std::vector<Point3>> edges;
        std::map<uint32, ReservedRoute> reservations;
    };
    // Geometry is shared across group members; no world object pointers are retained.
    std::map<uint32, RoomRoutes> sepethreaRooms;
    // Different instances update on different map workers. Hold this lock for
    // the entire use of Room's reference, including idle-entry eviction.
    // Recursive because NeedsEscape calls the frame reader and cleanup helpers.
    std::recursive_mutex sepethreaRoomsMutex;
    RoomRoutes& Room(Player* bot, Mechanar::SepethreaFrame const& frame)
    {
        uint32 now = WorldTimer::getMSTime();
        for (auto it = sepethreaRooms.begin(); it != sepethreaRooms.end(); )
            if (WorldTimer::getMSTimeDiff(it->second.touched, now) > 60000) it = sepethreaRooms.erase(it);
            else ++it;
        RoomRoutes& room = sepethreaRooms[bot->GetInstanceId()];
        if (room.boss != frame.boss) { room = RoomRoutes(); room.boss = frame.boss; }
        room.touched = now;
        return room;
    }
    std::vector<Kiting::Point> Remaining(Player* member, RoomRoutes const& room)
    {
        Kiting::Point current{member->GetPositionX(), member->GetPositionY()};
        auto found = room.reservations.find(member->GetGUIDLow());
        float x, y, z;
        if (found == room.reservations.end() || !member->IsMoving() ||
            WorldTimer::getMSTimeDiff(found->second.issued, WorldTimer::getMSTime()) > 10000 ||
            !member->GetMotionMaster()->GetDestination(x, y, z) ||
            Kiting::Distance({x,y}, found->second.path.back()) > 1.5f) return {};
        auto const& path = found->second.path;
        size_t segment = 1;
        float nearest = 10000;
        for (size_t i = 1; i < path.size(); ++i)
        {
            float distance = Kiting::PointSegmentDistance(current, path[i-1], path[i]);
            if (distance < nearest) { nearest = distance; segment = i; }
        }
        if (nearest > 3.0f) return {};
        std::vector<Kiting::Point> result{current};
        result.insert(result.end(), path.begin() + segment, path.end());
        return result;
    }
    std::vector<Kiting::Point> ObservedRoute(Player* member, RoomRoutes const& room)
    {
        auto route = Remaining(member, room);
        if (!route.empty()) return route;
        Kiting::Point p{member->GetPositionX(), member->GetPositionY()};
        route.push_back(p);
        float x, y, z;
        if (member->IsMoving() && member->GetMotionMaster()->GetDestination(x,y,z)) route.push_back({x,y});
        else if (member->IsMoving())
            route.push_back({p.x + std::cos(member->GetOrientation()) * member->GetSpeed(MOVE_RUN) * 2,
                p.y + std::sin(member->GetOrientation()) * member->GetSpeed(MOVE_RUN) * 2});
        return route;
    }
    bool FloorPoint(Player* bot, Mechanar::SepethreaFrame const& frame, float x, float y, Point3& result)
    {
        // Discovery limit bounds work, not a preferred radius: never force an outside bot inward.
        if (x < 268 || std::abs(x-frame.homeX) > 80 || std::abs(y-frame.homeY) > 80) return false;
        float z = bot->GetMap()->GetHeight(x, y, frame.homeZ + 3.0f);
        if (!std::isfinite(z) || z <= INVALID_HEIGHT || std::abs(z-frame.homeZ) > 3.0f) return false;
        if (!bot->GetTerrain()->IsOutdoors(frame.homeX,frame.homeY,frame.homeZ) &&
            bot->GetTerrain()->IsOutdoors(x,y,z)) return false;
        result = {x,y,z};
        return true;
    }
    std::vector<Point3> GeometryPath(Player* bot, Mechanar::SepethreaFrame const& frame, Point3 from, Point3 to)
    {
        PathFinder finder(bot);
        finder.setPathLengthLimit(24);
        if (!finder.calculate(Vector3(from.x,from.y,from.z), Vector3(to.x,to.y,to.z)) ||
            !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() & (PATHFIND_INCOMPLETE|PATHFIND_NOPATH|PATHFIND_SHORT|PATHFIND_NOT_USING_PATH))) return {};
        auto const& points = finder.getPath();
        if (points.size() < 2 || Kiting::Distance({points.back().x,points.back().y},{to.x,to.y}) > 1) return {};
        std::vector<Point3> result;
        for (auto const& p : points)
        {
            Point3 checked;
            if (!FloorPoint(bot,frame,p.x,p.y,checked) || std::abs(p.z-checked.z)>1.5f) return {};
            result.push_back({p.x,p.y,p.z});
        }
        return result;
    }
}

Unit* Mechanar::FindCreature(PlayerbotAI* ai, uint32 entry, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_MECHANAR)
        return nullptr;

    const std::list<ObjectGuid> attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    for (const ObjectGuid& guid : attackers)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && unit->GetEntry() == entry && bot->IsWithinDistInMap(unit, range))
            return unit;
    }

    const std::list<ObjectGuid> possibleTargets =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    for (const ObjectGuid& guid : possibleTargets)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && unit->GetEntry() == entry && bot->IsWithinDistInMap(unit, range))
            return unit;
    }

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
    Cell::VisitAllObjects(bot, searcher, range);

    Unit* nearest = nullptr;
    float nearestDistance = range;
    for (Unit* unit : creatures)
    {
        if (!unit || !unit->IsAlive())
            continue;

        float const distance = bot->GetDistance(unit);
        if (!nearest || distance < nearestDistance)
        {
            nearest = unit;
            nearestDistance = distance;
        }
    }

    return nearest;
}

Unit* Mechanar::FindCapacitus(PlayerbotAI* ai)
{
    return FindCreature(ai, NPC_MECHANO_LORD_CAPACITUS);
}

Unit* Mechanar::FindSepethrea(PlayerbotAI* ai)
{
    return FindCreature(ai, NPC_NETHERMANCER_SEPETHREA, 100.0f);
}

Unit* Mechanar::FindPathaleon(PlayerbotAI* ai)
{
    return FindCreature(ai, NPC_PATHALEON_THE_CALCULATOR, 100.0f);
}

bool Mechanar::IsPathaleonKiter(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return false;
    return !PlayerbotAI::IsTank(bot) && (ai->IsRanged(bot) || ai->IsHeal(bot));
}

namespace
{
    // Arcane Explosion spell ids by rank/mode. 15453 verified live (104
    // current-cast sightings 2026-10-03); extend here if a normal-mode id
    // ever appears in trace instead of sharing it.
    bool IsPathaleonExplosionSpell(uint32 spellId)
    {
        return spellId == 15453;
    }
}

bool Mechanar::PathaleonExplosionCasting(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive())
        return false;
    Unit* boss = FindPathaleon(ai);
    if (!boss || !boss->IsAlive() || !boss->IsInCombat())
        return false;
    if (Spell const* spell = boss->GetCurrentSpell(CURRENT_GENERIC_SPELL))
        if (spell->m_spellInfo && IsPathaleonExplosionSpell(spell->m_spellInfo->Id))
            return true;
    return false;
}
std::vector<Unit*> Mechanar::FindAllRagingFlames(PlayerbotAI* ai, float range)
{
    std::vector<Unit*> result;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_MECHANAR)
        return result;

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_RAGING_FLAMES, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
    Cell::VisitAllObjects(bot, searcher, range);

    for (Unit* unit : creatures)
    {
        if (unit && unit->IsAlive())
            result.push_back(unit);
    }
    return result;
}

Unit* Mechanar::FindRagingFlameChasingBot(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return nullptr;

    std::vector<Unit*> flames = FindAllRagingFlames(ai, range);
    for (Unit* flame : flames)
    {
        Unit* victim = FindRagingFlamesFixateTarget(flame);
        if (victim && victim->GetObjectGuid() == bot->GetObjectGuid())
            return flame;
    }
    return nullptr;
}

Unit* Mechanar::FindNearbyRagingFlames(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return nullptr;

    std::vector<Unit*> flames = FindAllRagingFlames(ai, range);
    Unit* nearest = nullptr;
    float nearestDist = range;
    for (Unit* flame : flames)
    {
        float const dist = bot->GetDistance(flame);
        if (!nearest || dist < nearestDist)
        {
            nearest = flame;
            nearestDist = dist;
        }
    }
    return nearest;
}

Unit* Mechanar::FindRagingFlamesFixateTarget(Unit* ragingFlames)
{
    if (!ragingFlames || !ragingFlames->IsAlive())
        return nullptr;

    Unit* target = ragingFlames->GetVictim();
    return target && target->IsAlive() && target->IsInWorld() && target->IsInMap(ragingFlames) ? target : nullptr;
}

Unit* Mechanar::FindNearbyNetherCharge(PlayerbotAI* ai, float range)
{
    return FindCreature(ai, NPC_NETHER_CHARGE, range);
}

Mechanar::SepethreaFrame Mechanar::ReadSepethreaFrame(PlayerbotAI* ai)
{
    std::lock_guard<std::recursive_mutex> lock(sepethreaRoomsMutex);
    SepethreaFrame frame;
    Player* bot = ai ? ai->GetBot() : nullptr;
    Unit* boss = bot && bot->IsAlive() ? FindSepethrea(ai) : nullptr;
    if (!boss || !boss->IsInCombat()) return frame;
    frame.boss = boss->GetObjectGuid();
    frame.bossPosition = {boss->GetPositionX(), boss->GetPositionY()};
    RoomRoutes& room = Room(bot, frame);
    std::ostringstream flameTrace;
    static_cast<Creature*>(boss)->GetRespawnCoord(frame.homeX, frame.homeY, frame.homeZ);
    for (Unit* flame : FindAllRagingFlames(ai, 80.0f))
    {
        Unit* victim = FindRagingFlamesFixateTarget(flame);
        bool chased = victim == bot;
        frame.chased |= chased;
        if (victim && std::find(frame.carriers.begin(), frame.carriers.end(), victim->GetObjectGuid()) == frame.carriers.end())
            frame.carriers.push_back(victim->GetObjectGuid());
        frame.victims ^= (uint64(flame->GetGUIDLow()) << 32) ^ (victim ? victim->GetGUIDLow() : 0);
        Kiting::Point position = {flame->GetPositionX(), flame->GetPositionY()};
        Kiting::Point target = victim ? Kiting::Point{victim->GetPositionX(), victim->GetPositionY()} : position;
        float stationary = 0;
        for (uint32 id : {35268u, 39346u})
            if (SpellAuraHolder* aura = flame->GetSpellAuraHolder(id))
                stationary = std::max(stationary, std::max(0.0f, aura->GetAuraDuration() / 1000.0f - 0.3f));
        ++frame.flameCount;
        if (stationary > 0) ++frame.stationaryFlames;
        frame.pursued |= chased && stationary < 1.0f;
        Kiting::Danger danger{position, target, flame->GetSpeed(MOVE_RUN), 11.5f, chased};
        danger.stationaryFor = stationary;
        danger.createsTrail = true;
        danger.damagePerSecond = stationary > 0 ? 2000.0f : 1000.0f;
        if (Player* player = dynamic_cast<Player*>(victim))
        {
            danger.victimPath = ObservedRoute(player, room);
            danger.victimSpeed = player->GetSpeed(MOVE_RUN);
        }
        frame.dangers.push_back(danger);
        flameTrace << flame->GetGUIDLow() << ':' << (victim ? victim->GetGUIDLow() : 0) << ':'
            << position.x << ',' << position.y << ':' << danger.speed << ':' << stationary << '|';
    }
    // Spell 35278 creates persistent fire areas, which trigger 35312 damage.
    // Read live objects and their radius; never invent a trail expiration.
    struct FireCheck
    {
        Player* bot;
        bool operator()(DynamicObject* object) const
        {
            return object->GetSpellId() == 35278 && object->GetDuration() &&
                bot->IsWithinDistInMap(object, 80.0f);
        }
    } check{bot};
    DynamicObjectList fires;
    MaNGOS::DynamicObjectListSearcher<FireCheck> searcher(fires, check);
    Cell::VisitAllObjects(bot, searcher, 80.0f);
    for (DynamicObject* fire : fires)
    {
        Kiting::Point p = {fire->GetPositionX(), fire->GetPositionY()};
        if (std::abs(fire->GetPositionZ() - bot->GetPositionZ()) < 4.0f)
        {
            Kiting::Danger danger{p, p, 0.0f, fire->GetRadius() + 1.5f, false};
            danger.lifetime = std::max(0.0f, fire->GetDuration() / 1000.0f);
            danger.damagePerSecond = 875;
            frame.dangers.push_back(danger);
        }
    }
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !member->IsAlive() || !member->IsInMap(bot)) continue;
            Kiting::Point p = {member->GetPositionX(), member->GetPositionY()};
            frame.allies.push_back(p);
            if (PlayerbotAI::IsHeal(member)) frame.healers.push_back(p);
            if (PlayerbotAI::IsTank(member)) frame.tanks.push_back(p);
            bool carrier = std::find(frame.carriers.begin(), frame.carriers.end(), member->GetObjectGuid()) != frame.carriers.end();
            auto path = ObservedRoute(member, room);
            Kiting::Traffic traffic;
            traffic.path = path;
            traffic.speed = member->GetSpeed(MOVE_RUN);
            traffic.radius = carrier ? 6.0f : 3.0f;
            traffic.healer = PlayerbotAI::IsHeal(member);
            frame.traffic.push_back(traffic);
            if (carrier && path.size() > 1) frame.carrierRoutes.emplace_back(p, path.back());
            if (traffic.healer)
                frame.healerDestinations.push_back(Kiting::AtTime(path, traffic.speed, carrier ? 3.0f : 0.0f));
        }
    frame.flameTrace = flameTrace.str();
    return frame;
}

float Mechanar::SepethreaCastWindow(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    auto frame = ReadSepethreaFrame(ai);
    return Kiting::CastWindow({bot->GetPositionX(), bot->GetPositionY()}, frame.dangers);
}

bool Mechanar::SepethreaNeedsMovement(PlayerbotAI* ai, SepethreaFrame const& frame)
{
    Player* bot = ai->GetBot();
    if (frame.boss.IsEmpty()) return false;
    Kiting::Point here{bot->GetPositionX(),bot->GetPositionY()};
    float window = Kiting::CastWindow(here,frame.dangers);
    if (frame.pursued || window < 2.0f) return true;
    if (bot->GetGroup())
        for (GroupReference* ref=bot->GetGroup()->GetFirstMember();ref;ref=ref->next())
        {
            Player* member=ref->getSource();
            if (!member || !member->IsAlive() || !member->IsInMap(bot)) continue;
            bool partner=(ai->IsTank(bot) && ai->IsHeal(member)) || (ai->IsHeal(bot) && ai->IsTank(member));
            if (partner && !bot->IsWithinLOSInMap(member,true)) return true;
        }
    if (ai->IsTank(bot))
        for (auto const& healer : frame.healerDestinations)
            if (Kiting::Distance(here,healer) > 28.0f) return true;
    Unit* boss = ai->GetUnit(frame.boss);
    if (!boss) return false;
    if (ai->IsHeal(bot))
    {
        // A healer without a safe in-range tank also needs a dynamic approach.
        for (auto const& tank : frame.tanks)
            if (Kiting::Distance(here,tank) > 32.0f) return true;
        return false;
    }
    float desiredRange = ai->IsRanged(bot) ? std::max(15.0f, ai->GetRange("spell") - 3.0f) : 4.5f;
    return Kiting::Distance(here,frame.bossPosition) > desiredRange || !bot->IsWithinLOSInMap(boss,true);
}

bool Mechanar::SepethreaNeedsEscape(PlayerbotAI* ai)
{
    std::lock_guard<std::recursive_mutex> lock(sepethreaRoomsMutex);
    auto frame=ReadSepethreaFrame(ai);
    if (frame.boss.IsEmpty()) { ClearSepethreaRoute(ai); return false; }
    if (SepethreaNeedsMovement(ai,frame)) return true;
    float window=Kiting::CastWindow({ai->GetBot()->GetPositionX(),ai->GetBot()->GetPositionY()},frame.dangers);
    return frame.stationaryFlames && window>3.5f && !Remaining(ai->GetBot(),Room(ai->GetBot(),frame)).empty();
}

bool Mechanar::SepethreaRouteStillSafe(PlayerbotAI* ai, SepethreaFrame const& frame)
{
    std::lock_guard<std::recursive_mutex> lock(sepethreaRoomsMutex);
    if (frame.boss.IsEmpty()) return false;
    Player* bot = ai->GetBot();
    RoomRoutes& room=Room(bot,frame);
    auto remaining = Remaining(bot,room);
    if (remaining.size() < 2 || Kiting::PathLength(remaining) < 3.0f) return false;
    Kiting::Point current{bot->GetPositionX(),bot->GetPositionY()};
    Kiting::Point predicted=Kiting::AtTime(remaining,bot->GetSpeed(MOVE_RUN),2.0f);
    if (ai->IsTank(bot))
        for (auto const& healer : frame.healerDestinations)
            if (Kiting::Distance(predicted,healer)>30 &&
                Kiting::Distance(predicted,healer)>Kiting::Distance(current,healer)-1) return false;
    if (!frame.pursued && !ai->IsHeal(bot) && Kiting::CastWindow(current,frame.dangers)>3.5f)
    {
        float range=ai->IsRanged(bot) ? ai->GetRange("spell")-2.0f : 4.5f;
        if (Kiting::Distance(predicted,frame.bossPosition)>range &&
            Kiting::Distance(predicted,frame.bossPosition)>Kiting::Distance(current,frame.bossPosition)+1) return false;
    }
    auto evaluation = Kiting::Evaluate(remaining,bot->GetSpeed(MOVE_RUN),frame.dangers,frame.traffic,2.0f);
    auto& reservation=room.reservations[bot->GetGUIDLow()];
    uint32 now=WorldTimer::getMSTime();
    Kiting::Point here{bot->GetPositionX(),bot->GetPositionY()};
    if (Kiting::Distance(here,reservation.progress)>0.4f)
    { reservation.progress=here; reservation.progressTime=now; }
    else if (WorldTimer::getMSTimeDiff(reservation.progressTime,now)>750) return false;
    // Every update checks current dangers, including during a prior commitment.
    if (!evaluation.valid || (evaluation.collision>=0.1f && (evaluation.newCollision || evaluation.endCollision>=0.1f))) return false;
    if (evaluation.exposure<1.0f) return true;
    float initial=100;
    for (auto const& danger : frame.dangers)
        initial=std::min(initial,Kiting::Distance(here,danger.position)-danger.radius);
    // Keep a productive escape from an existing overlap, but break for a new
    // crossing, worsening contact, retarget or stalled movement.
    return initial<0 && !evaluation.newContact && evaluation.clearance>=initial-0.25f &&
        evaluation.endClearance>initial+0.5f;
}

void Mechanar::ClearSepethreaRoute(PlayerbotAI* ai)
{
    std::lock_guard<std::recursive_mutex> lock(sepethreaRoomsMutex);
    Player* bot = ai->GetBot();
    auto room = sepethreaRooms.find(bot->GetInstanceId());
    if (room != sepethreaRooms.end()) room->second.reservations.erase(bot->GetGUIDLow());
}

void Mechanar::RememberSepethreaRoute(PlayerbotAI* ai, SepethreaFrame const& frame, SepethreaRoute const& route)
{
    std::lock_guard<std::recursive_mutex> lock(sepethreaRoomsMutex);
    ReservedRoute reservation;
    for (auto const& p : route.points) reservation.path.push_back({p.x,p.y});
    reservation.issued = WorldTimer::getMSTime();
    reservation.speed = ai->GetBot()->GetSpeed(MOVE_RUN);
    reservation.progress={ai->GetBot()->GetPositionX(),ai->GetBot()->GetPositionY()};
    reservation.progressTime=reservation.issued;
    Room(ai->GetBot(),frame).reservations[ai->GetBot()->GetGUIDLow()] = std::move(reservation);
}

Mechanar::SepethreaRoute Mechanar::PlanSepethreaRoute(PlayerbotAI* ai, SepethreaFrame const& frame)
{
    std::lock_guard<std::recursive_mutex> lock(sepethreaRoomsMutex);
    SepethreaRoute answer;
    Player* bot = ai->GetBot();
    RoomRoutes& room = Room(bot,frame);
    Point3 start{bot->GetPositionX(),bot->GetPositionY(),bot->GetPositionZ()};
    auto existing = Remaining(bot,room);
    struct Candidate
    {
        std::vector<Point3> points;
        std::vector<CellKey> visited;
        Kiting::Evaluation evaluation;
        float preference = -10000;
    };
    std::vector<Candidate> beam(1);
    beam.front().points.push_back(start);
    Candidate best;
    uint32 queries = 0;
    float speed = bot->GetSpeed(MOVE_RUN);
    auto evaluate = [&](Candidate& candidate)
    {
        std::vector<Kiting::Point> path;
        for (auto const& point : candidate.points) path.push_back({point.x,point.y});
        candidate.evaluation = Kiting::Evaluate(path,speed,frame.dangers,frame.traffic,6.0f);
        Kiting::Point end = Kiting::AtTime(path,speed,6.0f);
        candidate.preference = std::min(18.0f,candidate.evaluation.endClearance)*3.0f +
            std::min(12.0f,candidate.evaluation.clearance)*2.0f;
        if (ai->IsTank(bot))
            for (auto const& healer : frame.healerDestinations)
                candidate.preference -= std::max(0.0f,Kiting::Distance(end,healer)-25.0f)*8.0f;
        else if (ai->IsHeal(bot))
            for (auto const& tank : frame.tanks)
                candidate.preference -= std::max(0.0f,Kiting::Distance(end,tank)-30.0f)*3.0f;
        if (!frame.pursued && !ai->IsHeal(bot))
        {
            float range = ai->IsRanged(bot) ? std::max(15.0f,ai->GetRange("spell")-5.0f) : 4.0f;
            candidate.preference -= std::abs(Kiting::Distance(end,frame.bossPosition)-range)*4.0f;
        }
        if (bot->GetGroup())
            for (GroupReference* ref=bot->GetGroup()->GetFirstMember();ref;ref=ref->next())
            {
                Player* member=ref->getSource();
                if (!member || !member->IsAlive() || !member->IsInMap(bot)) continue;
                bool partner=(ai->IsTank(bot) && ai->IsHeal(member)) || (ai->IsHeal(bot) && ai->IsTank(member));
                auto const& last=candidate.points.back();
                if (partner && !member->IsWithinLOS(last.x,last.y,last.z,true)) candidate.preference-=300.0f;
            }
        // Preserve direction only after survival and corridor conflict evaluation.
        if (existing.size()>1)
        {
            float oldAngle=std::atan2(existing[1].y-start.y,existing[1].x-start.x);
            float newAngle=std::atan2(path[1].y-start.y,path[1].x-start.x);
            candidate.preference += std::cos(oldAngle-newAngle)*3.0f;
        }
        if (!frame.pursued && !ai->IsHeal(bot))
        {
            Unit* boss=ai->GetUnit(frame.boss);
            auto const& last=candidate.points.back();
            bool los=boss && boss->IsWithinLOS(last.x,last.y,last.z,true);
            float range=ai->IsRanged(bot) ? ai->GetRange("spell")-2.0f : 4.5f;
            if (!los) candidate.preference-=300.0f;
            else if (Kiting::Distance(end,frame.bossPosition)<=range) candidate.preference+=120.0f;
        }
    };
    auto rank = [](Candidate const& a, Candidate const& b) { return Kiting::Better(a.evaluation,a.preference,b.evaluation,b.preference); };
    // Lazily build a shared 8-yard room graph from complete navmesh paths.
    // No role destinations and no shrinking circle around the boss spawn.
    for (int depth = 0; depth < 6; ++depth)
    {
        std::vector<Candidate> next;
        for (Candidate const& previous : beam)
        {
            Point3 from = previous.points.back();
            CellKey cell{int(std::lround(from.x/8.0f)), int(std::lround(from.y/8.0f))};
            for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy)
            {
                if (depth && dx == 0 && dy == 0) continue;
                CellKey key{cell.first+dx,cell.second+dy};
                if (std::find(previous.visited.begin(),previous.visited.end(),key) != previous.visited.end()) continue;
                auto node = room.nodes.find(key);
                if (node == room.nodes.end())
                {
                    Point3 point;
                    if (!FloorPoint(bot,frame,key.first*8.0f,key.second*8.0f,point)) continue;
                    node = room.nodes.emplace(key,point).first;
                }
                if (Kiting::Distance({from.x,from.y},{node->second.x,node->second.y}) < 1.5f) continue;
                std::vector<Point3> edge;
                if (depth)
                {
                    auto edgeKey = std::make_pair(cell,key);
                    auto cached = room.edges.find(edgeKey);
                    if (cached == room.edges.end())
                    {
                        if (queries >= 160) continue;
                        ++queries;
                        cached = room.edges.emplace(edgeKey,GeometryPath(bot,frame,from,node->second)).first;
                    }
                    edge = cached->second;
                }
                else
                {
                    ++queries;
                    edge = GeometryPath(bot,frame,from,node->second);
                }
                if (edge.empty()) continue;
                Candidate candidate = previous;
                candidate.points.insert(candidate.points.end(),edge.begin()+1,edge.end());
                candidate.visited.push_back(key);
                evaluate(candidate);
                next.push_back(std::move(candidate));
            }
        }
        if (next.empty()) break;
        // Better has tolerance bands, so use explicit top selection, not a non-strict sort predicate.
        beam.clear();
        while (!next.empty() && beam.size()<6)
        {
            size_t selected=0;
            for (size_t i=1;i<next.size();++i) if (rank(next[i],next[selected])) selected=i;
            beam.push_back(std::move(next[selected]));
            next.erase(next.begin()+selected);
        }
        if (!best.evaluation.valid || rank(beam.front(),best)) best=beam.front();
    }
    // Moving combat goals connect to the same validated geometry; a coarse grid
    // must not leave melee permanently just outside attack reach.
    if (!frame.pursued && !ai->IsHeal(bot))
    {
        float range=ai->IsRanged(bot) ? std::max(15.0f,ai->GetRange("spell")-5.0f) : 3.5f;
        float angle=std::atan2(start.y-frame.bossPosition.y,start.x-frame.bossPosition.x);
        for (int side=0;side<4;++side)
        {
            float direction=angle+side*M_PI_F/2;
            Point3 point;
            if (!FloorPoint(bot,frame,frame.bossPosition.x+std::cos(direction)*range,
                frame.bossPosition.y+std::sin(direction)*range,point)) continue;
            ++queries;
            Candidate candidate;
            candidate.points=GeometryPath(bot,frame,start,point);
            if (candidate.points.size()<2) continue;
            evaluate(candidate);
            if (rank(candidate,best)) best=std::move(candidate);
        }
    }
    answer.points = std::move(best.points);
    answer.evaluation = best.evaluation;
    answer.geometryQueries = queries;
    return answer;
}

Player* Mechanar::FindNearbyOppositePolarity(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!bot || !group || !IsHeroic(ai))
        return nullptr;

    uint32 const ownCharge = bot->HasAura(SPELL_POSITIVE_CHARGE) ? SPELL_POSITIVE_CHARGE :
        (bot->HasAura(SPELL_NEGATIVE_CHARGE) ? SPELL_NEGATIVE_CHARGE : 0);
    if (!ownCharge)
        return nullptr;

    uint32 const oppositeCharge = ownCharge == SPELL_POSITIVE_CHARGE ? SPELL_NEGATIVE_CHARGE : SPELL_POSITIVE_CHARGE;
    Player* nearest = nullptr;
    float nearestDistance = range;
    for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
    {
        Player* member = reference->getSource();
        if (!member || member == bot || !member->IsAlive() || !member->IsInMap(bot) || !member->HasAura(oppositeCharge))
            continue;

        float const distance = bot->GetDistance(member);
        if (distance < range && (!nearest || distance < nearestDistance))
        {
            nearest = member;
            nearestDistance = distance;
        }
    }

    return nearest;
}

bool Mechanar::IsHeroic(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    return bot && bot->GetMap() && !bot->GetMap()->IsRegularDifficulty();
}

bool Mechanar::IsCapacitusReflectingMagic(PlayerbotAI* ai)
{
    Unit* boss = FindCapacitus(ai);
    return boss && !IsHeroic(ai) && boss->HasAura(SPELL_REFLECTIVE_MAGIC_SHIELD);
}

bool Mechanar::IsCapacitusReflectingDamage(PlayerbotAI* ai)
{
    Unit* boss = FindCapacitus(ai);
    return boss && !IsHeroic(ai) && boss->HasAura(SPELL_REFLECTIVE_DAMAGE_SHIELD);
}
