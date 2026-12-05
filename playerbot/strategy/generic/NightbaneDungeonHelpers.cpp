#include "playerbot/playerbot.h"
#include "KarazhanDungeonHelpers.h"
#include "NightbaneDungeonHelpers.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/ServerFacade.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Entities/DynamicObject.h"
#include "MotionGenerators/PathFinder.h"
#include "playerbot/GroupBotTrace.h"
#include <cstdio>
#include <mutex>
#include <unordered_map>

using namespace ai;
using namespace ai::Karazhan;
namespace NP = ai::NightbanePolicy;

// ---------------------------------------------------------------------------
// Nightbane (17225), Master's Terrace. Verified 2026-10-15 (SELECT only):
// boss_nightbane.cpp timers/phases; spell_cone 30210 = 82, 25653 = -82;
// SpellRadius 13 = 10 yd (Charred Earth 30129, 30 s), 29 = 6 yd (Rain of Bones
// pulse 37091, every 400 ms of the 11 s 37098 channel), 11 = 45 yd (breath),
// 10 = 30 yd (tail), 21 = 35 yd (Bellowing Roar fear). Searing Cinders 30127
// and Distracting Ash 30130/30280 are magic. Restless Skeletons 17261 spawn on
// Rain of Bones ticks 2/7/13/16/20 (SpellAuras.cpp).
// 2026-10-23 first traced pull (wipe at 74%): the terrace is a ~20 yd wide U
// around a raised block (mmaps), so the 16-spot floor cap found no flank spot
// (140 no_safe_spot) and support stood in the breath; Smoldering Breath is a
// 2.0 s cast and is now dodged; the main tank may taunt the boss back from an
// offtank; generic Fear Ward is held for the main tank.
// ---------------------------------------------------------------------------
namespace
{
    bool Deadline(uint32 until, uint32 now) { return until && int32(until - now) > 0; }
    bool LivingMember(Player* bot, Player* member)
    {
        return member && member->IsInWorld() && member->IsAlive() && member->GetMap() == bot->GetMap();
    }
    class NightbaneCheck
    {
    public:
        explicit NightbaneCheck(Player* bot) : bot(bot) {}
        WorldObject const& GetFocusObject() const { return *bot; }
        bool operator()(Unit* unit)
        {
            return unit && unit->GetEntry() == NPC_NIGHTBANE && unit->IsAlive() && bot->IsWithinDistInMap(unit, NP::TERRACE_SCAN_RANGE);
        }
    private:
        Player* bot;
    };
    class SkeletonCheck
    {
    public:
        explicit SkeletonCheck(Player* bot) : bot(bot) {}
        WorldObject const& GetFocusObject() const { return *bot; }
        bool operator()(Unit* unit)
        {
            return unit && unit->GetEntry() == NPC_RESTLESS_SKELETON && unit->IsAlive() && unit->IsInCombat() &&
                bot->IsWithinDistInMap(unit, 90.0f);
        }
    private:
        Player* bot;
    };
    class NightbaneFieldCheck
    {
    public:
        explicit NightbaneFieldCheck(Player* bot) : bot(bot) {}
        WorldObject const& GetFocusObject() const { return *bot; }
        bool operator()(DynamicObject* field)
        {
            if (!field || !field->GetDuration() || field->GetCasterGuid().GetEntry() != NPC_NIGHTBANE) return false;
            uint32 const id = field->GetSpellId();
            return id == SPELL_NIGHTBANE_CHARRED_EARTH || id == SPELL_NIGHTBANE_RAIN_OF_BONES || id == SPELL_NIGHTBANE_RAIN_OF_BONES_PULSE;
        }
    private:
        Player* bot;
    };

    std::vector<NP::Circle> Circles(NightbaneEncounter const& fight, float z, bool charredOnly = false)
    {
        std::vector<NP::Circle> circles;
        for (NightbaneHazard const& hazard : fight.hazards)
            if ((!charredOnly || !hazard.rain) && std::fabs(hazard.z - z) < 6.0f)
                circles.push_back({hazard.x, hazard.y, hazard.radius});
        return circles;
    }

    // The terrace never changes: cache floor lookups on a 0.5 yd grid for every
    // bot and instance (map updates may run on several threads). Snaps (x, y) to the grid.
    bool TerraceFloor(Player* bot, float& x, float& y, float refZ, float& z)
    {
        static std::mutex lock;
        static std::unordered_map<int64, float> floors;
        int32 const gx = int32(std::lround(x * 2.0f)), gy = int32(std::lround(y * 2.0f));
        x = gx * 0.5f; y = gy * 0.5f;
        int64 const key = (int64(gx) << 32) | int64(uint32(gy));
        float pz = NAN;
        {
            std::lock_guard<std::mutex> guard(lock);
            auto const found = floors.find(key);
            if (found != floors.end()) pz = found->second;
        }
        if (std::isnan(pz))
        {
            pz = NP::FLOOR_Z;
            bot->UpdateAllowedPositionZ(x, y, pz);
            if (!std::isfinite(pz) || pz <= INVALID_HEIGHT) pz = INVALID_HEIGHT;
            std::lock_guard<std::mutex> guard(lock);
            floors[key] = pz;
        }
        if (pz <= INVALID_HEIGHT || std::fabs(pz - refZ) > 3.0f) return false;
        z = pz;
        return true;
    }

    // The boss turns to its victim; use that direction while it has one.
    float Facing(Unit* boss)
    {
        Unit* victim = boss->GetVictim();
        if (victim && sServerFacade.GetDistance2d(boss, victim) > 0.5f)
            return std::atan2(victim->GetPositionY() - boss->GetPositionY(), victim->GetPositionX() - boss->GetPositionX());
        return boss->GetOrientation();
    }

    bool Settled(NightbaneEncounter const& fight, Player* main)
    {
        return !fight.air && main && fight.boss->GetVictim() == main && sServerFacade.GetDistance2d(main, fight.boss) < 15.0f;
    }

    // The main tank stands in the breath on purpose; everyone else leaves the cone during the cast.
    bool InBreathCast(NightbaneEncounter const& fight, Player* bot, Player* main, float x, float y)
    {
        if (!fight.breathing || bot == main) return false;
        float const bx = fight.boss->GetPositionX(), by = fight.boss->GetPositionY();
        return NP::BreathDodge(NP::RelativeArc(bx, by, fight.facing, x, y), std::hypot(x - bx, y - by));
    }

    float GroundRefZ(Unit* boss)
    {
        return std::fabs(boss->GetPositionZ() - NP::FLOOR_Z) < 3.0f ? NP::FLOOR_Z : boss->GetPositionZ();
    }

    bool MeleeFlankPoint(Player* bot, float bx, float by, float facing, float refZ, float radius, float offset,
        std::vector<NP::Circle> const& hazards, float& x, float& y, float& z)
    {
        x = bx + radius * std::cos(facing + offset);
        y = by + radius * std::sin(facing + offset);
        return TerraceFloor(bot, x, y, refZ, z) && NP::FlankSpotValid(NP::RelativeArc(bx, by, facing, x, y)) &&
            !NP::InHazard(hazards, x, y, NP::HAZARD_CLEAR);
    }

