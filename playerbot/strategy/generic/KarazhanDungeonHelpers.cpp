#include "playerbot/playerbot.h"
#include "KarazhanDungeonHelpers.h"
#include "AttumenPolicy.h"
#include "MaidenPolicy.h"
#include "CuratorPolicy.h"
#include "AranPolicy.h"
#include "ArcaneWatchmanPolicy.h"
#include "OfftankStrategy.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/strategy/values/PossibleTargetsValue.h"
#include "playerbot/strategy/values/TargetValue.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Spells/SpellMgr.h"
#include "Entities/DynamicObject.h"
#include "playerbot/GroupBotTrace.h"
#include "MotionGenerators/PathFinder.h"
#include "Maps/GridMap.h"
#include "Movement/MoveSpline.h"
#include "Movement/MoveSplineInit.h"
#include "Spells/SpellAuras.h"

using namespace ai;
using namespace ai::Karazhan;

namespace
{
    bool AranCasting(Unit* unit, uint32 id)
    {
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* spell = unit->GetCurrentSpell(type))
                if (spell->m_spellInfo->Id == id) return true;
        return false;
    }
    bool AranDeadline(uint32 deadline, uint32 now) { return deadline && int32(deadline - now) > 0; }
    class AranFieldCheck
    {
    public:
        AranFieldCheck(Unit* boss, std::vector<ObjectGuid> const& carriers) : boss(boss), carriers(carriers) {}
        WorldObject const& GetFocusObject() const { return *boss; }
        bool operator()(DynamicObject* field)
        {
            if (!field || !field->GetDuration()) return false;
            if (field->GetSpellId() == SPELL_ARAN_WREATH_FIELD) return field->GetCasterGuid() == boss->GetObjectGuid();
            // Before 2026-10-14 only Aran-owned patches counted. The periodic
            // trigger is cast by the 17161 carrier itself (Aura::CastTriggeredSpell),
            // so every live patch was ignored and bots stood/walked in them.
            return field->GetSpellId() == SPELL_ARAN_BLIZZARD && (field->GetCasterGuid() == boss->GetObjectGuid() ||
                std::find(carriers.begin(), carriers.end(), field->GetCasterGuid()) != carriers.end());
        }
    private:
        Unit* boss;
        std::vector<ObjectGuid> const& carriers;
    };
    // Live patches and forecast pulses landing within `maxEta` seconds.
    bool AranBlizzardAt(AranEncounter const& fight, float x, float y, float z, float margin, float maxEta = AranPolicy::ESCAPE_ETA)
    {
        for (AranHazard const& hazard : fight.blizzards)
            if (hazard.eta <= maxEta && std::fabs(z - hazard.z) < 4.0f && std::hypot(x - hazard.x, y - hazard.y) < hazard.radius + margin)
                return true;
        return false;
    }
    // Seconds until the spot is covered (0 = live patch), up to the horizon.
    float AranBlizzardClearFor(AranEncounter const& fight, float x, float y, float z, float margin)
    {
        float clear = AranPolicy::CLEAR_HORIZON;
        for (AranHazard const& hazard : fight.blizzards)
            if (std::fabs(z - hazard.z) < 4.0f && std::hypot(x - hazard.x, y - hazard.y) < hazard.radius + margin)
                clear = std::min(clear, hazard.eta);
        return clear;
    }
    // What decides where the carrier's next patches land (see AranPolicy):
    // the unit it faces (its threat target), its travel sense and the next tick.
    struct AranCarrierMotion { Unit* face = nullptr; float sense = -1.0f, nextEta = AranPolicy::PULSE_S; };
    AranCarrierMotion GetAranCarrierMotion(Unit* carrier, std::list<Unit*> const& units)
    {
        AranCarrierMotion motion;
        if (SpellAuraHolder* holder = carrier->GetSpellAuraHolder(29952))
            motion.nextEta = AranPolicy::NextPulseEta(holder->GetAuraMaxDuration(), holder->GetAuraDuration());
        // Unit::SelectHostileTarget turns the carrier to its threat list's current
        // victim (SetInFront) without making it a melee victim, so GetVictim() and
        // the selection can be empty or stale. Trust a candidate only when the
        // carrier's orientation points at it (AranPolicy::FacesToward).
        float const cx = carrier->GetPositionX(), cy = carrier->GetPositionY(), o = carrier->GetOrientation();
        auto usable = [&](Unit* unit)
        {
            return unit && unit != carrier && unit->IsAlive() && unit->IsInWorld() && unit->GetMap() == carrier->GetMap();
        };
        Unit* threat = nullptr;
        if (HostileReference* ref = carrier->getThreatManager().getCurrentVictim()) threat = ref->getTarget();
        for (Unit* candidate : { threat, carrier->GetVictim(), carrier->GetTarget() })
            if (usable(candidate) && AranPolicy::FacesToward(cx, cy, o, candidate->GetPositionX(), candidate->GetPositionY()))
            {
                motion.face = candidate;
                break;
            }
        // Otherwise the player the orientation points at most closely.
        if (!motion.face)
        {
            float best = AranPolicy::FACE_TOLERANCE;
            for (Unit* unit : units)
                if (usable(unit) && unit->IsPlayer())
                {
                    float const gap = AranPolicy::FacingError(cx, cy, o, unit->GetPositionX(), unit->GetPositionY());
                    if (gap >= 0.0f && gap <= best) { best = gap; motion.face = unit; }
                }
        }
        // Orientation tracks the threat target, so the travel sense comes from
        // the spline (both live pulls ran clockwise: the fallback).
        if (!carrier->movespline->Finalized())
        {
            auto const dest = carrier->movespline->FinalDestination();
            if (std::hypot(dest.x - carrier->GetPositionX(), dest.y - carrier->GetPositionY()) > 0.5f)
                motion.sense = AranPolicy::TravelSense(ARAN_CENTER_X, ARAN_CENTER_Y, carrier->GetPositionX(), carrier->GetPositionY(),
                    dest.x - carrier->GetPositionX(), dest.y - carrier->GetPositionY());
        }
        return motion;
    }
}

AranEncounter Karazhan::GetAranEncounter(PlayerbotAI* ai)
{
    AranEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || !bot->IsInWorld() || bot->GetMapId() != MAP_KARAZHAN || !bot->GetGroup()) return fight;
    auto value = ai->GetAiObjectContext()->GetValue<AranState>("aran state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 100)
    {
        state.boss = ObjectGuid(); state.elementals.clear(); state.blizzards.clear(); state.blizzardFace = ObjectGuid();
        std::list<Unit*> units;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, 100.0f);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, 100.0f);
        for (Unit* unit : units)
        {
            if (!unit || !unit->IsAlive() || !unit->IsInWorld() || unit->GetMap() != bot->GetMap()) continue;
            if (unit->GetEntry() == NPC_ARAN && IsGroupEngagedAoeTarget(ai, unit)) state.boss = unit->GetObjectGuid();
            if (unit->GetEntry() == NPC_ARAN_ELEMENTAL && IsGroupEngagedAoeTarget(ai, unit)) state.elementals.push_back(unit->GetObjectGuid());
        }
        if (Unit* boss = state.boss ? ai->GetUnit(state.boss) : nullptr)
        {
            std::vector<ObjectGuid> carriers;
            for (Unit* carrier : units)
                if (carrier->GetEntry() == NPC_ARAN_BLIZZARD) carriers.push_back(carrier->GetObjectGuid());
            DynamicObjectList fields;
            AranFieldCheck fieldCheck(boss, carriers);
            MaNGOS::DynamicObjectListSearcher<AranFieldCheck> fieldSearcher(fields, fieldCheck);
            Cell::VisitAllObjects(boss, fieldSearcher, 100.0f);
            for (DynamicObject* field : fields)
            {
                if (field->GetSpellId() == SPELL_ARAN_WREATH_FIELD)
                {
                    uint32 const until = now + field->GetDuration() + 300;
                    if (!AranDeadline(state.freezeUntil, now) || int32(until - state.freezeUntil) > 0) state.freezeUntil = until;
                }
                else state.blizzards.push_back({field->GetPositionX(), field->GetPositionY(), field->GetPositionZ(), field->GetRadius(), 0.0f, true});
            }
            for (Unit* carrier : units)
                if (carrier->GetEntry() == NPC_ARAN_BLIZZARD && carrier->HasAura(29952))
                {
                    // A pulse ticking now lands exactly here: behind the carrier's
                    // current orientation, as Spell::SetTargetMap computes it.
                    Position next;
                    carrier->GetFirstCollisionPosition(next, AranPolicy::BLIZZARD_BACK, carrier->GetOrientation() + M_PI_F);
                    state.blizzards.push_back({next.x, next.y, next.z, AranPolicy::BLIZZARD_RADIUS, 0.0f});
                    // The carrier keeps circling while facing its threat target:
                    // forecast the next ticks on the far side of that target.
                    AranCarrierMotion const motion = GetAranCarrierMotion(carrier, units);
                    state.blizzardFace = motion.face ? motion.face->GetObjectGuid() : ObjectGuid();
                    std::vector<AranPolicy::Pulse> const pulses = motion.face ?
                        AranPolicy::ForecastFacing(ARAN_CENTER_X, ARAN_CENTER_Y, carrier->GetPositionX(), carrier->GetPositionY(),
                            motion.sense, carrier->GetSpeed(MOVE_WALK), motion.face->GetPositionX(), motion.face->GetPositionY(), motion.nextEta) :
                        AranPolicy::Forecast(ARAN_CENTER_X, ARAN_CENTER_Y, carrier->GetPositionX(), carrier->GetPositionY(),
                            carrier->GetOrientation(), carrier->GetSpeed(MOVE_WALK), motion.nextEta);
                    for (AranPolicy::Pulse const& pulse : pulses)
                        state.blizzards.push_back({pulse.x, pulse.y, next.z, AranPolicy::BLIZZARD_RADIUS, pulse.eta});
                }
        }
        std::sort(state.elementals.begin(), state.elementals.end());
        state.scanned = now;
        value->Set(state);
    }
    Unit* boss = state.boss ? ai->GetUnit(state.boss) : nullptr;
    if (!boss || !boss->IsAlive() || !boss->IsInWorld() || boss->GetMap() != bot->GetMap() || !IsGroupEngagedAoeTarget(ai, boss)) return fight;
    fight.boss = boss; fight.active = true; fight.blizzards = state.blizzards;
    fight.blizzardFace = state.blizzardFace ? ai->GetUnit(state.blizzardFace) : nullptr;
    for (ObjectGuid guid : state.elementals)
        if (Unit* add = ai->GetUnit(guid))
            if (add->IsAlive() && add->IsInWorld() && add->GetMap() == bot->GetMap() && add->IsWithinDistInMap(boss, 70.0f)) fight.elementals.push_back(add);
    fight.wreath = AranCasting(boss, SPELL_ARAN_WREATH) || AranDeadline(state.freezeUntil, now);
    // A bot entering mid-Wreath may see an aura before the next grid scan.
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->getSource())
            if (member->IsAlive() && member->IsInWorld() && member->GetMap() == bot->GetMap() && member->HasAura(SPELL_ARAN_WREATH_FIELD)) fight.wreath = true;
    fight.explosion = AranCasting(boss, SPELL_ARAN_EXPLOSION);
    bool const polymorph = AranCasting(boss, 29963);
    if (polymorph && !state.polymorphSeen) state.drinkUntil = now + 12000;
    state.polymorphSeen = polymorph;
    if (AranCasting(boss, 29978)) state.drinkUntil = now + 750;
    fight.drinking = boss->HasAura(30024) || AranCasting(boss, 29975) || polymorph || AranDeadline(state.drinkUntil, now);
    fight.braceSoon = AranPolicy::BraceBeforePolymorph(boss->GetPowerPercent(), state.drinkUntil != 0);
    value->Set(state);
    return fight;
}

bool Karazhan::AranControlled(Unit* unit)
{
    return unit && (unit->HasAuraType(SPELL_AURA_SCHOOL_IMMUNITY) || unit->HasAuraType(SPELL_AURA_MOD_FEAR) ||
        unit->HasAuraType(SPELL_AURA_MOD_CONFUSE) || unit->HasAuraType(SPELL_AURA_MOD_STUN));
}

Unit* Karazhan::GetAranBanishTarget(PlayerbotAI* ai)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active || fight.elementals.size() < 2) return nullptr;
    std::vector<Player*> locks;
    for (GroupReference* ref = ai->GetBot()->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->getSource())
            if (member->IsAlive() && member->IsInWorld() && member->GetMap() == ai->GetBot()->GetMap() &&
                member->getClass() == CLASS_WARLOCK && member->IsWithinDistInMap(fight.boss, 60.0f) && member->GetPlayerbotAI() &&
                member->GetPlayerbotAI()->GetAiObjectContext()->GetValue<uint32>("spell id", "banish")->Get()) locks.push_back(member);
    std::sort(locks.begin(), locks.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
    // Keep at least one add available to kill. A third/fourth lock burns adds.
    size_t const controllers = std::min(size_t(2), std::min(locks.size(), fight.elementals.size() - 1));
    for (size_t i = 0; i < controllers; ++i)
        if (locks[i] == ai->GetBot())
        {
            // An unreachable controller must not reserve an uncontrolled add
            // indefinitely. Damage remains available until Banish can land.
            float range = 30.0f;
            ai->GetSpellRange("banish", &range);
            Unit* add = fight.elementals[i];
            return sServerFacade.GetDistance2d(ai->GetBot(), add) <= range && ai->GetBot()->IsWithinLOSInMap(add) ? add : nullptr;
        }
    return nullptr;
}

Unit* Karazhan::GetAranTarget(PlayerbotAI* ai)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active || PlayerbotAI::IsHeal(ai->GetBot())) return nullptr;
    // Tanks and melee keep pressure on Aran; ranged DPS burn the elementals.
    if (ai->IsTank(ai->GetBot()) || !ai->IsRanged(ai->GetBot()))
        return fight.drinking ? nullptr : fight.boss;
    std::vector<Unit*> reserved;
    for (GroupReference* ref = ai->GetBot()->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->getSource())
            if (member->IsAlive() && member->IsInWorld() && member->GetMap() == ai->GetBot()->GetMap() && member->GetPlayerbotAI())
                if (Unit* add = GetAranBanishTarget(member->GetPlayerbotAI())) reserved.push_back(add);
    Unit* focus = nullptr;
    bool const locked = fight.wreath || fight.explosion;
    for (Unit* add : fight.elementals)
        if (!AranControlled(add) && std::find(reserved.begin(), reserved.end(), add) == reserved.end() &&
            AranPolicy::ReachableWhileLocked(locked, sServerFacade.GetDistance2d(ai->GetBot(), add)) &&
            (!focus || add->GetHealth() < focus->GetHealth() || (add->GetHealth() == focus->GetHealth() && add->GetObjectGuid() < focus->GetObjectGuid()))) focus = add;
    return focus ? focus : (fight.drinking ? nullptr : fight.boss);
}

bool Karazhan::AranMovementLocked(PlayerbotAI* ai) { return GetAranEncounter(ai).wreath; }
bool Karazhan::AranAllowsMovement(PlayerbotAI* ai, std::string const& actionName)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active) return true;
    if (fight.wreath) return false;
    // Only encounter escape may move during Explosion, even after arrival.
    // Recheck at execution: queued alternatives can regain positive priority.
    if (actionName == "aran move") return true;
    if (fight.explosion || AranEscaping(ai)) return false;
    if (actionName == "aran position") return true;
    Unit* focus = GetAranTarget(ai);
    return focus && focus != fight.boss;
}
bool Karazhan::AranTrapped(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (bot->HasAuraType(SPELL_AURA_MOD_ROOT) || bot->HasAuraType(SPELL_AURA_MOD_STUN)) return true;
    return AranDeadline(ai->GetAiObjectContext()->GetValue<AranState>("aran state")->Get().trappedUntil, WorldTimer::getMSTime());
}
void Karazhan::AranMarkTrapped(PlayerbotAI* ai, uint32 duration)
{
    auto value = ai->GetAiObjectContext()->GetValue<AranState>("aran state");
    auto state = value->Get();
    state.trappedUntil = WorldTimer::getMSTime() + duration; state.escapeLaunched = 0; state.moveReserved = false;
    value->Set(state);
}
bool Karazhan::AranEscapeStalled(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    auto const state = ai->GetAiObjectContext()->GetValue<AranState>("aran state")->Get();
    if (!state.escapeLaunched || sServerFacade.isMoving(bot)) return false;
    float const progress = std::hypot(bot->GetPositionX() - state.escapeX, bot->GetPositionY() - state.escapeY);
    if (!AranPolicy::Stalled(progress, WorldTimer::getMSTimeDiff(state.escapeLaunched, WorldTimer::getMSTime()))) return false;
    // Hand the bot back to its normal AI (heals, defenses, immunities) instead
    // of letting a failing escape reaction own every update.
    AranMarkTrapped(ai, AranPolicy::TRAPPED_MS);
    return true;
}
void Karazhan::AranNoteEscape(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    auto value = ai->GetAiObjectContext()->GetValue<AranState>("aran state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    // Keep the original launch while it is still inside the stall window;
    // re-launching every replan would hide a bot that never moves.
    if (state.escapeLaunched && WorldTimer::getMSTimeDiff(state.escapeLaunched, now) < AranPolicy::LAUNCH_WINDOW_MS &&
        std::hypot(bot->GetPositionX() - state.escapeX, bot->GetPositionY() - state.escapeY) < AranPolicy::STALL_PROGRESS) return;
    state.escapeLaunched = now; state.escapeX = bot->GetPositionX(); state.escapeY = bot->GetPositionY();
    value->Set(state);
}
std::string Karazhan::GetAranImmunitySpell(PlayerbotAI* ai)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active || !fight.explosion) return "";
    Spell* cast = fight.boss->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    if (!cast || cast->m_spellInfo->Id != SPELL_ARAN_EXPLOSION) return "";
    Player* bot = ai->GetBot();
    float const distance = sServerFacade.GetDistance2d(bot, fight.boss);
    uint32 const remaining = cast->GetCastedTime();
    // Only a bot the Explosion will actually hit, in the last moments.
    if (distance >= AranPolicy::EXPLOSION_RADIUS + 0.5f || remaining > AranPolicy::IMMUNITY_WINDOW_MS ||
        (!AranTrapped(ai) && AranPolicy::CanOutrun(distance, bot->GetSpeed(MOVE_RUN), remaining))) return "";
    std::vector<std::string> spells;
    switch (bot->getClass())
    {
        case CLASS_MAGE: spells = {"ice block"}; break;
        case CLASS_PALADIN: spells = {"divine shield"}; break;
        case CLASS_ROGUE: spells = {"cloak of shadows"}; break;
        default: return "";
    }
    for (std::string const& name : spells)
        if (ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get() && ai->CanCastSpell(name, bot, 0))
            return name;
    return "";
}
bool Karazhan::AranEscaping(PlayerbotAI* ai)
{
    auto const fight = GetAranEncounter(ai);
    // A trapped bot (rooted, stunned or a stalled escape) is not "escaping":
    // its normal heals, attacks and defenses must keep running.
    if (!fight.active || fight.wreath || AranTrapped(ai)) return false;
    Player* bot = ai->GetBot();
    // Locked out behind the door: treated as an escape so the bot runs in, but
    // never into a live Explosion.
    if (!fight.explosion && AranPolicy::OutsideLibrary(std::hypot(bot->GetPositionX() - ARAN_CENTER_X, bot->GetPositionY() - ARAN_CENTER_Y))) return true;
    return (fight.explosion && sServerFacade.GetDistance2d(bot, fight.boss) < AranPolicy::EXPLOSION_ESCAPE) ||
        AranBlizzardAt(fight, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), AranPolicy::BLIZZARD_INSIDE);
}
// Until 2026-11-26 an escape record said only "explosion_or_blizzard", so ~150
// mass escapes could not be told apart from real patches without rebuilding the
// patch geometry from the carrier's sampled position and orientation.
std::string Karazhan::AranEscapeCause(PlayerbotAI* ai)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active) return "";
    Player* bot = ai->GetBot();
    auto fmt = [](float v) { char buf[32]; snprintf(buf, sizeof(buf), "%.1f", v); return std::string(buf); };
    float const fromCentre = std::hypot(bot->GetPositionX() - ARAN_CENTER_X, bot->GetPositionY() - ARAN_CENTER_Y);
    float const fromBoss = sServerFacade.GetDistance2d(bot, fight.boss);
    std::string out = "from_centre=" + fmt(fromCentre) + ";from_boss=" + fmt(fromBoss);
    if (!fight.explosion && AranPolicy::OutsideLibrary(fromCentre)) return out + ";cause=outside_library";
    if (fight.explosion && fromBoss < AranPolicy::EXPLOSION_ESCAPE) return out + ";cause=explosion";
    AranHazard const* hit = nullptr; float edge = 0.0f;
    for (AranHazard const& hazard : fight.blizzards)
    {
        float const d = std::hypot(bot->GetPositionX() - hazard.x, bot->GetPositionY() - hazard.y);
        if (hazard.eta <= AranPolicy::ESCAPE_ETA && std::fabs(bot->GetPositionZ() - hazard.z) < 4.0f && d < hazard.radius + AranPolicy::BLIZZARD_INSIDE &&
            (!hit || (hazard.live && !hit->live) || (hazard.live == hit->live && hazard.eta < hit->eta))) { hit = &hazard; edge = d - hazard.radius; }
    }
    if (!hit) return out + ";cause=none";
    Unit* face = fight.blizzardFace;
    return out + ";cause=" + (hit->live ? "blizzard_live" : hit->eta <= 0.0f ? "blizzard_next_pulse" : "blizzard_forecast") +
        ";eta=" + fmt(hit->eta) + ";edge=" + fmt(edge) + ";patch_from_centre=" + fmt(std::hypot(hit->x - ARAN_CENTER_X, hit->y - ARAN_CENTER_Y)) +
        ";face=" + (face ? face->GetName() : "none");
}

