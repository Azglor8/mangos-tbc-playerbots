#include "playerbot/playerbot.h"
#include "CrucibleRingStrategy.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "MotionGenerators/PathFinder.h"
#include "Maps/GridMap.h"
#include <algorithm>
#include <array>
#include <mutex>

using namespace ai;
namespace R = ai::CrucibleRingPolicy;
using CrucibleRing::RingState;

namespace
{
    RingState GetState(PlayerbotAI* ai)
    {
        return ai->GetAiObjectContext()->GetValue<RingState>("crucible ring state")->Get();
    }
    void SetState(PlayerbotAI* ai, RingState const& state)
    {
        ai->GetAiObjectContext()->GetValue<RingState>("crucible ring state")->Set(state);
    }

    // Idle (not in combat) Crucible mobs, rescanned every SCAN_MS.
    std::vector<ObjectGuid> const& IdleMobs(PlayerbotAI* ai, RingState& state)
    {
        Player* bot = ai->GetBot();
        uint32 const now = WorldTimer::getMSTime();
        if (state.lastScan && WorldTimer::getMSTimeDiff(state.lastScan, now) < R::SCAN_MS)
            return state.idle;
        state.lastScan = now;
        state.idle.clear();
        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, R::SCAN_RANGE);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, R::SCAN_RANGE);
        for (Unit* unit : nearby)
        {
            if (!unit || !unit->IsInWorld() || !unit->IsCreature() || !unit->IsAlive() ||
                unit->GetMap() != bot->GetMap() || !R::IsCrucibleMob(unit->GetEntry()))
                continue;
            if (unit->IsInCombat() || unit->HasCharmer() || !bot->CanAttack(unit))
                continue;
            if (!R::InRoom(unit->GetPositionX(), unit->GetPositionY(), unit->GetPositionZ()))
                continue;
            state.idle.push_back(unit->GetObjectGuid());
        }
        SetState(ai, state);
        return state.idle;
    }

    struct Mob { float x, y, z, aggro; bool trash; };

    // Live positions and aggro radii (against this bot) of the idle mobs still idle.
    std::vector<Mob> ResolveMobs(Player* bot, std::vector<ObjectGuid> const& guids)
    {
        std::vector<Mob> mobs;
        for (ObjectGuid const& guid : guids)
        {
            Creature* c = bot->GetMap()->GetCreature(guid);
            if (!c || !c->IsInWorld() || !c->IsAlive() || c->IsInCombat())
                continue;
            mobs.push_back({ c->GetPositionX(), c->GetPositionY(), c->GetPositionZ(), c->GetAttackDistance(bot),
                R::IsCrucibleTrash(c->GetEntry()) });
        }
        return mobs;
    }

    float ClearanceAt(std::vector<Mob> const& mobs, float x, float y, float z)
    {
        float worst = 1000.0f;
        for (Mob const& m : mobs)
        {
            float const dx = m.x - x, dy = m.y - y, dz = m.z - z;
            worst = std::min(worst, R::AggroClearance(std::sqrt(dx * dx + dy * dy + dz * dz), m.aggro));
        }
        return worst;
    }

    // Ring floor height per BIN_DEG and RING_RADII entry (NaN = no ring floor there).
    // The room geometry is static, so the first bot in any instance builds it once.
    struct RingTable { std::array<std::array<float, R::RING_RADIUS_COUNT>, R::BIN_COUNT> z; };
    RingTable const& Table(Player* bot)
    {
        static RingTable table;
        static std::once_flag once;
        std::call_once(once, [bot]()
        {
            for (unsigned b = 0; b < R::BIN_COUNT; ++b)
                for (unsigned i = 0; i < R::RING_RADIUS_COUNT; ++i)
                {
                    float const a = R::BinAngle(b), r = R::RING_RADII[i];
                    float const z = bot->GetMap()->GetHeight(R::PointX(a, r), R::PointY(a, r), R::RING_FLOOR_Z + 4.0f);
                    table.z[b][i] = (std::isfinite(z) && z > INVALID_HEIGHT && R::RingFloor(z)) ? z : NAN;
                }
            // No height at all in a bin (terrain not answered): 88.5 and 91 yd are ring floor at
            // every angle (probe), so a failed query never blocks the ring for good.
            for (unsigned b = 0; b < R::BIN_COUNT; ++b)
            {
                bool any = false;
                for (unsigned i = 0; i < R::RING_RADIUS_COUNT; ++i) any = any || !std::isnan(table.z[b][i]);
                if (!any) { table.z[b][0] = R::RING_FLOOR_Z; table.z[b][1] = R::RING_FLOOR_Z; }
            }
        });
        return table;
    }

    // Best clearance on the ring floor at this angle over every radius with a floor.
    float RingClearance(RingTable const& table, std::vector<Mob> const& mobs, float angle)
    {
        unsigned const b = R::Bin(angle);
        float const a = R::BinAngle(b);
        float best = -1000.0f;
        for (unsigned i = 0; i < R::RING_RADIUS_COUNT; ++i)
            if (!std::isnan(table.z[b][i]))
                best = std::max(best, ClearanceAt(mobs, R::PointX(a, R::RING_RADII[i]), R::PointY(a, R::RING_RADII[i]), table.z[b][i]));
        return best;
    }

    bool ArcSafe(RingTable const& table, std::vector<Mob> const& mobs, float from, float to, int dir)
    {
        float const arc = R::ArcDeg(from, to, dir);
        for (float a = R::SAMPLE_DEG; a < arc + R::SAMPLE_DEG; a += R::SAMPLE_DEG)
        {
            float const step = std::min(a, arc);
            if (RingClearance(table, mobs, R::WrapDeg(from + float(dir) * step)) < 0.0f)
                return false;
        }
        return true;
    }

    // Unsafe goal (an idle pack next to the master's angle): the nearest safe angle to it.
    bool SafeGoal(RingTable const& table, std::vector<Mob> const& mobs, float goal, float& out)
    {
        if (RingClearance(table, mobs, goal) >= 0.0f) { out = goal; return true; }
        for (float d = R::SAMPLE_DEG; d <= 180.0f; d += R::SAMPLE_DEG)
            for (int s : { +1, -1 })
            {
                float const a = R::WrapDeg(goal + float(s) * d);
                if (RingClearance(table, mobs, a) >= 0.0f) { out = a; return true; }
            }
        return false;
    }

    unsigned GroupSlot(Player* bot)
    {
        unsigned slot = 0;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                if (ref->getSource() == bot) return slot;
                ++slot;
            }
        return slot;
    }

    bool LegValid(Player* bot, float x, float y, float z, float maxPath, float& travel)
    {
        PathFinder finder(bot);
        finder.setPathLengthLimit(maxPath + 8.0f);
        if (!finder.calculate(x, y, z) || !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
            return false;
        auto const& points = finder.getPath();
        if (points.size() < 2 || std::hypot(points.back().x - x, points.back().y - y) > 1.0f) return false;
        travel = 0.0f;
        for (size_t p = 1; p < points.size(); ++p)
            travel += (points[p] - points[p - 1]).length();
        return travel <= maxPath;
    }

    struct Context
    {
        Player* bot = nullptr;
        Player* master = nullptr;
        std::vector<Mob> mobs;
        float botR = 0.0f, botA = 0.0f, masterR = 0.0f, masterA = 0.0f, goal = 0.0f, clearHere = 1000.0f;
    };

    // Everything the rule needs; false = the rule does not own this bot now.
    bool Evaluate(PlayerbotAI* ai, Context& ctx)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || bot->GetMapId() != R::MAP_THE_EYE || !bot->IsAlive() || !bot->IsInWorld() ||
            bot->IsInCombat() || bot->IsTaxiFlying() || !bot->GetGroup())
            return false;
        float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
        if (!R::InRoom(bx, by, bz))
            return false;
        // "stay" / "guard" and other orders that replace follow are respected.
        if (!ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT))
            return false;
        Player* master = ai->GetGroupMaster();
        if (!master || master == bot || !master->IsInWorld() || master->GetMapId() != bot->GetMapId())
            return false;
        float const mx = master->GetPositionX(), my = master->GetPositionY(), mz = master->GetPositionZ();
        // A master far beyond the room (summon / long run): normal follow handles it.
        if (!R::InRoom(mx, my, mz) && bot->GetDistance(master) > R::MASTER_GONE_DISTANCE)
            return false;

        RingState state = GetState(ai);
        std::vector<ObjectGuid> const idle = IdleMobs(ai, state);
        if (idle.empty())
            return false;
        ctx.mobs = ResolveMobs(bot, idle);
        // Before 2026-11-27 (second pass) any idle Crucible mob kept the rule on, so with only
        // Void Reaver left bots held on the ring instead of following the raid down to him.
        // if (ctx.mobs.empty())
        //     return false;
        unsigned const idleTrash = unsigned(std::count_if(ctx.mobs.begin(), ctx.mobs.end(), [](Mob const& m) { return m.trash; }));
        if (!R::RuleActive(idleTrash))
            return false;

        ctx.bot = bot;
        ctx.master = master;
        ctx.botR = R::Radius(bx, by);
        ctx.botA = R::AngleDeg(bx, by);
        ctx.masterR = R::Radius(mx, my);
        ctx.masterA = R::AngleDeg(mx, my);
        ctx.goal = R::GoalAngle(ctx.botA, ctx.masterA, ctx.masterR, GroupSlot(bot));
        ctx.clearHere = ClearanceAt(ctx.mobs, bx, by, bz);
        if (R::Released(ctx.botR, ctx.masterR, ctx.botA, ctx.masterA) && ctx.clearHere >= 0.0f)
            return false;
        return true;
    }

    bool LegRunning(PlayerbotAI* ai)
    {
        RingState const state = GetState(ai);
        return state.legUntil && WorldTimer::getMSTime() < state.legUntil && sServerFacade.isMoving(ai->GetBot());
    }
}

