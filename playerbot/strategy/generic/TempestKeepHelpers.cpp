#include "playerbot/playerbot.h"
#include "playerbot/ServerFacade.h"
#include "TempestKeepHelpers.h"
#include "OfftankStrategy.h"
#include "RaidMisdirectionPolicy.h"
#include "RaidTrashCcHelpers.h"
#include "Spells/SpellAuras.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "Spells/Spell.h"
#include "Spells/SpellMgr.h"
#include "Loot/LootMgr.h"
#include "Entities/Totem.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSpline.h"
#include "AI/ScriptDevAI/include/sc_instance.h"
#include "AI/ScriptDevAI/scripts/outland/tempest_keep/the_eye/the_eye.h"
#include <functional>
#include <sstream>
#include <list>

using namespace ai;
using namespace ai::TempestKeep;
namespace AP = ai::AlarPolicy;
namespace VP = ai::VoidReaverPolicy;
namespace SP = ai::SolarianPolicy;
namespace KP = ai::KaelthasPolicy;

// ---------------------------------------------------------------------------
// Tempest Keep: The Eye (map 550). Mechanics verified 2026-11-15:
// * Al'ar: boss_alar.cpp (platform order 0-1-2-3, Flame Quills at the centre in
//   the air, Ember Blast "death", Rebirth at the floor centre, phase 2 Melt
//   Armor / Flame Patch / Dive Bomb + Rebirth 35369 at the landing spot),
//   spell_target_position 34269-34316 (quill impacts), creature_ai_scripts 19551
//   (Ember: passive 3 s, Ember Blast 34133 15 yd on death).
// * Void Reaver: boss_void_reaver.cpp (Pounding 18 yd, Arcane Orb every 3 s at a
//   player outside 18 yd, missile speed 7, blast 20 yd; Knock Away -25% threat).
// * Solarian: boss_astromancer.cpp (Wrath 6 s -> 10 yd blast; split at 50 s and
//   every 70 s: invisible, 3 spotlights, agents after 5 s, 2 priests + boss 16 s
//   later; void form below 20%: Psychic Scream 8 yd, Void Bolt).
// * Kael'thas: boss_kaelthas.cpp + creature_spell_list 1962201-1962204 (advisors one
//   by one, 7 weapons for 2 min, advisors revived for 3 min, Kael: Fireball, Flame
//   Strike (6 yd blast after 5 s, then 10 yd fire), Shock Barrier + 3 Pyroblasts,
//   Mind Control, Phoenix (8 yd Burn, egg 15 s); below 50% transition, then Gravity
//   Lapse with Nether Vapor clouds (8 yd)).
// ---------------------------------------------------------------------------
namespace
{
    constexpr uint32 BOSS_SCAN_MS = 1000, ADD_SCAN_MS = 500;
    constexpr float INTERRUPT_RANGE = 30.0f;

    struct RoomInfo { float x, y, z, range; uint32 entry; };
    RoomInfo Room(Boss kind)
    {
        switch (kind)
        {
            case Boss::Alar: return { AP::CENTER.x, AP::CENTER.y, AP::CENTER.z, 140.0f, AP::NPC_ALAR };
            case Boss::VoidReaver: return { VP::CENTER_X, VP::CENTER_Y, VP::CENTER_Z, 125.0f, VP::NPC_VOID_REAVER };
            case Boss::Solarian: return { SP::CENTER_X, SP::CENTER_Y, SP::CENTER_Z, SP::ENCOUNTER_RADIUS, SP::NPC_SOLARIAN };
            case Boss::Kaelthas: return { KP::CENTER_X, KP::CENTER_Y, KP::CENTER_Z, KP::ENCOUNTER_RADIUS, KP::NPC_KAELTHAS };
            default: return { 0.0f, 0.0f, 0.0f, 0.0f, 0 };
        }
    }

    struct Spot { float x, y, z; };

    float D2(WorldObject const* o, float x, float y) { return std::hypot(o->GetPositionX() - x, o->GetPositionY() - y); }
    float D3(WorldObject const* o, float x, float y, float z)
    {
        return AP::Dist3(o->GetPositionX(), o->GetPositionY(), o->GetPositionZ(), x, y, z);
    }
    float D3(WorldObject const* a, WorldObject const* b) { return D3(a, b->GetPositionX(), b->GetPositionY(), b->GetPositionZ()); }

    bool Living(Player* bot, Player* member)
    {
        return member && member->IsInWorld() && member->IsAlive() && member->GetMap() == bot->GetMap() &&
            !member->IsBeingTeleported();
    }