bool Karazhan::GetAranPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active || fight.wreath) return false;
    Player* bot = ai->GetBot();
    // The LoS checks below reject every room spot from behind the door.
    if (!fight.explosion && AranPolicy::OutsideLibrary(std::hypot(bot->GetPositionX() - ARAN_CENTER_X, bot->GetPositionY() - ARAN_CENTER_Y)))
    {
        x = ARAN_ENTRY_X; y = ARAN_ENTRY_Y; z = ARAN_FLOOR_Z;
        return true;
    }
    Unit* focus = GetAranTarget(ai);
    bool const support = PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot);
    bool const emergency = AranEscaping(ai);
    float const cx = fight.explosion || !support ? fight.boss->GetPositionX() : ARAN_CENTER_X;
    float const cy = fight.explosion || !support ? fight.boss->GetPositionY() : ARAN_CENTER_Y;
    float angle = std::atan2(bot->GetPositionY() - cy, bot->GetPositionX() - cx);
    float best = 1e10f; bool found = false;
    for (float radius : AranPolicy::Radii(fight.explosion, support, emergency))
    for (int step = 0; step < 32; ++step)
    {
        float const a = angle + step * M_PI_F / 16.0f;
        float const px = cx + std::cos(a) * radius, py = cy + std::sin(a) * radius;
        float pz = ARAN_FLOOR_Z; bot->UpdateAllowedPositionZ(px, py, pz);
        if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || std::fabs(pz - ARAN_FLOOR_Z) > 2.0f ||
            std::hypot(px - ARAN_CENTER_X, py - ARAN_CENTER_Y) > 28.0f ||
            !bot->GetTerrain() || bot->GetTerrain()->IsOutdoors(px, py, pz) ||
            !bot->IsWithinLOS(px, py, pz + 1.0f, true) || !fight.boss->IsWithinLOS(px, py, pz + 1.0f, true) ||
            AranBlizzardAt(fight, px, py, pz, AranPolicy::BLIZZARD_CLEAR)) continue;
        if (!emergency && support && fight.boss->GetDistance(px, py, pz) < 10.5f) continue;
        if (!emergency && focus && (focus->GetDistance(px, py, pz) > (support ? 28.0f : 5.0f) ||
            (bot->getClass() == CLASS_HUNTER && focus->GetDistance(px, py, pz) < 8.0f))) continue;
        // Normal travel must avoid existing patches. If already caught, choose
        // the shortest escape rather than rejecting every segment at its start.
        float exposure = 0.0f, crossing = 0.0f;
        float const travel = bot->GetDistance(px, py, pz);
        bool const startInside = sServerFacade.GetDistance2d(bot, fight.boss) < AranPolicy::COUNTERSPELL_CLEAR - 1.0f;
        int const samples = std::max(1, int(std::ceil(travel)));
        for (int n = 1; n <= samples; ++n)
        {
            float const t = float(n) / samples;
            float const sx = bot->GetPositionX() + (px - bot->GetPositionX()) * t, sy = bot->GetPositionY() + (py - bot->GetPositionY()) * t;
            if (AranBlizzardAt(fight, sx, sy, pz, 1.0f)) exposure += 1.0f;
            if (!startInside && std::hypot(sx - fight.boss->GetPositionX(), sy - fight.boss->GetPositionY()) < AranPolicy::COUNTERSPELL_CLEAR - 1.0f) crossing += 1.0f;
        }
        if (!emergency && exposure) continue;
        // 2026-10-25: a caster escape crossed the room through Aran; a heal cast
        // stopped it at his feet (Counterspell, Wreath pile) and she died there.
        // Casters go round him; an escape may still cut through at a cost.
        if (support && !fight.explosion && crossing && !emergency) continue;
        float score = travel + exposure * 3.0f + (support && !fight.explosion ? crossing * 2.0f : 0.0f);
        // Blizzard active: prefer a spot that stays clear (ahead of the carrier,
        // where the trail has just expired) instead of the next spot it sweeps.
        if (!fight.blizzards.empty())
        {
            float const clearFor = AranBlizzardClearFor(fight, px, py, pz, AranPolicy::BLIZZARD_CLEAR);
            if (!emergency && clearFor <= AranPolicy::AVOID_ETA) continue;
            score += AranPolicy::ClearPenalty(clearFor);
            // Casters stay inside the carrier circle, where its patches never land.
            if (support && !fight.explosion) score += AranPolicy::OuterPenalty(std::hypot(px - ARAN_CENTER_X, py - ARAN_CENTER_Y));
        }
        if (score < best) { best = score; x = px; y = py; z = pz; found = true; }
    }
    return found;
}

bool Karazhan::AranNeedsPosition(PlayerbotAI* ai)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active || fight.wreath) return false;
    if (AranEscaping(ai)) return true;
    if (fight.explosion) return false; // stay outside until the cast completes
    Player* bot = ai->GetBot();
    bool const blizzard = !fight.blizzards.empty();
    // A caster at Aran's feet (Counterspell) or, during Blizzard, out in the
    // patch ring always moves; before 2026-10-25 a healer left at the centre was
    // never relocated while Blizzard ran, then frozen there by Wreath.
    bool const misplaced = (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot)) && AranPolicy::SupportMisplaced(
        sServerFacade.GetDistance2d(bot, fight.boss), std::hypot(bot->GetPositionX() - ARAN_CENTER_X, bot->GetPositionY() - ARAN_CENTER_Y), blizzard);
    Unit* focus = GetAranTarget(ai);
    if (focus && focus != fight.boss && !PlayerbotAI::IsHeal(bot) && !misplaced) return false;
    float x, y, z;
    // While Blizzard runs, relocate only when this spot is about to be swept
    // (no chasing the best gap every second), and do it before it lands.
    if (blizzard && !misplaced &&
        !AranBlizzardAt(fight, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), AranPolicy::BLIZZARD_CLEAR, AranPolicy::AVOID_ETA))
        return false;
    return GetAranPosition(ai, x, y, z) && bot->GetDistance(x, y, z) > 2.0f;
}

bool Karazhan::AranNormalCast(Unit* boss)
{
    return boss && (AranCasting(boss, 29955) || AranCasting(boss, 29953) || AranCasting(boss, 29954));
}

namespace
{
    Spell* AranPrimaryCast(Unit* boss)
    {
        if (!boss) return nullptr;
        if (Spell* cast = boss->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
            if (cast->m_spellInfo->Id == 29955) return cast;
        if (Spell* cast = boss->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            if (cast->m_spellInfo->Id == 29953 || cast->m_spellInfo->Id == 29954 || cast->m_spellInfo->Id == SPELL_ARAN_PYROBLAST) return cast;
        return nullptr;
    }
    bool AranInterruptEffect(SpellEntry const* spell)
    {
        if (spell)
            for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
                if (spell->Effect[i] == SPELL_EFFECT_INTERRUPT_CAST) return true;
        return false;
    }
    void AranShareInterrupt(PlayerbotAI* ai, AranState const& shared)
    {
        // Share only arbitration fields; retain each bot's scan/movement state.
        for (GroupReference* ref = ai->GetBot()->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource())
                if (member->IsInWorld() && member->GetMap() == ai->GetBot()->GetMap())
                    if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
                    {
                        auto value = memberAi->GetAiObjectContext()->GetValue<AranState>("aran state");
                        auto state = value->Get();
                        state.lastInterrupter = shared.lastInterrupter;
                        state.interruptOwner = shared.interruptOwner;
                        state.interruptCast = shared.interruptCast;
                        state.interruptCreated = shared.interruptCreated;
                        state.interruptUntil = shared.interruptUntil;
                        value->Set(state);
                    }
    }
}

bool Karazhan::AranNeedsInterrupt(PlayerbotAI* ai, Unit* boss)
{
    Spell* cast = AranPrimaryCast(boss);
    // Post-drink Pyroblast hits the whole room for ~6800 fire (2026-10-25: five
    // bots to 2-24 %, one died). Its 500 ms cast is interruptible: always try.
    if (cast && cast->m_spellInfo->Id == SPELL_ARAN_PYROBLAST) return true;
    Unit* victim = cast ? cast->m_targets.getUnitTarget() : nullptr;
    // Judge the actual spell recipient (not the threat victim) on its health
    // after the hit lands: a big tank pool is healed through, cloth is saved.
    return victim && victim->IsAlive() && victim->IsInWorld() && victim->GetMap() == ai->GetBot()->GetMap() &&
        PlayerbotAI::IsGroupMember(ai->GetBot(), victim) &&
        AranPolicy::InterruptWorthy(victim->GetHealthPercent(), float(victim->GetMaxHealth()),
            AranPolicy::ExpectedHit(cast->m_spellInfo->Id, cast->GetCastedTime()));
}

bool Karazhan::AranInterruptBusy(Player* bot)
{
    // Heals in progress are never cancelled for an interrupt turn. A damage
    // cast is: before 2026-11-04 any cast made the bot "busy", so mages and
    // elemental shamans spamming 2-3 s nukes were almost never electable.
    if (!bot->IsNonMeleeSpellCasted(true)) return false;
    bool hostile = false;
    for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
        if (Spell* spell = bot->GetCurrentSpell(type))
        {
            if (IsPositiveSpell(spell->m_spellInfo, bot, spell->m_targets.getUnitTarget())) return true;
            hostile = true;
        }
    return !hostile;
}

std::string Karazhan::GetAranInterruptSpell(PlayerbotAI* ai, Unit* boss)
{
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || !bot->IsInWorld() || bot->GetMap() != boss->GetMap() ||
        AranInterruptBusy(bot) || AranEscaping(ai) || !bot->IsWithinLOSInMap(boss)) return "";
    std::vector<std::string> spells;
    switch (bot->getClass())
    {
        case CLASS_WARRIOR: spells = {"pummel", "shield bash"}; break;
        case CLASS_ROGUE: spells = {"kick"}; break;
        case CLASS_SHAMAN: spells = {"earth shock"}; break;
        case CLASS_MAGE: spells = {"counterspell"}; break;
        default: return "";
    }
    for (std::string const& name : spells)
        if (ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get() && ai->CanCastSpell(name, boss, 0))
            return name;
    return "";
}

Player* Karazhan::GetAranInterrupter(PlayerbotAI* ai)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active || fight.explosion || !AranNeedsInterrupt(ai, fight.boss)) return nullptr;
    Spell* cast = AranPrimaryCast(fight.boss);
    auto const state = ai->GetAiObjectContext()->GetValue<AranState>("aran state")->Get();
    if (state.interruptCast == cast->m_spellInfo->Id && state.interruptCreated == cast->GetCreationTime() &&
        AranDeadline(state.interruptUntil, WorldTimer::getMSTime())) return nullptr;
    std::vector<Player*> ready;
    for (GroupReference* ref = ai->GetBot()->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->getSource())
            if (member->GetPlayerbotAI() && !GetAranInterruptSpell(member->GetPlayerbotAI(), fight.boss).empty()) ready.push_back(member);
    std::sort(ready.begin(), ready.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
    // Round robin across classes, skipping unavailable spells and controllers.
    for (Player* member : ready)
        if (state.lastInterrupter < member->GetObjectGuid()) return member;
    return ready.empty() ? nullptr : ready.front();
}

bool Karazhan::AranClaimInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active || target != fight.boss || !AranInterruptEffect(spell)) return true;
    if (!AranAllowsSpell(ai, spell, target)) return false;
    Spell* cast = AranPrimaryCast(target);
    auto state = ai->GetAiObjectContext()->GetValue<AranState>("aran state")->Get();
    state.interruptOwner = ai->GetBot()->GetObjectGuid();
    state.interruptCast = cast->m_spellInfo->Id;
    state.interruptCreated = cast->GetCreationTime();
    state.interruptUntil = WorldTimer::getMSTime() + 750;
    AranShareInterrupt(ai, state);
    // The record's victim= is Aran's threat victim (the tank); name the spell's
    // actual recipient and its projected health (2026-11-26 review: every
    // claim read "victim=Ikpi" while Missiles were killing a caster).
    std::string recipient = ";recipient=none";
    if (Unit* hit = cast->m_targets.getUnitTarget())
    {
        float const projected = hit->GetMaxHealth() ? hit->GetHealthPercent() -
            AranPolicy::ExpectedHit(cast->m_spellInfo->Id, cast->GetCastedTime()) * 100.0f / float(hit->GetMaxHealth()) : 0.0f;
        recipient = ";recipient=" + std::string(hit->GetName()) + ";recipient_pct=" + std::to_string(int(hit->GetHealthPercent())) +
            ";projected_pct=" + std::to_string(int(projected));
    }
    GroupBotTrace::LogReason(ai, "aran_interrupt", "claim_cast", target,
        "spell=" + std::to_string(spell->Id) + ";boss_cast=" + std::to_string(state.interruptCast) +
        ";cast_created=" + std::to_string(state.interruptCreated) + recipient);
    return true;
}

void Karazhan::AranCompleteInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target, bool accepted)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active || target != fight.boss || !AranInterruptEffect(spell)) return;
    auto state = ai->GetAiObjectContext()->GetValue<AranState>("aran state")->Get();
    if (state.interruptOwner != ai->GetBot()->GetObjectGuid()) return;
    if (accepted) state.lastInterrupter = state.interruptOwner;
    else { state.interruptOwner = ObjectGuid(); state.interruptUntil = 0; }
    AranShareInterrupt(ai, state);
    GroupBotTrace::LogReason(ai, "aran_interrupt", accepted ? "cast_accepted" : "claim_released", target,
        "spell=" + std::to_string(spell->Id) + ";boss_cast=" + std::to_string(state.interruptCast) +
        ";cast_created=" + std::to_string(state.interruptCreated));
}

bool Karazhan::AranAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active) return true;
    return !AranEscaping(ai) && target && !AranControlled(target) && target == GetAranTarget(ai);
}

bool Karazhan::AranAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active) return true;
    if (!spell) return false;
    for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
    {
        if ((fight.wreath || fight.explosion || AranEscaping(ai)) &&
            (spell->Effect[i] == SPELL_EFFECT_TELEPORT_UNITS || spell->Effect[i] == SPELL_EFFECT_CHARGE || spell->Effect[i] == SPELL_EFFECT_LEAP)) return false;
        if (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME ||
            spell->Effect[i] == SPELL_EFFECT_POWER_DRAIN || spell->Effect[i] == SPELL_EFFECT_POWER_BURN) return false;
    }
    // Immunity removes the Wreath carrier aura, which the local core treats
    // as crossing flames. Do not use immunities on a player inside a ring.
    if (fight.wreath && target && target->HasAura(SPELL_ARAN_WREATH_FIELD))
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->EffectApplyAuraName[i] == SPELL_AURA_SCHOOL_IMMUNITY) return false;
    if (IsPositiveSpell(spell, ai->GetBot(), target))
        return !AranEscaping(ai) || GetSpellCastTime(spell, ai->GetBot()) == 0;
    if (IsAreaOfEffectSpell(spell)) return false; // never break reserved/active CC
    for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        if (spell->EffectChainTarget[i] > 1) return false;
    bool const interrupt = AranInterruptEffect(spell);
    // All shocks share category 19. Flame/Frost damage cannot consume the
    // cooldown reserved for Earth Shock, including damage against elementals.
    if (spell->SpellFamilyName == SPELLFAMILY_SHAMAN && spell->Category == 19 && (!interrupt || target != fight.boss)) return false;
    if (interrupt && target == fight.boss)
    {
        if (GetAranInterrupter(ai) != ai->GetBot()) return false;
        std::string const name = GetAranInterruptSpell(ai, fight.boss);
        return !name.empty() && ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get() == spell->Id;
    }
    // Banish is a non-damaging hostile spell on the assigned elemental.
    if (spell->Mechanic == MECHANIC_BANISH)
        return !AranEscaping(ai) && target && target == GetAranBanishTarget(ai) && !AranControlled(target);
    return AranAllowsAttack(ai, target);
}

Player* Karazhan::GetAranDispelTarget(PlayerbotAI* ai)
{
    auto const fight = GetAranEncounter(ai);
    if (!fight.active) return nullptr;
    Player* best = nullptr; float score = -1.0f;
    // One cannot_cast line per bot per 3 s: the 2026-11-26 Explosion slowed the
    // whole raid and a Shadowform priest wrote 300 lines in two seconds.
    auto value = ai->GetAiObjectContext()->GetValue<AranState>("aran state");
    uint32 const now = WorldTimer::getMSTime();
    for (GroupReference* ref = ai->GetBot()->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->getSource())
            if (member->IsAlive() && member->IsInWorld() && member->GetMap() == ai->GetBot()->GetMap() &&
                (member->HasAura(SPELL_ARAN_CHAINS) || (fight.explosion && member->HasAura(SPELL_ARAN_SLOW))))
            {
                std::string const spell = ai->GetBot()->getClass() == CLASS_PRIEST ? "dispel magic" : "cleanse";
                if (!ai->CanCastSpell(spell, member, 0))
                {
                    auto state = value->Get();
                    if (!state.dispelLogged || WorldTimer::getMSTimeDiff(state.dispelLogged, now) >= 3000)
                    {
                        state.dispelLogged = now; value->Set(state);
                        GroupBotTrace::LogReason(ai, "aran_dispel", "cannot_cast", member, "spell=" + spell);
                    }
                    continue;
                }
                float const priority = (member == ai->GetBot() ? 100.0f : 0.0f) +
                    (member->HasAura(SPELL_ARAN_CHAINS) ? 50.0f : 0.0f) + 100.0f - member->GetHealthPercent();
                if (priority > score) { score = priority; best = member; }
            }
    return best;
}

// From the last mana before Mass Polymorph to the post-drink Pyroblast (~6800
// fire on the whole room): priests shield the smallest health pools, mages Fire
// Ward themselves (2026-10-25: Pyroblast left five bots at 2-24 %).
Unit* Karazhan::GetAranBraceTarget(PlayerbotAI* ai, std::string& spell)
{
    auto const fight = GetAranEncounter(ai);
    Player* bot = ai->GetBot();
    if (!fight.active || !(fight.drinking || fight.braceSoon) || AranCasting(fight.boss, 29963) || AranEscaping(ai) ||
        bot->HasAuraType(SPELL_AURA_MOD_CONFUSE) || bot->IsNonMeleeSpellCasted(false)) return nullptr;
    if (bot->getClass() == CLASS_MAGE)
    {
        spell = "fire ward";
        return !ai->HasAura(spell, bot) && ai->CanCastSpell(spell, bot, 0) ? bot : nullptr;
    }
    if (bot->getClass() != CLASS_PRIEST) return nullptr;
    spell = "power word: shield";
    Player* best = nullptr;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->getSource())
            if (member->IsAlive() && member->IsInWorld() && member->GetMap() == bot->GetMap() &&
                !member->HasAura(6788) && !ai->HasAura(spell, member) && ai->CanCastSpell(spell, member, 0) &&
                (!best || member->GetMaxHealth() < best->GetMaxHealth() ||
                    (member->GetMaxHealth() == best->GetMaxHealth() && member->GetHealthPercent() < best->GetHealthPercent()))) best = member;
    return best;
}

IllhoofEncounter Karazhan::GetIllhoofEncounter(PlayerbotAI* ai)
{
    IllhoofEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || !bot->IsInWorld() || bot->GetMapId() != MAP_KARAZHAN || !bot->GetGroup()) return fight;
    auto value = ai->GetAiObjectContext()->GetValue<IllhoofState>("ilhoof state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 100)
    {
        state.boss = state.kilrek = ObjectGuid(); state.chains.clear(); state.imps.clear(); state.portals.clear();
        std::list<Unit*> units;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, 100.0f);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, 100.0f);
        for (Unit* unit : units)
        {
            if (!unit || !unit->IsInWorld() || !unit->IsAlive() || unit->GetMap() != bot->GetMap()) continue;
            switch (unit->GetEntry())
            {
                case NPC_ILLHOOF:
                    if (IsGroupEngagedAoeTarget(ai, unit)) state.boss = unit->GetObjectGuid();
                    break;
                case NPC_KILREK: state.kilrek = unit->GetObjectGuid(); break;
                case NPC_DEMON_CHAINS: state.chains.push_back(unit->GetObjectGuid()); break;
                case NPC_FIENDISH_IMP: state.imps.push_back(unit->GetObjectGuid()); break;
                case NPC_FIENDISH_PORTAL: state.portals.push_back(unit->GetObjectGuid()); break;
            }
        }
        state.scanned = now; value->Set(state);
    }
    auto resolve = [&](ObjectGuid guid) -> Unit*
    {
        Unit* unit = guid ? ai->GetUnit(guid) : nullptr;
        return unit && unit->IsAlive() && unit->IsInWorld() && unit->GetMap() == bot->GetMap() &&
            bot->CanAttack(unit) ? unit : nullptr;
    };
    fight.boss = resolve(state.boss);
    if (!fight.boss || !IsGroupEngagedAoeTarget(ai, fight.boss)) return fight;
    fight.active = true;
    fight.kilrek = resolve(state.kilrek);
    if (fight.kilrek && !fight.kilrek->IsWithinDistInMap(fight.boss, 70.0f)) fight.kilrek = nullptr;
    auto weaker = [](Unit* unit, Unit* current)
    {
        return !current || unit->GetHealth() < current->GetHealth() ||
            (unit->GetHealth() == current->GetHealth() && unit->GetObjectGuid() < current->GetObjectGuid());
    };
    // Chains are stationary summons and may have no victim/combat flag. Do
    // not hide them behind the ordinary attacker-list/combat requirement.
    for (ObjectGuid guid : state.chains)
        if (Unit* unit = resolve(guid))
            if (unit->IsWithinDistInMap(fight.boss, 70.0f) && weaker(unit, fight.chains)) fight.chains = unit;
    for (ObjectGuid guid : state.imps)
        if (Unit* unit = resolve(guid))
            if (unit->IsWithinDistInMap(fight.boss, 70.0f)) fight.imps.push_back(unit);
    // Portals are untargetable, so only their living position matters here.
    for (ObjectGuid guid : state.portals)
        if (Unit* unit = ai->GetUnit(guid))
            if (unit->IsAlive() && unit->IsInWorld() && unit->GetMap() == bot->GetMap() &&
                unit->IsWithinDistInMap(fight.boss, 70.0f)) fight.portals.push_back(unit);
    // Aim at the densest imp cluster, then the weakest imp/GUID. All AoE
    // casters use a common cluster, so their damage actually overlaps.
    size_t bestCount = 0;
    for (Unit* imp : fight.imps)
    {
        size_t count = 0;
        for (Unit* other : fight.imps) if (imp->IsWithinDistInMap(other, 8.0f)) ++count;
        if (count > bestCount || (count == bestCount && weaker(imp, fight.imp)))
        { fight.imp = imp; bestCount = count; }
    }
    return fight;
}

