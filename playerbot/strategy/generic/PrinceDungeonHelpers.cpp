#include "playerbot/playerbot.h"
#include "PrinceDungeonHelpers.h"
#include "KarazhanDungeonHelpers.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/strategy/generic/OfftankStrategy.h"
#include "playerbot/GroupBotTrace.h"
#include "BossCombatStay.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSplineInit.h"
#include "Maps/GridMap.h"
#include "Spells/SpellMgr.h"
#include <iomanip>

using namespace ai;
using namespace ai::Karazhan;
namespace PP = ai::PrincePolicy;

namespace
{
    PP::Point Point(Unit const* u) { return {u->GetPositionX(), u->GetPositionY()}; }
    bool Present(Player* p, Player* bot, bool living = true)
    {
        return p && p->IsInWorld() && (!living || p->IsAlive()) && p->GetMap() == bot->GetMap() &&
            std::abs(p->GetPositionZ() - bot->GetPositionZ()) < 8 && p->GetDistance(bot) < 160;
    }
    std::vector<Player*> Members(PlayerbotAI* ai, bool living = true)
    {
        std::vector<Player*> result;
        Player* bot = ai->GetBot();
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Present(ref->getSource(), bot, living)) result.push_back(ref->getSource());
        std::sort(result.begin(), result.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return result;
    }
    bool Controlled(Unit* u)
    {
        return u->HasAuraType(SPELL_AURA_MOD_STUN) || u->HasAuraType(SPELL_AURA_MOD_FEAR) ||
            u->HasAuraType(SPELL_AURA_MOD_CONFUSE);
    }
    bool Casts(Unit* u, uint32 id)
    {
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* cast = u->GetCurrentSpell(type)) if (cast->m_spellInfo->Id == id) return true;
        return false;
    }
    bool Evacuate(Player* p, PrinceEncounter const& f)
    {
        // The actual victim holds Nova. An enfeebled tank still evacuates.
        return p->HasAura(SPELL_PRINCE_ENFEEBLE) || (f.nova && f.boss->GetVictim() != p);
    }
    PP::Scene Scene(Player* p, PrinceEncounter const& f)
    {
        PP::Scene s = f.scene; s.evacuate = Evacuate(p, f); return s;
    }
    bool HealerReach(PlayerbotAI* ai, PrinceEncounter const& f, PP::Point p)
    {
        if (!PlayerbotAI::IsHeal(ai->GetBot()) || !f.tank) return true;
        return PP::Length(p - Point(f.tank)) < 38 &&
            f.tank->IsWithinLOS(p.x, p.y, ai->GetBot()->GetPositionZ() + 1.5f);
    }
    bool TankLanesBlocked(PlayerbotAI* ai, PrinceEncounter const& f)
    {
        Player* bot = ai->GetBot();
        if (bot != f.tank || f.boss->GetVictim() != bot || f.nova ||
            bot->HasAura(SPELL_PRINCE_ENFEEBLE) || f.infernals.size() < 2) return false;
        auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
        auto plan = value->Get(); uint32 now = WorldTimer::getMSTime();
        if (plan.relocating) return true;
        if (plan.reason == "tank_open_melee_lanes" && WorldTimer::getMSTimeDiff(plan.launched, now) < 10000) return false;
        if (plan.lanesChecked && WorldTimer::getMSTimeDiff(plan.lanesChecked, now) < 2000) return plan.lanesBlocked;
        plan.lanesChecked = now; plan.lanesBlocked = false;
        for (Player* p : Members(ai))
            if (p->GetPlayerbotAI() && !PlayerbotAI::IsTank(p) && !PlayerbotAI::IsHeal(p) &&
                !p->GetPlayerbotAI()->IsRanged(p) && !p->HasAura(SPELL_PRINCE_ENFEEBLE) &&
                !PP::OpenMeleeLane(f.scene, Point(p), f.boss->GetOrientation(),
                    std::max(2.0f, f.boss->GetCombatReach() + p->GetCombatReach() - 1)))
            { plan.lanesBlocked = true; break; }
        value->Set(plan); return plan.lanesBlocked;
    }
    bool RearSlotOpen(PlayerbotAI* ai, PrinceEncounter const& f);
    float MeleeReach(PrinceEncounter const& f, Player* bot);
    // For about 2 s of Nova's knock-back a bot's spline must not be replaced.
    // Before:
    // bool Airborne(Player* bot) { return bot->GetPositionZ() > 277.2f; }
    // A height test read a tank standing on the wall base at z 277.7 as in the
    // air for the last 80 s of a pull, so it never moved and Prince stayed.
    bool Airborne(PlayerbotAI* ai) { return ai->IsJumping(); }
    bool BossWedged(PrinceEncounter const& f)
    {
        return PP::Wedged(f.scene.boss, f.boss->GetPositionZ());
    }
    // Where the ranged and healers stand: the throw should stay near them.
    PP::Point RaidCamp(PlayerbotAI* ai, PrinceEncounter const& f)
    {
        PP::Point sum{0, 0}; int count = 0;
        for (Player* p : Members(ai))
            if (p != f.tank && (PlayerbotAI::IsHeal(p) || (p->GetPlayerbotAI() && p->GetPlayerbotAI()->IsRanged(p))))
            { sum = sum + Point(p); ++count; }
        return count ? sum * (1.0f / count) : f.scene.boss;
    }
    // Before Nova the tank must stand on the side of Prince it should be
    // thrown towards. The aim is rechecked each second for new fire.
    bool ThrowMisaligned(PlayerbotAI* ai, PrinceEncounter const& f)
    {
        Player* bot = ai->GetBot();
        auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
        auto plan = value->Get(); uint32 now = WorldTimer::getMSTime();
        if (!f.nova || bot->HasAura(SPELL_PRINCE_ENFEEBLE))
        {
            if (plan.throwAimed) { plan.throwAimed = false; value->Set(plan); }
            return false;
        }
        if (plan.throwHold && WorldTimer::getMSTimeDiff(plan.throwHold, now) < 1500) return false;
        PP::Point here = Point(bot);
        float standing = std::atan2(here.y - f.scene.boss.y, here.x - f.scene.boss.x);
        if (!plan.throwAimed || WorldTimer::getMSTimeDiff(plan.throwChecked, now) >= 1000)
        {
            auto aim = PP::BestThrow(f.scene, MeleeReach(f, bot), RaidCamp(ai, f), plan.throwAimed ? plan.throwAngle : standing);
            plan.throwAimed = true; plan.throwAngle = aim.angle; plan.throwChecked = now; value->Set(plan);
            GroupBotTrace::LogCcGate(ai, "prince_throw", "angle=" + std::to_string(aim.angle) + ";cost=" + std::to_string(aim.cost));
        }
        return std::abs(std::remainder(standing - plan.throwAngle, 2 * PP::PI)) > PP::THROW_TOLERANCE;
    }
    char const* PositionReason(PlayerbotAI* ai, PrinceEncounter const& f)
    {
        Player* bot = ai->GetBot();
        if (!bot->IsAlive()) return "dead";
        if (Controlled(bot)) return "controlled";
        if (Airborne(ai)) return "knocked_back";
        auto plan = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement")->Get();
        if (bot == f.tank && plan.relocating) return "tank_open_melee_lanes";
        PP::Point here = Point(bot);
        if (PP::FireRisk(f.scene, here) > 0.03f) return "infernal_fire";
        if (Evacuate(bot, f) && PP::Length(here - f.scene.boss) < PP::NOVA_SAFE) return "enfeeble_or_nova";
        // Before:
        // if (!bot->IsWithinLOSInMap(f.boss)) return "boss_los";
        // Prince inside the wall has no sight from anywhere, so every bot asked
        // to move forever. Only the tank can fix that; the others hold.
        bool tankHolds = bot == f.tank && f.boss->GetVictim() == bot;
        bool sight = bot->IsWithinLOSInMap(f.boss), wedged = BossWedged(f);
        // A tank at the wall has also lost its healers, so this comes first.
        if (tankHolds && (wedged || (!sight && PP::Length(here - f.scene.boss) < 8))) return "boss_wedged";
        if (!HealerReach(ai, f, here)) return "tank_healing_reach";
        if (!sight && !wedged) return "boss_los";
        if (tankHolds && ThrowMisaligned(ai, f)) return "nova_throw_aim";
        if (bot == f.tank && f.boss->GetVictim() == bot)
            return TankLanesBlocked(ai, f) ? "tank_open_melee_lanes" :
                f.boss->CanReachWithMeleeAttack(bot) ? nullptr : "tank_melee_reach";
        bool ranged = PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot) || Evacuate(bot, f);
        float distance = PP::Length(here - f.scene.boss);
        // Before:
        // if (ranged) return distance >= PP::NOVA_SAFE && distance <= 36 ? nullptr : "ranged_safe_band";
        if (ranged)
        {
            if (distance < PP::NOVA_SAFE || distance > 36) return "ranged_safe_band";
            // Leave an unused landing spot unless no clear band spot was reachable.
            return !Evacuate(bot, f) && PP::LandingClearance(f.scene, here) < PP::LANDING_WARN &&
                WorldTimer::getMSTimeDiff(plan.landingHold, WorldTimer::getMSTime()) >= 3000 ? "landing_spot" : nullptr;
        }
        if (!bot->CanReachWithMeleeAttack(f.boss)) return "melee_reach";
        // Before:
        // // Phase two parry haste makes attacking from the front costly.
        // return f.boss->isInFront(bot, 100.0f, PP::PI) ? "melee_behind" : nullptr;
        // Parry haste makes the front costly: the rear is preferred, but a
        // flank is a valid slot while no reachable rear slot is open. Never
        // the tank's front cone.
        float arc = PP::MeleeArcCost(PP::OffFacing(f.scene.boss, f.boss->GetOrientation(), here));
        if (arc < 0) return "melee_behind";
        return arc > 0 && RearSlotOpen(ai, f) ? "melee_behind" : nullptr;
    }
    bool Danger(PlayerbotAI* ai, PrinceEncounter const& f)
    {
        PP::Point here = Point(ai->GetBot());
        return PP::FireRisk(f.scene, here) > 0.03f ||
            (Evacuate(ai->GetBot(), f) && PP::Length(here - f.scene.boss) < PP::NOVA_SAFE);
    }
    bool Floor(Player* bot, PP::Point p, float& z)
    {
        // Before:
        // if (!PP::InArena(p)) return false;
        // Escape goals reach the 100-yard terrace (15 Oct 2026); with the 85-yard
        // envelope here every goal beyond it failed and burning bots fell back
        // to native movement. The height test bounds the real edge.
        if (!PP::InTerrace(p)) return false;
        z = bot->GetMap()->GetHeight(p.x, p.y, bot->GetPositionZ() + 4);
        // The terrace is outdoors: do not apply an indoor WMO requirement.
        return std::isfinite(z) && z > INVALID_HEIGHT && std::abs(z - 275.686f) < 4;
    }
    bool TankHealingAt(PlayerbotAI* ai, PP::Point p, float z)
    {
        for (Player* member : Members(ai))
            if (PlayerbotAI::IsHeal(member) && !Controlled(member) &&
                PP::Length(p - Point(member)) < 38 && member->IsWithinLOS(p.x, p.y, z + 1.5f)) return true;
        return false;
    }
    bool RelocateTank(PlayerbotAI* ai, PrinceEncounter const& f)
    {
        Player* bot = ai->GetBot();
        auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
        auto plan = value->Get(); uint32 now = WorldTimer::getMSTime();
        float exposureBudget = bot->HasAura(SPELL_PRINCE_AMPLIFY) ? 17.5f : 35.0f;
        if (bot != f.tank || f.boss->GetVictim() != bot || bot->HasAura(SPELL_PRINCE_ENFEEBLE))
        {
            if (plan.relocating)
            {
                plan.relocating = plan.valid = false; value->Set(plan);
                bot->GetMotionMaster()->Clear(); bot->StopMoving();
            }
            return false;
        }
        float reach = std::max(2.0f, f.boss->GetCombatReach() + bot->GetCombatReach() - 1);
        if (plan.relocating)
        {
            PP::Point direction = plan.path.size() > 1 ? PP::Normal(plan.path.back() - plan.path[plan.path.size() - 2]) : PP::Point{1, 0};
            float z;
            if (PP::RelocationArea(f.scene, plan.goal, direction, reach) && Floor(bot, plan.goal, z) &&
                TankHealingAt(ai, Point(bot), bot->GetPositionZ()) && bot->GetHealthPercent() >= 30 &&
                PP::FireExposure(f.scene, PP::RemainingRoute(plan.path, Point(bot))) <= exposureBudget &&
                WorldTimer::getMSTimeDiff(plan.launched, now) < 12000 && bot->IsMoving()) return true;
            // Reaching the committed endpoint completes the crossing. New fire
            // at that endpoint cancels it so ordinary escape can take over.
            plan.relocating = false; plan.valid = false; value->Set(plan);
            if (bot->IsMoving()) { bot->GetMotionMaster()->Clear(); bot->StopMoving(); }
            return false;
        }
        if (f.nova || f.infernals.size() < 2 || bot->GetHealthPercent() < 65 ||
            (!TankLanesBlocked(ai, f) && PP::FireRisk(f.scene, Point(bot)) <= .03f)) return false;
        plan = value->Get();
        if (plan.attempted && WorldTimer::getMSTimeDiff(plan.attempted, now) < 2000) return false;
        plan.attempted = now; value->Set(plan);
        struct Candidate { PP::Point goal, boss, direction; float score; };
        std::vector<Candidate> candidates;
        for (float distance : {16.0f, 24.0f, 32.0f, 40.0f, 48.0f, 56.0f})
            for (int i = 0; i < 24; ++i)
            {
                float angle = i * PP::PI / 12; PP::Point direction{std::cos(angle), std::sin(angle)};
                PP::Point goal = Point(bot) + direction * distance, boss = goal - direction * reach; float z, bossZ;
                // Prince follows the tank: never lead him to the rim wall.
                if (!PP::OnFloor(goal) || PP::WallClearance(boss) < 6 ||
                    !PP::RelocationArea(f.scene, goal, direction, reach) || !Floor(bot, goal, z) ||
                    !Floor(bot, boss, bossZ) || !TankHealingAt(ai, goal, z)) continue;
                candidates.push_back({goal, boss, direction, distance + PP::FireExposure(f.scene, {Point(bot), goal}) * 3});
            }
        std::sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b) { return a.score < b.score; });
        // Verify complete MMap paths before committing. Ordinary players never
        // receive this exception, and no partial fire-crossing is launched.
        for (size_t index = 0; index < std::min(size_t(12), candidates.size()); ++index)
        {
            auto const& candidate = candidates[index]; float z; Floor(bot, candidate.goal, z);
            PathFinder finder(bot); finder.setPathLengthLimit(80);
            if (!finder.calculate(candidate.goal.x, candidate.goal.y, z) || !(finder.getPathType() & PATHFIND_NORMAL) ||
                (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT))) continue;
            auto points = finder.getPath();
            if (points.size() < 2 || PP::Length(PP::Point{points.back().x, points.back().y} - candidate.goal) > 1) continue;
            PP::Point finalDirection = PP::Normal(PP::Point{points.back().x - points[points.size() - 2].x, points.back().y - points[points.size() - 2].y});
            if (!PP::RelocationArea(f.scene, candidate.goal, finalDirection, reach)) continue;
            PP::Scene landing = f.scene; landing.boss = candidate.goal - finalDirection * reach;
            bool meleeAccess = false;
            for (Player* p : Members(ai))
                if (p->GetPlayerbotAI() && !PlayerbotAI::IsTank(p) && !PlayerbotAI::IsHeal(p) &&
                    !p->GetPlayerbotAI()->IsRanged(p) && !p->HasAura(SPELL_PRINCE_ENFEEBLE) &&
                    PP::OpenMeleeLane(landing, Point(p), std::atan2(finalDirection.y, finalDirection.x), reach)) meleeAccess = true;
            if (!meleeAccess) continue;
            bool safe = true; float distance = 0; std::vector<PP::Point> path{{Point(bot)}};
            for (size_t i = 1; safe && i < points.size(); ++i)
            {
                auto a = points[i - 1], b = points[i]; distance += (b - a).length();
                int samples = std::max(1, int(std::ceil((b - a).length() * 2)));
                for (int j = 1; j <= samples; ++j)
                {
                    auto p = a + (b - a) * (float(j) / samples); float ground;
                    PP::Point next{p.x, p.y};
                    if (!Floor(bot, next, ground) || std::abs(ground - p.z) > 1.5f || !TankHealingAt(ai, next, p.z))
                    { safe = false; break; }
                }
                path.push_back({b.x, b.y});
            }
            // At run speed, 35 yard-infernal units is about five seconds of
            // single-infernal exposure. Overlaps consume this budget faster.
            if (!safe || distance > 70 || PP::FireExposure(f.scene, path) > exposureBudget) continue;
            ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
            Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false);
            if (!init.Launch()) continue;
            plan.escaping = false;
            plan.valid = plan.relocating = true; plan.launched = now; plan.goal = candidate.goal;
            plan.path = path; plan.reason = "tank_open_melee_lanes"; value->Set(plan);
            GroupBotTrace::LogCcGate(ai, "prince_move", "reason=tank_open_melee_lanes;result=validated_move;x=" +
                std::to_string(plan.goal.x) + ";y=" + std::to_string(plan.goal.y) + ";fire_exposure=" + std::to_string(PP::FireExposure(f.scene, path)));
            return true;
        }
        GroupBotTrace::LogCcGate(ai, "prince_move", "reason=no_open_melee_relocation;result=hold");
        return false;
    }
    bool Destination(PlayerbotAI* ai, PrinceEncounter const& f, PP::Point& goal)
    {
        Player* bot = ai->GetBot(); PP::Point here = Point(bot);
        auto s = Scene(bot, f);
        if (!PositionReason(ai, f)) { goal = here; return true; }
        bool tank = bot == f.tank && !s.evacuate;
        bool ranged = !tank && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot) || s.evacuate);
        float reach = std::max(2.0f, f.boss->GetCombatReach() + bot->GetCombatReach() - 1);
        float radius = ranged ? 34.5f : reach;
        float facing = std::atan2(here.y - s.boss.y, here.x - s.boss.x);
        float preferred = tank ? facing : ranged ? facing : f.boss->GetOrientation() + PP::PI;
        float best = std::numeric_limits<float>::max(); bool found = false;
        for (float r : {radius, radius + (ranged ? 1 : 0.5f), radius - (ranged ? 1 : 0.5f)})
            for (int i = 0; i < 48; ++i)
            {
                float angle = preferred + i * PP::PI / 24;
                PP::Point p = s.boss + PP::Point{std::cos(angle), std::sin(angle)} * r;
                float z;
                if (!PP::Safe(s, p) || !PP::OnFloor(p) || !Floor(bot, p, z) || !HealerReach(ai, f, p) ||
                    !f.boss->IsWithinLOS(p.x, p.y, z + 1.5f)) continue;
                if (!ranged && !tank && std::cos(angle - f.boss->GetOrientation()) > -0.2f) continue;
                // A moving tank must retain at least one live healer's reach.
                bool healerPresent = false, healing = false;
                for (Player* member : Members(ai))
                    if (PlayerbotAI::IsHeal(member))
                    {
                        healerPresent = true;
                        if (PP::Length(p - Point(member)) < 38 && member->IsWithinLOS(p.x, p.y, z + 1.5f)) healing = true;
                    }
                if (tank && healerPresent && !healing) continue;
                float score = PP::Length(p - here);
                if (tank) score += std::abs(std::remainder(angle - facing, 2 * PP::PI)) * 5;
                for (Player* other : Members(ai))
                    if (other != bot && !PlayerbotAI::IsTank(other) && PP::Length(p - Point(other)) < 2) score += 2;
                if (score < best) { best = score; goal = p; found = true; }
            }
        return found;
    }
    // Emergency safe-area scan for every role (15 Oct 2026: five ranged and
    // then the tank burned to death after one 6-yard step because every
    // strict, never-enter-fire route was closed by a second infernal or the
    // search envelope). Every free terrace point within ESCAPE_REACH is scored
    // by weighted route cost, where fire yards are allowed but expensive,
    // plus soft role preferences. Complete MMap legs are validated before the
    // route is committed; native movement is the last resort while burning.
    // With band the same scan crosses fire back to those spots instead (31 Oct
    // 2026: an infernal wall left four bots 85-97 yards away for over 60 s).
    bool EmergencyEscape(PlayerbotAI* ai, PrinceEncounter const& f, PP::Scene const& s, std::vector<PP::Point> const* band = nullptr)
    {
        Player* bot = ai->GetBot(); PP::Point here = Point(bot);
        auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
        PrinceMovePlan plan = value->Get(); uint32 now = WorldTimer::getMSTime();
        if (plan.escapeAttempted && WorldTimer::getMSTimeDiff(plan.escapeAttempted, now) < 400) return false;
        plan.escapeAttempted = now; value->Set(plan);
        bool burning = !band && PP::InFireHit(s, here);
        bool amplified = bot->HasAura(SPELL_PRINCE_AMPLIFY);
        float budget = band ? PP::RegroupBudget(bot->GetHealthPercent(), float(bot->GetMaxHealth()), amplified) :
            PP::EscapeBudget(bot->GetHealthPercent(), amplified, burning);
        char const* reason = band ? "regroup_crossing" : "emergency_escape";
        auto goals = band ? *band : PP::EscapeGoals(s, here);
        auto options = PP::EscapeOptions(s, here, goals);
        bool tank = bot == f.tank && f.boss->GetVictim() == bot && !s.evacuate;
        bool ranged = !tank && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot) || s.evacuate);
        float reach = std::max(2.0f, f.boss->GetCombatReach() + bot->GetCombatReach() - 1);
        // Committed escape goals of other players count as occupied ground so
        // a burned cluster fans out instead of re-stacking for the next drop.
        std::vector<PP::Point> occupied;
        for (Player* p : Members(ai))
        {
            if (p == bot) continue;
            PP::Point at = Point(p);
            if (PlayerbotAI* pa = p->GetPlayerbotAI())
            {
                auto other = pa->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement")->Get();
                if (other.escaping) at = other.goal;
            }
            occupied.push_back(at);
        }
        struct Scored { size_t index; float score, z; };
        std::vector<Scored> scored;
        for (size_t i = 0; i < options.size(); ++i)
        {
            auto const& o = options[i];
            if (o.exposure.fire > budget) continue;
            float score = o.cost, boss = PP::Length(o.goal - s.boss);
            if (ranged) score += std::abs(boss - 34.5f) * 0.4f;
            else score += std::max(0.0f, boss - reach - 3) * 0.3f;
            // Do not escape onto the next landing spot (26 Oct 2026).
            if (!tank) score += PP::LandingCost(s, o.goal) * 0.5f;
            // Prince follows the tank: do not drag him to the wall.
            else score += std::max(0.0f, 10 - PP::WallClearance(o.goal)) * 1.5f;
            for (PP::Point at : occupied)
            {
                float d = PP::Length(o.goal - at);
                if (d < 6) score += (6 - d) * 0.75f;
            }
            scored.push_back({i, score, 0});
        }
        auto byScore = [](Scored const& a, Scored const& b) { return a.score < b.score; };
        std::sort(scored.begin(), scored.end(), byScore);
        // A goal behind an infernal wall strands the bot: four ran to the far
        // west on 31 Oct 2026 and never had a route back.
        PP::Scene back = PP::Tight(s); back.evacuate = false;
        auto camp = PP::BandSpots(back, 34.5f);
        // Floor, LoS and healing reach are costlier; check the best few only.
        std::vector<Scored> checked;
        for (size_t i = 0; i < scored.size() && i < 40 && checked.size() < 12; ++i)
        {
            Scored c = scored[i]; auto const& o = options[c.index];
            if (!Floor(bot, o.goal, c.z)) continue;
            if (!tank && !band && !camp.empty() &&
                PP::RouteAny(back, o.goal, camp, {}, [](PP::Point) { return true; }, 80).empty()) c.score += 40;
            if (tank)
            {
                PP::Point direction = PP::Normal(o.goal - o.path[o.path.size() - 2]);
                if (!PP::RelocationArea(s, o.goal, direction, reach)) c.score += 6;
                if (!TankHealingAt(ai, o.goal, c.z)) c.score += 12;
            }
            else
            {
                if (PlayerbotAI::IsHeal(bot) ? !HealerReach(ai, f, o.goal) : !TankHealingAt(ai, o.goal, c.z))
                    c.score += PlayerbotAI::IsHeal(bot) ? 12 : 4;
                if (!f.boss->IsWithinLOS(o.goal.x, o.goal.y, c.z + 1.5f)) c.score += ranged ? 8 : 2;
            }
            checked.push_back(c);
        }
        std::sort(checked.begin(), checked.end(), byScore);
        int legFails = 0, directRescues = 0, sampleFails = 0, exposureFails = 0;
        for (size_t i = 0; i < checked.size() && i < 6; ++i)
        {
            auto const& o = options[checked[i].index];
            Movement::PointsArray points; bool valid = true;
            for (size_t leg = 1; valid && leg < o.path.size(); ++leg)
            {
                float az = bot->GetPositionZ(), bz;
                if ((leg > 1 && !Floor(bot, o.path[leg - 1], az)) || !Floor(bot, o.path[leg], bz)) { valid = false; break; }
                Movement::PointsArray::value_type a{leg > 1 ? o.path[leg - 1].x : bot->GetPositionX(),
                    leg > 1 ? o.path[leg - 1].y : bot->GetPositionY(), az};
                Movement::PointsArray::value_type b{o.path[leg].x, o.path[leg].y, bz};
                PathFinder finder(bot); finder.setPathLengthLimit(80);
                if (!finder.calculate(a, b) || !(finder.getPathType() & PATHFIND_NORMAL) ||
                    (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
                { valid = false; break; }
                auto legPoints = finder.getPath();
                if (legPoints.size() < 2 || PP::Length(PP::Point{legPoints.back().x, legPoints.back().y} - o.path[leg]) > 1)
                { valid = false; break; }
                for (size_t k = points.empty() ? 0 : 1; k < legPoints.size(); ++k) points.push_back(legPoints[k]);
            }
            // Before:
            // if (!valid || points.size() < 2) continue;
            // A rim waypoint can sit off the mesh. On 26 Oct 2026 nine escapes
            // fell back to native movement although native pathing reached the
            // goal; one direct leg is tried and its real exposure checked below.
            if (!valid && o.path.size() > 2)
            {
                ++legFails; float gz;
                PathFinder finder(bot); finder.setPathLengthLimit(80);
                points.clear();
                valid = Floor(bot, o.goal, gz) && finder.calculate(o.goal.x, o.goal.y, gz) && (finder.getPathType() & PATHFIND_NORMAL) &&
                    !(finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT));
                if (valid) points = finder.getPath();
                valid = valid && points.size() >= 2 && PP::Length(PP::Point{points.back().x, points.back().y} - o.goal) <= 1;
                if (valid) ++directRescues;
            }
            else if (!valid) ++legFails;
            if (!valid || points.size() < 2) continue;
            // MMap may bend legs: re-check floor at half-yard samples and the
            // real exposure of the returned spline before committing.
            std::vector<PP::Point> path{{points[0].x, points[0].y}}; float length = 0;
            for (size_t k = 1; valid && k < points.size(); ++k)
            {
                auto a = points[k - 1], b = points[k]; length += (b - a).length();
                int samples = std::max(1, int(std::ceil((b - a).length() * 2)));
                for (int j = 1; j <= samples; ++j)
                {
                    auto p = a + (b - a) * (float(j) / samples); float ground;
                    if (!Floor(bot, PP::Point{p.x, p.y}, ground) || std::abs(ground - p.z) > 1.5f) { valid = false; break; }
                }
                path.push_back({b.x, b.y});
            }
            PP::Exposure actual = PP::PathExposure(s, path);
            // The way back can span the terrace, about 100 yards across.
            if (!valid || length > (band ? 125 : 90)) { ++sampleFails; continue; }
            if (actual.fire > budget || actual.fire > std::max(o.exposure.fire + 4, o.exposure.fire * 1.5f)) { ++exposureFails; continue; }
            ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
            Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false);
            if (!init.Launch()) continue;
            plan = value->Get();
            plan.valid = plan.escaping = true; plan.relocating = false; plan.launched = now; plan.goal = o.goal;
            plan.path = path; plan.exposure = actual.fire; plan.reason = reason; plan.blockedSince = 0; value->Set(plan);
            GroupBotTrace::LogCcGate(ai, "prince_move", std::string("reason=") + reason + ";result=validated_move;x=" +
                std::to_string(o.goal.x) + ";y=" + std::to_string(o.goal.y) + ";fire_exposure=" + std::to_string(actual.fire) +
                ";cost=" + std::to_string(checked[i].score) + ";safe_points=" + std::to_string(goals.size()) +
                ";burning=" + std::to_string(burning) + ";phase=" + std::to_string(f.phase) +
                ";direct=" + std::to_string(directRescues));
            return true;
        }
        std::string failText = ";leg_fail=" + std::to_string(legFails) + ";sample_fail=" + std::to_string(sampleFails) +
            ";exposure_fail=" + std::to_string(exposureFails);
        // Never leave a burning player standing still: hand the best
        // floor-valid safe point to native movement as a last resort.
        if (burning && !checked.empty())
        {
            auto const& o = options[checked[0].index];
            ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
            // Before:
            // bot->GetMotionMaster()->MovePoint(0, o.goal.x, o.goal.y, checked[0].z);
            // FORCED_MOVEMENT_NONE walks a player (no UNIT_STAT_RUNNING): the holy
            // paladin crossed Hellfire at 2.5 yd/s and died on 26 Oct 2026.
            bot->GetMotionMaster()->MovePoint(0, o.goal.x, o.goal.y, checked[0].z, FORCED_MOVEMENT_RUN);
            plan = value->Get();
            plan.valid = plan.escaping = true; plan.relocating = false; plan.launched = now; plan.goal = o.goal;
            plan.path = {here, o.goal}; plan.exposure = PP::PathExposure(s, plan.path).fire;
            plan.reason = "emergency_escape_native"; value->Set(plan);
            GroupBotTrace::LogCcGate(ai, "prince_move", "reason=emergency_escape;result=native_fallback;x=" +
                std::to_string(o.goal.x) + ";y=" + std::to_string(o.goal.y) + ";fire_exposure=" + std::to_string(plan.exposure) + failText);
            return true;
        }
        GroupBotTrace::LogCcGate(ai, "prince_move", std::string("reason=") + reason + ";result=no_option;safe_points=" +
            std::to_string(goals.size()) + ";routes=" + std::to_string(options.size()) + ";budget_ok=" + std::to_string(scored.size()) +
            ";floor_ok=" + std::to_string(checked.size()) + failText);
        return false;
    }
    float MeleeReach(PrinceEncounter const& f, Player* bot)
    {
        return std::max(2.0f, f.boss->GetCombatReach() + bot->GetCombatReach() - 1);
    }
    // Is a rear melee slot open and reachable without entering fire? Cached
    // per bot for 1.5 s; ApproachMove refutes it when no route launches.
    bool RearSlotOpen(PlayerbotAI* ai, PrinceEncounter const& f)
    {
        Player* bot = ai->GetBot();
        auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
        auto plan = value->Get(); uint32 now = WorldTimer::getMSTime();
        if (plan.rearChecked && WorldTimer::getMSTimeDiff(plan.rearChecked, now) < 1500) return plan.rearOpen;
        auto s = Scene(bot, f); float reach = MeleeReach(f, bot);
        std::vector<PP::Point> goals;
        for (int i = 0; i < 48; ++i)
        {
            float angle = i * PP::PI / 24, z;
            PP::Point p = s.boss + PP::Point{std::cos(angle), std::sin(angle)} * reach;
            if (PP::OffFacing(s.boss, f.boss->GetOrientation(), p) >= PP::MELEE_REAR && PP::Safe(s, p) && Floor(bot, p, z))
                goals.push_back(p);
        }
        plan.rearChecked = now;
        plan.rearOpen = !goals.empty() && !PP::RouteAny(s, Point(bot), goals, {}, [](PP::Point) { return true; }, 60).empty();
        value->Set(plan); return plan.rearOpen;
    }
    // Commit a weaving RouteAny plan. Every leg needs a complete MMap path and
    // the real spline is re-checked at half-yard samples for floor and fire
    // before the whole route is launched as one spline.
    bool LaunchRoute(PlayerbotAI* ai, PrinceEncounter const& f, PP::Scene const& s,
        std::vector<PP::RoutePlan> const& plans, std::vector<PP::Point> const& goals, std::string const& reason, bool tight = false)
    {
        Player* bot = ai->GetBot();
        auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
        uint32 now = WorldTimer::getMSTime();
        int floorFails = 0, pathFails = 0, hazardFails = 0;
        for (size_t option = 0; option < plans.size() && option < 5; ++option)
        {
            auto const& route = plans[option].path;
            Movement::PointsArray points; bool valid = true;
            for (size_t leg = 1; valid && leg < route.size(); ++leg)
            {
                float az = bot->GetPositionZ(), bz;
                if ((leg > 1 && !Floor(bot, route[leg - 1], az)) || !Floor(bot, route[leg], bz)) { valid = false; ++floorFails; break; }
                Movement::PointsArray::value_type a{leg > 1 ? route[leg - 1].x : bot->GetPositionX(),
                    leg > 1 ? route[leg - 1].y : bot->GetPositionY(), az};
                Movement::PointsArray::value_type b{route[leg].x, route[leg].y, bz};
                PathFinder finder(bot); finder.setPathLengthLimit(80);
                if (!finder.calculate(a, b) || !(finder.getPathType() & PATHFIND_NORMAL) ||
                    (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
                { valid = false; ++pathFails; break; }
                auto legPoints = finder.getPath();
                if (legPoints.size() < 2 || PP::Length(PP::Point{legPoints.back().x, legPoints.back().y} - route[leg]) > 1)
                { valid = false; ++pathFails; break; }
                for (size_t k = points.empty() ? 0 : 1; k < legPoints.size(); ++k) points.push_back(legPoints[k]);
            }
            if (!valid || points.size() < 2) continue;
            PP::Point previous = Point(bot); std::vector<PP::Point> path{previous}; float length = 0;
            for (size_t k = 1; valid && k < points.size(); ++k)
            {
                auto a = points[k - 1], b = points[k]; length += (b - a).length();
                int samples = std::max(1, int(std::ceil((b - a).length() * 2)));
                for (int j = 1; j <= samples; ++j)
                {
                    auto p = a + (b - a) * (float(j) / samples); float ground;
                    PP::Point next{p.x, p.y};
                    if (!Floor(bot, next, ground) || std::abs(ground - p.z) > 1.5f) { valid = false; ++floorFails; break; }
                    if (!PP::SegmentSafe(s, previous, next, true)) { valid = false; ++hazardFails; break; }
                    previous = next;
                }
                path.push_back({b.x, b.y});
            }
            if (!valid || length > 90) continue;
            ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
            Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false);
            if (!init.Launch()) continue;
            PrinceMovePlan plan = value->Get();
            plan.valid = plan.approaching = true; plan.escaping = plan.relocating = false;
            plan.launched = now; plan.goal = goals[plans[option].goal]; plan.bossAt = s.boss;
            plan.tight = tight; plan.blockedSince = 0;
            plan.path = path; plan.reason = reason; value->Set(plan);
            GroupBotTrace::LogCcGate(ai, "prince_move", "reason=" + reason + ";result=validated_move;x=" +
                std::to_string(plan.goal.x) + ";y=" + std::to_string(plan.goal.y) + ";waypoints=" + std::to_string(route.size() - 2) +
                ";length=" + std::to_string(length) + ";option=" + std::to_string(option) + ";phase=" + std::to_string(f.phase));
            return true;
        }
        GroupBotTrace::LogCcGate(ai, "prince_move", "reason=" + reason + ";result=no_valid_route;routes=" + std::to_string(plans.size()) +
            ";floor_fail=" + std::to_string(floorFails) + ";path_fail=" + std::to_string(pathFails) + ";hazard_fail=" + std::to_string(hazardFails));
        return false;
    }
    // Role positioning for melee DPS and ranged/healers (26 Oct 2026). Every
    // slot is ranked by its real weaving route length plus a soft cost, not
    // by straight-line distance followed by 8-yard hops that stop when the
    // line is blocked. Melee take a flank when the rear is closed and stage
    // just outside the fire when no slot is open at all.
    bool ApproachMove(PlayerbotAI* ai, PrinceEncounter const& f, PP::Scene const& s, char const* why)
    {
        Player* bot = ai->GetBot(); PP::Point here = Point(bot);
        auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
        uint32 now = WorldTimer::getMSTime();
        bool ranged = PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot) || s.evacuate;
        bool landing = why && std::string(why) == "landing_spot";
        float facing = f.boss->GetOrientation(), reach = MeleeReach(f, bot);
        std::vector<PP::Point> goals; std::vector<float> costs;
        // Before:
        // if (!PP::Safe(s, p) || !Floor(bot, p, z) || !f.boss->IsWithinLOS(p.x, p.y, z + 1.5f)) return;
        // for (Player* other : Members(ai))
        //     if (other != bot && !PlayerbotAI::IsTank(other) && PP::Length(p - Point(other)) < 2) cost += 2;
        // Five ranged took one identical spot and one infernal burned them all
        // (31 Oct 2026), so band spots count committed goals and keep 5 yards.
        // Prince inside the wall has no sight to test until the tank frees him.
        bool sightless = BossWedged(f);
        auto add = [&](PP::Point p, float cost)
        {
            float z;
            if (!PP::Safe(s, p) || !PP::OnFloor(p) || !Floor(bot, p, z) ||
                (!sightless && !f.boss->IsWithinLOS(p.x, p.y, z + 1.5f))) return;
            for (Player* other : Members(ai))
            {
                if (other == bot || PlayerbotAI::IsTank(other)) continue;
                PP::Point at = Point(other);
                if (PlayerbotAI* pa = other->GetPlayerbotAI())
                {
                    auto taken = pa->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement")->Get();
                    if (taken.approaching) at = taken.goal;
                }
                float distance = PP::Length(p - at);
                if (ranged ? distance < 5 : distance < 2) cost += ranged ? (5 - distance) * 1.5f : 2;
            }
            goals.push_back(p); costs.push_back(cost);
        };
        if (ranged)
        {
            for (float r : {34.5f, 35.5f, 33.5f})
                for (int i = 0; i < 48; ++i)
                {
                    float angle = i * PP::PI / 24;
                    PP::Point p = s.boss + PP::Point{std::cos(angle), std::sin(angle)} * r;
                    if (!HealerReach(ai, f, p) || (landing && PP::LandingClearance(s, p) < PP::LANDING_CLEAR)) continue;
                    add(p, PP::LandingCost(s, p));
                }
        }
        else
        {
            // From a usable slot only a better arc is worth moving for.
            float current = bot->CanReachWithMeleeAttack(f.boss) && PP::Safe(s, here) ?
                PP::MeleeArcCost(PP::OffFacing(s.boss, facing, here)) : -1;
            for (float r : {reach, reach - 0.5f, reach + 0.5f})
                for (int i = 0; i < 48; ++i)
                {
                    float angle = i * PP::PI / 24;
                    PP::Point p = s.boss + PP::Point{std::cos(angle), std::sin(angle)} * r;
                    float arc = PP::MeleeArcCost(PP::OffFacing(s.boss, facing, p));
                    if (arc < 0 || (current >= 0 && arc >= current)) continue;
                    add(p, arc);
                }
        }
        auto walkable = [&](PP::Point p) { float z; return PP::OnFloor(p) && Floor(bot, p, z); };
        auto plans = goals.empty() ? std::vector<PP::RoutePlan>() : PP::RouteAny(s, here, goals, costs, walkable);
        std::string reason = ranged ? "ranged_route" : "melee_route";
        // Two infernals 45 yards apart shut the reservations but not the fire:
        // the holy paladin waited 40 s behind a real 2-yard gap (31 Oct 2026).
        PP::Scene tight = PP::Tight(s);
        if (plans.empty() && !goals.empty())
        {
            plans = PP::RouteAny(tight, here, goals, costs, walkable);
            if (!plans.empty() && LaunchRoute(ai, f, tight, plans, goals, reason, true)) return true;
            plans.clear();
        }
        if (plans.empty() && !ranged && !bot->CanReachWithMeleeAttack(f.boss))
        {
            // No open slot: wait just outside the fire on the boss side so the
            // first opening is a short step, not a 30-yard run after Nova.
            goals.clear(); costs.clear();
            float bossDistance = PP::Length(here - s.boss);
            for (float r = reach + 2; r <= reach + 14 && r + 3 < bossDistance; r += 2)
                for (int i = 0; i < 36; ++i)
                {
                    float angle = i * PP::PI / 18;
                    PP::Point p = s.boss + PP::Point{std::cos(angle), std::sin(angle)} * r;
                    float arc = PP::MeleeArcCost(PP::OffFacing(s.boss, facing, p));
                    if (arc >= 0) add(p, (r - reach) * 2 + arc);
                }
            if (!goals.empty()) plans = PP::RouteAny(s, here, goals, costs, walkable);
            reason = "melee_staging";
        }
        if (!plans.empty() && LaunchRoute(ai, f, s, plans, goals, reason)) return true;
        // Nothing reachable: stop asking for a while so the bot keeps its
        // current flank slot or band position instead of churning.
        PrinceMovePlan plan = value->Get();
        if (ranged && landing) plan.landingHold = now;
        if (!ranged) { plan.rearChecked = now; plan.rearOpen = false; }
        if (!plan.blockedSince) plan.blockedSince = now;
        value->Set(plan);
        return false;
    }
    // No fire-free route back for 3 s and out of the fight: spend health to
    // cross the shortest way. Bots that can still do their job stay put.
    bool RegroupCrossing(PlayerbotAI* ai, PrinceEncounter const& f, PP::Scene const& s)
    {
        Player* bot = ai->GetBot(); PP::Point here = Point(bot);
        auto plan = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement")->Get();
        if (s.evacuate || f.nova || bot->HasAura(SPELL_PRINCE_ENFEEBLE) || !plan.blockedSince ||
            WorldTimer::getMSTimeDiff(plan.blockedSince, WorldTimer::getMSTime()) < 3000) return false;
        // Off the floor no route can start, so step back on natively.
        if (!PP::OnFloor(here))
            for (PP::Point step : PP::FloorSteps(s, here))
            {
                float z;
                if (!Floor(bot, step, z)) continue;
                ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
                bot->GetMotionMaster()->MovePoint(0, step.x, step.y, z, FORCED_MOVEMENT_RUN);
                auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
                plan = value->Get();
                plan.valid = true; plan.launched = WorldTimer::getMSTime(); plan.goal = step; plan.path = {here, step};
                plan.reason = "floor_return"; plan.blockedSince = 0; value->Set(plan);
                GroupBotTrace::LogCcGate(ai, "prince_move", "reason=floor_return;result=native_move;x=" +
                    std::to_string(step.x) + ";y=" + std::to_string(step.y));
                return true;
            }
        bool ranged = PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot);
        if (PP::Length(here - s.boss) <= (ranged ? 38 : 20) && HealerReach(ai, f, here)) return false;
        auto band = PP::BandSpots(s, ranged ? 34.5f : MeleeReach(f, bot) + 2);
        return !band.empty() && EmergencyEscape(ai, f, s, &band);
    }
    // Walk the short way round Prince to the aimed side before Nova.
    bool AimThrow(PlayerbotAI* ai, PrinceEncounter const& f, PP::Scene const& s)
    {
        Player* bot = ai->GetBot(); PP::Point here = Point(bot);
        auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
        auto plan = value->Get(); float reach = MeleeReach(f, bot);
        PP::Point aimed = s.boss + PP::Point{std::cos(plan.throwAngle), std::sin(plan.throwAngle)} * reach;
        if (LaunchRoute(ai, f, s, PP::AimRoutes(here, s.boss, reach, plan.throwAngle), {aimed}, "nova_throw_aim")) return true;
        // Hold and keep attacking rather than retrying every tick.
        plan = value->Get(); plan.throwHold = WorldTimer::getMSTime(); value->Set(plan);
        return false;
    }
    // Prince follows his victim out of the wall, so the tank walks to open
    // floor. Native movement is the last resort: staying pinned wiped both
    // 31 Oct 2026 pulls.
    bool UnwedgeTank(PlayerbotAI* ai, PrinceEncounter const& f, PP::Scene const& s)
    {
        Player* bot = ai->GetBot(); PP::Point here = Point(bot);
        auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
        auto plan = value->Get(); uint32 now = WorldTimer::getMSTime();
        if (plan.reason.find("tank_unwedge") == 0 && WorldTimer::getMSTimeDiff(plan.launched, now) < 3000) return false;
        PP::Point camp = RaidCamp(ai, f);
        std::vector<PP::Point> goals; std::vector<float> costs, heights;
        for (float r : {14.0f, 18.0f, 22.0f, 10.0f})
            for (int i = 0; i < 24; ++i)
            {
                float angle = i * PP::PI / 12, z;
                PP::Point p = s.boss + PP::Point{std::cos(angle), std::sin(angle)} * r;
                if (!PP::Safe(s, p) || PP::WallClearance(p) < 8 || !Floor(bot, p, z)) continue;
                goals.push_back(p); heights.push_back(z);
                costs.push_back(PP::Length(p - camp) * 0.25f + (TankHealingAt(ai, p, z) ? 0 : 12));
            }
        if (goals.empty())
        {
            GroupBotTrace::LogCcGate(ai, "prince_move", "reason=tank_unwedge;result=no_goal");
            return false;
        }
        auto walkable = [&](PP::Point p) { float z; return Floor(bot, p, z); };
        auto plans = PP::RouteAny(s, here, goals, costs, walkable);
        if (!plans.empty() && LaunchRoute(ai, f, s, plans, goals, "tank_unwedge")) return true;
        size_t best = 0;
        for (size_t i = 1; i < goals.size(); ++i)
            if (costs[i] + PP::Length(goals[i] - here) < costs[best] + PP::Length(goals[best] - here)) best = i;
        ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(0, goals[best].x, goals[best].y, heights[best], FORCED_MOVEMENT_RUN);
        plan = value->Get();
        plan.valid = true; plan.launched = now; plan.goal = goals[best]; plan.path = {here, goals[best]};
        plan.reason = "tank_unwedge_native"; value->Set(plan);
        GroupBotTrace::LogCcGate(ai, "prince_move", "reason=tank_unwedge;result=native_fallback;x=" +
            std::to_string(goals[best].x) + ";y=" + std::to_string(goals[best].y));
        return true;
    }
    bool TankControls(PlayerbotAI* ai, PrinceEncounter const& f)
    {
        if (!f.tank || f.boss->GetVictim() != f.tank || f.tank->HasAura(SPELL_PRINCE_ENFEEBLE)) return false;
        Player* bot = ai->GetBot();
        if (bot == f.tank) return true;
        float own = f.boss->getThreatManager().getThreat(bot);
        float held = f.boss->getThreatManager().getThreat(f.tank);
        // Stay under tank threat, including the secondary tank. Enfeeble
        // excludes the current victim, not the configured main-tank role.
        return own <= held * 0.9f;
    }
    bool AttackReady(PlayerbotAI* ai, PrinceEncounter const& f, Unit* target)
    {
        Player* bot = ai->GetBot();
        if (!target || target != f.boss || PlayerbotAI::IsHeal(bot) || !bot->IsAlive()) return false;
        if (bot->HasAura(SPELL_PRINCE_ENFEEBLE)) return false;
        return bot == f.tank || TankControls(ai, f);
    }
    bool HealingSpell(SpellEntry const* spell)
    {
        return PlayerbotAI::IsHealSpell(spell);
    }
    bool CasterAreaSpell(SpellEntry const* spell)
    {
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->EffectImplicitTargetA[i] == TARGET_LOCATION_CASTER_SRC &&
                (spell->EffectImplicitTargetB[i] == TARGET_ENUM_UNITS_ENEMY_AOE_AT_SRC_LOC ||
                    spell->Effect[i] == SPELL_EFFECT_PERSISTENT_AREA_AURA)) return true;
        return false;
    }
    std::string Json(std::string const& input)
    {
        std::string out;
        for (unsigned char c : input)
        {
            if (c == '"' || c == '\\') out += '\\';
            if (c >= 32 && c != ';') out += char(c);
        }
        return out;
    }
    uint32 Casting(Unit* u)
    {
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* cast = u->GetCurrentSpell(type)) return cast->m_spellInfo->Id;
        return 0;
    }
    void Record(PlayerbotAI* ai, PrinceEncounter& f, uint32 now)
    {
        PlayerbotAI* observer = nullptr;
        for (Player* p : Members(ai, false))
            if (p->GetPlayerbotAI() && GroupBotTrace::IsEnabledFor(p->GetPlayerbotAI()))
            { observer = p->GetPlayerbotAI(); break; }
        if (!observer) return;
        ++f.state.frame;
        std::ostringstream out; out << std::fixed << std::setprecision(3);
        out << "event=frame;schema=1;session=" << f.state.started << ";frame=" << f.state.frame
            << ";elapsed_ms=" << WorldTimer::getMSTimeDiff(f.state.started, now)
            << ";payload={\"phase\":" << f.phase << ",\"nova\":" << f.nova << ",\"boss\":["
            << f.boss->GetPositionX() << ',' << f.boss->GetPositionY() << ',' << f.boss->GetPositionZ() << ','
            << f.boss->GetOrientation() << ',' << f.boss->GetHealthPercent() << ','
            << (f.boss->GetVictim() ? f.boss->GetVictim()->GetObjectGuid().GetRawValue() : 0)
            << "],\"tank\":" << (f.tank ? f.tank->GetObjectGuid().GetRawValue() : 0) << ",\"infernals\":[";
        bool first = true;
        for (Unit* u : f.infernals)
        {
            if (!first) out << ','; first = false;
            out << '[' << u->GetPositionX() << ',' << u->GetPositionY() << ',' << PP::FIRE_RADIUS << ',' << u->HasAura(30859) << ']';
        }
        out << "],\"landing\":["; first = true;
        for (PP::Point const& l : f.scene.landing)
        {
            if (!first) out << ','; first = false;
            out << '[' << l.x << ',' << l.y << ']';
        }
        out << "],\"axes\":["; first = true;
        for (Unit* u : f.axes)
        {
            if (!first) out << ','; first = false;
            out << '[' << u->GetPositionX() << ',' << u->GetPositionY() << ','
                << (u->GetVictim() ? u->GetVictim()->GetObjectGuid().GetRawValue() : 0) << ']';
        }
        out << "],\"players\":["; first = true;
        for (Player* p : Members(ai, false))
        {
            if (!first) out << ','; first = false;
            PlayerbotAI* pa = p->GetPlayerbotAI();
            char const* why = pa ? PositionReason(pa, f) : "human_player";
            out << "{\"id\":" << p->GetObjectGuid().GetRawValue() << ",\"name\":\"" << Json(p->GetName())
                << "\",\"pos\":[" << p->GetPositionX() << ',' << p->GetPositionY() << ',' << p->GetPositionZ() << ',' << p->GetOrientation()
                << "],\"hp\":" << p->GetHealthPercent() << ",\"mana\":" << p->GetPower(POWER_MANA)
                << ",\"alive\":" << p->IsAlive() << ",\"moving\":" << p->IsMoving() << ",\"spell\":" << Casting(p)
                << ",\"tank\":" << (p == f.tank) << ",\"healer\":" << PlayerbotAI::IsHeal(p)
                << ",\"ready\":" << (why == nullptr) << ",\"reason\":\"" << (why ? why : "ready") << "\",\"auras\":[";
            bool comma = false;
            for (uint32 id : {SPELL_PRINCE_ENFEEBLE, SPELL_PRINCE_PAIN_1, SPELL_PRINCE_PAIN_3, SPELL_PRINCE_SUNDER, SPELL_PRINCE_AMPLIFY})
                if (SpellAuraHolder* holder = p->GetSpellAuraHolder(id))
                {
                    if (comma) out << ','; comma = true;
                    out << '[' << id << ',' << holder->GetStackAmount() << ',' << holder->GetAuraDuration() << ']';
                }
            out << "],\"path\":[";
            PrinceMovePlan plan;
            if (pa) plan = pa->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement")->Get();
            if (plan.valid && WorldTimer::getMSTimeDiff(plan.launched, now) < 2000)
                for (size_t i = 0; i < plan.path.size(); ++i)
                { if (i) out << ','; out << '[' << plan.path[i].x << ',' << plan.path[i].y << ']'; }
            out << "],\"move_reason\":\"" << Json(plan.reason) << "\"}";
        }
        out << "]}";
        GroupBotTrace::LogEncounter(observer, out.str(), "prince");
    }
}