    float MeleeFlankRadius(PlayerbotAI* ai, Unit* boss)
    {
        Player* bot = ai->GetBot();
        float reach = boss->GetCombinedCombatReach(true, 1.5f);
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (member != bot && LivingMember(bot, member) && !NightbaneSupport(ai, member))
                    reach = std::min(reach, member->GetCombinedCombatReach(boss, true));
            }
        return NP::MeleeRadius(reach);
    }

    bool HasSafeMeleeFlank(Player* bot, Unit* boss, float bx, float by, float bz, float facing, float refZ,
        float radius, std::vector<NP::Circle> const& hazards)
    {
        for (float side : {-1.0f, 1.0f})
            for (int step = 0; step <= 8; ++step)
            {
                float x, y, z;
                float const offset = side * (NP::FLANK_MIN + step * (NP::FLANK_MAX - NP::FLANK_MIN) / 8.0f);
                if (MeleeFlankPoint(bot, bx, by, facing, refZ, radius, offset, hazards, x, y, z) &&
                    bot->GetMap()->IsInLineOfSight(bx, by, bz + boss->GetCollisionHeight(), x, y, z + 1.0f, true))
                    return true;
            }
        return false;
    }

    bool NeedsCharredDrag(PlayerbotAI* ai, NightbaneEncounter const& fight, std::vector<NP::Circle> const& charred)
    {
        if (charred.empty()) return false;
        Player* bot = ai->GetBot();
        Unit* boss = fight.boss;
        float const bx = boss->GetPositionX(), by = boss->GetPositionY();
        if (NP::InHazard(charred, bx, by, NP::PATCH_BOSS_MARGIN) ||
            NP::InHazard(charred, bot->GetPositionX(), bot->GetPositionY(), NP::HAZARD_CLEAR))
            return true;
        float const radius = MeleeFlankRadius(ai, boss);
        return NP::InHazard(charred, bx, by, radius + NP::HAZARD_CLEAR) &&
            !HasSafeMeleeFlank(bot, boss, bx, by, boss->GetPositionZ(), fight.facing, GroundRefZ(boss), radius, charred);
    }

    bool WaitForCharredDrag(PlayerbotAI* ai, NightbaneEncounter const& fight, NightbaneState& state, uint32 now)
    {
        Player* bot = ai->GetBot();
        Unit* boss = fight.boss;
        float const bx = boss->GetPositionX(), by = boss->GetPositionY(), refZ = GroundRefZ(boss);
        auto const charred = Circles(fight, refZ, true);
        auto const hazards = Circles(fight, refZ);
        bool const destinationSafe = !NP::InHazard(hazards, state.moveX, state.moveY, NP::HAZARD_CLEAR);
        bool const tankMoving = sServerFacade.isMoving(bot), bossMoving = sServerFacade.isMoving(boss);
        bool const bossCasting = boss->IsNonMeleeSpellCasted(false);
        uint32 const elapsed = WorldTimer::getMSTimeDiff(state.tankMoveAt, now);
        if (!charred.empty() && destinationSafe &&
            NP::DragWaiting(elapsed, tankMoving, bossMoving, bossCasting))
            return true;

        bool const advanced = NP::DragAdvanced(state.tankDragBossX, state.tankDragBossY, bx, by);
        bool const cleared = !charred.empty() && !tankMoving && !bossMoving && !bossCasting &&
            NP::CharredPlacementClear(charred, bx, by, bot->GetPositionX(), bot->GetPositionY(),
                HasSafeMeleeFlank(bot, boss, bx, by, boss->GetPositionZ(), fight.facing, refZ, MeleeFlankRadius(ai, boss), hazards));
        state.tankDragPending = false;
        state.tankPlanValid = false;
        state.tankPlanAt = 0;
        if (!cleared) state.tankMoveAt = 0;
        state.tankDragRejected = !charred.empty() && !cleared;
        state.tankRejectedX = state.moveX;
        state.tankRejectedY = state.moveY;
        char details[160];
        std::snprintf(details, sizeof(details), "boss_x=%.1f;boss_y=%.1f;dest_x=%.1f;dest_y=%.1f;elapsed_ms=%u;advance=%.1f",
            bx, by, state.moveX, state.moveY, elapsed, std::hypot(bx - state.tankDragBossX, by - state.tankDragBossY));
        GroupBotTrace::LogReason(ai, "nightbane_tank_drag",
            cleared && advanced ? "drag_cleared" : cleared || charred.empty() ? "drag_no_longer_needed" : "drag_replan", boss, details);
        return false;
    }

    template <size_t R, size_t D>
    int FloorSamples(Player* bot, float bx, float by, float facing, float refZ, float const (&rels)[R], float const (&radii)[D])
    {
        int count = 0;
        float z;
        for (float radius : radii)
            for (float rel : rels)
            {
                float x = bx + radius * std::cos(facing + NP::Deg(rel)), y = by + radius * std::sin(facing + NP::Deg(rel));
                if (TerraceFloor(bot, x, y, refZ, z)) ++count;
            }
        return count;
    }

    // Main tank at (tx, ty): the boss turns (or chases to TANK_REACH) and faces it.
    // Score flank floor for support, floor and raid members inside both cones, and
    // Charred Earth under the boss or the tank (2026-10-23 pulls 2/3).
    bool ScoreTankSpotAt(PlayerbotAI* ai, float bossX, float bossY, float currentFacing, float tx, float ty, float refZ,
        std::vector<NP::Circle> const& hazards, float& score, bool& patch, int& flankFloor, float& facingOut,
        float reach = NP::TANK_REACH)
    {
        Player* bot = ai->GetBot();
        float px, py, pz;
        NP::PredictBoss(bossX, bossY, tx, ty, px, py, reach);
        float sx = px, sy = py;
        if (!TerraceFloor(bot, sx, sy, refZ, pz)) return false;
        float const facing = std::atan2(ty - py, tx - px);
        facingOut = facing;
        int const flank = FloorSamples(bot, px, py, facing, refZ, NP::TANK_FLANK_RELS, NP::TANK_SAMPLE_RADII);
        int const front = FloorSamples(bot, px, py, facing, refZ, NP::TANK_FRONT_RELS, NP::TANK_CONE_RADII);
        int const tail = FloorSamples(bot, px, py, facing, refZ, NP::TANK_TAIL_RELS, NP::TANK_CONE_RADII);
        int raidFront = 0, raidTail = 0;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (member == bot || !LivingMember(bot, member)) continue;
                float const mx = member->GetPositionX(), my = member->GetPositionY();
                float const rel = NP::RelativeArc(px, py, facing, mx, my), distance = std::hypot(mx - px, my - py);
                if (NP::InBreath(rel, distance, NP::BREATH_DODGE_MARGIN)) ++raidFront;
                else if (NP::InTail(rel, distance, NP::Deg(5.0f))) ++raidTail;
            }
        patch = NP::InHazard(hazards, px, py, NP::PATCH_BOSS_MARGIN) || NP::InHazard(hazards, tx, ty, NP::HAZARD_INSIDE);
        flankFloor = flank;
        score = NP::TankSpotScore(flank, front, tail, raidFront, raidTail, patch,
            std::hypot(tx - bot->GetPositionX(), ty - bot->GetPositionY()), NP::Normalize(facing - currentFacing));
        return true;
    }
    bool ScoreTankSpot(PlayerbotAI* ai, NightbaneEncounter const& fight, float tx, float ty, float refZ,
        std::vector<NP::Circle> const& hazards, float& score, bool& patch, int& flankFloor, float& facingOut)
    {
        return ScoreTankSpotAt(ai, fight.boss->GetPositionX(), fight.boss->GetPositionY(), fight.facing, tx, ty, refZ,
            hazards, score, patch, flankFloor, facingOut);
    }

    // Spot LAND_TANK_RADIUS from a landing point that gives the best facing once the
    // boss lands and attacks the closest player (2026-10-23 pull 9: the tank waited 4.7 yd
    // south of the landing point, the boss faced 241 deg down the band, 0 flank floor).
    bool PlanLandingSpot(PlayerbotAI* ai, float lx, float ly, std::vector<NP::Circle> const& hazards, float& x, float& y, float& z)
    {
        Player* bot = ai->GetBot();
        float bestScore = -1e9f;
        bool found = false;
        for (int step = 0; step < 24; ++step)
        {
            float const angle = step * (2.0f * M_PI_F / 24.0f);
            float tx = lx + NP::LAND_TANK_RADIUS * std::cos(angle), ty = ly + NP::LAND_TANK_RADIUS * std::sin(angle), tz;
            if (!TerraceFloor(bot, tx, ty, NP::FLOOR_Z, tz) || NP::InHazard(hazards, tx, ty, NP::HAZARD_CLEAR)) continue;
            float score, facing; bool patch; int flank;
            // Facing from the landing point to this spot; no turn penalty (nothing to turn yet).
            if (!ScoreTankSpotAt(ai, lx, ly, std::atan2(ty - ly, tx - lx), tx, ty, NP::FLOOR_Z, hazards, score, patch, flank, facing)) continue;
            // Travel matters little here: the tank has the whole flight to walk.
            score += std::hypot(tx - bot->GetPositionX(), ty - bot->GetPositionY()) * 0.8f;
            if (score <= bestScore || !bot->IsWithinLOS(tx, ty, tz + 1.0f, true)) continue;
            bestScore = score; x = tx; y = ty; z = tz; found = true;
        }
        return found;
    }
    // Cached landing plan for (lx, ly), refreshed every 2 s.
    bool LandingSpot(PlayerbotAI* ai, float lx, float ly, std::vector<NP::Circle> const& hazards, float& x, float& y, float& z)
    {
        auto value = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state");
        auto state = value->Get();
        uint32 const now = WorldTimer::getMSTime();
        if (!state.landPlanAt || WorldTimer::getMSTimeDiff(state.landPlanAt, now) >= 2000 || state.landForX != lx || state.landForY != ly)
        {
            state.landPlanValid = PlanLandingSpot(ai, lx, ly, hazards, state.landX, state.landY, state.landZ);
            state.landPlanAt = now; state.landForX = lx; state.landForY = ly;
            value->Set(state);
        }
        if (!state.landPlanValid) return false;
        x = state.landX; y = state.landY; z = state.landZ;
        return true;
    }

    // Routine turns use score hysteresis. Charred Earth drags require a clear
    // predicted boss placement and a walkable tank route.
    struct TankPlanInfo { float current = -1e9f, best = -1e9f, currentFacing = 0.0f, bestFacing = 0.0f; int currentFlank = 0, bestFlank = 0; };
    bool PlanTankSpot(PlayerbotAI* ai, NightbaneEncounter const& fight, bool escape, bool charredDrag,
        NightbaneState const& state, float& x, float& y, float& z, TankPlanInfo* info = nullptr)
    {
        Player* bot = ai->GetBot();
        float const refZ = GroundRefZ(fight.boss);
        std::vector<NP::Circle> const hazards = Circles(fight, refZ);
        auto const charred = Circles(fight, refZ, true);
        float const ox = bot->GetPositionX(), oy = bot->GetPositionY();
        float current = -1e9f, currentFacing = fight.facing;
        int currentFlank = 0;
        bool currentPatch = false;
        ScoreTankSpot(ai, fight, ox, oy, refZ, hazards, current, currentPatch, currentFlank, currentFacing);
        if (info) { info->current = current; info->currentFlank = currentFlank; info->currentFacing = currentFacing; }
        struct Candidate { float x, y, z, score, facing; int flank; };
        std::vector<Candidate> candidates;
        float const bx = fight.boss->GetPositionX(), by = fight.boss->GetPositionY();
        float const reach = charredDrag ? fight.boss->GetCombinedCombatReach(bot, true) : NP::TANK_REACH;
        float const meleeRadius = charredDrag ? MeleeFlankRadius(ai, fight.boss) : 0.0f;
        for (float ring : NP::TANK_RINGS)
        {
            if (!charredDrag && ring > NP::TANK_TURN_MAX_RING) break;
            for (int step = 0; step < 24; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / 24.0f);
                float tx = bx + ring * std::cos(angle), ty = by + ring * std::sin(angle), tz;
                if (!TerraceFloor(bot, tx, ty, refZ, tz)) continue;
                if (NP::InHazard(hazards, tx, ty, escape || charredDrag ? NP::HAZARD_CLEAR : NP::HAZARD_INSIDE)) continue;
                if (charredDrag)
                {
                    float px, py;
                    NP::PredictBoss(bx, by, tx, ty, px, py, reach);
                    if (!NP::DragAdvanced(bx, by, px, py) ||
                        !NP::CharredPlacementClear(charred, px, py, tx, ty, true) ||
                        (state.tankDragRejected &&
                            std::hypot(tx - state.tankRejectedX, ty - state.tankRejectedY) < NP::DRAG_RETRY_SEPARATION)) continue;
                }
                int const exposure = NP::PathExposure(hazards, ox, oy, tx, ty);
                if (!escape && exposure) continue;
                float score, facing; bool patch; int flank;
                if (!ScoreTankSpotAt(ai, bx, by, fight.facing, tx, ty, refZ, hazards, score, patch, flank, facing, reach)) continue;
                candidates.push_back({tx, ty, tz, score - exposure * 3.0f, facing, flank});
            }
        }
        std::sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b) { return a.score > b.score; });
        if (info && !candidates.empty())
        { info->best = candidates.front().score; info->bestFacing = candidates.front().facing; info->bestFlank = candidates.front().flank; }
        uint32 checked = 0;
        for (Candidate const& candidate : candidates)
        {
            if (!charredDrag && ++checked > 8) break;
            if (!escape && !charredDrag && !NP::TankShouldMove(candidate.score, current, false, currentFlank)) return false;
            if (!bot->IsWithinLOS(candidate.x, candidate.y, candidate.z + 1.0f, true)) continue;
            if (charredDrag)
            {
                float px, py, pz;
                NP::PredictBoss(bx, by, candidate.x, candidate.y, px, py, reach);
                float floorX = px, floorY = py;
                if (!TerraceFloor(bot, floorX, floorY, refZ, pz) ||
                    !HasSafeMeleeFlank(bot, fight.boss, px, py, pz, candidate.facing, refZ, meleeRadius, hazards)) continue;
                PathFinder path(bot);
                if (!path.calculate(candidate.x, candidate.y, candidate.z) || path.getPathType() != PATHFIND_NORMAL) continue;
                auto const end = path.getActualEndPosition();
                if (std::hypot(end.x - candidate.x, end.y - candidate.y) > NP::TANK_ARRIVED ||
                    std::fabs(end.z - candidate.z) > NP::TANK_ARRIVED) continue;
            }
            x = candidate.x; y = candidate.y; z = candidate.z;
            return true;
        }
        return false;
    }

    bool Reservation(Player* member, ObjectGuid boss, NightbaneState& state)
    {
        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        if (!memberAi) return false;
        auto value = memberAi->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state");
        if (!value) return false;
        state = value->Get();
        return state.boss == boss && state.moveReserved && sServerFacade.isMoving(member) &&
            WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 8000;
    }

    // Distance from a point to the nearest other living player (moving bots
    // are judged by their reserved destination).
    float Clearance(PlayerbotAI* ai, ObjectGuid boss, float x, float y)
    {
        Player* bot = ai->GetBot();
        float clearance = 40.0f;
        Group* group = bot->GetGroup();
        if (!group) return clearance;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member == bot || !LivingMember(bot, member)) continue;
            float distance = std::hypot(member->GetPositionX() - x, member->GetPositionY() - y);
            NightbaneState reservation;
            if (Reservation(member, boss, reservation))
                distance = std::max(distance, std::hypot(x - reservation.moveX, y - reservation.moveY));
            clearance = std::min(clearance, distance);
        }
        return clearance;
    }

    bool Trapped(PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        if (bot->HasAuraType(SPELL_AURA_MOD_ROOT) || bot->HasAuraType(SPELL_AURA_MOD_STUN) ||
            bot->HasAuraType(SPELL_AURA_MOD_CONFUSE) || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE)) return true;
        return Deadline(ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state")->Get().trappedUntil, WorldTimer::getMSTime());
    }

    bool IsTaunt(SpellEntry const* spell)
    {
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME) return true;
        return false;
    }
}

