#include "playerbot/playerbot.h"
#include "TempestKeepTrashStrategy.h"
#include "RaidTrashCcHelpers.h"
#include "RaidTankPoolHelpers.h"
#include "playerbot/strategy/actions/PullCcActions.h"
#include "ThreatStrategy.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "playerbot/strategy/values/TargetValue.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "MotionGenerators/PathFinder.h"
#include "Maps/GridMap.h"
#include "Spells/Spell.h"
#include "Spells/SpellMgr.h"
#include "Entities/DynamicObject.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include <set>

using namespace ai;
namespace P = ai::TempestKeepTrashPolicy;
using TempestKeepTrash::SpacingState;

namespace
{
    constexpr float SCAN_RANGE = 40.0f;

    constexpr float OOC_SCAN_RANGE = 55.0f;
    // Before 2026-11-24 (third pass): constexpr float OOC_SAFE_MARGIN = 22.0f;  (now P::OocSafeMargin)

    // Before 2026-12-01: struct TrashHazard { Unit* unit; uint32 entry; bool castingArcaneExplosion = false; };
    // spin > 0: a Whirlwind / Arcane Flurry aura of that radius (SpinHazards), not an entry radius.
    struct TrashHazard { Unit* unit; uint32 entry; bool castingArcaneExplosion = false; float spin = 0.0f; };

    bool IsInCrucible(float x, float y, float z)
    {
        return std::hypot(x - P::CRUCIBLE_CENTER_X, y - P::CRUCIBLE_CENTER_Y) <= P::CRUCIBLE_MAX_RADIUS &&
            z >= 13.0f && z <= 25.0f;
    }

    bool IsBossUnit(Unit const* unit);

    bool IsRaidTrashAttacker(Player* bot, Unit* unit)
    {
        if (!unit->IsAlive() ||
            !unit->IsInCombat() || !bot->CanAttack(unit))
            return false;
        Unit* victim = unit->GetVictim();
        Player* owner = victim ? victim->GetBeneficiaryPlayer() : nullptr;
        return owner && (owner == bot || (bot->GetGroup() && owner->GetGroup() == bot->GetGroup()));
    }