Player* Karazhan::GetIllhoofOffTank(PlayerbotAI* ai)
{
    Player* main = GetAttumenMainTank(ai); Player* assigned = nullptr;
    if (Group* group = ai->GetBot()->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member && member != main && member->IsAlive() && member->IsInWorld() &&
                member->GetMap() == ai->GetBot()->GetMap() && PlayerbotAI::IsTank(member) &&
                member->GetPlayerbotAI() && IsOfftank(member->GetPlayerbotAI()) &&
                (!assigned || member->GetObjectGuid() < assigned->GetObjectGuid())) assigned = member;
        }
    return assigned;
}

Unit* Karazhan::GetIllhoofTarget(PlayerbotAI* ai)
{
    auto const fight = GetIllhoofEncounter(ai);
    if (!fight.active) return nullptr;
    Player* bot = ai->GetBot();
    if (bot == GetAttumenMainTank(ai)) return fight.boss;
    bool const aoeCaster = !PlayerbotAI::IsTank(bot) && !PlayerbotAI::IsHeal(bot) &&
        (bot->getClass() == CLASS_MAGE || bot->getClass() == CLASS_WARLOCK);
    Unit* const current = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    if (aoeCaster && bot->getClass() == CLASS_MAGE)
    {
        if (Unit* cluster = GetIllhoofBlizzardTarget(ai)) return cluster;
    }
    else if (aoeCaster && fight.imps.size() >= 3)
    {
        // The weakest imp changes with every Blizzard tick. Keep any imp already
        // targeted, or the retarget clips Seed mid-cast (2026-10-30: 1 of 5 landed).
        return std::find(fight.imps.begin(), fight.imps.end(), current) != fight.imps.end() ? current : fight.imp;
    }
    // Portal duty outranks chain rescue: leaving the portals lets imps free.
    if (IllhoofOnPortalDuty(ai))
    {
        if (fight.kilrek) return fight.kilrek;
        Unit* nearest = nullptr;
        float nearestDistance = 0.0f;
        for (Unit* imp : fight.imps)
        {
            if (imp == current && bot->IsWithinDistInMap(imp, 6.0f)) return imp;
            float const distance = bot->GetDistance(imp->GetPositionX(), imp->GetPositionY(), imp->GetPositionZ());
            if (!nearest || distance < nearestDistance) { nearest = imp; nearestDistance = distance; }
        }
        if (nearest) return nearest;
    }
    if (fight.chains) return fight.chains;
    if (PlayerbotAI::IsHeal(bot)) return nullptr;
    if (bot == GetIllhoofOffTank(ai)) return fight.kilrek ? fight.kilrek : (fight.imp ? fight.imp : fight.boss);
    if (aoeCaster) return fight.boss;
    // Read the literal skull, independent of each bot's configurable RTI.
    if (Group* group = bot->GetGroup())
        if (Unit* skull = ai->GetUnit(ObjectGuid(group->GetTargetIcon(7))))
            if (skull->GetEntry() != NPC_FIENDISH_IMP && skull->IsAlive() && skull->IsInWorld() &&
                skull->GetMap() == bot->GetMap() && bot->CanAttack(skull) &&
                skull->IsWithinDistInMap(fight.boss, 70.0f) && IsGroupEngagedAoeTarget(ai, skull)) return skull;
    return fight.boss;
}

Unit* Karazhan::GetIllhoofSeedTarget(PlayerbotAI* ai)
{
    auto const fight = GetIllhoofEncounter(ai);
    if (!fight.active || fight.imps.size() < 3 || !fight.imp) return nullptr;
    // Spread each lock's own Seed applications without repeatedly replacing
    // an undetonated Seed. Ordinary direct damage remains as the detonator.
    // Seed flies at 28 yd/s, so the last target has no aura yet right after the
    // cast; remember it for the cast, pushback and flight time.
    auto const state = ai->GetAiObjectContext()->GetValue<IllhoofState>("ilhoof state")->Get();
    bool const pending = state.seedTarget && WorldTimer::getMSTimeDiff(state.seedCast, WorldTimer::getMSTime()) < 4000;
    Unit* result = nullptr;
    for (Unit* imp : fight.imps)
        if (fight.imp->IsWithinDistInMap(imp, 8.0f) && !ai->HasMyAura("seed of corruption", imp) &&
            !(pending && imp->GetObjectGuid() == state.seedTarget) &&
            (!result || imp->GetHealth() > result->GetHealth() ||
             (imp->GetHealth() == result->GetHealth() && imp->GetObjectGuid() < result->GetObjectGuid()))) result = imp;
    return result;
}

Player* Karazhan::GetIllhoofSacrificeTarget(PlayerbotAI* ai)
{
    if (!GetIllhoofEncounter(ai).active) return nullptr;
    Player* result = nullptr;
    if (Group* group = ai->GetBot()->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member && member->IsAlive() && member->IsInWorld() && member->GetMap() == ai->GetBot()->GetMap() &&
                member->HasAura(SPELL_SACRIFICE) && (!result || member->GetHealthPercent() < result->GetHealthPercent())) result = member;
        }
    return result;
}

bool Karazhan::IllhoofAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    auto const fight = GetIllhoofEncounter(ai);
    if (!fight.active) return true;
    if (!target || target != GetIllhoofTarget(ai)) return false;
    if (PlayerbotAI::IsHeal(ai->GetBot())) return target == fight.chains;
    return true;
}

bool Karazhan::IllhoofImpAoe(PlayerbotAI* ai, std::string const& spell, Unit* target)
{
    auto const fight = GetIllhoofEncounter(ai);
    Player* bot = ai->GetBot();
    if (spell == "blizzard")
    {
        SpellEntry const* info = sServerFacade.LookupSpellInfo(
            ai->GetAiObjectContext()->GetValue<uint32>("spell id", "blizzard")->Get());
        if (!target || CountIllhoofImps(fight, target->GetPositionX(), target->GetPositionY(),
            target->GetPositionZ(), IllhoofBlizzardRadius(info)) < 3) return false;
    }
    return fight.active && !PlayerbotAI::IsTank(bot) && !PlayerbotAI::IsHeal(bot) &&
        fight.imps.size() >= 3 && target && target->GetEntry() == NPC_FIENDISH_IMP &&
        std::find(fight.imps.begin(), fight.imps.end(), target) != fight.imps.end() &&
        ((bot->getClass() == CLASS_MAGE && spell == "blizzard") ||
         (bot->getClass() == CLASS_WARLOCK && spell == "seed of corruption"));
}

float Karazhan::IllhoofBlizzardRadius(SpellEntry const* spell)
{
    float radius = 0.0f;
    for (uint32 effect = 0; spell && effect < MAX_EFFECT_INDEX; ++effect)
        radius = std::max(radius, GetSpellRadius(sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[effect])));
    return radius; // Missing metadata must never permit a speculative ground cast.
}

float Karazhan::SpellfilcherVolleyRadius()
{
    // 37161 is caster-centered (22/15), rangeIndex=1 (self). The damage
    // radius comes from EffectRadiusIndex=11: 45 yards in the local DBC.
    SpellEntry const* spell = sServerFacade.LookupSpellInfo(SPELL_SPELLFILCHER_VOLLEY);
    return spell ? IllhoofBlizzardRadius(spell) : 0.0f;
}

Unit* Karazhan::GetTankedSpellfilcher(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->IsInCombat() ||
        bot->GetMapId() != MAP_KARAZHAN || !bot->GetGroup() || !PlayerbotAI::IsTank(bot) ||
        bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE)) return nullptr;
    // Keep existing main/offtank assignments; never steal the other tank's
    // mob, pull a fresh pack, or move a human tank.
    Unit* mob = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    if (!mob || mob->GetEntry() != NPC_SPELLFILCHER) mob = bot->GetVictim();
    return mob && mob->IsInWorld() && mob->IsAlive() && mob->GetMap() == bot->GetMap() &&
        mob->GetEntry() == NPC_SPELLFILCHER && mob->GetVictim() == bot && bot->CanAttack(mob) &&
        !IsGroupCcTarget(ai, mob) && mob->IsWithinDistInMap(bot, 12.0f) ? mob : nullptr;
}

namespace
{
    std::vector<Player*> SpellfilcherSupport(PlayerbotAI* ai)
    {
        std::vector<Player*> members;
        Player* bot = ai->GetBot();
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource())
                if (member->IsInWorld() && member->IsAlive() && member->GetMap() == bot->GetMap() &&
                    MaidenSupport(ai, member) && member->IsWithinDistInMap(bot, 70.0f))
                    members.push_back(member);
        return members;
    }

    float SpellfilcherClearance(std::vector<Player*> const& support, float x, float y, float z)
    {
        float nearest = 1000.0f;
        for (Player* member : support)
            nearest = std::min(nearest, member->GetDistance(x, y, z));
        return nearest;
    }

    bool SpellfilcherHealable(std::vector<Player*> const& support, float x, float y, float z)
    {
        for (Player* member : support)
            if (PlayerbotAI::IsHeal(member) && !member->hasUnitState(UNIT_STAT_CAN_NOT_REACT) &&
                member->GetDistance(x, y, z) <= 38.0f && member->IsWithinLOS(x, y, z + 1.0f, true)) return true;
        return false;
    }
}

bool Karazhan::SpellfilcherNeedsPosition(PlayerbotAI* ai)
{
    Unit* mob = GetTankedSpellfilcher(ai);
    float const radius = SpellfilcherVolleyRadius();
    if (!mob || radius <= 0.0f || SpellfilcherMoving(ai)) return false;
    auto const state = ai->GetAiObjectContext()->GetValue<SpellfilcherMoveState>("spellfilcher movement")->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (state.mob == mob->GetObjectGuid() && state.retryAfter && int32(state.retryAfter - now) > 0) return false;
    auto const support = SpellfilcherSupport(ai);
    return !support.empty() && SpellfilcherClearance(support, mob->GetPositionX(), mob->GetPositionY(), mob->GetPositionZ()) < radius + 3.0f;
}

bool Karazhan::SpellfilcherMoving(PlayerbotAI* ai)
{
    Unit* mob = GetTankedSpellfilcher(ai);
    if (!mob) return false;
    auto value = ai->GetAiObjectContext()->GetValue<SpellfilcherMoveState>("spellfilcher movement");
    auto state = value->Get();
    Player* bot = ai->GetBot();
    if (!state.moving || state.mob != mob->GetObjectGuid()) return false;
    // Release ownership on arrival, a stopped/blocked leg, aggro loss, or
    // timeout. Never leave a permanent generic-movement suppression behind.
    bool const active = WorldTimer::getMSTimeDiff(state.planned, WorldTimer::getMSTime()) < 2500 &&
        bot->GetDistance(state.x, state.y, state.z) > 0.75f && sServerFacade.isMoving(bot) &&
        SpellfilcherHealable(SpellfilcherSupport(ai), state.x, state.y, state.z);
    if (!active) { state.moving = false; value->Set(state); }
    return active;
}

bool Karazhan::GetSpellfilcherPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    Unit* mob = GetTankedSpellfilcher(ai);
    if (!mob || !SpellfilcherNeedsPosition(ai)) return false;
    Player* bot = ai->GetBot();
    auto value = ai->GetAiObjectContext()->GetValue<SpellfilcherMoveState>("spellfilcher movement");
    SpellfilcherMoveState state;
    state.mob = mob->GetObjectGuid(); state.planned = WorldTimer::getMSTime();
    auto const support = SpellfilcherSupport(ai);
    float const before = SpellfilcherClearance(support, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
    struct Candidate { float x, y, z, score; };
    std::vector<Candidate> candidates;
    for (float step : {4.0f, 2.0f, 1.0f})
        for (int angle = 0; angle < 16; ++angle)
        {
            float const a = angle * M_PI_F / 8.0f;
            float const px = bot->GetPositionX() + std::cos(a) * step;
            float const py = bot->GetPositionY() + std::sin(a) * step;
            float pz = bot->GetMap()->GetHeight(px, py, bot->GetPositionZ() + 4.0f);
            float const clearance = SpellfilcherClearance(support, px, py, pz);
            if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || std::fabs(pz - bot->GetPositionZ()) > 2.0f ||
                clearance < before + 0.5f || !SpellfilcherHealable(support, px, py, pz) ||
                !bot->IsWithinLOS(px, py, pz + 1.0f, true) || !mob->IsWithinLOS(px, py, pz + 1.0f, true) ||
                (!bot->GetTerrain()->IsOutdoors(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()) &&
                    bot->GetTerrain()->IsOutdoors(px, py, pz))) continue;
            // The mob must follow this leg away from the back line, rather
            // than the tank just circling towards the raid around its victim.
            float const dx = px - mob->GetPositionX(), dy = py - mob->GetPositionY();
            float const length = std::hypot(dx, dy);
            if (length < 0.1f) continue;
            float const follow = std::max(0.0f, length - 3.0f) / length;
            float const mobClearance = SpellfilcherClearance(support,
                mob->GetPositionX() + dx * follow, mob->GetPositionY() + dy * follow, mob->GetPositionZ());
            float const oldMobClearance = SpellfilcherClearance(support, mob->GetPositionX(), mob->GetPositionY(), mob->GetPositionZ());
            if (mobClearance < oldMobClearance + 0.25f) continue;
            candidates.push_back({px, py, pz, mobClearance + clearance * 0.1f});
        }
    std::sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b) { return a.score > b.score; });
    // Short legs are fully checked against navigation, healer reach and fresh
    // packs. No forced/direct-path or teleport fallback through WMO walls.
    std::list<Unit*> nearby;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, 40.0f);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
    Cell::VisitAllObjects(bot, searcher, 40.0f);
    for (size_t i = 0; i < std::min(size_t(8), candidates.size()); ++i)
    {
        auto const& spot = candidates[i];
        PathFinder finder(bot); finder.setPathLengthLimit(24.0f);
        if (!finder.calculate(spot.x, spot.y, spot.z) || !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT))) continue;
        auto const points = finder.getPath();
        if (points.size() < 2 || std::hypot(points.back().x - spot.x, points.back().y - spot.y) > 0.75f) continue;
        bool valid = true;
        float distance = 0.0f;
        for (size_t p = 1; valid && p < points.size(); ++p)
        {
            auto const a = points[p - 1], b = points[p];
            distance += (b - a).length();
            int const samples = std::max(1, int(std::ceil((b - a).length() * 2.0f)));
            for (int j = 1; valid && j <= samples; ++j)
            {
                auto const point = a + (b - a) * (float(j) / samples);
                float const floor = bot->GetMap()->GetHeight(point.x, point.y, point.z + 4.0f);
                if (!std::isfinite(floor) || floor <= INVALID_HEIGHT || std::fabs(floor - point.z) > 1.5f ||
                    std::fabs(point.z - bot->GetPositionZ()) > 2.0f || !SpellfilcherHealable(support, point.x, point.y, point.z) ||
                    (!bot->GetTerrain()->IsOutdoors(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()) &&
                        bot->GetTerrain()->IsOutdoors(point.x, point.y, point.z))) { valid = false; break; }
                for (Unit* other : nearby)
                    if (other && other != mob && other->IsAlive() && other->CanAttackOnSight(bot) &&
                        !IsGroupEngagedAoeTarget(ai, other) && other->GetDistance(point.x, point.y, point.z) < other->GetAttackDistance(bot) + 3.0f)
                    { valid = false; break; }
            }
        }
        if (!valid || distance > 7.0f) continue;
        x = state.x = spot.x; y = state.y = spot.y; z = state.z = spot.z;
        // Execute marks it moving only after MoveTo actually accepts the leg.
        value->Set(state);
        return true;
    }
    state.retryAfter = state.planned + 2500;
    value->Set(state);
    GroupBotTrace::LogReason(ai, "spellfilcher_position", "no_healable_safe_separation_step", mob,
        "volley_radius=" + std::to_string(SpellfilcherVolleyRadius()) + ";required_clearance=" +
        std::to_string(SpellfilcherVolleyRadius() + 3.0f));
    return false;
}

float Karazhan::OperaSpotlightRadius()
{
    SpellEntry const* spell = sServerFacade.LookupSpellInfo(SPELL_OPERA_SPOTLIGHT_BUFF);
    float const radius = spell ? IllhoofBlizzardRadius(spell) : 0.0f;
    return radius > 0.0f ? radius : 10.0f;
}

namespace
{
    // Distance (centres, 2D) from a point to the nearest live Theatre Spotlight; 1000 if none.
    float NearestOperaSpotlight(Unit* around, float x, float y)
    {
        float nearest = 1000.0f;
        std::list<Creature*> lights;
        MaNGOS::AllCreaturesOfEntryInRangeCheck check(around, Karazhan::NPC_THEATRE_SPOTLIGHT, 60.0f);
        MaNGOS::CreatureListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(lights, check);
        Cell::VisitGridObjects(around, searcher, 60.0f);
        for (Creature* light : lights)
            if (light && light->IsAlive())
                nearest = std::min(nearest, std::hypot(light->GetPositionX() - x, light->GetPositionY() - y));
        return nearest;
    }

    bool OperaHealerReach(std::vector<Player*> const& support, float x, float y, float z)
    {
        bool anyHealer = false;
        for (Player* member : support)
            if (PlayerbotAI::IsHeal(member))
            {
                anyHealer = true;
                if (!member->hasUnitState(UNIT_STAT_CAN_NOT_REACT) && member->GetDistance(x, y, z) <= 38.0f &&
                    member->IsWithinLOS(x, y, z + 1.0f, true)) return true;
            }
        return !anyHealer; // no healer to protect: reach is not a constraint
    }
}

Unit* Karazhan::GetTankedOperaMob(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->IsInCombat() ||
        bot->GetMapId() != MAP_KARAZHAN || !bot->GetGroup() || !PlayerbotAI::IsTank(bot) ||
        bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE)) return nullptr;
    // Only a mob this tank already holds; never steal or pull, never move a human tank.
    auto isOpera = [](Unit* u) { return u && (u->GetEntry() == NPC_SPECTRAL_PERFORMER || u->GetEntry() == NPC_PHANTOM_STAGEHAND); };
    auto held = [&](Unit* u) { return isOpera(u) && u->IsInWorld() && u->IsAlive() && u->GetMap() == bot->GetMap() &&
        u->GetVictim() == bot && bot->CanAttack(u) && !IsGroupCcTarget(ai, u) && u->IsWithinDistInMap(bot, 12.0f); };
    Unit* mob = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    Unit* victim = bot->GetVictim();
    if (held(mob)) return mob;
    return held(victim) ? victim : nullptr;
}

bool Karazhan::OperaSpotlightNeedsPosition(PlayerbotAI* ai)
{
    Unit* mob = GetTankedOperaMob(ai);
    if (!mob || OperaSpotlightMoving(ai)) return false;
    float const radius = OperaSpotlightRadius();
    // A held opera mob standing in a spotlight (or already carrying its buff) is being buffed.
    Player* bot = ai->GetBot();
    bool const lit = mob->HasAura(SPELL_OPERA_SPOTLIGHT_BUFF) ||
        NearestOperaSpotlight(mob, mob->GetPositionX(), mob->GetPositionY()) <= radius + 0.5f ||
        NearestOperaSpotlight(bot, bot->GetPositionX(), bot->GetPositionY()) <= radius + 0.5f;
    if (!lit) return false;
    auto const state = ai->GetAiObjectContext()->GetValue<SpellfilcherMoveState>("spellfilcher movement")->Get();
    return !(state.mob == mob->GetObjectGuid() && state.retryAfter && int32(state.retryAfter - WorldTimer::getMSTime()) > 0);
}

bool Karazhan::OperaSpotlightMoving(PlayerbotAI* ai)
{
    Unit* mob = GetTankedOperaMob(ai);
    if (!mob) return false;
    auto value = ai->GetAiObjectContext()->GetValue<SpellfilcherMoveState>("spellfilcher movement");
    auto state = value->Get();
    Player* bot = ai->GetBot();
    if (!state.moving || state.mob != mob->GetObjectGuid()) return false;
    bool const active = WorldTimer::getMSTimeDiff(state.planned, WorldTimer::getMSTime()) < 2500 &&
        bot->GetDistance(state.x, state.y, state.z) > 0.75f && sServerFacade.isMoving(bot);
    if (!active) { state.moving = false; value->Set(state); }
    return active;
}