NightbaneEncounter Karazhan::GetNightbaneEncounter(PlayerbotAI* ai)
{
    NightbaneEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_KARAZHAN) return fight;
    // The universal start trigger runs for every bot in Karazhan: only bots
    // near the terrace ever look for the boss.
    // Aran's library (z 232) is ~12 yd above the landing spot in 2D: gate on height too.
    if (std::hypot(bot->GetPositionX() - NP::LAND_X, bot->GetPositionY() - NP::LAND_Y) > NP::TERRACE_SCAN_RANGE ||
        std::fabs(bot->GetPositionZ() - NP::FLOOR_Z) > NP::TERRACE_SCAN_HEIGHT) return fight;
    auto value = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state");
    NightbaneState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    auto resolve = [&](ObjectGuid guid) -> Unit*
    {
        Unit* unit = guid ? ai->GetUnit(guid) : nullptr;
        return unit && unit->IsInWorld() && unit->IsAlive() && unit->GetMap() == bot->GetMap() ? unit : nullptr;
    };
    Unit* boss = resolve(state.boss);
    if (!boss && (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 1000))
    {
        std::list<Unit*> units;
        NightbaneCheck check(bot);
        MaNGOS::UnitListSearcher<NightbaneCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, NP::TERRACE_SCAN_RANGE);
        state.boss = units.empty() ? ObjectGuid() : units.front()->GetObjectGuid();
        state.scanned = now;
        value->Set(state);
        boss = resolve(state.boss);
    }
    // Intro flight: not in combat and immune to players until the attack delay.
    if (!boss || !boss->IsInCombat())
    {
        if (state.tankDragPending || state.tankDragRejected)
        {
            state.tankDragPending = state.tankDragRejected = state.tankPlanValid = false;
            state.tankMoveAt = state.tankPlanAt = 0;
            value->Set(state);
        }
        return fight;
    }
    bool const engaged = IsGroupEngagedAoeTarget(ai, boss);
    bool const air = NP::Air(boss->HasByteFlag(UNIT_FIELD_BYTES_1, UNIT_BYTES_1_OFFSET_MISC_FLAGS, UNIT_BYTE1_FLAG_FLY_ANIM), boss->GetPositionZ());
    Spell* cast = boss->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    bool const breathing = !air && cast && cast->m_spellInfo && cast->m_spellInfo->Id == SPELL_NIGHTBANE_SMOLDERING_BREATH;
    // Breath timing gates the main tank's turns (each bot sees the cast in its own scan).
    if (air && state.lastBreathAt) { state.lastBreathAt = 0; value->Set(state); }
    else if (breathing && (!state.lastBreathAt || WorldTimer::getMSTimeDiff(state.lastBreathAt, now) > 4000))
    { state.lastBreathAt = now; value->Set(state); }
    float const hoverDistance = std::hypot(boss->GetPositionX() - NP::HOVER_X, boss->GetPositionY() - NP::HOVER_Y);
    if (!state.addScan || WorldTimer::getMSTimeDiff(state.addScan, now) >= 250)
    {
        state.skeletons.clear(); state.hazards.clear();
        std::list<Unit*> adds;
        SkeletonCheck addCheck(bot);
        MaNGOS::UnitListSearcher<SkeletonCheck> addSearcher(adds, addCheck);
        Cell::VisitAllObjects(bot, addSearcher, 90.0f);
        for (Unit* add : adds) state.skeletons.push_back(add->GetObjectGuid());
        std::sort(state.skeletons.begin(), state.skeletons.end());
        DynamicObjectList fields;
        NightbaneFieldCheck fieldCheck(bot);
        MaNGOS::DynamicObjectListSearcher<NightbaneFieldCheck> fieldSearcher(fields, fieldCheck);
        Cell::VisitAllObjects(bot, fieldSearcher, 90.0f);
        bool raining = boss->HasAura(SPELL_NIGHTBANE_RAIN_OF_BONES);
        for (DynamicObject* field : fields)
            if (field->GetSpellId() == SPELL_NIGHTBANE_RAIN_OF_BONES) raining = true;
        for (DynamicObject* field : fields)
        {
            uint32 const id = field->GetSpellId();
            if (id == SPELL_NIGHTBANE_CHARRED_EARTH)
                state.hazards.push_back({field->GetPositionX(), field->GetPositionY(), field->GetPositionZ(),
                    std::max(field->GetRadius(), NP::CHARRED_RADIUS), false});
            // 37091 fields keep a 25 s dummy aura; they only hurt while the 11 s channel pulses.
            else if (raining)
                state.hazards.push_back({field->GetPositionX(), field->GetPositionY(), field->GetPositionZ(), NP::RAIN_RADIUS, true});
        }
        state.addScan = now;
        if (engaged) state.lastEngaged = now;
        // Lift-off flies to the hover point; landing path 1 leaves it again.
        if (!air) state.hovered = false;
        else if (hoverDistance < 4.0f) state.hovered = true;
        // Pickup hold: how long the main tank has had the ground boss.
        Player* main = GetAttumenMainTank(ai);
        if (air) state.groundPickups = 0;
        if (air || !main || boss->GetVictim() != main)
        {
            state.mainVictimSince = 0;
            if (state.tankDragPending || state.tankDragRejected)
            {
                state.tankDragPending = state.tankDragRejected = state.tankPlanValid = false;
                state.tankMoveAt = state.tankPlanAt = 0;
            }
        }
        else if (!state.mainVictimSince) { state.mainVictimSince = now; ++state.groundPickups; }
        value->Set(state);
    }
    // Lift-off and landing reset threat; keep the strategy through that gap.
    if (!engaged && (!state.lastEngaged || WorldTimer::getMSTimeDiff(state.lastEngaged, now) > 15000 || !bot->IsInCombat()))
        return fight;
    fight.boss = boss;
    fight.active = true;
    fight.air = air;
    fight.landing = air && state.hovered && hoverDistance > 3.0f;
    fight.breathing = breathing;
    fight.breathSeen = state.lastBreathAt != 0;
    fight.sinceBreathMs = state.lastBreathAt ? WorldTimer::getMSTimeDiff(state.lastBreathAt, now) : 0;
    // The cast keeps the orientation it started with; otherwise the boss turns to its victim.
    fight.facing = fight.breathing ? boss->GetOrientation() : Facing(boss);
    fight.mainHeldMs = state.mainVictimSince ? WorldTimer::getMSTimeDiff(state.mainVictimSince, now) : 0;
    fight.opener = state.groundPickups <= 1;
    fight.hazards = state.hazards;
    for (NightbaneHazard const& hazard : state.hazards) if (hazard.rain) fight.raining = true;
    for (ObjectGuid guid : state.skeletons)
        if (Unit* add = resolve(guid)) fight.skeletons.push_back(add);
    return fight;
}