    bool IsCastingArcaneExplosion(Unit const* unit)
    {
        if (!unit) return false;
        if (Spell const* cur = unit->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            return cur->m_spellInfo && cur->m_spellInfo->Id == P::SPELL_CHARGED_ARCANE_EXPLOSION;
        return false;
    }

    // A Rain of Fire (37279) circle on the ground, cast by Novice Astromancers.
    struct GroundZone { float x, y, z, radius; };

    std::vector<GroundZone> RainOfFireZones(PlayerbotAI* ai)
    {
        std::vector<GroundZone> zones;
        Player* bot = ai->GetBot();
        if (bot->GetMapId() != P::MAP_THE_EYE) return zones;
        std::list<ObjectGuid> const objects =
            ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("nearest dynamic objects no los")->Get();
        for (ObjectGuid const& guid : objects)
        {
            DynamicObject* dyn = bot->GetMap()->GetDynamicObject(guid);
            // Before 2026-12-01 only Rain of Fire counted (Crimson Hand Battle Mage Blizzard added):
            // if (!dyn || dyn->GetSpellId() != P::SPELL_NOVICE_RAIN_OF_FIRE) continue;
            // ...
            // float const radius = std::max(dyn->GetRadius(), P::RAIN_OF_FIRE_RADIUS);
            if (!dyn || !P::IsGroundZoneSpell(dyn->GetSpellId())) continue;
            if (bot->GetDistance2d(dyn->GetPositionX(), dyn->GetPositionY()) > SCAN_RANGE) continue;
            float const radius = std::max(dyn->GetRadius(), P::GroundZoneRadius(dyn->GetSpellId()));
            zones.push_back({dyn->GetPositionX(), dyn->GetPositionY(), dyn->GetPositionZ(), radius});
        }
        return zones;
    }

    // Before 2026-11-24 (second pass) there was no hasRainCaster out-parameter:
    // std::vector<TrashHazard> Hazards(PlayerbotAI* ai, bool* hasActiveSmith = nullptr,
    //                                  bool* castingArcaneExplosion = nullptr)
    std::vector<TrashHazard> Hazards(PlayerbotAI* ai, bool* hasActiveSmith = nullptr,
                                     bool* castingArcaneExplosion = nullptr, bool* hasRainCaster = nullptr,
                                     Unit** wallTarget = nullptr, bool* actualSmith = nullptr, bool* holdRoom = nullptr)
    {
        if (wallTarget) *wallTarget = nullptr;
        if (actualSmith) *actualSmith = false;
        Unit* devastator = nullptr;
        bool bossActive = false, roomTrash = false;
        if (holdRoom) *holdRoom = false;
        if (hasActiveSmith) *hasActiveSmith = false;
        if (castingArcaneExplosion) *castingArcaneExplosion = false;
        if (hasRainCaster) *hasRainCaster = false;
        std::vector<TrashHazard> hazards;
        Player* bot = ai->GetBot();
        if (bot->GetMapId() != P::MAP_THE_EYE) return hazards;
        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, SCAN_RANGE);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, SCAN_RANGE);
        for (Unit* unit : nearby)
        {
            if (!unit || unit->GetTypeId() != TYPEID_UNIT) continue;
            uint32 const entry = unit->GetEntry();
            if ((wallTarget || holdRoom) && unit->IsAlive() && unit->IsInCombat())
            {
                if (IsBossUnit(unit)) bossActive = true;
                if ((entry == P::NPC_CRYSTALCORE_DEVASTATOR || (holdRoom && P::IsVoidReaverRoomTrash(entry))) &&
                    IsRaidTrashAttacker(bot, unit))
                {
                    if (entry == P::NPC_CRYSTALCORE_DEVASTATOR &&
                        (!devastator || bot->GetDistance(unit) < bot->GetDistance(devastator)))
                        devastator = unit;
                    if (holdRoom && P::InVoidReaverTrashRoom(unit->GetPositionX(), unit->GetPositionY(), unit->GetPositionZ()))
                        roomTrash = true;
                }
            }
            if (actualSmith && entry == P::NPC_TEMPEST_SMITH && unit->IsAlive() && unit->IsInCombat())
                *actualSmith = true;
            if (P::Radius(entry) <= 0.0f) continue;
            // Count live in-combat Smiths (even while charmed/MC'd), Devastators, and Sentinels so
            // ranged bots keep spreading and do not stack if Mind Control drops.
            if ((entry == P::NPC_TEMPEST_SMITH || entry == P::NPC_CRYSTALCORE_DEVASTATOR ||
                 entry == P::NPC_CRYSTALCORE_SENTINEL) &&
                unit->IsAlive() && unit->IsInCombat() && hasActiveSmith)
                *hasActiveSmith = true;
            // Any live fighting Novice Astromancer can drop Rain of Fire on a random bot.
            if (entry == P::NPC_NOVICE_ASTROMANCER && unit->IsAlive() && unit->IsInCombat() && hasRainCaster)
                *hasRainCaster = true;
            if (!bot->CanAttack(unit)) continue;
            if ((entry == P::NPC_CRYSTALCORE_SENTINEL || entry == P::NPC_CRYSTALCORE_DEVASTATOR) &&
                unit->IsAlive() && unit->IsInCombat() && IsCastingArcaneExplosion(unit))
            {
                if (castingArcaneExplosion)
                    *castingArcaneExplosion = true;
                hazards.push_back({unit, entry, true});
                continue;
            }
            bool const controlled = PossibleAttackTargetsValue::HasBreakableCC(unit, bot) ||
                PossibleAttackTargetsValue::HasUnBreakableCC(unit, bot);
            if (P::Counts(entry, unit->IsAlive(), unit->IsInCombat(), unit->GetVictim() == bot, controlled))
                hazards.push_back({unit, entry, false});
        }
        if (wallTarget && P::DevastatorWallPack(devastator != nullptr, bossActive)) *wallTarget = devastator;
        if (holdRoom)
            *holdRoom = P::HoldVoidReaverRoomSpacing(
                P::InVoidReaverTrashRoom(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()), roomTrash, bossActive);
        return hazards;
    }

    void FilterWallHazards(std::vector<TrashHazard>& hazards, bool wallPack, bool holdRoom = false)
    {
        hazards.erase(std::remove_if(hazards.begin(), hazards.end(), [wallPack, holdRoom](TrashHazard const& h)
        {
            if (holdRoom && P::IsVoidReaverRoomTrash(h.entry) && !h.castingArcaneExplosion && h.spin <= 0.0f)
                return true;
            return P::IgnoreForDevastatorWall(wallPack, h.entry, h.castingArcaneExplosion, h.spin > 0.0f);
        }), hazards.end());
    }

    // 2026-12-01: Bloodwarder Marshal / Legionnaire Whirlwind and Crimson Hand Centurion Arcane
    // Flurry. Counted per bot by P::SpinCounts (tanks only leave a channelled Flurry, a
    // whirlwinder's own victim holds). nearSpin: close enough that movement must wait.
    std::vector<TrashHazard> SpinHazards(PlayerbotAI* ai, bool tank, bool* nearSpin)
    {
        if (nearSpin) *nearSpin = false;
        std::vector<TrashHazard> spins;
        Player* bot = ai->GetBot();
        if (bot->GetMapId() != P::MAP_THE_EYE) return spins;
        constexpr float SPIN_SCAN_RANGE = 25.0f;
        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, SPIN_SCAN_RANGE);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, SPIN_SCAN_RANGE);
        for (Unit* unit : nearby)
        {
            if (!unit || unit->GetTypeId() != TYPEID_UNIT || !unit->IsAlive() || !unit->IsInCombat() ||
                !bot->CanAttack(unit))
                continue;
            float radius = 0.0f;
            bool channelled = false;
            for (uint32 aura : { P::SPELL_CENTURION_ARCANE_FLURRY, P::SPELL_MARSHAL_WHIRLWIND, P::SPELL_LEGIONNAIRE_WHIRLWIND })
                if (unit->HasAura(aura))
                {
                    radius = P::SpinRadius(aura);
                    channelled = aura == P::SPELL_CENTURION_ARCANE_FLURRY;
                    break;
                }
            if (radius <= 0.0f)
                if (Spell const* ch = unit->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
                    if (ch->m_spellInfo && ch->m_spellInfo->Id == P::SPELL_CENTURION_ARCANE_FLURRY)
                    {
                        radius = P::SpinRadius(P::SPELL_CENTURION_ARCANE_FLURRY);
                        channelled = true;
                    }
            if (radius <= 0.0f || !P::SpinCounts(channelled, tank, unit->GetVictim() == bot))
                continue;
            TrashHazard h{unit, unit->GetEntry(), false};
            h.spin = radius;
            spins.push_back(h);
            float const dx = unit->GetPositionX() - bot->GetPositionX(), dy = unit->GetPositionY() - bot->GetPositionY(),
                dz = unit->GetPositionZ() - bot->GetPositionZ();
            if (nearSpin && P::SpinHoldsMovement(std::sqrt(dx * dx + dy * dy + dz * dz), radius))
                *nearSpin = true;
        }
        return spins;
    }

    std::vector<TrashHazard> ExplosionHazards(std::vector<TrashHazard> const& hazards)
    {
        std::vector<TrashHazard> exp;
        for (TrashHazard const& h : hazards)
            if (h.castingArcaneExplosion)
                exp.push_back(h);
        return exp;
    }

    std::vector<Unit*> CollectOocHostiles(Player* bot)
    {
        std::vector<Unit*> ooc;
        if (!bot || bot->GetMapId() != P::MAP_THE_EYE) return ooc;
        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, OOC_SCAN_RANGE);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, OOC_SCAN_RANGE);
        for (Unit* u : nearby)
        {
            if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature())
                continue;
            Creature const* c = static_cast<Creature const*>(u);
            if (c->IsTotem() || (c->GetCreatureInfo() && c->IsCivilian()))
                continue;
            if (u->GetMap() != bot->GetMap() || u->IsInCombat() || u->HasCharmer() || u->IsControlledByPlayer())
                continue;
            if (u->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE | UNIT_FLAG_IMMUNE_TO_PLAYER))
                continue;
            if (!bot->CanAttack(u))
                continue;
            ooc.push_back(u);
        }
        return ooc;
    }

    bool HasIdleRoomPack(std::vector<Unit*> const& idle)
    {
        return std::any_of(idle.begin(), idle.end(), [](Unit const* u)
        {
            return P::IsVoidReaverRoomTrash(u->GetEntry());
        });
    }

    bool TooCloseToOocHostile(Player* bot, std::vector<Unit*> const& ooc, float px, float py, float pz)
    {
        for (Unit* u : ooc)
        {
            float const curD = bot->GetDistance(u);
            float const candD = u->GetDistance(px, py, pz);
            // Before 2026-11-24 (third pass): one 22 yd margin for every idle hostile.
            // float const safeFloor = std::min(OOC_SAFE_MARGIN, curD + 0.5f);
            Creature const* c = static_cast<Creature const*>(u);   // CollectOocHostiles keeps creatures only
            CreatureInfo const* info = c->GetCreatureInfo();
            bool const boss = c->IsWorldBoss() || (info && info->Rank == CREATURE_ELITE_WORLDBOSS);
            float const safeFloor = std::min(P::OocSafeMargin(boss), curD + 0.5f);
            if (candD < safeFloor)
                return true;
        }
        return false;
    }

    std::vector<Player*> AllyHazards(PlayerbotAI* ai, bool triggerOnly)
    {
        std::vector<Player*> allies;
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        if (!group) return allies;
        uint64 const selfGuid = bot->GetObjectGuid().GetRawValue();
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !member->IsAlive() || !member->IsInWorld() ||
                member->GetMap() != bot->GetMap() || bot->GetDistance(member) > SCAN_RANGE)
                continue;
            if (triggerOnly)
            {
                PlayerbotAI* mai = member->GetPlayerbotAI();
                bool const otherIsMover = !member->isRealPlayer() && mai &&
                    P::Mover(PlayerbotAI::IsTank(member), mai->IsRanged(member));
                if (!P::AllyCountsForTrigger(otherIsMover, selfGuid, member->GetObjectGuid().GetRawValue()))
                    continue;
            }
            allies.push_back(member);
        }
        return allies;
    }

    // Before 2026-11-24 (second pass): fixed 12 yd ally spread, no ground zones, no healer radii.
    // float ClearanceFrom(std::vector<TrashHazard> const& hazards, std::vector<Player*> const& allies,
    //                     float x, float y, float z)
    // {
    //     ... P::Clearance(effectiveEntry, d) ... P::AllyClearance(d) ...
    // }
    float ClearanceFrom(std::vector<TrashHazard> const& hazards, std::vector<Player*> const& allies,
                        float x, float y, float z, float spreadRadius = P::FRAGMENTATION_BOMB_RADIUS,
                        std::vector<GroundZone> const* zones = nullptr, bool healer = false)
    {
        float worst = 1000.0f;
        for (TrashHazard const& h : hazards)
        {
            float const dx = h.unit->GetPositionX() - x, dy = h.unit->GetPositionY() - y, dz = h.unit->GetPositionZ() - z;
            if (h.spin > 0.0f)   // 2026-12-01: Whirlwind / Arcane Flurry
            {
                worst = std::min(worst, P::SpinClearance(std::sqrt(dx * dx + dy * dy + dz * dz), h.spin));
                continue;
            }
            uint32 const effectiveEntry = h.castingArcaneExplosion ? P::NPC_CRYSTALCORE_SENTINEL : h.entry;
            worst = std::min(worst, P::Clearance(effectiveEntry, std::sqrt(dx * dx + dy * dy + dz * dz), healer));
        }
        if (spreadRadius > 0.0f)
            for (Player* ally : allies)
            {
                float const dx = ally->GetPositionX() - x, dy = ally->GetPositionY() - y, dz = ally->GetPositionZ() - z;
                worst = std::min(worst, P::AllyClearance(std::sqrt(dx * dx + dy * dy + dz * dz), spreadRadius));
            }
        if (zones)
            for (GroundZone const& zone : *zones)
            {
                if (std::fabs(zone.z - z) > 6.0f) continue;   // a circle on another floor
                worst = std::min(worst, P::ZoneClearance(std::hypot(zone.x - x, zone.y - y), zone.radius));
            }
        return worst;
    }

    SpacingState GetState(PlayerbotAI* ai)
    {
        return ai->GetAiObjectContext()->GetValue<SpacingState>("tempest keep trash state")->Get();
    }
    void SetState(PlayerbotAI* ai, SpacingState const& state)
    {
        ai->GetAiObjectContext()->GetValue<SpacingState>("tempest keep trash state")->Set(state);
    }

    // Who this bot has to keep in range: a healer the nearest living tank in combat,
    // a ranged DPS its current target. Null: no job constraint.
    Unit* JobAnchor(PlayerbotAI* ai, bool& healer)
    {
        Player* bot = ai->GetBot();
        healer = PlayerbotAI::IsHeal(bot);
        if (!healer)
            return ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        Player* best = nullptr;
        float bestDistance = 0.0f;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || member == bot || !member->IsAlive() || !member->IsInCombat() ||
                    member->GetMapId() != bot->GetMapId() || !PlayerbotAI::IsTank(member)) continue;
                float const distance = bot->GetDistance(member);
                if (!best || distance < bestDistance) { best = member; bestDistance = distance; }
            }
        return best;
    }

    bool LegValid(Player* bot, float x, float y, float z, float& travel, float maxPath = P::MAX_LEG_PATH,
                  std::vector<Unit*> const* roomIdle = nullptr)
    {
        PathFinder finder(bot);
        finder.setPathLengthLimit(maxPath + 8.0f);
        if (!finder.calculate(x, y, z) || !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
            return false;
        auto const& points = finder.getPath();
        if (points.size() < 2 || std::hypot(points.back().x - x, points.back().y - y) > 0.75f) return false;
        travel = 0.0f;
        for (size_t p = 1; p < points.size(); ++p)
        {
            auto const& from = points[p - 1];
            auto const& to = points[p];
            if (roomIdle)
                for (Unit const* u : *roomIdle)
                {
                    if (!P::IsVoidReaverRoomTrash(u->GetEntry())) continue;
                    float const hz = u->GetPositionZ();
                    if (hz < std::min(from.z, to.z) - 8.0f || hz > std::max(from.z, to.z) + 8.0f) continue;
                    if (!P::RoomLegClearsIdle(bot->GetPositionX(), bot->GetPositionY(),
                        from.x, from.y, to.x, to.y, u->GetPositionX(), u->GetPositionY(),
                        P::ROOM_PACK_PATH_CLEARANCE))
                        return false;
                }
            travel += (to - from).length();
        }
        return travel <= maxPath;
    }

    constexpr float MC_SCAN_RANGE = 55.0f;

    uint32 ResolveMindControlSpellId(PlayerbotAI* ai)
    {
        if (!ai || !ai->GetBot()) return 0;
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "mind control")->Get();
        return (id && ai->GetBot()->HasSpell(id)) ? id : 0;
    }

    bool IsBossUnit(Unit const* unit)
    {
        if (!unit || !unit->IsCreature()) return false;
        Creature const* c = static_cast<Creature const*>(unit);
        CreatureInfo const* info = c->GetCreatureInfo();
        return c->IsWorldBoss() || (info && info->Rank == CREATURE_ELITE_WORLDBOSS);
    }

    // Short stuns/incapacitates (e.g. Hammer of Justice, Repentance) lock a Smith down
    // while Mind Control is cast and must not delay or exclude Priest MC claims.
    bool HasLongTermCcForMcSkip(Unit const* unit)
    {
        if (!unit) return false;
        for (auto const& pair : unit->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* holder = pair.second;
            SpellEntry const* proto = (holder && !holder->IsDeleted()) ? holder->GetSpellProto() : nullptr;
            if (!proto) continue;
            switch (proto->Mechanic)
            {
                case MECHANIC_POLYMORPH:
                case MECHANIC_BANISH:
                case MECHANIC_FEAR:
                case MECHANIC_FREEZE:
                case MECHANIC_SLEEP:
                case MECHANIC_SHACKLE:
                    return true;
                default:
                    break;
            }
        }
        return false;
    }

    void CollectTkCombatContext(PlayerbotAI* ai, std::vector<Unit*>& outGolems,
                                std::vector<Unit*>& outSmiths, std::vector<Unit*>& outCharmedSmiths,
                                bool& outBossActive)
    {
        outGolems.clear();
        outSmiths.clear();
        outCharmedSmiths.clear();
        outBossActive = false;
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || !bot->IsInWorld() || bot->GetMapId() != P::MAP_THE_EYE)
            return;

        Group* group = bot->GetGroup();
        ObjectGuid const skullGuid = group ? group->GetTargetIcon(7) : ObjectGuid();

        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, MC_SCAN_RANGE);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, MC_SCAN_RANGE);

        for (Unit* unit : nearby)
        {
            if (!unit || !unit->IsInWorld() || !unit->IsAlive() || !unit->IsCreature())
                continue;
            if (unit->GetMap() != bot->GetMap() || unit->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE))
                continue;
            if (IsBossUnit(unit) && unit->IsInCombat())
            {
                outBossActive = true;
                continue;
            }

            uint32 const entry = unit->GetEntry();
            if (entry == P::NPC_TEMPEST_SMITH && (unit->HasCharmer() || unit->IsControlledByPlayer()))
            {
                // Track raid-charmed Smiths so staggered release and multi-Smith MC see total live Smiths.
                Unit* charmer = unit->GetCharmer();
                Player* charmerPlayer = charmer ? charmer->GetBeneficiaryPlayer() : nullptr;
                if (charmerPlayer && group && charmerPlayer->GetGroup() == group)
                    outCharmedSmiths.push_back(unit);
                continue;
            }

            if (!unit->IsInCombat() || !bot->CanAttack(unit))
                continue;

            if (P::IsCrystalcoreGolem(entry))
            {
                outGolems.push_back(unit);
            }
            else if (entry == P::NPC_TEMPEST_SMITH)
            {
                if (skullGuid && unit->GetObjectGuid() == skullGuid)
                    continue;
                if (HasLongTermCcForMcSkip(unit))
                    continue;
                outSmiths.push_back(unit);
            }
        }

        auto byGuid = [](Unit const* a, Unit const* b)
        {
            return a->GetObjectGuid().GetCounter() < b->GetObjectGuid().GetCounter();
        };
        std::sort(outSmiths.begin(), outSmiths.end(), byGuid);
        std::sort(outCharmedSmiths.begin(), outCharmedSmiths.end(), byGuid);
    }

    Unit* SelectSmithKillTarget(Player* bot, std::vector<Unit*> const& smiths)
    {
        if (!bot || smiths.empty())
            return nullptr;
        Group* group = bot->GetGroup();
        ObjectGuid const skullGuid = group ? group->GetTargetIcon(7) : ObjectGuid();
        Unit* best = nullptr;
        for (Unit* s : smiths)
        {
            if (skullGuid && s->GetObjectGuid() == skullGuid)
                return s;
            if (!best || s->GetHealthPercent() < best->GetHealthPercent() - 5.0f ||
                (std::fabs(s->GetHealthPercent() - best->GetHealthPercent()) <= 5.0f &&
                 s->GetObjectGuid().GetCounter() < best->GetObjectGuid().GetCounter()))
            {
                best = s;
            }
        }
        return best;
    }

    struct McAssignment
    {
        Player* priest = nullptr;
        Unit* smith = nullptr;
    };

    bool IsCastingMindControlSpell(Player* priest, uint32 mcSpellId, Unit const* target = nullptr)
    {
        if (!priest || !mcSpellId) return false;
        for (CurrentSpellTypes type : { CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL })
        {
            if (Spell* cur = priest->GetCurrentSpell(type))
            {
                if (cur->m_spellInfo && cur->m_spellInfo->Id == mcSpellId)
                    return !target || cur->m_targets.getUnitTarget() == target;
            }
        }
        return false;
    }

    std::vector<McAssignment> ElectMindControlAssignments(PlayerbotAI* ai,
                                                          std::vector<Unit*> const& golems,
                                                          std::vector<Unit*> const& smiths,
                                                          std::vector<Unit*> const& charmedSmiths,
                                                          bool bossActive)
    {
        std::vector<McAssignment> out;
        Player* bot = ai ? ai->GetBot() : nullptr;
        Group* group = bot ? bot->GetGroup() : nullptr;
        if (!group || bossActive || smiths.empty())
            return out;

        // When no Crystalcore Golem is alive, still allow Priests to Mind Control extra
        // Tempest-Smiths so the raid kills them 1-by-1, always leaving 1 Smith free to kill.
        Unit* killTargetSmith = nullptr;
        if (golems.empty())
        {
            if (smiths.size() < 2 || (smiths.size() + charmedSmiths.size()) < 2)
                return out;
            killTargetSmith = SelectSmithKillTarget(bot, smiths);
        }

        uint32 livingHealers = 0;
        std::vector<Player*> priests;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || !member->IsAlive() || !member->IsInWorld() || member->GetMap() != bot->GetMap())
                continue;
            if (PlayerbotAI::IsHeal(member))
            {
                ++livingHealers;
                continue;
            }
            if (member->isRealPlayer() || member->getClass() != CLASS_PRIEST || member->GetLevel() < 68)
                continue;
            PlayerbotAI* mai = member->GetPlayerbotAI();
            if (!mai || !mai->HasStrategy("dungeon", BotState::BOT_STATE_COMBAT) || !ResolveMindControlSpellId(mai))
                continue;
            Unit* charm = member->GetCharm();
            if (charm && charm->GetEntry() != P::NPC_TEMPEST_SMITH)
                continue;
            priests.push_back(member);
        }

        constexpr float MC_CLAIM_MAX_DISTANCE = 32.0f;

        std::vector<Player*> eligible;
        for (Player* priest : priests)
        {
            bool const isHealer = PlayerbotAI::IsHeal(priest);
            uint32 const mcId = ResolveMindControlSpellId(priest->GetPlayerbotAI());
            Unit* charm = priest->GetCharm();
            bool const alreadyCharmedSmith = charm && charm->IsAlive() && charm->GetEntry() == P::NPC_TEMPEST_SMITH;
            bool const alreadyCastingMc = IsCastingMindControlSpell(priest, mcId);
            if (!alreadyCharmedSmith && !alreadyCastingMc)
            {
                if (isHealer && livingHealers < 2)
                    continue;
                if (priest->GetHealthPercent() < 40.0f)
                    continue;
                SpellEntry const* mcSpell = sServerFacade.LookupSpellInfo(mcId);
                if (!mcSpell || !priest->IsSpellReady(mcId) ||
                    (mcSpell->manaCost > 0 && priest->GetPower(POWER_MANA) < mcSpell->manaCost) ||
                    priest->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) ||
                    priest->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SILENCED))
                    continue;
            }
            eligible.push_back(priest);
        }

        std::sort(eligible.begin(), eligible.end(), [](Player const* a, Player const* b)
        {
            bool const ha = PlayerbotAI::IsHeal(const_cast<Player*>(a));
            bool const hb = PlayerbotAI::IsHeal(const_cast<Player*>(b));
            if (ha != hb) return !ha; // DPS / Shadow Priests always take priority over healer Priests
            return a->GetObjectGuid().GetCounter() < b->GetObjectGuid().GetCounter();
        });

        std::set<uint64> usedPriests;
        std::set<uint64> usedSmiths;

        // First preserve Priests already casting Mind Control onto a free smith.
        for (Player* priest : eligible)
        {
            uint32 const mcId = ResolveMindControlSpellId(priest->GetPlayerbotAI());
            for (Unit* smith : smiths)
            {
                if (smith == killTargetSmith || usedSmiths.count(smith->GetObjectGuid().GetRawValue()))
                    continue;
                if (IsCastingMindControlSpell(priest, mcId, smith))
                {
                    out.push_back({ priest, smith });
                    usedPriests.insert(priest->GetObjectGuid().GetRawValue());
                    usedSmiths.insert(smith->GetObjectGuid().GetRawValue());
                    break;
                }
            }
        }

        for (Unit* smith : smiths)
        {
            if (smith == killTargetSmith || usedSmiths.count(smith->GetObjectGuid().GetRawValue()))
                continue;
            for (Player* priest : eligible)
            {
                if (usedPriests.count(priest->GetObjectGuid().GetRawValue()))
                    continue;
                if (priest->GetCharm())
                    continue;
                if (priest->GetDistance(smith) > MC_CLAIM_MAX_DISTANCE)
                    continue;
                PlayerbotAI* mai = priest->GetPlayerbotAI();
                if (mai && !mai->CanMove() &&
                    (priest->GetDistance(smith) > P::MIND_CONTROL_RANGE || !priest->IsWithinLOSInMap(smith, true)))
                    continue;
                out.push_back({ priest, smith });
                usedPriests.insert(priest->GetObjectGuid().GetRawValue());
                usedSmiths.insert(smith->GetObjectGuid().GetRawValue());
                break;
            }
        }

        return out;
    }

    bool PetReady(Unit const* charm, uint32 spellId)
    {
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(spellId);
        return info && charm->HasSpell(spellId) && charm->IsSpellReady(*info) && !charm->IsNonMeleeSpellCasted(true);
    }

    void PetCommand(Player* bot, Unit* charm, uint32 command, Unit* target)
    {
        WorldPacket packet(CMSG_PET_ACTION);
        packet << charm->GetObjectGuid() << uint32(command | (ACT_COMMAND << 24))
               << (target ? target->GetObjectGuid() : ObjectGuid());
        bot->GetSession()->HandlePetAction(packet);
    }

    bool PetCastDest(PlayerbotAI* ai, Unit* charm, uint32 spellId, Unit* target)
    {
        Player* bot = ai->GetBot();
        if (bot->GetCharm() != charm || !charm->HasCharmer(bot->GetObjectGuid()) || !PetReady(charm, spellId))
            return false;
        if (!target || !target->IsInWorld() || target->GetMap() != bot->GetMap())
            return false;
        SpellCastTargets targets;
        targets.setDestination(target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());
        charm->SetTarget(target);
        WorldPacket packet(CMSG_PET_CAST_SPELL);
        packet << charm->GetObjectGuid() << spellId;
        targets.write(packet);
        bot->GetSession()->HandlePetCastSpellOpcode(packet);
        return !PetReady(charm, spellId) || charm->IsNonMeleeSpellCasted(true);
    }

    bool PetCastUnit(PlayerbotAI* ai, Unit* charm, uint32 spellId, Unit* target)
    {
        Player* bot = ai->GetBot();
        if (bot->GetCharm() != charm || !charm->HasCharmer(bot->GetObjectGuid()) || !PetReady(charm, spellId))
            return false;
        if (!target || !target->IsInWorld() || target->GetMap() != bot->GetMap())
            return false;
        SpellCastTargets targets;
        targets.setUnitTarget(target);
        charm->SetTarget(target);
        WorldPacket packet(CMSG_PET_CAST_SPELL);
        packet << charm->GetObjectGuid() << spellId;
        targets.write(packet);
        bot->GetSession()->HandlePetCastSpellOpcode(packet);
        return !PetReady(charm, spellId) || charm->IsNonMeleeSpellCasted(true);
    }

    bool HasBreakableCcNear(Player* bot, Unit* center, float radius)
    {
        if (!bot || !center) return false;
        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(center, radius);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(center, searcher, radius);
        for (Unit* u : nearby)
        {
            if (!u || !u->IsAlive() || !u->IsCreature() || !bot->CanAttack(u))
                continue;
            if (PossibleAttackTargetsValue::HasBreakableCC(u, bot))
                return true;
        }
        return false;
    }

    Unit* SelectBestGolemTarget(Player* bot, Unit* charm, std::vector<Unit*> const& golems)
    {
        Group* group = bot->GetGroup();
        ObjectGuid const skullGuid = group ? group->GetTargetIcon(7) : ObjectGuid();
        Unit* best = nullptr;
        for (Unit* golem : golems)
        {
            if (skullGuid && golem->GetObjectGuid() == skullGuid)
                return golem;
            if (!best || golem->GetHealthPercent() < best->GetHealthPercent() - 5.0f ||
                (std::fabs(golem->GetHealthPercent() - best->GetHealthPercent()) <= 5.0f &&
                 charm->GetDistance(golem) < charm->GetDistance(best)))
            {
                best = golem;
            }
        }
        return best;
    }

    Player* SelectPowerUpAlly(Player* bot, Unit* charm)
    {
        Group* group = bot->GetGroup();
        if (!group) return nullptr;
        Player* best = nullptr;
        int bestTier = 99;
        float bestDist = 0.0f;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || !member->IsAlive() || !member->IsInWorld() || member->GetMap() != bot->GetMap())
                continue;
            if (member->HasAura(P::SPELL_SMITH_POWER_UP))
                continue;
            float const dist = charm->GetDistance(member);
            if (dist > 40.0f || !charm->IsWithinLOSInMap(member, true))
                continue;
            int const tier = !PlayerbotAI::IsHeal(member) && !PlayerbotAI::IsTank(member) ? 0 :
                PlayerbotAI::IsTank(member) ? 1 : 2;
            if (!best || tier < bestTier || (tier == bestTier && dist < bestDist))
            {
                best = member;
                bestTier = tier;
                bestDist = dist;
            }
        }
        return best;
    }

    constexpr float POWER_UP_SCAN_RANGE = 35.0f;

    struct PowerUpCandidate
    {
        uint8 cls;
        char const* name;
        bool aoe;
        bool petTarget;
        bool destTarget;
        bool skipSkull;
        float overrideRange;
    };

    constexpr PowerUpCandidate POWER_UP_STOP_SPELLS[] = {
        { CLASS_PALADIN, "hammer of justice",  false, false, false, false,  0.0f },
        { CLASS_PALADIN, "repentance",         false, false, false, false,  0.0f },
        { CLASS_ROGUE,   "kidney shot",        false, false, false, false,  0.0f },
        { CLASS_ROGUE,   "gouge",              false, false, false, false,  0.0f },
        { CLASS_ROGUE,   "cheap shot",         false, false, false, false,  0.0f },
        { CLASS_ROGUE,   "blind",              false, false, false, false,  0.0f },
        { CLASS_WARRIOR, "concussion blow",    false, false, false, false,  0.0f },
        { CLASS_WARRIOR, "intercept",          false, false, false, false,  0.0f },
        { CLASS_WARRIOR, "intimidating shout", true,  false, false, false,  8.0f },
        { CLASS_DRUID,   "bash",               false, false, false, false,  0.0f },
        { CLASS_DRUID,   "maim",               false, false, false, false,  0.0f },
        { CLASS_DRUID,   "feral charge",       false, false, false, false,  0.0f },
        { CLASS_HUNTER,  "scatter shot",       false, false, false, false,  0.0f },
        { CLASS_HUNTER,  "wyvern sting",       false, false, false, false,  0.0f },
        { CLASS_HUNTER,  "intimidation",       false, true,  false, false,  0.0f },
        { CLASS_WARLOCK, "death coil",         false, false, false, false,  0.0f },
        { CLASS_WARLOCK, "shadowfury",         true,  false, true,  false,  0.0f },
        { CLASS_PRIEST,  "psychic scream",     true,  false, false, false,  8.0f },
        { CLASS_MAGE,    "dragon's breath",    true,  false, false, false, 10.0f },
        { 0,             "war stomp",          true,  false, false, false,  8.0f },
        { CLASS_WARLOCK, "howl of terror",     true,  false, false, false, 10.0f },
        { CLASS_WARLOCK, "fear",               false, false, false, true,   0.0f },
        { CLASS_MAGE,    "polymorph",          false, false, false, true,   0.0f },
    };

    bool IsHardControlMechanic(uint32 mech)
    {
        switch (mech)
        {
            case MECHANIC_DISORIENTED:
            case MECHANIC_FEAR:
            case MECHANIC_SLEEP:
            case MECHANIC_STUN:
            case MECHANIC_FREEZE:
            case MECHANIC_KNOCKOUT:
            case MECHANIC_POLYMORPH:
            case MECHANIC_HORROR:
            case MECHANIC_INTERRUPT:
                return true;
            default:
                return false;
        }
    }

    bool IsHardControlAura(uint32 aura)
    {
        switch (aura)
        {
            case SPELL_AURA_MOD_STUN:
            case SPELL_AURA_MOD_CONFUSE:
            case SPELL_AURA_MOD_FEAR:
            case SPELL_AURA_MOD_CHARM:
                return true;
            default:
                return false;
        }
    }

    bool SpellHasHardControl(SpellEntry const* s)
    {
        if (!s) return false;
        if (IsHardControlMechanic(s->Mechanic)) return true;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (s->Effect[i] && (IsHardControlMechanic(s->EffectMechanic[i]) ||
                IsHardControlAura(s->EffectApplyAuraName[i])))
                return true;
        }
        return false;
    }

    bool IsTargetImmuneToControlSpell(Player* bot, Unit* target, SpellEntry const* spellInfo, int depth = 0)
    {
        if (!bot || !target || !spellInfo) return true;
        if (depth == 0 && !Spell::CheckTargetCreatureType(target, spellInfo))
            return true;

        uint8 effectMask = 0;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spellInfo->Effect[i]) effectMask |= uint8(1 << i);
        if (target->IsImmuneToSpell(spellInfo, false, effectMask, bot))
            return true;

        bool hasControlEffect = false;
        bool anyControlLandable = false;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (!spellInfo->Effect[i]) continue;
            if (IsHardControlMechanic(spellInfo->EffectMechanic[i]) ||
                IsHardControlAura(spellInfo->EffectApplyAuraName[i]))
            {
                hasControlEffect = true;
                if (!target->IsImmuneToSpellEffect(spellInfo, SpellEffectIndex(i), false))
                    anyControlLandable = true;
            }
            else if (depth < 2 && spellInfo->EffectTriggerSpell[i])
            {
                SpellEntry const* child = sServerFacade.LookupSpellInfo(spellInfo->EffectTriggerSpell[i]);
                if (child && SpellHasHardControl(child))
                {
                    hasControlEffect = true;
                    if (!IsTargetImmuneToControlSpell(bot, target, child, depth + 1))
                        anyControlLandable = true;
                }
            }
        }
        return hasControlEffect && !anyControlLandable;
    }

    bool IsChannelingPowerUp(Unit const* unit)
    {
        if (!unit) return false;
        for (CurrentSpellTypes type : { CURRENT_CHANNELED_SPELL, CURRENT_GENERIC_SPELL })
        {
            if (Spell const* cur = unit->GetCurrentSpell(type))
            {
                if (cur->m_spellInfo && cur->m_spellInfo->Id == P::SPELL_SMITH_POWER_UP)
                    return true;
            }
        }
        return false;
    }

    bool IsChannelingArcaneFlurry(Unit const* unit)
    {
        if (!unit) return false;
        for (CurrentSpellTypes type : { CURRENT_CHANNELED_SPELL, CURRENT_GENERIC_SPELL })
        {
            if (Spell const* cur = unit->GetCurrentSpell(type))
            {
                if (cur->m_spellInfo && cur->m_spellInfo->Id == P::SPELL_CENTURION_ARCANE_FLURRY)
                    return true;
            }
        }
        return false;
    }

    bool IsAlreadyCastingStopSpellOn(Player* bot, Unit const* target)
    {
        if (!bot || !target) return false;
        if (Spell* cur = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL))
        {
            if (cur->m_targets.getUnitTarget() == target && cur->m_spellInfo &&
                SpellHasHardControl(cur->m_spellInfo))
                return true;
        }
        return false;
    }

    Unit* FindChannelStopTarget(PlayerbotAI* ai, bool& outIsArcaneFlurry)
    {
        outIsArcaneFlurry = false;
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || !bot->IsAlive() || !bot->IsInWorld() || !bot->IsInCombat() ||
            !bot->GetGroup() || bot->GetMapId() != P::MAP_THE_EYE)
            return nullptr;
        if (PlayerbotAI::IsHeal(bot) || bot->GetCharm() || TempestKeepTrash::IsChannelingMindControl(ai))
            return nullptr;
        if (bot->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) ||
            bot->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SILENCED))
            return nullptr;
        if (bot->getClass() == CLASS_PRIEST && IsCastingMindControlSpell(bot, ResolveMindControlSpellId(ai)))
            return nullptr;

        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, POWER_UP_SCAN_RANGE);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, POWER_UP_SCAN_RANGE);

        Unit* best = nullptr;
        bool bestFlurry = false;
        float bestDist = 0.0f;
        for (Unit* u : nearby)
        {
            if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature() ||
                u->GetMap() != bot->GetMap() ||
                u->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE) ||
                !u->IsInCombat() || !bot->CanAttack(u))
                continue;
            if (u->HasCharmer() || u->IsControlledByPlayer() ||
                u->hasUnitState(UNIT_STAT_STUNNED | UNIT_STAT_CONFUSED | UNIT_STAT_FLEEING))
                continue;

            bool const isFlurry = (u->GetEntry() == P::NPC_CRIMSON_HAND_CENTURION) && IsChannelingArcaneFlurry(u);
            bool const isPowerUp = (u->GetEntry() == P::NPC_TEMPEST_SMITH) &&
                !RaidTrashCc::IsPoolCcTarget(ai, u) && IsChannelingPowerUp(u);
            if (!isFlurry && !isPowerUp)
                continue;
            if (IsAlreadyCastingStopSpellOn(bot, u))
                return nullptr;

            float const d = bot->GetDistance(u);
            if (!best || (isFlurry && !bestFlurry) || (isFlurry == bestFlurry && d < bestDist))
            {
                best = u;
                bestFlurry = isFlurry;
                bestDist = d;
            }
        }
        outIsArcaneFlurry = bestFlurry;
        return best;
    }

    bool IsActiveKillFocus(Player* bot, Unit* target)
    {
        if (!bot || !target) return false;
        Group* group = bot->GetGroup();
        if (!group) return false;
        if (target->GetHealthPercent() < 95.0f)
            return true;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || !member->IsAlive() || member->GetMap() != bot->GetMap())
                continue;
            if (PlayerbotAI::IsTank(member) && member->GetVictim() == target)
                return true;
        }
        return false;
    }

    bool SelectPowerUpStopSpell(PlayerbotAI* ai, Unit* target, bool isArcaneFlurry, PowerUpCandidate& outCand,
                                uint32& outSpellId, SpellEntry const*& outSpellInfo, float& outMaxRange)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || !target) return false;

        Group* group = bot->GetGroup();
        ObjectGuid const skullGuid = group ? group->GetTargetIcon(7) : ObjectGuid();
        bool const isSkull = skullGuid && target->GetObjectGuid() == skullGuid;
        bool const isActiveFocus = isSkull || IsActiveKillFocus(bot, target);
        bool const isRangedBot = ai->IsRanged(bot);
        bool ccNearChecked = false;
        bool ccNear = false;

        for (PowerUpCandidate const& cand : POWER_UP_STOP_SPELLS)
        {
            if (cand.cls != 0 && bot->getClass() != cand.cls)
                continue;
            // Never Polymorph (heals to full) or Fear (pulls extra packs) an active Smith kill target.
            if (!isArcaneFlurry && cand.skipSkull && isActiveFocus)
                continue;
            // Never march ranged clothies into 8-10 yd melee of a Tempest-Smith for close-range AoE CC.
            if (!isArcaneFlurry && isRangedBot && cand.aoe && cand.overrideRange > 0.0f && cand.overrideRange <= 10.0f)
                continue;

            uint32 const spellId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", cand.name)->Get();
            if (!spellId || !bot->HasSpell(spellId) || !bot->IsSpellReady(spellId))
                continue;
            SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
            if (!spellInfo || bot->HasGCD(spellInfo))
                continue;
            if (IsTargetImmuneToControlSpell(bot, target, spellInfo))
                continue;
            if (!RaidTrashCc::AllowsSpell(ai, spellInfo, target))
                continue;

            if (cand.aoe)
            {
                if (!ccNearChecked)
                {
                    ccNear = HasBreakableCcNear(bot, target, 10.0f);
                    ccNearChecked = true;
                }
                if (ccNear)
                    continue;
            }

            if (cand.petTarget)
            {
                Pet* pet = bot->GetPet();
                if (!pet || !pet->IsAlive() || !pet->IsInWorld() || pet->GetMap() != bot->GetMap() ||
                    pet->GetDistance(target) > 8.0f)
                    continue;
                if (!ai->CanCastSpell(spellId, bot, 0, true, nullptr, true, false, false))
                    continue;
                outCand = cand;
                outSpellId = spellId;
                outSpellInfo = spellInfo;
                outMaxRange = 45.0f;
                return true;
            }

            float maxR = 5.0f;
            float minR = 0.0f;
            ai->GetSpellRange(cand.name, &maxR, &minR);
            maxR = cand.overrideRange > 0.0f ? cand.overrideRange : std::max(5.0f, maxR);

            float const dist = bot->GetDistance(target);
            float const maxApproach = (isArcaneFlurry && maxR <= P::CENTURION_FLURRY_RADIUS) ? maxR : maxR + 5.0f;
            if (dist > maxApproach)
                continue;
            if (minR > 0.0f && dist < minR)
                continue;

            if (cand.destTarget)
            {
                SpellCastResult res = SPELL_CAST_OK;
                bool const ok = ai->CanCastSpell(spellId, target->GetPositionX(), target->GetPositionY(),
                    target->GetPositionZ(), 0, true, nullptr, true, false, false, &res);
                if (!ok && res != SPELL_FAILED_OUT_OF_RANGE && res != SPELL_FAILED_LINE_OF_SIGHT)
                    continue;
            }
            else if (!ai->CanCastSpell(spellId, target, 0, true, nullptr, true, false, false))
            {
                continue;
            }

            outCand = cand;
            outSpellId = spellId;
            outSpellInfo = spellInfo;
            outMaxRange = maxR;
            return true;
        }
        return false;
    }
}