    std::vector<Player*> Members(Player* bot)
    {
        std::vector<Player*> members;
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Living(bot, ref->getSource())) members.push_back(ref->getSource());
        }
        else if (Living(bot, bot)) members.push_back(bot);
        return members;
    }

    class EntriesCheck
    {
    public:
        EntriesCheck(WorldObject const* origin, std::vector<uint32> const& entries, float range)
            : origin(origin), entries(entries), range(range) {}
        WorldObject const& GetFocusObject() const { return *origin; }
        bool operator()(Unit* unit)
        {
            return unit && unit->IsAlive() && std::find(entries.begin(), entries.end(), unit->GetEntry()) != entries.end() &&
                origin->IsWithinDistInMap(unit, range);
        }
    private:
        WorldObject const* origin;
        std::vector<uint32> const& entries;
        float range;
    };

    std::vector<Unit*> Scan(Player* bot, std::vector<uint32> const& entries, float range)
    {
        std::list<Unit*> units;
        EntriesCheck check(bot, entries, range);
        MaNGOS::UnitListSearcher<EntriesCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, range, true);
        std::vector<Unit*> result(units.begin(), units.end());
        std::sort(result.begin(), result.end(), [](Unit* a, Unit* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return result;
    }

    std::vector<Player*> SortedTanks(Player* bot, RoomInfo const& room, std::vector<ObjectGuid> const* pinnedOrder = nullptr)
    {
        std::vector<Player*> tanks;
        for (Player* member : Members(bot))
            if (PlayerbotAI::IsTank(member) && D2(member, room.x, room.y) < room.range) tanks.push_back(member);
        ObjectGuid const mainTank = bot->GetGroup() ? bot->GetGroup()->GetMainTankGuid() : ObjectGuid();
        auto rank = [mainTank](Player* p)
        {
            PlayerbotAI* pai = p->GetPlayerbotAI();
            if (p->GetObjectGuid() == mainTank || (pai && IsMaintank(pai))) return 0;
            if (pai && IsOfftank(pai) && !IsOfftank2(pai)) return 1;
            if (pai && IsOfftank2(pai)) return 2;
            return 3;
        };
        auto pinnedIndex = [pinnedOrder](Player* p) -> int
        {
            if (!pinnedOrder) return -1;
            for (size_t i = 0; i < pinnedOrder->size(); ++i)
                if ((*pinnedOrder)[i] == p->GetObjectGuid()) return int(i);
            return -1;
        };
        std::sort(tanks.begin(), tanks.end(), [&](Player* a, Player* b)
        {
            int const pa = pinnedIndex(a), pb = pinnedIndex(b);
            if (pa >= 0 || pb >= 0)
            {
                if (pa >= 0 && pb >= 0) return pa < pb;
                return pa >= 0;
            }
            int const ra = rank(a), rb = rank(b);
            if (ra != rb) return ra < rb;
            if (a->GetMaxHealth() != b->GetMaxHealth()) return a->GetMaxHealth() > b->GetMaxHealth();
            return a->GetObjectGuid() < b->GetObjectGuid();
        });
        return tanks;
    }

    int TankIndex(Encounter const& fight, Unit const* unit)
    {
        for (size_t i = 0; i < fight.tanks.size(); ++i)
            if (fight.tanks[i] == unit) return int(i);
        return -1;
    }
    bool IsGroupTank(Encounter const& fight, Unit const* unit) { return unit && TankIndex(fight, unit) >= 0; }

    enum class Role { Tank, Melee, Ranged, Healer };
    Role RoleOf(PlayerbotAI* ai, Encounter const& fight, Player* member)
    {
        if (IsGroupTank(fight, member)) return Role::Tank;
        if (PlayerbotAI::IsHeal(member)) return Role::Healer;
        return ai->IsRanged(member) ? Role::Ranged : Role::Melee;
    }

    // This bot's index among the living members of its role (by GUID) and their count.
    void RoleSlot(PlayerbotAI* ai, Encounter const& fight, Role role, int& index, int& count)
    {
        Player* bot = ai->GetBot();
        RoomInfo const room = Room(fight.kind);
        std::vector<Player*> same;
        for (Player* member : Members(bot))
            if (D2(member, room.x, room.y) < room.range && RoleOf(ai, fight, member) == role) same.push_back(member);
        std::sort(same.begin(), same.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        count = int(same.size());
        index = 0;
        for (int i = 0; i < count; ++i)
            if (same[i] == bot) index = i;
    }

    bool Floor(Player* bot, float x, float y, float zHint, float& z, float maxDelta = 4.5f)
    {
        float const h = bot->GetMap()->GetHeight(x, y, zHint + 3.0f);
        if (h <= INVALID_HEIGHT || std::fabs(h - zHint) > maxDelta) return false;
        z = h;
        return true;
    }

    // Never leave a bot standing: a clean mesh path, else a native MovePoint (single point route).
    void RouteTo(Player* bot, float x, float y, float z, std::vector<G3D::Vector3>& route)
    {
        PathFinder path(bot);
        if (path.calculate(x, y, z) && path.getPath().size() >= 2 && (path.getPathType() & PATHFIND_NORMAL) &&
            !(path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH)))
        {
            route.assign(path.getPath().begin(), path.getPath().end());
            return;
        }
        route = { G3D::Vector3(x, y, z) };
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

    bool HasInterrupt(Player* player)
    {
        switch (player->getClass())
        {
            case CLASS_ROGUE: return player->LookupHighestLearnedRank(1766) != 0;
            case CLASS_WARRIOR: return player->HasSpell(6552) || player->LookupHighestLearnedRank(72);
            case CLASS_MAGE: return player->HasSpell(2139);
            case CLASS_SHAMAN: return player->LookupHighestLearnedRank(8042) != 0;
            case CLASS_HUNTER: return player->HasSpell(34490);
            case CLASS_PRIEST: return player->HasSpell(15487);
            default: return false;
        }
    }

    Spell* CurrentCast(Unit* caster, uint32 id)
    {
        Spell* cast = caster ? caster->GetCurrentSpell(CURRENT_GENERIC_SPELL) : nullptr;
        return cast && cast->m_spellInfo->Id == id && cast->getState() <= SPELL_STATE_DELAYED ? cast : nullptr;
    }

    bool Uninteractible(Unit* unit) { return unit->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE); }

    using OrbExposure = std::pair<int, float>;

    G3D::Vector3 VoidReaverPathPosition(G3D::Vector3 start, std::vector<G3D::Vector3> const& path, float remaining)
    {
        for (G3D::Vector3 const& next : path)
        {
            float const distance = (next - start).length();
            if (remaining < distance)
                return start + (next - start) * (remaining / distance);
            remaining -= distance;
            start = next;
        }
        return start;
    }

    OrbExposure VoidReaverPathExposure(Player* bot, Encounter const& fight, std::vector<G3D::Vector3> const& route)
    {
        G3D::Vector3 const start(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        float const speed = bot->GetSpeed(MOVE_RUN);
        return VP::OrbExposure(fight.orbs, [&](int32 etaMs)
        {
            return VoidReaverPathPosition(start, route, VP::DodgeTravel(speed, etaMs));
        });
    }

    G3D::Vector3 SplinePositionAt(Player* bot, G3D::Vector3 const& start, int32 etaMs)
    {
        auto const& movement = *bot->movespline;
        int32 const time = std::max(0, etaMs);
        if (!time || !movement.Initialized() || movement.Finalized() || movement.isCyclic())
            return start;
        auto const& spline = movement._Spline();
        int32 const first = movement._currentSplineIdx();
        for (int32 index = first; index < spline.last(); ++index)
        {
            int32 const end = movement.ComputeTimeToIndex(index + 1);
            if (time > end) continue;
            int32 const begin = movement.ComputeTimeToIndex(index);
            if (end <= begin) continue;
            G3D::Vector3 position;
            spline.evaluate_percent(index, float(time - begin) / float(end - begin), position);
            return position;
        }
        return movement.FinalDestination();
    }

    OrbExposure VoidReaverCurrentExposure(Player* bot, Encounter const& fight)
    {
        G3D::Vector3 const start(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        return VP::OrbExposure(fight.orbs, [&](int32 etaMs) { return SplinePositionAt(bot, start, etaMs); });
    }

    // ---- Encounter readers ---------------------------------------------------
    void RefreshAdds(Player* bot, TempestKeepState& state, bool& dirty, uint32 now, std::vector<uint32> const& entries, float range)
    {
        if (state.addScan && WorldTimer::getMSTimeDiff(state.addScan, now) < ADD_SCAN_MS) return;
        state.addScan = now;
        state.adds.clear();
        for (Unit* unit : Scan(bot, entries, range)) state.adds.push_back(unit->GetObjectGuid());
        dirty = true;
    }

    // Arcane Orbs in flight: delayed spell events on Void Reaver (bots update in the
    // boss's map thread, so his event list is stable while we read it).
    void CollectOrbs(Unit* boss, std::vector<OrbThreat>& orbs)
    {
        uint64 const now = boss->m_events.CalculateTime(0);
        for (auto const& entry : boss->m_events.GetEvents())
        {
            auto* event = dynamic_cast<SpellEvent*>(entry.second);
            Spell* spell = event ? event->GetSpell() : nullptr;
            if (!spell || !spell->m_spellInfo || spell->m_spellInfo->Id != VP::SPELL_ARCANE_ORB) continue;
            if (spell->getState() != SPELL_STATE_TRAVELING) continue;   // missile in flight (DELAYED is cast pushback)
            float x, y, z;
            spell->m_targets.getDestination(x, y, z);
            if (!(spell->m_targets.m_targetMask & TARGET_FLAG_DEST_LOCATION) || (x == 0.0f && y == 0.0f))
            {
                Unit* target = spell->m_targets.getUnitTarget();
                if (!target) continue;
                target->GetPosition(x, y, z);
            }
            uint64 const impact = spell->GetDelayStart() ? spell->GetDelayStart() + spell->GetDelayMoment() : now + spell->GetDelayMoment();
            orbs.push_back({ x, y, z, int32(int64(impact) - int64(now)) });
        }
    }

    void ReadAlar(PlayerbotAI* ai, Encounter& fight, TempestKeepState& state, bool& dirty, uint32 now)
    {
        Unit* boss = fight.boss;
        Player* bot = ai->GetBot();
        bool const moving = !boss->movespline->Finalized();
        G3D::Vector3 const dest = moving ? boss->movespline->FinalDestination() :
            G3D::Vector3(boss->GetPositionX(), boss->GetPositionY(), boss->GetPositionZ());
        bool const emberBlast = boss->HasAura(AP::SPELL_EMBER_BLAST);
        // Phase 1 never brings him below the landing points (z 18+); phase 2 walks the floor.
        if (!state.sawPhaseTwo && (emberBlast || (!moving && boss->GetPositionZ() < 8.0f)))
        {
            state.sawPhaseTwo = true;
            dirty = true;
        }
        bool const low = boss->GetPositionZ() < 8.0f;
        bool const rebirthCast = CurrentCast(boss, AP::SPELL_REBIRTH) || CurrentCast(boss, 35369);
        // The transition ends when he fights again; afterwards a grounded uninteractible
        // Al'ar is a Dive Bomb landing (its own Rebirth 35369 at that spot).
        bool const fighting = state.sawPhaseTwo && !emberBlast && !Uninteractible(boss) && !rebirthCast && boss->GetVictim();
        if (fighting && state.platform != -2)
        {
            state.platform = -2;     // -2: phase 2 has started (no more transition)
            dirty = true;
        }
        bool const transition = state.sawPhaseTwo && state.platform != -2;
        bool const diving = state.sawPhaseTwo && !transition &&
            (boss->HasAura(AP::SPELL_DIVE_BOMB_VISUAL) || boss->GetPositionZ() > 10.0f || (moving && dest.z > 30.0f) ||
                (low && (Uninteractible(boss) || rebirthCast)));
        fight.quillsInbound = !state.sawPhaseTwo &&
            (boss->HasAura(AP::SPELL_FLAME_QUILLS) || (moving && dest.z > 30.0f &&
                AP::Dist2(dest.x, dest.y, AP::QUILLS_POINT.x, AP::QUILLS_POINT.y) < 8.0f));
        fight.alarPhase = AP::PhaseOf(state.sawPhaseTwo, fight.quillsInbound, transition, diving);
        // 2026-11-22: ramps follow the tanks' positions at the quills; ownership follows the
        // ramps. Decided once per quills from the platform he left (the same on every bot).
        if (fight.alarPhase == AP::Phase::Quills && !state.quillsAssigned)
        {
            int const from = state.platform >= 0 ? state.platform : 0;
            state.alarShift = AP::RampShift(from, state.alarShift);
            state.catchPlatform = AP::CatchPlatform(from);
            state.quillsAssigned = true;
            dirty = true;
            GroupBotTrace::LogReason(ai, "alar", "quills_ramps", boss, "from=" + std::to_string(from) +
                ";shift=" + std::to_string(state.alarShift) + ";catch=" + std::to_string(state.catchPlatform));
        }
        else if (fight.alarPhase != AP::Phase::Quills && state.quillsAssigned)
        {
            state.quillsAssigned = false;
            dirty = true;
        }
        if (state.alarShift && fight.tanks.size() >= 2 &&
            (fight.alarPhase == AP::Phase::One || fight.alarPhase == AP::Phase::Quills))
            std::swap(fight.tanks[0], fight.tanks[1]);
        if (!state.sawPhaseTwo)
        {
            int const p = AP::NearestPlatform(dest.x, dest.y, AP::PLATFORM_MATCH);
            if (p >= 0 && p != state.platform)
            {
                state.platform = p;
                dirty = true;
            }
            fight.platform = state.platform >= 0 ? state.platform : 0;
            // The floor catch ends once the platform owner holds him (or he moved on).
            if (state.catchPlatform >= 0 && fight.alarPhase == AP::Phase::One)
            {
                Unit* victim = boss->GetVictim();
                int const owner = AP::PlatformOwner(fight.platform, std::min<int>(2, int(fight.tanks.size())));
                bool const held = owner >= 0 && owner < int(fight.tanks.size()) && victim == fight.tanks[owner];
                if (fight.platform != state.catchPlatform || (held && !moving))
                {
                    state.catchPlatform = -1;
                    dirty = true;
                }
            }
            fight.alarCatch = state.catchPlatform;
        }
        RefreshAdds(bot, state, dirty, now, { AP::NPC_EMBER, AP::NPC_FLAME_PATCH }, 150.0f);
        for (ObjectGuid const& guid : state.adds)
            if (Unit* unit = ai->GetUnit(guid))
                if (unit->IsAlive())
                    (unit->GetEntry() == AP::NPC_EMBER ? fight.embers : fight.patches).push_back(unit);
    }

    void ReadSolarian(PlayerbotAI* ai, Encounter& fight, TempestKeepState& state, bool& dirty, uint32 now)
    {
        Unit* boss = fight.boss;
        Player* bot = ai->GetBot();
        bool const visible = boss->GetVisibility() != VISIBILITY_OFF;
        fight.solPhase = SP::PhaseOf(visible, boss->GetHealthPercent(), boss->HasAura(SP::SPELL_TRANSFORM));
        if (Spell* channel = boss->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
            if (channel->getState() == SPELL_STATE_CASTING && channel->m_spellInfo->Id == SP::SPELL_ARCANE_MISSILES)
                if (Unit* target = ai->GetUnit(channel->m_targets.getUnitTargetGuid()))
                    if (Aura* missiles = target->GetAura(SP::SPELL_ARCANE_MISSILES, EFFECT_INDEX_2))
                    {
                        uint32 const ticksDone = missiles->GetAuraTicks();
                        uint32 const maxTicks = missiles->GetAuraMaxTicks();
                        if (missiles->GetCasterGuid() == boss->GetObjectGuid() && ticksDone < maxTicks)
                        {
                            int32 const elapsed = missiles->GetAuraMaxDuration() - missiles->GetAuraDuration();
                            int32 const interval = int32(SP::MISSILE_INTERVAL_MS);
                            fight.missileTarget = target->GetObjectGuid();
                            fight.missileTicks = maxTicks - ticksDone;
                            fight.nextMissileMs = uint32(std::clamp(int32(ticksDone + 1) * interval - elapsed, 1, interval));
                        }
                    }
        RefreshAdds(bot, state, dirty, now, { SP::NPC_AGENT, SP::NPC_PRIEST, SP::NPC_SPOTLIGHT }, 120.0f);
        for (ObjectGuid const& guid : state.adds)
            if (Unit* unit = ai->GetUnit(guid))
            {
                if (!unit->IsAlive()) continue;
                if (unit->GetEntry() == SP::NPC_SPOTLIGHT) fight.spotlights.push_back(unit);
                else if (unit->IsInCombat() && !Uninteractible(unit))
                {
                    if (unit->GetEntry() == SP::NPC_AGENT) fight.agents.push_back(unit);
                    else if (unit->GetEntry() == SP::NPC_PRIEST) fight.priests.push_back(unit);
                }
            }
        for (Player* member : Members(bot))
            if (Aura* wrath = member->GetAura(SP::SPELL_WRATH, EFFECT_INDEX_0))
                fight.carriers.push_back({ member, wrath->GetAuraDuration() });
    }

    // Advisors "die" into a permanent feign death and stay immune / uninteractible until revived.
    bool Feigning(Unit* unit)
    {
        return unit->HasAura(KP::SPELL_PERMANENT_FEIGN_DEATH) || unit->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_IMMUNE_TO_PLAYER) ||
            Uninteractible(unit);
    }

    bool ShamanCoversSanguinar(Player* bot, Encounter const& fight)
    {
        if (!fight.sanguinar) return false;
        float const sx = fight.sanguinar->GetPositionX(), sy = fight.sanguinar->GetPositionY();
        if (D2(bot, sx, sy) <= KP::TREMOR_SUBGROUP_REACH) return true;
        Group* group = bot->GetGroup();
        if (!group) return false;
        for (Player* member : Members(bot))
            if (group->SameSubGroup(bot, member) && D2(member, sx, sy) <= KP::TREMOR_SUBGROUP_REACH &&
                D2(bot, member->GetPositionX(), member->GetPositionY()) <= 32.0f)
                return true;
        return false;
    }

    bool SubgroupFeared(Player* bot)
    {
        Group* group = bot->GetGroup();
        for (Player* member : Members(bot))
            if ((member == bot || (group && group->SameSubGroup(bot, member))) && sServerFacade.IsFeared(member))
                return true;
        return false;
    }

    bool HasNonDevastationWeapon(Encounter const& fight)
    {
        for (Unit* weapon : fight.weapons)
            if (weapon && weapon->IsAlive() && weapon->GetEntry() != KP::NPC_DEVASTATION) return true;
        return false;
    }

    void ReadKaelthas(PlayerbotAI* ai, Encounter& fight, TempestKeepState& state, bool& dirty, uint32 now)
    {
        Unit* kael = fight.boss;
        Player* bot = ai->GetBot();
        if (auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData()))
            for (uint32 entry : { KP::NPC_THALADRED, KP::NPC_SANGUINAR, KP::NPC_CAPERNIAN, KP::NPC_TELONICUS })
                if (Creature* advisor = instance->GetSingleCreatureFromStorage(entry, true))
                    if (advisor->IsInWorld() && advisor->GetMap() == bot->GetMap() && advisor->IsAlive() && !Feigning(advisor))
                        fight.advisors.push_back(advisor);
        RefreshAdds(bot, state, dirty, now, { KP::NPC_LONGBOW, KP::NPC_DEVASTATION, KP::NPC_COSMIC_INFUSER, KP::NPC_INFINITY_BLADES,
            KP::NPC_WARP_SLICER, KP::NPC_BULWARK, KP::NPC_STAFF, KP::NPC_PHOENIX, KP::NPC_PHOENIX_EGG, KP::NPC_FLAME_STRIKE,
            KP::NPC_NETHER_VAPOR }, 185.0f);
        for (ObjectGuid const& guid : state.adds)
            if (Unit* unit = ai->GetUnit(guid))
            {
                if (!unit->IsAlive()) continue;
                uint32 const entry = unit->GetEntry();
                if (KP::IsWeapon(entry))
                {
                    fight.weapons.push_back(unit);
                    if (entry == KP::NPC_LONGBOW) fight.longbow = unit;
                    else if (entry == KP::NPC_DEVASTATION) fight.devastation = unit;
                    else if (entry == KP::NPC_COSMIC_INFUSER) fight.cosmicInfuser = unit;
                    else if (entry == KP::NPC_STAFF) fight.staffWeapon = unit;
                }
                else if (entry == KP::NPC_PHOENIX) { if (!Uninteractible(unit)) fight.phoenixes.push_back(unit); }
                else if (entry == KP::NPC_PHOENIX_EGG) fight.eggs.push_back(unit);
                else if (entry == KP::NPC_FLAME_STRIKE) fight.flameStrikes.push_back(unit);
                else fight.vapors.push_back(unit);
            }
        // 2026-12-01: Sanguinar / Thaladred / Capernian / Telonicus and Capernian's warlock tank.
        for (Unit* advisor : fight.advisors)
        {
            if (advisor->GetEntry() == KP::NPC_CAPERNIAN) fight.capernian = advisor;
            else if (advisor->GetEntry() == KP::NPC_SANGUINAR) fight.sanguinar = advisor;
            else if (advisor->GetEntry() == KP::NPC_THALADRED) fight.thaladred = advisor;
            else if (advisor->GetEntry() == KP::NPC_TELONICUS) fight.telonicus = advisor;
        }
        {
            // 2026-12-01 (20:59 pull): the tank is the living bot warlock with the most Fire
            // Resistance (Fireball / Conflagration are fire), not the lowest GUID. Max health, then
            // GUID, break ties; the warlock she already attacks keeps her unless another has
            // CAPERNIAN_TANK_RES_MARGIN more, so a totem or buff does not swap tanks mid-pull.
            RoomInfo const room = Room(Boss::Kaelthas);
            Unit* const victim = fight.capernian ? fight.capernian->GetVictim() : nullptr;
            Player* incumbent = nullptr;
            for (Player* member : Members(bot))
            {
                PlayerbotAI* memberAi = member->GetPlayerbotAI();
                if (member->getClass() != CLASS_WARLOCK || !memberAi || memberAi->IsRealPlayer() || !member->IsAlive() ||
                    D2(member, room.x, room.y) >= room.range || member->HasCharmer()) continue;
                if (member == victim) incumbent = member;
                if (!fight.capernianWarlock ||
                    KP::CapernianTankBetter({ int(member->GetResistance(SPELL_SCHOOL_FIRE)), member->GetMaxHealth(), member->GetObjectGuid().GetRawValue() },
                        { int(fight.capernianWarlock->GetResistance(SPELL_SCHOOL_FIRE)), fight.capernianWarlock->GetMaxHealth(),
                            fight.capernianWarlock->GetObjectGuid().GetRawValue() }))
                    fight.capernianWarlock = member;
            }
            if (incumbent && incumbent != fight.capernianWarlock &&
                KP::CapernianTankKeep(int(fight.capernianWarlock->GetResistance(SPELL_SCHOOL_FIRE)), int(incumbent->GetResistance(SPELL_SCHOOL_FIRE))))
                fight.capernianWarlock = incumbent;
        }
        if (fight.capernian)
        {
            // 2026-12-01 (21:20 / 21:37 pulls): tanked in place at spawn; settled as soon as the warlock
            // holds or leads her threat table.
            if (fight.capernianWarlock)
            {
                auto& table = fight.capernian->getThreatManager();
                float const warlockThreat = table.getThreat(fight.capernianWarlock);
                float bestOther = 0.0f;
                for (HostileReference* ref : table.getThreatList())
                    if (ref && ref->getTarget() && ref->getTarget() != fight.capernianWarlock)
                        bestOther = std::max(bestOther, ref->getThreat());
                fight.capernianLead = KP::CapernianLead(warlockThreat, bestOther);
            }
            fight.capernianSettled = KP::CapernianSettled(fight.capernianWarlock != nullptr,
                fight.capernianWarlock && fight.capernian->GetVictim() == fight.capernianWarlock, fight.capernianLead);
        }
        if (fight.sanguinar)
        {
            if (!state.sanguinarUp)
            {
                state.sanguinarUp = true;
                state.sanguinarStartMs = now;
                state.hasSeenRoar = false;
                state.sawRoarCast = false;
                state.roarWasReady = false;
                dirty = true;
            }
            bool const castingRoar = CurrentCast(fight.sanguinar, KP::SPELL_BELLOWING_ROAR) != nullptr;
            bool const roarReady = fight.sanguinar->IsSpellReady(KP::SPELL_BELLOWING_ROAR);
            if (castingRoar && !state.sawRoarCast) { state.sawRoarCast = true; dirty = true; }
            if (roarReady && !state.roarWasReady) { state.roarWasReady = true; dirty = true; }
            if (!castingRoar && !roarReady && (state.sawRoarCast || state.roarWasReady))
            {
                state.lastRoarLandedMs = now;
                state.hasSeenRoar = true;
                state.sawRoarCast = false;
                state.roarWasReady = false;
                dirty = true;
            }
        }
        else if (state.sanguinarUp)
        {
            state.sanguinarUp = false;
            state.sawRoarCast = false;
            state.roarWasReady = false;
            dirty = true;
        }
        if (!fight.weapons.empty())
        {
            std::vector<KP::TankCandidate> candidates;
            for (Player* t : fight.tanks)
            {
                PlayerbotAI* tai = t->GetPlayerbotAI();
                candidates.push_back({ uint8_t(t->getClass()), tai && IsMaintank(tai), tai && IsOfftank(tai),
                    t->GetMaxHealth(), t->GetObjectGuid().GetRawValue() });
            }
            int const devIdx = KP::PickDevastationTank(candidates.data(), int(candidates.size()));
            int const aoeIdx = KP::PickWeaponAoeTank(candidates.data(), int(candidates.size()), devIdx);
            if (devIdx >= 0 && devIdx < int(fight.tanks.size())) fight.devastationTank = fight.tanks[devIdx];
            if (aoeIdx >= 0 && aoeIdx < int(fight.tanks.size())) fight.weaponAoeTank = fight.tanks[aoeIdx];
            if (fight.longbow)
            {
                RoomInfo const room = Room(Boss::Kaelthas);
                for (Player* member : Members(bot))
                {
                    PlayerbotAI* memberAi = member->GetPlayerbotAI();
                    if (member->getClass() != CLASS_HUNTER || !memberAi || memberAi->IsRealPlayer() || !member->IsAlive() ||
                        D2(member, room.x, room.y) >= room.range || member->HasCharmer()) continue;
                    if (member->GetObjectGuid() == state.longbowHunterGuid) { fight.longbowHunter = member; break; }
                    if (!fight.longbowHunter || member->GetMaxHealth() > fight.longbowHunter->GetMaxHealth() ||
                        (member->GetMaxHealth() == fight.longbowHunter->GetMaxHealth() &&
                            member->GetObjectGuid() < fight.longbowHunter->GetObjectGuid()))
                        fight.longbowHunter = member;
                }
                ObjectGuid const picked = fight.longbowHunter ? fight.longbowHunter->GetObjectGuid() : ObjectGuid();
                if (picked != state.longbowHunterGuid) { state.longbowHunterGuid = picked; dirty = true; }
                if (fight.longbowHunter)
                {
                    auto& table = fight.longbow->getThreatManager();
                    float const hunterThreat = table.getThreat(fight.longbowHunter);
                    float bestOther = 0.0f;
                    for (HostileReference* ref : table.getThreatList())
                        if (ref && ref->getTarget() && ref->getTarget() != fight.longbowHunter)
                            bestOther = std::max(bestOther, ref->getThreat());
                    fight.longbowSettled = fight.longbow->GetVictim() == fight.longbowHunter ||
                        KP::CapernianLead(hunterThreat, bestOther);
                }
            }
            else if (state.longbowHunterGuid)
            {
                state.longbowHunterGuid.Clear();
                dirty = true;
            }
        }
        else if (state.longbowHunterGuid)
        {
            state.longbowHunterGuid.Clear();
            dirty = true;
        }
        bool const attackable = !Uninteractible(kael) && !kael->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_IMMUNE_TO_PLAYER);
        if (!fight.weapons.empty() && !state.sawWeapons) { state.sawWeapons = true; dirty = true; }
        // Kael only takes damage once he fights, so a hurt Kael proves phase 4 for a bot that joined late.
        if (!state.sawSolo && (attackable || kael->GetHealthPercent() < 99.0f)) { state.sawSolo = true; dirty = true; }
        if (state.sawSolo && !state.kaelTransition && (!attackable || kael->GetHealthPercent() < 49.0f) &&
            kael->GetHealthPercent() < 51.0f) { state.kaelTransition = true; dirty = true; }
        bool const gravity = state.kaelTransition && (bot->HasAura(KP::SPELL_GRAVITY_LAPSE_FLY) || !fight.vapors.empty());
        fight.barrier = kael->HasAura(KP::SPELL_SHOCK_BARRIER);
        fight.kaelPhase = KP::PhaseOf(attackable, !fight.weapons.empty(), state.sawWeapons, state.sawSolo, state.kaelTransition, gravity);
        if (fight.sanguinar)
        {
            bool const castingRoar = CurrentCast(fight.sanguinar, KP::SPELL_BELLOWING_ROAR) != nullptr;
            bool const roarReady = fight.sanguinar->IsSpellReady(KP::SPELL_BELLOWING_ROAR);
            uint32 const sinceStart = WorldTimer::getMSTimeDiff(state.sanguinarStartMs, now);
            uint32 const sinceLast = state.hasSeenRoar ? WorldTimer::getMSTimeDiff(state.lastRoarLandedMs, now) : 0u;
            fight.tremorWindow = ShamanCoversSanguinar(bot, fight) && KP::TremorPreemptWindow(true, fight.kaelPhase,
                castingRoar, roarReady, SubgroupFeared(bot), state.hasSeenRoar, sinceStart, sinceLast);
        }
    }

    // ---- Threat --------------------------------------------------------------
    bool BossThreatReady(Player* bot, Encounter const& fight)
    {
        Unit* boss = fight.boss;
        if (!boss || IsGroupTank(fight, bot)) return true;
        Unit* victim = boss->GetVictim();
        bool const tankHolds = victim && IsGroupTank(fight, victim);
        auto& threat = boss->getThreatManager();
        float const tank = tankHolds ? threat.getThreat(victim) : 0.0f;
        float own = threat.getThreat(bot);
        if (Pet* pet = bot->GetPet()) own = std::max(own, threat.getThreat(pet));
        switch (fight.kind)
        {
            case Boss::Alar:
                // Phase 1: only the owner of the current platform counts as holding him.
                if (fight.alarPhase == AP::Phase::One)
                {
                    Pet* pet = bot->GetPet();
                    bool const inReach = AP::InReach2D(D2(bot, boss->GetPositionX(), boss->GetPositionY())) ||
                        (pet && pet->IsAlive() && AP::InReach2D(D2(pet, boss->GetPositionX(), boss->GetPositionY())));
                    float const holderThreat = victim ? threat.getThreat(victim) : 0.0f;
                    return AP::PhaseOneThreatReady(own, holderThreat, AP::PhaseOneHolder(TankIndex(fight, victim), fight.platform,
                        std::min<int>(2, int(fight.tanks.size()))), inReach);
                }
                return AP::ThreatReady(own, tank, tankHolds);
            case Boss::VoidReaver:
            {
                float backup = 0.0f;
                for (Player* candidate : fight.tanks)
                    if (candidate != victim && boss->CanReachWithMeleeAttack(candidate))
                        backup = std::max(backup, threat.getThreat(candidate));
                if (Pet* pet = bot->GetPet())
                    if (pet->IsAlive() && !VP::ThreatReady(threat.getThreat(pet), tank, backup, tankHolds, true))
                        return false;
                return VP::ThreatReady(threat.getThreat(bot), tank, backup, tankHolds, boss->CanReachWithMeleeAttack(bot));
            }
            case Boss::Solarian: return SP::ThreatReady(own, tank, tankHolds);
            case Boss::Kaelthas: return KP::ThreatReady(own, tank, tankHolds);
            default: return true;
        }
    }

    // ---- Al'ar roles ---------------------------------------------------------
    int PlatformTanks(Encounter const& fight) { return std::min<int>(2, int(fight.tanks.size())); }
    bool AlarFloorPhase(Encounter const& fight)
    {
        return fight.kind == Boss::Alar && (fight.alarPhase == AP::Phase::Two || fight.alarPhase == AP::Phase::DiveBomb);
    }
    Player* EmberTank(Encounter const& fight)
    {
        // Before (2026-11-22): only a third living tank handled Embers; with two left (07:13 Ikpi
        // died) phase 2 had no Ember tank, no parking spot and no ranged Ember kills.
        // if (fight.tanks.size() >= 3) return fight.tanks[2];
        // return nullptr;
        int const victim = fight.boss ? TankIndex(fight, fight.boss->GetVictim()) : -1;
        int const i = AP::EmberHandlerIndex(int(fight.tanks.size()), AlarFloorPhase(fight), victim);
        return i >= 0 && i < int(fight.tanks.size()) ? fight.tanks[i] : nullptr;
    }
    // Phase 1 with two tanks the one waiting at the next platform also picks up embers;
    // in phase 2 the second tank does when there is no third.
    bool EmberDuty(Encounter const& fight, Player* bot)
    {
        if (EmberTank(fight)) return bot == EmberTank(fight);
        int const ti = TankIndex(fight, bot);
        if (ti < 0) return false;
        if (!fight.boss || fight.alarPhase == AP::Phase::One || fight.alarPhase == AP::Phase::Quills)
            return PlatformTanks(fight) >= 2 && ti != AP::PlatformOwner(fight.platform, PlatformTanks(fight));
        return ti == 1 && fight.boss->GetVictim() != bot;
    }
    bool AlarBossAttackable(Encounter const& fight)
    {
        return fight.boss && fight.alarPhase != AP::Phase::Rebirth && fight.alarPhase != AP::Phase::DiveBomb &&
            !Uninteractible(fight.boss);
    }
    bool OnLedge(Player* bot, int platform)
    {
        AP::Point const& t = AP::TANK_SPOTS[std::clamp(platform, 0, AP::PLATFORM_COUNT - 1)];
        return D2(bot, t.x, t.y) < 10.0f && bot->GetPositionZ() > t.z - 4.0f;
    }
    Player* AlarHolder(Encounter const& fight)
    {
        Unit* victim = fight.boss ? fight.boss->GetVictim() : nullptr;
        return victim && victim->IsPlayer() && IsGroupTank(fight, victim) ? static_cast<Player*>(victim) : nullptr;
    }

    float LowestEmberHp(Encounter const& fight)
    {
        float lowest = 100.0f;
        for (Unit* ember : fight.embers)
            if (ember && ember->IsAlive()) lowest = std::min(lowest, ember->GetHealthPercent());
        return lowest;
    }
    // Quills downtime Ember kill (2026-11-22): a third tank holding the Embers.
    bool QuillsEmberKill(Encounter const& fight)
    {
        if (fight.alarPhase != AP::Phase::Quills || fight.alarCatch < 0 || fight.embers.empty()) return false;
        Player* tank = EmberTank(fight);
        if (!tank) return false;
        for (Unit* ember : fight.embers)
            if (ember && ember->IsAlive() && ember->GetVictim() == tank) return true;
        return false;
    }
    float NearestPatchToBoss(Encounter const& fight)
    {
        float best = 1000.0f;
        if (!fight.boss) return best;
        for (Unit* patch : fight.patches)
            best = std::min(best, D2(fight.boss, patch->GetPositionX(), patch->GetPositionY()));
        return best;
    }

    bool EmberClearOfMeleeAndTanks(PlayerbotAI* ai, Encounter const& fight, Unit* ember);
    bool AlarFloorDamageAllowed(PlayerbotAI* ai, Encounter const& fight, Unit* ember, Role role);

    // 2026-12-01 (21:20 pull): the tank that owns the advisor this non-tank bot holds, else null.
    // Sanguinar / Telonicus are only fought on their tank; the holder runs to him.
    Player* RunToTankTarget(Encounter const& fight, Player* bot)
    {
        if (!bot || TankIndex(fight, bot) >= 0) return nullptr;
        for (Unit* advisor : fight.advisors)
        {
            uint32 const entry = advisor->GetEntry();
            if ((entry != KP::NPC_SANGUINAR && entry != KP::NPC_TELONICUS) || advisor->GetVictim() != bot) continue;
            int const owner = KP::CouncilTankFor(entry, int(fight.tanks.size()));
            if (owner >= 0 && owner < int(fight.tanks.size()) && fight.tanks[owner]->IsAlive() && fight.tanks[owner] != bot)
                return fight.tanks[owner];
        }
        return nullptr;
    }

    bool AttackAllowed(PlayerbotAI* ai, Encounter const& fight, Unit* target)
    {
        Player* bot = ai->GetBot();
        Role const role = RoleOf(ai, fight, bot);
        if (role == Role::Healer) return false;
        uint32 const entry = target->GetEntry();
        switch (fight.kind)
        {
            case Boss::Alar:
                if (entry == AP::NPC_FLAME_PATCH) return false;
                // Phase 1: no DPS attacks Embers (only the Ember tank holds aggro on them).
                // Phase 2: ranged DPS burn Embers held by the Ember tank; melee stay on Al'ar.
                if (entry == AP::NPC_EMBER)
                {
                    if (EmberDuty(fight, bot))
                        return !AlarFloorPhase(fight) || target->GetVictim() != bot ||
                            AP::MayStackEmbers(target->GetHealthPercent()) || EmberClearOfMeleeAndTanks(ai, fight, target);
                    if (fight.alarPhase == AP::Phase::Quills && QuillsEmberKill(fight))
                        return role == Role::Ranged || (role == Role::Melee && AP::MeleeMayHitEmberInQuills(LowestEmberHp(fight)));
                    return AlarFloorDamageAllowed(ai, fight, target, role);
                }
                if (target != fight.boss) return true;
                if (!AlarBossAttackable(fight)) return false;
                if (role == Role::Tank) return true;
                if (role == Role::Melee && fight.alarPhase == AP::Phase::One && !OnLedge(bot, fight.platform)) return false;
                // 21:46-21:49: melee at his feet stood in the patch he was walked off.
                if (role == Role::Melee && fight.alarPhase == AP::Phase::Two && AP::MeleeHoldForPatch(NearestPatchToBoss(fight))) return false;
                return BossThreatReady(bot, fight);
            case Boss::VoidReaver:
                return target != fight.boss || role == Role::Tank || BossThreatReady(bot, fight);
            case Boss::Solarian:
                if (entry == SP::NPC_SPOTLIGHT) return false;
                if (target != fight.boss) return true;
                return fight.solPhase != SP::Phase::Split &&
                    (role == Role::Tank || fight.tanks.empty() || BossThreatReady(bot, fight));
            case Boss::Kaelthas:
            {
                if (entry == KP::NPC_FLAME_STRIKE || entry == KP::NPC_NETHER_VAPOR) return false;
                if (target == fight.boss)
                    return KP::KaelFight(fight.kaelPhase) && (role == Role::Tank || BossThreatReady(bot, fight));
                if (KP::IsAdvisor(entry))
                {
                    if (Feigning(target)) return false;
                    // Before (2026-12-01):
                    // if (entry == KP::NPC_CAPERNIAN)
                    //     return role == Role::Ranged ||
                    //         (role == Role::Tank && KP::CouncilTankFor(entry, int(fight.tanks.size())) == TankIndex(fight, bot));
                    // Her warlock always; the other ranged once she stands at the back (a hunter
                    // also while its Misdirection still feeds the warlock); melee never.
                    if (entry == KP::NPC_CAPERNIAN)
                    {
                        bool const hasWarlock = fight.capernianWarlock != nullptr;
                        if (role == Role::Tank)
                            return KP::CouncilTankFor(entry, int(fight.tanks.size()), hasWarlock) == TankIndex(fight, bot);
                        bool const mdFeed = hasWarlock && bot->getClass() == CLASS_HUNTER &&
                            bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION);
                        return mdFeed || KP::CapernianDamage(bot == fight.capernianWarlock, role == Role::Ranged, hasWarlock,
                            fight.capernianSettled);
                    }
                    // 2026-12-01 (21:20 / 21:37 pulls): Sanguinar / Telonicus: DPS waits until a tank is the
                    // victim with real threat and stays under 85% of it; emergency handover to another holding
                    // tank (>= 600 threat) if the owning tank is down/CC'd.
                    if (entry == KP::NPC_SANGUINAR || entry == KP::NPC_TELONICUS)
                    {
                        int const owner = KP::CouncilTankFor(entry, int(fight.tanks.size()));
                        if (role == Role::Tank || owner < 0 || owner >= int(fight.tanks.size()))
                            return true;
                        Unit* const victim = target->GetVictim();
                        Player* const ownerTank = fight.tanks[owner];
                        auto& table = target->getThreatManager();
                        float own = table.getThreat(bot);
                        if (Pet* pet = bot->GetPet()) own = std::max(own, table.getThreat(pet));
                        if (ownerTank->IsAlive() && !ownerTank->IsCrowdControlled())
                        {
                            if (victim == ownerTank)
                                return KP::AdvisorThreatReady(own, table.getThreat(ownerTank), true);
                        }
                        if (victim && victim->IsPlayer() && IsGroupTank(fight, victim))
                        {
                            Player* const holder = static_cast<Player*>(victim);
                            float const holderThreat = table.getThreat(holder);
                            return holderThreat >= KP::ADVISOR_EMERGENCY_THREAT && own < holderThreat * KP::ADVISOR_DPS_RATIO;
                        }
                        return !ownerTank->IsAlive() && fight.tanks.empty();
                    }
                    return true;
                }
                if (KP::IsWeapon(entry))
                {
                    if (entry == KP::NPC_LONGBOW && fight.longbowHunter)
                    {
                        if (bot == fight.longbowHunter) return true;
                        if (role == Role::Tank || role == Role::Melee) return false;
                        auto& table = target->getThreatManager();
                        float own = table.getThreat(bot);
                        if (Pet* pet = bot->GetPet()) own = std::max(own, table.getThreat(pet));
                        return fight.longbowSettled && KP::CapernianDpsSafe(own, table.getThreat(fight.longbowHunter));
                    }
                    if (entry == KP::NPC_DEVASTATION)
                    {
                        if (role == Role::Tank)
                            return bot == fight.devastationTank || !fight.devastationTank ||
                                (!IsGroupTank(fight, target->GetVictim()) && fight.devastationTank->IsCrowdControlled());
                        if (role == Role::Melee)
                            return !HasNonDevastationWeapon(fight) && !target->HasAura(KP::SPELL_DEVASTATION_WHIRLWIND) &&
                                IsGroupTank(fight, target->GetVictim());
                        if (fight.tanks.empty()) return true;
                        Unit* const victim = target->GetVictim();
                        if (!victim || !IsGroupTank(fight, victim)) return false;
                        auto& table = target->getThreatManager();
                        float own = table.getThreat(bot);
                        if (Pet* pet = bot->GetPet()) own = std::max(own, table.getThreat(pet));
                        return table.getThreat(victim) >= KP::WEAPON_TANK_THREAT && own < table.getThreat(victim) * KP::ADVISOR_DPS_RATIO;
                    }
                    if (role == Role::Tank)
                        return bot == fight.weaponAoeTank || !fight.weaponAoeTank ||
                            (!IsGroupTank(fight, target->GetVictim()) && bot != fight.devastationTank);
                    if (fight.tanks.empty()) return true;
                    Unit* const victim = target->GetVictim();
                    if (victim && IsGroupTank(fight, victim))
                    {
                        auto& table = target->getThreatManager();
                        float own = table.getThreat(bot);
                        if (Pet* pet = bot->GetPet()) own = std::max(own, table.getThreat(pet));
                        return table.getThreat(victim) >= KP::WEAPON_TANK_THREAT && own < table.getThreat(victim) * KP::ADVISOR_DPS_RATIO;
                    }
                    return !fight.weaponAoeTank || !fight.weaponAoeTank->IsAlive();
                }
                if (entry == KP::NPC_PHOENIX) return role != Role::Melee;
                return true;
            }
            default:
                return true;
        }
    }

    Unit* Nearest(Player* bot, std::vector<Unit*> const& units, float range, std::function<bool(Unit*)> const& pick)
    {
        Unit* best = nullptr;
        float bestDistance = range;
        for (Unit* unit : units)
        {
            if (!pick(unit)) continue;
            float const d = D3(bot, unit);
            if (d < bestDistance || (best && d == bestDistance && unit->GetObjectGuid() < best->GetObjectGuid()))
            {
                best = unit;
                bestDistance = d;
            }
        }
        return best;
    }

    // True when this Ember is at least EMBER_CLEAR (17.5 yd, 3D) from every living
    // platform tank and melee DPS in the room, so killing it will not Ember Blast them.
    bool EmberClearOfMeleeAndTanks(PlayerbotAI* ai, Encounter const& fight, Unit* ember)
    {
        if (!ember) return false;
        Player* bot = ai->GetBot();
        Player* emberTank = EmberTank(fight);
        RoomInfo const room = Room(Boss::Alar);
        for (Player* member : Members(bot))
        {
            if (member == emberTank || D2(member, room.x, room.y) >= room.range) continue;
            Role const r = RoleOf(ai, fight, member);
            if (r == Role::Tank || r == Role::Melee)
                if (D3(member, ember) < AP::EMBER_CLEAR) return false;
        }
        return true;
    }

    // 2026-11-23: a ranged stays under EMBER_THREAT_CAP of the handler's threat on an Ember the
    // handler holds (07:52:46 an Ember at 25% switched to Sholse and exploded in the raid).
    bool EmberThreatReady(Player* bot, Unit* ember, Player* handler)
    {
        if (!handler || !ember || ember->GetVictim() != handler) return true;
        auto& threat = ember->getThreatManager();
        float own = threat.getThreat(bot);
        if (Pet* pet = bot->GetPet()) own = std::max(own, threat.getThreat(pet));
        return AP::EmberThreatOk(own, threat.getThreat(handler));
    }
    bool AlarEmberIsolated(PlayerbotAI* ai, Encounter const& fight, Unit* ember)
    {
        if (ember->GetPositionZ() > AP::LEDGE_HEIGHT) return false;
        if (fight.alarPhase == AP::Phase::Two && D3(ember, fight.boss) < AP::PARK_BOSS_CLEAR) return false;
        return EmberClearOfMeleeAndTanks(ai, fight, ember);
    }

    bool AlarSwapDue(Encounter const& fight, Player* bot)
    {
        Player* holder = AlarHolder(fight);
        return fight.alarPhase == AP::Phase::Two && fight.tanks.size() == 2 && holder && holder != bot &&
            holder->HasAura(AP::SPELL_MELT_ARMOR) && !bot->HasAura(AP::SPELL_MELT_ARMOR);
    }

    bool AlarWithdrawingEmbers(PlayerbotAI* ai, Encounter const& fight, Player* handler)
    {
        if (!handler || AP::MayStackEmbers(LowestEmberHp(fight))) return false;
        return std::any_of(fight.embers.begin(), fight.embers.end(), [&](Unit* ember)
        {
            return ember->GetVictim() == handler && !AP::MayStackEmbers(ember->GetHealthPercent()) &&
                !AlarEmberIsolated(ai, fight, ember);
        });
    }

    bool AlarFloorDamageAllowed(PlayerbotAI* ai, Encounter const& fight, Unit* ember, Role role)
    {
        // Before: normal phase-two ranged focus changed whenever an Ember crossed range or threat limits.
        if (role != Role::Ranged && role != Role::Melee) return false;
        Player* handler = EmberTank(fight);
        Player* bot = ai->GetBot();
        if (fight.alarPhase == AP::Phase::One)
            return role == Role::Ranged && handler && ember->GetVictim() == handler &&
                handler->GetPositionZ() <= AP::LEDGE_HEIGHT && AlarEmberIsolated(ai, fight, ember) &&
                EmberThreatReady(bot, ember, handler);
        if (fight.alarPhase != AP::Phase::DiveBomb || !IsGroupTank(fight, ember->GetVictim()) ||
            ember->GetPositionZ() > AP::LEDGE_HEIGHT || AlarWithdrawingEmbers(ai, fight, handler) ||
            (handler && !AP::MayStackEmbers(LowestEmberHp(fight)) && sServerFacade.isMoving(handler))) return false;
        auto* holder = static_cast<Player*>(ember->GetVictim());
        // A dying add cannot be a melee chase target even once it has been parked to detonate.
        bool const melee = role == Role::Melee;
        bool const isolated = !melee && AlarEmberIsolated(ai, fight, ember);
        return AP::MayFinishDiveEmber(melee, isolated, ember->GetHealthPercent()) &&
            (melee || EmberThreatReady(bot, ember, holder));
    }

    Unit* AlarFloorFocus(PlayerbotAI* ai, Encounter const& fight, Role role, float range)
    {
        Player* bot = ai->GetBot();
        Unit* lowest = nullptr;
        for (Unit* ember : fight.embers)
        {
            if (D3(bot, ember) > range || !bot->IsWithinLOSInMap(ember) ||
                !AlarFloorDamageAllowed(ai, fight, ember, role)) continue;
            if (!lowest || ember->GetHealthPercent() < lowest->GetHealthPercent() ||
                (ember->GetHealthPercent() == lowest->GetHealthPercent() && ember->GetObjectGuid() < lowest->GetObjectGuid()))
                lowest = ember;
        }
        return lowest;
    }

    bool AlarCanApproachLooseEmber(PlayerbotAI* ai, Encounter const& fight, Unit* ember)
    {
        Player* bot = ai->GetBot();
        bool const carryingDying = std::any_of(fight.embers.begin(), fight.embers.end(), [bot](Unit* e)
        {
            return e->GetVictim() == bot && !AP::MayStackEmbers(e->GetHealthPercent());
        });
        return !carryingDying || (D3(bot, ember) <= 10.0f && AlarEmberIsolated(ai, fight, ember));
    }

    Unit* AlarLooseEmber(Player* bot, Encounter const& fight, float range,
        std::function<bool(Unit*)> const& reachable)
    {
        Unit* loose = Nearest(bot, fight.embers, range, [&](Unit* ember)
        {
            return ember->GetVictim() != bot && !IsGroupTank(fight, ember->GetVictim()) && reachable(ember);
        });
        if (loose) return loose;
        return Nearest(bot, fight.embers, range, [&](Unit* ember)
        {
            return ember->GetVictim() != bot && reachable(ember);
        });
    }

    // 2026-11-23: phase 1 at 0 health he casts Ember Blast 34341 around himself.
    bool AlarP1Blast(Encounter const& fight)
    {
        return fight.kind == Boss::Alar && fight.boss && fight.alarPhase == AP::Phase::One &&
            AP::P1BlastImminent(fight.boss->GetHealthPercent());
    }
    bool PlatformOwnerIs(Encounter const& fight, Player* bot)
    {
        int const owner = AP::PlatformOwner(fight.platform, PlatformTanks(fight));
        return owner >= 0 && owner < int(fight.tanks.size()) && fight.tanks[owner] == bot;
    }

    Unit* AlarTarget(PlayerbotAI* ai, Encounter const& fight)
    {
        Player* bot = ai->GetBot();
        Role const role = RoleOf(ai, fight, bot);
        int const ti = TankIndex(fight, bot);
        Unit* boss = AlarBossAttackable(fight) ? fight.boss : nullptr;
        bool const phaseOne = fight.alarPhase == AP::Phase::One || fight.alarPhase == AP::Phase::Quills;
        Player* emberTank = EmberTank(fight);
        auto needsPickup = [&](Unit* ember)
        {
            return AP::EmberNeedsPickup(emberTank != nullptr, emberTank && ember->GetVictim() == emberTank,
                IsGroupTank(fight, ember->GetVictim()));
        };
        if (role == Role::Tank)
        {
            // During Flame Quills Al'ar is 42 yd up in the air: platform tanks and the catch
            // tank stage at the ramp feet / catch spot instead of chasing him or far embers.
            if (fight.alarPhase == AP::Phase::Quills)
            {
                // 2026-11-22: the Ember tank keeps its Embers through the quills (kill spot)
                // instead of leaving them for the catch spot (21:41: four Embers killed it).
                float const range = bot == emberTank ? 60.0f : 20.0f;
                if (EmberDuty(fight, bot))
                {
                    if (Unit* ember = Nearest(bot, fight.embers, range, needsPickup)) return ember;
                    if (Unit* ember = Nearest(bot, fight.embers, range, [bot](Unit* e) { return e->GetVictim() == bot; })) return ember;
                }
                return nullptr;
            }
            if (AlarSwapDue(fight, bot)) return boss;
            if (EmberDuty(fight, bot))
            {
                // Dedicated 3rd tank scans the whole room for any Ember not yet on it (including
                // Embers hitting a platform tank). While catching Al'ar under platform 0/3 right
                // after Quills, stay within 20 yd so it doesn't abandon the catch spot. In phase 2,
                // keep a dying Ember (< 35% HP) parked on the ring rather than dragging it.
                bool const catching = bot == emberTank && phaseOne && fight.alarCatch == fight.platform;
                float const scanRange = catching ? 20.0f : (bot == emberTank ? 150.0f : 45.0f);
                // Before: any dying Ember blocked pickup across the entire room.
                if (phaseOne)
                {
                    if (Unit* ember = Nearest(bot, fight.embers, scanRange, needsPickup)) return ember;
                }
                else if (!AlarWithdrawingEmbers(ai, fight, bot))
                {
                    if (Unit* ember = AlarLooseEmber(bot, fight, scanRange, [&](Unit* e)
                        { return needsPickup(e) && AlarCanApproachLooseEmber(ai, fight, e); })) return ember;
                }
                if (Unit* ember = Nearest(bot, fight.embers, scanRange,
                    [&](Unit* e) { return e->GetVictim() == bot && AttackAllowed(ai, fight, e); })) return ember;
                if (bot == emberTank) return nullptr;
            }
            if (phaseOne)
                return ti == AP::PlatformOwner(fight.platform, PlatformTanks(fight)) ? boss : nullptr;
            return boss;
        }
        // Quills downtime: kill the Embers the Ember tank holds on the kill spot. Melee help
        // while every Ember is above 35%; ranged land killing blows only when clear.
        if (fight.alarPhase == AP::Phase::Quills && QuillsEmberKill(fight))
        {
            if (role == Role::Melee)
            {
                if (!AP::MeleeMayHitEmberInQuills(LowestEmberHp(fight))) return nullptr;
                return Nearest(bot, fight.embers, 80.0f, [emberTank](Unit* e) { return e->GetVictim() == emberTank; });
            }
            Unit* best = nullptr;
            float bestHp = 200.0f;
            for (Unit* ember : fight.embers)
            {
                if (!ember || D3(bot, ember) > 45.0f || !bot->IsWithinLOSInMap(ember)) continue;
                if (!AP::RangedMayHitEmberInQuills(ember->GetVictim() == emberTank, EmberClearOfMeleeAndTanks(ai, fight, ember),
                    ember->GetHealthPercent())) continue;
                if (!EmberThreatReady(bot, ember, emberTank)) continue;     // 2026-11-23
                if (!best || ember->GetHealthPercent() < bestHp) { best = ember; bestHp = ember->GetHealthPercent(); }
            }
            return best;
        }
        // Phase 2 on the ground: keep direct DPS and pets on Al'ar. DoTs are cast
        // on explicit Ember targets by AlarSupport without changing combat focus.
        if (fight.alarPhase == AP::Phase::DiveBomb)
            return AlarFloorFocus(ai, fight, role, role == Role::Melee ?
                std::max(0.0f, sPlayerbotAIConfig.sightDistance - 2.0f) : AP::DIVE_RANGED_MAX);
        if (fight.alarPhase == AP::Phase::One && role == Role::Ranged)
            if (Unit* ember = AlarFloorFocus(ai, fight, role, AP::DIVE_RANGED_MAX)) return ember;
        return boss && AttackAllowed(ai, fight, boss) ? boss : nullptr;
    }

    Player* SolarianBossTank(Encounter const& fight)
    {
        Unit* victim = fight.boss->GetVictim();
        if (IsGroupTank(fight, victim)) return static_cast<Player*>(victim);
        return fight.tanks.empty() ? nullptr : fight.tanks.front();
    }

    Player* SolarianPriestTank(Encounter const& fight, Unit* priest)
    {
        // Keep a priest with a tank already holding it. Assign loose priests
        // using the live roster, with the boss tank reserved for Solarian.
        Player* bossTank = SolarianBossTank(fight);
        Unit* victim = priest->GetVictim();
        if (victim != bossTank && IsGroupTank(fight, victim)) return static_cast<Player*>(victim);
        auto const it = std::find(fight.priests.begin(), fight.priests.end(), priest);
        if (it == fight.priests.end()) return nullptr;
        int slot = SP::PriestTank(unsigned(it - fight.priests.begin()), int(fight.tanks.size())) - 1;
        for (Player* tank : fight.tanks)
            if (tank != bossTank && slot-- == 0) return tank;
        return nullptr;
    }

    Player* SolarianAgentTank(Encounter const& fight, Unit* agent)
    {
        Player* bossTank = fight.solPhase == SP::Phase::Split ? nullptr : SolarianBossTank(fight);
        Player* best = nullptr;
        float bestDistance = 0.0f;
        for (Player* tank : fight.tanks)
        {
            if (tank == bossTank || tank->IsCrowdControlled() || tank->HasAura(SP::SPELL_WRATH)) continue;
            float const distance = D3(tank, agent);
            if (!best || distance < bestDistance || (distance == bestDistance && tank->GetObjectGuid() < best->GetObjectGuid()))
            {
                best = tank;
                bestDistance = distance;
            }
        }
        return best;
    }

    int SolarianAddPriority(Encounter const& fight, Unit* unit, SP::Add add)
    {
        Unit* victim = unit->GetVictim();
        bool const healer = victim && victim->IsPlayer() && PlayerbotAI::IsHeal(static_cast<Player*>(victim));
        return SP::KillPriority(add, IsGroupTank(fight, victim), healer);
    }

    Unit* SolarianTarget(PlayerbotAI* ai, Encounter const& fight)
    {
        Player* bot = ai->GetBot();
        Role const role = RoleOf(ai, fight, bot);
        bool const bossUp = fight.solPhase != SP::Phase::Split;
        float const reach = sPlayerbotAIConfig.sightDistance;
        auto inReach = [&](Unit* target) { return D2(bot, target->GetPositionX(), target->GetPositionY()) <= reach; };
        if (role == Role::Tank)
        {
            if (bossUp && SolarianBossTank(fight) == bot) return inReach(fight.boss) ? fight.boss : nullptr;
            for (Unit* priest : fight.priests)
                if (inReach(priest) && !IsGroupTank(fight, priest->GetVictim()) && SolarianPriestTank(fight, priest) == bot)
                    return priest;
            Unit* rescue = nullptr;
            int priority = 0;
            for (Unit* agent : fight.agents)
            {
                if (!inReach(agent) || IsGroupTank(fight, agent->GetVictim()) || SolarianAgentTank(fight, agent) != bot) continue;
                int const score = SolarianAddPriority(fight, agent, SP::Add::Agent) * 100 - int(D3(bot, agent));
                if (score > priority)
                {
                    rescue = agent;
                    priority = score;
                }
            }
            if (rescue) return rescue;
            for (Unit* priest : fight.priests)
                if (inReach(priest) && SolarianPriestTank(fight, priest) == bot) return priest;
            if (Unit* agent = Nearest(bot, fight.agents, reach, [bot](Unit* a) { return a->GetVictim() == bot; })) return agent;
            if (bossUp && inReach(fight.boss)) return fight.boss;
            return Nearest(bot, fight.agents, reach, [](Unit*) { return true; });
        }
        Unit* best = nullptr;
        int bestScore = 0;
        bool const stack = SP::AgentStack(fight.solPhase, unsigned(fight.agents.size()));
        auto consider = [&](Unit* unit, SP::Add add)
        {
            if (!unit || !inReach(unit) || !AttackAllowed(ai, fight, unit) || unit->HasBreakableByDamageCrowdControlAura()) return;
            // Before (2026-11-27): int const score = SP::FocusScore(SolarianAddPriority(fight, unit, add), unit->GetHealthPercent());
            // Melee DPS stay on the Agents in the stack instead of running to the Priests at the spotlights.
            int const priority = SP::StackKillPriority(add, SolarianAddPriority(fight, unit, add), stack, role == Role::Melee);
            int const score = SP::FocusScore(priority, unit->GetHealthPercent());
            if (!best || score > bestScore || (score == bestScore && unit->GetObjectGuid() < best->GetObjectGuid()))
            {
                best = unit;
                bestScore = score;
            }
        };
        for (Unit* priest : fight.priests) consider(priest, SP::Add::Priest);
        for (Unit* agent : fight.agents) consider(agent, SP::Add::Agent);
        if (bossUp) consider(fight.boss, SP::Add::Boss);
        return best;
    }

    Unit* KaelTarget(PlayerbotAI* ai, Encounter const& fight)
    {
        Player* bot = ai->GetBot();
        Role const role = RoleOf(ai, fight, bot);
        int const ti = TankIndex(fight, bot);
        int const tanks = int(fight.tanks.size());
        bool const melee = role == Role::Melee || role == Role::Tank;
        Unit* best = nullptr;
        int bestScore = 0;
        auto consider = [&](Unit* unit, int priority)
        {
            if (!unit || priority <= 0 || !bot->IsWithinDistInMap(unit, 185.0f) || !AttackAllowed(ai, fight, unit)) return;
            int score = priority * 100 - int(D3(bot, unit));
            if (!melee && !bot->IsWithinLOSInMap(unit)) score -= 5000;
            if (!best || score > bestScore || (score == bestScore && unit->GetObjectGuid() < best->GetObjectGuid()))
            {
                best = unit;
                bestScore = score;
            }
        };
        switch (fight.kaelPhase)
        {
            case KP::Phase::Advisors:
            case KP::Phase::Council:
                // 2026-12-01: her warlock tank stays on Capernian; a hunter whose Misdirection
                // still feeds the warlock shoots her.
                if (fight.capernian && (bot == fight.capernianWarlock ||
                    (fight.capernianWarlock && bot->getClass() == CLASS_HUNTER &&
                        bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION))) && AttackAllowed(ai, fight, fight.capernian))
                    return fight.capernian;
                if (role == Role::Tank)
                    for (Unit* advisor : fight.advisors)
                        // Before (2026-12-01): if (KP::CouncilTankFor(advisor->GetEntry(), tanks) == ti) return advisor;
                        if (KP::CouncilTankFor(advisor->GetEntry(), tanks, fight.capernianWarlock != nullptr) == ti) return advisor;
                for (Unit* advisor : fight.advisors) consider(advisor, KP::AdvisorPriority(advisor->GetEntry(), melee));
                return best;
            case KP::Phase::Weapons:
                if (bot == fight.longbowHunter && fight.longbow)
                    return fight.longbow;
                if (role == Role::Tank)
                {
                    if (bot == fight.devastationTank && fight.devastation)
                        return fight.devastation;
                    if (bot == fight.weaponAoeTank)
                    {
                        if (Unit* loosePack = Nearest(bot, fight.weapons, 185.0f, [&](Unit* w)
                            { return KP::IsPackWeapon(w->GetEntry()) && w->GetVictim() != bot; }))
                            return loosePack;
                        if (fight.cosmicInfuser) return fight.cosmicInfuser;
                        if (fight.staffWeapon) return fight.staffWeapon;
                        if (Unit* myPack = Nearest(bot, fight.weapons, 185.0f, [&](Unit* w)
                            { return KP::IsPackWeapon(w->GetEntry()); }))
                            return myPack;
                        if (fight.devastation && (!fight.devastationTank || !fight.devastationTank->IsAlive()))
                            return fight.devastation;
                        return nullptr;
                    }
                    if (Unit* loosePack = Nearest(bot, fight.weapons, 185.0f, [&](Unit* w)
                        { return KP::IsPackWeapon(w->GetEntry()) && !IsGroupTank(fight, w->GetVictim()); }))
                        return loosePack;
                    if (fight.devastation && !IsGroupTank(fight, fight.devastation->GetVictim()) &&
                        (!fight.devastationTank || !fight.devastationTank->IsAlive() || fight.devastationTank->IsCrowdControlled()))
                        return fight.devastation;
                    if (fight.cosmicInfuser) return fight.cosmicInfuser;
                    if (fight.staffWeapon) return fight.staffWeapon;
                    if (Unit* pack = Nearest(bot, fight.weapons, 185.0f, [&](Unit* w)
                        { return KP::IsPackWeapon(w->GetEntry()); }))
                        return pack;
                    return (!fight.longbowHunter && fight.longbow) ? fight.longbow : nullptr;
                }
                {
                    bool const hasOtherWeapons = HasNonDevastationWeapon(fight);
                    for (Unit* weapon : fight.weapons)
                        consider(weapon, KP::WeaponTargetPriority(weapon->GetEntry(), role == Role::Melee,
                            fight.longbowHunter != nullptr, hasOtherWeapons));
                }
                return best;
            case KP::Phase::Solo:
            case KP::Phase::Ground:
            case KP::Phase::Gravity:
                if (role == Role::Tank)
                {
                    if (ti == 0) return AttackAllowed(ai, fight, fight.boss) ? fight.boss : nullptr;
                    if (Unit* phoenix = Nearest(bot, fight.phoenixes, 45.0f, [&](Unit* f) { return !IsGroupTank(fight, f->GetVictim()); }))
                        return phoenix;
                    if (Unit* phoenix = Nearest(bot, fight.phoenixes, 45.0f, [bot](Unit* f) { return f->GetVictim() == bot; }))
                        return phoenix;
                }
                for (Unit* egg : fight.eggs) consider(egg, KP::KaelPriority(KP::KaelAdd::Egg, melee, fight.barrier));
                for (Unit* phoenix : fight.phoenixes) consider(phoenix, KP::KaelPriority(KP::KaelAdd::Phoenix, role == Role::Melee, fight.barrier));
                consider(fight.boss, KP::KaelPriority(KP::KaelAdd::Kael, melee, fight.barrier));
                return best;
            default:
                return nullptr;
        }
    }

    // ---- Taunts --------------------------------------------------------------
    // Which encounter unit this tank may taunt off someone else right now.
    bool TauntAllowed(PlayerbotAI* ai, Encounter const& fight, Unit* enemy)
    {
        Player* bot = ai->GetBot();
        int const ti = TankIndex(fight, bot);
        if (ti < 0 || !enemy || enemy->GetVictim() == bot) return false;
        Unit* victim = enemy->GetVictim();
        switch (fight.kind)
        {
            case Boss::Alar:
                if (enemy->GetEntry() == AP::NPC_EMBER)
                {
                    if (!EmberDuty(fight, bot)) return false;
                    Player* emberTank = EmberTank(fight);
                    return AP::EmberNeedsPickup(emberTank != nullptr, emberTank && victim == emberTank, IsGroupTank(fight, victim));
                }
                if (enemy != fight.boss || !AlarBossAttackable(fight)) return false;
                if (fight.alarPhase == AP::Phase::One)
                    return !enemy->movespline->Finalized() ? false : ti == AP::PlatformOwner(fight.platform, PlatformTanks(fight));
                if (ti > 1) return false;
                {
                    Player* holder = AlarHolder(fight);
                    bool const selfMelt = bot->HasAura(AP::SPELL_MELT_ARMOR);
                    if (!holder) return ti == 0 ? !selfMelt : (fight.tanks[0]->HasAura(AP::SPELL_MELT_ARMOR) && !selfMelt);
                    return AP::ShouldTaunt(holder->HasAura(AP::SPELL_MELT_ARMOR), selfMelt, holder == bot);
                }
            case Boss::VoidReaver:
                // Knock Away hands him to the next tank on threat: only a loose boss is taunted.
                return enemy == fight.boss && ti == 0 && !IsGroupTank(fight, victim);
            case Boss::Solarian:
                if (enemy->HasBreakableByDamageCrowdControlAura() || IsGroupTank(fight, victim)) return false;
                if (enemy == fight.boss) return fight.solPhase != SP::Phase::Split && SolarianBossTank(fight) == bot;
                if (enemy->GetEntry() == SP::NPC_PRIEST) return SolarianPriestTank(fight, enemy) == bot;
                if (enemy->GetEntry() == SP::NPC_AGENT) return SolarianAgentTank(fight, enemy) == bot;
                return false;
            case Boss::Kaelthas:
            {
                if (enemy == fight.boss) return !IsGroupTank(fight, victim) && ti == 0 && KP::KaelFight(fight.kaelPhase);
                uint32 const entry = enemy->GetEntry();
                if (entry == KP::NPC_THALADRED) return false;      // his fixate overrides any taunt
                if (entry == KP::NPC_SANGUINAR || entry == KP::NPC_TELONICUS)
                {
                    int const owner = KP::CouncilTankFor(entry, int(fight.tanks.size()));
                    if (owner == ti) return true;
                    return !IsGroupTank(fight, victim) && (owner < 0 || owner >= int(fight.tanks.size()) ||
                        !fight.tanks[owner]->IsAlive() || fight.tanks[owner]->IsCrowdControlled());
                }
                if (IsGroupTank(fight, victim)) return false;
                if (KP::IsAdvisor(entry)) return KP::CouncilTankFor(entry, int(fight.tanks.size()), fight.capernianWarlock != nullptr) == ti;
                if (entry == KP::NPC_LONGBOW && fight.longbowHunter) return false;
                if (entry == KP::NPC_DEVASTATION)
                    return bot == fight.devastationTank || !fight.devastationTank || fight.devastationTank->IsCrowdControlled();
                if (KP::IsPackWeapon(entry))
                    return bot == fight.weaponAoeTank || !fight.weaponAoeTank || bot != fight.devastationTank;
                if (KP::IsWeapon(entry) || entry == KP::NPC_PHOENIX) return KaelTarget(ai, fight) == enemy;
                return false;
            }
            default:
                return false;
        }
    }

    // ---- Hazards ---------------------------------------------------------------
    struct Hazard { float x, y, z, radius; };

    bool AlarRebirthBlast(Encounter const& fight, Hazard& blast)
    {
        Unit* boss = fight.boss;
        if (!boss || boss->GetPositionZ() > 8.0f) return false;
        bool const landing = fight.alarPhase == AP::Phase::DiveBomb && (Uninteractible(boss) || CurrentCast(boss, 35369));
        if (fight.alarPhase != AP::Phase::Rebirth && !landing) return false;
        blast = { boss->GetPositionX(), boss->GetPositionY(), boss->GetPositionZ(), AP::REBIRTH_CLEAR };
        return true;
    }

    // Everything this bot must not stand in right now (3D centre + clearance).
    std::vector<Hazard> Hazards(PlayerbotAI* ai, Encounter const& fight)
    {
        Player* bot = ai->GetBot();
        std::vector<Hazard> hazards;
        Role const role = RoleOf(ai, fight, bot);
        switch (fight.kind)
        {
            case Boss::Alar:
            {
                Hazard blast;
                if (AlarRebirthBlast(fight, blast)) hazards.push_back(blast);
                // 2026-11-23: phase 1 below 3% his own Ember Blast is due; everyone but the platform
                // owner leaves 13 yd around him (ledge bots drop: EscapeSpot / FindRoute "blast_drop").
                if (AlarP1Blast(fight) && !PlatformOwnerIs(fight, bot))
                    hazards.push_back({ fight.boss->GetPositionX(), fight.boss->GetPositionY(), fight.boss->GetPositionZ(), AP::P1_BLAST_CLEAR });
                for (Unit* patch : fight.patches)
                    hazards.push_back({ patch->GetPositionX(), patch->GetPositionY(), patch->GetPositionZ(), AP::PATCH_CLEAR });
                // Phase 1: no DPS kills Embers, so never force platform tanks/raid to flee them
                // (19:39:54-19:40:25: a <20% Ember chasing Bemvaen caused a 30 s flame_patch_escape loop).
                // Phase 2: step clear of dying Embers held by the Ember tank, never one chasing this bot.
                if (!EmberDuty(fight, bot))
                    for (Unit* ember : fight.embers)
                        // Before (2026-11-22): if (ember->GetHealthPercent() < 20.0f && ember->GetVictim() != bot)
                        if (ember->GetHealthPercent() < AP::EMBER_AVOID_HP && ember->GetVictim() != bot &&
                            (fight.alarPhase != AP::Phase::One || (ember->GetPositionZ() <= AP::LEDGE_HEIGHT &&
                                EmberTank(fight) && ember->GetVictim() == EmberTank(fight))))
                            hazards.push_back({ ember->GetPositionX(), ember->GetPositionY(), ember->GetPositionZ(), AP::EMBER_CLEAR });
                break;
            }
            case Boss::VoidReaver:
                if (role != Role::Tank)
                    for (OrbThreat const& orb : fight.orbs)
                        if (orb.etaMs > -300) hazards.push_back({ orb.x, orb.y, orb.z, VP::ORB_CLEAR });
                break;
            case Boss::Solarian:
            {
                // Before (2026-11-27): every other player kept WRATH_CLEAR from a carrier at once,
                // which would scatter the Agent stack while the carrier is already running out.
                // for (WrathCarrier const& carrier : fight.carriers)
                //     if (carrier.player != bot)
                bool const stack = SP::AgentStack(fight.solPhase, unsigned(fight.agents.size()));
                for (WrathCarrier const& carrier : fight.carriers)
                    if (carrier.player != bot && SP::CarrierHazard(stack, carrier.remainingMs))
                        hazards.push_back({ carrier.player->GetPositionX(), carrier.player->GetPositionY(),
                            carrier.player->GetPositionZ(), SP::WRATH_CLEAR });
                if (fight.solPhase == SP::Phase::Void && (role == Role::Ranged || role == Role::Healer))
                    hazards.push_back({ fight.boss->GetPositionX(), fight.boss->GetPositionY(), fight.boss->GetPositionZ(), SP::SCREAM_CLEAR });
                break;
            }
            case Boss::Kaelthas:
            {
                auto add = [&](Unit* u, float radius) { hazards.push_back({ u->GetPositionX(), u->GetPositionY(), u->GetPositionZ(), radius }); };
                for (Unit* strike : fight.flameStrikes) add(strike, KP::FLAME_STRIKE_CLEAR);
                for (Unit* vapor : fight.vapors) add(vapor, KP::VAPOR_CLEAR);
                int const ti = TankIndex(fight, bot);
                if (ti < 1)
                    for (Unit* phoenix : fight.phoenixes) add(phoenix, KP::BURN_CLEAR);
                for (Unit* advisor : fight.advisors)
                {
                    if (advisor->GetEntry() == KP::NPC_CAPERNIAN)
                    {
                        if (bot == fight.capernianWarlock)
                        {
                            add(advisor, KP::ARCANE_BURST_CLEAR);
                        }
                        else
                        {
                            bool const hasWarlock = fight.capernianWarlock != nullptr;
                            bool const herTank = role == Role::Tank &&
                                KP::CouncilTankFor(KP::NPC_CAPERNIAN, int(fight.tanks.size()), hasWarlock) == ti;
                            if (herTank) {}
                            else if (role == Role::Melee || role == Role::Tank || role == Role::Healer)
                                add(advisor, hasWarlock ? KP::CONFLAGRATION_CLEAR : KP::ARCANE_BURST_CLEAR);
                            else
                                add(advisor, hasWarlock && !fight.capernianSettled ? KP::CONFLAGRATION_CLEAR : KP::ARCANE_BURST_CLEAR);
                        }
                    }
                    // Thaladred fixates a random player: that player kites him.
                    if (advisor->GetEntry() == KP::NPC_THALADRED && advisor->GetVictim() == bot) add(advisor, KP::GAZE_CLEAR);
                    // 2026-12-01: a ranged / healer he is not chasing only keeps its distance.
                    else if (advisor->GetEntry() == KP::NPC_THALADRED && advisor->GetVictim() &&
                        (role == Role::Ranged || role == Role::Healer)) add(advisor, KP::THALADRED_STAND_CLEAR);
                }
                // 2026-12-01 (21:22:24): Conflagration spreads from every carrier to all within 8 yd, so
                // nobody stands within 12 yd of a carrier, and a carrier leaves the others.
                if (fight.capernian)
                {
                    bool const carrying = bot->HasAura(KP::SPELL_CONFLAGRATION) || bot->HasAura(KP::SPELL_CONFLAGRATION_SPREAD);
                    for (Player* member : Members(bot))
                        if (member != bot && member->IsAlive() && (carrying || member->HasAura(KP::SPELL_CONFLAGRATION) ||
                            member->HasAura(KP::SPELL_CONFLAGRATION_SPREAD)))
                            add(member, KP::CONFLAGRATION_CARRIER_CLEAR);
                }
                // Telonicus Bomb (37036): 8 yd splash around his victim; keep non-holders clear.
                if (fight.telonicus && fight.telonicus->GetVictim() && fight.telonicus->GetVictim() != bot &&
                    (role == Role::Healer || role == Role::Ranged ||
                        (role == Role::Tank && KP::CouncilTankFor(KP::NPC_TELONICUS, int(fight.tanks.size())) != ti)))
                    add(fight.telonicus->GetVictim(), KP::TELONICUS_BOMB_CLEAR);
                // Phase 2 weapons: Longbow 0..8 yd drops aggro + 10 yd Multi-Shot around Hunter; Devastation 8 yd Whirlwind.
                if (fight.longbow && fight.longbowHunter)
                {
                    add(fight.longbow, KP::LONGBOW_MIN_DIST);
                    if (bot != fight.longbowHunter) add(fight.longbowHunter, KP::LONGBOW_HUNTER_SPREAD);
                }
                if (fight.devastation && bot != fight.devastationTank &&
                    (role == Role::Healer || role == Role::Ranged || fight.devastationTank ||
                        HasNonDevastationWeapon(fight) || fight.devastation->HasAura(KP::SPELL_DEVASTATION_WHIRLWIND)))
                    add(fight.devastation, KP::DEVASTATION_WHIRLWIND_CLEAR);
                break;
            }
            default:
                break;
        }
        return hazards;
    }

    bool InHazard(std::vector<Hazard> const& hazards, float x, float y, float z, float slack = 0.0f)
    {
        for (Hazard const& h : hazards)
            if (AP::Dist3(x, y, z, h.x, h.y, h.z) < h.radius + slack) return true;
        return false;
    }

    std::vector<G3D::Vector3> WrathNeighbors(Player* bot, int32 etaMs)
    {
        std::vector<G3D::Vector3> neighbors;
        for (Player* member : Members(bot))
            if (member != bot)
                neighbors.push_back(SplinePositionAt(member,
                    G3D::Vector3(member->GetPositionX(), member->GetPositionY(), member->GetPositionZ()), etaMs));
        return neighbors;
    }

    float WrathClearance(std::vector<G3D::Vector3> const& neighbors, float x, float y)
    {
        float best = 1000.0f;
        for (G3D::Vector3 const& member : neighbors)
            best = std::min(best, std::hypot(member.x - x, member.y - y));
        return best;
    }
    WrathCarrier const* OwnWrath(Encounter const& fight, Player* bot)
    {
        for (WrathCarrier const& carrier : fight.carriers)
            if (carrier.player == bot) return &carrier;
        return nullptr;
    }

    // ---- Role spots ----------------------------------------------------------
    bool AnchorRing(PlayerbotAI* ai, Unit* boss, float& ax, float& ay)
    {
        auto* value = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state");
        TempestKeepState state = value->Get();
        float const shift = std::hypot(boss->GetPositionX() - state.anchorX, boss->GetPositionY() - state.anchorY);
        if (!state.anchored || shift > VP::ANCHOR_SHIFT)
        {
            state.anchored = true;
            state.anchorX = boss->GetPositionX();
            state.anchorY = boss->GetPositionY();
            value->Set(state);
        }
        ax = state.anchorX;
        ay = state.anchorY;
        return true;
    }

    // A ring spot: floor, inside the area, not in a hazard; tries shifted bearings.
    bool RingSpot(Player* bot, float ax, float ay, float zHint, float radius, float bearing, float cx, float cy, float area,
        std::vector<Hazard> const& hazards, Spot& spot, Unit* sight = nullptr)
    {
        for (int attempt = 0; attempt < 13; ++attempt)
        {
            int const step = (attempt + 1) / 2;
            float const b = bearing + (attempt % 2 ? 1.0f : -1.0f) * float(step) * 7.0f * AP::DEG;
            float const x = ax + radius * std::cos(b), y = ay + radius * std::sin(b);
            float z;
            if (std::hypot(x - cx, y - cy) > area || !Floor(bot, x, y, zHint, z, 6.0f)) continue;
            if (InHazard(hazards, x, y, z, 1.0f)) continue;
            // Rooms with obstacles (Kael's hall): the spot must see the unit it is built around.
            if (sight && !bot->GetMap()->IsInLineOfSight(x, y, z + 2.0f, sight->GetPositionX(), sight->GetPositionY(),
                sight->GetPositionZ() + 2.0f, false)) continue;
            spot = { x, y, z };
            return true;
        }
        return false;
    }

    // ---- Al'ar phase 2 / Dive Bomb spots (2026-11-23, 07:06 pull) ------------
    // Ember handler parking: no ranged / healer / melee within an Ember Blast, clear of his melee
    // crowd, a healer within reach. Stays put while its spot still satisfies that (no reshuffles).
    bool AlarParkSpot(PlayerbotAI* ai, Encounter const& fight, std::vector<Hazard> const& hazards, Spot& spot, float& tolerance)
    {
        Player* bot = ai->GetBot();
        Unit* boss = fight.boss;
        bool const bossOnFloor = boss && fight.alarPhase == AP::Phase::Two && boss->GetPositionZ() < AP::LEDGE_HEIGHT;
        // The Embers trail their tank by melee reach while he moves away from Al'ar.
        float const bossClear = AP::PARK_BOSS_CLEAR + 5.0f;
        RoomInfo const room = Room(Boss::Alar);
        std::vector<Player*> raid, healers;
        for (Player* member : Members(bot))
        {
            if (member == bot || IsGroupTank(fight, member) || D2(member, room.x, room.y) >= room.range) continue;
            raid.push_back(member);
            if (PlayerbotAI::IsHeal(member)) healers.push_back(member);
        }
        int conflicts = 0;
        float depth = 0.0f;
        auto measure = [&](float x, float y, float& nearestRaid, float& nearestHealer)
        {
            nearestRaid = 1000.0f;
            nearestHealer = healers.empty() ? 0.0f : 1000.0f;
            conflicts = 0;
            depth = 0.0f;
            for (Player* m : raid)
            {
                float const d = D2(m, x, y);
                nearestRaid = std::min(nearestRaid, d);
                if (d < AP::PARK_RAID_CLEAR) { ++conflicts; depth += AP::PARK_RAID_CLEAR - d; }
            }
            for (Player* h : healers) nearestHealer = std::min(nearestHealer, D2(h, x, y));
        };
        float const bx = boss ? boss->GetPositionX() : AP::CENTER.x, by = boss ? boss->GetPositionY() : AP::CENTER.y;
        float const sx = bot->GetPositionX(), sy = bot->GetPositionY(), sz = bot->GetPositionZ();
        float nearestRaid, nearestHealer;
        measure(sx, sy, nearestRaid, nearestHealer);
        if (sz < AP::LEDGE_HEIGHT && !InHazard(hazards, sx, sy, sz, 1.0f) &&
            (!bossOnFloor || std::hypot(sx - bx, sy - by) >= bossClear) &&
            AP::ParkKeep(nearestRaid, std::hypot(sx - bx, sy - by), bossOnFloor, nearestHealer, AP::CentreDistance(sx, sy)))
        {
            spot = { sx, sy, sz };
            tolerance = 100.0f;
            return true;
        }
        std::vector<std::pair<float, float>> candidates;
        if (sz < AP::LEDGE_HEIGHT) candidates.push_back({ sx, sy });
        for (float radius : AP::PARK_RADII)
            for (int i = 0; i < 24; ++i)
            {
                float const a = float(i) * AP::TWO_PI / 24.0f;
                candidates.push_back({ bx + radius * std::cos(a), by + radius * std::sin(a) });
            }
        for (float radius : { 8.0f, 14.0f })
            for (int i = 0; i < 12; ++i)
            {
                float const a = float(i) * AP::TWO_PI / 12.0f;
                candidates.push_back({ sx + radius * std::cos(a), sy + radius * std::sin(a) });
            }
        bool found = false;
        float bestScore = -1.0e9f;
        for (auto const& c : candidates)
        {
            if (AP::CentreDistance(c.first, c.second) > AP::FIGHT_RADIUS) continue;
            measure(c.first, c.second, nearestRaid, nearestHealer);
            // Hard: clear of his melee crowd. Raid members inside an Ember Blast are a cost (they step off).
            if (bossOnFloor && std::hypot(c.first - bx, c.second - by) < bossClear) continue;
            float const score = AP::ParkScore(nearestHealer, std::hypot(c.first - sx, c.second - sy), conflicts, depth);
            if (found && score <= bestScore) continue;
            float z;
            if (!Floor(bot, c.first, c.second, AP::FLOOR_Z, z, 3.0f) || InHazard(hazards, c.first, c.second, z, 1.0f)) continue;
            spot = { c.first, c.second, z };
            bestScore = score;
            found = true;
        }
        tolerance = 3.0f;
        return found;
    }

    bool AlarEmberTankSpot(PlayerbotAI* ai, Encounter const& fight, std::vector<Hazard> const& hazards,
        Spot& spot, float& tolerance)
    {
        Player* bot = ai->GetBot();
        if (!AlarWithdrawingEmbers(ai, fight, bot))
            if (Unit* loose = AlarLooseEmber(bot, fight, 150.0f, [&](Unit* e)
                { return AlarCanApproachLooseEmber(ai, fight, e); }))
            {
                spot = { loose->GetPositionX(), loose->GetPositionY(), loose->GetPositionZ() };
                tolerance = 2.0f;
                return true;
            }

        if (fight.embers.empty()) return false;
        if (fight.alarPhase == AP::Phase::Two && AlarHolder(fight) && AP::MayStackEmbers(LowestEmberHp(fight)))
        {
            // Stay on the same side of Al'ar as the handler so the adds do not cross the raid.
            float const angle = std::atan2(bot->GetPositionY() - fight.boss->GetPositionY(),
                bot->GetPositionX() - fight.boss->GetPositionX());
            if (RingSpot(bot, fight.boss->GetPositionX(), fight.boss->GetPositionY(), AP::FLOOR_Z,
                AP::EMBER_STACK_RADIUS, angle, AP::CENTER.x, AP::CENTER.y, AP::FIGHT_RADIUS, hazards, spot))
            {
                tolerance = 3.0f;
                return true;
            }
        }

        // During a Dive Bomb, hold healthy Embers in place for melee. Park the pack
        // as soon as one can become a blast risk, regardless of whether Al'ar is airborne.
        if (fight.alarPhase == AP::Phase::DiveBomb && AP::MayStackEmbers(LowestEmberHp(fight))) return false;
        return AlarParkSpot(ai, fight, hazards, spot, tolerance);
    }

    bool AlarLeadLooseEmber(PlayerbotAI* ai, Encounter const& fight, Spot& spot)
    {
        Player* bot = ai->GetBot();
        Player* handler = EmberTank(fight);
        if (!handler || IsGroupTank(fight, bot)) return false;
        for (Unit* ember : fight.embers)
            if (ember->GetVictim() == bot)
            {
                // Hold once the add is in taunt reach instead of running back to an assigned raid spot.
                Unit* anchor = handler->CanReachWithMeleeAttack(ember) ? bot : handler;
                spot = { anchor->GetPositionX(), anchor->GetPositionY(), anchor->GetPositionZ() };
                return true;
            }
        return false;
    }

    // A bot thrown against the wall or standing on a ledge in phase 2 goes back onto the fight floor.
    bool AlarRecoverySpot(Player* bot, std::vector<Hazard> const& hazards, Spot& spot)
    {
        float const sx = bot->GetPositionX(), sy = bot->GetPositionY(), sz = bot->GetPositionZ();
        float const r = AP::CentreDistance(sx, sy);
        if (!AP::NeedsRecovery(r, sz)) return false;
        float const bearing = std::atan2(sy - AP::CENTER.y, sx - AP::CENTER.x);
        // From a ledge: the nearest floor straight in (the stairs run through the room); from the wall: back inside.
        float const first = std::min(AP::FIGHT_RADIUS - 2.0f, sz > AP::LEDGE_HEIGHT ? r - 10.0f : AP::P2_RECOVER_TO);
        for (float radius : { first, first - 6.0f, first - 12.0f, AP::P2_RECOVER_TO - 10.0f })
            for (float tangent : { 0.0f, 6.0f, -6.0f, 12.0f, -12.0f })
            {
                AP::Point const p = AP::FloorPoint(bearing, std::max(radius, 10.0f), tangent);
                float z;
                if (!Floor(bot, p.x, p.y, AP::FLOOR_Z, z, 3.0f) || InHazard(hazards, p.x, p.y, z, 1.0f)) continue;
                spot = { p.x, p.y, z };
                return true;
            }
        return false;
    }

    // Dive Bomb ranged: no Ember this bot may hit within DIVE_RANGED_MAX, but there is one: step to
    // DIVE_RANGED_REACH of the nearest such Ember (on the line toward the bot).
    bool AlarDiveRangedSpot(PlayerbotAI* ai, Encounter const& fight, std::vector<Hazard> const& hazards, Spot& spot)
    {
        Player* bot = ai->GetBot();
        if (AlarFloorFocus(ai, fight, Role::Ranged, AP::DIVE_RANGED_MAX)) return false;
        Unit* nearest = Nearest(bot, fight.embers, 90.0f, [&](Unit* ember)
        {
            return AlarFloorDamageAllowed(ai, fight, ember, Role::Ranged);
        });
        if (!nearest) return false;
        float const ex = nearest->GetPositionX(), ey = nearest->GetPositionY();
        float const a = std::atan2(bot->GetPositionY() - ey, bot->GetPositionX() - ex);
        for (float offset : { 0.0f, 20.0f, -20.0f, 40.0f, -40.0f })
        {
            float const b = a + offset * AP::DEG;
            float const x = ex + AP::DIVE_RANGED_REACH * std::cos(b), y = ey + AP::DIVE_RANGED_REACH * std::sin(b);
            float z;
            if (AP::CentreDistance(x, y) > AP::FIGHT_RADIUS || !Floor(bot, x, y, AP::FLOOR_Z, z, 3.0f) ||
                InHazard(hazards, x, y, z, 1.0f)) continue;
            spot = { x, y, z };
            return true;
        }
        return false;
    }

    bool AlarSpot(PlayerbotAI* ai, Encounter const& fight, Spot& spot, float& tolerance)
    {
        Player* bot = ai->GetBot();
        Role const role = RoleOf(ai, fight, bot);
        int const ti = TankIndex(fight, bot);
        int index = 0, count = 1;
        if (role != Role::Tank) RoleSlot(ai, fight, role, index, count);
        auto fromPoint = [&](AP::Point const& p, float tol) { spot = { p.x, p.y, p.z }; tolerance = tol; return true; };
        switch (fight.alarPhase)
        {
            case AP::Phase::Quills:
            {
                // Floor caster spots are inside the refuge already; everyone on a ledge drops to the floor.
                bool const emberKill = QuillsEmberKill(fight);
                if (role == Role::Ranged && emberKill) return fromPoint(AP::QuillRangedSpot(fight.alarCatch, index), 3.0f);
                if (role == Role::Ranged || (role == Role::Healer && !AP::P1HealerOnLedge(index)))
                    return fromPoint(AP::P1Spot(fight.platform, index, role == Role::Healer), 3.0f);
                // 2026-11-22: he lands on point 0 or 3 next. Their tanks (and the melee, split)
                // wait at the foot of each staircase, so the landing is reached in ~10-12 s
                // instead of ~22 s from the middle of the floor (Flame Buffet wipe 16:29).
                if (role == Role::Tank)
                {
                    int const stage = AP::QuillStagePlatform(ti, PlatformTanks(fight));
                    if (stage >= 0) return fromPoint(AP::QUILL_STAGES[stage], 3.0f);
                    // Third tank: floor under the landing point whose ramp walk is longer.
                    if (bot == EmberTank(fight) && fight.alarCatch >= 0)
                        return emberKill ? fromPoint(AP::QuillKillSpot(fight.alarCatch), 3.5f) : fromPoint(AP::CatchSpot(fight.alarCatch), 2.5f);
                }
                // Melee fight the held Embers (native chase) while none is low, else the ramp feet.
                if (role == Role::Melee && emberKill && AP::MeleeMayHitEmberInQuills(LowestEmberHp(fight))) return false;
                if (role == Role::Melee) return fromPoint(AP::MeleeQuillStage(index), 3.0f);
                float const bearing = std::atan2(bot->GetPositionY() - AP::CENTER.y, bot->GetPositionX() - AP::CENTER.x);
                float const tangent = role == Role::Tank ? float(ti) * 4.0f : float(index % 5) * 3.0f - 6.0f;
                return fromPoint(AP::FloorPoint(bearing, AP::REFUGE_RADIUS, tangent), 4.0f);
            }
            case AP::Phase::One:
            {
                int const p = fight.platform;
                // 2026-11-23 (07:47:33: four ledge bots killed by his phase 1 Ember Blast): below 3%
                // melee and ledge healers hold the floor row under the platform until he blasts
                // (they drop off the ledge through the escape first); no walk back up the stairs.
                if (AlarP1Blast(fight) && !PlatformOwnerIs(fight, bot) &&
                    (role == Role::Melee || (role == Role::Healer && AP::P1HealerOnLedge(index))))
                    return fromPoint(AP::P1Spot(p, index, true), 3.0f);
                if (role == Role::Tank)
                {
                    int const owner = AP::PlatformOwner(p, PlatformTanks(fight));
                    if (ti == owner) return fromPoint(AP::TANK_SPOTS[p], 2.5f);
                    if (ti < PlatformTanks(fight)) return fromPoint(AP::TANK_SPOTS[AP::NextPlatform(p)], 3.0f);
                    // Holding him on the floor under the landing point until the owner has him.
                    if (bot == EmberTank(fight) && fight.alarCatch == p) return fromPoint(AP::CatchSpot(p), 2.5f);
                    if (bot == EmberTank(fight))
                    {
                        // 2026-11-22: Phase 1 Embers are tanked only (no DPS focus, no isolation
                        // dragging). Actively run to and pick up any Ember not yet on this tank;
                        // once all active Embers are held, hold them in place on the floor (in
                        // healer range) or on the active ledge using native melee movement instead
                        // of dragging them away or standing idle in the centre.
                        if (Unit* unheld = Nearest(bot, fight.embers, 150.0f, [bot](Unit* e) { return e->GetVictim() != bot; }))
                        {
                            spot = { unheld->GetPositionX(), unheld->GetPositionY(), unheld->GetPositionZ() };
                            tolerance = 2.5f;
                            return true;
                        }
                        if (Nearest(bot, fight.embers, 150.0f, [bot](Unit* e) { return e->GetVictim() == bot; }))
                        {
                            bool const onFloorInRange = bot->GetPositionZ() <= AP::LEDGE_HEIGHT &&
                                AP::CentreDistance(bot->GetPositionX(), bot->GetPositionY()) <= 45.0f;
                            if (onFloorInRange || OnLedge(bot, p)) return false;
                        }
                        return fromPoint(AP::P1EmberSpot(p), 4.0f);
                    }
                    return fromPoint(AP::MeleeSpot(p, ti), 3.0f);
                }
                if (role == Role::Melee) return fromPoint(AP::MeleeSpot(p, index), 2.5f);
                if (role == Role::Healer && AP::P1HealerOnLedge(index)) return fromPoint(AP::P1HealerLedgeSpot(p, index), 3.0f);
                return fromPoint(AP::P1Spot(p, index, role == Role::Healer), 3.0f);
            }
            case AP::Phase::Rebirth:
            {
                // He attacks the closest enemy after the threat reset: the boss tank stands
                // nearest, just outside the 15 yd Rebirth.
                float const base = AP::PI;
                if (role == Role::Tank) return fromPoint(AP::FloorPoint(base, ti == 0 ? AP::REBIRTH_CLEAR + 0.5f : AP::REBIRTH_CLEAR + 3.0f, float(ti) * 4.0f), 2.0f);
                float const ring = role == Role::Melee ? 25.0f : role == Role::Healer ? 27.0f : 31.0f;
                float const bearing = AP::ArcBearing(base, index, count, 160.0f * AP::DEG);
                return fromPoint(AP::FloorPoint(bearing, ring, 0.0f), 3.0f);
            }
            case AP::Phase::DiveBomb:
            {
                // 2026-11-23: no spot at all before; bots stood wherever the last phase 2 move left them.
                std::vector<Hazard> const hazards = Hazards(ai, fight);
                if (AlarRecoverySpot(bot, hazards, spot)) { tolerance = 3.0f; return true; }
                if (role == Role::Tank && bot == EmberTank(fight))
                    return AlarEmberTankSpot(ai, fight, hazards, spot, tolerance);
                if (AlarLeadLooseEmber(ai, fight, spot)) { tolerance = 2.5f; return true; }
                if (role == Role::Ranged && AlarDiveRangedSpot(ai, fight, hazards, spot)) { tolerance = 3.0f; return true; }
                return false;
            }
            case AP::Phase::Two:
            {
                std::vector<Hazard> const hazards = Hazards(ai, fight);
                Unit* boss = fight.boss;
                float const awayFromCentre = AP::CentreDistance(boss->GetPositionX(), boss->GetPositionY()) < 5.0f ? 0.0f :
                    std::atan2(boss->GetPositionY() - AP::CENTER.y, boss->GetPositionX() - AP::CENTER.x);
                // 2026-11-23: thrown against the wall / standing on a ledge -> back onto the fight floor.
                if (AlarHolder(fight) != bot && AlarRecoverySpot(bot, hazards, spot)) { tolerance = 3.0f; return true; }
                // 2026-11-23: with two tanks the handler is also the Melt Armor swap tank and taunts are
                // melee range (Growl / Taunt rangeIndex 2): it parks only while it holds an Ember and no
                // swap is due; otherwise it stays with him like before.
                bool const dedicatedHandler = fight.tanks.size() >= 3;
                bool const holdsEmber = std::any_of(fight.embers.begin(), fight.embers.end(), [bot](Unit* e) { return e && e->GetVictim() == bot; });
                bool const swapDue = AlarSwapDue(fight, bot);
                bool const handlerDuty = bot == EmberTank(fight) && (dedicatedHandler || (!swapDue &&
                    (holdsEmber || Nearest(bot, fight.embers, 150.0f, [bot](Unit* e) { return e->GetVictim() != bot; }))));
                if (role == Role::Tank)
                {
                    // Before (2026-11-22): if (bot == EmberTank(fight))
                    if (handlerDuty)
                    {
                        if (AlarEmberTankSpot(ai, fight, hazards, spot, tolerance)) return true;
                        // Before (2026-11-22): 22 yd from him on the side away from the room centre,
                        // 40+ yd from the healers (07:12 pull: Jedut out of heal range, then at 07:18 the
                        // ring left the room and he stood among the casters with two Embers).
                        // return RingSpot(bot, boss->GetPositionX(), boss->GetPositionY(), AP::FLOOR_Z, AP::P2_EMBER_RING, awayFromCentre,
                        //     AP::CENTER.x, AP::CENTER.y, AP::FIGHT_RADIUS, hazards, spot) && (tolerance = 5.0f, true);
                        if (AlarParkSpot(ai, fight, hazards, spot, tolerance)) return true;
                        return RingSpot(bot, boss->GetPositionX(), boss->GetPositionY(), AP::FLOOR_Z, AP::P2_EMBER_RING, awayFromCentre,
                            AP::CENTER.x, AP::CENTER.y, AP::FIGHT_RADIUS, hazards, spot) && (tolerance = 5.0f, true);
                    }
                    // The holder walks him off a Flame Patch to clean floor nearby.
                    if (AlarHolder(fight) != bot) return false;
                    bool bossInPatch = false;
                    for (Unit* patch : fight.patches)
                        bossInPatch = bossInPatch || D2(boss, patch->GetPositionX(), patch->GetPositionY()) < AP::PATCH_SPOT_CLEAR;
                    if (!bossInPatch) return false;
                    Spot best{};
                    float bestDistance = 1000.0f;
                    for (float radius : { 10.0f, 14.0f, 19.0f, 25.0f })
                        for (int i = 0; i < 16; ++i)
                        {
                            float const a = float(i) * AP::TWO_PI / 16.0f;
                            float const x = bot->GetPositionX() + radius * std::cos(a), y = bot->GetPositionY() + radius * std::sin(a);
                            float z;
                            if (AP::CentreDistance(x, y) > AP::FIGHT_RADIUS || !Floor(bot, x, y, AP::FLOOR_Z, z)) continue;
                            bool clean = true;
                            for (Unit* patch : fight.patches)
                                clean = clean && std::hypot(patch->GetPositionX() - x, patch->GetPositionY() - y) >= AP::PATCH_SPOT_CLEAR + 1.5f;
                            if (clean && radius < bestDistance) { best = { x, y, z }; bestDistance = radius; }
                        }
                    if (bestDistance > 999.0f) return false;
                    spot = best;
                    tolerance = 2.5f;
                    return true;
                }
                // Before: AP::KiteEmberToTank(emberOnSelf, true, false) handed the bot the tank's exact spot in phase two only.
                if (AlarLeadLooseEmber(ai, fight, spot)) { tolerance = 2.5f; return true; }
                if (role == Role::Melee) return false;
                float ax, ay;
                AnchorRing(ai, boss, ax, ay);
                float const towardCentre = awayFromCentre + AP::PI;
                float const ring = role == Role::Healer ? AP::P2_HEALER_RING : AP::P2_RANGED_RING;
                // 2026-11-23: an Ember-holding handler is a PARK_RAID_CLEAR zone for role spots (not an
                // escape: a caster an Ember hits still runs to it), and healers stand on its flank so it
                // stays in heal range (07:12: Jedut 43 yd from the healers).
                std::vector<Hazard> spotHazards = hazards;
                Player* handler = EmberTank(fight);
                bool const handlerHolds = handler && handler != bot && handler->GetPositionZ() < AP::LEDGE_HEIGHT &&
                    AP::CentreDistance(handler->GetPositionX(), handler->GetPositionY()) <= AP::P2_RECOVER_RADIUS &&
                    std::any_of(fight.embers.begin(), fight.embers.end(), [handler](Unit* e) { return e && e->GetVictim() == handler; });
                if (handlerHolds)
                    spotHazards.push_back({ handler->GetPositionX(), handler->GetPositionY(), handler->GetPositionZ(), AP::PARK_RAID_CLEAR });
                bool const flank = role == Role::Healer && handlerHolds && D2(handler, ax, ay) > 8.0f;
                float const handlerToBot = handler && handler != bot ? D2(handler, bot->GetPositionX(), bot->GetPositionY()) : 0.0f;
                // Already in the band, clear of patches and with sight: stay (no reshuffles).
                float const d = D2(bot, boss->GetPositionX(), boss->GetPositionY());
                if (d > ring - 5.0f && d < ring + 6.0f && !InHazard(spotHazards, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 1.0f) &&
                    (!flank || handlerToBot <= AP::PARK_HEALER_KEEP) &&
                    AP::CentreDistance(bot->GetPositionX(), bot->GetPositionY()) <= AP::FIGHT_RADIUS + 2.0f && bot->IsWithinLOSInMap(boss))
                {
                    spot = { bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() };
                    tolerance = 100.0f;
                    return true;
                }
                tolerance = 3.0f;
                if (flank)
                {
                    float const handlerBearing = std::atan2(handler->GetPositionY() - ay, handler->GetPositionX() - ax);
                    if (RingSpot(bot, ax, ay, AP::FLOOR_Z, ring, AP::HealerFlankBearing(handlerBearing, index), AP::CENTER.x, AP::CENTER.y,
                        AP::FIGHT_RADIUS, spotHazards, spot)) return true;
                }
                return RingSpot(bot, ax, ay, AP::FLOOR_Z, ring, AP::ArcBearing(towardCentre, index, count), AP::CENTER.x, AP::CENTER.y,
                    AP::FIGHT_RADIUS, spotHazards, spot);
            }
            default:
                return false;
        }
    }

    bool VoidReaverSpot(PlayerbotAI* ai, Encounter const& fight, Spot& spot, float& tolerance)
    {
        Player* bot = ai->GetBot();
        Role const role = RoleOf(ai, fight, bot);
        Unit* boss = fight.boss;
        if (role == Role::Tank)
        {
            // Before:
            // if (TankIndex(fight, bot) != 0 || boss->GetVictim() != bot) return false;
            // if (D2(bot, VP::CENTER_X, VP::CENTER_Y) <= 12.0f) return false;
            // Knock Away can leave a backup tank holding the boss.
            if (boss->GetVictim() != bot || D2(boss, VP::CENTER_X, VP::CENTER_Y) <= 12.0f) return false;
            spot = { VP::CENTER_X, VP::CENTER_Y, VP::CENTER_Z };
            tolerance = 6.0f;
            return true;
        }
        if (role == Role::Melee) return false;
        int index = 0, count = 1, rangedIndex = 0, rangedCount = 1;
        RoleSlot(ai, fight, role, index, count);
        RoleSlot(ai, fight, Role::Ranged, rangedIndex, rangedCount);
        float ax, ay;
        AnchorRing(ai, boss, ax, ay);
        float const ring = role == Role::Healer ? VP::RING_HEALER : VP::RING_RANGED;
        float const offset = role == Role::Healer ? VP::HealerOffset(rangedCount) : 0.0f;
        tolerance = VP::SPOT_TOLERANCE;
        // Before, each pending blast could shuffle an already safe bot to a different slot.
        // return RingSpot(bot, ax, ay, VP::FloorZ(std::hypot(ax - VP::CENTER_X, ay - VP::CENTER_Y) + ring * 0.5f), ring,
        //     VP::SlotBearing(index, count, offset), VP::CENTER_X, VP::CENTER_Y, VP::SPOT_RADIUS, Hazards(ai, fight), spot);
        float const floor = VP::FloorZ(std::hypot(ax - VP::CENTER_X, ay - VP::CENTER_Y) + ring * 0.5f);
        float const bearing = VP::SlotBearing(index, count, offset);
        auto const hazards = Hazards(ai, fight);
        if (!RingSpot(bot, ax, ay, floor, ring, bearing, VP::CENTER_X, VP::CENTER_Y, VP::SPOT_RADIUS, {}, spot))
            return false;
        if (!InHazard(hazards, spot.x, spot.y, spot.z, 1.0f))
            return true;
        float const distance = D2(bot, boss->GetPositionX(), boss->GetPositionY());
        if (distance >= VP::RING_MIN && distance <= VP::RING_MAX &&
            !InHazard(hazards, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 1.0f))
        {
            spot = { bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() };
            return true;
        }
        return RingSpot(bot, ax, ay, floor, ring, bearing, VP::CENTER_X, VP::CENTER_Y, VP::SPOT_RADIUS, hazards, spot);
    }

    bool SolarianSpot(PlayerbotAI* ai, Encounter const& fight, Spot& spot, float& tolerance)
    {
        Player* bot = ai->GetBot();
        Role const role = RoleOf(ai, fight, bot);
        int const ti = TankIndex(fight, bot);
        // A Wrath carrier holds wherever its run ended until the blast (no pull back to the ring).
        if (OwnWrath(fight, bot)) return false;
        int index = 0, count = 1;
        if (role != Role::Tank) RoleSlot(ai, fight, role, index, count);
        std::vector<Hazard> const hazards = Hazards(ai, fight);
        bool const addsUp = !fight.agents.empty() || !fight.priests.empty();
        if (addsUp && (role == Role::Tank || role == Role::Melee) && SolarianTarget(ai, fight)) return false;
        // 2026-11-27 Agent AoE stack: through the split and while AGENT_STACK_MIN Agents live
        // the whole raid collapses onto the room centre (tanks 1.5, melee 2.5, healers 3.5,
        // ranged 5 yd), so the Agents converge on one spot inside every AoE. The spot also
        // owns movement, which keeps ranged from fleeing the Agents and dragging them apart.
        if (SP::AgentStack(fight.solPhase, unsigned(fight.agents.size())))
        {
            float const ring = SP::StackRing(role == Role::Tank, role == Role::Healer, role == Role::Ranged);
            float const bearing = role == Role::Tank ?
                SP::SlotBearing(std::max(0, ti), std::max<int>(1, int(fight.tanks.size())), 0.0f) :
                SP::SlotBearing(index, count, role == Role::Healer ? SP::PI / float(std::max(1, count)) : 0.0f);
            tolerance = SP::STACK_TOLERANCE;
            if (!RingSpot(bot, SP::CENTER_X, SP::CENTER_Y, SP::CENTER_Z, ring, bearing,
                SP::CENTER_X, SP::CENTER_Y, SP::ROOM_RADIUS, hazards, spot)) return false;
            // A ranged DPS whose target (a Priest at a spotlight, say) is out of reach from
            // the stack lets normal spell/shot reach close the gap.
            if (role == Role::Ranged)
                if (Unit* target = SolarianTarget(ai, fight))
                    if (!SP::HoldStackForTarget(D2(target, spot.x, spot.y), ai->GetRange("spell"))) return false;
            return true;
        }
        // Before (2026-11-27): the split staged tanks at the spotlights and the raid on 7/10/12 yd
        // rings; that branch is now the stack above. The ring stays for healers and ranged while
        // Priests or the last one or two Agents are up after her return.
        // if (fight.solPhase == SP::Phase::Split || (addsUp && (role == Role::Healer || role == Role::Ranged)))
        // {
        //     if (role == Role::Tank && !fight.spotlights.empty())
        //     {
        //         Unit* light = fight.spotlights[size_t(ti) % fight.spotlights.size()];
        //         spot = { light->GetPositionX(), light->GetPositionY(), light->GetPositionZ() };
        //         tolerance = 5.0f;
        //         return true;
        //     }
        //     if (role == Role::Ranged && addsUp && SolarianTarget(ai, fight)) return false;
        //     float const ring = role == Role::Healer ? 10.0f : role == Role::Ranged ? 12.0f : 7.0f;
        //     tolerance = 4.0f;
        //     return RingSpot(bot, SP::CENTER_X, SP::CENTER_Y, SP::CENTER_Z, ring, SP::SlotBearing(index, count, 0.0f),
        //         SP::CENTER_X, SP::CENTER_Y, SP::ROOM_RADIUS, hazards, spot);
        // }
        if (addsUp && (role == Role::Healer || role == Role::Ranged))
        {
            // The ring stages healers and ranged in the middle where every spotlight is in
            // reach. Once a target is assigned, let normal spell/shot reach close any gap.
            if (role == Role::Ranged && SolarianTarget(ai, fight)) return false;
            float const ring = role == Role::Healer ? 10.0f : 12.0f;
            tolerance = 4.0f;
            return RingSpot(bot, SP::CENTER_X, SP::CENTER_Y, SP::CENTER_Z, ring, SP::SlotBearing(index, count, 0.0f),
                SP::CENTER_X, SP::CENTER_Y, SP::ROOM_RADIUS, hazards, spot);
        }
        if (role == Role::Tank || role == Role::Melee) return false;
        Unit* boss = fight.boss;
        float ax, ay;
        AnchorRing(ai, boss, ax, ay);
        float const ring = role == Role::Healer ? SP::RING_HEALER : SP::RING_RANGED;
        float const d = D2(bot, boss->GetPositionX(), boss->GetPositionY());
        if (d > ring - 5.0f && d < ring + 6.0f && !InHazard(hazards, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 1.0f) &&
            D2(bot, SP::CENTER_X, SP::CENTER_Y) <= SP::ROOM_RADIUS + 2.0f && bot->IsWithinLOSInMap(boss))
        {
            spot = { bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() };
            tolerance = 100.0f;
            return true;
        }
        tolerance = SP::SPOT_TOLERANCE;
        float const offset = role == Role::Healer ? AP::PI / float(std::max(1, count)) : 0.0f;
        return RingSpot(bot, ax, ay, boss->GetPositionZ(), ring, SP::SlotBearing(index, count, offset), SP::CENTER_X, SP::CENTER_Y,
            SP::ROOM_RADIUS, hazards, spot);
    }

    // ---- Capernian (2026-12-01) ----------------------------------------------
    // Max range of a named spell for this bot, talents included (Destructive Reach etc.).
    float SpellRangeOf(PlayerbotAI* ai, char const* name, float fallback)
    {
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        SpellEntry const* spell = id ? sServerFacade.LookupSpellInfo(id) : nullptr;
        if (!spell) return fallback;
        float range = GetSpellMaxRange(sSpellRangeStore.LookupEntry(spell->rangeIndex));
        ai->GetBot()->ApplySpellMod(id, SPELLMOD_RANGE, range);
        return range > 1.0f ? range : fallback;
    }
    // The range a ranged bot fights from: its main attack spell (spec-aware).
    float OwnMaxRange(PlayerbotAI* ai)
    {
        switch (ai->GetBot()->getClass())
        {
            case CLASS_HUNTER: return SpellRangeOf(ai, "auto shot", 35.0f);
            case CLASS_MAGE:
                if (ai->HasStrategy("fire", BotState::BOT_STATE_COMBAT)) return SpellRangeOf(ai, "fireball", 35.0f);
                if (ai->HasStrategy("arcane", BotState::BOT_STATE_COMBAT)) return SpellRangeOf(ai, "arcane blast", 30.0f);
                return SpellRangeOf(ai, "frostbolt", 30.0f);
            case CLASS_WARLOCK: return std::max(SpellRangeOf(ai, "shadow bolt", 30.0f), SpellRangeOf(ai, "incinerate", 30.0f));
            case CLASS_PRIEST: return SpellRangeOf(ai, "mind blast", 30.0f);
            case CLASS_SHAMAN: return SpellRangeOf(ai, "lightning bolt", 30.0f);
            case CLASS_DRUID: return std::max(SpellRangeOf(ai, "wrath", 30.0f), SpellRangeOf(ai, "starfire", 30.0f));
            default: return 30.0f;
        }
    }
    Spot Here(Player* bot) { return { bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() }; }
    bool ClearOfNeighbors(Player* bot, float x, float y, float minMemberSpacing)
    {
        if (minMemberSpacing <= 0.0f) return true;
        for (Player* member : Members(bot))
            if (member != bot && member->IsAlive() && D2(member, x, y) < minMemberSpacing)
                return false;
        return true;
    }
    // Already in its band around the anchor, clear of hazards, in the hall and with sight: stay.
    bool HoldsBand(Player* bot, Unit* anchor, float ring, std::vector<Hazard> const& hazards, float below = 3.0f, float above = 3.0f,
        float minMemberSpacing = 0.0f)
    {
        float const d = D2(bot, anchor->GetPositionX(), anchor->GetPositionY());
        return d > ring - below && d < ring + above && KP::InHall(bot->GetPositionX(), bot->GetPositionY()) &&
            !InHazard(hazards, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 0.5f) &&
            bot->IsWithinLOSInMap(anchor) && ClearOfNeighbors(bot, bot->GetPositionX(), bot->GetPositionY(), minMemberSpacing);
    }
    // RingSpot with the hall shape (dais circle or the west room) instead of one circle.
    bool HallRingSpot(Player* bot, Unit* anchor, float radius, float bearing, std::vector<Hazard> const& hazards, Spot& spot,
        float minMemberSpacing = 0.0f)
    {
        for (int pass = 0; pass < (minMemberSpacing > 0.0f ? 2 : 1); ++pass)
        {
            float const spacing = pass == 0 ? minMemberSpacing : 0.0f;
            for (int attempt = 0; attempt < 19; ++attempt)
            {
                int const step = (attempt + 1) / 2;
                float const b = bearing + (attempt % 2 ? 1.0f : -1.0f) * float(step) * 8.0f * AP::DEG;
                float const x = anchor->GetPositionX() + radius * std::cos(b), y = anchor->GetPositionY() + radius * std::sin(b);
                float z;
                if (!KP::InHall(x, y) || !Floor(bot, x, y, anchor->GetPositionZ(), z, 6.0f)) continue;
                if (InHazard(hazards, x, y, z, 1.0f) || !ClearOfNeighbors(bot, x, y, spacing)) continue;
                if (!bot->GetMap()->IsInLineOfSight(x, y, z + 2.0f, anchor->GetPositionX(), anchor->GetPositionY(),
                    anchor->GetPositionZ() + 2.0f, false)) continue;
                spot = { x, y, z };
                return true;
            }
        }
        return false;
    }
    float Bearing(float fromX, float fromY, float toX, float toY) { return std::atan2(toY - fromY, toX - fromX); }

    // 2026-12-01 (21:37 pull): Capernian is tanked in place at her spawn (792.41, -13.24) by
    // her warlock at (806, -6) (TYPE_FULL_CASTER 30 yd keeps her stationary). Healers stand 34.5 yd
    // north-west in LoS of both, ranged spread at true max range on the west arc, and melee / idle
    // tanks take separated watch slots on 35.5 / 39.0 yd.
    bool CapernianSpot(PlayerbotAI* ai, Encounter const& fight, Role role, int index, int count,
        std::vector<Hazard> const& hazards, Spot& spot, float& tolerance)
    {
        Player* bot = ai->GetBot();
        Unit* capernian = fight.capernian;
        Player* warlock = fight.capernianWarlock;
        float const cx = capernian->GetPositionX(), cy = capernian->GetPositionY();
        if (bot == warlock)
        {
            float const searingReach = SpellRangeOf(ai, "searing pain", 20.0f);
            float z;
            if (D2(capernian, KP::CAPERNIAN_SPAWN_X, KP::CAPERNIAN_SPAWN_Y) <= 22.0f &&
                Floor(bot, KP::CAPERNIAN_WARLOCK_X, KP::CAPERNIAN_WARLOCK_Y, KP::CENTER_Z, z, 3.0f))
            {
                float const dCap = std::hypot(KP::CAPERNIAN_WARLOCK_X - cx, KP::CAPERNIAN_WARLOCK_Y - cy);
                if (dCap >= KP::ARCANE_BURST_CLEAR + 0.5f && dCap <= searingReach - 1.0f &&
                    bot->GetMap()->IsInLineOfSight(KP::CAPERNIAN_WARLOCK_X, KP::CAPERNIAN_WARLOCK_Y, z + 2.0f,
                        cx, cy, capernian->GetPositionZ() + 2.0f, false))
                {
                    if (D2(bot, KP::CAPERNIAN_WARLOCK_X, KP::CAPERNIAN_WARLOCK_Y) <= 3.5f &&
                        !InHazard(hazards, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 0.5f))
                    {
                        spot = Here(bot);
                        tolerance = 100.0f;
                        return true;
                    }
                    spot = { KP::CAPERNIAN_WARLOCK_X, KP::CAPERNIAN_WARLOCK_Y, z };
                    tolerance = 3.5f;
                    return true;
                }
            }
            float const reach = std::clamp(searingReach - 2.5f, KP::ARCANE_BURST_CLEAR + 2.0f, 19.0f);
            if (HoldsBand(bot, capernian, reach, hazards, 2.5f, 2.0f)) { spot = Here(bot); tolerance = 100.0f; return true; }
            tolerance = 3.0f;
            return HallRingSpot(bot, capernian, reach, 0.0f, hazards, spot);
        }
        if (role == Role::Healer)
        {
            // North-west arc at 34.5 yd (outside 30 yd Conflagration, <= 37 yd clear LoS to warlock).
            float const ring = KP::HEALER_CLEAR + 0.5f;
            if (HoldsBand(bot, capernian, ring, hazards, 1.5f, 3.5f, KP::MIN_CAPERNIAN_SPREAD) &&
                bot->IsWithinDistInMap(warlock, 38.0f) && bot->IsWithinLOSInMap(warlock))
            {
                spot = Here(bot);
                tolerance = 100.0f;
                return true;
            }
            tolerance = KP::SPOT_TOLERANCE;
            float const base = D2(capernian, KP::CAPERNIAN_SPAWN_X, KP::CAPERNIAN_SPAWN_Y) <= 22.0f
                ? 85.0f * KP::DEG
                : Bearing(cx, cy, warlock->GetPositionX(), warlock->GetPositionY());
            return HallRingSpot(bot, capernian, ring, KP::ArcBearing(base, index, count, 55.0f * KP::DEG),
                hazards, spot, KP::MIN_CAPERNIAN_SPREAD);
        }
        if (role == Role::Ranged)
        {
            float const ring = fight.capernianSettled ? KP::RangedMaxRing(OwnMaxRange(ai)) : (KP::HEALER_CLEAR + 0.5f);
            if (HoldsBand(bot, capernian, ring, hazards, 1.2f, 0.8f, KP::MIN_CAPERNIAN_SPREAD))
            {
                spot = Here(bot);
                tolerance = 100.0f;
                return true;
            }
            tolerance = KP::SPOT_TOLERANCE;
            return HallRingSpot(bot, capernian, ring, KP::ArcBearing(KP::WEST, index, count, 150.0f * KP::DEG),
                hazards, spot, KP::MIN_CAPERNIAN_SPREAD);
        }
        // Melee and non-tanking tanks: separated watch slots beyond Conflagration (35.5 / 39.0 yd).
        if (!fight.thaladred && !fight.sanguinar && !fight.telonicus)
        {
            int const ti = TankIndex(fight, bot);
            int const slot = role == Role::Tank ? std::max(0, ti) : (int(fight.tanks.size()) + index);
            int const watchCount = std::max(1, int(fight.tanks.size()) + count);
            float const ring = (slot % 2 == 0) ? KP::WATCH_RING_INNER : KP::WATCH_RING_OUTER;
            if (HoldsBand(bot, capernian, ring, hazards, 2.0f, 3.0f, KP::MIN_CAPERNIAN_SPREAD))
            {
                spot = Here(bot);
                tolerance = 100.0f;
                return true;
            }
            tolerance = KP::SPOT_TOLERANCE;
            return HallRingSpot(bot, capernian, ring, KP::ArcBearing(172.5f * KP::DEG, slot, watchCount, 130.0f * KP::DEG),
                hazards, spot, KP::MIN_CAPERNIAN_SPREAD);
        }
        return false;
    }

    bool KaelSpot(PlayerbotAI* ai, Encounter const& fight, Spot& spot, float& tolerance)
    {
        Player* bot = ai->GetBot();
        Role const role = RoleOf(ai, fight, bot);
        int const ti = TankIndex(fight, bot);
        std::vector<Hazard> const hazards = Hazards(ai, fight);
        int index = 0, count = 1;
        if (role != Role::Tank) RoleSlot(ai, fight, role, index, count);
        auto stayInBand = [&](Unit* anchor, float ring)
        {
            float const d = D2(bot, anchor->GetPositionX(), anchor->GetPositionY());
            if (d > ring - 5.0f && d < ring + 6.0f && !InHazard(hazards, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 1.0f) &&
                D2(bot, KP::CENTER_X, KP::CENTER_Y) <= KP::FIGHT_RADIUS + 2.0f && bot->IsWithinLOSInMap(anchor))
            {
                spot = { bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() };
                tolerance = 100.0f;
                return true;
            }
            return false;
        };
        if (KP::KaelFight(fight.kaelPhase) && fight.kaelPhase != KP::Phase::Gravity)
        {
            Unit* kael = fight.boss;
            if (role == Role::Tank)
            {
                if (ti >= 1)
                {
                    // Phoenix tank: hold it north or south of Kael, away from the west arc.
                    bool duty = false;
                    for (Unit* phoenix : fight.phoenixes) duty = duty || phoenix->GetVictim() == bot;
                    if (!duty) return false;
                    tolerance = 5.0f;
                    for (float side : { KP::WEST + KP::PHOENIX_SIDE, KP::WEST - KP::PHOENIX_SIDE })
                        if (RingSpot(bot, kael->GetPositionX(), kael->GetPositionY(), kael->GetPositionZ(), KP::PHOENIX_RING, side,
                            KP::CENTER_X, KP::CENTER_Y, KP::FIGHT_RADIUS, hazards, spot, kael)) return true;
                    return false;
                }
                // The boss tank keeps him on the dais so the west arc sees him.
                if (kael->GetVictim() != bot || D2(bot, KP::CENTER_X, KP::CENTER_Y) <= 10.0f) return false;
                spot = { KP::CENTER_X, KP::CENTER_Y, KP::CENTER_Z };
                tolerance = 6.0f;
                return true;
            }
            if (role == Role::Melee) return false;
            float const ring = role == Role::Healer ? KP::RING_HEALER : KP::RangedRow(index);
            if (stayInBand(kael, ring)) return true;
            float ax, ay;
            AnchorRing(ai, kael, ax, ay);
            tolerance = KP::SPOT_TOLERANCE;
            return RingSpot(bot, ax, ay, kael->GetPositionZ(), ring, KP::ArcBearing(KP::WEST, index, count), KP::CENTER_X, KP::CENTER_Y,
                KP::FIGHT_RADIUS, hazards, spot, kael);
        }
        if (fight.kaelPhase == KP::Phase::Advisors || fight.kaelPhase == KP::Phase::Council)
        {
            // 2026-12-01: Sanguinar's tank holds him against the south wall (738, -43).
            if (role == Role::Tank && fight.sanguinar && fight.sanguinar->GetVictim() == bot &&
                KP::CouncilTankFor(KP::NPC_SANGUINAR, int(fight.tanks.size())) == ti)
            {
                float z;
                if (!Floor(bot, KP::SANGUINAR_WALL_X, KP::SANGUINAR_WALL_Y, KP::FLOOR_Z, z, 3.0f)) return false;
                spot = { KP::SANGUINAR_WALL_X, KP::SANGUINAR_WALL_Y, z };
                tolerance = KP::WALL_TOLERANCE;
                return true;
            }
            // Telonicus's tank holds him near (775, 14) on the west dais rim.
            if (role == Role::Tank && fight.telonicus && fight.telonicus->GetVictim() == bot &&
                KP::CouncilTankFor(KP::NPC_TELONICUS, int(fight.tanks.size())) == ti)
            {
                float z;
                if (Floor(bot, KP::TELONICUS_TANK_X, KP::TELONICUS_TANK_Y, KP::CENTER_Z, z, 3.0f))
                {
                    spot = { KP::TELONICUS_TANK_X, KP::TELONICUS_TANK_Y, z };
                    tolerance = 5.0f;
                    return true;
                }
            }
            // 2026-12-01 (21:20 pull): a non-tank holding Sanguinar / Telonicus runs to the tank that owns him.
            if (Player* const owner = RunToTankTarget(fight, bot))
            {
                spot = { owner->GetPositionX(), owner->GetPositionY(), owner->GetPositionZ() };
                tolerance = 4.0f;
                return true;
            }
            // Pre-stage Capernian's warlock at (806, -6) as Sanguinar drops below 25% in Phase 1.
            if (bot == fight.capernianWarlock && !fight.capernian && fight.kaelPhase == KP::Phase::Advisors &&
                fight.sanguinar && fight.sanguinar->GetHealthPercent() <= 25.0f)
            {
                float z;
                if (Floor(bot, KP::CAPERNIAN_WARLOCK_X, KP::CAPERNIAN_WARLOCK_Y, KP::CENTER_Z, z, 3.0f))
                {
                    spot = { KP::CAPERNIAN_WARLOCK_X, KP::CAPERNIAN_WARLOCK_Y, z };
                    tolerance = 4.0f;
                    return true;
                }
            }
            // Between Phase 1 advisors (RP speech gap), gather stranded bots to the west dais edge.
            if (fight.advisors.empty() && fight.kaelPhase == KP::Phase::Advisors &&
                D2(bot, KP::STAGE_DAIS_WEST_X, KP::STAGE_DAIS_WEST_Y) > 28.0f)
            {
                float const r = role == Role::Tank ? 8.0f : role == Role::Melee ? 10.0f : role == Role::Healer ? 14.0f : 16.0f;
                float const b = KP::ArcBearing(KP::WEST, role == Role::Tank ? std::max(0, ti) : index,
                    role == Role::Tank ? std::max<int>(1, int(fight.tanks.size())) : count, 120.0f * KP::DEG);
                float const x = KP::STAGE_DAIS_WEST_X + r * std::cos(b), y = KP::STAGE_DAIS_WEST_Y + r * std::sin(b);
                float z;
                if (Floor(bot, x, y, KP::FLOOR_Z, z, 4.0f))
                {
                    spot = { x, y, z };
                    tolerance = 5.0f;
                    return true;
                }
            }
            // 2026-12-01: ranged / healers hold a spot in the kite circle 13+ yd from Thaladred and cast,
            // instead of following him or fleeing at every pass (the fixate target kites, see KaelKiter).
            if (fight.thaladred && (!fight.capernian || (role == Role::Ranged && KaelTarget(ai, fight) != fight.capernian)) &&
                fight.thaladred->GetVictim() && fight.thaladred->GetVictim() != bot &&
                (role == Role::Ranged || role == Role::Healer))
            {
                float const tx = fight.thaladred->GetPositionX(), ty = fight.thaladred->GetPositionY();
                float const dT = D2(bot, tx, ty);
                if (dT >= KP::THALADRED_STAND_CLEAR + 1.0f && dT <= std::min(OwnMaxRange(ai), 30.0f) - 1.0f &&
                    KP::InHall(bot->GetPositionX(), bot->GetPositionY()) && !InHazard(hazards, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 0.5f) &&
                    bot->IsWithinLOSInMap(fight.thaladred))
                {
                    spot = Here(bot);
                    tolerance = 100.0f;
                    return true;
                }
                float const toward = Bearing(KP::KITE_X, KP::KITE_Y, tx, ty);
                float const step = std::min(0.62f, 2.1f / float(std::max(1, count)));
                float const fan = (float(index) - float(count - 1) * 0.5f) * step;
                for (int attempt = 0; attempt < 9; ++attempt)
                {
                    float const b = toward + fan + (attempt % 2 ? 1.0f : -1.0f) * float((attempt + 1) / 2) * 0.17f;
                    float const x = KP::KITE_X + KP::THALADRED_STAND_RING * std::cos(b), y = KP::KITE_Y + KP::THALADRED_STAND_RING * std::sin(b);
                    float z;
                    if (!KP::InHall(x, y) || !Floor(bot, x, y, KP::FLOOR_Z, z, 6.0f) || InHazard(hazards, x, y, z, 1.0f)) continue;
                    spot = { x, y, z };
                    tolerance = KP::SPOT_TOLERANCE;
                    return true;
                }
                return false;
            }
            Unit* capernian = fight.capernian;
            // 2026-12-01: warlock tank / healers / ranged / watch slots around Capernian (see CapernianSpot).
            if (capernian && fight.capernianWarlock &&
                !(fight.thaladred && role == Role::Ranged && KaelTarget(ai, fight) != capernian))
            {
                if (CapernianSpot(ai, fight, role, index, count, hazards, spot, tolerance))
                    return true;
            }
            else if (capernian && (role == Role::Ranged || role == Role::Healer))
            {
                float const ring = role == Role::Healer ? KP::CAPERNIAN_HEALER : KP::RangedMaxRing(OwnMaxRange(ai));
                if (HoldsBand(bot, capernian, ring, hazards)) { spot = Here(bot); tolerance = 100.0f; return true; }
                tolerance = KP::SPOT_TOLERANCE;
                float const offset = role == Role::Healer ? KP::PI / float(std::max(1, count)) : 0.0f;
                return HallRingSpot(bot, capernian, ring, SP::SlotBearing(index, count, offset), hazards, spot);
            }
        }
        if (fight.kaelPhase == KP::Phase::Weapons)
        {
            if (bot == fight.longbowHunter && fight.longbow)
            {
                float z;
                if (D2(fight.longbow, KP::LONGBOW_SPAWN_X, KP::LONGBOW_SPAWN_Y) <= 18.0f &&
                    Floor(bot, KP::LONGBOW_HUNTER_X, KP::LONGBOW_HUNTER_Y, KP::CENTER_Z, z, 3.0f) &&
                    !InHazard(hazards, KP::LONGBOW_HUNTER_X, KP::LONGBOW_HUNTER_Y, z, 0.5f))
                {
                    float const dBow = D2(fight.longbow, KP::LONGBOW_HUNTER_X, KP::LONGBOW_HUNTER_Y);
                    if (dBow >= KP::LONGBOW_MIN_DIST + 0.5f && dBow <= 32.0f &&
                        bot->GetMap()->IsInLineOfSight(KP::LONGBOW_HUNTER_X, KP::LONGBOW_HUNTER_Y, z + 2.0f,
                            fight.longbow->GetPositionX(), fight.longbow->GetPositionY(), fight.longbow->GetPositionZ() + 2.0f, false))
                    {
                        spot = { KP::LONGBOW_HUNTER_X, KP::LONGBOW_HUNTER_Y, z };
                        tolerance = 4.0f;
                        return true;
                    }
                }
                if (HoldsBand(bot, fight.longbow, KP::LONGBOW_TANK_RING, hazards, 3.5f, 8.0f))
                {
                    spot = Here(bot);
                    tolerance = 100.0f;
                    return true;
                }
                tolerance = 4.0f;
                return HallRingSpot(bot, fight.longbow, KP::LONGBOW_TANK_RING,
                    Bearing(KP::WEAPON_PACK_X, KP::WEAPON_PACK_Y, fight.longbow->GetPositionX(), fight.longbow->GetPositionY()),
                    hazards, spot);
            }
            if (bot == fight.devastationTank && fight.devastation && fight.devastation->GetVictim() == bot)
            {
                float z;
                if (Floor(bot, KP::DEVASTATION_TANK_X, KP::DEVASTATION_TANK_Y, KP::FLOOR_Z, z, 3.0f))
                {
                    spot = { KP::DEVASTATION_TANK_X, KP::DEVASTATION_TANK_Y, z };
                    tolerance = 5.0f;
                    return true;
                }
            }
            if (bot == fight.weaponAoeTank && std::any_of(fight.weapons.begin(), fight.weapons.end(),
                [bot](Unit* w) { return KP::IsPackWeapon(w->GetEntry()) && w->GetVictim() == bot; }))
            {
                float z;
                if (Floor(bot, KP::WEAPON_PACK_X, KP::WEAPON_PACK_Y, KP::CENTER_Z, z, 3.0f))
                {
                    spot = { KP::WEAPON_PACK_X, KP::WEAPON_PACK_Y, z };
                    tolerance = 5.0f;
                    return true;
                }
            }
            if (role == Role::Healer)
            {
                // Stage near (772, -8) where AoE pack (782, 2), Devastation (756, -22) and Longbow Hunter (810, -18)
                // are all within 14-38 yd and clear LoS.
                auto coversTank = [&](float hx, float hy, float hz)
                {
                    for (Player* t : { fight.weaponAoeTank, fight.devastationTank, fight.longbowHunter })
                        if (t && t->IsAlive() && std::hypot(t->GetPositionX() - hx, t->GetPositionY() - hy) <= 37.0f &&
                            bot->GetMap()->IsInLineOfSight(hx, hy, hz + 2.0f, t->GetPositionX(), t->GetPositionY(), t->GetPositionZ() + 2.0f, false))
                            return true;
                    return false;
                };
                if (D2(bot, 772.0f, -8.0f) <= 14.0f && KP::InHall(bot->GetPositionX(), bot->GetPositionY()) &&
                    !InHazard(hazards, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 0.5f) &&
                    coversTank(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))
                {
                    spot = Here(bot);
                    tolerance = 100.0f;
                    return true;
                }
                float const angle = KP::ArcBearing(KP::WEST, index, count, 140.0f * KP::DEG);
                for (float r : { 6.0f, 10.0f, 14.0f })
                    for (int attempt = 0; attempt < 9; ++attempt)
                    {
                        float const b = angle + (attempt % 2 ? 1.0f : -1.0f) * float((attempt + 1) / 2) * 15.0f * KP::DEG;
                        float const x = 772.0f + r * std::cos(b), y = -8.0f + r * std::sin(b);
                        float z;
                        if (KP::InHall(x, y) && Floor(bot, x, y, KP::CENTER_Z, z, 4.0f) && !InHazard(hazards, x, y, z, 1.0f))
                        {
                            spot = { x, y, z };
                            tolerance = 4.0f;
                            return true;
                        }
                    }
            }
        }
        // Universal far-target / healer approach fallback so bots never stall out of sightDistance (60 yd).
        if (role == Role::Tank || role == Role::Melee)
        {
            if (Unit* want = KaelTarget(ai, fight))
                if (D2(bot, want->GetPositionX(), want->GetPositionY()) > sPlayerbotAIConfig.sightDistance - 8.0f)
                {
                    float const b = Bearing(want->GetPositionX(), want->GetPositionY(), bot->GetPositionX(), bot->GetPositionY());
                    float const x = want->GetPositionX() + 12.0f * std::cos(b), y = want->GetPositionY() + 12.0f * std::sin(b);
                    float z;
                    if (KP::InHall(x, y) && Floor(bot, x, y, want->GetPositionZ(), z, 6.0f) && !InHazard(hazards, x, y, z, 0.5f))
                        spot = { x, y, z };
                    else
                        spot = { want->GetPositionX(), want->GetPositionY(), want->GetPositionZ() };
                    tolerance = 6.0f;
                    return true;
                }
        }
        else if (role == Role::Ranged)
        {
            if (Unit* want = KaelTarget(ai, fight))
            {
                float const maxR = KP::RangedMaxRing(OwnMaxRange(ai));
                if (D2(bot, want->GetPositionX(), want->GetPositionY()) > maxR + 1.5f || !bot->IsWithinLOSInMap(want))
                    if (HallRingSpot(bot, want, maxR, KP::ArcBearing(KP::WEST, index, count, 150.0f * KP::DEG), hazards, spot))
                    {
                        tolerance = 4.0f;
                        return true;
                    }
            }
        }
        else if (role == Role::Healer)
        {
            std::vector<Player*> anchors;
            for (Player* t : fight.tanks) anchors.push_back(t);
            if (fight.capernian && fight.capernianWarlock) anchors.push_back(fight.capernianWarlock);
            if (fight.longbow && fight.longbowHunter) anchors.push_back(fight.longbowHunter);
            Player* primary = nullptr;
            bool anyInRange = false;
            for (Player* a : anchors)
            {
                if (!a || !a->IsAlive()) continue;
                if (!primary) primary = a;
                if (bot->IsWithinDistInMap(a, 36.0f) && bot->IsWithinLOSInMap(a)) { anyInRange = true; break; }
            }
            if (!anyInRange && primary && HallRingSpot(bot, primary, 24.0f, KP::ArcBearing(KP::WEST, index, count, 140.0f * KP::DEG), hazards, spot))
            {
                tolerance = 5.0f;
                return true;
            }
        }
        return false;
    }

    bool RoleSpot(PlayerbotAI* ai, Encounter const& fight, Spot& spot, float& tolerance)
    {
        switch (fight.kind)
        {
            case Boss::Alar: return AlarSpot(ai, fight, spot, tolerance);
            case Boss::VoidReaver: return VoidReaverSpot(ai, fight, spot, tolerance);
            case Boss::Solarian: return SolarianSpot(ai, fight, spot, tolerance);
            case Boss::Kaelthas: return KaelSpot(ai, fight, spot, tolerance);
            default: return false;
        }
    }

    // Escape: nearest reachable spot outside every hazard (inside the boss's area).
    bool EscapeSpot(PlayerbotAI* ai, Encounter const& fight, Spot& out, char const*& reason)
    {
        Player* bot = ai->GetBot();
        float const sx = bot->GetPositionX(), sy = bot->GetPositionY(), sz = bot->GetPositionZ();
        std::vector<Hazard> const hazards = Hazards(ai, fight);
        Role const role = RoleOf(ai, fight, bot);
        WrathCarrier const* wrath = fight.kind == Boss::Solarian ? OwnWrath(fight, bot) : nullptr;
        Unit* boss = fight.boss;
        std::vector<Spot> candidates;
        Spot roleSpot{};
        float tol = 3.0f;
        bool const hasRoleSpot = RoleSpot(ai, fight, roleSpot, tol);
        // A safe Void Reaver ring hold can return the current position, which cannot launch a dodge.
        if (hasRoleSpot && (fight.kind != Boss::VoidReaver || D3(bot, roleSpot.x, roleSpot.y, roleSpot.z) > 1.0f))
            candidates.push_back(roleSpot);
        for (float radius : { 5.0f, 9.0f, 14.0f, 20.0f, 27.0f })
            for (int i = 0; i < 16; ++i)
            {
                float const a = float(i) * AP::TWO_PI / 16.0f;
                candidates.push_back({ sx + radius * std::cos(a), sy + radius * std::sin(a), sz });
            }
        // 2026-12-01: Capernian's Conflagration / watch clearance (33-38 yd) needs longer steps.
        if (fight.kind == Boss::Kaelthas)
            for (float radius : { 34.0f, 42.0f, 50.0f })
                for (int i = 0; i < 16; ++i)
                {
                    float const a = float(i) * AP::TWO_PI / 16.0f;
                    candidates.push_back({ sx + radius * std::cos(a), sy + radius * std::sin(a), sz });
                }
        if (fight.kind == Boss::VoidReaver)
            for (float radius : { 23.5f, 34.0f })
                for (int i = 0; i < 16; ++i)
                {
                    float const a = float(i) * VP::TWO_PI / 16.0f;
                    candidates.push_back({ sx + radius * std::cos(a), sy + radius * std::sin(a), sz });
                }
        bool const ledgeQuillsDrop = fight.kind == Boss::Alar && fight.alarPhase == AP::Phase::Quills && sz > AP::LEDGE_HEIGHT;
        // 2026-11-23: his phase 1 Ember Blast is due and this bot is on the ledge: drop to the floor
        // under the platform (the ledge is 8-12 yd deep, the stairs run past him).
        bool const blastDrop = AlarP1Blast(fight) && sz > AP::LEDGE_HEIGHT;
        if (blastDrop)
        {
            float const bearing = std::atan2(sy - AP::CENTER.y, sx - AP::CENTER.x);
            for (float radius : { 48.0f, 44.0f, 40.0f, 34.0f })
                for (float tangent : { 0.0f, 6.0f, -6.0f })
                {
                    AP::Point const p = AP::FloorPoint(bearing, radius, tangent);
                    candidates.push_back({ p.x, p.y, p.z });
                }
        }
        if (fight.kind == Boss::Alar && fight.alarPhase == AP::Phase::Quills)
        {
            reason = "quills_refuge";
            float const bearing = std::atan2(sy - AP::CENTER.y, sx - AP::CENTER.x);
            for (float radius : { AP::REFUGE_RADIUS, 32.0f, 24.0f })
                for (float tangent : { 0.0f, 6.0f, -6.0f })
                {
                    AP::Point const p = AP::FloorPoint(bearing, radius, tangent);
                    candidates.push_back({ p.x, p.y, p.z });
                }
            // Bias ledge drops toward the bot's floor staging spot (e.g. ramp foot for tanks
            // and melee) so they land closer to the ramp instead of jumping straight inward.
            if (ledgeQuillsDrop && hasRoleSpot && roleSpot.z <= AP::LEDGE_HEIGHT)
            {
                float const towardRole = std::atan2(roleSpot.y - sy, roleSpot.x - sx);
                for (float d : { 15.0f, 19.0f, 23.0f })
                    for (float offset : { 0.0f, -15.0f * AP::DEG, 15.0f * AP::DEG, -30.0f * AP::DEG, 30.0f * AP::DEG })
                    {
                        float const a = towardRole + offset;
                        candidates.push_back({ sx + d * std::cos(a), sy + d * std::sin(a), AP::FLOOR_Z });
                    }
            }
        }
        if (wrath)
        {
            reason = "wrath_run_out";
            for (int i = 0; i < 16; ++i)
            {
                float const a = float(i) * AP::TWO_PI / 16.0f;
                candidates.push_back({ SP::CENTER_X + SP::ROOM_RADIUS * std::cos(a), SP::CENTER_Y + SP::ROOM_RADIUS * std::sin(a), sz });
            }
        }
        Spot best{};
        float bestScore = -1.0e9f;
        bool found = false;
        OrbExposure bestExposure{};
        G3D::Vector3 const start(sx, sy, sz);
        float const runSpeed = (fight.kind == Boss::VoidReaver || wrath) ? bot->GetSpeed(MOVE_RUN) : 0.0f;
        std::vector<G3D::Vector3> const wrathNeighbors = wrath ? WrathNeighbors(bot, wrath->remainingMs) : std::vector<G3D::Vector3>{};
        // Gravity Lapse: everyone flies; candidates stay at the bot's height.
        bool const flying = fight.kind == Boss::Kaelthas && bot->HasAura(KP::SPELL_GRAVITY_LAPSE_FLY);
        for (Spot c : candidates)
        {
            if (flying)
            {
                c.z = sz;
                if (std::hypot(c.x - KP::CENTER_X, c.y - KP::CENTER_Y) > KP::FIGHT_RADIUS + 10.0f || InHazard(hazards, c.x, c.y, c.z, 0.5f))
                    continue;
                float const score = -std::hypot(c.x - sx, c.y - sy);
                if (!found || score > bestScore) { best = c; bestScore = score; found = true; }
                reason = "nether_vapor_escape";
                continue;
            }
            float z;
            // Before (2026-11-22): zHint FLOOR_Z / maxDelta 3 only in the quills.
            bool const floorProbe = (fight.kind == Boss::Alar && fight.alarPhase == AP::Phase::Quills) ||
                (blastDrop && c.z < AP::LEDGE_HEIGHT);
            float const zHint = floorProbe ? AP::FLOOR_Z : c.z;
            if (!Floor(bot, c.x, c.y, zHint, z, floorProbe ? 3.0f : 6.0f)) continue;
            c.z = z;
            float const travel = std::hypot(c.x - sx, c.y - sy);
            float score = -travel;
            OrbExposure exposure{};
            // 2026-11-23: the blast escape prefers the floor (jump down) over a walk along the ledge.
            if (blastDrop && c.z > AP::LEDGE_HEIGHT) score -= 15.0f;
            switch (fight.kind)
            {
                case Boss::Alar:
                    if (fight.alarPhase == AP::Phase::Quills)
                    {
                        if (!AP::QuillSafe(c.x, c.y, c.z) || AP::CentreDistance(c.x, c.y) > AP::REFUGE_MAX) continue;
                        if (ledgeQuillsDrop)
                        {
                            if (travel > 26.0f)
                                score -= (travel - 26.0f) * 3.0f;
                            else if (hasRoleSpot && roleSpot.z <= AP::LEDGE_HEIGHT)
                                score -= 0.6f * std::hypot(c.x - roleSpot.x, c.y - roleSpot.y);
                        }
                    }
                    else if (AP::CentreDistance(c.x, c.y) > AP::FIGHT_RADIUS + 4.0f) continue;
                    if (InHazard(hazards, c.x, c.y, c.z, 0.5f)) continue;
                    break;
                case Boss::VoidReaver:
                {
                    if (std::hypot(c.x - VP::CENTER_X, c.y - VP::CENTER_Y) > VP::SPOT_RADIUS || InHazard(hazards, c.x, c.y, c.z, 0.5f)) continue;
                    float const fromBoss = std::hypot(c.x - boss->GetPositionX(), c.y - boss->GetPositionY());
                    if ((role == Role::Ranged || role == Role::Healer) && (fromBoss < VP::RING_MIN || fromBoss > VP::RING_MAX)) score -= 25.0f;
                    // Before:
                    // int32 eta = 100000;
                    // for (OrbThreat const& orb : fight.orbs)
                    //     if (AP::Dist3(sx, sy, sz, orb.x, orb.y, orb.z) < VP::ORB_CLEAR) eta = std::min(eta, orb.etaMs);
                    // if (!VP::EscapeInTime(travel, eta)) score -= 15.0f;
                    // Check the position at every impact, including orbs crossed en route.
                    G3D::Vector3 const step = G3D::Vector3(c.x, c.y, c.z) - start;
                    float const length = step.length();
                    exposure = VP::OrbExposure(fight.orbs, [&](int32 etaMs)
                    {
                        return length > 0.0f ? start + step * std::min(1.0f, VP::DodgeTravel(runSpeed, etaMs) / length) : start;
                    });
                    reason = "arcane_orb_dodge";
                    break;
                }
                case Boss::Kaelthas:
                    // Before (2026-12-01):
                    // if (std::hypot(c.x - KP::CENTER_X, c.y - KP::CENTER_Y) > KP::FIGHT_RADIUS + 15.0f ||
                    //     InHazard(hazards, c.x, c.y, c.z, 0.5f)) continue;
                    // The advisors are fought in the west room as well (outside the dais circle).
                    if (!KP::InHall(c.x, c.y) || InHazard(hazards, c.x, c.y, c.z, 0.5f)) continue;
                    reason = "kael_hazard_escape";
                    break;
                case Boss::Solarian:
                    if (std::hypot(c.x - SP::CENTER_X, c.y - SP::CENTER_Y) > SP::ROOM_RADIUS + 3.0f) continue;
                    if (wrath)
                    {
                        G3D::Vector3 const step = G3D::Vector3(c.x, c.y, c.z) - start;
                        float const distance = step.length();
                        if (distance < 0.5f) continue;
                        G3D::Vector3 const landing = start + step * std::min(1.0f, SP::WrathTravel(runSpeed, wrath->remainingMs) / distance);
                        score = SP::WrathSpotScore(WrathClearance(wrathNeighbors, landing.x, landing.y), distance, wrath->remainingMs, runSpeed);
                    }
                    else
                    {
                        if (InHazard(hazards, c.x, c.y, c.z, 0.5f)) continue;
                        reason = fight.solPhase == SP::Phase::Void && boss && D3(bot, boss) < SP::SCREAM_CLEAR ? "scream_clear" : "wrath_clear";
                    }
                    break;
                default:
                    continue;
            }
            if (!found || exposure < bestExposure || (exposure == bestExposure && score > bestScore))
            {
                best = c;
                bestScore = score;
                bestExposure = exposure;
                found = true;
            }
        }
        if (!found) return false;
        if (fight.kind == Boss::Alar && fight.alarPhase != AP::Phase::Quills)
        {
            Hazard blast;
            reason = AlarRebirthBlast(fight, blast) && D3(bot, blast.x, blast.y, blast.z) < blast.radius ? "rebirth_clear" : "flame_patch_escape";
            if (AlarP1Blast(fight) && fight.boss && D3(bot, fight.boss) < AP::P1_BLAST_CLEAR) reason = "p1_blast_clear";
        }
        out = best;
        return true;
    }
}