bool Karazhan::NightbaneSupport(PlayerbotAI* ai, Player* member)
{
    return member && !PlayerbotAI::IsTank(member) && (PlayerbotAI::IsHeal(member) || ai->IsRanged(member));
}

Unit* Karazhan::GetNightbaneTarget(PlayerbotAI* ai)
{
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    Player* bot = ai->GetBot();
    if (!fight.active || PlayerbotAI::IsHeal(bot)) return nullptr;
    Player* main = GetAttumenMainTank(ai);
    bool const tank = PlayerbotAI::IsTank(bot);
    bool const ranged = ai->IsRanged(bot) && !tank;
    // Skeletons first; on the ground the main tank keeps holding the boss.
    if (!fight.skeletons.empty() && !(bot == main && !fight.air))
    {
        Unit* best = nullptr; float bestScore = -1e9f;
        for (Unit* add : fight.skeletons)
        {
            Unit* victim = add->GetVictim();
            bool const onTank = victim && victim->GetTypeId() == TYPEID_PLAYER && PlayerbotAI::IsTank(static_cast<Player*>(victim));
            float const distance = sServerFacade.GetDistance2d(bot, add);
            // Tanks rescue loose skeletons (they spawn on the boss's healer-held
            // victim); damage focuses the lowest one so the boss lands sooner.
            float const score = tank ? (victim == bot ? 40.0f : !onTank ? 60.0f : 0.0f) - distance :
                -add->GetHealthPercent() * 2.0f - (ranged ? 0.0f : distance * 0.5f);
            if (!best || score > bestScore || (score == bestScore && add->GetObjectGuid() < best->GetObjectGuid()))
            { best = add; bestScore = score; }
        }
        return best;
    }
    if (!fight.air) return fight.boss;
    // The hovering boss has death prevention and support-only threat:
    // only ranged damage is worth spending on it.
    return ranged ? fight.boss : nullptr;
}

bool Karazhan::NightbaneAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    if (!target || target->GetEntry() != NPC_NIGHTBANE) return true;
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    if (!fight.active || target != fight.boss) return true;
    Player* bot = ai->GetBot();
    if (PlayerbotAI::IsHeal(bot)) return false;
    // SetSupportThreatOnly(true) in the air: damage builds no threat.
    if (fight.air) return true;
    Player* main = GetAttumenMainTank(ai);
    if (!main || bot == main) return true;
    // Landing calls DoResetThreat then AttackClosestEnemy: wait for the main tank,
    // and give it a head start after every pickup (2026-10-23: an offtank's first
    // Exorcism after the landing reset took the boss).
    if (!NP::PickupHeld(fight.mainHeldMs, fight.opener)) return false;
    ThreatManager& threat = sServerFacade.GetThreatManager(fight.boss);
    return NP::ThreatReady(threat.getThreat(bot), bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f,
        threat.getThreat(main), fight.boss->GetVictim() == main, PlayerbotAI::IsTank(bot) ? NP::OFFTANK_THREAT_CAP : NP::THREAT_CAP);
}