bool Karazhan::GetOperaSpotlightPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    Unit* mob = GetTankedOperaMob(ai);
    if (!mob || !OperaSpotlightNeedsPosition(ai)) return false;
    Player* bot = ai->GetBot();
    auto value = ai->GetAiObjectContext()->GetValue<SpellfilcherMoveState>("spellfilcher movement");
    SpellfilcherMoveState state;
    state.mob = mob->GetObjectGuid(); state.planned = WorldTimer::getMSTime();
    float const radius = OperaSpotlightRadius();
    float const margin = 2.5f; // the mob stops ~melee range short of the tank, so leave room
    auto const support = SpellfilcherSupport(ai);
    struct Candidate { float x, y, z, score; };
    std::vector<Candidate> candidates;
    for (float step : {3.0f, 5.0f, 7.0f, 9.0f, 11.0f})
        for (int angle = 0; angle < 16; ++angle)
        {
            float const a = angle * M_PI_F / 8.0f;
            float const px = bot->GetPositionX() + std::cos(a) * step;
            float const py = bot->GetPositionY() + std::sin(a) * step;
            float const pz = bot->GetMap()->GetHeight(px, py, bot->GetPositionZ() + 4.0f);
            if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || std::fabs(pz - bot->GetPositionZ()) > 2.0f) continue;
            if (NearestOperaSpotlight(bot, px, py) < radius + margin) continue;
            if (!OperaHealerReach(support, px, py, pz) || !bot->IsWithinLOS(px, py, pz + 1.0f, true) ||
                !mob->IsWithinLOS(px, py, pz + 1.0f, true)) continue;
            if (!bot->GetTerrain()->IsOutdoors(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()) &&
                bot->GetTerrain()->IsOutdoors(px, py, pz)) continue;
            candidates.push_back({px, py, pz, -step});
        }
    // Shortest leg first (the mob follows, threat must not lapse).
    std::stable_sort(candidates.begin(), candidates.end(), [](Candidate const& l, Candidate const& r) { return l.score > r.score; });
    std::list<Unit*> nearby;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, 40.0f);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
    Cell::VisitAllObjects(bot, searcher, 40.0f);
    for (size_t i = 0; i < std::min(size_t(10), candidates.size()); ++i)
    {
        auto const& spot = candidates[i];
        PathFinder finder(bot); finder.setPathLengthLimit(24.0f);
        if (!finder.calculate(spot.x, spot.y, spot.z) || !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT))) continue;
        auto const points = finder.getPath();
        if (points.size() < 2 || std::hypot(points.back().x - spot.x, points.back().y - spot.y) > 0.75f) continue;
        bool valid = true;
        float distance = 0.0f;
        for (size_t p = 1; valid && p < points.size(); ++p)
        {
            auto const a = points[p - 1], b = points[p];
            distance += (b - a).length();
            int const samples = std::max(1, int(std::ceil((b - a).length() * 2.0f)));
            for (int j = 1; valid && j <= samples; ++j)
            {
                auto const point = a + (b - a) * (float(j) / samples);
                float const floor = bot->GetMap()->GetHeight(point.x, point.y, point.z + 4.0f);
                if (!std::isfinite(floor) || floor <= INVALID_HEIGHT || std::fabs(floor - point.z) > 1.5f ||
                    std::fabs(point.z - bot->GetPositionZ()) > 2.0f) { valid = false; break; }
                for (Unit* other : nearby)
                    if (other && other != mob && other->IsAlive() && other->CanAttackOnSight(bot) &&
                        !IsGroupEngagedAoeTarget(ai, other) && other->GetDistance(point.x, point.y, point.z) < other->GetAttackDistance(bot) + 3.0f)
                    { valid = false; break; }
            }
        }
        if (!valid || distance > 14.0f) continue;
        x = state.x = spot.x; y = state.y = spot.y; z = state.z = spot.z;
        value->Set(state);
        return true;
    }
    state.retryAfter = state.planned + 2500;
    value->Set(state);
    GroupBotTrace::LogReason(ai, "opera_spotlight_position", "no_safe_step_out_of_spotlight", mob,
        "spotlight_radius=" + std::to_string(radius));
    return false;
}

uint32 Karazhan::CountIllhoofImps(IllhoofEncounter const& fight, float x, float y, float z, float radius)
{
    if (!fight.active || radius <= 0.0f) return 0;
    uint32 count = 0;
    for (Unit* imp : fight.imps)
    {
        float const dx = imp->GetPositionX() - x, dy = imp->GetPositionY() - y, dz = imp->GetPositionZ() - z;
        // Use centers: GetDistance() subtracts bounding radius and can count a stray outside the footprint.
        if (imp->IsAlive() && dx * dx + dy * dy + dz * dz <= radius * radius) ++count;
    }
    return count;
}

Unit* Karazhan::GetIllhoofBlizzardTarget(PlayerbotAI* ai)
{
    auto const fight = GetIllhoofEncounter(ai);
    SpellEntry const* info = sServerFacade.LookupSpellInfo(
        ai->GetAiObjectContext()->GetValue<uint32>("spell id", "blizzard")->Get());
    float const radius = IllhoofBlizzardRadius(info);
    Unit* best = nullptr;
    uint32 bestCount = 2;
    for (Unit* imp : fight.imps)
    {
        uint32 const count = CountIllhoofImps(fight, imp->GetPositionX(), imp->GetPositionY(), imp->GetPositionZ(), radius);
        if (count > bestCount || (best && count == bestCount &&
            (imp->GetHealth() < best->GetHealth() ||
             (imp->GetHealth() == best->GetHealth() && imp->GetObjectGuid() < best->GetObjectGuid()))))
        { best = imp; bestCount = count; }
    }
    return best;
}

bool Karazhan::IllhoofBlizzardChannelValid(PlayerbotAI* ai)
{
    Spell* channel = ai->GetBot()->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
    if (!channel || channel->m_spellInfo->SpellFamilyName != SPELLFAMILY_MAGE ||
        !(channel->m_spellInfo->SpellFamilyFlags & uint64(0x80))) return false;
    float x, y, z;
    channel->m_targets.getDestination(x, y, z);
    return CountIllhoofImps(GetIllhoofEncounter(ai), x, y, z, IllhoofBlizzardRadius(channel->m_spellInfo)) >= 3;
}

bool Karazhan::IllhoofSeedCastValid(PlayerbotAI* ai)
{
    Spell* cast = ai->GetBot()->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    return cast && cast->m_spellInfo->Id == 27243 &&
        IllhoofImpAoe(ai, "seed of corruption", cast->m_targets.getUnitTarget());
}

bool Karazhan::GetIllhoofPortalAnchor(IllhoofEncounter const& fight, float& x, float& y, float& z)
{
    if (fight.portals.empty()) return false;
    x = y = z = 0.0f;
    for (Unit* portal : fight.portals)
    {
        x += portal->GetPositionX(); y += portal->GetPositionY(); z += portal->GetPositionZ();
    }
    float const count = static_cast<float>(fight.portals.size());
    x /= count; y /= count; z /= count;
    // Step 2 yd away from the boss anchor. Both portals stay inside the 8 yd
    // Consecration while Ilhoof stays out, so it does not build boss threat.
    float const dx = x + 11240.6104f, dy = y + 1704.2660f, distance = std::sqrt(dx * dx + dy * dy);
    if (distance > 0.1f)
    {
        x += dx / distance * 2.0f; y += dy / distance * 2.0f;
    }
    return true;
}

bool Karazhan::IllhoofOnPortalDuty(PlayerbotAI* ai)
{
    auto const fight = GetIllhoofEncounter(ai);
    Player* bot = ai->GetBot();
    // Drag a Kil'rek already on the tank. A Kil'rek on anyone else is won back
    // first, using the same rule as the main tank's boss anchor.
    return fight.active && !fight.portals.empty() && bot == GetIllhoofOffTank(ai) &&
        (!fight.kilrek || fight.kilrek->GetVictim() == bot);
}

bool Karazhan::IllhoofShouldConsecrate(PlayerbotAI* ai)
{
    auto const fight = GetIllhoofEncounter(ai);
    Player* bot = ai->GetBot();
    float x, y, z;
    return fight.active && bot->getClass() == CLASS_PALADIN && bot == GetIllhoofOffTank(ai) &&
        GetIllhoofPortalAnchor(fight, x, y, z) && bot->GetDistance(x, y, z) <= 3.0f;
}

bool Karazhan::IllhoofAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    auto const fight = GetIllhoofEncounter(ai);
    if (!fight.active || !spell) return true;
    Player* bot = ai->GetBot();
    // Neither friendly-target Righteous Defense nor direct taunts may pull
    // Ilhoof off the main tank or Kil'rek off the assigned tank.
    if (spell->Id == 31789 && bot != GetAttumenMainTank(ai)) return false;
    for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
        if (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME)
            return (target == fight.boss && bot == GetAttumenMainTank(ai)) ||
                (target == fight.kilrek && bot == GetIllhoofOffTank(ai)) ||
                (target && target->GetEntry() == NPC_FIENDISH_IMP && bot == GetIllhoofOffTank(ai));
    // AoE ground spells must be classified before the positive/self branch.
    if (spell->SpellFamilyName == SPELLFAMILY_MAGE && (spell->SpellFamilyFlags & uint64(0x80)))
        return IllhoofImpAoe(ai, "blizzard", target ? target : fight.imp);
    if (spell->Id == 27243) return IllhoofImpAoe(ai, "seed of corruption", target);
    if (spell->Id == 26573 || spell->Id == 20116 || spell->Id == 20922 ||
        spell->Id == 20923 || spell->Id == 20924 || spell->Id == 27173)
        return bot == GetIllhoofOffTank(ai);
    if (IsPositiveSpell(spell, bot, target)) return true;
    if (bot->getClass() == CLASS_WARLOCK && spell->SpellFamilyName == SPELLFAMILY_WARLOCK &&
        (spell->SpellFamilyFlags & uint64(0x402)))
        return target == fight.boss && (!fight.chains || fight.imps.size() >= 3);
    // Tank pack attacks remain available; other roles retain single-target
    // focus so their generic AoE does not divert damage into small imps.
    if (IsAreaOfEffectSpell(spell)) return bot == GetIllhoofOffTank(ai) && !fight.chains;
    return IllhoofAllowsAttack(ai, target);
}

bool Karazhan::GetIllhoofPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    auto const fight = GetIllhoofEncounter(ai);
    if (!fight.active) return false;
    Player* bot = ai->GetBot();
    if (bot == GetAttumenMainTank(ai))
    {
        // Drag only a boss already on the tank. Walking to the anchor while
        // Ilhoof chases someone else alternated with reach melee every second
        // and left the tank with no threat (2026-10-25 wipe).
        if (fight.boss->GetVictim() != bot) return false;
        x = -11240.6104f; y = -1704.2660f; z = 179.2368f;
    }
    else if (IllhoofOnPortalDuty(ai))
        GetIllhoofPortalAnchor(fight, x, y, z);
    else if (!PlayerbotAI::IsTank(bot) && (ai->IsRanged(bot) || PlayerbotAI::IsHeal(bot)))
    {
        x = -11234.3779f; y = -1700.3862f; z = 179.2368f;
        Unit* target = GetIllhoofTarget(ai);
        if (target && (target->GetDistance(x, y, z) > 27.0f || !target->IsWithinLOS(x, y, z + 1.5f, true))) return false;
        if (PlayerbotAI::IsHeal(bot))
            if (Group* group = bot->GetGroup())
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                    if (Player* member = ref->getSource())
                        if (member->IsAlive() && member->GetMap() == bot->GetMap() && member->IsInCombat() &&
                            (member->GetDistance(x, y, z) > 35.0f || !member->IsWithinLOS(x, y, z + 1.5f, true))) return false;
    }
    else return false; // melee/offtank pursuit belongs to ordinary reach actions
    float ground = z; bot->UpdateAllowedPositionZ(x, y, ground);
    if (ground <= INVALID_HEIGHT || std::abs(ground - z) > 3.0f ||
        !bot->IsWithinLOS(x, y, z + 1.5f, true) ||
        (bot->GetTerrain() && bot->GetTerrain()->IsOutdoors(x, y, z))) return false;
    return true;
}

bool Karazhan::IllhoofNeedsPosition(PlayerbotAI* ai)
{
    float x, y, z;
    // The tank's anchor tolerates boss-hitbox jostle instead of re-stepping each second.
    float const tolerance = ai->GetBot() == GetAttumenMainTank(ai) ? 3.0f : 2.0f;
    return GetIllhoofPosition(ai, x, y, z) && ai->GetBot()->GetDistance(x, y, z) > tolerance;
}

namespace
{
    bool LivingMember(Player* bot, Player* member)
    {
        return member && member->IsInWorld() && member->IsAlive() && member->GetMap() == bot->GetMap();
    }
    bool AssignedOfftank(Player* member)
    {
        return member && member->GetPlayerbotAI() && IsOfftank(member->GetPlayerbotAI());
    }
    class AttumenCheck
    {
    public:
        explicit AttumenCheck(Player* bot) : bot(bot) {}
        WorldObject const& GetFocusObject() const { return *bot; }
        bool operator()(Unit* unit)
        {
            return unit && unit->IsAlive() && (unit->GetEntry() == NPC_MIDNIGHT ||
                unit->GetEntry() == NPC_ATTUMEN || unit->GetEntry() == NPC_ATTUMEN_MOUNTED) &&
                bot->IsWithinDistInMap(unit, 120.0f);
        }
    private:
        Player* bot;
    };
    bool IsAttumenEntry(Unit* target)
    {
        return target && (target->GetEntry() == NPC_MIDNIGHT || target->GetEntry() == NPC_ATTUMEN ||
            target->GetEntry() == NPC_ATTUMEN_MOUNTED);
    }
}

AttumenEncounter Karazhan::GetAttumenEncounter(PlayerbotAI* ai)
{
    AttumenEncounter result;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_KARAZHAN) return result;
    auto value = ai->GetAiObjectContext()->GetValue<AttumenState>("attumen state");
    AttumenState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (!state.scanned || now - state.scanned >= 100)
    {
        ObjectGuid mounted = state.mounted;
        state.midnight = state.rider = state.mounted = ObjectGuid();
        std::list<Unit*> creatures;
        AttumenCheck check(bot);
        MaNGOS::UnitListSearcher<AttumenCheck> searcher(creatures, check);
        Cell::VisitAllObjects(bot, searcher, 120.0f);
        for (Unit* unit : creatures)
        {
            if (unit->GetEntry() == NPC_MIDNIGHT) state.midnight = unit->GetObjectGuid();
            if (unit->GetEntry() == NPC_ATTUMEN) state.rider = unit->GetObjectGuid();
            if (unit->GetEntry() == NPC_ATTUMEN_MOUNTED) state.mounted = unit->GetObjectGuid();
        }
        if (state.mounted && state.mounted != mounted) state.mountedSince = now;
        state.scanned = now;
    }
    auto resolve = [ai](ObjectGuid guid) -> Unit*
    {
        Unit* unit = guid ? ai->GetUnit(guid) : nullptr;
        return unit && unit->IsInWorld() && unit->IsAlive() && unit->GetMap() == ai->GetBot()->GetMap() ? unit : nullptr;
    };
    result.midnight = resolve(state.midnight);
    result.rider = resolve(state.rider);
    result.mounted = resolve(state.mounted);
    result.active = (result.midnight && result.midnight->IsInCombat()) ||
        (result.rider && result.rider->IsInCombat()) ||
        (result.mounted && (result.mounted->IsInCombat() || bot->IsInCombat()));
    bool const pending = AttumenPolicy::MountPending(result.midnight != nullptr, result.rider != nullptr,
        result.midnight ? result.midnight->GetHealthPercent() : 100.0f,
        result.rider ? result.rider->GetHealthPercent() : 100.0f);
    if (result.active)
    {
        state.lastSeen = now;
        state.transition = pending && !result.mounted;
        if (!state.anchored)
        {
            Unit* boss = result.midnight ? result.midnight : (result.rider ? result.rider : result.mounted);
            float x = 0.0f, y = 0.0f; uint32 count = 0;
            if (Group* group = bot->GetGroup())
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                    if (Player* member = ref->getSource())
                        if (LivingMember(bot, member) && !PlayerbotAI::IsTank(member))
                        { x += member->GetPositionX(); y += member->GetPositionY(); ++count; }
            state.awayAngle = count ? std::atan2(boss->GetPositionY() - y / count, boss->GetPositionX() - x / count) : boss->GetOrientation();
            state.anchored = true;
        }
    }
    // Preserve the lock through the short despawn/summon gap, but never keep
    // an encounter strategy indefinitely after a wipe or absent boss.
    else if (state.transition && bot->IsInCombat() && now - state.lastSeen < 8000) result.active = true;
    result.transition = result.active && (pending || state.transition) && !result.mounted;
    value->Set(state);
    return result;
}

Player* Karazhan::GetAttumenMainTank(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot(); Group* group = bot->GetGroup();
    if (!group) return PlayerbotAI::IsTank(bot) ? bot : nullptr;
    Player* first = nullptr; Player* unassigned = nullptr;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!LivingMember(bot, member) || !PlayerbotAI::IsTank(member)) continue;
        if (member->GetObjectGuid() == group->GetMainTankGuid()) return member;
        if (!first || member->GetObjectGuid() < first->GetObjectGuid()) first = member;
        if (!AssignedOfftank(member) && (!unassigned || member->GetObjectGuid() < unassigned->GetObjectGuid())) unassigned = member;
    }
    return unassigned ? unassigned : first;
}

Player* Karazhan::GetAttumenOffTank(PlayerbotAI* ai)
{
    Player* main = GetAttumenMainTank(ai); Player* first = nullptr; Player* assigned = nullptr;
    if (Group* group = ai->GetBot()->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!LivingMember(ai->GetBot(), member) || member == main || !PlayerbotAI::IsTank(member)) continue;
            if (!first || member->GetObjectGuid() < first->GetObjectGuid()) first = member;
            if (AssignedOfftank(member) && (!assigned || member->GetObjectGuid() < assigned->GetObjectGuid())) assigned = member;
        }
    return assigned ? assigned : first;
}

Unit* Karazhan::GetAttumenTarget(PlayerbotAI* ai)
{
    AttumenEncounter const fight = GetAttumenEncounter(ai);
    if (!fight.active || fight.transition) return nullptr;
    if (fight.mounted) return fight.mounted;
    if (ai->GetBot() == GetAttumenMainTank(ai) && fight.rider) return fight.rider;
    return fight.midnight;
}

bool Karazhan::AttumenDamageSafe(PlayerbotAI* ai, Unit* target)
{
    AttumenEncounter const fight = GetAttumenEncounter(ai);
    if (!fight.active) return true;
    if (fight.transition || !target || target != GetAttumenTarget(ai)) return false;
    Player* tank = fight.mounted || target == fight.rider ? GetAttumenMainTank(ai) : GetAttumenOffTank(ai);
    if (!tank) tank = GetAttumenMainTank(ai);
    if (ai->GetBot() == tank) return true;
    if (!tank) return false;
    ThreatManager& threat = sServerFacade.GetThreatManager(target);
    auto state = ai->GetAiObjectContext()->GetValue<AttumenState>("attumen state")->Get();
    return AttumenPolicy::ThreatReady(threat.getThreat(ai->GetBot()),
        ai->GetBot()->GetPet() ? threat.getThreat(ai->GetBot()->GetPet()) : 0.0f, threat.getThreat(tank),
        target->GetVictim() == tank, WorldTimer::getMSTime() - state.mountedSince, fight.mounted != nullptr);
}

bool Karazhan::AttumenAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    if (!GetAttumenEncounter(ai).active) return true;
    return !PlayerbotAI::IsHeal(ai->GetBot()) && target == GetAttumenTarget(ai) && AttumenDamageSafe(ai, target);
}

bool Karazhan::AttumenAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!GetAttumenEncounter(ai).active || !spell) return true;
    // Righteous Defense redirects friendly-target casts through a triggered
    // taunt; its positive parent must not bypass the immunity gate.
    if (spell->Id == 31789) return false;
    if (IsPositiveSpell(spell, ai->GetBot(), target)) return true;
    // Attumen's taunt immunity applies to both taunt auras and forced attacks.
    if (IsAttumenEntry(target))
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME) return false;
    if (IsAreaOfEffectSpell(spell)) return false;
    return AttumenAllowsAttack(ai, target);
}

void Karazhan::StopAttumenDamage(PlayerbotAI* ai, bool clearTarget)
{
    Player* bot = ai->GetBot();
    for (Unit* actor : {static_cast<Unit*>(bot), static_cast<Unit*>(bot->GetPet())})
    {
        if (!actor) continue;
        if (actor->GetVictim()) actor->AttackStop();
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL, CURRENT_MELEE_SPELL})
        {
            Spell* spell = actor->GetCurrentSpell(type);
            if (spell && !IsPositiveSpell(spell->m_spellInfo, actor, spell->m_targets.getUnitTarget()))
                actor->InterruptSpell(type, false);
        }
        if (actor != bot)
        {
            // Use normal pet commands so an old COMMAND_ATTACK cannot reacquire
            // a target during the threat reset; AttackAction resumes explicit attacks.
            WorldPacket passive(CMSG_PET_ACTION);
            passive << actor->GetObjectGuid() << uint32((ACT_REACTION << 24) | REACT_PASSIVE) << uint64(0);
            bot->GetSession()->HandlePetAction(passive);
            WorldPacket follow(CMSG_PET_ACTION);
            follow << actor->GetObjectGuid() << uint32((ACT_COMMAND << 24) | COMMAND_FOLLOW) << uint64(0);
            bot->GetSession()->HandlePetAction(follow);
        }
    }
    if (clearTarget)
    {
        bot->SetSelectionGuid(ObjectGuid());
        ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(nullptr);
    }
}

bool Karazhan::GetAttumenPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    AttumenEncounter const fight = GetAttumenEncounter(ai);
    if (!fight.active || fight.transition) return false;
    Player* bot = ai->GetBot();
    Unit* boss = fight.mounted ? fight.mounted : (fight.rider ? fight.rider : fight.midnight);
    Player* main = GetAttumenMainTank(ai); Player* off = GetAttumenOffTank(ai);
    bool const holding = bot == main || (!fight.mounted && bot == off);
    if (holding) boss = GetAttumenTarget(ai);
    bool const melee = !holding && !PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot);
    if (melee) boss = GetAttumenTarget(ai);
    if (!boss) return false;
    auto state = ai->GetAiObjectContext()->GetValue<AttumenState>("attumen state")->Get();
    float const angle = holding ? state.awayAngle + (boss == fight.rider ? 0.6f : 0.0f) : boss->GetOrientation() + M_PI_F;
    float radius = holding || melee ? 2.5f : 6.0f;
    if (!holding && bot->getClass() == CLASS_HUNTER) radius = 7.0f;
    AttumenPolicy::Position(boss->GetPositionX(), boss->GetPositionY(), angle, radius, x, y);
    if (melee && fight.rider && boss == fight.midnight)
    {
        // Melee must reach Midnight while avoiding the rider's cleave too.
        // Search Midnight's rear arc; never spend every update walking to the
        // rear of the rider when it is out of reach of the DPS focus target.
        bool found = false;
        for (float offset : {0.0f, 0.3f, -0.3f, 0.6f, -0.6f, 0.9f, -0.9f})
        {
            AttumenPolicy::Position(boss->GetPositionX(), boss->GetPositionY(), angle + offset, radius, x, y);
            if (fight.rider->GetDistance2d(x, y) > 12.0f || AttumenPolicy::Behind(fight.rider->GetPositionX(),
                fight.rider->GetPositionY(), fight.rider->GetOrientation(), x, y, false)) { found = true; break; }
        }
        if (!found) return false;
    }
    z = boss->GetPositionZ(); bot->UpdateAllowedPositionZ(x, y, z);
    return true;
}