bool CrucibleRing::Holding(PlayerbotAI* ai)
{
    Context ctx;
    return Evaluate(ai, ctx);
}

bool CrucibleRing::NeedsLeg(PlayerbotAI* ai)
{
    Context ctx;
    if (!Evaluate(ai, ctx) || LegRunning(ai))
        return false;
    RingState const state = GetState(ai);
    if (state.noLegUntil && WorldTimer::getMSTime() < state.noLegUntil)
        return false;
    float goal = ctx.goal;
    SafeGoal(Table(ctx.bot), ctx.mobs, ctx.goal, goal);
    if (!R::NeedsLeg(ctx.botR, ctx.botA, goal, ctx.clearHere))
        return false;
    // Buffs / summons finish first unless the bot stands inside an aggro radius.
    return ctx.clearHere < 0.0f || !ctx.bot->IsNonMeleeSpellCasted(false);
}

bool CrucibleRing::Move(PlayerbotAI* ai)
{
    Context ctx;
    if (!Evaluate(ai, ctx))
        return false;
    Player* bot = ctx.bot;
    uint32 const now = WorldTimer::getMSTime();
    RingState state = GetState(ai);

    RingTable const& table = Table(bot);
    float goal = ctx.goal;
    bool const goalFound = SafeGoal(table, ctx.mobs, ctx.goal, goal);
    bool const offRing = R::OffRing(ctx.botR);

    // Candidate angles for this leg.
    std::vector<float> angles;
    int dir = 0;
    if (offRing)
    {
        // Straight out first; neighbours (towards the goal first) if that spot is unsafe.
        int const towards = R::ArcDeg(ctx.botA, goal, +1) <= R::ArcDeg(ctx.botA, goal, -1) ? +1 : -1;
        angles.push_back(ctx.botA);
        for (float d = 8.0f; d <= 32.0f; d += 8.0f)
        {
            angles.push_back(R::WrapDeg(ctx.botA + float(towards) * d));
            angles.push_back(R::WrapDeg(ctx.botA - float(towards) * d));
        }
    }
    else
    {
        bool const ccwSafe = goalFound && ArcSafe(table, ctx.mobs, ctx.botA, goal, +1);
        bool const cwSafe = goalFound && ArcSafe(table, ctx.mobs, ctx.botA, goal, -1);
        dir = R::ChooseDirection(ctx.botA, goal, ccwSafe, cwSafe);
        if (dir == 0)
        {
            // Both ways pass an idle pack: hold, but never stand inside an aggro radius.
            if (ctx.clearHere >= 0.0f)
            {
                state.noLegUntil = now + R::NO_LEG_BACKOFF_MS;
                SetState(ai, state);
                GroupBotTrace::LogReason(ai, "crucible_ring|move", "arc_blocked", ctx.master,
                    "bot_angle=" + std::to_string(ctx.botA) + ";goal=" + std::to_string(goal) +
                    ";mobs=" + std::to_string(ctx.mobs.size()));
                return false;
            }
            angles.push_back(ctx.botA);
        }
        else
        {
            float const next = R::NextAngle(ctx.botA, goal, dir);
            angles.push_back(next);
            // Shorter steps if the full step has no valid spot (pillar / alcove).
            for (float back = R::SAMPLE_DEG; back < R::STEP_DEG; back += R::SAMPLE_DEG)
                angles.push_back(R::WrapDeg(next - float(dir) * back));
        }
    }

    struct Spot { float x, y, z, clearance, score; };
    std::vector<Spot> spots;
    bool anySafe = false;
    for (size_t angleIndex = 0; angleIndex < angles.size(); ++angleIndex)
        for (float r : R::RING_RADII)
        {
            float const angle = angles[angleIndex];
            float const px = R::PointX(angle, r), py = R::PointY(angle, r);
            float const pz = bot->GetMap()->GetHeight(px, py, R::RING_FLOOR_Z + 4.0f);
            if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || !R::RingFloor(pz))
                continue;
            float const clearance = ClearanceAt(ctx.mobs, px, py, pz);
            anySafe = anySafe || clearance >= 0.0f;
            // Earlier candidate angles (full step / straight out) are preferred: each later
            // angle costs as much as 1 yd off the ring centre line.
            spots.push_back({ px, py, pz, clearance, R::SpotScore(clearance, r) - float(angleIndex) });
        }
    if (anySafe)
        spots.erase(std::remove_if(spots.begin(), spots.end(), [](Spot const& s) { return s.clearance < 0.0f; }), spots.end());
    std::stable_sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });

    float const maxPath = offRing ? 140.0f : 30.0f;
    uint32 validated = 0;
    for (Spot const& spot : spots)
    {
        if (++validated > 10) break;   // paths are the expensive part
        if (!offRing && !bot->IsWithinLOS(spot.x, spot.y, spot.z + 1.0f, true)) continue;
        float travel = 0.0f;
        if (!LegValid(bot, spot.x, spot.y, spot.z, maxPath, travel)) continue;

        if (bot->IsSitState()) bot->SetStandState(UNIT_STAND_STATE_STAND);
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), spot.x, spot.y, spot.z, FORCED_MOVEMENT_RUN, true);
        state.legUntil = now + R::LegMs(travel);
        state.noLegUntil = 0;
        SetState(ai, state);
        GroupBotTrace::LogReason(ai, "crucible_ring|move", "moved", ctx.master,
            "bot_r=" + std::to_string(ctx.botR) + ";bot_angle=" + std::to_string(ctx.botA) +
            ";goal=" + std::to_string(goal) + ";master_r=" + std::to_string(ctx.masterR) +
            ";dir=" + std::to_string(dir) + ";off_ring=" + std::to_string(offRing ? 1 : 0) +
            ";spot_r=" + std::to_string(R::Radius(spot.x, spot.y)) +
            ";clearance=" + std::to_string(spot.clearance) + ";here=" + std::to_string(ctx.clearHere) +
            ";travel=" + std::to_string(travel) + ";mobs=" + std::to_string(ctx.mobs.size()));
        return true;
    }
    state.noLegUntil = now + R::NO_LEG_BACKOFF_MS;
    SetState(ai, state);
    GroupBotTrace::LogReason(ai, "crucible_ring|move", spots.empty() ? "no_ring_spot" : "no_valid_leg", ctx.master,
        "bot_r=" + std::to_string(ctx.botR) + ";bot_angle=" + std::to_string(ctx.botA) +
        ";goal=" + std::to_string(goal) + ";candidates=" + std::to_string(spots.size()));
    return false;
}

bool CrucibleRingTrigger::IsActive() { return CrucibleRing::NeedsLeg(ai); }
bool CrucibleRingAction::isUseful() { return CrucibleRing::NeedsLeg(ai); }
bool CrucibleRingAction::isPossible() { return ai->CanMove(); }
bool CrucibleRingAction::Execute(Event&)
{
    bool const moved = CrucibleRing::Move(ai);
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    return moved;
}

float CrucibleRingMultiplier::GetValue(Action* action)
{
    if (!action) return 1.0f;
    std::string const& name = action->getName();
    // Follow and loot runs path straight across the room; everything else is untouched.
    if (name != "follow" && name != "move to loot" && name != "loot")
        return 1.0f;
    if (ai->GetBot()->GetMapId() != R::MAP_THE_EYE)
        return 1.0f;
    return CrucibleRing::Holding(ai) ? 0.0f : 1.0f;
}
