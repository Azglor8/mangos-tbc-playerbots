#include "playerbot/playerbot.h"
#include "ShatteredHallsDungeonActions.h"
#include "playerbot/strategy/generic/ShatteredHallsDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSplineInit.h"
#include "Maps/GridMap.h"
#include <limits>

using namespace ai;
using namespace ai::ShatteredHalls;

namespace
{
    float ArenaViolation(float x, float y)
    {
        return std::max(0.0f, KARGATH_MIN_X - x) + std::max(0.0f, x - KARGATH_MAX_X) +
            std::max(0.0f, std::abs(y - KARGATH_HOME_Y) - 22.0f);
    }

    bool KargathPath(PlayerbotAI* ai, float x, float y, Movement::PointsArray& points)
    {
        Player* bot = ai->GetBot();
        if (!IsKargathArenaPoint(x, y)) return false;
        float z = bot->GetMap()->GetHeight(x, y, KARGATH_HOME_Z + 4.0f);
        if (!std::isfinite(z) || z <= INVALID_HEIGHT || std::abs(z - KARGATH_HOME_Z) > 4.0f) return false;
        PathFinder finder(bot);
        finder.setPathLengthLimit(120.0f);
        if (!finder.calculate(x, y, z) || !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
            return false;
        points = finder.getPath();
        if (points.size() < 2 || std::abs(points.back().x - x) > 1.0f || std::abs(points.back().y - y) > 1.0f) return false;
        bool indoor = !bot->GetTerrain()->IsOutdoors(KARGATH_HOME_X, KARGATH_HOME_Y, KARGATH_HOME_Z);
        float violation = ArenaViolation(bot->GetPositionX(), bot->GetPositionY());
        // Sample every segment, including recovery paths whose start is outside.
        // Recovery may retain existing exposure, but may never move farther out.
        for (size_t i = 1; i < points.size(); ++i)
        {
            auto const& a = points[i - 1]; auto const& b = points[i];
            uint32 samples = std::max(1u, uint32(std::ceil((b - a).length())));
            for (uint32 j = 1; j <= samples; ++j)
            {
                auto p = a + (b - a) * (float(j) / samples);
                float nextViolation = ArenaViolation(p.x, p.y);
                if (nextViolation > violation + 0.05f) return false;
                violation = std::min(violation, nextViolation);
                float floor = bot->GetMap()->GetHeight(p.x, p.y, p.z + 2.0f);
                if (!std::isfinite(floor) || floor <= INVALID_HEIGHT || std::abs(p.z - floor) > 1.5f ||
                    (indoor && bot->GetTerrain()->IsOutdoors(p.x, p.y, p.z))) return false;
            }
        }
        return true;
    }

    bool LaunchKargathPath(PlayerbotAI* ai, Movement::PointsArray const& points, char const* reason)
    {
        Player* bot = ai->GetBot();
        if (!ai->CanMove()) return false;
        // Clear a persistent generic chase before launching the exact validated
        // path. Do not ask MoveTo to generate a different unexamined route.
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        Movement::MoveSplineInit init(*bot);
        init.MovebyPath(points);
        init.SetWalk(false);
        bool moved = init.Launch() > 0;
        std::ostringstream trace;
        trace << "reason=" << reason << ";result=" << (moved ? "move" : "failed")
            << ";x=" << points.back().x << ";y=" << points.back().y << ";z=" << points.back().z;
        GroupBotTrace::LogCcGate(ai, "kargath_arena", trace.str());
        return moved;
    }
}

bool ShatteredHallsRadialEscapeAction::EscapeFrom(Unit* origin, float safeDistance,
    float currentDistance, char const* mechanic)
{
    if (!origin)
        return false;

    float dx = bot->GetPositionX() - origin->GetPositionX();
    float dy = bot->GetPositionY() - origin->GetPositionY();
    float length = sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        // Deterministic fallback avoids failing when the bot and the danger
        // origin are effectively at the same position (fissure spawned on top
        // of the bot).
        dx = cos(bot->GetOrientation());
        dy = sin(bot->GetOrientation());
        length = 1.0f;
    }