bool Karazhan::AttumenNeedsPosition(PlayerbotAI* ai)
{
    AttumenEncounter const fight = GetAttumenEncounter(ai);
    if (!fight.active || fight.transition) return false;
    Player* bot = ai->GetBot();
    bool const holding = bot == GetAttumenMainTank(ai) || (!fight.mounted && bot == GetAttumenOffTank(ai));
    if (holding)
    {
        float x, y, z;
        if (!GetAttumenPosition(ai, x, y, z)) return false;
        return bot->GetDistance2d(x, y) > 1.5f;
    }
    Unit* boss = fight.mounted ? fight.mounted : (fight.rider ? fight.rider : fight.midnight);
    if (!boss) return false;
    // Do not orbit a boss while it is following/charging this support player.
    if (boss->GetVictim() == bot) return false;
    Unit* target = GetAttumenTarget(ai);
    bool const riderDanger = boss->GetDistance(bot) <= 12.0f && !AttumenPolicy::Behind(boss->GetPositionX(), boss->GetPositionY(), boss->GetOrientation(),
        bot->GetPositionX(), bot->GetPositionY(), fight.mounted != nullptr);
    if (target && !PlayerbotAI::IsHeal(bot) && ai->IsRanged(bot) &&
        AttumenPolicy::RangedNeedsCloser(bot->IsWithinLOSInMap(target), bot->GetDistance(target)))
    {
        // Out of sight or range of the focus target (e.g. started the pull away
        // from the group): walk to the stack slot, but do not spin once there.
        float x, y, z;
        if (GetAttumenPosition(ai, x, y, z) && bot->GetDistance2d(x, y) > 1.5f) return true;
    }
    Unit* horse = !fight.mounted && !PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot) ? fight.midnight : nullptr;
    bool const horseFront = horse && !AttumenPolicy::Behind(horse->GetPositionX(), horse->GetPositionY(), horse->GetOrientation(),
        bot->GetPositionX(), bot->GetPositionY(), false);
    return (fight.mounted && !AttumenPolicy::Behind(boss->GetPositionX(), boss->GetPositionY(), boss->GetOrientation(),
        bot->GetPositionX(), bot->GetPositionY(), true)) || riderDanger || horseFront ||
        (!PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot) && target && !bot->CanReachWithMeleeAttack(target));
}

Player* Karazhan::GetAttumenCurseTarget(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!GetAttumenEncounter(ai).active || (bot->getClass() != CLASS_MAGE && bot->getClass() != CLASS_DRUID)) return nullptr;
    Player* best = nullptr; int score = -1;
    auto consider = [&](Player* member)
    {
        if (!LivingMember(bot, member) || !member->HasAura(SPELL_INTANGIBLE_PRESENCE) ||
            !ai->CanCastSpell(bot->getClass() == CLASS_MAGE ? 475u : 2782u, member, 0)) return;
        int const priority = PlayerbotAI::IsTank(member) ? 3 : (PlayerbotAI::IsHeal(member) ? 1 : 2);
        if (priority > score) { best = member; score = priority; }
    };
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next()) consider(ref->getSource());
    else consider(bot);
    return best;
}

bool Karazhan::IsCuratorFlare(Unit* unit)
{
    return unit && (unit->GetEntry() == 17096 || unit->GetEntry() == 19781 ||
        unit->GetEntry() == 19782 || unit->GetEntry() == 19783);
}

CuratorEncounter Karazhan::GetCuratorEncounter(PlayerbotAI* ai)
{
    CuratorEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_KARAZHAN) return fight;
    auto value = ai->GetAiObjectContext()->GetValue<CuratorState>("curator state");
    CuratorState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 100)
    {
        state.boss = ObjectGuid(); state.flares.clear();
        std::list<Unit*> units;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, 120.0f);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, 120.0f);
        for (Unit* unit : units)
        {
            if (!unit || !unit->IsAlive() || !unit->IsInWorld() || unit->GetMap() != bot->GetMap()) continue;
            if (unit->GetEntry() == NPC_CURATOR && IsGroupEngagedAoeTarget(ai, unit)) state.boss = unit->GetObjectGuid();
            if (IsCuratorFlare(unit) && IsGroupEngagedAoeTarget(ai, unit)) state.flares.push_back(unit->GetObjectGuid());
        }
        state.scanned = now; value->Set(state);
    }
    auto resolve = [&](ObjectGuid guid) -> Unit*
    {
        Unit* unit = guid ? ai->GetUnit(guid) : nullptr;
        return unit && unit->IsAlive() && unit->IsInWorld() && unit->GetMap() == bot->GetMap() && unit->IsInCombat() ? unit : nullptr;
    };
    fight.boss = resolve(state.boss);
    if (!fight.boss) return fight;
    fight.active = true;
    fight.evocation = fight.boss->HasAura(SPELL_CURATOR_EVOCATION);
    if (Spell* channel = fight.boss->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
        fight.evocation = fight.evocation || channel->m_spellInfo->Id == SPELL_CURATOR_EVOCATION;
    fight.enraged = fight.boss->HasAura(SPELL_CURATOR_ENRAGE) || fight.boss->GetHealthPercent() < 15.0f;
    // Every DPS uses the same weakest flare, then GUID tie-break. This drains
    // overlapping adds rather than splitting damage or following raid skull.
    for (ObjectGuid guid : state.flares)
        if (Unit* flare = resolve(guid))
            if (flare->IsWithinDistInMap(fight.boss, 70.0f) &&
                (!fight.flare || flare->GetHealth() < fight.flare->GetHealth() ||
                 (flare->GetHealth() == fight.flare->GetHealth() && flare->GetObjectGuid() < fight.flare->GetObjectGuid())))
                fight.flare = flare;
    return fight;
}

Unit* Karazhan::GetCuratorTarget(PlayerbotAI* ai)
{
    CuratorEncounter const fight = GetCuratorEncounter(ai);
    if (!fight.active || PlayerbotAI::IsHeal(ai->GetBot())) return nullptr;
    // The second tank must stay second on Curator, not chase fixated flares.
    if (ai->GetBot() == GetAttumenMainTank(ai) || ai->GetBot() == GetAttumenOffTank(ai)) return fight.boss;
    return fight.flare ? fight.flare : fight.boss;
}

bool Karazhan::CuratorDamageSafe(PlayerbotAI* ai, Unit* target)
{
    CuratorEncounter const fight = GetCuratorEncounter(ai);
    if (!fight.active) return true;
    if (!target || target != GetCuratorTarget(ai)) return false;
    if (IsCuratorFlare(target)) return true; // fixated add; never wait for tank threat
    Player* main = GetAttumenMainTank(ai); Player* off = GetAttumenOffTank(ai);
    Player* bot = ai->GetBot();
    if (bot == main) return true;
    // Evocation channels with no victim change; the tank must still be first.
    if (!main || (fight.boss->GetVictim() != main && !fight.evocation)) return false;
    ThreatManager& threat = sServerFacade.GetThreatManager(fight.boss);
    float const mainThreat = threat.getThreat(main);
    float const offThreat = off ? threat.getThreat(off) : 0.0f;
    // Before 2026-10-14 DPS used min(main, off) * 0.85: a bolt tank with no
    // threat (offtank skull gate, unreachable, dead) froze all boss damage,
    // including the whole Evocation burn.
    bool const offReady = off && CuratorPolicy::OffReady(off->IsAlive(),
        sServerFacade.GetDistance2d(off, fight.boss), offThreat, mainThreat);
    auto allowed = [&](Unit* actor)
    {
        return CuratorPolicy::ThreatAllowed(threat.getThreat(actor), mainThreat, offThreat,
            false, bot == off, offReady, fight.evocation);
    };
    return allowed(bot) && (!bot->GetPet() || allowed(bot->GetPet()));
}

bool Karazhan::CuratorAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    if (!GetCuratorEncounter(ai).active) return true;
    return !PlayerbotAI::IsHeal(ai->GetBot()) && CuratorDamageSafe(ai, target);
}

bool Karazhan::CuratorTankNeedsThreat(PlayerbotAI* ai, CuratorEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active || !PlayerbotAI::IsTank(bot)) return false;
    Player* main = GetAttumenMainTank(ai);
    bool const isMain = bot == main;
    if (!isMain && (bot != GetAttumenOffTank(ai) || !CuratorAllowsAttack(ai, fight.boss))) return false;

    ThreatManager& threat = sServerFacade.GetThreatManager(fight.boss);
    float const own = threat.getThreat(bot);
    if (isMain && !fight.evocation && fight.boss->GetVictim() != bot) return true;
    if (!isMain && own < threat.getThreat(main) * CuratorPolicy::OFF_READY_SHARE) return true;

    float rival = 0.0f;
    for (HostileReference const* ref : threat.getThreatList())
    {
        ObjectGuid const guid = ref->getUnitGuid();
        // Pets and totems can pull melee aggro. Hateful Bolt ranks players only.
        if (guid != bot->GetObjectGuid() && (isMain || (guid.IsPlayer() && guid != main->GetObjectGuid())))
            rival = std::max(rival, ref->getThreat());
    }
    return !CuratorPolicy::HasThreatLead(own, rival, isMain ? 1.20f : 1.15f);
}

bool Karazhan::CuratorAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    CuratorEncounter const fight = GetCuratorEncounter(ai);
    if (!fight.active || !spell) return true;
    // Friendly Righteous Defense is also a taunt; only the main tank may use
    // it. The bolt tank must never taunt over the main tank's first place.
    if (spell->Id == 31789 && ai->GetBot() != GetAttumenMainTank(ai)) return false;
    bool taunt = false, chain = false;
    for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
    {
        taunt = taunt || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME;
        chain = chain || spell->EffectChainTarget[i] > 1;
    }
    // Persistent ground AoE can otherwise look positive when cast on self.
    bool const groundAoe = spell->Id == 26573 || spell->Id == 20116 || spell->Id == 20922 ||
        spell->Id == 20923 || spell->Id == 20924 || spell->Id == 27173;
    // Tanks keep Consecration/Avenger's Shield: flares near Curator should
    // take the splash and both tanks need the threat. Still threat-capped,
    // and the Bolt tank never uses an AoE taunt (Challenging Shout/Roar).
    bool const tank = ai->GetBot() == GetAttumenMainTank(ai) || ai->GetBot() == GetAttumenOffTank(ai);
    if (tank && (groundAoe || ((IsAreaOfEffectSpell(spell) || chain) && !IsPositiveSpell(spell, ai->GetBot(), target))))
    {
        if (taunt && ai->GetBot() != GetAttumenMainTank(ai)) return false;
        return CuratorAllowsAttack(ai, fight.boss);
    }
    if (groundAoe) return false;
    if (IsPositiveSpell(spell, ai->GetBot(), target)) return true;
    if (IsAreaOfEffectSpell(spell) || chain) return false;
    if (target == fight.boss)
    {
        if (spell->SchoolMask == SPELL_SCHOOL_MASK_ARCANE) return false;
        if (taunt && ai->GetBot() != GetAttumenMainTank(ai)) return false;
    }
    return CuratorAllowsAttack(ai, target);
}

namespace
{
    bool CuratorSupport(PlayerbotAI* ai, Player* member)
    {
        return !PlayerbotAI::IsTank(member) && (PlayerbotAI::IsHeal(member) || ai->IsRanged(member));
    }

    bool CuratorReservation(Player* member, ObjectGuid boss, CuratorState& state)
    {
        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        if (!memberAi) return false;
        auto value = memberAi->GetAiObjectContext()->GetValue<CuratorState>("curator state");
        if (!value) return false;
        state = value->Get();
        return state.boss == boss && state.moveReserved && sServerFacade.isMoving(member) &&
            WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 8000;
    }

    bool CuratorTankCrowded(PlayerbotAI* ai, CuratorEncounter const& fight)
    {
        Player* bot = ai->GetBot();
        // A taunt can set the victim before the tank has a durable threat lead.
        if (bot != GetAttumenMainTank(ai) || fight.boss->GetVictim() != bot ||
            !bot->CanReachWithMeleeAttack(fight.boss) || CuratorTankNeedsThreat(ai, fight) ||
            ai->GetAiObjectContext()->GetValue<CuratorState>("curator state")->Get().tankTravel >= 12.0f) return false;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->getSource())
                    if (member != bot && LivingMember(bot, member) && CuratorSupport(ai, member) &&
                        sServerFacade.GetDistance2d(bot, member) < 12.0f) return true;
        return false;
    }

    // Main tank holds Curator in place (Evocation keeps the old victim).
    bool CuratorSettled(PlayerbotAI* ai, CuratorEncounter const& fight)
    {
        Player* mainTank = GetAttumenMainTank(ai);
        return mainTank && (fight.boss->GetVictim() == mainTank || fight.evocation) &&
            sServerFacade.GetDistance2d(mainTank, fight.boss) < 12.0f;
    }

    // Hunters keep 8 yards, except from a flare fixated on themselves:
    // kiting a fixated flare only drags Arcing Sear through the raid.
    bool CuratorHunterTooClose(Player* bot, Unit* focus, float x, float y, float z)
    {
        return bot->getClass() == CLASS_HUNTER && focus && focus->GetVictim() != bot && focus->GetDistance(x, y, z) < 8.0f;
    }

    // A support bot already walking to its own slot/reservation is not an
    // obstacle: slots are distinct, and its destination is checked instead.
    bool CuratorRelocating(PlayerbotAI* ai, Player* member)
    {
        return member->GetPlayerbotAI() && CuratorSupport(ai, member) && sServerFacade.isMoving(member);
    }

    // Shared destination checks: floor, LoS, WMO seam, healer reach of both tanks.
    bool CuratorSpotValid(PlayerbotAI* ai, CuratorEncounter const& fight, float px, float py, float& pz)
    {
        Player* bot = ai->GetBot();
        pz = fight.boss->GetPositionZ(); bot->UpdateAllowedPositionZ(px, py, pz);
        if (!std::isfinite(pz) || std::fabs(pz - fight.boss->GetPositionZ()) > 3.0f ||
            !bot->IsWithinLOS(px, py, pz + 1.0f, true) || !fight.boss->IsWithinLOS(px, py, pz + 1.0f, true)) return false;
        if (!fight.boss->GetTerrain()->IsOutdoors(fight.boss->GetPositionX(), fight.boss->GetPositionY(), fight.boss->GetPositionZ()) &&
            bot->GetTerrain()->IsOutdoors(px, py, pz)) return false;
        if (PlayerbotAI::IsHeal(bot))
            for (Player* tank : { GetAttumenMainTank(ai), GetAttumenOffTank(ai) })
                if (tank && (tank->GetDistance(px, py, pz) > 30.0f || !tank->IsWithinLOS(px, py, pz + 1.0f, true))) return false;
        return true;
    }

    float CuratorClearance(PlayerbotAI* ai, CuratorEncounter const& fight, float px, float py, float pz, bool ignoreRelocating)
    {
        Player* bot = ai->GetBot();
        float clearance = 40.0f;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->getSource())
                    if (member != bot && LivingMember(bot, member))
                    {
                        if (!ignoreRelocating || !CuratorRelocating(ai, member))
                            clearance = std::min(clearance, member->GetDistance(px, py, pz));
                        CuratorState reservation;
                        if (CuratorReservation(member, fight.boss->GetObjectGuid(), reservation))
                            clearance = std::min(clearance, std::hypot(px - reservation.moveX, py - reservation.moveY) - 2.0f);
                    }
        return clearance;
    }

    // Gruul/Maulgar-style fixed slot: support rank on an arc behind Curator.
    bool CuratorSupportSlot(PlayerbotAI* ai, CuratorEncounter const& fight, Unit* focus, float& x, float& y, float& z)
    {
        Player* bot = ai->GetBot();
        Player* mainTank = GetAttumenMainTank(ai);
        Group* group = bot->GetGroup();
        if (!mainTank || !group) return false;
        uint32 rank = 0, count = 0;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource())
                if (LivingMember(bot, member) && CuratorSupport(ai, member))
                { ++count; if (member->GetObjectGuid() < bot->GetObjectGuid()) ++rank; }
        float const tankAngle = std::atan2(mainTank->GetPositionY() - fight.boss->GetPositionY(),
            mainTank->GetPositionX() - fight.boss->GetPositionX());
        float const slot = CuratorPolicy::SlotAngle(rank, count, tankAngle);
        float const radius = PlayerbotAI::IsHeal(bot) ? CuratorPolicy::HEALER_RADIUS : CuratorPolicy::RANGED_RADIUS;
        float const degree = M_PI_F / 180.0f;
        for (float offset : { 0.0f, 10.0f * degree, -10.0f * degree, 20.0f * degree, -20.0f * degree })
            for (float r : { radius, radius - 3.0f, radius + 3.0f })
            {
                float const px = fight.boss->GetPositionX() + r * std::cos(slot + offset);
                float const py = fight.boss->GetPositionY() + r * std::sin(slot + offset);
                float pz;
                if (!CuratorSpotValid(ai, fight, px, py, pz)) continue;
                if (focus && (focus->GetDistance(px, py, pz) > 27.0f || CuratorHunterTooClose(bot, focus, px, py, pz))) continue;
                if (CuratorClearance(ai, fight, px, py, pz, true) < CuratorPolicy::SUPPORT_PLACEMENT) continue;
                x = px; y = py; z = pz;
                return true;
            }
        return false;
    }
}

bool Karazhan::CuratorNeedsPosition(PlayerbotAI* ai)
{
    CuratorEncounter const fight = GetCuratorEncounter(ai);
    if (!fight.active) return false;
    Player* bot = ai->GetBot();
    if (PlayerbotAI::IsTank(bot)) return CuratorTankCrowded(ai, fight);
    bool const support = PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot);
    Unit* target = GetCuratorTarget(ai);
    if (!support && (!target || !bot->CanReachWithMeleeAttack(target))) return false;
    // Do not send the entire back line towards a boss still approaching the pull.
    bool const settled = CuratorSettled(ai, fight);
    // Before 2026-10-14 only > 27 yards counted: ranged/healers stacked on
    // the tank and melee pack (inside Arcing Sear jumps) were never moved out.
    if (support && (CuratorPolicy::SupportMisplaced(sServerFacade.GetDistance2d(bot, fight.boss), settled) ||
        (settled && target && (sServerFacade.GetDistance2d(bot, target) > 27.0f ||
         CuratorHunterTooClose(bot, target, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))))) return true;
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource())
                if (member != bot && LivingMember(bot, member) &&
                    sServerFacade.GetDistance2d(bot, member) < (support ? CuratorPolicy::SUPPORT_SPACING : 3.0f))
                {
                    CuratorState reservation;
                    // A neighbour already leaving for a safe spot need not be chased.
                    if (support && CuratorReservation(member, fight.boss->GetObjectGuid(), reservation) &&
                        bot->GetDistance(reservation.moveX, reservation.moveY, reservation.moveZ) >= CuratorPolicy::SUPPORT_PLACEMENT) continue;
                    return true;
                }
    return false;
}

bool Karazhan::GetCuratorPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    CuratorEncounter const fight = GetCuratorEncounter(ai);
    if (!fight.active || !CuratorNeedsPosition(ai)) return false;
    Player* bot = ai->GetBot();
    if (PlayerbotAI::IsTank(bot))
    {
        float dx = 0.0f, dy = 0.0f;
        Group* group = bot->GetGroup();
        if (!group) return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource())
                if (member != bot && LivingMember(bot, member) && CuratorSupport(ai, member))
                {
                    float const distance = sServerFacade.GetDistance2d(bot, member);
                    if (distance < 16.0f)
                    {
                        float const weight = 1.0f / std::max(1.0f, distance * distance);
                        dx += (bot->GetPositionX() - member->GetPositionX()) * weight;
                        dy += (bot->GetPositionY() - member->GetPositionY()) * weight;
                    }
                }
        // If stacked symmetrically, move towards the incoming boss, away from the raid.
        if (std::hypot(dx, dy) < 0.1f)
        { dx = fight.boss->GetPositionX() - bot->GetPositionX(); dy = fight.boss->GetPositionY() - bot->GetPositionY(); }
        float const away = std::hypot(dx, dy) >= 0.1f ? std::atan2(dy, dx) : fight.boss->GetOrientation() + M_PI_F;
        for (float offset : {0.0f, M_PI_F / 8.0f, -M_PI_F / 8.0f, M_PI_F / 4.0f, -M_PI_F / 4.0f})
        {
            x = bot->GetPositionX() + std::cos(away + offset) * 2.0f;
            y = bot->GetPositionY() + std::sin(away + offset) * 2.0f;
            z = bot->GetPositionZ(); bot->UpdateAllowedPositionZ(x, y, z);
            if (!std::isfinite(z) || std::fabs(z - bot->GetPositionZ()) > 2.0f ||
                !bot->IsWithinLOS(x, y, z + 1.0f, true) || !fight.boss->IsWithinLOS(x, y, z + 1.0f, true) ||
                (!bot->GetTerrain()->IsOutdoors(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()) &&
                    bot->GetTerrain()->IsOutdoors(x, y, z))) continue;
            bool healerInRange = false;
            float before = 40.0f, after = 40.0f;
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->getSource())
                    if (member != bot && LivingMember(bot, member))
                    {
                        if (CuratorSupport(ai, member))
                        {
                            before = std::min(before, member->GetDistance(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()));
                            after = std::min(after, member->GetDistance(x, y, z));
                        }
                        if (PlayerbotAI::IsHeal(member) && member->GetDistance(x, y, z) <= 30.0f &&
                            member->IsWithinLOS(x, y, z + 1.0f, true)) healerInRange = true;
                    }
            if (healerInRange && after > before + 0.1f) return true;
        }
        return false;
    }
    bool const support = PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot);
    Unit* focus = GetCuratorTarget(ai);
    bool const settled = CuratorSettled(ai, fight);
    // Settled support goes to its own arc slot; the clearance search below
    // remains the fallback for walls, LoS gaps and melee spacing.
    if (support && settled && CuratorSupportSlot(ai, fight, focus, x, y, z)) return true;
    Unit* center = support ? (settled ? fight.boss : bot) : focus;
    if (!center) return false;
    uint32 rank = 0, count = 0;
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource())
                if (LivingMember(bot, member) && !PlayerbotAI::IsTank(member) &&
                    (PlayerbotAI::IsHeal(member) || ai->IsRanged(member)) == support)
                { ++count; if (member->GetObjectGuid() < bot->GetObjectGuid()) ++rank; }
    float const preferred = (settled ? std::atan2(bot->GetPositionY() - center->GetPositionY(),
        bot->GetPositionX() - center->GetPositionX()) : 2.0f * M_PI_F * rank / std::max(1u, count));
    float const minimum = support ? CuratorPolicy::SUPPORT_PLACEMENT : 4.0f;
    float bestScore = -1.0e9f; bool found = false;
    // Settled support never picks a spot inside SUPPORT_INNER (would re-trigger).
    std::vector<float> const radii = !support ? std::vector<float>{3.0f, 4.0f} : !settled ?
        (PlayerbotAI::IsHeal(bot) ? std::vector<float>{14.0f, 18.0f, 22.0f} : std::vector<float>{18.0f, 14.0f, 22.0f}) :
        (PlayerbotAI::IsHeal(bot) ? std::vector<float>{17.0f, 21.0f, 24.0f} : std::vector<float>{21.0f, 17.0f, 24.0f});
    for (float radius : radii)
        for (int step = 0; step < 16; ++step)
        {
            float const angle = preferred + step * (2.0f * M_PI_F / 16.0f);
            float const px = center->GetPositionX() + radius * std::cos(angle);
            float const py = center->GetPositionY() + radius * std::sin(angle);
            float pz;
            if (!CuratorSpotValid(ai, fight, px, py, pz)) continue;
            if ((settled || IsCuratorFlare(focus) || !support) && focus && (focus->GetDistance(px, py, pz) > 27.0f ||
                CuratorHunterTooClose(bot, focus, px, py, pz))) continue;
            float const clearance = CuratorClearance(ai, fight, px, py, pz, false);
            float const score = std::min(clearance, minimum) * 10.0f -
                bot->GetDistance(px, py, pz) * 0.1f - std::min(step, 16 - step) * 0.5f;
            if (score > bestScore && clearance >= (support ? CuratorPolicy::SUPPORT_PLACEMENT : 3.0f))
            { bestScore = score; x = px; y = py; z = pz; found = true; }
        }
    return found;
}