char const* TempestKeep::BossName(Boss kind)
{
    switch (kind)
    {
        case Boss::Alar: return "alar";
        case Boss::VoidReaver: return "void reaver";
        case Boss::Solarian: return "solarian";
        case Boss::Kaelthas: return "kaelthas";
        default: return "tempest keep";
    }
}

Encounter TempestKeep::GetEncounter(PlayerbotAI* ai, Boss kind)
{
    Encounter fight;
    fight.kind = kind;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || kind == Boss::None || !bot->IsInWorld() || !bot->IsAlive() || !bot->GetGroup() || bot->GetMapId() != MAP_THE_EYE)
        return fight;
    RoomInfo const room = Room(kind);
    if (D2(bot, room.x, room.y) > room.range) return fight;
    auto* value = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state");
    TempestKeepState state = value->Get();
    bool dirty = false;
    if (state.kind != kind)
    {
        state = TempestKeepState();
        state.kind = kind;
        dirty = true;
    }
    uint32 const now = WorldTimer::getMSTime();
    Unit* boss = state.boss ? ai->GetUnit(state.boss) : nullptr;
    if (!boss || boss->GetEntry() != room.entry)
    {
        boss = nullptr;
        if (kind == Boss::Alar || kind == Boss::Kaelthas)
            if (auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData()))
                boss = instance->GetSingleCreatureFromStorage(room.entry, true);
        if (!boss && (!state.bossScan || WorldTimer::getMSTimeDiff(state.bossScan, now) >= BOSS_SCAN_MS))
        {
            state.bossScan = now;
            dirty = true;
            std::vector<Unit*> const found = Scan(bot, { room.entry }, room.range + 30.0f);
            if (!found.empty()) boss = found.front();
        }
        ObjectGuid const guid = boss ? boss->GetObjectGuid() : ObjectGuid();
        if (guid && guid != state.boss)
        {
            state.boss = guid;
            dirty = true;
        }
    }
    if (!boss || !boss->IsInWorld() || boss->GetMap() != bot->GetMap() || !boss->IsAlive() || !boss->IsInCombat() ||
        boss->GetCombatManager().IsEvadingHome())
    {
        if (state.engaged || state.sawPhaseTwo || state.platform != -1 || state.sawWeapons || state.sawSolo)
        {
            ObjectGuid const keep = state.boss;
            state = TempestKeepState();
            state.kind = kind;
            state.boss = keep;
            dirty = true;
        }
        if (dirty) value->Set(state);
        return fight;
    }
    // Sticky once engaged: Al'ar's rebirth and Solarian's split make them unattackable.
    if (state.engaged != boss->GetObjectGuid())
    {
        // The instance state also covers a bot joining after Solarian disappears.
        bool engaged = IsGroupEngagedAoeTarget(ai, boss);
        if (kind == Boss::Kaelthas || kind == Boss::Solarian)
        {
            auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData());
            engaged = instance && instance->GetData(kind == Boss::Kaelthas ? TYPE_KAELTHAS : TYPE_SOLARIAN) == IN_PROGRESS;
        }
        if (!engaged)
        {
            if (dirty) value->Set(state);
            return fight;
        }
        state.engaged = boss->GetObjectGuid();
        // 2026-11-22: sync Al'ar state (alarShift, platform, catchPlatform, quillsAssigned,
        // sawPhaseTwo) from an already-engaged raid bot so a battle-rezzed tank never
        // disagrees on tank-0/tank-1 ramp ownership (18:47 pull: Jedut vs Ikpi both ti=0).
        if (kind == Boss::Alar)
        {
            for (Player* member : Members(bot))
            {
                if (member == bot) continue;
                PlayerbotAI* memberAi = member->GetPlayerbotAI();
                if (!memberAi || memberAi->IsRealPlayer()) continue;
                TempestKeepState const other = memberAi->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state")->Get();
                if (other.kind == Boss::Alar && other.engaged == state.engaged)
                {
                    state.sawPhaseTwo = other.sawPhaseTwo;
                    state.platform = other.platform;
                    state.alarShift = other.alarShift;
                    state.quillsAssigned = other.quillsAssigned;
                    state.catchPlatform = other.catchPlatform;
                    state.tankOrder = other.tankOrder;
                    break;
                }
            }
        }
        dirty = true;
    }
    fight.active = true;
    fight.boss = boss;
    fight.tanks = SortedTanks(bot, room, state.tankOrder.empty() ? nullptr : &state.tankOrder);
    if (state.tankOrder.empty() && !fight.tanks.empty())
    {
        for (Player* t : fight.tanks) state.tankOrder.push_back(t->GetObjectGuid());
        dirty = true;
    }
    switch (kind)
    {
        case Boss::Alar: ReadAlar(ai, fight, state, dirty, now); break;
        case Boss::VoidReaver: CollectOrbs(boss, fight.orbs); break;
        case Boss::Solarian: ReadSolarian(ai, fight, state, dirty, now); break;
        case Boss::Kaelthas: ReadKaelthas(ai, fight, state, dirty, now); break;
        default: break;
    }
    int const phase = kind == Boss::Alar ? int(fight.alarPhase) : kind == Boss::Solarian ? int(fight.solPhase) :
        kind == Boss::Kaelthas ? int(fight.kaelPhase) : 0;
    if (phase != state.loggedPhase)
    {
        state.loggedPhase = phase;
        dirty = true;
        static char const* const alarPhases[] = { "one", "quills", "rebirth", "two", "dive_bomb" };
        static char const* const solPhases[] = { "normal", "split", "void" };
        static char const* const kaelPhases[] = { "advisors", "weapons", "council", "solo", "transition", "ground", "gravity" };
        GroupBotTrace::LogReason(ai, BossName(kind), "phase", boss, std::string("phase=") +
            (kind == Boss::Alar ? alarPhases[phase] : kind == Boss::Solarian ? solPhases[phase] :
                kind == Boss::Kaelthas ? kaelPhases[phase] : "fight") +
            ";platform=" + std::to_string(fight.platform) + ";tanks=" + std::to_string(fight.tanks.size()));
    }
    if (dirty) value->Set(state);
    return fight;
}

