
#include "playerbot/playerbot.h"
#include "MechanarDungeonActions.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/ServerFacade.h"
#include "MotionGenerators/PathFinder.h"
#include "Maps/GridMap.h"
#include "playerbot/strategy/generic/MechanarDungeonHelpers.h"

using namespace ai;
using namespace ai::Mechanar;

namespace
{
    // Radial step to a ring distance from Pathaleon (outward when inside,
    // inward when outside), validated by pathfinder/LoS/floor. Shared by the
    // explosion escape (ring 33) and the distance keeper (ring 29). Returns
    // the first passing fan candidate, preferring the direct radial line.
    bool FindPathaleonRingStep(PlayerbotAI* ai, float ringDistance, float& outX, float& outY, float& outZ)
    {
        Player* bot = ai->GetBot();
        Unit* boss = Mechanar::FindPathaleon(ai);
        if (!bot || !boss)
            return false;
        float bx = boss->GetPositionX(), by = boss->GetPositionY();
        float cx = bot->GetPositionX(), cy = bot->GetPositionY();
        float dx = cx - bx, dy = cy - by;
        float length = std::sqrt(dx * dx + dy * dy);
        float baseAngle = length > 0.01f ? std::atan2(dy, dx) : 0.0f;
        float current = bot->GetDistance(boss);
        float desired = baseAngle + (current < ringDistance ? 0.0f : M_PI_F);
        static constexpr float fan[] = { 0.0f, 1.0f, -1.0f, 2.0f, -2.0f, 3.0f, -3.0f, 4.0f };
        float step = std::min(14.0f, std::max(3.0f, std::fabs(ringDistance - current) + 1.5f));
        for (float fanStep : fan)
        {
            float angle = desired + fanStep * (M_PI_F / 8.0f);
            float x = cx + std::cos(angle) * step;
            float y = cy + std::sin(angle) * step;
            float z = bot->GetPositionZ();
            bot->UpdateAllowedPositionZ(x, y, z);
            if (!std::isfinite(z) || !bot->IsWithinLOS(x, y, z, true))
                continue;
            PathFinder path(bot);
            path.setPathLengthLimit(step + 7.0f);
            if (!path.calculate(x, y, z) || !(path.getPathType() & PATHFIND_NORMAL) ||
                (path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH)))
                continue;
            auto const& points = path.getPath();
            if (points.size() < 2 || Kiting::Distance({points.back().x, points.back().y}, {x, y}) > 1.5f)
                continue;
            outX = x; outY = y; outZ = z;
            return true;
        }
        return false;
    }
}

bool NethermancerSepethreaDisableFightStrategyAction::Execute(Event& event)
{
    ClearSepethreaRoute(ai);
    if (ai::Action* action=ai->GetAiObjectContext()->GetAction("move away from raging flames")) action->Reset();
    return ChangeAllStrategyAction::Execute(event);
}

bool SepethreaFocusBossAction::isUseful()
{
    Unit* boss = FindSepethrea(ai);
    return bot->IsAlive() && !ai->IsHeal(bot) && boss && boss->IsInCombat() &&
        (AI_VALUE(Unit*, "current target") != boss || bot->GetVictim() != boss);
}

bool SepethreaFocusBossAction::Execute(Event&)
{
    Unit* boss = FindSepethrea(ai);
    if (!isUseful() || !boss) return false;
    // Attack acquires the target/pet target without issuing a chase. The encounter
    // owns movement separately, even when the bot enters combat while fixated.
    bool attacked = Attack(ai->GetMaster(),boss);
    GroupBotTrace::LogCcGate(ai,"sepethrea_target",attacked ? "result=boss_acquired" : "result=acquire_failed");
    return attacked;
}

uint32 SepethreaInstantDamageAction::SelectSpell()
{
    if (!bot->IsAlive() || bot->getClass()!=CLASS_WARLOCK || bot->HasGCD(nullptr) || bot->IsNonMeleeSpellCasted(true)) return 0;
    Unit* boss=FindSepethrea(ai);
    if (!boss || !boss->IsInCombat()) return 0;
    for (char const* name : {"curse of agony", "siphon life", "corruption"})
    {
        uint32 id=AI_VALUE2(uint32,"spell id",name);
        SpellEntry const* info=sServerFacade.LookupSpellInfo(id);
        if (!info || !bot->HasSpell(id) || GetSpellCastTime(info,bot)>0) continue;
        if (ai->GetAura(name,boss,true)) continue; // Do not clip the final, strongest Agony ticks.
        if (ai->CanCastSpell(id,boss,EFFECT_MASK_ALL)) return id;
    }
    return 0;
}