float TempestKeepTrash::Clearance(PlayerbotAI* ai, float x, float y, float z)
{
    // Before 2026-11-24 (second pass):
    // bool hasActiveSmith = false;
    // std::vector<TrashHazard> const hazards = Hazards(ai, &hasActiveSmith);
    // std::vector<Player*> const allies = hasActiveSmith ? AllyHazards(ai, false) : std::vector<Player*>();
    // return ClearanceFrom(hazards, allies, x, y, z);
    bool hasActiveSmith = false, hasRainCaster = false, actualSmith = false, holdRoom = false;
    Unit* wallTarget = nullptr;
    auto hazards = Hazards(ai, &hasActiveSmith, nullptr, &hasRainCaster, &wallTarget, &actualSmith, &holdRoom);
    FilterWallHazards(hazards, wallTarget != nullptr, holdRoom);
    float const spread = P::SpreadRadius((holdRoom || wallTarget) ? actualSmith : hasActiveSmith, hasRainCaster);
    std::vector<Player*> const allies = spread > 0.0f ? AllyHazards(ai, false) : std::vector<Player*>();
    std::vector<GroundZone> const zones = RainOfFireZones(ai);
    return ClearanceFrom(hazards, allies, x, y, z, spread, &zones, PlayerbotAI::IsHeal(ai->GetBot()));
}