namespace
{
    bool ManaWarpControlled(Unit* unit)
    {
        return unit->hasUnitState(UNIT_STAT_STUNNED) || unit->HasAuraType(SPELL_AURA_MOD_STUN) ||
            unit->HasAuraType(SPELL_AURA_MOD_FEAR) || unit->HasAuraType(SPELL_AURA_MOD_CONFUSE) ||
            unit->HasAuraType(SPELL_AURA_MOD_PACIFY_SILENCE);
    }

    Spell* ManaWarpBreach(Unit* unit)
    {
        Spell* cast = unit->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        return cast && cast->m_spellInfo->Id == SPELL_WARP_BREACH ? cast : nullptr;
    }

    bool ManaWarpDanger(PlayerbotAI* ai, Unit* unit)
    {
        Player* bot = ai->GetBot();
        return unit && unit->IsInWorld() && unit->IsAlive() && unit->GetMap() == bot->GetMap() &&
            unit->GetEntry() == NPC_MANA_WARP && bot->CanAttack(unit) &&
            IsGroupEngagedAoeTarget(ai, unit) && !ManaWarpControlled(unit) &&
            (unit->GetHealthPercent() <= 20.0f || ManaWarpBreach(unit));
    }

    struct ManaWarpChoice
    {
        Player* owner = nullptr;
        std::string name;
        uint32 id = 0, delay = 0;
        int tier = 0;
    };

    std::vector<Player*> ManaWarpMembers(PlayerbotAI* ai)
    {
        std::vector<Player*> members;
        Player* bot = ai->GetBot();
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* p = ref->getSource();
                if (p && p->IsInWorld() && p->IsAlive() && p->GetMap() == bot->GetMap() &&
                    p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer()) members.push_back(p);
            }
        else members.push_back(bot);
        return members;
    }

    void ShareManaWarpState(PlayerbotAI* ai, ManaWarpState const& state)
    {
        for (Player* member : ManaWarpMembers(ai))
            member->GetPlayerbotAI()->GetAiObjectContext()->GetValue<ManaWarpState>("mana warp state")->Set(state);
    }

    ManaWarpChoice ChooseManaWarpControl(PlayerbotAI* ai, Unit* warp)
    {
        ManaWarpChoice best;
        if (!ManaWarpDanger(ai, warp)) return best;
        auto state = ai->GetAiObjectContext()->GetValue<ManaWarpState>("mana warp state")->Get();
        uint32 const now = WorldTimer::getMSTime();
        Spell* breach = ManaWarpBreach(warp);
        int32 const remaining = breach ? std::max(0, breach->GetCastTime() -
            int32(WorldTimer::getMSTimeDiff(breach->GetCreationTime(), now))) : 0;
        auto members = ManaWarpMembers(ai);
        ManaWarpTrack const* track = nullptr;
        for (auto const& t : state.warps)
            if (t.warp == warp->GetObjectGuid()) { track = &t; break; }
        // A short shared claim covers spell travel/cast/pet delay, not the whole
        // CC duration. An explosion with less time left preempts a slow claim.
        if (track && track->claimUntil && int32(track->claimUntil - now) > 0 &&
            (!breach || int32(track->claimUntil - now) + 100 < remaining))
            for (Player* p : members)
                if (p->GetObjectGuid() == track->owner) return best;

        for (Player* p : members)
        {
            if (p->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) || !p->IsWithinLOSInMap(warp)) continue;
            if (track && track->owner == p->GetObjectGuid() && track->retryUntil && int32(track->retryUntil - now) > 0) continue;
            PlayerbotAI* ownerAi = p->GetPlayerbotAI();
            std::vector<std::string> names;
            switch (p->getClass())
            {
                case CLASS_PALADIN: names = {"hammer of justice"}; break;
                case CLASS_ROGUE: names = {"kidney shot"}; break;
                case CLASS_WARRIOR: names = {"concussion blow"}; break;
                case CLASS_DRUID: names = {"bash"}; break;
                case CLASS_WARLOCK: names = {"shadowfury", "death coil", "fear"}; break;
                case CLASS_PRIEST: names = {"psychic scream"}; break;
                case CLASS_HUNTER: names = {"intimidation"}; break;
                default: break;
            }
            for (auto const& name : names)
            {
                uint32 const id = ownerAi->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
                SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
                if (!spell || !p->HasSpell(id) || !p->IsSpellReady(id)) continue;
                if (name == "kidney shot" && (!p->GetComboPoints() || (!p->HasPortableComboPoints() && p->GetComboTargetGuid() != warp->GetObjectGuid()))) continue;
                uint32 delay = GetSpellCastTime(spell, p);
                if (spell->speed > 0.0f) delay += uint32(p->GetDistance(warp) / spell->speed * 1000.0f);
                // Intimidation arms the pet's next melee hit; it is not a ranged
                // instant stun. Only use it proactively with a pet already there.
                if (name == "intimidation")
                {
                    Pet* pet = p->GetPet();
                    SpellEntry const* stun = sSpellTemplate.LookupEntry<SpellEntry>(24394);
                    if (!stun || breach || !pet || !pet->IsInWorld() || !pet->IsAlive() || pet->GetMap() != warp->GetMap() ||
                        pet->GetVictim() != warp || pet->GetDistance(warp) > 3.0f || pet->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) ||
                        warp->IsImmuneToSpell(stun, false, 2, pet) ||
                        warp->IsImmuneToSpellEffect(stun, EFFECT_INDEX_1, false)) continue;
                    delay = pet->GetAttackTime(BASE_ATTACK) + 200;
                }
                // Check the control effect itself: damage + stun spells can pass
                // generic damage checks even when their stun effect is immune.
                bool control = name == "intimidation";
                for (int effect = 0; effect < MAX_EFFECT_INDEX; ++effect)
                    if (spell->EffectApplyAuraName[effect] == SPELL_AURA_MOD_STUN ||
                        spell->EffectApplyAuraName[effect] == SPELL_AURA_MOD_FEAR)
                    {
                        auto index = SpellEffectIndex(effect);
                        if (!warp->IsImmuneToSpell(spell, false, uint8(1 << effect), p) &&
                            !warp->IsImmuneToSpellEffect(spell, index, false)) control = true;
                    }
                if (!control || (breach && int32(delay + 150) >= remaining)) continue;
                Unit* castTarget = name == "psychic scream" || name == "intimidation" ? p : warp;
                if (name == "psychic scream" && p->GetDistance(warp) >=
                    GetSpellRadius(sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[0])) - 0.5f) continue;
                bool const ready = name == "shadowfury" ? ownerAi->CanCastSpell(id,
                    warp->GetPositionX(), warp->GetPositionY(), warp->GetPositionZ(), 0) :
                    ownerAi->CanCastSpell(name, castTarget, 0);
                if (!ready) continue;
                int const tier = name == "fear" ? 3 : name == "death coil" || name == "psychic scream" ? 1 :
                    name == "intimidation" ? 2 : 0;
                // Round-robin within the best available tier, after the last bot
                // used by this raid. Readiness is recalculated on every decision.
                auto rank = [&](ObjectGuid guid) { return guid > state.lastOwner ? 0 : 1; };
                if (!best.owner || tier < best.tier || (tier == best.tier &&
                    (rank(p->GetObjectGuid()) < rank(best.owner->GetObjectGuid()) ||
                    (rank(p->GetObjectGuid()) == rank(best.owner->GetObjectGuid()) &&
                        p->GetObjectGuid() < best.owner->GetObjectGuid()))))
                    best = {p, name, id, delay, tier};
            }
        }
        return best;
    }
}

Unit* Karazhan::FindExplodingManaWarp(PlayerbotAI* ai, float maxRange)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || bot->GetMapId() != MAP_KARAZHAN) return nullptr;
    std::list<Unit*> units;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_MANA_WARP, maxRange);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(units, check);
    Cell::VisitAllObjects(bot, searcher, maxRange);
    units.sort([&](Unit* a, Unit* b)
    {
        if (bool(ManaWarpBreach(a)) != bool(ManaWarpBreach(b))) return ManaWarpBreach(a) != nullptr;
        if (a->GetHealthPercent() != b->GetHealthPercent()) return a->GetHealthPercent() < b->GetHealthPercent();
        return a->GetObjectGuid() < b->GetObjectGuid();
    });
    for (Unit* unit : units)
        if (ChooseManaWarpControl(ai, unit).owner == bot) return unit;
    return nullptr;
}

bool Karazhan::CastManaWarpStun(PlayerbotAI* ai, Unit* target, uint32* duration)
{
    if (!ai || !target || ai->GetBot()->GetMapId() != MAP_KARAZHAN) return false;
    ManaWarpChoice const choice = ChooseManaWarpControl(ai, target);
    if (choice.owner != ai->GetBot()) return false;
    auto value = ai->GetAiObjectContext()->GetValue<ManaWarpState>("mana warp state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    state.warps.erase(std::remove_if(state.warps.begin(), state.warps.end(), [&](ManaWarpTrack const& t)
    {
        Unit* unit = ai->GetUnit(t.warp);
        return !unit || !unit->IsAlive() || !unit->IsInCombat();
    }), state.warps.end());
    ManaWarpTrack* track = nullptr;
    for (auto& t : state.warps) if (t.warp == target->GetObjectGuid()) { track = &t; break; }
    if (!track) { state.warps.push_back({}); track = &state.warps.back(); track->warp = target->GetObjectGuid(); }
    track->owner = choice.owner->GetObjectGuid();
    track->claimUntil = now + choice.delay + 350;
    track->retryUntil = track->claimUntil + 700;
    ShareManaWarpState(ai, state);
    ai->InterruptSpell();
    ai->StopMoving();
    choice.owner->SetStandState(UNIT_STAND_STATE_STAND);
    sServerFacade.SetFacingTo(choice.owner, target);
    // Shadowfury must land on this Warp, never the generic cached AoE position.
    bool const accepted = choice.name == "shadowfury" ?
        ai->CastSpell(choice.id, target->GetPositionX(), target->GetPositionY(), target->GetPositionZ(), nullptr, true, duration) :
        ai->CastSpell(choice.id, choice.name == "psychic scream" || choice.name == "intimidation" ? choice.owner : target,
            nullptr, true, duration);
    if (accepted) state.lastOwner = choice.owner->GetObjectGuid();
    else { track->claimUntil = 0; track->retryUntil = now + 700; }
    ShareManaWarpState(ai, state);
    GroupBotTrace::LogReason(ai, "mana_warp_control", accepted ? "cast_accepted" : "claim_released", target,
        "spell=" + std::to_string(choice.id) + ";control=" + choice.name +
        ";health_pct=" + std::to_string(target->GetHealthPercent()));
    return accepted;
}

// ---------------------------------------------------------------------------
// Maiden of Virtue (16457). Mechanics verified against tbcmangos spell list 1645701:
// Holy Ground 29512 (12 yd boss pulse + silence, every 2 s), Holy Wrath 32445
// (random player, 10-target chain, 7 yd jump, x1.4 per jump), Holy Fire 29522
// (random non-tank out of melee, magic DoT), Repentance 29511 (100 yd, all but victim).
// ---------------------------------------------------------------------------
namespace
{
    class MaidenCheck
    {
    public:
        explicit MaidenCheck(Player* bot) : bot(bot) {}
        WorldObject const& GetFocusObject() const { return *bot; }
        bool operator()(Unit* unit)
        {
            return unit && unit->GetEntry() == NPC_MAIDEN && unit->IsAlive() && bot->IsWithinDistInMap(unit, 120.0f);
        }
    private:
        Player* bot;
    };

    float MaidenDistance(Unit* unit, float x, float y, float z)
    {
        // Chain jumps use centre distance without bounding radius (Spell.cpp jump filter).
        float const dx = unit->GetPositionX() - x, dy = unit->GetPositionY() - y, dz = unit->GetPositionZ() - z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    bool MaidenReservation(Player* member, ObjectGuid boss, MaidenState& state)
    {
        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        if (!memberAi) return false;
        auto value = memberAi->GetAiObjectContext()->GetValue<MaidenState>("maiden state");
        if (!value) return false;
        state = value->Get();
        return state.boss == boss && state.moveReserved && sServerFacade.isMoving(member) &&
            WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 8000;
    }

    // Distance from a point to the closest Holy Wrath chain partner: every other
    // living group member, their reserved destination while moving and, for
    // support spacing, other members' pets (the chain also jumps to pets).
    float MaidenClearance(PlayerbotAI* ai, ObjectGuid boss, float x, float y, float z, bool pets)
    {
        Player* bot = ai->GetBot();
        float clearance = 40.0f;
        Group* group = bot->GetGroup();
        if (!group) return clearance;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member == bot || !LivingMember(bot, member)) continue;
            float distance = MaidenDistance(member, x, y, z);
            MaidenState reservation;
            // A neighbour already walking away is judged by where it is going.
            if (MaidenReservation(member, boss, reservation))
                distance = std::max(distance, std::hypot(x - reservation.moveX, y - reservation.moveY));
            clearance = std::min(clearance, distance);
            if (pets)
                if (Pet* pet = member->GetPet())
                    if (pet->IsInWorld() && pet->IsAlive() && pet->GetMap() == bot->GetMap())
                        clearance = std::min(clearance, MaidenDistance(pet, x, y, z) + 1.5f);
        }
        return clearance;
    }

    bool MaidenSettled(MaidenEncounter const& fight, Player* mainTank)
    {
        return mainTank && fight.boss->GetVictim() == mainTank && sServerFacade.GetDistance2d(mainTank, fight.boss) < 12.0f;
    }
}

MaidenEncounter Karazhan::GetMaidenEncounter(PlayerbotAI* ai)
{
    MaidenEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_KARAZHAN) return fight;
    auto value = ai->GetAiObjectContext()->GetValue<MaidenState>("maiden state");
    MaidenState state = value->Get();
    auto resolve = [&](ObjectGuid guid) -> Unit*
    {
        Unit* unit = guid ? ai->GetUnit(guid) : nullptr;
        return unit && unit->IsInWorld() && unit->IsAlive() && unit->GetMap() == bot->GetMap() ? unit : nullptr;
    };
    Unit* boss = resolve(state.boss);
    uint32 const now = WorldTimer::getMSTime();
    // The universal start trigger runs for every bot in Karazhan; only grid-scan
    // once per second while the boss GUID is unknown.
    if (!boss && (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 1000))
    {
        std::list<Unit*> units;
        MaidenCheck check(bot);
        MaNGOS::UnitListSearcher<MaidenCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, 120.0f);
        state.boss = units.empty() ? ObjectGuid() : units.front()->GetObjectGuid();
        state.scanned = now;
        value->Set(state);
        boss = resolve(state.boss);
    }
    if (!boss || !boss->IsInCombat() || !IsGroupEngagedAoeTarget(ai, boss)) return fight;
    fight.boss = boss;
    fight.active = true;
    return fight;
}

bool Karazhan::MaidenSupport(PlayerbotAI* ai, Player* member)
{
    return member && !PlayerbotAI::IsTank(member) && (PlayerbotAI::IsHeal(member) || ai->IsRanged(member));
}

Unit* Karazhan::GetMaidenTarget(PlayerbotAI* ai)
{
    MaidenEncounter const fight = GetMaidenEncounter(ai);
    if (!fight.active || PlayerbotAI::IsHeal(ai->GetBot())) return nullptr;
    // Single-target fight: every damage role, including an idle .offtank, uses the boss.
    return fight.boss;
}

bool Karazhan::MaidenAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    MaidenEncounter const fight = GetMaidenEncounter(ai);
    if (!fight.active || !target || target != fight.boss) return true;
    Player* bot = ai->GetBot();
    // Healers that start DPS walk into Holy Ground (silence) and stop healing.
    if (PlayerbotAI::IsHeal(bot)) return false;
    Player* main = GetAttumenMainTank(ai);
    if (!main || bot == main) return true;
    ThreatManager& threat = sServerFacade.GetThreatManager(fight.boss);
    return MaidenPolicy::ThreatReady(threat.getThreat(bot), bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f,
        threat.getThreat(main), fight.boss->GetVictim() == main);
}

bool Karazhan::MaidenAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    MaidenEncounter const fight = GetMaidenEncounter(ai);
    if (!fight.active || !spell) return true;
    Player* bot = ai->GetBot();
    bool const main = bot == GetAttumenMainTank(ai);
    // Righteous Defense is a positive parent spell whose child taunts.
    if (spell->Id == 31789 && !main) return false;
    if (IsPositiveSpell(spell, bot, target)) return true;
    if (target != fight.boss) return true;
    if (!main)
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME) return false;
    return MaidenAllowsAttack(ai, target);
}

bool Karazhan::MaidenNeedsPosition(PlayerbotAI* ai)
{
    MaidenEncounter const fight = GetMaidenEncounter(ai);
    if (!fight.active) return false;
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->HasAura(SPELL_MAIDEN_REPENTANCE) || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE)) return false;
    Player* mainTank = GetAttumenMainTank(ai);
    // The tank holds the boss; human players are never moved by this code.
    if (bot == mainTank) return false;
    MaidenState const state = ai->GetAiObjectContext()->GetValue<MaidenState>("maiden state")->Get();
    if (state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0) return false;
    bool const support = MaidenSupport(ai, bot);
    ObjectGuid const boss = fight.boss->GetObjectGuid();
    float const nearest = MaidenClearance(ai, boss, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), support);
    if (support)
    {
        bool const settled = MaidenSettled(fight, mainTank);
        if (MaidenPolicy::SupportNeedsMove(sServerFacade.GetDistance2d(bot, fight.boss), nearest, settled)) return true;
        if (!settled) return false;
        if (!PlayerbotAI::IsHeal(bot)) return !bot->IsWithinLOSInMap(fight.boss);
        return sServerFacade.GetDistance2d(bot, mainTank) > MaidenPolicy::HEAL_RANGE + 6.0f || !bot->IsWithinLOSInMap(mainTank);
    }
    // Melee first reaches the boss through the normal reach-melee action.
    return bot->CanReachWithMeleeAttack(fight.boss) && MaidenPolicy::MeleeNeedsMove(nearest);
}

bool Karazhan::GetMaidenPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    MaidenEncounter const fight = GetMaidenEncounter(ai);
    if (!fight.active || !MaidenNeedsPosition(ai)) return false;
    Player* bot = ai->GetBot();
    Unit* boss = fight.boss;
    Player* mainTank = GetAttumenMainTank(ai);
    bool const support = MaidenSupport(ai, bot);
    bool const healer = PlayerbotAI::IsHeal(bot);
    bool const settled = MaidenSettled(fight, mainTank);
    ObjectGuid const guid = boss->GetObjectGuid();
    float const bx = boss->GetPositionX(), by = boss->GetPositionY(), bz = boss->GetPositionZ();
    float const before = MaidenClearance(ai, guid, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), support);
    struct Spot { float x, y, score; };
    std::vector<Spot> spots;
    if (support)
    {
        // Until the tank holds Maiden, separate locally instead of chasing a moving boss.
        float const cx = settled ? bx : bot->GetPositionX(), cy = settled ? by : bot->GetPositionY();
        std::vector<float> const radii = settled ? std::vector<float>{17.0f, 21.0f, 25.0f} : std::vector<float>{4.0f, 7.0f, 10.0f};
        for (float radius : radii)
            for (int step = 0; step < 24; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / 24.0f);
                float const px = cx + radius * std::cos(angle), py = cy + radius * std::sin(angle);
                if (MaidenPolicy::InDoorway(px, py)) continue;
                float const bossDistance = std::hypot(px - bx, py - by);
                if (bossDistance < MaidenPolicy::SUPPORT_INNER || (settled && bossDistance > MaidenPolicy::SUPPORT_OUTER)) continue;
                if (healer && mainTank && std::hypot(px - mainTank->GetPositionX(), py - mainTank->GetPositionY()) > MaidenPolicy::HEAL_RANGE) continue;
                float const clearance = MaidenClearance(ai, guid, px, py, bz, true);
                if (clearance < MaidenPolicy::SUPPORT_SPACING) continue;
                float const travel = std::hypot(px - bot->GetPositionX(), py - bot->GetPositionY());
                spots.push_back({px, py, MaidenPolicy::SupportScore(clearance, bossDistance, travel, healer)});
            }
    }
    else
    {
        float const radius = MaidenPolicy::MeleeRadius(bot->GetCombinedCombatReach(boss, true));
        for (int step = 0; step < 24; ++step)
        {
            float const angle = boss->GetOrientation() + step * (2.0f * M_PI_F / 24.0f);
            float const px = bx + radius * std::cos(angle), py = by + radius * std::sin(angle);
            float const clearance = MaidenClearance(ai, guid, px, py, bz, false);
            if (!MaidenPolicy::MeleeSpotWorthIt(before, clearance)) continue;
            float const travel = std::hypot(px - bot->GetPositionX(), py - bot->GetPositionY());
            spots.push_back({px, py, MaidenPolicy::MeleeScore(clearance,
                MaidenPolicy::RearArc(bx, by, boss->GetOrientation(), px, py), travel)});
        }
    }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    bool const indoor = !boss->GetTerrain()->IsOutdoors(bx, by, bz);
    uint32 validated = 0;
    for (Spot const& spot : spots)
    {
        // LoS/height checks are the expensive part; only test the best few.
        if (++validated > 16) break;
        float pz = bz;
        bot->UpdateAllowedPositionZ(spot.x, spot.y, pz);
        if (!std::isfinite(pz) || std::fabs(pz - bz) > 3.0f) continue;
        if (indoor && bot->GetTerrain()->IsOutdoors(spot.x, spot.y, pz)) continue;
        if (!boss->IsWithinLOS(spot.x, spot.y, pz + 1.0f, true)) continue;
        if (healer && mainTank && !mainTank->IsWithinLOS(spot.x, spot.y, pz + 1.0f, true)) continue;
        x = spot.x; y = spot.y; z = pz;
        return true;
    }
    return false;
}

