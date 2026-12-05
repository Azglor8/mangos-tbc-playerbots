#include "playerbot/playerbot.h"
#include "playerbot/AiFactory.h"
#include "playerbot/ServerFacade.h"
#include "SerpentshrineHelpers.h"
#include "SerpentshrineTrashPolicy.h"
#include "LeotherasPolicy.h"
#include "KarathressSpitfirePolicy.h"
#include "MorogrimPolicy.h"
#include "TidewalkerTrash.h"
#include "HealCoordination.h"
#include "RaidTrashCcHelpers.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/strategy/values/TargetValue.h"
#include "RaidMisdirectionPolicy.h"
#include "KarazhanDungeonHelpers.h"
#include "OfftankStrategy.h"
#include "playerbot/strategy/actions/ReachTargetActions.h"
#include "playerbot/strategy/actions/ChangeStrategyAction.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "Spells/Spell.h"
#include "playerbot/GroupBotTrace.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Spells/SpellMgr.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSplineInit.h"
#include "Entities/DynamicObject.h"
#include "AI/ScriptDevAI/include/sc_instance.h"
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include "AI/ScriptDevAI/scripts/outland/coilfang_reservoir/serpent_shrine/serpent_shrine.h"
#include "Entities/Totem.h"
#include "Loot/LootMgr.h"
#include <limits>
#include <mutex>
#include <tuple>
#include <sstream>
#include <unordered_map>

using namespace ai;
using namespace ai::Serpentshrine;
namespace HP = ai::HydrossPolicy;
namespace SP = ai::SerpentshrineTrashPolicy;

// ---------------------------------------------------------------------------
// Hydross the Unstable (21216), Serpentshrine Cavern map 548. Mechanics verified
// 2026-11-14 against boss_hydross_the_unstable.cpp (form switch by the Cleansing
// Field aura 37935 of helper 21934, DoResetThreat + 4 spawns on every switch,
// frost / nature school immunity), creature_spell_list 2121601-2121603 (marks
// every 15 s, Water Tomb every 7 s on a random non-tank, Berserk 10 min),
// creature_template (22035 frost-immune, 22036 nature-immune) and spell_template.
// ---------------------------------------------------------------------------
namespace
{
    constexpr float SCAN_RANGE = 150.0f;
    constexpr float ENCOUNTER_RANGE = 150.0f;
    constexpr float SPAWN_RANGE = 80.0f;
    constexpr uint32 ELECTION_REFRESH_MS = 1000;
    constexpr uint32 ELECTION_STALE_MS = 30000;
    // Below this the kit (or the flask/glyph/armor kits) is missing.
    constexpr int32 MIN_KIT_RESISTANCE = 200;

    bool Living(Player* bot, Player* member)
    {
        return member && member->IsInWorld() && member->IsAlive() && member->GetMapId() == bot->GetMapId() &&
            !member->IsBeingTeleported();
    }

    bool InGroup(Player* bot, Player* member)
    {
        if (member == bot) return true;
        Group* group = bot->GetGroup();
        return group && member && group->IsMember(member->GetObjectGuid());
    }

    class EntryCheck
    {
    public:
        EntryCheck(WorldObject const* origin, uint32 a, uint32 b, float range) : origin(origin), a(a), b(b), range(range) {}
        WorldObject const& GetFocusObject() const { return *origin; }
        bool operator()(Unit* unit)
        {
            return unit && (unit->GetEntry() == a || unit->GetEntry() == b) && unit->IsAlive() &&
                origin->IsWithinDistInMap(unit, range);
        }
    private:
        WorldObject const* origin;
        uint32 a, b;
        float range;
    };

    // ---- Shared tank election / corrupt bearing, per boss -------------------
    struct Election
    {
        ObjectGuid frost, nature;
        float bearing = 0.0f;
        bool bearingValid = false;
        uint32 stamp = 0;
        // Form tracking shared by the group, so every bot times the same change.
        bool formKnown = false, corrupt = false, flipSeen = false;
        uint32 formSince = 0, formSeen = 0;
    };
    std::mutex electionLock;
    std::unordered_map<uint64, Election> elections;

    float FrostScore(Player* p) { return float(p->GetResistance(SPELL_SCHOOL_FROST) - p->GetResistance(SPELL_SCHOOL_NATURE)); }
    float NatureScore(Player* p) { return float(p->GetResistance(SPELL_SCHOOL_NATURE) - p->GetResistance(SPELL_SCHOOL_FROST)); }

    std::vector<Player*> GroupTanks(Player* bot)
    {
        std::vector<Player*> tanks;
        Group* group = bot->GetGroup();
        if (!group)
        {
            if (PlayerbotAI::IsTank(bot)) tanks.push_back(bot);
            return tanks;
        }
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (Living(bot, member) && PlayerbotAI::IsTank(member)) tanks.push_back(member);
        }
        // Spare tanks playing DPS are the reserve when fewer than two tanks are left.
        if (tanks.size() < 2)
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
                if (Living(bot, member) && memberAi && !PlayerbotAI::IsTank(member) &&
                    memberAi->GetAiObjectContext()->GetValue<HydrossState>("hydross state")->Get().dpsRole)
                    tanks.push_back(member);
            }
        return tanks;
    }

    // Frost tank: best frost-over-nature resistance (ties: raid Main Tank flag,
    // then lowest GUID); nature tank: best nature-over-frost of the rest.
    void Elect(Player* bot, Election& e)
    {
        std::vector<Player*> tanks = GroupTanks(bot);
        e.frost = ObjectGuid();
        e.nature = ObjectGuid();
        if (tanks.empty()) return;
        ObjectGuid const mainTank = bot->GetGroup() ? bot->GetGroup()->GetMainTankGuid() : ObjectGuid();
        Player* frost = nullptr;
        for (Player* t : tanks)
        {
            if (!frost) { frost = t; continue; }
            float const a = FrostScore(t), b = FrostScore(frost);
            if (a > b + 0.5f || (std::fabs(a - b) <= 0.5f &&
                ((t->GetObjectGuid() == mainTank && frost->GetObjectGuid() != mainTank) ||
                 (frost->GetObjectGuid() != mainTank && t->GetObjectGuid() < frost->GetObjectGuid()))))
                frost = t;
        }
        Player* nature = nullptr;
        for (Player* t : tanks)
        {
            if (t == frost) continue;
            if (!nature) { nature = t; continue; }
            float const a = NatureScore(t), b = NatureScore(nature);
            if (a > b + 0.5f || (std::fabs(a - b) <= 0.5f && t->GetObjectGuid() < nature->GetObjectGuid()))
                nature = t;
        }
        e.frost = frost->GetObjectGuid();
        // A single tank does both forms.
        e.nature = nature ? nature->GetObjectGuid() : e.frost;
    }

    bool FloorAt(Unit* boss, float x, float y, float& z)
    {
        z = boss->GetTerrain()->GetHeightStatic(x, y, HP::FIELD_Z + 5.0f, true, 15.0f);
        return std::isfinite(z) && z > INVALID_HEIGHT && std::fabs(z - HP::FIELD_Z) <= HP::FLOOR_TOLERANCE;
    }

    // The whole walk out (22 yd .. corrupt anchor) is platform floor, out of deep
    // water, and visible from the centre.
    bool BearingValid(Unit* boss, float bearing)
    {
        float lastZ = HP::FIELD_Z;
        for (float r : { 16.0f, 22.0f, 26.0f, HP::CORRUPT_DRAG, HP::CORRUPT_ANCHOR })
        {
            float const x = HP::FIELD_X + std::cos(bearing) * r, y = HP::FIELD_Y + std::sin(bearing) * r;
            float z;
            if (!FloorAt(boss, x, y, z)) return false;
            if (r >= HP::CORRUPT_DRAG && boss->GetTerrain()->IsSwimmable(x, y, z)) return false;
            lastZ = z;
        }
        float const ax = HP::FIELD_X + std::cos(bearing) * HP::CORRUPT_ANCHOR;
        float const ay = HP::FIELD_Y + std::sin(bearing) * HP::CORRUPT_ANCHOR;
        return boss->GetMap()->IsInLineOfSight(HP::FIELD_X, HP::FIELD_Y, HP::FIELD_Z + 2.0f, ax, ay, lastZ + 2.0f, true);
    }

    // Preferred: toward where the nature tank stands (else the raid); the first
    // valid line closest to it wins.
    bool ChooseBearing(Player* bot, Unit* boss, Player* natureTank, float& bearing)
    {
        float px = 0.0f, py = 0.0f;
        bool preferred = false;
        if (natureTank && HP::DistanceFromField(natureTank->GetPositionX(), natureTank->GetPositionY()) >= 8.0f)
        {
            px = natureTank->GetPositionX(); py = natureTank->GetPositionY(); preferred = true;
        }
        else if (Group* group = bot->GetGroup())
        {
            int n = 0;
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!Living(bot, member)) continue;
                px += member->GetPositionX(); py += member->GetPositionY(); ++n;
            }
            if (n) { px /= n; py /= n; preferred = HP::DistanceFromField(px, py) >= 8.0f; }
        }
        float const want = preferred ? std::atan2(py - HP::FIELD_Y, px - HP::FIELD_X) : 0.0f;
        float const step = 2.0f * M_PI_F / HP::BEARING_STEPS;
        for (int k = 0; k <= HP::BEARING_STEPS / 2; ++k)
            for (int sign : { 1, -1 })
            {
                if (k == 0 && sign < 0) continue;
                float const b = want + sign * k * step;
                if (BearingValid(boss, b)) { bearing = b; return true; }
            }
        bearing = want;
        return false;
    }

    void RefreshElection(PlayerbotAI* ai, Unit* boss, HydrossState& state)
    {
        Player* bot = ai->GetBot();
        uint32 const now = WorldTimer::getMSTime();
        if (state.electionChecked && WorldTimer::getMSTimeDiff(state.electionChecked, now) < ELECTION_REFRESH_MS &&
            state.frost) return;
        state.electionChecked = now;
        uint64 const key = boss->GetObjectGuid().GetRawValue();
        std::lock_guard<std::mutex> guard(electionLock);
        Election& e = elections[key];
        auto alive = [&](ObjectGuid guid)
        {
            Player* p = guid ? sObjectMgr.GetPlayer(guid) : nullptr;
            return p && Living(bot, p) && InGroup(bot, p) && PlayerbotAI::IsTank(p);
        };
        bool const stale = !e.stamp || WorldTimer::getMSTimeDiff(e.stamp, now) > ELECTION_STALE_MS;
        if (stale)
            e = Election();
        // 2026-12-02 (17:31 pull): the nature tank died, the frost tank took both forms and
        // kept them after the rez; the Corrupt pickup then had no nature tank. A single-tank
        // election is redone as soon as a second living tank is back.
        bool const regainedTank = e.frost && e.frost == e.nature && GroupTanks(bot).size() >= 2;
        if (stale || !alive(e.frost) || !alive(e.nature) || regainedTank)
        {
            ObjectGuid const oldFrost = e.frost, oldNature = e.nature;
            Elect(bot, e);
            if (e.frost != oldFrost || e.nature != oldNature)
            {
                std::string candidates;
                for (Player* t : GroupTanks(bot))
                    candidates += std::string(candidates.empty() ? "" : ",") + t->GetName() + ":" +
                        std::to_string(t->GetResistance(SPELL_SCHOOL_FROST)) + "/" + std::to_string(t->GetResistance(SPELL_SCHOOL_NATURE));
                Player* f = sObjectMgr.GetPlayer(e.frost);
                Player* n = sObjectMgr.GetPlayer(e.nature);
                GroupBotTrace::LogReason(ai, "hydross", "tank_election", boss,
                    std::string("frost=") + (f ? f->GetName() : "none") + ";frost_res=" + std::to_string(f ? f->GetResistance(SPELL_SCHOOL_FROST) : 0) +
                    ";nature=" + (n ? n->GetName() : "none") + ";nature_res=" + std::to_string(n ? n->GetResistance(SPELL_SCHOOL_NATURE) : 0) +
                    ";candidates_frost_nature=" + candidates);
            }
        }
        if (!e.bearingValid && e.nature)
        {
            float b = 0.0f;
            bool const ok = ChooseBearing(bot, boss, sObjectMgr.GetPlayer(e.nature), b);
            e.bearing = b;
            e.bearingValid = true;
            GroupBotTrace::LogReason(ai, "hydross", ok ? "corrupt_side_chosen" : "corrupt_side_unchecked", boss,
                "bearing=" + std::to_string(b) + ";x=" + std::to_string(HP::FIELD_X + std::cos(b) * HP::CORRUPT_ANCHOR) +
                ";y=" + std::to_string(HP::FIELD_Y + std::sin(b) * HP::CORRUPT_ANCHOR));
        }
        e.stamp = now;
        state.frost = e.frost;
        state.nature = e.nature;
        state.bearing = e.bearing;
        state.bearingValid = e.bearingValid;
    }

    void TrackForm(Unit* boss, bool corrupt, HydrossState& state)
    {
        uint32 const now = WorldTimer::getMSTime();
        std::lock_guard<std::mutex> guard(electionLock);
        Election& e = elections[boss->GetObjectGuid().GetRawValue()];
        // Nobody looked for a while: a new pull.
        if (!e.formKnown || WorldTimer::getMSTimeDiff(e.formSeen, now) > 5000)
        {
            e.formKnown = true;
            e.corrupt = corrupt;
            e.flipSeen = false;
            e.formSince = now;
        }
        else if (e.corrupt != corrupt)
        {
            e.corrupt = corrupt;
            e.flipSeen = true;
            e.formSince = now;
        }
        e.formSeen = now;
        state.formKnown = true;
        state.corrupt = e.corrupt;
        state.flipSeen = e.flipSeen;
        state.formSince = e.formSince;
    }

    Unit* Resolve(PlayerbotAI* ai, ObjectGuid guid)
    {
        Player* bot = ai->GetBot();
        Unit* unit = guid ? ai->GetUnit(guid) : nullptr;
        return unit && unit->IsInWorld() && unit->IsAlive() && unit->GetMap() == bot->GetMap() ? unit : nullptr;
    }

    Player* ResolvePlayer(Player* bot, ObjectGuid guid)
    {
        Player* p = guid ? sObjectMgr.GetPlayer(guid) : nullptr;
        return p && Living(bot, p) ? p : nullptr;
    }

    int HighestMark(Unit* unit, HP::Form form)
    {
        if (!unit) return 0;
        uint32 const* marks = form == HP::Form::Clean ? HP::MARK_HYDROSS : HP::MARK_CORRUPTION;
        for (int i = 5; i >= 0; --i)
            if (unit->HasAura(marks[i])) return i + 1;
        return 0;
    }

    float Distance3d(Unit* unit, float x, float y, float z)
    {
        float const dx = unit->GetPositionX() - x, dy = unit->GetPositionY() - y, dz = unit->GetPositionZ() - z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    bool Reservation(Player* member, HydrossState& state)
    {
        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        if (!memberAi) return false;
        state = memberAi->GetAiObjectContext()->GetValue<HydrossState>("hydross state")->Get();
        return state.moveReserved && sServerFacade.isMoving(member) &&
            WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 8000;
    }

    // Closest other living group member (Water Tomb hits 5 yd around its target).
    float Clearance(PlayerbotAI* ai, float x, float y, float z, bool pets)
    {
        Player* bot = ai->GetBot();
        float clearance = 40.0f;
        Group* group = bot->GetGroup();
        if (!group) return clearance;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member == bot || !Living(bot, member)) continue;
            float distance = Distance3d(member, x, y, z);
            HydrossState reservation;
            if (Reservation(member, reservation))
                distance = std::max(distance, std::hypot(x - reservation.moveX, y - reservation.moveY));
            clearance = std::min(clearance, distance);
            if (pets)
                if (Pet* pet = member->GetPet())
                    if (pet->IsInWorld() && pet->IsAlive() && pet->GetMap() == bot->GetMap())
                        clearance = std::min(clearance, Distance3d(pet, x, y, z) + 1.5f);
        }
        return clearance;
    }

    bool IsHealSpell(SpellEntry const* spell)
    {
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_HEAL || spell->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_HEAL)
                return true;
        return false;
    }

    bool IsTauntSpell(SpellEntry const* spell)
    {
        if (spell->Id == 31789) return true; // Righteous Defense (positive parent, taunting child)
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME)
                return true;
        return false;
    }

    struct Taunt { char const* name = nullptr; uint32 id = 0; bool onVictim = false; };
    Taunt TauntOf(Player* tank)
    {
        switch (tank->getClass())
        {
            case CLASS_DRUID:   return { "growl", 6795, false };
            case CLASS_WARRIOR: return { "taunt", 355, false };
            case CLASS_PALADIN: return { "righteous defense", 31789, true };
            default:            return {};
        }
    }
    constexpr float TAUNT_MELEE_RANGE = 5.0f, TAUNT_ALLY_RANGE = 39.0f;
}

bool Serpentshrine::IsHydrossSpawn(Unit* unit)
{
    return unit && (unit->GetEntry() == HP::NPC_PURE_SPAWN || unit->GetEntry() == HP::NPC_TAINTED_SPAWN);
}

HydrossEncounter Serpentshrine::GetHydrossEncounter(PlayerbotAI* ai)
{
    HydrossEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_SERPENTSHRINE) return fight;
    auto value = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state");
    HydrossState state = value->Get();
    bool dirty = false;
    uint32 const now = WorldTimer::getMSTime();
    Unit* boss = Resolve(ai, state.boss);
    // Every bot on the map runs the universal start trigger: grid-scan at most
    // once per second, and only near the Hydross platform.
    if (!boss && HP::DistanceFromField(bot->GetPositionX(), bot->GetPositionY()) < SCAN_RANGE &&
        (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 1000))
    {
        std::list<Unit*> units;
        EntryCheck check(bot, HP::NPC_HYDROSS, HP::NPC_HYDROSS, SCAN_RANGE);
        MaNGOS::UnitListSearcher<EntryCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, SCAN_RANGE);
        state.boss = units.empty() ? ObjectGuid() : units.front()->GetObjectGuid();
        state.scanned = now;
        dirty = true;
        boss = Resolve(ai, state.boss);
    }
    if (!boss || !bot->IsAlive() || !boss->IsInCombat() || sServerFacade.GetDistance2d(bot, boss) > ENCOUNTER_RANGE ||
        !IsGroupEngagedAoeTarget(ai, boss))
    {
        if (dirty) value->Set(state);
        return fight;
    }
    fight.active = true;
    fight.boss = boss;
    fight.form = HP::FormOf(boss->HasAura(HP::SPELL_CORRUPTION));
    bool const corrupt = fight.form == HP::Form::Corrupt;
    uint32 const previousFormSince = state.formSince;
    TrackForm(boss, corrupt, state);
    if (state.formSince != previousFormSince)
    {
        state.holder = ObjectGuid();
        state.holderSince = 0;
        dirty = true;
    }
    RefreshElection(ai, boss, state);
    fight.frostTank = ResolvePlayer(bot, state.frost);
    fight.natureTank = ResolvePlayer(bot, state.nature);
    fight.onFormTank = corrupt ? fight.natureTank : fight.frostTank;
    fight.offFormTank = corrupt ? fight.frostTank : fight.natureTank;
    if (fight.offFormTank == fight.onFormTank) fight.offFormTank = nullptr;
    // With the on-form tank dead the other one takes him rather than nobody.
    if (!fight.onFormTank) { fight.onFormTank = fight.offFormTank; fight.offFormTank = nullptr; }
    fight.bearing = state.bearing;
    fight.bearingValid = state.bearingValid;
    // A human nature tank picks the side by standing there.
    if (fight.natureTank && !fight.natureTank->GetPlayerbotAI() &&
        HP::DistanceFromField(fight.natureTank->GetPositionX(), fight.natureTank->GetPositionY()) >= HP::CORRUPT_HOLD - 4.0f)
    {
        fight.bearing = std::atan2(fight.natureTank->GetPositionY() - HP::FIELD_Y, fight.natureTank->GetPositionX() - HP::FIELD_X);
        fight.bearingValid = true;
    }

    // Holder tracking: the on-form tank has held him since `holderSince`.
    Unit* victim = boss->GetVictim();
    ObjectGuid const holder = victim && fight.onFormTank && victim == fight.onFormTank ? victim->GetObjectGuid() : ObjectGuid();
    if (holder != state.holder)
    {
        state.holder = holder;
        state.holderSince = holder ? now : 0;
        dirty = true;
    }
    uint32 const heldMs = state.holder ? WorldTimer::getMSTimeDiff(state.holderSince, now) : 0;
    fight.secured = HP::Secured(bool(state.holder), heldMs);
    fight.flipSeen = state.flipSeen;
    fight.msSinceFlip = WorldTimer::getMSTimeDiff(state.formSince, now);
    if (state.formSince != previousFormSince && !state.flipSeen) { state.openingSecured = false; dirty = true; }
    if (fight.secured && !state.openingSecured) { state.openingSecured = true; dirty = true; }
    fight.opening = HP::OpeningUnsettled(fight.msSinceFlip, fight.flipSeen, state.openingSecured);
    // Marks on this bot, the boss's victim and the on-form tank; the time in
    // form backs them up (marks every 15 s from the change).
    fight.tier = HP::EffectiveTier(std::max({ HighestMark(bot, fight.form), HighestMark(victim, fight.form),
        HighestMark(fight.onFormTank, fight.form) }), fight.msSinceFlip, fight.flipSeen);
    fight.step = HP::StepOf(fight.tier, fight.msSinceFlip, fight.flipSeen, fight.secured);
    fight.dragOverdue = HP::DragOverdue(fight.step, fight.msSinceFlip);

    // Spawns, rescanned twice a second.
    if (!state.spawnScan || WorldTimer::getMSTimeDiff(state.spawnScan, now) >= 500)
    {
        std::list<Unit*> units;
        EntryCheck check(boss, HP::NPC_PURE_SPAWN, HP::NPC_TAINTED_SPAWN, SPAWN_RANGE);
        MaNGOS::UnitListSearcher<EntryCheck> searcher(units, check);
        Cell::VisitAllObjects(boss, searcher, SPAWN_RANGE);
        state.spawns.clear();
        for (Unit* unit : units) state.spawns.push_back(unit->GetObjectGuid());
        // 2026-12-02: Tainted Water Elementals (OOC timer summons) join the fight as adds.
        std::list<Unit*> elementals;
        EntryCheck elementalCheck(boss, HP::NPC_TAINTED_ELEMENTAL, HP::NPC_TAINTED_ELEMENTAL, SPAWN_RANGE);
        MaNGOS::UnitListSearcher<EntryCheck> elementalSearcher(elementals, elementalCheck);
        Cell::VisitAllObjects(boss, elementalSearcher, SPAWN_RANGE);
        state.elementals.clear();
        for (Unit* unit : elementals) state.elementals.push_back(unit->GetObjectGuid());
        state.spawnScan = now;
        dirty = true;
    }
    for (ObjectGuid const& guid : state.spawns)
        if (Unit* spawn = Resolve(ai, guid))
            if (!sServerFacade.IsFriendlyTo(bot, spawn)) fight.spawns.push_back(spawn);
    fight.adds = fight.spawns;
    for (ObjectGuid const& guid : state.elementals)
        if (Unit* add = Resolve(ai, guid))
            if (add->IsAlive() && add->IsInCombat() && !sServerFacade.IsFriendlyTo(bot, add)) fight.adds.push_back(add);
    fight.addDuty = HP::AddDuty(fight.offFormTank != nullptr, fight.opening, fight.step,
        fight.offFormTank && victim == fight.offFormTank);
    fight.addTank = fight.addDuty ? fight.offFormTank : fight.onFormTank;

    if (int(fight.step) != state.loggedStep)
    {
        GroupBotTrace::LogReason(ai, "hydross", HP::StepName(fight.step), boss,
            std::string("form=") + (corrupt ? "corrupt" : "clean") + ";tier=" + std::to_string(fight.tier) +
            ";field_dist=" + std::to_string(int(HP::DistanceFromField(boss->GetPositionX(), boss->GetPositionY()))) +
            ";spawns=" + std::to_string(fight.spawns.size()) +
            ";on_form=" + (fight.onFormTank ? fight.onFormTank->GetName() : "none"));
        state.loggedStep = int(fight.step);
        dirty = true;
    }
    if (dirty) value->Set(state);
    return fight;
}

bool Serpentshrine::IsFrostTank(PlayerbotAI* ai, HydrossEncounter const& fight) { return fight.frostTank && fight.frostTank == ai->GetBot(); }
bool Serpentshrine::IsNatureTank(PlayerbotAI* ai, HydrossEncounter const& fight) { return fight.natureTank && fight.natureTank == ai->GetBot(); }
bool Serpentshrine::IsOnFormTank(PlayerbotAI* ai, HydrossEncounter const& fight) { return fight.onFormTank && fight.onFormTank == ai->GetBot(); }
bool Serpentshrine::IsOffFormTank(PlayerbotAI* ai, HydrossEncounter const& fight) { return fight.offFormTank && fight.offFormTank == ai->GetBot(); }

bool Serpentshrine::HydrossSupport(PlayerbotAI* ai, Player* member)
{
    return member && !PlayerbotAI::IsTank(member) && (PlayerbotAI::IsHeal(member) || ai->IsRanged(member));
}

Unit* Serpentshrine::GetHydrossSpawnFocus(PlayerbotAI* ai, HydrossEncounter const& fight)
{
    Unit* best = nullptr;
    for (Unit* spawn : fight.spawns)
    {
        if (!best || HP::SpawnBefore(spawn->GetHealthPercent(), spawn->GetObjectGuid().GetCounter(),
            best->GetHealthPercent(), best->GetObjectGuid().GetCounter()))
            best = spawn;
    }
    return best;
}

bool Serpentshrine::IsHydrossAdd(Unit* unit)
{
    return unit && (IsHydrossSpawn(unit) || unit->GetEntry() == HP::NPC_TAINTED_ELEMENTAL);
}

namespace
{
    bool IsTankPlayer(Unit* unit)
    {
        return unit && unit->GetTypeId() == TYPEID_PLAYER && PlayerbotAI::IsTank(static_cast<Player*>(unit));
    }

    // Collected: next to him or to the add tank, where the warlocks' AoE lands.
    bool AddCollected(HydrossEncounter const& fight, Unit* add)
    {
        if (sServerFacade.GetDistance2d(add, fight.boss) <= HP::ADD_STACK_RADIUS) return true;
        return fight.addTank && sServerFacade.GetDistance2d(add, fight.addTank) <= HP::ADD_STACK_RADIUS;
    }

    Unit* CollectedAddFocus(HydrossEncounter const& fight)
    {
        Unit* best = nullptr;
        for (Unit* add : fight.adds)
            if (AddCollected(fight, add) && (!best || HP::SpawnBefore(add->GetHealthPercent(), add->GetObjectGuid().GetCounter(),
                best->GetHealthPercent(), best->GetObjectGuid().GetCounter())))
                best = add;
        return best;
    }

    // Add duty: a loose add (on a non-tank) nearest the add tank first, else the
    // lowest-health add already on it.
    Unit* AddTankTarget(Player* bot, HydrossEncounter const& fight, Unit** looseVictim = nullptr)
    {
        Unit* loose = nullptr;
        Unit* held = nullptr;
        for (Unit* add : fight.adds)
        {
            Unit* victim = add->GetVictim();
            if (victim && victim != bot && !IsTankPlayer(victim))
            {
                if (!loose || sServerFacade.GetDistance2d(bot, add) < sServerFacade.GetDistance2d(bot, loose))
                {
                    loose = add;
                    if (looseVictim) *looseVictim = victim;
                }
            }
            else if (!held || HP::SpawnBefore(add->GetHealthPercent(), add->GetObjectGuid().GetCounter(),
                held->GetHealthPercent(), held->GetObjectGuid().GetCounter()))
                held = add;
        }
        return loose ? loose : held;
    }
}

Unit* Serpentshrine::GetHydrossTarget(PlayerbotAI* ai)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    Player* bot = ai->GetBot();
    if (!fight.active || PlayerbotAI::IsHeal(bot)) return nullptr;
    if (IsOnFormTank(ai, fight)) return fight.boss;
    // The other resistance tank: collects the adds while he is held (2026-12-02),
    // otherwise stays clear of the boss.
    if (IsOffFormTank(ai, fight)) return fight.addDuty ? AddTankTarget(bot, fight) : nullptr;
    // Before 2026-12-02 (19:49 pull): every DPS took the spawn focus first, wherever it was.
    // if (Unit* spawn = GetHydrossSpawnFocus(ai, fight)) return spawn;
    Unit* collected = CollectedAddFocus(fight);
    bool const bossAllowed = HydrossAllowsAttack(ai, fight.boss);
    bool const melee = !HydrossSupport(ai, bot) && !ai->IsRanged(bot);
    if (HP::DpsFocusOf(bot->getClass() == CLASS_WARLOCK, melee, collected != nullptr, bossAllowed) == HP::DpsFocus::Adds)
        return collected;
    return bossAllowed ? fight.boss : nullptr;
}

bool Serpentshrine::HydrossTransition(PlayerbotAI* ai)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    return fight.active && (fight.step == HP::Step::Drag || fight.step == HP::Step::Pickup);
}

bool Serpentshrine::HydrossAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    if (!target) return true;
    bool const spawn = IsHydrossSpawn(target);
    if (!spawn && target->GetEntry() != HP::NPC_HYDROSS) return true;
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active) return true;
    Player* bot = ai->GetBot();
    bool const onForm = IsOnFormTank(ai, fight), offForm = IsOffFormTank(ai, fight);
    if (spawn)
        return !PlayerbotAI::IsHeal(bot) && (!offForm || fight.addDuty);
    if (target != fight.boss) return true;
    if (!HP::BossDamageAllowed(PlayerbotAI::IsHeal(bot), onForm, offForm, fight.dragOverdue ? HP::Step::Hold : fight.step)) return false;
    if (onForm) return true;
    // Spare tanks and DPS stay under 90% of the tank he is hitting.
    Unit* victim = fight.boss->GetVictim();
    bool const tankHolds = victim && fight.onFormTank && victim == fight.onFormTank;
    ThreatManager& threat = sServerFacade.GetThreatManager(fight.boss);
    float const pet = bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f;
    float const reference = victim ? threat.getThreat(victim) : 0.0f;
    // Under Misdirection the hunter's own shots feed the tank.
    bool const misdirecting = bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION);
    // Before 2026-12-02 (17:30 pull):
    // if (!misdirecting && HP::OpeningHold(fight.msSinceFlip, fight.flipSeen)) return false;
    // ... HP::ThreatReady(own, pet, reference, tankHolds, HP::ThreatCapAt(fight.msSinceFlip));
    float const own = misdirecting ? 0.0f : threat.getThreat(bot);
    // Misdirected shots feed the tank: allowed as soon as it holds him.
    if (misdirecting) return tankHolds;
    return HP::ThreatReady(own, pet, reference, tankHolds, HP::DpsThreatCap(reference));
}

namespace
{
    bool HealerWalking(PlayerbotAI* ai, HydrossEncounter const& fight);
}

bool Serpentshrine::HydrossAllowsHeal(PlayerbotAI* ai, Unit* target)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active || !target || target->GetTypeId() != TYPEID_PLAYER) return true;
    Player* player = static_cast<Player*>(target);
    // 2026-12-02 (21:04 change): a healer walking to its side of the line before he changes
    // casts emergency heals only; any other cast stops the walk.
    if (!HP::HealerWalkHeal(fight.step, HealerWalking(ai, fight), PlayerbotAI::IsTank(player), player->GetHealthPercent()))
        return false;
    // Pickup and the pull opening: heals add threat before the tank has any.
    if (fight.step != HP::Step::Pickup && !fight.opening) return true;
    // 2026-12-02 (17:30 pull): no heal, the tank's included, before the tank he hits has a lead.
    Unit* victim = fight.boss->GetVictim();
    bool const tankHolds = victim && fight.onFormTank && victim == fight.onFormTank;
    float const tankThreat = fight.onFormTank ? sServerFacade.GetThreatManager(fight.boss).getThreat(fight.onFormTank) : 0.0f;
    if (!HP::OpeningHealAllowed(tankThreat, tankHolds, player->GetHealthPercent())) return false;
    return HP::PickupHealAllowed(PlayerbotAI::IsTank(player), player->GetHealthPercent());
}

namespace
{
    bool IsLastingDamage(SpellEntry const* spell)
    {
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (spell->Effect[i] == SPELL_EFFECT_PERSISTENT_AREA_AURA) return true;
            uint32 const aura = spell->EffectApplyAuraName[i];
            if (aura == SPELL_AURA_PERIODIC_DAMAGE || aura == SPELL_AURA_PERIODIC_LEECH ||
                aura == SPELL_AURA_PERIODIC_DAMAGE_PERCENT) return true;
        }
        return false;
    }

    bool DealsDirectDamage(SpellEntry const* spell)
    {
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_SCHOOL_DAMAGE || spell->Effect[i] == SPELL_EFFECT_WEAPON_DAMAGE ||
                spell->Effect[i] == SPELL_EFFECT_WEAPON_DAMAGE_NOSCHOOL || spell->Effect[i] == SPELL_EFFECT_NORMALIZED_WEAPON_DMG ||
                spell->Effect[i] == SPELL_EFFECT_WEAPON_PERCENT_DAMAGE)
                return true;
        return false;
    }

    // Heals that land after the cast: HoTs, Prayer of Mending (33076), Earth Shield (974 ranks).
    bool IsLastingHeal(SpellEntry const* spell)
    {
        if (spell->Id == 33076 || spell->Id == 974 || spell->Id == 32593 || spell->Id == 32594) return true;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_HEAL) return true;
        return false;
    }
}

bool Serpentshrine::HydrossAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!spell) return true;
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active) return true;
    Player* bot = ai->GetBot();
    bool const onForm = IsOnFormTank(ai, fight);
    // Taunts: only the tank of the current form (the other would drag him back
    // over the line or take him with the wrong resistance).
    if (IsTauntSpell(spell))
    {
        Unit* tauntTarget = target;
        if (spell->Id == 31789 && target && target->GetTypeId() == TYPEID_PLAYER)
            tauntTarget = fight.boss->GetVictim() == target ? fight.boss : nullptr;
        if (tauntTarget == fight.boss && !onForm) return false;
        // 2026-12-02: an area taunt (Challenging Shout 1161 / Roar 5209) by the other tank would
        // also reach him when he is within its 10 yd.
        uint32 const first = sSpellMgr.GetFirstSpellInChain(spell->Id);
        if (!onForm && (first == 1161 || first == 5209) &&
            bot->GetDistance(fight.boss, true, DIST_CALC_COMBAT_REACH) <= HP::CHALLENGING_SHOUT_RANGE + 2.0f) return false;
        // 2026-12-02: the add tank may taunt adds (never him).
        // (Righteous Defense on a player he hits already maps to him above.)
        if (IsOffFormTank(ai, fight) && !fight.addDuty) return false;
    }
    bool const offForm = IsOffFormTank(ai, fight);
    // The add tank stands next to him: nothing that also hits him (Cleave 845, Avenger's Shield 31935).
    if (offForm && target && IsHydrossAdd(target) &&
        (sSpellMgr.GetFirstSpellInChain(spell->Id) == 845 || sSpellMgr.GetFirstSpellInChain(spell->Id) == 31935))
        return false;
    bool const nearBoss = sServerFacade.GetDistance2d(bot, fight.boss) < 30.0f;
    // 2026-12-02 (17:31 pull): lasting/area damage is checked before positivity:
    // IsPositiveSpell called Consecration (no unit target) positive, so the old tank's
    // Consecrations at 17:31:21/29 passed every rule below and kept him through two taunts.
    if (IsLastingDamage(spell) && !IsLastingHeal(spell) && !IsHealSpell(spell))
    {
        if ((!target || target == fight.boss) &&
            !HydrossLastingDamageAllowed(ai, uint32(std::max(0, GetSpellDuration(spell))))) return false;
        if (!target && nearBoss && (offForm || (HydrossTransition(ai) && !onForm))) return false;
    }
    // The other-resistance tank builds no threat on him: Holy Shield's block damage
    // (x Righteous Fury) is threat while he still swings at it.
    // 2026-12-02: once he no longer hits it, Holy Shield only blocks the adds (add duty).
    // 2026-12-02 (rotation review): also while he is dragged to it, so it takes him with Holy Shield up.
    // Previous: if (offForm && ... == 20925 && (!fight.addDuty || fight.boss->GetVictim() == bot)) return false;
    if (offForm && sSpellMgr.GetFirstSpellInChain(spell->Id) == 20925 &&
        !HP::OffFormHolyShieldAllowed(fight.boss->GetVictim() == bot, fight.addDuty, fight.dragOverdue ? HP::Step::Hold : fight.step))
        return false;
    // During Pickup the tank taking him helps nobody else (Blessing of Protection at 20:23:17).
    if (!HP::PickupHelpAllowed(onForm, fight.dragOverdue ? HP::Step::Hold : fight.step, !target || target == bot, IsTauntSpell(spell)) &&
        IsPositiveSpell(spell, bot, target))
        return false;
    // He is immune to every mechanic: pure control on him is a wasted GCD (Hammer of Justice at 20:23:13).
    if (target == fight.boss && spell->Mechanic &&
        !HP::ControlOnBossAllowed(fight.boss->IsImmuneToSpell(spell, false, (1 << MAX_EFFECT_INDEX) - 1, bot), DealsDirectDamage(spell)))
        return false;
    // Earth Shield / Prayer of Mending on an elected tank heal on hits after the threat
    // wipe (and in the first second of the pull) and give him to the caster.
    if (target && (target == fight.frostTank || target == fight.natureTank) &&
        (sSpellMgr.GetFirstSpellInChain(spell->Id) == 974 || spell->Id == 33076))
        return false;
    bool const positive = IsPositiveSpell(spell, bot, target);
    if (positive)
    {
        // 2026-12-02 (second review): a HoT ticking after the threat wipe gave him to the healer.
        if (IsLastingHeal(spell) && sServerFacade.GetDistance2d(bot, fight.boss) <= 60.0f)
        {
            Unit* healed = target ? target : bot;
            if (!HP::LastingHealAllowed(fight.dragOverdue ? HP::Step::Hold : fight.step, fight.msSinceFlip,
                uint32(std::max(0, GetSpellDuration(spell))), healed->GetHealthPercent()))
                return false;
        }
        if (IsHealSpell(spell)) return HydrossAllowsHeal(ai, target ? target : bot);
        // Pull opening: buffs, seals and totems in combat add threat before the tank
        // has any (2026-12-02 16:38:47 he left the tank for the nature tank in 1 s).
        if (fight.opening && !onForm && spell->Id != RaidMisdirectionPolicy::SPELL_MISDIRECTION) return false;
        return true;
    }
    // 2026-12-02: Seed of Corruption only on a pack stacked on him (its 15 yd burst hits him too).
    if (spell->Id == HP::SPELL_SEED_OF_CORRUPTION || sSpellMgr.GetFirstSpellInChain(spell->Id) == HP::SPELL_SEED_OF_CORRUPTION)
    {
        if (!target) return false;
        bool const onBoss = sServerFacade.GetDistance2d(target, fight.boss) <= HP::SEED_STACK_RADIUS;
        int stacked = onBoss ? 1 : 0;
        int adds = 0;
        // 2026-12-02: Tainted Water Elementals count too; a stack of collected adds is
        // enough on its own (the add tank holds them next to him).
        for (Unit* add : fight.adds)
            if (sServerFacade.GetDistance2d(target, add) <= HP::SEED_STACK_RADIUS) { ++stacked; ++adds; }
        if (!HP::SeedAllowed(onBoss, stacked) && !HP::AddSeedAllowed(adds)) return false;
        // The burst (15 yd) damages him too: his damage and lasting-damage rules apply then.
        if (sServerFacade.GetDistance2d(target, fight.boss) <= 15.0f &&
            (!HydrossAllowsAttack(ai, fight.boss) || !HydrossLastingDamageAllowed(ai, 18000))) return false;
    }
    if (IsLastingDamage(spell) && (!target || target == fight.boss) &&
        !HydrossLastingDamageAllowed(ai, uint32(std::max(0, GetSpellDuration(spell)))))
        return false;
    // Hydross is immune to frost (Clean) / nature (Corrupt); Pure Spawns to frost,
    // Tainted Spawns to nature. Skip casts that cannot land.
    if (target && (target == fight.boss || IsHydrossSpawn(target)) &&
        target->IsImmuneToSchool(spell, (1 << MAX_EFFECT_INDEX) - 1))
        return false;
    if (target == fight.boss || IsHydrossSpawn(target)) return HydrossAllowsAttack(ai, target);
    // Area damage with no unit target near the boss during a transition adds
    // threat to a boss with an empty threat table. The other-resistance tank never does it.
    // Was `&& !PlayerbotAI::IsTank(bot)`: the old tank's Consecration after the change took him back.
    if (!target && nearBoss && (offForm || (HydrossTransition(ai) && !onForm)))
        return false;
    return true;
}

bool Serpentshrine::HydrossLastingDamageAllowed(PlayerbotAI* ai, uint32 durationMs)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active) return true;
    if (sServerFacade.GetDistance2d(ai->GetBot(), fight.boss) > 45.0f) return true;
    return HP::LastingDamageAllowed(fight.dragOverdue ? HP::Step::Hold : fight.step, IsOnFormTank(ai, fight),
        fight.msSinceFlip, durationMs);
}


HP::Anchor Serpentshrine::HydrossTankGoal(PlayerbotAI* ai)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active) return HP::Anchor::None;
    Player* bot = ai->GetBot();
    bool const frost = IsFrostTank(ai, fight), nature = IsNatureTank(ai, fight);
    if (!frost && !nature) return HP::Anchor::None;
    // A tank that inherited the boss because the other one died acts as on-form tank.
    bool const onForm = IsOnFormTank(ai, fight);
    // Pull: the other tank does not walk to its anchor (the raid side) yet.
    if (fight.opening && !onForm) return HP::Anchor::StandStill;
    // 2026-12-02: the add tank with adds up is placed by the add duty (HydrossPickup), not its anchor.
    if (!onForm && fight.addDuty && IsOffFormTank(ai, fight) && !fight.adds.empty()) return HP::Anchor::None;
    bool const f = onForm ? fight.form == HP::Form::Clean || frost : frost;
    bool const n = onForm ? fight.form == HP::Form::Corrupt || nature : nature;
    return HP::TankGoal(f, n, fight.form, fight.step, fight.boss->GetVictim() == bot);
}

bool Serpentshrine::GetHydrossTankSpot(PlayerbotAI* ai, float& x, float& y, float& z)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active) return false;
    HP::Anchor const goal = HydrossTankGoal(ai);
    if (goal == HP::Anchor::None || goal == HP::Anchor::StandStill || goal == HP::Anchor::Boss) return false;
    HP::AnchorPoint(goal, fight.bearing, x, y);
    if (goal == HP::Anchor::CorruptDrag)
    {
        Player* bot = ai->GetBot();
        float const r = HP::CorruptDragRadius(HP::DistanceFromField(bot->GetPositionX(), bot->GetPositionY()),
            HP::DistanceFromField(fight.boss->GetPositionX(), fight.boss->GetPositionY()));
        x = HP::FIELD_X + std::cos(fight.bearing) * r;
        y = HP::FIELD_Y + std::sin(fight.bearing) * r;
    }
    if (!FloorAt(fight.boss, x, y, z)) z = HP::FIELD_Z;
    return true;
}

bool Serpentshrine::HydrossTankNeedsMove(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE)) return false;
    float x, y, z;
    if (!GetHydrossTankSpot(ai, x, y, z)) return false;
    return HP::TankNeedsMove(HydrossTankGoal(ai), std::hypot(bot->GetPositionX() - x, bot->GetPositionY() - y));
}

PickupStep Serpentshrine::HydrossPickup(PlayerbotAI* ai, std::string& spell, Unit*& target)
{
    spell.clear();
    target = nullptr;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || !PlayerbotAI::IsTank(bot)) return PickupStep::None;
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    bool const addTank = fight.active && fight.addDuty && IsOffFormTank(ai, fight);
    if (!fight.active || (!IsOnFormTank(ai, fight) && !addTank)) return PickupStep::None;
    Taunt const own = TauntOf(bot);
    auto canTaunt = [&](Unit* enemy, Unit* victim) -> Unit*
    {
        if (!own.name || !victim) return nullptr;
        Unit* t = own.onVictim ? victim : enemy;
        // Righteous Defense on a player he hits would taunt him too.
        if (addTank && own.onVictim && fight.boss->GetVictim() == victim) return nullptr;
        bool const reach = own.onVictim ? victim->GetTypeId() == TYPEID_PLAYER && victim != bot &&
            sServerFacade.GetDistance2d(bot, victim) <= TAUNT_ALLY_RANGE :
            bot->GetDistance(enemy, true, DIST_CALC_COMBAT_REACH) <= TAUNT_MELEE_RANGE;
        return reach && ai->CanCastSpell(own.name, t, 0, nullptr, false, false, false) ? t : nullptr;
    };
    // 2026-12-02 (19:49 pull): the tank not holding him collects the adds and brings
    // them next to him; it stood idle at its anchor while spawns killed the healers.
    if (addTank)
    {
        Unit* looseVictim = nullptr;
        Unit* add = AddTankTarget(bot, fight, &looseVictim);
        if (!add) return PickupStep::None;
        if (looseVictim)
        {
            if (Unit* t = canTaunt(add, looseVictim))
            {
                spell = own.name;
                target = t;
                return PickupStep::Taunt;
            }
            if (!bot->CanReachWithMeleeAttack(add))
            {
                target = add;
                return PickupStep::Close;
            }
            return PickupStep::None;
        }
        return sServerFacade.GetDistance2d(bot, fight.boss) > HP::ADD_HOLD_TRIGGER ? PickupStep::AddHold : PickupStep::None;
    }
    Unit* victim = fight.boss->GetVictim();
    if (victim != bot)
    {
        if (Unit* t = canTaunt(fight.boss, victim))
        {
            spell = own.name;
            target = t;
            return PickupStep::Taunt;
        }
        // 2026-12-02 (21:27:27): Taunt resisted or on cooldown: Challenging Shout within 10 yd.
        // Previous: the same test with CanCastSpell(...) without a result and no trace.
        float const reach = bot->GetDistance(fight.boss, true, DIST_CALC_COMBAT_REACH);
        bool const tauntReady = bot->IsSpellReady(own.id);
        bool const shoutReady = bot->HasSpell(1161) && bot->IsSpellReady(1161);
        if (HP::ChallengingShoutPickup(bot->getClass() == CLASS_WARRIOR, tauntReady, shoutReady, reach))
        {
            SpellCastResult result = SPELL_CAST_OK;
            if (ai->CanCastSpell("challenging shout", fight.boss, 0, nullptr, false, false, false, &result))
            {
                spell = "challenging shout";
                target = fight.boss;
                return PickupStep::Taunt;
            }
            // 2026-12-02 (21:51:58 resisted Taunt): no shout followed and nothing said why.
            GroupBotTrace::LogReason(ai, "hydross_pickup", "shout_blocked", fight.boss,
                "cast_result=" + std::to_string(int(result)) + ";rage=" + std::to_string(bot->GetPower(POWER_RAGE) / 10) +
                ";gcd=" + std::to_string([&]() { SpellEntry const* shout = sSpellTemplate.LookupEntry<SpellEntry>(1161);
                    return shout && bot->HasGCD(shout) ? 1 : 0; }()));
        }
        else if (bot->getClass() == CLASS_WARRIOR && !tauntReady && reach <= HP::CHALLENGING_SHOUT_RANGE)
            GroupBotTrace::LogReason(ai, "hydross_pickup", "shout_not_ready", fight.boss,
                std::string("known=") + (bot->HasSpell(1161) ? "1" : "0"));
        if (bot->CanReachWithMeleeAttack(fight.boss)) return PickupStep::None;
        target = fight.boss;
        return PickupStep::Close;
    }
    // Boss held: take a loose spawn off a healer or DPS when the taunt reaches it.
    for (Unit* spawn : fight.spawns)
    {
        Unit* spawnVictim = spawn->GetVictim();
        if (!spawnVictim || spawnVictim == bot || spawnVictim->GetTypeId() != TYPEID_PLAYER ||
            PlayerbotAI::IsTank(static_cast<Player*>(spawnVictim))) continue;
        if (Unit* t = canTaunt(spawn, spawnVictim))
        {
            spell = own.name;
            target = t;
            return PickupStep::Taunt;
        }
    }
    return PickupStep::None;
}

bool Serpentshrine::HydrossAddHoldSpot(PlayerbotAI* ai, float& x, float& y, float& z)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active) return false;
    Player* bot = ai->GetBot();
    // ADD_HOLD_DIST from him on the add tank's own side.
    float const angle = fight.boss->GetAngle(bot);
    x = fight.boss->GetPositionX() + std::cos(angle) * HP::ADD_HOLD_DIST;
    y = fight.boss->GetPositionY() + std::sin(angle) * HP::ADD_HOLD_DIST;
    z = fight.boss->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);
    return std::isfinite(z) && std::fabs(z - fight.boss->GetPositionZ()) <= 3.0f;
}

bool Serpentshrine::HydrossPetAllowed(PlayerbotAI* ai, Unit* target)
{
    if (!ai || !target || target->GetEntry() != HP::NPC_HYDROSS || ai->GetBot()->GetMapId() != MAP_SERPENTSHRINE) return true;
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active) return true;
    // Settled Hold only, under the owner's threat rule (4k tank threat, pet and owner
    // under 80%); never in the opening, Stage, Drag or Pickup (threat after the wipe).
    if (fight.opening || fight.step != HP::Step::Hold) return false;
    return HydrossAllowsAttack(ai, fight.boss);
}

namespace
{
    // 2026-12-02 (19:49 pull): a non-tank an add is hitting runs to the add tank (the tank
    // not holding him, else the one that does), so the adds end up stacked next to him.
    Player* AddRunTarget(Player* bot, HydrossEncounter const& fight)
    {
        if (PlayerbotAI::IsTank(bot) || !fight.addTank || fight.addTank == bot || !fight.addTank->IsAlive()) return nullptr;
        bool hit = false;
        for (Unit* add : fight.adds)
            if (add->GetVictim() == bot) { hit = true; break; }
        if (!hit) return nullptr;
        return sServerFacade.GetDistance2d(bot, fight.addTank) > HP::ADD_RUN_TRIGGER ? fight.addTank : nullptr;
    }

    // 2026-12-02 (21:49 pull, 21:52:02): a non-tank he is hitting brings him to the tank of
    // his form instead of walking to a spread spot (Oberek walked him over the line).
    Player* BossRunTarget(Player* bot, HydrossEncounter const& fight)
    {
        Player* tank = fight.onFormTank;
        if (!fight.boss || fight.opening || fight.step == HP::Step::Drag || !tank || tank == bot) return nullptr;
        return HP::BossRunToTank(fight.boss->GetVictim() == bot, PlayerbotAI::IsTank(bot), tank->IsAlive(),
            sServerFacade.GetDistance2d(bot, tank)) ? tank : nullptr;
    }

    // 2026-12-02 (second review): the tanks a healer must reach while he changes.
    // Stage/Drag: the incoming (off-form) tank and the one he hits; Pickup and
    // Corrupt hold: the tank of the current form for both. `pickup`: range only.
    bool HealerFollowTanks(HydrossEncounter const& fight, Player*& incoming, Player*& holder, bool& pickup)
    {
        incoming = holder = nullptr;
        pickup = false;
        if (HP::HealerFollowsChange(fight.step, fight.opening))
        {
            if (fight.step == HP::Step::Pickup)
            {
                incoming = holder = fight.onFormTank;
                pickup = true;
            }
            else
            {
                incoming = fight.offFormTank;
                Unit* victim = fight.boss->GetVictim();
                holder = victim && victim->GetTypeId() == TYPEID_PLAYER ? static_cast<Player*>(victim) : fight.onFormTank;
            }
        }
        else if (fight.form == HP::Form::Corrupt && !fight.opening)
        {
            incoming = holder = fight.onFormTank;
            pickup = true;
        }
        if (incoming && !incoming->IsAlive()) incoming = nullptr;
        if (holder && !holder->IsAlive()) holder = incoming;
        if (!holder) holder = incoming;
        return incoming != nullptr;
    }

    // 2026-12-02 (21:00:52 / 21:04:36 changes): the side of the line a following healer
    // belongs on, and whether it still has to walk there.
    bool HealerWrongSide(Player* bot, HydrossEncounter const& fight, HP::Form& side)
    {
        side = HP::HealerSideForm(fight.form, fight.step);
        return HP::HealerSideNeedsMove(side, fight.step, HP::DistanceFromField(bot->GetPositionX(), bot->GetPositionY()));
    }

    bool HealerWalking(PlayerbotAI* ai, HydrossEncounter const& fight)
    {
        Player* bot = ai->GetBot();
        if (!fight.active || fight.opening || !HP::Changing(fight.step) || !PlayerbotAI::IsHeal(bot) || PlayerbotAI::IsTank(bot)) return false;
        if (!bot->IsAlive() || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || bot->HasAura(HP::SPELL_WATER_TOMB)) return false;
        // No spot to walk to (backing off for 3 s): heal normally, never stand still.
        HydrossState const state = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state")->Get();
        if (state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0) return false;
        Player* incoming = nullptr;
        Player* holder = nullptr;
        bool pickup = false;
        if (!HealerFollowTanks(fight, incoming, holder, pickup)) return false;
        HP::Form side;
        return HealerWrongSide(bot, fight, side);
    }
}

bool Serpentshrine::HydrossHealerWalking(PlayerbotAI* ai)
{
    return ai && HealerWalking(ai, GetHydrossEncounter(ai));
}

bool Serpentshrine::HydrossNeedsPosition(PlayerbotAI* ai)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    // Before 2026-12-02 (second review): `|| fight.form != HP::Form::Clean` (Corrupt: nobody positioned).
    if (!fight.active || fight.opening) return false;
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || bot->HasAura(HP::SPELL_WATER_TOMB)) return false;
    if (PlayerbotAI::IsTank(bot) || IsFrostTank(ai, fight) || IsNatureTank(ai, fight)) return false;
    if (BossRunTarget(bot, fight)) return true;
    if (AddRunTarget(bot, fight)) return true;
    HydrossState const state = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state")->Get();
    if (state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0) return false;
    bool const healer = PlayerbotAI::IsHeal(bot);
    Player* incoming = nullptr;
    Player* holder = nullptr;
    bool pickup = false;
    if (healer && HealerFollowTanks(fight, incoming, holder, pickup))
    {
        HP::Form side;
        return HP::HealerSwapNeedsMove(sServerFacade.GetDistance2d(bot, incoming), sServerFacade.GetDistance2d(bot, holder),
            sServerFacade.GetDistance2d(bot, fight.boss), pickup) || HealerWrongSide(bot, fight, side) ||
            !bot->IsWithinLOSInMap(incoming) || !bot->IsWithinLOSInMap(holder);
    }
    bool const settled = fight.onFormTank && fight.boss->GetVictim() == fight.onFormTank &&
        fight.step != HP::Step::Drag && fight.step != HP::Step::Pickup;
    bool const support = HydrossSupport(ai, bot);
    float const toBoss = sServerFacade.GetDistance2d(bot, fight.boss);
    // DPS close in once he is held, in both forms (2026-12-02: the raid stood 47 yd out).
    if (!healer && HP::DpsApproachNeeded(settled, !support, toBoss, bot->CanReachWithMeleeAttack(fight.boss),
        support && bot->IsWithinLOSInMap(fight.boss)))
        return true;
    // Water Tomb spacing is Clean only.
    if (fight.form != HP::Form::Clean) return false;
    float const nearest = Clearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), support);
    if (support)
    {
        if (HP::SupportNeedsMove(toBoss, nearest, settled)) return true;
        if (!settled) return false;
        if (!healer) return !bot->IsWithinLOSInMap(fight.boss);
        return fight.onFormTank && (sServerFacade.GetDistance2d(bot, fight.onFormTank) > HP::HEAL_RANGE ||
            !bot->IsWithinLOSInMap(fight.onFormTank));
    }
    return bot->CanReachWithMeleeAttack(fight.boss) && HP::MeleeNeedsMove(nearest);
}

bool Serpentshrine::GetHydrossPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    if (!HydrossNeedsPosition(ai)) return false;
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    Player* bot = ai->GetBot();
    Unit* boss = fight.boss;
    Player* tank = fight.onFormTank;
    bool const support = HydrossSupport(ai, bot);
    bool const healer = PlayerbotAI::IsHeal(bot);
    bool const settled = tank && boss->GetVictim() == tank;
    float const bx = boss->GetPositionX(), by = boss->GetPositionY(), bz = boss->GetPositionZ();
    if (Player* runTank = BossRunTarget(bot, fight))
    {
        // Into the tank's melee spot on this bot's side: he follows and the tank picks him up.
        float const angle = runTank->GetAngle(bot);
        x = runTank->GetPositionX() + std::cos(angle) * 2.0f;
        y = runTank->GetPositionY() + std::sin(angle) * 2.0f;
        z = runTank->GetPositionZ();
        bot->UpdateAllowedPositionZ(x, y, z);
        if (!std::isfinite(z) || std::fabs(z - runTank->GetPositionZ()) > 3.0f)
        {
            x = runTank->GetPositionX(); y = runTank->GetPositionY(); z = runTank->GetPositionZ();
        }
        GroupBotTrace::LogReason(ai, "hydross", "boss_run_to_tank", runTank,
            "distance=" + std::to_string(int(sServerFacade.GetDistance2d(bot, runTank))) +
            ";field_dist=" + std::to_string(int(HP::DistanceFromField(bot->GetPositionX(), bot->GetPositionY()))));
        return true;
    }
    if (Player* addTank = AddRunTarget(bot, fight))
    {
        // 3 yd short of the add tank, on this bot's side.
        float const angle = addTank->GetAngle(bot);
        x = addTank->GetPositionX() + std::cos(angle) * 3.0f;
        y = addTank->GetPositionY() + std::sin(angle) * 3.0f;
        z = addTank->GetPositionZ();
        bot->UpdateAllowedPositionZ(x, y, z);
        if (!std::isfinite(z) || std::fabs(z - addTank->GetPositionZ()) > 3.0f)
        {
            x = addTank->GetPositionX(); y = addTank->GetPositionY(); z = addTank->GetPositionZ();
        }
        GroupBotTrace::LogReason(ai, "hydross", "run_add_to_tank", addTank,
            "distance=" + std::to_string(int(sServerFacade.GetDistance2d(bot, addTank))));
        return true;
    }
    float const before = Clearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), support);
    float const botField = HP::DistanceFromField(bot->GetPositionX(), bot->GetPositionY());
    struct Spot { float x, y, score; };
    std::vector<Spot> spots;
    // 2026-12-02 (second review): healers follow the change to the incoming tank's side.
    Player* incoming = nullptr;
    Player* holder = nullptr;
    bool pickup = false;
    if (healer && HealerFollowTanks(fight, incoming, holder, pickup))
    {
        // 2026-12-02 (21:00 / 21:04 changes): spots on the healer's side of the line come first.
        // Where none is in range of both tanks yet (start of a drag to Corrupt: the holder is
        // still near the centre), the spot closest to that side wins and the next pick moves on.
        HP::Form const side = HP::HealerSideForm(fight.form, fight.step);
        float const ix = incoming->GetPositionX(), iy = incoming->GetPositionY();
        for (float radius : { 8.0f, 12.0f, 16.0f, 20.0f, 24.0f })
            for (int step = 0; step < 16; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / 16.0f);
                float const px = ix + radius * std::cos(angle), py = iy + radius * std::sin(angle);
                float const toBoss = std::hypot(px - bx, py - by);
                float const toIncoming = radius;
                float const toHolder = std::hypot(px - holder->GetPositionX(), py - holder->GetPositionY());
                if (!HP::HealerSwapSpotValid(toIncoming, toHolder, toBoss, pickup)) continue;
                float const shortfall = HP::HealerSideShortfall(side, fight.step, HP::DistanceFromField(px, py));
                float const clearance = Clearance(ai, px, py, bz, true);
                float const travel = std::hypot(px - bot->GetPositionX(), py - bot->GetPositionY());
                spots.push_back({ px, py, std::min(clearance, 12.0f) * 5.0f - travel * 0.5f -
                    (shortfall > 0.0f ? 100.0f + shortfall * 10.0f : 0.0f) });
            }
        std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
        uint32 checked = 0;
        for (Spot const& spot : spots)
        {
            if (++checked > 16) break;
            float pz = incoming->GetPositionZ();
            bot->UpdateAllowedPositionZ(spot.x, spot.y, pz);
            if (!std::isfinite(pz) || std::fabs(pz - incoming->GetPositionZ()) > 3.0f) continue;
            if (!incoming->IsWithinLOS(spot.x, spot.y, pz + 1.0f, true)) continue;
            if (holder != incoming && !holder->IsWithinLOS(spot.x, spot.y, pz + 1.0f, true)) continue;
            x = spot.x; y = spot.y; z = pz;
            GroupBotTrace::LogReason(ai, "hydross", "healer_follow_change", incoming,
                std::string("step=") + HP::StepName(fight.step) + ";holder=" + holder->GetName() +
                ";side=" + (side == HP::Form::Clean ? "clean" : "corrupt") +
                ";field_dist=" + std::to_string(int(HP::DistanceFromField(bot->GetPositionX(), bot->GetPositionY()))) +
                ";spot_field_dist=" + std::to_string(int(HP::DistanceFromField(spot.x, spot.y))) +
                ";short=" + std::to_string(int(HP::HealerSideShortfall(side, fight.step, HP::DistanceFromField(spot.x, spot.y)))));
            return true;
        }
        return false;
    }
    if (support)
    {
        float const cx = settled ? bx : bot->GetPositionX(), cy = settled ? by : bot->GetPositionY();
        std::vector<float> const radii = settled ? std::vector<float>{ 15.0f, 19.0f, 23.0f, 26.0f } : std::vector<float>{ 5.0f, 8.0f, 11.0f };
        for (float radius : radii)
            for (int step = 0; step < 24; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / 24.0f);
                float const px = cx + radius * std::cos(angle), py = cy + radius * std::sin(angle);
                float const bossDistance = std::hypot(px - bx, py - by);
                if (settled && !HP::SupportSpotValid(bossDistance, HP::SUPPORT_SPACING)) continue;
                // 2026-12-02 (21:52:02): never toward the line from his side (Oberek 23 -> 35 yd).
                if (!HP::SupportSpotSideOk(fight.form, botField, HP::DistanceFromField(px, py))) continue;
                if (healer && tank && std::hypot(px - tank->GetPositionX(), py - tank->GetPositionY()) > HP::HEAL_RANGE - 4.0f) continue;
                float const clearance = Clearance(ai, px, py, bz, true);
                if (clearance < HP::SUPPORT_SPACING) continue;
                float const travel = std::hypot(px - bot->GetPositionX(), py - bot->GetPositionY());
                spots.push_back({ px, py, HP::SupportScore(clearance, bossDistance, travel, healer) });
            }
    }
    else
    {
        float const radius = HP::MeleeRadius(bot->GetCombinedCombatReach(boss, true));
        for (int step = 0; step < 24; ++step)
        {
            float const angle = boss->GetOrientation() + step * (2.0f * M_PI_F / 24.0f);
            float const px = bx + radius * std::cos(angle), py = by + radius * std::sin(angle);
            if (!HP::SupportSpotSideOk(fight.form, botField, HP::DistanceFromField(px, py))) continue;
            float const clearance = Clearance(ai, px, py, bz, false);
            // Walking in from range (2026-12-02): any melee spot beats none.
            if (bot->CanReachWithMeleeAttack(boss) && !HP::MeleeSpotWorthIt(before, clearance)) continue;
            float const travel = std::hypot(px - bot->GetPositionX(), py - bot->GetPositionY());
            // Behind him is preferred (no frontal, but it keeps melee off the tank).
            float const rear = (px - bx) * std::cos(boss->GetOrientation()) + (py - by) * std::sin(boss->GetOrientation()) < 0.0f ? 5.0f : 0.0f;
            spots.push_back({ px, py, std::min(clearance, 10.0f) * 10.0f + rear - travel * 0.5f });
        }
    }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    uint32 validated = 0;
    for (Spot const& spot : spots)
    {
        if (++validated > 16) break;
        float pz = bz;
        bot->UpdateAllowedPositionZ(spot.x, spot.y, pz);
        if (!std::isfinite(pz) || std::fabs(pz - bz) > 3.0f) continue;
        if (!boss->IsWithinLOS(spot.x, spot.y, pz + 1.0f, true)) continue;
        if (healer && tank && !tank->IsWithinLOS(spot.x, spot.y, pz + 1.0f, true)) continue;
        x = spot.x; y = spot.y; z = pz;
        return true;
    }
    return false;
}

void Serpentshrine::UpdateHydrossRole(PlayerbotAI* ai, bool fightOver)
{
    Player* bot = ai->GetBot();
    auto value = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state");
    bool wanted = false;
    if (!fightOver)
    {
        HydrossEncounter const fight = GetHydrossEncounter(ai);
        if (!fight.active) return;
        wanted = !IsFrostTank(ai, fight) && !IsNatureTank(ai, fight);
    }
    HydrossState state = value->Get();

    char const* dps = nullptr;
    char const* tank = nullptr;
    switch (bot->getClass())
    {
        case CLASS_DRUID:   dps = "dps feral"; tank = "tank feral"; break;
        case CLASS_WARRIOR: dps = "fury"; tank = "protection"; break;
        case CLASS_PALADIN: dps = "retribution"; tank = "protection"; break;
        default: return;
    }
    // 2026-12-02 (second review): talents decide, not the in-memory flag alone.
    // Before: if (wanted == state.dpsRole || (wanted && !PlayerbotAI::IsTank(bot))) return;
    uint8 const tab = AiFactory::GetPlayerSpecTab(bot);
    bool const tankTalents = (bot->getClass() == CLASS_WARRIOR && tab == 2) || (bot->getClass() == CLASS_PALADIN && tab == 1) ||
        (bot->getClass() == CLASS_DRUID && tab == 1);
    bool const swapped = HP::RoleNeedsRestore(state.dpsRole, tankTalents && bot->getClass() != CLASS_DRUID,
        ai->HasStrategy(dps, BotState::BOT_STATE_COMBAT), ai->HasStrategy(tank, BotState::BOT_STATE_COMBAT));
    if (wanted && (!HP::SpareTankSwaps(bot->getClass() == CLASS_DRUID, tankTalents) || !PlayerbotAI::IsTank(bot))) wanted = false;
    if (wanted == swapped)
    {
        if (state.dpsRole != swapped) { state.dpsRole = swapped; value->Set(state); }
        return;
    }
    std::string const change = wanted ? std::string("+") + dps + ",+dps assist,-tank assist,+behind" :
        std::string("+") + tank + ",+tank assist,-dps assist,-behind";
    state.dpsRole = wanted;
    value->Set(state);
    ai->ChangeStrategy(change, BotState::BOT_STATE_COMBAT);
    ai->ChangeStrategy(change, BotState::BOT_STATE_NON_COMBAT);
    ai->ChangeStrategy(std::string("+") + (wanted ? dps : tank), BotState::BOT_STATE_REACTION);
    GroupBotTrace::LogReason(ai, "hydross", wanted ? "spare_tank_dps_role" : "spare_tank_role_restored");
}

void Serpentshrine::HydrossDropProcHeals(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active || !bot->IsAlive() || (bot != fight.frostTank && bot != fight.natureTank)) return;
    // 2026-12-02 (17:30:11): an Earth Shield proc on the frost tank (69 heal threat for
    // the shaman) beat the warrior's first 4 threat; Hydross walked out to the shaman and
    // changed form 2 s into the pull. Earth Shield 974/32593/32594, Prayer of Mending 41635.
    for (uint32 aura : { 974u, 32593u, 32594u, 41635u })
    {
        if (!bot->HasAura(aura)) continue;
        bot->RemoveAurasDueToSpell(aura);
        GroupBotTrace::LogReason(ai, "hydross", "tank_drops_proc_heal", fight.boss, "spell=" + std::to_string(aura));
    }
}

void Serpentshrine::LogHydrossTankThreat(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active || fight.boss->GetVictim() != bot) return;
    auto value = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state");
    HydrossState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (state.lastThreatLog && WorldTimer::getMSTimeDiff(state.lastThreatLog, now) < 10000) return;
    state.lastThreatLog = now;
    value->Set(state);
    // Sunder Armor (family flag 0x4000) from any warrior.
    uint32 sunder = 0;
    for (Aura* aura : fight.boss->GetAurasByType(SPELL_AURA_MOD_RESISTANCE))
        if (aura->GetSpellProto()->IsFitToFamily(SPELLFAMILY_WARRIOR, uint64(0x4000)))
            sunder = std::max<uint32>(sunder, aura->GetStackAmount());
    ThreatManager& threat = sServerFacade.GetThreatManager(fight.boss);
    float const own = threat.getThreat(bot);
    float second = 0.0f;
    std::string secondName = "none";
    for (HostileReference* ref : threat.getThreatList())
    {
        Unit* unit = ref->getTarget();
        if (!unit || unit == bot || ref->getThreat() <= second) continue;
        second = ref->getThreat();
        secondName = unit->GetName();
    }
    std::string detail = "form=" + std::string(fight.form == HP::Form::Clean ? "clean" : "corrupt") +
        ";ms_in_form=" + std::to_string(fight.msSinceFlip) + ";threat=" + std::to_string(int(own)) +
        ";second=" + secondName + ":" + std::to_string(int(second)) + ";sunder=" + std::to_string(sunder);
    if (bot->getClass() == CLASS_PALADIN)
        detail += ";righteous_fury=" + std::string(ai->HasAura("righteous fury", bot) ? "1" : "0") +
            ";holy_shield=" + std::string(ai->HasAura("holy shield", bot) ? "1" : "0");
    detail += ";spec=" + std::string(ai->HasStrategy("protection", BotState::BOT_STATE_COMBAT) ? "protection" :
        ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT) ? "tank feral" : "other");
    GroupBotTrace::LogReason(ai, "hydross", "tank_threat", fight.boss, detail);
}

bool Serpentshrine::HydrossRequestPull(PlayerbotAI* ai, Player* requester)
{
    Player* bot = ai->GetBot();
    if (!requester || bot->GetMapId() != MAP_SERPENTSHRINE || !bot->GetGroup() ||
        requester->GetGroup() != bot->GetGroup()) return false;
    Unit* boss = ai->GetUnit(requester->GetSelectionGuid());
    if (!boss || boss->GetEntry() != HP::NPC_HYDROSS || !boss->IsAlive() || boss->IsInCombat()) return false;
    // 2026-12-02: auto "nc +hydross gear frost|nature" on the two highest-health plate
    // bots with a tank spec active (frost = highest). Whichever bot handles the pull
    // first gears both; later bots see the resistance and skip, and Elect then picks
    // them by resistance score.
    {
        std::vector<Player*> plate;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->getSource();
            if (m && m->IsInWorld() && m->IsAlive() && m->GetMapId() == bot->GetMapId() && m->GetPlayerbotAI() &&
                (m->getClass() == CLASS_WARRIOR || m->getClass() == CLASS_PALADIN) && PlayerbotAI::IsTank(m) && !m->IsInCombat())
                plate.push_back(m);
        }
        std::sort(plate.begin(), plate.end(), [](Player* a, Player* b)
            { return a->GetMaxHealth() != b->GetMaxHealth() ? a->GetMaxHealth() > b->GetMaxHealth() : a->GetObjectGuid() < b->GetObjectGuid(); });
        for (size_t i = 0; i < plate.size() && i < 2; ++i)
        {
            Player* t = plate[i];
            SpellSchools const school = i == 0 ? SPELL_SCHOOL_FROST : SPELL_SCHOOL_NATURE;
            SpellSchools const other = i == 0 ? SPELL_SCHOOL_NATURE : SPELL_SCHOOL_FROST;
            if (t->GetResistance(school) >= MIN_KIT_RESISTANCE && t->GetResistance(school) > t->GetResistance(other))
                continue;
            std::string const order = i == 0 ? "+hydross gear frost" : "+hydross gear nature";
            ChangeNonCombatStrategyAction::ApplyHydrossGear(t->GetPlayerbotAI(), requester, order);
            GroupBotTrace::LogReason(t->GetPlayerbotAI(), "hydross", "auto_gear", boss,
                "kit=" + std::string(i == 0 ? "frost" : "nature") + ";max_hp=" + std::to_string(t->GetMaxHealth()) +
                ";res=" + std::to_string(t->GetResistance(school)));
        }
    }
    Election election;
    Elect(bot, election);
    if (!election.frost) return false;
    // 2026-12-02 (17:30 pull): both elected tanks drop Earth Shield / Prayer of Mending
    // before the pull; a proc in the first second out-threatened a rage-less warrior.
    if (bot->GetObjectGuid() == election.frost || bot->GetObjectGuid() == election.nature)
        for (uint32 aura : { 974u, 32593u, 32594u, 41635u })
            if (bot->HasAura(aura))
            {
                bot->RemoveAurasDueToSpell(aura);
                GroupBotTrace::LogReason(ai, "hydross", "tank_drops_proc_heal", boss, "spell=" + std::to_string(aura) + ";at=pull");
            }
    // Everyone else stays put: a second puller drags him off the field.
    if (election.frost != bot->GetObjectGuid())
    {
        auto holdValue = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state");
        HydrossState hold = holdValue->Get();
        hold.boss = boss->GetObjectGuid();
        hold.pullHoldUntil = WorldTimer::getMSTime() + 15000;
        holdValue->Set(hold);
        ai->StopMoving();
        return true;
    }
    // Melee pull: a ranged pull walks him out of the field and flips him at once.
    // The run in is a lasting order: "attack my target" from beyond SightDistance (60 yd)
    // dropped the boss as an invalid target on the next tick and nobody moved.
    auto value = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state");
    HydrossState state = value->Get();
    state.boss = boss->GetObjectGuid();
    state.pullUntil = WorldTimer::getMSTime() + 30000;
    state.lastPullMove = 0;
    value->Set(state);
    Player* nature = election.nature ? sObjectMgr.GetPlayer(election.nature) : nullptr;
    int32 const frostRes = bot->GetResistance(SPELL_SCHOOL_FROST);
    int32 const natureRes = nature ? nature->GetResistance(SPELL_SCHOOL_NATURE) : 0;
    std::string say = "Pulling Hydross. Frost tank " + std::string(bot->GetName()) + " (frost " + std::to_string(frostRes) +
        "), nature tank " + (nature && nature != bot ? std::string(nature->GetName()) : std::string("none")) +
        " (nature " + std::to_string(natureRes) + ").";
    if (frostRes < MIN_KIT_RESISTANCE || natureRes < MIN_KIT_RESISTANCE)
        say += " Resistance is low: check nc +hydross gear frost / nature on the right tank.";
    GroupBotTrace::LogReason(ai, "hydross", "frost_tank_pulls", boss,
        "frost_res=" + std::to_string(frostRes) + ";nature=" + (nature ? nature->GetName() : "none") + ";nature_res=" + std::to_string(natureRes));
    ai->TellPlayerNoFacing(requester, say);
    return true;
}

Unit* Serpentshrine::HydrossPullTarget(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || bot->GetMapId() != MAP_SERPENTSHRINE) return nullptr;
    HydrossState const state = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state")->Get();
    if (!state.pullUntil || int32(state.pullUntil - WorldTimer::getMSTime()) <= 0) return nullptr;
    Unit* boss = Resolve(ai, state.boss);
    return boss && boss->IsAlive() && !boss->IsInCombat() ? boss : nullptr;
}

bool Serpentshrine::HydrossPullHolding(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || bot->GetMapId() != MAP_SERPENTSHRINE) return false;
    HydrossState const state = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state")->Get();
    if (!state.pullHoldUntil || int32(state.pullHoldUntil - WorldTimer::getMSTime()) <= 0) return false;
    Unit* boss = Resolve(ai, state.boss);
    return boss && boss->IsAlive() && !boss->IsInCombat();
}

void Serpentshrine::HydrossCancelPull(PlayerbotAI* ai)
{
    auto value = ai->GetAiObjectContext()->GetValue<HydrossState>("hydross state");
    HydrossState state = value->Get();
    if (!state.pullUntil && !state.pullHoldUntil) return;
    state.pullUntil = 0;
    state.pullHoldUntil = 0;
    value->Set(state);
}

Player* Serpentshrine::HydrossMisdirectionTank(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE) return nullptr;
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    return fight.active ? fight.onFormTank : nullptr;
}

bool Serpentshrine::HydrossMisdirectionHeld(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE) return false;
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    return fight.active && !HP::MisdirectWindow(fight.opening, fight.flipSeen, fight.msSinceFlip);
}

// ---------------------------------------------------------------------------
// The Lurker Below (21217), summoned at the Strange Pool when fished up.
// Verified 2026-11-14 against boss_the_lurker_below.cpp: immobile, Spout 37431
// at 42 s then every 45 s (16 s, turning aura 37429 +5 deg / 37430 -5 deg per
// 200 ms, damage 37433 in a 10 degree cone that skips players swimming in deep
// water, Spell.cpp), Whirl every 18 s, Geyser every 50-60 s, Water Bolt when no
// victim is in melee range, Submerge at 90 s then every 2 min for 60 s with
// 3 Guardians (platform) and 6 Ambushers (small platforms).
// ---------------------------------------------------------------------------
namespace
{
    namespace LP = ai::LurkerPolicy;
    constexpr float LURKER_SCAN_RANGE = 150.0f, LURKER_ENCOUNTER_RANGE = 150.0f, LURKER_ADD_RANGE = 90.0f;

    LurkerState GetLurkerState(PlayerbotAI* ai) { return ai->GetAiObjectContext()->GetValue<LurkerState>("lurker state")->Get(); }
    void SetLurkerState(PlayerbotAI* ai, LurkerState const& s) { ai->GetAiObjectContext()->GetValue<LurkerState>("lurker state")->Set(s); }

    bool InHighLiquid(Player* bot) { return bot->IsInHighLiquid(); }

    float LurkerClearance(PlayerbotAI* ai, float x, float y, float z)
    {
        Player* bot = ai->GetBot();
        float clearance = 40.0f;
        Group* group = bot->GetGroup();
        if (!group) return clearance;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member == bot || !Living(bot, member)) continue;
            float distance = Distance3d(member, x, y, z);
            if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
            {
                LurkerState const s = memberAi->GetAiObjectContext()->GetValue<LurkerState>("lurker state")->Get();
                uint32 const now = WorldTimer::getMSTime();
                if (s.moveReserved && sServerFacade.isMoving(member) && WorldTimer::getMSTimeDiff(s.lastMove, now) < 8000)
                    distance = std::hypot(x - s.moveX, y - s.moveY);
                // Fifth pass: add-move destinations count too (14:16:33 nine ranged picked the
                // same Ambusher spot (33.1, -445.3) and one Arcing Smash caught seven).
                if (s.lastAddMove && WorldTimer::getMSTimeDiff(s.lastAddMove, now) < 8000)
                    distance = std::min(distance, std::hypot(x - s.addX, y - s.addY));
            }
            clearance = std::min(clearance, distance);
        }
        return clearance;
    }

    // Deep water (swimmable, Spout-safe) near the bot. The boss tank only takes
    // spots inside melee reach (Water Bolt), melee prefer them.
    bool FindWater(PlayerbotAI* ai, LurkerEncounter const& fight, float& wx, float& wy, float& wz)
    {
        Player* bot = ai->GetBot();
        Unit* boss = fight.boss;
        TerrainInfo const* terrain = bot->GetTerrain();
        bool const bossTank = fight.bossTank == bot;
        bool const wantsReach = bossTank || !(PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
        float const reach = std::max(1.5f, bot->GetCombinedCombatReach(boss, true) - 0.75f);
        float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
        struct Spot { float x, y, z, score; };
        std::vector<Spot> spots;
        auto consider = [&](float x, float y)
        {
            float ground = INVALID_HEIGHT_VALUE;
            float const level = terrain->GetWaterLevel(x, y, bz + 3.0f, &ground);
            if (level <= INVALID_HEIGHT || ground <= INVALID_HEIGHT || level - ground < LP::DEEP_WATER) return;
            if (std::fabs(level - bz) > 6.0f) return;
            bool const inReach = std::hypot(x - boss->GetPositionX(), y - boss->GetPositionY()) <= reach;
            if (!LP::WaterSpotAllowed(bossTank, inReach)) return;
            float const travel = std::hypot(x - bx, y - by);
            spots.push_back({ x, y, level - 0.8f, LP::WaterScore(travel, inReach, wantsReach) });
        };
        for (float r : { 1.0f, 2.0f, 4.0f, 6.0f, 8.0f, 11.0f, 14.0f, 18.0f })
            for (int k = 0; k < 16; ++k)
            {
                float const a = k * (2.0f * M_PI_F / 16.0f);
                consider(bx + std::cos(a) * r, by + std::sin(a) * r);
            }
        if (wantsReach)
            for (int k = 0; k < 24; ++k)
            {
                float const a = k * (2.0f * M_PI_F / 24.0f);
                consider(boss->GetPositionX() + std::cos(a) * (reach - 0.5f), boss->GetPositionY() + std::sin(a) * (reach - 0.5f));
            }
        if (spots.empty()) return false;
        auto best = std::min_element(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score < b.score; });
        wx = best->x; wy = best->y; wz = best->z;
        return true;
    }

    // Once per Spout (and again if the bot moved away from where it planned).
    void PlanWater(PlayerbotAI* ai, LurkerEncounter const& fight, LurkerState& state)
    {
        Player* bot = ai->GetBot();
        bool const moved = std::hypot(bot->GetPositionX() - state.planX, bot->GetPositionY() - state.planY) > 4.0f;
        if (state.spoutPlanned && (!moved || (state.inDodge && InHighLiquid(bot)))) return;
        state.spoutPlanned = WorldTimer::getMSTime();
        state.planX = bot->GetPositionX();
        state.planY = bot->GetPositionY();
        state.waterFound = FindWater(ai, fight, state.waterX, state.waterY, state.waterZ);
        if (!state.waterFound && !InHighLiquid(bot)) state.inDodge = false;
    }

    bool DangerFor(Player* bot, LurkerEncounter const& fight, LurkerState const& state)
    {
        Unit* boss = fight.boss;
        float const distance = sServerFacade.GetDistance2d(bot, boss);
        if (distance > LP::SPOUT_RANGE + 5.0f) return false;
        float const eta = state.waterFound ? LP::Eta(std::hypot(bot->GetPositionX() - state.waterX, bot->GetPositionY() - state.waterY)) : 2.0f;
        return LP::SpoutDanger(boss->GetOrientation(), boss->GetAngle(bot), fight.spoutDir,
            LP::HalfWidth(distance, bot->GetObjectBoundingRadius()), LP::Lead(eta));
    }

    // ---- Shared Spout forecast per instance (2026-11-28, second pass) ---------
    struct LurkerTimeline
    {
        ObjectGuid boss;
        uint32 combatStart = 0, spoutStart = 0, emerge = 0, whirl = 0;
        bool haveSpout = false, haveEmerge = false, wasSubmerged = false, haveWhirl = false;
    };
    std::mutex lurkerTimelineLock;
    std::unordered_map<uint32, LurkerTimeline> lurkerTimelines;

    // Records what this bot sees (first observer wins) and returns ms until the next
    // Spout cast and the next Whirl (third pass: Whirl seen as his 1 s aura 37660).
    void UpdateForecast(Player* bot, Unit* boss, bool submerged, bool spout, float remaining, uint32 now,
        int32& spoutDue, int32& whirlDue)
    {
        std::lock_guard<std::mutex> guard(lurkerTimelineLock);
        LurkerTimeline& t = lurkerTimelines[bot->GetInstanceId()];
        if (t.boss != boss->GetObjectGuid())
        {
            t = LurkerTimeline();
            t.boss = boss->GetObjectGuid();
            t.combatStart = now;
        }
        if (spout)
        {
            uint32 const start = now - uint32(LP::SpoutStartedAgoMs(remaining));
            if (!t.haveSpout || WorldTimer::getMSTimeDiff(t.spoutStart, now) > 20000) { t.spoutStart = start; t.haveSpout = true; }
        }
        if (!submerged && boss->HasAura(LP::SPELL_WHIRL) && (!t.haveWhirl || WorldTimer::getMSTimeDiff(t.whirl, now) > 5000))
        {
            t.whirl = now;
            t.haveWhirl = true;
        }
        if (submerged) t.wasSubmerged = true;
        else if (t.wasSubmerged) { t.wasSubmerged = false; t.emerge = now; t.haveEmerge = true; }
        spoutDue = whirlDue = LP::SPOUT_NOT_DUE;
        if (submerged || spout) return;
        int32 const sinceCombat = int32(WorldTimer::getMSTimeDiff(t.combatStart, now));
        int32 const sinceSpout = t.haveSpout ? int32(WorldTimer::getMSTimeDiff(t.spoutStart, now)) : -1;
        int32 const sinceEmerge = t.haveEmerge ? int32(WorldTimer::getMSTimeDiff(t.emerge, now)) : -1;
        int32 const spoutLength = int32(LP::SPOUT_DURATION_S * 1000.0f);
        spoutDue = LP::SpoutDueIn(sinceCombat, sinceSpout, sinceEmerge);
        int32 const sinceWhirl = t.haveWhirl ? int32(WorldTimer::getMSTimeDiff(t.whirl, now)) : -1;
        whirlDue = LP::WhirlImpactPending(sinceWhirl) ? LP::WHIRL_IMPACT_MS - sinceWhirl :
            LP::WhirlDueIn(sinceCombat, sinceWhirl,
            sinceSpout >= spoutLength ? sinceSpout - spoutLength : -1, sinceEmerge);
    }

    float BotRunSpeed(Player* bot) { return std::max(3.0f, bot->GetSpeed(MOVE_RUN)); }
    float BotRingAngle(Player* bot) { return LP::RingAngle(bot->GetPositionX(), bot->GetPositionY()); }
    float BotRingRadius(Player* bot) { return LP::RingRadius(bot->GetPositionX(), bot->GetPositionY()); }

    // Platform floor at x, y (the platform level when the lookup is off).
    float PlatformZ(Player* bot, float x, float y)
    {
        float z = LP::PLATFORM_Z + 2.0f;
        bot->UpdateAllowedPositionZ(x, y, z);
        if (!std::isfinite(z) || std::fabs(z - LP::PLATFORM_Z) > 2.5f) z = LP::PLATFORM_Z;
        return z;
    }

    // Feet in the liquid: the core then applies Coilfang Water -> Scalding Water 37284
    // (Player::UpdateTerainEnvironmentFlags: liquid level above the feet). Third pass:
    // the old IsSwimmable test let shallow water (the whole inner lip) count as dry.
    bool WetAt(Player* bot, float x, float y, float z)
    {
        GridMapLiquidData data;
        GridMapLiquidStatus const res = bot->GetTerrain()->getLiquidStatus(x, y, z + 0.05f, MAP_ALL_LIQUIDS, &data, bot->GetCollisionHeight());
        return res != LIQUID_MAP_NO_WATER && data.level > z - LP::DRY_MARGIN;
    }

    // A dry platform spot (not the pool, not the shallow lip, not the outer water).
    bool DryPlatformSpot(Player* bot, float x, float y, float& z)
    {
        z = bot->GetTerrain()->GetHeightStatic(x, y, LP::PLATFORM_Z + 2.0f, true, 6.0f);
        if (!std::isfinite(z) || std::fabs(z - LP::PLATFORM_Z) > 2.0f) return false;
        if (bot->GetTerrain()->IsSwimmable(x, y, z + 0.5f, 1.5f)) return false;
        return !WetAt(bot, x, y, z);
    }

    bool LurkerPlatformLeg(Player* bot, float x, float y, bool dry)
    {
        float const bx = bot->GetPositionX(), by = bot->GetPositionY();
        int const steps = std::max(1, int(std::ceil(std::hypot(x - bx, y - by) / 1.25f)));
        for (int i = 1; i <= steps; ++i)
        {
            float const t = float(i) / steps;
            float const px = bx + t * (x - bx), py = by + t * (y - by);
            float z;
            if (dry)
            {
                if (!DryPlatformSpot(bot, px, py, z)) return false;
            }
            else
            {
                z = bot->GetTerrain()->GetHeightStatic(px, py, LP::PLATFORM_Z + 2.0f, true, 6.0f);
                if (!std::isfinite(z) || std::fabs(z - LP::PLATFORM_Z) > 2.5f ||
                    bot->GetTerrain()->IsSwimmable(px, py, z + 0.5f, 1.5f)) return false;
            }
        }
        return true;
    }

    // ---- Spout ring run (2026-11-28) ------------------------------------------
    // The player's reference laps: run the same way the beam turns, well ahead of
    // it, on the inner ring where a run keeps up with 25 deg/s. Bots far out on
    // the small platforms cannot outrun it and use the water (FindWater).
    struct RingChoice
    {
        bool move = false;      // run to x, y, z now
        bool water = false;     // the ring cannot keep it ahead: deep water instead
        float x = 0.0f, y = 0.0f, z = 0.0f;
        char const* reason = "";
        float lead = 0.0f, half = 0.0f, omega = 0.0f;
    };

    void RingLeg(Player* bot, float angle, float sweep, RingChoice& c)
    {
        LP::RingPoint(angle + sweep, LP::RunRadius(angle, sweep), c.x, c.y);
        c.z = PlatformZ(bot, c.x, c.y);
        c.move = true;
    }

    void SpreadAtSpoutEnd(PlayerbotAI* ai, LurkerEncounter const& fight, float bearing, RingChoice& c)
    {
        Player* bot = ai->GetBot();
        if (fight.spoutRemaining > 4.0f || PlayerbotAI::IsTank(bot) ||
            (!PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot))) return;
        float const sweep = LP::SPOUT_RATE * fight.spoutRemaining + c.half + 5.0f * LP::DEG;
        if (c.lead <= sweep || c.lead >= LP::TWO_PI - c.half - LP::SPOUT_TRAIL ||
            LurkerClearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()) >= LP::SPREAD_TRIGGER)
            return;

        float const facing = fight.boss->GetOrientation();
        float const maxTravel = BotRunSpeed(bot) * std::max(0.0f, fight.spoutRemaining - 0.5f);
        float best = maxTravel;
        for (int k = -3; k <= 3; ++k)
        {
            float const angle = bearing + k * 5.0f * LP::DEG;
            float const lead = LP::BeamLead(facing, angle, fight.spoutDir);
            // Both bearings must be on the same unswept arc. A short straight leg
            // between them cannot cross the beam even if it is already moving.
            if (lead <= sweep || std::fabs(lead - c.lead) > 16.0f * LP::DEG) continue;
            float lo, hi;
            if (!LP::OuterSupportBand(angle, lo, hi)) continue;
            for (float radius : { lo, hi })
            {
                float x, y, z;
                LP::RingPoint(angle, radius, x, y);
                float const travel = std::hypot(x - bot->GetPositionX(), y - bot->GetPositionY());
                if (travel >= best || !DryPlatformSpot(bot, x, y, z) || LurkerClearance(ai, x, y, z) < LP::SPREAD) continue;
                if (PlayerbotAI::IsHeal(bot) && fight.bossTank &&
                    (Distance3d(fight.bossTank, x, y, z) > LP::HEAL_RANGE || !fight.bossTank->IsWithinLOS(x, y, z + 1.0f, true))) continue;
                if (std::min(BotRingRadius(bot), radius) * std::cos(std::fabs(angle - bearing) * 0.5f) <=
                    LP::MaxInner(bearing, angle - bearing) + 0.5f) continue;
                best = travel;
                c.x = x; c.y = y; c.z = z;
                c.move = true;
                c.reason = "spout_end_spread";
            }
        }
    }

    RingChoice ChooseRing(PlayerbotAI* ai, LurkerEncounter const& fight, LurkerState const& state)
    {
        RingChoice c;
        Player* bot = ai->GetBot();
        Unit* boss = fight.boss;
        if (!fight.active || (!fight.spout && !fight.spoutPrep && !fight.whirlSoon) || !bot->IsAlive() ||
            bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || bot->IsFalling() || bot->IsJumping()) return c;
        float const radius = BotRingRadius(bot);
        float const distance = sServerFacade.GetDistance2d(bot, boss);
        if (distance > LP::SPOUT_RANGE + 5.0f) return c;
        float const bearing = boss->GetAngle(bot);
        float const beam = boss->GetOrientation();
        float const speed = BotRunSpeed(bot);
        if (!fight.spout && (bot == fight.bossTank || InHighLiquid(bot))) return c;
        // Third pass: step out of the Whirl (25 yd) onto dry floor just before it lands,
        // on his side / back if a Spout is coming too. Everyone but the boss tank.
        if (!fight.spout && fight.whirlSoon)
        {
            if (radius >= LP::WHIRL_SAFE) return c;
            uint32 const slot = bot->GetObjectGuid().GetCounter();
            for (int k = 0; k <= 36; ++k)
                for (int side : { 1, -1 })
                {
                    if (k == 0 && side < 0) continue;
                    float const a = bearing + side * k * 5.0f * LP::DEG;
                    float lo, hi;
                    if (!LP::OuterSupportBand(a, lo, hi)) continue;
                    LP::RingPoint(a, std::min(hi, lo + 0.5f + float(slot % 3)), c.x, c.y);
                    if (!DryPlatformSpot(bot, c.x, c.y, c.z)) continue;
                    if (!Serpentshrine::LurkerRingWaypoint(bot, c.x, c.y, c.z)) continue;
                    c.move = true;
                    c.reason = "whirl_step_out";
                    return c;
                }
            return c;
        }
        // Before the cast (second pass): beside or behind him on the run lane. The boss
        // tank stays in front: he faces it, and it clears the facing once the cast starts.
        if (!fight.spout)
        {
            // Out on a small platform (platform tanks): stay; the Spout there uses the water.
            if (!fight.spoutPrep || radius > LP::RING_MAX_RADIUS) return c;
            float const lane = LP::InnerEdge(bearing) + LP::RING_PAD;
            if (!LP::PrepMoveNeeded(beam, bearing, radius, lane)) return c;
            // Fourth pass: spread the targets 110-170 degrees (one point drew 10 bots into one Geyser).
            float const togo = LP::SignedDiff(LP::PrepSpreadTarget(beam, bearing, bot->GetObjectGuid().GetCounter()), bearing);
            if (std::fabs(togo) < 3.0f * LP::DEG)
            {
                LP::RingPoint(bearing, lane, c.x, c.y);
                c.z = PlatformZ(bot, c.x, c.y);
                c.move = true;
            }
            else
                RingLeg(bot, bearing, std::copysign(std::min(std::fabs(togo), LP::RingStep(speed, std::max(radius, 12.0f))), togo), c);
            c.reason = "spout_prep_side";
            return c;
        }
        float const diveDistance = state.waterFound ?
            std::hypot(state.waterX - bot->GetPositionX(), state.waterY - bot->GetPositionY()) : 1e9f;
        // The beam starts on its current victim. Give the tank the full cast time
        // to enter the pool rather than asking it to outrun the first ticks.
        if (state.inDodge || radius > LP::RING_MAX_RADIUS || (bot == fight.bossTank && diveDistance <= 14.0f))
        {
            c.water = true;
            return c;
        }
        c.half = LP::HalfWidth(distance, bot->GetObjectBoundingRadius());
        if (fight.spoutDir == 0)
        {
            // Turn not known yet: clear his facing to one side (the player stood ~130 degrees off).
            if (!LP::CastClearNeeded(beam, bearing)) return c;
            float const togo = LP::SignedDiff(LP::CastClearTarget(beam, bearing), bearing);
            float const step = std::copysign(std::min(std::fabs(togo), LP::RingStep(speed, radius)), togo);
            RingLeg(bot, bearing, step, c);
            c.reason = "spout_cast_clear_facing";
            return c;
        }
        float const step = float(fight.spoutDir) * LP::RingStep(speed, std::max(radius, 12.0f));
        float const lane = LP::RunRadius(bearing, step);
        // Out past the lane the bot first has to come in: judge it by where it is
        // (Mahpussissu ran from the bridge at 33 yd and was caught, 10:28:04).
        c.omega = LP::RingOmega(speed, std::max(lane, radius));
        c.lead = LP::BeamLead(beam, bearing, fight.spoutDir);
        // Split some clustered support into short dives before the beam closes in.
        // Keep enough time for travel and for the destination bearing to move toward the beam.
        if (!PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot)) &&
            bot->GetObjectGuid().GetCounter() % 3 == 0 && diveDistance <= 6.0f &&
            LP::BeamReaches(c.lead, c.half, fight.spoutRemaining) &&
            !LP::RingRunHolds(c.lead, c.half, c.omega, fight.spoutRemaining) &&
            LurkerClearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()) < LP::SPREAD_TRIGGER)
        {
            float const waterBearing = LP::RingAngle(state.waterX, state.waterY);
            float const waterLead = LP::BeamLead(beam, waterBearing, fight.spoutDir);
            float const need = c.half + LP::SPOUT_RATE * (LP::Eta(diveDistance) + LP::SPOUT_REACTION_S);
            if (std::min(c.lead, waterLead) > need && std::fabs(waterLead - c.lead) < LP::PI * 0.5f)
            {
                c.water = true;
                c.reason = "spout_split_dive";
                return c;
            }
        }
        // Already under the leading edge: running with it never gets out; step back through.
        if (c.lead < c.half)
        {
            RingLeg(bot, bearing, -float(fight.spoutDir) * 15.0f * LP::DEG, c);
            c.reason = "spout_in_beam_step_back";
            return c;
        }
        if (!LP::RingRunNeeded(c.lead, c.half, c.omega, fight.spoutRemaining, state.ringRunning))
        {
            SpreadAtSpoutEnd(ai, fight, bearing, c);
            return c;
        }
        if (!LP::RingRunHolds(c.lead, c.half, c.omega, fight.spoutRemaining) && state.waterFound &&
            std::hypot(state.waterX - bot->GetPositionX(), state.waterY - bot->GetPositionY()) < 6.0f)
        {
            c.water = true;
            return c;
        }
        RingLeg(bot, bearing, step, c);
        c.reason = "spout_ring_run";
        return c;
    }

    // A cast of `castS` seconds now would still be running when the bot must move.
    bool RingCastBlocked(PlayerbotAI* ai, LurkerEncounter const& fight, LurkerState const& state, float castS)
    {
        Player* bot = ai->GetBot();
        Unit* boss = fight.boss;
        // Prep window: a bot that still has to get beside him starts no cast bar.
        if (!fight.spout) return (fight.spoutPrep || fight.whirlSoon) && ChooseRing(ai, fight, state).move;
        if (BotRingRadius(bot) > LP::RING_MAX_RADIUS) return false;
        float const bearing = boss->GetAngle(bot), beam = boss->GetOrientation();
        if (fight.spoutDir == 0) return LP::CastClearNeeded(beam, bearing) || castS > 1.5f;
        float const speed = BotRunSpeed(bot);
        float const step = float(fight.spoutDir) * LP::RingStep(speed, std::max(BotRingRadius(bot), 12.0f));
        float const omega = LP::RingOmega(speed, LP::RunRadius(bearing, step));
        float const half = LP::HalfWidth(sServerFacade.GetDistance2d(bot, boss), bot->GetObjectBoundingRadius());
        return LP::RingCastBlocked(LP::BeamLead(beam, bearing, fight.spoutDir), half, omega, fight.spoutRemaining, castS, state.ringRunning);
    }

    // ---- Submerge: one shared add plan per instance (2026-11-28) ---------------
    // Fourth pass (user design): ONE main tank (the boss tank) holds every Guardian and
    // hunters Misdirect any Guardian not on it onto it; the other tanks each take an
    // Ambusher pair the ranged are not killing, hold it until both are dead, then come
    // back. Every bot reads the same plan; made when he submerges, kept until the next.
    struct LurkerAddPlan
    {
        ObjectGuid boss, bossTank;
        uint32 created = 0;
        ObjectGuid mainTank;                         // holds every Guardian
        ObjectGuid tank[LP::GUARDIANS];              // = mainTank (Guardian slots kept for the melee order)
        ObjectGuid guardian[LP::GUARDIANS];
        ObjectGuid platformTank[LP::PAIRS];          // Ambusher pair -> its tank (none for the ranged focus pair)
        bool pairSeen[LP::PAIRS] = { false, false, false };
        int pairAlive[LP::PAIRS] = { 0, 0, 0 };
        int focusPair = -1;
        // Shared ranged kill target: sticky until dead, then its pair mate, then the nearest one.
        ObjectGuid ambusherFocus;
        bool ambusherKnown = false;
        float ambusherX = 0.0f, ambusherY = 0.0f;
    };
    std::mutex lurkerPlanLock;
    std::unordered_map<uint32, LurkerAddPlan> lurkerPlans;
    Unit* FindIn(std::vector<Unit*> const& list, ObjectGuid guid);

    std::string PlanText(LurkerAddPlan const& plan)
    {
        auto name = [](ObjectGuid guid) { Player* p = guid ? sObjectMgr.GetPlayer(guid) : nullptr; return std::string(p ? p->GetName() : "none"); };
        std::string text = "main=" + name(plan.mainTank) + ";focus_pair=" + std::to_string(plan.focusPair);
        for (int p = 0; p < LP::PAIRS; ++p) text += ";pair" + std::to_string(p) + "=" + name(plan.platformTank[p]);
        return text;
    }

    // Ranged centroid (first focus pair choice).
    void RangedCentroid(Player* bot, float& ox, float& oy)
    {
        int n = 0;
        ox = oy = 0.0f;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!Living(bot, member) || PlayerbotAI::IsTank(member) || PlayerbotAI::IsHeal(member)) continue;
                PlayerbotAI* memberAi = member->GetPlayerbotAI();
                if (!memberAi || !memberAi->IsRanged(member)) continue;
                ox += member->GetPositionX(); oy += member->GetPositionY(); ++n;
            }
        if (n) { ox /= n; oy /= n; } else { ox = bot->GetPositionX(); oy = bot->GetPositionY(); }
    }

    LurkerAddPlan GetAddPlan(PlayerbotAI* ai, LurkerEncounter const& fight)
    {
        Player* bot = ai->GetBot();
        if (!fight.active || !fight.boss) return LurkerAddPlan();
        uint32 const now = WorldTimer::getMSTime();
        std::string created, replaced, focusText, cleared;
        LurkerAddPlan copy;
        {
            std::lock_guard<std::mutex> guard(lurkerPlanLock);
            LurkerAddPlan& plan = lurkerPlans[bot->GetInstanceId()];
            bool const sameBoss = plan.boss == fight.boss->GetObjectGuid() && plan.created;
            if (!sameBoss && !fight.submerged && fight.guardians.empty() && fight.walkingGuardians.empty() && fight.ambushers.empty())
                return LurkerAddPlan();
            std::vector<Player*> tanks = GroupTanks(bot);
            std::sort(tanks.begin(), tanks.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
            if (tanks.size() > 8) tanks.resize(8);
            auto living = [&](ObjectGuid guid) { Player* p = guid ? sObjectMgr.GetPlayer(guid) : nullptr; return p && Living(bot, p) && InGroup(bot, p) ? p : nullptr; };
            if (!sameBoss || (fight.submerged && WorldTimer::getMSTimeDiff(plan.created, now) > LP::PLAN_STALE_MS))
            {
                plan = LurkerAddPlan();
                plan.boss = fight.boss->GetObjectGuid();
                plan.bossTank = fight.bossTank ? fight.bossTank->GetObjectGuid() : ObjectGuid();
                plan.created = now;
                Player* main = fight.bossTank && Living(bot, fight.bossTank) ? fight.bossTank : (tanks.empty() ? nullptr : tanks.front());
                plan.mainTank = main ? main->GetObjectGuid() : ObjectGuid();
                // Focus pair: the one nearest the ranged; the platform tanks take the others.
                float ox, oy;
                RangedCentroid(bot, ox, oy);
                float bestPair = 1e9f;
                for (int p = 0; p < LP::PAIRS; ++p)
                {
                    float cx, cy;
                    LP::PairCenter(p, cx, cy);
                    float const d = LP::RingTravel(ox, oy, cx, cy);
                    if (d < bestPair) { bestPair = d; plan.focusPair = p; }
                }
                std::vector<Player*> others;
                for (Player* t : tanks) if (t != main) others.push_back(t);
                if (!others.empty())
                {
                    std::vector<float> cost(others.size() * LP::PAIRS);
                    for (size_t t = 0; t < others.size(); ++t)
                        for (int p = 0; p < LP::PAIRS; ++p)
                            cost[t * LP::PAIRS + p] = std::hypot(others[t]->GetPositionX() - LP::PAIR_TANK_SPOT[p][0], others[t]->GetPositionY() - LP::PAIR_TANK_SPOT[p][1]);
                    int out[LP::PAIRS];
                    LP::AssignPlatformTanks(cost.data(), int(others.size()), plan.focusPair, out);
                    for (int p = 0; p < LP::PAIRS; ++p)
                        if (out[p] >= 0) plan.platformTank[p] = others[out[p]]->GetObjectGuid();
                }
                for (int g = 0; g < LP::GUARDIANS; ++g) plan.tank[g] = plan.mainTank;
                created = PlanText(plan);
            }
            // Dead main tank: the boss tank if it lives, else a tank without a live pair, else any.
            if (!living(plan.mainTank))
            {
                Player* next = fight.bossTank && Living(bot, fight.bossTank) ? fight.bossTank : nullptr;
                // Sixth pass: while he is up the tank nearest him, pair or not (Water Bolt).
                if (!next && !fight.submerged)
                {
                    float best = 1e9f;
                    for (Player* t : tanks)
                    {
                        float const d = sServerFacade.GetDistance2d(t, fight.boss);
                        if (d < best) { best = d; next = t; }
                    }
                }
                for (Player* t : tanks)
                {
                    if (next) break;
                    bool busy = false;
                    for (int p = 0; p < LP::PAIRS; ++p)
                        busy = busy || (plan.platformTank[p] == t->GetObjectGuid() && !LP::PairCleared(plan.pairSeen[p], plan.pairAlive[p]));
                    if (!busy) next = t;
                }
                if (!next && !tanks.empty()) next = tanks.front();
                ObjectGuid const guid = next ? next->GetObjectGuid() : ObjectGuid();
                if (guid != plan.mainTank)
                {
                    plan.mainTank = guid;
                    for (int g = 0; g < LP::GUARDIANS; ++g) plan.tank[g] = guid;
                    replaced = PlanText(plan);
                }
            }
            // Bind each Guardian to its slot (nearest path end; walking or not).
            for (std::vector<Unit*> const* list : { &fight.walkingGuardians, &fight.guardians })
                for (Unit* guardian : *list)
                {
                    ObjectGuid const guid = guardian->GetObjectGuid();
                    if (std::find(std::begin(plan.guardian), std::end(plan.guardian), guid) != std::end(plan.guardian)) continue;
                    int const slot = LP::GuardianSlot(guardian->GetPositionX(), guardian->GetPositionY());
                    Unit* bound = plan.guardian[slot] ? Resolve(ai, plan.guardian[slot]) : nullptr;
                    if (!bound || !bound->IsAlive()) plan.guardian[slot] = guid;
                }
            // Ambusher pairs alive (attackable ones; they walk in immune).
            int alive[LP::PAIRS] = { 0, 0, 0 };
            for (Unit* ambusher : fight.ambushers) ++alive[LP::AmbusherPair(ambusher->GetPositionX(), ambusher->GetPositionY())];
            for (int p = 0; p < LP::PAIRS && !fight.walkingAmbushers; ++p)
            {
                bool const wasCleared = LP::PairCleared(plan.pairSeen[p], plan.pairAlive[p]);
                if (alive[p] > 0) plan.pairSeen[p] = true;
                plan.pairAlive[p] = alive[p];
                if (!wasCleared && LP::PairCleared(plan.pairSeen[p], plan.pairAlive[p]))
                    cleared += (cleared.empty() ? "" : ";") + std::string("pair") + std::to_string(p) + "=cleared";
            }
            // Shared Ambusher focus for every ranged DPS: the focus pair first, then the
            // pair mate of the last one, then the nearest to it.
            if (!FindIn(fight.ambushers, plan.ambusherFocus) && !fight.ambushers.empty())
            {
                float ox = plan.ambusherX, oy = plan.ambusherY;
                if (!plan.ambusherKnown && plan.focusPair >= 0) LP::PairCenter(plan.focusPair, ox, oy);
                else if (!plan.ambusherKnown) RangedCentroid(bot, ox, oy);
                int const preferredPair = plan.ambusherKnown ? LP::AmbusherPair(ox, oy) : plan.focusPair;
                Unit* next = nullptr;
                int priority = 2;
                float best = 1e9f;
                for (Unit* ambusher : fight.ambushers)
                {
                    int const pair = LP::AmbusherPair(ambusher->GetPositionX(), ambusher->GetPositionY());
                    int const pickPriority = LP::AmbusherFocusPriority(pair, preferredPair, fight.walkingAmbushers);
                    if (pickPriority == 2 || pickPriority > priority) continue;
                    float const d = std::hypot(ambusher->GetPositionX() - ox, ambusher->GetPositionY() - oy);
                    if (pickPriority < priority || d < best - 0.5f || (std::fabs(d - best) <= 0.5f && next && ambusher->GetObjectGuid() < next->GetObjectGuid()))
                    {
                        priority = pickPriority;
                        best = d;
                        next = ambusher;
                    }
                }
                if (next)
                {
                    plan.ambusherFocus = next->GetObjectGuid();
                    plan.ambusherKnown = true;
                    plan.ambusherX = next->GetPositionX(); plan.ambusherY = next->GetPositionY();
                    focusText = "x=" + std::to_string(plan.ambusherX) + ";y=" + std::to_string(plan.ambusherY) + ";pair=" +
                        std::to_string(LP::AmbusherPair(plan.ambusherX, plan.ambusherY)) + ";left=" + std::to_string(fight.ambushers.size());
                }
            }
            copy = plan;
        }
        if (!created.empty()) GroupBotTrace::LogReason(ai, "lurker_plan", "tank_split", fight.boss, created);
        if (!replaced.empty()) GroupBotTrace::LogReason(ai, "lurker_plan", "tank_replaced", fight.boss, replaced);
        if (!cleared.empty()) GroupBotTrace::LogReason(ai, "lurker_plan", "pair_cleared", fight.boss, cleared);
        if (!focusText.empty()) GroupBotTrace::LogReason(ai, "lurker_plan", "ambusher_focus", Resolve(ai, copy.ambusherFocus), focusText);
        return copy;
    }

    // The Ambusher pair this tank holds (not yet cleared), or -1.
    int PlatformPair(LurkerAddPlan const& plan, Player* bot)
    {
        for (int p = 0; p < LP::PAIRS; ++p)
            if (plan.platformTank[p] && plan.platformTank[p] == bot->GetObjectGuid() && !LP::PairCleared(plan.pairSeen[p], plan.pairAlive[p]))
                return p;
        return -1;
    }

    // Nearest Guardian not on the main tank (hunters Misdirect it, the main tank picks it up).
    Unit* LooseGuardian(Player* bot, LurkerEncounter const& fight, Player* main, float maxRange, bool shot = false)
    {
        Unit* pick = nullptr;
        bool pickThreatensSupport = false;
        for (Unit* guardian : fight.guardians)
        {
            Unit* victim = guardian->GetVictim();
            if (!LP::GuardianLoose(main && victim == main)) continue;
            float const d = sServerFacade.GetDistance2d(bot, guardian);
            if (d > maxRange) continue;
            if (shot && (!bot->IsWithinDistInMap(guardian, maxRange) || !bot->IsWithinLOSInMap(guardian))) continue;
            bool const threatensSupport = victim && victim->GetTypeId() == TYPEID_PLAYER &&
                !PlayerbotAI::IsTank(static_cast<Player*>(victim));
            if (!pick || (threatensSupport && !pickThreatensSupport) ||
                (threatensSupport == pickThreatensSupport && d < sServerFacade.GetDistance2d(bot, pick)))
            {
                pick = guardian;
                pickThreatensSupport = threatensSupport;
            }
        }
        return pick;
    }

    Unit* FindIn(std::vector<Unit*> const& list, ObjectGuid guid)
    {
        if (!guid) return nullptr;
        for (Unit* unit : list)
            if (unit->GetObjectGuid() == guid) return unit;
        return nullptr;
    }

    // Index of the bot among the group's living healers (by GUID).
    int HealerIndex(Player* bot)
    {
        std::vector<ObjectGuid> healers;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (Living(bot, member) && PlayerbotAI::IsHeal(member) && !PlayerbotAI::IsTank(member)) healers.push_back(member->GetObjectGuid());
            }
        std::sort(healers.begin(), healers.end());
        auto it = std::find(healers.begin(), healers.end(), bot->GetObjectGuid());
        return it == healers.end() ? 0 : int(it - healers.begin());
    }

    bool NearGuardian(LurkerEncounter const& fight, float x, float y)
    {
        for (Unit* guardian : fight.guardians)
            if (std::hypot(guardian->GetPositionX() - x, guardian->GetPositionY() - y) < LP::GUARDIAN_AVOID) return true;
        // Sixth pass: a Guardian still walking in attacks the nearest player at its path end.
        for (Unit* guardian : fight.walkingGuardians)
        {
            int const slot = LP::GuardianSlot(guardian->GetPositionX(), guardian->GetPositionY());
            if (std::hypot(LP::GUARDIAN_END[slot][0] - x, LP::GUARDIAN_END[slot][1] - y) < LP::GUARDIAN_END_AVOID) return true;
        }
        return false;
    }

    bool InGuardianCleave(LurkerEncounter const& fight, float x, float y)
    {
        for (Unit* guardian : fight.guardians)
        {
            float const dx = x - guardian->GetPositionX(), dy = y - guardian->GetPositionY();
            if (std::hypot(dx, dy) < LP::ARCING_SMASH_RANGE + 2.0f &&
                LP::InFrontArc(guardian->GetOrientation(), std::atan2(dy, dx), LP::ARCING_SMASH_HALF + 15.0f * LP::DEG))
                return true;
        }
        return false;
    }
}

bool Serpentshrine::IsLurkerAdd(Unit* unit)
{
    return unit && (unit->GetEntry() == LP::NPC_AMBUSHER || unit->GetEntry() == LP::NPC_GUARDIAN);
}

LurkerEncounter Serpentshrine::GetLurkerEncounter(PlayerbotAI* ai)
{
    LurkerEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_SERPENTSHRINE || !bot->IsAlive()) return fight;
    LurkerState state = GetLurkerState(ai);
    bool dirty = false;
    uint32 const now = WorldTimer::getMSTime();
    Unit* boss = Resolve(ai, state.boss);
    if (!boss && std::hypot(bot->GetPositionX() - LP::SPAWN_X, bot->GetPositionY() - LP::SPAWN_Y) < LURKER_SCAN_RANGE &&
        (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 1000))
    {
        std::list<Unit*> units;
        EntryCheck check(bot, LP::NPC_LURKER, LP::NPC_LURKER, LURKER_SCAN_RANGE);
        MaNGOS::UnitListSearcher<EntryCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, LURKER_SCAN_RANGE);
        state.boss = units.empty() ? ObjectGuid() : units.front()->GetObjectGuid();
        state.scanned = now;
        dirty = true;
        boss = Resolve(ai, state.boss);
    }
    bool const inFight = boss && boss->IsInCombat() && sServerFacade.GetDistance2d(bot, boss) <= LURKER_ENCOUNTER_RANGE;
    bool const submerged = inFight && (boss->HasAura(LP::SPELL_SUBMERGE) || boss->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE));
    bool const engagedNow = inFight && !submerged && IsGroupEngagedAoeTarget(ai, boss);
    // Third pass: a submerged Lurker in combat is the encounter for every bot near him,
    // engaged before or not. Bots revived and summoned during the 11:26:52 submerge never
    // re-enabled the strategy (state reset on death), so no tank plan, no shared Ambusher.
    if (!inFight || (!engagedNow && !submerged))
    {
        if (state.engaged || state.submerged) { state.engaged = false; state.submerged = false; dirty = true; }
        if (dirty) SetLurkerState(ai, state);
        return fight;
    }
    if (engagedNow && !state.engaged) { state.engaged = true; dirty = true; }
    fight.active = true;
    fight.boss = boss;
    if (submerged != state.submerged)
    {
        state.submerged = submerged;
        state.submergedSince = now;
        dirty = true;
        GroupBotTrace::LogReason(ai, "lurker", submerged ? "submerged" : "emerged", boss);
    }
    fight.submerged = submerged;
    fight.msSubmerged = submerged ? WorldTimer::getMSTimeDiff(state.submergedSince, now) : 0;

    if (!submerged)
    {
        if (boss->HasAura(LP::SPELL_SPOUT_LEFT)) { fight.spout = true; fight.spoutDir = 1; }
        else if (boss->HasAura(LP::SPELL_SPOUT_RIGHT)) { fight.spout = true; fight.spoutDir = -1; }
        else if (Spell* spell = boss->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            if (spell->m_spellInfo->Id == LP::SPELL_SPOUT_CAST)
            {
                fight.spout = true;
                fight.spoutDir = 0;
                // m_timer counts the cast down.
                fight.spoutRemaining = LP::SPOUT_TURN_S + std::min(float(spell->GetCastedTime()), LP::SPOUT_CAST_S * 1000.0f) / 1000.0f;
            }
        // Turning: the script removes the aura 13 s after it lands (aura duration 300 s).
        if (fight.spoutDir != 0)
        {
            fight.spoutRemaining = LP::SPOUT_TURN_S;
            if (SpellAuraHolder* holder = boss->GetSpellAuraHolder(fight.spoutDir > 0 ? LP::SPELL_SPOUT_LEFT : LP::SPELL_SPOUT_RIGHT))
                if (holder->GetAuraMaxDuration() > 0 && holder->GetAuraDuration() >= 0)
                    fight.spoutRemaining = std::max(0.0f, LP::SPOUT_TURN_S -
                        float(holder->GetAuraMaxDuration() - holder->GetAuraDuration()) / 1000.0f);
        }
    }
    // Shared forecast: bots get beside / behind him before the cast (second pass).
    UpdateForecast(bot, boss, submerged, fight.spout, fight.spoutRemaining, now, fight.spoutDueIn, fight.whirlDueIn);
    fight.spoutPrep = !submerged && !fight.spout && LP::SpoutPrepWindow(fight.spoutDueIn);
    // The first Whirl after emerge is already queued when the flag comes off.
    // Begin leaving the inner lane in the final seconds of the add phase.
    if (submerged && fight.msSubmerged >= LP::SUBMERGED_MS - 2000)
        fight.whirlDueIn = int32(LP::SUBMERGED_MS + 2000) - int32(fight.msSubmerged);
    fight.whirlSoon = !fight.spout && LP::WhirlWindow(fight.whirlDueIn);

    // Boss tank: the group tank he hits while up (kept through the submerge), else the raid main tank.
    Unit* victim = submerged ? nullptr : boss->GetVictim();
    Player* victimPlayer = victim && victim->GetTypeId() == TYPEID_PLAYER ? static_cast<Player*>(victim) : nullptr;
    if (victimPlayer && Living(bot, victimPlayer) && InGroup(bot, victimPlayer) && PlayerbotAI::IsTank(victimPlayer) &&
        victimPlayer->GetObjectGuid() != state.bossTank)
    {
        state.bossTank = victimPlayer->GetObjectGuid();
        dirty = true;
    }
    fight.bossTank = ResolvePlayer(bot, state.bossTank);
    // Sixth pass: the boss tank died while he was up (16:31:56); the raid main-tank pick was a
    // platform tank 40 yd out and Water Bolt killed three bots in 8 s. The living tank nearest
    // him takes over (same answer on every bot).
    if (!fight.bossTank && !submerged)
    {
        float best = 1e9f;
        for (Player* t : GroupTanks(bot))
        {
            float const d = sServerFacade.GetDistance2d(t, boss);
            if (d < best) { best = d; fight.bossTank = t; }
        }
    }
    if (!fight.bossTank) fight.bossTank = Karazhan::GetAttumenMainTank(ai);
    if (!state.addScan || WorldTimer::getMSTimeDiff(state.addScan, now) >= 500)
    {
        std::list<Unit*> units;
        EntryCheck check(boss, LP::NPC_AMBUSHER, LP::NPC_GUARDIAN, LURKER_ADD_RANGE);
        MaNGOS::UnitListSearcher<EntryCheck> searcher(units, check);
        Cell::VisitAllObjects(boss, searcher, LURKER_ADD_RANGE);
        state.adds.clear();
        for (Unit* unit : units) state.adds.push_back(unit->GetObjectGuid());
        state.addScan = now;
        dirty = true;
    }
    for (ObjectGuid const& guid : state.adds)
    {
        Unit* add = Resolve(ai, guid);
        if (!add || !add->IsAlive() || sServerFacade.IsFriendlyTo(bot, add)) continue;
        // Adds walk in immune to players; they become targets at the end of their path.
        if (add->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_IMMUNE_TO_PLAYER))
        {
            if (add->GetEntry() == LP::NPC_GUARDIAN) fight.walkingGuardians.push_back(add);
            else fight.walkingAmbushers = true;
            continue;
        }
        (add->GetEntry() == LP::NPC_GUARDIAN ? fight.guardians : fight.ambushers).push_back(add);
    }
    auto byGuid = [](Unit* a, Unit* b) { return a->GetObjectGuid() < b->GetObjectGuid(); };
    std::sort(fight.guardians.begin(), fight.guardians.end(), byGuid);
    std::sort(fight.ambushers.begin(), fight.ambushers.end(), byGuid);
    std::sort(fight.walkingGuardians.begin(), fight.walkingGuardians.end(), byGuid);

    // Spout bookkeeping: plan the water once per Spout; forget it after.
    if (fight.spout)
    {
        uint32 const before = state.spoutPlanned;
        PlanWater(ai, fight, state);
        if (state.spoutPlanned != before) dirty = true;
    }
    else if (state.spoutPlanned || state.inDodge || state.ringRunning)
    {
        state.spoutPlanned = 0;
        state.waterFound = false;
        state.ringRunning = false;
        state.inDodge = false;
        dirty = true;
    }
    if (dirty) SetLurkerState(ai, state);
    return fight;
}

Unit* Serpentshrine::GetLurkerTarget(PlayerbotAI* ai)
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    Player* bot = ai->GetBot();
    if (!fight.active || PlayerbotAI::IsHeal(bot)) return nullptr;
    bool const tank = PlayerbotAI::IsTank(bot);
    bool const bossTank = bot == fight.bossTank;
    bool const adds = fight.submerged || !fight.guardians.empty() || !fight.walkingGuardians.empty() || !fight.ambushers.empty() || fight.walkingAmbushers;
    LurkerAddPlan const plan = adds ? GetAddPlan(ai, fight) : LurkerAddPlan();
    Player* main = plan.mainTank ? ResolvePlayer(bot, plan.mainTank) : nullptr;
    // While he is up the boss tank stays on him (the Guardians keep hitting it on threat).
    if (bossTank && !fight.submerged) return fight.boss;
    if (tank)
    {
        // Fourth pass: the main tank holds every Guardian; it picks up the nearest one not on it.
        if (bot == main)
        {
            if (Unit* loose = LooseGuardian(bot, fight, main, 200.0f)) return loose;
            Unit* lowest = nullptr;
            for (Unit* guardian : fight.guardians)
                if (!lowest || guardian->GetHealthPercent() < lowest->GetHealthPercent()) lowest = guardian;
            if (lowest) return lowest;
            if (fight.submerged) return nullptr;
        }
        // A platform tank holds its Ambusher pair: the one not on it first, then the weaker.
        int const pair = PlatformPair(plan, bot);
        if (pair >= 0)
        {
            Unit* pick = nullptr;
            for (Unit* ambusher : fight.ambushers)
            {
                if (LP::AmbusherPair(ambusher->GetPositionX(), ambusher->GetPositionY()) != pair) continue;
                bool const onMe = ambusher->GetVictim() == bot;
                if (!pick) { pick = ambusher; continue; }
                bool const pickOnMe = pick->GetVictim() == bot;
                if ((!onMe && pickOnMe) || (onMe == pickOnMe && ambusher->GetHealthPercent() < pick->GetHealthPercent())) pick = ambusher;
            }
            // Walking in (immune): wait on the pair's platform.
            return pick;
        }
        // Spare / released tanks: pick up an add that is hitting a non-tank (nearest first).
        Unit* loose = nullptr;
        for (std::vector<Unit*> const* list : { &fight.guardians, &fight.ambushers })
            for (Unit* add : *list)
            {
                Unit* victim = add->GetVictim();
                Player* victimPlayer = victim && victim->GetTypeId() == TYPEID_PLAYER ? static_cast<Player*>(victim) : nullptr;
                if (!victimPlayer || PlayerbotAI::IsTank(victimPlayer) || !InGroup(bot, victimPlayer)) continue;
                if (add->GetEntry() == LP::NPC_AMBUSHER && sServerFacade.GetDistance2d(bot, add) > 30.0f) continue;  // across the water
                if (!loose || sServerFacade.GetDistance2d(bot, add) < sServerFacade.GetDistance2d(bot, loose)) loose = add;
            }
        if (loose) return loose;
    }
    // Hunters with Misdirection running shoot a Guardian that is not on the main tank (fourth pass).
    if (bot->getClass() == CLASS_HUNTER && bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION))
        if (Unit* loose = LooseGuardian(bot, fight, main, 41.0f, true))
            return loose;
    auto bossTankSlot = [&](Unit* add)
    {
        for (int g = 0; g < LP::GUARDIANS; ++g)
            if (plan.guardian[g] == add->GetObjectGuid()) return plan.tank[g] && plan.tank[g] == plan.bossTank;
        return false;
    };
    bool const ranged = ai->IsRanged(bot) && !tank;
    // Second pass: every ranged DPS shoots the same Ambusher (shared, sticky).
    if (ranged)
    {
        if (Unit* focus = FindIn(fight.ambushers, plan.ambusherFocus))
            return focus;
        if (fight.submerged && fight.walkingAmbushers && !fight.ambushers.empty()) return nullptr;
    }
    // Melee join a Guardian only once a tank holds it (Arcing Smash, loose adds on healers).
    auto tanked = [&](Unit* add)
    {
        Unit* victim = add->GetVictim();
        Player* victimPlayer = victim && victim->GetTypeId() == TYPEID_PLAYER ? static_cast<Player*>(victim) : nullptr;
        return LP::MeleeMayHit(victimPlayer && PlayerbotAI::IsTank(victimPlayer) && InGroup(bot, victimPlayer));
    };
    Unit* best = nullptr;
    for (std::vector<Unit*> const* list : { &fight.guardians, &fight.ambushers })
        for (Unit* add : *list)
        {
            bool const guardian = add->GetEntry() == LP::NPC_GUARDIAN;
            // Sixth pass (user): ranged DPS never take a Guardian; Ambushers until every one
            // is dead, then him. Before: RangedAddBefore put Guardians after Ambushers.
            if (ranged && guardian && !LP::RangedMayTargetGuardian(false)) continue;
            // Melee cannot reach the small platforms while he is up (he is the better target),
            // and do not swim out to them while Guardians are still coming.
            if (!ranged && !guardian && (!fight.submerged || !fight.guardians.empty() || !fight.walkingGuardians.empty())) continue;
            if (!ranged && !tank && guardian && !tanked(add)) continue;
            if (!best) { best = add; continue; }
            bool const bestGuardian = best->GetEntry() == LP::NPC_GUARDIAN;
            bool const before = ranged ?
                LP::RangedAddBefore(guardian, add->GetHealthPercent(), add->GetObjectGuid().GetCounter(),
                    bestGuardian, best->GetHealthPercent(), best->GetObjectGuid().GetCounter()) :
                LP::MeleeAddBefore(guardian, bossTankSlot(add), add->GetHealthPercent(), add->GetObjectGuid().GetCounter(),
                    bestGuardian, bossTankSlot(best), best->GetHealthPercent(), best->GetObjectGuid().GetCounter());
            if (before) best = add;
        }
    if (best) return best;
    if (fight.submerged) return nullptr;
    return LurkerAllowsAttack(ai, fight.boss) ? fight.boss : nullptr;
}

bool Serpentshrine::LurkerMisdirection(PlayerbotAI* ai, Unit*& add, Player*& tank)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_HUNTER || bot->GetMapId() != MAP_SERPENTSHRINE) return false;
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    if (!fight.active || fight.guardians.empty()) return false;
    // Charges still running: shoot (GetLurkerTarget), do not recast.
    if (bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION)) return false;
    LurkerAddPlan const plan = GetAddPlan(ai, fight);
    Player* main = plan.mainTank ? ResolvePlayer(bot, plan.mainTank) : nullptr;
    if (!main || !main->IsAlive() || main == bot) return false;
    // The nearest Guardian hitting anyone but the main tank, in shot range.
    Unit* loose = LooseGuardian(bot, fight, main, 37.0f, true);
    if (!loose) return false;
    add = loose;
    tank = main;
    return true;
}

bool Serpentshrine::LurkerAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    if (!target || (target->GetEntry() != LP::NPC_LURKER && !IsLurkerAdd(target))) return true;
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    if (!fight.active) return true;
    Player* bot = ai->GetBot();
    if (PlayerbotAI::IsHeal(bot)) return false;
    if (IsLurkerAdd(target))
    {
        // Sixth pass (user): Guardians are for tanks and melee only.
        if (target->GetEntry() == LP::NPC_GUARDIAN && ai->IsRanged(bot) && !PlayerbotAI::IsTank(bot))
            return LP::RangedMayTargetGuardian(bot->getClass() == CLASS_HUNTER && bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION));
        return true;
    }
    if (target != fight.boss || fight.submerged) return target != fight.boss;
    if (bot == fight.bossTank || PlayerbotAI::IsTank(bot)) return true;
    Unit* victim = fight.boss->GetVictim();
    // During Spout he has no target; DPS keep going (they dodge by position).
    if (!victim) return true;
    if (bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION)) return true;
    ThreatManager& threat = sServerFacade.GetThreatManager(fight.boss);
    return LP::ThreatReady(threat.getThreat(bot), bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f, threat.getThreat(victim), true);
}

bool Serpentshrine::LurkerSpoutDanger(PlayerbotAI* ai)
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    if (!fight.active || !fight.spout) return false;
    return DangerFor(ai->GetBot(), fight, GetLurkerState(ai));
}

bool Serpentshrine::LurkerHoldInWater(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    if (!bot->IsAlive() || !fight.spout) return false;
    LurkerState const state = GetLurkerState(ai);
    return state.inDodge || (InHighLiquid(bot) && (bot == fight.bossTank || DangerFor(bot, fight, state)));
}

bool Serpentshrine::GetLurkerWaterMove(PlayerbotAI* ai, float& x, float& y, float& z, char const*& reason)
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    if (!fight.active) return false;
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || bot->IsFalling() || bot->IsJumping()) return false;
    LurkerState const state = GetLurkerState(ai);
    bool const danger = fight.spout && DangerFor(bot, fight, state);
    bool const swimming = InHighLiquid(bot);
    if (fight.spout && !swimming && state.waterFound)
    {
        RingChoice const choice = ChooseRing(ai, fight, state);
        bool const splitDive = std::string(choice.reason) == "spout_split_dive";
        if (choice.water && (danger || state.inDodge || bot == fight.bossTank || splitDive))
        {
            x = state.waterX; y = state.waterY; z = state.waterZ;
            reason = splitDive ? choice.reason : bot == fight.bossTank ? "spout_tank_dive" : "spout_into_deep_water";
            return true;
        }
    }
    // A committed dive stays below the beam until the turn ends. A saved takeoff
    // point may be mid-knockback, or on the beam's leading side of the swimmer.
    if (danger || (fight.spout && (state.inDodge || bot == fight.bossTank))) return false;
    if (!swimming && (fight.spout || bot == fight.bossTank)) return false;
    // Sixth pass (16:34:55-16:35:45): the in-water flag stayed set on bots standing on dry
    // floor (Mahpussissu at (14.4, -429.7), floor -19.43 above the -19.88 water) and the exit
    // re-fired as a reaction every 2 s, holding their engine. Trust the terrain, and pause an
    // exit that makes no progress (LurkerWaterAction counts it).
    if (!WetAt(bot, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ())) return false;
    if (state.waterExitPauseUntil && int32(state.waterExitPauseUntil - WorldTimer::getMSTime()) > 0) return false;
    bool const adds = fight.submerged || !fight.ambushers.empty() || fight.walkingAmbushers;
    if (PlayerbotAI::IsTank(bot) && adds && PlatformPair(GetAddPlan(ai, fight), bot) >= 0) return false;
    if (bot == fight.bossTank && LurkerTankNeedsReturn(ai)) return false;

    float const own = BotRingAngle(bot), r = BotRingRadius(bot);
    float best = 1e9f;
    for (int k = -18; k <= 18; ++k)
    {
        float const a = own + k * 5.0f * LP::DEG;
        float lo, hi;
        if (fight.whirlSoon ? !LP::OuterSupportBand(a, lo, hi) : !LP::DryAt(a, lo, hi)) continue;
        float const pad = std::min(0.75f, (hi - lo) * 0.5f);
        float px, py, pz;
        LP::RingPoint(a, std::clamp(r, lo + pad, hi - pad), px, py);
        float const travel = std::hypot(px - bot->GetPositionX(), py - bot->GetPositionY());
        if (travel > best || !DryPlatformSpot(bot, px, py, pz) ||
            (!swimming && !LurkerPlatformLeg(bot, px, py, false))) continue;
        float const score = travel + std::max(0.0f, LP::SPREAD_MIN - LurkerClearance(ai, px, py, pz));
        if (score >= best) continue;
        best = score;
        x = px; y = py; z = pz;
    }
    reason = "out_of_water";
    return best < 1e9f;
}

bool Serpentshrine::LurkerNeedsWaterMove(PlayerbotAI* ai)
{
    float x, y, z;
    char const* reason = "";
    return GetLurkerWaterMove(ai, x, y, z, reason);
}

bool Serpentshrine::GetLurkerRingMove(PlayerbotAI* ai, float& x, float& y, float& z, char const*& reason)
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    if (!fight.active) return false;
    Player* bot = ai->GetBot();
    // A bot already in the water climbs out through the water logic.
    if (InHighLiquid(bot) && WetAt(bot, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ())) return false;
    RingChoice const c = ChooseRing(ai, fight, GetLurkerState(ai));
    if (!c.move)
    {
        if (c.water || PlayerbotAI::IsTank(bot) || bot->IsFalling() || bot->IsJumping() ||
            bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || (fight.spout && LurkerSpoutDanger(ai)) ||
            !InGuardianCleave(fight, bot->GetPositionX(), bot->GetPositionY())) return false;
        float best = 1e9f;
        for (float distance : { 5.f, 8.f, 11.f, 14.f })
            for (int i = 0; i < 16; ++i)
            {
                float const angle = i * LP::TWO_PI / 16.f;
                float const px = bot->GetPositionX() + distance * std::cos(angle);
                float const py = bot->GetPositionY() + distance * std::sin(angle);
                if (InGuardianCleave(fight, px, py) || (fight.whirlSoon && LP::RingRadius(px, py) < LP::WHIRL_SAFE)) continue;
                if (fight.spout)
                {
                    float const facing = fight.boss->GetOrientation();
                    float const bearing = LP::RingAngle(px, py);
                    float const half = LP::HalfWidth(LP::RingRadius(px, py), bot->GetObjectBoundingRadius());
                    if (LP::SpoutDanger(facing, bearing, fight.spoutDir, half, LP::Lead(distance / BotRunSpeed(bot)))) continue;
                    if (fight.spoutDir && std::fabs(LP::BeamLead(facing, bearing, fight.spoutDir) -
                        LP::BeamLead(facing, BotRingAngle(bot), fight.spoutDir)) >= LP::PI) continue;
                }
                float pz;
                if (!DryPlatformSpot(bot, px, py, pz) || !LurkerPlatformLeg(bot, px, py, false)) continue;
                float const score = distance + std::max(0.f, 6.f - LurkerClearance(ai, px, py, pz));
                if (score >= best) continue;
                best = score;
                x = px; y = py; z = pz;
            }
        reason = "guardian_cleave_escape";
        return best < 1e9f;
    }
    x = c.x; y = c.y; z = c.z;
    reason = c.reason;
    return true;
}

bool Serpentshrine::LurkerMoving(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE || !sServerFacade.isMoving(bot)) return false;
    LurkerState const state = GetLurkerState(ai);
    uint32 const now = WorldTimer::getMSTime();
    auto recent = [&](uint32 stamp) { return stamp && WorldTimer::getMSTimeDiff(stamp, now) < 1500; };
    return recent(state.lastRingMove) || recent(state.lastWaterMove) || recent(state.lastAddMove) || recent(state.lastTankMove) || recent(state.lastMove);
}

bool Serpentshrine::LurkerNeedsRingMove(PlayerbotAI* ai)
{
    float x, y, z;
    char const* reason = "";
    return GetLurkerRingMove(ai, x, y, z, reason);
}

bool Serpentshrine::LurkerRingWaypoint(Player* bot, float& x, float& y, float& z)
{
    float const from = BotRingAngle(bot), to = LP::RingAngle(x, y);
    if (!PlayerbotAI::IsTank(bot))
    {
        float const direct = LP::SignedDiff(to, from);
        if (std::fabs(direct) <= 30.f * LP::DEG && LurkerPlatformLeg(bot, x, y, true)) return true;
        float const other = direct > 0 ? direct - LP::TWO_PI : direct + LP::TWO_PI;
        auto waterCost = [&](float turn)
        {
            float cost = std::fabs(turn) / LP::DEG;
            int const steps = std::max(1, int(cost / 5.f));
            for (int i = 1; i <= steps; ++i)
            {
                float lo, hi;
                if (!LP::DryAt(from + turn * float(i) / steps, lo, hi)) cost += 20.f;
            }
            return cost;
        };
        float const turn = waterCost(direct) <= waterCost(other) ? direct : other;
        for (bool dry : { true, false })
        {
            if (std::fabs(direct) <= 15.f * LP::DEG && LurkerPlatformLeg(bot, x, y, dry)) return true;
            for (float stride : { 20.f, 12.f, 6.f })
            {
                float const angle = from + std::copysign(std::min(std::fabs(turn), stride * LP::DEG), turn);
                float lo, hi;
                bool const hasDry = LP::DryAt(angle, lo, hi);
                if (!hasDry && dry) continue;
                for (float radius : { hasDry ? hi - 1.f : LP::OuterEdge(angle) - 2.f,
                                      hasDry ? (lo + hi) * 0.5f : LP::OuterEdge(angle) - 4.f })
                {
                    float px, py;
                    LP::RingPoint(angle, radius, px, py);
                    if (std::hypot(px - bot->GetPositionX(), py - bot->GetPositionY()) < 1.5f ||
                        !LurkerPlatformLeg(bot, px, py, dry)) continue;
                    x = px; y = py; z = PlatformZ(bot, x, y);
                    return true;
                }
            }
        }
        return false;
    }
    // Near 180 degrees keep one direction (the boss tank zig-zagged back at 10:27:39-49).
    float const turn = LP::RingWalkTurn(from, to);
    float const r0 = BotRingRadius(bot), r1 = LP::RingRadius(x, y);
    // Short turn on the platform: straight there. Otherwise walk the ring (never the pool).
    if (std::fabs(turn) <= 30.0f * LP::DEG && std::min(r0, r1) * std::cos(std::fabs(turn) * 0.5f) > LP::MaxInner(from, turn) + 0.5f)
        return true;
    float const step = std::copysign(std::min(std::fabs(turn), 30.0f * LP::DEG), turn);
    LP::RingPoint(from + step, LP::MaxInner(from, step) + 4.0f, x, y);
    z = PlatformZ(bot, x, y);
    return true;
}

bool Serpentshrine::GetLurkerAddMove(PlayerbotAI* ai, float& x, float& y, float& z, char const*& reason)
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    // The Spout (and the move beside him before it) and the Whirl step-out come first.
    if (!fight.active || fight.spout || fight.spoutPrep || fight.whirlSoon) return false;
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || bot->IsFalling() || bot->IsJumping()) return false;
    LurkerState const state = GetLurkerState(ai);
    uint32 const now = WorldTimer::getMSTime();
    if (state.addNoSpotUntil && int32(state.addNoSpotUntil - now) > 0) return false;
    bool const tank = PlayerbotAI::IsTank(bot), healer = PlayerbotAI::IsHeal(bot) && !tank;
    float const bx = bot->GetPositionX(), by = bot->GetPositionY();

    // Fifth pass (user): a Guardian on a non-tank -> run round the ring to the main tank
    // so it is picked up there (14:16:38-14:17:07 one Guardian chewed through the ranged
    // for 30 s while the main tank stood elsewhere).
    if (!tank)
    {
        Unit* chaser = nullptr;
        for (Unit* guardian : fight.guardians)
            if (guardian->GetVictim() == bot) { chaser = guardian; break; }
        if (chaser)
        {
            LurkerAddPlan const plan = GetAddPlan(ai, fight);
            Player* main = plan.mainTank ? ResolvePlayer(bot, plan.mainTank) : nullptr;
            if (main && main->IsAlive() && main != bot)
            {
                // Sixth pass: run past the tank, away from the Guardian, onto dry floor.
                // Before: stopped 4 yd from the tank, i.e. in front of the Guardian once it
                // turned to the tank (three Arcing Smash deaths at 16:30:55).
                float px, py;
                LP::KitePastTank(chaser->GetPositionX(), chaser->GetPositionY(), main->GetPositionX(), main->GetPositionY(), px, py);
                float const a = LP::RingAngle(px, py);
                float lo, hi;
                if (LP::DryAt(a, lo, hi))
                    LP::RingPoint(a, std::clamp(LP::RingRadius(px, py), lo + 0.75f, std::max(lo + 0.75f, hi - 0.75f)), px, py);
                float pz;
                if (!DryPlatformSpot(bot, px, py, pz)) { px = main->GetPositionX(); py = main->GetPositionY(); pz = main->GetPositionZ(); }
                if (std::hypot(bx - px, by - py) <= LP::KITE_ARRIVED) return false;
                x = px; y = py; z = pz;
                reason = "kite_guardian_to_tank";
                return true;
            }
        }
    }

    if (tank)
    {
        // Fourth pass: platform tanks swim to their Ambusher pair (submerged or not, until
        // both are dead); released ones come back to the main platform. The main tank holds.
        LurkerAddPlan const plan = GetAddPlan(ai, fight);
        int const pair = PlatformPair(plan, bot);
        if (pair >= 0)
        {
            x = LP::PAIR_TANK_SPOT[pair][0]; y = LP::PAIR_TANK_SPOT[pair][1];
            if (std::hypot(bx - x, by - y) <= LP::PAIR_SPOT_ARRIVED) return false;
            // Already on that platform fighting: generic melee reach keeps it there.
            if (std::hypot(bx - x, by - y) <= 9.0f && bot->GetVictim()) return false;
            z = LP::PLATFORM_Z;
            bot->UpdateAllowedPositionZ(x, y, z);
            reason = "platform_tank_to_pair";
            return true;
        }
        if (BotRingRadius(bot) > LP::RING_MAX_RADIUS && bot != ResolvePlayer(bot, plan.mainTank))
        {
            float const a = BotRingAngle(bot);
            float lo, hi;
            float const r = LP::DryAt(a, lo, hi) ? std::min(hi - 1.0f, lo + 2.0f) : LP::InnerEdge(a) + 6.0f;
            LP::RingPoint(a, r, x, y);
            z = PlatformZ(bot, x, y);
            reason = "platform_tank_return";
            return true;
        }
        // Sixth pass (user, 16:22 pull): the main tank goes to the Guardians instead of waiting
        // for them (Ikpi stood 42-57 s in each submerge, `stay` vetoed reach melee). A loose
        // Guardian (not on it) first, the one on a non-tank before the others (LooseGuardian);
        // while all are still walking in, it meets the nearest at its path end.
        Player* main = plan.mainTank ? ResolvePlayer(bot, plan.mainTank) : nullptr;
        if (bot == main && fight.submerged && !(bot == fight.bossTank && LP::TankReturnDue(fight.msSubmerged)))
        {
            if (Unit* loose = LooseGuardian(bot, fight, main, 200.0f))
            {
                if (sServerFacade.GetDistance2d(bot, loose) <= LP::MAIN_PICKUP_REACH + loose->GetCombatReach()) return false;
                x = loose->GetPositionX(); y = loose->GetPositionY(); z = loose->GetPositionZ();
                reason = "main_tank_pickup";
                return true;
            }
            if (fight.guardians.empty() && !fight.walkingGuardians.empty())
            {
                int slot = -1;
                float best = 1e9f;
                for (Unit* guardian : fight.walkingGuardians)
                {
                    int const g = LP::GuardianSlot(guardian->GetPositionX(), guardian->GetPositionY());
                    float const d = LP::RingTravel(bx, by, LP::GUARDIAN_END[g][0], LP::GUARDIAN_END[g][1]);
                    if (d < best) { best = d; slot = g; }
                }
                if (slot >= 0)
                {
                    LP::PickupSpot(slot, x, y);
                    if (std::hypot(bx - x, by - y) <= 3.0f) return false;
                    z = PlatformZ(bot, x, y);
                    reason = "main_tank_meet_guardian";
                    return true;
                }
            }
        }
        return false;
    }

    if (healer)
    {
        if (!fight.submerged) return false;
        // Between two pickup spots, on dry floor (third pass: the inner lip is shallow
        // scalding water): both tanks in reach, clear of the Guardians.
        float const center = LP::HealerSubmergeAngle(HealerIndex(bot));
        float cx, cy, clo = 0.0f, chi = 0.0f;
        LP::RingPoint(center, LP::DryAt(center, clo, chi) ? clo + 1.5f : LP::InnerEdge(center) + 3.0f, cx, cy);
        bool const atSpot = std::hypot(bx - cx, by - cy) <= 9.0f && !NearGuardian(fight, bx, by) && !InHighLiquid(bot) &&
            !WetAt(bot, bx, by, bot->GetPositionZ());
        if (atSpot) return false;
        float bestTravel = 1e9f;
        bool found = false;
        for (int k = 0; k < 13 && !found; ++k)
            for (int side : { 1, -1 })
            {
                float const a = center + side * k * 4.0f * LP::DEG;
                float lo, hi;
                if (!LP::DryAt(a, lo, hi)) continue;
                for (float depth : { 0.75f, 2.25f, 3.75f })
                {
                    if (lo + depth > hi - 0.5f) continue;
                    float px, py, pz;
                    LP::RingPoint(a, lo + depth, px, py);
                    if (NearGuardian(fight, px, py) || LurkerClearance(ai, px, py, LP::PLATFORM_Z) < 4.0f) continue;
                    if (!DryPlatformSpot(bot, px, py, pz)) continue;
                    float const travel = LP::RingTravel(bx, by, px, py);
                    if (travel < bestTravel) { bestTravel = travel; x = px; y = py; z = pz; found = true; }
                }
            }
        if (!found) return false;
        reason = "healer_submerge_spot";
        return true;
    }

    if (!ai->IsRanged(bot))
    {
        // Sixth pass (user): Arcing Smash (82 degree cone, 10 yd) hit melee standing in front
        // of the Guardians (Jedut 31 hits, Ikpi 19, Poison killed at 16:30:55). Melee on a
        // tanked Guardian stand behind it, outside every Guardian's front arc.
        Unit* melee = GetLurkerTarget(ai);
        if (melee && melee->GetEntry() == LP::NPC_GUARDIAN && melee->GetVictim() && melee->GetVictim() != bot)
        {
            auto exposed = [&](float px, float py)
            {
                for (Unit* guardian : fight.guardians)
                {
                    if (guardian->GetVictim() == bot) continue;
                    float const gx = guardian->GetPositionX(), gy = guardian->GetPositionY();
                    if (std::hypot(px - gx, py - gy) > LP::ARCING_SMASH_RANGE + guardian->GetCombatReach() + 1.5f) continue;
                    float const bearing = std::atan2(py - gy, px - gx);
                    if (guardian == melee ? !LP::BehindOk(guardian->GetOrientation(), bearing) :
                        LP::InFrontArc(guardian->GetOrientation(), bearing, LP::ARCING_SMASH_HALF + 15.0f * LP::DEG)) return true;
                }
                return false;
            };
            if (!exposed(bx, by)) return false;
            float const facing = melee->GetOrientation();
            float const side = (bot->GetObjectGuid().GetCounter() & 1) ? 1.0f : -1.0f;
            float const reach = std::max(1.5f, melee->GetCombatReach() + 0.5f);
            for (float offset : { LP::BEHIND_SPOT, LP::PI, LP::BEHIND_SPOT - 25.0f * LP::DEG, -LP::BEHIND_SPOT, LP::BEHIND_SPOT - 50.0f * LP::DEG })
            {
                float const a = facing + side * offset;
                float px = melee->GetPositionX() + std::cos(a) * reach, py = melee->GetPositionY() + std::sin(a) * reach, pz;
                if (exposed(px, py) || !DryPlatformSpot(bot, px, py, pz)) continue;
                x = px; y = py; z = pz;
                reason = "melee_behind_guardian";
                return true;
            }
            return false;
        }
        // Melee waiting for the main tank to pick the Guardians up: stand beside it,
        // out of the Guardians' path (fourth pass: they all come to the main tank).
        if (!fight.submerged || melee) return false;
        LurkerAddPlan const plan = GetAddPlan(ai, fight);
        Player* main = plan.mainTank ? ResolvePlayer(bot, plan.mainTank) : nullptr;
        if (!main) return false;
        float const side = (bot->GetObjectGuid().GetCounter() & 1) ? 1.0f : -1.0f;
        float const ma = LP::RingAngle(main->GetPositionX(), main->GetPositionY());
        float const mr = std::max(LP::RingRadius(main->GetPositionX(), main->GetPositionY()), LP::InnerEdge(ma) + 3.0f);
        LP::RingPoint(ma + side * (6.0f / std::max(mr, 8.0f)), mr, x, y);
        if (std::hypot(bx - x, by - y) <= 4.0f) return false;
        z = PlatformZ(bot, x, y);
        reason = "melee_wait_for_tank";
        return true;
    }

    // Ranged DPS: on the platform 16-28 yd from the shared Ambusher, in sight of it,
    // clear of the Guardians (Alesthis died to Arcing Smash at 10:27:25).
    Unit* target = GetLurkerTarget(ai);
    if (!target) return false;
    // Fifth pass (user): leftover Guardians out of range or sight -> move round the ring to
    // a dry spot that can shoot them (outside the Whirl while he is up), instead of standing.
    if (target->GetEntry() == LP::NPC_GUARDIAN)
    {
        float const gx = target->GetPositionX(), gy = target->GetPositionY();
        float const d = std::hypot(bx - gx, by - gy);
        if (LP::RangedGuardianSpotOk(d) && !InHighLiquid(bot) && !WetAt(bot, bx, by, bot->GetPositionZ()) &&
            bot->IsWithinLOSInMap(target)) return false;
        float const center = LP::RingAngle(gx, gy);
        struct GSpot { float x, y, score; };
        std::vector<GSpot> gspots;
        for (int k = 0; k <= 12; ++k)
            for (int side : { 1, -1 })
            {
                if (k == 0 && side < 0) continue;
                float const a = center + side * k * 6.0f * LP::DEG;
                float lo, hi;
                bool const band = fight.submerged ? LP::DryAt(a, lo, hi) : LP::OuterSupportBand(a, lo, hi);
                if (!band) continue;
                if (fight.submerged) { lo += 0.75f; hi -= 0.75f; }
                for (float r = lo; r <= hi + 0.01f; r += 2.0f)
                {
                    float px, py;
                    LP::RingPoint(a, r, px, py);
                    float const distance = std::hypot(px - gx, py - gy);
                    if (!LP::RangedGuardianSpotOk(distance) || NearGuardian(fight, px, py)) continue;
                    if (LurkerClearance(ai, px, py, LP::PLATFORM_Z) < LP::ADD_SPOT_SPACING) continue;
                    gspots.push_back({ px, py, std::fabs(distance - LP::RANGED_GUARDIAN_PREFERRED) + LP::RingTravel(bx, by, px, py) * 0.3f });
                }
            }
        std::sort(gspots.begin(), gspots.end(), [](GSpot const& a, GSpot const& b) { return a.score < b.score; });
        int tried = 0;
        for (GSpot const& spot : gspots)
        {
            if (++tried > 12) break;
            float pz;
            if (!DryPlatformSpot(bot, spot.x, spot.y, pz)) continue;
            if (!target->IsWithinLOS(spot.x, spot.y, pz + 1.5f, true)) continue;
            x = spot.x; y = spot.y; z = pz;
            reason = "ranged_guardian_spot";
            return true;
        }
        return false;
    }
    if (target->GetEntry() != LP::NPC_AMBUSHER) return false;
    float const ax = target->GetPositionX(), ay = target->GetPositionY();
    float const now2d = std::hypot(bx - ax, by - ay);
    if (LP::AmbusherSpotOk(now2d) && BotRingRadius(bot) <= LP::RING_MAX_RADIUS && !InHighLiquid(bot) &&
        !WetAt(bot, bx, by, bot->GetPositionZ()) && !InGuardianCleave(fight, bx, by) && bot->IsWithinLOSInMap(target)) return false;
    float const center = LP::RingAngle(ax, ay);
    struct Spot { float x, y, score; };
    std::vector<Spot> spots;
    for (int k = 0; k <= 12; ++k)
        for (int side : { 1, -1 })
        {
            if (k == 0 && side < 0) continue;
            float const a = center + side * k * 4.0f * LP::DEG;
            for (float inset : { 1.5f, 4.0f, 7.0f, 10.0f })
            {
                float px, py;
                LP::RingPoint(a, LP::OuterEdge(a) - inset, px, py);
                float const distance = std::hypot(px - ax, py - ay);
                if (!LP::AmbusherSpotOk(distance) || InGuardianCleave(fight, px, py)) continue;
                float const clearance = LurkerClearance(ai, px, py, LP::PLATFORM_Z);
                float const crowding = std::max(0.f, LP::ADD_SPOT_SPACING - clearance);
                spots.push_back({ px, py, LP::AmbusherSpotScore(distance, LP::RingTravel(bx, by, px, py)) + 4.f * crowding });
            }
        }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score < b.score; });
    for (Spot const& spot : spots)
    {
        float pz;
        if (!DryPlatformSpot(bot, spot.x, spot.y, pz)) continue;
        if (!target->IsWithinLOS(spot.x, spot.y, pz + 1.5f, true)) continue;
        x = spot.x; y = spot.y; z = pz;
        reason = "ranged_ambusher_spot";
        return true;
    }
    return false;
}

bool Serpentshrine::LurkerNeedsAddMove(PlayerbotAI* ai)
{
    float x, y, z;
    char const* reason = "";
    return GetLurkerAddMove(ai, x, y, z, reason);
}

bool Serpentshrine::GetLurkerTankSpot(PlayerbotAI* ai, float& x, float& y, float& z)
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    if (!fight.active) return false;
    Player* bot = ai->GetBot();
    LurkerState state = GetLurkerState(ai);
    if (state.tankSpotKnown) { x = state.tankX; y = state.tankY; z = state.tankZ; return true; }
    float best = 1e9f;
    for (int k = 0; k < 72; ++k)
    {
        float const angle = (k * 5.0f + 2.5f) * LP::DEG;
        float lo, hi;
        if (!LP::BossTankBand(angle, lo, hi)) continue;
        float px, py;
        LP::RingPoint(angle, (lo + hi) * 0.5f, px, py);
        float const travel = LP::RingTravel(bot->GetPositionX(), bot->GetPositionY(), px, py);
        if (travel >= best) continue;
        float const pz = bot->GetTerrain()->GetHeightStatic(px, py, LP::PLATFORM_Z + 2.0f, true, 6.0f);
        if (!std::isfinite(pz) || std::fabs(pz - LP::PLATFORM_Z) > 2.5f ||
            bot->GetTerrain()->IsSwimmable(px, py, pz + 0.5f, 1.5f) ||
            !fight.boss->IsWithinLOS(px, py, pz + 1.5f, true)) continue;
        best = travel;
        x = px; y = py; z = pz;
    }
    if (best == 1e9f) return false;
    state.tankSpotKnown = true;
    state.tankX = x; state.tankY = y; state.tankZ = z;
    SetLurkerState(ai, state);
    return true;
}

bool Serpentshrine::LurkerTankNeedsReturn(PlayerbotAI* ai)
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    Player* bot = ai->GetBot();
    if (!fight.active || fight.spout || bot != fight.bossTank || (fight.submerged && !LP::TankReturnDue(fight.msSubmerged))) return false;
    if (!bot->IsAlive() || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || bot->IsFalling() || bot->IsJumping()) return false;
    float x, y, z;
    if (!GetLurkerTankSpot(ai, x, y, z)) return false;
    float const distance = std::hypot(bot->GetPositionX() - x, bot->GetPositionY() - y);
    return distance > 0.75f || (BotRingRadius(bot) > LP::BOSS_TANK_MAX_RADIUS && distance > 0.35f);
}

namespace
{
    // Support (ranged / healers) keep the Geyser spacing; melee and tanks only the band.
    bool LurkerSupportRole(PlayerbotAI* ai, Player* bot)
    {
        return !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
    }
    // Third pass: support on the dry floor OUT of the Whirl (26.5 yd+), melee / tanks on
    // the dry floor inside his reach; nobody stands in the (scalding) water.
    bool BotInBand(PlayerbotAI* ai, Player* bot, bool bossTank)
    {
        float const a = BotRingAngle(bot), r = BotRingRadius(bot);
        // Fourth pass: the boss tank stays close enough that the Whirl knock-back lands in reach (wet or not).
        if (bossTank)
        {
            float lo, hi;
            return LP::BossTankBand(a, lo, hi) && r >= lo - 0.75f && r <= hi + 0.75f;
        }
        bool const band = LurkerSupportRole(ai, bot) ? LP::InOuterSupportBand(a, r) : LP::InMeleeBand(a, r);
        return band && !WetAt(bot, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
    }
}

bool Serpentshrine::LurkerNeedsPosition(PlayerbotAI* ai)
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    // The pre-Spout move beside him and the Whirl step-out own positioning in their windows.
    if (!fight.active || fight.submerged || fight.spout || fight.spoutPrep || fight.whirlSoon) return false;
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || bot->IsFalling() || bot->IsJumping()) return false;
    LurkerState const state = GetLurkerState(ai);
    if (state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0) return false;
    bool const bossTank = bot == fight.bossTank;
    if (bossTank && state.tankSpotKnown) return false;  // the dedicated tank action owns this route
    bool const inBand = BotInBand(ai, bot, bossTank);
    bool const wet = InHighLiquid(bot) || (!bossTank && WetAt(bot, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()));
    bool const settled = fight.bossTank && fight.boss->GetVictim() == fight.bossTank;
    if (!LurkerSupportRole(ai, bot))
    {
        // Tanks / melee: out of the water at once; onto the band once he is tanked.
        if (sServerFacade.GetDistance2d(bot, fight.boss) > LP::BOSS_COMBAT_REACH + 10.0f) return false;
        return wet || (settled && !inBand);
    }
    // Ranged killing Ambushers stand on the outer edge (lurker add); a Guardian they cannot
    // shoot from here is also reached by "lurker add" (fifth pass).
    if (Unit* target = GetLurkerTarget(ai))
    {
        if (target->GetEntry() == LP::NPC_AMBUSHER) return false;
        if (target->GetEntry() == LP::NPC_GUARDIAN && !PlayerbotAI::IsHeal(bot) &&
            (!LP::RangedGuardianSpotOk(sServerFacade.GetDistance2d(bot, target)) || !bot->IsWithinLOSInMap(target))) return false;
    }
    if (wet) return true;
    float const nearest = LurkerClearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
    if (LP::SupportNeedsMove(inBand, nearest, settled)) return true;
    if (!settled) return false;
    if (!PlayerbotAI::IsHeal(bot)) return !bot->IsWithinLOSInMap(fight.boss);
    return sServerFacade.GetDistance2d(bot, fight.bossTank) > LP::HEAL_RANGE || !bot->IsWithinLOSInMap(fight.bossTank);
}

bool Serpentshrine::GetLurkerPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    if (!LurkerNeedsPosition(ai)) return false;
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    Player* bot = ai->GetBot();
    Unit* boss = fight.boss;
    Player* tank = fight.bossTank;
    bool const healer = PlayerbotAI::IsHeal(bot);
    bool const support = LurkerSupportRole(ai, bot);
    bool const bossTank = bot == fight.bossTank;
    float const own = BotRingAngle(bot);
    struct Spot { float x, y, score; };
    std::vector<Spot> spots;
    for (float window : { 25.0f, 70.0f, 180.0f })
    {
        for (int step = 0; step < 72; ++step)
        {
            float const angle = step * 5.0f * LP::DEG + 2.5f * LP::DEG;
            // Melee / tanks: in from where they stand (widen only if that side is all water).
            if (!support && std::fabs(LP::SignedDiff(angle, own)) > window * LP::DEG) continue;
            float lo, hi;
            if (!(bossTank ? LP::BossTankBand(angle, lo, hi) : support ? LP::OuterSupportBand(angle, lo, hi) : LP::MeleeBand(angle, lo, hi))) continue;
            for (float depth : { 0.0f, 1.5f, 3.0f, 4.5f })
            {
                float const radius = lo + depth;
                if (radius > hi + 0.01f) continue;
                float px, py;
                LP::RingPoint(angle, radius, px, py);
                if (healer && tank && std::hypot(px - tank->GetPositionX(), py - tank->GetPositionY()) > LP::HEAL_RANGE - 2.0f) continue;
                float const clearance = LurkerClearance(ai, px, py, LP::PLATFORM_Z);
                if (support ? !LP::SupportSpotValid(true, clearance) : clearance < 2.5f) continue;
                float const travel = LP::RingTravel(bot->GetPositionX(), bot->GetPositionY(), px, py);
                // Prefer his sides and back (second pass): the next Spout starts where he faces.
                float const front = std::fabs(LP::SignedDiff(angle, boss->GetOrientation())) < LP::PREP_SIDE ? 25.0f : 0.0f;
                spots.push_back({ px, py, support ? LP::SupportScore(clearance, depth, travel) - front : -travel - depth - front });
            }
        }
        if (support || !spots.empty()) break;
    }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    uint32 validated = 0;
    for (Spot const& spot : spots)
    {
        if (++validated > 20) break;
        // Dry platform floor only (the shallow lip scalds too); the boss tank takes the lip.
        float pz;
        if (bossTank)
        {
            pz = PlatformZ(bot, spot.x, spot.y);
            if (bot->GetTerrain()->IsSwimmable(spot.x, spot.y, pz + 0.5f, 1.5f)) continue;
        }
        else if (!DryPlatformSpot(bot, spot.x, spot.y, pz)) continue;
        if (!boss->IsWithinLOS(spot.x, spot.y, pz + 1.5f, true)) continue;
        if (healer && tank && !tank->IsWithinLOS(spot.x, spot.y, pz + 1.0f, true)) continue;
        x = spot.x; y = spot.y; z = pz;
        return true;
    }
    return false;
}

bool Serpentshrine::LurkerAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!spell) return true;
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    if (!fight.active) return true;
    Player* bot = ai->GetBot();
    // A cast bar now would root the bot in the beam's path (ring run or water).
    if ((fight.spout || fight.spoutPrep || fight.whirlSoon) && !InHighLiquid(bot))
    {
        float castS = GetSpellCastTime(spell, bot) / 1000.0f;
        if (IsChanneledSpell(spell) && GetSpellDuration(spell) > 0) castS = std::max(castS, GetSpellDuration(spell) / 1000.0f);
        if (castS > 0.0f && ((fight.spout && LurkerNeedsWaterMove(ai)) || RingCastBlocked(ai, fight, GetLurkerState(ai), castS)))
            return false;
    }
    if (IsPositiveSpell(spell, bot, target)) return true;
    // Seventh pass: no Rain of Fire / Blizzard / Hurricane / Volley while an Ambusher lives.
    {
        bool persistentArea = false;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            persistentArea = persistentArea || spell->Effect[i] == SPELL_EFFECT_PERSISTENT_AREA_AURA;
        int alive = 0;
        for (Unit* ambusher : fight.ambushers) alive += ambusher && ambusher->IsAlive() ? 1 : 0;
        if (LP::GroundChannelRefused(IsChanneledSpell(spell), persistentArea, alive)) return false;
    }
    if (target && (target == fight.boss || IsLurkerAdd(target))) return LurkerAllowsAttack(ai, target);
    return true;
}

namespace
{
    constexpr uint32 MOROGRIM = 21213, TIDEWALKER_LURKER = 21920, WATER_GLOBULE = 21913;
    constexpr uint32 TIDAL_WAVE = 37730, EARTHQUAKE = 37764;
    constexpr uint32 CHAIN_HEAL = 1064, CONSECRATION = 26573, SEED_OF_CORRUPTION = 27243;
    constexpr uint32 RAIN_OF_FIRE = 5740, HELLFIRE = 1949, HURRICANE = 16914;
    constexpr uint32 EARTH_SHOCK_ROOT = 8042, FROST_SHOCK_ROOT = 8056; // 2026-11-30: double-threat shocks
    constexpr uint32 GRAVE_SPELLS[] = {37850, 38023, 38024, 38025};
    constexpr float MOROGRIM_X = 370.829f, MOROGRIM_Y = -723.939f;
    constexpr float TIDAL_WAVE_ARC = 2.0f * M_PI_F / 3.0f; // spell_cone 37730
    constexpr float GLOBULE_BUFFER = 12.0f; // the local script triggers contact inside 5 yards
    constexpr float MIN_ROOM_X = 309.0f, MAX_ROOM_X = 449.0f; // inside the boss leash

    bool InWateryGrave(Unit* unit)
    {
        for (uint32 id : GRAVE_SPELLS)
            if (unit->HasAura(id)) return true;
        return false;
    }

    bool NearWateryGrave(Unit* unit)
    {
        for (uint32 id : GRAVE_SPELLS)
            if (auto const* grave = sSpellMgr.GetSpellTargetPosition(id))
                if (Distance3d(unit, grave->target_X, grave->target_Y, grave->target_Z) < 8.0f) return true;
        return false;
    }

    bool TankAvailable(Player* tank)
    {
        return tank && tank->IsAlive() && !InWateryGrave(tank) && !tank->IsCrowdControlled();
    }

    bool UseMorogrimRetreatArea(MorogrimEncounter const& fight)
    {
        return fight.retreat && (!sPlayerbotAIConfig.morogrimSpotSet[MorogrimPolicy::BOSS_TANK] ||
            sPlayerbotAIConfig.morogrimSpot[MorogrimPolicy::BOSS_TANK][0] < 415.0f);
    }

    // Re-elect from available bots, independently of group iteration order. An incapacitated
    // healer cannot reserve a job. Prefer immediate tank coverage, then a Lifebloom druid.
    bool InMorogrimHealReach(Player* healer, Unit* target)
    {
        // The generic search radius defaults to 125 yd. A healing station needs actual cast range.
        return healer->IsWithinDistInMap(target, 36.0f) && HealCoordination::InHealReach(healer, target);
    }

    bool MorogrimTankHealStack(MorogrimEncounter const& fight, float& x, float& y, float& z)
    {
        namespace MP = MorogrimPolicy;
        if ((!fight.tankHealer && !fight.tankBackup) || !fight.mainTank || !fight.dpsEverOpened ||
            UseMorogrimRetreatArea(fight))
            return false;
        if (sPlayerbotAIConfig.morogrimSpotSet[MP::ADD_TANK])
        {
            float const* addSpot = sPlayerbotAIConfig.morogrimSpot[MP::ADD_TANK];
            x = addSpot[0];
            y = addSpot[1];
            z = addSpot[2];
        }
        else if (sPlayerbotAIConfig.morogrimSpotSet[MP::RANGED])
        {
            float const* ranged = sPlayerbotAIConfig.morogrimSpot[MP::RANGED];
            x = ranged[0] - MP::TANK_HEAL_STACK_OFFSET_X;
            y = ranged[1];
            z = ranged[2];
        }
        else
            return false;
        return Distance3d(fight.mainTank, x, y, z) <= 35.5f &&
            fight.boss->GetMap()->IsInLineOfSight(x, y, z + 2.0f, fight.mainTank->GetPositionX(),
                fight.mainTank->GetPositionY(), fight.mainTank->GetPositionZ() + 2.0f, true);
    }

    void PlanMorogrimHeals(Player* bot, MorogrimEncounter const& fight, MorogrimState& state, uint32 now)
    {
        std::vector<Player*> healers, patients;
        auto& graves = state.recentGraves;
        graves.erase(std::remove_if(graves.begin(), graves.end(), [now](auto const& grave)
            { return WorldTimer::getMSTimeDiff(grave.second, now) >= 5500; }), graves.end());
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* p = ref->getSource();
            if (!Living(bot, p) || p->GetMap() != bot->GetMap() || !p->IsWithinDistInMap(fight.boss, 120.0f)) continue;
            if (!fight.retreat && p != fight.mainTank)
            {
                auto seen = std::find_if(graves.begin(), graves.end(), [p](auto const& grave)
                    { return grave.first == p->GetObjectGuid(); });
                if (InWateryGrave(p))
                {
                    if (seen == graves.end()) graves.emplace_back(p->GetObjectGuid(), now);
                    else seen->second = now;
                    patients.push_back(p); // move into range before release, even at full health
                }
                else if (seen != graves.end() && p->GetHealthPercent() < 95.0f)
                    patients.push_back(p);
            }
            if (p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer() && PlayerbotAI::IsHeal(p, true) &&
                !PlayerbotAI::IsTank(p) && TankAvailable(p) && !p->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SILENCED) &&
                p->GetPower(POWER_MANA) >= 220)
                healers.push_back(p);
        }
        state.tankHealer = state.tankBackup = false;
        state.gravePatient.Clear();
        if (healers.empty() || !fight.mainTank) return;
        auto rank = [&](Player* p)
        {
            bool const covers = InMorogrimHealReach(p, fight.mainTank);
            return std::make_tuple(!covers, !p->HasSpell(33763), p->GetObjectGuid());
        };
        auto anchor = std::min_element(healers.begin(), healers.end(), [&](Player* a, Player* b){ return rank(a) < rank(b); });
        state.tankHealer = *anchor == bot;
        unsigned const slots = MorogrimPolicy::GraveHealers(healers.size());
        if (state.tankHealer || !slots) return;
        healers.erase(anchor);
        if (healers.size() > slots)
        {
            auto backupRank = [&](Player* p)
            {
                return std::make_tuple(!InMorogrimHealReach(p, fight.mainTank), p->getClass() != CLASS_PALADIN, p->GetObjectGuid());
            };
            auto backup = std::min_element(healers.begin(), healers.end(), [&](Player* a, Player* b){ return backupRank(a) < backupRank(b); });
            state.tankBackup = *backup == bot;
            if (state.tankBackup) return;
            healers.erase(backup);
        }
        if (patients.empty()) return;
        auto byGuid = [](Player* a, Player* b){ return a->GetObjectGuid() < b->GetObjectGuid(); };
        std::sort(healers.begin(), healers.end(), byGuid);
        auto self = std::find(healers.begin(), healers.end(), bot);
        size_t const index = self - healers.begin();
        if (index >= slots) return;
        std::sort(patients.begin(), patients.end(), byGuid);
        Player* worst = nullptr;
        for (size_t i = index; i < patients.size(); i += slots)
            if (!worst || patients[i]->GetHealthPercent() < worst->GetHealthPercent()) worst = patients[i];
        if (worst) state.gravePatient = worst->GetObjectGuid();
    }

    int MurlocLane(Unit* add)
    {
        float x, y, z;
        static_cast<Creature*>(add)->GetRespawnCoord(x, y, z);
        return x < MOROGRIM_X ? 0 : 1;
    }

    bool ControlledMurloc(Player* bot, Unit* add)
    {
        return PossibleAttackTargetsValue::HasBreakableCC(add, bot) || sServerFacade.IsFeared(add);
    }

    bool MorogrimLooseOnNonTank(MorogrimEncounter const& fight, Unit* add)
    {
        Unit* victim = add->GetVictim();
        return victim && victim->IsAlive() && victim != fight.mainTank && victim != fight.collector &&
            victim != fight.rounder && victim != fight.addTanks[0] && victim != fight.addTanks[1] &&
            (!victim->IsPlayer() || !PlayerbotAI::IsTank(static_cast<Player*>(victim)));
    }

    bool MorogrimTankHealer(Player* player)
    {
        PlayerbotAI* ai = player->GetPlayerbotAI();
        if (!ai || !PlayerbotAI::IsHeal(player)) return false;
        auto const state = ai->GetAiObjectContext()->GetValue<MorogrimState>("morogrim state")->Get();
        return state.tankHealer || state.tankBackup;
    }

    void PlanMorogrimRounder(Player* bot, MorogrimEncounter& fight, MorogrimState& state)
    {
        namespace MP = MorogrimPolicy;
        if (bot != fight.rounder || !TankAvailable(fight.collector) || UseMorogrimRetreatArea(fight)) return;
        bool const incoming = fight.quake || std::any_of(fight.murlocs.begin(), fight.murlocs.end(), [&](Unit* add)
        {
            return MurlocLane(add) == 0 && (!add->GetVictim() || MorogrimLooseOnNonTank(fight, add)) &&
                !ControlledMurloc(bot, add);
        });
        bool pickup = false;
        Unit* rescue = nullptr;
        float bestRescue = -1000.0f;
        for (Unit* add : fight.murlocs)
        {
            if (ControlledMurloc(bot, add)) continue;
            bool const north = MurlocLane(add) == 0;
            bool const loose = MorogrimLooseOnNonTank(fight, add);
            if (add->GetVictim() == bot && add->getThreatManager().getThreat(bot) > 0.0f)
                pickup = true;
            if (!loose || !MorogrimAddInRoom(add)) continue;
            // Fall across to the south if the north wave is already covered by a tank.
            if (!MP::RounderCanRescue(state.rounderDelivered, incoming, north, add->GetPositionX() >= MP::NORTH_BYPASS_X))
                continue;
            auto* victim = add->GetVictim()->GetBeneficiaryPlayer();
            float const distance = bot->GetDistance(add);
            float const score = (victim && MorogrimTankHealer(victim) ? 100.0f : 0.0f) - distance;
            if (score > bestRescue || add->GetObjectGuid() == state.rounderRescue)
            {
                rescue = add;
                bestRescue = add->GetObjectGuid() == state.rounderRescue ? 1000.0f : score;
            }
        }
        float const distance = bot->GetDistance(fight.collector);
        if (distance <= MP::ROUNDER_BRING && (state.rounderReturning || pickup))
        {
            state.rounderDelivered = true;
            state.rounderReturning = false;
        }
        if (!fight.quake && fight.murlocs.empty())
            state.rounderDelivered = false;
        if (state.rounderRescue && (!rescue || rescue->GetObjectGuid() != state.rounderRescue) &&
            state.rounderDelivered && distance > MP::ROUNDER_BRING)
            state.rounderReturning = true;
        auto const plan = MP::Rounder(incoming, rescue != nullptr, state.rounderReturning,
            state.rounderDelivered, pickup, distance);
        fight.rounderReturning = state.rounderReturning = plan == MP::RounderPlan::Bring;
        fight.rounderIntercept = plan == MP::RounderPlan::Intercept;
        fight.rounderRescue = plan == MP::RounderPlan::Chase ? rescue : nullptr;
        state.rounderRescue = fight.rounderRescue && state.rounderDelivered ? rescue->GetObjectGuid() : ObjectGuid();
    }

    float TidalWaveRange();

    // 2026-12-03: inside Morogrim's Tidal Wave cone (front 120 deg, spell range + 2 yd).
    bool InMorogrimFront(MorogrimEncounter const& fight, Unit* unit)
    {
        return fight.boss && unit && fight.boss->HasInArc(unit, TIDAL_WAVE_ARC) &&
            sServerFacade.GetDistance2d(unit, fight.boss) < TidalWaveRange();
    }

    bool MurlocSecured(MorogrimEncounter const& fight, Unit* add)
    {
        if (add->GetEntry() != TIDEWALKER_LURKER || add->GetSpawnerGuid() != fight.boss->GetObjectGuid()) return false;
        Unit* victim = add->GetVictim();
        if (!victim || !victim->IsAlive()) return false;
        bool tank = victim == fight.mainTank || victim == fight.addTanks[0] || victim == fight.addTanks[1];
        // 2026-11-30 (11:20): with a murloc tank, only murlocs on it count as held (no DPS until
        // the prot paladin has them); the rounder / boss tank stand in only while it is unavailable.
        if (fight.collector)
        {
            // A redirected murloc can select the collector while still running in from the south.
            if (TankAvailable(fight.collector) && !add->IsWithinDistInMap(fight.collector, MorogrimPolicy::COLLECTOR_REACH))
                return false;
            tank = victim == (TankAvailable(fight.collector) ? fight.collector :
                TankAvailable(fight.rounder) ? fight.rounder : fight.mainTank);
            // 2026-11-30 (11:40 review): the rounder standing on the murloc tank counts too.
            if (!tank && victim == fight.rounder && TankAvailable(fight.rounder) && TankAvailable(fight.collector) &&
                MorogrimPolicy::RounderAtCollector(fight.rounder->GetDistance(fight.collector)))
                tank = true;
        }
        // Before (2026-12-03): no position rule; a murloc held in front of the boss counted too.
        // return tank && add->getThreatManager().getThreat(victim) >= MorogrimPolicy::ADD_THREAT &&
        //     !InWateryGrave(victim) && !victim->IsCrowdControlled();
        // 2026-12-03: the fight is built around every add being brought behind the boss; mages and
        // warlocks only start on a murloc once it is there with tank threat.
        return tank && add->getThreatManager().getThreat(victim) >= MorogrimPolicy::ADD_THREAT &&
            !InWateryGrave(victim) && !victim->IsCrowdControlled() &&
            MorogrimPolicy::MurlocGatheredBehind(InMorogrimFront(fight, add), victim == fight.mainTank);
    }

    Player* AssignedMurlocTank(MorogrimEncounter const& fight, Unit* add)
    {
        if (fight.collector) // 2026-11-30 (11:20): every murloc belongs to the murloc tank
            return TankAvailable(fight.collector) ? fight.collector : TankAvailable(fight.rounder) ? fight.rounder : fight.mainTank;
        int const lane = MurlocLane(add);
        if (TankAvailable(fight.addTanks[lane])) return fight.addTanks[lane];
        if (TankAvailable(fight.addTanks[1 - lane])) return fight.addTanks[1 - lane];
        return fight.mainTank;
    }

    float GlobuleClearance(MorogrimEncounter const& fight, float x, float y, float z)
    {
        float distance = 60.0f;
        for (Unit* globule : fight.globules)
            distance = std::min(distance, Distance3d(globule, x, y, z));
        return distance;
    }

    float TidalWaveRange()
    {
        SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(TIDAL_WAVE);
        float const radius = spell ? GetSpellRadius(sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[0])) : 0.0f;
        return radius > 0.0f ? radius + 2.0f : 32.0f;
    }

    bool IsMorogrimTauntTarget(MorogrimEncounter const& fight, Player* bot, Unit* target)
    {
        if (target == fight.boss) return bot == fight.mainTank;
        bool const murloc = std::find(fight.murlocs.begin(), fight.murlocs.end(), target) != fight.murlocs.end();
        // 2026-11-30 (11:20): the rounder taunts murlocs loose on non-tanks (not those already on a tank).
        if (murloc && fight.rounder && bot == fight.rounder && TankAvailable(fight.collector) && !ControlledMurloc(bot, target))
        {
            return !fight.rounderReturning && MorogrimLooseOnNonTank(fight, target) &&
                (!fight.rounderIntercept || (MurlocLane(target) == 0 && bot->CanReachWithMeleeAttack(target)));
        }
        if (murloc && bot == fight.collector && TankAvailable(fight.rounder) && !MorogrimLooseOnNonTank(fight, target))
            return false;
        return murloc && AssignedMurlocTank(fight, target) == bot && !MurlocSecured(fight, target) && !ControlledMurloc(bot, target);
    }

    // 2026-11-30: the boss, his murlocs and globules. Anything else (a Tidewalker patrol that
    // walked into the fight) is not Morogrim's to gate.
    bool IsMorogrimUnit(MorogrimEncounter const& fight, Unit* unit)
    {
        return unit && (unit == fight.boss || unit->GetEntry() == WATER_GLOBULE ||
            std::find(fight.murlocs.begin(), fight.murlocs.end(), unit) != fight.murlocs.end());
    }

    // 2026-11-30: in-combat mobs that are not Morogrim's summons and fight the group near him
    // (the 08:58:50 pull dragged a Tidewalker patrol of 2 Warriors, 3 Harpooners and a Depth-Seer in).
    std::vector<Unit*> MorogrimForeignAdds(PlayerbotAI* ai, MorogrimEncounter const& fight)
    {
        std::vector<Unit*> out;
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        if (!fight.boss || !group) return out;
        auto const attackers = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
        for (ObjectGuid const& guid : attackers)
        {
            Unit* unit = Resolve(ai, guid);
            if (!unit || !unit->IsCreature() || !unit->IsAlive() || IsMorogrimUnit(fight, unit) ||
                unit->GetSpawnerGuid() == fight.boss->GetObjectGuid() || unit->GetMap() != bot->GetMap() ||
                !unit->IsInCombat() || !bot->CanAttack(unit) || !unit->IsWithinDistInMap(fight.boss, 70.0f))
                continue;
            Unit* victim = unit->GetVictim();
            Player* owner = victim ? victim->GetBeneficiaryPlayer() : nullptr;
            if (!owner || owner->GetGroup() != group) continue;
            out.push_back(unit);
        }
        return out;
    }

    Player* ForeignAddTank(MorogrimEncounter const& fight, Unit* add)
    {
        if (fight.collector) // 2026-11-30 (11:20): patrols go to the rounder, else the murloc tank
            return TankAvailable(fight.rounder) ? fight.rounder : TankAvailable(fight.collector) ? fight.collector : nullptr;
        int const lane = MorogrimPolicy::LaneOfPosition(add->GetPositionX(), MOROGRIM_X);
        if (TankAvailable(fight.addTanks[lane])) return fight.addTanks[lane];
        if (TankAvailable(fight.addTanks[1 - lane])) return fight.addTanks[1 - lane];
        return nullptr;
    }
}

MorogrimEncounter Serpentshrine::GetMorogrimEncounter(PlayerbotAI* ai)
{
    MorogrimEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->GetGroup() || bot->GetMapId() != MAP_SERPENTSHRINE ||
        std::hypot(bot->GetPositionX() - MOROGRIM_X, bot->GetPositionY() - MOROGRIM_Y) > 155.0f)
        return fight;

    auto* value = ai->GetAiObjectContext()->GetValue<MorogrimState>("morogrim state");
    MorogrimState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    Unit* boss = Resolve(ai, state.boss);
    if (!boss && (!state.bossScan || WorldTimer::getMSTimeDiff(state.bossScan, now) >= 1000))
    {
        std::list<Unit*> bosses;
        EntryCheck check(bot, MOROGRIM, MOROGRIM, 155.0f);
        MaNGOS::UnitListSearcher<EntryCheck> searcher(bosses, check);
        Cell::VisitAllObjects(bot, searcher, 155.0f);
        boss = bosses.empty() ? nullptr : bosses.front();
        state.boss = boss ? boss->GetObjectGuid() : ObjectGuid();
        state.bossScan = now;
        value->Set(state);
    }
    if (!boss || boss->GetCombatManager().IsEvadingHome() || !IsGroupEngagedAoeTarget(ai, boss))
    {
        if (state.retreat || state.summonScan)
        {
            state = MorogrimState();
            state.boss = boss ? boss->GetObjectGuid() : ObjectGuid();
            state.bossScan = now;
            value->Set(state);
        }
        return fight;
    }

    fight.boss = boss;
    if (Spell* spell = boss->GetCurrentSpell(CURRENT_GENERIC_SPELL))
        fight.quake = spell->m_spellInfo->Id == EARTHQUAKE && spell->getState() <= SPELL_STATE_DELAYED;
    if (fight.quake != state.sawQuake)
    {
        if (fight.quake)
        {
            state.rounderDelivered = false;
            if (!state.waveSpawnAt || WorldTimer::getMSTimeDiff(state.waveSpawnAt, now) >= 15000)
            {
                state.waveSpawnAt = now;
                state.blessOpenerCasts = 0;
            }
        }
        state.lastQuake = now;
        state.sawQuake = fight.quake;
        value->Set(state);
    }
    if (!state.summonScan || WorldTimer::getMSTimeDiff(state.summonScan, now) >= 250)
    {
        std::list<Unit*> summons;
        EntryCheck check(boss, TIDEWALKER_LURKER, WATER_GLOBULE, 220.0f);
        MaNGOS::UnitListSearcher<EntryCheck> searcher(summons, check);
        Cell::VisitAllObjects(boss, searcher, 220.0f, true);
        state.summons.clear();
        ObjectGuid latestLurker = state.latestLurker;
        for (Unit* unit : summons)
            if (unit->GetSpawnerGuid() == boss->GetObjectGuid())
            {
                state.summons.push_back(unit->GetObjectGuid());
                if (unit->GetEntry() == TIDEWALKER_LURKER && latestLurker < unit->GetObjectGuid())
                    latestLurker = unit->GetObjectGuid();
            }
        if (latestLurker != state.latestLurker)
        {
            state.latestLurker = latestLurker;
            state.rounderDelivered = false;
            if (!state.waveSpawnAt || WorldTimer::getMSTimeDiff(state.waveSpawnAt, now) >= 15000)
            {
                state.waveSpawnAt = now;
                state.blessOpenerCasts = 0;
            }
        }
        state.summonScan = now;
        value->Set(state);
    }
    fight.msSinceWaveSpawn = state.waveSpawnAt ? WorldTimer::getMSTimeDiff(state.waveSpawnAt, now) : UINT32_MAX;
    for (ObjectGuid const& guid : state.summons)
        if (Unit* unit = Resolve(ai, guid))
            (unit->GetEntry() == WATER_GLOBULE ? fight.globules : fight.murlocs).push_back(unit);

    if (!state.retreat && (boss->GetHealthPercent() < 25.0f || !fight.globules.empty()))
    {
        state.retreat = true;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "morogrim", "globule_phase", boss);
    }
    fight.retreat = state.retreat;

    std::vector<Player*> tanks = GroupTanks(bot);
    tanks.erase(std::remove_if(tanks.begin(), tanks.end(), [boss](Player* tank)
        { return tank->GetMap() != boss->GetMap() || !tank->IsWithinDistInMap(boss, 120.0f); }), tanks.end());
    ObjectGuid const markedMain = bot->GetGroup()->GetMainTankGuid();
    auto marked = std::find_if(tanks.begin(), tanks.end(), [markedMain](Player* tank)
        { return tank->GetObjectGuid() == markedMain; });
    if (marked != tanks.end() && TankAvailable(*marked))
        fight.mainTank = *marked;
    else if (auto holder = std::find(tanks.begin(), tanks.end(), boss->GetVictim()); holder != tanks.end())
        fight.mainTank = *holder;
    else
    {
        std::sort(tanks.begin(), tanks.end(), [](Player* a, Player* b)
        {
            bool const aOff = IsOfftank(a->GetPlayerbotAI()) || IsOfftank2(a->GetPlayerbotAI());
            bool const bOff = IsOfftank(b->GetPlayerbotAI()) || IsOfftank2(b->GetPlayerbotAI());
            if (aOff != bOff) return !aOff;
            if (a->GetMaxHealth() != b->GetMaxHealth()) return a->GetMaxHealth() > b->GetMaxHealth();
            return a->GetObjectGuid() < b->GetObjectGuid();
        });
        if (!tanks.empty()) fight.mainTank = tanks.front();
    }
    tanks.erase(std::remove(tanks.begin(), tanks.end(), fight.mainTank), tanks.end());
    std::sort(tanks.begin(), tanks.end(), [](Player* a, Player* b)
    {
        if ((a->getClass() == CLASS_PALADIN) != (b->getClass() == CLASS_PALADIN)) return a->getClass() == CLASS_PALADIN;
        return a->GetObjectGuid() < b->GetObjectGuid();
    });
    for (Player* tank : tanks)
    {
        PlayerbotAI* tankAI = tank->GetPlayerbotAI();
        if (!fight.addTanks[1] && IsOfftank2(tankAI)) fight.addTanks[1] = tank;
        else if (!fight.addTanks[0] && IsOfftank(tankAI) && !IsOfftank2(tankAI)) fight.addTanks[0] = tank;
    }
    for (Player* tank : tanks)
        if (tank != fight.addTanks[0] && tank != fight.addTanks[1])
        {
            if (!fight.addTanks[0]) fight.addTanks[0] = tank;
            else if (!fight.addTanks[1]) fight.addTanks[1] = tank;
        }
    // 2026-11-30 (11:20): with AiPlayerbot.Morogrim.AddTankSpot set, one add tank (the prot paladin
    // when there is one) holds every murloc at that spot and the other rounds loose ones up for it.
    if (sPlayerbotAIConfig.morogrimSpotSet[MorogrimPolicy::ADD_TANK] &&
        !UseMorogrimRetreatArea(fight))
    {
        auto const paladin = [](Player* tank) { return tank && tank->getClass() == CLASS_PALADIN; };
        int const pick = !paladin(fight.addTanks[0]) && paladin(fight.addTanks[1]) ? 1 : 0;
        fight.collector = fight.addTanks[pick];
        fight.rounder = fight.addTanks[1 - pick];
        if (!fight.collector)
            std::swap(fight.collector, fight.rounder);
    }
    // 2026-11-30 (11:20): no boss damage until the boss tank has held Morogrim for DpsStartMs at
    // his spot (11:09 pull: Shothiwzo took aggro 14 s in and died).
    {
        bool const holds = fight.mainTank && boss->GetVictim() == fight.mainTank;
        float const* spot = sPlayerbotAIConfig.morogrimSpot[MorogrimPolicy::BOSS_TANK];
        bool const atSpot = UseMorogrimRetreatArea(fight) || !sPlayerbotAIConfig.morogrimSpotSet[MorogrimPolicy::BOSS_TANK] ||
            std::hypot(boss->GetPositionX() - spot[0], boss->GetPositionY() - spot[1]) <= MorogrimPolicy::BOSS_SPOT_RADIUS + 2.0f;
        // Before (11:40 review): the hold timer ran from the pull, through the drag.
        // uint32 const since = holds ? (state.tankHoldSince ? state.tankHoldSince : now) : 0;
        uint32 const since = holds && (atSpot || state.dpsOpened) ? (state.tankHoldSince ? state.tankHoldSince : now) : 0;
        float const tankThreat = holds ? boss->getThreatManager().getThreat(fight.mainTank) : 0.0f;
        fight.bossDpsOpen = MorogrimPolicy::DpsStartOpen(holds, since ? WorldTimer::getMSTimeDiff(since, now) : 0u,
            sPlayerbotAIConfig.morogrimDpsStartMs, atSpot, state.dpsOpened, tankThreat, sPlayerbotAIConfig.morogrimDpsStartThreat);
        bool const firstOpen = fight.bossDpsOpen && !state.dpsOpened;
        if (since != state.tankHoldSince || firstOpen)
        {
            state.tankHoldSince = since;
            state.dpsOpened = state.dpsOpened || fight.bossDpsOpen;
            if (firstOpen) state.dpsOpenAt = now;
            value->Set(state);
            if (firstOpen)
                GroupBotTrace::LogReason(ai, "morogrim", "dps_start", boss, "tank_threat=" + std::to_string(int(tankThreat)));
        }
        fight.dpsEverOpened = state.dpsOpened;
        fight.msSinceDpsOpen = state.dpsOpenAt ? WorldTimer::getMSTimeDiff(state.dpsOpenAt, now) : 0u;
    }
    if (bot == fight.rounder)
    {
        PlanMorogrimRounder(bot, fight, state);
        value->Set(state);
    }
    // Keep the gate closed briefly across cast completion and the next summon scan.
    fight.waveLoose = fight.quake || (state.lastQuake && WorldTimer::getMSTimeDiff(state.lastQuake, now) < 900) ||
        std::any_of(fight.murlocs.begin(), fight.murlocs.end(), [&](Unit* add)
        { return !ControlledMurloc(bot, add) && !MurlocSecured(fight, add); });
    if (fight.waveLoose != state.waveLoose)
    {
        state.waveLoose = fight.waveLoose;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "morogrim", fight.waveLoose ? "wave_pickup" : "wave_ready", boss,
            "murlocs=" + std::to_string(fight.murlocs.size()));
    }
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->getSource(); Living(bot, member) && member->GetMap() == bot->GetMap() &&
            member->IsWithinDistInMap(boss, 120.0f) && PlayerbotAI::IsHeal(member, true) &&
            !PlayerbotAI::IsTank(member) && TankAvailable(member) &&
            !member->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SILENCED) && member->GetPower(POWER_MANA) >= 220)
            ++fight.availableRaidHealers;
    if (PlayerbotAI::IsHeal(bot, true) && !PlayerbotAI::IsTank(bot))
    {
        if (fight.mainTank)
        {
            Spell* cast = boss->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            fight.tankBurst = fight.mainTank->GetHealthPercent() < 65.0f || (cast && cast->m_spellInfo->Id == TIDAL_WAVE);
        }
        if (!state.healScan || WorldTimer::getMSTimeDiff(state.healScan, now) >= 750)
        {
            bool const wasTank = state.tankHealer;
            ObjectGuid const previous = state.gravePatient;
            bool const wasBackup = state.tankBackup;
            PlanMorogrimHeals(bot, fight, state, now);
            uint8 stacks = 0;
            if (state.tankHealer && bot->HasSpell(33763) && fight.mainTank)
                if (auto* aura = fight.mainTank->GetSpellAuraHolder(33763, bot->GetObjectGuid()))
                    stacks = aura->GetStackAmount();
            if (state.bloomStacks != stacks)
                GroupBotTrace::LogReason(ai, "morogrim", "tank_lifebloom", fight.mainTank, "stacks=" + std::to_string(stacks));
            state.bloomStacks = stacks;
            state.healScan = now;
            value->Set(state);
            if (wasTank != state.tankHealer || wasBackup != state.tankBackup || previous != state.gravePatient)
                GroupBotTrace::LogReason(ai, "morogrim", state.tankHealer ? "tank_healer" :
                    state.tankBackup ? "tank_heal_backup" : state.gravePatient ? "grave_healer" : "raid_healer",
                    state.tankHealer || state.tankBackup ? fight.mainTank : Resolve(ai, state.gravePatient));
        }
        fight.tankHealer = state.tankHealer;
        fight.tankBackup = state.tankBackup;
        if (Unit* patient = Resolve(ai, state.gravePatient); patient && patient->IsPlayer())
            fight.gravePatient = static_cast<Player*>(patient);
    }
    return fight;
}

bool Serpentshrine::MorogrimAllowsHeal(MorogrimEncounter const& fight, Unit* target)
{
    // 2026-11-30 (11:40 review): no top-off heals before the DPS start (heal threat lands on him).
    if (fight.boss && target && (((fight.tankHealer || (fight.tankBackup && fight.tankBurst)) && target == fight.mainTank &&
        (fight.boss->GetVictim() == target || target->GetHealthPercent() < 95.0f)) || target == fight.gravePatient)) return true;
    if (fight.boss && target && !MorogrimPolicy::OpeningHealAllowed(fight.dpsEverOpened, target->GetHealthPercent()))
        return false;
    if (!fight.boss || !fight.waveLoose) return true;
    if (!target) return false;
    // 2026-11-30: 2 s healer hold after wave spawn (emergency < 50% only); then 80% rule starts.
    bool const hitByMurloc = std::any_of(fight.murlocs.begin(), fight.murlocs.end(),
        [target](Unit* add) { return add->GetVictim() == target; });
    if (hitByMurloc && target->IsPlayer() && target != fight.mainTank &&
        target != fight.addTanks[0] && target != fight.addTanks[1])
    {
        if (MorogrimPolicy::InWaveHealerHold(fight.msSinceWaveSpawn))
            return target->GetHealthPercent() < MorogrimPolicy::WAVE_HEALER_HOLD_EMERGENCY_PCT;
        if (MorogrimPolicy::HealMurlocVictim(hitByMurloc, target->GetHealthPercent(), fight.msSinceWaveSpawn))
            return true;
    }
    return target == fight.mainTank || target == fight.addTanks[0] || target == fight.addTanks[1] ||
        (target->IsPlayer() && (target->GetHealthPercent() <= 50.0f ||
            (target->GetHealthPercent() < 85.0f && (InWateryGrave(target) || (!fight.retreat && NearWateryGrave(target))))));
}

bool Serpentshrine::MorogrimAllowsHealReach(PlayerbotAI* ai, MorogrimEncounter const& fight, Unit* target)
{
    if (!fight.boss) return true;
    if (fight.HealStationTarget()) return false; // encounter path owns their range and sight
    return !target || fight.retreat || !(InWateryGrave(target) || NearWateryGrave(target)) || InMorogrimHealReach(ai->GetBot(), target);
}

int Serpentshrine::MorogrimHealPriority(MorogrimEncounter const& fight, Unit* target)
{
    if (!fight.boss || !target || !target->IsPlayer()) return 0;
    if ((fight.tankHealer || (fight.tankBackup && fight.tankBurst)) && target == fight.mainTank && target->GetHealthPercent() < 97.0f) return 7;
    if (target == fight.gravePatient && target->GetHealthPercent() < 95.0f) return 6;
    if (target == fight.mainTank && target->GetHealthPercent() < 50.0f) return 5;
    if (target->GetHealthPercent() < 30.0f) return 4;
    if (target == fight.mainTank && target->GetHealthPercent() < 80.0f) return 3;
    // 2026-11-30: a non-tank under murlocs below 60% comes right after the boss tank (respecting the 2 s wave hold).
    if (target->GetHealthPercent() < 60.0f && target != fight.addTanks[0] && target != fight.addTanks[1] &&
        (!MorogrimPolicy::InWaveHealerHold(fight.msSinceWaveSpawn) ||
         target->GetHealthPercent() < MorogrimPolicy::WAVE_HEALER_HOLD_EMERGENCY_PCT) &&
        std::any_of(fight.murlocs.begin(), fight.murlocs.end(), [target](Unit* add) { return add->GetVictim() == target; }))
        return 3;
    if (target->GetHealthPercent() < 85.0f && (InWateryGrave(target) || (!fight.retreat && NearWateryGrave(target)))) return 2;
    if ((target == fight.addTanks[0] || target == fight.addTanks[1]) && target->GetHealthPercent() < 75.0f) return 2;
    return 0;
}

namespace
{
    int MorogrimRoomMurlocCount(MorogrimEncounter const& fight)
    {
        int count = 0;
        for (Unit* add : fight.murlocs)
            if (add && add->IsAlive() && Serpentshrine::MorogrimAddInRoom(add))
                ++count;
        return count;
    }

    bool MorogrimAttackAllowed(Player* bot, MorogrimEncounter const& fight, Unit* target)
    {
        if (!fight.boss || !target || (target != fight.boss && target->GetEntry() != TIDEWALKER_LURKER &&
            target->GetEntry() != WATER_GLOBULE)) return true;
        if (PlayerbotAI::IsHeal(bot) || InWateryGrave(bot) || target->GetEntry() == WATER_GLOBULE) return false;
        if (target == fight.boss && bot == fight.mainTank) return true;
        if (MorogrimRedirecting(bot, fight)) return false; // the coordinate action owns the redirected shot
        if (target != fight.boss)
        {
            if (target->GetSpawnerGuid() != fight.boss->GetObjectGuid() || ControlledMurloc(bot, target)) return false;
            if (bot == fight.rounder && (target->GetVictim() == bot || target == fight.rounderRescue ||
                (fight.rounderIntercept && MurlocLane(target) == 0 && MorogrimLooseOnNonTank(fight, target))))
                return true;
            if (AssignedMurlocTank(fight, target) == bot) return true;
            // Before (2026-11-14): one straggler kept DPS off every tanked murloc of the wave.
            // if (fight.waveLoose || !MurlocSecured(fight, target)) return false;
            // 2026-11-30: single-target damage per secured murloc; area damage still waits for the
            // whole wave (MorogrimAllowsSpell / the control multiplier).
            if (!MorogrimPolicy::MurlocSingleTargetAllowed(MurlocSecured(fight, target), false)) return false;
            // Warlocks wait on Morogrim until tank threat builds to MURLOC_SEED_THREAT on a pack,
            // so Seed of Corruption detonations do not peel the wave off the collector.
            if (bot->getClass() == CLASS_WARLOCK && MorogrimRoomMurlocCount(fight) >= MorogrimPolicy::PACK_MIN &&
                (!target->GetVictim() || target->getThreatManager().getThreat(target->GetVictim()) < MorogrimPolicy::MURLOC_SEED_THREAT))
                return false;
        }
        else if (fight.boss->GetVictim() != fight.mainTank || !fight.mainTank)
            return false;
        else if (!fight.bossDpsOpen) // 2026-11-30 (11:20): boss tank threat start gate
            return false;
        else if (!fight.retreat && (bot == fight.addTanks[0] || bot == fight.addTanks[1]))
            return false;
        ThreatManager& threat = target->getThreatManager();
        float const own = target == fight.boss && bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) ?
            0.0f : threat.getThreat(bot);
        float const pet = bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f;
        // 2026-11-30 (11:40 review): half the boss tank's threat for the first 15 s after the DPS start.
        if (target == fight.boss && !MorogrimPolicy::OpeningThreatOk(fight.msSinceDpsOpen, own + pet,
                threat.getThreat(target->GetVictim())))
            return false;
        return HP::ThreatReady(own, pet, threat.getThreat(target->GetVictim()), true);
    }
}

bool Serpentshrine::MorogrimAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    if (!target || (target->GetEntry() != MOROGRIM && target->GetEntry() != TIDEWALKER_LURKER && target->GetEntry() != WATER_GLOBULE))
        return true;
    return MorogrimAttackAllowed(ai->GetBot(), GetMorogrimEncounter(ai), target);
}

bool Serpentshrine::MorogrimAddInRoom(Unit* target)
{
    return !target || target->GetEntry() != TIDEWALKER_LURKER ||
        (target->GetPositionX() >= MIN_ROOM_X + 4.0f && target->GetPositionX() <= MAX_ROOM_X - 4.0f &&
         target->GetPositionY() > MOROGRIM_Y - 32.0f && target->GetPositionY() < MorogrimPolicy::PATH_MAX_Y - 2.0f);
}

bool Serpentshrine::MorogrimTankHealerForTrace(Player* player)
{
    return MorogrimTankHealer(player);
}

bool Serpentshrine::MorogrimCollectedForTrace(PlayerbotAI* observer, Unit* add)
{
    MorogrimEncounter const fight = GetMorogrimEncounter(observer);
    return fight.boss && MurlocSecured(fight, add);
}

Player* Serpentshrine::MorogrimConsecrationTank(MorogrimEncounter const& fight)
{
    if (fight.collector && fight.collector->getClass() == CLASS_PALADIN) return fight.collector;
    for (Player* tank : fight.addTanks)
        if (tank && tank->getClass() == CLASS_PALADIN) return tank;
    return nullptr;
}

char const* Serpentshrine::MorogrimConsecrationRejection(Player* caster, MorogrimEncounter const& fight)
{
    bool approaching = false, inRadius = false;
    for (Unit* add : fight.murlocs)
    {
        Unit* victim = add->GetVictim();
        bool const incoming = MorogrimLooseOnNonTank(fight, add) ||
            (victim == caster && !caster->CanReachWithMeleeAttack(add)) ||
            (victim && victim == fight.rounder && !MurlocSecured(fight, add));
        if (!incoming) continue;
        approaching = true;
        if (!IsGroupEngagedAoeTarget(caster->GetPlayerbotAI(), add) ||
            add->GetDistance(caster->GetPositionX(), caster->GetPositionY(), caster->GetPositionZ()) > 8.0f)
            continue;
        inRadius = true;
        if (caster->IsWithinLOSInMap(add)) return nullptr;
    }
    return inRadius ? "murloc_line_of_sight" : approaching ? "incoming_out_of_radius" : "no_incoming_murlocs";
}

bool Serpentshrine::MorogrimKeepWisdom(Player* caster, MorogrimEncounter const& fight)
{
    uint32 const maximum = caster->GetMaxPower(POWER_MANA);
    return caster == MorogrimConsecrationTank(fight) && maximum &&
        caster->GetPower(POWER_MANA) * 100 <= maximum * 95;
}

uint32 Serpentshrine::MorogrimBlessOpener(PlayerbotAI* ai, MorogrimEncounter const& fight, Player*& outTarget)
{
    outTarget = nullptr;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !fight.boss || !fight.waveLoose || bot != MorogrimConsecrationTank(fight) ||
        bot->getClass() != CLASS_PALADIN || !TankAvailable(bot) || !bot->GetGroup())
        return 0;

    auto const state = ai->GetAiObjectContext()->GetValue<MorogrimState>("morogrim state")->Get();
    float const manaPct = bot->GetMaxPower(POWER_MANA) ?
        bot->GetPower(POWER_MANA) * 100.0f / bot->GetMaxPower(POWER_MANA) : 0.0f;

    bool consecrationReadyInRadius = false;
    if (MorogrimConsecrationRejection(bot, fight) == nullptr)
    {
        uint32 const consecrationId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "consecration")->Get();
        SpellEntry const* consecrationSpell = consecrationId ? sServerFacade.LookupSpellInfo(consecrationId) : nullptr;
        if (consecrationSpell && bot->HasSpell(consecrationId) && bot->IsSpellReady(consecrationId) &&
            bot->GetPower(POWER_MANA) >= Spell::CalculatePowerCost(consecrationSpell, bot))
            consecrationReadyInRadius = true;
    }

    bool hasUntaggedLooseMurloc = false;
    for (Unit* add : fight.murlocs)
    {
        if (!add || !add->IsAlive() || ControlledMurloc(bot, add) || MurlocSecured(fight, add))
            continue;
        float maxTankThreat = 0.0f;
        for (Player* tank : {fight.collector, fight.rounder, fight.mainTank, fight.addTanks[0], fight.addTanks[1]})
            if (tank && tank->IsAlive())
                maxTankThreat = std::max(maxTankThreat, add->getThreatManager().getThreat(tank));
        if (maxTankThreat < MorogrimPolicy::WAVE_BLESS_OPENER_THREAT_CAP)
        {
            hasUntaggedLooseMurloc = true;
            break;
        }
    }

    if (!MorogrimPolicy::WaveBlessOpenerAllowed(true, fight.msSinceWaveSpawn, state.blessOpenerCasts,
            manaPct, hasUntaggedLooseMurloc, consecrationReadyInRadius))
        return 0;

    std::unordered_map<uint8, unsigned> classCount;
    std::vector<Player*> eligible;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->getSource(); Living(bot, member) && member->GetMap() == bot->GetMap() &&
            bot->IsWithinDistInMap(member, 30.0f) && bot->IsWithinLOSInMap(member))
        {
            ++classCount[member->getClass()];
            eligible.push_back(member);
        }

    uint32 bestSpell = 0;
    Player* bestMember = nullptr;
    auto bestScore = std::make_tuple(0u, 0u, 0);
    for (Player* member : eligible)
    {
        for (auto const& kv : member->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* holder = kv.second;
            if (!holder || holder->IsDeleted() || holder->GetCasterGuid() != bot->GetObjectGuid())
                continue;
            SpellEntry const* sp = holder->GetSpellProto();
            if (!sp || sp->EffectImplicitTargetA[0] != TARGET_UNIT_RAID_AND_CLASS || !bot->HasSpell(sp->Id))
                continue;
            if (sp->HasAttribute(SPELL_ATTR_EX_NO_THREAT) || sp->HasAttribute(SPELL_ATTR_EX2_NO_INITIAL_THREAT) ||
                sp->HasAttribute(SPELL_ATTR_EX4_NO_HELPFUL_THREAT))
                continue;
            SpellThreatEntry const* te = sSpellMgr.GetSpellThreatEntry(sp->Id);
            if (!te || te->threat <= 0)
                continue;
            if (!ai->CanCastSpell(sp->Id, member, 0))
                continue;
            int const cost = int(Spell::CalculatePowerCost(sp, bot));
            auto const score = std::make_tuple(uint32(te->threat), classCount[member->getClass()], -cost);
            if (!bestMember || score > bestScore || (score == bestScore && member->GetObjectGuid() < bestMember->GetObjectGuid()))
            {
                bestScore = score;
                bestSpell = sp->Id;
                bestMember = member;
            }
        }
    }
    outTarget = bestMember;
    return bestSpell;
}

bool Serpentshrine::MorogrimRedirecting(Player* hunter, MorogrimEncounter const& fight)
{
    return fight.collector && hunter->getClass() == CLASS_HUNTER &&
        hunter->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) &&
        hunter->getHostileRefManager().GetThreatRedirectionTarget() == fight.collector;
}

Unit* Serpentshrine::MorogrimMisdirectionShot(PlayerbotAI* ai, MorogrimEncounter const& fight, bool& applyRedirect)
{
    namespace MD = RaidMisdirectionPolicy;
    Player* bot = ai->GetBot();
    applyRedirect = false;
    if (bot->getClass() != CLASS_HUNTER || !TankAvailable(fight.collector) || !TankAvailable(bot))
        return nullptr;
    bool const redirecting = MorogrimRedirecting(bot, fight);
    if (!redirecting && (bot->HasAura(MD::SPELL_MISDIRECTION) || fight.collector->HasAura(MD::SPELL_ON_TANK) ||
        !bot->HasSpell(MD::SPELL_MISDIRECTION) || !bot->IsSpellReady(MD::SPELL_MISDIRECTION)))
        return nullptr;
    Unit* best = nullptr;
    float closest = 30.0f;
    for (Unit* add : fight.murlocs)
    {
        if (MurlocLane(add) != 1 || !MorogrimAddInRoom(add) || !MorogrimLooseOnNonTank(fight, add) ||
            ControlledMurloc(bot, add) || !bot->CanAttack(add) || add->IsWithinDistInMap(fight.collector, 8.0f))
            continue;
        Player* victim = add->GetVictim()->GetBeneficiaryPlayer();
        if (!victim || !PlayerbotAI::IsHeal(victim) || InWateryGrave(victim)) continue;
        float const distance = add->GetDistance(victim);
        if (distance < closest && ai->CanCastSpell("arcane shot", add, 0))
        {
            best = add;
            closest = distance;
        }
    }
    if (!best || redirecting) return best;
    auto canRedirect = [&](Player* hunter)
    {
        auto* hunterAI = hunter->GetPlayerbotAI();
        return hunterAI && !hunterAI->IsRealPlayer() && hunter->GetMap() == bot->GetMap() &&
            hunter->getClass() == CLASS_HUNTER && TankAvailable(hunter) && hunter->IsInCombat() &&
            !hunter->HasAura(MD::SPELL_MISDIRECTION) && hunter->HasSpell(MD::SPELL_MISDIRECTION) &&
            hunter->IsSpellReady(MD::SPELL_MISDIRECTION) && hunter->IsWithinLOSInMap(fight.collector) &&
            hunter->IsWithinDistInMap(fight.collector, MD::RANGE) &&
            hunterAI->CanCastSpell(MD::SPELL_MISDIRECTION, fight.collector, 0) &&
            hunterAI->CanCastSpell("arcane shot", best, 0);
    };
    if (!canRedirect(bot)) return nullptr;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* hunter = ref->getSource(); hunter && hunter->GetObjectGuid() < bot->GetObjectGuid() && canRedirect(hunter))
            return nullptr;
    applyRedirect = true;
    return best;
}

Unit* Serpentshrine::MorogrimInterceptSwipe(PlayerbotAI* ai, MorogrimEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (bot != fight.rounder || (!fight.rounderIntercept && !fight.rounderRescue) || bot->getClass() != CLASS_DRUID)
        return nullptr;
    Unit* nearest = nullptr;
    for (Unit* add : fight.murlocs)
        if (MurlocLane(add) == 0 && MorogrimLooseOnNonTank(fight, add) && !ControlledMurloc(bot, add) &&
            ai->CanCastSpell("swipe (bear)", add, 0) && (!nearest || bot->GetDistance(add) < bot->GetDistance(nearest)))
            nearest = add;
    return nearest;
}

bool Serpentshrine::MorogrimAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!spell) return true;
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    if (!fight.boss) return true;
    Player* bot = ai->GetBot();
    uint32 const spellRoot = sSpellMgr.GetFirstSpellInChain(spell->Id);
    if (spellRoot == CONSECRATION && bot == MorogrimConsecrationTank(fight) && MorogrimConsecrationRejection(bot, fight))
        return false;
    if (MorogrimRedirecting(bot, fight) && !IsPositiveSpell(spell, bot, target))
        return spellRoot == 3044 && target && target->GetEntry() == TIDEWALKER_LURKER &&
            target->GetSpawnerGuid() == fight.boss->GetObjectGuid() && MurlocLane(target) == 1 &&
            !ControlledMurloc(bot, target) && MorogrimLooseOnNonTank(fight, target);
    if (IsTauntSpell(spell))
    {
        // Before (2026-11-14): every taunt had to land on a Morogrim unit, which also refused the
        // Tidewalker Warrior taunt and Challenging Roar/Shout (cast on self).
        // if (spell->Id != 31789) return IsMorogrimTauntTarget(fight, bot, target);
        if (spell->Id != 31789) return !IsMorogrimUnit(fight, target) || IsMorogrimTauntTarget(fight, bot, target);
        if (!target || (fight.boss->GetVictim() == target && bot != fight.mainTank) ||
            (bot == fight.collector && target->IsPlayer() && PlayerbotAI::IsTank(static_cast<Player*>(target)))) return false;
        bool found = false;
        for (Unit* attacker : target->getAttackers())
        {
            if (!IsMorogrimUnit(fight, attacker))
            {
                found = true; // a patrol mob on the ally: Righteous Defense is wanted
                continue;
            }
            if (!IsMorogrimTauntTarget(fight, bot, attacker))
            {
                if (!MurlocSecured(fight, attacker) || ControlledMurloc(bot, attacker)) return false;
                continue;
            }
            found = true;
        }
        return found;
    }
    if (GetSpellCastTime(spell, bot) > 0 || (IsChanneledSpell(spell) && GetSpellDuration(spell) > 0))
    {
        auto const state = ai->GetAiObjectContext()->GetValue<MorogrimState>("morogrim state")->Get();
        bool const moving = state.lastMove && sServerFacade.isMoving(bot) &&
            WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 10000;
        bool const noRoute = state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, WorldTimer::getMSTime()) < 500;
        if (moving || (MorogrimNeedsEscape(ai, fight) && !noRoute)) return false;
    }
    if (PlayerbotAI::IsHealSpell(spell))
    {
        if (!MorogrimAllowsHeal(fight, target ? target : bot)) return false;
        // During pickup, a healthy target must not be a route to splash healing the raid.
        if (fight.waveLoose && (spellRoot == CHAIN_HEAL || IsAreaOfEffectSpell(spell) || spell->EffectChainTarget[0] > 1 ||
            spell->EffectChainTarget[1] > 1 || spell->EffectChainTarget[2] > 1))
            return target && target->GetHealthPercent() < 30.0f;
        return true;
    }
    bool const waveTank = bot == fight.addTanks[0] || bot == fight.addTanks[1] || bot == fight.mainTank;
    if (bot->getClass() == CLASS_WARLOCK && (spellRoot == RAIN_OF_FIRE || spellRoot == HELLFIRE))
        return false;
    if (bot->getClass() == CLASS_DRUID && !PlayerbotAI::IsTank(bot) &&
        (spellRoot == HURRICANE || (!IsPositiveSpell(spell, bot, target) && IsAreaOfEffectSpell(spell))))
        return false;
    // 2026-11-30 (11:40 review): Earth / Frost Shock deal double threat; Mahpussissu's first Earth
    // Shock took Morogrim 1 s after the DPS start. No shocks on him during the opening.
    if (target == fight.boss && !waveTank && fight.msSinceDpsOpen < MorogrimPolicy::OPENING_MS &&
        (spellRoot == EARTH_SHOCK_ROOT || spellRoot == FROST_SHOCK_ROOT)) return false;
    // Before (2026-11-30 11:00 review): AoE waited for the whole wave.
    // if (fight.waveLoose && !waveTank && (spellRoot == CONSECRATION || spellRoot == SEED_OF_CORRUPTION)) return false;
    bool const packSafe = MorogrimPackAoeSafe(fight, target);
    if (fight.waveLoose && !waveTank && !packSafe && (spellRoot == CONSECRATION || spellRoot == SEED_OF_CORRUPTION)) return false;
    if (IsPositiveSpell(spell, bot, target)) return true;
    if (fight.waveLoose && !waveTank && !packSafe && (IsAreaOfEffectSpell(spell) || spell->EffectChainTarget[0] > 1 ||
        spell->EffectChainTarget[1] > 1 || spell->EffectChainTarget[2] > 1)) return false;
    return MorogrimAttackAllowed(bot, fight, target);
}

Unit* Serpentshrine::GetMorogrimTarget(PlayerbotAI* ai, MorogrimEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.boss || PlayerbotAI::IsHeal(bot) || InWateryGrave(bot)) return nullptr;
    if (bot == fight.mainTank) return fight.boss;
    if (MorogrimRedirecting(bot, fight)) return nullptr;
    // 2026-11-30 (11:20): the murloc tank holds its spot and hits what reaches it (murlocs not yet
    // on it first); the rounder goes for the nearest loose murloc, then keeps what it holds.
    if (fight.collector && (bot == fight.collector || (bot == fight.rounder && TankAvailable(fight.collector))))
    {
        float const* spot = sPlayerbotAIConfig.morogrimSpot[MorogrimPolicy::ADD_TANK];
        Unit* pick = nullptr;
        float pickScore = -100000.0f;
        for (Unit* add : fight.murlocs)
        {
            if (!MorogrimAddInRoom(add) || !bot->CanAttack(add) || ControlledMurloc(bot, add)) continue;
            Unit* victim = add->GetVictim();
            float const distance = sServerFacade.GetDistance2d(bot, add);
            float score = -1.0f;
            if (bot == fight.collector)
            {
                if (std::hypot(add->GetPositionX() - spot[0], add->GetPositionY() - spot[1]) > MorogrimPolicy::COLLECTOR_REACH)
                    continue;
                score = (victim != bot ? 100.0f : 50.0f) - distance;
            }
            else if (add == fight.rounderRescue)
                score = 1000.0f - distance;
            else if (victim == bot)
                score = 50.0f - distance;
            else
                continue;
            if (score > pickScore)
            {
                pick = add;
                pickScore = score;
            }
        }
        if (pick || bot == fight.collector || fight.rounderIntercept || fight.rounderReturning) return pick;
    }
    Unit* best = nullptr;
    float bestScore = -100000.0f;
    for (Unit* add : fight.murlocs)
    {
        if (!MorogrimAddInRoom(add) || !bot->CanAttack(add) || ControlledMurloc(bot, add)) continue;
        bool const assigned = AssignedMurlocTank(fight, add) == bot;
        bool const secured = MurlocSecured(fight, add);
        // 2026-11-30 (third pass): only warlocks and mages kill murlocs; other DPS stay on the boss.
        if (!assigned && !MorogrimPolicy::MurlocKillerClass(bot->getClass())) continue;
        if (!assigned && !MorogrimAttackAllowed(bot, fight, add)) continue;
        // Pick up loose adds close to the raid, then give DPS a shared low-health focus.
        float const score = assigned && !secured ? 1000.0f - sServerFacade.GetDistance2d(bot, add) :
            100.0f - add->GetHealthPercent();
        if (!best || score > bestScore || (score == bestScore && add->GetObjectGuid() < best->GetObjectGuid()))
        {
            best = add;
            bestScore = score;
        }
    }
    // 2026-11-30: a patrol that joined the fight. Add tanks pick its mobs off non-tanks by lane;
    // DPS kill it (Tidewalker kill order) after the secured murlocs and before the boss.
    std::vector<Unit*> const foreign = MorogrimForeignAdds(ai, fight);
    if (!foreign.empty())
    {
        bool const addTank = bot == fight.addTanks[0] || bot == fight.addTanks[1];
        if (addTank)
            for (Unit* add : foreign)
            {
                if (ControlledMurloc(bot, add) || ForeignAddTank(fight, add) != bot) continue;
                Unit* victim = add->GetVictim();
                Player* holder = victim ? victim->GetBeneficiaryPlayer() : nullptr;
                bool const loose = holder && holder != bot && !PlayerbotAI::IsTank(holder);
                // Loose: just below a loose murloc of the lane; held by this tank: below the murlocs.
                float const score = loose ? 900.0f - sServerFacade.GetDistance2d(bot, add) : victim == bot ? 50.0f : -1.0f;
                if (score >= 0.0f && (!best || score > bestScore))
                {
                    best = add;
                    bestScore = score;
                }
            }
        else if (!PlayerbotAI::IsTank(bot) &&
            MorogrimPolicy::DpsOrder(best != nullptr, true) == MorogrimPolicy::DpsPick::Foreign)
        {
            if (Unit* kill = TidewalkerTrash::SelectKillTarget(ai)) return kill;
            Unit* weakest = nullptr;
            for (Unit* add : foreign)
            {
                Unit* victim = add->GetVictim();
                Player* holder = victim ? victim->GetBeneficiaryPlayer() : nullptr;
                if (ControlledMurloc(bot, add) || !holder || !PlayerbotAI::IsTank(holder)) continue;
                if (!weakest || add->GetHealthPercent() < weakest->GetHealthPercent()) weakest = add;
            }
            if (weakest) return weakest;
        }
    }
    return best ? best : MorogrimAttackAllowed(bot, fight, fight.boss) ? fight.boss : nullptr;
}

Unit* Serpentshrine::GetMorogrimTaunt(PlayerbotAI* ai, MorogrimEncounter const& fight, std::string& spell)
{
    Player* bot = ai->GetBot();
    if (fight.rounderReturning) return nullptr;
    if (!fight.boss || !TankAvailable(bot) ||
        (bot != fight.mainTank && bot != fight.addTanks[0] && bot != fight.addTanks[1])) return nullptr;
    // 2026-11-30: an add tank standing in a loose wave grabs it all at once (10 yd, 6 s).
    char const* const aoeTaunt = bot->getClass() == CLASS_DRUID ? "challenging roar" :
        bot->getClass() == CLASS_WARRIOR ? "challenging shout" : nullptr;
    if (aoeTaunt && (bot == fight.addTanks[0] || bot == fight.addTanks[1]))
    {
        int loose = 0;
        for (Unit* add : fight.murlocs)
            if (MorogrimAddInRoom(add) && (!fight.collector || IsMorogrimTauntTarget(fight, bot, add)) &&
                add->GetVictim() && add->GetVictim() != bot && !MurlocSecured(fight, add) &&
                !ControlledMurloc(bot, add) && bot->IsWithinDistInMap(add, MorogrimPolicy::AOE_TAUNT_RADIUS))
                ++loose;
        if (MorogrimPolicy::AoeTauntWorth(loose) && ai->CanCastSpell(aoeTaunt, bot, 0))
        {
            spell = aoeTaunt;
            return bot;
        }
    }
    Taunt const taunt = TauntOf(bot);
    if (!taunt.name || !bot->IsSpellReady(taunt.id)) return nullptr;
    auto usable = [&](Unit* enemy) -> Unit*
    {
        Unit* victim = enemy->GetVictim();
        if (!victim || victim == bot) return nullptr;
        Unit* target = taunt.onVictim ? victim : enemy;
        if (!ai->CanCastSpell(taunt.name, target, 0) ||
            !MorogrimAllowsSpell(ai, sSpellTemplate.LookupEntry<SpellEntry>(taunt.id), target)) return nullptr;
        spell = taunt.name;
        return target;
    };
    if (bot == fight.mainTank)
        if (Unit* target = usable(fight.boss)) return target;
    if (fight.rounderRescue)
        if (Unit* target = usable(fight.rounderRescue)) return target;
    if (bot == fight.collector)
        for (Unit* add : fight.murlocs)
            if (add->GetVictim() && MorogrimAddInRoom(add) && IsMorogrimTauntTarget(fight, bot, add))
                if (Player* victim = add->GetVictim()->GetBeneficiaryPlayer(); victim && PlayerbotAI::IsHeal(victim))
                    if (Unit* target = usable(add)) return target;
    for (Unit* add : fight.murlocs)
        if (MorogrimAddInRoom(add) && IsMorogrimTauntTarget(fight, bot, add))
            if (Unit* target = usable(add)) return target;
    return nullptr;
}

bool Serpentshrine::MorogrimNeedsEscape(PlayerbotAI* ai, MorogrimEncounter const& fight)
{
    if (fight.globules.empty()) return false;
    Player* bot = ai->GetBot();
    float x, y, z;
    bot->GetPosition(x, y, z);
    return GlobuleClearance(fight, x, y, z) < GLOBULE_BUFFER;
}

bool Serpentshrine::MorogrimPackAoeSafe(MorogrimEncounter const& fight, Unit* center)
{
    if (!fight.boss || !center || center->GetEntry() != TIDEWALKER_LURKER || !MurlocSecured(fight, center)) return false;
    for (Unit* add : fight.murlocs)
        if (add != center && !MurlocSecured(fight, add) && center->IsWithinDistInMap(add, MorogrimPolicy::AOE_SAFE_RADIUS))
            return false;
    return true;
}

Unit* Serpentshrine::MorogrimSeedTarget(PlayerbotAI* ai, MorogrimEncounter const& fight)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !fight.boss || bot->getClass() != CLASS_WARLOCK || InWateryGrave(bot) ||
        PlayerbotAI::IsTank(bot) || PlayerbotAI::IsHeal(bot) || !bot->HasSpell(SEED_OF_CORRUPTION))
        return nullptr;
    Player* anchor = TankAvailable(fight.collector) ? fight.collector :
        TankAvailable(fight.rounder) ? fight.rounder : nullptr;
    if (!anchor) return nullptr;

    std::vector<Unit*> ready;
    Unit* anchorAdd = nullptr;
    for (Unit* add : fight.murlocs)
    {
        if (!add || !add->IsAlive() || !MorogrimAddInRoom(add) || ControlledMurloc(bot, add) ||
            !add->IsWithinDistInMap(anchor, 10.0f) || !MurlocSecured(fight, add))
            continue;
        Unit* victim = add->GetVictim();
        if (!victim || add->getThreatManager().getThreat(victim) < MorogrimPolicy::MURLOC_SEED_THREAT)
            continue;
        ready.push_back(add);
        if (!anchorAdd) anchorAdd = add;
    }
    if (!MorogrimPolicy::MurlocSeedReady(int(ready.size()), anchorAdd && MorogrimPackAoeSafe(fight, anchorAdd)))
        return nullptr;

    // Require every murloc inside the 15 yd Seed detonation radius to have solid tank threat
    // and safe warlock threat headroom before planting a Seed.
    for (Unit* add : fight.murlocs)
    {
        if (!add || !add->IsAlive() || !MorogrimAddInRoom(add) || ControlledMurloc(bot, add) ||
            !anchorAdd->IsWithinDistInMap(add, 15.0f))
            continue;
        Unit* victim = add->GetVictim();
        float const tankThreat = victim ? add->getThreatManager().getThreat(victim) : 0.0f;
        float const own = add->getThreatManager().getThreat(bot);
        float const pet = bot->GetPet() ? add->getThreatManager().getThreat(bot->GetPet()) : 0.0f;
        if (!MurlocSecured(fight, add) || tankThreat < MorogrimPolicy::MURLOC_SEED_THREAT ||
            (own + pet) >= tankThreat * 0.85f)
            return nullptr;
    }

    float const spellRange = ai->GetRange("spell");
    Unit* best = nullptr;
    bool bestUnseeded = false;
    float bestHp = -1.0f;
    for (Unit* add : ready)
    {
        if (bot->GetDistance(add) > spellRange || !bot->IsWithinLOSInMap(add, true) ||
            ai->HasMyAura("seed of corruption", add))
            continue;
        bool const unseeded = !ai->HasAura("seed of corruption", add);
        float const hp = add->GetHealthPercent();
        if (!best || (unseeded && !bestUnseeded) ||
            (unseeded == bestUnseeded && (hp > bestHp || (hp == bestHp && add->GetObjectGuid() < best->GetObjectGuid()))))
        {
            best = add;
            bestUnseeded = unseeded;
            bestHp = hp;
        }
    }
    return best;
}

bool Serpentshrine::MorogrimHasAddPack(PlayerbotAI* ai, MorogrimEncounter const& fight, bool forConsecration)
{
    if (!fight.boss) return false;
    Player* bot = ai->GetBot();
    if (forConsecration && bot == MorogrimConsecrationTank(fight))
        return MorogrimConsecrationRejection(bot, fight) == nullptr;
    if (forConsecration && (bot->getClass() != CLASS_PALADIN ||
        (bot != fight.addTanks[0] && bot != fight.addTanks[1] &&
         (bot != fight.mainTank || TankAvailable(fight.addTanks[0]) || TankAvailable(fight.addTanks[1]))))) return false;
    if (!forConsecration && bot->getClass() == CLASS_WARLOCK)
        return MorogrimSeedTarget(ai, fight) != nullptr;
    // Before (2026-11-30 11:00 review): `fight.waveLoose ||` refused every pack while one murloc was loose.
    if (!forConsecration && (PlayerbotAI::IsTank(bot) || PlayerbotAI::IsHeal(bot) ||
        (bot->getClass() != CLASS_WARLOCK && bot->getClass() != CLASS_MAGE))) return false;
    Unit* center = forConsecration ? bot : ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    if (!center || (!forConsecration && center->GetEntry() != TIDEWALKER_LURKER)) return false;
    if (!forConsecration && fight.waveLoose && !MorogrimPackAoeSafe(fight, center)) return false;
    unsigned count = 0;
    for (Unit* add : fight.murlocs)
        if (center->IsWithinDistInMap(add, forConsecration ? 7.0f : 10.0f) && !ControlledMurloc(bot, add))
            if (++count >= (forConsecration ? 2u : 3u)) return true;
    return false;
}

namespace
{
    bool IsMorogrimAddTank(Player* bot, MorogrimEncounter const& fight)
    {
        return bot == fight.addTanks[0] || bot == fight.addTanks[1];
    }

    void MorogrimAddStation(Player* bot, MorogrimEncounter const& fight, float& x, float& y)
    {
        int const lane = bot == fight.addTanks[0] ? 0 : 1;
        // Before (2026-11-14): 18 yd either side of the boss. The north spot (374, -712) stood among
        // the healers, so the 08:58 wave reached Knumocke before its tank.
        // float const bossX = fight.boss->GetPositionX(), bossY = fight.boss->GetPositionY();
        // x = std::max(MIN_ROOM_X + 4.0f, std::min(MAX_ROOM_X - 4.0f, bossX + (lane == 0 ? -18.0f : 18.0f)));
        // y = bossY + 12.0f;
        // 2026-11-30: intercept at the lane mouths, on the murlocs' own walking line.
        x = MorogrimPolicy::AddStationX(lane, fight.boss->GetPositionX());
        y = MorogrimPolicy::AddStationY();
        // 2026-11-30 (second pass): a configured pickup spot (AiPlayerbot.Morogrim.*Pickup) wins.
        int const index = MorogrimPolicy::PickupIndex(lane);
        if (sPlayerbotAIConfig.morogrimSpotSet[index])
        {
            x = sPlayerbotAIConfig.morogrimSpot[index][0];
            y = sPlayerbotAIConfig.morogrimSpot[index][1];
        }
    }

    // 2026-11-30: once every in-room murloc of its lane is on it, the add tank drags the wave to
    // its configured hold spot (AiPlayerbot.Morogrim.*Hold). False: no hold move now.
    bool MorogrimAddHold(Player* bot, MorogrimEncounter const& fight, float& x, float& y)
    {
        if (fight.retreat || !IsMorogrimAddTank(bot, fight)) return false;
        int const lane = bot == fight.addTanks[0] ? 0 : 1;
        int const index = MorogrimPolicy::HoldIndex(lane);
        if (!sPlayerbotAIConfig.morogrimSpotSet[index]) return false;
        int inRoom = 0, onTank = 0;
        for (Unit* add : fight.murlocs)
        {
            if (!MorogrimAddInRoom(add) || AssignedMurlocTank(fight, add) != bot || ControlledMurloc(bot, add)) continue;
            ++inRoom;
            if (add->GetVictim() == bot && MurlocSecured(fight, add)) ++onTank;
        }
        x = sPlayerbotAIConfig.morogrimSpot[index][0];
        y = sPlayerbotAIConfig.morogrimSpot[index][1];
        return MorogrimPolicy::MoveToHold(true, inRoom, onTank, std::hypot(bot->GetPositionX() - x, bot->GetPositionY() - y));
    }

    // 2026-11-30: Watery Grave Explosion splash (measured 0-9 yd hit, 10+ yd missed) plus margin.
    float GraveAvoidRadius()
    {
        return MorogrimPolicy::GraveAvoidRadius(MorogrimPolicy::GRAVE_SPLASH_FALLBACK, sPlayerbotAIConfig.morogrimGraveMargin);
    }

    float NearestGravedAlly(Player* bot, float x, float y, float z)
    {
        float best = 1000.0f;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource(); member && member != bot && member->IsAlive() &&
                member->GetMap() == bot->GetMap() && InWateryGrave(member))
                best = std::min(best, Distance3d(member, x, y, z));
        return best;
    }

    float NearestGraveSpot(float x, float y)
    {
        float best = 1000.0f;
        for (uint32 id : GRAVE_SPELLS)
            if (auto const* grave = sSpellMgr.GetSpellTargetPosition(id))
                best = std::min(best, std::hypot(x - grave->target_X, y - grave->target_Y));
        return best;
    }

    bool MorogrimSupport(PlayerbotAI* ai, Player* bot)
    {
        return !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
    }
}

bool Serpentshrine::MorogrimNeedsGraveSpace(PlayerbotAI* ai, MorogrimEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.boss || InWateryGrave(bot)) return false;
    float const radius = GraveAvoidRadius();
    return MorogrimPolicy::GraveAvoid(sPlayerbotAIConfig.morogrimGraveAvoid, bot == fight.mainTank, fight.retreat,
        MorogrimSupport(ai, bot), NearestGravedAlly(bot, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()),
        NearestGraveSpot(bot->GetPositionX(), bot->GetPositionY()), radius);
}

bool Serpentshrine::MorogrimLayoutSpot(PlayerbotAI* ai, MorogrimEncounter const& fight, float& x, float& y, float& radius,
    char const*& why)
{
    namespace MP = MorogrimPolicy;
    Player* bot = ai->GetBot();
    if (!fight.boss || InWateryGrave(bot) || UseMorogrimRetreatArea(fight)) return false;
    auto const set = [](int index) { return sPlayerbotAIConfig.morogrimSpotSet[index]; };
    auto const use = [&](int index, float r, char const* reason)
    {
        x = sPlayerbotAIConfig.morogrimSpot[index][0];
        y = sPlayerbotAIConfig.morogrimSpot[index][1];
        radius = r;
        why = reason;
        return true;
    };
    if (bot == fight.mainTank)
    {
        // Drag Morogrim to the boss spot; once he is there the facing rule turns him off the raid.
        float const* spot = sPlayerbotAIConfig.morogrimSpot[MP::BOSS_TANK];
        // Before (11:40 review): use(MP::BOSS_TANK, 2.5f, "boss_drag") - the tank stood on the spot.
        if (!set(MP::BOSS_TANK) || fight.boss->GetVictim() != bot ||
            std::hypot(fight.boss->GetPositionX() - spot[0], fight.boss->GetPositionY() - spot[1]) <= MP::BOSS_SPOT_RADIUS)
            return false;
        MP::BossTankDragSpot(spot[0], spot[1], x, y); // he follows onto the spot and faces ESE
        radius = 1.5f;
        why = "boss_drag";
        return true;
    }
    if (fight.collector && bot == fight.collector)
        return use(MP::ADD_TANK, MP::COLLECTOR_HOLD, "murloc_tank_spot");
    if (TankAvailable(fight.collector) && bot == fight.rounder)
    {
        if (fight.rounderRescue) return false; // native taunt and reach take the tank to the loose add
        if (fight.rounderIntercept)
        {
            x = MP::NORTH_INTERCEPT_X;
            y = MP::NORTH_INTERCEPT_Y;
            radius = 3.0f;
            why = "north_intercept";
            return true;
        }
        x = fight.collector->GetPositionX();
        y = fight.collector->GetPositionY();
        radius = fight.rounderReturning ? MP::ROUNDER_BRING : MP::STACK_RADIUS;
        why = fight.rounderReturning ? "round_up" : "rounder_idle";
        return true;
    }
    if (PlayerbotAI::IsTank(bot) || bot == fight.addTanks[0] || bot == fight.addTanks[1]) return false;
    if (fight.HealStationTarget()) return false; // the assigned patient's range owns movement
    bool const healer = PlayerbotAI::IsHeal(bot);
    bool const waveAlive = std::any_of(fight.murlocs.begin(), fight.murlocs.end(),
        [](Unit* add) { return add->IsAlive() && MorogrimAddInRoom(add); });
    switch (MP::StackFor(healer, !healer && ai->IsRanged(bot), waveAlive, TankAvailable(fight.collector), fight.bossDpsOpen))
    {
        case MP::StackSpot::Collector:
            if (set(MP::ADD_TANK))
                return use(MP::ADD_TANK, MP::STACK_RADIUS, "healer_stack");
            x = fight.collector->GetPositionX();
            y = fight.collector->GetPositionY();
            radius = MP::STACK_RADIUS;
            why = "healer_stack";
            return true;
        case MP::StackSpot::Ranged:
            return set(MP::RANGED) && use(MP::RANGED, MP::STACK_RADIUS, healer ? "healer_stack" : "ranged_stack");
        default:
            return false;
    }
}

Player* Serpentshrine::MorogrimPackDrop(PlayerbotAI* ai, MorogrimEncounter const& fight, std::string& spell)
{
    Player* bot = ai->GetBot();
    if (!fight.boss || fight.murlocs.empty() || PlayerbotAI::IsTank(bot) || PlayerbotAI::IsHeal(bot) ||
        InWateryGrave(bot) || MorogrimRedirecting(bot, fight) || !MorogrimPolicy::PackDropClass(bot->getClass())) return nullptr;
    char const* const name = bot->getClass() == CLASS_SHAMAN ? "magma totem" : "explosive trap";
    if (!ai->CanCastSpell(name, bot, 0)) return nullptr;
    auto const state = ai->GetAiObjectContext()->GetValue<MorogrimState>("morogrim state")->Get();
    uint32 const now = WorldTimer::getMSTime();
    Player* best = nullptr;
    float bestDistance = 1000.0f;
    for (Player* tank : {fight.addTanks[0], fight.addTanks[1], fight.mainTank})
    {
        if (!tank || !tank->IsAlive() || !TankAvailable(tank) || tank->GetMap() != bot->GetMap()) continue;
        if (tank == fight.mainTank && (TankAvailable(fight.addTanks[0]) || TankAvailable(fight.addTanks[1]))) continue;
        int held = 0, loose = 0;
        for (Unit* add : fight.murlocs)
        {
            if (!MorogrimAddInRoom(add) || ControlledMurloc(bot, add)) continue;
            float const d = tank->GetDistance(add);
            if (add->GetVictim() == tank && MurlocSecured(fight, add) && d <= MorogrimPolicy::PACK_RADIUS) ++held;
            else if (!MurlocSecured(fight, add) && d <= MorogrimPolicy::PACK_LOOSE_RADIUS) ++loose;
        }
        float const distance = sServerFacade.GetDistance2d(bot, tank);
        // The boss tank's pack sits in Morogrim's Tidal Wave cone: never walk a dropper into it.
        if (fight.boss->HasInArc(tank, TIDAL_WAVE_ARC) && sServerFacade.GetDistance2d(tank, fight.boss) < TidalWaveRange())
            continue;
        if (MorogrimPolicy::PackDropReady(true, held, loose, state.packDropAt ? WorldTimer::getMSTimeDiff(state.packDropAt, now) : 0u,
                !state.packDropAt, distance) && distance < bestDistance)
        {
            best = tank;
            bestDistance = distance;
        }
    }
    if (best) spell = name;
    return best;
}

namespace
{
    // Before (2026-12-03): the assigned lane / murloc tank, wherever it stood; tank healers never kited.
    // // 2026-11-30: add tank of the loose murlocs chasing this non-tank (nullptr: not chased);
    // // loose = how many of them belong to that tank.
    // Player* MorogrimChasedTo(PlayerbotAI* ai, MorogrimEncounter const& fight, int& loose)
    // {
    //     loose = 0;
    //     Player* bot = ai->GetBot();
    //     if (!fight.boss || fight.tankHealer || fight.tankBackup || PlayerbotAI::IsTank(bot) ||
    //         bot == fight.mainTank || IsMorogrimAddTank(bot, fight) ||
    //         InWateryGrave(bot)) return nullptr;
    //     Player* tank = nullptr;
    //     for (Unit* add : fight.murlocs)
    //     {
    //         if (add->GetVictim() != bot || !MorogrimAddInRoom(add) || ControlledMurloc(bot, add) || MurlocSecured(fight, add))
    //             continue;
    //         Player* assigned = AssignedMurlocTank(fight, add);
    //         if (!assigned || assigned == fight.mainTank || !TankAvailable(assigned)) continue;
    //         if (!tank) tank = assigned;
    //         if (assigned == tank) ++loose;
    //     }
    //     return tank;
    // }
    // 2026-12-03: every add is brought behind the boss. Anyone with murloc aggro (tank healers too,
    // when the destination keeps the boss tank in heal range) runs to the nearest available murloc tank
    // standing behind Morogrim; a tank in front of him is only used when no tank is behind.
    // loose = loose murlocs on the bot; behind = the chosen tank is out of the Tidal Wave cone.
    Player* MorogrimChasedTo(PlayerbotAI* ai, MorogrimEncounter const& fight, int& loose, bool* behindOut = nullptr)
    {
        loose = 0;
        if (behindOut) *behindOut = false;
        Player* bot = ai->GetBot();
        if (!fight.boss || PlayerbotAI::IsTank(bot) || bot == fight.mainTank || IsMorogrimAddTank(bot, fight) ||
            InWateryGrave(bot)) return nullptr;
        for (Unit* add : fight.murlocs)
            if (add->GetVictim() == bot && MorogrimAddInRoom(add) && !ControlledMurloc(bot, add) && !MurlocSecured(fight, add))
                ++loose;
        if (!loose) return nullptr;
        Player* best = nullptr;
        bool bestBehind = false;
        float bestDistance = 1.0e9f;
        for (Player* tank : {fight.collector, fight.rounder, fight.addTanks[0], fight.addTanks[1]})
        {
            if (!tank || tank == bot || tank == fight.mainTank || !TankAvailable(tank) || tank->GetMap() != bot->GetMap()) continue;
            // The tank healer / backup keeps the boss tank in heal range.
            if ((fight.tankHealer || fight.tankBackup) && fight.mainTank &&
                !tank->IsWithinDistInMap(fight.mainTank, std::min(36.0f, ai->GetRange("heal") - 2.0f))) continue;
            bool const behind = !InMorogrimFront(fight, tank);
            float const distance = sServerFacade.GetDistance2d(bot, tank);
            if (MorogrimPolicy::BetterKiteTank(behind, distance, bestBehind, bestDistance) || !best)
            {
                best = tank;
                bestBehind = behind;
                bestDistance = distance;
            }
        }
        if (!best) loose = 0;
        if (behindOut) *behindOut = bestBehind;
        return best;
    }
}

bool Serpentshrine::MorogrimMainTankTaunt(PlayerbotAI* ai, Unit* target)
{
    if (!ai || !target || target->GetEntry() != MOROGRIM || !target->IsAlive()) return false;
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    if (!fight.boss || target != fight.boss) return false;
    Player* bot = ai->GetBot();
    Unit* victim = fight.boss->GetVictim();
    return MorogrimPolicy::MainTankTakesBoss(bot == fight.mainTank, TankAvailable(bot), victim == bot, victim != nullptr);
}

bool Serpentshrine::MorogrimTidalWaveFreeze(Player* bot, MorogrimEncounter const& fight)
{
    if (!bot || !fight.boss || !bot->IsAlive()) return false;
    Spell const* cast = fight.boss->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    bool const casting = cast && cast->m_spellInfo && cast->m_spellInfo->Id == TIDAL_WAVE;
    return MorogrimPolicy::TidalWaveFreeze(fight.boss->GetVictim() == bot || bot == fight.mainTank, casting);
}

Player* Serpentshrine::MorogrimKiteTank(PlayerbotAI* ai, MorogrimEncounter const& fight)
{
    int loose = 0;
    // Before (2026-12-03):
    // Player* tank = MorogrimChasedTo(ai, fight, loose);
    // return tank && MorogrimPolicy::KiteToTank(false, loose, true, sServerFacade.GetDistance2d(ai->GetBot(), tank)) ? tank : nullptr;
    bool behind = false;
    Player* tank = MorogrimChasedTo(ai, fight, loose, &behind);
    return tank && MorogrimPolicy::KiteToTank(false, loose, true, sServerFacade.GetDistance2d(ai->GetBot(), tank), behind) ? tank : nullptr;
}

bool Serpentshrine::MorogrimNeedsPosition(PlayerbotAI* ai, MorogrimEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.boss || InWateryGrave(bot) || !ai->CanMove()) return false;
    if (MorogrimNeedsEscape(ai, fight)) return true;
    // 2026-12-03 (14:51:00 pull): he turns to his victim while casting Tidal Wave; that unit stays put.
    if (MorogrimTidalWaveFreeze(bot, fight)) return false;
    if (bot == fight.mainTank)
    {
        if (fight.boss->GetVictim() != bot) return false; // allow ordinary melee reach to recover him
        // 2026-11-30 (11:20): drag him to the configured boss spot first (also below 25%: the spot is
        // on the high-X side already).
        float lx, ly, lr;
        char const* why = nullptr;
        if (MorogrimLayoutSpot(ai, fight, lx, ly, lr, why))
            return std::hypot(bot->GetPositionX() - lx, bot->GetPositionY() - ly) > lr;
        if (UseMorogrimRetreatArea(fight)) return bot->GetPositionX() < 421.0f;
        return bot->CanReachWithMeleeAttack(fight.boss) &&
            std::abs(std::remainder(fight.boss->GetAngle(bot) - MorogrimPolicy::TANK_FACE_ANGLE, 2.0f * M_PI_F)) > MorogrimPolicy::TANK_FACE_TOLERANCE;
    }
    // 2026-11-30 (second pass): step out of a graved ally's explosion / off a grave landing spot.
    if (MorogrimNeedsGraveSpace(ai, fight)) return true;
    // 2026-11-30: bring loose murlocs to the add tank, then hold there until it has them.
    int chasedBy = 0;
    if (Player* chasedTo = MorogrimChasedTo(ai, fight, chasedBy))
    {
        if (MorogrimKiteTank(ai, fight)) return true;
        if (sServerFacade.GetDistance2d(bot, chasedTo) <= MorogrimPolicy::KITE_ARRIVED) return false;
    }
    bool const inCone = fight.boss->HasInArc(bot, TIDAL_WAVE_ARC) && sServerFacade.GetDistance2d(bot, fight.boss) < TidalWaveRange();
    if (Player* anchor = fight.HealStationTarget())
    {
        float x, y, z;
        bool const outsideStack = !fight.tankBurst && MorogrimTankHealStack(fight, x, y, z) &&
            Distance3d(bot, x, y, z) > MorogrimPolicy::TANK_HEAL_STACK_RADIUS;
        return inCone || !InMorogrimHealReach(bot, anchor) || outsideStack;
    }
    // 2026-11-30 (third pass): a shaman/hunter on its way to drop on a pack is moved by that action.
    std::string dropSpell;
    if (MorogrimPackDrop(ai, fight, dropSpell)) return false;
    bool const inWave = inCone;
    // 2026-11-30 (11:20): layout spots (murloc tank, rounder, ranged / healer stack). At the spot the
    // bot stays (no boss-ring rules) unless it stands in Tidal Wave.
    {
        float lx, ly, lr;
        char const* why = nullptr;
        if (MorogrimLayoutSpot(ai, fight, lx, ly, lr, why))
            return std::hypot(bot->GetPositionX() - lx, bot->GetPositionY() - ly) > lr || inWave;
        if (fight.collector && bot == fight.collector) return false;
        if (TankAvailable(fight.collector) && bot == fight.rounder) return inWave;
    }
    if (inWave) return true;
    if (IsMorogrimAddTank(bot, fight) && !fight.retreat)
    {
        float hx, hy;
        if (MorogrimAddHold(bot, fight, hx, hy)) return true; // 2026-11-30: drag the held wave to the hold spot
        if (std::any_of(fight.murlocs.begin(), fight.murlocs.end(), [bot, &fight](Unit* add)
            { return MorogrimAddInRoom(add) && AssignedMurlocTank(fight, add) == bot && add->IsWithinDistInMap(bot, 40.0f); })) return false;
        float x, y;
        MorogrimAddStation(bot, fight, x, y);
        return std::hypot(bot->GetPositionX() - x, bot->GetPositionY() - y) > 5.0f;
    }
    if (fight.retreat && bot->GetPositionX() < std::min(406.0f, fight.boss->GetPositionX() - 16.0f)) return true;
    bool const support = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
    float const distance = sServerFacade.GetDistance2d(bot, fight.boss);
    if (!support) return false;
    if (distance < 12.0f || distance > 35.0f) return true;
    if (!PlayerbotAI::IsHeal(bot)) return false;
    if (fight.mainTank && (!bot->IsWithinDistInMap(fight.mainTank, 37.0f) || !bot->IsWithinLOSInMap(fight.mainTank))) return true;
    return false;
}

bool Serpentshrine::FindMorogrimPath(PlayerbotAI* ai, MorogrimEncounter const& fight, std::vector<G3D::Vector3>& route)
{
    Player* bot = ai->GetBot();
    Unit* boss = fight.boss;
    bool const tank = bot == fight.mainTank;
    bool const escape = MorogrimNeedsEscape(ai, fight);
    bool const support = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
    float const bossX = boss->GetPositionX(), bossY = boss->GetPositionY();
    float const facing = boss->GetOrientation();
    float const currentClearance = GlobuleClearance(fight, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
    float const buffer = GLOBULE_BUFFER;
    float const reach = std::max(2.0f, bot->GetCombinedCombatReach(boss, true) - 1.0f);
    // 2026-11-30: kiting loose murlocs to an add tank, or walking to a lane-mouth station (south is uphill).
    Player* const kiteTank = escape ? nullptr : MorogrimKiteTank(ai, fight);
    bool const addStation = !escape && !tank && !kiteTank && !fight.retreat && IsMorogrimAddTank(bot, fight);
    // 2026-11-30 (second pass): grave splash filter (off for the boss tank and below 25%).
    bool const graveAvoid = sPlayerbotAIConfig.morogrimGraveAvoid && !tank && !fight.retreat;
    float const graveRadius = GraveAvoidRadius();
    // 2026-11-30 (11:20): configured layout spot (boss drag, murloc tank, rounder, stacks).
    float layoutX = 0.0f, layoutY = 0.0f, layoutRadius = 0.0f;
    char const* layoutWhy = nullptr;
    bool const layout = !escape && !kiteTank && MorogrimLayoutSpot(ai, fight, layoutX, layoutY, layoutRadius, layoutWhy);
    Player* patient = fight.HealStationTarget();
    Player* coverage = patient ? patient : fight.mainTank;
    float const healRadius = PlayerbotAI::IsHeal(bot) ? std::min(36.0f, ai->GetRange("heal") - 1.0f) : 0.0f;

    struct Spot { float x, y, z, score; };
    std::vector<Spot> spots;
    auto consider = [&](float px, float py, float preference = 0.0f)
    {
        if (px < MIN_ROOM_X || px > MAX_ROOM_X || MorogrimPolicy::OutsidePathY(py) > 0.0f) return;
        // The high-X escape is uphill from the boss room (-14 to about -7).
        // Before (2026-11-14): float const maxRise = fight.retreat ? 9.0f : 4.0f;
        float const maxRise = fight.retreat || kiteTank || addStation || layout ? MorogrimPolicy::STATION_MAX_RISE : 4.0f;
        float const pz = bot->GetTerrain()->GetHeightStatic(px, py, boss->GetPositionZ() + maxRise, true, 10.0f);
        if (pz <= INVALID_HEIGHT || std::abs(pz - boss->GetPositionZ()) > maxRise || bot->GetTerrain()->IsSwimmable(px, py, pz)) return;
        float const movement = Distance3d(bot, px, py, pz);
        if (movement < 2.0f) return;
        float const clearance = GlobuleClearance(fight, px, py, pz);
        if (escape ? clearance < currentClearance + 2.0f : clearance < buffer) return;
        float const angle = std::abs(std::remainder(boss->GetAngle(px, py) - facing, 2.0f * M_PI_F));
        // 2026-11-30 (11:20): layout stacks keep a 3 degree margin (was 12.6 for every spot).
        if (!escape && !tank && angle < TIDAL_WAVE_ARC / 2.0f + (layout ? 0.05f : 0.22f)) return;
        // 2026-11-30 (second pass): never stop inside a Watery Grave Explosion.
        if (graveAvoid && MorogrimPolicy::GraveAvoid(true, false, false, support, NearestGravedAlly(bot, px, py, pz),
            NearestGraveSpot(px, py), graveRadius)) return;
        if (!escape && !kiteTank && PlayerbotAI::IsHeal(bot) && coverage &&
            (Distance3d(coverage, px, py, pz) > healRadius ||
             !boss->GetMap()->IsInLineOfSight(px, py, pz + 2.0f, coverage->GetPositionX(),
                 coverage->GetPositionY(), coverage->GetPositionZ() + 2.0f, true))) return;
        float const clearanceScore = escape ? 4.0f * std::min(clearance, buffer + 4.0f) : 0.0f;
        float const retreatScore = fight.retreat ? std::min(px - MOROGRIM_X, 58.0f) * 0.45f : 0.0f;
        spots.push_back({px, py, pz, preference + clearanceScore + retreatScore - movement -
            (!tank && angle < TIDAL_WAVE_ARC / 2.0f ? 8.0f : 0.0f)});
    };
    if (escape)
        for (float radius : {5.0f, 9.0f, 14.0f, 20.0f})
            for (unsigned i = 0; i < 16; ++i)
            {
                float const direction = i * M_PI_F / 8.0f;
                consider(bot->GetPositionX() + std::cos(direction) * radius, bot->GetPositionY() + std::sin(direction) * radius);
            }
    // 2026-11-30 (11:00 review): tanks and melee step out of a grave explosion around where they
    // stand. Before, the add-tank branch sent Jedut (holding murlocs) back to his far station.
    else if (!tank && !support && MorogrimNeedsGraveSpace(ai, fight))
    {
        for (float radius : {6.0f, 10.0f, 14.0f, 18.0f})
            for (unsigned i = 0; i < 16; ++i)
            {
                float const direction = i * M_PI_F / 8.0f;
                consider(bot->GetPositionX() + std::cos(direction) * radius, bot->GetPositionY() + std::sin(direction) * radius);
            }
        if (sPlayerbotAIConfig.morogrimSpotSet[MorogrimPolicy::ADD_TANK])
            consider(sPlayerbotAIConfig.morogrimSpot[MorogrimPolicy::ADD_TANK][0],
                sPlayerbotAIConfig.morogrimSpot[MorogrimPolicy::ADD_TANK][1], 10.0f);
    }
    else if (kiteTank)
        for (float radius : {2.5f, 4.5f})
            for (unsigned i = 0; i < 8; ++i)
            {
                float const direction = i * M_PI_F / 4.0f;
                consider(kiteTank->GetPositionX() + std::cos(direction) * radius, kiteTank->GetPositionY() + std::sin(direction) * radius);
            }
    else if (patient)
    {
        float x, y, z;
        if (MorogrimTankHealStack(fight, x, y, z))
        {
            consider(x, y, 80.0f);
            for (unsigned i = 0; i < 8; ++i)
            {
                float const angle = i * M_PI_F / 4.0f;
                consider(x + 3.0f * std::cos(angle), y + 3.0f * std::sin(angle), 80.0f);
            }
        }
        // Heal from the near side, outside the explosion, with sight of the actual patient.
        for (float radius : {healRadius - 2.0f, healRadius * 0.7f, 15.0f})
            for (int i = 0; i < 16; ++i)
            {
                float const angle = patient->GetAngle(bot) + i * M_PI_F / 8.0f;
                consider(patient->GetPositionX() + radius * std::cos(angle), patient->GetPositionY() + radius * std::sin(angle));
            }
    }
    else if (layout)
    {
        // Stack on the spot (centre first, then two small rings).
        consider(layoutX, layoutY);
        for (float radius : {1.5f, std::max(1.6f, layoutRadius - 1.0f)})
            for (unsigned i = 0; i < 8; ++i)
            {
                float const direction = i * M_PI_F / 4.0f;
                consider(layoutX + std::cos(direction) * radius, layoutY + std::sin(direction) * radius);
            }
    }
    // Before (11:20): else if (tank && fight.retreat)
    else if (tank && UseMorogrimRetreatArea(fight))
        for (float ty : {MOROGRIM_Y, MOROGRIM_Y - 7.0f, MOROGRIM_Y + 7.0f})
            consider(427.0f, ty);
    else if (tank)
        for (float offset : {0.0f, -0.25f, 0.25f})
        {
            float const a = MorogrimPolicy::TANK_FACE_ANGLE + offset;
            consider(bossX + std::cos(a) * reach, bossY + std::sin(a) * reach);
        }
    else if (!fight.retreat && IsMorogrimAddTank(bot, fight))
    {
        float x, y;
        // 2026-11-30 (second pass): the configured hold spot once the tank has its whole wave.
        if (!MorogrimAddHold(bot, fight, x, y))
            MorogrimAddStation(bot, fight, x, y);
        for (float offset : {0.0f, -3.0f, 3.0f})
            consider(x, y + offset);
    }
    else
        for (float radius : {support ? 17.0f : reach, support ? 24.0f : reach + 2.0f, support ? 28.0f : reach + 4.0f})
            for (int i = -3; i <= 3; ++i)
            {
                float const direction = facing + M_PI_F + i * 0.39f;
                consider(bossX + std::cos(direction) * radius, bossY + std::sin(direction) * radius);
            }

    std::stable_sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    auto const nearby = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get();
    std::vector<Unit*> trash;
    for (ObjectGuid const& guid : nearby)
    {
        Unit* unit = Resolve(ai, guid);
        if (unit && unit->GetSpawnerGuid() != boss->GetObjectGuid() && IsUnpulledHostileForApproach(bot, unit, boss))
            trash.push_back(unit);
    }
    float startX, startY, startZ;
    bot->GetPosition(startX, startY, startZ);
    float const allowedOverhang = std::max({0.0f, MIN_ROOM_X - startX, startX - MAX_ROOM_X,
        MorogrimPolicy::OutsidePathY(startY)}) + 0.25f;
    struct PathHazard { Unit* unit; float minimum; };
    std::vector<PathHazard> hazards;
    for (Unit* globule : fight.globules)
        hazards.push_back({globule, std::min(buffer, Distance3d(globule, startX, startY, startZ)) - 0.25f});
    for (Unit* unit : trash)
        hazards.push_back({unit, std::min(unit->GetAttackDistance(bot) + 3.0f, Distance3d(unit, startX, startY, startZ))});
    // 2026-11-30 (second pass): do not route through a graved ally's explosion radius.
    if (graveAvoid)
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource(); member && member != bot && member->IsAlive() &&
                member->GetMap() == bot->GetMap() && InWateryGrave(member))
                hazards.push_back({member, std::min(graveRadius, Distance3d(member, startX, startY, startZ)) - 0.25f});
    float const waveRange = TidalWaveRange();
    float const coneHalf = TIDAL_WAVE_ARC / 2.0f + 0.08f;
    bool const checkCone = !tank && !escape;
    bool const startInCone = checkCone &&
        MorogrimPolicy::InTidalWaveCone(bossX, bossY, facing, startX, startY, coneHalf, waveRange);
    float const startConeAngle = std::abs(std::remainder(boss->GetAngle(startX, startY) - facing, 2.0f * M_PI_F));
    auto pathSafe = [&](float sx, float sy, float sz, PointsArray const& pts) -> bool
    {
        float prevX = sx, prevY = sy, prevZ = sz;
        for (auto const& point : pts)
        {
            float const length = std::hypot(point.x - prevX, point.y - prevY, point.z - prevZ);
            unsigned const steps = std::max(1u, unsigned(std::ceil(length / 2.0f)));
            for (unsigned i = 1; i <= steps; ++i)
            {
                float const t = float(i) / steps;
                float const px = prevX + (point.x - prevX) * t;
                float const py = prevY + (point.y - prevY) * t;
                float const pz = prevZ + (point.z - prevZ) * t;
                const float edgeDistance = std::max({MIN_ROOM_X - px, px - MAX_ROOM_X, MorogrimPolicy::OutsidePathY(py)});
                if (edgeDistance > allowedOverhang) return false;
                for (PathHazard const& hazard : hazards)
                    if (Distance3d(hazard.unit, px, py, pz) < hazard.minimum) return false;
                if (checkCone && MorogrimPolicy::InTidalWaveCone(bossX, bossY, facing, px, py, coneHalf, waveRange))
                {
                    if (!startInCone) return false;
                    if (std::abs(std::remainder(boss->GetAngle(px, py) - facing, 2.0f * M_PI_F)) < startConeAngle - 0.05f)
                        return false;
                }
            }
            prevX = point.x;
            prevY = point.y;
            prevZ = point.z;
        }
        return true;
    };
    auto validNormal = [](PathFinder& pf)
    {
        return pf.getPath().size() >= 2 && (pf.getPathType() & PATHFIND_NORMAL) &&
            !(pf.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH));
    };

    PathFinder path(bot);
    for (Spot const& spot : spots)
    {
        if (!path.calculate(spot.x, spot.y, spot.z) || !validNormal(path))
            continue;
        if (!pathSafe(startX, startY, startZ, path.getPath()))
            continue;
        route.assign(path.getPath().begin(), path.getPath().end());
        return true;
    }

    // Two-leg detour around Morogrim's frontal cone or occupied Watery Grave hazards
    // (e.g. players returning from grave teleports across the room).
    if (checkCone && !spots.empty())
    {
        std::vector<G3D::Vector3> waypoints;
        auto addWp = [&](float wx, float wy)
        {
            if (wx < MIN_ROOM_X || wx > MAX_ROOM_X || MorogrimPolicy::OutsidePathY(wy) > 0.0f) return;
            float const maxRise = fight.retreat || kiteTank || addStation || layout ? MorogrimPolicy::STATION_MAX_RISE : 4.0f;
            float const wz = bot->GetTerrain()->GetHeightStatic(wx, wy, boss->GetPositionZ() + maxRise, true, 10.0f);
            if (wz <= INVALID_HEIGHT || std::abs(wz - boss->GetPositionZ()) > maxRise || bot->GetTerrain()->IsSwimmable(wx, wy, wz)) return;
            if (MorogrimPolicy::InTidalWaveCone(bossX, bossY, facing, wx, wy, coneHalf, waveRange)) return;
            for (PathHazard const& hazard : hazards)
                if (Distance3d(hazard.unit, wx, wy, wz) < hazard.minimum) return;
            waypoints.emplace_back(wx, wy, wz);
        };
        if (sPlayerbotAIConfig.morogrimSpotSet[MorogrimPolicy::ADD_TANK])
        {
            float const* addSpot = sPlayerbotAIConfig.morogrimSpot[MorogrimPolicy::ADD_TANK];
            addWp(addSpot[0], addSpot[1]);
            addWp(addSpot[0] - 10.0f, addSpot[1]);
        }
        addWp(bossX + std::cos(facing + M_PI_F) * 14.0f, bossY + std::sin(facing + M_PI_F) * 14.0f);
        addWp(bossX + std::cos(facing + M_PI_F) * 22.0f, bossY + std::sin(facing + M_PI_F) * 22.0f);
        for (float flank : {-0.65f, 0.65f, -1.15f, 1.15f})
            addWp(bossX + std::cos(facing + M_PI_F + flank) * 16.0f, bossY + std::sin(facing + M_PI_F + flank) * 16.0f);

        if (!waypoints.empty())
        {
            G3D::Vector3 const startVec(startX, startY, startZ);
            float bestLen = 1.0e9f;
            std::vector<G3D::Vector3> bestRoute;
            size_t const maxSpots = std::min<size_t>(spots.size(), 8);
            for (size_t sIdx = 0; sIdx < maxSpots; ++sIdx)
            {
                Spot const& spot = spots[sIdx];
                G3D::Vector3 const destVec(spot.x, spot.y, spot.z);
                for (G3D::Vector3 const& wp : waypoints)
                {
                    PathFinder leg1(bot), leg2(bot);
                    if (!leg1.calculate(startVec, wp) || !validNormal(leg1) || !pathSafe(startX, startY, startZ, leg1.getPath()))
                        continue;
                    if (!leg2.calculate(wp, destVec) || !validNormal(leg2) || !pathSafe(wp.x, wp.y, wp.z, leg2.getPath()))
                        continue;
                    float totalLen = 0.0f;
                    auto addLen = [&](PointsArray const& pts)
                    {
                        for (size_t k = 1; k < pts.size(); ++k)
                            totalLen += std::hypot(pts[k].x - pts[k - 1].x, pts[k].y - pts[k - 1].y, pts[k].z - pts[k - 1].z);
                    };
                    addLen(leg1.getPath());
                    addLen(leg2.getPath());
                    if (totalLen < bestLen)
                    {
                        bestLen = totalLen;
                        bestRoute.assign(leg1.getPath().begin(), leg1.getPath().end());
                        bestRoute.insert(bestRoute.end(), leg2.getPath().begin() + 1, leg2.getPath().end());
                    }
                }
                if (!bestRoute.empty())
                {
                    route = std::move(bestRoute);
                    return true;
                }
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Morogrim pre-pull staging (2026-11-30): "positions", "pull", "positions cancel".
// Same contract as Al'ar's / Magtheridon's: native paths only, staging never attacks,
// follow cancels it. Needs the layout spots (AiPlayerbot.Morogrim.BossTankSpot / RangedSpot).
// ---------------------------------------------------------------------------
namespace
{
    namespace MPP = MorogrimPolicy;
    bool IsBotMember(Player* p) { return p && p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer(); }

    // Morogrim alive and out of combat-or-not in this bot's room, or null (not our command).
    Unit* RoomMorogrim(PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        if (!bot->GetGroup() || bot->GetMapId() != MAP_SERPENTSHRINE ||
            std::hypot(bot->GetPositionX() - MOROGRIM_X, bot->GetPositionY() - MOROGRIM_Y) > 155.0f) return nullptr;
        std::list<Unit*> bosses;
        EntryCheck check(bot, MOROGRIM, MOROGRIM, 155.0f);
        MaNGOS::UnitListSearcher<EntryCheck> searcher(bosses, check);
        Cell::VisitAllObjects(bot, searcher, 155.0f);
        return bosses.empty() ? nullptr : bosses.front();
    }

    bool LayoutReady()
    {
        return sPlayerbotAIConfig.morogrimSpotSet[MPP::BOSS_TANK] && sPlayerbotAIConfig.morogrimSpotSet[MPP::RANGED];
    }

    std::vector<Player*> MorogrimRoomMembers(Player* bot)
    {
        std::vector<Player*> members;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* p = ref->getSource(); p && p->IsInWorld() && p->IsAlive() && p->GetMap() == bot->GetMap() &&
                std::hypot(p->GetPositionX() - MOROGRIM_X, p->GetPositionY() - MOROGRIM_Y) < 155.0f)
                members.push_back(p);
        return members;
    }

    // Boss tank, murloc tank, rounder as the fight will pick them (marked main tank first,
    // then the non-offtank with most health; a paladin add tank holds the murlocs).
    void PrepullTanks(Player* bot, std::vector<Player*> const& members, Player*& bossTank, Player*& collector, Player*& rounder)
    {
        bossTank = collector = rounder = nullptr;
        std::vector<Player*> tanks;
        for (Player* p : members) if (PlayerbotAI::IsTank(p)) tanks.push_back(p);
        ObjectGuid const marked = bot->GetGroup()->GetMainTankGuid();
        for (Player* p : tanks) if (p->GetObjectGuid() == marked) bossTank = p;
        if (!bossTank)
        {
            std::sort(tanks.begin(), tanks.end(), [](Player* a, Player* b)
            {
                bool const aOff = IsOfftank(a->GetPlayerbotAI()) || IsOfftank2(a->GetPlayerbotAI());
                bool const bOff = IsOfftank(b->GetPlayerbotAI()) || IsOfftank2(b->GetPlayerbotAI());
                if (aOff != bOff) return !aOff;
                if (a->GetMaxHealth() != b->GetMaxHealth()) return a->GetMaxHealth() > b->GetMaxHealth();
                return a->GetObjectGuid() < b->GetObjectGuid();
            });
            if (!tanks.empty()) bossTank = tanks.front();
        }
        for (Player* p : tanks)
        {
            if (p == bossTank) continue;
            if (!collector || (p->getClass() == CLASS_PALADIN && collector->getClass() != CLASS_PALADIN))
            {
                if (collector && !rounder) rounder = collector;
                collector = p;
            }
            else if (!rounder) rounder = p;
        }
        if (!sPlayerbotAIConfig.morogrimSpotSet[MPP::ADD_TANK]) collector = rounder = nullptr;
    }

    MorogrimPrepull PrepullOf(PlayerbotAI* ai) { return ai->GetAiObjectContext()->GetValue<MorogrimPrepull>("morogrim prepull")->Get(); }
    void SetPrepull(PlayerbotAI* ai, MorogrimPrepull const& plan) { ai->GetAiObjectContext()->GetValue<MorogrimPrepull>("morogrim prepull")->Set(plan); }

    float FloorAt(Player* bot, float x, float y, float fallback)
    {
        float const z = bot->GetTerrain()->GetHeightStatic(x, y, fallback + 6.0f, true, 12.0f);
        return z > INVALID_HEIGHT ? z : fallback;
    }

    // The bot that pulls: a hunter with Misdirection, else the boss tank.
    Player* ElectMorogrimPuller(std::vector<Player*> const& members, Player* bossTank)
    {
        Player* best = nullptr;
        auto const rank = [](Player* p) { return p->HasSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION) ? 1 : 0; };
        for (Player* p : members)
        {
            if (!IsBotMember(p) || p->IsInCombat() || p->getClass() != CLASS_HUNTER) continue;
            if (!best || rank(p) > rank(best) || (rank(p) == rank(best) && p->GetObjectGuid() < best->GetObjectGuid()))
                best = p;
        }
        return best ? best : (IsBotMember(bossTank) ? bossTank : nullptr);
    }

    void PullerSpotFor(Player* puller, Unit* boss, float& x, float& y, float& z)
    {
        float const* ranged = sPlayerbotAIConfig.morogrimSpot[MPP::RANGED];
        float const* tank = sPlayerbotAIConfig.morogrimSpot[MPP::BOSS_TANK];
        bool const hunter = puller->getClass() == CLASS_HUNTER;
        MPP::PullSpot(boss->GetPositionX(), boss->GetPositionY(), hunter ? ranged[0] : tank[0], hunter ? ranged[1] : tank[1],
            hunter ? MPP::HUNTER_PULL_RANGE : MPP::TANK_PULL_RANGE, x, y);
        z = FloorAt(puller, x, y, boss->GetPositionZ());
    }

    void PrepareBear(Player* p)
    {
        PlayerbotAI* pa = p->GetPlayerbotAI();
        if (!pa || p->getClass() != CLASS_DRUID || !PlayerbotAI::IsTank(p)) return;
        if (p->GetShapeshiftForm() == FORM_BEAR || p->GetShapeshiftForm() == FORM_DIREBEAR) return;
        if (!pa->CastSpell("dire bear form", p)) pa->CastSpell("bear form", p);
    }
}

void Serpentshrine::MorogrimCancelPrepull(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot->GetGroup()) return;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        if (Player* p = ref->getSource(); p && p->GetPlayerbotAI())
        {
            PlayerbotAI* pa = p->GetPlayerbotAI();
            MorogrimPrepull const plan = PrepullOf(pa);
            if (plan.armed && !p->IsInCombat() && IsBotMember(p) && plan.hasSpot) p->StopMoving();
            pa->GetAiObjectContext()->GetValue<MorogrimPrepull>("morogrim prepull")->Reset();
            if (IsBotMember(p) && pa->HasStrategy("morogrim prepull", BotState::BOT_STATE_NON_COMBAT))
                pa->ChangeStrategy("-morogrim prepull", BotState::BOT_STATE_NON_COMBAT);
        }
}

bool Serpentshrine::MorogrimPreparePositions(PlayerbotAI* ai, Player* requester, bool cancel)
{
    Player* bot = ai->GetBot();
    if (!requester || !bot->GetGroup() || requester->GetGroup() != bot->GetGroup()) return false;
    Unit* boss = RoomMorogrim(ai);
    if (!boss || !LayoutReady()) return false;
    MorogrimPrepull const previous = PrepullOf(ai);
    uint32 const now = WorldTimer::getMSTime();
    if (cancel)
    {
        if (!previous.armed) return true;
        MorogrimCancelPrepull(ai);
        GroupBotTrace::LogCcGate(ai, "morogrim_prepull", "result=cancel");
        ai->TellPlayerNoFacing(requester, "Morogrim positions cancelled.");
        return true;
    }
    if (previous.armed && !previous.pulled && previous.leader == bot->GetGroup()->GetLeaderGuid() &&
        WorldTimer::getMSTimeDiff(previous.issued, now) < MPP::COMMAND_DEDUPE_MS) return true;
    std::vector<Player*> const members = MorogrimRoomMembers(bot);
    if (boss->IsInCombat() || std::any_of(members.begin(), members.end(), [](Player* p) { return p->IsInCombat(); }))
    {
        ai->TellPlayerNoFacing(requester, "Morogrim positions are only available before the pull.");
        return true;
    }
    for (Player* p : members) if (IsBotMember(p)) PrepareBear(p);
    Player *bossTank, *collector, *rounder;
    PrepullTanks(bot, members, bossTank, collector, rounder);
    if (!bossTank)
    {
        ai->TellPlayerNoFacing(requester, "Morogrim positions need a tank in his room.");
        return true;
    }
    float const* tankSpot = sPlayerbotAIConfig.morogrimSpot[MPP::BOSS_TANK];
    float const* ranged = sPlayerbotAIConfig.morogrimSpot[MPP::RANGED];
    float const* addSpot = sPlayerbotAIConfig.morogrimSpot[MPP::ADD_TANK];
    MorogrimPrepull base;
    base.armed = true;
    base.issued = now;
    base.leader = bot->GetGroup()->GetLeaderGuid();
    base.boss = boss->GetObjectGuid();
    base.bossTank = bossTank->GetObjectGuid();
    int staged = 0, index = 0;
    for (Player* p : members)
    {
        PlayerbotAI* pa = p->GetPlayerbotAI();
        if (!pa) continue;
        MorogrimPrepull mine = base;
        if (IsBotMember(p))
        {
            char const* role = "ranged_stack";
            float x = ranged[0], y = ranged[1], z = ranged[2];
            if (p == bossTank)
            {
                role = "boss_tank";
                MPP::BossTankDragSpot(tankSpot[0], tankSpot[1], x, y);
                z = FloorAt(p, x, y, tankSpot[2]);
            }
            else if (p == collector)
            {
                role = "murloc_tank";
                x = addSpot[0]; y = addSpot[1]; z = addSpot[2];
            }
            else if (p == rounder)
            {
                role = "rounder";
                x = addSpot[0]; y = addSpot[1]; z = addSpot[2];
            }
            else
            {
                // A small ring around the ranged marker so the stack does not stand inside one another.
                float const angle = float(index++) * 0.7854f;
                float const radius = index > 1 ? 2.0f : 0.0f;
                float const px = x + std::cos(angle) * radius, py = y + std::sin(angle) * radius;
                if (!sPlayerbotAIConfig.morogrimGraveAvoid || NearestGraveSpot(px, py) >= GraveAvoidRadius())
                {
                    x = px;
                    y = py;
                }
                z = FloorAt(p, x, y, ranged[2]);
            }
            float const safeRange = boss->GetAttackDistance(p) + MPP::PREPULL_ARRIVED + 1.0f;
            if (MPP::StandOutsideAggro(boss->GetPositionX(), boss->GetPositionY(), safeRange, x, y))
                z = FloorAt(p, x, y, z);
            mine.hasSpot = true;
            mine.x = x; mine.y = y; mine.z = z;
            ++staged;
            p->GetMotionMaster()->Clear(false, true);
            p->GetMotionMaster()->MoveIdle();
            p->StopMoving();
            if (!pa->HasStrategy("morogrim prepull", BotState::BOT_STATE_NON_COMBAT))
                pa->ChangeStrategy("+morogrim prepull", BotState::BOT_STATE_NON_COMBAT);
            GroupBotTrace::LogCcGate(pa, "morogrim_prepull", std::string("result=assigned;role=") + role +
                ";x=" + std::to_string(x) + ";y=" + std::to_string(y) + ";z=" + std::to_string(z));
        }
        SetPrepull(pa, mine);
    }
    std::ostringstream reply;
    reply << "Morogrim positions: " << staged << " bots to the configured positions. " << bossTank->GetName()
          << " stages outside body-pull range and tanks on the south side";
    if (collector) reply << ", " << collector->GetName() << " holds the murlocs";
    if (rounder) reply << ", " << rounder->GetName() << " rounds loose murlocs up";
    reply << "; everyone else stacks on the ranged spot. They hold until combat; pull starts it, positions cancel or follow cancels.";
    ai->TellPlayerNoFacing(requester, reply.str());
    return true;
}

bool Serpentshrine::MorogrimRequestPull(PlayerbotAI* ai, Player* requester)
{
    Player* bot = ai->GetBot();
    if (!requester || !bot->GetGroup() || requester->GetGroup() != bot->GetGroup() || !bot->IsAlive()) return false;
    Unit* boss = RoomMorogrim(ai);
    if (!boss || boss->IsInCombat() || !LayoutReady()) return false;
    // Without staging, "pull" keeps its normal meaning here (the player's target).
    MorogrimPrepull const own = PrepullOf(ai);
    if (!own.armed) return false;
    uint32 const now = WorldTimer::getMSTime();
    if (own.pulled && WorldTimer::getMSTimeDiff(own.pulled, now) < MPP::COMMAND_DEDUPE_MS) return true;
    std::vector<Player*> const members = MorogrimRoomMembers(bot);
    Player *bossTank, *collector, *rounder;
    PrepullTanks(bot, members, bossTank, collector, rounder);
    Player* puller = ElectMorogrimPuller(members, bossTank);
    if (!puller) return false;
    float px, py, pz;
    PullerSpotFor(puller, boss, px, py, pz);
    for (Player* p : members)
    {
        PlayerbotAI* pa = p->GetPlayerbotAI();
        if (!pa) continue;
        MorogrimPrepull plan = PrepullOf(pa);
        if (!plan.armed) continue;
        plan.pulled = now;
        plan.puller = puller->GetObjectGuid();
        if (bossTank) plan.bossTank = bossTank->GetObjectGuid();
        if (p == puller)
        {
            plan.issued = now;
            plan.hasSpot = true;
            plan.x = px; plan.y = py; plan.z = pz;
            plan.attempted = 0;
        }
        SetPrepull(pa, plan);
    }
    PlayerbotAI* pullerAi = puller->GetPlayerbotAI();
    if (!pullerAi->HasStrategy("morogrim prepull", BotState::BOT_STATE_NON_COMBAT))
        pullerAi->ChangeStrategy("+morogrim prepull", BotState::BOT_STATE_NON_COMBAT);
    puller->StopMoving();
    pullerAi->InterruptRest();
    pullerAi->ForceImmediateInternalUpdate();
    bool const hunter = puller->getClass() == CLASS_HUNTER;
    GroupBotTrace::LogCcGate(pullerAi, "morogrim_prepull", std::string("result=puller;hunter=") + (hunter ? "1" : "0") +
        ";x=" + std::to_string(px) + ";y=" + std::to_string(py));
    ai->TellPlayerNoFacing(requester, std::string(puller->GetName()) + " pulls Morogrim" +
        (hunter && bossTank ? std::string(" with Misdirection on ") + bossTank->GetName() : std::string(" with Faerie Fire")) +
        "; he runs onto his spot.");
    return true;
}

bool Serpentshrine::MorogrimPrepullHolding(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->GetMapId() != MAP_SERPENTSHRINE || !bot->GetGroup()) return false;
    MorogrimPrepull const plan = PrepullOf(ai);
    if (!plan.armed || plan.leader != bot->GetGroup()->GetLeaderGuid()) return false;
    uint32 const now = WorldTimer::getMSTime();
    return MPP::PrepullHolds(plan.armed, plan.hasSpot, WorldTimer::getMSTimeDiff(plan.issued, now), bot->IsInCombat(),
        plan.pulled != 0, plan.pulled ? WorldTimer::getMSTimeDiff(plan.pulled, now) : 0u);
}

bool Serpentshrine::MorogrimNeedsPrepullPosition(PlayerbotAI* ai)
{
    if (!MorogrimPrepullHolding(ai)) return false;
    Player* bot = ai->GetBot();
    MorogrimPrepull const plan = PrepullOf(ai);
    if (Distance3d(bot, plan.x, plan.y, plan.z) <= MPP::PREPULL_ARRIVED) return false;
    if (sServerFacade.isMoving(bot) && !plan.attempted) return true; // still on its follow path
    if (sServerFacade.isMoving(bot)) return false;
    return !plan.attempted || WorldTimer::getMSTimeDiff(plan.attempted, WorldTimer::getMSTime()) >= MPP::PREPULL_RETRY_MS;
}

bool Serpentshrine::MorogrimPrepullPosition(PlayerbotAI* ai)
{
    if (!MorogrimNeedsPrepullPosition(ai)) return false;
    Player* bot = ai->GetBot();
    MorogrimPrepull plan = PrepullOf(ai);
    plan.attempted = WorldTimer::getMSTime();
    SetPrepull(ai, plan);
    if (bot->IsMounted()) ai->Unmount();
    bot->GetMotionMaster()->Clear(false, true);
    bot->GetMotionMaster()->MoveIdle();
    bot->StopMoving();
    bot->GetMotionMaster()->MovePoint(bot->GetMapId(), plan.x, plan.y, plan.z, FORCED_MOVEMENT_RUN, true);
    bool const moved = sServerFacade.isMoving(bot);
    GroupBotTrace::LogCcGate(ai, "morogrim_prepull", std::string(moved ? "result=moving" : "result=move_failed") +
        ";x=" + std::to_string(plan.x) + ";y=" + std::to_string(plan.y) + ";z=" + std::to_string(plan.z));
    return moved;
}

Unit* Serpentshrine::MorogrimPrepullAttackTarget(PlayerbotAI* ai, Player** bossTank)
{
    Player* bot = ai->GetBot();
    if (bossTank) *bossTank = nullptr;
    if (!bot->IsAlive() || bot->GetMapId() != MAP_SERPENTSHRINE || !bot->GetGroup()) return nullptr;
    MorogrimPrepull const plan = PrepullOf(ai);
    if (!plan.pulled || plan.puller != bot->GetObjectGuid() ||
        WorldTimer::getMSTimeDiff(plan.pulled, WorldTimer::getMSTime()) >= MPP::PULL_WINDOW_MS) return nullptr;
    Unit* boss = Resolve(ai, plan.boss);
    if (!boss || !boss->IsAlive()) return nullptr;
    if (bossTank)
        if (Unit* tank = Resolve(ai, plan.bossTank); tank && tank != bot && tank->IsPlayer())
            *bossTank = static_cast<Player*>(tank);
    return boss;
}

namespace
{
    constexpr uint32 COUNCIL_ENTRIES[] = {NPC_KARATHRESS, NPC_TIDALVESS, NPC_SHARKKIS, NPC_CARIBDIS};
    constexpr uint32 SPITFIRE_TOTEM = 22091, FATHOM_LURKER = 22119, FATHOM_SPOREBAT = 22120, CARIBDIS_CYCLONE = 22104;
    constexpr uint32 HEALING_WAVE = 38330, SEAR_NOVA = 38445, BEAST_WITHIN = 38373;
    constexpr uint32 CURSE_OF_TONGUES = 1714, CURSE_OF_TONGUES_RANK_2 = 11719;
    constexpr int32 TONGUES_REFRESH_MS = 3000;
    constexpr int32 TONGUES_APPROACH_MS = 8000;
    constexpr uint32 INTERRUPT_FALLBACK_MS = 650;
    // Before 2026-12-03: constexpr uint32 SPITFIRE_BACKUP_MS = 4000; (all nearby ranged).
    constexpr uint32 CARIBDIS_MD_WINDOW_MS = 20000;
    constexpr uint32 CHAIN_HEAL_ROOT = 1064, CONSECRATION_ROOT = 26573, SEED_ROOT = 27243;
    constexpr uint32 SHIELD_BLOCK_ROOT = 2565, REVENGE_ROOT = 6572, SHIELD_BASH_ID = 72;
    constexpr int32 CARIBDIS_RAGE_RESERVE = 150;
    constexpr float COUNCIL_X = 456.869f, COUNCIL_Y = -539.741f, COUNCIL_Z = -7.46f;
    constexpr float CYCLONE_CLEAR = 11.5f, CARIBDIS_CYCLONE_CLEAR = 13.5f, LURKER_BLAST_CLEAR = 13.0f, NOVA_CLEAR = 13.0f;
    constexpr float WATER_BOLT_VOLLEY_TRIGGER = 48.0f, WATER_BOLT_VOLLEY_CLEAR = 50.5f;
    constexpr float HEALER_MAX_RANGE = 37.5f, BOSS_HEALER_MAX_RANGE = 27.0f, CARIBDIS_HEALER_MIN_CLEAR = 28.0f;
    constexpr float COUNCIL_THREAT = 600.0f, BOSS_HOLD_HEALTH = 83.0f;

    struct Station { float x, y; };
    // Rus's 17:42 GPS spot. Resolve Z from the encounter floor for the move.
    constexpr Station CARIBDIS_STATION = {503.114136f, -595.851624f};
    // Keep Tidalvess and Sharkkis >53 yd from Caribdis (safe from 45 yd Water Bolt Volley
    // for melee and north ranged) while still reachable from the northern edge of Caribdis's
    // 30 yd Counterspell circle (~(495, -567)), and >=18 yd apart for tank AoE.
    constexpr Station COUNCIL_STATIONS[] = {{456.0f, -552.0f}, {485.0f, -535.0f}, {475.0f, -550.0f}, CARIBDIS_STATION};

    int CouncilSlot(Unit const* unit)
    {
        if (unit)
            for (int i = 0; i < COUNCIL_SIZE; ++i)
                if (unit->GetEntry() == COUNCIL_ENTRIES[i]) return i;
        return -1;
    }

    bool CouncilSummon(Unit const* unit)
    {
        if (!unit) return false;
        uint32 const entry = unit->GetEntry();
        return entry == SPITFIRE_TOTEM || entry == FATHOM_LURKER || entry == FATHOM_SPOREBAT || entry == CARIBDIS_CYCLONE;
    }

    int CouncilTankRole(Player const* bot, KarathressEncounter const& fight)
    {
        for (int i = 0; i < COUNCIL_SIZE; ++i)
            if (fight.council[i] && bot == fight.tanks[i]) return i;
        return -1;
    }

    bool CouncilInGroup(Unit* member, Player* bot)
    {
        return member && member->IsPlayer() && Living(bot, static_cast<Player*>(member)) &&
            member->GetMap() == bot->GetMap() && InGroup(bot, static_cast<Player*>(member));
    }

    int CouncilPetRole(KarathressEncounter const& fight)
    {
        if (fight.council[SHARKKIS] && fight.tanks[SHARKKIS]) return SHARKKIS;
        if (fight.tanks[SHARKKIS] && CouncilTankRole(fight.tanks[SHARKKIS], fight) < 0) return SHARKKIS;
        return fight.tanks[TIDALVESS] && CouncilTankRole(fight.tanks[TIDALVESS], fight) < 0 ? TIDALVESS : KARATHRESS;
    }

    Player* CouncilOwner(KarathressEncounter const& fight, Unit* target)
    {
        int const slot = CouncilSlot(target);
        return fight.tanks[slot < 0 ? CouncilPetRole(fight) : slot];
    }

    float CouncilDistance(Unit* unit, Unit* other)
    {
        return Distance3d(unit, other->GetPositionX(), other->GetPositionY(), other->GetPositionZ());
    }

    float CouncilApproachRange(PlayerbotAI* ai)
    {
        float best = ai->GetRange("spell");
        Player* bot = ai->GetBot();
        auto probe = [&](char const* name)
        {
            float range = 0.0f;
            if (ai->GetSpellRange(name, &range) && range > best) best = range;
        };
        switch (bot->getClass())
        {
            case CLASS_MAGE: probe("frostbolt"); probe("fireball"); probe("arcane blast"); break;
            case CLASS_WARLOCK: probe("shadow bolt"); probe("incinerate"); break;
            case CLASS_HUNTER: probe("steady shot"); probe("auto shot"); break;
            case CLASS_DRUID: probe("starfire"); probe("wrath"); break;
            case CLASS_PRIEST: probe("mind blast"); probe("smite"); break;
            case CLASS_SHAMAN: probe("lightning bolt"); break;
            default: break;
        }
        return std::min(35.0f, std::max(26.0f, best - 1.5f));
    }

    char const* CouncilRangedInterrupt(Player const* player);
    bool CouncilKnowsSpell(Player* player, char const* name);
    bool CouncilBossDamageHold(KarathressEncounter const& fight, Unit* target);

    bool CouncilCaribdisRedirect(Player* hunter, KarathressEncounter const& fight)
    {
        Player* tank = fight.tanks[CARIBDIS];
        return tank && fight.council[CARIBDIS] && hunter->getClass() == CLASS_HUNTER &&
            hunter->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) &&
            hunter->getHostileRefManager().GetThreatRedirectionTarget() == tank;
    }

    Unit* CouncilRedirectTarget(Player* hunter, KarathressEncounter const& fight)
    {
        if (!hunter || hunter->getClass() != CLASS_HUNTER ||
            !hunter->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION)) return nullptr;
        Unit* redirectTank = hunter->getHostileRefManager().GetThreatRedirectionTarget();
        if (!redirectTank) return nullptr;
        if (CouncilCaribdisRedirect(hunter, fight)) return fight.council[CARIBDIS];
        if (fight.council[TIDALVESS] && redirectTank == fight.tanks[TIDALVESS]) return fight.council[TIDALVESS];
        if (fight.council[KARATHRESS] && redirectTank == fight.tanks[KARATHRESS] &&
            !CouncilBossDamageHold(fight, fight.council[KARATHRESS]))
            return fight.council[KARATHRESS];
        return nullptr;
    }

    bool TankHasIncomingMisdirection(Player* hunter, Player* tank)
    {
        if (!tank) return false;
        if (tank->HasAura(RaidMisdirectionPolicy::SPELL_ON_TANK)) return true;
        Group* group = hunter ? hunter->GetGroup() : nullptr;
        if (!group) return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == hunter || !member->IsAlive() || member->getClass() != CLASS_HUNTER) continue;
            if (member->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) &&
                member->getHostileRefManager().GetThreatRedirectionTarget() == tank)
                return true;
        }
        return false;
    }

    bool CouncilPullOrdered(KarathressEncounter const& fight)
    {
        for (int i = 0; i < COUNCIL_SIZE; ++i)
        {
            Player* tank = fight.tanks[i];
            if (!tank || !tank->IsAlive()) continue;
            if (CouncilSlot(tank->GetVictim()) >= 0) return true;
            if (PlayerbotAI* tankAi = tank->GetPlayerbotAI())
                if (Unit* current = tankAi->GetAiObjectContext()->GetValue<Unit*>("current target")->Get())
                    if (CouncilSlot(current) >= 0) return true;
        }
        return false;
    }

    bool CaribdisNeedsTonguesMove(Unit* caribdis)
    {
        if (!caribdis) return false;
        for (uint32 spell : {CURSE_OF_TONGUES, CURSE_OF_TONGUES_RANK_2})
            if (SpellAuraHolder* aura = caribdis->GetSpellAuraHolder(spell))
                if (aura->GetAuraDuration() < 0 || aura->GetAuraDuration() > TONGUES_APPROACH_MS) return false;
        return true;
    }

    bool CaribdisBackupInterruptReady(Player* member)
    {
        if (!member || !member->IsAlive() || member->IsCrowdControlled() || !member->GetPlayerbotAI()) return false;
        char const* name = CouncilRangedInterrupt(member);
        if (!name) return false;
        uint32 const id = member->GetPlayerbotAI()->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        return id && member->HasSpell(id) && member->IsSpellReady(id);
    }

    bool CaribdisNeedsSecondBackup(KarathressEncounter const& fight)
    {
        if (!fight.council[CARIBDIS] || !fight.interruptBackup2) return false;
        if (fight.tanks[CARIBDIS] && fight.tanks[CARIBDIS]->getClass() != CLASS_WARRIOR) return true;
        return !fight.interruptBackup || !CaribdisBackupInterruptReady(fight.interruptBackup);
    }

    float CaribdisDutyRange(PlayerbotAI* ai, KarathressEncounter const& fight)
    {
        Player* bot = ai->GetBot();
        Unit* caribdis = fight.council[CARIBDIS];
        if (!caribdis) return 0.0f;
        char const* spell = nullptr;
        if (bot == fight.tonguesWarlock)
        {
            if (CaribdisNeedsTonguesMove(caribdis)) spell = "curse of tongues";
        }
        else if (bot == fight.interruptBackup || (bot == fight.interruptBackup2 && CaribdisNeedsSecondBackup(fight)))
            spell = CouncilRangedInterrupt(bot);
        float range = 0.0f;
        return spell && ai->GetSpellRange(spell, &range) ? range : 0.0f;
    }

    bool CaribdisDutyNeedsPosition(Player* bot, Unit* caribdis, float range)
    {
        return caribdis && range > 0.0f && (CouncilDistance(bot, caribdis) > range - 1.0f ||
            !bot->IsWithinLOSInMap(caribdis));
    }

    Unit* CouncilApproachTarget(PlayerbotAI* ai, KarathressEncounter const& fight)
    {
        Player* bot = ai->GetBot();
        if (CouncilTankRole(bot, fight) >= 0 || PlayerbotAI::IsHeal(bot) ||
            ai->HasStrategy("stay", BotState::BOT_STATE_COMBAT)) return nullptr;
        Unit* target = GetKarathressTarget(ai, fight);
        Unit* guard = nullptr;
        Player* tank = nullptr;
        if ((CaribdisMisdirection(ai, guard, tank) || TidalvessMisdirection(ai, guard, tank) ||
            KarathressBossPickupMisdirection(ai, guard, tank)) &&
            !tank->HasAura(RaidMisdirectionPolicy::SPELL_ON_TANK))
            target = guard;
        if (!target) return nullptr;
        float const dpsRange = CouncilApproachRange(ai);
        float const dutyRange = CaribdisDutyRange(ai, fight);
        if (dutyRange > 0.0f && target != fight.council[CARIBDIS])
        {
            float const separation = CouncilDistance(target, fight.council[CARIBDIS]);
            if (separation > dutyRange + dpsRange + target->GetObjectBoundingRadius()) return nullptr;
            // Already at the target-facing edge of the Caribdis duty circle with sight.
            if (CouncilDistance(bot, target) <= separation - dutyRange + 4.5f && bot->IsWithinLOSInMap(target, true))
                return nullptr;
        }
        bool const inRange = ai->IsRanged(bot) ? bot->IsWithinDistInMap(target, dpsRange) :
            bot->CanReachWithMeleeAttack(target);
        return inRange && bot->IsWithinLOSInMap(target, true) ? nullptr : target;
    }

    Spell* CouncilCast(Unit* caster, uint32 id)
    {
        Spell* cast = caster ? caster->GetCurrentSpell(CURRENT_GENERIC_SPELL) : nullptr;
        return cast && cast->m_spellInfo->Id == id && cast->getState() <= SPELL_STATE_DELAYED ? cast : nullptr;
    }

    char const* CouncilRangedInterrupt(Player const* player)
    {
        switch (player->getClass())
        {
            case CLASS_MAGE: return "counterspell";
            case CLASS_SHAMAN: return "earth shock";
            case CLASS_HUNTER: return "silencing shot";
            case CLASS_PRIEST: return "silence";
            default: return nullptr;
        }
    }

    bool CouncilKnowsSpell(Player* player, char const* name)
    {
        return name && player->HasSpell(player->GetPlayerbotAI()->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get());
    }

    Unit* CouncilFocus(KarathressEncounter const& fight)
    {
        if (fight.council[TIDALVESS]) return fight.council[TIDALVESS];
        if (fight.council[SHARKKIS]) return fight.council[SHARKKIS];
        if (!fight.pets.empty()) return fight.pets.front();
        if (fight.council[CARIBDIS]) return fight.council[CARIBDIS];
        return fight.council[KARATHRESS];
    }

    bool CouncilCaribdisFocus(KarathressEncounter const& fight)
    {
        return fight.council[CARIBDIS] && CouncilFocus(fight) == fight.council[CARIBDIS];
    }

    bool CouncilReservedFromSpitfire(Player const* bot, KarathressEncounter const& fight)
    {
        // Both interrupt backups stay available; do not borrow the Tongues caster either.
        return bot == fight.interruptBackup || bot == fight.interruptBackup2 || bot == fight.tonguesWarlock;
    }

    bool CouncilPrimarySpitfireRanged(Player const* bot, KarathressEncounter const& fight)
    {
        return std::find(fight.totemDps.begin(), fight.totemDps.end(), bot) != fight.totemDps.end();
    }

    bool CouncilSpitfireReliefCommitted(PlayerbotAI* ai, ObjectGuid totem)
    {
        auto const state = ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state")->Get();
        return std::find(state.committedSpitfireRelief.begin(), state.committedSpitfireRelief.end(), totem) !=
            state.committedSpitfireRelief.end();
    }

    Player* CouncilSpitfireRelief(PlayerbotAI* ai, KarathressEncounter const& fight, Unit* totem)
    {
        if (totem->GetTypeId() != TYPEID_UNIT || !static_cast<Creature*>(totem)->IsTotem()) return nullptr;
        SpellEntry const* summon = sSpellTemplate.LookupEntry<SpellEntry>(totem->GetCreatedBySpellId());
        int32 const lifetime = summon ? GetSpellDuration(summon) : 0;
        uint32 const remaining = static_cast<Totem*>(totem)->GetTotemDuration();
        bool const needsHelp = KarathressSpitfirePolicy::EarlyRelief(lifetime, remaining, totem->GetHealthPercent());
        ObjectGuid const guid = totem->GetObjectGuid();
        Player* bot = ai->GetBot();
        Player* best = nullptr;
        bool bestCommitted = false, alreadyCalled = false;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || !member->IsInWorld() || member->GetMap() != bot->GetMap() ||
                !member->GetPlayerbotAI() || !ai->IsRanged(member) || PlayerbotAI::IsHeal(member) ||
                CouncilTankRole(member, fight) >= 0 || CouncilReservedFromSpitfire(member, fight) ||
                CouncilPrimarySpitfireRanged(member, fight))
                continue;
            PlayerbotAI* memberAi = member->GetPlayerbotAI();
            bool const committed = CouncilSpitfireReliefCommitted(memberAi, guid);
            alreadyCalled = alreadyCalled || committed;
            if (!member->IsAlive() || member->IsMounted() || member->GetTransport() || !member->CanAttack(totem) ||
                member->HasAuraType(SPELL_AURA_MOD_STUN) || member->HasAuraType(SPELL_AURA_MOD_FEAR) ||
                KarathressUrgent(member, fight) || !member->IsWithinDistInMap(totem, CouncilApproachRange(memberAi)) ||
                !member->IsWithinLOSInMap(totem, true))
                continue;
            if (KarathressSpitfirePolicy::PreferRelief(member->GetGUIDLow(), committed,
                    best ? best->GetGUIDLow() : 0, bestCommitted))
            {
                best = member;
                bestCommitted = committed;
            }
        }
        return needsHelp || alreadyCalled ? best : nullptr;
    }

    bool CouncilTotemDuty(PlayerbotAI* ai, KarathressEncounter const& fight, Unit* totem)
    {
        Player* bot = ai->GetBot();
        bool const caribdisFocus = CouncilCaribdisFocus(fight);
        if (caribdisFocus ? CouncilReservedFromSpitfire(bot, fight) :
            (bot == fight.interruptBackup ||
             (bot == fight.interruptBackup2 && CaribdisNeedsSecondBackup(fight)) ||
             (bot == fight.tonguesWarlock && CaribdisNeedsTonguesMove(fight.council[CARIBDIS]))))
            return false;
        // During Caribdis focus, melee DPS and the boss backup tank stay near Karathress
        // to destroy his Spitfire Totems immediately before they wipe the raid.
        if (caribdisFocus && (!ai->IsRanged(bot) && !PlayerbotAI::IsHeal(bot)))
            return true;
        if (!caribdisFocus || CouncilPrimarySpitfireRanged(bot, fight))
            return true;
        // Before 2026-12-03 the four-second fallback admitted every eligible ranged bot.
        // Elect a single extra ranged bot in place; if it loses eligibility another can take over.
        return ai->IsRanged(bot) && CouncilSpitfireRelief(ai, fight, totem) == bot;
    }

    Player* CouncilHealerTarget(Player const* healer, KarathressEncounter const& fight)
    {
        if (healer == fight.bossHealer && fight.council[KARATHRESS]) return fight.tanks[KARATHRESS];
        return healer == fight.healer && fight.council[CARIBDIS] ? fight.tanks[CARIBDIS] : nullptr;
    }

    bool CouncilBossDamageHold(KarathressEncounter const& fight, Unit* target)
    {
        return target && target == fight.council[KARATHRESS] && CouncilFocus(fight) != target &&
            target->GetHealthPercent() < BOSS_HOLD_HEALTH &&
            target->GetVictim() == fight.tanks[KARATHRESS] && fight.tanks[KARATHRESS] &&
            target->getThreatManager().getThreat(fight.tanks[KARATHRESS]) >= COUNCIL_THREAT;
    }

    Unit* CouncilSurgeSource(KarathressEncounter const& fight)
    {
        return fight.council[CARIBDIS] ? fight.council[CARIBDIS] : fight.council[KARATHRESS];
    }

    bool CaribdisSeparated(KarathressEncounter const& fight)
    {
        Unit* caribdis = fight.council[CARIBDIS];
        if (!caribdis || CouncilCaribdisFocus(fight)) return false;
        return (fight.council[KARATHRESS] && CouncilDistance(caribdis, fight.council[KARATHRESS]) > 25.0f) ||
            caribdis->GetPositionY() < -570.0f;
    }

    bool AvoidsWaterBoltVolley(PlayerbotAI* ai, KarathressEncounter const& fight)
    {
        if (!CaribdisSeparated(fight)) return false;
        Player* bot = ai->GetBot();
        if (CouncilTankRole(bot, fight) >= 0 || bot == fight.healer) return false;
        if (CaribdisDutyRange(ai, fight) > 0.0f) return false;
        return PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot);
    }

    Player* CouncilLiveTankHolder(KarathressEncounter const& fight, Player* bot, Unit* target)
    {
        Unit* victim = target ? target->GetVictim() : nullptr;
        if (!victim || !CouncilInGroup(victim, bot)) return nullptr;
        Player* holder = static_cast<Player*>(victim);
        if (holder == CouncilOwner(fight, target) || CouncilTankRole(holder, fight) >= 0 ||
            PlayerbotAI::IsTank(holder) ||
            (holder->getClass() == CLASS_WARRIOR && holder->HasAura(71)) ||
            (holder->getClass() == CLASS_DRUID && holder->HasAura(9634)))
            return holder;
        return nullptr;
    }

    bool CouncilThreatReady(KarathressEncounter const& fight, Player* bot, Unit* target)
    {
        Player* tank = CouncilOwner(fight, target);
        if (bot == tank) return true;
        // Accept any living raid tank holding the target so a swapped pull or handoff
        // never freezes all raid DPS with target=none.
        Player* holder = CouncilLiveTankHolder(fight, bot, target);
        if (!holder) return false;
        if (bot == holder) return true;
        // Pet-style summons can have a controlled victim without a native threat list.
        if (CouncilSlot(target) < 0 && !target->CanHaveThreatList()) return true;
        auto& threat = target->getThreatManager();
        float const own = bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) &&
            target == fight.council[KARATHRESS] ? 0.0f : threat.getThreat(bot);
        return threat.getThreat(holder) >= COUNCIL_THREAT &&
            HP::ThreatReady(own, bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f, threat.getThreat(holder), true);
    }

    bool CouncilTankMayTaunt(KarathressEncounter const& fight, Player* bot, Unit* target)
    {
        if (!target || (CouncilSlot(target) < 0 &&
            std::find(fight.pets.begin(), fight.pets.end(), target) == fight.pets.end()) ||
            CouncilOwner(fight, target) != bot || target->GetVictim() == bot)
            return false;
        // Avoid an endless taunt war if two tanks swapped taunt-resistant council members
        // and each is holding a single live council member.
        if (CouncilSlot(target) >= 0 && target->GetVictim() && CouncilInGroup(target->GetVictim(), bot))
        {
            Player* holder = static_cast<Player*>(target->GetVictim());
            int const holderRole = CouncilTankRole(holder, fight);
            if (holderRole >= 0 && fight.council[holderRole] && fight.council[holderRole]->GetVictim() == bot)
                return false;
        }
        return true;
    }

    // After Tidalvess and Sharkkis (and pets) are dead and while both the boss tank and
    // Caribdis tank are alive, assign the freed 2nd tank (Sharkkis tank preferred, e.g. Jedut)
    // to build #2 threat on Karathress under the MT's threat and above the 83% hold threshold.
    Player* CouncilBossBackupTank(KarathressEncounter const& fight)
    {
        if (!fight.active || !fight.council[KARATHRESS] || !CouncilCaribdisFocus(fight)) return nullptr;
        Player* mt = fight.tanks[KARATHRESS];
        Player* caribTank = fight.tanks[CARIBDIS];
        if (!mt || !caribTank || mt == caribTank) return nullptr;
        for (int pass = 0; pass < 2; ++pass)
            for (int slot : {TIDALVESS, SHARKKIS})
                if (Player* spare = fight.tanks[slot])
                    if (spare != mt && spare != caribTank && (pass == 1 || spare->getClass() != CLASS_PALADIN))
                        return spare;
        return nullptr;
    }

    bool CaribdisInCyclone(KarathressEncounter const& fight)
    {
        Unit* caribdis = fight.council[CARIBDIS];
        if (!caribdis) return false;
        return std::any_of(fight.cyclones.begin(), fight.cyclones.end(), [&](Unit* cyclone)
        {
            return CouncilDistance(caribdis, cyclone) < CARIBDIS_CYCLONE_CLEAR;
        });
    }

    bool CouncilMeleeBossGuard(PlayerbotAI* ai, KarathressEncounter const& fight)
    {
        Player* bot = ai->GetBot();
        return fight.active && CouncilCaribdisFocus(fight) && fight.council[KARATHRESS] &&
            !ai->IsRanged(bot) && !PlayerbotAI::IsHeal(bot) &&
            CouncilTankRole(bot, fight) < 0 && bot != CouncilBossBackupTank(fight);
    }

    bool LurkerDeathDanger(Player* bot, Unit* target)
    {
        return target && target->GetEntry() == FATHOM_LURKER && target->GetHealthPercent() < 30.0f &&
            CouncilDistance(bot, target) < LURKER_BLAST_CLEAR;
    }

    bool CouncilAttackAllowed(PlayerbotAI* ai, KarathressEncounter const& fight, Unit* target)
    {
        if (!fight.active || !target || (CouncilSlot(target) < 0 && !CouncilSummon(target))) return true;
        Player* bot = ai->GetBot();
        if (Unit* redirect = CouncilRedirectTarget(bot, fight)) return target == redirect && bot->CanAttack(target);
        if (PlayerbotAI::IsHeal(bot) || target->GetEntry() == CARIBDIS_CYCLONE) return false;
        int const role = CouncilTankRole(bot, fight);
        if (target->GetEntry() == SPITFIRE_TOTEM)
        {
            if (role >= 0) return false;
            return CouncilTotemDuty(ai, fight, target) && bot->CanAttack(target);
        }
        if (CouncilBossDamageHold(fight, target)) return false;
        if (CouncilOwner(fight, target) == bot) return true;
        if ((bot == CouncilBossBackupTank(fight) || CouncilMeleeBossGuard(ai, fight)) && target == fight.council[KARATHRESS])
            return CouncilThreatReady(fight, bot, target);
        if (role >= 0 || LurkerDeathDanger(bot, target)) return false;
        if (target != CouncilFocus(fight)) return false;
        return CouncilThreatReady(fight, bot, target);
    }
}

namespace
{
    KarathressEncounter BuildKarathressEncounter(PlayerbotAI* ai, bool allowPrePull)
    {
        KarathressEncounter fight;
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->GetGroup() || bot->GetMapId() != MAP_SERPENTSHRINE ||
            std::hypot(bot->GetPositionX() - COUNCIL_X, bot->GetPositionY() - COUNCIL_Y) > 125.0f) return fight;
        auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData());
        if (!instance) return fight;
        std::array<ObjectGuid, COUNCIL_SIZE> sources;
        bool anyAlive = false;
        for (int i = 0; i < COUNCIL_SIZE; ++i)
        {
            Creature* creature = instance->GetSingleCreatureFromStorage(COUNCIL_ENTRIES[i], true);
            if (!creature || !creature->IsInWorld() || creature->GetMap() != bot->GetMap()) continue;
            sources[i] = creature->GetObjectGuid();
            if (!creature->IsAlive()) continue;
            if (creature->GetCombatManager().IsEvadingHome()) return KarathressEncounter();
            fight.council[i] = creature;
            anyAlive = true;
            fight.active = fight.active || IsGroupEngagedAoeTarget(ai, creature);
        }
        if (!fight.active && (!allowPrePull || !anyAlive)) return fight;

        auto* value = ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state");
        auto state = value->Get();
        uint32 const now = WorldTimer::getMSTime();
        if (fight.active)
        {
            if (!state.started)
            {
                state.started = now;
                value->Set(state);
            }
            if (!state.summonScan || WorldTimer::getMSTimeDiff(state.summonScan, now) >= 450)
            {
                std::list<Unit*> units;
                struct SummonCheck
                {
                    Player* bot;
                    WorldObject const& GetFocusObject() const { return *bot; }
                    bool operator()(Unit* unit) const { return CouncilSummon(unit) && unit->IsAlive() && bot->IsWithinDistInMap(unit, 125.0f); }
                } check{bot};
                MaNGOS::UnitListSearcher<SummonCheck> searcher(units, check);
                Cell::VisitAllObjects(bot, searcher, 125.0f, true);
                state.summons.clear();
                for (Unit* unit : units)
                {
                    ObjectGuid const owner = unit->GetSpawnerGuid();
                    if (owner && std::find(sources.begin(), sources.end(), owner) != sources.end())
                        state.summons.push_back(unit->GetObjectGuid());
                }
                state.summonScan = now;
                value->Set(state);
            }
            for (ObjectGuid const& guid : state.summons)
                if (Unit* unit = Resolve(ai, guid))
                {
                    if (unit->GetEntry() == CARIBDIS_CYCLONE) fight.cyclones.push_back(unit);
                    else if (unit->GetEntry() == SPITFIRE_TOTEM) fight.totems.push_back(unit);
                    else fight.pets.push_back(unit);
                }
            // Both fire totems are stored in their owner's active fire slot. This catches
            // a fresh spawn before the scan and uses the native ownership relationship.
            for (int slot : {KARATHRESS, TIDALVESS})
                if (fight.council[slot])
                    if (Totem* totem = fight.council[slot]->GetTotem(TOTEM_SLOT_FIRE))
                        if (totem->GetEntry() == SPITFIRE_TOTEM && totem->IsAlive() &&
                            std::find(fight.totems.begin(), fight.totems.end(), totem) == fight.totems.end()) fight.totems.push_back(totem);
            std::sort(fight.pets.begin(), fight.pets.end(), [](Unit* a, Unit* b)
            {
                if (a->GetEntry() != b->GetEntry()) return a->GetEntry() == FATHOM_SPOREBAT;
                return a->GetObjectGuid() < b->GetObjectGuid();
            });
        }

        auto tanks = GroupTanks(bot);
        auto inRoom = [bot](Player* member)
        {
            return Living(bot, member) && member->GetMap() == bot->GetMap() &&
                std::hypot(member->GetPositionX() - COUNCIL_X, member->GetPositionY() - COUNCIL_Y) < 105.0f;
        };
        tanks.erase(std::remove_if(tanks.begin(), tanks.end(), [&](Player* tank) { return !inRoom(tank); }), tanks.end());
        // Sort deterministically by GUID, never live GetMaxHealth(): HP buffs or form shifts
        // mid-fight previously swapped Karathress and Sharkkis tanks and froze all raid DPS.
        std::sort(tanks.begin(), tanks.end(), [](Player* a, Player* b)
        {
            return a->GetObjectGuid() < b->GetObjectGuid();
        });
        auto fill = [&](int slot, auto predicate)
        {
            if (fight.tanks[slot]) return;
            auto it = std::find_if(tanks.begin(), tanks.end(), predicate);
            if (it == tanks.end()) return;
            fight.tanks[slot] = *it;
            tanks.erase(it);
        };
        auto any = [](Player*) { return true; };
        fill(KARATHRESS, [bot](Player* tank)
        {
            return tank->GetObjectGuid() == bot->GetGroup()->GetMainTankGuid() || IsMaintank(tank->GetPlayerbotAI());
        });
        if (fight.tanks[KARATHRESS] || tanks.size() > 1)
            fill(CARIBDIS, [](Player* tank) { return tank->getClass() == CLASS_WARRIOR; });
        fill(SHARKKIS, [](Player* tank) { return IsOfftank2(tank->GetPlayerbotAI()); });
        // Prefer Protection Paladin on Sharkkis + pet (multi-target) and Feral Druid on Tidalvess (1st kill target).
        fill(SHARKKIS, [](Player* tank) { return tank->getClass() == CLASS_PALADIN; });
        fill(TIDALVESS, [](Player* tank) { return IsOfftank(tank->GetPlayerbotAI()) && !IsOfftank2(tank->GetPlayerbotAI()); });
        fill(TIDALVESS, [](Player* tank) { return tank->getClass() == CLASS_DRUID; });
        fill(KARATHRESS, any);
        fill(CARIBDIS, [](Player* tank) { return tank->getClass() == CLASS_WARRIOR; });
        fill(SHARKKIS, [](Player* tank) { return tank->getClass() == CLASS_DRUID; });
        for (int slot : {TIDALVESS, SHARKKIS, CARIBDIS}) fill(slot, any);
        // 2026-11-29: If a warrior is in Defensive Stance at fight start, latch them as the 4th tank (Caribdis);
        // otherwise fall back to a Retribution Paladin or Arms/Fury Warrior.
        if (fight.council[CARIBDIS])
        {
            auto alreadyAssigned = [&](Player* p)
            {
                return p == fight.tanks[KARATHRESS] || p == fight.tanks[TIDALVESS] || p == fight.tanks[SHARKKIS];
            };
            if (!state.caribdisTankChecked || !fight.active)
            {
                Player* chosen = fight.tanks[CARIBDIS];
                if (!chosen)
                {
                    auto pickBest = [&](auto predicate) -> Player*
                    {
                        Player* best = nullptr;
                        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                        {
                            Player* member = ref->getSource();
                            if (!inRoom(member) || alreadyAssigned(member) || !predicate(member)) continue;
                            if (!best) { best = member; continue; }
                            bool const memberBot = member->GetPlayerbotAI() != nullptr;
                            bool const bestBot = best->GetPlayerbotAI() != nullptr;
                            if (memberBot != bestBot) { if (memberBot) best = member; continue; }
                            if (member->GetObjectGuid() < best->GetObjectGuid()) best = member;
                        }
                        return best;
                    };
                    chosen = pickBest([](Player* m) { return m->getClass() == CLASS_WARRIOR && m->HasAura(71); });
                    if (!chosen)
                        chosen = pickBest([](Player* m)
                        {
                            if (PlayerbotAI::IsHeal(m)) return false;
                            int const tab = AiFactory::GetPlayerSpecTab(m);
                            return (m->getClass() == CLASS_PALADIN && tab == 2) ||
                                (m->getClass() == CLASS_WARRIOR && (tab == 0 || tab == 1));
                        });
                }
                fight.tanks[CARIBDIS] = chosen;
                if (fight.active)
                {
                    state.caribdisTank = chosen ? chosen->GetObjectGuid() : ObjectGuid();
                    state.caribdisTankChecked = true;
                    value->Set(state);
                }
            }
            else if (!fight.tanks[CARIBDIS] && state.caribdisTank)
            {
                for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* member = ref->getSource();
                    if (member && member->GetObjectGuid() == state.caribdisTank && inRoom(member) && !alreadyAssigned(member))
                    {
                        fight.tanks[CARIBDIS] = member;
                        break;
                    }
                }
            }
        }
        // Once an assigned guard is dead, its tank can cover an empty live slot.
        for (int slot : {TIDALVESS, SHARKKIS, CARIBDIS})
            if (fight.council[slot] && !fight.tanks[slot])
                for (int spare : {TIDALVESS, SHARKKIS, CARIBDIS})
                    if (!fight.council[spare] && fight.tanks[spare])
                    {
                        std::swap(fight.tanks[slot], fight.tanks[spare]);
                        break;
                    }
        if (!fight.active) return fight;
        if (fight.council[CARIBDIS])
        {
            auto precedes = [](Player* member, Player* other, uint8 preferredClass)
            {
                if (!other) return true;
                bool const preferred = member->getClass() == preferredClass;
                if (preferred != (other->getClass() == preferredClass)) return preferred;
                return member->GetObjectGuid() < other->GetObjectGuid();
            };
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!inRoom(member) || CouncilTankRole(member, fight) >= 0) continue;
                if (PlayerbotAI::IsHeal(member))
                {
                    // Reserve one healer for the separated tank, preferring a bot so it can move itself.
                    if (!fight.healer || (member->GetPlayerbotAI() && !fight.healer->GetPlayerbotAI()) ||
                        (bool(member->GetPlayerbotAI()) == bool(fight.healer->GetPlayerbotAI()) &&
                            member->GetObjectGuid() < fight.healer->GetObjectGuid())) fight.healer = member;
                }
                else if (member->GetPlayerbotAI() && ai->IsRanged(member))
                {
                    if (member->getClass() == CLASS_WARLOCK && precedes(member, fight.tonguesWarlock, CLASS_WARLOCK) &&
                        CouncilKnowsSpell(member, "curse of tongues")) fight.tonguesWarlock = member;
                    if (CouncilKnowsSpell(member, CouncilRangedInterrupt(member)))
                    {
                        if (precedes(member, fight.interruptBackup, CLASS_MAGE))
                        {
                            if (fight.interruptBackup && precedes(fight.interruptBackup, fight.interruptBackup2, CLASS_MAGE))
                                fight.interruptBackup2 = fight.interruptBackup;
                            fight.interruptBackup = member;
                        }
                        else if (member != fight.interruptBackup && precedes(member, fight.interruptBackup2, CLASS_MAGE))
                            fight.interruptBackup2 = member;
                    }
                }
            }
            if (CouncilCaribdisFocus(fight))
                for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* member = ref->getSource();
                    if (!inRoom(member) || !member->GetPlayerbotAI() || !ai->IsRanged(member) || PlayerbotAI::IsHeal(member) ||
                        CouncilTankRole(member, fight) >= 0 || CouncilReservedFromSpitfire(member, fight)) continue;
                    for (Player*& assigned : fight.totemDps)
                        if (precedes(member, assigned, CLASS_HUNTER))
                        {
                            std::swap(member, assigned);
                            if (!member) break;
                        }
                }
        }
        if (fight.council[KARATHRESS] && fight.tanks[KARATHRESS])
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!inRoom(member) || member == fight.healer || !member->GetPlayerbotAI() ||
                    CouncilTankRole(member, fight) >= 0 || !PlayerbotAI::IsHeal(member)) continue;
                if (!fight.bossHealer || member->GetObjectGuid() < fight.bossHealer->GetObjectGuid()) fight.bossHealer = member;
            }
        return fight;
    }
}

KarathressEncounter Serpentshrine::GetKarathressEncounter(PlayerbotAI* ai)
{
    return BuildKarathressEncounter(ai, false);
}

Unit* Serpentshrine::GetKarathressPullTarget(PlayerbotAI* ai, Unit* anchor)
{
    if (!ai || !anchor || CouncilSlot(anchor) < 0) return nullptr;
    auto const fight = BuildKarathressEncounter(ai, true);
    int const role = CouncilTankRole(ai->GetBot(), fight);
    return role >= 0 ? fight.council[role] : nullptr;
}

Unit* Serpentshrine::GetKarathressSpitfirePriority(PlayerbotAI* ai, KarathressEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active || !CouncilMeleeBossGuard(ai, fight)) return nullptr;
    ObjectGuid const retained = ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state")->Get().spitfirePriority;
    if (!retained) return nullptr;
    for (Unit* unit : fight.totems)
        if (unit->GetObjectGuid() == retained && unit->IsAlive() && CouncilAttackAllowed(ai, fight, unit) &&
            CouncilDistance(bot, unit) <= sPlayerbotAIConfig.sightDistance)
            return unit;
    return nullptr;
}

void Serpentshrine::RememberKarathressSpitfireTarget(PlayerbotAI* ai, KarathressEncounter const& fight, Unit* target)
{
    Player* bot = ai->GetBot();
    if (!fight.active || !CouncilCaribdisFocus(fight) || !target || !target->IsAlive() ||
        target->GetEntry() != SPITFIRE_TOTEM || !CouncilAttackAllowed(ai, fight, target))
        return;
    auto* value = ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state");
    auto state = value->Get();
    ObjectGuid const guid = target->GetObjectGuid();
    if (CouncilMeleeBossGuard(ai, fight))
    {
        if (state.spitfirePriority == guid) return;
        state.spitfirePriority = guid;
    }
    else
    {
        if (!ai->IsRanged(bot) || CouncilPrimarySpitfireRanged(bot, fight) ||
            std::find(state.committedSpitfireRelief.begin(), state.committedSpitfireRelief.end(), guid) !=
                state.committedSpitfireRelief.end())
            return;
        state.committedSpitfireRelief.push_back(guid);
        GroupBotTrace::LogReason(ai, "karathress", "spitfire_ranged_relief", target);
    }
    value->Set(state);
}

Unit* Serpentshrine::GetKarathressTarget(PlayerbotAI* ai, KarathressEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active || PlayerbotAI::IsHeal(bot)) return nullptr;
    if (CouncilCaribdisRedirect(bot, fight)) return fight.council[CARIBDIS];
    if (Unit* redirect = CouncilRedirectTarget(bot, fight)) return redirect;
    int const role = CouncilTankRole(bot, fight);
    if (role == KARATHRESS || role == CARIBDIS)
    {
        if (role == KARATHRESS && bot == fight.tanks[CouncilPetRole(fight)])
            for (Unit* pet : fight.pets)
                if (pet->GetVictim() != bot && bot->CanReachWithMeleeAttack(pet) && fight.council[KARATHRESS]->GetVictim() == bot)
                    return pet;
        return CouncilBossDamageHold(fight, fight.council[role]) ? nullptr : fight.council[role];
    }
    if (bot == fight.tanks[CouncilPetRole(fight)])
        for (Unit* pet : fight.pets)
            if (pet->GetVictim() != bot) return pet;
    if (role >= 0) return fight.council[role];
    // Mechanic priority survives StopAttumenDamage clearing current target during an escape.
    if (Unit* retained = GetKarathressSpitfirePriority(ai, fight)) return retained;
    Unit* focus = CouncilFocus(fight);
    Unit* current = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    Unit* totem = nullptr;
    for (Unit* unit : fight.totems)
    {
        if (!unit->IsAlive() || !CouncilAttackAllowed(ai, fight, unit) || CouncilDistance(bot, unit) > sPlayerbotAIConfig.sightDistance) continue;
        if (unit == current) return unit;
        if (!totem || CouncilDistance(bot, unit) < CouncilDistance(bot, totem) ||
            (CouncilDistance(bot, unit) == CouncilDistance(bot, totem) && unit->GetObjectGuid() < totem->GetObjectGuid()))
            totem = unit;
    }
    if (totem) return totem;
    if ((bot == CouncilBossBackupTank(fight) || CouncilMeleeBossGuard(ai, fight)) && fight.council[KARATHRESS])
        return CouncilAttackAllowed(ai, fight, fight.council[KARATHRESS]) ? fight.council[KARATHRESS] : nullptr;
    return focus && CouncilAttackAllowed(ai, fight, focus) ? focus : nullptr;
}

bool Serpentshrine::CaribdisMisdirection(PlayerbotAI* ai, Unit*& guard, Player*& tank)
{
    Player* hunter = ai->GetBot();
    constexpr uint32 md = RaidMisdirectionPolicy::SPELL_MISDIRECTION;
    if (hunter->GetMapId() != MAP_SERPENTSHRINE || hunter->getClass() != CLASS_HUNTER ||
        !hunter->HasSpell(md) || !hunter->IsSpellReady(md) || hunter->HasAura(md)) return false;
    auto const fight = BuildKarathressEncounter(ai, true);
    Unit* caribdis = fight.council[CARIBDIS];
    Player* owner = fight.tanks[CARIBDIS];
    if (!caribdis || !owner || owner == hunter || TankHasIncomingMisdirection(hunter, owner)) return false;
    if (fight.active)
    {
        if (!caribdis->IsInCombat() ||
            (caribdis->GetVictim() == owner && caribdis->getThreatManager().getThreat(owner) >= COUNCIL_THREAT)) return false;
        auto const state = ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state")->Get();
        if (!state.started || WorldTimer::getMSTimeDiff(state.started, WorldTimer::getMSTime()) >= CARIBDIS_MD_WINDOW_MS) return false;
    }
    else if (!CouncilPullOrdered(fight))
        return false;
    guard = caribdis;
    tank = owner;
    return true;
}

bool Serpentshrine::TidalvessMisdirection(PlayerbotAI* ai, Unit*& guard, Player*& tank)
{
    Player* hunter = ai->GetBot();
    constexpr uint32 md = RaidMisdirectionPolicy::SPELL_MISDIRECTION;
    if (hunter->GetMapId() != MAP_SERPENTSHRINE || hunter->getClass() != CLASS_HUNTER ||
        !hunter->HasSpell(md) || !hunter->IsSpellReady(md) || hunter->HasAura(md)) return false;
    auto const fight = BuildKarathressEncounter(ai, true);
    Unit* tidalvess = fight.council[TIDALVESS];
    Player* owner = fight.tanks[TIDALVESS];
    if (!tidalvess || !owner || owner == hunter || TankHasIncomingMisdirection(hunter, owner)) return false;
    if (fight.active)
    {
        if (!tidalvess->IsInCombat() ||
            (tidalvess->GetVictim() == owner &&
                !RaidMisdirectionPolicy::PullWindow(tidalvess->getThreatManager().getThreat(owner)))) return false;
        auto const state = ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state")->Get();
        if (!state.started || WorldTimer::getMSTimeDiff(state.started, WorldTimer::getMSTime()) >= CARIBDIS_MD_WINDOW_MS) return false;
    }
    else if (!CouncilPullOrdered(fight))
        return false;
    guard = tidalvess;
    tank = owner;
    return true;
}

bool Serpentshrine::KarathressBossPickupMisdirection(PlayerbotAI* ai, Unit*& boss, Player*& tank)
{
    Player* hunter = ai->GetBot();
    constexpr uint32 md = RaidMisdirectionPolicy::SPELL_MISDIRECTION;
    if (hunter->GetMapId() != MAP_SERPENTSHRINE || hunter->getClass() != CLASS_HUNTER ||
        !hunter->HasSpell(md) || !hunter->IsSpellReady(md) || hunter->HasAura(md)) return false;
    auto const fight = GetKarathressEncounter(ai);
    Unit* karathress = fight.council[KARATHRESS];
    Player* owner = fight.tanks[KARATHRESS];
    if (!fight.active || !karathress || !karathress->IsInCombat() || !owner || owner == hunter ||
        TankHasIncomingMisdirection(hunter, owner)) return false;
    auto const state = ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state")->Get();
    bool const afterOpener = state.started &&
        WorldTimer::getMSTimeDiff(state.started, WorldTimer::getMSTime()) >= CARIBDIS_MD_WINDOW_MS;
    bool const loose = karathress->GetVictim() != owner;
    bool const lowReplacementThreat = afterOpener &&
        RaidMisdirectionPolicy::PullWindow(karathress->getThreatManager().getThreat(owner));
    if (!loose && !lowReplacementThreat) return false;
    // During the opener let Caribdis and Tidalvess pickups take priority unless Karathress is loose.
    if (!afterOpener && !loose) return false;
    boss = karathress;
    tank = owner;
    return true;
}

bool Serpentshrine::IsKarathressSpitfireTotem(Unit const* target)
{
    return target && target->GetEntry() == SPITFIRE_TOTEM && target->GetMapId() == MAP_SERPENTSHRINE;
}

bool Serpentshrine::KarathressMoving(Player* bot, KarathressState const& state)
{
    if (!state.lastMove || bot->IsStopped() || WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) >= 9000)
        return false;
    auto const motion = bot->GetMotionMaster()->GetCurrentMovementGeneratorType();
    return motion == PATH_MOTION_TYPE || motion == POINT_MOTION_TYPE;
}

bool Serpentshrine::KarathressMoving(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    return bot->GetMapId() == MAP_SERPENTSHRINE && ai->HasStrategy("karathress", BotState::BOT_STATE_COMBAT) &&
        KarathressMoving(bot, ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state")->Get());
}

bool Serpentshrine::KarathressDutyHoldsPosition(PlayerbotAI* ai, KarathressEncounter const& fight)
{
    return fight.active && CaribdisDutyRange(ai, fight) > 0.0f;
}

bool Serpentshrine::KarathressAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    return (CouncilSlot(target) < 0 && !CouncilSummon(target)) ||
        CouncilAttackAllowed(ai, GetKarathressEncounter(ai), target);
}

std::string Serpentshrine::GetCaribdisInterrupt(PlayerbotAI* ai, KarathressEncounter const& fight)
{
    Unit* caribdis = fight.council[CARIBDIS];
    Spell* heal = CouncilCast(caribdis, HEALING_WAVE);
    if (!heal || !heal->IsInterruptible()) return {};
    Player* bot = ai->GetBot();
    auto ready = [&](Player* candidate, char const* name, bool melee)
    {
        // Interrupts are instant and do not delay hazard movement; do not drop them for
        // a nearby cyclone or Nova warning.
        if (!name || !CouncilInGroup(candidate, bot) || candidate->IsCrowdControlled() ||
            !candidate->IsWithinDistInMap(caribdis, 40.0f) || candidate->IsInWater() ||
            !candidate->IsWithinLOSInMap(caribdis)) return false;
        PlayerbotAI* candidateAI = candidate->GetPlayerbotAI();
        if (!candidateAI) return false;
        if (Spell* channel = candidate->GetCurrentSpell(CURRENT_CHANNELED_SPELL); channel && !channel->CanBeInterrupted()) return false;
        uint32 const id = candidateAI->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
        if (!spell || !candidate->HasSpell(id) || !candidate->IsSpellReady(id) || candidate->HasGCD(spell) ||
            GetSpellCastTime(spell, candidate)) return false;
        SpellCastResult result = SPELL_CAST_OK;
        if (candidateAI->CanCastSpell(name, caribdis, 0, nullptr, false, false, false, &result)) return true;
        float range = 0.0f;
        return result == SPELL_FAILED_SPELL_IN_PROGRESS && (melee ? candidate->CanReachWithMeleeAttack(caribdis) :
            candidateAI->GetSpellRange(name, &range) && candidate->IsWithinDistInMap(caribdis, range));
    };

    Player* best = nullptr;
    char const* bestSpell = nullptr;
    char const* ownSpell = nullptr;
    int bestPriority = 5;
    auto consider = [&](Player* candidate, char const* name, int priority, bool melee)
    {
        if (!ready(candidate, name, melee)) return false;
        if (candidate == bot) ownSpell = name;
        if (priority < bestPriority || (priority == bestPriority && candidate->GetObjectGuid() < best->GetObjectGuid()))
        {
            best = candidate;
            bestSpell = name;
            bestPriority = priority;
        }
        return true;
    };
    if (Player* tank = fight.tanks[CARIBDIS]; tank && tank->getClass() == CLASS_WARRIOR)
        for (char const* name : {"shield bash", "pummel"})
            if (consider(tank, name, 0, true)) break;

    bool const meleeOnCaribdis = CouncilCaribdisFocus(fight);
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* candidate = ref->getSource();
        if (!candidate || !candidate->GetPlayerbotAI() || PlayerbotAI::IsHeal(candidate) || CouncilTankRole(candidate, fight) >= 0) continue;
        if (meleeOnCaribdis && candidate->CanReachWithMeleeAttack(caribdis))
            if (candidate->getClass() == CLASS_ROGUE && consider(candidate, "kick", 1, true)) continue;
        if (ai->IsRanged(candidate) || meleeOnCaribdis)
        {
            int const prio = candidate == fight.interruptBackup ? 2 :
                candidate == fight.interruptBackup2 ? 3 : 4;
            consider(candidate, CouncilRangedInterrupt(candidate), prio, false);
        }
    }
    if (best == bot) return bestSpell;
    // A busy or unlucky preferred bot (e.g. Shield Bash miss/parry) can miss a short cast.
    // The first ready backup to act in the closing window still rechecks the live cast.
    return ownSpell && heal->GetCastedTime() <= INTERRUPT_FALLBACK_MS ? std::string(ownSpell) : std::string();
}

Unit* Serpentshrine::GetCaribdisTonguesTarget(PlayerbotAI* ai, KarathressEncounter const& fight)
{
    Unit* caribdis = fight.council[CARIBDIS];
    if (!fight.active || !caribdis || ai->GetBot() != fight.tonguesWarlock ||
        ai->GetBot()->IsNonMeleeSpellCasted(false, false, true)) return nullptr;
    for (uint32 spell : {CURSE_OF_TONGUES, CURSE_OF_TONGUES_RANK_2})
        if (SpellAuraHolder* aura = caribdis->GetSpellAuraHolder(spell))
            if (aura->GetAuraDuration() < 0 || aura->GetAuraDuration() > TONGUES_REFRESH_MS) return nullptr;
    return ai->CanCastSpell("curse of tongues", caribdis, 0) ? caribdis : nullptr;
}

Unit* Serpentshrine::GetKarathressTaunt(PlayerbotAI* ai, KarathressEncounter const& fight, std::string& spell)
{
    Player* bot = ai->GetBot();
    Taunt const taunt = TauntOf(bot);
    if (!taunt.name || !bot->IsSpellReady(taunt.id) || bot->IsCrowdControlled()) return nullptr;
    auto tryTaunt = [&](Unit* enemy) -> Unit*
    {
        if (!CouncilTankMayTaunt(fight, bot, enemy)) return nullptr;
        Unit* target = taunt.onVictim ? enemy->GetVictim() : enemy;
        if (!target || !KarathressAllowsSpell(ai, sSpellTemplate.LookupEntry<SpellEntry>(taunt.id), target) ||
            !ai->CanCastSpell(taunt.name, target, 0)) return nullptr;
        spell = taunt.name;
        return target;
    };
    for (Unit* member : fight.council)
        if (Unit* target = tryTaunt(member)) return target;
    for (Unit* pet : fight.pets)
        if (Unit* target = tryTaunt(pet)) return target;
    return nullptr;
}

bool Serpentshrine::KarathressAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!spell) return true;
    auto const fight = GetKarathressEncounter(ai);
    if (!fight.active) return true;
    Player* bot = ai->GetBot();
    Unit* caribdis = fight.council[CARIBDIS];
    if (target && target == caribdis && bot == fight.tonguesWarlock &&
        spell->SpellFamilyName == SPELLFAMILY_WARLOCK && spell->Dispel == DISPEL_CURSE)
        return spell->Id == CURSE_OF_TONGUES || spell->Id == CURSE_OF_TONGUES_RANK_2;
    if (caribdis && target != caribdis)
    {
        // Reserve long-cooldown ranged interrupts across the raid (never burn Counterspell
        // on a Spitfire Totem), and reserve Earth Shock only for an elected Shaman backup.
        bool const reserveInterrupt = bot == fight.interruptBackup || bot == fight.interruptBackup2 ||
            bot->getClass() == CLASS_MAGE || bot->getClass() == CLASS_HUNTER || bot->getClass() == CLASS_PRIEST;
        if (reserveInterrupt)
            if (char const* interrupt = CouncilRangedInterrupt(bot))
                if (ai->GetAiObjectContext()->GetValue<uint32>("spell id", interrupt)->Get() == spell->Id) return false;
    }
    if (IsTauntSpell(spell))
    {
        if (spell->Id != 31789) return CouncilTankMayTaunt(fight, bot, target);
        if (!CouncilInGroup(target, bot)) return false;
        bool found = false;
        for (Unit* attacker : target->getAttackers())
        {
            if (!CouncilTankMayTaunt(fight, bot, attacker)) return false;
            found = true;
        }
        return found;
    }
    for (unsigned i = 0; i < MAX_EFFECT_INDEX; ++i)
        if (spell->Effect[i] == SPELL_EFFECT_INTERRUPT_CAST || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_SILENCE)
            if (target && target == fight.council[CARIBDIS])
            {
                std::string const interrupt = GetCaribdisInterrupt(ai, fight);
                return !interrupt.empty() && ai->GetAiObjectContext()->GetValue<uint32>("spell id", interrupt)->Get() == spell->Id;
            }
    uint32 const root = sSpellMgr.GetFirstSpellInChain(spell->Id);
    // Keep 15+ rage banked on a Warrior tanking Caribdis so Shield Bash (10 rage) is ready
    // whenever Healing Wave begins, without blocking Shield Block or Revenge.
    if (caribdis && bot == fight.tanks[CARIBDIS] && bot->getClass() == CLASS_WARRIOR &&
        spell->powerType == POWER_RAGE && spell->manaCost > 0 &&
        bot->HasSpell(SHIELD_BASH_ID) && root != SHIELD_BASH_ID && root != SHIELD_BLOCK_ROOT && root != REVENGE_ROOT &&
        caribdis->GetVictim() == bot && caribdis->getThreatManager().getThreat(bot) >= COUNCIL_THREAT &&
        int32(bot->GetPower(POWER_RAGE)) - int32(spell->manaCost) < CARIBDIS_RAGE_RESERVE)
        return false;
    auto const state = ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state")->Get();
    bool const moving = KarathressMoving(bot, state);
    bool const noRoute = state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, WorldTimer::getMSTime()) < 1200;
    if ((moving || (KarathressUrgent(bot, fight) && !noRoute)) &&
        (GetSpellCastTime(spell, bot) > 0 || IsChanneledSpell(spell))) return false;
    bool const chain = spell->EffectChainTarget[0] > 1 || spell->EffectChainTarget[1] > 1 || spell->EffectChainTarget[2] > 1;
    if (root == CHAIN_HEAL_ROOT || (root != CONSECRATION_ROOT && root != SEED_ROOT && IsPositiveSpell(spell, bot, target)))
        return true;
    if (IsKarathressSpitfireTotem(target) && target->GetTypeId() == TYPEID_UNIT && static_cast<Creature*>(target)->IsTotem())
    {
        // Native totems ignore negative aura effects. Leave mixed damage/aura spells usable.
        bool allEffectsImmune = true;
        for (unsigned i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->Effect[i] && !target->IsImmuneToSpellEffect(spell, SpellEffectIndex(i), false))
                allEffectsImmune = false;
        if (allEffectsImmune) return false;
    }
    bool const area = root == CONSECRATION_ROOT || root == SEED_ROOT || IsAreaOfEffectSpell(spell) || chain;
    if (area)
    {
        int const role = CouncilTankRole(bot, fight);
        if (role < 0) return false;
        if (CouncilBossDamageHold(fight, fight.council[KARATHRESS]) && role == KARATHRESS) return false;
        if (root != CONSECRATION_ROOT && !CouncilAttackAllowed(ai, fight, target)) return false;
        // Only the assigned tank may use local pack threat while its guard is isolated.
        float const aoeClear = root == CONSECRATION_ROOT ? 10.5f : 18.0f;
        for (unsigned i = 0; i < COUNCIL_SIZE; ++i)
            if (int(i) != role && fight.council[i] && CouncilDistance(bot, fight.council[i]) < aoeClear) return false;
        for (Unit* pet : fight.pets)
            if (CouncilDistance(bot, pet) < LURKER_BLAST_CLEAR &&
                (CouncilOwner(fight, pet) != bot || (pet->GetEntry() == FATHOM_LURKER && pet->GetHealthPercent() < 30.0f)))
                return false;
        if (root == CONSECRATION_ROOT && target == bot) return true;
    }
    return CouncilAttackAllowed(ai, fight, target);
}

int Serpentshrine::KarathressHealPriority(Player* healer, KarathressEncounter const& fight, Unit const* target)
{
    if (!fight.active || !target || !target->IsPlayer()) return 0;
    float const hp = target->GetHealthPercent();
    if (hp < 30.0f) return 5;
    if (target == fight.tanks[KARATHRESS] && fight.council[KARATHRESS] && hp < 65.0f) return 5;
    if (target->HasAura(38441) && hp < 65.0f) return 4;
    for (unsigned i = 0; i < COUNCIL_SIZE; ++i)
        if (target == fight.tanks[i] && fight.council[i] && hp < 85.0f)
        {
            if (CouncilHealerTarget(healer, fight) == target) return 4;
            if (fight.council[i]->HasAura(BEAST_WITHIN)) return 4;
            return 3;
        }
    return 0;
}

bool Serpentshrine::KarathressHoldingTank(Player* bot, KarathressEncounter const& fight)
{
    int const role = CouncilTankRole(bot, fight);
    return role >= 0 && fight.council[role]->GetVictim() == bot;
}

bool Serpentshrine::KarathressUrgent(Player* bot, KarathressEncounter const& fight)
{
    for (Unit* cyclone : fight.cyclones)
        if (CouncilDistance(bot, cyclone) < CYCLONE_CLEAR) return true;
    Unit* boss = fight.council[KARATHRESS];
    if (boss && bot != fight.tanks[KARATHRESS] && CouncilCast(boss, SEAR_NOVA) && CouncilDistance(bot, boss) < NOVA_CLEAR)
        return true;
    return std::any_of(fight.pets.begin(), fight.pets.end(), [&](Unit* pet)
        { return CouncilOwner(fight, pet) != bot && LurkerDeathDanger(bot, pet); });
}

bool Serpentshrine::KarathressNeedsPosition(PlayerbotAI* ai, KarathressEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active || !ai->CanMove() || bot->GetTransport()) return false;
    if (KarathressUrgent(bot, fight)) return true;
    int const role = CouncilTankRole(bot, fight);
    if (role >= 0)
    {
        // Move Caribdis out of any nearby cyclone so melee DPS can attack her safely.
        if (role == CARIBDIS && fight.council[CARIBDIS]->GetVictim() == bot && CaribdisInCyclone(fight))
            return true;
        Station const station = COUNCIL_STATIONS[role];
        return fight.council[role]->GetVictim() == bot &&
            (role != CARIBDIS || !CouncilCaribdisFocus(fight)) &&
            (role == CARIBDIS || fight.council[role]->getThreatManager().getThreat(bot) >= COUNCIL_THREAT) &&
            std::hypot(bot->GetPositionX() - station.x, bot->GetPositionY() - station.y) > (role == CARIBDIS ? 2.5f : 5.0f);
    }
    Unit* caribdis = fight.council[CARIBDIS];
    bool const avoidWbv = AvoidsWaterBoltVolley(ai, fight);
    if (Player* tank = CouncilHealerTarget(bot, fight))
    {
        Unit* surge = CouncilSurgeSource(fight);
        float const maxRange = bot == fight.healer ? HEALER_MAX_RANGE : BOSS_HEALER_MAX_RANGE;
        if (CouncilDistance(bot, tank) > maxRange || !bot->IsWithinLOSInMap(tank) ||
            (surge && CouncilDistance(bot, surge) < 12.0f)) return true;
        if (bot == fight.healer && CaribdisSeparated(fight) && CouncilDistance(bot, caribdis) < CARIBDIS_HEALER_MIN_CLEAR)
            return true;
        if (avoidWbv && CouncilDistance(bot, caribdis) < WATER_BOLT_VOLLEY_TRIGGER) return true;
        return false;
    }
    if (CaribdisDutyNeedsPosition(bot, caribdis, CaribdisDutyRange(ai, fight))) return true;
    if (avoidWbv && CouncilDistance(bot, caribdis) < WATER_BOLT_VOLLEY_TRIGGER) return true;
    Unit* surge = CouncilSurgeSource(fight);
    if (surge && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot)) && CouncilDistance(bot, surge) < 12.0f) return true;
    if (caribdis && CouncilFocus(fight) != caribdis && CouncilDistance(bot, caribdis) < 13.0f &&
        fight.council[KARATHRESS] && CouncilDistance(caribdis, fight.council[KARATHRESS]) > 18.0f) return true;
    if ((CouncilMeleeBossGuard(ai, fight) || bot == CouncilBossBackupTank(fight)) &&
        fight.council[KARATHRESS] && !CouncilApproachTarget(ai, fight) &&
        CouncilDistance(bot, fight.council[KARATHRESS]) > 15.0f)
        return true;
    return CouncilApproachTarget(ai, fight) != nullptr;
}

bool Serpentshrine::FindKarathressPath(PlayerbotAI* ai, KarathressEncounter const& fight, std::vector<G3D::Vector3>& route,
    Unit*& approachTarget)
{
    Player* bot = ai->GetBot();
    bool const urgent = KarathressUrgent(bot, fight);
    float sx, sy, sz;
    bot->GetPosition(sx, sy, sz);
    struct Danger { Unit* unit; float radius; float start; };
    std::vector<Danger> hazards;
    auto add = [&](Unit* unit, float radius)
    {
        if (unit) hazards.push_back({unit, radius, CouncilDistance(bot, unit)});
    };
    for (Unit* cyclone : fight.cyclones) add(cyclone, CYCLONE_CLEAR);
    for (Unit* pet : fight.pets)
        if (CouncilOwner(fight, pet) != bot && pet->GetEntry() == FATHOM_LURKER && pet->GetHealthPercent() < 30.0f)
            add(pet, LURKER_BLAST_CLEAR);
    if (bot != fight.tanks[KARATHRESS] && CouncilCast(fight.council[KARATHRESS], SEAR_NOVA))
        add(fight.council[KARATHRESS], NOVA_CLEAR);
    auto const nearby = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get();
    for (ObjectGuid const& guid : nearby)
        if (Unit* unit = Resolve(ai, guid))
            if (CouncilSlot(unit) < 0 && !CouncilSummon(unit) && IsUnpulledHostileForApproach(bot, unit, nullptr))
                add(unit, unit->GetAttackDistance(bot) + 3.0f);

    int const role = CouncilTankRole(bot, fight);
    Unit* caribdis = fight.council[CARIBDIS];
    bool const caribdisCycloneKite = !urgent && role == CARIBDIS && caribdis && caribdis->GetVictim() == bot && CaribdisInCyclone(fight);
    if (caribdisCycloneKite)
        for (Unit* cyclone : fight.cyclones) add(cyclone, CARIBDIS_CYCLONE_CLEAR + 4.5f);
    Unit* surge = CouncilSurgeSource(fight);
    Player* healerTarget = CouncilHealerTarget(bot, fight);
    bool const avoidWbv = !urgent && AvoidsWaterBoltVolley(ai, fight);
    bool const outsideSurge = surge && role < 0 &&
        (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot) || (caribdis && CouncilFocus(fight) != caribdis));
    float const dutyRange = !urgent ? CaribdisDutyRange(ai, fight) : 0.0f;
    bool const moveForDuty = CaribdisDutyNeedsPosition(bot, caribdis, dutyRange);
    approachTarget = moveForDuty ? caribdis : !urgent && !healerTarget ? CouncilApproachTarget(ai, fight) : nullptr;
    bool const rejoinSpitfire = approachTarget && approachTarget == GetKarathressSpitfirePriority(ai, fight);
    Unit* dpsTarget = !urgent && !healerTarget && role < 0 ? GetKarathressTarget(ai, fight) : nullptr;
    Unit* dutyDpsTarget = dutyRange > 0.0f && dpsTarget && dpsTarget != caribdis ? dpsTarget : nullptr;
    float const dpsRange = CouncilApproachRange(ai);
    float const healerMaxRange = bot == fight.healer ? HEALER_MAX_RANGE : BOSS_HEALER_MAX_RANGE;
    struct Spot { float x, y, z, score; };
    std::vector<Spot> spots;
    auto hasSight = [bot](float x, float y, float z, Unit const* target)
    {
        return bot->GetMap()->IsInLineOfSight(x, y, z + 1.6f, target->GetPositionX(),
            target->GetPositionY(), target->GetPositionZ() + 1.6f, true);
    };
    auto consider = [&](float x, float y)
    {
        if (x < 442.0f || x > 540.0f || y < -612.0f || y > -510.0f) return;
        float const z = bot->GetTerrain()->GetHeightStatic(x, y, COUNCIL_Z + 4.0f, true, 12.0f);
        if (z <= INVALID_HEIGHT || std::abs(z - COUNCIL_Z) > 7.0f || bot->GetTerrain()->IsSwimmable(x, y, z)) return;
        float const length = std::hypot(x - sx, y - sy);
        if (length < 2.0f) return;
        if (!urgent && outsideSurge && Distance3d(surge, x, y, z) < 13.0f) return;
        float gain = 0.0f;
        for (Danger const& hazard : hazards)
        {
            float const distance = Distance3d(hazard.unit, x, y, z);
            if (distance + 0.25f < std::min(hazard.start, hazard.radius)) return;
            if (hazard.start < hazard.radius) gain += std::min(hazard.radius + 3.0f, distance) - hazard.start;
        }
        if (urgent && gain < 2.0f) return;
        if (!urgent && healerTarget && (Distance3d(healerTarget, x, y, z) > healerMaxRange || !hasSight(x, y, z, healerTarget))) return;
        if (approachTarget && !hasSight(x, y, z, approachTarget)) return;
        if (dutyRange > 0.0f && (Distance3d(caribdis, x, y, z) > dutyRange - 1.0f || !hasSight(x, y, z, caribdis))) return;
        float score = 4.0f * gain - length;
        if (!urgent && healerTarget && surge)
            score += 2.0f * std::min(52.0f, Distance3d(surge, x, y, z));
        if (avoidWbv && caribdis)
        {
            float const caribDist = Distance3d(caribdis, x, y, z);
            if (caribDist >= WATER_BOLT_VOLLEY_CLEAR) score += 80.0f;
            else score += 1.5f * caribDist;
        }
        // Keep interrupt / Tongues casters on the kill-target-facing edge of Caribdis's circle
        // so they maintain full DPS uptime on Tidalvess/Sharkkis while covering Caribdis.
        if (dutyDpsTarget)
        {
            float const dpsDist = Distance3d(dutyDpsTarget, x, y, z);
            if (dpsDist <= dpsRange + dutyDpsTarget->GetObjectBoundingRadius() && hasSight(x, y, z, dutyDpsTarget))
                score += 50.0f;
            score -= 0.75f * dpsDist;
        }
        else if (avoidWbv && dpsTarget && ai->IsRanged(bot))
        {
            float const dpsDist = Distance3d(dpsTarget, x, y, z);
            if (dpsDist <= dpsRange + dpsTarget->GetObjectBoundingRadius() && hasSight(x, y, z, dpsTarget))
                score += 35.0f;
        }
        if (!urgent && outsideSurge)
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->getSource(); member != bot && Living(bot, member) && member->GetMap() == bot->GetMap())
                    score -= std::max(0.0f, 7.0f - Distance3d(member, x, y, z));
        spots.push_back({x, y, z, score});
    };
    auto circle = [&](float x, float y, std::initializer_list<float> radii)
    {
        for (float r : radii)
            for (unsigned i = 0; i < 12; ++i)
            {
                float const a = i * M_PI_F / 6.0f;
                consider(x + r * std::cos(a), y + r * std::sin(a));
            }
    };
    auto arc = [&](float x, float y, float centerAngle, std::initializer_list<float> radii)
    {
        for (float r : radii)
            for (int step = -5; step <= 5; ++step)
            {
                float const a = centerAngle + step * (M_PI_F / 15.0f);
                consider(x + r * std::cos(a), y + r * std::sin(a));
            }
    };
    if (urgent)
    {
        // Sample 24 angles across wide radii so bots in the southern corner always find
        // an open escape vector away from Caribdis's Cyclones.
        for (float r : {8.0f, 14.0f, 20.0f, 26.0f})
            for (unsigned i = 0; i < 24; ++i)
            {
                float const a = i * M_PI_F / 12.0f;
                consider(sx + r * std::cos(a), sy + r * std::sin(a));
            }
    }
    else if (caribdisCycloneKite)
    {
        // Pull Caribdis cleanly out of the cyclone into open floor so melee DPS can attack.
        for (float r : {14.0f, 20.0f, 26.0f})
            for (unsigned i = 0; i < 24; ++i)
            {
                float const a = i * M_PI_F / 12.0f;
                float const cx = sx + r * std::cos(a), cy = sy + r * std::sin(a);
                if (!CouncilCaribdisFocus(fight) && cy > -572.0f) continue;
                consider(cx, cy);
            }
        if (CouncilCaribdisFocus(fight))
        {
            consider(495.0f, -572.0f);
            consider(486.0f, -568.0f);
            consider(504.0f, -572.0f);
        }
    }
    else if (role >= 0)
    {
        Station const s = COUNCIL_STATIONS[role];
        consider(s.x, s.y);
        circle(s.x, s.y, {role == CARIBDIS ? 2.0f : 3.0f});
    }
    else if (healerTarget)
    {
        float const hx = healerTarget->GetPositionX(), hy = healerTarget->GetPositionY();
        if (bot == fight.healer)
        {
            if (caribdis)
            {
                float const away = std::atan2(COUNCIL_Y - caribdis->GetPositionY(), COUNCIL_X - caribdis->GetPositionX());
                arc(hx, hy, away, {36.5f, 34.0f, 30.0f});
            }
            circle(hx, hy, {36.5f, 33.0f, 29.0f, 23.0f});
        }
        else
        {
            for (float r : {14.0f, 19.0f, 24.0f, 27.0f})
                for (unsigned i = 0; i < 24; ++i)
                {
                    float const a = i * M_PI_F / 12.0f;
                    consider(hx + r * std::cos(a), hy + r * std::sin(a));
                }
        }
    }
    else if (dutyRange > 0.0f && caribdis)
    {
        float const cx = caribdis->GetPositionX(), cy = caribdis->GetPositionY();
        if (dutyDpsTarget)
        {
            float const toward = std::atan2(dutyDpsTarget->GetPositionY() - cy, dutyDpsTarget->GetPositionX() - cx);
            arc(cx, cy, toward, {dutyRange - 1.5f, dutyRange - 3.5f, dutyRange - 6.5f});
        }
        circle(cx, cy, {dutyRange - 2.0f, dutyRange - 5.0f});
    }
    else if (approachTarget)
    {
        float const x = approachTarget->GetPositionX(), y = approachTarget->GetPositionY();
        if (ai->IsRanged(bot))
        {
            if (approachTarget->GetEntry() == SPITFIRE_TOTEM)
                circle(x, y, {10.0f, 16.0f, 22.0f, dpsRange * 0.85f});
            else
                circle(x, y, {dpsRange * 0.95f, dpsRange * 0.80f, dpsRange * 0.60f});
        }
        else
            circle(x, y, {2.0f, 3.5f});
    }
    else if ((CouncilMeleeBossGuard(ai, fight) || bot == CouncilBossBackupTank(fight)) && fight.council[KARATHRESS])
        circle(fight.council[KARATHRESS]->GetPositionX(), fight.council[KARATHRESS]->GetPositionY(), {4.0f, 8.0f, 12.0f});
    else if (avoidWbv && caribdis)
    {
        Unit* anchor = dpsTarget ? dpsTarget : CouncilFocus(fight);
        if (!anchor) anchor = fight.tanks[KARATHRESS];
        if (anchor)
            circle(anchor->GetPositionX(), anchor->GetPositionY(), {18.0f, 25.0f, 31.0f});
        float const away = std::atan2(sy - caribdis->GetPositionY(), sx - caribdis->GetPositionX());
        arc(sx, sy, away, {10.0f, 18.0f, 26.0f});
        circle(sx, sy, {12.0f, 20.0f});
    }
    else if (surge) circle(sx, sy, {6.0f, 11.0f});
    // Check Caribdis's exact station first, then try nearby dry positions if the path is blocked.
    if (urgent || caribdisCycloneKite || role != CARIBDIS)
        std::stable_sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    // Before 2026-12-03 all totem approaches could retry without the hazard veto.
    // Returning melee may never use that fallback; choose the shortest safe navmesh route.
    bool const allowFallbackPass = urgent || caribdisCycloneKite ||
        (!rejoinSpitfire && approachTarget && approachTarget->GetEntry() == SPITFIRE_TOTEM);
    float shortest = std::numeric_limits<float>::max();
    PathFinder path(bot);
    for (int pass = 0; pass < (allowFallbackPass ? 2 : 1); ++pass)
        for (Spot const& spot : spots)
        {
            if (!path.calculate(spot.x, spot.y, spot.z) || path.getPath().size() < 2 || !(path.getPathType() & PATHFIND_NORMAL) ||
                (path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH))) continue;
            bool safe = true;
            float length = 0.0f;
            G3D::Vector3 prev(sx, sy, sz);
            for (auto const& point : path.getPath())
            {
                float const segment = (point - prev).length();
                length += segment;
                if (rejoinSpitfire && length >= shortest) { safe = false; break; }
                unsigned const samples = std::max(1u, unsigned(std::ceil(segment / 2.0f)));
                for (unsigned i = 1; i <= samples && safe; ++i)
                {
                    G3D::Vector3 const sample = prev + (point - prev) * (float(i) / samples);
                    if (sample.y < std::min(-615.0f, sy) || sample.y > -505.0f) { safe = false; break; }
                    if (pass == 0)
                        for (Danger const& hazard : hazards)
                            if (Distance3d(hazard.unit, sample.x, sample.y, sample.z) + 0.35f < std::min(hazard.start, hazard.radius))
                            {
                                safe = false;
                                break;
                            }
                    if (!urgent && outsideSurge && !healerTarget &&
                        Distance3d(surge, sample.x, sample.y, sample.z) + 0.35f < std::min(13.0f, CouncilDistance(bot, surge)))
                        safe = false;
                }
                if (!safe) break;
                prev = point;
            }
            if (!safe) continue;
            route.assign(path.getPath().begin(), path.getPath().end());
            if (!rejoinSpitfire) return true;
            shortest = length;
        }
    return !route.empty();
}

// ---------------------------------------------------------------------------
// Lady Vashj (21212). Mechanics verified 2026-11-14 against boss_lady_vashj.cpp
// (phase 2 at 70%: she walks to the centre, Magic Barrier 38112 from the four
// Shield Generators 185051-185054, 4 Enchanted Elementals every 10 s, Coilfang
// Elite every 46 s, Strider every 60 s, Tainted Elemental 53 s then 50 s after
// the last one died; each generator use removes 5% and the fourth wipes threat),
// creature_ai_scripts (Tainted Elemental never moves; Strider Panic 11 yd),
// item_template 31088 (Throw Key 38134 40 yd / Opening 3366 5 s, Paralyze 38132
// while carried) and the map 548 collision model. Rules: VashjPolicy.h.
// ---------------------------------------------------------------------------
namespace VP = ai::VashjPolicy;

namespace
{
    constexpr float VASHJ_ROOM = 140.0f;
    constexpr uint32 VASHJ_ADD_SCAN_MS = 400, VASHJ_CORE_PLAN_MS = 400;

    bool VashjAdd(uint32 entry)
    {
        return entry == VP::NPC_ENCHANTED || entry == VP::NPC_TAINTED || entry == VP::NPC_ELITE ||
            entry == VP::NPC_STRIDER || entry == VP::NPC_SPOREBAT || entry == VP::NPC_SPORE_TRIGGER;
    }
    bool VashjUnit(Unit const* unit) { return unit && (unit->GetEntry() == VP::NPC_VASHJ || VashjAdd(unit->GetEntry())); }

    float CentreDistance(float x, float y) { return std::hypot(x - VP::CENTER_X, y - VP::CENTER_Y); }
    float CentreDistance(WorldObject const* object) { return CentreDistance(object->GetPositionX(), object->GetPositionY()); }
    float CentreBearing(float x, float y) { return std::atan2(y - VP::CENTER_Y, x - VP::CENTER_X); }
    VashjSpot Polar(float radius, float bearing)
    {
        return { VP::CENTER_X + radius * std::cos(bearing), VP::CENTER_Y + radius * std::sin(bearing), VP::FloorZ(radius) };
    }
    float SpotDistance(VashjSpot const& a, VashjSpot const& b)
    {
        float const dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    VashjSpot SpotOf(WorldObject const* object) { return { object->GetPositionX(), object->GetPositionY(), object->GetPositionZ() }; }
    float SpotDistance(WorldObject const* object, VashjSpot const& spot) { return SpotDistance(SpotOf(object), spot); }
    float SpotDistance2d(WorldObject const* object, VashjSpot const& spot)
    {
        return std::hypot(object->GetPositionX() - spot.x, object->GetPositionY() - spot.y);
    }
    float UnitDistance(WorldObject const* a, WorldObject const* b) { return SpotDistance(SpotOf(a), SpotOf(b)); }

    // Floor under (x, y) near the expected height; fills spot.z.
    bool VashjFloor(Player* bot, VashjSpot& spot, float expected, float tolerance)
    {
        float const z = bot->GetTerrain()->GetHeightStatic(spot.x, spot.y, expected + 3.0f, true, 10.0f);
        if (!std::isfinite(z) || z <= INVALID_HEIGHT || std::fabs(z - expected) > tolerance) return false;
        spot.z = z;
        return true;
    }
    bool VashjSight(Player* bot, VashjSpot const& a, VashjSpot const& b)
    {
        return bot->GetMap()->IsInLineOfSight(a.x, a.y, a.z + 2.0f, b.x, b.y, b.z + 2.0f, true);
    }

    bool VashjMeshRoute(Player* bot, VashjSpot const& spot, std::vector<G3D::Vector3>& route)
    {
        PathFinder path(bot);
        if (!path.calculate(spot.x, spot.y, spot.z) || path.getPath().size() < 2 ||
            !(path.getPathType() & PATHFIND_NORMAL) ||
            (path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH))) return false;
        route.assign(path.getPath().begin(), path.getPath().end());
        return true;
    }

    // ---- Tainted Core --------------------------------------------------------
    bool HasCore(Player const* player) { return player->HasItemCount(VP::ITEM_TAINTED_CORE, 1); }
    bool VashjStriderChasing(Player const* player, VashjEncounter const& fight)
    {
        return std::any_of(fight.striders.begin(), fight.striders.end(),
            [&](Unit* add) { return add->GetVictim() == player; });
    }

    bool CanTakeCore(Player* player)
    {
        ItemPosCountVec dest;
        return !HasCore(player) && player->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, VP::ITEM_TAINTED_CORE, 1) == EQUIP_ERR_OK;
    }
    // The core still lying in a dead Tainted Elemental (taking it empties allowedGuid).
    LootItem* CoreLootItem(Creature* corpse)
    {
        Loot* loot = corpse ? corpse->m_loot : nullptr;
        if (!loot) return nullptr;
        for (uint32 slot = 0; slot < MAX_NR_LOOT_ITEMS; ++slot)
            if (LootItem* item = loot->GetLootItemInSlot(slot))
                if (item->itemId == VP::ITEM_TAINTED_CORE && !item->allowedGuid.empty()) return item;
        return nullptr;
    }
    // Under group / master loot a white item belongs to the round-robin looter until released.
    bool CanLootCore(Player* player, Creature* corpse)
    {
        LootItem* item = CoreLootItem(corpse);
        return item && !item->isBlocked && item->GetSlotTypeForSharedLoot(player, corpse->m_loot) != MAX_LOOT_SLOT_TYPE;
    }

    bool CoreEligible(PlayerbotAI* ai, VashjEncounter const& fight, Player* member, bool user)
    {
        Player* bot = ai->GetBot();
        if (!Living(bot, member) || member->GetMap() != bot->GetMap() || !InGroup(bot, member) || !member->GetPlayerbotAI() ||
            member->IsCrowdControlled() || CentreDistance(member) > VASHJ_ROOM || !CanTakeCore(member) ||
            VashjStriderChasing(member, fight)) return false;
        VP::Role const role = VashjRole(ai, fight, member);
        if (role == VP::Role::MainTank || role == VP::Role::EliteTank) return false;
        // Opening (3366) cannot be cast shapeshifted.
        return !(user && member->getClass() == CLASS_DRUID && member->GetShapeshiftForm() != FORM_NONE);
    }

    // Relay spots across the flat platform, each hop inside throw range with sight.
    bool PlatformLeg(Player* bot, VashjSpot const& from, VashjSpot const& to, std::vector<VashjSpot>& mids)
    {
        float const distance = SpotDistance(from, to);
        float const flat = std::max(0.1f, std::hypot(to.x - from.x, to.y - from.y));
        float const ux = (to.y - from.y) / flat, uy = -(to.x - from.x) / flat;
        for (int hops = VP::Hops(distance); hops <= 4; ++hops)
        {
            mids.clear();
            if (hops == 1)
            {
                if (distance <= VP::THROW_LIMIT && VashjSight(bot, from, to)) return true;
                continue;
            }
            VashjSpot last = from;
            bool ok = true;
            for (int i = 1; i < hops && ok; ++i)
            {
                float const t = float(i) / float(hops);
                bool found = false;
                for (float offset : VP::CHAIN_OFFSETS)
                {
                    VashjSpot spot{ from.x + (to.x - from.x) * t + ux * offset, from.y + (to.y - from.y) * t + uy * offset, 0.0f };
                    float const radius = CentreDistance(spot.x, spot.y);
                    if (radius > VP::RIM_RADIUS || !VashjFloor(bot, spot, VP::FloorZ(radius), 2.0f)) continue;
                    if (SpotDistance(last, spot) > VP::THROW_LIMIT || !VashjSight(bot, last, spot)) continue;
                    if (i == hops - 1 && (SpotDistance(spot, to) > VP::THROW_LIMIT || !VashjSight(bot, spot, to))) continue;
                    mids.push_back(spot);
                    last = spot;
                    found = true;
                    break;
                }
                ok = found;
            }
            if (ok) return true;
        }
        mids.clear();
        return false;
    }

    // Looter / carrier spot first, the generator user's spot last. A source on the
    // steps throws up to the rim first (the platform edge hides everything behind it).
    std::vector<VashjSpot> BuildCoreChain(Player* bot, Unit* source, bool carried, GameObject* go)
    {
        std::vector<VashjSpot> chain;
        VashjSpot origin = SpotOf(source);
        float const sourceRadius = CentreDistance(origin.x, origin.y), sourceBearing = CentreBearing(origin.x, origin.y);
        if (!carried && sourceRadius > VP::LOOT_STAND + 1.0f)
        {
            // The looter stands just uphill of the elemental, toward the relay.
            VashjSpot stand = Polar(sourceRadius - VP::LOOT_STAND, sourceBearing);
            if (VashjFloor(bot, stand, origin.z + 1.0f, 4.0f)) origin = stand;
        }
        chain.push_back(origin);
        VashjSpot const generator = SpotOf(go);
        if (carried && SpotDistance(origin, generator) <= VP::GENERATOR_REACH) return chain;
        auto userSpot = [&](VashjSpot const& from, VashjSpot& user)
        {
            float const length = std::max(0.1f, std::hypot(from.x - generator.x, from.y - generator.y));
            user = { generator.x + (from.x - generator.x) / length * VP::GENERATOR_STAND,
                generator.y + (from.y - generator.y) / length * VP::GENERATOR_STAND, VP::PLATFORM_Z };
            return VashjFloor(bot, user, VP::FloorZ(CentreDistance(user.x, user.y)), 2.0f);
        };
        auto finish = [&](VashjSpot const& start)
        {
            VashjSpot user;
            std::vector<VashjSpot> mids;
            if (!userSpot(start, user) || !PlatformLeg(bot, start, user, mids)) return false;
            chain.insert(chain.end(), mids.begin(), mids.end());
            chain.push_back(user);
            return true;
        };
        if (!VP::OnSlope(origin.z))
        {
            if (finish(origin)) return chain;
        }
        else
        {
            float const generatorBearing = CentreBearing(generator.x, generator.y);
            std::vector<VashjSpot> rims;
            for (int k = VP::RIM_FIRST; k <= VP::RIM_LAST; ++k)
            {
                VashjSpot rim = Polar(VP::RIM_RADIUS, VP::RimBearing(sourceBearing, generatorBearing, k));
                if (VashjFloor(bot, rim, VP::RIM_Z, 1.5f) && SpotDistance(origin, rim) <= VP::THROW_LIMIT && VashjSight(bot, origin, rim))
                    rims.push_back(rim);
            }
            std::stable_sort(rims.begin(), rims.end(), [&](VashjSpot const& a, VashjSpot const& b)
            {
                return std::hypot(a.x - generator.x, a.y - generator.y) < std::hypot(b.x - generator.x, b.y - generator.y);
            });
            for (VashjSpot const& rim : rims)
            {
                chain.resize(1);
                chain.push_back(rim);
                if (finish(rim)) return chain;
            }
        }
        // Nothing validated: an evenly spaced straight relay. Every throw still
        // checks range and sight itself, so a bad spot only delays the core.
        chain.resize(1);
        VashjSpot start = origin;
        if (VP::OnSlope(origin.z))
        {
            start = Polar(VP::RIM_RADIUS, sourceBearing);
            start.z = VP::RIM_Z;
            chain.push_back(start);
        }
        VashjSpot user;
        userSpot(start, user);
        int const hops = VP::Hops(SpotDistance(start, user));
        for (int i = 1; i < hops; ++i)
        {
            float const t = float(i) / float(hops);
            chain.push_back({ start.x + (user.x - start.x) * t, start.y + (user.y - start.y) * t, VP::PLATFORM_Z });
        }
        chain.push_back(user);
        return chain;
    }

    // One relay per instance, shared by every bot of the raid (all on one map thread).
    struct CorePlan
    {
        uint32 refreshed = 0, graceStart = 0, pickupChecked = 0, holdSince = 0;
        ObjectGuid source, healer;
        uint32 generator = 0;
        float sx = 0.0f, sy = 0.0f;
        std::vector<VashjSpot> spots;
        std::vector<ObjectGuid> crew;
        // Raid notices (2026-12-04); not reset by ClearCorePlan.
        uint32 lootWarned = 0;
        ObjectGuid playerLootNoticed;
    };
    std::mutex corePlanLock;
    std::unordered_map<uint32, CorePlan> corePlans;

    void ClearCorePlan(CorePlan& plan)
    {
        plan.spots.clear();
        plan.crew.clear();
        plan.source.Clear();
        plan.healer.Clear();
        plan.generator = 0;
        plan.graceStart = 0;
        plan.pickupChecked = 0;
        plan.holdSince = 0;
    }

    // 2026-12-04 (09:03 pull): the Tainted Elemental is immune to Frost (VashjPolicy::TaintedImmune).
    bool VashjTaintedImmune(Player* player)
    {
        PlayerbotAI* memberAi = player ? player->GetPlayerbotAI() : nullptr;
        return player && VP::TaintedImmune(player->getClass() == CLASS_MAGE,
            memberAi && memberAi->HasStrategy("frost", BotState::BOT_STATE_COMBAT));
    }

    // 2026-12-04 (12:27 review): review records the trace could not give. Once per 500 ms per
    // instance: her Surge stack count whenever it changes (encounter=vashj;event=surge_stacks), and
    // every add that leaves the world alive (event=add_despawned: a Tainted Elemental timing out,
    // with its last health and distance from her). Deaths come from the core hook (unit_death).
    struct VashjAddSeen { uint32 entry = 0; std::string name; float hp = 100.0f, x = 0.0f, y = 0.0f; };
    struct VashjTraceState { uint32 lastScan = 0; int surge = -1; std::unordered_map<uint64, VashjAddSeen> adds; };
    std::mutex vashjTraceMutex;
    std::unordered_map<uint32, VashjTraceState> vashjTraceByInstance;

    void VashjTraceAdds(PlayerbotAI* ai, Unit* boss, std::vector<ObjectGuid> const& adds)
    {
        Player* bot = ai->GetBot();
        if (!boss || !GroupBotTrace::IsEnabledFor(ai)) return;
        uint32 const now = WorldTimer::getMSTime();
        std::lock_guard<std::mutex> lock(vashjTraceMutex);
        VashjTraceState& st = vashjTraceByInstance[bot->GetInstanceId()];
        if (!boss->IsInCombat()) { st = VashjTraceState(); return; }
        if (st.lastScan && WorldTimer::getMSTimeDiff(st.lastScan, now) < 500) return;
        st.lastScan = now;
        SpellAuraHolder* surge = boss->GetSpellAuraHolder(VP::SPELL_SURGE);
        int const stacks = surge ? int(surge->GetStackAmount()) : 0;
        // Fewer stacks than before means a new pull (wipe and re-pull): forget the old adds.
        if (stacks < st.surge) st.adds.clear();
        if (stacks != st.surge)
        {
            if (st.surge >= 0 || stacks > 0)
                GroupBotTrace::LogEncounter(ai, "event=surge_stacks;stacks=" + std::to_string(stacks) +
                    ";previous=" + std::to_string(std::max(0, st.surge)), "vashj");
            st.surge = stacks;
        }
        std::unordered_set<uint64> present;
        for (ObjectGuid const& guid : adds)
        {
            Creature* add = bot->GetMap()->GetCreature(guid);
            if (!add || !add->IsInWorld() || !add->IsAlive()) continue;
            VashjAddSeen& seen = st.adds[guid.GetRawValue()];
            seen.entry = add->GetEntry();
            seen.name = add->GetName();
            seen.hp = add->GetHealthPercent();
            seen.x = add->GetPositionX();
            seen.y = add->GetPositionY();
            present.insert(guid.GetRawValue());
        }
        for (auto it = st.adds.begin(); it != st.adds.end();)
        {
            if (present.count(it->first)) { ++it; continue; }
            Creature* add = bot->GetMap()->GetCreature(ObjectGuid(it->first));
            if (add && add->IsInWorld() && add->IsAlive()) { ++it; continue; }   // alive, out of the scan
            if (!add || !add->IsInWorld())
            {
                std::ostringstream out;
                out << "event=add_despawned;unit=" << it->second.name << ";unit_guid=" << ObjectGuid(it->first).GetCounter()
                    << ";unit_entry=" << it->second.entry << ";last_health_pct=" << std::fixed << std::setprecision(1)
                    << it->second.hp << ";centre_distance=" << std::hypot(it->second.x - VP::CENTER_X, it->second.y - VP::CENTER_Y);
                GroupBotTrace::LogEncounter(ai, out.str(), "vashj");
            }
            it = st.adds.erase(it);                     // dead ones are already in unit_death
        }
    }

    // 2026-12-04 (burst split): how fast a ranged bot's damage lands (VashjPolicy::BurstOf).
    VP::Burst VashjBurst(Player* player)
    {
        PlayerbotAI* memberAi = player ? player->GetPlayerbotAI() : nullptr;
        auto spec = [&](char const* name) { return memberAi && memberAi->HasStrategy(name, BotState::BOT_STATE_COMBAT); };
        uint8 const cls = player ? player->getClass() : 0;
        return VP::BurstOf(cls == CLASS_HUNTER, cls == CLASS_MAGE, cls == CLASS_SHAMAN && spec("elemental"),
            cls == CLASS_PRIEST && spec("shadow"), cls == CLASS_WARLOCK && spec("affliction"));
    }

    void UpdateCorePlan(PlayerbotAI* ai, VashjEncounter const& fight, CorePlan& plan, uint32 now)
    {
        Player* bot = ai->GetBot();
        if (fight.generators.empty() || fight.phase != VP::Phase::Two)
        {
            ClearCorePlan(plan);
            return;
        }
        // A corpse some bot may loot comes first, then the living elemental; a corpse
        // only a real player may loot (round-robin looter) still keeps the relay up.
        Unit* source = fight.coreHolder;
        Creature* corpse = nullptr;
        if (!source)
        {
            for (Creature* candidate : fight.coreCorpses)
            {
                for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref && !corpse; ref = ref->next())
                    if (Player* member = ref->getSource(); member && CoreEligible(ai, fight, member, false) && CanLootCore(member, candidate))
                        corpse = candidate;
                if (corpse) break;
            }
            if (!corpse && !fight.tainted && !fight.coreCorpses.empty()) corpse = fight.coreCorpses.front();
            source = corpse ? static_cast<Unit*>(corpse) : fight.tainted;
        }
        if (!source)
        {
            // A thrown core is in nobody's bags for a second: keep the relay standing.
            if (plan.graceStart && WorldTimer::getMSTimeDiff(plan.graceStart, now) < VP::CORE_FLIGHT_GRACE_MS) return;
            ClearCorePlan(plan);
            return;
        }
        plan.graceStart = 0;
        ObjectGuid const guid = source->GetObjectGuid();
        GameObject* go = nullptr;
        for (GameObject* candidate : fight.generators)
            if (candidate->GetEntry() == plan.generator) go = candidate;
        bool rebuild = plan.spots.empty() || !go;
        if (plan.source != guid)
        {
            auto const it = std::find(plan.crew.begin(), plan.crew.end(), guid);
            if (!rebuild && fight.coreHolder && it != plan.crew.end())
            {
                // The core moved along the relay: the rest of the chain stands.
                auto const k = it - plan.crew.begin();
                plan.spots.erase(plan.spots.begin(), plan.spots.begin() + k);
                plan.crew.erase(plan.crew.begin(), plan.crew.begin() + k);
            }
            else rebuild = true;
            plan.source = guid;
            plan.holdSince = 0;
        }
        else if (!fight.coreHolder && std::hypot(source->GetPositionX() - plan.sx, source->GetPositionY() - plan.sy) > 4.0f)
            rebuild = true;
        if (fight.coreHolder && !plan.holdSince) plan.holdSince = now;
        else if (!fight.coreHolder) plan.holdSince = 0;
        // 2026-12-04 (15:53 pull): when a core lands on the last crew slot out of generator reach
        // (Welilan at 15:58:39), spots.size() shrinks to 1 with no next receiver; rebuild immediately.
        // 2026-12-04 (16:32 pull): if the carrier holds >= 4 s with next receiver off spot (Inisto
        // fleeing a Strider on gen #4 for 25 s), rebuild toward an alternate generator.
        bool holderAtGen = false;
        uint32 skipGenerator = 0;
        if (fight.coreHolder)
        {
            for (GameObject* candidate : fight.generators)
                if (UnitDistance(fight.coreHolder, candidate) <= VP::GENERATOR_REACH) { holderAtGen = true; go = candidate; plan.generator = candidate->GetEntry(); break; }
            bool const nextSpotReachable = plan.spots.size() >= 2 &&
                SpotDistance(fight.coreHolder, plan.spots[1]) <= VP::THROW_CHECK &&
                VashjSight(bot, SpotOf(fight.coreHolder), plan.spots[1]);
            if (!rebuild && VP::CoreNeedsReplan(true, holderAtGen, plan.spots.size(), nextSpotReachable))
                rebuild = true;
            else if (!rebuild && !holderAtGen && plan.spots.size() >= 2 && plan.crew.size() >= 2)
            {
                Player* next = ResolvePlayer(bot, plan.crew[1]);
                bool const nextReady = next && Living(bot, next) &&
                    (plan.spots.size() == 2 ? (go && UnitDistance(next, go) <= VP::GENERATOR_REACH)
                                            : SpotDistance2d(next, plan.spots[1]) <= VP::CREW_READY);
                if (VP::CoreHoldStalled(true, holderAtGen, WorldTimer::getMSTimeDiff(plan.holdSince, now), nextReady))
                {
                    rebuild = true;
                    skipGenerator = plan.generator;
                    GroupBotTrace::LogReason(ai, "vashj", "core_replan_stalled", fight.coreHolder,
                        "blocked_gen=" + std::to_string(skipGenerator));
                }
            }
        }
        if (rebuild)
        {
            plan.holdSince = fight.coreHolder ? now : 0;
            if (!holderAtGen || !go)
            {
                go = nullptr;
                for (GameObject* candidate : fight.generators)
                {
                    if (skipGenerator && fight.generators.size() > 1 && candidate->GetEntry() == skipGenerator)
                        continue;
                    if (!go || SpotDistance2d(source, SpotOf(candidate)) < SpotDistance2d(source, SpotOf(go))) go = candidate;
                }
                if (!go && !fight.generators.empty())
                    go = fight.generators.front();
                plan.generator = go->GetEntry();
            }
            plan.spots = BuildCoreChain(bot, source, fight.coreHolder != nullptr, go);
            plan.crew.assign(plan.spots.size(), ObjectGuid());
            plan.healer.Clear();
            plan.pickupChecked = 0;
        }
        plan.sx = source->GetPositionX();
        plan.sy = source->GetPositionY();
        if (plan.spots.empty()) return;
        if (fight.coreHolder) plan.crew[0] = guid;

        std::vector<Player*> pool;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member && std::find(plan.crew.begin(), plan.crew.end(), member->GetObjectGuid()) == plan.crew.end() &&
                CoreEligible(ai, fight, member, false)) pool.push_back(member);
        }
        size_t const last = plan.spots.size() - 1;
        std::vector<size_t> order{ 0 };
        if (last > 0) order.push_back(last);
        for (size_t i = 1; i < last; ++i) order.push_back(i);
        bool changed = rebuild;
        for (size_t i : order)
        {
            if (i == 0 && fight.coreHolder) continue;
            bool const looter = i == 0 && corpse;
            auto fits = [&](Player* member)
            {
                return CoreEligible(ai, fight, member, last > 0 && i == last) && (!looter || CanLootCore(member, corpse));
            };
            Player* current = ResolvePlayer(bot, plan.crew[i]);
            // Before: an eligible slot-zero bot kept the job regardless of its route.
            // Recheck the actual corpse after death and periodically if nobody can loot.
            if (looter && (!plan.pickupChecked || WorldTimer::getMSTimeDiff(plan.pickupChecked, now) >= 1600))
            {
                plan.pickupChecked = now;
                auto pickupCost = [&](Player* member)
                {
                    if (!member || !fits(member) || member->IsImmobilizedState() ||
                        member->HasAura(VP::SPELL_STATIC_CHARGE) ||
                        (member->GetPlayerbotAI() && !member->GetPlayerbotAI()->CanMove()))
                        return std::numeric_limits<float>::infinity();
                    if (UnitDistance(member, corpse) <= VP::LOOT_REACH && member->IsWithinLOSInMap(corpse))
                        return 0.0f;
                    std::vector<G3D::Vector3> route;
                    if (!VashjMeshRoute(member, plan.spots[0], route))
                        return std::numeric_limits<float>::infinity();
                    float distance = 0.0f;
                    for (size_t j = 1; j < route.size(); ++j)
                        distance += (route[j] - route[j - 1]).length();
                    return distance;
                };
                std::vector<Player*> candidates = pool;
                std::sort(candidates.begin(), candidates.end(), [&](Player* a, Player* b)
                {
                    float const da = UnitDistance(a, corpse), db = UnitDistance(b, corpse);
                    return da != db ? da < db : a->GetObjectGuid() < b->GetObjectGuid();
                });
                Player* best = current;
                float const incumbent = pickupCost(current);
                float closest = incumbent;
                unsigned evaluated = 0;
                for (Player* member : candidates)
                {
                    if (!fits(member)) continue;
                    if (evaluated++ >= 6 || closest == 0.0f) break;
                    float const cost = pickupCost(member);
                    if (cost < closest) { best = member; closest = cost; }
                }
                if (best && best != current && VP::BetterCorePickup(closest, incumbent, closest == 0.0f))
                {
                    if (current) pool.push_back(current);
                    plan.crew[i] = best->GetObjectGuid();
                    pool.erase(std::find(pool.begin(), pool.end(), best));
                    changed = true;
                    GroupBotTrace::LogReason(ai, "vashj", "core_pickup_reassigned", corpse,
                        "looter=" + std::string(best->GetName()) + ";route_yd=" + std::to_string(int(closest)));
                    continue;
                }
            }
            if (current && fits(current)) continue;
            Player* best = nullptr;
            float bestCost = 0.0f;
            for (Player* member : pool)
            {
                if (!fits(member)) continue;
                // Before 2026-12-04 (09:03 pull): VP::CrewPenalty(role, hunter) for every slot. The looter
                // stands on the Tainted Elemental, where a hunter (dead zone, Dralohn 2.4 yd) or a frost
                // mage (immune, Biana) does no damage to it while it lives.
                // float const cost = SpotDistance(member, plan.spots[i]) +
                //     VP::CrewPenalty(VashjRole(ai, fight, member), member->getClass() == CLASS_HUNTER);
                float const cost = SpotDistance(member, plan.spots[i]) +
                    VP::CrewPenalty(VashjRole(ai, fight, member), member->getClass() == CLASS_HUNTER) +
                    VP::LooterPenalty(i == 0, member->getClass() == CLASS_HUNTER, VashjTaintedImmune(member));
                if (!best || cost < bestCost) { best = member; bestCost = cost; }
            }
            ObjectGuid const chosen = best ? best->GetObjectGuid() : ObjectGuid();
            changed = changed || chosen != plan.crew[i];
            plan.crew[i] = chosen;
            if (best) pool.erase(std::find(pool.begin(), pool.end(), best));
        }

        // A carrier on the steps is out of reach of the healers' ring: one healer goes to the rim above it.
        if (VP::OnSlope(plan.spots[0].z))
        {
            Player* healer = ResolvePlayer(bot, plan.healer);
            auto healerFits = [&](Player* member)
            {
                return Living(bot, member) && member->GetMap() == bot->GetMap() && member->GetPlayerbotAI() &&
                    VashjRole(ai, fight, member) == VP::Role::Healer &&
                    std::find(plan.crew.begin(), plan.crew.end(), member->GetObjectGuid()) == plan.crew.end();
            };
            if (!healer || !healerFits(healer))
            {
                healer = nullptr;
                VashjSpot const above = Polar(VP::RIM_RADIUS, CentreBearing(plan.spots[0].x, plan.spots[0].y));
                for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* member = ref->getSource();
                    if (member && healerFits(member) && (!healer || SpotDistance(member, above) < SpotDistance(healer, above)))
                        healer = member;
                }
                plan.healer = healer ? healer->GetObjectGuid() : ObjectGuid();
            }
        }
        else plan.healer.Clear();

        if (changed)
        {
            std::string crew;
            for (ObjectGuid const& member : plan.crew)
            {
                Player* player = ResolvePlayer(bot, member);
                crew += (crew.empty() ? "" : ">") + std::string(player ? player->GetName() : "none");
            }
            Player* healer = ResolvePlayer(bot, plan.healer);
            GroupBotTrace::LogReason(ai, "vashj", "core_plan", source, "generator=" + std::to_string(plan.generator) +
                ";spots=" + std::to_string(plan.spots.size()) + ";crew=" + crew +
                ";healer=" + (healer ? healer->GetName() : "none") +
                ";source=" + (fight.coreHolder ? "carrier" : corpse ? "corpse" : "elemental"));
        }
        if (fight.coreHolder && !holderAtGen && (plan.crew.size() < 2 || !ResolvePlayer(bot, plan.crew[1])))
        {
            GroupBotTrace::LogReason(ai, "vashj", "core_replan_no_receiver", fight.coreHolder);
            plan.spots.clear();
            plan.crew.clear();
            plan.refreshed = 0;
        }
    }

    // 2026-12-04 (07:38 pull): the raid ran Group Loot. A white Tainted Core then belongs only to
    // the round-robin looter: the first corpse was the real player's turn, no bot could take it,
    // and the relay waited 97 s for a core nobody looted. The bots cannot change the loot method
    // (leader only), so they say so in raid chat: once per encounter about the method, once per
    // corpse that only a real player may loot.
    void VashjLootNotices(PlayerbotAI* ai, VashjEncounter const& fight, CorePlan& plan, uint32 now)
    {
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        if (!group) return;
        // 2026-12-04: Tainted Elemental (22009) corpses are forced FREE_FOR_ALL in Loot::SetGroupLootRight,
        // so the pre-pull Group Loot warning is no longer needed. (Keep core_player_loot as a safety net.)
        (void)now;
        if (fight.phase != VP::Phase::Two || fight.coreHolder || plan.source == plan.playerLootNoticed) return;
        Creature* corpse = nullptr;
        for (Creature* candidate : fight.coreCorpses)
            if (candidate->GetObjectGuid() == plan.source) corpse = candidate;
        if (!corpse) return;
        Player* owner = nullptr;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || !CanLootCore(member, corpse)) continue;
            if (member->GetPlayerbotAI()) return;              // a bot can take it: the relay handles it
            if (!owner) owner = member;
        }
        if (!owner) return;
        plan.playerLootNoticed = plan.source;
        Player* receiver = nullptr;
        for (size_t i = 1; i < plan.crew.size() && !receiver; ++i) receiver = ResolvePlayer(bot, plan.crew[i]);
        ai->SayToRaid(std::string(owner->GetName()) + ": only you can loot this Tainted Core (dead Tainted Elemental at the foot of the steps). " +
            (receiver ? "Loot it and throw it to " + std::string(receiver->GetName()) + "." : "Loot it and take it to a Shield Generator."));
        GroupBotTrace::LogReason(ai, "vashj", "core_player_loot", corpse,
            "owner=" + std::string(owner->GetName()) + ";receiver=" + (receiver ? receiver->GetName() : "none"));
    }

    void RefreshCorePlan(PlayerbotAI* ai, VashjEncounter& fight)
    {
        Player* bot = ai->GetBot();
        uint32 const now = WorldTimer::getMSTime();
        std::lock_guard<std::mutex> guard(corePlanLock);
        CorePlan& plan = corePlans[bot->GetInstanceId()];
        if (!plan.refreshed || WorldTimer::getMSTimeDiff(plan.refreshed, now) >= VASHJ_CORE_PLAN_MS)
        {
            plan.refreshed = now;
            UpdateCorePlan(ai, fight, plan, now);
            VashjLootNotices(ai, fight, plan, now);
        }
        for (GameObject* go : fight.generators)
            if (go->GetEntry() == plan.generator) fight.coreGenerator = go;
        for (Creature* corpse : fight.coreCorpses)
            if (corpse->GetObjectGuid() == plan.source) fight.coreCorpse = corpse;
        fight.coreSpots = plan.spots;
        for (ObjectGuid const& member : plan.crew) fight.coreCrew.push_back(ResolvePlayer(bot, member));
        fight.coreHealer = ResolvePlayer(bot, plan.healer);
    }

    // ---- Roles, tanks, targets -------------------------------------------------
    bool VashjTank(VashjEncounter const& fight, Unit const* unit)
    {
        return unit && (unit == fight.mainTank ||
            std::find(fight.eliteTanks.begin(), fight.eliteTanks.end(), unit) != fight.eliteTanks.end());
    }

    char const* VashjSnare(PlayerbotAI* ai, Player const* player)
    {
        if (player->HasSpell(5116)) return "concussive shot";
        if (player->HasSpell(31589)) return "slow";
        if (player->HasSpell(18223)) return "curse of exhaustion";
        if (player->HasSpell(116) || (ai && ai->HasSpell("frostbolt"))) return "frostbolt";
        if (player->HasSpell(8056)) return "frost shock";
        return nullptr;
    }

    // Rank instant openers ahead of a cast-bar slow when they have a real shot.
    bool VashjInstantSnareWindow(Player* player, Unit* add)
    {
        uint32 const id = player->HasSpell(5116) ? 5116u : player->HasSpell(8056) ? 8056u :
            player->HasSpell(18223) ? 18223u : 0u;
        float const range = id == 5116u ? 34.0f : id == 8056u ? 20.0f : 29.0f;
        float const distance = UnitDistance(player, add);
        return id && distance > VP::PANIC_RADIUS && distance <= range &&
            player->IsSpellReady(id) && player->IsWithinLOSInMap(add);
    }

    struct VashjAddAssignment { ObjectGuid primary, backup; uint32 since = 0, looseSince = 0, heldSince = 0; };
    struct VashjAddPlan
    {
        uint32 refreshed = 0;
        std::unordered_map<ObjectGuid, VashjAddAssignment> striders, elites;
    };
    std::mutex vashjAddPlanLock;
    std::unordered_map<uint32, VashjAddPlan> vashjAddPlans;
    // Main tank of the running encounter per instance (see GetVashjEncounter), same lock.
    std::unordered_map<uint32, ObjectGuid> vashjMainTanks;

    void RefreshVashjAddPlan(PlayerbotAI* ai, VashjEncounter& fight)
    {
        Player* bot = ai->GetBot();
        uint32 const now = WorldTimer::getMSTime();
        std::lock_guard<std::mutex> lock(vashjAddPlanLock);
        VashjAddPlan& plan = vashjAddPlans[bot->GetInstanceId()];
        if (fight.phase != VP::Phase::Two) { plan = {}; return; }
        auto rankByGuid = [](Unit* a, Unit* b) { return a->GetObjectGuid() < b->GetObjectGuid(); };
        std::sort(fight.striders.begin(), fight.striders.end(), rankByGuid);
        auto eligible = [&](Player* member)
        {
            return Living(bot, member) && member->GetMap() == bot->GetMap() && InGroup(bot, member) &&
                member->GetPlayerbotAI() && CentreDistance(member) <= VASHJ_ROOM && !HasCore(member);
        };
        bool urgentRefresh = !plan.refreshed || WorldTimer::getMSTimeDiff(plan.refreshed, now) >= VASHJ_ADD_SCAN_MS;
        if (!urgentRefresh)
        {
            for (Unit* add : fight.striders)
            {
                auto it = plan.striders.find(add->GetObjectGuid());
                if (it == plan.striders.end() || !eligible(ResolvePlayer(bot, it->second.primary)))
                { urgentRefresh = true; break; }
            }
        }
        if (!urgentRefresh)
        {
            for (Unit* add : fight.elites)
            {
                auto it = plan.elites.find(add->GetObjectGuid());
                if (it == plan.elites.end() || !eligible(ResolvePlayer(bot, it->second.primary)))
                { urgentRefresh = true; break; }
            }
        }
        if (urgentRefresh)
        {
            plan.refreshed = now;
            auto prune = [](auto& assignments, auto const& adds)
            {
                for (auto it = assignments.begin(); it != assignments.end();)
                    if (std::none_of(adds.begin(), adds.end(), [&](Unit* add) { return add->GetObjectGuid() == it->first; }))
                        it = assignments.erase(it);
                    else ++it;
            };
            prune(plan.striders, fight.striders);
            prune(plan.elites, fight.elites);
            std::vector<Player*> ranged;
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->getSource(); eligible(member) && VashjSnare(member->GetPlayerbotAI(), member) &&
                    VashjRole(ai, fight, member) == VP::Role::Ranged &&
                    std::find(fight.coreCrew.begin(), fight.coreCrew.end(), member) == fight.coreCrew.end())
                    ranged.push_back(member);
            std::vector<Player*> used;
            for (Unit* add : fight.striders)
            {
                auto& duty = plan.striders[add->GetObjectGuid()];
                auto pick = [&](ObjectGuid guid, bool forBackup)
                {
                    Player* current = ResolvePlayer(bot, guid);
                    auto fits = [&](Player* member)
                    {
                        return member && !member->IsCrowdControlled() &&
                            std::find(used.begin(), used.end(), member) == used.end();
                    };
                    if (current && std::find(used.begin(), used.end(), current) == used.end() &&
                        std::find(ranged.begin(), ranged.end(), current) != ranged.end()) return current;
                    Player* best = nullptr;
                    float score = 0.0f;
                    for (Player* member : ranged)
                    {
                        if (!fits(member)) continue;
                        // 2026-12-03 (21:31 pull): mages and shamans were picked and never held it;
                        // hunters (Distracting Shot, instant slows) now come first for primary kiter.
                        // 2026-12-04 (15:53 pull): backup slow slot welcomes mages/ranged already in LoS & 20-35 yd snare range.
                        float const dist = UnitDistance(member, add);
                        bool const inBackupSlowSpot = forBackup && member->IsWithinLOSInMap(add) &&
                            dist >= VP::STRIDER_CLEAR && dist <= 35.0f;
                        float const cost = dist +
                            (member->IsWithinLOSInMap(add) ? 0.0f : 35.0f) +
                            (!forBackup && member->getClass() == CLASS_MAGE ? 12.0f : 0.0f) -
                            (!forBackup && member->getClass() == CLASS_HUNTER ? VP::KITER_HUNTER_BONUS : 0.0f) -
                            (inBackupSlowSpot ? 30.0f : 0.0f) -
                            (VashjInstantSnareWindow(member, add) ? 40.0f : 0.0f);
                        if (!best || cost < score || (cost == score && member->GetObjectGuid() < best->GetObjectGuid()))
                        { best = member; score = cost; }
                    }
                    return best;
                };
                Player* primary = pick(duty.primary, false);
                if (primary) used.push_back(primary);
                Player* backup = pick(duty.backup, true);
                ObjectGuid const primaryGuid = primary ? primary->GetObjectGuid() : ObjectGuid();
                ObjectGuid const backupGuid = backup ? backup->GetObjectGuid() : ObjectGuid();
                if (duty.primary != primaryGuid || duty.backup != backupGuid || !duty.since)
                {
                    if (duty.primary != primaryGuid || !duty.since) duty.since = now;
                    duty.primary = primaryGuid;
                    duty.backup = backupGuid;
                    GroupBotTrace::LogReason(ai, "vashj", "strider_assignment", add,
                        "kiter=" + std::string(primary ? primary->GetName() : "none") +
                        ";backup=" + std::string(backup ? backup->GetName() : "none"));
                }
                Unit* const victim = add->GetVictim();
                bool const held = victim && ((primary && victim == primary) || (backup && victim == backup));
                if (held) duty.looseSince = 0;
                else if (!duty.looseSince) duty.looseSince = std::max(1u, now);
            }
            std::vector<Player*> tanks;
            for (Player* tank : fight.eliteTanks)
                if (eligible(tank)) tanks.push_back(tank);
            // 2026-12-04 (15:53 pull): when an Elite tank dies, the Phase 2 main tank steps in immediately
            // rather than waiting after deaths; also keep a living tank assigned even if briefly feared.
            bool const mainTankFreeToHelp = fight.mainTank && eligible(fight.mainTank) &&
                std::find(tanks.begin(), tanks.end(), fight.mainTank) == tanks.end();
            if (tanks.size() < 2 && mainTankFreeToHelp)
                tanks.push_back(fight.mainTank);
            std::unordered_map<Player*, unsigned> jobs;
            for (Unit* add : fight.elites)
            {
                auto& duty = plan.elites[add->GetObjectGuid()];
                Player* current = ResolvePlayer(bot, duty.primary);
                Player* chosenPrimary = nullptr;
                if (eligible(current) && std::find(tanks.begin(), tanks.end(), current) != tanks.end() &&
                    (!current->IsCrowdControlled() || std::none_of(tanks.begin(), tanks.end(),
                        [&](Player* t) { return eligible(t) && !t->IsCrowdControlled() && jobs[t] == 0; })))
                {
                    chosenPrimary = current;
                }
                else
                {
                    bool const freeOtherEliteTank = std::any_of(fight.eliteTanks.begin(), fight.eliteTanks.end(),
                        [&](Player* t) { return eligible(t) && !t->IsCrowdControlled() && jobs[t] == 0; });
                    float score = 0.0f;
                    for (Player* tank : tanks)
                    {
                        if (!eligible(tank)) continue;
                        float const cost = UnitDistance(tank, add) + 45.0f * float(jobs[tank]) +
                            (tank->IsCrowdControlled() ? 80.0f : 0.0f) +
                            (tank == fight.mainTank && freeOtherEliteTank ? 40.0f : 0.0f) -
                            (add->GetVictim() == tank ? 30.0f : 0.0f);
                        if (!chosenPrimary || cost < score) { chosenPrimary = tank; score = cost; }
                    }
                }
                Player* chosenBackup = nullptr;
                float backupScore = 0.0f;
                for (Player* tank : tanks)
                {
                    if (!eligible(tank) || tank == chosenPrimary) continue;
                    float const cost = UnitDistance(tank, add) + 25.0f * float(jobs[tank]) +
                        (tank->IsCrowdControlled() ? 80.0f : 0.0f) -
                        (add->GetVictim() == tank ? 20.0f : 0.0f);
                    if (!chosenBackup || cost < backupScore) { chosenBackup = tank; backupScore = cost; }
                }
                if (!chosenBackup && mainTankFreeToHelp && chosenPrimary != fight.mainTank)
                    chosenBackup = fight.mainTank;
                ObjectGuid const assigned = chosenPrimary ? chosenPrimary->GetObjectGuid() : ObjectGuid();
                ObjectGuid const backupAssigned = chosenBackup ? chosenBackup->GetObjectGuid() : ObjectGuid();
                if (assigned != duty.primary || backupAssigned != duty.backup || !duty.since)
                {
                    duty.primary = assigned;
                    duty.backup = backupAssigned;
                    duty.since = now;
                    GroupBotTrace::LogReason(ai, "vashj", "elite_intercept_assignment", add,
                        "tank=" + std::string(chosenPrimary ? chosenPrimary->GetName() : "none") +
                        ";backup=" + std::string(chosenBackup ? chosenBackup->GetName() : "none"));
                }
                if (chosenPrimary) ++jobs[chosenPrimary];
            }
        }
        for (Unit* add : fight.striders)
        {
            auto it = plan.striders.find(add->GetObjectGuid());
            if (it == plan.striders.end()) continue;
            auto const& duty = it->second;
            fight.striderDuties.push_back({add, ResolvePlayer(bot, duty.primary), ResolvePlayer(bot, duty.backup), duty.since,
                duty.looseSince});
        }
        for (Unit* add : fight.elites)
        {
            auto it = plan.elites.find(add->GetObjectGuid());
            if (it == plan.elites.end())
            {
                fight.eliteOwners.push_back(nullptr);
                fight.eliteBackups.push_back(nullptr);
                fight.eliteHeld.push_back(false);
                continue;
            }
            auto& duty = it->second;
            Unit* const victim = add->GetVictim();
            bool const victimIsTank = VashjTank(fight, victim);
            if (victimIsTank) duty.heldSince = duty.heldSince ? duty.heldSince : std::max(1u, now);
            else duty.heldSince = 0;
            float const victimThreat = victimIsTank ? add->getThreatManager().getThreat(victim) : 0.0f;
            uint32 const heldMs = duty.heldSince ? WorldTimer::getMSTimeDiff(duty.heldSince, now) : 0u;
            fight.eliteOwners.push_back(ResolvePlayer(bot, duty.primary));
            fight.eliteBackups.push_back(ResolvePlayer(bot, duty.backup));
            fight.eliteHeld.push_back(VP::ElitePickupHeld(victimIsTank, victimThreat, heldMs));
        }
    }

    VashjEncounter::StriderDuty const* VashjStriderDuty(VashjEncounter const& fight, Unit const* add)
    {
        for (auto const& duty : fight.striderDuties) if (duty.add == add) return &duty;
        return nullptr;
    }

    // Off its kiter too long (or no kiter left): every ranged bot burns it (VashjPolicy::StriderBurn).
    bool VashjStriderBurning(Player* bot, VashjEncounter const& fight, Unit* strider)
    {
        auto const* duty = VashjStriderDuty(fight, strider);
        if (!duty) return false;
        uint32 const loose = duty->looseSince ? WorldTimer::getMSTimeDiff(duty->looseSince, WorldTimer::getMSTime()) : 0;
        return VP::StriderBurn(Living(bot, duty->primary) || Living(bot, duty->backup), loose);
    }

    bool VashjStriderAllowed(Player* bot, VashjEncounter const& fight, Unit* strider)
    {
        auto const* duty = VashjStriderDuty(fight, strider);
        if (!duty || !Living(bot, duty->primary)) return true;
        if (VashjStriderBurning(bot, fight, strider)) return true;
        Player* owner = duty->backup && strider->GetVictim() == duty->backup ? duty->backup : duty->primary;
        uint32 const now = WorldTimer::getMSTime();
        uint32 const sinceMs = duty->since ? WorldTimer::getMSTimeDiff(duty->since, now) : 0;
        uint32 const looseMs = duty->looseSince ? WorldTimer::getMSTimeDiff(duty->looseSince, now) : 0;
        bool const controlled = strider->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED) ||
            strider->HasAuraType(SPELL_AURA_MOD_ROOT) || strider->HasAuraType(SPELL_AURA_MOD_STUN);
        // Before 2026-12-04 (10:27 review): StriderSupportReady locked casters out after one spell
        // because a single Distracting Shot only gives 900 threat.
        return VP::StriderDamageOpen(bot == owner, Living(bot, duty->primary) || Living(bot, duty->backup),
            sinceMs, looseMs, controlled);
    }

    // Before: Elite GUID sorted into index modulo tanks (retained for survivors in phase 3).
    Player* EliteOwner(VashjEncounter const& fight, size_t index)
    {
        if (fight.phase == VP::Phase::Two && index < fight.eliteOwners.size()) return fight.eliteOwners[index];
        if (fight.eliteTanks.empty()) return fight.phase == VP::Phase::Two ? fight.mainTank : nullptr;
        return fight.eliteTanks[VP::EliteTankFor(int(index), int(fight.eliteTanks.size()))];
    }
    Player* EliteOwner(VashjEncounter const& fight, Unit const* elite)
    {
        auto const it = std::find(fight.elites.begin(), fight.elites.end(), elite);
        return it == fight.elites.end() ? nullptr : EliteOwner(fight, size_t(it - fight.elites.begin()));
    }
    bool EliteHeld(VashjEncounter const& fight, Unit* elite)
    {
        // Don't open DPS or release backup rescue on a new/loose spawn until a tank confirms threat or hold time.
        if (fight.phase == VP::Phase::Two)
        {
            auto const it = std::find(fight.elites.begin(), fight.elites.end(), elite);
            if (it != fight.elites.end())
            {
                size_t const idx = size_t(it - fight.elites.begin());
                if (idx < fight.eliteHeld.size())
                    return fight.eliteHeld[idx];
            }
        }
        return VashjTank(fight, elite->GetVictim()) ||
            (!EliteOwner(fight, elite) && fight.eliteTanks.empty() && !fight.mainTank);
    }
    bool EliteBackupOnDuty(VashjEncounter const& fight, size_t idx, Player const* bot)
    {
        return fight.phase == VP::Phase::Two && bot && idx < fight.elites.size() && idx < fight.eliteBackups.size() &&
            fight.eliteBackups[idx] == bot && !EliteHeld(fight, fight.elites[idx]);
    }
    bool EliteBackupOnDuty(VashjEncounter const& fight, Unit const* elite, Player const* bot)
    {
        auto const it = std::find(fight.elites.begin(), fight.elites.end(), elite);
        return it != fight.elites.end() && EliteBackupOnDuty(fight, size_t(it - fight.elites.begin()), bot);
    }

    bool VashjBossReady(Player* bot, VashjEncounter const& fight)
    {
        Player* tank = fight.mainTank;
        if (!tank || bot == tank) return true;
        auto& threat = fight.boss->getThreatManager();
        float const own = bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) ? 0.0f : threat.getThreat(bot);
        return VP::BossThreatReady(own, bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f, threat.getThreat(tank),
            fight.boss->GetVictim() == tank);
    }

    bool VashjAttackAllowed(PlayerbotAI* ai, VashjEncounter const& fight, Unit* target)
    {
        if (!fight.active || !VashjUnit(target)) return true;
        Player* bot = ai->GetBot();
        VP::Role const role = VashjRole(ai, fight, bot);
        if (role == VP::Role::Healer || target->GetEntry() == VP::NPC_SPORE_TRIGGER) return false;
        bool const tank = role == VP::Role::MainTank || role == VP::Role::EliteTank;
        if (target == fight.boss)
            return fight.phase != VP::Phase::Two && (role == VP::Role::MainTank || VashjBossReady(bot, fight));
        switch (target->GetEntry())
        {
            case VP::NPC_STRIDER: return role == VP::Role::Ranged && VashjStriderAllowed(bot, fight, target);
            case VP::NPC_ELITE:
                return tank || EliteHeld(fight, target) || bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION);
            default: return true;
        }
    }

    bool VashjTankMayTaunt(PlayerbotAI* ai, VashjEncounter const& fight, Unit* enemy)
    {
        Player* bot = ai->GetBot();
        if (!enemy || enemy->GetVictim() == bot) return false;
        if (enemy == fight.boss) return bot == fight.mainTank && fight.phase != VP::Phase::Two;
        return enemy->GetEntry() == VP::NPC_ELITE &&
            (EliteOwner(fight, enemy) == bot ||
                (EliteBackupOnDuty(fight, enemy, bot) && !VashjTank(fight, enemy->GetVictim())));
    }

    struct VashjDanger { float x, y, z, radius; };
    // A charged player that will walk out itself is not avoided by the others.
    bool ChargeCarrierMoves(Player* carrier, VashjEncounter const& fight)
    {
        return carrier->GetPlayerbotAI() && fight.boss->GetVictim() != carrier && !HasCore(carrier) &&
            !carrier->IsCrowdControlled() && !carrier->IsImmobilizedState();
    }
    std::vector<VashjDanger> VashjDangers(PlayerbotAI* ai, VashjEncounter const& fight)
    {
        std::vector<VashjDanger> dangers;
        Player* bot = ai->GetBot();
        auto add = [&](Unit* unit, float radius)
        {
            dangers.push_back({ unit->GetPositionX(), unit->GetPositionY(), unit->GetPositionZ(), radius });
        };
        for (Unit* spore : fight.spores) add(spore, VP::SPORE_CLEAR);
        for (Unit* strider : fight.striders) add(strider, VP::STRIDER_CLEAR);
        bool const charged = bot->HasAura(VP::SPELL_STATIC_CHARGE);
        if (charged && fight.boss->GetVictim() == bot) return dangers;   // the tank stays; the others step away
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member == bot || !Living(bot, member) || member->GetMap() != bot->GetMap()) continue;
            if (charged || (member->HasAura(VP::SPELL_STATIC_CHARGE) && !ChargeCarrierMoves(member, fight)))
                add(member, VP::STATIC_CLEAR);
        }
        return dangers;
    }

    struct VashjMemo { ObjectGuid bot; uint32 stamp = 0, instance = 0; bool valid = false; VashjEncounter fight; };
    struct VashjTargetMemo { ObjectGuid bot; uint32 stamp = 0; bool valid = false; Unit* target = nullptr; };
    struct VashjUrgentMemo { ObjectGuid bot; uint32 stamp = 0; bool valid = false, urgent = false; };
    // Dozens of multiplier / trigger calls per bot tick share one evaluation; a
    // stamp never outlives the tick, so the cached pointers cannot dangle.
    thread_local VashjMemo vashjMemo;
    thread_local VashjTargetMemo vashjTargetMemo;
    thread_local VashjUrgentMemo vashjUrgentMemo;

    uint32 SpotKey(VP::Phase phase, VP::Role role, int index, int count, float ax, float ay, bool coreHealer, VashjSpot const& core)
    {
        uint32 key = uint32(phase) * 7u + uint32(role) * 31u + uint32(index) * 131u + uint32(count) * 1009u;
        key = key * 16777619u ^ uint32(int32(ax * 2.0f)) * 2654435761u;
        key = key * 16777619u ^ uint32(int32(ay * 2.0f)) * 40503u;
        if (coreHealer) key = key * 16777619u ^ uint32(int32(core.x)) * 97u ^ uint32(int32(core.y)) * 193u ^ 0x5bd1e995u;
        return key;
    }

    // Tactical spots use the measured platform rim, not a guessed stair waypoint.
    // The route solver below confirms floor, path and avoidance before dispatch.
    std::vector<VashjSpot> VashjAddSpots(PlayerbotAI* ai, VashjEncounter const& fight, char const*& reason)
    {
        std::vector<VashjSpot> spots;
        if (fight.phase != VP::Phase::Two) return spots;
        Player* bot = ai->GetBot();
        if (std::find(fight.coreCrew.begin(), fight.coreCrew.end(), bot) != fight.coreCrew.end() ||
            bot == fight.coreHealer) return spots;
        auto append = [&](float radius, float bearing, Unit* add, bool kite)
        {
            VashjSpot spot = Polar(radius, bearing);
            if (!VashjFloor(bot, spot, VP::FloorZ(radius), 2.0f)) return;
            if (kite)
            {
                if (add && (SpotDistance(add, spot) < 22.0f || SpotDistance(add, spot) > 39.0f ||
                    !VashjSight(bot, spot, SpotOf(add)))) return;
                for (auto const& core : fight.coreSpots)
                    if (SpotDistance(spot, core) < VP::STATIC_CLEAR) return;
            }
            spots.push_back(spot);
        };
        for (auto const& duty : fight.striderDuties)
        {
            Unit* add = duty.add;
            bool const chased = add->GetVictim() == bot;
            if (duty.primary != bot && !(duty.backup == bot && chased)) continue;
            if (!chased && duty.backup && add->GetVictim() == duty.backup) continue;
            float const distance = UnitDistance(bot, add);
            if (distance >= (chased ? 28.0f : 21.0f) && distance <= (chased ? 36.0f : 32.0f) &&
                bot->IsWithinLOSInMap(add)) return spots;
            if (chased && distance > 36.0f) return spots;
            float const a = CentreBearing(add->GetPositionX(), add->GetPositionY());
            if (chased)
            {
                std::vector<VashjSpot> longLegs, shortLegs;
                for (float degrees : { 30.0f, -30.0f, 40.0f, -40.0f, 50.0f, -50.0f, 22.0f, -22.0f })
                {
                    VashjSpot spot = Polar(VP::RIM_RADIUS - 2.0f, a + degrees * VP::DEG);
                    if (!VashjFloor(bot, spot, VP::FloorZ(VP::RIM_RADIUS - 2.0f), 2.0f)) continue;
                    if (SpotDistance(add, spot) < 22.0f || SpotDistance(add, spot) > 39.0f ||
                        !VashjSight(bot, spot, SpotOf(add))) continue;
                    bool nearCore = false;
                    for (auto const& core : fight.coreSpots)
                        if (SpotDistance(spot, core) < VP::STATIC_CLEAR) { nearCore = true; break; }
                    if (nearCore) continue;
                    (SpotDistance(bot, spot) >= VP::STRIDER_FLEE_MIN_LEG ? longLegs : shortLegs).push_back(spot);
                }
                spots = !longLegs.empty() ? std::move(longLegs) : std::move(shortLegs);
                std::stable_sort(spots.begin(), spots.end(), [&](VashjSpot const& lhs, VashjSpot const& rhs)
                {
                    return VP::StriderFleeScore(SpotDistance(add, lhs), SpotDistance(bot, lhs)) >
                        VP::StriderFleeScore(SpotDistance(add, rhs), SpotDistance(bot, rhs));
                });
                reason = "strider_kite";
                return spots;
            }
            for (float degrees : { 24.0f, -24.0f, 32.0f, -32.0f, 18.0f, -18.0f, 38.0f, -38.0f, 0.0f })
                append(VP::RIM_RADIUS - 2.0f, a + degrees * VP::DEG, add, true);
            std::stable_sort(spots.begin(), spots.end(), [&](VashjSpot const& lhs, VashjSpot const& rhs)
            {
                auto cost = [&](VashjSpot const& spot)
                {
                    return SpotDistance(bot, spot) + 2.0f * std::fabs(SpotDistance(add, spot) - 29.0f);
                };
                return cost(lhs) < cost(rhs);
            });
            reason = "strider_intercept";
            return spots;
        }
        // Assigned ranged Tainted shooters walk into safe firing range of a live Tainted Elemental on the stairs/outer ring.
        if (VashjRole(ai, fight, bot) == VP::Role::Ranged && fight.tainted && !VashjTaintedImmune(bot) &&
            std::find(fight.taintedShooters.begin(), fight.taintedShooters.end(), bot) != fight.taintedShooters.end() &&
            (UnitDistance(bot, fight.tainted) > 33.0f || !bot->IsWithinLOSInMap(fight.tainted)))
        {
            auto safeFromStriders = [&](VashjSpot const& spot)
            {
                for (Unit* s : fight.striders)
                    if (SpotDistance(s, spot) < VP::STRIDER_CLEAR + 4.0f) return false;
                return true;
            };
            float const tb = CentreBearing(fight.tainted->GetPositionX(), fight.tainted->GetPositionY());
            for (float r : { 55.0f, 53.0f })
                for (float deg : { 0.0f, 8.0f, -8.0f, 16.0f, -16.0f, 24.0f, -24.0f })
                {
                    VashjSpot spot = Polar(r, tb + deg * VP::DEG);
                    if (VashjFloor(bot, spot, VP::FloorZ(r), 2.0f) &&
                        SpotDistance(fight.tainted, spot) <= 35.0f && safeFromStriders(spot) &&
                        VashjSight(bot, spot, SpotOf(fight.tainted)))
                        spots.push_back(spot);
                }
            if (!spots.empty())
            {
                std::stable_sort(spots.begin(), spots.end(), [&](VashjSpot const& lhs, VashjSpot const& rhs)
                {
                    return SpotDistance(bot, lhs) < SpotDistance(bot, rhs);
                });
                reason = "tainted_engage";
                return spots;
            }
        }
        // Non-kiting ranged walk within safe firing range (26-33 yd) of the focus Strider
        // instead of standing across a 114 yd platform out of sight.
        if (VashjRole(ai, fight, bot) == VP::Role::Ranged && !fight.striders.empty())
        {
            bool const taintedBusy = fight.tainted &&
                std::find(fight.taintedShooters.begin(), fight.taintedShooters.end(), bot) != fight.taintedShooters.end();
            // Only cancel strider_engage if an urgent centre elemental is already within this bot's RANGED_REACH (36 yd).
            // Before 2026-12-04 (12:27 review): any elemental within ENCHANTED_CLOSE and in reach.
            // bool const closeElemental = std::any_of(fight.enchanted.begin(), fight.enchanted.end(), [&](Unit* e)
            //     { return CentreDistance(e) <= VP::ENCHANTED_CLOSE && UnitDistance(bot, e) <= VP::RANGED_REACH; });
            bool const closeElemental = std::any_of(fight.enchantedInterceptors.begin(), fight.enchantedInterceptors.end(),
                    [&](auto const& pair) { return pair.second == bot; }) ||
                std::any_of(fight.enchanted.begin(), fight.enchanted.end(), [&](Unit* e)
                    { return CentreDistance(e) <= VP::ENCHANTED_LAST && UnitDistance(bot, e) <= VP::RANGED_REACH; });
            if (!taintedBusy && !closeElemental)
            {
                Unit* focus = nullptr;
                for (Unit* s : fight.striders)
                    if (!focus || s->GetHealthPercent() < focus->GetHealthPercent() ||
                        (s->GetHealthPercent() == focus->GetHealthPercent() && s->GetObjectGuid() < focus->GetObjectGuid()))
                        focus = s;
                if (focus && (UnitDistance(bot, focus) > 35.0f || !bot->IsWithinLOSInMap(focus)))
                {
                    auto safeFromStriders = [&](VashjSpot const& spot)
                    {
                        for (Unit* s : fight.striders)
                            if (SpotDistance(s, spot) < VP::STRIDER_CLEAR + 4.0f) return false;
                        return true;
                    };
                    float const sc = CentreDistance(focus);
                    float const sb = CentreBearing(focus->GetPositionX(), focus->GetPositionY());
                    if (sc > VP::RIM_RADIUS)
                    {
                        // 2026-12-04 (12:01 pull): walking head-on to deg=0 rim edge (r=55) walked Mahpussissu
                        // and Sholse straight into Strider 1 climbing the stairs. Stage laterally at 44-48 yd instead.
                        for (float r : { 44.0f, 48.0f })
                            for (float deg : { 18.0f, -18.0f, 28.0f, -28.0f, 36.0f, -36.0f })
                            {
                                VashjSpot spot = Polar(r, sb + deg * VP::DEG);
                                if (VashjFloor(bot, spot, VP::FloorZ(r), 2.0f) &&
                                    SpotDistance(focus, spot) <= 35.0f && safeFromStriders(spot) &&
                                    VashjSight(bot, spot, SpotOf(focus)))
                                    spots.push_back(spot);
                            }
                    }
                    else
                    {
                        float const inward = std::atan2(VP::CENTER_Y - focus->GetPositionY(), VP::CENTER_X - focus->GetPositionX());
                        for (float deg : { 0.0f, 20.0f, -20.0f, 40.0f, -40.0f, 60.0f, -60.0f, 80.0f, -80.0f, 100.0f, -100.0f })
                        {
                            float const ang = inward + deg * VP::DEG;
                            VashjSpot spot{ focus->GetPositionX() + 32.0f * std::cos(ang),
                                focus->GetPositionY() + 32.0f * std::sin(ang), 0.0f };
                            float const r = CentreDistance(spot.x, spot.y);
                            if (r <= 54.0f && VashjFloor(bot, spot, VP::FloorZ(r), 2.0f) &&
                                safeFromStriders(spot) && VashjSight(bot, spot, SpotOf(focus)))
                                spots.push_back(spot);
                        }
                    }
                    if (!spots.empty())
                    {
                        std::stable_sort(spots.begin(), spots.end(), [&](VashjSpot const& lhs, VashjSpot const& rhs)
                        {
                            return SpotDistance(bot, lhs) < SpotDistance(bot, rhs);
                        });
                        reason = "strider_engage";
                        return spots;
                    }
                }
            }
        }
        Unit* elite = nullptr;
        for (size_t i = 0; i < fight.elites.size(); ++i)
            if (EliteOwner(fight, i) == bot || EliteBackupOnDuty(fight, i, bot))
            {
                Unit* add = fight.elites[i];
                bool const loose = !EliteHeld(fight, add);
                bool const previousLoose = elite && !EliteHeld(fight, elite);
                bool const primary = EliteOwner(fight, i) == bot;
                bool const prevPrimary = elite && EliteOwner(fight, elite) == bot;
                if (!elite || (loose && !previousLoose) || (loose == previousLoose && primary && !prevPrimary) ||
                    (loose == previousLoose && primary == prevPrimary && UnitDistance(bot, add) < UnitDistance(bot, elite)))
                    elite = add;
            }
        if (!elite) return spots;
        float const bearing = CentreBearing(elite->GetPositionX(), elite->GetPositionY());
        if (elite->GetVictim() == bot)
        {
            // Tank outside of the Elite, with the healers and melee on its back.
            float const radius = CentreDistance(elite);
            if (radius > 50.0f || (CentreDistance(bot) > radius + 2.0f &&
                std::fabs(std::remainder(CentreBearing(bot->GetPositionX(), bot->GetPositionY()) - bearing, VP::TWO_PI)) < 0.16f))
                return spots;
            for (float degrees : { 0.0f, 5.0f, -5.0f })
                append(std::clamp(radius + 5.0f, 20.0f, 55.0f), bearing + degrees * VP::DEG, elite, false);
            reason = "elite_face_out";
        }
        else if (!EliteHeld(fight, elite) &&
            (!bot->CanReachWithMeleeAttack(elite) || !bot->IsWithinLOSInMap(elite)))
        {
            // 2026-12-04 (15:53 pull): move to a pickup spot with clear line of sight to the
            // advancing add rather than chasing blindly around columns/stairs.
            std::vector<VashjSpot> blindFallback;
            float const cDist = CentreDistance(elite);
            for (float rBase : { std::clamp(cDist - 5.0f, 17.0f, VP::RIM_RADIUS - 1.0f),
                std::clamp(cDist - 10.0f, 17.0f, VP::RIM_RADIUS - 4.0f) })
            {
                for (float degrees : { 0.0f, 8.0f, -8.0f, 16.0f, -16.0f, 24.0f, -24.0f })
                {
                    VashjSpot spot = Polar(rBase, bearing + degrees * VP::DEG);
                    if (!VashjFloor(bot, spot, VP::FloorZ(rBase), 2.0f)) continue;
                    if (VashjSight(bot, spot, SpotOf(elite))) spots.push_back(spot);
                    else blindFallback.push_back(spot);
                }
            }
            if (spots.empty()) spots = std::move(blindFallback);
            std::stable_sort(spots.begin(), spots.end(), [&](VashjSpot const& lhs, VashjSpot const& rhs)
            {
                return SpotDistance(bot, lhs) < SpotDistance(bot, rhs);
            });
            reason = "elite_intercept";
        }
        return spots;
    }

    // Where this bot stands when it has nothing better to do (false: no fixed spot now).
    bool VashjRoleSpot(PlayerbotAI* ai, VashjEncounter const& fight, VashjSpot& out)
    {
        Player* bot = ai->GetBot();
        VP::Role const role = VashjRole(ai, fight, bot);
        bool const p2 = fight.phase == VP::Phase::Two;
        // Before 2026-12-03 Elite tanks had no idle spot at all (stood where the last add died).
        // if (role == VP::Role::EliteTank || (!p2 && (role == VP::Role::MainTank || role == VP::Role::Melee))) return false;
        if (!p2 && (role == VP::Role::EliteTank || role == VP::Role::MainTank || role == VP::Role::Melee)) return false;
        if (role != VP::Role::Healer)
        {
            // Busy bots follow their target; phase 1 / 3 casters keep the ring while they nuke her.
            Unit* target = GetVashjTarget(ai, fight);
            if (target && (p2 || target != fight.boss)) return false;
        }
        auto* value = ai->GetAiObjectContext()->GetValue<VashjState>("vashj state");
        VashjState state = value->Get();
        uint32 const now = WorldTimer::getMSTime();
        float ax = VP::CENTER_X, ay = VP::CENTER_Y;
        if (!p2)
        {
            if (!state.anchorSet || std::hypot(fight.boss->GetPositionX() - state.anchorX,
                fight.boss->GetPositionY() - state.anchorY) > VP::ANCHOR_SHIFT)
            {
                state.anchorSet = true;
                state.anchorX = fight.boss->GetPositionX();
                state.anchorY = fight.boss->GetPositionY();
            }
            ax = state.anchorX;
            ay = state.anchorY;
        }
        bool const coreHealer = bot == fight.coreHealer && !fight.coreSpots.empty();
        bool const useStations = p2 && !coreHealer && (role == VP::Role::Ranged || role == VP::Role::Healer);
        int index = 0, count = 0;
        float radius = VP::MAIN_TANK_P2, offset = 0.0f;
        switch (role)
        {
            case VP::Role::Melee: radius = VP::RING_MELEE_P2; offset = 0.9f; break;
            // Before 2026-12-04 (10:27 review): p2 ? VP::RIM_RADIUS : VP::RING_RANGED
            case VP::Role::Ranged: radius = p2 ? VP::RING_RANGED_P2 : VP::RING_RANGED; break;
            case VP::Role::Healer: radius = p2 ? VP::RING_HEALER_P2 : VP::RING_HEALER; offset = 0.45f; break;
            case VP::Role::EliteTank: radius = VP::RING_ELITE_P2; offset = 0.25f; break;
            default: break;
        }
        float customBearing = 0.0f;
        if (useStations)
        {
            std::vector<Player*> roster;
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || !member->IsInWorld() || member->GetMap() != bot->GetMap() ||
                    member->IsBeingTeleported() || VashjRole(ai, fight, member) != role) continue;
                roster.push_back(member);
            }
            std::sort(roster.begin(), roster.end(), [](Player* lhs, Player* rhs)
            {
                return lhs->GetObjectGuid() < rhs->GetObjectGuid();
            });
            std::vector<bool> rosterAlive;
            rosterAlive.reserve(roster.size());
            int myRosterIndex = -1;
            for (size_t i = 0; i < roster.size(); ++i)
            {
                rosterAlive.push_back(Living(bot, roster[i]));
                if (roster[i] == bot) myRosterIndex = int(i);
            }
            VP::StationAssignment const st = VP::AssignStation(rosterAlive, myRosterIndex,
                role == VP::Role::Healer ? VP::STATION_MAX_HEALERS : VP::STATION_MAX_RANGED);
            if (!st.floater)
            {
                radius = (role == VP::Role::Healer) ? VP::STATION_HEALER_RADIUS : VP::STATION_RANGED_RADIUS;
                customBearing = VP::StationBearing(st.station, st.seat, role == VP::Role::Healer);
                index = st.station * 16 + st.seat;
                count = VP::STATION_COUNT;
            }
            else
            {
                radius = (role == VP::Role::Healer) ? VP::RING_HEALER_P2 : VP::RING_RANGED_P2;
                customBearing = VP::RingBearing(st.floaterIndex, st.floaterCount, 45.0f * VP::DEG);
                index = 100 + st.floaterIndex;
                count = st.floaterCount;
            }
        }
        else if (role == VP::Role::MainTank) count = 1;
        else
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!Living(bot, member) || member->GetMap() != bot->GetMap() || VashjRole(ai, fight, member) != role) continue;
                ++count;
                if (member->GetObjectGuid() < bot->GetObjectGuid()) ++index;
            }
        uint32 const key = SpotKey(fight.phase, role, index, count, ax, ay, coreHealer,
            coreHealer ? fight.coreSpots[0] : VashjSpot());
        if (state.spotStamp && state.spotKey == int(key) && WorldTimer::getMSTimeDiff(state.spotStamp, now) < 15000 &&
            !(state.spotValid && SpotDistance2d(bot, state.spot) <= VP::SPOT_TOLERANCE && fight.boss && !bot->IsWithinLOSInMap(fight.boss)))
        {
            value->Set(state);
            if (!state.spotValid) return false;
            out = state.spot;
            return true;
        }
        bool found = false;
        VashjSpot spot;
        if (coreHealer)
        {
            float const bearing = CentreBearing(fight.coreSpots[0].x, fight.coreSpots[0].y) + 5.0f * VP::DEG;
            for (int attempt = 0; attempt < 9 && !found; ++attempt)
            {
                spot = Polar(VP::RIM_RADIUS - 1.0f, VP::ShiftedBearing(bearing, attempt));
                found = VashjFloor(bot, spot, VP::RIM_Z, 1.5f) && VashjSight(bot, spot, fight.coreSpots[0]);
            }
        }
        else
        {
            float const bearing = useStations ? customBearing : VP::RingBearing(index, count, offset);
            bool const rim = p2 && role == VP::Role::Ranged;
            VashjSpot const centreView{ VP::CENTER_X, VP::CENTER_Y, VP::CENTER_Z };
            for (int attempt = 0; attempt < 11 && !found; ++attempt)
            {
                float const b = VP::ShiftedBearing(bearing, attempt);
                spot = { ax + radius * std::cos(b), ay + radius * std::sin(b), 0.0f };
                float const r = CentreDistance(spot.x, spot.y);
                if (r > VP::RIM_RADIUS + 0.5f || !VashjFloor(bot, spot, VP::FloorZ(r), 2.0f)) continue;
                // Every spot must have clear sight to the centre (Draegrian 10:27 blind column spot);
                // phase 2 ranged spots also verify sight down their own slope.
                if (!VashjSight(bot, spot, centreView)) continue;
                VashjSpot view = rim ? Polar(VP::SLOPE_VIEW_RADIUS, b) : VashjSpot{ ax, ay, VP::FloorZ(CentreDistance(ax, ay)) };
                if (rim && !VashjFloor(bot, view, view.z, 3.0f)) continue;
                found = VashjSight(bot, spot, view);
            }
        }
        state.spotValid = found;
        state.spotKey = int(key);
        state.spotStamp = now;
        state.spot = spot;
        value->Set(state);
        if (found) out = spot;
        return found;
    }
}

VP::Role Serpentshrine::VashjRole(PlayerbotAI* ai, VashjEncounter const& fight, Player* player)
{
    if (player == fight.mainTank) return VP::Role::MainTank;
    if (std::find(fight.eliteTanks.begin(), fight.eliteTanks.end(), player) != fight.eliteTanks.end()) return VP::Role::EliteTank;
    if (PlayerbotAI::IsHeal(player)) return VP::Role::Healer;
    return ai->IsRanged(player) ? VP::Role::Ranged : VP::Role::Melee;
}

VashjEncounter Serpentshrine::GetVashjEncounter(PlayerbotAI* ai)
{
    VashjEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->GetGroup() || bot->GetMapId() != MAP_SERPENTSHRINE ||
        CentreDistance(bot) > VASHJ_ROOM) return fight;
    uint32 const now = WorldTimer::getMSTime();
    if (vashjMemo.valid && vashjMemo.bot == bot->GetObjectGuid() && vashjMemo.stamp == now &&
        vashjMemo.instance == bot->GetInstanceId()) return vashjMemo.fight;
    auto remember = [&](VashjEncounter const& result)
    {
        vashjMemo.bot = bot->GetObjectGuid();
        vashjMemo.stamp = now;
        vashjMemo.instance = bot->GetInstanceId();
        vashjMemo.valid = true;
        vashjMemo.fight = result;
        return result;
    };
    auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData());
    if (!instance || instance->GetData(TYPE_LADYVASHJ_EVENT) != IN_PROGRESS)
    {
        if (instance)
        {
            std::lock_guard<std::mutex> lock(vashjAddPlanLock);
            vashjMainTanks.erase(bot->GetInstanceId());
        }
        return remember(fight);
    }
    Creature* boss = instance->GetSingleCreatureFromStorage(NPC_LADYVASHJ, true);
    if (!boss || !boss->IsInWorld() || !boss->IsAlive() || boss->GetMap() != bot->GetMap() ||
        boss->GetCombatManager().IsEvadingHome()) return remember(fight);
    fight.active = true;
    fight.boss = boss;

    auto* value = ai->GetAiObjectContext()->GetValue<VashjState>("vashj state");
    VashjState state = value->Get();
    bool dirty = false;
    bool const barrier = boss->HasAura(VP::SPELL_MAGIC_BARRIER);
    if (barrier && !state.sawBarrier) { state.sawBarrier = true; dirty = true; }
    fight.phase = VP::PhaseOf(boss->GetHealthPercent(), barrier, state.sawBarrier);

    if (!state.addScan || WorldTimer::getMSTimeDiff(state.addScan, now) >= VASHJ_ADD_SCAN_MS)
    {
        std::list<Unit*> units;
        struct AddCheck
        {
            Creature* boss;
            WorldObject const& GetFocusObject() const { return *boss; }
            bool operator()(Unit* unit) const
            {
                return unit && VashjAdd(unit->GetEntry()) && (unit->IsAlive() || unit->GetEntry() == VP::NPC_TAINTED) &&
                    CentreDistance(unit) <= VP::ROOM_RADIUS + 10.0f;
            }
        } check{ boss };
        MaNGOS::UnitListSearcher<AddCheck> searcher(units, check);
        Cell::VisitAllObjects(boss, searcher, VP::ROOM_RADIUS + 25.0f, true);
        state.adds.clear();
        for (Unit* unit : units) state.adds.push_back(unit->GetObjectGuid());
        state.addScan = now;
        dirty = true;
    }
    for (ObjectGuid const& guid : state.adds)
    {
        Creature* add = bot->GetMap()->GetCreature(guid);
        if (!add || !add->IsInWorld()) continue;
        if (add->GetEntry() == VP::NPC_TAINTED)
        {
            if (add->IsAlive())
            {
                if (!fight.tainted || add->GetObjectGuid() < fight.tainted->GetObjectGuid()) fight.tainted = add;
            }
            else if (CoreLootItem(add)) fight.coreCorpses.push_back(add);
            continue;
        }
        if (!add->IsAlive()) continue;
        switch (add->GetEntry())
        {
            case VP::NPC_ENCHANTED: fight.enchanted.push_back(add); break;
            case VP::NPC_ELITE: fight.elites.push_back(add); break;
            case VP::NPC_STRIDER: fight.striders.push_back(add); break;
            case VP::NPC_SPOREBAT: fight.sporebats.push_back(add); break;
            case VP::NPC_SPORE_TRIGGER: fight.spores.push_back(add); break;
            default: break;
        }
    }
    VashjTraceAdds(ai, boss, state.adds);
    std::sort(fight.elites.begin(), fight.elites.end(), [](Unit* a, Unit* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
    std::sort(fight.coreCorpses.begin(), fight.coreCorpses.end(), [](Creature* a, Creature* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });

    // Main tank: the raid's Main Tank flag, else the tank with the most health. The
    // rest take the Elites (.offtank / .offtank2 first).
    std::vector<Player*> tanks = GroupTanks(bot);
    tanks.erase(std::remove_if(tanks.begin(), tanks.end(), [&](Player* tank)
        { return tank->GetMap() != bot->GetMap() || CentreDistance(tank) > VASHJ_ROOM; }), tanks.end());
    ObjectGuid const flagged = bot->GetGroup()->GetMainTankGuid();
    auto offRank = [](Player* tank)
    {
        PlayerbotAI* tankAi = tank->GetPlayerbotAI();
        if (!tankAi || !IsOfftank(tankAi)) return 2;
        return IsOfftank2(tankAi) ? 1 : 0;
    };
    // 2026-12-03 (21:31 pull): with no Main Tank flag the tank with the most health led. Ikpi
    // (feral, still in caster form) ranked below Bemvaen at the pull; Dire Bear Form then raised
    // his health and 6 s in he became main tank and taunted her off Bemvaen. The first group
    // tank she attacks now keeps the role for the whole encounter (the flag still wins).
    ObjectGuid sticky;
    {
        std::lock_guard<std::mutex> lock(vashjAddPlanLock);
        ObjectGuid& memo = vashjMainTanks[bot->GetInstanceId()];
        Unit* const victim = boss->GetVictim();
        if (memo.IsEmpty() && fight.phase == VP::Phase::One && victim && victim->IsPlayer() &&
            std::find(tanks.begin(), tanks.end(), victim) != tanks.end())
            memo = victim->GetObjectGuid();
        sticky = memo;
    }
    std::sort(tanks.begin(), tanks.end(), [&](Player* a, Player* b)
    {
        bool const fa = a->GetObjectGuid() == flagged, fb = b->GetObjectGuid() == flagged;
        if (fa != fb) return fa;
        bool const sa = a->GetObjectGuid() == sticky && a->IsAlive(), sb = b->GetObjectGuid() == sticky && b->IsAlive();
        if (sa != sb) return sa;
        if (a->GetMaxHealth() != b->GetMaxHealth()) return a->GetMaxHealth() > b->GetMaxHealth();
        return a->GetObjectGuid() < b->GetObjectGuid();
    });
    if (!tanks.empty())
    {
        fight.mainTank = tanks.front();
        fight.eliteTanks.assign(tanks.begin() + 1, tanks.end());
        std::stable_sort(fight.eliteTanks.begin(), fight.eliteTanks.end(), [&](Player* a, Player* b) { return offRank(a) < offRank(b); });
    }

    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (Living(bot, member) && member->GetMap() == bot->GetMap() && HasCore(member) &&
            (!fight.coreHolder || member->GetObjectGuid() < fight.coreHolder->GetObjectGuid())) fight.coreHolder = member;
    }
    for (uint32 i = 0; i < VP::GENERATOR_COUNT; ++i)
        if (GameObject* go = instance->GetSingleGameObjectFromStorage(VP::GO_GENERATOR_FIRST + i, true))
            if (go->IsInWorld() && go->GetMap() == bot->GetMap() && !go->HasFlag(GAMEOBJECT_FLAGS, GO_FLAG_NO_INTERACT))
                fight.generators.push_back(go);

    RefreshCorePlan(ai, fight);
    RefreshVashjAddPlan(ai, fight);
    // Before 2026-12-03 the shooters were picked before the relay crew and the Strider kiters,
    // so the nearest ranged were usually crew walking to their relay spots: the 21:31 pull's
    // first Tainted Elemental (7k health) took 12 s to die and the second despawned alive.
    if (fight.tainted)
    {
        auto busy = [&](Player* member)
        {
            if (std::find(fight.coreCrew.begin(), fight.coreCrew.end(), member) != fight.coreCrew.end()) return true;
            for (auto const& duty : fight.striderDuties) if (duty.primary == member) return true;
            return false;
        };
        std::vector<std::pair<float, Player*>> ranged;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            // Before 2026-12-04 (08:44 pull) any distance: the shooter slots went to bots over 58 yd away,
            // which GetVashjTarget never lets attack it (ATTACK_SIGHT), and it despawned untouched.
            // if (Living(bot, member) && member->GetMap() == bot->GetMap() && VashjRole(ai, fight, member) == VP::Role::Ranged &&
            //     !busy(member))
            // 2026-12-04 (09:03 pull): frost mages are skipped (Frost immune).
            // Before 2026-12-04 (16:32 pull): <= VP::ATTACK_SIGHT (58 yd) left 2 of 4 shooter slots empty on Tainted 1.
            if (Living(bot, member) && member->GetMap() == bot->GetMap() && VashjRole(ai, fight, member) == VP::Role::Ranged &&
                !busy(member) && !VashjTaintedImmune(member) && std::hypot(member->GetPositionX() - fight.tainted->GetPositionX(),
                    member->GetPositionY() - fight.tainted->GetPositionY()) <= VP::TAINTED_SHOOTER_RANGE)
                // Before 2026-12-04 (burst split): ranged.push_back({ UnitDistance(member, fight.tainted), member });
                ranged.push_back({ UnitDistance(member, fight.tainted) + VP::BurstPenalty(VashjBurst(member)), member });
        }
        std::sort(ranged.begin(), ranged.end(), [](auto const& a, auto const& b)
        {
            if (a.first != b.first) return a.first < b.first;
            return a.second->GetObjectGuid() < b.second->GetObjectGuid();
        });
        for (size_t i = 0; i < ranged.size() && i < size_t(VP::TAINTED_SHOOTERS); ++i)
            fight.taintedShooters.push_back(ranged[i].second);
        // 2026-12-04 (08:44 pull): the two ranged beside it (Biana 22 yd, Dralohn 37 yd) became core
        // crew in the same second and left it; nobody else was within 58 yd. The looter (its spot is
        // the corpse) and crew already at their relay spot keep shooting it from where they are.
        for (size_t i = 0; i < fight.coreCrew.size(); ++i)
        {
            Player* member = fight.coreCrew[i];
            if (!member || !Living(bot, member) || HasCore(member) || VashjTaintedImmune(member) ||
                UnitDistance(member, fight.tainted) > VP::RANGED_REACH) continue;
            bool const atSpot = i < fight.coreSpots.size() && SpotDistance2d(member, fight.coreSpots[i]) <= 3.0f;
            bool const inRangeAndSight = member->IsWithinLOSInMap(fight.tainted);
            if (VP::CrewShootsTainted(i == 0, atSpot, inRangeAndSight)) fight.taintedShooters.push_back(member);
        }
    }

    // 2026-12-04 (12:27 pull): every ranged bot within 36 yd dropped the Strider for any elemental
    // inside 28 yd of her and went back once it died, a raid-wide flip every 2-5 s; elementals then
    // reached her during each Strider burn and Forked Lightning wiped the raid. Each elemental within
    // ENCHANTED_WARN now gets its own nearest ranged (sticky to bots already on it); the others stay
    // on the Strider. Every bot builds the same list from the same group and world state.
    if (fight.phase == VP::Phase::Two && !fight.enchanted.empty())
    {
        std::vector<Unit*> urgent;
        for (Unit* elemental : fight.enchanted)
            if (elemental->IsAlive() && CentreDistance(elemental) <= VP::ENCHANTED_WARN) urgent.push_back(elemental);
        std::sort(urgent.begin(), urgent.end(), [](Unit* a, Unit* b)
        {
            float const ca = CentreDistance(a), cb = CentreDistance(b);
            if (ca != cb) return ca < cb;
            return a->GetObjectGuid() < b->GetObjectGuid();
        });
        if (!urgent.empty())
        {
            std::vector<Player*> pool;
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!Living(bot, member) || member->GetMap() != bot->GetMap() || VashjRole(ai, fight, member) != VP::Role::Ranged) continue;
                if (std::find(fight.coreCrew.begin(), fight.coreCrew.end(), member) != fight.coreCrew.end()) continue;
                if (fight.tainted && std::find(fight.taintedShooters.begin(), fight.taintedShooters.end(), member) != fight.taintedShooters.end()) continue;
                bool kiter = false;
                for (auto const& duty : fight.striderDuties) if (duty.primary == member) kiter = true;
                if (!kiter) pool.push_back(member);
            }
            std::sort(pool.begin(), pool.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
            std::vector<std::vector<float>> dist(urgent.size(), std::vector<float>(pool.size(), -1.0f));
            std::vector<std::vector<bool>> onIt(urgent.size(), std::vector<bool>(pool.size(), false));
            for (size_t e = 0; e < urgent.size(); ++e)
                for (size_t b = 0; b < pool.size(); ++b)
                {
                    dist[e][b] = std::hypot(pool[b]->GetPositionX() - urgent[e]->GetPositionX(),
                        pool[b]->GetPositionY() - urgent[e]->GetPositionY());
                    onIt[e][b] = pool[b]->GetSelectionGuid() == urgent[e]->GetObjectGuid();
                }
            std::vector<float> penalty(pool.size());
            for (size_t b = 0; b < pool.size(); ++b) penalty[b] = VP::BurstPenalty(VashjBurst(pool[b]));
            std::vector<int> const assigned = VP::AssignInterceptors(dist, onIt, pool.size(), VP::ENCHANTED_INTERCEPTORS, &penalty);
            for (size_t b = 0; b < pool.size(); ++b)
                if (assigned[b] >= 0) fight.enchantedInterceptors.push_back({ urgent[assigned[b]], pool[b] });
        }
    }

    if (dirty) value->Set(state);
    return remember(fight);
}

Unit* Serpentshrine::GetVashjTarget(PlayerbotAI* ai, VashjEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active) return nullptr;
    uint32 const now = WorldTimer::getMSTime();
    if (vashjTargetMemo.valid && vashjTargetMemo.bot == bot->GetObjectGuid() && vashjTargetMemo.stamp == now)
        return vashjTargetMemo.target;
    auto remember = [&](Unit* target)
    {
        vashjTargetMemo.bot = bot->GetObjectGuid();
        vashjTargetMemo.stamp = now;
        vashjTargetMemo.valid = true;
        vashjTargetMemo.target = target;
        return target;
    };
    VP::Role const role = VashjRole(ai, fight, bot);
    if (role == VP::Role::Healer) return remember(nullptr);
    bool const bossPhase = fight.phase != VP::Phase::Two;
    if (role == VP::Role::MainTank && bossPhase) return remember(fight.boss);
    // An assigned kiter opens on its own Strider instead of inheriting the generic
    // elemental priority. Core crew and damage on the other adds remain independent.
    for (auto const& duty : fight.striderDuties)
        if ((duty.primary == bot || (duty.backup == bot && duty.add->GetVictim() == bot)) &&
            bot->CanAttack(duty.add) && VashjStriderAllowed(bot, fight, duty.add)) return remember(duty.add);
    bool const hunter = bot->getClass() == CLASS_HUNTER;
    bool const sporebatDuty = hunter || bot->getClass() == CLASS_WARLOCK;
    bool const ranged = role == VP::Role::Ranged;
    Unit* best = nullptr;
    int bestPriority = 0;
    float bestScore = 0.0f;
    auto consider = [&](Unit* add, VP::Add kind, bool tankHolds, bool mine, bool needSight)
    {
        if (!add || !bot->CanAttack(add)) return;
        float const distance = UnitDistance(bot, add), centre = CentreDistance(add);
        // AttackAction refuses a target past SightDistance, so a damage dealer would fail
        // "vashj coordinate" on it every 2 s and stand still (Draegrian, 21:31 pull, 75 s).
        if (role != VP::Role::MainTank && role != VP::Role::EliteTank &&
            std::hypot(bot->GetPositionX() - add->GetPositionX(), bot->GetPositionY() - add->GetPositionY()) > VP::ATTACK_SIGHT) return;
        int const priority = VP::AddPriority(role, hunter, sporebatDuty, { kind, distance, centre, tankHolds, mine });
        if (priority <= 0 || priority < bestPriority) return;
        // Enchanted Elementals nearer to her are more urgent; melee and close casters focus the nearest to centre.
        // Striders: all ranged focus-fire the lowest-HP Strider together.
        // Before 2026-12-04 (10:27 review):
        // float const score = kind != VP::Add::Enchanted ? distance :
        //     role == VP::Role::MainTank ? centre : hunter ? centre + 0.25f * distance : distance + 0.5f * centre;
        float const score = kind == VP::Add::Strider ? add->GetHealthPercent() * 2.0f + distance * 0.1f :
            kind != VP::Add::Enchanted ? distance :
            role == VP::Role::MainTank ? centre :
            (role == VP::Role::Melee || hunter || centre <= VP::ENCHANTED_CLOSE) ? centre + 0.25f * distance : distance + 0.5f * centre;
        if (priority == bestPriority && best && score >= bestScore) return;
        if (needSight && !bot->IsWithinLOSInMap(add)) return;
        best = add;
        bestPriority = priority;
        bestScore = score;
    };
    // Before 2026-12-04: if (fight.tainted) -- frost mages now skip it (Frost immune).
    if (fight.tainted && !VashjTaintedImmune(bot))
        consider(fight.tainted, VP::Add::Tainted, false,
            std::find(fight.taintedShooters.begin(), fight.taintedShooters.end(), bot) != fight.taintedShooters.end(), false);
    // Before 2026-12-04 (12:27 review): no elemental was "mine".
    // for (Unit* elemental : fight.enchanted) consider(elemental, VP::Add::Enchanted, false, false, ranged);
    for (Unit* elemental : fight.enchanted)
    {
        bool const mine = std::any_of(fight.enchantedInterceptors.begin(), fight.enchantedInterceptors.end(),
            [&](auto const& pair) { return pair.first == elemental && pair.second == bot; });
        consider(elemental, VP::Add::Enchanted, false, mine, ranged);
    }
    for (size_t i = 0; i < fight.elites.size(); ++i)
    {
        bool const mine = EliteOwner(fight, i) == bot || EliteBackupOnDuty(fight, i, bot);
        consider(fight.elites[i], VP::Add::Elite, EliteHeld(fight, fight.elites[i]), mine, false);
        if (hunter && bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) && !EliteHeld(fight, fight.elites[i]) &&
            EliteOwner(fight, i) && Living(bot, EliteOwner(fight, i)) && bot->CanAttack(fight.elites[i]) &&
            bot->IsWithinDistInMap(fight.elites[i], VP::ATTACK_SIGHT) && bot->IsWithinLOSInMap(fight.elites[i]))
        {
            float const d = UnitDistance(bot, fight.elites[i]);
            if (96 > bestPriority || (96 == bestPriority && best && d < bestScore))
            {
                best = fight.elites[i];
                bestPriority = 96;
                bestScore = d;
            }
        }
    }
    for (Unit* strider : fight.striders)
        if (VashjStriderAllowed(bot, fight, strider))
            consider(strider, VP::Add::Strider, false, VashjStriderBurning(bot, fight, strider), true);
    if (fight.phase == VP::Phase::Three)
        for (Unit* bat : fight.sporebats) consider(bat, VP::Add::Sporebat, false, false, true);
    if (best) return remember(best);
    return remember(bossPhase && VashjBossReady(bot, fight) ? fight.boss : nullptr);
}

bool Serpentshrine::VashjThreatExempt(PlayerbotAI* ai, Unit* target)
{
    // Entries are unique to her room, so no encounter lookup on this hot path.
    Player* bot = ai ? ai->GetBot() : nullptr;
    return bot && target && bot->GetMapId() == MAP_SERPENTSHRINE && target->GetTypeId() == TYPEID_UNIT &&
        VP::ThreatExempt(target->GetEntry());
}

bool Serpentshrine::VashjHunted(Player* bot, VashjEncounter const& fight)
{
    auto hunts = [bot](Unit* unit) { return unit && unit->IsAlive() && unit->GetVictim() == bot; };
    if (hunts(fight.boss) || hunts(fight.tainted)) return true;
    for (Unit* elite : fight.elites) if (hunts(elite)) return true;
    for (Unit* strider : fight.striders) if (hunts(strider)) return true;
    return false;
}

bool Serpentshrine::VashjGroundingDue(PlayerbotAI* ai, VashjEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active || fight.phase == VP::Phase::Two || bot->getClass() != CLASS_SHAMAN || !fight.boss) return false;
    Unit* victim = fight.boss->GetVictim();
    Player* tank = victim && victim->IsPlayer() ? static_cast<Player*>(victim) : fight.mainTank;
    Group* group = bot->GetGroup();
    if (!tank || tank == bot || !tank->IsAlive() || !group || tank->GetMap() != bot->GetMap()) return false;
    auto eligible = [&](Player* shaman)
    {
        return shaman && shaman->IsAlive() && shaman->getClass() == CLASS_SHAMAN && shaman != tank &&
            shaman->GetMap() == bot->GetMap() && group->SameSubGroup(shaman, tank) &&
            shaman->HasSpell(VP::SPELL_GROUNDING_TOTEM) && shaman->IsSpellReady(VP::SPELL_GROUNDING_TOTEM) &&
            !shaman->IsCrowdControlled() && !shaman->IsNonMeleeSpellCasted(false, false, true) &&
            UnitDistance(shaman, tank) <= VP::GROUNDING_DROP_RANGE;
    };
    if (!VP::GroundingDue(true, group->SameSubGroup(bot, tank), tank->HasAuraType(SPELL_AURA_SPELL_MAGNET),
            eligible(bot), UnitDistance(bot, tank))) return false;
    // Rotation: the eligible shaman of her victim's party with the lowest GUID drops it; the
    // next one takes over when its cooldown (15 s) or range keeps it out.
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* other = ref->getSource();
        if (other != bot && other->GetPlayerbotAI() && other->GetObjectGuid() < bot->GetObjectGuid() && eligible(other))
            return false;
    }
    return true;
}

float Serpentshrine::VashjHazardClearance(PlayerbotAI* ai, VashjEncounter const& fight, float x, float y, float z)
{
    float clearance = 1000.0f;
    if (!fight.active) return clearance;
    for (VashjDanger const& danger : VashjDangers(ai, fight))
        clearance = std::min(clearance, SpotDistance({ danger.x, danger.y, danger.z }, { x, y, z }) - danger.radius);
    return clearance;
}

bool Serpentshrine::VashjAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    return !VashjUnit(target) || VashjAttackAllowed(ai, GetVashjEncounter(ai), target);
}

Unit* Serpentshrine::GetVashjTaunt(PlayerbotAI* ai, VashjEncounter const& fight, std::string& spell)
{
    Player* bot = ai->GetBot();
    Taunt const taunt = TauntOf(bot);
    if (!fight.active || !taunt.name || !bot->IsSpellReady(taunt.id) || bot->IsCrowdControlled()) return nullptr;
    auto tryTaunt = [&](Unit* enemy) -> Unit*
    {
        if (!VashjTankMayTaunt(ai, fight, enemy) || !enemy->GetVictim()) return nullptr;
        Unit* target = taunt.onVictim ? enemy->GetVictim() : enemy;
        if (!VashjAllowsSpell(ai, sSpellTemplate.LookupEntry<SpellEntry>(taunt.id), target) ||
            !ai->CanCastSpell(taunt.name, target, 0)) return nullptr;
        spell = taunt.name;
        return target;
    };
    if (Unit* target = tryTaunt(fight.boss)) return target;
    for (Unit* elite : fight.elites)
        if (Unit* target = tryTaunt(elite)) return target;
    return nullptr;
}

Unit* Serpentshrine::GetVashjEliteTag(PlayerbotAI* ai, VashjEncounter const& fight, char const** chosenSpell)
{
    if (!fight.active || fight.phase != VP::Phase::Two || VashjUrgent(ai, fight)) return nullptr;
    Player* bot = ai->GetBot();
    if (bot->IsCrowdControlled() || bot->IsNonMeleeSpellCasted(false, false, true)) return nullptr;
    char const* spell = nullptr;
    if (bot->GetShapeshiftForm() == FORM_BEAR || bot->GetShapeshiftForm() == FORM_DIREBEAR)
        spell = "faerie fire (feral)";
    else if (bot->getClass() == CLASS_PALADIN && bot->HasSpell(31935) && !sServerFacade.isMoving(bot))
        spell = "avenger's shield";
    if (!spell) return nullptr;
    for (Unit* elite : fight.elites)
    {
        if ((EliteOwner(fight, elite) != bot && !EliteBackupOnDuty(fight, elite, bot)) ||
            EliteHeld(fight, elite) || bot->CanReachWithMeleeAttack(elite) || !bot->IsWithinLOSInMap(elite)) continue;
        if (bot->getClass() == CLASS_PALADIN)
        {
            // Shield bounces; do not use the ranged fallback when its bounce chain
            // could pull a Strider or touch a Tainted Elemental on another assignment.
            if (UnitDistance(bot, elite) < 15.0f ||
                (fight.tainted && UnitDistance(elite, fight.tainted) < 24.0f) ||
                std::any_of(fight.striders.begin(), fight.striders.end(),
                    [&](Unit* strider) { return UnitDistance(elite, strider) < 24.0f; })) continue;
        }
        if (elite->getThreatManager().getThreat(bot) > 0.0f || !ai->CanCastSpell(spell, elite, 0)) continue;
        if (chosenSpell) *chosenSpell = spell;
        return elite;
    }
    return nullptr;
}

bool Serpentshrine::VashjAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!spell) return true;
    auto const fight = GetVashjEncounter(ai);
    if (!fight.active) return true;
    Player* bot = ai->GetBot();
    if (IsTauntSpell(spell))
    {
        if (spell->Id != 31789) return VashjTankMayTaunt(ai, fight, target);
        // Righteous Defense pulls up to three attackers off a friend: never a Strider.
        if (!target || !target->IsPlayer()) return false;
        bool found = false;
        for (Unit* attacker : target->getAttackers())
        {
            if (!VashjUnit(attacker)) continue;
            if (!VashjTankMayTaunt(ai, fight, attacker)) return false;
            found = true;
        }
        return found;
    }
    auto const state = ai->GetAiObjectContext()->GetValue<VashjState>("vashj state")->Get();
    uint32 const now = WorldTimer::getMSTime();
    bool const moving = state.lastMove && sServerFacade.isMoving(bot) && WorldTimer::getMSTimeDiff(state.lastMove, now) < 9000;
    bool const noRoute = state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, now) < 1200;
    if ((moving || (VashjUrgent(ai, fight) && !noRoute)) && (GetSpellCastTime(spell, bot) > 0 || IsChanneledSpell(spell)))
        return false;
    if (IsPositiveSpell(spell, bot, target)) return true;
    // 2026-12-04 (15:53 pull, Biana Frost Nova on Vashj): block pure/primary CC spells that Lady Vashj is immune to.
    if (target == fight.boss)
    {
        Creature const* bossCreature = target->GetTypeId() == TYPEID_UNIT ? static_cast<Creature const*>(target) : nullptr;
        uint32 const firstId = sSpellMgr.GetFirstSpellInChain(spell->Id);
        uint32 const mech = spell->Mechanic;
        bool const immuneMech = bossCreature && mech != MECHANIC_NONE &&
            (bossCreature->GetCreatureInfo()->MechanicImmuneMask & (1u << (mech - 1))) != 0;
        bool hasDirectNuke = false;
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_WEAPON_DAMAGE || spell->Effect[i] == SPELL_EFFECT_WEAPON_DAMAGE_NOSCHOOL ||
                spell->Effect[i] == SPELL_EFFECT_NORMALIZED_WEAPON_DMG ||
                (spell->Effect[i] == SPELL_EFFECT_SCHOOL_DAMAGE && spell->EffectBasePoints[i] > 100))
                hasDirectNuke = true;
        if (firstId == 122u || (immuneMech && !hasDirectNuke && !IsChanneledSpell(spell)))
        {
            GroupBotTrace::LogReason(ai, "vashj", "boss_control_skip", target, "spell=" + std::to_string(spell->Id));
            return false;
        }
    }
    // 2026-12-04 (12:27 pull): no debuff / DoT without direct damage on the short-lived elementals.
    if (target && target->GetTypeId() == TYPEID_UNIT && VP::ShortLivedAdd(target->GetEntry()))
    {
        bool auraOnly = true, controls = false;
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (spell->Effect[i] == SPELL_EFFECT_NONE) continue;
            if (spell->Effect[i] != SPELL_EFFECT_APPLY_AURA) { auraOnly = false; continue; }
            switch (spell->EffectApplyAuraName[i])
            {
                case SPELL_AURA_MOD_DECREASE_SPEED: case SPELL_AURA_MOD_ROOT: case SPELL_AURA_MOD_STUN:
                case SPELL_AURA_MOD_FEAR: case SPELL_AURA_MOD_CONFUSE: case SPELL_AURA_MOD_SILENCE:
                    controls = true; break;
                default: break;
            }
        }
        if (VP::WastedOnShortLived(true, auraOnly, IsChanneledSpell(spell), controls))
        {
            GroupBotTrace::LogReason(ai, "vashj_dot", "short_lived_debuff_skip", target, "spell=" + std::to_string(spell->Id));
            return false;
        }
    }
    return VashjAttackAllowed(ai, fight, target);
}

bool Serpentshrine::VashjUrgent(PlayerbotAI* ai, VashjEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active) return false;
    uint32 const now = WorldTimer::getMSTime();
    if (vashjUrgentMemo.valid && vashjUrgentMemo.bot == bot->GetObjectGuid() && vashjUrgentMemo.stamp == now)
        return vashjUrgentMemo.urgent;
    bool urgent = false;
    // A rooted bot (Entangle, a carried core) and a bot opening a generator stay put.
    if (ai->CanMove() && !bot->IsImmobilizedState() && !HasCore(bot) && !VashjCoreBusy(ai))
        for (VashjDanger const& danger : VashjDangers(ai, fight))
            if (SpotDistance(bot, { danger.x, danger.y, danger.z }) < danger.radius) { urgent = true; break; }
    vashjUrgentMemo.bot = bot->GetObjectGuid();
    vashjUrgentMemo.stamp = now;
    vashjUrgentMemo.valid = true;
    vashjUrgentMemo.urgent = urgent;
    return urgent;
}

bool Serpentshrine::VashjMoving(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE || !sServerFacade.isMoving(bot)) return false;
    auto const state = ai->GetAiObjectContext()->GetValue<VashjState>("vashj state")->Get();
    return state.lastMove && WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 9000;
}

bool Serpentshrine::VashjCrewShootsLiveTainted(PlayerbotAI* ai, VashjEncounter const& fight)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    return bot && fight.active && fight.tainted && !fight.coreCorpse && !fight.coreHolder && !HasCore(bot) &&
        !VashjTaintedImmune(bot) && VashjRole(ai, fight, bot) == VP::Role::Ranged &&
        UnitDistance(bot, fight.tainted) <= VP::RANGED_REACH && bot->IsWithinLOSInMap(fight.tainted);
}

bool Serpentshrine::VashjNeedsPosition(PlayerbotAI* ai, VashjEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active || !ai->CanMove() || bot->GetTransport() || HasCore(bot) || VashjCoreBusy(ai)) return false;
    if (VashjUrgent(ai, fight)) return true;
    // 2026-12-04 (08:26 pull): a charged bot clear of the others holds until Static Charge ends;
    // its spread / phase 2 spot walked Oberek back into the ranged group three times.
    if (VP::ChargedHold(bot->HasAura(VP::SPELL_STATIC_CHARGE), fight.boss->GetVictim() == bot)) return false;
    // The relay action owns its crew's movement.
    if (std::find(fight.coreCrew.begin(), fight.coreCrew.end(), bot) != fight.coreCrew.end()) return false;
    char const* reason = nullptr;
    auto const tactical = VashjAddSpots(ai, fight, reason);
    if (!tactical.empty()) return SpotDistance2d(bot, tactical.front()) > 2.0f;
    VashjSpot spot;
    if (!VashjRoleSpot(ai, fight, spot)) return false;
    // Before 2026-12-04 (16:32 pull): SPOT_TOLERANCE 5.0f yanked P2 healers back every 2.3 s when stepping toward 46 yd ranged.
    // return SpotDistance2d(bot, spot) > (bot == fight.mainTank ? 3.0f : VP::SPOT_TOLERANCE);
    if (fight.phase == VP::Phase::Two && VashjRole(ai, fight, bot) == VP::Role::Healer && bot != fight.coreHealer)
        return VP::HealerP2NeedsSpot(SpotDistance2d(bot, spot), CentreDistance(bot));
    return SpotDistance2d(bot, spot) > (bot == fight.mainTank ? 3.0f : VP::SPOT_TOLERANCE);
}

bool Serpentshrine::FindVashjPath(PlayerbotAI* ai, VashjEncounter const& fight, std::vector<G3D::Vector3>& route, char const*& reason)
{
    Player* bot = ai->GetBot();
    float sx, sy, sz;
    bot->GetPosition(sx, sy, sz);
    struct Danger { float x, y, z, radius, start; };
    std::vector<Danger> hazards;
    bool urgent = false;
    for (VashjDanger const& danger : VashjDangers(ai, fight))
    {
        float const start = SpotDistance(bot, { danger.x, danger.y, danger.z });
        if (start > danger.radius + 30.0f) continue;
        hazards.push_back({ danger.x, danger.y, danger.z, danger.radius, start });
        urgent = urgent || start < danger.radius;
    }
    auto distanceTo = [](Danger const& hazard, float x, float y, float z)
    {
        float const dx = hazard.x - x, dy = hazard.y - y, dz = hazard.z - z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    // A route may never go deeper into a hazard than the bot already is.
    auto pathTo = [&](float x, float y, float z)
    {
        PathFinder path(bot);
        if (!path.calculate(x, y, z) || path.getPath().size() < 2 || !(path.getPathType() & PATHFIND_NORMAL) ||
            (path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH))) return false;
        G3D::Vector3 prev(sx, sy, sz);
        for (auto const& point : path.getPath())
        {
            unsigned const samples = std::max(1u, unsigned(std::ceil((point - prev).length() / 2.0f)));
            for (unsigned i = 1; i <= samples; ++i)
            {
                G3D::Vector3 const sample = prev + (point - prev) * (float(i) / samples);
                for (Danger const& hazard : hazards)
                    if (distanceTo(hazard, sample.x, sample.y, sample.z) + 0.35f < std::min(hazard.start, hazard.radius)) return false;
            }
            prev = point;
        }
        route.assign(path.getPath().begin(), path.getPath().end());
        return true;
    };
    if (urgent)
    {
        reason = "hazard_escape";
        struct Spot { float x, y, z, score; };
        // Before (2026-11-14): only spots that went no deeper into any hazard, radii 6..24, else
        // escape_no_route. In the first pull (2026-12-03) a charged off-tank in the melee pile
        // (Jedut) and a charged healer on the ring (Hemo) found none 15 times and stood still:
        // their Static Charge hit Bemvaen/Cish 14x and Alesthis 10x.
        // std::vector<Spot> spots;
        // for (float radius : { 6.0f, 11.0f, 17.0f, 24.0f })
        //     ... if (worse || gain < 2.0f) continue; spots.push_back(...)
        // for (Spot const& spot : spots) if (pathTo(spot.x, spot.y, spot.z)) return true;
        // return false;
        // 2026-12-04 (07:55 pull): a bot the Strider chases fled in 4-5 yd hops (the nearest
        // spot that cleared it scored best) and was caught at 4 yd/s. It now runs one long
        // leg to the spot farthest from the Strider, first without leading it inward past the
        // core relay limit, then anywhere (VashjPolicy::StriderFleeLeg / StriderFleeScore).
        Unit* chaser = nullptr;
        for (Unit* strider : fight.striders)
            if (strider->GetVictim() == bot && UnitDistance(bot, strider) < VP::STRIDER_CLEAR &&
                (!chaser || UnitDistance(bot, strider) < UnitDistance(bot, chaser))) chaser = strider;
        if (chaser)
        {
            float const botRadius = CentreDistance(bot);
            std::vector<Spot> legs, inward;
            for (float radius : { 32.0f, 24.0f, 17.0f })
            {
                if (!VP::StriderFleeLeg(radius)) continue;
                for (unsigned i = 0; i < 16; ++i)
                {
                    float const a = i * M_PI_F / 8.0f;
                    VashjSpot spot{ sx + radius * std::cos(a), sy + radius * std::sin(a), sz };
                    float const r = CentreDistance(spot.x, spot.y);
                    if (r > VP::OUTER_RADIUS + 1.0f || !VashjFloor(bot, spot, VP::FloorZ(r), 3.0f)) continue;
                    float const away = SpotDistance(chaser, spot);
                    if (away <= UnitDistance(bot, chaser) + 0.5f * radius) continue;   // not past it or sideways
                    Spot const leg{ spot.x, spot.y, spot.z, VP::StriderFleeScore(away, radius) - (!VP::OnSlope(sz) && r > VP::RIM_RADIUS ? 40.0f : 0.0f) };
                    (r < VP::KITE_INNER_LIMIT && r < botRadius - 1.0f ? inward : legs).push_back(leg);
                }
            }
            auto byScore = [](Spot const& a, Spot const& b) { return a.score > b.score; };
            std::stable_sort(legs.begin(), legs.end(), byScore);
            std::stable_sort(inward.begin(), inward.end(), byScore);
            reason = "strider_flee";
            for (auto const* list : { &legs, &inward })
                for (Spot const& spot : *list)
                    if (pathTo(spot.x, spot.y, spot.z)) return true;
            reason = "hazard_escape";
        }
        std::vector<Spot> spots, fallback;
        float startDepth = 0.0f;
        for (Danger const& hazard : hazards) startDepth += VP::HazardDepth(hazard.start, hazard.radius);
        for (float radius : { 6.0f, 11.0f, 17.0f, 24.0f, 32.0f })
            for (unsigned i = 0; i < 12; ++i)
            {
                float const a = i * M_PI_F / 6.0f;
                VashjSpot spot{ sx + radius * std::cos(a), sy + radius * std::sin(a), sz };
                float const r = CentreDistance(spot.x, spot.y);
                if (r > VP::OUTER_RADIUS + 1.0f || !VashjFloor(bot, spot, VP::FloorZ(r), 3.0f)) continue;
                float gain = 0.0f, depth = 0.0f;
                bool worse = false;
                for (Danger const& hazard : hazards)
                {
                    float const distance = distanceTo(hazard, spot.x, spot.y, spot.z);
                    depth += VP::HazardDepth(distance, hazard.radius);
                    if (distance + 0.25f < std::min(hazard.start, hazard.radius)) worse = true;
                    if (hazard.start < hazard.radius) gain += std::min(hazard.radius + 3.0f, distance) - hazard.start;
                }
                float const slopePenalty = (!VP::OnSlope(sz) && r > VP::RIM_RADIUS) ? 40.0f : 0.0f;
                // Least total depth first, then the shorter walk.
                if (depth + VP::ESCAPE_MIN_RELIEF <= startDepth)
                    fallback.push_back({ spot.x, spot.y, spot.z, -4.0f * depth - 0.1f * radius - slopePenalty });
                if (worse || gain < 2.0f) continue;
                spots.push_back({ spot.x, spot.y, spot.z, 4.0f * gain - radius - slopePenalty });
            }
        std::stable_sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
        for (Spot const& spot : spots)
            if (pathTo(spot.x, spot.y, spot.z)) return true;
        // Never leave a charged bot standing in the crowd: take the spot that clears the
        // most, by navmesh or straight (VashjRouteTo).
        if (fallback.empty()) return false;
        std::stable_sort(fallback.begin(), fallback.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
        reason = "hazard_escape_fallback";
        return VashjRouteTo(ai, { fallback.front().x, fallback.front().y, fallback.front().z }, route);
    }
    auto const tactical = VashjAddSpots(ai, fight, reason);
    if (!tactical.empty())
    {
        bool const kite = std::string_view(reason) == "strider_kite" || std::string_view(reason) == "strider_intercept";
        bool const engageArc = std::string_view(reason) == "strider_engage" || std::string_view(reason) == "tainted_engage";
        for (auto const& spot : tactical)
        {
            if (SpotDistance2d(bot, spot) <= 2.0f || !pathTo(spot.x, spot.y, spot.z)) continue;
            if (kite && std::any_of(route.begin(), route.end(), [&](G3D::Vector3 const& p)
                {
                    if (CentreDistance(p.x, p.y) < std::min(44.0f, CentreDistance(bot)) - 1.0f) return true;
                    for (auto const& core : fight.coreSpots)
                        if (SpotDistance({p.x, p.y, p.z}, core) + 0.5f <
                            std::min(VP::STATIC_CLEAR, SpotDistance(bot, core))) return true;
                    return false;
                }))
            {
                route.clear();
                continue;
            }
            return true;
        }
        if (kite || engageArc)
        {
            float const from = CentreBearing(sx, sy);
            auto arcClear = [&](G3D::Vector3 const& a, G3D::Vector3 const& b)
            {
                unsigned const samples = std::max(1u, unsigned(std::ceil((b - a).length() / 2.0f)));
                for (unsigned i = 1; i <= samples; ++i)
                {
                    G3D::Vector3 const p = a + (b - a) * (float(i) / samples);
                    for (Unit* strider : fight.striders)
                        if (SpotDistance(strider, { p.x, p.y, p.z }) + 0.35f <
                            std::min(VP::STRIDER_CLEAR, UnitDistance(bot, strider))) return false;
                }
                return true;
            };
            for (auto const& goal : tactical)
            {
                float const shortWay = std::remainder(CentreBearing(goal.x, goal.y) - from, VP::TWO_PI);
                float const longWay = shortWay - std::copysign(VP::TWO_PI, shortWay);
                for (float sweep : { shortWay, longWay })
                {
                    int const legs = VP::RimArcLegs(sweep);
                    std::vector<G3D::Vector3> arc{ G3D::Vector3(sx, sy, sz) };
                    for (int k = 1; k <= legs; ++k)
                    {
                        VashjSpot point = k == legs ? goal : Polar(VP::RIM_ARC_RADIUS, from + sweep * float(k) / float(legs));
                        G3D::Vector3 const next(point.x, point.y, point.z);
                        if ((k < legs && !VashjFloor(bot, point, VP::RIM_Z, 2.0f)) || !arcClear(arc.back(), next))
                        {
                            arc.clear();
                            break;
                        }
                        arc.push_back(next);
                    }
                    if (arc.size() >= 2)
                    {
                        route = std::move(arc);
                        reason = kite ? "strider_rim_arc" : "engage_rim_arc";
                        return true;
                    }
                }
            }
        }
        // 2026-12-04 (13:28 pull): Marcer fled down the steps to z=24.6 where blind walls failed every
        // MMap path to platform tactical spots (`position_no_route` 14x, stalled 58.9 s). Climb back to the rim.
        if (!kite && VP::OnSlope(sz))
        {
            VashjSpot rim = Polar(VP::RIM_RADIUS - 3.0f, CentreBearing(sx, sy));
            if (VashjFloor(bot, rim, VP::RIM_Z, 3.0f))
            {
                reason = "slope_return";
                return VashjRouteTo(ai, rim, route);
            }
        }
        if (std::string_view(reason) == "elite_intercept")
            return VashjRouteTo(ai, tactical.front(), route);
        return false; // No straight-line fallback across a Strider.
    }
    VashjSpot spot;
    if (!VashjRoleSpot(ai, fight, spot)) return false;
    reason = fight.phase == VP::Phase::Two ? "phase2_spot" : "spread_spot";
    return VashjRouteTo(ai, spot, route);
}

bool Serpentshrine::VashjRouteTo(PlayerbotAI* ai, VashjSpot const& spot, std::vector<G3D::Vector3>& route)
{
    Player* bot = ai->GetBot();
    PathFinder path(bot);
    if (path.calculate(spot.x, spot.y, spot.z) && path.getPath().size() >= 2 && (path.getPathType() & PATHFIND_NORMAL) &&
        !(path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH)))
    {
        route.assign(path.getPath().begin(), path.getPath().end());
        return true;
    }
    // Never leave the bot standing: walk straight when the mesh has no clean route.
    route = { G3D::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()), G3D::Vector3(spot.x, spot.y, spot.z) };
    return true;
}

bool Serpentshrine::VashjCoreBusy(PlayerbotAI* ai)
{
    Spell* cast = ai->GetBot()->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    return cast && cast->m_spellInfo->Id == VP::SPELL_OPENING && cast->getState() != SPELL_STATE_FINISHED;
}

void Serpentshrine::VashjCoreThrown(PlayerbotAI* ai)
{
    std::lock_guard<std::mutex> guard(corePlanLock);
    auto const it = corePlans.find(ai->GetBot()->GetInstanceId());
    if (it != corePlans.end()) it->second.graceStart = WorldTimer::getMSTime();
}

bool Serpentshrine::VashjLootCore(PlayerbotAI* ai, Creature* corpse)
{
    Player* bot = ai->GetBot();
    LootItem* item = CoreLootItem(corpse);
    if (!item || !CanLootCore(bot, corpse) || !CanTakeCore(bot)) return false;
    ObjectGuid const guid = corpse->GetObjectGuid();
    uint8 const slot = uint8(item->lootSlot);
    WorldPacket open(CMSG_LOOT, 8);
    open << guid;
    bot->GetSession()->HandleLootOpcode(open);
    WorldPacket store(CMSG_AUTOSTORE_LOOT_ITEM, 1);
    store << slot;
    bot->GetSession()->HandleAutostoreLootItemOpcode(store);
    WorldPacket release(CMSG_LOOT_RELEASE, 8);
    release << guid;
    bot->GetSession()->HandleLootReleaseOpcode(release);
    return HasCore(bot);
}

VashjCoreDuty Serpentshrine::GetVashjCoreDuty(PlayerbotAI* ai, VashjEncounter const& fight)
{
    VashjCoreDuty duty;
    Player* bot = ai->GetBot();
    if (!fight.active) return duty;
    auto const it = std::find(fight.coreCrew.begin(), fight.coreCrew.end(), bot);
    duty.index = it == fight.coreCrew.end() ? -1 : int(it - fight.coreCrew.begin());
    if (HasCore(bot))
    {
        // A core left over when the barrier falls only roots its carrier for five minutes.
        if (fight.generators.empty())
        {
            duty.step = VashjCoreStep::Drop;
            return duty;
        }
        for (GameObject* go : fight.generators)
            if (UnitDistance(bot, go) <= VP::GENERATOR_REACH && (!duty.generator || UnitDistance(bot, go) < UnitDistance(bot, duty.generator)))
                duty.generator = go;
        if (duty.generator)
        {
            duty.step = VashjCoreStep::Use;
            return duty;
        }
        duty.step = VashjCoreStep::Hold;
        if (duty.index >= 0 && duty.index + 1 < int(fight.coreCrew.size()))
        {
            size_t const next = size_t(duty.index) + 1;
            Player* receiver = fight.coreCrew[next];
            if (!receiver) return duty;
            // The last receiver must already be able to reach the generator: it cannot walk once it has the core.
            bool const user = next + 1 == fight.coreCrew.size();
            float const fromSpot = user && fight.coreGenerator ?
                (UnitDistance(receiver, fight.coreGenerator) <= VP::GENERATOR_REACH ? 0.0f : 100.0f) :
                SpotDistance2d(receiver, fight.coreSpots[next]);
            if (VP::ThrowReady(Living(bot, receiver) && !receiver->IsCrowdControlled(), HasCore(receiver), CanTakeCore(receiver),
                fromSpot, UnitDistance(bot, receiver), bot->IsWithinLOSInMap(receiver)))
            {
                duty.step = VashjCoreStep::Throw;
                duty.receiver = receiver;
            }
        }
        return duty;
    }
    if (duty.index < 0 || size_t(duty.index) >= fight.coreSpots.size()) return duty;
    duty.spot = fight.coreSpots[duty.index];
    bool const user = duty.index > 0 && size_t(duty.index) + 1 == fight.coreSpots.size();
    bool const atSpot = SpotDistance2d(bot, duty.spot) <= (user ? 1.0f : VP::CREW_SPOT_TOLERANCE);
    if (duty.index == 0 && !fight.coreHolder && fight.coreCorpse && CanLootCore(bot, fight.coreCorpse) &&
        UnitDistance(bot, fight.coreCorpse) <= VP::LOOT_REACH && bot->IsWithinLOSInMap(fight.coreCorpse))
    {
        duty.step = VashjCoreStep::Loot;
        duty.corpse = fight.coreCorpse;
        return duty;
    }
    duty.step = atSpot ? VashjCoreStep::None : VashjCoreStep::Move;
    return duty;
}

Unit* Serpentshrine::GetVashjSlowTarget(PlayerbotAI* ai, VashjEncounter const& fight, char const** chosenSpell, uint32* exactId)
{
    if (!fight.active || fight.striders.empty()) return nullptr;
    Player* bot = ai->GetBot();
    if (bot->IsCrowdControlled() || HasCore(bot) || GetVashjCoreDuty(ai, fight).index >= 0 ||
        bot->IsNonMeleeSpellCasted(false, false, true)) return nullptr;
    auto ready = [&](Unit* target, bool quick, bool isKiter) -> bool
    {
        if (target->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED) || target->HasAuraType(SPELL_AURA_MOD_ROOT)) return false;
        char const* spell = VashjSnare(ai, bot);
        if (!spell || !bot->IsWithinLOSInMap(target)) return false;
        // Frost Shock (20 yd) sits right on STRIDER_CLEAR; only assigned kiters use it.
        if (!isKiter && std::string_view(spell) == "frost shock") return false;
        // 2026-12-04: inside 20 yd the escape steps out first (mages keep their own rules below).
        if (bot->getClass() != CLASS_MAGE &&
            !VP::SlowFromSafeRange(UnitDistance(bot, target), ai->CanMove() && !bot->IsImmobilizedState())) return false;
        uint32 id = 0;
        if (bot->getClass() == CLASS_MAGE)
        {
            if (VashjUrgent(ai, fight)) return false;
            float const distance = UnitDistance(bot, target);
            if (quick && bot->HasSpell(VP::FAST_FROSTBOLT))
            {
                SpellEntry const* rank = sSpellTemplate.LookupEntry<SpellEntry>(VP::FAST_FROSTBOLT);
                if (!rank || !VP::StriderFastCastSafe(distance, target->GetVictim() == bot,
                    GetSpellCastTime(rank, bot))) return false;
                id = VP::FAST_FROSTBOLT;
                spell = "frostbolt rank 1";
            }
            else
            {
                // Normal-rank Frostbolt applies full DPS + 40-50% slow + Frostbite root.
                uint32 const normalId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "frostbolt")->Get();
                SpellEntry const* rank = normalId ? sSpellTemplate.LookupEntry<SpellEntry>(normalId) : nullptr;
                if (!rank || !VP::StriderFastCastSafe(distance, target->GetVictim() == bot,
                    GetSpellCastTime(rank, bot))) return false;
            }
        }
        if (id ? !ai->CanCastSpell(id, target, 0) : !ai->CanCastSpell(spell, target, 0)) return false;
        if (chosenSpell) *chosenSpell = spell;
        if (exactId) *exactId = id;
        return true;
    };
    if (fight.phase != VP::Phase::Two || fight.striderDuties.empty())
    {
        Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        return target && std::find(fight.striders.begin(), fight.striders.end(), target) != fight.striders.end() &&
            VashjRole(ai, fight, bot) == VP::Role::Ranged && ready(target, false, false) ? target : nullptr;
    }
    for (auto const& duty : fight.striderDuties)
    {
        Unit* target = duty.add;
        bool const isKiter = duty.primary == bot || duty.backup == bot;
        bool const primaryInstant = duty.primary && VashjInstantSnareWindow(duty.primary, target);
        bool const backup = duty.backup == bot &&
            (target->GetVictim() == bot || duty.primary != target->GetVictim() ||
                (duty.primary && duty.primary->IsCrowdControlled()) || !primaryInstant) &&
            VP::BackupSlowReady(true, primaryInstant, WorldTimer::getMSTimeDiff(duty.since, WorldTimer::getMSTime()));
        if (duty.primary == bot || backup)
        {
            bool const quick = target->GetVictim() != bot || UnitDistance(bot, target) < 24.0f || backup;
            if (ready(target, quick, isKiter)) return target;
        }
    }
    // 2026-12-04 (10:27 review): any ranged bot in safe range can refresh/apply a slow
    // when the Strider has none (e.g. Concussive Shot on 12s CD).
    if (VashjRole(ai, fight, bot) == VP::Role::Ranged)
    {
        for (Unit* target : fight.striders)
            if (ready(target, true, false)) return target;
    }
    return nullptr;
}

Unit* Serpentshrine::GetVashjStriderCc(PlayerbotAI* ai, VashjEncounter const& fight, char const** chosenSpell, uint32* exactId)
{
    if (!fight.active || fight.striders.empty()) return nullptr;
    Player* bot = ai->GetBot();
    if (VashjRole(ai, fight, bot) != VP::Role::Ranged || bot->IsCrowdControlled() || HasCore(bot) ||
        GetVashjCoreDuty(ai, fight).index >= 0 || bot->IsNonMeleeSpellCasted(false, false, true)) return nullptr;
    for (Unit* strider : fight.striders)
    {
        if (!strider->IsAlive() || strider->HasAuraType(SPELL_AURA_MOD_STUN) || strider->HasAuraType(SPELL_AURA_MOD_ROOT))
            continue;
        float const distance = UnitDistance(bot, strider);
        if (distance < VP::STRIDER_CLEAR || !bot->IsWithinLOSInMap(strider)) continue;
        // Water Elemental Freeze (33395): 45 yd AoE 8 s root; pet casts independently so it does not stop the mage.
        // Summon Water Elemental (31687) on demand if the mage does not have an active one yet.
        Pet* pet = bot->GetPet();
        if (pet && pet->IsAlive() && pet->HasSpell(33395u) && pet->IsSpellReady(33395u) &&
            !pet->IsCrowdControlled() && pet->IsWithinDistInMap(strider, 45.0f) && pet->IsWithinLOSInMap(strider))
        {
            if (chosenSpell) *chosenSpell = "freeze";
            if (exactId) *exactId = 33395u;
            return strider;
        }
        if (bot->getClass() == CLASS_MAGE && (!pet || !pet->IsAlive()) && distance <= 45.0f &&
            !VashjUrgent(ai, fight) && bot->HasSpell(31687u) && bot->IsSpellReady(31687u) &&
            ai->CanCastSpell(31687u, bot, 0))
        {
            if (chosenSpell) *chosenSpell = "summon water elemental";
            if (exactId) *exactId = 31687u;
            return strider;
        }
        // Shadowfury (Warlock): 30 yd AoE 2 s stun, instant/0.5 s cast when not escaping.
        if (bot->getClass() == CLASS_WARLOCK && distance <= 30.0f && !VashjUrgent(ai, fight) &&
            !VashjMoving(ai) && strider->GetVictim() != bot)
        {
            uint32 const sfId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "shadowfury")->Get();
            if (sfId && ai->CanCastSpell(sfId, strider->GetPositionX(), strider->GetPositionY(), strider->GetPositionZ(), 0))
            {
                if (chosenSpell) *chosenSpell = "shadowfury";
                if (exactId) *exactId = sfId;
                return strider;
            }
        }
    }
    return nullptr;
}

Unit* Serpentshrine::GetVashjStriderGrab(PlayerbotAI* ai, VashjEncounter const& fight)
{
    if (!fight.active || fight.phase != VP::Phase::Two || fight.striderDuties.empty()) return nullptr;
    Player* bot = ai->GetBot();
    if (bot->getClass() != CLASS_HUNTER || bot->IsCrowdControlled() || HasCore(bot) ||
        GetVashjCoreDuty(ai, fight).index >= 0 || bot->IsNonMeleeSpellCasted(false, false, true)) return nullptr;
    uint32 const now = WorldTimer::getMSTime();
    for (auto const& duty : fight.striderDuties)
    {
        Unit* add = duty.add;
        Unit* victim = add->GetVictim();
        bool const primary = duty.primary == bot;
        // The backup steps in when the kiter cannot: no hunter, dead, controlled, or too slow.
        bool const backup = duty.backup == bot && victim != duty.primary &&
            (!Living(bot, duty.primary) || duty.primary->getClass() != CLASS_HUNTER || duty.primary->IsCrowdControlled() ||
                (duty.looseSince && WorldTimer::getMSTimeDiff(duty.looseSince, now) >= VP::STRIDER_BACKUP_GRAB_MS));
        if (!primary && !backup) continue;
        if (!VP::StriderGrab(victim == bot, UnitDistance(bot, add), bot->IsWithinLOSInMap(add))) continue;
        if (!ai->CanCastSpell("distracting shot", add, 0)) continue;
        return add;
    }
    return nullptr;
}

bool Serpentshrine::VashjPetAllowed(PlayerbotAI* ai, Unit* target)
{
    // A pet in melee is feared by Panic every 2 s and its threat pulls the Strider after it.
    Player* bot = ai ? ai->GetBot() : nullptr;
    return !(bot && target && bot->GetMapId() == MAP_SERPENTSHRINE && target->GetTypeId() == TYPEID_UNIT &&
        target->GetEntry() == VP::NPC_STRIDER);
}

int Serpentshrine::VashjHealPriority(VashjEncounter const& fight, Unit const* target)
{
    if (!fight.active || !target || !target->IsPlayer()) return 0;
    float const hp = target->GetHealthPercent();
    if (hp < 30.0f) return 5;
    // A carrier that dies loses the core, and the raid waits a minute for the next one.
    if (target == fight.coreHolder && hp < 85.0f) return 4;
    if (hp < 65.0f)
        for (auto const& duty : fight.striderDuties)
            if ((duty.primary == target || duty.backup == target) && duty.add->GetVictim() == target)
                return 3;
    if (std::find(fight.coreCrew.begin(), fight.coreCrew.end(), target) != fight.coreCrew.end() && hp < 70.0f) return 3;
    if (VashjTank(fight, target) && hp < 60.0f) return 3;
    return 0;
}

bool Serpentshrine::VashjHoldingTank(Player* bot, VashjEncounter const& fight)
{
    if (!fight.active) return false;
    if (bot == fight.mainTank && fight.phase != VP::Phase::Two && fight.boss->GetVictim() == bot) return true;
    for (size_t i = 0; i < fight.elites.size(); ++i)
        if (fight.elites[i]->GetVictim() == bot && EliteOwner(fight, i) == bot) return true;
    return false;
}

Player* Serpentshrine::VashjMisdirectionTank(PlayerbotAI* ai)
{
    VashjEncounter const fight = GetVashjEncounter(ai);
    return fight.active && fight.phase != VP::Phase::Two ? fight.mainTank : nullptr;
}

bool Serpentshrine::VashjEliteMisdirection(PlayerbotAI* ai, Unit*& outElite, Player*& outTank)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_HUNTER || bot->IsCrowdControlled() || HasCore(bot)) return false;
    VashjEncounter const fight = GetVashjEncounter(ai);
    if (!fight.active || fight.phase != VP::Phase::Two || fight.elites.empty()) return false;
    if (std::find(fight.coreCrew.begin(), fight.coreCrew.end(), bot) != fight.coreCrew.end()) return false;
    for (auto const& duty : fight.striderDuties)
        if (duty.primary == bot) return false;
    Unit* best = nullptr;
    Player* bestTank = nullptr;
    float bestDist = 1000.0f;
    for (size_t i = 0; i < fight.elites.size(); ++i)
    {
        Unit* elite = fight.elites[i];
        Player* tank = EliteOwner(fight, i);
        if (!elite || !tank || tank == bot || !Living(bot, tank) || EliteHeld(fight, elite)) continue;
        if (!bot->IsWithinDistInMap(elite, 55.0f) || !bot->IsWithinLOSInMap(elite)) continue;
        float const d = UnitDistance(bot, elite);
        if (d < bestDist) { best = elite; bestTank = tank; bestDist = d; }
    }
    if (!best || !bestTank) return false;
    outElite = best;
    outTank = bestTank;
    return true;
}

void Serpentshrine::VashjCoreForceReplan(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot) return;
    std::lock_guard<std::mutex> guard(corePlanLock);
    auto const it = corePlans.find(bot->GetInstanceId());
    if (it != corePlans.end()) it->second.refreshed = 0;
}


// ---- Leotheras the Blind --------------------------------------------------
namespace
{
    using LeoPhase = Serpentshrine::LeotherasPhase;
    namespace LeoP = ai::LeotherasPolicy;
    constexpr float LEO_X = 376.543f, LEO_Y = -438.631f, LEO_Z = 29.6083f;
    constexpr float LEO_ROOM = 78.0f;
    constexpr uint32 SHADOW_OF_LEOTHERAS = 21875, INNER_DEMON = 21857;
    constexpr uint32 LEO_WHIRLWIND = 37640, LEO_METAMORPHOSIS = 37673;
    constexpr uint32 LEO_WHISPER = 37676, LEO_MADNESS = 37749, LEO_CHAOS_BLAST = 37675;
    // Before 2026-11-28 (fourth pass): a radial escape from a 22 yd (27 yd chased) trigger to a
    // 28 yd goal with a 10.5 yd/s lead; bots ran 30-60 yd out and 60 of 64 hits still landed
    // on bystanders in his path. Whirlwind danger now comes from LeotherasPolicy (circle + path).
    // constexpr float WHIRLWIND_TRIGGER = 22.0f, WHIRLWIND_CHASE_TRIGGER = 27.0f, WHIRLWIND_GOAL_CLEAR = 28.0f;
    // constexpr float WHIRLWIND_TANK_TRIGGER = 18.0f, WHIRLWIND_TANK_GOAL = 21.0f;
    constexpr float CHAOS_BLAST_TRIGGER = 11.5f, CHAOS_BLAST_GOAL = 14.5f;
    constexpr float BANISH_RANGED_URGENT = 18.0f, BANISH_RANGED_MIN = 21.5f, BANISH_TANK_SEPARATION = 19.0f;
    constexpr float LEO_PICKUP_THREAT = 1500.0f;

    bool LeoReadyPlayer(Player* bot, Player* member)
    {
        return Living(bot, member) && member->GetMap() == bot->GetMap() &&
            !member->HasAura(LEO_MADNESS) && member->IsWithinDist2d(LEO_X, LEO_Y, LEO_ROOM);
    }

    bool KnowsSearingPain(Player* player)
    {
        for (uint32 spell : {5676u, 17919u, 17920u, 17921u, 17922u, 17923u, 27210u, 30459u})
            if (player->HasSpell(spell)) return true;
        return false;
    }

    float LeoDistance(Unit const* a, Unit const* b)
    {
        return std::hypot(a->GetPositionX() - b->GetPositionX(), a->GetPositionY() - b->GetPositionY());
    }

    // 2026-12-03 (tenth pass): either warlock of the demon pair (turn holder or partner).
    bool LeoPairMember(Serpentshrine::LeotherasEncounter const& fight, Player const* player)
    {
        return player && (player == fight.demonTank || player == fight.demonPartner);
    }

    // The warlock actually holding the demon / Shadow: the victim when it is one of the pair, else the turn holder.
    Player* LeoPairHolder(Serpentshrine::LeotherasEncounter const& fight)
    {
        Unit* demon = fight.phase == LeoPhase::Demon ? fight.boss : fight.shadow;
        Unit* victim = demon ? demon->GetVictim() : nullptr;
        if (victim && fight.demonPartner && victim == fight.demonPartner) return fight.demonPartner;
        return fight.demonTank;
    }

    // A pair warlock acts as the demon tank (no ranged spacing) only while a demon / Shadow exists; in Humanoid
    // the partner is ordinary ranged DPS and only the lead keeps its old exemptions.
    bool LeoPairActive(Serpentshrine::LeotherasEncounter const& fight, Player const* player)
    {
        Unit* demon = fight.phase == LeoPhase::Demon ? fight.boss : fight.shadow;
        return demon ? LeoPairMember(fight, player) : (player && player == fight.demonTank);
    }

    uint32 LeoChaosStacks(Unit const* unit)
    {
        SpellAuraHolder const* holder = unit ? unit->GetSpellAuraHolder(LEO_CHAOS_BLAST) : nullptr;
        return holder ? holder->GetStackAmount() : 0u;
    }

    std::vector<Player*> LeoLivingTanks(Player* bot, Player* main)
    {
        std::vector<Player*> tanks;
        if (main && LeoReadyPlayer(bot, main))
            tanks.push_back(main);
        std::vector<Player*> others;
        for (Player* tank : GroupTanks(bot))
            if (tank != main && LeoReadyPlayer(bot, tank))
                others.push_back(tank);
        std::sort(others.begin(), others.end(), [](Player const* a, Player const* b)
        {
            return a->GetObjectGuid() < b->GetObjectGuid();
        });
        tanks.insert(tanks.end(), others.begin(), others.end());
        return tanks;
    }

    bool LeoTankUsable(Player* bot, Player* tank, Serpentshrine::LeotherasEncounter const& fight)
    {
        // Before 2026-12-03: `tank != fight.demonTank`.
        return tank && !LeoPairMember(fight, tank) && LeoReadyPlayer(bot, tank) && !tank->HasAura(LEO_WHISPER);
    }

    struct LeoPickup { ObjectGuid tank; uint32 since = 0; };
    std::mutex leoPickupLock;
    std::unordered_map<uint32, LeoPickup> leoPickups;

    // 2026-11-29 (fifth pass, 08:36 pull): the humanoid boss belongs to whichever raid tank holds him.
    // Before, only `.maintank` counted: after a Whirlwind threat wipe the boss went to healers / DPS and
    // offtank Jedut stood 20 yd away with no target (gate waited for Ikpi) until he bled to death.
    // With no tank holding him, the nearest usable tank picks him up (main tank 6 yd bias), and the
    // pick is shared per instance for 4 s so two tanks do not trade it as he moves.
    Player* LeoHumanoidTank(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        if (!fight.boss) return fight.mainTank;
        std::vector<Player*> const tanks = LeoLivingTanks(bot, fight.mainTank);
        Unit* victim = fight.boss->GetVictim();
        for (Player* tank : tanks)
            if (tank == victim && LeoTankUsable(bot, tank, fight))
                return tank;
        std::lock_guard<std::mutex> lock(leoPickupLock);
        auto& pick = leoPickups[bot->GetInstanceId()];
        uint32 const now = WorldTimer::getMSTime();
        Player* kept = ResolvePlayer(bot, pick.tank);
        if (kept && WorldTimer::getMSTimeDiff(pick.since, now) < 4000 && LeoTankUsable(bot, kept, fight) &&
            std::find(tanks.begin(), tanks.end(), kept) != tanks.end())
            return kept;
        Player* best = nullptr;
        float bestScore = 0.0f;
        for (Player* tank : tanks)
        {
            if (!LeoTankUsable(bot, tank, fight)) continue;
            float const score = LeoDistance(tank, fight.boss) - (tank == fight.mainTank ? 6.0f : 0.0f);
            if (!best || score < bestScore) { best = tank; bestScore = score; }
        }
        pick.tank = best ? best->GetObjectGuid() : ObjectGuid();
        pick.since = now;
        return best ? best : fight.mainTank;
    }

    // Tanks use the tighter Whirlwind margins so they stay close enough to pick him up afterwards.
    bool LeoTankRadii(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        return bot == fight.mainTank || (PlayerbotAI::IsTank(bot) && !LeoPairMember(fight, bot));
    }

    bool LeoVictimIsTank(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        Unit* victim = fight.boss ? fight.boss->GetVictim() : nullptr;
        if (!victim || !victim->IsPlayer()) return false;
        Player* player = static_cast<Player*>(victim);
        return PlayerbotAI::IsTank(player) && LeoTankUsable(bot, player, fight);
    }

    // 2026-11-29 (seventh pass): a non-tank holding the humanoid boss runs to the tank nearest to itself
    // (was the pickup tank chosen by distance to the boss, often across the room).
    Player* LeoKiteTank(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        Player* best = nullptr;
        for (Player* tank : LeoLivingTanks(bot, fight.mainTank))
            if (tank != bot && LeoTankUsable(bot, tank, fight) && (!best || LeoDistance(bot, tank) < LeoDistance(bot, best)))
                best = tank;
        return best ? best : LeoHumanoidTank(bot, fight);
    }

    bool LeoFireResistWarlock(Player* player)
    {
        return player && player->getClass() == CLASS_WARLOCK && KnowsSearingPain(player) &&
            player->GetResistance(SPELL_SCHOOL_FIRE) >= 100;
    }

    // Time until the next threat wipe (Whirlwind end, Demon transform or the return to humanoid form).
    uint32 LeoNextWipeMs(PlayerbotAI* ai, Serpentshrine::LeotherasEncounter const& fight)
    {
        auto const state = ai->GetAiObjectContext()->GetValue<Serpentshrine::LeotherasState>("leotheras state")->Get();
        uint32 const now = WorldTimer::getMSTime();
        if (fight.phase == LeoPhase::Demon)
            return state.demonSince ? LeoP::DemonNextWipeMs(WorldTimer::getMSTimeDiff(state.demonSince, now)) : 0;
        if (fight.phase != LeoPhase::Humanoid && fight.phase != LeoPhase::Split) return 0;
        if (fight.whirlwind)
        {
            SpellAuraHolder* ww = fight.boss ? fight.boss->GetSpellAuraHolder(LEO_WHIRLWIND) : nullptr;
            return ww && ww->GetAuraDuration() > 0 ? uint32(ww->GetAuraDuration()) : 0;
        }
        if (!state.humanoidSince) return 0;
        return LeoP::HumanoidNextWipeMs(state.hadDemon, state.lastWwStart != 0,
            WorldTimer::getMSTimeDiff(state.humanoidSince, now),
            state.lastWwStart ? WorldTimer::getMSTimeDiff(state.lastWwStart, now) : 0u, fight.phase == LeoPhase::Split);
    }

    Unit* LeoAssignedBinder(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        if (fight.phase != LeoPhase::Banish || !PlayerbotAI::IsTank(bot)) return fight.binder;
        if (fight.binders.empty()) return fight.binder;
        std::vector<Player*> const tanks = LeoLivingTanks(bot, fight.mainTank);
        auto it = std::find(tanks.begin(), tanks.end(), bot);
        if (it == tanks.end()) return fight.binder;
        size_t const idx = size_t(std::distance(tanks.begin(), it));
        std::vector<Unit*> owned;
        if (tanks.size() <= 1)
        {
            owned = fight.binders;
        }
        else if (idx == 0)
        {
            if (fight.binder) owned.push_back(fight.binder);
        }
        else
        {
            // Keep a non-maintank locked on the non-focus Spellbinder it is already holding or pulling
            // so initial `/raid @tank attack` target claims do not thrash onto another binder mid-pull.
            for (Unit* b : fight.binders)
                if (b != fight.binder && b->GetVictim() == bot)
                    return b;
            for (Unit* b : fight.binders)
            {
                if (b == fight.binder || bot->GetVictim() != b) continue;
                bool heldByOther = false;
                for (size_t t = 1; t < idx; ++t)
                    if (b->GetVictim() == tanks[t] || tanks[t]->GetVictim() == b) { heldByOther = true; break; }
                if (!heldByOther) return b;
            }
            std::vector<Unit*> rest;
            for (Unit* b : fight.binders)
                if (b != fight.binder) rest.push_back(b);
            for (size_t i = 0; i < rest.size(); ++i)
                if ((i % (tanks.size() - 1)) == (idx - 1))
                    owned.push_back(rest[i]);
        }
        if (owned.empty()) return fight.binder;
        for (Unit* b : owned)
            if (b->GetVictim() != bot) return b;
        Unit* best = owned.front();
        for (Unit* b : owned)
            if (b->GetHealthPercent() < best->GetHealthPercent()) best = b;
        return best;
    }

    // 2026-11-29 (sixth pass, 08:56 pull): fixed Spellbinder stations. Before, each separation picked a new
    // spot from the main tank's current angle, so the offtanks re-ran with their binders to new spots every few
    // seconds (Bemvaen 399,-440 -> 365,-458 -> 355,-448 in 12 s), often the same way. Now one base angle per
    // instance (the main tank's bearing from the room centre at the pull) and offtank i stands at
    // base + i * 120 degrees on a 22 yd ring for the whole Spellbinder phase.
    struct LeoStations { float base = 0.0f; uint32 lastSeen = 0; bool set = false; };
    std::mutex leoStationLock;
    std::unordered_map<uint32, LeoStations> leoStations;

    bool LeoBanishStation(Player* bot, Serpentshrine::LeotherasEncounter const& fight, float& x, float& y, float& z)
    {
        if (!fight.mainTank || bot == fight.mainTank) return false;
        std::vector<Player*> const tanks = LeoLivingTanks(bot, fight.mainTank);
        auto it = std::find(tanks.begin(), tanks.end(), bot);
        if (it == tanks.end()) return false;
        size_t const idx = size_t(std::distance(tanks.begin(), it));
        float base;
        {
            std::lock_guard<std::mutex> lock(leoStationLock);
            auto& st = leoStations[bot->GetInstanceId()];
            uint32 const now = WorldTimer::getMSTime();
            if (!st.set || WorldTimer::getMSTimeDiff(st.lastSeen, now) > 60000)
            {
                st.base = std::atan2(fight.mainTank->GetPositionY() - LEO_Y, fight.mainTank->GetPositionX() - LEO_X);
                st.set = true;
            }
            st.lastSeen = now;
            base = st.base;
        }
        float const step = 2.0f * M_PI_F / float(std::max<size_t>(3, tanks.size()));
        float const angle = base + step * float(idx);
        for (float radius : {22.0f, 19.0f, 26.0f})
            for (float dA : {0.0f, 0.35f, -0.35f})
            {
                x = LEO_X + radius * std::cos(angle + dA);
                y = LEO_Y + radius * std::sin(angle + dA);
                z = bot->GetTerrain()->GetHeightStatic(x, y, LEO_Z + 5.0f, true, 14.0f);
                if (z > INVALID_HEIGHT && std::abs(z - LEO_Z) <= 6.0f && !bot->GetTerrain()->IsSwimmable(x, y, z))
                    return true;
            }
        return false;
    }

    bool LeoOfftankShouldSeparate(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        if (fight.phase != LeoPhase::Banish || !PlayerbotAI::IsTank(bot) || bot == fight.mainTank) return false;
        Unit* assigned = LeoAssignedBinder(bot, fight);
        if (!assigned || assigned == fight.binder || assigned->GetVictim() != bot) return false;
        // Before 2026-11-29: true while closer than 19 yd to an earlier tank (moving targets, constant re-runs).
        float x, y, z;
        return LeoBanishStation(bot, fight, x, y, z) && std::hypot(bot->GetPositionX() - x, bot->GetPositionY() - y) > 5.0f;
    }

    // Before 2026-11-28 (fourth pass): LeoBossPredictedPos moved a single point 10.5 yd/s x 1.8 s
    // toward the victim; he runs 15 yd/s and the danger is his whole path (LeotherasPolicy).
    bool LeoWhirlwindUnsafeAt(Player* bot, Serpentshrine::LeotherasEncounter const& fight, float x, float y, float margin)
    {
        Unit* boss = fight.boss;
        if (!boss) return false;
        Unit* victim = boss->GetVictim();
        bool const mainTank = LeoTankRadii(bot, fight);
        bool const hasVictim = victim && victim != bot;
        return LeoP::WhirlwindUnsafe(x, y, boss->GetPositionX(), boss->GetPositionY(), hasVictim,
            hasVictim ? victim->GetPositionX() : 0.0f, hasVictim ? victim->GetPositionY() : 0.0f,
            LeoP::NearRadius(mainTank) + margin, LeoP::CorridorRadius(mainTank) + margin);
    }

    float LeoNearestAlly(Player* bot, float x, float y)
    {
        float best = 999.0f;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !LeoReadyPlayer(bot, member)) continue;
            best = std::min(best, std::hypot(member->GetPositionX() - x, member->GetPositionY() - y));
        }
        return best;
    }

    bool LeoWhirlwindChased(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        return fight.whirlwind && fight.boss && fight.boss->GetVictim() == bot;
    }

    bool LeoWhirlwindDanger(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        if (!fight.whirlwind || !fight.boss) return false;
        if (LeoWhirlwindChased(bot, fight))
            return LeoP::ChasedShouldMove(LeoNearestAlly(bot, bot->GetPositionX(), bot->GetPositionY()),
                LeoDistance(bot, fight.boss));
        return LeoWhirlwindUnsafeAt(bot, fight, bot->GetPositionX(), bot->GetPositionY(), 0.0f);
    }

    uint32 LeoWhirlwindLeftMs(Serpentshrine::LeotherasEncounter const& fight)
    {
        if (!fight.whirlwind || !fight.boss) return 0;
        SpellAuraHolder* ww = fight.boss->GetSpellAuraHolder(LEO_WHIRLWIND);
        return ww && ww->GetAuraDuration() > 0 ? uint32(ww->GetAuraDuration()) : 0;
    }

    // Demon transform due within `leadMs` (Humanoid phase began PHASE_MS earlier).
    bool LeoDemonSoon(PlayerbotAI* ai, Serpentshrine::LeotherasEncounter const& fight, uint32 leadMs)
    {
        if (fight.phase != LeoPhase::Humanoid) return false;
        auto const state = ai->GetAiObjectContext()->GetValue<Serpentshrine::LeotherasState>("leotheras state")->Get();
        return state.humanoidSince &&
            LeoP::DemonSoon(WorldTimer::getMSTimeDiff(state.humanoidSince, WorldTimer::getMSTime()), leadMs);
    }

    // Ranged damage stays on during Whirlwind (2026-11-28 fourth pass): the boss's threat is a
    // random 100000 and is wiped when Whirlwind ends, so nothing a bot deals can pull him.
    // 2026-12-03 (tenth pass): `castMs` is the spell's cast time (0 for the target check and instants); the cast
    // only has to land before the end wipe (LeotherasPolicy::WhirlwindStopMs). Before: a flat 3.5 s stop.
    bool LeoWhirlwindRangedDps(PlayerbotAI* ai, Serpentshrine::LeotherasEncounter const& fight, uint32 castMs = 0)
    {
        Player* bot = ai->GetBot();
        if (!fight.whirlwind || !fight.boss) return false;
        bool const tankOrHealer = PlayerbotAI::IsTank(bot) || PlayerbotAI::IsHeal(bot);
        if (!LeoP::WhirlwindDpsAllowed(ai->IsRanged(bot), tankOrHealer, LeoWhirlwindChased(bot, fight),
            LeoDistance(bot, fight.boss), LeoWhirlwindLeftMs(fight), LeoDemonSoon(ai, fight, LeoP::WW_DPS_STOP_MS),
            LeoP::WhirlwindStopMs(castMs)))
            return false;
        return !LeoWhirlwindDanger(bot, fight);
    }

    // 2026-12-03 (eleventh pass): a hunter kites its Inner Demon only while the demon is slowed (Wing Clip or
    // Concussive Shot). Before, an unslowed demon inside 8.5 yd started a kite at equal run speed: Ferathe ran
    // 9 s straight in the 11:43 pull, fired about five shots in 30 s and got Consuming Madness.
    // 2026-12-03 (twelfth pass): hunters no longer kite their demon at all; they melee it (LeoP::HunterDemonMelee,
    // `close` strategy switched in LeotherasCoordinateAction). Kept as the single seam of the three kite checks.
    bool LeoHunterDemonKite(PlayerbotAI* /*ai*/, Player* /*bot*/, Serpentshrine::LeotherasEncounter const& /*fight*/)
    {
        // Before (eleventh pass):
        // if (bot->getClass() != CLASS_HUNTER || !fight.innerDemon || fight.whirlwind) return false;
        // bool const slowed = ai->HasAura("wing clip", fight.innerDemon) || ai->HasAura("concussive shot", fight.innerDemon);
        // return LeoP::HunterDemonKite(LeoDistance(bot, fight.innerDemon), slowed);
        return false;
    }

    bool LeoKiteToTankNeeded(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        if (fight.phase != LeoPhase::Humanoid || fight.whirlwind || !fight.boss || fight.boss->GetVictim() != bot ||
            PlayerbotAI::IsTank(bot))
            return false;
        Player* tank = LeoKiteTank(bot, fight);
        return tank && tank != bot && LeoDistance(bot, tank) > 7.5f;
    }

    Player* LeoActiveHealTank(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        // Before 2026-12-03 (tenth pass): `fight.demonTank` (one warlock); now whichever of the pair holds him.
        Player* const holder = LeoPairHolder(fight);
        if (fight.phase == LeoPhase::Demon) return holder ? holder : fight.mainTank;
        if (fight.phase == LeoPhase::Split)
        {
            if (holder && (LeoDistance(bot, holder) > 34.0f || !bot->IsWithinLOSInMap(holder)))
                return holder;
            Player* humanoid = LeoHumanoidTank(bot, fight);
            return humanoid ? humanoid : holder;
        }
        return LeoHumanoidTank(bot, fight);
    }

    struct LeoElection
    {
        ObjectGuid tank;
        ObjectGuid partner;   // 2026-12-03 (tenth pass): second Searing Pain warlock
        uint32 group = 0;
        uint32 lastSeen = 0;
    };
    std::mutex leoElectionLock;
    std::unordered_map<uint32, LeoElection> leoElections;

    Player* LeoDemonTank(Player* bot, Player* main, bool split, bool banished, bool locked)
    {
        std::lock_guard<std::mutex> lock(leoElectionLock);
        uint32 const instance = bot->GetInstanceId();
        if (banished)
        {
            leoElections.erase(instance);
            return nullptr;
        }
        uint32 const now = WorldTimer::getMSTime();
        uint32 const group = bot->GetGroup()->GetId();
        auto& election = leoElections[instance];
        if (election.group != group || WorldTimer::getMSTimeDiff(election.lastSeen, now) > 20000)
            election.tank.Clear();
        election.group = group;
        election.lastSeen = now;
        // Before 2026-11-28 (fourth pass): a living elected tank was always kept, so after the
        // Fire Resistance warlock died to a Whirlwind bleed (23:02:28) and came back, the
        // unresisted backup kept Demon form and died to Chaos Blast in 16 s. Demon/Split keep
        // the pick; in Humanoid a strictly better warlock takes it back.
        Player* current = ResolvePlayer(bot, election.tank);
        bool const currentReady = current && current != main && LeoReadyPlayer(bot, current) && InGroup(bot, current);
        if (currentReady && locked)
            return current;

        Player* warlock = nullptr;
        Player* fallback = nullptr;
        auto preferred = [](Player* member, Player* old)
        {
            if (!old) return true;
            auto score = [](Player* player)
            {
                return std::make_tuple(player->GetResistance(SPELL_SCHOOL_FIRE), player->GetMaxHealth());
            };
            return score(member) > score(old) || (score(member) == score(old) &&
                member->GetObjectGuid() < old->GetObjectGuid());
        };
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!LeoReadyPlayer(bot, member) || member == main) continue;
            if (member->getClass() == CLASS_WARLOCK && KnowsSearingPain(member) && preferred(member, warlock))
                warlock = member;
            if (PlayerbotAI::IsTank(member) && preferred(member, fallback))
                fallback = member;
        }
        Player* selected = warlock ? warlock : fallback;
        // Only a clearly better kit wins (Fire Resistance is gear; max health moves with buffs).
        if (currentReady && selected != current &&
            !(warlock && (current->getClass() != CLASS_WARLOCK ||
                warlock->GetResistance(SPELL_SCHOOL_FIRE) >= current->GetResistance(SPELL_SCHOOL_FIRE) + 25)))
            selected = current;
        election.tank = selected ? selected->GetObjectGuid() : ObjectGuid();
        return selected ? selected : (split ? nullptr : main);
    }

    // 2026-12-03 (tenth pass): the second warlock of the demon pair. Any other Searing Pain warlock in the room,
    // preferring Fire Resistance, then health and GUID; kept for the whole Demon / Split phase while ready.
    // Only formed when the lead is itself a warlock (a tank fallback holds the demon alone, as before).
    Player* LeoDemonPartner(Player* bot, Player* main, Player* lead, bool locked)
    {
        std::lock_guard<std::mutex> lock(leoElectionLock);
        auto it = leoElections.find(bot->GetInstanceId());
        if (it == leoElections.end()) return nullptr;
        LeoElection& election = it->second;
        if (!lead || lead->getClass() != CLASS_WARLOCK)
        {
            election.partner.Clear();
            return nullptr;
        }
        Player* current = ResolvePlayer(bot, election.partner);
        bool const currentReady = current && current != lead && current != main && LeoReadyPlayer(bot, current) &&
            InGroup(bot, current) && current->getClass() == CLASS_WARLOCK;
        if (currentReady && locked)
            return current;
        Player* best = nullptr;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!LeoReadyPlayer(bot, member) || member == main || member == lead ||
                member->getClass() != CLASS_WARLOCK || !KnowsSearingPain(member))
                continue;
            if (!best || std::make_tuple(member->GetResistance(SPELL_SCHOOL_FIRE), member->GetMaxHealth()) >
                    std::make_tuple(best->GetResistance(SPELL_SCHOOL_FIRE), best->GetMaxHealth()) ||
                (std::make_tuple(member->GetResistance(SPELL_SCHOOL_FIRE), member->GetMaxHealth()) ==
                    std::make_tuple(best->GetResistance(SPELL_SCHOOL_FIRE), best->GetMaxHealth()) &&
                    member->GetObjectGuid() < best->GetObjectGuid()))
                best = member;
        }
        // Keep a ready partner unless a clearly better kit (25 more Fire Resistance) is available.
        if (currentReady && best && best != current &&
            best->GetResistance(SPELL_SCHOOL_FIRE) < current->GetResistance(SPELL_SCHOOL_FIRE) + 25)
            best = current;
        election.partner = best ? best->GetObjectGuid() : ObjectGuid();
        return best;
    }

    // The pair can take a turn only while alive in the room, not Mind Controlled and not fighting an Inner Demon.
    bool LeoPairReady(Player* bot, Player* warlock)
    {
        return warlock && LeoReadyPlayer(bot, warlock) && !warlock->HasAura(LEO_WHISPER);
    }

    // Searing Pain rule for one warlock of the pair on the demon / Shadow (LeotherasPolicy::PairCastAllowed).
    bool LeoPairCastOk(Player* bot, Serpentshrine::LeotherasEncounter const& fight, Unit* target)
    {
        if (!fight.demonPartner || !fight.demonTank) return true;
        bool const myTurn = bot == fight.demonTank;
        Player* other = myTurn ? fight.demonPartner : fight.demonTank;
        Unit* victim = target->GetVictim();
        int const slot = victim == bot ? 1 : (victim == other ? 2 : 0);
        Player* holder = fight.demonTank;
        bool const reach = holder->IsAlive() && !holder->HasAura(LEO_WHISPER) &&
            LeoDistance(holder, target) <= 30.5f && holder->IsWithinLOSInMap(target);
        auto& threat = target->getThreatManager();
        return LeoP::PairCastAllowed(myTurn, slot, reach, threat.getThreat(bot), threat.getThreat(other));
    }

    bool LeoThreatReady(Player* actor, Unit* target, Player* tank, bool redirect)
    {
        if (!tank) return false;
        if (actor == tank) return true;
        if (redirect && actor->getHostileRefManager().GetThreatRedirectionTarget() == tank) return true;
        auto& threat = target->getThreatManager();
        float const reference = threat.getThreat(tank);
        return target->GetVictim() == tank && reference >= LEO_PICKUP_THREAT &&
            HP::ThreatReady(threat.getThreat(actor), actor->GetPet() ? threat.getThreat(actor->GetPet()) : 0.0f, reference, true);
    }

    bool LeoThreatCaster(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        // Before 2026-12-03 (tenth pass): `bot == fight.demonTank` (one warlock).
        return LeoPairMember(fight, bot) && bot->getClass() == CLASS_WARLOCK && Serpentshrine::LeotherasDemonTarget(fight);
    }

    bool LeoCharmTarget(Player* bot, Unit* target, Serpentshrine::LeotherasEncounter const& fight)
    {
        if (!target || !target->IsPlayer() || !target->IsAlive() || !target->HasAura(LEO_MADNESS) ||
            !fight.boss || !target->HasCharmer(fight.boss->GetObjectGuid())) return false;
        return bot->GetGroup()->IsMember(target->GetObjectGuid()) && bot->CanAttack(target);
    }

    std::vector<Unit*> LeoChaosCenters(Serpentshrine::LeotherasEncounter const& fight, Player* bot)
    {
        std::vector<Unit*> centers;
        Unit* demon = Serpentshrine::LeotherasDemonTarget(fight);
        if (!demon) return centers;
        if (fight.demonTank && fight.demonTank != bot) centers.push_back(fight.demonTank);
        // 2026-12-03 (tenth pass): both warlocks of the pair may be hit; they also keep apart from each other.
        if (fight.demonPartner && fight.demonPartner != bot) centers.push_back(fight.demonPartner);
        Unit* victim = demon->GetVictim();
        if (victim && victim != bot && victim != fight.demonTank && victim != fight.demonPartner) centers.push_back(victim);
        return centers;
    }

    // 2026-11-29 (sixth pass, 08:56 pull): a Chaos Blast victim in melee of the target (Rus holding the
    // demon at 09:04:51, the Shadow's tank beside the humanoid in Split) made every melee bot loop
    // `reach melee` -> `chaos_escape` around the boss without a swing. Melee hold instead.
    bool LeoTargetInChaosSplash(Player* bot, Serpentshrine::LeotherasEncounter const& fight, Unit* target)
    {
        for (Unit* center : LeoChaosCenters(fight, bot))
            if (LeoDistance(center, target) < CHAOS_BLAST_GOAL + 2.0f)
                return true;
        return false;
    }

    // The warlock walks into melee of the demon while a melee player holds him: from melee he needs 110 %
    // of the holder's threat instead of 130 % (09:00:30-09:00:52, Rus auto-attacking kept the demon 21 s
    // against Misdirection plus Searing Pain from 14 yd).
    bool LeoWarlockMeleePickup(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        // 2026-12-03 (tenth pass): only the warlock whose turn it is walks in (the partner stays at range).
        if (fight.phase != LeoPhase::Demon || bot != fight.demonTank || !LeoThreatCaster(bot, fight) || !fight.boss) return false;
        Unit* victim = fight.boss->GetVictim();
        // Before 2026-12-03 (twelfth pass): never while the other warlock of the pair held him.
        // if (LeoPairMember(fight, dynamic_cast<Player*>(victim))) return false;
        // Twelfth pass: at the hand-over the turn holder walks in too, so it needs 110 % of the old holder's
        // threat instead of 130 % (11:48 pull: Alesthis cast Searing Pain at 16 yd for 19 s after her turn began
        // and never took him; Atrando died at 47 s with 6 stacks).
        if (victim == fight.demonPartner && fight.demonPartner && fight.demonPartner->IsAlive())
            return true;
        if (LeoPairMember(fight, dynamic_cast<Player*>(victim))) return false;
        return victim && victim != bot && victim->IsPlayer() && victim->IsAlive() &&
            LeoDistance(victim, fight.boss) <= LeoP::WARLOCK_MELEE_HOLDER;
    }

    // Tanks follow him during Whirlwind at a safe 19-22 yd so the pickup afterwards is a short step,
    // not a 40-75 yd run (every Whirlwind end of the 08:56 pull).
    // 2026-12-03 (fourteenth pass): the pickup tank (not a paladin) closes from the ring to 14.5-16 yd for the
    // last seconds of Whirlwind, timed by its distance (LeotherasPolicy::PickupCloseIn).
    bool LeoWhirlwindCloseIn(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        if (!fight.whirlwind || !fight.boss || !PlayerbotAI::IsTank(bot) || bot->getClass() == CLASS_PALADIN ||
            LeoWhirlwindChased(bot, fight) || LeoPairMember(fight, bot) || bot->HasAura(LEO_WHISPER)) return false;
        if (!LeoP::PickupCloseIn(LeoWhirlwindLeftMs(fight), LeoDistance(bot, fight.boss))) return false;
        return LeoHumanoidTank(bot, fight) == bot;
    }

    bool LeoWhirlwindShadowNeeded(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        // Before 2026-12-03 (fourteenth pass):
        // return fight.whirlwind && fight.boss && LeoTankRadii(bot, fight) && !LeoWhirlwindChased(bot, fight) &&
        //     !LeoWhirlwindDanger(bot, fight) && LeoDistance(bot, fight.boss) > LeoP::WW_SHADOW_TRIGGER;
        return fight.whirlwind && fight.boss && LeoTankRadii(bot, fight) && !LeoWhirlwindChased(bot, fight) &&
            !LeoWhirlwindDanger(bot, fight) &&
            (LeoDistance(bot, fight.boss) > LeoP::WW_SHADOW_TRIGGER || LeoWhirlwindCloseIn(bot, fight));
    }

    // The main tank taunts the humanoid boss when he attacks someone else, never during Whirlwind
    // (100000 threat on a random player) and never in Demon form (Chaos Blast stacks).
    bool LeoMainTankTauntOk(Player* bot, Serpentshrine::LeotherasEncounter const& fight, Unit* target)
    {
        // Before 2026-11-29 (fifth pass): `bot != fight.mainTank` - only the main tank could taunt.
        if (!PlayerbotAI::IsTank(bot) || !fight.boss || fight.whirlwind || !target) return false;
        if (fight.phase != LeoPhase::Humanoid && fight.phase != LeoPhase::Split) return false;
        if (fight.boss->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE) || bot->HasAura(LEO_WHISPER)) return false;
        Unit* victim = fight.boss->GetVictim();
        // Before 2026-11-29 (seventh pass): `LeoHumanoidTank(bot, fight) != bot` let only the one picked pickup
        // tank taunt; at 09:24:12-18 Jedut and Bemvaen stood 2-8 yd from Knumocke (boss at him, 10 % hp) while the
        // picked Ikpi was 22-29 yd away. Now every usable tank taunts while a non-tank holds him.
        if (!victim || victim == bot || !LeoTankUsable(bot, bot, fight) || LeoVictimIsTank(bot, fight)) return false;
        return target == fight.boss || (bot->getClass() == CLASS_PALADIN && target == victim);
    }

    bool LeoAttackAllowed(PlayerbotAI* ai, Serpentshrine::LeotherasEncounter const& fight, Unit* target)
    {
        Player* bot = ai->GetBot();
        if (bot->HasAura(LEO_MADNESS)) return false;
        if (target->GetEntry() == INNER_DEMON)
            return target == fight.innerDemon && bot->CanAttack(target);
        if (fight.innerDemon || bot->HasAura(LEO_WHISPER)) return false;
        if (fight.phase == LeoPhase::Banish)
        {
            if (target->GetEntry() != NPC_GREYHEART_SPELLBINDER) return target != fight.boss;
            Unit* victim = target->GetVictim();
            if (PlayerbotAI::IsTank(bot))
                return target == LeoAssignedBinder(bot, fight) || victim == bot || target == fight.binder;
            return target == fight.binder && victim && victim->IsPlayer() &&
                LeoThreatReady(bot, target, static_cast<Player*>(victim), false);
        }
        // Before 2026-12-03 (tenth pass): `return bot == fight.demonTank && bot->CanAttack(target);`
        if (target == fight.shadow)
            return LeoPairMember(fight, bot) && bot->CanAttack(target) && LeoPairCastOk(bot, fight, target);
        if (target == fight.boss)
        {
            // Before 2026-11-28 (fourth pass): `if (fight.whirlwind || ...) return false;` held all damage
            // for 12 s of every 32 s although Whirlwind threat is random and wiped when it ends.
            if (fight.phase == LeoPhase::Transition || target->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE))
                return false;
            // 2026-12-03 (tenth pass): the demon pair follows the turn rule instead of the DPS threat caps.
            if (fight.phase == LeoPhase::Demon && LeoThreatCaster(bot, fight))
                return LeoPairCastOk(bot, fight, target);
            if (fight.whirlwind)
                return LeoWhirlwindRangedDps(ai, fight);
            if (!ai->IsRanged(bot) && !(fight.phase == LeoPhase::Split && target->GetVictim() == bot) &&
                LeoTargetInChaosSplash(bot, fight, target))
                return false;
            // Before 2026-11-29 (fifth pass): Humanoid/Split used `fight.mainTank` only.
            // Before 2026-12-03 (tenth pass): Demon used `fight.demonTank`; now the pair warlock holding him.
            Player* tank = fight.phase == LeoPhase::Demon ? LeoPairHolder(fight) : LeoHumanoidTank(bot, fight);
            // 2026-11-29 (ninth pass): a bot already carrying Chaos Blast stacks (37675, +1675 Fire damage taken each)
            // stays off the demon until they expire (Cish re-engaged with stacks at 09:51:51 and died at 09:52:00).
            if (fight.phase == LeoPhase::Demon && !LeoPairMember(fight, bot) && bot->HasAura(LEO_CHAOS_BLAST))
                return false;
            // Melee need only 110 % to pull: a tighter cap than ranged under the warlock.
            if (fight.phase == LeoPhase::Demon && tank && bot != tank && !ai->IsRanged(bot) && target->GetVictim() == tank)
            {
                auto& threat = target->getThreatManager();
                return LeoP::DemonDpsAllowed(true, true, true, threat.getThreat(bot),
                    bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f, threat.getThreat(tank), threat.getThreat(tank), true);
            }
            if (LeoThreatReady(bot, target, tank, true))
                return true;
            // 2026-11-29 (seventh pass): any usable tank goes for the humanoid boss while a non-tank holds him
            // (was: only the picked pickup tank, so the others stood with `target=none`).
            // Before 2026-11-29 (ninth pass, 09:45 pull): `LeoTankUsable(bot, bot, fight)` never checked that the bot
            // is a tank, so every DPS bot attacked while a healer held him after Whirlwind (09:47:08 Kinarin, 09:49:24).
            if (fight.phase != LeoPhase::Demon && PlayerbotAI::IsTank(bot) && LeoTankUsable(bot, bot, fight) &&
                !LeoVictimIsTank(bot, fight))
                return true;
            // Before 2026-11-28 (fourth pass) only ranged bots followed another holder, and only when no
            // warlock was elected; with a warlock elected, every bot idled while a human warrior held the
            // demon for 31 s (22:59:10-22:59:41) or a healer that healed first held him 3-13 s.
            // Now every bot attacks under 90 % of both the holder and the warlock (LeotherasPolicy).
            if (fight.phase == LeoPhase::Demon)
            {
                Unit* victim = target->GetVictim();
                if (!victim || victim == tank || !victim->IsAlive()) return false;
                auto& threat = target->getThreatManager();
                bool const warlockTank = tank && tank->IsAlive() && LeoThreatCaster(tank, fight);
                return LeoP::DemonDpsAllowed(false, victim->IsPlayer(), warlockTank, threat.getThreat(bot),
                    bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f, threat.getThreat(victim),
                    warlockTank ? threat.getThreat(tank) : 0.0f, !ai->IsRanged(bot));
            }
            return false;
        }
        if (LeoCharmTarget(bot, target, fight))
            return !PlayerbotAI::IsTank(bot) && !PlayerbotAI::IsHeal(bot) && !LeoPairMember(fight, bot);
        return target->GetEntry() != SHADOW_OF_LEOTHERAS;
    }

    bool LeoSupport(PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        return PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot);
    }

    float LeoSupportRingAngle(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        std::vector<Player*> healers;
        std::vector<Player*> ranged;
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!LeoReadyPlayer(bot, member) || member == fight.mainTank || LeoPairActive(fight, member))
                    continue;
                PlayerbotAI* memberAi = member->GetPlayerbotAI();
                if (PlayerbotAI::IsHeal(member))
                    healers.push_back(member);
                else if (memberAi && memberAi->IsRanged(member))
                    ranged.push_back(member);
            }
        }
        auto byGuid = [](Player const* a, Player const* b) { return a->GetObjectGuid() < b->GetObjectGuid(); };
        std::sort(healers.begin(), healers.end(), byGuid);
        std::sort(ranged.begin(), ranged.end(), byGuid);
        auto itH = std::find(healers.begin(), healers.end(), bot);
        if (itH != healers.end() && !healers.empty())
        {
            size_t const idx = size_t(std::distance(healers.begin(), itH));
            return 2.0f * M_PI_F * float(idx) / float(healers.size());
        }
        auto itR = std::find(ranged.begin(), ranged.end(), bot);
        if (itR != ranged.end() && !ranged.empty())
        {
            size_t const idx = size_t(std::distance(ranged.begin(), itR));
            return 2.0f * M_PI_F * (float(idx) + 0.5f) / float(ranged.size());
        }
        return std::atan2(bot->GetPositionY() - LEO_Y, bot->GetPositionX() - LEO_X);
    }
}

LeotherasEncounter Serpentshrine::GetLeotherasEncounter(PlayerbotAI* ai)
{
    LeotherasEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->GetGroup() ||
        bot->GetMapId() != MAP_SERPENTSHRINE || !bot->IsWithinDist2d(LEO_X, LEO_Y, LEO_ROOM)) return fight;

    auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData());
    if (!instance || instance->GetData(TYPE_LEOTHERAS_EVENT) == DONE) return fight;
    Creature* boss = instance->GetSingleCreatureFromStorage(NPC_LEOTHERAS, true);
    if (!boss || !boss->IsAlive() || boss->GetCombatManager().IsEvadingHome()) return fight;

    bool const engaged = boss->IsInCombat() && instance->GetData(TYPE_LEOTHERAS_EVENT) == IN_PROGRESS;
    bool const banished = boss->HasAura(SPELL_LEOTHERAS_BANISH) && bot->IsInCombat();
    if (!engaged && !banished) return fight;

    auto* value = ai->GetAiObjectContext()->GetValue<LeotherasState>("leotheras state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    bool const marked = bot->HasAura(LEO_WHISPER);
    bool const split = engaged && boss->GetHealthPercent() < 15.0f;
    bool const scanDue = !state.scan || WorldTimer::getMSTimeDiff(state.scan, now) >= 250;
    if ((banished || split || marked) && scanDue)
    {
        state.binder.Clear();
        state.binders.clear();
        state.shadow.Clear();
        state.innerDemon.Clear();

        std::list<Unit*> units;
        if (banished)
        {
            EntryCheck check(boss, NPC_GREYHEART_SPELLBINDER, NPC_GREYHEART_SPELLBINDER, 45.0f);
            MaNGOS::UnitListSearcher<EntryCheck> searcher(units, check);
            Cell::VisitAllObjects(boss, searcher, 45.0f, true);
            std::vector<Unit*> engagedBinders;
            ObjectGuid const skullGuid = bot->GetGroup()->GetTargetIcon(7);
            Unit* focus = nullptr;
            Unit* skullFocus = nullptr;
            for (Unit* binder : units)
            {
                if (!binder->IsInCombat() || binder->GetCombatManager().IsEvadingHome() ||
                    !IsGroupEngagedAoeTarget(ai, binder)) continue;
                engagedBinders.push_back(binder);
                if (!skullGuid.IsEmpty() && binder->GetObjectGuid() == skullGuid)
                    skullFocus = binder;
                if (!focus || binder->GetHealthPercent() < focus->GetHealthPercent() ||
                    (binder->GetHealthPercent() == focus->GetHealthPercent() && binder->GetObjectGuid() < focus->GetObjectGuid()))
                    focus = binder;
            }
            std::sort(engagedBinders.begin(), engagedBinders.end(), [](Unit const* a, Unit const* b)
            {
                return a->GetObjectGuid() < b->GetObjectGuid();
            });
            for (Unit* b : engagedBinders)
                state.binders.push_back(b->GetObjectGuid());
            if (skullFocus) focus = skullFocus;
            if (focus) state.binder = focus->GetObjectGuid();
        }
        if (marked || split)
        {
            units.clear();
            EntryCheck check(bot, INNER_DEMON, SHADOW_OF_LEOTHERAS, LEO_ROOM);
            MaNGOS::UnitListSearcher<EntryCheck> searcher(units, check);
            Cell::VisitAllObjects(bot, searcher, LEO_ROOM, true);
            for (Unit* unit : units)
            {
                if (unit->GetEntry() == INNER_DEMON && unit->GetSpawnerGuid() == bot->GetObjectGuid())
                    state.innerDemon = unit->GetObjectGuid();
                if (unit->GetEntry() == SHADOW_OF_LEOTHERAS && unit->GetSpawnerGuid() == boss->GetObjectGuid())
                    state.shadow = unit->GetObjectGuid();
            }
        }
        state.scan = now;
        value->Set(state);
    }
    if (banished)
    {
        for (ObjectGuid const& guid : state.binders)
            if (Unit* b = Resolve(ai, guid); b && b->IsInCombat() && !b->GetCombatManager().IsEvadingHome())
                fight.binders.push_back(b);
    }
    fight.binder = banished ? Resolve(ai, state.binder) : nullptr;
    if (!fight.binder && !fight.binders.empty()) fight.binder = fight.binders.front();
    if (!engaged && !fight.binder) return fight;
    fight.boss = boss;
    fight.shadow = split ? Resolve(ai, state.shadow) : nullptr;
    fight.innerDemon = marked ? Resolve(ai, state.innerDemon) : nullptr;
    fight.whirlwind = boss->HasAura(LEO_WHIRLWIND);
    if (!engaged) fight.phase = LeoPhase::Banish;
    else if (boss->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE)) fight.phase = LeoPhase::Transition;
    else if (fight.shadow) fight.phase = LeoPhase::Split;
    else if (boss->HasAura(LEO_METAMORPHOSIS)) fight.phase = LeoPhase::Demon;
    else fight.phase = LeoPhase::Humanoid;

    bool stateDirty = false;
    if (fight.phase == LeoPhase::Demon || fight.phase == LeoPhase::Split)
    {
        if (!state.hadDemon) { state.hadDemon = true; stateDirty = true; }
    }
    // Threat-wipe clocks (2026-11-28 fourth pass): Demon start and Whirlwind end both run
    // DoResetThreat in boss_leotheras_the_blind.cpp.
    if (fight.phase == LeoPhase::Demon && state.phase != LeoPhase::Demon)
    {
        state.demonSince = now;
        stateDirty = true;
    }
    if (state.whirlwind && !fight.whirlwind)
    {
        state.wwEndAt = now;
        stateDirty = true;
    }
    // Before 2026-12-03 (tenth pass): Humanoid only; Split kept the last Humanoid clocks, so the DoT expiry rule
    // and the pet Whirlwind window used stale times there.
    if (fight.phase == LeoPhase::Humanoid || fight.phase == LeoPhase::Split)
    {
        if (fight.phase == LeoPhase::Humanoid && state.phase != LeoPhase::Humanoid)
        {
            state.humanoidSince = now;
            state.lastWwStart = 0;
            stateDirty = true;
        }
        if (fight.phase == LeoPhase::Split && state.phase != LeoPhase::Split)
        {
            state.humanoidSince = now;
            state.lastWwStart = 0;
            stateDirty = true;
        }
        if (fight.whirlwind && !state.whirlwind)
        {
            state.lastWwStart = now;
            stateDirty = true;
        }
    }
    if (state.phase != fight.phase || state.whirlwind != fight.whirlwind)
    {
        state.phase = fight.phase;
        state.whirlwind = fight.whirlwind;
        stateDirty = true;
    }
    if (stateDirty)
        value->Set(state);

    fight.mainTank = Karazhan::GetAttumenMainTank(ai);
    if (!LeoReadyPlayer(bot, fight.mainTank))
    {
        fight.mainTank = nullptr;
        for (Player* tank : GroupTanks(bot))
            if (LeoReadyPlayer(bot, tank) && (!fight.mainTank || tank->GetObjectGuid() < fight.mainTank->GetObjectGuid()))
                fight.mainTank = tank;
    }
    bool const locked = fight.phase == LeoPhase::Demon || fight.phase == LeoPhase::Split;
    fight.demonTank = LeoDemonTank(bot, fight.mainTank, split, fight.phase == LeoPhase::Banish, locked);
    // 2026-12-03 (tenth pass): two-warlock demon rotation (LeotherasPolicy::PartnerTurn). The elected lead holds
    // the first half of Demon form, the partner the second half; Split hands the Shadow over by Chaos Blast stacks.
    if (fight.phase != LeoPhase::Banish)
        fight.demonPartner = LeoDemonPartner(bot, fight.mainTank, fight.demonTank, locked);
    if (fight.demonPartner && locked)
    {
        Player* lead = fight.demonTank;
        Player* partner = fight.demonPartner;
        bool const leadReady = LeoPairReady(bot, lead), partnerReady = LeoPairReady(bot, partner);
        bool partnerTurn;
        if (!leadReady || !partnerReady)
            partnerTurn = !leadReady && partnerReady;
        else
        {
            Unit* demon = LeotherasDemonTarget(fight);
            Unit* victim = demon ? demon->GetVictim() : nullptr;
            int const slot = victim == lead ? 1 : (victim == partner ? 2 : 0);
            uint32 const sinceDemon = state.demonSince ? WorldTimer::getMSTimeDiff(state.demonSince, now) : 0u;
            // 2026-12-03 (twelfth pass): whichever of the pair holds him first in a Demon form keeps the first half.
            if (fight.phase == LeoPhase::Demon && state.firstHolderDemon != state.demonSince)
            {
                state.firstHolder.Clear();
                state.firstHolderDemon = state.demonSince;
                value->Set(state);
            }
            if (fight.phase == LeoPhase::Demon && state.firstHolder.IsEmpty() && slot != 0)
            {
                state.firstHolder = victim->GetObjectGuid();
                value->Set(state);
            }
            bool const partnerFirst = fight.phase == LeoPhase::Demon && state.firstHolder == partner->GetObjectGuid();
            // Before 2026-12-03 (twelfth pass): no partnerFirst argument.
            // partnerTurn = LeoP::PartnerTurn(fight.phase == LeoPhase::Split, sinceDemon, slot,
            //     LeoChaosStacks(lead), float(lead->GetMaxHealth()), LeoChaosStacks(partner), float(partner->GetMaxHealth()));
            partnerTurn = LeoP::PartnerTurn(fight.phase == LeoPhase::Split, sinceDemon, slot,
                LeoChaosStacks(lead), float(lead->GetMaxHealth()), LeoChaosStacks(partner), float(partner->GetMaxHealth()),
                partnerFirst);
        }
        if (partnerTurn)
            std::swap(fight.demonTank, fight.demonPartner);
        if (LeoPairMember(fight, bot) && fight.demonTank && state.loggedTurn != fight.demonTank->GetObjectGuid())
        {
            state.loggedTurn = fight.demonTank->GetObjectGuid();
            value->Set(state);
            if (bot == fight.demonTank)
                GroupBotTrace::LogReason(ai, "leotheras", "demon_turn", LeotherasDemonTarget(fight),
                    std::string("holder=") + fight.demonTank->GetName() + ";partner=" + fight.demonPartner->GetName() +
                    ";holder_stacks=" + std::to_string(LeoChaosStacks(fight.demonTank)) +
                    ";partner_stacks=" + std::to_string(LeoChaosStacks(fight.demonPartner)));
        }
    }
    return fight;
}

bool Serpentshrine::LeotherasDemonCaster(LeotherasEncounter const& fight, Player const* player)
{
    return LeoPairMember(fight, player);
}

Player* Serpentshrine::LeotherasDemonHolder(LeotherasEncounter const& fight)
{
    return LeoPairHolder(fight);
}

Unit* Serpentshrine::LeotherasDemonTarget(LeotherasEncounter const& fight)
{
    return fight.phase == LeoPhase::Demon ? fight.boss : fight.shadow;
}

Unit* Serpentshrine::GetLeotherasTarget(PlayerbotAI* ai, LeotherasEncounter const& fight)
{
    Player* bot = ai->GetBot();
    if (fight.phase == LeoPhase::None || bot->HasAura(LEO_MADNESS)) return nullptr;
    if (bot->HasAura(LEO_WHISPER)) return fight.innerDemon;
    if (fight.phase == LeoPhase::Banish)
    {
        if (PlayerbotAI::IsTank(bot)) return LeoAssignedBinder(bot, fight);
        return fight.binder && LeoAttackAllowed(ai, fight, fight.binder) ? fight.binder : nullptr;
    }
    // Before 2026-12-03 (tenth pass): `if (bot == fight.demonTank)`; both warlocks of the pair target the demon.
    if (LeoPairMember(fight, bot))
        if (Unit* demon = LeotherasDemonTarget(fight))
            return demon;
    if (PlayerbotAI::IsHeal(bot)) return nullptr;
    if (bot != fight.mainTank && !PlayerbotAI::IsTank(bot))
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource(); LeoCharmTarget(bot, member, fight) && bot->IsWithinDistInMap(member, 36.0f))
                return member;
    return LeoAttackAllowed(ai, fight, fight.boss) ? fight.boss : nullptr;
}

bool Serpentshrine::LeotherasAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    // A stale personal summon cannot become a generic DPS target after Whisper clears.
    if (target && target->GetEntry() == INNER_DEMON)
        return ai->GetBot()->HasAura(LEO_WHISPER) && target->GetSpawnerGuid() == ai->GetBot()->GetObjectGuid() &&
            ai->GetBot()->CanAttack(target);
    auto const fight = GetLeotherasEncounter(ai);
    return fight.phase == LeoPhase::None || !target || LeoAttackAllowed(ai, fight, target);
}

bool Serpentshrine::LeotherasAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!spell) return true;
    Player* bot = ai->GetBot();
    if (target && target->GetEntry() == INNER_DEMON && !LeotherasAllowsAttack(ai, target)) return false;
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.phase == LeoPhase::None) return true;
    if (bot->HasAura(LEO_MADNESS)) return false;
    if (target && !target->IsAlive() && target->HasAura(LEO_MADNESS)) return false;
    if (LeotherasCastingBlocked(ai, fight) &&
        (GetSpellCastTime(spell, bot) > 0 || IsChanneledSpell(spell))) return false;
    // Before 2026-11-28 (fourth pass): every taunt but the bot's own Inner Demon was blocked, so after a
    // Whirlwind threat wipe the humanoid boss stayed on healers 10-15 s (Hemo died to his melee at 22:58:32).
    if (IsTauntSpell(spell) && fight.phase != LeoPhase::Banish)
        return target && (target == fight.innerDemon || LeoMainTankTauntOk(bot, fight, target));
    if (target && IsPositiveSpell(spell, bot, target))
    {
        if (target->HasAura(LEO_MADNESS)) return false;
        if (fight.innerDemon && target != bot) return false;
        if (IsHealSpell(spell) && target != bot && !PlayerbotAI::IsHeal(bot) && LeotherasHasLivingHealers(ai, 2))
            return false;
        return true;
    }
    if (IsAreaOfEffectSpell(spell) || spell->EffectChainTarget[0] > 1 || spell->EffectChainTarget[1] > 1 ||
        spell->EffectChainTarget[2] > 1) return false;
    if (!target) return true;
    // 2026-11-29 (seventh pass, 09:19 pull): after every Whirlwind the first holder was a DoT owner (moonkins
    // Sholse/Cassezo, warlocks Inisto/Atrando, Shothiwzo's Flame Shock): ticks after the threat wipe hand him the
    // boss. A periodic damage spell on Leotheras must expire before the next wipe.
    if (target == fight.boss && LeoP::IsPeriodicDamage(spell->EffectApplyAuraName[0], spell->EffectApplyAuraName[1],
            spell->EffectApplyAuraName[2]) && GetSpellDuration(spell) > 0 &&
        uint32(GetSpellDuration(spell)) > LeoNextWipeMs(ai, fight))
        return false;
    if (LeoThreatCaster(bot, fight))
    {
        if (sSpellMgr.GetFirstSpellInChain(spell->Id) == 1454 && bot->GetHealthPercent() < 75.0f) return false; // Life Tap
        if (target == LeotherasDemonTarget(fight))
            return sSpellMgr.GetFirstSpellInChain(spell->Id) == 5676 && LeoAttackAllowed(ai, fight, target); // Searing Pain
    }
    // 2026-12-03 (tenth pass): during Whirlwind a damage spell only has to land before the end wipe (cast time
    // + 1 s, at least 1.5 s left); the target-level check below allows instants to 1.5 s.
    if (target == fight.boss && fight.whirlwind)
    {
        int32 const castMs = IsChanneledSpell(spell) ? GetSpellDuration(spell) : int32(GetSpellCastTime(spell, bot));
        if (!LeoWhirlwindRangedDps(ai, fight, uint32(std::max(0, castMs))))
            return false;
    }
    return LeoAttackAllowed(ai, fight, target);
}

bool Serpentshrine::LeotherasPetAllowed(PlayerbotAI* ai, Unit* target)
{
    if (ai->GetBot()->GetMapId() != MAP_SERPENTSHRINE || !target) return true;
    // Before 2026-12-03 (twelfth pass): pets never touched an Inner Demon.
    // if (target->GetEntry() == INNER_DEMON) return false;
    // Twelfth pass: a pet helps on its owner's demon above 25 %; the owner must land the killing blow.
    if (target->GetEntry() == INNER_DEMON)
        return LeoP::PetMayAttackInnerDemon(target == GetLeotherasEncounter(ai).innerDemon, target->GetHealthPercent());
    auto const fight = GetLeotherasEncounter(ai);
    // 2026-11-28 (fourth pass): ranged bots now shoot during Whirlwind; their pets stay out of it.
    if (fight.phase == LeoPhase::None) return true;
    if (target == fight.shadow || LeoThreatCaster(ai->GetBot(), fight) ||
        (fight.whirlwind && target == fight.boss) || LeotherasNeedsPosition(ai, fight, true))
        return false;
    // 2026-12-03 (tenth pass): melee pets also stay home before Whirlwind (its first tick hit them before the
    // recall), in Demon form, below half health, and all fight with `co +leo pet recall` (LeotherasPolicy).
    Pet* pet = ai->GetBot()->GetPet();
    if (target == fight.boss && pet && pet->GetEntry() != 416 /* Imp: ranged */)
    {
        bool const humanoid = fight.phase == LeoPhase::Humanoid || fight.phase == LeoPhase::Split;
        bool wwSoon = LeotherasWhirlwindSoon(ai, fight);
        if (fight.phase == LeoPhase::Split && !fight.whirlwind)
        {
            auto const state = ai->GetAiObjectContext()->GetValue<LeotherasState>("leotheras state")->Get();
            uint32 const now = WorldTimer::getMSTime();
            wwSoon = state.humanoidSince && LeoP::WhirlwindSoon(true, state.lastWwStart != 0,
                WorldTimer::getMSTimeDiff(state.humanoidSince, now),
                state.lastWwStart ? WorldTimer::getMSTimeDiff(state.lastWwStart, now) : 0u);
        }
        if (!LeoP::PetMayAttackBoss(ai->HasStrategy("leo pet recall", BotState::BOT_STATE_COMBAT), humanoid,
            fight.whirlwind, wwSoon, pet->GetHealthPercent()))
            return false;
    }
    return true;
}

bool Serpentshrine::LeotherasMoving(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE || !sServerFacade.isMoving(bot)) return false;
    auto const state = ai->GetAiObjectContext()->GetValue<LeotherasState>("leotheras state")->Get();
    return state.lastMove && WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 3500;
}

bool Serpentshrine::LeotherasEscaping(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE || !sServerFacade.isMoving(bot)) return false;
    auto const state = ai->GetAiObjectContext()->GetValue<LeotherasState>("leotheras state")->Get();
    return state.escaping && state.lastMove && WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 3500;
}

bool Serpentshrine::LeotherasWhirlwindSoon(PlayerbotAI* ai, LeotherasEncounter const& fight)
{
    if (!ai || fight.phase != LeoPhase::Humanoid || fight.whirlwind || !fight.boss)
        return false;
    auto const state = ai->GetAiObjectContext()->GetValue<LeotherasState>("leotheras state")->Get();
    uint32 const now = WorldTimer::getMSTime();
    // Before 2026-11-28 (fourth pass): repeat window 28.5-34.5 s, otherwise 14.5-20 s after the
    // Humanoid start, also after a Demon phase, where the first Whirlwind comes 1-10 s in.
    if (!state.lastWwStart && !state.humanoidSince)
        return false;
    return LeoP::WhirlwindSoon(state.hadDemon, state.lastWwStart != 0,
        state.humanoidSince ? WorldTimer::getMSTimeDiff(state.humanoidSince, now) : 0u,
        state.lastWwStart ? WorldTimer::getMSTimeDiff(state.lastWwStart, now) : 0u);
}

bool Serpentshrine::LeotherasHasLivingHealers(PlayerbotAI* ai, int minCount)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->GetGroup()) return false;
    int count = 0;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (LeoReadyPlayer(bot, member) && PlayerbotAI::IsHeal(member) && !member->HasAura(LEO_WHISPER))
            if (++count >= minCount) return true;
    }
    return false;
}

bool Serpentshrine::LeotherasThreatExempt(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE || !target) return false;
    if (target->GetEntry() == INNER_DEMON) return true;
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.phase == LeoPhase::None) return false;
    if (target->GetEntry() == SHADOW_OF_LEOTHERAS) return true;
    if (target == fight.boss && (fight.phase == LeoPhase::Demon || LeoPairActive(fight, bot))) return true;
    return LeoCharmTarget(bot, target, fight);
}

bool Serpentshrine::LeotherasCastingBlocked(PlayerbotAI* ai, LeotherasEncounter const& fight)
{
    return LeotherasNeedsPosition(ai, fight, true) || LeotherasEscaping(ai);
}

bool Serpentshrine::LeotherasNeedsPosition(PlayerbotAI* ai, LeotherasEncounter const& fight, bool urgent)
{
    Player* bot = ai->GetBot();
    if (fight.phase == LeoPhase::None || !bot->IsAlive() ||
        bot->HasAura(LEO_MADNESS) || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE)) return false;

    if (fight.phase == LeoPhase::Banish)
    {
        if (PlayerbotAI::IsTank(bot)) return !urgent && LeoOfftankShouldSeparate(bot, fight);
        if (!LeoSupport(ai)) return false;
        float minBinderDist = 999.0f;
        for (Unit* b : fight.binders) minBinderDist = std::min(minBinderDist, LeoDistance(bot, b));
        if (fight.binders.empty() && fight.binder) minBinderDist = LeoDistance(bot, fight.binder);
        if (urgent) return minBinderDist < BANISH_RANGED_URGENT;
        if (minBinderDist < BANISH_RANGED_MIN) return true;
        if (PlayerbotAI::IsHeal(bot))
        {
            if (fight.mainTank && (LeoDistance(bot, fight.mainTank) > 35.0f || !bot->IsWithinLOSInMap(fight.mainTank)))
                return true;
        }
        else if (fight.binder && (LeoDistance(bot, fight.binder) > 33.0f || !bot->IsWithinLOSInMap(fight.binder)))
        {
            return true;
        }
        return false;
    }

    // Before 2026-11-28 (fourth pass): danger = within 22 yd (27 yd when he closed in) of him or of a
    // point 10.5 yd/s x 1.8 s ahead. Now: inside his 15 yd circle or 12 yd of his next 2 s of path
    // (LeotherasPolicy); a chased bot moves only when allies stand next to it.
    bool const whirlwindDanger = LeoWhirlwindDanger(bot, fight);
    auto const chaos = LeoChaosCenters(fight, bot);
    // 2026-11-29 (sixth pass): the warlock's melee pickup and the humanoid holder in Split accept splash.
    bool const warlockMelee = LeoWarlockMeleePickup(bot, fight);
    bool const holdsHumanoid = fight.phase == LeoPhase::Split && fight.boss && fight.boss->GetVictim() == bot;
    bool const splash = !warlockMelee && !holdsHumanoid && std::any_of(chaos.begin(), chaos.end(), [&](Unit* center)
    {
        return LeoDistance(bot, center) < CHAOS_BLAST_TRIGGER;
    });
    bool const kiteToTank = LeoKiteToTankNeeded(bot, fight);
    // Before 2026-12-03 (eleventh pass): kited any demon inside 8.5 yd beyond 5.5 yd, clipped, or with Wing Clip
    // unavailable, slowed or not:
    // bool const hunterDemonKite = bot->getClass() == CLASS_HUNTER && fight.innerDemon && !fight.whirlwind &&
    //     LeoDistance(bot, fight.innerDemon) < 8.5f &&
    //     (LeoDistance(bot, fight.innerDemon) > 5.5f || ai->HasAura("wing clip", fight.innerDemon) ||
    //      !ai->CanCastSpell("wing clip", fight.innerDemon, 0));
    bool const hunterDemonKite = LeoHunterDemonKite(ai, bot, fight);
    if (fight.whirlwind)
        return urgent && (whirlwindDanger || splash || LeoWhirlwindShadowNeeded(bot, fight));
    if (urgent || splash || kiteToTank || hunterDemonKite)
        return urgent && (splash || kiteToTank || hunterDemonKite);
    if (bot->HasAura(LEO_WHISPER)) return false;

    if (LeoThreatCaster(bot, fight))
    {
        Unit* demon = LeotherasDemonTarget(fight);
        float const dist = LeoDistance(bot, demon);
        if (warlockMelee)
            return dist > LeoP::WARLOCK_MELEE_REACH + 1.0f || !bot->IsWithinLOSInMap(demon);
        // Split: keep the Shadow's Chaos Blast (8 yd around this warlock) away from the humanoid fight.
        if (fight.phase == LeoPhase::Split && fight.boss && LeoDistance(bot, fight.boss) < LeoP::SPLIT_TANK_GAP - 2.0f)
            return true;
        return dist < 17.0f || dist > 29.0f || !bot->IsWithinLOSInMap(demon);
    }
    // Before 2026-12-03 (tenth pass): `bot == fight.demonTank` here and in the three checks below.
    if (LeoPairActive(fight, bot) && fight.phase == LeoPhase::Split && fight.boss &&
        LeoDistance(bot, fight.boss) < LeoP::SPLIT_TANK_GAP - 2.0f)
        return true;
    // 2026-11-28 (fourth pass): the warlock stands inside Searing Pain range before the transform
    // (Demon #1 of the 22:57 pull: 32.6 yd away, 8 s of walking before the first cast).
    if (LeoPairMember(fight, bot) && bot->getClass() == CLASS_WARLOCK && fight.boss &&
        LeoDemonSoon(ai, fight, LeoP::WARLOCK_STAGE_MS))
    {
        float const dist = LeoDistance(bot, fight.boss);
        if (dist < LeoP::WARLOCK_MIN || dist > LeoP::WARLOCK_MAX + 1.5f || !bot->IsWithinLOSInMap(fight.boss))
            return true;
    }
    if (!LeoSupport(ai) && bot != LeoHumanoidTank(bot, fight) && !LeoPairActive(fight, bot))
        return fight.phase == LeoPhase::Humanoid && !fight.whirlwind && fight.boss &&
            LeotherasWhirlwindSoon(ai, fight) && LeoDistance(bot, fight.boss) < 16.0f;
    if (!LeoSupport(ai) || bot == fight.mainTank || LeoPairActive(fight, bot)) return false;
    // Before 2026-11-28 (fourth pass): 4 yd in Demon form; healers bunched around the warlock and
    // the first Whirlwind after the transform hit four of them at once (23:02:17-19).
    float const clusterGap = 5.5f;
    auto checkPeerCrowding = [&]()
    {
        auto const state = ai->GetAiObjectContext()->GetValue<LeotherasState>("leotheras state")->Get();
        if (state.lastSpread && WorldTimer::getMSTimeDiff(state.lastSpread, WorldTimer::getMSTime()) < 4000u)
            return false;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || member == fight.mainTank || LeoPairActive(fight, member) ||
                !LeoReadyPlayer(bot, member))
                continue;
            PlayerbotAI* memberAi = member->GetPlayerbotAI();
            if (!PlayerbotAI::IsHeal(member) && !(memberAi && memberAi->IsRanged(member)))
                continue;
            if (LeoDistance(bot, member) < clusterGap)
                return true;
        }
        return false;
    };
    if (PlayerbotAI::IsHeal(bot))
    {
        if (Player* tank = LeoActiveHealTank(bot, fight))
            if (LeoDistance(bot, tank) > 34.0f || !bot->IsWithinLOSInMap(tank)) return true;
        float const bossDist = LeoDistance(bot, fight.boss);
        float const minBossDist = (fight.phase == LeoPhase::Humanoid || fight.phase == LeoPhase::Transition) ? 20.0f : 15.0f;
        if (bossDist < minBossDist) return true;
        return checkPeerCrowding();
    }
    float const dist = LeoDistance(bot, fight.boss);
    float const minBossDist = (fight.phase == LeoPhase::Humanoid || fight.phase == LeoPhase::Transition) ? 20.0f : 16.0f;
    // Before 2026-11-28 (fourth pass): `dist > 33.5f`; 30 yd spells left casters idle 35-56 % of Humanoid.
    float const maxBossDist = LeoP::RangedMax(bot->getClass() == CLASS_HUNTER) + 1.0f;
    if (dist < minBossDist || dist > maxBossDist || !bot->IsWithinLOSInMap(fight.boss)) return true;
    return checkPeerCrowding();
}

namespace
{
    bool LeoValidSpot(Player* bot, float x, float y, float& z)
    {
        if (x <= 292.0f || x >= 409.0f || y <= -524.0f || y >= -301.0f ||
            std::hypot(x - LEO_X, y - LEO_Y) > 65.0f) return false;
        z = bot->GetTerrain()->GetHeightStatic(x, y, LEO_Z + 5.0f, true, 14.0f);
        return z > INVALID_HEIGHT && std::abs(z - LEO_Z) <= 6.0f && !bot->GetTerrain()->IsSwimmable(x, y, z);
    }

    // Whirlwind escape (2026-11-28 fourth pass). Before: candidates 10-28 yd away scored by distance
    // from him (goal 28 yd), so bots ran along his path and 30-60 yd out. Now a bystander takes the
    // shortest way out of his circle and his path (sideways to his run) and stays spread and in
    // reach; a chased bot cannot outrun him and only moves away from allies.
    bool LeoWhirlwindRoute(PlayerbotAI* ai, Serpentshrine::LeotherasEncounter const& fight, std::vector<G3D::Vector3>& route)
    {
        Player* bot = ai->GetBot();
        Unit* boss = fight.boss;
        if (!boss) return false;
        float sx, sy, sz;
        bot->GetPosition(sx, sy, sz);
        bool const chased = LeoWhirlwindChased(bot, fight);
        bool const mainTank = LeoTankRadii(bot, fight);
        float const bx = boss->GetPositionX(), by = boss->GetPositionY();
        Unit* victim = boss->GetVictim();
        bool const hasVictim = victim && victim != bot;
        float const vx = hasVictim ? victim->GetPositionX() : 0.0f, vy = hasVictim ? victim->GetPositionY() : 0.0f;
        float const nearR = LeoP::NearRadius(mainTank), corridorR = LeoP::CorridorRadius(mainTank);
        float const startBoss = std::hypot(sx - bx, sy - by);
        float const startCorridor = LeoP::CorridorDistance(sx, sy, bx, by, hasVictim, vx, vy);
        float const startAlly = LeoNearestAlly(bot, sx, sy);
        std::vector<Unit*> const chaos = LeoChaosCenters(fight, bot);
        bool const healer = PlayerbotAI::IsHeal(bot);
        bool const ranged = healer || (ai->IsRanged(bot) && !PlayerbotAI::IsTank(bot));
        float const keepRange = healer ? 34.0f : LeoP::RangedMax(bot->getClass() == CLASS_HUNTER);

        auto spotSafe = [&](float x, float y)
        {
            for (Unit* c : chaos)
            {
                float const d = std::hypot(x - c->GetPositionX(), y - c->GetPositionY());
                if (d + 0.2f < std::min(LeoDistance(bot, c), CHAOS_BLAST_GOAL)) return false;
            }
            if (chased)
                return std::hypot(x - bx, y - by) + 1.0f >= std::min(startBoss, nearR);
            return !LeoP::WhirlwindUnsafe(x, y, bx, by, hasVictim, vx, vy,
                nearR + LeoP::WW_GOAL_MARGIN, corridorR + LeoP::WW_GOAL_MARGIN);
        };

        struct Spot { float x, y, z, score; };
        std::vector<Spot> spots;
        for (float radius : {5.0f, 9.0f, 13.0f, 18.0f, 24.0f})
            for (unsigned i = 0; i < 16; ++i)
            {
                float const angle = i * M_PI_F / 8.0f;
                float const x = sx + radius * std::cos(angle), y = sy + radius * std::sin(angle);
                float z = 0.0f;
                if (!LeoValidSpot(bot, x, y, z) || !spotSafe(x, y)) continue;
                float score = -radius;
                float const ally = LeoNearestAlly(bot, x, y);
                if (chased)
                {
                    if (ally < startAlly + LeoP::WW_CHASED_GAIN) continue;
                    score += 2.5f * std::min(ally, 25.0f);
                }
                else
                {
                    // Spread so his next dash finds one player; ranged and healers stay in reach.
                    score -= 1.5f * std::max(0.0f, LeoP::SUPPORT_GAP - ally);
                    if (ranged)
                        score -= std::max(0.0f, std::hypot(x - bx, y - by) - keepRange);
                }
                spots.push_back({x, y, z, score});
            }
        std::stable_sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });

        // Never deeper into his circle or his path than where the bot started.
        auto pathSafe = [&](G3D::Vector3 from, std::vector<G3D::Vector3> const& points)
        {
            for (auto const& to : points)
            {
                unsigned const count = std::max(1u, unsigned(std::ceil((to - from).length() / 2.0f)));
                for (unsigned step = 1; step <= count; ++step)
                {
                    auto const p = from + (to - from) * (float(step) / count);
                    if (std::hypot(p.x - bx, p.y - by) + 0.35f < std::min(startBoss, nearR)) return false;
                    if (!chased && hasVictim &&
                        LeoP::CorridorDistance(p.x, p.y, bx, by, true, vx, vy) + 0.35f < std::min(startCorridor, corridorR))
                        return false;
                }
                from = to;
            }
            return true;
        };
        G3D::Vector3 const start(sx, sy, sz);
        PathFinder path(bot);
        for (Spot const& spot : spots)
        {
            if (!path.calculate(spot.x, spot.y, spot.z) || path.getPath().size() < 2 || !(path.getPathType() & PATHFIND_NORMAL) ||
                (path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH))) continue;
            std::vector<G3D::Vector3> const points(path.getPath().begin(), path.getPath().end());
            if (!pathSafe(start, points)) continue;
            route = points;
            return true;
        }
        size_t checked = 0;
        for (Spot const& spot : spots)
        {
            if (++checked > 16) break;
            G3D::Vector3 const goal(spot.x, spot.y, spot.z);
            if (!bot->IsWithinLOS(spot.x, spot.y, spot.z + 1.5f) || !pathSafe(start, {goal})) continue;
            route = {start, goal};
            return true;
        }
        return false;
    }
}

namespace
{
    bool LeoWhirlwindShadowRoute(PlayerbotAI* ai, Serpentshrine::LeotherasEncounter const& fight, std::vector<G3D::Vector3>& route)
    {
        Player* bot = ai->GetBot();
        Unit* boss = fight.boss;
        float sx, sy, sz;
        bot->GetPosition(sx, sy, sz);
        float const bx = boss->GetPositionX(), by = boss->GetPositionY();
        struct Spot { float x, y, z, score; };
        std::vector<Spot> spots;
        // Before 2026-12-03 (fourteenth pass): only the 19.5/22.5 yd ring.
        // for (float radius : {LeoP::WW_SHADOW_IN, LeoP::WW_SHADOW_OUT})
        //     for (unsigned i = 0; i < 16; ++i)
        //     {
        //         float const angle = i * M_PI_F / 8.0f;
        //         float const x = bx + radius * std::cos(angle), y = by + radius * std::sin(angle);
        //         float z = 0.0f;
        //         if (!LeoValidSpot(bot, x, y, z) || LeoWhirlwindUnsafeAt(bot, fight, x, y, LeoP::WW_GOAL_MARGIN)) continue;
        //         spots.push_back({x, y, z, -std::hypot(x - sx, y - sy)});
        //     }
        // Now the pickup tank first tries the 14.5/16 yd close-in ring for the last seconds of Whirlwind (in sight of
        // him, 1 yd goal margin), then falls back to the shadow ring.
        auto addRing = [&](float in, float out, float margin, bool needSight)
        {
            for (float radius : {in, out})
                for (unsigned i = 0; i < 16; ++i)
                {
                    float const angle = i * M_PI_F / 8.0f;
                    float const x = bx + radius * std::cos(angle), y = by + radius * std::sin(angle);
                    float z = 0.0f;
                    if (!LeoValidSpot(bot, x, y, z) || LeoWhirlwindUnsafeAt(bot, fight, x, y, margin)) continue;
                    if (needSight && !bot->GetMap()->IsInLineOfSight(x, y, z + 1.6f, bx, by,
                        boss->GetPositionZ() + 1.6f, true)) continue;
                    spots.push_back({x, y, z, -std::hypot(x - sx, y - sy)});
                }
        };
        bool const closeIn = LeoWhirlwindCloseIn(bot, fight);
        if (closeIn)
            addRing(LeoP::WW_CLOSE_IN, LeoP::WW_CLOSE_IN_OUT, LeoP::WW_CLOSE_IN_MARGIN, true);
        if (spots.empty())
            addRing(LeoP::WW_SHADOW_IN, LeoP::WW_SHADOW_OUT, LeoP::WW_GOAL_MARGIN, false);
        std::stable_sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
        G3D::Vector3 const start(sx, sy, sz);
        auto pathSafe = [&](std::vector<G3D::Vector3> const& points)
        {
            G3D::Vector3 from = start;
            for (auto const& to : points)
            {
                unsigned const count = std::max(1u, unsigned(std::ceil((to - from).length() / 2.0f)));
                for (unsigned step = 1; step <= count; ++step)
                {
                    auto const p = from + (to - from) * (float(step) / count);
                    if (LeoWhirlwindUnsafeAt(bot, fight, p.x, p.y, 0.0f)) return false;
                }
                from = to;
            }
            return true;
        };
        PathFinder path(bot);
        for (Spot const& spot : spots)
        {
            if (!path.calculate(spot.x, spot.y, spot.z) || path.getPath().size() < 2 || !(path.getPathType() & PATHFIND_NORMAL) ||
                (path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH))) continue;
            std::vector<G3D::Vector3> const points(path.getPath().begin(), path.getPath().end());
            if (!pathSafe(points)) continue;
            route = points;
            if (closeIn)
                GroupBotTrace::LogReason(ai, "leotheras", "ww_close_in", boss,
                    "left_ms=" + std::to_string(LeoWhirlwindLeftMs(fight)) + ";dist=" +
                    std::to_string(int(LeoDistance(bot, boss))) + ";goal=" + std::to_string(int(std::hypot(spot.x - bx, spot.y - by))));
            return true;
        }
        return false;
    }
}

bool Serpentshrine::LeotherasWhirlwindShadow(PlayerbotAI* ai, LeotherasEncounter const& fight)
{
    return ai && LeoWhirlwindShadowNeeded(ai->GetBot(), fight);
}

bool Serpentshrine::LeotherasWhirlwindGoalSafe(PlayerbotAI* ai, LeotherasEncounter const& fight, float x, float y)
{
    Player* bot = ai->GetBot();
    if (!fight.whirlwind || !fight.boss || LeoWhirlwindChased(bot, fight)) return true;
    return !LeoWhirlwindUnsafeAt(bot, fight, x, y, 1.0f);
}

bool Serpentshrine::FindLeotherasPath(PlayerbotAI* ai, LeotherasEncounter const& fight, std::vector<G3D::Vector3>& route, bool urgent)
{
    Player* bot = ai->GetBot();
    float sx, sy, sz;
    bot->GetPosition(sx, sy, sz);
    if (urgent && fight.whirlwind && fight.boss && LeoWhirlwindDanger(bot, fight))
        return LeoWhirlwindRoute(ai, fight, route);
    if (urgent && LeoWhirlwindShadowNeeded(bot, fight))
        return LeoWhirlwindShadowRoute(ai, fight, route);

    auto validSpot = [&](float x, float y, float& z) -> bool
    {
        if (x <= 292.0f || x >= 409.0f || y <= -524.0f || y >= -301.0f ||
            std::hypot(x - LEO_X, y - LEO_Y) > 65.0f) return false;
        z = bot->GetTerrain()->GetHeightStatic(x, y, LEO_Z + 5.0f, true, 14.0f);
        return z > INVALID_HEIGHT && std::abs(z - LEO_Z) <= 6.0f && !bot->GetTerrain()->IsSwimmable(x, y, z);
    };
    auto sight = [&](Unit* unit, float x, float y, float z)
    {
        return bot->GetMap()->IsInLineOfSight(x, y, z + 1.6f, unit->GetPositionX(),
            unit->GetPositionY(), unit->GetPositionZ() + 1.6f, true);
    };
    auto distance = [](Unit* unit, float x, float y)
    {
        return std::hypot(x - unit->GetPositionX(), y - unit->GetPositionY());
    };

    // Offtank Spellbinder separation during Banish phase: walk the held binder to the fixed station.
    if (fight.phase == LeoPhase::Banish && !urgent && PlayerbotAI::IsTank(bot) && fight.mainTank)
    {
        float x, y, z;
        if (!LeoBanishStation(bot, fight, x, y, z)) return false;
        PathFinder path(bot);
        if (path.calculate(x, y, z) && path.getPath().size() >= 2 && (path.getPathType() & PATHFIND_NORMAL) &&
            !(path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH)))
        {
            route.assign(path.getPath().begin(), path.getPath().end());
            return true;
        }
        if (bot->IsWithinLOS(x, y, z + 1.5f))
        {
            route = {{sx, sy, sz}, {x, y, z}};
            return true;
        }
        return false;
    }

    struct Hazard { float hx, hy, radius, start; };
    std::vector<Hazard> hazards;
    auto addHazardPoint = [&](float hx, float hy, float radius)
    {
        hazards.push_back({hx, hy, radius, std::hypot(sx - hx, sy - hy)});
    };
    auto addHazard = [&](Unit* center, float radius)
    {
        addHazardPoint(center->GetPositionX(), center->GetPositionY(), radius);
    };
    if (fight.phase == LeoPhase::Banish)
    {
        for (Unit* b : fight.binders) addHazard(b, BANISH_RANGED_MIN);
        if (fight.binders.empty() && fight.binder) addHazard(fight.binder, BANISH_RANGED_MIN);
    }
    else
    {
        // Before 2026-11-28 (fourth pass): Whirlwind circles of 28 yd (21 yd main tank) plus a predicted
        // point; urgent Whirlwind moves now return from LeoWhirlwindRoute above. A non-urgent move during
        // Whirlwind (Split chaos splash) still keeps out of his circle.
        if (fight.whirlwind && fight.boss)
            addHazard(fight.boss, LeoP::NearRadius(LeoTankRadii(bot, fight)) + LeoP::WW_GOAL_MARGIN);
        // Before 2026-12-03 (eleventh pass): any hunter with its demon inside 8.5 yd, slowed or not.
        // bool const hunterDemonHazard = urgent && !fight.whirlwind && bot->getClass() == CLASS_HUNTER &&
        //     fight.innerDemon && LeoDistance(bot, fight.innerDemon) < 8.5f;
        bool const hunterDemonHazard = urgent && LeoHunterDemonKite(ai, bot, fight);
        if (hunterDemonHazard)
            addHazard(fight.innerDemon, 18.0f);
        if (!LeoWarlockMeleePickup(bot, fight))
            for (Unit* center : LeoChaosCenters(fight, bot)) addHazard(center, CHAOS_BLAST_GOAL);
        if (LeoPairActive(fight, bot) && fight.phase == LeoPhase::Split && fight.boss)
            addHazard(fight.boss, LeoP::SPLIT_TANK_GAP);
    }
    for (auto const& guid : ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get())
        if (Unit* unit = Resolve(ai, guid); unit && unit != fight.boss && unit != fight.shadow &&
            unit->GetEntry() != INNER_DEMON && unit->GetEntry() != NPC_GREYHEART_SPELLBINDER &&
            IsUnpulledHostileForApproach(bot, unit, nullptr))
            addHazard(unit, unit->GetAttackDistance(bot) + 3.0f);

    bool const kiteToTank = urgent && LeoKiteToTankNeeded(bot, fight);
    // Before 2026-12-03 (eleventh pass): any hunter with its demon inside 8.5 yd, slowed or not.
    // bool const hunterDemonEscape = urgent && !fight.whirlwind && bot->getClass() == CLASS_HUNTER &&
    //     fight.innerDemon && LeoDistance(bot, fight.innerDemon) < 8.5f;
    bool const hunterDemonEscape = urgent && LeoHunterDemonKite(ai, bot, fight);
    bool const caster = LeoThreatCaster(bot, fight);
    // 2026-11-28 (fourth pass): the warlock walks inside Searing Pain range before the transform.
    // 2026-12-03 (tenth pass): both warlocks of the pair prestage (was `bot == fight.demonTank`).
    bool const prestage = !urgent && !caster && LeoPairMember(fight, bot) && bot->getClass() == CLASS_WARLOCK &&
        fight.boss && LeoDemonSoon(ai, fight, LeoP::WARLOCK_STAGE_MS);
    bool const casterLike = caster || prestage;
    bool const support = LeoSupport(ai) && bot != fight.mainTank && !LeoPairActive(fight, bot);
    bool const hunter = bot->getClass() == CLASS_HUNTER;
    bool const preWwOut = !urgent && fight.phase == LeoPhase::Humanoid && !fight.whirlwind && fight.boss &&
        LeotherasWhirlwindSoon(ai, fight) && bot != LeoHumanoidTank(bot, fight) && !LeoPairActive(fight, bot) && !LeoSupport(ai);
    Player* const kiteTank = kiteToTank ? LeoKiteTank(bot, fight) : nullptr;
    float const prefAngle = (support && !urgent && !caster) ? LeoSupportRingAngle(bot, fight) : 0.0f;
    // Before 2026-11-28 (fourth pass) the support rings were centred on the room (LEO_X, LEO_Y) at 29-32 yd
    // (ranged): 35-56 % of Humanoid out of 30 yd spell range. They now centre on the boss.
    float const ringX = fight.boss ? fight.boss->GetPositionX() : LEO_X;
    float const ringY = fight.boss ? fight.boss->GetPositionY() : LEO_Y;
    Unit* wwVictim = (urgent && fight.whirlwind && fight.boss) ? fight.boss->GetVictim() : nullptr;
    bool const iAmWwChased = wwVictim && wwVictim == bot;
    Unit* anchor = nullptr;
    if (fight.phase == LeoPhase::Banish)
        anchor = PlayerbotAI::IsHeal(bot) ? static_cast<Unit*>(fight.mainTank) : fight.binder;
    else if (casterLike)
        anchor = caster ? LeotherasDemonTarget(fight) : fight.boss;
    else if (PlayerbotAI::IsHeal(bot))
        anchor = LeoActiveHealTank(bot, fight);
    else
        anchor = fight.boss;
    if (!anchor) anchor = fight.boss;

    auto isSupportPeer = [&](Player* member)
    {
        if (!member || member == bot || member == fight.mainTank || LeoPairActive(fight, member) || !LeoReadyPlayer(bot, member))
            return false;
        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        return PlayerbotAI::IsHeal(member) || (memberAi && memberAi->IsRanged(member));
    };
    float currentMinPeer = 999.0f;
    bool pureUnclump = false;
    if (!urgent && support && fight.phase != LeoPhase::Banish && fight.phase != LeoPhase::Demon && fight.phase != LeoPhase::Split)
    {
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource(); isSupportPeer(member))
                currentMinPeer = std::min(currentMinPeer, distance(member, sx, sy));
        bool hazardViolation = false;
        for (Hazard const& h : hazards)
            if (h.start < h.radius) { hazardViolation = true; break; }
        float const minBossDist = (fight.phase == LeoPhase::Humanoid || fight.phase == LeoPhase::Transition) ? 20.0f : 15.0f;
        bool const bossOk = !fight.boss || distance(fight.boss, sx, sy) >= minBossDist;
        bool const anchorOk = !anchor || (sight(anchor, sx, sy, sz) &&
            distance(anchor, sx, sy) <= (PlayerbotAI::IsHeal(bot) ? 33.5f : LeoP::RangedMax(hunter) + 1.0f) &&
            (PlayerbotAI::IsHeal(bot) || distance(anchor, sx, sy) >= 20.5f));
        pureUnclump = !hazardViolation && bossOk && anchorOk;
    }

    struct Spot { float x, y, z, score; };
    std::vector<Spot> spots;
    auto consider = [&](float x, float y)
    {
        float z = 0.0f;
        if (!validSpot(x, y, z)) return;
        float const travel = std::hypot(x - sx, y - sy);
        if (travel < 2.0f) return;
        if (kiteToTank && kiteTank)
        {
            float const dTank = distance(kiteTank, x, y);
            if (dTank > 6.5f) return;
            for (Hazard const& hazard : hazards)
                if (std::hypot(x - hazard.hx, y - hazard.hy) + 0.2f < std::min(hazard.radius, hazard.start)) return;
            spots.push_back({x, y, z, 30.0f - 4.0f * dTank - travel});
            return;
        }
        float const range = anchor ? distance(anchor, x, y) : 25.0f;
        if (!urgent)
        {
            if (fight.phase == LeoPhase::Banish)
            {
                bool const isHeal = PlayerbotAI::IsHeal(bot);
                if (isHeal && fight.mainTank && (distance(fight.mainTank, x, y) > 35.0f || !sight(fight.mainTank, x, y, z)))
                    return;
                if (!isHeal && anchor && (range > 34.5f || !sight(anchor, x, y, z))) return;
            }
            else
            {
                if (preWwOut && fight.boss && (distance(fight.boss, x, y) < 17.0f || distance(fight.boss, x, y) > 23.0f)) return;
                if (caster && (range < 19.0f || range > 28.0f)) return;
                if (prestage && (range < LeoP::WARLOCK_MIN + 2.0f || range > LeoP::WARLOCK_MAX)) return;
                if (support && !PlayerbotAI::IsHeal(bot) &&
                    (range < LeoP::RANGED_MIN || range > LeoP::RangedMax(hunter) + 0.5f)) return;
                if (PlayerbotAI::IsHeal(bot) && anchor && (range > 33.0f || !sight(anchor, x, y, z))) return;
                if (anchor && !sight(anchor, x, y, z)) return;
            }
        }
        float gain = 0.0f;
        for (Hazard const& hazard : hazards)
        {
            float const d = std::hypot(x - hazard.hx, y - hazard.hy);
            if (d + 0.2f < std::min(hazard.radius, hazard.start)) return;
            if (hazard.start < hazard.radius) gain += std::min(d, hazard.radius + 3.0f) - hazard.start;
        }
        if (urgent && gain < 1.5f) return;
        if (pureUnclump)
        {
            float spotMinPeer = 999.0f;
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->getSource(); isSupportPeer(member))
                    spotMinPeer = std::min(spotMinPeer, distance(member, x, y));
            if (spotMinPeer < std::min(7.5f, currentMinPeer + 2.5f))
                return;
        }
        float score = 6.0f * gain - travel;
        if (urgent && fight.whirlwind && fight.boss)
        {
            if (iAmWwChased)
            {
                for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* member = ref->getSource();
                    if (member != bot && LeoReadyPlayer(bot, member))
                        score -= std::max(0.0f, 14.0f - distance(member, x, y)) * 2.5f;
                }
            }
            else if (wwVictim && wwVictim != fight.boss)
            {
                float const dVictim = distance(wwVictim, x, y);
                float const midX = 0.5f * (fight.boss->GetPositionX() + wwVictim->GetPositionX());
                float const midY = 0.5f * (fight.boss->GetPositionY() + wwVictim->GetPositionY());
                float const dCorridor = std::min(dVictim, std::hypot(x - midX, y - midY));
                score -= std::max(0.0f, 12.0f - dCorridor) * 2.5f;
            }
        }
        if (support || casterLike)
        {
            if (support && !urgent && !caster && fight.phase != LeoPhase::Demon && fight.phase != LeoPhase::Split)
            {
                bool const roomRing = fight.phase == LeoPhase::Banish;
                float const spotAngle = std::atan2(y - (roomRing ? LEO_Y : ringY), x - (roomRing ? LEO_X : ringX));
                score += 14.0f * std::cos(spotAngle - prefAngle);
            }
            // Before 2026-11-28 (fourth pass): 7 yd in Demon/Split (wideRing only in Banish/Humanoid/Transition).
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (member == bot || !LeoReadyPlayer(bot, member)) continue;
                float const gap = distance(member, x, y);
                float const desiredGap = casterLike ? CHAOS_BLAST_GOAL : LeoP::SUPPORT_GAP;
                score -= std::max(0.0f, desiredGap - gap) * (casterLike ? 2.0f : 1.5f);
            }
        }
        if (PlayerbotAI::IsHeal(bot) && fight.phase != LeoPhase::Banish)
        {
            if (fight.phase == LeoPhase::Demon || fight.phase == LeoPhase::Split)
            {
                if (Player* holder = LeoPairHolder(fight); holder && (distance(holder, x, y) > 34.0f || !sight(holder, x, y, z)))
                    score -= 24.0f;
            }
            if (fight.phase == LeoPhase::Humanoid || fight.phase == LeoPhase::Split)
            {
                if (fight.mainTank && (distance(fight.mainTank, x, y) > 35.0f || !sight(fight.mainTank, x, y, z)))
                    score -= 18.0f;
            }
        }
        spots.push_back({x, y, z, score});
    };

    if (kiteToTank && kiteTank)
    {
        for (float radius : {2.5f, 4.5f, 6.0f})
            for (unsigned i = 0; i < 8; ++i)
            {
                float const angle = i * M_PI_F / 4.0f;
                consider(kiteTank->GetPositionX() + radius * std::cos(angle),
                    kiteTank->GetPositionY() + radius * std::sin(angle));
            }
    }
    else if (!urgent && LeoWarlockMeleePickup(bot, fight))
    {
        Unit* demon = LeotherasDemonTarget(fight);
        for (unsigned i = 0; i < 12; ++i)
        {
            float const angle = i * M_PI_F / 6.0f;
            float const x = demon->GetPositionX() + 2.5f * std::cos(angle), y = demon->GetPositionY() + 2.5f * std::sin(angle);
            float z = 0.0f;
            if (validSpot(x, y, z) && sight(demon, x, y, z))
                spots.push_back({x, y, z, -std::hypot(x - sx, y - sy)});
        }
    }
    else if (urgent)
    {
        for (float radius : {10.0f, 16.0f, 22.0f, 28.0f})
            for (unsigned i = 0; i < 16; ++i)
            {
                float const angle = i * M_PI_F / 8.0f;
                consider(sx + radius * std::cos(angle), sy + radius * std::sin(angle));
            }
        if (hunterDemonEscape && fight.innerDemon)
        {
            float const away = std::atan2(sy - fight.innerDemon->GetPositionY(), sx - fight.innerDemon->GetPositionX());
            for (float r : {14.0f, 18.0f, 22.0f})
                for (float dAngle : {0.0f, 0.35f, -0.35f, 0.7f, -0.7f})
                    consider(sx + r * std::cos(away + dAngle), sy + r * std::sin(away + dAngle));
        }
        else if (fight.boss)
        {
            float const away = std::atan2(sy - fight.boss->GetPositionY(), sx - fight.boss->GetPositionX());
            for (float r : {18.0f, 22.0f, 26.0f})
                for (float dAngle : {0.0f, 0.35f, -0.35f})
                    consider(sx + r * std::cos(away + dAngle), sy + r * std::sin(away + dAngle));
        }
    }
    else if (preWwOut && fight.boss)
    {
        float const away = std::atan2(sy - fight.boss->GetPositionY(), sx - fight.boss->GetPositionX());
        for (float radius : {18.0f, 21.0f})
            for (float dAngle : {0.0f, 0.45f, -0.45f, 0.9f, -0.9f, 1.35f, -1.35f})
                consider(fight.boss->GetPositionX() + radius * std::cos(away + dAngle),
                    fight.boss->GetPositionY() + radius * std::sin(away + dAngle));
    }
    else if (support && fight.phase != LeoPhase::Demon && fight.phase != LeoPhase::Split)
    {
        if (fight.phase == LeoPhase::Banish)
        {
            for (float radius : {26.0f, 30.0f, 34.0f})
                for (unsigned i = 0; i < 24; ++i)
                {
                    float const angle = i * M_PI_F / 12.0f;
                    consider(LEO_X + radius * std::cos(angle), LEO_Y + radius * std::sin(angle));
                }
        }
        else
        {
            // Before 2026-11-28 (fourth pass): healers 23/26 yd, ranged 29/32 yd around (LEO_X, LEO_Y).
            float const radii[2] = {
                PlayerbotAI::IsHeal(bot) ? LeoP::HEALER_RING_IN : hunter ? LeoP::HUNTER_RING_IN : LeoP::RANGED_RING_IN,
                PlayerbotAI::IsHeal(bot) ? LeoP::HEALER_RING_OUT : hunter ? LeoP::HUNTER_RING_OUT : LeoP::RANGED_RING_OUT };
            for (float radius : radii)
                for (unsigned i = 0; i < 24; ++i)
                {
                    float const angle = i * M_PI_F / 12.0f;
                    consider(ringX + radius * std::cos(angle), ringY + radius * std::sin(angle));
                }
        }
    }
    else
    {
        std::initializer_list<float> radii = (fight.phase == LeoPhase::Banish) ?
            std::initializer_list<float>{23.0f, 27.0f, 31.0f} :
            (PlayerbotAI::IsHeal(bot) && fight.phase == LeoPhase::Demon) ?
                std::initializer_list<float>{16.0f, 22.0f, 28.0f} :
                std::initializer_list<float>{21.0f, 25.0f, 29.0f};
        for (float radius : radii)
            for (unsigned i = 0; i < 16; ++i)
            {
                float const angle = i * M_PI_F / 8.0f;
                consider(anchor->GetPositionX() + radius * std::cos(angle),
                    anchor->GetPositionY() + radius * std::sin(angle));
            }
    }

    std::stable_sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    PathFinder path(bot);
    for (Spot const& spot : spots)
    {
        if (!path.calculate(spot.x, spot.y, spot.z) || path.getPath().size() < 2 || !(path.getPathType() & PATHFIND_NORMAL) ||
            (path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH))) continue;
        bool safe = true;
        G3D::Vector3 from(sx, sy, sz);
        for (auto const& to : path.getPath())
        {
            unsigned const count = std::max(1u, unsigned(std::ceil((to - from).length() / 2.0f)));
            for (unsigned step = 1; step <= count && safe; ++step)
            {
                auto const p = from + (to - from) * (float(step) / count);
                for (Hazard const& hazard : hazards)
                    if (std::hypot(p.x - hazard.hx, p.y - hazard.hy) + 0.35f < std::min(hazard.start, hazard.radius))
                    {
                        safe = false;
                        break;
                    }
            }
            if (!safe) break;
            from = to;
        }
        if (!safe) continue;
        route.assign(path.getPath().begin(), path.getPath().end());
        return true;
    }

    if (urgent)
    {
        size_t checked = 0;
        for (Spot const& spot : spots)
        {
            if (++checked > 16) break;
            if (!bot->IsWithinLOS(spot.x, spot.y, spot.z + 1.5f)) continue;
            route = {{sx, sy, sz}, {spot.x, spot.y, spot.z}};
            return true;
        }
    }
    return false;
}

int Serpentshrine::LeotherasHealPriority(LeotherasEncounter const& fight, Unit const* target)
{
    if (fight.phase == LeoPhase::None || !target || !target->IsAlive() || target->HasAura(LEO_MADNESS)) return 0;
    float const hp = target->GetHealthPercent();
    if (hp < 35.0f && target->IsPlayer()) return 3;
    if (target->HasAura(37641))
    {
        if (hp < 50.0f) return 3;
        if (hp < 80.0f) return 2;
    }
    Unit* demon = LeotherasDemonTarget(fight);
    if (demon && demon->GetVictim() == target)
    {
        if (hp < 75.0f) return 3;
        if (hp < 95.0f) return 2;
    }
    if (target == fight.mainTank && hp < 70.0f) return 2;
    if ((target == fight.mainTank || target == fight.demonTank || target == fight.demonPartner || target->HasAura(LEO_WHISPER)) &&
        hp < 88.0f) return 1;
    return 0;
}

namespace
{
    bool LeoOtherMisdirectActive(Player* bot)
    {
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->getSource(); member && member != bot && member->IsAlive() && member->HasAura(34477))
                    return true;
        return false;
    }

    // The hunter that keeps Misdirection for the warlock's Demon pickup: the lowest-GUID bot hunter
    // in the room who knows it, while the elected demon tank is a Searing Pain warlock.
    Player* LeoReservedMisdirectHunter(Player* bot, Serpentshrine::LeotherasEncounter const& fight)
    {
        if (!fight.demonTank || fight.demonTank->getClass() != CLASS_WARLOCK || !bot->GetGroup()) return nullptr;
        Player* best = nullptr;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member->getClass() != CLASS_HUNTER || !member->GetPlayerbotAI() || member->isRealPlayer() ||
                !LeoReadyPlayer(bot, member) || !member->HasSpell(34477))
                continue;
            if (!best || member->GetObjectGuid() < best->GetObjectGuid())
                best = member;
        }
        return best;
    }
}

bool Serpentshrine::LeotherasMisdirectionReserved(PlayerbotAI* ai, Player* hunter)
{
    if (!ai || !hunter) return false;
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.phase != LeoPhase::Humanoid && fight.phase != LeoPhase::Split) return false;
    return LeoReservedMisdirectHunter(ai->GetBot(), fight) == hunter;
}

bool Serpentshrine::LeotherasMisdirection(PlayerbotAI* ai, Unit*& boss, Player*& tank)
{
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.phase == LeoPhase::None || fight.phase == LeoPhase::Banish) return false;
    boss = nullptr;
    tank = nullptr;
    Player* bot = ai->GetBot();
    if (bot->HasAura(LEO_WHISPER) || bot->HasAura(LEO_MADNESS)) return true;
    // 2026-11-28 (fourth pass): Demon form wipes threat and the warlock needed 11-42 s to take him back
    // (healers healed first, a human warrior out-damaged him). A hunter Misdirects its next three
    // shots onto the warlock right after the transform; Demon form starts every 120 s, the same as
    // Misdirection's cooldown.
    if (fight.phase == LeoPhase::Demon)
    {
        Player* demonTank = fight.demonTank;
        if (!fight.boss || !demonTank || demonTank == bot || !demonTank->IsAlive() || !LeoThreatCaster(demonTank, fight))
            return true;
        float const held = sServerFacade.GetThreatManager(fight.boss).getThreat(demonTank);
        if ((fight.boss->GetVictim() == demonTank && held >= LeoP::MISDIRECT_SECURED_THREAT) ||
            demonTank->HasAura(35079) || LeoOtherMisdirectActive(bot))
            return true;
        boss = fight.boss;
        tank = demonTank;
        return true;
    }
    if (fight.phase != LeoPhase::Humanoid && fight.phase != LeoPhase::Split) return true;
    // 2026-11-29 (fifth pass): feed whichever tank holds or is picking up the humanoid boss.
    Player* humanoidTank = LeoHumanoidTank(bot, fight);
    if (!fight.boss || !humanoidTank || humanoidTank == bot) return true;
    // The reserved hunter keeps Misdirection for the next Demon transform.
    if (LeoReservedMisdirectHunter(bot, fight) == bot) return true;

    // Pre-cast Misdirection right before Whirlwind ends so opening shots feed mainTank on pickup,
    // holding it through the middle of Whirlwind and Transition.
    if (fight.whirlwind)
    {
        SpellAuraHolder* ww = fight.boss->GetSpellAuraHolder(LEO_WHIRLWIND);
        if (!ww || ww->GetAuraDuration() > 3500)
            return true;
    }
    else
    {
        float const tankThreat = sServerFacade.GetThreatManager(fight.boss).getThreat(humanoidTank);
        if (fight.boss->GetVictim() == humanoidTank && tankThreat >= 3500.0f)
            return true;
    }

    // Stagger across hunters: skip while mainTank already holds Misdirection (35079) or another hunter has 34477.
    if (humanoidTank->HasAura(35079))
        return true;
    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member && member != bot && member->IsAlive() && member->HasAura(34477))
                return true;
        }
    }

    // After the split, redirected shots still go into the humanoid kill target.
    boss = fight.boss;
    tank = humanoidTank;
    return true;
}

bool Serpentshrine::LeotherasNoSalvation(Player* caster, Player* target)
{
    // Before 2026-11-29 (eighth pass): only inside 78 yd of his spot and only with an FR warlock already
    // detected. The raid buffed at (327,-362), ~91 yd out, before the FR kit was on, so Greater Blessing of
    // Salvation (25895) kept coming back after `.unaura`. Now: any Searing Pain warlock (every demon-tank
    // candidate) within 150 yd of Leotheras while he is not dead.
    if (!caster || !target || target->getClass() != CLASS_WARLOCK || !KnowsSearingPain(target) ||
        caster->GetMapId() != MAP_SERPENTSHRINE || !caster->IsWithinDist2d(LEO_X, LEO_Y, 150.0f))
        return false;
    auto* instance = dynamic_cast<ScriptedInstance*>(caster->GetInstanceData());
    return instance && instance->GetData(TYPE_LEOTHERAS_EVENT) != DONE;
}

bool Serpentshrine::LeotherasSalvationToRemove(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_WARLOCK || (!bot->HasAura(1038) && !bot->HasAura(25895))) return false;
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.phase == LeoPhase::None) return false;
    return LeoPairMember(fight, bot) || LeoFireResistWarlock(bot) || ChangeNonCombatStrategyAction::IsFireGearActive(ai);
}

bool Serpentshrine::LeotherasBlockProtection(PlayerbotAI* ai, Unit* target)
{
    if (!ai || !target || !target->IsPlayer() || ai->GetBot()->GetMapId() != MAP_SERPENTSHRINE) return false;
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.phase == LeoPhase::None) return false;
    // 2026-11-29 (seventh pass): paladins put Blessing of Protection on whoever the boss turned to after a
    // Whirlwind (6 casts, "protect party member"). Only a healer in real danger gets it now.
    return !PlayerbotAI::IsHeal(static_cast<Player*>(target)) || target->GetHealthPercent() >= 30.0f;
}

bool Serpentshrine::LeotherasHealUrgent(PlayerbotAI* ai, LeotherasEncounter const& fight)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || fight.phase == LeoPhase::None || !bot->GetGroup()) return false;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (member && LeoReadyPlayer(bot, member) && LeoDistance(bot, member) <= 38.0f &&
            LeotherasHealPriority(fight, member) >= LeoP::URGENT_HEAL_PRIORITY)
            return true;
    }
    return false;
}

Player* Serpentshrine::LeotherasHumanoidTank(PlayerbotAI* ai, LeotherasEncounter const& fight)
{
    return ai ? LeoHumanoidTank(ai->GetBot(), fight) : nullptr;
}

bool Serpentshrine::LeotherasHoldCombatState(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE || ai->IsRealPlayer() || !bot->IsAlive() || !bot->IsInCombat())
        return false;
    return GetLeotherasEncounter(ai).phase != LeoPhase::None;
}

bool Serpentshrine::LeotherasHealHold(PlayerbotAI* ai, LeotherasEncounter const& fight, Unit* target)
{
    if (!fight.boss || !target) return false;
    bool const demon = fight.phase == LeoPhase::Demon;
    if (!demon && (fight.phase != LeoPhase::Humanoid || fight.whirlwind)) return false;
    auto const state = ai->GetAiObjectContext()->GetValue<LeotherasState>("leotheras state")->Get();
    uint32 const now = WorldTimer::getMSTime();
    uint32 const wipe = demon ? state.demonSince : state.wwEndAt;
    uint32 const holdMs = demon ? LeoP::DEMON_WIPE_HEAL_HOLD_MS : LeoP::WHIRLWIND_WIPE_HEAL_HOLD_MS;
    bool const wipeRecent = wipe && WorldTimer::getMSTimeDiff(wipe, now) < holdMs;
    Player* tank = demon ? LeoPairHolder(fight) : LeoHumanoidTank(ai->GetBot(), fight);
    bool const tankHolds = tank && fight.boss->GetVictim() == tank &&
        sServerFacade.GetThreatManager(fight.boss).getThreat(tank) >= LEO_PICKUP_THREAT;
    return LeoP::HealHold(wipeRecent, tankHolds, LeotherasHealPriority(fight, target));
}

Unit* Serpentshrine::LeotherasTaunt(PlayerbotAI* ai, LeotherasEncounter const& fight, std::string& spell)
{
    Player* bot = ai->GetBot();
    Taunt const taunt = TauntOf(bot);
    if (!taunt.name || !fight.boss || !bot->IsSpellReady(taunt.id) || bot->IsCrowdControlled()) return nullptr;
    Unit* victim = fight.boss->GetVictim();
    Unit* target = taunt.onVictim ? victim : fight.boss;
    if (!target || !LeoMainTankTauntOk(bot, fight, target) || !ai->CanCastSpell(taunt.name, target, 0)) return nullptr;
    spell = taunt.name;
    return target;
}

bool Serpentshrine::LeotherasResurrectFirst(Player* bot, Player* dead)
{
    if (!bot || !dead || bot->GetMapId() != MAP_SERPENTSHRINE || !bot->IsWithinDist2d(LEO_X, LEO_Y, LEO_ROOM) ||
        dead->getClass() != CLASS_WARLOCK || !KnowsSearingPain(dead))
        return false;
    auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData());
    if (!instance || instance->GetData(TYPE_LEOTHERAS_EVENT) != IN_PROGRESS) return false;
    // A Fire Resistance kit (nc +firegear) marks the Demon tank even while dead.
    return dead->GetResistance(SPELL_SCHOOL_FIRE) >= 100;
}

// ---- Underbog Colossus (21251) & Rancid Mushroom (22250) SSC trash AoE -----
namespace
{
    constexpr uint32 NPC_UNDERBOG_COLOSSUS = 21251;
    constexpr uint32 NPC_RANCID_MUSHROOM   = 22250; // spawned by Serpentshrine Lurker (21863) Primer (38650 -> 38651); pops 38652 after 20 s
    constexpr uint32 SPELL_TOXIC_POOL      = 38718; // 25 yd PersistentAreaAura on death (10 s)
    constexpr uint32 SPELL_SPORE_CLOUD     = 38652; // 8 yd PersistentAreaAura (20 s) -> triggers 38653 stacking DoT every 3 s
    constexpr uint32 SPELL_ACID_GEYSER     = 38971; // 8 s channel -> Acid Spray 38973 (55 yd 71-deg cone)
    constexpr uint32 SPELL_SPORE_QUAKE     = 38976; // 8 s periodic -> Spore Quake Effect 38977 (30 yd AoE + knockdown)
    constexpr float  TOXIC_POOL_RADIUS     = 25.0f;
    constexpr float  SPORE_CLOUD_RADIUS    = 8.0f;  // SpellRadius.dbc id 14 = 8.0 yd
    constexpr float  ACID_CONE_RANGE       = 57.0f; // 55 yd + 2 yd margin
    constexpr float  ACID_CONE_HALF_ANGLE  = 0.785398f; // 45 deg (vs 35.5 deg actual half-angle)
    constexpr float  SPORE_QUAKE_RADIUS    = 32.5f; // 30 yd + 2.5 yd margin
    constexpr float  COLOSSUS_SCAN_RANGE   = 65.0f;
    constexpr float  COLOSSUS_OOC_RANGE    = 55.0f;
    constexpr float  COLOSSUS_OOC_MARGIN   = 22.0f;

    GruulPolicy::Point ColossusAt(WorldObject const* o) { return {o->GetPositionX(), o->GetPositionY()}; }

    float NormalizeAngleDiff(float diff)
    {
        while (diff > GruulPolicy::PI) diff -= 2.0f * GruulPolicy::PI;
        while (diff < -GruulPolicy::PI) diff += 2.0f * GruulPolicy::PI;
        return diff;
    }

    bool InAcidCone(ColossusAcidCone const& c, GruulPolicy::Point p)
    {
        GruulPolicy::Point const d = p - c.origin;
        float const dist = GruulPolicy::Length(d);
        if (dist > c.range) return false;
        if (dist < 0.5f) return true;
        return std::fabs(NormalizeAngleDiff(std::atan2(d.y, d.x) - c.facing)) <= c.halfAngle;
    }

    bool ColossusPointSafe(ColossusAoeState const& state, GruulPolicy::Point p)
    {
        if (!GruulPolicy::Safe(state.toxicPools, p)) return false;
        if (!GruulPolicy::Safe(state.sporeClouds, p)) return false;
        if (!GruulPolicy::Safe(state.sporeQuakes, p)) return false;
        for (ColossusAcidCone const& c : state.acidCones)
            if (InAcidCone(c, p)) return false;
        return true;
    }

    bool ColossusFloor(Player* bot, GruulPolicy::Point goal, float& z)
    {
        z = bot->GetMap()->GetHeight(goal.x, goal.y, bot->GetPositionZ() + 4.0f);
        if (z <= INVALID_HEIGHT || !std::isfinite(z) || std::fabs(z - bot->GetPositionZ()) >= 10.0f)
            return false;
        // SSC bridges sit over Frenzy-infested water: never jump into swimmable water.
        if (bot->GetTerrain()->IsSwimmable(goal.x, goal.y, z))
            return false;
        return true;
    }

    std::vector<Unit*> CollectColossusOocHostiles(Player* bot)
    {
        std::vector<Unit*> ooc;
        if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE) return ooc;
        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, COLOSSUS_OOC_RANGE);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, COLOSSUS_OOC_RANGE);
        for (Unit* u : nearby)
        {
            if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature()) continue;
            Creature const* c = static_cast<Creature const*>(u);
            if (c->IsTotem() || (c->GetCreatureInfo() && c->IsCivilian())) continue;
            if (u->GetMap() != bot->GetMap() || u->IsInCombat() || u->HasCharmer() || u->IsControlledByPlayer()) continue;
            if (u->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE | UNIT_FLAG_IMMUNE_TO_PLAYER)) continue;
            if (!bot->CanAttack(u)) continue;
            ooc.push_back(u);
        }
        return ooc;
    }

    bool ColossusTooCloseToOoc(Player* bot, std::vector<Unit*> const& ooc, GruulPolicy::Point p)
    {
        for (Unit* u : ooc)
        {
            float const curD = sServerFacade.GetDistance2d(bot, u);
            float const candD = std::hypot(u->GetPositionX() - p.x, u->GetPositionY() - p.y);
            float const safeFloor = std::min(COLOSSUS_OOC_MARGIN, curD + 0.5f);
            if (candD < safeFloor) return true;
        }
        return false;
    }

    ColossusAoeState RefreshColossusAoeState(PlayerbotAI* ai)
    {
        auto value = ai->GetAiObjectContext()->GetValue<ColossusAoeState>("colossus aoe state");
        ColossusAoeState state = value->Get();
        Player* bot = ai->GetBot();
        if (!bot || !bot->IsInWorld() || !bot->IsAlive() || bot->GetMapId() != MAP_SERPENTSHRINE)
        {
            if (state.scanned || state.moving) value->Reset();
            return {};
        }
        uint32 const now = WorldTimer::getMSTime();
        auto const here = ColossusAt(bot);
        if (!state.scanned || uint32(now - state.scanned) >= 200)
        {
            state.scanned = now;
            state.toxicPools.clear();
            state.sporeClouds.clear();
            state.sporeQuakes.clear();
            state.acidCones.clear();
            bool const wasGeyserTarget = state.geyserTarget;
            state.geyserTarget = false;
            state.colossusNear = false;

            // 1) Toxic Pool (38718, 10 s) and Rancid Mushroom Spore Cloud (38652, 20 s) DynamicObjects.
            struct SscGroundHazardCheck
            {
                bool operator()(DynamicObject* d) const
                {
                    if (!d || !d->IsInWorld() || !d->GetDuration()) return false;
                    uint32 const spellId = d->GetSpellId();
                    return spellId == SPELL_TOXIC_POOL || spellId == SPELL_SPORE_CLOUD;
                }
            } poolCheck;
            DynamicObjectList pools;
            MaNGOS::DynamicObjectListSearcher<SscGroundHazardCheck> poolSearcher(pools, poolCheck);
            Cell::VisitAllObjects(bot, poolSearcher, COLOSSUS_SCAN_RANGE);
            for (DynamicObject* d : pools)
            {
                if (std::fabs(d->GetPositionZ() - bot->GetPositionZ()) >= 12.0f) continue;
                if (d->GetSpellId() == SPELL_TOXIC_POOL)
                    state.toxicPools.push_back({ColossusAt(d), std::max(TOXIC_POOL_RADIUS, d->GetRadius()) + GruulPolicy::CAVE_MARGIN});
                else
                    state.sporeClouds.push_back({ColossusAt(d), std::max(SPORE_CLOUD_RADIUS, d->GetRadius()) + GruulPolicy::CAVE_MARGIN});
            }
            if (!state.toxicPools.empty())
                GruulPolicy::ActorFields(state.toxicPools, here, bot->GetCombatReach(), bot->HasAura(SPELL_TOXIC_POOL));

            // 1b) Live Rancid Mushrooms (22250): passive stationary mushrooms that grow and pop
            // Spore Cloud (38652, 8 yd) after 20 s. Step clear before the burst and DoT stacks land.
            std::list<Unit*> mushrooms;
            MaNGOS::AllCreaturesOfEntryInRangeCheck mushCheck(bot, NPC_RANCID_MUSHROOM, COLOSSUS_SCAN_RANGE);
            MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> mushSearcher(mushrooms, mushCheck);
            Cell::VisitAllObjects(bot, mushSearcher, COLOSSUS_SCAN_RANGE);
            for (Unit* u : mushrooms)
            {
                if (!u || !u->IsInWorld() || !u->IsAlive()) continue;
                if (std::fabs(u->GetPositionZ() - bot->GetPositionZ()) >= 12.0f) continue;
                state.sporeClouds.push_back({ColossusAt(u), SPORE_CLOUD_RADIUS + GruulPolicy::CAVE_MARGIN});
            }
            if (!state.sporeClouds.empty())
                GruulPolicy::ActorFields(state.sporeClouds, here, bot->GetCombatReach(), bot->HasAura(SPELL_SPORE_CLOUD));

            // 2) Live in-combat Underbog Colossi: Acid Geyser (38971) cone & Spore Quake (38976) AoE.
            bool const rangedOrHealer = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
            std::list<Unit*> colossi;
            MaNGOS::AllCreaturesOfEntryInRangeCheck colCheck(bot, NPC_UNDERBOG_COLOSSUS, COLOSSUS_SCAN_RANGE);
            MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> colSearcher(colossi, colCheck);
            Cell::VisitAllObjects(bot, colSearcher, COLOSSUS_SCAN_RANGE);
            for (Unit* u : colossi)
            {
                if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsInCombat() || !bot->CanAttack(u)) continue;
                if (std::fabs(u->GetPositionZ() - bot->GetPositionZ()) >= 12.0f) continue;

                state.colossusNear = true;
                Spell const* chan = u->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
                bool const acidGeyser = (chan && chan->m_spellInfo && chan->m_spellInfo->Id == SPELL_ACID_GEYSER) ||
                    u->HasAura(SPELL_ACID_GEYSER);
                // 2026-12-03: the Colossus turns with its channel target, so a target that
                // runs drags the 55 yd cone through everyone dodging it (93 hits, 8 deaths).
                // The target cannot leave its own cone: it holds still and others step out.
                if (acidGeyser && u->GetChannelObject() == bot)
                    state.geyserTarget = true;
                // Before: if (acidGeyser)
                else if (acidGeyser)
                {
                    float const facing = u->GetOrientation();
                    state.acidCones.push_back({ColossusAt(u), u->GetPositionZ(), facing, ACID_CONE_RANGE, ACID_CONE_HALF_ANGLE});
                    if (Unit* chTarget = dynamic_cast<Unit*>(u->GetChannelObject()))
                    {
                        if (sServerFacade.GetDistance2d(u, chTarget) > 0.5f)
                        {
                            float const targetAngle = u->GetAngle(chTarget);
                            if (std::fabs(NormalizeAngleDiff(targetAngle - facing)) > 0.08f)
                                state.acidCones.push_back({ColossusAt(u), u->GetPositionZ(), targetAngle, ACID_CONE_RANGE, ACID_CONE_HALF_ANGLE});
                        }
                    }
                }
                if (rangedOrHealer && u->HasAura(SPELL_SPORE_QUAKE))
                    state.sporeQuakes.push_back({ColossusAt(u), SPORE_QUAKE_RADIUS});
            }
            if (state.geyserTarget && !wasGeyserTarget && state.toxicPools.empty() && state.sporeClouds.empty())
            {
                bot->GetMotionMaster()->Clear();
                bot->StopMoving();
                state.moving = false;
                GroupBotTrace::LogReason(ai, "colossus_aoe", "acid_geyser_hold");
            }
        }
        if (state.moving && (!bot->IsMoving() || uint32(now - state.launched) > 6000 ||
            GruulPolicy::Length(here - state.goal) < 1.0f || !ColossusPointSafe(state, state.goal)))
            state.moving = false;

        // Newly spawned Toxic Pool or Rancid Mushroom / Spore Cloud must invalidate an old escape spline.
        // 2026-12-03: a crossing escape moves toward the pool centre on purpose.
        // Before: if (state.moving && (!state.toxicPools.empty() || !state.sporeClouds.empty()) && state.path.size() >= 2)
        if (state.moving && !state.crossing && (!state.toxicPools.empty() || !state.sporeClouds.empty()) && state.path.size() >= 2)
        {
            size_t nearest = 0;
            for (size_t i = 1; i < state.path.size(); ++i)
                if (GruulPolicy::Length(here - state.path[i]) < GruulPolicy::Length(here - state.path[nearest]))
                    nearest = i;
            auto previous = here;
            for (size_t i = std::min(nearest + 1, state.path.size() - 1); i < state.path.size(); ++i)
            {
                if ((!state.toxicPools.empty() && !GruulPolicy::Segment(state.toxicPools, previous, state.path[i], 0.75f)) ||
                    (!state.sporeClouds.empty() && !GruulPolicy::Segment(state.sporeClouds, previous, state.path[i], 0.75f)))
                {
                    state.moving = false;
                    break;
                }
                previous = state.path[i];
            }
        }
        value->Set(state);
        return state;
    }
}

bool Serpentshrine::ColossusAoeDanger(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot() || ai->GetBot()->GetMapId() != MAP_SERPENTSHRINE || !ai->GetBot()->IsAlive()) return false;
    ColossusAoeState const state = RefreshColossusAoeState(ai);
    return !ColossusPointSafe(state, ColossusAt(ai->GetBot()));
}

bool Serpentshrine::ColossusAoeMoving(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot() || ai->GetBot()->GetMapId() != MAP_SERPENTSHRINE || !ai->GetBot()->IsAlive()) return false;
    return RefreshColossusAoeState(ai).moving;
}

bool Serpentshrine::ColossusAoeInNoRouteBackoff(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot() || ai->GetBot()->GetMapId() != MAP_SERPENTSHRINE || !ai->GetBot()->IsAlive()) return false;
    ColossusAoeState const state = RefreshColossusAoeState(ai);
    return state.noRouteUntil && int32(state.noRouteUntil - WorldTimer::getMSTime()) > 0;
}

bool Serpentshrine::ColossusToxicPoolBlocksAction(PlayerbotAI* ai, Action* action)
{
    if (!ai || !action || !ai->GetBot() || ai->GetBot()->GetMapId() != MAP_SERPENTSHRINE || !ai->GetBot()->IsAlive())
        return false;
    ColossusAoeState const state = RefreshColossusAoeState(ai);
    std::string const name = action->getName();
    // 2026-12-03: a bandage holds the whole AI for 8 s (it kept a hunter standing in the
    // Toxic Pool until death), so none while a Colossus fights or a ground hazard is live.
    bool const ground = !state.toxicPools.empty() || !state.sporeClouds.empty();
    if (name == "use bandage" && (ground || state.colossusNear)) return true;
    MovementAction const* movement = dynamic_cast<MovementAction*>(action);
    bool const targeting = name == "dps assist" || name == "tank assist" ||
        name == "select new target" || name == "set facing";
    // Acid Geyser target holds still so the cone stays put.
    if (state.geyserTarget && !ground && movement && !targeting) return true;
    // Before: if (state.toxicPools.empty() && state.sporeClouds.empty()) return false;
    if (!ground) return false;
    if (name == "drink" || name == "food") return true;
    // Never walk back into a live Toxic Pool or Rancid Mushroom / Spore Cloud to loot.
    if (name == "loot" || name == "open loot") return true;
    auto const here = ColossusAt(ai->GetBot());
    // Do not follow a master standing inside or across a live ground hazard.
    if (name == "follow")
    {
        Unit* master = ai->GetMaster();
        if (master && master->GetMapId() == MAP_SERPENTSHRINE)
        {
            auto const dest = ColossusAt(master);
            if ((!state.toxicPools.empty() && (!GruulPolicy::Safe(state.toxicPools, dest) || !GruulPolicy::Segment(state.toxicPools, here, dest))) ||
                (!state.sporeClouds.empty() && (!GruulPolicy::Safe(state.sporeClouds, dest) || !GruulPolicy::Segment(state.sporeClouds, here, dest))))
                return true;
        }
        return false;
    }
    // 2026-12-03: any other movement could walk a bot that had left back into the pool
    // (a paladin re-entered it and died). With a destination unit, that unit and the
    // straight line to it must be clear; without one, hold while near a Toxic Pool.
    if (movement && !targeting)
    {
        Unit* dest = action->GetTarget();
        if (dest && dest != ai->GetBot())
        {
            auto const at = ColossusAt(dest);
            if (!GruulPolicy::Safe(state.toxicPools, at) || !GruulPolicy::Segment(state.toxicPools, here, at) ||
                !GruulPolicy::Safe(state.sporeClouds, at) || !GruulPolicy::Segment(state.sporeClouds, here, at))
                return true;
        }
        else
            for (GruulPolicy::Field const& pool : state.toxicPools)
                if (GruulPolicy::Length(here - pool.at) < pool.radius + 10.0f)
                    return true;
    }
    // Do not close into melee on a target standing inside a live Toxic Pool or Spore Cloud.
    if (name == "reach melee" || name == "move into melee" || name == "move behind" || name == "set behind" ||
        name == "charge" || name == "intercept" || name == "feral charge" || name == "feral charge - bear")
    {
        if (Unit* target = action->GetTarget())
        {
            auto const at = ColossusAt(target);
            if ((!state.toxicPools.empty() && !GruulPolicy::Safe(state.toxicPools, at)) ||
                (!state.sporeClouds.empty() && !GruulPolicy::Safe(state.sporeClouds, at)))
                return true;
        }
    }
    return false;
}

bool Serpentshrine::ColossusAoeEscape(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE || !bot->IsAlive() || !ai->CanMove()) return false;
    ColossusAoeState state = RefreshColossusAoeState(ai);
    if (state.moving) return true; // keep running existing spline
    auto const here = ColossusAt(bot);
    if (ColossusPointSafe(state, here)) return false;

    uint32 const now = WorldTimer::getMSTime();
    if (state.noRouteUntil && int32(state.noRouteUntil - now) > 0) return false;

    bool const inToxic = !GruulPolicy::Safe(state.toxicPools, here);
    bool const inSpore = !GruulPolicy::Safe(state.sporeClouds, here);
    bool const inGround = inToxic || inSpore;
    bool const inAcid = std::any_of(state.acidCones.begin(), state.acidCones.end(),
        [&](ColossusAcidCone const& c) { return InAcidCone(c, here); });
    char const* hazardTag = inToxic ? "toxic_pool" : (inSpore ? "spore_cloud" : (inAcid ? "acid_spray" : "spore_quake"));

    std::vector<Unit*> const ooc = CollectColossusOocHostiles(bot);
    struct Candidate { GruulPolicy::Point p; bool pullsOoc; float score; };
    std::vector<Candidate> candidates;
    // Safe end points whose straight line goes deeper into a ground hazard first.
    std::vector<Candidate> crossing;

    auto addCandidate = [&](GruulPolicy::Point p)
    {
        if (!ColossusPointSafe(state, p)) return;
        // Before: if (!state.toxicPools.empty() && !GruulPolicy::Segment(state.toxicPools, here, p)) return;
        // Before: if (!state.sporeClouds.empty() && !GruulPolicy::Segment(state.sporeClouds, here, p)) return;
        if ((!state.toxicPools.empty() && !GruulPolicy::Segment(state.toxicPools, here, p)) ||
            (!state.sporeClouds.empty() && !GruulPolicy::Segment(state.sporeClouds, here, p)))
        {
            if (inGround) crossing.push_back({p, ColossusTooCloseToOoc(bot, ooc, p), GruulPolicy::Length(p - here)});
            return;
        }
        bool const pullsOoc = ColossusTooCloseToOoc(bot, ooc, p);
        float score = GruulPolicy::Length(p - here);
        // During Acid Spray / Spore Quake, keep tanks near melee and ranged/healers in useful range.
        if (!inGround && !state.acidCones.empty())
        {
            float const distBoss = GruulPolicy::Length(p - state.acidCones.front().origin);
            if (PlayerbotAI::IsTank(bot))
                score += distBoss * 1.5f;
            else if (distBoss > 36.0f)
                score += (distBoss - 36.0f) * 2.0f;
        }
        candidates.push_back({p, pullsOoc, score});
    };

    if (inGround)
    {
        // Perimeter candidates right outside each Toxic Pool / Spore Cloud guarantee a clean exit even from dead center.
        auto addPerimeters = [&](std::vector<GruulPolicy::Field> const& fields)
        {
            for (GruulPolicy::Field const& pool : fields)
            {
                for (float extra : {2.5f, 5.5f})
                {
                    float const r = pool.radius + extra;
                    for (int i = 0; i < 32; ++i)
                    {
                        float const angle = i * GruulPolicy::PI / 16.0f;
                        addCandidate(pool.at + GruulPolicy::Point{std::cos(angle), std::sin(angle)} * r);
                    }
                }
            }
        };
        if (inToxic) addPerimeters(state.toxicPools);
        if (inSpore) addPerimeters(state.sporeClouds);
        for (float d : {5.0f, 10.0f, 15.0f, 20.0f, 26.0f, 32.0f, 38.0f})
            for (int i = 0; i < 24; ++i)
            {
                float const angle = i * GruulPolicy::PI / 12.0f;
                addCandidate(here + GruulPolicy::Point{std::cos(angle), std::sin(angle)} * d);
            }
    }
    else
    {
        for (float d : {4.0f, 8.0f, 12.0f, 16.0f, 22.0f, 28.0f})
            for (int i = 0; i < 32; ++i)
            {
                float const angle = i * GruulPolicy::PI / 16.0f;
                addCandidate(here + GruulPolicy::Point{std::cos(angle), std::sin(angle)} * d);
            }
    }

    std::sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b)
    {
        if (a.pullsOoc != b.pullsOoc) return !a.pullsOoc;
        return a.score < b.score;
    });

    auto launch = [&](GruulPolicy::Point goal, Movement::PointsArray const& points, bool fallback)
    {
        if (bot->IsNonMeleeSpellCasted(false, false, true)) ai->InterruptSpell();
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        if (fallback)
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(), goal.x, goal.y, points.back().z, FORCED_MOVEMENT_RUN, true);
        else
        {
            Movement::MoveSplineInit init(*bot);
            init.MovebyPath(points);
            init.SetWalk(false);
            if (!init.Launch()) return false;
        }
        state.moving = true;
        state.launched = now;
        state.noRouteUntil = 0;
        state.goal = goal;
        state.crossing = false;
        state.path.clear();
        for (auto const& pt : points) state.path.push_back({pt.x, pt.y});
        ai->GetAiObjectContext()->GetValue<ColossusAoeState>("colossus aoe state")->Set(state);
        std::string const reasonStr = std::string(hazardTag) + (fallback ? "_fallback" : "_escape");
        GroupBotTrace::LogReason(ai, "colossus_aoe", reasonStr.c_str(), nullptr,
            "x=" + std::to_string(int(goal.x)) + ";y=" + std::to_string(int(goal.y)) +
            ";dist=" + std::to_string(int(GruulPolicy::Length(goal - here))));
        return true;
    };

    // Pass 1: MMap-validated route that stays off swimmable water and out of Toxic Pools.
    size_t checked = 0;
    for (Candidate const& cand : candidates)
    {
        if (++checked > 64) break;
        float z;
        if (!ColossusFloor(bot, cand.p, z)) continue;
        PathFinder path(bot);
        path.setPathLengthLimit(52.0f);
        if (!path.calculate(cand.p.x, cand.p.y, z) ||
            (path.getPathType() & (PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
            continue;
        auto const& points = path.getPath();
        if (points.size() < 2) continue;
        GruulPolicy::Point const endPt{points.back().x, points.back().y};
        if (!ColossusPointSafe(state, endPt) || GruulPolicy::Length(endPt - cand.p) > 1.5f) continue;
        bool safe = true;
        auto previous = here;
        for (size_t i = 1; i < points.size(); ++i)
        {
            GruulPolicy::Point const next{points[i].x, points[i].y};
            if ((!state.toxicPools.empty() && !GruulPolicy::Segment(state.toxicPools, previous, next, 0.75f)) ||
                (!state.sporeClouds.empty() && !GruulPolicy::Segment(state.sporeClouds, previous, next, 0.75f)))
            {
                safe = false;
                break;
            }
            if (bot->GetTerrain()->IsSwimmable(points[i].x, points[i].y, points[i].z))
            {
                safe = false;
                break;
            }
            previous = next;
        }
        if (safe && launch(cand.p, points, false)) return true;
    }

    // Pass 2: Direct LoS dry-floor fallback when MMap has no clean route.
    checked = 0;
    for (Candidate const& cand : candidates)
    {
        if (++checked > 32) break;
        float z;
        if (!ColossusFloor(bot, cand.p, z) || !bot->IsWithinLOS(cand.p.x, cand.p.y, z + 1.5f)) continue;
        Movement::PointsArray points{
            Movement::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()),
            Movement::Vector3(cand.p.x, cand.p.y, z)
        };
        if (launch(cand.p, points, true)) return true;
    }

    // Pass 3 (2026-12-03): on the narrow SSC walkways the only dry exit can lead back
    // past the pool centre (a priest got "toxic_pool_no_route" twice and died standing).
    // Walking through for a second beats ten seconds of standing: take the MMap path.
    std::sort(crossing.begin(), crossing.end(), [](Candidate const& a, Candidate const& b)
    {
        if (a.pullsOoc != b.pullsOoc) return !a.pullsOoc;
        return a.score < b.score;
    });
    checked = 0;
    for (Candidate const& cand : crossing)
    {
        if (++checked > 64) break;
        float z;
        if (!ColossusFloor(bot, cand.p, z)) continue;
        PathFinder path(bot);
        path.setPathLengthLimit(90.0f);
        if (!path.calculate(cand.p.x, cand.p.y, z) ||
            (path.getPathType() & (PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
            continue;
        auto const& points = path.getPath();
        if (points.size() < 2) continue;
        GruulPolicy::Point const endPt{points.back().x, points.back().y};
        if (!ColossusPointSafe(state, endPt) || GruulPolicy::Length(endPt - cand.p) > 1.5f) continue;
        if (std::any_of(points.begin(), points.end(), [&](Movement::Vector3 const& pt)
            { return bot->GetTerrain()->IsSwimmable(pt.x, pt.y, pt.z); }))
            continue;
        state.crossing = true;
        if (launch(cand.p, points, false))
        {
            state.crossing = true;
            ai->GetAiObjectContext()->GetValue<ColossusAoeState>("colossus aoe state")->Set(state);
            GroupBotTrace::LogReason(ai, "colossus_aoe", "crossing_route");
            return true;
        }
        state.crossing = false;
    }

    state.noRouteUntil = now + 500;
    ai->GetAiObjectContext()->GetValue<ColossusAoeState>("colossus aoe state")->Set(state);
    std::string const noRouteReason = std::string(hazardTag) + "_no_route";
    GroupBotTrace::LogReason(ai, "colossus_aoe", noRouteReason.c_str());
    return false;
}

// ---- Shared Serpentshrine hooks --------------------------------------------
bool Serpentshrine::AllowsAttack(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE || !target) return true;
    // Previously: return HydrossAllowsAttack(ai, target) && LurkerAllowsAttack(ai, target);
    // Previously: return HydrossAllowsAttack(ai, target) && LurkerAllowsAttack(ai, target) && MorogrimAllowsAttack(ai, target);
    // Previously: the combined guard ended with KarathressAllowsAttack.
    return HydrossAllowsAttack(ai, target) && LurkerAllowsAttack(ai, target) && MorogrimAllowsAttack(ai, target) &&
        // Before Leotheras: KarathressAllowsAttack(ai, target) && VashjAllowsAttack(ai, target);
        KarathressAllowsAttack(ai, target) && VashjAllowsAttack(ai, target) && LeotherasAllowsAttack(ai, target);
}

bool Serpentshrine::AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE) return true;
    // Previously: return HydrossAllowsSpell(ai, spell, target) && LurkerAllowsSpell(ai, spell, target);
    // Previously: the combined guard ended with MorogrimAllowsSpell.
    // Previously: the combined guard ended with KarathressAllowsSpell.
    if (!HydrossAllowsSpell(ai, spell, target) || !LurkerAllowsSpell(ai, spell, target) ||
        !MorogrimAllowsSpell(ai, spell, target) || !KarathressAllowsSpell(ai, spell, target) ||
        !VashjAllowsSpell(ai, spell, target) || !LeotherasAllowsSpell(ai, spell, target))
        return false;

    // Trash packs containing Coilfang Shatterers / Fathom-Witches / Serpentguards
    // under 8 mobs are single-target focused (lowest HP%), not AoE'd.
    if (spell && !PlayerbotAI::IsTank(bot) && !IsPositiveSpell(spell, bot, target))
    {
        uint32 const root = sSpellMgr.GetFirstSpellInChain(spell->Id);
        bool const chain = spell->EffectChainTarget[0] > 1 || spell->EffectChainTarget[1] > 1 ||
            spell->EffectChainTarget[2] > 1;
        constexpr uint32 SEED_OF_CORRUPTION_ROOT = 27243;
        if (root == SEED_OF_CORRUPTION_ROOT || IsAreaOfEffectSpell(spell) || chain)
        {
            if (Unit* enc = nullptr; !EncounterTarget(ai, enc))
            {
                std::list<ObjectGuid> const attackers =
                    ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
                if (attackers.size() < 8)
                {
                    for (ObjectGuid const& guid : attackers)
                    {
                        Unit* u = ai->GetUnit(guid);
                        if (u && u->IsAlive() && SP::IsSingleTargetTrashEntry(u->GetEntry()))
                            return false;
                    }
                }
            }
        }
    }
    return true;
}

bool Serpentshrine::EncounterTarget(PlayerbotAI* ai, Unit*& target)
{
    target = nullptr;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_SERPENTSHRINE) return false;
    if (GetHydrossEncounter(ai).active) { target = GetHydrossTarget(ai); return true; }
    if (GetLurkerEncounter(ai).active) { target = GetLurkerTarget(ai); return true; }
    MorogrimEncounter const morogrim = GetMorogrimEncounter(ai);
    if (morogrim.boss) { target = GetMorogrimTarget(ai, morogrim); return true; }
    KarathressEncounter const karathress = GetKarathressEncounter(ai);
    if (karathress.active) { target = GetKarathressTarget(ai, karathress); return true; }
    VashjEncounter const vashj = GetVashjEncounter(ai);
    if (vashj.active) { target = GetVashjTarget(ai, vashj); return true; }
    LeotherasEncounter const leotheras = GetLeotherasEncounter(ai);
    if (leotheras.phase != LeotherasPhase::None) { target = GetLeotherasTarget(ai, leotheras); return true; }
    return false;
}

// ---------------------------------------------------------------------------
// Coilfang Shatterer packs (2026-11-27): Honor Guard 21218 + 2x Shatterer 21301 +
// 2x Priestess 21220 + 4x Technician 21263. RaidTrashCc keeps the CC rotation
// running for them (AoE suspended) and leaves one Priestess free; DPS kill
// Priestesses first, then the rest. Rules in SerpentshrineTrashPolicy.h.
// ---------------------------------------------------------------------------
Unit* Serpentshrine::SelectShattererPackTarget(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->IsInCombat() ||
        bot->GetMapId() != SP::MAP_SERPENTSHRINE || PlayerbotAI::IsTank(bot))
        return nullptr;

    std::list<ObjectGuid> const attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    if (attackers.empty())
        return nullptr;

    Group* group = bot->GetGroup();
    auto groupMember = [&](Unit* v) -> bool
    {
        Player* p = v ? v->GetBeneficiaryPlayer() : nullptr;
        return p && p->IsAlive() && (p == bot || (group && p->GetGroup() == group));
    };
    auto hasTankThreat = [&](Unit* u) -> bool
    {
        if (!group) return false;
        ThreatManager& tm = sServerFacade.GetThreatManager(u);
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->getSource();
            if (m && m->IsAlive() && PlayerbotAI::IsTank(m) && tm.getThreat(m) > 0.0f)
                return true;
        }
        return false;
    };

    bool focusPack = false;
    Unit* best = nullptr;
    SP::PackMob bestInfo;
    for (ObjectGuid const& guid : attackers)
    {
        Unit* u = ai->GetUnit(guid);
        if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature() ||
            u->GetMap() != bot->GetMap() || !bot->CanAttack(u) || u->IsControlledByPlayer() ||
            u->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE))
            continue;
        if (SP::IsSingleTargetTrashEntry(u->GetEntry()))
            focusPack = true;
        if (!SP::IsShattererPackEntry(u->GetEntry()))
            continue;
        if (!bot->IsWithinDistInMap(u, sPlayerbotAIConfig.sightDistance, false))
            continue;
        // Never wake a sheep: skip CC'd mobs and CC-pool / CC-mark targets.
        if (IsGroupCcTarget(ai, u) || RaidTrashCc::IsPoolCcTarget(ai, u) ||
            PossibleAttackTargetsValue::HasBreakableCC(u, bot) ||
            PossibleAttackTargetsValue::HasUnBreakableCC(u, bot))
            continue;
        // Only hit mobs that a tank holds or that already fight the group (no fresh aggro pulls).
        if (!hasTankThreat(u) && !groupMember(u->GetVictim()))
            continue;

        SP::PackMob info;
        info.guid = guid.GetRawValue();
        info.entry = u->GetEntry();
        info.hpPct = u->GetHealthPercent();
        if (!best || SP::KillBetter(info, bestInfo))
        {
            best = u;
            bestInfo = info;
        }
    }
    return focusPack ? best : nullptr;
}

namespace
{
    std::mutex leoFireGearLock;
    std::unordered_map<uint32, uint32> leoFireGearScan;
}

bool Serpentshrine::LeotherasAddsPulling(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->GetGroup() ||
        bot->GetMapId() != MAP_SERPENTSHRINE || !bot->IsWithinDist2d(LEO_X, LEO_Y, LEO_ROOM))
        return false;

    auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData());
    if (!instance || instance->GetData(TYPE_LEOTHERAS_EVENT) == DONE)
        return false;
    Creature* boss = instance->GetSingleCreatureFromStorage(NPC_LEOTHERAS, true);
    if (!boss || !boss->IsAlive() || boss->GetCombatManager().IsEvadingHome())
        return false;

    if (boss->IsInCombat() && instance->GetData(TYPE_LEOTHERAS_EVENT) == IN_PROGRESS)
        return true;

    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (Living(bot, member) && member->GetMap() == bot->GetMap() &&
            member->IsWithinDist2d(LEO_X, LEO_Y, LEO_ROOM) && member->IsInCombat())
            return true;
    }

    if (!boss->HasAura(SPELL_LEOTHERAS_BANISH))
        return false;

    uint32 const now = WorldTimer::getMSTime();
    {
        std::lock_guard<std::mutex> lock(leoFireGearLock);
        uint32& last = leoFireGearScan[bot->GetInstanceId()];
        if (last && WorldTimer::getMSTimeDiff(last, now) < 250)
            return false;
        last = now;
    }

    std::list<Unit*> units;
    EntryCheck check(boss, NPC_GREYHEART_SPELLBINDER, NPC_GREYHEART_SPELLBINDER, 45.0f);
    MaNGOS::UnitListSearcher<EntryCheck> searcher(units, check);
    Cell::VisitAllObjects(boss, searcher, 45.0f, true);
    for (Unit* binder : units)
    {
        if (binder && binder->IsAlive() && binder->IsInCombat() && !binder->GetCombatManager().IsEvadingHome())
            return true;
    }
    return false;
}

bool Serpentshrine::EnsureLeotherasFireGear(Player* actor, Player* requester)
{
    if (!actor || !actor->IsInWorld() || !actor->GetGroup() ||
        actor->GetMapId() != MAP_SERPENTSHRINE || !actor->IsWithinDist2d(LEO_X, LEO_Y, LEO_ROOM))
        return false;

    auto* instance = dynamic_cast<ScriptedInstance*>(actor->GetInstanceData());
    if (!instance || instance->GetData(TYPE_LEOTHERAS_EVENT) == DONE)
        return false;
    Creature* boss = instance->GetSingleCreatureFromStorage(NPC_LEOTHERAS, true);
    if (!boss || !boss->IsAlive() || boss->GetCombatManager().IsEvadingHome())
        return false;

    std::lock_guard<std::mutex> lock(leoFireGearLock);
    Group* group = actor->GetGroup();
    Player* chosen = nullptr;
    auto preferred = [](Player* member, Player* old)
    {
        if (!old) return true;
        auto score = [](Player* player)
        {
            return std::make_tuple(KnowsSearingPain(player), player->GetResistance(SPELL_SCHOOL_FIRE), player->GetMaxHealth());
        };
        return score(member) > score(old) || (score(member) == score(old) &&
            member->GetObjectGuid() < old->GetObjectGuid());
    };

    // Before 2026-12-03 (tenth pass): one warlock (`return true` as soon as one had the kit on). The demon is
    // now shared by two Searing Pain warlocks, so up to two put Fire Resistance on.
    int active = 0;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || !member->IsInWorld() || !member->IsAlive() || member->GetMap() != actor->GetMap() ||
            !member->IsWithinDist2d(LEO_X, LEO_Y, LEO_ROOM) || member->getClass() != CLASS_WARLOCK)
            continue;
        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        if (!memberAi || member->isRealPlayer())
            continue;
        if (ChangeNonCombatStrategyAction::IsFireGearActive(memberAi))
        {
            if (++active >= 2) return true;
            continue;
        }
        if (member->IsInCombat() || member->InBattleGround() || member->InArena() ||
            member->IsBeingTeleported() || member->GetTradeData() || member->m_arcaneLoadoutActive ||
            !KnowsSearingPain(member))
            continue;
        if (preferred(member, chosen))
            chosen = member;
    }

    if (!chosen)
        return active > 0;
    PlayerbotAI* chosenAi = chosen->GetPlayerbotAI();
    return ChangeNonCombatStrategyAction::EnableFireGear(chosenAi, requester ? requester : chosenAi->GetMaster());
}

bool Serpentshrine::LeotherasFireGearHold(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld())
        return false;

    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member && member != bot && member->IsInWorld() && member->IsAlive() &&
                member->GetMap() == bot->GetMap() && member->IsInCombat())
                return true;
        }
    }

    if (bot->GetMapId() == MAP_SERPENTSHRINE && bot->IsWithinDist2d(LEO_X, LEO_Y, LEO_ROOM))
    {
        if (auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData()))
        {
            if (instance->GetData(TYPE_LEOTHERAS_EVENT) == IN_PROGRESS)
            {
                Creature* boss = instance->GetSingleCreatureFromStorage(NPC_LEOTHERAS, true);
                if (boss && boss->IsAlive() && !boss->GetCombatManager().IsEvadingHome() && boss->IsInCombat())
                    return true;
            }
        }
    }
    return false;
}