bool SepethreaInstantDamageAction::isUseful() { return SelectSpell()!=0; }
bool SepethreaInstantDamageAction::Execute(Event&)
{
    uint32 id=SelectSpell();
    Unit* boss=FindSepethrea(ai);
    if (!id || !boss) return false;
    uint32 duration=sPlayerbotAIConfig.globalCoolDown;
    bool moving=bot->IsMoving();
    bool cast=ai->CastSpell(id,boss,nullptr,false,&duration);
    if (cast) SetDuration(duration);
    std::ostringstream trace;
    trace << "result=" << (cast ? "cast" : "cast_failed") << ";spell=" << id
        << ";moving_before=" << moving << ";moving_after=" << bot->IsMoving();
    GroupBotTrace::LogCcGate(ai,"sepethrea_instant",trace.str());
    return cast;
}

void RagingFlamesMoveAwayAction::Reset()
{
    ClearSepethreaRoute(ai);
    lastCheck=lastAttempt=0;
    useful=false;
}

bool RagingFlamesMoveAwayAction::isUseful()
{
    if (!bot->IsAlive() || !bot->IsInWorld() || bot->GetMapId()!=MAP_MECHANAR) { Reset(); return false; }
    uint32 now=WorldTimer::getMSTime();
    if (lastCheck && WorldTimer::getMSTimeDiff(lastCheck,now)<200) return useful;
    lastCheck=now;
    useful=false;
    auto frame=ReadSepethreaFrame(ai);
    if (frame.boss.IsEmpty()) { Reset(); return false; }
    if (!SepethreaNeedsMovement(ai,frame))
    {
        // A protected spline can stop for a verified burn/healing window.
        useful=frame.stationaryFlames && bot->IsMoving() &&
            Kiting::CastWindow({bot->GetPositionX(),bot->GetPositionY()},frame.dangers)>3.5f;
        return useful;
    }
    float window=Kiting::CastWindow({bot->GetPositionX(),bot->GetPositionY()},frame.dangers);
    Spell* spell=bot->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    if (!spell) spell=bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
    if (spell && Kiting::CanFinishCast(window,spell->GetCastedTime()/1000.0f) &&
        (ai->IsHeal(bot) || !frame.pursued)) return false;
    // No blind commitment: current phase, traffic and fire are checked every time.
    if (SepethreaRouteStillSafe(ai,frame)) return false;
    // Bound failed-search/recovery replans while leaving ordinary instant actions free.
    if (lastAttempt && WorldTimer::getMSTimeDiff(lastAttempt,now)<300) return false;
    useful=true;
    return true;
}

bool RagingFlamesMoveAwayAction::Execute(Event&)
{
    lastCheck=0;
    if (!isUseful() || !ai->CanMove()) return false;
    auto frame=ReadSepethreaFrame(ai);
    if (frame.boss.IsEmpty()) return false;
    lastAttempt=WorldTimer::getMSTime();
    if (!SepethreaNeedsMovement(ai,frame))
    {
        ai->StopMoving();
        ClearSepethreaRoute(ai);
        useful=false;
        SetDuration(sPlayerbotAIConfig.reactDelay);
        GroupBotTrace::LogCcGate(ai,"sepethrea_route","result=burn_window;flames="+frame.flameTrace);
        return true;
    }
    auto route=PlanSepethreaRoute(ai,frame);
    uint32 planMs=WorldTimer::getMSTimeDiff(lastAttempt,WorldTimer::getMSTime());
    if (route.points.size()<2)
    {
        GroupBotTrace::LogCcGate(ai,"sepethrea_route","result=no_geometry_route;flames="+frame.flameTrace);
        return false;
    }
    // Dispatch exactly the navmesh path we evaluated; do not ask MoveTo to generate
    // a different path to the same endpoint through the fire.
    if (bot->IsNonMeleeSpellCasted(true)) ai->InterruptSpell();
    UpdateMovementState();
    context->GetValue<LastMovement&>("last movement")->Get().clear();
    std::vector<G3D::Vector3> points;
    for (auto const& point : route.points) points.emplace_back(point.x,point.y,point.z);
    bot->GetMotionMaster()->Clear(false,true);
    bot->GetMotionMaster()->MovePath(points,FORCED_MOVEMENT_RUN,false,false);
    RememberSepethreaRoute(ai,frame,route);
    SetDuration(sPlayerbotAIConfig.reactDelay);
    useful=false;
    std::ostringstream trace;
    trace << "result=" << (route.evaluation.exposure<1 ? "safe_route" : "emergency_route")
        << ";chased=" << frame.chased << ";pursued=" << frame.pursued
        << ";stationary=" << frame.stationaryFlames << ";flames=" << frame.flameTrace
        << ";x=" << bot->GetPositionX() << ";y=" << bot->GetPositionY()
        << ";dest_x=" << route.points.back().x << ";dest_y=" << route.points.back().y
        << ";clearance=" << route.evaluation.clearance << ";arrival_clearance=" << route.evaluation.endClearance
        << ";exposure=" << route.evaluation.exposure << ";traffic=" << route.evaluation.collision
        << ";plan_ms=" << planMs << ";geometry_queries=" << route.geometryQueries
        << ";cast_window=" << Kiting::CastWindow({bot->GetPositionX(),bot->GetPositionY()},frame.dangers);
    trace << ";route=";
    for (auto const& point : route.points) trace << point.x << ',' << point.y << ',' << point.z << '|';
    GroupBotTrace::LogCcGate(ai,"sepethrea_route",trace.str());
    return true;
}