bool TempestKeepTrash::HoldRoutineRange(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->GetGroup() || bot->GetMapId() != P::MAP_THE_EYE || !target || !target->IsCreature() ||
        !P::IsVoidReaverRoomTrash(target->GetEntry()) || target->GetVictim() == bot ||
        !P::InVoidReaverTrashRoom(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))
        return false;
    bool holdRoom = false;
    Hazards(ai, nullptr, nullptr, nullptr, nullptr, nullptr, &holdRoom);
    return holdRoom;
}

bool TempestKeepTrash::LegActive(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (bot->GetMapId() != P::MAP_THE_EYE) return false;
    SpacingState const state = GetState(ai);
    return state.legUntil && WorldTimer::getMSTime() < state.legUntil && sServerFacade.isMoving(bot) &&
        bot->GetDistance2d(state.x, state.y) > 1.0f;
}

namespace
{
    struct SpacingEval
    {
        bool ranged = false;
        bool hasActiveSmith = false;
        Unit* wallTarget = nullptr;
        bool actualSmith = false;
        bool holdRoom = false;
        bool castingArcaneExplosion = false;
        bool nearExplosionCast = false;
        bool urgentExplosion = false;
        // 2026-11-24 (second pass): swarm packs.
        bool hasRainCaster = false;   // a Novice Astromancer is fighting
        bool healer = false;          // healers also keep out of Fire Nova
        bool urgentZone = false;      // standing inside a Rain of Fire now
        float spread = 0.0f;          // ally spread radius (0 = none)
        std::vector<GroundZone> zones;
        float bx = 0.0f, by = 0.0f, bz = 0.0f;
        float triggerClearance = 1000.0f;
        std::vector<TrashHazard> hazards;
        std::vector<Player*> allAllies;
        // 2026-12-01: Whirlwind / Arcane Flurry (melee and tanks too).
        std::vector<TrashHazard> spins;
        bool nearSpin = false;        // movement actions wait (SpinHoldsMovement)
        bool urgentSpin = false;      // inside the blades now

        // Before 2026-12-01: bool Urgent() const { return urgentExplosion || urgentZone; }
        bool Urgent() const { return urgentExplosion || urgentZone || urgentSpin; }
    };

    bool EvaluateSpacing(PlayerbotAI* ai, bool needAllAllies, SpacingEval& out)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        // Before 2026-12-01 tanks never spaced:
        // if (!bot || !bot->IsAlive() || !bot->IsInCombat() || !bot->GetGroup() ||
        //     bot->GetMapId() != P::MAP_THE_EYE || PlayerbotAI::IsTank(bot) ||
        //     TempestKeepTrash::IsMindControlPriest(ai))
        //     return false;
        if (!bot || !bot->IsAlive() || !bot->IsInCombat() || !bot->GetGroup() ||
            bot->GetMapId() != P::MAP_THE_EYE || TempestKeepTrash::IsMindControlPriest(ai))
            return false;

        out.ranged = ai->IsRanged(bot);
        out.bx = bot->GetPositionX();
        out.by = bot->GetPositionY();
        out.bz = bot->GetPositionZ();

        // 2026-12-01: spinning mobs, for every role (P::SpinCounts decides per bot).
        bool const tank = PlayerbotAI::IsTank(bot);
        out.spins = SpinHazards(ai, tank, &out.nearSpin);
        if (!out.spins.empty())
            out.urgentSpin = ClearanceFrom(out.spins, {}, out.bx, out.by, out.bz, 0.0f) < P::TRIGGER_CLEARANCE;
        if (tank)
        {
            if (out.spins.empty())
                return false;
            out.ranged = false;
            out.hazards = out.spins;
            out.triggerClearance = ClearanceFrom(out.spins, {}, out.bx, out.by, out.bz, 0.0f);
            return true;
        }

        // Before 2026-11-24 (second pass):
        // std::vector<TrashHazard> const hazards = Hazards(ai, &out.hasActiveSmith, &out.castingArcaneExplosion);
        auto hazards = Hazards(ai, &out.hasActiveSmith, &out.castingArcaneExplosion,
            &out.hasRainCaster, &out.wallTarget, &out.actualSmith, &out.holdRoom);
        FilterWallHazards(hazards, out.wallTarget != nullptr, out.holdRoom);
        std::vector<TrashHazard> const expHazards = out.castingArcaneExplosion
            ? ExplosionHazards(hazards) : std::vector<TrashHazard>();
        for (TrashHazard const& h : expHazards)
        {
            if (bot->GetDistance(h.unit) <= P::SENTINEL_RADIUS + P::REACH + 8.0f)
            {
                out.nearExplosionCast = true;
                break;
            }
        }
        // Before 2026-12-01: if (!out.ranged && !out.castingArcaneExplosion) return false;
        //                    out.hazards = out.ranged ? hazards : expHazards;
        if (!out.ranged && !out.castingArcaneExplosion && out.spins.empty())
            return false;

        out.hazards = out.ranged ? hazards : expHazards;
        out.hazards.insert(out.hazards.end(), out.spins.begin(), out.spins.end());
        // Before 2026-11-24 (second pass):
        // std::vector<Player*> const triggerAllies = (out.ranged && out.hasActiveSmith)
        //     ? AllyHazards(ai, true) : std::vector<Player*>();
        // out.triggerClearance = ClearanceFrom(out.hazards, triggerAllies, out.bx, out.by, out.bz);
        // out.urgentExplosion = out.castingArcaneExplosion &&
        //     ClearanceFrom(expHazards, {}, out.bx, out.by, out.bz) < P::TRIGGER_CLEARANCE;
        // if (needAllAllies && out.ranged && out.hasActiveSmith)
        //     out.allAllies = AllyHazards(ai, false);
        if (out.ranged)
        {
            out.healer = PlayerbotAI::IsHeal(bot);
            out.spread = P::SpreadRadius((out.holdRoom || out.wallTarget) ? out.actualSmith : out.hasActiveSmith, out.hasRainCaster);
            out.zones = RainOfFireZones(ai);
            for (GroundZone const& zone : out.zones)
                if (std::fabs(zone.z - out.bz) <= 6.0f &&
                    P::InsideZone(std::hypot(zone.x - out.bx, zone.y - out.by), zone.radius))
                {
                    out.urgentZone = true;
                    break;
                }
        }
        std::vector<Player*> const triggerAllies = (out.ranged && out.spread > 0.0f)
            ? AllyHazards(ai, true) : std::vector<Player*>();
        // Before 2026-11-24 (third pass) a Rain of Fire within 10 yd also triggered a move:
        // out.triggerClearance = ClearanceFrom(out.hazards, triggerAllies, out.bx, out.by, out.bz,
        //     out.spread, &out.zones, out.healer);
        // A circle on a neighbour does not move this bot; standing in one does (urgent). Spot
        // scoring in Move() still keeps every new spot clear of all circles.
        out.triggerClearance = ClearanceFrom(out.hazards, triggerAllies, out.bx, out.by, out.bz,
            out.spread, out.urgentZone ? &out.zones : nullptr, out.healer);
        out.urgentExplosion = out.castingArcaneExplosion &&
            ClearanceFrom(expHazards, {}, out.bx, out.by, out.bz) < P::TRIGGER_CLEARANCE;
        if (needAllAllies && out.ranged && out.spread > 0.0f)
            out.allAllies = AllyHazards(ai, false);
        return true;
    }
}