    float const x = origin->GetPositionX() + dx / length * safeDistance;
    float const y = origin->GetPositionY() + dy / length * safeDistance;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);

    // Emergency movement must not leave a cast running in the danger zone.
    ai->InterruptSpell();
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    sLog.outString("[ShatteredHallsAI] bot=%s mechanic=%s distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), mechanic, currentDistance, x, y, z, moved ? 1u : 0u);
    return moved;
}

bool NethekurseEscapeShadowFissureAction::Execute(Event&)
{
    // Re-validate at action time: the trigger may be stale or the bot may
    // already have been pushed out of the fissure.
    Creature* fissure = FindNearestShadowFissure(ai);
    if (!fissure)
        return false;

    float const distance = bot->GetDistance(fissure);
    if (distance >= FISSURE_DANGER_DISTANCE)
        return false;

    return EscapeFrom(fissure, FISSURE_SAFE_DISTANCE, distance, "shadow_fissure");
}

bool NethekurseEscapeDarkSpinAction::Execute(Event&)
{
    Unit* nethekurse = FindBoss(ai, NPC_GRAND_WARLOCK_NETHEKURSE);
    if (!IsCastingDarkSpin(nethekurse))
        return false;

    float const distance = bot->GetDistance(nethekurse);
    if (distance >= DARK_SPIN_DANGER_DISTANCE)
        return false;

    return EscapeFrom(nethekurse, DARK_SPIN_SAFE_DISTANCE, distance, "dark_spin");
}

bool OmroggEscapeBurningMaulAction::Execute(Event&)
{
    if (PlayerbotAI::IsTank(bot))
        return false;

    Unit* omrogg = FindBoss(ai, NPC_WARBRINGER_OMROGG);
    if (!IsBurningMaulActive(omrogg))
        return false;

    float const distance = bot->GetDistance(omrogg);
    if (distance >= BURNING_MAUL_DANGER_DISTANCE)
        return false;

    return EscapeFrom(omrogg, BURNING_MAUL_SAFE_DISTANCE, distance, "burning_maul");
}

bool KargathEscapeBladeDanceAction::Execute(Event&)
{
    Unit* kargath = FindBoss(ai, NPC_WARCHIEF_KARGATH_BLADEFIST);
    if (!IsBladeDancing(kargath))
        return false;

    float const distance = bot->GetDistance(kargath);
    if (distance >= BLADE_DANCE_DANGER_DISTANCE)
        return false;

    if (!ai->CanMove()) return false;
    Movement::PointsArray best;
    float bestLength = std::numeric_limits<float>::max();
    for (uint32 i = 0; i < 16; ++i)
    {
        float angle = float(i) * M_PI_F / 8.0f;
        float x = kargath->GetPositionX() + std::cos(angle) * 20.0f;
        float y = kargath->GetPositionY() + std::sin(angle) * 20.0f;
        Movement::PointsArray path;
        if (!KargathPath(ai, x, y, path)) continue;
        float length = 0.0f;
        for (size_t j = 1; j < path.size(); ++j) length += (path[j] - path[j - 1]).length();
        // Penalise escape destinations near another group member; preserve
        // the validated path and choose a less crowded direction when possible.
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (member && member != bot && member->IsAlive() && member->GetMap() == bot->GetMap())
                    length += std::max(0.0f, 15.0f - member->GetDistance(x, y, KARGATH_HOME_Z)) * 4.0f;
            }
        if (length < bestLength) { bestLength = length; best = path; }
    }
    if (best.empty())
    {
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        GroupBotTrace::LogCcGate(ai, "kargath_arena", "reason=blade_dance;result=no_legal_path");
        return false;
    }
    ai->InterruptSpell();
    SetDuration(sPlayerbotAIConfig.reactDelay);
    return LaunchKargathPath(ai, best, "blade_dance");
}

bool KargathPositionAction::ShouldReactionInterruptCast() const
{
    return !IsKargathArenaPoint(bot->GetPositionX(), bot->GetPositionY());
}