bool PathaleonExplosionEscapeAction::isUseful()
{
    if (!bot->IsAlive() || !bot->IsInWorld() || bot->GetMapId() != MAP_MECHANAR)
        return false;
    if (!ai->HasStrategy("pathaleon the calculator", BotState::BOT_STATE_COMBAT))
        return false;
    if (!Mechanar::IsPathaleonKiter(ai) || !Mechanar::PathaleonExplosionCasting(ai))
        return false;
    Unit* boss = Mechanar::FindPathaleon(ai);
    return boss && bot->GetDistance(boss) < PATHALEON_EXPLOSION_SAFE_DISTANCE - 1.0f;
}

bool PathaleonExplosionEscapeAction::Execute(Event&)
{
    float x, y, z;
    if (!FindPathaleonRingStep(ai, PATHALEON_EXPLOSION_SAFE_DISTANCE, x, y, z) || !ai->CanMove())
        return false;
    bool interrupted = bot->IsNonMeleeSpellCasted(true);
    if (interrupted)
        ai->InterruptSpell();
    context->GetValue<LastMovement&>("last movement")->Get().clear();
    bool moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    if (moved)
        SetDuration(sPlayerbotAIConfig.reactDelay);
    std::ostringstream trace;
    trace << "result=" << (moved ? "explosion_moving" : "explosion_move_failed")
        << ";dest_x=" << x << ";dest_y=" << y << ";dest_z=" << z
        << ";interrupted=" << interrupted;
    GroupBotTrace::LogCcGate(ai, "pathaleon_route", trace.str());
    return moved;
}

bool PathaleonDistanceAction::isUseful()
{
    if (!bot->IsAlive() || !bot->IsInWorld() || bot->GetMapId() != MAP_MECHANAR)
        return false;
    if (!ai->HasStrategy("pathaleon the calculator", BotState::BOT_STATE_COMBAT))
        return false;
    if (!Mechanar::IsPathaleonKiter(ai) || Mechanar::PathaleonExplosionCasting(ai))
        return false;
    Unit* boss = Mechanar::FindPathaleon(ai);
    if (!boss)
        return false;
    float distance = bot->GetDistance(boss);
    return distance < PATHALEON_RING_INNER || distance > PATHALEON_RING_OUTER;
}

bool PathaleonDistanceAction::Execute(Event&)
{
    float x, y, z;
    if (!FindPathaleonRingStep(ai, PATHALEON_RING_REST, x, y, z) || !ai->CanMove())
        return false;
    context->GetValue<LastMovement&>("last movement")->Get().clear();
    bool moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    if (moved)
        SetDuration(sPlayerbotAIConfig.reactDelay);
    std::ostringstream trace;
    trace << "result=" << (moved ? "distance_moving" : "distance_move_failed")
        << ";dest_x=" << x << ";dest_y=" << y << ";dest_z=" << z;
    GroupBotTrace::LogCcGate(ai, "pathaleon_route", trace.str());
    return moved;
}