PrinceEncounter Karazhan::GetPrinceEncounter(PlayerbotAI* ai)
{
    PrinceEncounter f;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || bot->GetMapId() != 532 || !bot->GetGroup()) return f;
    auto value = ai->GetAiObjectContext()->GetValue<PrinceState>("prince state");
    f.state = value->Get();
    uint32 now = WorldTimer::getMSTime();
    // Only a bot on the terrace may rescan and share. Members() is relative to
    // the scanner, so one off the terrace sees a partial raid (Maulgar, 15 Oct).
    bool refresh = (!f.state.scanned || WorldTimer::getMSTimeDiff(f.state.scanned, now) >= 250) &&
        PP::InTerrace(Point(bot));
    if (refresh)
    {
        std::list<Unit*> units;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, 160.0f);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, 160.0f);
        ObjectGuid boss; std::vector<ObjectGuid> fire, axes, landing;
        for (Unit* u : units)
        {
            if (!u || !u->IsInWorld() || !u->IsAlive() || std::abs(u->GetPositionZ() - bot->GetPositionZ()) > 8) continue;
            if (u->GetEntry() == NPC_PRINCE && IsGroupEngagedAoeTarget(ai, u)) boss = u->GetObjectGuid();
            if (u->GetEntry() == NPC_PRINCE_INFERNAL) fire.push_back(u->GetObjectGuid());
            if (u->GetEntry() == NPC_PRINCE_AXE) axes.push_back(u->GetObjectGuid());
            if (u->GetEntry() == NPC_PRINCE_INFERNAL_TARGET) landing.push_back(u->GetObjectGuid());
        }
        if (boss != f.state.boss) f.state = PrinceState();
        f.state.boss = boss; f.state.infernals = fire; f.state.axes = axes; f.state.landing = landing; f.state.scanned = now;
        if (boss && !f.state.started) f.state.started = now;
        if (!boss)
        {
            value->Set(f.state);
            ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement")->Reset();
            return f;
        }
    }
    f.boss = ai->GetUnit(f.state.boss);
    if (!f.boss || !f.boss->IsInWorld() || !f.boss->IsAlive() || !IsGroupEngagedAoeTarget(ai, f.boss)) return f;
    f.active = true; f.scene.boss = Point(f.boss);
    for (ObjectGuid guid : f.state.infernals)
        if (Unit* u = ai->GetUnit(guid)) if (u->IsInWorld() && u->IsAlive())
        {
            f.infernals.push_back(u);
            // Reserve landing infernals immediately, before their 4-5s aura.
            f.scene.fire.push_back({Point(u), PP::FIRE_SAFE});
        }
    for (ObjectGuid guid : f.state.axes)
        if (Unit* u = ai->GetUnit(guid)) if (u->IsInWorld() && u->IsAlive()) f.axes.push_back(u);
    // A landing spot is used while a live infernal stands on it.
    for (ObjectGuid guid : f.state.landing)
        if (Unit* u = ai->GetUnit(guid)) if (u->IsInWorld())
        {
            bool used = false;
            for (Unit* infernal : f.infernals) if (PP::Length(Point(infernal) - Point(u)) < 2) used = true;
            if (!used) f.scene.landing.push_back(Point(u));
        }
    f.phase = PP::Phase(f.boss->GetHealthPercent(), !f.axes.empty(), f.boss->HasAura(30857));
    bool stateChanged = f.phase != f.state.phase;
    if (f.phase != f.state.phase || !f.state.phaseStarted) f.state.phaseStarted = now;
    // Before:
    // f.nova = Casts(f.boss, SPELL_PRINCE_NOVA);
    bool novaCasting = Casts(f.boss, SPELL_PRINCE_NOVA);
    f.nova = novaCasting;
    if (f.phase == 3 && f.nova && !f.state.thirdNovaSeen)
    { f.state.thirdNovaSeen = true; stateChanged = true; }
    // The local script schedules one Nova ten seconds after phase three;
    // its two-second cast alone is too short for melee to run thirty yards.
    uint32 phaseElapsed = WorldTimer::getMSTimeDiff(f.state.phaseStarted, now);
    if (f.phase == 3 && !f.state.thirdNovaSeen && phaseElapsed >= 5000 && phaseElapsed < 15000) f.nova = true;
    bool enfeebled = false;
    for (Player* p : Members(ai))
    {
        // Before:
        // if (p->HasAura(SPELL_PRINCE_ENFEEBLE)) f.nova = true;
        if (p->HasAura(SPELL_PRINCE_ENFEEBLE)) enfeebled = true;
        if (p->GetObjectGuid() == f.state.tank && PlayerbotAI::IsTank(p)) f.tank = p;
    }
    // Enfeeble announces one Nova five seconds later. Players without
    // Enfeeble evacuate until that cast has finished rather than for the
    // whole nine-second aura (about 2 s more melee per cycle; 26 Oct 2026).
    // The enfeebled keep evacuating through their own aura.
    if (enfeebled && !f.state.enfeebleCycle) { f.state.enfeebleCycle = true; f.state.novaDone = false; }
    if (!enfeebled) f.state.enfeebleCycle = f.state.novaDone = false;
    if (f.state.enfeebleCycle && f.state.novaCasting && !novaCasting) f.state.novaDone = true;
    f.state.novaCasting = novaCasting;
    if (enfeebled && !f.state.novaDone) f.nova = true;
    if (!f.tank) f.tank = GetAttumenMainTank(ai);
    f.state.tank = f.tank ? f.tank->GetObjectGuid() : ObjectGuid();
    f.state.phase = f.phase; f.state.nova = f.nova;
    if (refresh || (stateChanged && PP::InTerrace(Point(bot))))
    {
        // Store before recording; recorder predicates do not rescan/re-enter.
        value->Set(f.state);
        if (refresh) Record(ai, f, now);
        for (Player* p : Members(ai)) if (PlayerbotAI* pa = p->GetPlayerbotAI())
            pa->GetAiObjectContext()->GetValue<PrinceState>("prince state")->Set(f.state);
    }
    return f;
}
bool Karazhan::PrinceGroupNeedsStrategy(PlayerbotAI* ai)
{
    for (Player* p : Members(ai)) if (PlayerbotAI* pa = p->GetPlayerbotAI())
        for (BotState state : {BotState::BOT_STATE_COMBAT, BotState::BOT_STATE_NON_COMBAT, BotState::BOT_STATE_REACTION})
            if (!pa->HasStrategy("prince malchezaar", state)) return true;
    return false;
}
bool Karazhan::PrinceEnableGroup(PlayerbotAI* ai)
{
    if (!GetPrinceEncounter(ai).active) return false;
    for (Player* p : Members(ai)) if (PlayerbotAI* pa = p->GetPlayerbotAI())
    {
        if (!pa->HasStrategy("prince malchezaar", BotState::BOT_STATE_COMBAT) ||
            !pa->HasStrategy("prince malchezaar", BotState::BOT_STATE_REACTION) ||
            !pa->HasStrategy("prince malchezaar", BotState::BOT_STATE_NON_COMBAT))
        {
            pa->ChangeStrategy("+prince malchezaar", BotState::BOT_STATE_ALL);
            GroupBotTrace::LogCcGate(pa, "prince_bootstrap", "reason=group_strategy_enabled");
            // 2026-11-28: a pre-pull `stay` vetoes generic reach melee / reach spell
            // (only when added: this runs every coordinate tick). Restored on disable.
            BossCombatStay::Suspend(pa, "prince");
        }
    }
    return true;
}
bool Karazhan::PrinceEscaping(PlayerbotAI* ai)
{
    auto f = GetPrinceEncounter(ai); return f.active && Danger(ai, f);
}
bool Karazhan::PrinceNeedsPosition(PlayerbotAI* ai)
{
    auto f = GetPrinceEncounter(ai); return f.active && PositionReason(ai, f) != nullptr;
}
bool Karazhan::PrinceAllowsMovement(PlayerbotAI* ai, std::string const& name)
{
    return !GetPrinceEncounter(ai).active || name == "prince move";
}
bool Karazhan::PrinceAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    auto f = GetPrinceEncounter(ai); return !f.active || AttackReady(ai, f, target);
}
Unit* Karazhan::GetPrinceTarget(PlayerbotAI* ai)
{
    auto f = GetPrinceEncounter(ai); return f.active && AttackReady(ai, f, f.boss) ? f.boss : nullptr;
}
bool Karazhan::PrinceAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    auto f = GetPrinceEncounter(ai);
    if (!f.active || !spell) return true;
    Player* bot = ai->GetBot();
    bool positive = IsPositiveSpell(spell, bot, target);
    // Consecration/Thunder Clap/Demoralizing Shout target the caster/source,
    // not Prince explicitly. Keep ordinary tank threat and mitigation working.
    bool bossArea = !positive && target == bot && CasterAreaSpell(spell) &&
        bot->CanReachWithMeleeAttack(f.boss) && !Danger(ai, f);
    char const* blocked = nullptr;
    for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
    {
        if (spell->Effect[i] == SPELL_EFFECT_TELEPORT_UNITS || spell->Effect[i] == SPELL_EFFECT_CHARGE ||
            spell->Effect[i] == SPELL_EFFECT_LEAP || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME ||
            spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT) blocked = "encounter_mobility_or_taunt";
        if (target == f.boss && (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_STUN ||
            spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_FEAR || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_CONFUSE)) blocked = "boss_control_immune";
    }
    if (target && target->HasAura(SPELL_PRINCE_ENFEEBLE) && HealingSpell(spell)) blocked = "enfeeble_unhealable";
    if (bot->HasAura(SPELL_PRINCE_ENFEEBLE) && sSpellMgr.GetFirstSpellInChain(spell->Id) == 1454) blocked = "enfeeble_health_cost";
    bool hard = GetSpellCastTime(spell, bot) > 0 || IsChanneledSpell(spell);
    if (hard && (bot->IsMoving() || Danger(ai, f))) blocked = bot->IsMoving() ? "moving" : "hazard_escape";
    // Physical safety, not an unreachable preferred slot, controls casting.
    if (!positive && !AttackReady(ai, f, bossArea ? f.boss : target)) blocked = "boss_focus_or_tank_threat";
    if (!positive && target != f.boss && !bossArea) blocked = "hazards_are_not_attack_targets";
    if (blocked)
    {
        GroupBotTrace::LogCcGate(ai, "prince_spell_gate", std::string("reason=") + blocked + ";spell=" + std::to_string(spell->Id));
        return false;
    }
    return true;
}
bool Karazhan::PrinceMove(PlayerbotAI* ai)
{
    auto f = GetPrinceEncounter(ai);
    if (!f.active || !ai->CanMove() || Controlled(ai->GetBot())) return false;
    // A new spline would replace the knock-back flight in mid air.
    if (Airborne(ai)) return false;
    bool wasRelocating = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement")->Get().relocating;
    // An owned route is already running. Returning success every update would
    // consume combat turns and starve instant mitigation during the crossing.
    if (RelocateTank(ai, f)) return !wasRelocating;
    Player* bot = ai->GetBot(); auto s = Scene(bot, f);
    auto value = ai->GetAiObjectContext()->GetValue<PrinceMovePlan>("prince movement");
    uint32 now = WorldTimer::getMSTime();
    {
        // A committed emergency route keeps running while its goal stays
        // safe and no new fire lands on what is left of it. Like relocation,
        // continuing does not consume combat turns needed by instant spells.
        auto escape = value->Get();
        if (escape.escaping)
        {
            bool reached = PP::Length(Point(bot) - escape.goal) < 1.5f;
            if (!reached && bot->IsMoving() && WorldTimer::getMSTimeDiff(escape.launched, now) < (escape.reason == "regroup_crossing" ? 18000u : 10000u) &&
                PP::EscapeSafe(s, escape.goal) &&
                PP::PathExposure(s, PP::RemainingRoute(escape.path, Point(bot))).fire <= escape.exposure + 4) return false;
            // Keep moving until a replacement launches; never freeze here.
            escape.escaping = false; escape.valid = false; value->Set(escape);
        }
    }
    bool replan = false;
    {
        // A committed weaving approach keeps running, without consuming
        // combat turns, while what is left of it stays clear of fire, its
        // slot stays safe and Prince has not moved away from it.
        auto approach = value->Get();
        if (approach.approaching)
        {
            PP::Point here = Point(bot);
            // A pinch route runs inside the reservations by design.
            bool clear = PP::RemainingClear(approach.tight ? PP::Tight(s) : s, approach.path, here);
            if (PP::Length(here - approach.goal) >= 1.5f && bot->IsMoving() && clear && (approach.tight || !Danger(ai, f)) &&
                WorldTimer::getMSTimeDiff(approach.launched, now) < 12000 && PP::Safe(s, approach.goal) &&
                PP::Length(s.boss - approach.bossAt) < 3) return false;
            approach.approaching = approach.valid = false; value->Set(approach);
            // Never keep walking into fire that landed on the route.
            if (bot->IsMoving() && !clear && !Danger(ai, f)) { bot->GetMotionMaster()->Clear(); bot->StopMoving(); }
            replan = bot->IsMoving();
        }
    }
    if (!PositionReason(ai, f))
    {
        auto settled = value->Get();
        if (settled.blockedSince) { settled.blockedSince = 0; value->Set(settled); }
        return false;
    }
    bool danger = Danger(ai, f);
    bool burning = danger && PP::InFireHit(s, Point(bot));
    // Once this cycle's Nova has finished, the 33-yard ring protects nothing.
    // On 31 Oct 2026 it sent four bots with a second of Enfeeble left west,
    // behind the infernals, instead of east through the emptied Nova ring.
    PP::Scene escape = s; if (f.state.novaDone) escape.evacuate = false;
    auto old = value->Get();
    if (old.valid && bot->IsMoving() && WorldTimer::getMSTimeDiff(old.launched, now) < 1500 && !old.path.empty() &&
        PP::SegmentSafe(s, Point(bot), old.path.back(), true)) return false;
    // Before:
    // if (!danger && (bot->IsNonMeleeSpellCasted(false) || bot->IsMoving())) return false;
    // A stale approach (Prince moved, slot lost) is replanned while still moving.
    if (!danger && (bot->IsNonMeleeSpellCasted(false) || (bot->IsMoving() && !replan))) return false;
    // Inside Hellfire damage the cheapest way out wins, even through fire.
    if (burning && EmergencyEscape(ai, f, escape)) return true;
    old = value->Get();
    if (old.attempted && WorldTimer::getMSTimeDiff(old.attempted, now) < 250) return false;
    // The tank's two Nova jobs: stand on the right side of Prince before the
    // throw and bring him back out if a throw still ended at the wall.
    if (!danger && bot == f.tank && !s.evacuate)
    {
        char const* why = PositionReason(ai, f);
        bool aim = why && std::string(why) == "nova_throw_aim";
        if (aim || (why && std::string(why) == "boss_wedged"))
        {
            old.attempted = now; value->Set(old);
            return aim ? AimThrow(ai, f, s) : UnwedgeTank(ai, f, s);
        }
    }
    // Melee DPS and ranged/healers out of danger take the best weaving route
    // to any usable slot. The tank keeps its own positioning below.
    if (!danger && !(bot == f.tank && !s.evacuate))
    {
        old.attempted = now; value->Set(old);
        if (ApproachMove(ai, f, s, PositionReason(ai, f))) return true;
        if (!PositionReason(ai, f)) return false;
        if (RegroupCrossing(ai, f, s)) return true;
        old = value->Get();
    }
    PP::Point goal; bool found = Destination(ai, f, goal);
    PrinceMovePlan plan = old; plan.attempted = now;
    plan.reason = danger ? (s.evacuate ? "enfeeble_nova_escape" : "infernal_escape") : "role_position";
    value->Set(plan);
    auto launch = [&](PP::Point endpoint) -> bool
    {
        float z;
        if (!Floor(bot, endpoint, z)) return false;
        PathFinder finder(bot); finder.setPathLengthLimit(80);
        if (!finder.calculate(endpoint.x, endpoint.y, z) || !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT))) return false;
        auto points = finder.getPath();
        if (points.size() < 2 || PP::Length(PP::Point{points.back().x, points.back().y} - endpoint) > 1) return false;
        auto previous = Point(bot);
        // MMap may bend a safe requested segment into a hazard. Validate the
        // returned spline, including floor height, before replacing movement.
        for (size_t i = 1; i < points.size(); ++i)
        {
            auto a = points[i - 1], b = points[i];
            int samples = std::max(1, int(std::ceil((b - a).length() * 2)));
            for (int j = 1; j <= samples; ++j)
            {
                auto p = a + (b - a) * (float(j) / samples); float ground;
                PP::Point next{p.x, p.y};
                if (!Floor(bot, next, ground) || std::abs(ground - p.z) > 1.5f ||
                    !PP::SegmentSafe(s, previous, next, true)) return false;
                previous = next;
            }
        }
        ai->InterruptSpell();
        bot->GetMotionMaster()->Clear(); bot->StopMoving();
        Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false);
        if (!init.Launch()) return false;
        plan.valid = true; plan.launched = now; plan.goal = found ? goal : endpoint; plan.path.clear();
        for (auto const& p : points) plan.path.push_back({p.x, p.y});
        value->Set(plan);
        GroupBotTrace::LogCcGate(ai, "prince_move", "reason=" + plan.reason + ";x=" + std::to_string(endpoint.x) +
            ";y=" + std::to_string(endpoint.y) + ";phase=" + std::to_string(f.phase) + ";result=validated_move");
        return true;
    };
    // Before:
    // if (found)
    // Route only knows the 85-yard disk. With ApproachMove closed it stepped
    // the stranded ranged away from Prince into the south-west wall (31 Oct
    // 2026). Only danger and the tank still use it; the others wait to cross.
    if (found && (danger || bot == f.tank))
    {
        auto route = PP::Route(s, Point(bot), goal);
        if (route.size() > 1)
        {
            PP::Point d = route[1] - Point(bot);
            if (launch(Point(bot) + PP::Normal(d) * std::min(8.0f, PP::Length(d)))) return true;
        }
    }
    // A fully safe end may be temporarily unreachable. Permit a validated
    // outward step that improves danger without entering another hazard.
    if (danger)
        for (int i = 0; i < 32; ++i)
        {
            float a = i * PP::PI / 16;
            PP::Point p = Point(bot) + PP::Point{std::cos(a), std::sin(a)} * 6;
            if (!PP::SegmentSafe(s, Point(bot), p, true)) continue;
            float before = PP::FireRisk(s, Point(bot)), after = PP::FireRisk(s, p);
            if (s.evacuate) { before += std::max(0.0f, PP::NOVA_SAFE - PP::Length(Point(bot) - s.boss)); after += std::max(0.0f, PP::NOVA_SAFE - PP::Length(p - s.boss)); }
            if (after + 0.5f < before && launch(p)) return true;
        }
    // Strict routes are closed (second infernal, Nova ring or terrace edge):
    // scan the whole free area and accept a budgeted fire crossing.
    if (danger && !burning && EmergencyEscape(ai, f, escape)) return true;
    old = value->Get();
    // A burning player keeps any motion it has; stopping would freeze it in fire.
    if (!burning && old.valid && bot->IsMoving() && !old.path.empty() && !PP::SegmentSafe(s, Point(bot), old.path.back(), true))
    { bot->GetMotionMaster()->Clear(); bot->StopMoving(); }
    old.valid = false; value->Set(old);
    GroupBotTrace::LogCcGate(ai, "prince_move", "reason=no_safe_navigable_route;result=blocked");
    return false;
}
int Karazhan::PrinceHealingPriority(PlayerbotAI* ai, Unit const* target)
{
    auto f = GetPrinceEncounter(ai); if (!f.active || !target) return 0;
    bool axe = false;
    for (Unit* u : f.axes) if (u->GetVictim() == target) axe = true;
    return PP::HealPriority(target->GetHealthPercent(), target->HasAura(SPELL_PRINCE_ENFEEBLE), target == f.tank,
        f.phase, axe, target->HasAura(SPELL_PRINCE_AMPLIFY));
}
Unit* Karazhan::GetPrinceHealTarget(PlayerbotAI* ai)
{
    auto f = GetPrinceEncounter(ai);
    if (!f.active || !PlayerbotAI::IsHeal(ai->GetBot())) return nullptr;
    Unit* best = nullptr; int priority = 0;
    for (Player* p : Members(ai))
    {
        if (p->HasAura(SPELL_PRINCE_ENFEEBLE) || p->GetHealthPercent() >= 90 ||
            ai->GetBot()->GetDistance(p) > ai->GetRange("heal") || !ai->GetBot()->IsWithinLOSInMap(p)) continue;
        int score = PrinceHealingPriority(ai, p);
        if (score > priority || (score == priority && score > 0 && (!best || p->GetHealthPercent() < best->GetHealthPercent())))
        { priority = score; best = p; }
    }
    return best;
}
Player* Karazhan::GetPrinceDispelTarget(PlayerbotAI* ai)
{
    if (!GetPrinceEncounter(ai).active) return nullptr;
    for (Player* p : Members(ai))
        if (!p->HasAura(SPELL_PRINCE_ENFEEBLE) && (p->HasAura(SPELL_PRINCE_PAIN_1) || p->HasAura(SPELL_PRINCE_PAIN_3)) &&
            ai->GetBot()->GetDistance(p) < 30 && ai->GetBot()->IsWithinLOSInMap(p)) return p;
    // Amplify/Sunder/Enfeeble have Dispel=0 locally. Never waste dispels on them.
    return nullptr;
}
std::string Karazhan::GetPrinceDefensiveSpell(PlayerbotAI* ai)
{
    auto f = GetPrinceEncounter(ai); Player* bot = ai->GetBot();
    if (!f.active || bot->HasAura(SPELL_PRINCE_ENFEEBLE)) return "";
    bool tank = bot == f.tank && f.boss->GetVictim() == bot;
    bool axe = false; for (Unit* u : f.axes) if (u->GetVictim() == bot) axe = true;
    std::vector<std::string> spells;
    if (tank && f.phase == 2)
    {
        if (bot->GetHealthPercent() < 40) spells = {"shield wall", "last stand", "barkskin"};
        else if (bot->GetHealthPercent() < 70) spells = {"barkskin", "shield block", "holy shield"};
        else spells = {"shield block", "holy shield"};
    }
    else if ((axe || bot->HasAura(SPELL_PRINCE_AMPLIFY)) && bot->GetHealthPercent() < 50) spells = {"barkskin", "evasion"};
    for (std::string const& spell : spells)
        if (!ai->HasAura(spell, bot) && ai->CanCastSpell(spell, bot, 0)) return spell;
    return "";
}
bool Karazhan::PrincePetNeedsRecall(PlayerbotAI* ai)
{
    auto f = GetPrinceEncounter(ai); Pet* pet = ai->GetBot()->GetPet();
    if (!f.active || !pet || !pet->IsAlive()) return false;
    return (pet->GetVictim() && pet->GetVictim() != f.boss) || PP::FireRisk(f.scene, Point(pet)) > 0.03f ||
        PP::FireRisk(f.scene, Point(f.boss)) > 0.03f ||
        !PP::SegmentSafe(f.scene, Point(pet), Point(f.boss), false) || !GetPrinceTarget(ai);
}
void Karazhan::PrinceRecallPet(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot(); Pet* pet = bot->GetPet(); if (!pet) return;
    pet->AttackStop();
    WorldPacket passive(CMSG_PET_ACTION);
    passive << pet->GetObjectGuid() << uint32((ACT_REACTION << 24) | REACT_PASSIVE) << uint64(0);
    bot->GetSession()->HandlePetAction(passive);
    WorldPacket follow(CMSG_PET_ACTION);
    follow << pet->GetObjectGuid() << uint32((ACT_COMMAND << 24) | COMMAND_FOLLOW) << uint64(0);
    bot->GetSession()->HandlePetAction(follow);
}