Encounter TempestKeep::GetActiveEncounter(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_THE_EYE) return Encounter();
    for (Boss kind : { Boss::Alar, Boss::VoidReaver, Boss::Solarian, Boss::Kaelthas })
    {
        RoomInfo const room = Room(kind);
        if (D2(bot, room.x, room.y) > room.range) continue;
        Encounter fight = GetEncounter(ai, kind);
        if (fight.active) return fight;
    }
    return Encounter();
}

Unit* TempestKeep::GetTarget(PlayerbotAI* ai, Encounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active || RoleOf(ai, fight, bot) == Role::Healer) return nullptr;
    switch (fight.kind)
    {
        case Boss::Alar:
        {
            // Before (2026-11-22): return AlarTarget(ai, fight);
            // 2026-11-23: AttackAction refuses anything past AiPlayerbot.SightDistance (60 yd 2D), so
            // a far Ember / Al'ar made "alar coordinate" fail every tick (Jedut at the west wall,
            // 07:14:24-07:15:14). Past that range the bot only walks (its spot); no target yet.
            Unit* target = AlarTarget(ai, fight);
            if (target && IsGroupTank(fight, bot) &&
                D2(bot, target->GetPositionX(), target->GetPositionY()) > sPlayerbotAIConfig.sightDistance - 2.0f)
                return nullptr;
            return target;
        }
        case Boss::VoidReaver: return AttackAllowed(ai, fight, fight.boss) ? fight.boss : nullptr;
        case Boss::Solarian: return SolarianTarget(ai, fight);
        case Boss::Kaelthas:
        {
            // 2026-12-01 (21:37 pull): AttackAction refuses targets past SightDistance (60 yd 2D);
            // keep returning nullptr until the bot walks inside 58 yd via KaelSpot.
            Unit* target = KaelTarget(ai, fight);
            if (target && D2(bot, target->GetPositionX(), target->GetPositionY()) > sPlayerbotAIConfig.sightDistance - 2.0f)
                return nullptr;
            return target;
        }
        default: return nullptr;
    }
}