bool Karazhan::NightbaneAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!spell) return true;
    Player* bot = ai->GetBot();
    if (bot->GetMapId() != MAP_KARAZHAN) return true;
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    if (!fight.active) return true;
    bool const main = bot == GetAttumenMainTank(ai);
    // Righteous Defense is a positive parent spell whose child taunts.
    if (spell->Id == 31789) return main || (fight.air && PlayerbotAI::IsTank(bot));
    if (spell->Id == SPELL_FEAR_WARD || spell->Id == SPELL_TREMOR_TOTEM) return true;
    bool const skeleton = target && target->GetEntry() == NPC_RESTLESS_SKELETON;
    // 2026-10-23: a prot paladin offtank kept taking the boss with Consecration,
    // Holy Shield and Righteous Fury healing, none of which target the boss.
    // A non-healer that may not hit the boss builds no boss threat at all; only
    // plain self buffs (threat drops such as Fade/Feign Death) stay, and not for tanks.
    if (!fight.air && !main && !skeleton && !PlayerbotAI::IsHeal(bot) && !NightbaneAllowsAttack(ai, fight.boss))
        return (!target || target == bot) && !PlayerbotAI::IsTank(bot) && IsPositiveSpell(spell, bot, bot);
    if (IsPositiveSpell(spell, bot, target)) return true;
    if (target != fight.boss)
        return !(skeleton && !PlayerbotAI::IsTank(bot) && IsTaunt(spell));
    if (!main && IsTaunt(spell)) return false;
    return NightbaneAllowsAttack(ai, target);
}

bool Karazhan::NightbaneEscaping(PlayerbotAI* ai)
{
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    if (!fight.active || (fight.hazards.empty() && !fight.breathing)) return false;
    Player* bot = ai->GetBot();
    // A feared, rooted or stalled bot is not "escaping": its normal AI must keep running.
    if (!bot->IsAlive() || sServerFacade.IsFeared(bot) || Trapped(ai)) return false;
    if (InBreathCast(fight, bot, GetAttumenMainTank(ai), bot->GetPositionX(), bot->GetPositionY())) return true;
    return NP::InHazard(Circles(fight, bot->GetPositionZ()), bot->GetPositionX(), bot->GetPositionY(), NP::HAZARD_INSIDE);
}

bool Karazhan::NightbaneSpotSafe(PlayerbotAI* ai, float x, float y)
{
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    if (!fight.active) return true;
    Player* bot = ai->GetBot();
    return !InBreathCast(fight, bot, GetAttumenMainTank(ai), x, y) &&
        !NP::InHazard(Circles(fight, bot->GetPositionZ()), x, y, NP::HAZARD_INSIDE);
}

bool Karazhan::NightbaneMainTankTaunt(PlayerbotAI* ai, Unit* target)
{
    if (!target || target->GetEntry() != NPC_NIGHTBANE) return false;
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    if (!fight.active || fight.air || target != fight.boss) return false;
    Player* bot = ai->GetBot();
    Unit* victim = fight.boss->GetVictim();
    // The generic gate never taunts off another tank; at Nightbane only the
    // main tank is meant to hold the boss (2026-10-23: Bemvaen kept it from Ikpi).
    return bot == GetAttumenMainTank(ai) && victim && victim != bot && victim->GetTypeId() == TYPEID_PLAYER;
}

void Karazhan::NightbaneMarkTrapped(PlayerbotAI* ai, uint32 duration)
{
    auto value = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state");
    auto state = value->Get();
    state.trappedUntil = WorldTimer::getMSTime() + duration; state.escapeLaunched = 0; state.moveReserved = false;
    value->Set(state);
}

bool Karazhan::NightbaneEscapeStalled(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    auto const state = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state")->Get();
    if (!state.escapeLaunched || sServerFacade.isMoving(bot)) return false;
    float const progress = std::hypot(bot->GetPositionX() - state.escapeX, bot->GetPositionY() - state.escapeY);
    if (!NP::Stalled(progress, WorldTimer::getMSTimeDiff(state.escapeLaunched, WorldTimer::getMSTime()))) return false;
    NightbaneMarkTrapped(ai, NP::TRAPPED_MS);
    return true;
}

void Karazhan::NightbaneNoteEscape(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    auto value = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    // Keep the original launch inside the stall window; re-launching every
    // replan would hide a bot that never moves.
    if (state.escapeLaunched && WorldTimer::getMSTimeDiff(state.escapeLaunched, now) < NP::LAUNCH_WINDOW_MS &&
        std::hypot(bot->GetPositionX() - state.escapeX, bot->GetPositionY() - state.escapeY) < NP::STALL_PROGRESS) return;
    state.escapeLaunched = now; state.escapeX = bot->GetPositionX(); state.escapeY = bot->GetPositionY();
    value->Set(state);
}

bool Karazhan::NightbaneBackoff(PlayerbotAI* ai)
{
    return Deadline(ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state")->Get().noSpotUntil, WorldTimer::getMSTime());
}

bool Karazhan::NightbaneTankDragging(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (bot->GetMapId() != MAP_KARAZHAN) return false;
    auto const state = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state")->Get();
    if (!state.tankMoveAt || bot != GetAttumenMainTank(ai)) return false;
    uint32 const elapsed = WorldTimer::getMSTimeDiff(state.tankMoveAt, WorldTimer::getMSTime());
    if (state.tankDragPending)
    {
        auto const fight = GetNightbaneEncounter(ai);
        return elapsed < NP::DRAG_MAX_FOLLOW_MS && fight.active && !fight.air && fight.boss->GetVictim() == bot;
    }
    return elapsed < NP::TANK_DRAG_MS && sServerFacade.isMoving(bot) && GetNightbaneEncounter(ai).active;
}

Unit* Karazhan::GetNightbaneIntroBoss(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_KARAZHAN || bot->IsInCombat()) return nullptr;
    GetNightbaneEncounter(ai); // terrace gate + boss scan (stores the guid even before combat)
    auto const state = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state")->Get();
    Unit* boss = state.boss ? ai->GetUnit(state.boss) : nullptr;
    if (!boss || !boss->IsInWorld() || !boss->IsAlive() || boss->GetMap() != bot->GetMap() || boss->IsInCombat()) return nullptr;
    // Reset() levitates the boss for the whole intro flight; it lands on path 0 point 11
    // and attacks the closest player 2 s later.
    bool const landed = std::hypot(boss->GetPositionX() - NP::INTRO_LAND_X, boss->GetPositionY() - NP::INTRO_LAND_Y) < 6.0f;
    return boss->IsLevitating() || landed ? boss : nullptr;
}

bool Karazhan::NightbaneIntroNeedsTankForm(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (bot->getClass() != CLASS_DRUID || !GetNightbaneIntroBoss(ai) || bot != GetAttumenMainTank(ai)) return false;
    // User 2026-10-23: the tank must be in bear form before the landing, not after the pull.
    return !ai->HasAura("dire bear form", bot) && !ai->HasAura("bear form", bot);
}

bool Karazhan::NightbaneThreatExempt(PlayerbotAI* ai, Unit* target)
{
    if (!target || ai->GetBot()->GetMapId() != MAP_KARAZHAN) return false;
    uint32 const entry = target->GetEntry();
    if (entry != NPC_NIGHTBANE && entry != NPC_RESTLESS_SKELETON) return false;
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    if (!fight.active) return false;
    // The hovering boss has support-only threat.
    if (entry == NPC_NIGHTBANE) return target == fight.boss && fight.air;
    // A skeleton no tank holds is already hitting someone (they spawn on the Rain of
    // Bones target, usually a healer): holding damage only keeps it alive. 2026-10-23:
    // 57 high_threat holds on such skeletons. Tank-held skeletons keep normal threat rules.
    Unit* victim = target->GetVictim();
    return !(victim && victim->GetTypeId() == TYPEID_PLAYER && PlayerbotAI::IsTank(static_cast<Player*>(victim)));
}