bool SepethreaHealerSupportAction::SelectSpell(ObjectGuid& targetGuid, uint32& spellId)
{
    if (!bot->IsAlive() || bot->getClass() != CLASS_PRIEST || !ai->IsHeal(bot) ||
        bot->GetMapId() != MAP_MECHANAR || bot->IsNonMeleeSpellCasted(true) || bot->HasGCD(nullptr)) return false;
    Unit* boss = FindSepethrea(ai);
    Group* group = bot->GetGroup();
    if (!boss || !group || bot->GetDistance(boss) > 45.0f) return false;
    bool fighting = boss->IsInCombat();
    auto frame = fighting ? ReadSepethreaFrame(ai) : SepethreaFrame{};
    // Preparation requires a ready, idle healer; never interrupt eating/drinking/travel.
    if (!fighting && (bot->IsInCombat() || bot->IsMoving() || !bot->IsStandState() ||
        bot->GetPower(POWER_MANA) < bot->GetMaxPower(POWER_MANA) / 2)) return false;
    float best = -1;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || !member->IsAlive() || !member->IsInMap(bot)) continue;
        bool tank = PlayerbotAI::IsTank(member);
        bool carrier = std::find(frame.carriers.begin(), frame.carriers.end(), member->GetObjectGuid()) != frame.carriers.end();
        if (!fighting && !tank) continue;
        if (fighting && !tank && !carrier && member->GetHealthPercent() > 75.0f && !member->HasAura(35250)) continue;
        float urgency = 100.0f - member->GetHealthPercent() + (tank ? 25.0f : 0.0f) + (carrier ? 30.0f : 0.0f);
        if (member==bot && frame.chased) urgency += 35.0f; // Protect the healer before multiple pursuers make contact.
        char const* spells[] = {"dispel magic", "power word: shield", "renew", "prayer of mending", "flash heal"};
        for (char const* name : spells)
        {
            if (std::string(name) == "dispel magic" && !member->HasAura(35250)) continue;
            if (std::string(name) == "power word: shield" &&
                (!fighting || (!carrier && member->GetHealthPercent() > 45.0f) || member->HasAura(6788))) continue;
            if (std::string(name) == "flash heal" &&
                (!fighting || member->GetHealthPercent() > 65.0f)) continue;
            uint32 id = context->GetValue<uint32>("spell id", name)->Get();
            SpellEntry const* info = sServerFacade.LookupSpellInfo(id);
            if (!info || !bot->HasSpell(id)) continue;
            if (std::string(name) != "flash heal" && std::string(name) != "dispel magic" &&
                (member->HasAura(id) || (std::string(name) == "prayer of mending" && member->HasAura(41635)))) continue;
            if (GetSpellCastTime(info, bot)>0 && frame.pursued) continue;
            if (GetSpellCastTime(info, bot) > 0 && !Kiting::CanFinishCast(
                Kiting::CastWindow({bot->GetPositionX(), bot->GetPositionY()}, frame.dangers), GetSpellCastTime(info, bot) / 1000.0f)) continue;
            if (!ai->CanCastSpell(id, member, EFFECT_MASK_ALL)) continue;
            // First legal spell in the priority list for this member.
            if (urgency > best) { best = urgency; spellId = id; targetGuid = member->GetObjectGuid(); }
            break;
        }
    }
    return best >= 0;
}

bool SepethreaHealerSupportAction::isUseful()
{
    ObjectGuid target; uint32 spell = 0;
    return SelectSpell(target, spell);
}

bool SepethreaHealerSupportAction::Execute(Event&)
{
    ObjectGuid guid; uint32 id = 0;
    if (!SelectSpell(guid, id)) return false;
    Unit* target = ai->GetUnit(guid);
    if (!target) return false;
    uint32 duration = sPlayerbotAIConfig.globalCoolDown;
    bool cast = ai->CastSpell(id, target, nullptr, false, &duration);
    if (cast) SetDuration(duration);
    std::ostringstream trace;
    trace << "result=" << (cast ? "cast" : "cast_failed") << ";spell=" << id << ";target=" << target->GetName()
        << ";target_health=" << target->GetHealthPercent() << ";distance=" << bot->GetDistance(target)
        << ";los=" << bot->IsWithinLOSInMap(target) << ";moving=" << bot->IsMoving();
    GroupBotTrace::LogCcGate(ai, "sepethrea_healing", trace.str());
    return cast;
}
bool CapacitusSeparatePolarityAction::Execute(Event&)
{
    Player* opposite = FindNearbyOppositePolarity(ai);
    if (!opposite)
        return false;

    float dx = bot->GetPositionX() - opposite->GetPositionX();
    float dy = bot->GetPositionY() - opposite->GetPositionY();
    float length = std::sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        float const angle = frand(0.0f, M_PI_F * 2.0f);
        dx = std::cos(angle);
        dy = std::sin(angle);
        length = 1.0f;
    }

    float const x = opposite->GetPositionX() + dx / length * POLARITY_SAFE_DISTANCE;
    float const y = opposite->GetPositionY() + dy / length * POLARITY_SAFE_DISTANCE;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);
    ai->InterruptSpell();
    return MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
}

bool CapacitusStopReflectedCastAction::Execute(Event&)
{
    if (!IsCapacitusReflectingMagic(ai) || !bot->IsNonMeleeSpellCasted(true))
        return false;

    ai->InterruptSpell();
    return true;
}