Unit* TempestKeep::GetTaunt(PlayerbotAI* ai, Encounter const& fight, std::string& spell)
{
    Player* bot = ai->GetBot();
    if (!fight.active || !IsGroupTank(fight, bot) || bot->IsCrowdControlled()) return nullptr;
    Taunt const taunt = TauntOf(bot);
    if (!taunt.name || !bot->IsSpellReady(taunt.id)) return nullptr;
    auto tryTaunt = [&](Unit* enemy) -> Unit*
    {
        if (!enemy || !TauntAllowed(ai, fight, enemy)) return nullptr;
        Unit* target = taunt.onVictim ? enemy->GetVictim() : enemy;
        if (!target || !ai->CanCastSpell(taunt.name, target, 0)) return nullptr;
        spell = taunt.name;
        return target;
    };
    if (Unit* target = tryTaunt(fight.boss)) return target;
    if (AlarSwapDue(fight, bot)) return nullptr; // Reach Al'ar before spending the swap taunt on an Ember.
    if (AlarFloorPhase(fight) && EmberDuty(fight, bot))
    {
        // Pick up the Ember hitting a healer or DPS before peeling one off another tank.
        for (Unit* ember : fight.embers)
            if (!IsGroupTank(fight, ember->GetVictim()))
                if (Unit* target = tryTaunt(ember)) return target;
    }
    if (fight.kind == Boss::Solarian)
    {
        for (Unit* priest : fight.priests)
            if (Unit* target = tryTaunt(priest)) return target;
        Unit* best = nullptr;
        int bestScore = 0;
        for (Unit* agent : fight.agents)
        {
            int const score = SolarianAddPriority(fight, agent, SP::Add::Agent) * 100 - int(D3(bot, agent));
            if (score > bestScore)
                if (Unit* target = tryTaunt(agent))
                {
                    best = target;
                    bestScore = score;
                }
        }
        return best;
    }
    for (std::vector<Unit*> const* list : { &fight.embers, &fight.priests, &fight.agents, &fight.advisors, &fight.weapons, &fight.phoenixes })
        for (Unit* enemy : *list)
            if (Unit* target = tryTaunt(enemy)) return target;
    return nullptr;
}