namespace
{
    // Predicted facing after the intro landing: towards the main tank's planned spot
    // (the boss attacks the closest player, which the tank makes itself).
    bool IntroFacing(Player* main, float& facing)
    {
        if (!main) return false;
        float tx = main->GetPositionX(), ty = main->GetPositionY();
        if (PlayerbotAI* mainAi = main->GetPlayerbotAI())
        {
            auto value = mainAi->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state");
            if (value)
            {
                NightbaneState const state = value->Get();
                if (state.landPlanValid && state.landForX == NP::INTRO_LAND_X && state.landForY == NP::INTRO_LAND_Y)
                { tx = state.landX; ty = state.landY; }
            }
        }
        if (std::hypot(tx - NP::INTRO_LAND_X, ty - NP::INTRO_LAND_Y) > 12.0f) return false;
        facing = std::atan2(ty - NP::INTRO_LAND_Y, tx - NP::INTRO_LAND_X);
        return true;
    }

    bool IntroNeedsMove(PlayerbotAI* ai, Player* main)
    {
        Player* bot = ai->GetBot();
        float const x = bot->GetPositionX(), y = bot->GetPositionY();
        if (bot == main)
        {
            float lx, ly, lz;
            if (!LandingSpot(ai, NP::INTRO_LAND_X, NP::INTRO_LAND_Y, {}, lx, ly, lz)) return false;
            return NP::LandingSpotNeedsMove(std::hypot(x - lx, y - ly));
        }
        float const land = std::hypot(x - NP::INTRO_LAND_X, y - NP::INTRO_LAND_Y);
        if (NP::IntroNeedsClear(land)) return true;
        float facing;
        if (!IntroFacing(main, facing)) return false;
        float const rel = NP::RelativeArc(NP::INTRO_LAND_X, NP::INTRO_LAND_Y, facing, x, y);
        return NP::InBreath(rel, land, NP::BREATH_DODGE_MARGIN) || NP::InTail(rel, land, NP::Deg(8.0f));
    }

    // Raid staging for the intro landing: flank ring around the landing point.
    bool IntroSpot(PlayerbotAI* ai, Player* main, float& x, float& y, float& z)
    {
        Player* bot = ai->GetBot();
        if (bot == main) return LandingSpot(ai, NP::INTRO_LAND_X, NP::INTRO_LAND_Y, {}, x, y, z);
        float facing = 0.0f;
        bool const known = IntroFacing(main, facing);
        bool const healer = PlayerbotAI::IsHeal(bot);
        float const ox = bot->GetPositionX(), oy = bot->GetPositionY();
        float bestScore = -1e9f, pz;
        bool found = false;
        for (float radius : {17.0f, 20.0f, 23.0f, 26.0f})
            for (int step = 0; step < 36; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / 36.0f);
                float px = NP::INTRO_LAND_X + radius * std::cos(angle), py = NP::INTRO_LAND_Y + radius * std::sin(angle);
                if (!TerraceFloor(bot, px, py, NP::FLOOR_Z, pz)) continue;
                float const distance = std::hypot(px - NP::INTRO_LAND_X, py - NP::INTRO_LAND_Y);
                float const clearance = Clearance(ai, ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state")->Get().boss, px, py);
                float score;
                if (known)
                {
                    float const rel = NP::RelativeArc(NP::INTRO_LAND_X, NP::INTRO_LAND_Y, facing, px, py);
                    int const tier = NP::SupportSpotTier(rel, distance, clearance);
                    if (tier < 0) continue;
                    score = NP::SupportScore(clearance, distance, rel, std::hypot(px - ox, py - oy), healer) - tier * NP::RELAXED_PENALTY;
                }
                else
                {
                    if (clearance < NP::RELAXED_SPACING) continue;
                    score = std::min(clearance, NP::SPACING + 2.0f) * 8.0f - std::hypot(px - ox, py - oy);
                }
                if (healer && main && main != bot && std::hypot(px - main->GetPositionX(), py - main->GetPositionY()) > NP::HEAL_RANGE) continue;
                if (score <= bestScore || !bot->IsWithinLOS(px, py, pz + 1.0f, true)) continue;
                bestScore = score; x = px; y = py; z = pz; found = true;
            }
        return found;
    }
}

bool Karazhan::NightbaneNeedsPosition(PlayerbotAI* ai)
{
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    if (!fight.active)
    {
        // Intro flight: stage the tank on its landing spot, the raid on the flanks.
        Player* bot = ai->GetBot();
        if (!bot->IsAlive() || !GetNightbaneIntroBoss(ai) || NightbaneBackoff(ai)) return false;
        return IntroNeedsMove(ai, GetAttumenMainTank(ai));
    }
    Player* bot = ai->GetBot();
    Player* main = GetAttumenMainTank(ai);
    if (bot == main && !fight.air && fight.boss->GetVictim() == bot)
    {
        auto value = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state");
        auto state = value->Get();
        if (state.tankDragPending)
        {
            if (WaitForCharredDrag(ai, fight, state, WorldTimer::getMSTime())) return false;
            value->Set(state);
        }
    }
    if (!bot->IsAlive() || sServerFacade.IsFeared(bot) || Trapped(ai) || NightbaneEscaping(ai) || NightbaneBackoff(ai)) return false;
    bool const support = NightbaneSupport(ai, bot);
    ObjectGuid const guid = fight.boss->GetObjectGuid();
    float const x = bot->GetPositionX(), y = bot->GetPositionY();
    if (fight.air)
    {
        float const land = std::hypot(x - NP::LAND_X, y - NP::LAND_Y);
        // Landing does AttackClosestEnemy: the main tank owns the spot once the
        // skeletons are dead or the boss is already flying the landing path.
        if (bot == main)
        {
            if (!fight.skeletons.empty() && !fight.landing) return false;
            float lx, ly, lz;
            if (!LandingSpot(ai, NP::LAND_X, NP::LAND_Y, Circles(fight, NP::FLOOR_Z), lx, ly, lz)) return NP::LandingTankNeedsMove(land);
            return NP::LandingSpotNeedsMove(std::hypot(x - lx, y - ly));
        }
        // Tanks and melee are busy with skeletons; they come back afterwards,
        // but nobody else may stand on the landing spot while the boss comes down.
        if (!support && !fight.skeletons.empty()) return fight.landing && land < NP::AIR_INNER_TRIGGER;
        return NP::AirNeedsMove(land, std::hypot(x - NP::HOVER_X, y - NP::HOVER_Y), Clearance(ai, guid, x, y));
    }
    if (bot == main)
    {
        // Turn or drag the boss: off Charred Earth, breath and tail away from the
        // raid and over the void, flanks on the floor (2026-10-23 pulls 2/3).
        auto value = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state");
        auto state = value->Get();
        uint32 const now = WorldTimer::getMSTime();
        bool const settled = Settled(fight, main) || (state.tankDragRejected && fight.boss->GetVictim() == bot);
        uint32 const sinceMove = state.tankMoveAt ? WorldTimer::getMSTimeDiff(state.tankMoveAt, now) : 0xFFFFFFFF;
        // A launched turn/drag is finished first (pull 8/9: patch drags re-planned every second).
        bool const committed = state.tankMoveAt &&
            NP::TankCommitted(sinceMove, std::hypot(x - state.moveX, y - state.moveY));
        bool decide = false;
        char const* decision = "hold_unsettled";
        TankPlanInfo info;
        bool const planDue = !state.tankPlanAt || WorldTimer::getMSTimeDiff(state.tankPlanAt, now) >= NP::TANK_PLAN_MS;
        if (settled && !fight.breathing && !committed && planDue)
        {
            auto const charred = Circles(fight, GroundRefZ(fight.boss), true);
            state.tankPlanPatch = NeedsCharredDrag(ai, fight, charred);
            if (!state.tankPlanPatch) state.tankDragRejected = false;
            state.tankPlanValid = PlanTankSpot(ai, fight, false, state.tankPlanPatch, state, state.tankX, state.tankY, state.tankZ, &info);
            state.tankPlanAt = now;
        }
        if (fight.breathing) decision = "hold_breath_cast";
        else if (committed) decision = "hold_committed";
        else if (!settled) decision = "hold_unsettled";
        else if (!state.tankPlanValid)
            decision = state.tankPlanPatch ? "hold_no_clear_spot" : info.currentFlank >= NP::TANK_FLANK_MIN ? "hold_good_geometry" : "hold_no_gain";
        // Off Charred Earth at once; a turn for geometry only right after a breath.
        else if (state.tankPlanPatch) { decide = true; decision = "patch_drag"; }
        else if (!NP::TurnWindowOpen(fight.sinceBreathMs, fight.breathSeen)) decision = "hold_window_closed";
        else if (sinceMove < NP::TANK_MOVE_INTERVAL_MS) decision = "hold_interval";
        else { decide = true; decision = "turn"; }
        // Boss direction log (1/s, reason trace): actual orientation, victim facing, plan.
        if (planDue && (!state.tankLogAt || WorldTimer::getMSTimeDiff(state.tankLogAt, now) >= 1000))
        {
            state.tankLogAt = now;
            char details[320];
            Unit* victim = fight.boss->GetVictim();
            std::snprintf(details, sizeof(details),
                "boss_x=%.1f;boss_y=%.1f;boss_o=%.0f;victim_facing=%.0f;victim=%s;cur_flank=%d;cur_score=%.1f;best_facing=%.0f;best_flank=%d;best_score=%.1f;since_breath=%u;breath_seen=%d;since_move=%u;patch=%d",
                fight.boss->GetPositionX(), fight.boss->GetPositionY(), fight.boss->GetOrientation() * 180.0f / NP::PI,
                std::fmod(fight.facing * 180.0f / NP::PI + 360.0f, 360.0f), victim ? victim->GetName() : "none",
                info.currentFlank, info.current, std::fmod(info.bestFacing * 180.0f / NP::PI + 360.0f, 360.0f), info.bestFlank, info.best,
                fight.sinceBreathMs, fight.breathSeen ? 1 : 0, sinceMove == 0xFFFFFFFF ? 0u : sinceMove, state.tankPlanPatch ? 1 : 0);
            GroupBotTrace::LogReason(ai, "nightbane_tank_plan", decision, fight.boss, details);
        }
        value->Set(state);
        return decide;
    }
    bool const settled = Settled(fight, main);
    float const rel = NP::RelativeArc(fight.boss->GetPositionX(), fight.boss->GetPositionY(), fight.facing, x, y);
    float const distance = sServerFacade.GetDistance2d(bot, fight.boss);
    if (support)
    {
        if (NP::SupportNeedsMove(rel, distance, Clearance(ai, guid, x, y), settled)) return true;
        if (!settled) return false;
        if (PlayerbotAI::IsHeal(bot)) return sServerFacade.GetDistance2d(bot, main) > NP::HEAL_RANGE + 4.0f || !bot->IsWithinLOSInMap(main);
        return !bot->IsWithinLOSInMap(fight.boss);
    }
    // Melee (including the offtank) on a skeleton is handled by normal melee movement.
    if (GetNightbaneTarget(ai) != fight.boss) return false;
    return NP::MeleeNeedsMove(rel, bot->CanReachWithMeleeAttack(fight.boss), settled);
}