bool KargathPositionAction::isUseful()
{
    if (!KargathNeedsPosition(ai)) return false;
    // Ordinary formation work should not repeatedly cancel a healer's cast.
    return !bot->IsNonMeleeSpellCasted(true) || ShouldReactionInterruptCast();
}

bool KargathPositionAction::Execute(Event&)
{
    if (!isUseful() || !ai->CanMove()) return false;
    float x, y;
    if (!KargathPosition(ai, x, y)) return false;
    Movement::PointsArray path;
    bool const support = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
    if (support && x < KARGATH_HOME_X - 10.0f && !IsBladeDancing(FindActiveKargath(ai)))
    {
        // The supplied points describe a side of the room, not compulsory
        // anchors. Search nearby floor-valid points for range and separation.
        Movement::PointsArray best;
        float score = std::numeric_limits<float>::max();
        Unit* boss = FindActiveKargath(ai);
        // 2026-11-19: score range against the support's real anchor (healer ->
        // tank, ranged -> boss) instead of always the boss.
        float ax = boss ? boss->GetPositionX() : x, ay = boss ? boss->GetPositionY() : y;
        float limit = PlayerbotAI::IsHeal(bot) ? 35.0f : ai->GetRange("spell") - 2.0f;
        bool const anchored = KargathSupportAnchor(ai, ax, ay, limit);
        for (uint32 i = 0; i < 25; ++i)
        {
            float cx = x + float(int(i % 5) - 2) * 3.0f;
            float cy = y + float(int(i / 5) - 2) * 3.0f;
            Movement::PointsArray candidate;
            if (cx > KARGATH_HOME_X - 10.0f || !KargathPath(ai, cx, cy, candidate)) continue;
            float distance = std::hypot(cx - x, cy - y);
            // Before (2026-11-19):
            // if (boss)
            //     distance += std::max(0.0f, std::hypot(cx - boss->GetPositionX(), cy - boss->GetPositionY()) -
            //         (PlayerbotAI::IsHeal(bot) ? 35.0f : ai->GetRange("spell") - 2.0f)) * 5.0f;
            if (boss || anchored)
                distance += std::max(0.0f, std::hypot(cx - ax, cy - ay) - limit) * 5.0f;
            if (Group* group = bot->GetGroup())
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* member = ref->getSource();
                    if (member && member != bot && member->IsAlive() && member->GetMap() == bot->GetMap())
                        distance += std::max(0.0f, 12.0f - member->GetDistance(cx, cy, candidate.back().z)) * 3.0f;
                }
            if (distance < score) { score = distance; best = candidate; }
        }
        if (!best.empty()) path = best;
    }
    if (path.empty() && !KargathPath(ai, x, y, path))
    {
        // Fail closed: never leave an old chase running when geometry fails.
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        GroupBotTrace::LogCcGate(ai, "kargath_arena", "reason=formation;result=no_legal_path");
        return false;
    }
    if (ShouldReactionInterruptCast()) ai->InterruptSpell();
    SetDuration(sPlayerbotAIConfig.reactDelay);
    return LaunchKargathPath(ai, path, "formation");
}

bool KargathFocusAction::isUseful()
{
    Unit* target = SelectKargathTarget(ai);
    if (!KargathBossThreatSafe(ai, target))
    {
        KargathStopBossDamage(ai);
        return false;
    }
    if (target && PlayerbotAI::IsTank(bot) && target != FindActiveKargath(ai) && target->GetVictim() != bot &&
        ai->CanCastSpell(bot->getClass() == CLASS_DRUID ? "growl" : "taunt", target, 0)) return true;
    return target && (AI_VALUE(Unit*, "current target") != target || bot->GetVictim() != target);
}

bool KargathFocusAction::Execute(Event& event)
{
    Unit* target = SelectKargathTarget(ai);
    if (!target || !isUseful()) return false;
    if (PlayerbotAI::IsTank(bot) && target != FindActiveKargath(ai) && target->GetVictim() != bot)
    {
        std::string const taunt = bot->getClass() == CLASS_DRUID ? "growl" : "taunt";
        if (ai->CanCastSpell(taunt, target, 0)) ai->CastSpell(taunt, target);
    }
    bool attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    std::ostringstream trace;
    trace << "result=" << (attacked ? "focus" : "failed") << ";entry=" << target->GetEntry()
        << ";guid=" << target->GetObjectGuid().GetCounter()
        << ";x=" << target->GetPositionX() << ";y=" << target->GetPositionY();
    GroupBotTrace::LogCcGate(ai, "kargath_target", trace.str());
    return attacked;
}