bool TempestKeep::AlarSupport(PlayerbotAI* ai, Encounter const& fight, bool execute)
{
    if (fight.kind != Boss::Alar || !AlarFloorPhase(fight)) return false;
    Player* bot = ai->GetBot();
    Player* handler = EmberTank(fight);
    auto* ctx = ai->GetAiObjectContext();
    auto* value = ctx->GetValue<TempestKeepState>("tempest keep state");
    auto state = value->Get();

    auto spellId = [ctx](char const* name) { return ctx->GetValue<uint32>("spell id", name)->Get(); };
    auto canCast = [&](uint32 id, Unit* target)
    {
        SpellEntry const* spell = sServerFacade.LookupSpellInfo(id);
        if (!spell || !bot->IsSpellReady(id) || bot->HasGCD(spell) || !bot->IsWithinLOSInMap(target)) return false;
        return !sServerFacade.isMoving(bot) && ai->CanCastSpell(id, target, 0);
    };
    auto castOn = [&](uint32 id, Unit* target)
    {
        ObjectGuid const previous = bot->GetSelectionGuid();
        bool const cast = ai->CastSpell(id, target);
        bot->SetSelectionGuid(previous);
        return cast;
    };

    namespace MP = RaidMisdirectionPolicy;
    if (bot->getClass() == CLASS_HUNTER)
    {
        bool const armed = bot->HasAura(MP::SPELL_MISDIRECTION);
        bool const casting = bot->IsNonMeleeSpellCasted(false, false, true);
        if (state.alarMdEmber)
        {
            Unit* target = ai->GetUnit(state.alarMdEmber);
            bool const expired = WorldTimer::getMSTimeDiff(state.alarMdStarted, WorldTimer::getMSTime()) >= 5500;
            bool const finish = !armed || expired || !handler || handler->GetObjectGuid() != state.alarMdTank ||
                !target || !target->IsAlive() || target->GetVictim() == handler ||
                (!AP::MayStackEmbers(target->GetHealthPercent()) && !AlarEmberIsolated(ai, fight, target));
            if (finish && !casting)
            {
                if (!execute) return true;
                if (armed) bot->RemoveAurasDueToSpell(MP::SPELL_MISDIRECTION);
                state.alarMdEmber.Clear();
                state.alarMdTank.Clear();
                value->Set(state);
                return false; // Continue with normal encounter targeting on the same tick.
            }
            if (finish || casting) return false;
            for (char const* name : { "arcane shot", "steady shot" })
            {
                uint32 const id = spellId(name);
                if (!canCast(id, target)) continue;
                if (!execute) return true;
                if (!castOn(id, target)) continue;
                GroupBotTrace::LogReason(ai, "alar", "ember_md_shot", target, std::string("spell=") + name);
                return true;
            }
            return false;
        }
        if (!handler || armed || casting || handler->HasAura(MP::SPELL_ON_TANK) || !canCast(MP::SPELL_MISDIRECTION, handler))
            return false;
        Unit* loose = Nearest(bot, fight.embers, AP::DIVE_RANGED_MAX, [&](Unit* ember)
        {
            return ember->GetPositionZ() <= AP::LEDGE_HEIGHT && !IsGroupTank(fight, ember->GetVictim()) &&
                (AP::MayStackEmbers(ember->GetHealthPercent()) || AlarEmberIsolated(ai, fight, ember)) &&
                (canCast(spellId("arcane shot"), ember) || canCast(spellId("steady shot"), ember));
        });
        if (!loose) return false;
        if (!execute) return true;
        // Without this, the next Auto Shot into Al'ar can spend the redirect before the add shot.
        bot->InterruptSpell(CURRENT_AUTOREPEAT_SPELL);
        if (!castOn(MP::SPELL_MISDIRECTION, handler)) return false;
        state.alarMdEmber = loose->GetObjectGuid();
        state.alarMdTank = handler->GetObjectGuid();
        state.alarMdStarted = WorldTimer::getMSTime();
        value->Set(state);
        GroupBotTrace::LogReason(ai, "alar", "ember_misdirection", loose, std::string("tank=") + handler->GetName());
        return true;
    }

    if (fight.alarPhase != AP::Phase::Two || !handler || RoleOf(ai, fight, bot) != Role::Ranged ||
        bot->GetVictim() != fight.boss || bot->IsNonMeleeSpellCasted(false, false, true)) return false;
    std::vector<char const*> spells;
    switch (bot->getClass())
    {
        case CLASS_WARLOCK: spells = { "corruption", "curse of agony", "unstable affliction" }; break;
        case CLASS_PRIEST: spells = { "shadow word: pain", "vampiric touch" }; break;
        case CLASS_DRUID: spells = { "insect swarm", "moonfire" }; break;
        default: return false;
    }
    bool const withdrawing = AlarWithdrawingEmbers(ai, fight, handler) ||
        (!AP::MayStackEmbers(LowestEmberHp(fight)) && sServerFacade.isMoving(handler));
    for (Unit* ember : fight.embers)
    {
        if (ember->GetPositionZ() > AP::LEDGE_HEIGHT || ember->GetVictim() != handler ||
            !EmberThreatReady(bot, ember, handler)) continue;
        bool const isolated = AlarEmberIsolated(ai, fight, ember);
        for (char const* name : spells)
        {
            uint32 const id = spellId(name);
            auto const key = std::make_pair(ember->GetObjectGuid(), id);
            SpellAuraHolder const* aura = ember->GetSpellAuraHolder(id, bot->GetObjectGuid());
            bool const refreshing = aura || std::find(state.alarDots.begin(), state.alarDots.end(), key) != state.alarDots.end();
            // Refresh only on an isolated Ember and only once its existing DoT has run out.
            if (aura || !AP::MayApplyEmberDot(refreshing, isolated, withdrawing, ember->GetHealthPercent()) ||
                !canCast(id, ember)) continue;
            if (!execute) return true;
            if (!castOn(id, ember)) continue;
            if (!refreshing)
            {
                state.alarDots.erase(std::remove_if(state.alarDots.begin(), state.alarDots.end(), [ai](auto const& dot)
                {
                    Unit* unit = ai->GetUnit(dot.first);
                    return !unit || !unit->IsAlive();
                }), state.alarDots.end());
                state.alarDots.push_back(key);
                value->Set(state);
            }
            GroupBotTrace::LogReason(ai, "alar", refreshing ? "ember_dot_refresh" : "ember_dot", ember, std::string("spell=") + name);
            return true;
        }
    }
    return false;
}

std::string TempestKeep::GetInterrupt(PlayerbotAI* ai, Encounter const& fight, Unit*& target)
{
    target = nullptr;
    if (!fight.active || (fight.kind != Boss::Solarian && fight.kind != Boss::Kaelthas)) return {};
    Player* bot = ai->GetBot();
    // Casters worth a kick: Solarium Priests' Great Heal; Kael's Fireball / Pyroblast once
    // the Shock Barrier is down; Capernian's Fireball.
    std::vector<Unit*> casters;
    bool staffFar = false;
    if (fight.kind == Boss::Solarian) casters = fight.priests;
    else
    {
        casters.push_back(fight.boss);
        for (Unit* advisor : fight.advisors)
            if (advisor->GetEntry() == KP::NPC_CAPERNIAN) casters.push_back(advisor);
        if (fight.cosmicInfuser) casters.push_back(fight.cosmicInfuser);
        if (fight.staffWeapon)
        {
            staffFar = !fight.weaponAoeTank || D2(fight.staffWeapon, fight.weaponAoeTank->GetPositionX(), fight.weaponAoeTank->GetPositionY()) > 10.0f;
            if (staffFar) casters.push_back(fight.staffWeapon);
        }
    }
    std::vector<Player*> assigned;
    for (Unit* priest : casters)
    {
        Spell* heal = priest ? priest->GetCurrentSpell(CURRENT_GENERIC_SPELL) : nullptr;
        if (!heal || heal->getState() > SPELL_STATE_DELAYED || !heal->IsInterruptible()) continue;
        uint32 const castId = heal->m_spellInfo->Id;
        if (fight.kind == Boss::Solarian ? castId != SP::SPELL_GREAT_HEAL :
            !KP::KickWorthIt(castId, fight.barrier, staffFar && priest == fight.staffWeapon)) continue;
        Player* best = nullptr;
        std::string bestSpell;
        float bestDistance = 1000.0f;
        for (Player* candidate : Members(bot))
        {
            PlayerbotAI* candidateAI = candidate->GetPlayerbotAI();
            if (!candidateAI || (fight.kind == Boss::Solarian && (candidateAI->IsRealPlayer() ||
                candidate->HasAura(SP::SPELL_WRATH) || std::find(assigned.begin(), assigned.end(), candidate) != assigned.end())) ||
                candidate->IsCrowdControlled() || !HasInterrupt(candidate) ||
                !candidate->IsWithinDistInMap(priest, INTERRUPT_RANGE) || !candidate->IsWithinLOSInMap(priest)) continue;
            for (char const* name : { "kick", "pummel", "shield bash", "counterspell", "earth shock", "silencing shot", "silence" })
            {
                uint32 const id = candidateAI->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
                SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
                if (!spell || !candidate->HasSpell(id) || !candidate->IsSpellReady(id) || candidate->HasGCD(spell) ||
                    !candidateAI->CanCastSpell(name, priest, 0)) continue;
                float const distance = D3(candidate, priest);
                if (!best || distance < bestDistance - 0.01f ||
                    (std::fabs(distance - bestDistance) <= 0.01f && candidate->GetObjectGuid() < best->GetObjectGuid()))
                {
                    best = candidate;
                    bestSpell = name;
                    bestDistance = distance;
                }
                break;
            }
        }
        if (best == bot)
        {
            target = priest;
            return bestSpell;
        }
        if (best && fight.kind == Boss::Solarian) assigned.push_back(best);
    }
    return {};
}

Unit* TempestKeep::GetFearWard(PlayerbotAI* ai, Encounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active || fight.tanks.empty() || bot->getClass() != CLASS_PRIEST || bot->IsCrowdControlled()) return nullptr;
    Player* tank = nullptr;
    if (fight.kind == Boss::Solarian)
    {
        if (bot->HasAura(SP::SPELL_WRATH)) return nullptr;
        if (fight.solPhase != SP::Phase::Void && fight.boss->GetHealthPercent() > SP::VOID_HEALTH + 5.0f) return nullptr;
        tank = SolarianBossTank(fight);
    }
    else if (fight.kind == Boss::Kaelthas)
    {
        // Lord Sanguinar's Bellowing Roar (35 yd fear): ward his tank.
        // Also just before his release (Thaladred low), so the ward is up for the first Roar.
        if (KP::WardSanguinarTank(fight.sanguinar != nullptr, fight.thaladred != nullptr,
            fight.thaladred ? fight.thaladred->GetHealthPercent() : 100.0f, fight.kaelPhase))
        {
            int const slot = KP::CouncilTankFor(KP::NPC_SANGUINAR, int(fight.tanks.size()));
            if (slot >= 0) tank = fight.tanks[slot];
        }
    }
    if (!tank) return nullptr;
    if (tank->HasAura(SP::SPELL_FEAR_WARD) || !bot->IsWithinDistInMap(tank, 30.0f)) return nullptr;
    // One priest: the lowest GUID bot actually able to reach and cast on the tank.
    for (Player* member : Members(bot))
        if (member->getClass() == CLASS_PRIEST && member->GetPlayerbotAI() && member->HasSpell(SP::SPELL_FEAR_WARD) &&
            member->IsSpellReady(SP::SPELL_FEAR_WARD) && member->GetObjectGuid() < bot->GetObjectGuid() &&
            !member->GetPlayerbotAI()->IsRealPlayer() && !member->IsCrowdControlled() &&
            (fight.kind != Boss::Solarian || !member->HasAura(SP::SPELL_WRATH)) &&
            member->IsWithinDistInMap(tank, 30.0f) && member->GetPlayerbotAI()->CanCastSpell("fear ward", tank, 0)) return nullptr;
    if (!bot->HasSpell(SP::SPELL_FEAR_WARD) || !bot->IsSpellReady(SP::SPELL_FEAR_WARD)) return nullptr;
    return ai->CanCastSpell("fear ward", tank, 0) ? tank : nullptr;
}

// ---- Kael'thas advisors & Earth totem cycle (2026-12-01) ---------------------
char* strstri(const char* haystack, const char* needle);
namespace
{
    uint8 EarthTotemCode(Totem const* totem)
    {
        if (!totem || !totem->IsAlive()) return 0;
        char const* name = totem->GetName();
        if (!name || strstri(name, "tremor")) return 0;
        if (strstri(name, "strength of earth")) return 1;
        if (strstri(name, "stoneskin")) return 2;
        if (strstri(name, "stoneclaw")) return 3;
        if (strstri(name, "earthbind")) return 4;
        return 0;
    }

    char const* EarthTotemSpellName(uint8 code)
    {
        switch (code)
        {
            case 1: return "strength of earth totem";
            case 2: return "stoneskin totem";
            case 3: return "stoneclaw totem";
            case 4: return "earthbind totem";
            default: return nullptr;
        }
    }

    bool IsNonTremorEarthTotem(SpellEntry const* spell)
    {
        char const* name = spell ? spell->SpellName[0] : nullptr;
        if (!name || !*name) return false;
        return strstri(name, "strength of earth totem") || strstri(name, "stoneskin totem") ||
            strstri(name, "stoneclaw totem") || strstri(name, "earthbind totem") ||
            strstri(name, "earth elemental totem");
    }
}

bool TempestKeep::GetTremor(PlayerbotAI* ai, Encounter const& fight)
{
    Player* bot = ai->GetBot();
    if (!fight.active || fight.kind != Boss::Kaelthas || bot->getClass() != CLASS_SHAMAN || ai->IsRealPlayer()) return false;
    if (!fight.tremorWindow || bot->IsCrowdControlled()) return false;
    if (!bot->HasSpell(KP::SPELL_TREMOR_TOTEM) || !bot->IsSpellReady(KP::SPELL_TREMOR_TOTEM) || bot->IsNonMeleeSpellCasted(false, false, true))
        return false;
    if (ai->GetAiObjectContext()->GetValue<bool>("has totem", "tremor totem")->Get()) return false;
    return ai->CanCastSpell("tremor totem", bot, 0);
}

void TempestKeep::RecordPreviousEarthTotem(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_SHAMAN) return;
    uint8 const code = EarthTotemCode(bot->GetTotem(TOTEM_SLOT_EARTH));
    if (!code) return;
    auto* value = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state");
    TempestKeepState state = value->Get();
    if (state.savedEarthTotem != code)
    {
        state.savedEarthTotem = code;
        value->Set(state);
    }
}

char const* TempestKeep::GetRestoreEarthTotem(PlayerbotAI* ai, Encounter const& fight)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!fight.active || fight.kind != Boss::Kaelthas || !bot || bot->getClass() != CLASS_SHAMAN || ai->IsRealPlayer())
        return nullptr;
    if (bot->IsCrowdControlled() || bot->IsNonMeleeSpellCasted(false, false, true)) return nullptr;
    auto* value = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state");
    TempestKeepState state = value->Get();
    if (!KP::ShouldRestoreEarthTotem(fight.tremorWindow, SubgroupFeared(bot), state.savedEarthTotem))
        return nullptr;
    if (Totem* totem = bot->GetTotem(TOTEM_SLOT_EARTH))
        if (EarthTotemCode(totem) == state.savedEarthTotem)
        {
            state.savedEarthTotem = 0;
            value->Set(state);
            return nullptr;
        }
    char const* spellName = EarthTotemSpellName(state.savedEarthTotem);
    if (!spellName) return nullptr;
    uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get();
    SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
    if (!spell || !bot->HasSpell(id) || !bot->IsSpellReady(id) || bot->HasGCD(spell)) return nullptr;
    return ai->CanCastSpell(spellName, bot, 0) ? spellName : nullptr;
}

void TempestKeep::ClearRestoredEarthTotem(PlayerbotAI* ai)
{
    if (!ai) return;
    auto* value = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state");
    TempestKeepState state = value->Get();
    if (state.savedEarthTotem != 0)
    {
        state.savedEarthTotem = 0;
        value->Set(state);
    }
}

bool TempestKeep::KaelFearWardReserved(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !spell || spell->Id != KP::SPELL_FEAR_WARD || bot->GetMapId() != MAP_THE_EYE) return false;
    if (D2(bot, KP::CENTER_X, KP::CENTER_Y) > KP::ENCOUNTER_RADIUS) return false;
    auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData());
    Creature* kael = instance ? instance->GetSingleCreatureFromStorage(KP::NPC_KAELTHAS, true) : nullptr;
    if (!kael || !kael->IsAlive()) return false;
    // The encounter's own cast (TempestKeepInterruptAction) bypasses this seam; any other
    // Fear Ward (self-buff, party buff) would put the 3 min cooldown on Sanguinar's release.
    return true;
}

Unit* TempestKeep::CapernianSearingPain(PlayerbotAI* ai, Encounter const& fight)
{
    Player* bot = ai->GetBot();
    Unit* capernian = fight.capernian;
    if (!fight.active || !capernian || bot != fight.capernianWarlock) return nullptr;
    if (bot->IsNonMeleeSpellCasted(false, false, true) || sServerFacade.isMoving(bot)) return nullptr;
    if (!bot->IsWithinDistInMap(capernian, SpellRangeOf(ai, "searing pain", 20.0f)) || !bot->IsWithinLOSInMap(capernian)) return nullptr;
    return ai->CanCastSpell("searing pain", capernian, 0) ? capernian : nullptr;
}

bool TempestKeep::CapernianMisdirection(PlayerbotAI* ai, Unit*& capernian, Player*& warlock)
{
    capernian = nullptr;
    warlock = nullptr;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_HUNTER || bot->GetMapId() != MAP_THE_EYE) return false;
    Encounter const fight = GetActiveEncounter(ai);
    if (!fight.active || fight.kind != Boss::Kaelthas || !fight.capernian || !fight.capernianWarlock) return false;
    // Until the warlock holds or leads threat on her, Misdirection goes to him.
    if (fight.capernianSettled) return false;
    if (!fight.capernianWarlock->IsAlive() || !bot->IsWithinDistInMap(fight.capernian, 40.0f)) return false;
    capernian = fight.capernian;
    warlock = fight.capernianWarlock;
    return true;
}

bool TempestKeep::KaelThreatExempt(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !target || bot->GetMapId() != MAP_THE_EYE) return false;
    Encounter const fight = GetActiveEncounter(ai);
    if (!fight.active || fight.kind != Boss::Kaelthas) return false;
    if (target->GetEntry() == KP::NPC_CAPERNIAN && fight.capernian == target)
    {
        if (fight.capernianWarlock == bot) return true;
        if (!fight.capernianWarlock || IsGroupTank(fight, bot)) return false;
        if (ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get() != target) return true;
        if (!fight.capernianSettled) return false;
        auto& table = target->getThreatManager();
        float own = table.getThreat(bot);
        if (Pet* pet = bot->GetPet()) own = std::max(own, table.getThreat(pet));
        return KP::CapernianDpsSafe(own, table.getThreat(fight.capernianWarlock));
    }
    if (target->GetEntry() == KP::NPC_LONGBOW && fight.longbow == target)
    {
        if (fight.longbowHunter == bot) return true;
        if (!fight.longbowHunter || IsGroupTank(fight, bot)) return false;
        if (ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get() != target) return true;
        if (!fight.longbowSettled) return false;
        auto& table = target->getThreatManager();
        float own = table.getThreat(bot);
        if (Pet* pet = bot->GetPet()) own = std::max(own, table.getThreat(pet));
        return KP::CapernianDpsSafe(own, table.getThreat(fight.longbowHunter));
    }
    return false;
}

bool TempestKeep::KaelLongbowHunterReserved(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_HUNTER || bot->GetMapId() != MAP_THE_EYE) return false;
    Encounter const fight = GetActiveEncounter(ai);
    return fight.active && fight.kind == Boss::Kaelthas && fight.kaelPhase == KP::Phase::Weapons &&
        fight.longbow != nullptr && fight.longbowHunter == bot;
}

bool TempestKeep::CapernianMisdirectionReserved(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_HUNTER || bot->GetMapId() != MAP_THE_EYE) return false;
    Encounter const fight = GetActiveEncounter(ai);
    if (!fight.active || fight.kind != Boss::Kaelthas || !fight.capernianWarlock || !fight.capernianWarlock->IsAlive()) return false;
    if (fight.kaelPhase != KP::Phase::Advisors && fight.kaelPhase != KP::Phase::Council) return false;
    if (fight.capernianSettled) return false;
    // The lowest-GUID bot hunter whose Misdirection is ready keeps it for the warlock.
    RoomInfo const room = Room(Boss::Kaelthas);
    Player* reserved = nullptr;
    for (Player* member : Members(bot))
    {
        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        if (member->getClass() != CLASS_HUNTER || !memberAi || memberAi->IsRealPlayer() || !member->IsAlive() ||
            D2(member, room.x, room.y) >= room.range || !member->IsSpellReady(RaidMisdirectionPolicy::SPELL_MISDIRECTION)) continue;
        if (!reserved || member->GetObjectGuid() < reserved->GetObjectGuid()) reserved = member;
    }
    return reserved == bot;
}

float TempestKeep::SolarianArcaneAbsorb(Unit const* target)
{
    float remaining = 0.0f;
    for (Aura const* aura : target->GetAurasByType(SPELL_AURA_SCHOOL_ABSORB))
        if (aura->GetModifier()->m_miscvalue & SPELL_SCHOOL_MASK_ARCANE)
            remaining += float(std::max(0, aura->GetAmount()));
    return remaining;
}