bool Karazhan::GetNightbanePosition(PlayerbotAI* ai, bool escape, float& x, float& y, float& z, bool& charredDrag)
{
    charredDrag = false;
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    if (!fight.active)
        return !escape && GetNightbaneIntroBoss(ai) && IntroSpot(ai, GetAttumenMainTank(ai), x, y, z);
    Player* bot = ai->GetBot();
    Unit* boss = fight.boss;
    Player* main = GetAttumenMainTank(ai);
    bool const support = NightbaneSupport(ai, bot);
    bool const healer = PlayerbotAI::IsHeal(bot);
    bool const ranged = ai->IsRanged(bot) && !PlayerbotAI::IsTank(bot);
    ObjectGuid const guid = boss->GetObjectGuid();
    float const refZ = fight.air || std::fabs(boss->GetPositionZ() - NP::FLOOR_Z) < 3.0f ? NP::FLOOR_Z : boss->GetPositionZ();
    std::vector<NP::Circle> const hazards = Circles(fight, refZ);
    float const ox = bot->GetPositionX(), oy = bot->GetPositionY();
    float const bx = boss->GetPositionX(), by = boss->GetPositionY();
    float const facing = fight.facing;
    struct Spot { float x, y, z, score; };
    std::vector<Spot> spots;
    if (bot == main && !fight.air)
    {
        auto const state = ai->GetAiObjectContext()->GetValue<NightbaneState>("nightbane state")->Get();
        if (escape)
        {
            auto const charred = Circles(fight, refZ, true);
            if (boss->GetVictim() == bot && NeedsCharredDrag(ai, fight, charred) &&
                PlanTankSpot(ai, fight, true, true, state, x, y, z))
            {
                charredDrag = true;
                return true;
            }
            // Get the tank out immediately if the terrace blocks a complete drag.
            return PlanTankSpot(ai, fight, true, false, state, x, y, z);
        }
        if (!state.tankPlanValid) return false;
        charredDrag = state.tankPlanPatch;
        x = state.tankX; y = state.tankY; z = state.tankZ;
        return true;
    }
    // Floor first (cached, snaps to a 0.5 yd grid): the terrace is a ~20 yd wide U,
    // so most ring points are over the edge or inside the central block.
    float pz = refZ;
    // Last resort for a ground bot standing in a cone with no ring spot: the nearest
    // floor outside both cones. 2026-10-23: support with no_safe_spot stood in the
    // rear cone and Tail Sweep knocked 13 bots off the balcony.
    auto coneExit = [&]()
    {
        if (fight.air) return;
        float const rel0 = NP::RelativeArc(bx, by, facing, ox, oy), distance0 = std::hypot(ox - bx, oy - by);
        if (!NP::InBreath(rel0, distance0, NP::Deg(5.0f)) && !NP::InTail(rel0, distance0, NP::Deg(5.0f))) return;
        for (float radius : {3.0f, 5.0f, 7.0f, 9.0f, 12.0f, 15.0f, 18.0f, 22.0f})
            for (int step = 0; step < 24; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / 24.0f);
                float px = ox + radius * std::cos(angle), py = oy + radius * std::sin(angle);
                if (!TerraceFloor(bot, px, py, refZ, pz)) continue;
                float const rel = NP::RelativeArc(bx, by, facing, px, py), distance = std::hypot(px - bx, py - by);
                if (NP::InBreath(rel, distance, NP::BREATH_DODGE_MARGIN) || NP::InTail(rel, distance, NP::Deg(8.0f))) continue;
                if (distance > NP::RAID_MAX_DISTANCE || NP::InHazard(hazards, px, py, NP::HAZARD_CLEAR)) continue;
                if (healer && main && main != bot && std::hypot(px - main->GetPositionX(), py - main->GetPositionY()) > NP::HEAL_RANGE) continue;
                spots.push_back({px, py, pz, NP::EscapeScore(radius, NP::PathExposure(hazards, ox, oy, px, py), true)});
            }
    };
    if (escape)
    {
        float const breathMargin = fight.breathing ? NP::BREATH_DODGE_MARGIN : NP::Deg(5.0f);
        // 26-34 yd: a ranged bot 30+ yd down the 22 yd wide band cannot leave the cone
        // sideways (pull 9, 22:58:33); it has to come back towards a flank.
        for (float radius : {3.0f, 5.0f, 7.0f, 9.0f, 12.0f, 15.0f, 18.0f, 22.0f, 26.0f, 30.0f, 34.0f})
            for (int step = 0; step < 24; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / 24.0f);
                float px = ox + radius * std::cos(angle), py = oy + radius * std::sin(angle);
                if (!TerraceFloor(bot, px, py, refZ, pz)) continue;
                if (NP::InHazard(hazards, px, py, NP::HAZARD_CLEAR)) continue;
                if (fight.air ? std::hypot(px - NP::HOVER_X, py - NP::HOVER_Y) > NP::AIR_HOVER_TRIGGER :
                    std::hypot(px - bx, py - by) > NP::RAID_MAX_DISTANCE) continue;
                int const exposure = NP::PathExposure(hazards, ox, oy, px, py);
                float score;
                {
                    if (!fight.air)
                    {
                        float const rel = NP::RelativeArc(bx, by, facing, px, py), distance = std::hypot(px - bx, py - by);
                        // Never trade a ground patch for the breath or the tail sweep; a breath
                        // dodge needs the wider margin because the cast is already running.
                        if (NP::InBreath(rel, distance, breathMargin) || NP::InTail(rel, distance, NP::Deg(5.0f))) continue;
                    }
                    score = NP::EscapeScore(radius, exposure, true);
                }
                spots.push_back({px, py, pz, score});
            }
    }
    else if (fight.air)
    {
        // Be the closest player when the boss lands (AttackClosestEnemy), on the side
        // that gives the best facing.
        if (bot == main && LandingSpot(ai, NP::LAND_X, NP::LAND_Y, hazards, x, y, z)) return true;
        if (bot == main)
        {
            std::vector<Spot> landing{{NP::LAND_X, NP::LAND_Y, refZ, 0.0f}};
            for (float radius : {2.0f, 4.0f, 6.0f})
                for (int step = 0; step < 16; ++step)
                {
                    float const angle = step * (2.0f * M_PI_F / 16.0f);
                    landing.push_back({NP::LAND_X + radius * std::cos(angle), NP::LAND_Y + radius * std::sin(angle), refZ, -radius * 3.0f});
                }
            for (Spot s : landing)
            {
                if (!TerraceFloor(bot, s.x, s.y, refZ, s.z) || NP::InHazard(hazards, s.x, s.y, NP::HAZARD_CLEAR)) continue;
                s.score -= std::hypot(s.x - ox, s.y - oy) * 0.1f;
                spots.push_back(s);
            }
        }
        else
            for (float radius : {14.0f, 17.0f, 20.0f, 23.0f})
                for (int step = 0; step < 36; ++step)
                {
                    float const angle = step * (2.0f * M_PI_F / 36.0f);
                    float px = NP::LAND_X + radius * std::cos(angle), py = NP::LAND_Y + radius * std::sin(angle);
                    if (!TerraceFloor(bot, px, py, refZ, pz)) continue;
                    float const hover = std::hypot(px - NP::HOVER_X, py - NP::HOVER_Y);
                    float const land = std::hypot(px - NP::LAND_X, py - NP::LAND_Y);
                    if (hover > NP::AIR_HOVER_MAX || NP::InHazard(hazards, px, py, NP::HAZARD_CLEAR) ||
                        NP::PathExposure(hazards, ox, oy, px, py)) continue;
                    float const clearance = Clearance(ai, guid, px, py);
                    if (!NP::AirSpotValid(land, hover, clearance)) continue;
                    spots.push_back({px, py, pz, NP::AirScore(clearance, hover, std::hypot(px - ox, py - oy), ranged || healer)});
                }
    }
    else if (support)
    {
        for (float radius : {12.0f, 14.0f, 17.0f, 20.0f, 23.0f, 26.0f, 29.0f, 32.0f})
            for (int step = 0; step < 48; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / 48.0f);
                float px = bx + radius * std::cos(angle), py = by + radius * std::sin(angle);
                // Cheap arc test first; the relaxed band is the widest one accepted.
                float rel = NP::RelativeArc(bx, by, facing, px, py);
                if (rel < NP::RELAXED_MIN - NP::Deg(2.0f) || rel > NP::RELAXED_MAX + NP::Deg(2.0f)) continue;
                if (!TerraceFloor(bot, px, py, refZ, pz)) continue;
                rel = NP::RelativeArc(bx, by, facing, px, py);
                float const distance = std::hypot(px - bx, py - by);
                if (healer && main && std::hypot(px - main->GetPositionX(), py - main->GetPositionY()) > NP::HEAL_RANGE) continue;
                if (NP::InHazard(hazards, px, py, NP::HAZARD_CLEAR) || NP::PathExposure(hazards, ox, oy, px, py)) continue;
                float const clearance = Clearance(ai, guid, px, py);
                int const tier = NP::SupportSpotTier(rel, distance, clearance);
                if (tier < 0) continue;
                spots.push_back({px, py, pz, NP::SupportScore(clearance, distance, rel, std::hypot(px - ox, py - oy), healer) -
                    tier * NP::RELAXED_PENALTY});
            }
        if (spots.empty()) coneExit();
    }
    else
    {
        float const radius = NP::MeleeRadius(bot->GetCombinedCombatReach(boss, true));
        for (float side : {-1.0f, 1.0f})
            for (int step = 0; step <= 8; ++step)
            {
                float px, py;
                float const offset = side * (NP::FLANK_MIN + step * (NP::FLANK_MAX - NP::FLANK_MIN) / 8.0f);
                if (!MeleeFlankPoint(bot, bx, by, facing, refZ, radius, offset, hazards, px, py, pz) ||
                    NP::PathExposure(hazards, ox, oy, px, py)) continue;
                float const rel = NP::RelativeArc(bx, by, facing, px, py);
                spots.push_back({px, py, pz, NP::MeleeScore(rel, std::hypot(px - ox, py - oy), Clearance(ai, guid, px, py))});
            }
        if (spots.empty()) coneExit();
    }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    uint32 validated = 0;
    for (Spot const& spot : spots)
    {
        // LoS checks are the expensive part; every candidate already has floor.
        if (++validated > 24) break;
        if (!bot->IsWithinLOS(spot.x, spot.y, spot.z + 1.0f, true)) continue;
        if (!escape && (support || !fight.air) && !boss->IsWithinLOS(spot.x, spot.y, spot.z + 1.0f, true)) continue;
        if (!escape && healer && main && main != bot && !main->IsWithinLOS(spot.x, spot.y, spot.z + 1.0f, true)) continue;
        x = spot.x; y = spot.y; z = spot.z;
        return true;
    }
    return false;
}