bool TempestKeepTrash::NeedsMove(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot) return false;
    SpacingState state = GetState(ai);
    uint32 const now = WorldTimer::getMSTime();
    SpacingEval eval;
    bool const eligible = EvaluateSpacing(ai, false, eval);
    if (eval.nearExplosionCast)
    {
        state.holdExplosionUntil = now + 1200;
        SetState(ai, state);
    }
    else if (state.holdExplosionUntil != 0)
    {
        state.holdExplosionUntil = 0;
        SetState(ai, state);
    }
    // 2026-12-01: stay out of a Whirlwind / Arcane Flurry until it ends (+SPIN_HOLD_MS).
    if (eval.nearSpin)
    {
        state.holdSpinUntil = now + P::SPIN_HOLD_MS;
        SetState(ai, state);
    }
    if (!eligible || bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || LegActive(ai)) return false;
    // Before 2026-11-24 (second pass) only a Charged Arcane Explosion was urgent:
    // if (!eval.urgentExplosion && bot->IsNonMeleeSpellCasted(false)) return false;
    // if (state.noSpotUntil && now < state.noSpotUntil) return false;
    // if (!eval.urgentExplosion && state.lastMove && WorldTimer::getMSTimeDiff(state.lastMove, now) < P::MOVE_GAP_MS) return false;
    // Standing in Rain of Fire is urgent too: a Blizzard channel or a heal cast must not
    // keep the bot inside for 6 s (12:11 pull: Biana and Kinarin died channelling in it).
    if (!eval.Urgent() && bot->IsNonMeleeSpellCasted(false)) return false;
    if (state.noSpotUntil && now < state.noSpotUntil) return false;
    // Before 2026-11-24 (third pass):
    // if (!eval.Urgent() && state.lastMove && WorldTimer::getMSTimeDiff(state.lastMove, now) < P::MOVE_GAP_MS) return false;
    if (!eval.Urgent() && state.lastMove &&
        WorldTimer::getMSTimeDiff(state.lastMove, now) < P::MoveGapMs(PlayerbotAI::IsHeal(bot))) return false;
    if (!P::NeedsMove(eval.triggerClearance)) return false;
    return !P::HoldRoomSoftSpacing(eval.holdRoom,
        eval.holdRoom && !eval.Urgent() && HasIdleRoomPack(CollectOocHostiles(bot)), eval.Urgent());
}

namespace
{
    int CountAllyOverlaps(std::vector<Player*> const& allies, float x, float y, float z, float spreadRadius)
    {
        if (spreadRadius <= 0.0f) return 0;
        int overlaps = 0;
        for (Player* ally : allies)
        {
            float const dx = ally->GetPositionX() - x, dy = ally->GetPositionY() - y, dz = ally->GetPositionZ() - z;
            if (std::sqrt(dx * dx + dy * dy + dz * dz) < spreadRadius)
                ++overlaps;
        }
        return overlaps;
    }

    bool HasUncontrolledSmithInRange(std::vector<TrashHazard> const& hazards, float x, float y, float z, float maxDist)
    {
        for (TrashHazard const& h : hazards)
        {
            if (h.entry != P::NPC_TEMPEST_SMITH || !h.unit) continue;
            float const dx = h.unit->GetPositionX() - x, dy = h.unit->GetPositionY() - y, dz = h.unit->GetPositionZ() - z;
            if (std::sqrt(dx * dx + dy * dy + dz * dz) < maxDist)
                return true;
        }
        return false;
    }
}

bool TempestKeepTrash::Move(PlayerbotAI* ai)
{
    SpacingEval eval;
    if (!EvaluateSpacing(ai, true, eval) || !P::NeedsMove(eval.triggerClearance)) return false;
    Player* bot = ai->GetBot();
    // Before 2026-11-24 (second pass):
    // float const before = ClearanceFrom(eval.hazards, eval.allAllies, eval.bx, eval.by, eval.bz);
    float const before = ClearanceFrom(eval.hazards, eval.allAllies, eval.bx, eval.by, eval.bz,
        eval.spread, &eval.zones, eval.healer);
    int const beforeOverlaps = CountAllyOverlaps(eval.allAllies, eval.bx, eval.by, eval.bz, eval.spread);

    bool const ignoreAnchor = !eval.ranged && eval.urgentExplosion;
    bool healer = false;
    Unit* anchor = ignoreAnchor ? nullptr : JobAnchor(ai, healer);
    bool const indoor = !bot->GetTerrain()->IsOutdoors(eval.bx, eval.by, eval.bz);
    bool const inCrucible = IsInCrucible(eval.bx, eval.by, eval.bz);
    std::vector<Unit*> const oocHostiles = CollectOocHostiles(bot);
    if (P::HoldRoomSoftSpacing(eval.holdRoom, HasIdleRoomPack(oocHostiles), eval.Urgent())) return false;
    struct Spot { float x, y, z, clearance, score; };
    std::vector<Spot> spots;
    for (float radius : {4.0f, 8.0f, 12.0f, 16.0f, 18.0f, 20.0f})
        for (int step = 0; step < 24; ++step)
        {
            float const angle = step * M_PI_F / 12.0f;
            float const px = eval.bx + std::cos(angle) * radius, py = eval.by + std::sin(angle) * radius;
            float const spotRadius = std::hypot(px - P::CRUCIBLE_CENTER_X, py - P::CRUCIBLE_CENTER_Y);
            if (inCrucible && spotRadius > 125.0f) continue;
            float const pz = bot->GetMap()->GetHeight(px, py, eval.bz + 4.0f);
            if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || std::fabs(pz - eval.bz) > P::SPACING_MAX_Z_DELTA) continue;
            if (anchor && !P::JobInReach(healer, anchor->GetDistance(px, py, pz))) continue;
            if (TooCloseToOocHostile(bot, oocHostiles, px, py, pz)) continue;
            // Before 2026-11-24 (second pass):
            // float const clearance = ClearanceFrom(eval.hazards, eval.allAllies, px, py, pz);
            float const clearance = ClearanceFrom(eval.hazards, eval.allAllies, px, py, pz,
                eval.spread, &eval.zones, eval.healer);
            int const overlaps = CountAllyOverlaps(eval.allAllies, px, py, pz, eval.spread);
            if (P::SpotWorthIt(before, clearance, beforeOverlaps, overlaps))
            {
                float score = P::SpotScore(clearance, radius);
                if (eval.spread > 0.0f)
                    score -= float(overlaps) * P::ALLY_OVERLAP_PENALTY;
                // Healers softly prefer standing > 31.5 yd from uncontrolled Tempest-Smiths so
                // 30 yd Shell Shock and Fragmentation Bomb cannot even target them.
                if (healer && eval.hasActiveSmith &&
                    !HasUncontrolledSmithInRange(eval.hazards, px, py, pz, P::SMITH_OUTRANGE_DIST))
                    score += P::HEALER_SMITH_OUTRANGE_BONUS;
                if (inCrucible)
                {
                    float const wallDelta = std::max(0.0f, std::min(spotRadius, 122.0f) - 80.0f);
                    score += (clearance >= P::TARGET_CLEARANCE) ? (wallDelta * 0.45f) : (wallDelta * 0.05f);
                }
                spots.push_back({px, py, pz, clearance, score});
            }
        }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });

    uint32 const now = WorldTimer::getMSTime();
    SpacingState state = GetState(ai);
    state.lastMove = now;
    // 2026-11-27: Check cheap outdoors/LOS filters BEFORE consuming the PathFinder budget.
    // Previously a flat `++validated > 16` cut off after 16 wall/pillar candidates failed LOS,
    // causing 236x no_valid_leg in a single Tempest-Smith pull while valid closer spots sat unchecked.
    uint32 scanned = 0, pathChecks = 0, rejOutdoors = 0, rejLos = 0, rejAnchorLos = 0, rejPath = 0;
    for (Spot const& spot : spots)
    {
        if (++scanned > 96 || pathChecks >= 24) break;
        if (indoor && bot->GetTerrain()->IsOutdoors(spot.x, spot.y, spot.z)) { ++rejOutdoors; continue; }
        if (!bot->IsWithinLOS(spot.x, spot.y, spot.z + 1.0f, true)) { ++rejLos; continue; }
        if (anchor && !anchor->IsWithinLOS(spot.x, spot.y, spot.z + 1.0f, true)) { ++rejAnchorLos; continue; }
        ++pathChecks;
        float travel = 0.0f;
        if (!LegValid(bot, spot.x, spot.y, spot.z, travel, P::MAX_LEG_PATH,
            eval.holdRoom ? &oocHostiles : nullptr)) { ++rejPath; continue; }

        // Before 2026-11-24 (second pass):
        // if (eval.urgentExplosion && bot->IsNonMeleeSpellCasted(false))
        //     bot->InterruptNonMeleeSpells(false);
        if (eval.Urgent() && bot->IsNonMeleeSpellCasted(false))
            bot->InterruptNonMeleeSpells(false);
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        // Native point movement: the path was validated above, and the generic
        // MoveTo can refuse a short leg in combat (never leave the bot standing).
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), spot.x, spot.y, spot.z, FORCED_MOVEMENT_RUN, true);
        state.legUntil = now + P::LegMs(travel);
        state.noSpotUntil = 0;
        state.x = spot.x; state.y = spot.y; state.z = spot.z;
        SetState(ai, state);
        GroupBotTrace::LogReason(ai, "tk_trash_spacing|move", "moved", anchor,
            "before=" + std::to_string(before) + ";after=" + std::to_string(spot.clearance) +
            ";travel=" + std::to_string(travel) + ";hazards=" + std::to_string(eval.hazards.size()) +
            ";smith=" + std::to_string(eval.hasActiveSmith ? 1 : 0) +
            ";explosion=" + std::to_string(eval.urgentExplosion ? 1 : 0) +
            ";healer=" + std::to_string(healer ? 1 : 0) +
            ";rain_caster=" + std::to_string(eval.hasRainCaster ? 1 : 0) +
            ";rain_of_fire=" + std::to_string(eval.urgentZone ? 1 : 0) +
            ";spins=" + std::to_string(eval.spins.size()) +
            ";spin_urgent=" + std::to_string(eval.urgentSpin ? 1 : 0) +
            ";tank=" + std::to_string(PlayerbotAI::IsTank(bot) ? 1 : 0) +
            ";zones=" + std::to_string(eval.zones.size()) +
            ";spread=" + std::to_string(eval.spread));
        return true;
    }
    // No valid spot: back off and let normal actions run.
    state.noSpotUntil = now + P::NO_SPOT_BACKOFF_MS;
    SetState(ai, state);
    GroupBotTrace::LogReason(ai, "tk_trash_spacing|move", spots.empty() ? "no_safe_spot" : "no_valid_leg", anchor,
        "before=" + std::to_string(before) + ";candidates=" + std::to_string(spots.size()) +
        ";outdoors=" + std::to_string(rejOutdoors) + ";los=" + std::to_string(rejLos) +
        ";anchor_los=" + std::to_string(rejAnchorLos) + ";path=" + std::to_string(rejPath));
    return false;
}

bool TempestKeepTrashSpacingTrigger::IsActive() { return TempestKeepTrash::NeedsMove(ai); }
bool TempestKeepTrashSpacingAction::isUseful() { return TempestKeepTrash::NeedsMove(ai); }
bool TempestKeepTrashSpacingAction::isPossible() { return ai->CanMove(); }
bool TempestKeepTrashSpacingAction::Execute(Event&)
{
    bool const moved = TempestKeepTrash::Move(ai);
    // A short decision duration lets instants run while the leg is travelled.
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    return moved;
}

bool TempestKeepTrash::IsMobileCast(PlayerbotAI* ai, Action* action)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    CastSpellAction* cast = dynamic_cast<CastSpellAction*>(action);
    if (!bot || !cast) return false;
    std::string const& name = action->getName();
    if (name == "blink") return false;                     // a self-move would replace the leg
    uint32 spellId = cast->GetSpellID();
    if (!spellId)
    {
        std::string spellName = name;
        size_t const suffix = spellName.find(" on party");
        if (suffix != std::string::npos) spellName.erase(suffix);
        spellId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get();
    }
    SpellEntry const* spell = spellId ? sServerFacade.LookupSpellInfo(spellId) : nullptr;
    if (!spell || IsChanneledSpell(spell) || IsAutoRepeatRangedSpell(spell) || IsNextMeleeSwingSpell(spell))
        return false;
    int32 castMs = int32(GetSpellCastTime(spell, bot));
    if (castMs > 0)
        bot->ApplySpellMod(spell->Id, SPELLMOD_CASTING_TIME, castMs, false);   // Nature's Swiftness etc.
    return castMs <= 0;
}