SP::HealPriority TempestKeep::SolarianHealingPriority(Encounter const& fight, Unit* target)
{
    if (fight.kind != Boss::Solarian || !fight.active || !target || !target->IsPlayer() || !target->IsAlive()) return {};
    bool wrathImminent = false;
    for (WrathCarrier const& wrath : fight.carriers)
        if (wrath.player == target && wrath.remainingMs <= 2500)
            wrathImminent = true;
    float addDamage = 0.0f;
    for (Unit* attacker : target->getAttackers())
        if (attacker->GetEntry() == SP::NPC_AGENT && attacker->CanReachWithMeleeAttack(target))
            addDamage += attacker->GetFloatValue(UNIT_FIELD_MAXDAMAGE);
    bool const holding = (fight.solPhase != SP::Phase::Split && fight.boss->GetVictim() == target) ||
        std::any_of(fight.priests.begin(), fight.priests.end(),
        [target](Unit* priest) { return priest->GetVictim() == target; });
    float const missileDamage = fight.missileTarget == target->GetObjectGuid() ?
        SP::MissileDamage(std::min(fight.missileTicks, 2u), SolarianArcaneAbsorb(target)) : 0.0f;
    return SP::HealingPriority(float(target->GetHealth()), float(target->GetMaxHealth()), missileDamage, wrathImminent, holding, addDamage);
}

bool TempestKeep::SolarianAddThreatExempt(PlayerbotAI* ai, Unit* target)
{
    if (!target || ai->GetBot()->GetMapId() != MAP_THE_EYE ||
        (target->GetEntry() != SP::NPC_AGENT && target->GetEntry() != SP::NPC_PRIEST)) return false;
    Encounter const fight = GetEncounter(ai, Boss::Solarian);
    auto const& adds = target->GetEntry() == SP::NPC_AGENT ? fight.agents : fight.priests;
    return fight.active && std::find(adds.begin(), adds.end(), target) != adds.end();
}

bool TempestKeep::Falling(Unit const* unit)
{
    // Only true for actual gravity falls (FALL_MOTION_TYPE or MOVEFLAG_FALLING), NEVER for
    // normal walking/running splines (!movespline->Finalized() was true during every walk and
    // blocked ledge escapes and ramp-climb transitions mid-walk).
    return unit && (unit->GetMotionMaster()->GetCurrentMovementGeneratorType() == FALL_MOTION_TYPE ||
        unit->IsFalling());
}

bool TempestKeep::Floating(Unit* unit)
{
    if (!unit || !unit->IsAlive() || Falling(unit) || unit->IsTaxiFlying()) return false;
    float const x = unit->GetPositionX(), y = unit->GetPositionY(), z = unit->GetPositionZ();
    float const floor = unit->GetMap()->GetHeight(x, y, z + 0.5f);
    return floor > INVALID_HEIGHT && z - floor > 2.5f;
}

bool TempestKeep::PetInQuills(Encounter const& fight, Unit* pet)
{
    if (!pet || !pet->IsAlive() || fight.kind != Boss::Alar || fight.alarPhase != AP::Phase::Quills || Falling(pet)) return false;
    return pet->GetPositionZ() > AP::LEDGE_HEIGHT && !AP::QuillSafe(pet->GetPositionX(), pet->GetPositionY(), pet->GetPositionZ());
}

void TempestKeep::PetQuillsDrop(Unit* pet, float& x, float& y, float& z)
{
    float const px = pet->GetPositionX(), py = pet->GetPositionY();
    float const bearing = std::atan2(py - AP::CENTER.y, px - AP::CENTER.x);
    // Straight in toward the centre, onto the floor inside the refuge (quill-safe).
    float const radius = std::min(AP::CentreDistance(px, py) - 8.0f, AP::REFUGE_RADIUS + 6.0f);
    AP::Point const p = AP::FloorPoint(bearing, std::max(radius, AP::REFUGE_RADIUS - 10.0f), 0.0f);
    x = p.x; y = p.y; z = p.z;
    float const h = pet->GetMap()->GetHeight(x, y, AP::FLOOR_Z + 3.0f);
    if (h > INVALID_HEIGHT && std::fabs(h - AP::FLOOR_Z) < 3.0f) z = h;
}

bool TempestKeep::Urgent(PlayerbotAI* ai, Encounter const& fight)
{
    if (!fight.active) return false;
    Player* bot = ai->GetBot();
    float const x = bot->GetPositionX(), y = bot->GetPositionY(), z = bot->GetPositionZ();
    if (fight.kind == Boss::Alar)
    {
        if (Falling(bot)) return false;
        Pet* pet = bot->GetPet();
        if (Floating(bot) || (pet && Floating(pet)) || PetInQuills(fight, pet)) return true;
    }
    if (fight.kind == Boss::Alar && fight.alarPhase == AP::Phase::Quills && !AP::QuillSafe(x, y, z)) return true;
    if (fight.kind == Boss::Solarian)
        if (WrathCarrier const* wrath = OwnWrath(fight, bot))
        {
            if (wrath->remainingMs <= 0) return false;
            auto const neighbors = WrathNeighbors(bot, wrath->remainingMs);
            G3D::Vector3 const projected = SplinePositionAt(bot, G3D::Vector3(x, y, z), wrath->remainingMs);
            if (WrathClearance(neighbors, projected.x, projected.y) < SP::WRATH_CLEAR) return true;

            // A live escape spline that clears the raid at detonation needs
            // time to finish. A stationary carrier should start spreading now.
            auto const& state = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state")->Get();
            MovementGeneratorType const motion = bot->GetMotionMaster()->GetCurrentMovementGeneratorType();
            if (state.urgentMove && !bot->movespline->Finalized() && (motion == PATH_MOTION_TYPE || motion == POINT_MOTION_TYPE)) return false;
            return WrathClearance(WrathNeighbors(bot, 0), x, y) < SP::WRATH_CLEAR;
        }
    if (fight.kind == Boss::VoidReaver)
    {
        return !IsGroupTank(fight, bot) && VoidReaverCurrentExposure(bot, fight).first > 0;
    }
    // A boss tank never walks out of a wrath carrier: the carrier runs.
    if (fight.kind == Boss::Solarian && fight.boss && fight.boss->GetVictim() == bot) return false;
    // 2026-12-01 (16:16 pull): Thaladred's fixate target kites without stopping, and a bot
    // past a closed combat door comes back into the hall.
    if (fight.kind == Boss::Kaelthas && (KaelKiter(bot) || KP::BeyondDoor(x, y))) return true;
    return InHazard(Hazards(ai, fight), x, y, z);
}

bool TempestKeep::KaelKiter(Player* bot)
{
    if (!bot || bot->GetMapId() != MAP_THE_EYE || !bot->IsAlive()) return false;
    for (Unit* attacker : bot->getAttackers())
        if (attacker && attacker->GetEntry() == KP::NPC_THALADRED && attacker->IsAlive() && attacker->GetVictim() == bot)
            return true;
    return false;
}

bool TempestKeep::KaelKiting(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->movespline->Finalized() || !KaelKiter(bot)) return false;
    auto const& state = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state")->Get();
    return state.kind == Boss::Kaelthas && state.urgentMove && state.lastMove;
}

bool TempestKeep::VoidReaverMoving(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (bot->GetMapId() != MAP_THE_EYE || bot->movespline->Finalized()) return false;
    MovementGeneratorType const motion = bot->GetMotionMaster()->GetCurrentMovementGeneratorType();
    if (motion != PATH_MOTION_TYPE && motion != POINT_MOTION_TYPE) return false;
    auto const& state = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state")->Get();
    return state.kind == Boss::VoidReaver && state.engaged && state.lastMove;
}

bool TempestKeep::NeedsPosition(PlayerbotAI* ai, Encounter const& fight)
{
    if (!fight.active) return false;
    if (Urgent(ai, fight)) return true;
    Spot spot;
    float tolerance = 3.0f;
    if (!RoleSpot(ai, fight, spot, tolerance)) return false;
    Player* bot = ai->GetBot();
    return D3(bot, spot.x, spot.y, spot.z) > tolerance;
}

bool TempestKeep::DestinationMoved(PlayerbotAI* ai, Encounter const& fight, TempestKeepState const& state)
{
    if (!fight.active || !state.lastMove || state.urgentMove) return true;
    if (WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 800u) return false;
    Spot spot;
    float tolerance = 3.0f;
    if (!RoleSpot(ai, fight, spot, tolerance)) return false;
    return std::hypot(spot.x - state.moveX, spot.y - state.moveY) > 3.5f;
}

bool TempestKeep::OwnsMovement(PlayerbotAI* ai, Encounter const& fight)
{
    if (!fight.active) return false;
    if (Urgent(ai, fight)) return true;
    if (fight.kind == Boss::Solarian && OwnWrath(fight, ai->GetBot())) return true;
    Spot spot;
    float tolerance = 3.0f;
    return RoleSpot(ai, fight, spot, tolerance);
}

bool TempestKeep::FindRoute(PlayerbotAI* ai, Encounter const& fight, std::vector<G3D::Vector3>& route, char const*& reason)
{
    Player* bot = ai->GetBot();
    route.clear();
    Spot spot;
    if (Urgent(ai, fight))
    {
        reason = "hazard_escape";
        // 2026-12-01 (16:16 pull): Thaladred's fixate target runs the kite circle without stopping.
        if (fight.kind == Boss::Kaelthas && KaelKiter(bot) && fight.thaladred)
        {
            KP::KitePoint const ahead = KP::KiteAhead(bot->GetPositionX(), bot->GetPositionY(),
                fight.thaladred->GetPositionX(), fight.thaladred->GetPositionY());
            float z;
            if (Floor(bot, ahead.x, ahead.y, KP::FLOOR_Z, z, 6.0f))
            {
                reason = "thaladred_kite";
                RouteTo(bot, ahead.x, ahead.y, z, route);
                return true;
            }
        }
        if (!EscapeSpot(ai, fight, spot, reason)) return false;
        // Gravity Lapse: nobody touches the floor; fly straight.
        if (fight.kind == Boss::Kaelthas && bot->HasAura(KP::SPELL_GRAVITY_LAPSE_FLY))
        {
            route = { G3D::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()), G3D::Vector3(spot.x, spot.y, spot.z) };
            return true;
        }
        // Flame Quills from a ledge: the stairs are far too long, drop straight to the floor.
        if (fight.kind == Boss::Alar && fight.alarPhase == AP::Phase::Quills && bot->GetPositionZ() > AP::LEDGE_HEIGHT)
        {
            reason = "quills_drop";
            route = { G3D::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()), G3D::Vector3(spot.x, spot.y, spot.z) };
            return true;
        }
        // 2026-11-23: his phase 1 Ember Blast is due: a ledge bot jumps down the same way.
        if (AlarP1Blast(fight) && bot->GetPositionZ() > AP::LEDGE_HEIGHT && spot.z < AP::LEDGE_HEIGHT)
        {
            reason = "blast_drop";
            route = { G3D::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()), G3D::Vector3(spot.x, spot.y, spot.z) };
            return true;
        }
        RouteTo(bot, spot.x, spot.y, spot.z, route);
        if (fight.kind == Boss::VoidReaver && !bot->movespline->Finalized())
        {
            auto const state = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state")->Get();
            if (state.urgentMove && VoidReaverPathExposure(bot, fight, route) >= VoidReaverCurrentExposure(bot, fight))
            {
                reason = "orb_dodge_continue";
                route.clear();
                return false;
            }
        }
        return true;
    }
    float tolerance = 3.0f;
    if (!RoleSpot(ai, fight, spot, tolerance)) return false;
    reason = "role_spot";
    if (fight.kind == Boss::Alar)
        reason = fight.alarPhase == AP::Phase::One ? "platform_spot" : fight.alarPhase == AP::Phase::Rebirth ? "rebirth_ring" :
            fight.alarPhase == AP::Phase::Quills ? "quills_refuge" : "phase2_spot";
    else if (fight.kind == Boss::VoidReaver)
        reason = IsGroupTank(fight, bot) ? "tank_centre" : "orb_spread";
    else if (fight.kind == Boss::Solarian)
        // Before (2026-11-27): reason = fight.solPhase == SP::Phase::Split ? "split_spot" : "wrath_spread";
        reason = SP::AgentStack(fight.solPhase, unsigned(fight.agents.size())) ? "agent_stack" :
            fight.solPhase == SP::Phase::Split ? "split_spot" : "wrath_spread";
    else if (fight.kind == Boss::Kaelthas)
        reason = KP::KaelFight(fight.kaelPhase) ? (IsGroupTank(fight, bot) ? "kael_tank_spot" : "kael_arc") :
            RunToTankTarget(fight, bot) ? "run_to_tank" : (fight.thaladred && !fight.capernian) ? "thaladred_stand" : "capernian_ring";
    // 2026-11-23: phase 2 / Dive Bomb from a ledge (Knumocke on the platform 1 ledge over a corpse,
    // 07:14:36-07:15:18, every role move refused): drop straight down like the quills drop.
    bool const alarFloor = fight.kind == Boss::Alar && (fight.alarPhase == AP::Phase::Two || fight.alarPhase == AP::Phase::DiveBomb);
    if (alarFloor && bot == EmberTank(fight) && !AlarSwapDue(fight, bot) && !fight.embers.empty())
    {
        bool const intercept = std::any_of(fight.embers.begin(), fight.embers.end(), [&](Unit* ember)
        {
            return ember->GetVictim() != bot && D3(ember, spot.x, spot.y, spot.z) < 0.5f;
        });
        if (intercept) reason = "ember_pickup";
        else if (fight.alarPhase == AP::Phase::Two && D3(fight.boss, spot.x, spot.y, spot.z) <= AP::EMBER_STACK_RADIUS + 2.0f)
            reason = "ember_stack";
        else if (!AP::MayStackEmbers(LowestEmberHp(fight))) reason = "ember_withdraw";
    }
    if (alarFloor && bot->GetPositionZ() > AP::LEDGE_HEIGHT && spot.z < AP::LEDGE_HEIGHT)
    {
        reason = "phase2_ledge_drop";
        route = { G3D::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()), G3D::Vector3(spot.x, spot.y, spot.z) };
        return true;
    }
    RouteTo(bot, spot.x, spot.y, spot.z, route);
    if (fight.kind == Boss::VoidReaver && !IsGroupTank(fight, bot) && VoidReaverPathExposure(bot, fight, route).first)
    {
        reason = "orb_return_hold";
        route.clear();
        return false;
    }
    // 2026-11-22 (21:46 Biana): a phase 2 spot across the room routed through Flame Patches.
    // A role move (not an escape) that crosses a hazard is not taken; the bot stays.
    // 2026-11-23: that refused 529 phase 2 moves in the 07:06 pull (6+ patches cover the floor).
    // The route is now checked against the damaging core (clearance - 1 yd: patches 7.5 yd, still
    // 1.5 yd past their 6 yd), and a crossing route is replaced by a two-leg detour on the flat
    // floor before the move is refused.
    if (alarFloor && route.size() >= 1)
    {
        std::vector<Hazard> const hazards = Hazards(ai, fight);
        G3D::Vector3 const start(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        auto crosses = [&](std::vector<G3D::Vector3> const& path)
        {
            G3D::Vector3 prev = start;
            for (G3D::Vector3 const& next : path)
            {
                float const length = (next - prev).length();
                int const samples = std::max(1, int(length / 2.0f));
                for (int i = 1; i <= samples; ++i)
                {
                    G3D::Vector3 const p = prev + (next - prev) * (float(i) / float(samples));
                    // Before: if (InHazard(hazards, p.x, p.y, p.z, 0.5f))
                    if (InHazard(hazards, p.x, p.y, p.z, -1.0f)) return true;
                }
                prev = next;
            }
            return false;
        };
        if (!crosses(route)) return true;
        G3D::Vector3 const end(spot.x, spot.y, spot.z);
        G3D::Vector3 const mid = (start + end) * 0.5f;
        float const dx = end.x - start.x, dy = end.y - start.y, length = std::max(0.1f, std::hypot(dx, dy));
        for (float offset : { 10.0f, -10.0f, 18.0f, -18.0f, 26.0f, -26.0f })
        {
            float const wx = mid.x - dy / length * offset, wy = mid.y + dx / length * offset;
            float wz;
            if (AP::CentreDistance(wx, wy) > AP::FIGHT_RADIUS + 4.0f || !Floor(bot, wx, wy, AP::FLOOR_Z, wz, 3.0f)) continue;
            std::vector<G3D::Vector3> const detour = { start, G3D::Vector3(wx, wy, wz), end };
            if (crosses(detour)) continue;
            route = detour;
            reason = "phase2_detour";
            return true;
        }
        reason = "route_through_hazard";
        route.clear();
        return false;
    }
    return true;
}

namespace
{
    bool IsEncounterEntry(uint32 entry)
    {
        return entry == AP::NPC_ALAR || entry == AP::NPC_EMBER || entry == AP::NPC_FLAME_PATCH || entry == VP::NPC_VOID_REAVER ||
            entry == SP::NPC_SOLARIAN || entry == SP::NPC_AGENT || entry == SP::NPC_PRIEST || entry == SP::NPC_SPOTLIGHT ||
            entry == KP::NPC_KAELTHAS || KP::IsAdvisor(entry) || KP::IsWeapon(entry) || entry == KP::NPC_PHOENIX ||
            entry == KP::NPC_PHOENIX_EGG || entry == KP::NPC_FLAME_STRIKE || entry == KP::NPC_NETHER_VAPOR;
    }
}

// ---------------------------------------------------------------------------
// Al'ar pre-pull staging (2026-11-22): "positions", "pull", "positions cancel".
// Same contract as Magtheridon's (MagPreparePositions / MagRequestPull): native
// paths only, never a teleport; staging never attacks; follow cancels it.
// ---------------------------------------------------------------------------
namespace
{
    bool IsBotPlayer(Player* p) { return p && p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer(); }

    // Al'ar alive in this bot's room, or null (not Al'ar's room: not our command).
    Unit* RoomAlar(PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        if (!bot->GetGroup() || bot->GetMapId() != MAP_THE_EYE) return nullptr;
        RoomInfo const room = Room(Boss::Alar);
        if (D2(bot, room.x, room.y) > room.range) return nullptr;
        Unit* boss = nullptr;
        if (auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData()))
            boss = instance->GetSingleCreatureFromStorage(AP::NPC_ALAR, true);
        if (!boss)
        {
            std::vector<Unit*> const found = Scan(bot, { AP::NPC_ALAR }, room.range + 30.0f);
            if (!found.empty()) boss = found.front();
        }
        return boss && boss->IsInWorld() && boss->GetMap() == bot->GetMap() ? boss : nullptr;
    }

    // The fight as it will look at the pull: phase 1, he lands on point 0.
    Encounter PrepullFight(Player* bot, Unit* boss)
    {
        Encounter fight;
        fight.kind = Boss::Alar;
        fight.boss = boss;
        fight.alarPhase = AP::Phase::One;
        fight.platform = AP::PREPULL_PLATFORM;
        fight.tanks = SortedTanks(bot, Room(Boss::Alar));
        return fight;
    }

    std::vector<Player*> RoomMembers(Player* bot)
    {
        RoomInfo const room = Room(Boss::Alar);
        std::vector<Player*> members;
        for (Player* p : Members(bot)) if (D2(p, room.x, room.y) < room.range) members.push_back(p);
        return members;
    }

    AlarPrepull PlanOf(PlayerbotAI* ai) { return ai->GetAiObjectContext()->GetValue<AlarPrepull>("alar prepull")->Get(); }
    void SetPlan(PlayerbotAI* ai, AlarPrepull const& plan) { ai->GetAiObjectContext()->GetValue<AlarPrepull>("alar prepull")->Set(plan); }

    char const* RoleName(Encounter const& fight, PlayerbotAI* ai, Player* p)
    {
        int const ti = TankIndex(fight, p);
        if (ti == 0) return "tank_point0";
        if (ti == 1) return "tank_point1";
        if (ti >= 0) return p == EmberTank(fight) ? "ember_tank" : "tank_extra";
        Role const role = RoleOf(ai, fight, p);
        return role == Role::Healer ? "healer" : role == Role::Ranged ? "ranged" : "melee";
    }

    // The bot that will pull (hunter > ranged DPS > point 0 tank, AP::PickPuller), or null.
    Player* ElectPuller(PlayerbotAI* ai, Encounter const& fight, std::vector<Player*> const& members)
    {
        std::vector<AP::PullCandidate> candidates;
        for (Player* p : members)
        {
            if (!IsBotPlayer(p) || p->IsInCombat()) continue;
            AP::PullCandidate c;
            c.id = p->GetObjectGuid().GetRawValue();
            int const ti = TankIndex(fight, p);
            c.pointZeroTank = ti == 0;
            c.hunter = ti < 0 && p->getClass() == CLASS_HUNTER;
            c.rangedDps = ti < 0 && !c.hunter && RoleOf(ai, fight, p) == Role::Ranged;
            candidates.push_back(c);
        }
        std::uint64_t const id = AP::PickPuller(candidates.data(), int(candidates.size()));
        for (Player* p : members) if (id && p->GetObjectGuid().GetRawValue() == id) return p;
        return nullptr;
    }
    AP::Point PullerSpot(Encounter const& fight, Player* puller)
    {
        return TankIndex(fight, puller) == 0 ? AP::TANK_SPOTS[AP::PREPULL_PLATFORM] : AP::PullSpot();
    }

    // Druid tanks shift first so the tank order (health after flags) matches the fight.
    void PrepareBearForm(Player* p)
    {
        PlayerbotAI* pa = p->GetPlayerbotAI();
        if (!pa || p->getClass() != CLASS_DRUID || !PlayerbotAI::IsTank(p)) return;
        if (p->GetShapeshiftForm() == FORM_BEAR || p->GetShapeshiftForm() == FORM_DIREBEAR) return;
        if (!pa->CastSpell("dire bear form", p)) pa->CastSpell("bear form", p);
    }
}

void TempestKeep::AlarCancelPrepull(PlayerbotAI* ai)
{
    for (Player* p : Members(ai->GetBot()))
        if (PlayerbotAI* pa = p->GetPlayerbotAI())
        {
            AlarPrepull const plan = PlanOf(pa);
            if (plan.armed && !p->IsInCombat() && IsBotPlayer(p) && plan.hasSpot) p->StopMoving();
            pa->GetAiObjectContext()->GetValue<AlarPrepull>("alar prepull")->Reset();
            if (IsBotPlayer(p) && pa->HasStrategy("alar prepull", BotState::BOT_STATE_NON_COMBAT))
                pa->ChangeStrategy("-alar prepull", BotState::BOT_STATE_NON_COMBAT);
        }
}

bool TempestKeep::AlarPreparePositions(PlayerbotAI* ai, Player* requester, bool cancel)
{
    Player* bot = ai->GetBot();
    if (!requester || !bot->GetGroup() || requester->GetGroup() != bot->GetGroup()) return false;
    Unit* boss = RoomAlar(ai);
    if (!boss) return false;
    AlarPrepull const previous = PlanOf(ai);
    uint32 const now = WorldTimer::getMSTime();
    if (cancel)
    {
        // The first bot cancels for everyone and answers; the rest find nothing armed.
        if (!previous.armed) return true;
        AlarCancelPrepull(ai);
        GroupBotTrace::LogCcGate(ai, "alar_prepull", "result=cancel");
        ai->TellPlayerNoFacing(requester, "Al'ar positions cancelled.");
        return true;
    }
    if (previous.armed && !previous.pulled && previous.leader == bot->GetGroup()->GetLeaderGuid() &&
        WorldTimer::getMSTimeDiff(previous.issued, now) < AP::COMMAND_DEDUPE_MS) return true;
    std::vector<Player*> const members = RoomMembers(bot);
    if (!boss->IsAlive()) { ai->TellPlayerNoFacing(requester, "Al'ar is dead."); return true; }
    if (boss->IsInCombat() || std::any_of(members.begin(), members.end(), [](Player* p) { return p->IsInCombat(); }))
    {
        ai->TellPlayerNoFacing(requester, "Al'ar positions are only available before the pull.");
        return true;
    }
    for (Player* p : members) if (IsBotPlayer(p)) PrepareBearForm(p);
    Encounter const fight = PrepullFight(bot, boss);
    if (fight.tanks.empty())
    {
        ai->TellPlayerNoFacing(requester, "Al'ar positions need at least one tank in his room.");
        return true;
    }
    AlarPrepull base;
    base.armed = true;
    base.issued = now;
    base.leader = bot->GetGroup()->GetLeaderGuid();
    base.boss = boss->GetObjectGuid();
    int staged = 0;
    // 2026-11-22: the puller waits where it will pull from (the point 0 ledge), not on
    // its floor caster spot, so "pull" only has to wait for him to come round.
    Player* const puller = ElectPuller(ai, fight, members);
    base.puller = puller ? puller->GetObjectGuid() : ObjectGuid();
    for (Player* p : members)
    {
        PlayerbotAI* pa = p->GetPlayerbotAI();
        if (!pa) continue;
        AlarPrepull mine = base;
        if (IsBotPlayer(p))
        {
            Spot spot;
            float tolerance = 3.0f;
            bool const isPuller = p == puller;
            if (isPuller)
            {
                AP::Point const pull = PullerSpot(fight, p);
                spot = { pull.x, pull.y, pull.z };
            }
            if (isPuller || AlarSpot(pa, fight, spot, tolerance))
            {
                mine.hasSpot = true;
                mine.x = spot.x; mine.y = spot.y; mine.z = spot.z;
                ++staged;
                // Follow is the base movement generator; clear it so it cannot replace our path.
                p->GetMotionMaster()->Clear(false, true);
                p->GetMotionMaster()->MoveIdle();
                p->StopMoving();
                if (!pa->HasStrategy("alar prepull", BotState::BOT_STATE_NON_COMBAT))
                    pa->ChangeStrategy("+alar prepull", BotState::BOT_STATE_NON_COMBAT);
                // cc_gate: reason records are only written once the group has fought in the instance.
                GroupBotTrace::LogCcGate(pa, "alar_prepull", std::string("result=assigned;role=") + (isPuller ? "puller" : RoleName(fight, ai, p)) +
                    ";x=" + std::to_string(spot.x) + ";y=" + std::to_string(spot.y) + ";z=" + std::to_string(spot.z));
            }
        }
        SetPlan(pa, mine);
    }
    std::ostringstream reply;
    reply << "Al'ar positions: " << staged << " bots to his first landing point (north ledge). " << fight.tanks[0]->GetName() << " tanks point 0";
    if (fight.tanks.size() >= 2) reply << ", " << fight.tanks[1]->GetName() << " waits at point 1 (his next landing)";
    if (Player* ember = EmberTank(fight)) reply << ", " << ember->GetName() << " is the Ember tank on the floor";
    reply << ". Melee and half the healers on the ledge, ranged and the other healers on the floor below.";
    if (puller) reply << " " << puller->GetName() << " waits on the north ledge to pull him.";
    reply << " They hold until combat; pull starts it, positions cancel or follow cancels.";
    ai->TellPlayerNoFacing(requester, reply.str());
    return true;
}

bool TempestKeep::AlarRequestPull(PlayerbotAI* ai, Player* requester)
{
    Player* bot = ai->GetBot();
    if (!requester || !bot->GetGroup() || requester->GetGroup() != bot->GetGroup() || !bot->IsAlive()) return false;
    Unit* boss = RoomAlar(ai);
    if (!boss || !boss->IsAlive() || boss->IsInCombat()) return false;
    uint32 const now = WorldTimer::getMSTime();
    AlarPrepull const own = PlanOf(ai);
    if (own.pulled && WorldTimer::getMSTimeDiff(own.pulled, now) < AP::COMMAND_DEDUPE_MS) return true;
    std::vector<Player*> const members = RoomMembers(bot);
    Encounter const fight = PrepullFight(bot, boss);
    Player* const elected = ElectPuller(ai, fight, members);
    if (!elected)
    {
        GroupBotTrace::LogCcGate(ai, "alar_prepull", "result=pull_fallback;reason=no_candidate");
        return false;
    }
    ObjectGuid const pullerGuid = elected->GetObjectGuid();
    Player* puller = nullptr;
    for (Player* p : members)
    {
        PlayerbotAI* pa = p->GetPlayerbotAI();
        if (!pa) continue;
        AlarPrepull plan = PlanOf(pa);
        if (!plan.armed || plan.boss != boss->GetObjectGuid())
        {
            plan = AlarPrepull();
            plan.armed = true;
            plan.issued = now;
            plan.leader = bot->GetGroup()->GetLeaderGuid();
            plan.boss = boss->GetObjectGuid();
        }
        plan.pulled = now;
        plan.puller = pullerGuid;
        if (p->GetObjectGuid() == pullerGuid)
        {
            puller = p;
            plan.issued = now;
            // He is out of reach from the floor: a ranged puller waits on the point 0
            // ledge (AP::PullSpot), the point 0 tank on its own spot.
            AP::Point const spot = PullerSpot(fight, p);
            plan.hasSpot = true;
            plan.x = spot.x; plan.y = spot.y; plan.z = spot.z;
            plan.attempted = 0;
        }
        SetPlan(pa, plan);
    }
    if (!puller) return false;
    PlayerbotAI* pullerAi = puller->GetPlayerbotAI();
    if (!pullerAi->HasStrategy("alar prepull", BotState::BOT_STATE_NON_COMBAT))
        pullerAi->ChangeStrategy("+alar prepull", BotState::BOT_STATE_NON_COMBAT);
    puller->StopMoving();
    pullerAi->InterruptRest();
    pullerAi->ForceImmediateInternalUpdate();
    GroupBotTrace::LogCcGate(pullerAi, "alar_prepull", std::string("result=puller;class=") + std::to_string(puller->getClass()) +
        ";tank0=" + (fight.tanks.empty() ? std::string("none") : std::string(fight.tanks[0]->GetName())));
    bool const hunter = puller->getClass() == CLASS_HUNTER;
    ai->TellPlayerNoFacing(requester, std::string(puller->GetName()) + " is pulling Al'ar from the north ledge" +
        (hunter && !fight.tanks.empty() ? std::string(" with Misdirection on ") + fight.tanks[0]->GetName() : std::string("")) +
        " as soon as he flies into range (up to 90 s). He then lands on his first landing point" +
        (fight.tanks.empty() ? std::string(".") : std::string(" for ") + fight.tanks[0]->GetName() + "."));
    return true;
}

bool TempestKeep::AlarPrepullHolding(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->GetMapId() != MAP_THE_EYE || !bot->GetGroup()) return false;
    AlarPrepull const plan = PlanOf(ai);
    if (!plan.armed || plan.leader != bot->GetGroup()->GetLeaderGuid()) return false;
    Unit* boss = ai->GetUnit(plan.boss);
    if (!boss || !boss->IsAlive()) return false;
    uint32 const now = WorldTimer::getMSTime();
    return AP::PrepullHolds(plan.armed, plan.hasSpot, WorldTimer::getMSTimeDiff(plan.issued, now), bot->IsInCombat(),
        plan.pulled != 0, plan.pulled ? WorldTimer::getMSTimeDiff(plan.pulled, now) : 0u);
}

bool TempestKeep::AlarNeedsPrepullPosition(PlayerbotAI* ai)
{
    if (!AlarPrepullHolding(ai)) return false;
    Player* bot = ai->GetBot();
    AlarPrepull const plan = PlanOf(ai);
    if (D3(bot, plan.x, plan.y, plan.z) <= AP::PREPULL_ARRIVED) return false;
    if (sServerFacade.isMoving(bot) && !plan.attempted) return true; // still on its old follow path
    if (sServerFacade.isMoving(bot)) return false;
    return !plan.attempted || WorldTimer::getMSTimeDiff(plan.attempted, WorldTimer::getMSTime()) >= AP::PREPULL_RETRY_MS;
}