Player* Karazhan::GetMaidenDispelTarget(PlayerbotAI* ai)
{
    if (!GetMaidenEncounter(ai).active) return nullptr;
    Player* bot = ai->GetBot();
    if (bot->getClass() != CLASS_PRIEST && bot->getClass() != CLASS_PALADIN) return nullptr;
    // Holy Fire is Dispel=1 (magic): Dispel Magic / Cleanse remove the ~1750 per 2 s DoT.
    std::string const spell = bot->getClass() == CLASS_PRIEST ? "dispel magic" : "cleanse";
    Player* best = nullptr; float score = -1.0f;
    auto consider = [&](Player* member)
    {
        if (!LivingMember(bot, member) || !member->HasAura(SPELL_MAIDEN_HOLY_FIRE) || !ai->CanCastSpell(spell, member, 0)) return;
        float const priority = (member == bot ? 20.0f : 0.0f) + 100.0f - member->GetHealthPercent();
        if (priority > score) { score = priority; best = member; }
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

namespace
{
    float WatchmanDistance(Unit* unit, float x, float y, float z)
    {
        // Centres: ArcaneWatchmanPolicy's spacing already allows for both bounding radii.
        float const dx = unit->GetPositionX() - x, dy = unit->GetPositionY() - y, dz = unit->GetPositionZ() - z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    bool WatchmanOverloaded(WatchmanFight const& fight, Player* member)
    {
        return std::find(fight.overloaded.begin(), fight.overloaded.end(), member) != fight.overloaded.end();
    }

    // Nearest living group member to a point; a neighbour already walking away
    // is judged by where it is going. overloadedOnly measures live blasts only.
    float WatchmanClearance(PlayerbotAI* ai, WatchmanFight const& fight, float x, float y, float z, bool overloadedOnly)
    {
        Player* bot = ai->GetBot();
        float clearance = 40.0f;
        Group* group = bot->GetGroup();
        if (!group) return clearance;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member == bot || !LivingMember(bot, member) || (overloadedOnly && !WatchmanOverloaded(fight, member))) continue;
            float distance = WatchmanDistance(member, x, y, z);
            if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
            {
                auto const state = memberAi->GetAiObjectContext()->GetValue<WatchmanState>("watchman state")->Get();
                if (state.moveReserved && sServerFacade.isMoving(member))
                    distance = std::max(distance, std::hypot(x - state.moveX, y - state.moveY));
            }
            clearance = std::min(clearance, distance);
        }
        return clearance;
    }

    // Main tank first, then ascending GUID, so every bot reads the same order.
    std::vector<Player*> WatchmanTanks(PlayerbotAI* ai)
    {
        std::vector<Player*> tanks;
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        if (!group) return tanks;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (LivingMember(bot, member) && PlayerbotAI::IsTank(member) && member->IsWithinDistInMap(bot, 70.0f))
                tanks.push_back(member);
        }
        Player* main = GetAttumenMainTank(ai);
        std::sort(tanks.begin(), tanks.end(), [main](Player* a, Player* b)
        {
            if ((a == main) != (b == main)) return a == main;
            return a->GetObjectGuid() < b->GetObjectGuid();
        });
        return tanks;
    }

    bool WatchmanHeldByBot(WatchmanFight const& fight, Player* bot)
    {
        for (Unit* mob : fight.watchmen)
            if (mob->GetVictim() == bot) return true;
        return false;
    }

    // Spreading before the tanks have the mobs only chases a moving pull.
    bool WatchmanSettled(WatchmanFight const& fight)
    {
        for (Unit* mob : fight.watchmen)
        {
            Player* victim = mob->GetVictim() ? mob->GetVictim()->GetBeneficiaryPlayer() : nullptr;
            if (victim && PlayerbotAI::IsTank(victim) && mob->CanReachWithMeleeAttack(victim)) return true;
        }
        return false;
    }

    bool WatchmanNoSpot(PlayerbotAI* ai)
    {
        auto const state = ai->GetAiObjectContext()->GetValue<WatchmanState>("watchman state")->Get();
        return state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0;
    }

    // Before a spot is accepted: range to the bot's job, measured from the spot.
    bool WatchmanSpotInReach(PlayerbotAI* ai, WatchmanFight const& fight, ArcaneWatchmanPolicy::Move move,
        std::vector<Player*> const& tanks, float x, float y, float z)
    {
        Player* bot = ai->GetBot();
        if (move == ArcaneWatchmanPolicy::Move::Separate)
            return OperaHealerReach(SpellfilcherSupport(ai), x, y, z);
        if (PlayerbotAI::IsHeal(bot))
        {
            bool any = tanks.empty();
            for (Player* tank : tanks)
            {
                bool const reach = WatchmanDistance(tank, x, y, z) <= ArcaneWatchmanPolicy::HEAL_RANGE &&
                    tank->IsWithinLOS(x, y, z + 1.0f, true);
                // An Overload escape may leave one tank to the other healer for 10 s.
                if (!reach && move == ArcaneWatchmanPolicy::Move::Spread) return false;
                any = any || reach;
            }
            return any;
        }
        if (move != ArcaneWatchmanPolicy::Move::Spread || !MaidenSupport(ai, bot)) return true;
        Unit* focus = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        if (!focus && !fight.watchmen.empty()) focus = fight.watchmen.front();
        return !focus || (WatchmanDistance(focus, x, y, z) <= ArcaneWatchmanPolicy::SUPPORT_RANGE &&
            focus->IsWithinLOS(x, y, z + 1.0f, true));
    }

    bool WatchmanLegValid(PlayerbotAI* ai, std::list<Unit*> const& nearby, float x, float y, float z, float maxPath,
        std::vector<FleshbeastPolicy::MobCone> const* cones = nullptr, PointsArray* validatedPath = nullptr)
    {
        Player* bot = ai->GetBot();
        PathFinder finder(bot); finder.setPathLengthLimit(36.0f);
        if (!finder.calculate(x, y, z) || !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT))) return false;
        auto const points = finder.getPath();
        if (points.size() < 2 || std::hypot(points.back().x - x, points.back().y - y) > 0.75f) return false;
        float distance = 0.0f;
        auto previous = points.front();
        for (size_t p = 1; p < points.size(); ++p)
        {
            auto const a = points[p - 1], b = points[p];
            distance += (b - a).length();
            int const samples = std::max(1, int(std::ceil((b - a).length() * (cones ? 4.0f : 1.0f))));
            for (int j = 1; j <= samples; ++j)
            {
                auto const point = a + (b - a) * (float(j) / samples);
                if (cones)
                    for (auto const& cone : *cones)
                        if (!FleshbeastPolicy::HunterStepConeSafe(cone, previous.x, previous.y, point.x, point.y))
                            return false;
                previous = point;
                float const floor = bot->GetMap()->GetHeight(point.x, point.y, point.z + 4.0f);
                if (!std::isfinite(floor) || floor <= INVALID_HEIGHT || std::fabs(floor - point.z) > 1.5f) return false;
                for (Unit* other : nearby)
                    if (other && other->IsAlive() && other->CanAttackOnSight(bot) && !IsGroupEngagedAoeTarget(ai, other) &&
                        other->GetDistance(point.x, point.y, point.z) < other->GetAttackDistance(bot) + 3.0f) return false;
            }
        }
        if (distance > maxPath) return false;
        if (validatedPath) *validatedPath = points;
        return true;
    }
}

WatchmanFight Karazhan::GetWatchmanFight(PlayerbotAI* ai)
{
    WatchmanFight fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || bot->GetMapId() != MAP_KARAZHAN || !bot->GetGroup()) return fight;
    auto value = ai->GetAiObjectContext()->GetValue<WatchmanState>("watchman state");
    WatchmanState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 250)
    {
        state.scanned = now;
        state.watchmen.clear(); state.overloaded.clear();
        if (bot->IsInCombat())
        {
            std::list<Creature*> mobs;
            MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_ARCANE_WATCHMAN, 70.0f);
            MaNGOS::CreatureListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(mobs, check);
            Cell::VisitGridObjects(bot, searcher, 70.0f);
            for (Creature* mob : mobs)
                if (mob && mob->IsAlive() && IsGroupEngagedAoeTarget(ai, mob) && !IsGroupCcTarget(ai, mob))
                    state.watchmen.push_back(mob->GetObjectGuid());
            std::sort(state.watchmen.begin(), state.watchmen.end());
        }
        // The aura outlives the Watchman that cast it, so scan it separately.
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (LivingMember(bot, member) && member->HasAura(SPELL_WATCHMAN_OVERLOAD))
                state.overloaded.push_back(member->GetObjectGuid());
        }
        value->Set(state);
    }
    for (ObjectGuid const& guid : state.watchmen)
    {
        Unit* mob = ai->GetUnit(guid);
        if (mob && mob->IsInWorld() && mob->IsAlive() && mob->GetMap() == bot->GetMap()) fight.watchmen.push_back(mob);
    }
    for (ObjectGuid const& guid : state.overloaded)
    {
        Player* member = dynamic_cast<Player*>(ai->GetUnit(guid));
        if (LivingMember(bot, member)) fight.overloaded.push_back(member);
    }
    fight.active = !fight.watchmen.empty() || !fight.overloaded.empty();
    return fight;
}

Unit* Karazhan::GetWatchmanTankTarget(PlayerbotAI* ai)
{
    WatchmanFight const fight = GetWatchmanFight(ai);
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || fight.watchmen.size() < 2 || !PlayerbotAI::IsTank(bot)) return nullptr;
    std::vector<Player*> const tanks = WatchmanTanks(ai);
    if (tanks.size() < 2) return nullptr;
    std::vector<std::uint64_t> ids;
    for (Player* tank : tanks) ids.push_back(tank->GetObjectGuid().GetRawValue());
    ObjectGuid const skull(bot->GetGroup()->GetTargetIcon(7));
    std::vector<ArcaneWatchmanPolicy::Mob> mobs;
    for (Unit* mob : fight.watchmen)
    {
        ArcaneWatchmanPolicy::Mob entry;
        entry.id = mob->GetObjectGuid().GetRawValue();
        entry.victim = mob->GetVictim() ? mob->GetVictim()->GetObjectGuid().GetRawValue() : 0;
        entry.skull = mob->GetObjectGuid() == skull;
        mobs.push_back(entry);
    }
    auto const assigned = ArcaneWatchmanPolicy::AssignTanks(ids, mobs);
    for (size_t i = 0; i < tanks.size(); ++i)
        if (tanks[i] == bot)
            for (Unit* mob : fight.watchmen)
                if (mob->GetObjectGuid().GetRawValue() == assigned[i]) return mob;
    return nullptr;
}

std::string Karazhan::GetWatchmanTauntSpell(PlayerbotAI* ai)
{
    switch (ai->GetBot()->getClass())
    {
        case CLASS_WARRIOR: return "taunt";
        case CLASS_DRUID: return "growl";
        case CLASS_PALADIN: return "righteous defense";
        default: return "";
    }
}

bool Karazhan::WatchmanNeedsTaunt(PlayerbotAI* ai, Unit* target)
{
    return target && target->GetVictim() && target->GetVictim() != ai->GetBot() && !GetWatchmanTauntSpell(ai).empty();
}

bool Karazhan::WatchmanNeedsTankAction(PlayerbotAI* ai)
{
    Unit* target = GetWatchmanTankTarget(ai);
    if (!target) return false;
    Unit* current = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    return current != target || ai->GetBot()->GetVictim() != target || WatchmanNeedsTaunt(ai, target);
}

bool Karazhan::WatchmanLegActive(PlayerbotAI* ai)
{
    auto value = ai->GetAiObjectContext()->GetValue<WatchmanState>("watchman state");
    auto state = value->Get();
    if (!state.moveReserved) return false;
    Player* bot = ai->GetBot();
    // Release on arrival, a stopped leg or timeout: no permanent movement lock.
    bool const active = int32(state.legUntil - WorldTimer::getMSTime()) > 0 && sServerFacade.isMoving(bot) &&
        bot->GetDistance(state.moveX, state.moveY, state.moveZ) > 0.75f;
    if (!active) { state.moveReserved = false; state.escaping = false; value->Set(state); }
    return active;
}

bool Karazhan::WatchmanEscaping(PlayerbotAI* ai)
{
    return WatchmanLegActive(ai) && ai->GetAiObjectContext()->GetValue<WatchmanState>("watchman state")->Get().escaping;
}

bool Karazhan::WatchmanNearOverload(WatchmanFight const& fight, Unit* unit)
{
    if (!unit) return false;
    for (Player* member : fight.overloaded)
        if (member != unit && WatchmanDistance(member, unit->GetPositionX(), unit->GetPositionY(), unit->GetPositionZ()) < ArcaneWatchmanPolicy::SPACING_TRIGGER)
            return true;
    return false;
}

bool Karazhan::WatchmanNeedsMove(PlayerbotAI* ai, ArcaneWatchmanPolicy::Move move)
{
    WatchmanFight const fight = GetWatchmanFight(ai);
    if (!fight.active) return false;
    Player* bot = ai->GetBot();
    if (bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || WatchmanLegActive(ai) || WatchmanNoSpot(ai)) return false;
    float const x = bot->GetPositionX(), y = bot->GetPositionY(), z = bot->GetPositionZ();
    switch (move)
    {
        case ArcaneWatchmanPolicy::Move::Escape:
            // A tank holding a Watchman stays put; the others leave it instead.
            if (PlayerbotAI::IsTank(bot) && WatchmanHeldByBot(fight, bot)) return false;
            if (WatchmanOverloaded(fight, bot))
                return ArcaneWatchmanPolicy::NeedsSpacing(WatchmanClearance(ai, fight, x, y, z, false));
            return WatchmanNearOverload(fight, bot);
        case ArcaneWatchmanPolicy::Move::Spread:
            if (!MaidenSupport(ai, bot) || fight.watchmen.empty() || !WatchmanSettled(fight)) return false;
            return ArcaneWatchmanPolicy::NeedsSpacing(WatchmanClearance(ai, fight, x, y, z, false));
        case ArcaneWatchmanPolicy::Move::Separate:
        {
            Unit* target = GetWatchmanTankTarget(ai);
            // Only a mob it really holds will follow the second tank.
            if (!target || target->GetVictim() != bot) return false;
            std::vector<Player*> const tanks = WatchmanTanks(ai);
            if (tanks.size() < 2 || tanks[0] == bot) return false;
            return ArcaneWatchmanPolicy::TanksTooClose(WatchmanDistance(tanks[0], x, y, z));
        }
    }
    return false;
}

bool Karazhan::GetWatchmanPosition(PlayerbotAI* ai, ArcaneWatchmanPolicy::Move move, float& x, float& y, float& z)
{
    using namespace ArcaneWatchmanPolicy;
    WatchmanFight const fight = GetWatchmanFight(ai);
    if (!fight.active || !WatchmanNeedsMove(ai, move)) return false;
    Player* bot = ai->GetBot();
    std::vector<Player*> const tanks = WatchmanTanks(ai);
    Player* mainTank = tanks.empty() ? nullptr : tanks.front();
    if (move == Move::Separate && !mainTank) return false;
    bool const self = WatchmanOverloaded(fight, bot);
    // Spread and an Overloaded bot clear everyone; a bystander clears the blast.
    bool const blastOnly = move == Move::Escape && !self;
    float const spacing = MoveSpacing(move);
    auto clearanceAt = [&](float px, float py, float pz)
    {
        return move == Move::Separate ? WatchmanDistance(mainTank, px, py, pz) : WatchmanClearance(ai, fight, px, py, pz, blastOnly);
    };
    float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
    float const before = clearanceAt(bx, by, bz);
    bool const indoor = !bot->GetTerrain()->IsOutdoors(bx, by, bz);
    struct Spot { float x, y, z, score; };
    std::vector<Spot> spots;
    for (float radius : {4.0f, 7.0f, 10.0f, 13.0f, 16.0f})
        for (int step = 0; step < 16; ++step)
        {
            float const angle = step * M_PI_F / 8.0f;
            float const px = bx + std::cos(angle) * radius, py = by + std::sin(angle) * radius;
            float const pz = bot->GetMap()->GetHeight(px, py, bz + 4.0f);
            if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || std::fabs(pz - bz) > 2.0f) continue;
            float const clearance = clearanceAt(px, py, pz);
            if (SpotWorthIt(before, clearance, spacing))
                spots.push_back({px, py, pz, SpotScore(clearance, spacing, radius)});
        }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    std::list<Unit*> nearby;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, 40.0f);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
    Cell::VisitAllObjects(bot, searcher, 40.0f);
    // LoS and paths are the expensive part; only the best few are checked. An
    // escape relaxes job range in a second pass: leaving the blast comes first.
    for (bool const strict : {true, false})
    {
        if (!strict && move != Move::Escape) break;
        uint32 validated = 0;
        for (Spot const& spot : spots)
        {
            if (++validated > 12) break;
            if (indoor && bot->GetTerrain()->IsOutdoors(spot.x, spot.y, spot.z)) continue;
            if (!bot->IsWithinLOS(spot.x, spot.y, spot.z + 1.0f, true)) continue;
            if (strict && !WatchmanSpotInReach(ai, fight, move, tanks, spot.x, spot.y, spot.z)) continue;
            if (!WatchmanLegValid(ai, nearby, spot.x, spot.y, spot.z, MaxPath(move))) continue;
            x = spot.x; y = spot.y; z = spot.z;
            return true;
        }
    }
    return false;
}

namespace
{
    bool IsFleshbeastEntry(uint32 entry)
    {
        return entry == FleshbeastPolicy::NPC_FLESHBEAST || entry == FleshbeastPolicy::NPC_GREATER_FLESHBEAST;
    }

    bool FleshbeastNoSpot(PlayerbotAI* ai)
    {
        auto const state = ai->GetAiObjectContext()->GetValue<FleshbeastState>("fleshbeast state")->Get();
        return state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0;
    }

    std::vector<FleshbeastPolicy::MobCone> BuildFleshbeastCones(FleshbeastFight const& fight)
    {
        std::vector<FleshbeastPolicy::MobCone> cones;
        cones.reserve(fight.mobs.size());
        for (Unit* mob : fight.mobs)
        {
            FleshbeastPolicy::MobCone c;
            c.x = mob->GetPositionX();
            c.y = mob->GetPositionY();
            c.o = mob->GetOrientation();
            Player* victim = mob->GetVictim() ? mob->GetVictim()->GetBeneficiaryPlayer() : nullptr;
            c.heldByTank = victim && PlayerbotAI::IsTank(victim);
            cones.push_back(c);
        }
        return cones;
    }

    bool FleshbeastRaidCentroid(PlayerbotAI* ai, float& outX, float& outY)
    {
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        if (!group) return false;
        float sx = 0.0f, sy = 0.0f;
        int count = 0;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member == bot || !LivingMember(bot, member) || PlayerbotAI::IsTank(member)) continue;
            if (!member->IsWithinDistInMap(bot, 45.0f)) continue;
            sx += member->GetPositionX();
            sy += member->GetPositionY();
            ++count;
        }
        if (!count) return false;
        outX = sx / count;
        outY = sy / count;
        return true;
    }

    bool FleshbeastSupportSpotInReach(PlayerbotAI* ai, FleshbeastFight const& fight, std::vector<Player*> const& tanks, float x, float y, float z)
    {
        Player* bot = ai->GetBot();
        if (PlayerbotAI::IsHeal(bot))
        {
            bool any = tanks.empty();
            for (Player* tank : tanks)
            {
                bool const reach = WatchmanDistance(tank, x, y, z) <= FleshbeastPolicy::HEAL_RANGE &&
                    tank->IsWithinLOS(x, y, z + 1.0f, true);
                any = any || reach;
            }
            return any;
        }
        Unit* focus = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        if (!focus && !fight.mobs.empty()) focus = fight.mobs.front();
        return !focus || (WatchmanDistance(focus, x, y, z) <= FleshbeastPolicy::SUPPORT_MAX_RANGE &&
            focus->IsWithinLOS(x, y, z + 1.0f, true));
    }
}