float TempestKeepTrashLegMultiplier::GetValue(Action* action)
{
    if (!action) return 1.0f;
    std::string const& name = action->getName();
    Player* bot = ai ? ai->GetBot() : nullptr;
    uint32 const mcId = (bot && bot->getClass() == CLASS_PRIEST) ? ResolveMindControlSpellId(ai) : 0;
    if (TempestKeepTrash::IsChannelingMindControl(ai) || (mcId && IsCastingMindControlSpell(bot, mcId)))
        return name == "tempest keep mind control" ? 1.0f : 0.0f;
    // 2026-12-01: next to a Whirlwind / Arcane Flurry, reach melee / follow / tank wall wait so
    // a bot that stepped out does not walk back into the blades (the spin stop CC still runs).
    if (name != "tempest keep trash spacing" && name != "tempest keep power up stop" &&
        dynamic_cast<MovementAction*>(action))
    {
        SpacingState const spinState = GetState(ai);
        if (spinState.holdSpinUntil && WorldTimer::getMSTime() < spinState.holdSpinUntil)
            return 0.0f;
    }
    if (name == "tempest keep trash spacing" || name == "tempest keep tank wall") return 1.0f;
    if (bot && PlayerbotAI::IsTank(bot))
        return (TempestKeepTrash::LegActive(ai) && dynamic_cast<MovementAction*>(action)) ? 0.0f : 1.0f;
    // Before 2026-11-24 (third pass) every action waited for the leg:
    // if (TempestKeepTrash::LegActive(ai))
    //     return 0.0f;
    // 12:25:46 pull: 181 healer actions were zeroed by this multiplier during ~30 legs, and
    // Hemo went from 7.5k to 0 in 13 s without a heal landing. An instant (Renew, Lifebloom,
    // Power Word: Shield, Holy Shock, Earth Shock, Fire Blast...) does not stop a move, so it
    // runs during the leg; cast-time and channelled spells still wait (they would end the leg).
    if (TempestKeepTrash::LegActive(ai))
        return TempestKeepTrash::IsMobileCast(ai, action) ? 1.0f : 0.0f;
    if (dynamic_cast<MovementAction*>(action))
    {
        SpacingState const state = GetState(ai);
        if (state.holdExplosionUntil && WorldTimer::getMSTime() < state.holdExplosionUntil)
            return 0.0f;
    }
    return 1.0f;
}

bool TempestKeepTrash::IsChannelingMindControl(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || !bot->IsInWorld() || bot->GetMapId() != P::MAP_THE_EYE)
        return false;
    Unit* charm = bot->GetCharm();
    return charm && charm->IsAlive() && charm->GetEntry() == P::NPC_TEMPEST_SMITH &&
        charm->HasCharmer(bot->GetObjectGuid());
}

bool TempestKeepTrash::IsSmithClaimedForMindControl(PlayerbotAI* ai, Unit const* unit)
{
    if (!ai || !unit || unit->GetEntry() != P::NPC_TEMPEST_SMITH)
        return false;
    std::vector<Unit*> golems;
    std::vector<Unit*> smiths;
    std::vector<Unit*> charmedSmiths;
    bool bossActive = false;
    CollectTkCombatContext(ai, golems, smiths, charmedSmiths, bossActive);
    for (McAssignment const& a : ElectMindControlAssignments(ai, golems, smiths, charmedSmiths, bossActive))
    {
        if (a.smith == unit)
            return true;
    }
    return false;
}

bool TempestKeepTrash::IsMindControlPriest(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot() || ai->GetBot()->getClass() != CLASS_PRIEST || PlayerbotAI::IsHeal(ai->GetBot()))
        return false;
    if (IsChannelingMindControl(ai))
        return true;
    std::vector<Unit*> golems;
    std::vector<Unit*> smiths;
    std::vector<Unit*> charmedSmiths;
    bool bossActive = false;
    CollectTkCombatContext(ai, golems, smiths, charmedSmiths, bossActive);
    for (McAssignment const& a : ElectMindControlAssignments(ai, golems, smiths, charmedSmiths, bossActive))
    {
        if (a.priest == ai->GetBot())
            return true;
    }
    return false;
}

bool TempestKeepTrash::NeedsMindControl(PlayerbotAI* ai)
{
    return IsChannelingMindControl(ai) || IsMindControlPriest(ai);
}

bool TempestKeepMindControlTrigger::IsActive() { return TempestKeepTrash::NeedsMindControl(ai); }
bool TempestKeepMindControlAction::isUseful() { return TempestKeepTrash::NeedsMindControl(ai); }
bool TempestKeepMindControlAction::isPossible() { return bot && bot->IsAlive(); }