Unit* KargathReachCcAction::GetTarget()
{
    if (!FindActiveKargath(ai) || Qualified::getMultiQualifierStr(qualifier, 1, "::") != "cc target") return nullptr;
    std::string spell = Qualified::getMultiQualifierStr(qualifier, 0, "::");
    Unit* assigned = AI_VALUE(Unit*, "rti cc target");
    Unit* qualified = AI_VALUE2(Unit*, "cc target", spell);
    return assigned && assigned == qualified && assigned->IsAlive() && assigned->GetMap() == bot->GetMap() ? assigned : nullptr;
}

bool KargathReachCcAction::isUseful()
{
    Unit* target = GetTarget();
    float range = 0.0f;
    if (!target || !ai->GetSpellRange(Qualified::getMultiQualifierStr(qualifier, 0, "::"), &range)) return false;
    return bot->GetDistance(target, true, DIST_CALC_COMBAT_REACH) >= range - 1.0f || !bot->IsWithinLOSInMap(target);
}

bool KargathReachCcAction::Execute(Event&)
{
    Unit* target = GetTarget();
    float range = 0.0f;
    if (!target || !ai->CanMove() || !isUseful() ||
        !ai->GetSpellRange(Qualified::getMultiQualifierStr(qualifier, 0, "::"), &range) || range <= 2.0f) return false;
    Movement::PointsArray best;
    float score = std::numeric_limits<float>::max();
    Unit* boss = FindActiveKargath(ai);
    for (uint32 i = 0; i < 32; ++i)
    {
        float angle = float(i) * M_PI_F / 16.0f;
        float x = target->GetPositionX() + std::cos(angle) * (range - 2.0f);
        float y = target->GetPositionY() + std::sin(angle) * (range - 2.0f);
        Movement::PointsArray candidate;
        if (!KargathPath(ai, x, y, candidate)) continue;
        if (PlayerbotAI::IsTank(bot) && !IsKargathPickupPoint(x, y)) continue;
        auto const& end = candidate.back();
        if (!bot->GetMap()->IsInLineOfSight(end.x, end.y, end.z + 2.0f,
            target->GetPositionX(), target->GetPositionY(), target->GetPositionZ() + 2.0f, false)) continue;
        if (IsBladeDancing(boss))
        {
            bool danger = false;
            for (auto const& point : candidate)
                if (std::hypot(point.x - boss->GetPositionX(), point.y - boss->GetPositionY()) < BLADE_DANCE_DANGER_DISTANCE) danger = true;
            if (danger) continue;
        }
        float length = 0.0f;
        for (size_t j = 1; j < candidate.size(); ++j) length += (candidate[j] - candidate[j - 1]).length();
        if (length < score) { score = length; best = candidate; }
    }
    if (best.empty())
    {
        GroupBotTrace::LogCcGate(ai, "kargath_cc_approach", "result=no_legal_path;guid=" + std::to_string(target->GetObjectGuid().GetCounter()));
        return false;
    }
    SetDuration(sPlayerbotAIConfig.reactDelay);
    return LaunchKargathPath(ai, best, "cc_range");
}

bool KargathPauseDpsAction::isUseful()
{
    Unit* boss = FindActiveKargath(ai);
    return boss && !PlayerbotAI::IsTank(bot) && !PlayerbotAI::IsHeal(bot) &&
        !KargathBossThreatSafe(ai, boss) && KargathHasBossDamage(ai);
}

bool KargathPauseDpsAction::Execute(Event&)
{
    if (!isUseful()) return false;
    KargathStopBossDamage(ai);
    GroupBotTrace::LogCcGate(ai, "kargath_threat", "result=pause;reason=boss_aggro_or_threat_cap");
    SetDuration(sPlayerbotAIConfig.reactDelay);
    return true;
}