FleshbeastFight Karazhan::GetFleshbeastFight(PlayerbotAI* ai)
{
    FleshbeastFight fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || bot->GetMapId() != MAP_KARAZHAN || !bot->GetGroup()) return fight;
    auto value = ai->GetAiObjectContext()->GetValue<FleshbeastState>("fleshbeast state");
    FleshbeastState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 250)
    {
        state.scanned = now;
        state.mobs.clear();
        state.bleeding.clear();
        if (bot->IsInCombat())
        {
            for (uint32 const entry : {FleshbeastPolicy::NPC_FLESHBEAST, FleshbeastPolicy::NPC_GREATER_FLESHBEAST})
            {
                std::list<Creature*> mobs;
                MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, 70.0f);
                MaNGOS::CreatureListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(mobs, check);
                Cell::VisitGridObjects(bot, searcher, 70.0f);
                for (Creature* mob : mobs)
                    if (mob && mob->IsAlive() && IsGroupEngagedAoeTarget(ai, mob) && !IsGroupCcTarget(ai, mob))
                        state.mobs.push_back(mob->GetObjectGuid());
            }
            std::sort(state.mobs.begin(), state.mobs.end());
        }
        // Gaping Maw persists after combat; scan group members even out of combat.
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (LivingMember(bot, member) && member->HasAura(FleshbeastPolicy::SPELL_GAPING_MAW))
                state.bleeding.push_back(member->GetObjectGuid());
        }
        value->Set(state);
    }
    for (ObjectGuid const& guid : state.mobs)
    {
        Unit* mob = ai->GetUnit(guid);
        if (mob && mob->IsInWorld() && mob->IsAlive() && mob->GetMap() == bot->GetMap()) fight.mobs.push_back(mob);
    }
    for (ObjectGuid const& guid : state.bleeding)
    {
        Player* member = dynamic_cast<Player*>(ai->GetUnit(guid));
        if (LivingMember(bot, member)) fight.bleeding.push_back(member);
    }
    fight.active = !fight.mobs.empty() || !fight.bleeding.empty();
    return fight;
}

Unit* Karazhan::GetFleshbeastTankTarget(PlayerbotAI* ai)
{
    FleshbeastFight const fight = GetFleshbeastFight(ai);
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || fight.mobs.empty() || !PlayerbotAI::IsTank(bot)) return nullptr;
    std::vector<Player*> const tanks = WatchmanTanks(ai);
    if (tanks.empty()) return nullptr;

    std::vector<std::uint64_t> ids;
    for (Player* tank : tanks) ids.push_back(tank->GetObjectGuid().GetRawValue());
    ObjectGuid const skull(bot->GetGroup()->GetTargetIcon(7));
    std::vector<FleshbeastPolicy::Mob> mobs;
    for (Unit* mob : fight.mobs)
    {
        FleshbeastPolicy::Mob entry;
        entry.id = mob->GetObjectGuid().GetRawValue();
        entry.victim = mob->GetVictim() ? mob->GetVictim()->GetObjectGuid().GetRawValue() : 0;
        Player* victimPlayer = mob->GetVictim() ? mob->GetVictim()->GetBeneficiaryPlayer() : nullptr;
        entry.victimIsTank = victimPlayer && PlayerbotAI::IsTank(victimPlayer);
        entry.skull = mob->GetObjectGuid() == skull;
        entry.greater = mob->GetEntry() == FleshbeastPolicy::NPC_GREATER_FLESHBEAST;
        mobs.push_back(entry);
    }
    auto const assigned = FleshbeastPolicy::AssignTanks(ids, mobs);
    for (size_t i = 0; i < tanks.size(); ++i)
        if (tanks[i] == bot && assigned[i] != 0)
            for (Unit* mob : fight.mobs)
                if (mob->GetObjectGuid().GetRawValue() == assigned[i]) return mob;

    // Fallback: if this tank is free (e.g. 2nd tank on a 1-mob pull) and ANY Fleshbeast is
    // currently loose on a non-tank, step in and grab it so squishies don't get one-shot.
    for (Unit* mob : fight.mobs)
    {
        Player* victimPlayer = mob->GetVictim() ? mob->GetVictim()->GetBeneficiaryPlayer() : nullptr;
        if (mob->GetVictim() && (!victimPlayer || !PlayerbotAI::IsTank(victimPlayer)))
            return mob;
    }
    return nullptr;
}

bool Karazhan::FleshbeastNeedsTankAction(PlayerbotAI* ai)
{
    Unit* target = GetFleshbeastTankTarget(ai);
    if (!target) return false;
    Unit* current = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    // Keep inspecting the live victim even if the bot selected the correct mob.
    // A cast start is not confirmation; check once the server can apply threat.
    auto const state = ai->GetAiObjectContext()->GetValue<FleshbeastState>("fleshbeast state")->Get();
    bool const same = state.pickupTarget == target->GetObjectGuid();
    if (same && FleshbeastPolicy::PickupCheckPending(WorldTimer::getMSTime(), state.pickupCheckAt))
        return false;
    bool const loose = target->GetVictim() != ai->GetBot();
    return current != target || ai->GetBot()->GetVictim() != target || loose ||
        (same && state.pickupCheckAt);
}

bool Karazhan::FleshbeastLegActive(PlayerbotAI* ai)
{
    auto value = ai->GetAiObjectContext()->GetValue<FleshbeastState>("fleshbeast state");
    auto state = value->Get();
    if (!state.moveReserved) return false;
    Player* bot = ai->GetBot();
    bool const active = int32(state.legUntil - WorldTimer::getMSTime()) > 0 && sServerFacade.isMoving(bot) &&
        bot->GetDistance(state.moveX, state.moveY, state.moveZ) > 0.75f;
    if (!active) { state.moveReserved = false; state.escaping = false; value->Set(state); }
    return active;
}

bool Karazhan::FleshbeastEscaping(PlayerbotAI* ai)
{
    return FleshbeastLegActive(ai) && ai->GetAiObjectContext()->GetValue<FleshbeastState>("fleshbeast state")->Get().escaping;
}

bool Karazhan::FleshbeastNeedsMove(PlayerbotAI* ai, bool urgentOnly)
{
    FleshbeastFight const fight = GetFleshbeastFight(ai);
    if (fight.mobs.empty()) return false;
    Player* bot = ai->GetBot();
    if (bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || FleshbeastLegActive(ai) || FleshbeastNoSpot(ai)) return false;

    float const bx = bot->GetPositionX(), by = bot->GetPositionY();
    if (PlayerbotAI::IsTank(bot))
    {
        // Routine tank facing turn only in combat (never urgent reaction).
        if (urgentOnly) return false;
        Unit* held = nullptr;
        for (Unit* mob : fight.mobs)
            if (mob->GetVictim() == bot && mob->CanReachWithMeleeAttack(bot)) { held = mob; break; }
        if (!held) return false;
        float rx = 0.0f, ry = 0.0f;
        if (!FleshbeastRaidCentroid(ai, rx, ry)) return false;
        return FleshbeastPolicy::TankShouldTurnMob(held->GetPositionX(), held->GetPositionY(), held->GetOrientation(), rx, ry);
    }

    auto const cones = BuildFleshbeastCones(fight);
    if (MaidenSupport(ai, bot))
    {
        bool const inCone = FleshbeastPolicy::InAnyFrontalCone(cones, bx, by, FleshbeastPolicy::CONE_CLEAR_TRIGGER);
        bool looseNear = false;
        for (Unit* mob : fight.mobs)
            if (mob->GetVictim() == bot && sServerFacade.GetDistance2d(bot, mob) < 8.0f) { looseNear = true; break; }
        if (urgentOnly) return inCone || looseNear;
        return FleshbeastPolicy::SupportNeedsMove(cones, bx, by);
    }

    // Melee DPS: step behind the Fleshbeast whenever inside any frontal cone.
    return FleshbeastPolicy::InAnyFrontalCone(cones, bx, by, FleshbeastPolicy::CONE_CLEAR_TRIGGER);
}

bool Karazhan::GetFleshbeastPosition(PlayerbotAI* ai, bool urgentOnly, float& x, float& y, float& z)
{
    using namespace FleshbeastPolicy;
    FleshbeastFight const fight = GetFleshbeastFight(ai);
    if (fight.mobs.empty() || !FleshbeastNeedsMove(ai, urgentOnly)) return false;
    Player* bot = ai->GetBot();
    float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
    bool const indoor = !bot->GetTerrain()->IsOutdoors(bx, by, bz);

    std::list<Unit*> nearby;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, 40.0f);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
    Cell::VisitAllObjects(bot, searcher, 40.0f);

    if (PlayerbotAI::IsTank(bot))
    {
        Unit* held = nullptr;
        for (Unit* mob : fight.mobs)
            if (mob->GetVictim() == bot && mob->CanReachWithMeleeAttack(bot)) { held = mob; break; }
        float rx = 0.0f, ry = 0.0f;
        if (!held || !FleshbeastRaidCentroid(ai, rx, ry)) return false;
        float const mx = held->GetPositionX(), my = held->GetPositionY();
        float const baseAngle = std::atan2(my - ry, mx - rx);
        for (float const delta : {0.0f, 0.45f, -0.45f, 0.9f, -0.9f})
        {
            float const ang = baseAngle + delta;
            float const px = mx + std::cos(ang) * TANK_TURN_DIST;
            float const py = my + std::sin(ang) * TANK_TURN_DIST;
            float const pz = bot->GetMap()->GetHeight(px, py, bz + 4.0f);
            if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || std::fabs(pz - bz) > 2.0f) continue;
            if (indoor && bot->GetTerrain()->IsOutdoors(px, py, pz)) continue;
            if (!bot->IsWithinLOS(px, py, pz + 1.0f, true)) continue;
            if (!OperaHealerReach(SpellfilcherSupport(ai), px, py, pz)) continue;
            if (!WatchmanLegValid(ai, nearby, px, py, pz, MAX_TANK_TURN_PATH)) continue;
            x = px; y = py; z = pz;
            return true;
        }
        return false;
    }

    auto const cones = BuildFleshbeastCones(fight);
    if (!MaidenSupport(ai, bot))
    {
        // Melee DPS: move behind current target (or first Fleshbeast) outside all frontal cones.
        Unit* focus = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        if (!focus || !IsFleshbeastEntry(focus->GetEntry())) focus = fight.mobs.front();
        float const mx = focus->GetPositionX(), my = focus->GetPositionY(), mo = focus->GetOrientation();
        float const backAngle = mo + M_PI_F;
        for (float const dist : {MELEE_BEHIND_DIST, MELEE_BEHIND_DIST + 1.2f})
            for (float const delta : {0.0f, 0.4f, -0.4f, 0.8f, -0.8f})
            {
                float const ang = backAngle + delta;
                float const px = mx + std::cos(ang) * dist;
                float const py = my + std::sin(ang) * dist;
                float const pz = bot->GetMap()->GetHeight(px, py, bz + 4.0f);
                if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || std::fabs(pz - bz) > 2.0f) continue;
                if (indoor && bot->GetTerrain()->IsOutdoors(px, py, pz)) continue;
                if (InAnyFrontalCone(cones, px, py, CONE_CLEAR_TRIGGER)) continue;
                if (!bot->IsWithinLOS(px, py, pz + 1.0f, true)) continue;
                if (!WatchmanLegValid(ai, nearby, px, py, pz, MAX_POSITION_PATH)) continue;
                x = px; y = py; z = pz;
                return true;
            }
        return false;
    }

    // Ranged DPS & Healers: step outside frontal cones and >= SUPPORT_IDEAL_RANGE from all Fleshbeasts.
    std::vector<Player*> const tanks = WatchmanTanks(ai);
    bool const beforeInCone = InAnyFrontalCone(cones, bx, by, CONE_CLEAR_TRIGGER);
    float const beforeDist = NearestMobDistance(cones, bx, by);
    struct Spot { float x, y, z, score; };
    std::vector<Spot> spots;
    for (float const radius : {5.0f, 8.0f, 11.0f, 14.0f, 17.0f})
        for (int step = 0; step < 16; ++step)
        {
            float const angle = step * M_PI_F / 8.0f;
            float const px = bx + std::cos(angle) * radius, py = by + std::sin(angle) * radius;
            float const pz = bot->GetMap()->GetHeight(px, py, bz + 4.0f);
            if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || std::fabs(pz - bz) > 2.0f) continue;
            bool const afterInCone = InAnyFrontalCone(cones, px, py, CONE_CLEAR_DIST);
            float const afterDist = NearestMobDistance(cones, px, py);
            if (SupportSpotWorthIt(beforeInCone, beforeDist, afterInCone, afterDist))
                spots.push_back({px, py, pz, SupportSpotScore(cones, px, py, radius)});
        }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });

    for (bool const strict : {true, false})
    {
        if (!strict && !urgentOnly) break;
        uint32 validated = 0;
        for (Spot const& spot : spots)
        {
            if (++validated > 12) break;
            if (indoor && bot->GetTerrain()->IsOutdoors(spot.x, spot.y, spot.z)) continue;
            if (!bot->IsWithinLOS(spot.x, spot.y, spot.z + 1.0f, true)) continue;
            if (strict && !FleshbeastSupportSpotInReach(ai, fight, tanks, spot.x, spot.y, spot.z)) continue;
            if (!WatchmanLegValid(ai, nearby, spot.x, spot.y, spot.z, urgentOnly ? MAX_ESCAPE_PATH : MAX_POSITION_PATH)) continue;
            x = spot.x; y = spot.y; z = spot.z;
            return true;
        }
    }
    return false;
}

// Only the failed ranged dead-zone flee on a tanked Greater Fleshbeast uses
// this short, validated path. Do not change targeting, threat or other fights.
bool Karazhan::TryGreaterFleshbeastHunterStepBack(PlayerbotAI* ai, Unit* target)
{
    using namespace FleshbeastPolicy;
    Player* bot = ai->GetBot();
    if (!target || !target->IsAlive() || target->GetEntry() != NPC_GREATER_FLESHBEAST ||
        bot->GetMapId() != MAP_KARAZHAN || bot->getClass() != CLASS_HUNTER || !ai->IsRanged(bot) ||
        !ai->CanMove() || bot->GetTransportInfo() || !bot->IsWithinLOSInMap(target, true))
        return false;
    Unit* victim = target->GetVictim();
    Player* tank = victim && victim->GetTypeId() == TYPEID_PLAYER ? static_cast<Player*>(victim) : nullptr;
    if (!tank || tank == bot || !tank->IsAlive() || !PlayerbotAI::IsTank(tank) ||
        !bot->GetGroup() || tank->GetGroup() != bot->GetGroup()) return false;
    if (FleshbeastLegActive(ai)) return true;
    if (sServerFacade.isMoving(bot) || bot->IsNonMeleeSpellCasted(false)) return false;

    float maxCenter, minCenter;
    if (!ai->GetSpellRange("auto shot", &maxCenter, &minCenter)) return false;
    float steadyFar, steadyNear;
    if (ai->GetSpellRange("steady shot", &steadyFar, &steadyNear))
    {
        minCenter = std::max(minCenter, steadyNear);
        maxCenter = std::min(maxCenter, steadyFar);
    }
    float const reach = bot->GetCombinedCombatReach(target, false);
    minCenter += reach;
    maxCenter += reach;
    float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
    if (WatchmanDistance(target, bx, by, bz) > minCenter || maxCenter <= minCenter + 2.0f) return false;

    auto const fight = GetFleshbeastFight(ai);
    if (std::find(fight.mobs.begin(), fight.mobs.end(), target) == fight.mobs.end()) return false;
    auto const cones = BuildFleshbeastCones(fight);
    std::list<Unit*> nearby;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, 40.0f);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
    Cell::VisitAllObjects(bot, searcher, 40.0f);

    float const mx = target->GetPositionX(), my = target->GetPositionY();
    bool const indoors = !bot->GetTerrain()->IsOutdoors(bx, by, bz);
    float const away = std::atan2(by - my, bx - mx);
    auto const safeLanding = [&](float x, float y, float z)
    {
        return HunterFiringSpot(WatchmanDistance(target, x, y, z), minCenter, maxCenter) &&
            !InAnyFrontalCone(cones, x, y, CONE_CLEAR_DIST) &&
            target->IsWithinLOS(x, y, z + 1.0f, true);
    };
    for (float const extra : {0.0f, 2.0f, 4.0f})
        for (float const turn : {0.0f, 0.30f, -0.30f, 0.60f, -0.60f, 0.90f, -0.90f})
        {
            float const radius = std::max(minCenter + 2.0f, SUPPORT_MIN_RANGE) + extra;
            float const x = mx + radius * std::cos(away + turn), y = my + radius * std::sin(away + turn);
            float const z = bot->GetMap()->GetHeight(x, y, bz + 4.0f);
            if (!std::isfinite(z) || z <= INVALID_HEIGHT || std::fabs(z - bz) > 2.0f ||
                (indoors && bot->GetTerrain()->IsOutdoors(x, y, z)) ||
                !bot->IsWithinLOS(x, y, z + 1.0f, true) || !safeLanding(x, y, z)) continue;
            PointsArray points;
            if (!WatchmanLegValid(ai, nearby, x, y, z, MAX_POSITION_PATH, &cones, &points)) continue;
            auto const end = points.back();
            if (!safeLanding(end.x, end.y, end.z)) continue;
            bot->GetMotionMaster()->Clear();
            bot->StopMoving();
            Movement::MoveSplineInit init(*bot);
            init.MovebyPath(points);
            init.SetWalk(false);
            int32 const duration = init.Launch();
            if (duration <= 0) return false;

            auto value = ai->GetAiObjectContext()->GetValue<FleshbeastState>("fleshbeast state");
            auto state = value->Get();
            state.lastMove = WorldTimer::getMSTime();
            state.legUntil = state.lastMove + uint32(duration) + 250;
            state.moveX = end.x; state.moveY = end.y; state.moveZ = end.z;
            state.moveReserved = true; state.escaping = false; state.noSpotUntil = 0;
            value->Set(state);
            GroupBotTrace::LogReason(ai, "fleshbeast_hunter_range", "step_back_started", target);
            return true;
        }

    GroupBotTrace::LogReason(ai, "fleshbeast_hunter_range", "no_safe_step_back", target);
    return false;
}

Player* Karazhan::GetFleshbeastHealTarget(PlayerbotAI* ai, bool combat)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !PlayerbotAI::IsHeal(bot)) return nullptr;
    FleshbeastFight const fight = GetFleshbeastFight(ai);
    if (fight.bleeding.empty()) return nullptr;
    float const threshold = combat ? FleshbeastPolicy::HEAL_BLEED_COMBAT_PCT : FleshbeastPolicy::HEAL_BLEED_NONCOMBAT_PCT;
    Player* best = nullptr;
    float bestScore = -1.0f;
    for (Player* member : fight.bleeding)
    {
        if (!LivingMember(bot, member) || !member->IsWithinDistInMap(bot, FleshbeastPolicy::HEAL_RANGE) ||
            !bot->IsWithinLOSInMap(member)) continue;
        float const hp = member->GetHealthPercent();
        if (hp >= threshold) continue;
        float score = (100.0f - hp) + (!PlayerbotAI::IsTank(member) && hp < 60.0f ? 25.0f : 0.0f);
        if (score > bestScore) { bestScore = score; best = member; }
    }
    return best;
}

std::string Karazhan::GetFleshbeastDefensiveSpell(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || PlayerbotAI::IsTank(bot)) return "";
    FleshbeastFight const fight = GetFleshbeastFight(ai);
    if (fight.mobs.empty()) return "";

    bool targeted = false;
    for (Unit* mob : fight.mobs)
        if (mob->GetVictim() == bot) { targeted = true; break; }
    bool const lowBleed = bot->HasAura(FleshbeastPolicy::SPELL_GAPING_MAW) &&
        bot->GetHealthPercent() < FleshbeastPolicy::DEFENSIVE_BLEED_HP_PCT;
    if (!targeted && !lowBleed) return "";

    auto trySpell = [&](std::string const& name) -> std::string
    {
        return ai->CanCastSpell(name, bot, 0) ? name : "";
    };
    switch (bot->getClass())
    {
        case CLASS_MAGE:
            if (targeted || bot->GetHealthPercent() < 40.0f)
                if (auto s = trySpell("ice block"); !s.empty()) return s;
            return trySpell("ice barrier");
        case CLASS_PRIEST:
            if (targeted)
                if (auto s = trySpell("fade"); !s.empty()) return s;
            return trySpell("power word: shield");
        case CLASS_PALADIN:
            if (targeted)
            {
                if (auto s = trySpell("divine shield"); !s.empty()) return s;
                if (auto s = trySpell("blessing of protection"); !s.empty()) return s;
            }
            return "";
        case CLASS_ROGUE:
            if (targeted)
            {
                if (auto s = trySpell("vanish"); !s.empty()) return s;
                if (auto s = trySpell("evasion"); !s.empty()) return s;
            }
            return "";
        case CLASS_HUNTER:
            if (targeted) return trySpell("feign death");
            return "";
        case CLASS_WARLOCK:
            if (targeted) return trySpell("soulshatter");
            return "";
        case CLASS_SHAMAN:
            return trySpell("shamanistic rage");
        case CLASS_DRUID:
            return trySpell("barkskin");
        default:
            return "";
    }
}

bool Karazhan::FleshbeastAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_KARAZHAN || !target || !IsFleshbeastEntry(target->GetEntry())) return true;
    if (PlayerbotAI::IsTank(bot)) return true;
    std::vector<Player*> const tanks = WatchmanTanks(ai);
    bool const anyTankAlive = !tanks.empty();
    Player* victim = target->GetVictim() ? target->GetVictim()->GetBeneficiaryPlayer() : nullptr;
    bool const heldByTank = victim && PlayerbotAI::IsTank(victim);
    if (FleshbeastPolicy::DpsShouldHoldDamage(heldByTank, anyTankAlive, target->GetVictim() == bot))
    {
        GroupBotTrace::LogReason(ai, "fleshbeast|attack", "hold_damage_for_tank", target);
        return false;
    }
    if (heldByTank && target->GetVictim())
    {
        float const tankThreat = target->getThreatManager().getThreat(target->GetVictim());
        float const botThreat = target->getThreatManager().getThreat(bot);
        if (tankThreat > 0.0f && botThreat >= tankThreat * FleshbeastPolicy::NON_TANK_THREAT_CAP)
        {
            GroupBotTrace::LogReason(ai, "fleshbeast|attack", "high_threat_cap", target);
            return false;
        }
    }
    return true;
}

bool Karazhan::FleshbeastAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_KARAZHAN || !target || !IsFleshbeastEntry(target->GetEntry())) return true;
    if (PlayerbotAI::IsTank(bot)) return true;
    if (spell && IsPositiveSpell(spell, bot, target)) return true;
    return FleshbeastAllowsAttack(ai, target);
}