bool TempestKeepMindControlAction::Execute(Event&)
{
    std::vector<Unit*> golems;
    std::vector<Unit*> smiths;
    std::vector<Unit*> charmedSmiths;
    bool bossActive = false;
    CollectTkCombatContext(ai, golems, smiths, charmedSmiths, bossActive);

    if (TempestKeepTrash::IsChannelingMindControl(ai))
    {
        Unit* charm = bot->GetCharm();
        // Ensure charm is counted even if beyond MC_SCAN_RANGE from bot.
        if (charm && std::find(charmedSmiths.begin(), charmedSmiths.end(), charm) == charmedSmiths.end())
        {
            charmedSmiths.push_back(charm);
            std::sort(charmedSmiths.begin(), charmedSmiths.end(), [](Unit const* a, Unit const* b)
            { return a->GetObjectGuid().GetCounter() < b->GetObjectGuid().GetCounter(); });
        }

        // Designated first-release Smith when all living Smiths are charmed: Skull if marked, else lowest GUID.
        Unit* releaseSmith = SelectSmithKillTarget(bot, charmedSmiths);
        bool const isDesignatedRelease = charm && (charm == releaseSmith);
        if (P::ShouldReleaseSmithMc(bossActive, golems.size(), smiths.size(), charmedSmiths.size(), isDesignatedRelease))
        {
            bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
            if (charm && charm->HasAuraType(SPELL_AURA_MOD_POSSESS))
                charm->RemoveSpellsCausingAura(SPELL_AURA_MOD_POSSESS);
            char const* releaseReason = bossActive ? "released_boss_active"
                : (smiths.size() + charmedSmiths.size() <= 1 ? "released_last_smith" : "released_staggered_first");
            GroupBotTrace::LogReason(ai, "tk_tempest_smith_mc", releaseReason, charm);
            SetDuration(sPlayerbotAIConfig.reactDelay);
            return true;
        }

        // Bomb Crystalcore Golems first; once golems die, bomb/stun the free Tempest-Smith!
        Unit* bombTarget = !golems.empty()
            ? SelectBestGolemTarget(bot, charm, golems)
            : SelectSmithKillTarget(bot, smiths);
        if (bombTarget && !charm->IsNonMeleeSpellCasted(true))
        {
            float const dist = charm->GetDistance(bombTarget);
            bool const inLos = charm->IsWithinLOSInMap(bombTarget, true);
            if (dist <= P::SMITH_SPELL_RANGE && inLos)
            {
                if (PetReady(charm, P::SPELL_SMITH_FRAG_BOMB) && !HasBreakableCcNear(bot, bombTarget, 13.5f) &&
                    PetCastDest(ai, charm, P::SPELL_SMITH_FRAG_BOMB, bombTarget))
                {
                    GroupBotTrace::LogReason(ai, "tk_tempest_smith_mc", "cast_fragmentation_bomb", bombTarget);
                    SetDuration(sPlayerbotAIConfig.reactDelay);
                    return true;
                }
                if (PetReady(charm, P::SPELL_SMITH_SHELL_SHOCK) && !HasBreakableCcNear(bot, bombTarget, 11.5f) &&
                    PetCastDest(ai, charm, P::SPELL_SMITH_SHELL_SHOCK, bombTarget))
                {
                    GroupBotTrace::LogReason(ai, "tk_tempest_smith_mc", "cast_shell_shock", bombTarget);
                    SetDuration(sPlayerbotAIConfig.reactDelay);
                    return true;
                }
            }

            if (PetReady(charm, P::SPELL_SMITH_POWER_UP))
            {
                if (Player* ally = SelectPowerUpAlly(bot, charm))
                {
                    if (PetCastUnit(ai, charm, P::SPELL_SMITH_POWER_UP, ally))
                    {
                        GroupBotTrace::LogReason(ai, "tk_tempest_smith_mc", "cast_power_up", ally);
                        SetDuration(sPlayerbotAIConfig.reactDelay);
                        return true;
                    }
                }
            }

            if (charm->GetVictim() != bombTarget)
                PetCommand(bot, charm, COMMAND_ATTACK, bombTarget);
        }

        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    Unit* smith = nullptr;
    for (McAssignment const& a : ElectMindControlAssignments(ai, golems, smiths, charmedSmiths, bossActive))
    {
        if (a.priest == bot)
        {
            smith = a.smith;
            break;
        }
    }
    if (!smith)
        return false;

    uint32 const mcSpellId = ResolveMindControlSpellId(ai);
    if (!mcSpellId)
        return false;

    if (IsCastingMindControlSpell(bot, mcSpellId) || bot->IsNonMeleeSpellCasted(false))
    {
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    float const dist = bot->GetDistance(smith);
    bool const los = bot->IsWithinLOSInMap(smith, true);
    if (!los || dist > P::MIND_CONTROL_RANGE)
    {
        if (!ai->CanMove())
            return false;
        bool moved = false;
        if (los && dist > P::MIND_CONTROL_RANGE)
        {
            float const desiredDist = P::MIND_CONTROL_RANGE - 1.5f;
            float const dx = smith->GetPositionX() - bot->GetPositionX();
            float const dy = smith->GetPositionY() - bot->GetPositionY();
            float const horizDist = std::hypot(dx, dy);
            if (horizDist > 0.1f)
            {
                float const step = std::max(1.0f, dist - desiredDist);
                float const progress = std::min(1.0f, step / horizDist);
                float const destX = bot->GetPositionX() + dx * progress;
                float const destY = bot->GetPositionY() + dy * progress;
                float const baseZ = bot->GetPositionZ() + (smith->GetPositionZ() - bot->GetPositionZ()) * progress;
                float const groundZ = bot->GetMap()->GetHeight(destX, destY, baseZ + 4.0f);
                float const destZ = (std::isfinite(groundZ) && groundZ > INVALID_HEIGHT && std::fabs(groundZ - baseZ) <= 20.0f)
                    ? groundZ : baseZ;
                if (smith->IsWithinLOS(destX, destY, destZ + 1.0f, true))
                    moved = MoveTo(smith->GetMapId(), destX, destY, destZ, false, false, false, true);
            }
        }
        if (!moved)
            moved = MoveTo(smith->GetMapId(), smith->GetPositionX(), smith->GetPositionY(), smith->GetPositionZ(),
                false, false, false, true);
        if (!moved)
        {
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(),
                smith->GetPositionX(), smith->GetPositionY(), smith->GetPositionZ(), FORCED_MOVEMENT_RUN, true);
        }
        GroupBotTrace::LogReason(ai, "tk_tempest_smith_mc", "approaching_smith", smith,
            "dist=" + std::to_string(dist) + ";los=" + std::to_string(los ? 1 : 0));
        SetDuration(500);
        return true;
    }

    if (!bot->IsStopped())
        ai->StopMoving();
    if (!sServerFacade.IsInFront(bot, smith, sPlayerbotAIConfig.sightDistance, CAST_ANGLE_IN_FRONT))
        sServerFacade.SetFacingTo(bot, smith);

    SpellCastResult castResult = SPELL_CAST_OK;
    if (!ai->CanCastSpell(mcSpellId, smith, 0, true, nullptr, true, true, &castResult))
    {
        GroupBotTrace::LogReason(ai, "tk_tempest_smith_mc", "cast_check_blocked", smith,
            "result=" + std::to_string(uint32(castResult)));
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return false;
    }

    if (ai->CastSpell(mcSpellId, smith, nullptr, false))
    {
        GroupBotTrace::LogReason(ai, "tk_tempest_smith_mc", "cast_mind_control", smith);
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    SetDuration(sPlayerbotAIConfig.reactDelay);
    return false;
}

bool TempestKeepTrash::NeedsPowerUpStop(PlayerbotAI* ai)
{
    bool isArcaneFlurry = false;
    Unit* target = FindChannelStopTarget(ai, isArcaneFlurry);
    if (!target)
        return false;
    PowerUpCandidate cand{};
    uint32 spellId = 0;
    SpellEntry const* spellInfo = nullptr;
    float maxRange = 0.0f;
    return SelectPowerUpStopSpell(ai, target, isArcaneFlurry, cand, spellId, spellInfo, maxRange);
}

bool TempestKeepPowerUpStopTrigger::IsActive() { return TempestKeepTrash::NeedsPowerUpStop(ai); }
bool TempestKeepPowerUpStopAction::isUseful() { return TempestKeepTrash::NeedsPowerUpStop(ai); }
bool TempestKeepPowerUpStopAction::isPossible() { return bot && bot->IsAlive(); }

bool TempestKeepPowerUpStopAction::Execute(Event&)
{
    bool isArcaneFlurry = false;
    Unit* target = FindChannelStopTarget(ai, isArcaneFlurry);
    if (!target)
        return false;

    PowerUpCandidate cand{};
    uint32 spellId = 0;
    SpellEntry const* spellInfo = nullptr;
    float maxRange = 0.0f;
    if (!SelectPowerUpStopSpell(ai, target, isArcaneFlurry, cand, spellId, spellInfo, maxRange))
        return false;

    char const* traceScope = isArcaneFlurry ? "tk_arcane_flurry_stop" : "tk_power_up_stop";
    if (!cand.petTarget)
    {
        float const dist = bot->GetDistance(target);
        bool const los = bot->IsWithinLOSInMap(target, true);
        if (!los || dist > maxRange)
        {
            if (!ai->CanMove())
                return false;
            float destX = target->GetPositionX();
            float destY = target->GetPositionY();
            float destZ = target->GetPositionZ();
            if (isArcaneFlurry && maxRange > P::CENTURION_FLURRY_RADIUS && los && dist > maxRange)
            {
                float const standDist = std::max(P::CENTURION_FLURRY_RADIUS + 2.0f, maxRange - 2.0f);
                float const dx = bot->GetPositionX() - destX;
                float const dy = bot->GetPositionY() - destY;
                float const d2 = std::hypot(dx, dy);
                if (d2 > standDist)
                {
                    float const px = destX + (dx / d2) * standDist;
                    float const py = destY + (dy / d2) * standDist;
                    float const gz = bot->GetMap()->GetHeight(px, py, bot->GetPositionZ() + 2.0f);
                    float const pz = (std::isfinite(gz) && gz > INVALID_HEIGHT) ? gz : bot->GetPositionZ();
                    destX = px;
                    destY = py;
                    destZ = pz;
                }
            }
            bool moved = MoveTo(target->GetMapId(), destX, destY, destZ, false, false, false, true);
            if (!moved)
            {
                bot->GetMotionMaster()->MovePoint(bot->GetMapId(), destX, destY, destZ, FORCED_MOVEMENT_RUN, true);
            }
            GroupBotTrace::LogReason(ai, traceScope, isArcaneFlurry ? "approaching_centurion" : "approaching_smith", target,
                "spell=" + std::string(cand.name) + ";dist=" + std::to_string(dist) + ";los=" + std::to_string(los ? 1 : 0));
            SetDuration(sPlayerbotAIConfig.reactDelay);
            return true;
        }

        if (GetSpellCastTime(spellInfo, bot) > 0 && sServerFacade.isMoving(bot))
            ai->StopMoving();
        if (!sServerFacade.IsInFront(bot, target, sPlayerbotAIConfig.sightDistance, CAST_ANGLE_IN_FRONT))
            sServerFacade.SetFacingTo(bot, target);
    }

    if (bot->IsNonMeleeSpellCasted(false) && !IsAlreadyCastingStopSpellOn(bot, target))
        bot->InterruptNonMeleeSpells(false);

    bool cast = false;
    if (cand.destTarget)
        cast = ai->CastSpell(spellId, target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());
    else if (cand.petTarget)
        cast = ai->CastSpell(spellId, bot);
    else
        cast = ai->CastSpell(spellId, target);

    if (cast)
        GroupBotTrace::LogReason(ai, traceScope, (std::string("cast_") + cand.name).c_str(), target);

    SetDuration(sPlayerbotAIConfig.reactDelay);
    return cast;
}

namespace
{
    Unit* FindTankWallTarget(Player* bot, bool& outBossActive)
    {
        outBossActive = false;
        Unit* best = nullptr;
        float bestDist = 0.0f;
        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, 30.0f);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, 30.0f);
        for (Unit* unit : nearby)
        {
            if (!unit || !unit->IsInWorld() || !unit->IsAlive() || !unit->IsCreature() ||
                unit->GetMap() != bot->GetMap())
                continue;
            if (IsBossUnit(unit) && unit->IsInCombat())
            {
                outBossActive = true;
                continue;
            }
            if (!unit->IsInCombat() || !bot->CanAttack(unit) || unit->GetVictim() != bot)
                continue;
            uint32 const entry = unit->GetEntry();
            if (entry != P::NPC_TEMPEST_SMITH && !P::IsCrystalcoreGolem(entry))
                continue;
            float const d = bot->GetDistance(unit);
            if (!best || d < bestDist)
            {
                best = unit;
                bestDist = d;
            }
        }
        return best;
    }

    bool ProbeWallDirection(Player* bot, float angle, float maxProbe, bool checkCrucibleRim, bool indoor,
                            std::vector<Unit*> const& oocHostiles,
                            float& outX, float& outY, float& outZ, float& outTravel, float& outDistToWall, bool& outHitWall,
                            float minShift = P::TANK_WALL_MIN_SHIFT)
    {
        float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
        float const dx = std::cos(angle), dy = std::sin(angle);
        float lastGoodD = 0.0f;
        float lastGoodZ = bz;
        outHitWall = false;

        for (float d = 2.0f; d <= maxProbe; d += 2.0f)
        {
            float const px = bx + dx * d;
            float const py = by + dy * d;
            if (checkCrucibleRim && std::hypot(px - P::CRUCIBLE_CENTER_X, py - P::CRUCIBLE_CENTER_Y) > 125.0f)
            {
                outHitWall = true;
                break;
            }
            float const pz = bot->GetMap()->GetHeight(px, py, bz + 4.0f);
            if (!std::isfinite(pz) || pz <= INVALID_HEIGHT || std::fabs(pz - bz) > 2.5f)
            {
                outHitWall = true;
                break;
            }
            if (indoor && bot->GetTerrain()->IsOutdoors(px, py, pz))
            {
                outHitWall = true;
                break;
            }
            if (!bot->IsWithinLOS(px, py, pz + 1.0f, true))
            {
                outHitWall = true;
                break;
            }
            if (TooCloseToOocHostile(bot, oocHostiles, px, py, pz))
                break;
            lastGoodD = d;
            lastGoodZ = pz;
        }

        outDistToWall = outHitWall ? (lastGoodD + 2.0f) : maxProbe;
        float const safeD = lastGoodD - (outHitWall ? P::TANK_WALL_BACKOFF : 0.0f);
        if (safeD < minShift)
            return false;

        float const x = bx + dx * safeD;
        float const y = by + dy * safeD;
        float const gz = bot->GetMap()->GetHeight(x, y, lastGoodZ + 2.0f);
        float const z = (std::isfinite(gz) && gz > INVALID_HEIGHT && std::fabs(gz - lastGoodZ) <= 2.5f) ? gz : lastGoodZ;
        if (indoor && bot->GetTerrain()->IsOutdoors(x, y, z))
            return false;
        if (TooCloseToOocHostile(bot, oocHostiles, x, y, z))
            return false;

        float travel = 0.0f;
        bool const roomWall = P::InVoidReaverTrashRoom(bx, by, bz);
        if (!LegValid(bot, x, y, z, travel, P::TANK_WALL_MAX_PULL, roomWall ? &oocHostiles : nullptr))
            return false;

        outX = x;
        outY = y;
        outZ = z;
        outTravel = travel;
        outDistToWall = outHitWall ? (lastGoodD + 2.0f) : maxProbe;
        return true;
    }

    bool SelectTankWallDestination(PlayerbotAI* ai, Unit*& outTarget,
                                   float& outX, float& outY, float& outZ, float& outTravel)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot) return false;

        bool bossActive = false;
        bool const tank = PlayerbotAI::IsTank(bot);
        if (!tank && (TempestKeepTrash::IsMindControlPriest(ai) || bot->IsNonMeleeSpellCasted(false)))
            return false;
        Unit* devastator = nullptr;
        bool actualSmith = false, hasRainCaster = false;
        auto hazards = Hazards(ai, nullptr, nullptr, &hasRainCaster, &devastator, &actualSmith);
        if (devastator)
        {
            // Tanks must finish their pickup before moving the pack to the wall.
            outTarget = tank ? FindTankWallTarget(bot, bossActive) : devastator;
            if (!outTarget || bossActive) return false;
            FilterWallHazards(hazards, true);
            auto const spins = SpinHazards(ai, tank, nullptr);
            hazards.insert(hazards.end(), spins.begin(), spins.end());
            auto const zones = RainOfFireZones(ai);
            float const spread = P::SpreadRadius(actualSmith, hasRainCaster);
            auto const allies = spread > 0.0f ? AllyHazards(ai, false) : std::vector<Player*>();
            auto const ooc = CollectOocHostiles(bot);
            bool healer = false;
            Unit* anchor = tank ? nullptr : JobAnchor(ai, healer);
            if (!tank && !anchor) anchor = devastator;
            bool const indoor = !bot->GetTerrain()->IsOutdoors(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
            bool found = false;
            for (int step = 0; step < 12; ++step)
            {
                float x = 0, y = 0, z = 0, travel = 0, dist = 0;
                bool hit = false;
                bool const valid = ProbeWallDirection(bot, step * M_PI_F / 6.0f, 18.0f, false, indoor,
                    ooc, x, y, z, travel, dist, hit, 1.5f);
                // Already beside a boundary; don't shuffle to a different wall.
                if (hit && dist <= 4.0f) return false;
                if (!valid || !hit || (found && travel >= outTravel)) continue;
                if (anchor)
                {
                    float const distance = anchor->GetDistance(x, y, z);
                    bool const inReach = healer || ai->IsRanged(bot)
                        ? P::JobInReach(healer, distance)
                        : distance <= std::max(4.0f, anchor->GetCombatReach() + bot->GetCombatReach());
                    if (!inReach || !anchor->IsWithinLOS(x, y, z + 1.0f, true)) continue;
                }
                if (P::NeedsMove(ClearanceFrom(hazards, allies, x, y, z, spread, &zones, healer))) continue;
                outX = x; outY = y; outZ = z; outTravel = travel;
                found = true;
            }
            return found;
        }
        if (!tank) return false;
        outTarget = FindTankWallTarget(bot, bossActive);
        if (bossActive || !outTarget)
            return false;

        float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
        bool const indoor = !bot->GetTerrain()->IsOutdoors(bx, by, bz);
        bool const inCrucible = IsInCrucible(bx, by, bz);

        if (inCrucible)
        {
            float const rCenter = std::hypot(bx - P::CRUCIBLE_CENTER_X, by - P::CRUCIBLE_CENTER_Y);
            if (rCenter >= 118.0f)
                return false;
            std::vector<Unit*> const oocHostiles = CollectOocHostiles(bot);
            float const outwardAngle = (rCenter > 1.0f)
                ? std::atan2(by - P::CRUCIBLE_CENTER_Y, bx - P::CRUCIBLE_CENTER_X)
                : bot->GetOrientation();
            for (float offset : { 0.0f, 0.35f, -0.35f, 0.7f, -0.7f })
            {
                float distToWall = 0.0f;
                bool hitWall = false;
                if (ProbeWallDirection(bot, outwardAngle + offset, P::TANK_WALL_STEP, true, indoor, oocHostiles,
                    outX, outY, outZ, outTravel, distToWall, hitWall))
                    return true;
            }
            return false;
        }

        // Outside The Crucible (corridors): drag to the nearest reachable wall.
        std::vector<Unit*> const oocHostiles = CollectOocHostiles(bot);
        bool found = false;
        float bestWallDist = 1000.0f;
        for (int step = 0; step < 8; ++step)
        {
            float const angle = step * M_PI_F / 4.0f;
            float cx = 0.0f, cy = 0.0f, cz = 0.0f, ctravel = 0.0f, cwallDist = 0.0f;
            bool hitWall = false;
            if (!ProbeWallDirection(bot, angle, 16.0f, false, indoor, oocHostiles, cx, cy, cz, ctravel, cwallDist, hitWall))
                continue;
            if (!hitWall)
                continue;
            if (!found || cwallDist < bestWallDist)
            {
                found = true;
                bestWallDist = cwallDist;
                outX = cx; outY = cy; outZ = cz; outTravel = ctravel;
            }
        }
        return found;
    }
}

bool TempestKeepTrash::NeedsTankWallMove(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || !bot->IsInCombat() || !bot->GetGroup() ||
        bot->GetMapId() != P::MAP_THE_EYE)
        return false;
    if (bot->hasUnitState(UNIT_STAT_CAN_NOT_MOVE) || LegActive(ai))
        return false;

    uint32 const now = WorldTimer::getMSTime();
    SpacingState state = GetState(ai);
    if (state.lastWallMove && WorldTimer::getMSTimeDiff(state.lastWallMove, now) < P::TANK_WALL_RECHECK_MS)
        return false;

    Unit* target = nullptr;
    float x = 0.0f, y = 0.0f, z = 0.0f, travel = 0.0f;
    if (!SelectTankWallDestination(ai, target, x, y, z, travel))
    {
        state.lastWallMove = now;
        SetState(ai, state);
        return false;
    }
    return true;
}

bool TempestKeepTrash::MoveTankToWall(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot) return false;

    Unit* target = nullptr;
    float x = 0.0f, y = 0.0f, z = 0.0f, travel = 0.0f;
    uint32 const now = WorldTimer::getMSTime();
    SpacingState state = GetState(ai);
    state.lastWallMove = now;
    if (!SelectTankWallDestination(ai, target, x, y, z, travel))
    {
        SetState(ai, state);
        return false;
    }

    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
    state.legUntil = now + P::LegMs(travel);
    state.x = x; state.y = y; state.z = z;
    SetState(ai, state);

    GroupBotTrace::LogReason(ai, "tk_tank_wall", "moved_to_wall", target,
        "travel=" + std::to_string(travel) +
        ";r_center=" + std::to_string(std::hypot(x - P::CRUCIBLE_CENTER_X, y - P::CRUCIBLE_CENTER_Y)) +
        ";tank=" + std::to_string(PlayerbotAI::IsTank(bot) ? 1 : 0));
    return true;
}

bool TempestKeepTankWallTrigger::IsActive() { return TempestKeepTrash::NeedsTankWallMove(ai); }
bool TempestKeepTankWallAction::isUseful() { return TempestKeepTrash::NeedsTankWallMove(ai); }
bool TempestKeepTankWallAction::isPossible() { return ai && ai->CanMove(); }
bool TempestKeepTankWallAction::Execute(Event&)
{
    bool const moved = TempestKeepTrash::MoveTankToWall(ai);
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    return moved;
}