Player* Karazhan::GetNightbaneDispelTarget(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (bot->getClass() != CLASS_PRIEST && bot->getClass() != CLASS_PALADIN) return nullptr;
    if (!GetNightbaneEncounter(ai).active) return nullptr;
    // Searing Cinders (Smoking Blast DoT) and Distracting Ash are both magic.
    std::string const spell = bot->getClass() == CLASS_PRIEST ? "dispel magic" : "cleanse";
    Player* best = nullptr; float score = 0.0f;
    auto consider = [&](Player* member)
    {
        if (!LivingMember(bot, member)) return;
        float priority = 0.0f;
        if (member->HasAura(SPELL_NIGHTBANE_SEARING_CINDERS)) priority = 100.0f + (100.0f - member->GetHealthPercent());
        else if (member->HasAura(SPELL_NIGHTBANE_DISTRACTING_ASH_AIR) || member->HasAura(SPELL_NIGHTBANE_DISTRACTING_ASH_GROUND))
            priority = PlayerbotAI::IsTank(member) ? 50.0f : PlayerbotAI::IsHeal(member) ? 10.0f : 30.0f;
        if (priority <= 0.0f) return;
        if (member == bot) priority += 5.0f;
        if (priority > score && ai->CanCastSpell(spell, member, 0)) { score = priority; best = member; }
    };
    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            consider(ref->getSource());
    }
    else
        consider(bot);
    return best;
}

Unit* Karazhan::GetNightbaneFearCounterTarget(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    uint8 const cls = bot->getClass();
    if (cls != CLASS_PRIEST && cls != CLASS_SHAMAN) return nullptr;
    NightbaneEncounter const fight = GetNightbaneEncounter(ai);
    // Bellowing Roar is a ground ability (35 yd fear, every 38-48 s).
    if (!fight.active || fight.air) return nullptr;
    Player* main = GetAttumenMainTank(ai);
    if (cls == CLASS_PRIEST)
    {
        if (!main || ai->HasAura("fear ward", main) || !ai->CanCastSpell("fear ward", main, 0)) return nullptr;
        return main;
    }
    if (!Settled(fight, main) || sServerFacade.GetDistance2d(bot, fight.boss) > 28.0f) return nullptr;
    if (ai->GetAiObjectContext()->GetValue<bool>("has totem", "tremor totem")->Get()) return nullptr;
    return ai->CanCastSpell("tremor totem", bot, 0) ? bot : nullptr;
}