bool TempestKeep::AlarPrepullPosition(PlayerbotAI* ai)
{
    if (!AlarNeedsPrepullPosition(ai)) return false;
    Player* bot = ai->GetBot();
    AlarPrepull plan = PlanOf(ai);
    plan.attempted = WorldTimer::getMSTime();
    SetPlan(ai, plan);
    std::vector<G3D::Vector3> route;
    RouteTo(bot, plan.x, plan.y, plan.z, route);
    bot->GetMotionMaster()->Clear(false, true);
    bot->GetMotionMaster()->MoveIdle();
    bot->StopMoving();
    bool const native = route.size() < 2;
    if (native)
        bot->GetMotionMaster()->MovePoint(0, plan.x, plan.y, plan.z, FORCED_MOVEMENT_RUN, true);
    else
        bot->GetMotionMaster()->MovePath(route, FORCED_MOVEMENT_RUN, false, false);
    bool const moved = sServerFacade.isMoving(bot);
    GroupBotTrace::LogCcGate(ai, "alar_prepull", std::string(moved ? "result=moving" : "result=move_failed") +
        ";x=" + std::to_string(plan.x) + ";y=" + std::to_string(plan.y) + ";z=" + std::to_string(plan.z) + (native ? ";native=1" : ""));
    return moved;
}

Unit* TempestKeep::AlarPrepullAttackTarget(PlayerbotAI* ai, Player** tank0)
{
    Player* bot = ai->GetBot();
    if (tank0) *tank0 = nullptr;
    if (!bot->IsAlive() || bot->GetMapId() != MAP_THE_EYE || !bot->GetGroup()) return nullptr;
    AlarPrepull const plan = PlanOf(ai);
    if (!plan.pulled || plan.puller != bot->GetObjectGuid() ||
        WorldTimer::getMSTimeDiff(plan.pulled, WorldTimer::getMSTime()) >= AP::PULL_WINDOW_MS) return nullptr;
    Unit* boss = ai->GetUnit(plan.boss);
    if (!boss || !boss->IsAlive()) return nullptr;
    if (tank0)
    {
        Encounter const fight = PrepullFight(bot, boss);
        if (!fight.tanks.empty() && fight.tanks[0] != bot) *tank0 = fight.tanks[0];
    }
    return boss;
}

bool TempestKeep::AllowsAttack(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_THE_EYE || !target) return true;
    // Kael's Mind Control: a charmed group member is never a target.
    if (target->IsPlayer() && bot->GetGroup() && bot->GetGroup()->IsMember(target->GetObjectGuid())) return false;
    if (!IsEncounterEntry(target->GetEntry())) return true;
    Encounter const fight = GetActiveEncounter(ai);
    return !fight.active || AttackAllowed(ai, fight, target);
}

bool TempestKeep::AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    // 2026-12-01: Fear Ward is saved for Sanguinar's tank (checked before the target test:
    // the self-buff has no target).
    if (KaelFearWardReserved(ai, spell, target)) return false;
    // 2026-12-01 (21:37 pull): keep non-Tremor Earth totems off while Sanguinar's pre-emptive
    // Tremor window is active (self-cast totems pass target == nullptr).
    if (bot && spell && bot->getClass() == CLASS_SHAMAN && bot->GetMapId() == MAP_THE_EYE && IsNonTremorEarthTotem(spell))
    {
        Encounter const fight = GetActiveEncounter(ai);
        if (fight.active && fight.kind == Boss::Kaelthas && fight.tremorWindow) return false;
    }
    // 2026-12-01 (16:16 pull): Thaladred's fixate target casts instants only while it runs.
    if (bot && spell && KaelKiter(bot) && !KP::KiteSpellAllowed(int(GetSpellCastTime(spell, bot)),
        IsChanneledSpell(spell), IsAutoRepeatRangedSpell(spell))) return false;
    if (!bot || bot->GetMapId() != MAP_THE_EYE || !spell || !target) return true;
    if (target->IsPlayer() && target != bot && bot->GetGroup() && bot->GetGroup()->IsMember(target->GetObjectGuid()) &&
        target->HasCharmer() && !IsPositiveSpell(spell, bot, target)) return false;
    bool const area = ai->HasStrategy("alar", BotState::BOT_STATE_COMBAT) &&
        RaidTrashCc::IsCcBreakingAoeSpell(bot, spell, target);
    if (!area && !IsEncounterEntry(target->GetEntry())) return true;
    Encounter const fight = GetActiveEncounter(ai);
    if (!fight.active) return true;
    if (AP::BlocksCasterFire(target->GetEntry(), fight.kind == Boss::Alar && target == fight.boss,
        bot->getClass() == CLASS_MAGE || bot->getClass() == CLASS_WARLOCK,
        GetSpellSchoolMask(spell) == SPELL_SCHOOL_MASK_FIRE && !IsPositiveSpell(spell, bot, target)))
        return false;
    // Phase-two stacking is for controlled DoT damage. Tank pickup tools are
    // still available while the pack is healthy, or when loose adds need snap threat.
    if (area && AlarFloorPhase(fight) && !fight.embers.empty())
    {
        if (!IsGroupTank(fight, bot)) return false;
        for (Unit* ember : fight.embers)
            if (ember->GetVictim() == bot && !AP::MayStackEmbers(ember->GetHealthPercent()) &&
                !AlarEmberIsolated(ai, fight, ember)) return false;
    }
    if (!IsEncounterEntry(target->GetEntry())) return true;
    // Taunts are this strategy's (platform owner, Melt Armor swap, loose adds).
    if (IsTauntSpell(spell)) return TauntAllowed(ai, fight, target);
    if (IsPositiveSpell(spell, bot, target)) return true;
    return AttackAllowed(ai, fight, target);
}

bool TempestKeep::EncounterTarget(PlayerbotAI* ai, Unit*& target)
{
    target = nullptr;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_THE_EYE) return false;
    Encounter const fight = GetActiveEncounter(ai);
    if (!fight.active) return false;
    target = GetTarget(ai, fight);
    return true;
}

// ---- Kael'thas legendary weapons (2026-12-01) ----------------------------------------
// A bot loots the weapon(s) its role uses (KaelthasPolicy::WeaponKit) from the dead weapon
// creatures, records the item it replaces per slot and wears the legendary. When the
// encounter ends (kill, wipe, evade) the recorded items go back on and the temporary
// weapons (Map 550, 15 min) are destroyed. The record is keyed by bot GUID so it survives
// the strategy reset; it is in memory only (a server restart leaves the originals in bags).
namespace
{
    std::map<ObjectGuid, std::map<uint8, ObjectGuid>>& KaelWeaponStore()
    {
        static std::map<ObjectGuid, std::map<uint8, ObjectGuid>> store;
        return store;
    }

    int KaelKit(PlayerbotAI* ai, Encounter const& fight, KP::WeaponPick picks[2])
    {
        Player* bot = ai->GetBot();
        KP::Kit kit;
        if (bot->getClass() == CLASS_HUNTER) kit = KP::Kit::Hunter;
        else switch (RoleOf(ai, fight, bot))
        {
            case Role::Tank: kit = KP::Kit::Tank; break;
            case Role::Healer: kit = KP::Kit::Healer; break;
            case Role::Ranged: kit = KP::Kit::Caster; break;
            default: kit = KP::Kit::Melee; break;
        }
        Item* off = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
        bool const shield = off && off->GetProto()->InventoryType == INVTYPE_SHIELD;
        int const n = KP::WeaponKit(uint8(bot->getClass()), kit, shield, picks);
        // Only what the class can actually wield (weapon skill, level).
        int usable = 0;
        for (int i = 0; i < n; ++i)
            if (ItemPrototype const* proto = sObjectMgr.GetItemPrototype(picks[i].item))
                if (bot->CanUseItem(proto) == EQUIP_ERR_OK) picks[usable++] = picks[i];
        return usable;
    }

    bool WearsItem(Player* bot, KP::WeaponPick const& pick)
    {
        Item* worn = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, pick.slot);
        return worn && worn->GetEntry() == pick.item;
    }

    // A dead weapon whose loot still holds one of the wanted items for this bot.
    Creature* LootableWeapon(Player* bot, KP::WeaponPick const* picks, int count, LootItem** wanted)
    {
        Creature* best = nullptr;
        float bestDistance = 0.0f;
        for (uint32 entry : { KP::NPC_LONGBOW, KP::NPC_DEVASTATION, KP::NPC_COSMIC_INFUSER, KP::NPC_INFINITY_BLADES,
            KP::NPC_WARP_SLICER, KP::NPC_BULWARK, KP::NPC_STAFF })
        {
            uint32 const item = KP::WeaponItemOf(entry);
            bool needed = false;
            for (int i = 0; i < count; ++i)
                needed = needed || (picks[i].item == item && !bot->HasItemCount(item, 1));
            if (!needed) continue;
            CreatureList corpses;
            MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, KP::LOOT_SEARCH);
            MaNGOS::CreatureListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(corpses, check);
            Cell::VisitGridObjects(bot, searcher, KP::LOOT_SEARCH);
            for (Creature* corpse : corpses)
            {
                if (!corpse || corpse->IsAlive() || !corpse->m_loot || !corpse->m_loot->CanLoot(bot)) continue;
                LootItemList items;
                corpse->m_loot->GetLootItemsListFor(bot, items);
                for (LootItem* lootItem : items)
                {
                    if (lootItem->itemId != item) continue;
                    float const d = bot->GetDistance(corpse);
                    if (!best || d < bestDistance)
                    {
                        best = corpse;
                        bestDistance = d;
                        if (wanted) *wanted = lootItem;
                    }
                }
            }
        }
        return best;
    }

    // Wears one owned kit item (records what it replaces). Null: nothing to wear.
    Item* KaelWearable(Player* bot, KP::WeaponPick const* picks, int count, KP::WeaponPick& pick)
    {
        for (int i = 0; i < count; ++i)
        {
            if (WearsItem(bot, picks[i])) continue;
            Item* item = bot->GetItemByEntry(picks[i].item);
            if (!item || item->IsEquipped()) continue;
            pick = picks[i];
            return item;
        }
        return nullptr;
    }

    bool KaelEquip(PlayerbotAI* ai, Item* item, KP::WeaponPick const& pick)
    {
        Player* bot = ai->GetBot();
        auto& slots = KaelWeaponStore()[bot->GetObjectGuid()];
        // A two-hander moves the off hand to the bags: it needs a free bag slot (else the
        // core mails it) and is recorded too.
        if (KP::TwoHanded(pick.item))
            if (Item* off = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND))
            {
                ItemPosCountVec space;
                if (bot->CanStoreItem(NULL_BAG, NULL_SLOT, space, off, false) != EQUIP_ERR_OK)
                {
                    GroupBotTrace::LogReason(ai, "kaelthas", "weapon_equip_failed", nullptr,
                        "item=" + std::to_string(pick.item) + ";error=bags_full");
                    return false;
                }
                if (!slots.count(EQUIPMENT_SLOT_OFFHAND) && !KP::IsWeaponItem(off->GetEntry()))
                    slots[EQUIPMENT_SLOT_OFFHAND] = off->GetObjectGuid();
            }
        Item* worn = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, pick.slot);
        if (worn && !slots.count(pick.slot) && !KP::IsWeaponItem(worn->GetEntry()))
            slots[pick.slot] = worn->GetObjectGuid();
        uint16 dest;
        InventoryResult const result = bot->CanEquipItem(pick.slot, dest, item, true);
        if (result != EQUIP_ERR_OK)
        {
            GroupBotTrace::LogReason(ai, "kaelthas", "weapon_equip_failed", nullptr,
                "item=" + std::to_string(pick.item) + ";error=" + std::to_string(uint32(result)));
            if (slots.empty()) KaelWeaponStore().erase(bot->GetObjectGuid());
            return false;
        }
        bot->SwapItem(item->GetPos(), dest);
        bool const ok = item->IsEquipped();
        GroupBotTrace::LogReason(ai, "kaelthas", ok ? "weapon_equip" : "weapon_equip_failed", nullptr,
            "item=" + std::to_string(pick.item) + ";slot=" + std::to_string(pick.slot) +
            ";stored=" + (worn ? std::to_string(worn->GetEntry()) : std::string("0")));
        if (slots.empty()) KaelWeaponStore().erase(bot->GetObjectGuid());
        return ok;
    }

    bool KaelLootAllowed(PlayerbotAI* ai, Encounter const& fight)
    {
        Player* bot = ai->GetBot();
        if (!fight.active || fight.kind != Boss::Kaelthas || ai->IsRealPlayer() || !bot->IsAlive() ||
            bot->IsCrowdControlled() || bot->HasCharmer() || bot->IsNonMeleeSpellCasted(false, false, true) ||
            Urgent(ai, fight)) return false;
        // Weapons drop from phase 2 on; Kael's own phases still allow a late pickup (60 s corpses).
        if (fight.kaelPhase == KP::Phase::Advisors || fight.kaelPhase == KP::Phase::Transition ||
            fight.kaelPhase == KP::Phase::Gravity) return false;
        // A tank does not leave a weapon or an advisor that is hitting it.
        if (RoleOf(ai, fight, bot) == Role::Tank)
            for (Unit* attacker : bot->getAttackers())
                if (attacker->IsAlive() && attacker->GetVictim() == bot) return false;
        return true;
    }

    // ---- On-use effects of the worn legendaries (2026-12-01) ----
    // Staff of Disintegration: Mental Protection Field (no cooldown) kept up in Kael's own
    // phases against Arcane Disruption. Phaseshift Bulwark: Arcane Barrier on a Pyroblast at
    // the holder, Bellowing Roar while it tanks Sanguinar, or a tank under 40% health.
    bool CastingAt(Unit* caster, uint32 spellId, Player* target)
    {
        if (!caster || !caster->IsAlive()) return false;
        Spell* spell = caster->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (!spell || spell->m_spellInfo->Id != spellId || spell->getState() > SPELL_STATE_DELAYED) return false;
        Unit* aimed = spell->m_targets.getUnitTarget();
        return aimed ? aimed == target : caster->GetVictim() == target;
    }

    KP::WeaponUse KaelWeaponUse(PlayerbotAI* ai, Encounter const& fight, Item*& item)
    {
        item = nullptr;
        Player* bot = ai->GetBot();
        if (!fight.active || fight.kind != Boss::Kaelthas || ai->IsRealPlayer() || !bot->IsAlive() ||
            bot->HasCharmer() || bot->IsStunned()) return KP::WeaponUse::None;
        auto ready = [&](Item* worn, uint32 itemId, uint32 spellId) -> bool
        {
            if (!worn || worn->GetEntry() != itemId || bot->CanUseItem(worn) != EQUIP_ERR_OK) return false;
            SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(spellId);
            return spell && bot->IsSpellReady(*spell, worn->GetProto());
        };
        Item* off = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
        if (ready(off, KP::ITEM_BULWARK, KP::SPELL_ARCANE_BARRIER))
        {
            Unit* kael = fight.boss && fight.boss->GetEntry() == KP::NPC_KAELTHAS ? fight.boss : nullptr;
            bool const pyro = CastingAt(kael, KP::SPELL_PYROBLAST, bot);
            bool const roar = fight.sanguinar && fight.sanguinar->GetVictim() == bot &&
                CastingAt(fight.sanguinar, KP::SPELL_BELLOWING_ROAR, bot);
            bool tanking = false;
            for (Unit* attacker : bot->getAttackers())
                tanking = tanking || (attacker->IsAlive() && attacker->GetVictim() == bot);
            if (KP::UseBarrier(bot->HasAura(KP::SPELL_ARCANE_BARRIER), pyro, roar, tanking, bot->GetHealthPercent()))
            {
                item = off;
                return KP::WeaponUse::Barrier;
            }
        }
        Item* main = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
        if (ready(main, KP::ITEM_STAFF, KP::SPELL_MENTAL_PROTECTION_FIELD) && !bot->IsNonMeleeSpellCasted(false, false, true) &&
            KP::UseField(fight.kaelPhase, fight.boss && fight.boss->IsAlive(), bot->HasAura(KP::SPELL_MENTAL_PROTECTION_FIELD)))
        {
            item = main;
            return KP::WeaponUse::Field;
        }
        return KP::WeaponUse::None;
    }

    bool KaelUseWeapon(PlayerbotAI* ai, Encounter const& fight)
    {
        Item* item = nullptr;
        KP::WeaponUse const use = KaelWeaponUse(ai, fight, item);
        if (use == KP::WeaponUse::None || !item) return false;
        Player* bot = ai->GetBot();
        bool const barrier = use == KP::WeaponUse::Barrier;
        uint32 const spellId = barrier ? KP::SPELL_ARCANE_BARRIER : KP::SPELL_MENTAL_PROTECTION_FIELD;
        SpellCastTargets targets;
        targets.setUnitTarget(bot);
        bot->CastItemUseSpell(item, targets, 1, barrier ? KP::BULWARK_BARRIER_INDEX : KP::STAFF_FIELD_INDEX);
        bool const ok = bot->HasAura(spellId);
        GroupBotTrace::LogReason(ai, "kaelthas", ok ? (barrier ? "arcane_barrier" : "mental_protection_field") : "weapon_use_failed",
            fight.boss, "item=" + std::to_string(item->GetEntry()) + ";hp=" + std::to_string(int(bot->GetHealthPercent())));
        return ok;
    }
}

bool TempestKeep::KaelWeaponUseWork(PlayerbotAI* ai, Encounter const& fight)
{
    Item* item = nullptr;
    return KaelWeaponUse(ai, fight, item) != KP::WeaponUse::None;
}

bool TempestKeep::KaelWeaponUseAct(PlayerbotAI* ai, Encounter const& fight)
{
    return KaelUseWeapon(ai, fight);
}

bool TempestKeep::KaelWeaponsStored(Player* bot)
{
    if (!bot) return false;
    auto const it = KaelWeaponStore().find(bot->GetObjectGuid());
    return it != KaelWeaponStore().end() && !it->second.empty();
}

bool TempestKeep::KaelWeaponWork(PlayerbotAI* ai, Encounter const& fight)
{
    if (!KaelLootAllowed(ai, fight)) return false;
    Player* bot = ai->GetBot();
    KP::WeaponPick picks[2];
    int const count = KaelKit(ai, fight, picks);
    if (!count) return false;
    KP::WeaponPick pick{};
    if (KaelWearable(bot, picks, count, pick)) return true;
    return LootableWeapon(bot, picks, count, nullptr) != nullptr;
}

bool TempestKeep::KaelWeaponAct(PlayerbotAI* ai, Encounter const& fight)
{
    if (!KaelLootAllowed(ai, fight)) return false;
    Player* bot = ai->GetBot();
    KP::WeaponPick picks[2];
    int const count = KaelKit(ai, fight, picks);
    if (!count) return false;
    KP::WeaponPick pick{};
    if (Item* item = KaelWearable(bot, picks, count, pick)) return KaelEquip(ai, item, pick);
    LootItem* lootItem = nullptr;
    Creature* corpse = LootableWeapon(bot, picks, count, &lootItem);
    if (!corpse || !lootItem) return false;
    if (bot->GetDistance(corpse) > KP::LOOT_REACH)
    {
        if (!sServerFacade.isMoving(bot))
        {
            bot->GetMotionMaster()->Clear();
            bot->GetMotionMaster()->MovePoint(0, corpse->GetPositionX(), corpse->GetPositionY(), corpse->GetPositionZ(),
                FORCED_MOVEMENT_RUN, true);
            GroupBotTrace::LogReason(ai, "kaelthas", "weapon_loot_move", corpse,
                "item=" + std::to_string(lootItem->itemId) + ";distance=" + std::to_string(bot->GetDistance(corpse)));
        }
        return true;
    }
    uint32 const itemId = lootItem->itemId;
    InventoryResult const result = corpse->m_loot->SendItem(bot, lootItem, false);
    GroupBotTrace::LogReason(ai, "kaelthas", result == EQUIP_ERR_OK ? "weapon_loot" : "weapon_loot_failed", corpse,
        "item=" + std::to_string(itemId) + ";result=" + std::to_string(uint32(result)));
    return result == EQUIP_ERR_OK;
}

bool TempestKeep::KaelRestoreWeapons(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    auto& store = KaelWeaponStore();
    auto it = store.find(bot->GetObjectGuid());
    if (it == store.end()) return false;
    if (!bot->IsAlive() || !bot->IsInWorld() || bot->IsBeingTeleported() || bot->IsNonMeleeSpellCasted(false, false, true) ||
        bot->IsStunned()) return true;
    auto& slots = it->second;
    for (uint8 slot : { uint8(EQUIPMENT_SLOT_MAINHAND), uint8(EQUIPMENT_SLOT_OFFHAND), uint8(EQUIPMENT_SLOT_RANGED) })
    {
        auto entry = slots.find(slot);
        if (entry == slots.end()) continue;
        Item* original = bot->GetItemByGuid(entry->second);
        if (!original || original->IsEquipped())
        {
            GroupBotTrace::LogReason(ai, "kaelthas", "weapon_restore", nullptr, "slot=" + std::to_string(slot) +
                (original ? ";result=already_equipped" : ";result=item_missing"));
            slots.erase(entry);
            continue;
        }
        uint16 dest;
        InventoryResult const result = bot->CanEquipItem(slot, dest, original, true);
        if (result == EQUIP_ERR_OK) bot->SwapItem(original->GetPos(), dest);
        bool const ok = original->IsEquipped();
        GroupBotTrace::LogReason(ai, "kaelthas", ok ? "weapon_restore" : "weapon_restore_retry", nullptr,
            "slot=" + std::to_string(slot) + ";item=" + std::to_string(original->GetEntry()) + ";error=" + std::to_string(uint32(result)));
        if (ok) slots.erase(slot);
    }
    if (!slots.empty()) return true;
    store.erase(it);
    // The legendaries are useless outside The Eye (Map 550, 15 min): free the bags.
    for (uint32 item : { KP::ITEM_WARP_SLICER, KP::ITEM_INFINITY_BLADE, KP::ITEM_STAFF, KP::ITEM_BULWARK, KP::ITEM_DEVASTATION,
        KP::ITEM_COSMIC_INFUSER, KP::ITEM_LONGBOW })
        if (uint32 const n = bot->GetItemCount(item)) bot->DestroyItemCount(item, n, true);
    return false;
}

namespace
{
    struct WeaponCombatChoice
    {
        enum class Kind { None, PetPeel, DistractingShot, Consecration, PackAoe };
        Kind kind = Kind::None;
        Unit* target = nullptr;
        char const* spell = nullptr;
        int stacked = 0;
    };

    bool SpellReadyFor(PlayerbotAI* ai, Player* bot, char const* spellName, Unit* target, float range, bool requireStill = false)
    {
        if (!ai || !bot || !target || !spellName) return false;
        if (requireStill && sServerFacade.isMoving(bot)) return false;
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get();
        SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
        if (!spell || !bot->HasSpell(id) || !bot->IsSpellReady(id) || bot->HasGCD(spell)) return false;
        if (target != bot && (!bot->IsWithinDistInMap(target, range) || !bot->IsWithinLOSInMap(target))) return false;
        return ai->CanCastSpell(spellName, target, 0);
    }

    WeaponCombatChoice SelectWeaponCombat(PlayerbotAI* ai, TempestKeep::Encounter const& fight)
    {
        WeaponCombatChoice out;
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!fight.active || fight.kind != TempestKeep::Boss::Kaelthas || fight.kaelPhase != KP::Phase::Weapons ||
            !bot || ai->IsRealPlayer() || bot->IsCrowdControlled() || bot->IsNonMeleeSpellCasted(false, false, true))
            return out;

        if (fight.longbow)
        {
            if (Pet* pet = bot->GetPet())
                if (pet->IsAlive() && pet->GetVictim() == fight.longbow)
                {
                    out.kind = WeaponCombatChoice::Kind::PetPeel;
                    out.target = fight.cosmicInfuser;
                    if (!out.target)
                        for (Unit* w : fight.weapons)
                            if (KP::IsPackWeapon(w->GetEntry())) { out.target = w; break; }
                    return out;
                }
        }

        if (bot == fight.longbowHunter && fight.longbow)
        {
            if ((!fight.longbowSettled || fight.longbow->GetVictim() != bot) &&
                SpellReadyFor(ai, bot, "distracting shot", fight.longbow, SpellRangeOf(ai, "distracting shot", 35.0f)))
            {
                out.kind = WeaponCombatChoice::Kind::DistractingShot;
                out.target = fight.longbow;
                out.spell = "distracting shot";
                return out;
            }
            return out;
        }

        if (bot == fight.weaponAoeTank)
        {
            int nearPack = 0;
            for (Unit* w : fight.weapons)
                if (KP::IsPackWeapon(w->GetEntry()) && D2(bot, w->GetPositionX(), w->GetPositionY()) <= 8.5f)
                    ++nearPack;
            if (nearPack >= 2 && SpellReadyFor(ai, bot, "consecration", bot, 0.0f))
            {
                out.kind = WeaponCombatChoice::Kind::Consecration;
                out.target = bot;
                out.spell = "consecration";
                out.stacked = nearPack;
            }
            return out;
        }

        Role const role = RoleOf(ai, fight, bot);
        if (role == Role::Healer || role == Role::Tank || bot == fight.devastationTank || IsGroupTank(fight, bot))
            return out;
        Player* aoeTank = fight.weaponAoeTank;
        if (!aoeTank || !aoeTank->IsAlive()) return out;

        Unit* anchor = fight.cosmicInfuser;
        if (!anchor)
            for (Unit* w : fight.weapons)
                if (KP::IsPackWeapon(w->GetEntry())) { anchor = w; break; }
        if (!anchor) return out;

        int stacked = 0;
        for (Unit* w : fight.weapons)
        {
            if (!KP::IsPackWeapon(w->GetEntry())) continue;
            if (D2(w, anchor->GetPositionX(), anchor->GetPositionY()) > KP::WEAPON_AOE_RADIUS) continue;
            auto& table = w->getThreatManager();
            float const tankThreat = table.getThreat(aoeTank);
            if (w->GetVictim() != aoeTank && tankThreat < KP::WEAPON_TANK_THREAT) return out;
            float own = table.getThreat(bot);
            if (Pet* pet = bot->GetPet()) own = std::max(own, table.getThreat(pet));
            if (tankThreat <= 0.0f || own >= tankThreat * 0.8f) return out;
            ++stacked;
        }
        if (stacked < 3) return out;

        out.stacked = stacked;
        uint8 const cls = bot->getClass();
        if (cls == CLASS_WARLOCK && !ai->HasAura(27243, anchor, true) &&
            SpellReadyFor(ai, bot, "seed of corruption", anchor, SpellRangeOf(ai, "seed of corruption", 30.0f), true))
        {
            out.kind = WeaponCombatChoice::Kind::PackAoe;
            out.target = anchor;
            out.spell = "seed of corruption";
            return out;
        }
        if (cls == CLASS_MAGE)
        {
            for (char const* sp : { "blizzard", "flamestrike" })
                if (SpellReadyFor(ai, bot, sp, anchor, SpellRangeOf(ai, sp, 30.0f), true))
                {
                    out.kind = WeaponCombatChoice::Kind::PackAoe;
                    out.target = anchor;
                    out.spell = sp;
                    return out;
                }
        }
        if (cls == CLASS_SHAMAN)
        {
            if (role == Role::Ranged && SpellReadyFor(ai, bot, "chain lightning", anchor, SpellRangeOf(ai, "chain lightning", 30.0f), true))
            {
                out.kind = WeaponCombatChoice::Kind::PackAoe;
                out.target = anchor;
                out.spell = "chain lightning";
                return out;
            }
            if (role == Role::Melee && D2(bot, anchor->GetPositionX(), anchor->GetPositionY()) <= 8.0f &&
                SpellReadyFor(ai, bot, "fire nova totem", bot, 0.0f))
            {
                out.kind = WeaponCombatChoice::Kind::PackAoe;
                out.target = bot;
                out.spell = "fire nova totem";
                return out;
            }
        }
        if (cls == CLASS_HUNTER && SpellReadyFor(ai, bot, "multi-shot", anchor, SpellRangeOf(ai, "multi-shot", 35.0f), true))
        {
            out.kind = WeaponCombatChoice::Kind::PackAoe;
            out.target = anchor;
            out.spell = "multi-shot";
            return out;
        }
        if (role == Role::Melee && D2(bot, anchor->GetPositionX(), anchor->GetPositionY()) <= 7.0f)
        {
            struct MeleeAoe { uint8 cls; char const* spell; bool selfTarget; };
            static MeleeAoe const kMelee[] = {
                { CLASS_WARRIOR, "whirlwind", true },
                { CLASS_WARRIOR, "cleave", false },
                { CLASS_ROGUE, "blade flurry", true },
                { CLASS_PALADIN, "consecration", true },
                { CLASS_DRUID, "swipe", false },
            };
            for (auto const& m : kMelee)
                if (m.cls == cls && SpellReadyFor(ai, bot, m.spell, m.selfTarget ? bot : anchor, m.selfTarget ? 0.0f : 6.0f))
                {
                    out.kind = WeaponCombatChoice::Kind::PackAoe;
                    out.target = m.selfTarget ? bot : anchor;
                    out.spell = m.spell;
                    return out;
                }
        }
        return out;
    }
}

bool TempestKeep::KaelWeaponCombatWork(PlayerbotAI* ai, Encounter const& fight)
{
    return SelectWeaponCombat(ai, fight).kind != WeaponCombatChoice::Kind::None;
}

bool TempestKeep::KaelWeaponCombatAct(PlayerbotAI* ai, Encounter const& fight)
{
    WeaponCombatChoice const choice = SelectWeaponCombat(ai, fight);
    if (choice.kind == WeaponCombatChoice::Kind::None) return false;
    Player* bot = ai->GetBot();
    if (choice.kind == WeaponCombatChoice::Kind::PetPeel)
    {
        Pet* pet = bot->GetPet();
        if (!pet || !pet->IsAlive()) return false;
        uint32 const cmd = choice.target ? COMMAND_ATTACK : COMMAND_FOLLOW;
        WorldPacket pkt(CMSG_PET_ACTION);
        pkt << pet->GetObjectGuid() << uint32((ACT_COMMAND << 24) | cmd);
        if (choice.target) pkt << choice.target->GetObjectGuid();
        else pkt << uint64(0);
        bot->GetSession()->HandlePetAction(pkt);
        GroupBotTrace::LogReason(ai, "kaelthas", "longbow_pet_peel", choice.target ? choice.target : fight.longbow);
        return true;
    }
    bool const cast = ai->CastSpell(choice.spell, choice.target);
    char const* reason = choice.kind == WeaponCombatChoice::Kind::DistractingShot ? "longbow_distracting_shot" :
        choice.kind == WeaponCombatChoice::Kind::Consecration ? "weapon_pack_consecration" : "weapon_pack_aoe";
    GroupBotTrace::LogReason(ai, "kaelthas", reason, choice.target,
        std::string("spell=") + choice.spell + ";stacked=" + std::to_string(choice.stacked) +
        ";result=" + (cast ? "cast" : "failed"));
    return cast;
}