// Before 2026-11-24 (second pass) the exemption started with the first second of combat:
// bool TempestKeepTrash::IsSwarmCasterThreatExempt(PlayerbotAI* ai, Unit* target)
// {
//     Player* bot = ai ? ai->GetBot() : nullptr;
//     return bot && target && bot->GetMapId() == P::MAP_THE_EYE &&
//         P::IsSwarmCasterAdd(target->GetEntry());
// }
bool TempestKeepTrash::IsSwarmCasterThreatExempt(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !target || bot->GetMapId() != P::MAP_THE_EYE || !P::IsSwarmCasterAdd(target->GetEntry()))
        return false;
    // Opener: the normal threat rules apply until the tanks have had SWARM_OPENER_HOLD_S
    // of Consecration / Swipe on the pack; afterwards a loose 22-26k caster is burned.
    time_t const start = ai->GetAiObjectContext()->GetValue<time_t>("combat start time")->Get();
    return start > 0 && P::SwarmThreatExempt(long(time(nullptr) - start));
}

bool TempestKeepTrash::IsPhoenixHawkThreatExempt(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !target || bot->GetMapId() != P::MAP_THE_EYE || target->GetEntry() != P::NPC_PHOENIX_HAWK)
        return false;
    time_t const start = ai->GetAiObjectContext()->GetValue<time_t>("combat start time")->Get();
    return start > 0 && P::IsPhoenixHawkThreatExempt(bot->GetMapId(), target->GetEntry(), long(time(nullptr) - start));
}

Unit* TempestKeepTrash::SelectTrashPriorityTarget(PlayerbotAI* ai, bool aoe)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->IsInCombat() ||
        bot->GetMapId() != P::MAP_THE_EYE || PlayerbotAI::IsTank(bot))
        return nullptr;

    std::list<ObjectGuid> const attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    if (attackers.empty())
        return nullptr;

    std::vector<Unit*> candidates;
    bool hasHighPriority = false;
    for (ObjectGuid const& guid : attackers)
    {
        Unit* u = ai->GetUnit(guid);
        if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature() ||
            u->GetMap() != bot->GetMap() || !bot->CanAttack(u) || u->IsControlledByPlayer() ||
            u->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE))
            continue;
        if (IsBossUnit(u))
            return nullptr;
        if (!bot->IsWithinDistInMap(u, sPlayerbotAIConfig.sightDistance, false))
            continue;
        if (IsGroupCcTarget(ai, u) ||
            PossibleAttackTargetsValue::HasBreakableCC(u, bot) ||
            PossibleAttackTargetsValue::HasUnBreakableCC(u, bot) ||
            IsSmithClaimedForMindControl(ai, u))
            continue;
        if (P::KillPriority(u->GetEntry()) >= 3)
            hasHighPriority = true;
        candidates.push_back(u);
    }

    if (!hasHighPriority || candidates.empty())
        return nullptr;

    Group* group = bot->GetGroup();
    Player* tank = ThreatStrategy::GetGroupTank(ai);
    bool const tankReady = tank && tank->IsAlive() && !tank->IsStunned() &&
        !sServerFacade.IsFeared(tank) && !sServerFacade.IsCharmed(tank);

    auto hasAnyTankThreat = [&](Unit* u) -> bool
    {
        if (!group)
            return false;
        ThreatManager& tm = sServerFacade.GetThreatManager(u);
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->getSource();
            if (m && m->IsAlive() && PlayerbotAI::IsTank(m) && tm.getThreat(m) > 0.0f)
                return true;
        }
        return false;
    };

    auto hittingHealer = [&](Unit* u) -> bool
    {
        Unit* v = u->GetVictim();
        Player* vp = v ? v->GetBeneficiaryPlayer() : nullptr;
        return vp && vp->IsAlive() && group && vp->GetGroup() == group && PlayerbotAI::IsHeal(vp);
    };

    std::vector<Unit*> safe;
    safe.reserve(candidates.size());
    for (Unit* u : candidates)
    {
        if (P::IsSwarmCasterAdd(u->GetEntry()) || !tankReady ||
            hasAnyTankThreat(u) || hittingHealer(u))
        {
            safe.push_back(u);
        }
    }
    if (safe.empty())
        return nullptr;

    Unit* best = nullptr;
    bool bestLos = false;
    uint32 bestNeighbors = 0;
    uint8 bestPrio = 0;
    uint32 bestHealth = 0;
    float bestDist = 0.0f;

    for (Unit* u : safe)
    {
        bool const los = bot->IsWithinLOSInMap(u, true);
        uint32 neighbors = 0;
        if (aoe)
        {
            for (Unit* other : candidates)
                if (u->GetDistance(other) <= 12.0f)
                    ++neighbors;
            if (neighbors < 3)
                neighbors = 0;
        }
        uint8 const prio = P::KillPriority(u->GetEntry());
        uint32 const hp = u->GetHealth();
        float const dist = bot->GetDistance(u);

        bool better = false;
        if (!best)
            better = true;
        else if (los != bestLos)
            better = los;
        else if (aoe && neighbors != bestNeighbors)
            better = neighbors > bestNeighbors;
        else if (prio != bestPrio)
            better = prio > bestPrio;
        else if (hp != bestHealth)
            better = aoe ? (hp > bestHealth) : (hp < bestHealth);
        else
            better = dist < bestDist;

        if (better)
        {
            best = u;
            bestLos = los;
            bestNeighbors = neighbors;
            bestPrio = prio;
            bestHealth = hp;
            bestDist = dist;
        }
    }

    return best;
}

namespace
{
    bool HatchlingTankVictim(Unit* hatchling, Group* group)
    {
        auto* victim = hatchling ? dynamic_cast<Player*>(hatchling->GetVictim()) : nullptr;
        return victim && victim->IsAlive() && victim->GetGroup() == group && PlayerbotAI::IsTank(victim);
    }

    struct HatchlingPickupCast
    {
        Unit* target = nullptr;
        Unit* recipient = nullptr;
        char const* spell = nullptr;
        int rank = 0;
        bool taunt = false;
    };

    bool CanAttemptHatchlingPickup(PlayerbotAI* ai)
    {
        Player* tank = ai->GetBot();
        return tank->GetMapId() == P::MAP_THE_EYE && tank->IsAlive() && tank->IsInCombat() &&
            tank->GetGroup() && PlayerbotAI::IsTank(tank) && ai->CanMove() &&
            !tank->IsMoving() && !tank->IsNonMeleeSpellCasted(false) && !TempestKeepTrash::LegActive(ai);
    }

    HatchlingPickupCast HatchlingCastFor(PlayerbotAI* ai, Unit* hatchling, Player* victim, uint32 now)
    {
        if (!CanAttemptHatchlingPickup(ai)) return {};
        Player* tank = ai->GetBot();
        if (!tank->IsWithinDistInMap(hatchling, P::HATCHLING_PICKUP_RANGE) || !tank->IsWithinLOSInMap(hatchling) ||
            !tank->CanAttack(hatchling) || PossibleAttackTargetsValue::HasBreakableCC(hatchling, tank) ||
            PossibleAttackTargetsValue::HasUnBreakableCC(hatchling, tank) || IsPullCcApplied(ai, hatchling) ||
            RaidTankPool::IsPoolCcBlockedForRescue(ai, hatchling))
            return {};

        SpacingState const state = GetState(ai);
        uint32 const elapsed = now - state.hatchlingAttemptAt;
        if (state.hatchlingPending && elapsed < P::HATCHLING_VERIFY_MS) return {};
        bool const retry = state.hatchlingPickup == hatchling->GetObjectGuid() && elapsed < P::HATCHLING_RETRY_MS;
        if (retry && !state.hatchlingUsedTaunt) return {};

        Unit* assignment = RaidTankPool::GetAssignedTarget(ai);
        bool otherDuty = assignment && assignment != hatchling;
        bool holdingPosition = !otherDuty ||
            (assignment->GetVictim() == tank && tank->CanReachWithMeleeAttack(assignment));
        for (Unit* attacker : tank->getAttackers())
            if (attacker != hatchling && attacker->IsAlive() && attacker->GetVictim() == tank)
            {
                otherDuty = true;
                holdingPosition = holdingPosition && tank->CanReachWithMeleeAttack(attacker);
            }

        char const* taunt = nullptr;
        Unit* recipient = hatchling;
        switch (tank->getClass())
        {
            case CLASS_DRUID: taunt = "growl"; break;
            case CLASS_WARRIOR: taunt = "taunt"; break;
            case CLASS_PALADIN:
                // Righteous Defense chooses from the friendly target's attackers.
                // Use it only when the intended hatchling is the sole attacker.
                if (victim->getAttackers().size() == 1)
                {
                    taunt = "righteous defense";
                    recipient = victim;
                }
                break;
        }
        if (!retry && taunt && P::HatchlingPickupRank(assignment == hatchling, otherDuty, holdingPosition, true, false) &&
            ai->CanCastSpell(taunt, recipient, 0))
            return {hatchling, recipient, taunt, P::HatchlingPickupRank(assignment == hatchling, otherDuty, holdingPosition, true, false), true};

        if (otherDuty) return {};
        auto opener = [&](char const* spell) -> HatchlingPickupCast
        {
            if (!ai->CanCastSpell(spell, hatchling, 0)) return {};
            return {hatchling, hatchling, spell, P::HatchlingPickupRank(assignment == hatchling, false, true, false, true), false};
        };
        HatchlingPickupCast cast;
        switch (tank->getClass())
        {
            case CLASS_DRUID:
                cast = opener("mangle (bear)");
                return cast.spell ? cast : opener("faerie fire (feral)");
            case CLASS_WARRIOR:
                cast = opener("shield slam");
                return cast.spell ? cast : opener("revenge");
            case CLASS_PALADIN:
                cast = opener("judgement");
                return cast.spell ? cast : opener("holy shock");
            default: return {};
        }
    }

    HatchlingPickupCast ChooseHatchlingPickup(PlayerbotAI* ai)
    {
        if (!CanAttemptHatchlingPickup(ai)) return {};
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        uint32 const now = WorldTimer::getMSTime();
        HatchlingPickupCast best;
        float bestHealth = 101.0f;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* victim = ref->getSource();
            if (!victim || !victim->IsAlive() || victim->GetMap() != bot->GetMap() || PlayerbotAI::IsTank(victim)) continue;
            for (Unit* hatchling : victim->getAttackers())
            {
                if (hatchling->GetEntry() != P::NPC_PHOENIX_HAWK_HATCHLING || !hatchling->IsAlive() ||
                    !hatchling->IsInCombat() || hatchling->GetVictim() != victim) continue;
                HatchlingPickupCast const own = HatchlingCastFor(ai, hatchling, victim, now);
                if (!own.spell) continue;
                bool elected = true;
                for (GroupReference* tankRef = group->GetFirstMember(); tankRef; tankRef = tankRef->next())
                {
                    Player* tank = tankRef->getSource();
                    if (!tank || tank == bot || tank->GetMap() != bot->GetMap() || tank->isRealPlayer()) continue;
                    PlayerbotAI* other = tank->GetPlayerbotAI();
                    if (!other || !other->HasStrategy("dungeon", BotState::BOT_STATE_COMBAT)) continue;
                    auto const state = GetState(other);
                    if (state.hatchlingPending && state.hatchlingPickup == hatchling->GetObjectGuid() &&
                        now - state.hatchlingAttemptAt < P::HATCHLING_VERIFY_MS)
                    {
                        elected = false;
                        break;
                    }
                    auto const candidate = HatchlingCastFor(other, hatchling, victim, now);
                    if (!candidate.spell) continue;
                    float const distance = tank->GetDistance(hatchling);
                    float const ownDistance = bot->GetDistance(hatchling);
                    if (candidate.rank > own.rank || (candidate.rank == own.rank &&
                        (distance < ownDistance || (distance == ownDistance && tank->GetObjectGuid() < bot->GetObjectGuid()))))
                    {
                        elected = false;
                        break;
                    }
                }
                float const health = victim->GetHealthPercent();
                if (elected && (!best.target || health < bestHealth ||
                    (health == bestHealth && hatchling->GetObjectGuid() < best.target->GetObjectGuid())))
                {
                    best = own;
                    bestHealth = health;
                }
            }
        }
        return best;
    }
}

bool TempestKeepHatchlingPickupTrigger::IsActive()
{
    if (bot->GetMapId() != P::MAP_THE_EYE || !PlayerbotAI::IsTank(bot) || !bot->GetGroup()) return false;
    SpacingState state = GetState(ai);
    if (state.hatchlingPending)
    {
        Unit* hatchling = ai->GetUnit(state.hatchlingPickup);
        auto const status = P::HatchlingPickupStatus(WorldTimer::getMSTime() - state.hatchlingAttemptAt,
            HatchlingTankVictim(hatchling, bot->GetGroup()));
        if (status == P::PickupStatus::Pending) return false;
        GroupBotTrace::LogReason(ai, "tk_hatchling_pickup", status == P::PickupStatus::Confirmed ?
            "pickup_confirmed" : "pickup_not_confirmed", hatchling);
        state.hatchlingPending = false;
        SetState(ai, state);
    }
    return ChooseHatchlingPickup(ai).spell != nullptr;
}

bool TempestKeepHatchlingPickupAction::Execute(Event&)
{
    auto const pickup = ChooseHatchlingPickup(ai);
    if (!pickup.spell) return false;
    bool const cast = ai->CastSpell(pickup.spell, pickup.recipient);
    SpacingState state = GetState(ai);
    state.hatchlingPickup = pickup.target->GetObjectGuid();
    state.hatchlingAttemptAt = WorldTimer::getMSTime();
    state.hatchlingUsedTaunt = pickup.taunt;
    state.hatchlingPending = cast;
    SetState(ai, state);
    GroupBotTrace::LogReason(ai, "tk_hatchling_pickup", cast ?
        (pickup.taunt ? "taunt_attempt" : "threat_attempt") : "cast_rejected", pickup.target,
        std::string("spell=") + pickup.spell);
    return cast;
}
