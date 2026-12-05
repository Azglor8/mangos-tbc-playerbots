#include "playerbot/playerbot.h"
#include "playerbot/ServerFacade.h"
#include "OutlandWorldBossHelpers.h"
#include "KarazhanDungeonHelpers.h"
#include "HealCoordination.h"
#include "RaidMisdirectionPolicy.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/GroupBotTrace.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Movement/MoveSpline.h"
#include "Spells/Spell.h"
#include "Spells/SpellAuras.h"
#include "Spells/SpellMgr.h"
#include "Entities/Corpse.h"
#include <mutex>
#include <unordered_map>

using namespace ai;
using namespace ai::OutlandWorldBoss;

// ---------------------------------------------------------------------------
// Doomwalker (17711) and Doom Lord Kazzak (18728), map 530. Mechanics verified
// 2026-10-26 against boss_doomwalker.cpp / boss_doomlord_kazzak.cpp, spell lists
// 1771101 / 1872801, spell_template and the TBC SpellRadius/SpellDuration DBCs.
// ---------------------------------------------------------------------------
namespace
{
    constexpr float ENCOUNTER_RANGE = 250.0f;   // Mark of Death run-outs stay ~113 yd away
    constexpr float SCAN_RANGE = 150.0f;

    bool Living(Player* bot, Player* member)
    {
        return member && member->IsInWorld() && member->IsAlive() && member->GetMapId() == bot->GetMapId() &&
            !member->IsBeingTeleported();
    }

    bool NearSpawn(WorldObject const* at)
    {
        if (!at || at->GetMapId() != MAP_OUTLAND) return false;
        float const x = at->GetPositionX(), y = at->GetPositionY();
        return std::hypot(x - DOOMWALKER_SPAWN_X, y - DOOMWALKER_SPAWN_Y) < SPAWN_SCAN_RANGE ||
            std::hypot(x - KAZZAK_SPAWN_X, y - KAZZAK_SPAWN_Y) < SPAWN_SCAN_RANGE;
    }

    class WorldBossCheck
    {
    public:
        explicit WorldBossCheck(WorldObject const* origin) : origin(origin) {}
        WorldObject const& GetFocusObject() const { return *origin; }
        bool operator()(Unit* unit)
        {
            return unit && (unit->GetEntry() == NPC_DOOMWALKER || unit->GetEntry() == NPC_KAZZAK) && unit->IsAlive() &&
                origin->IsWithinDistInMap(unit, SCAN_RANGE);
        }
    private:
        WorldObject const* origin;
    };

    Corpse* InWorldCorpse(Player* bot)
    {
        if (bot->IsAlive()) return nullptr;
        Corpse* corpse = bot->GetCorpse();
        return corpse && corpse->IsInWorld() && corpse->GetMapId() == bot->GetMapId() ? corpse : nullptr;
    }

    // Resolves the stored boss GUID; grid-scans (bot, else corpse) at most once
    // per second and only near the two spawn points, so the thousands of other
    // map-530 bots pay one distance check.
    Unit* ResolveBoss(PlayerbotAI* ai, uint32 entry)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_OUTLAND) return nullptr;
        Corpse* corpse = InWorldCorpse(bot);
        auto value = ai->GetAiObjectContext()->GetValue<WorldBossState>("world boss state");
        WorldBossState state = value->Get();
        auto resolve = [&](ObjectGuid guid) -> Unit*
        {
            Unit* unit = guid ? ai->GetUnit(guid) : nullptr;
            return unit && unit->IsInWorld() && unit->IsAlive() && unit->GetMap() == bot->GetMap() ? unit : nullptr;
        };
        Unit* boss = resolve(entry == NPC_DOOMWALKER ? state.doomwalker : state.kazzak);
        if (boss) return boss;
        if (!NearSpawn(bot) && !NearSpawn(corpse)) return nullptr;
        uint32 const now = WorldTimer::getMSTime();
        if (state.scanned && WorldTimer::getMSTimeDiff(state.scanned, now) < 1000) return nullptr;
        std::list<Unit*> units;
        for (WorldObject const* origin : { static_cast<WorldObject const*>(bot), static_cast<WorldObject const*>(corpse) })
        {
            if (!origin || !NearSpawn(origin)) continue;
            WorldBossCheck check(origin);
            MaNGOS::UnitListSearcher<WorldBossCheck> searcher(units, check);
            Cell::VisitAllObjects(origin, searcher, SCAN_RANGE);
        }
        for (Unit* unit : units)
            (unit->GetEntry() == NPC_DOOMWALKER ? state.doomwalker : state.kazzak) = unit->GetObjectGuid();
        state.scanned = now;
        value->Set(state);
        return resolve(entry == NPC_DOOMWALKER ? state.doomwalker : state.kazzak);
    }

    WorldBossEncounter Fill(PlayerbotAI* ai, uint32 entry)
    {
        WorldBossEncounter fight;
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || !bot->IsAlive()) return fight;
        Unit* boss = ResolveBoss(ai, entry);
        if (!boss || !boss->IsInCombat() || sServerFacade.GetDistance2d(bot, boss) > ENCOUNTER_RANGE ||
            !IsGroupEngagedAoeTarget(ai, boss)) return fight;
        fight.active = true;
        fight.boss = boss;
        fight.entry = entry;
        if (entry == NPC_DOOMWALKER && boss->HasAura(SPELL_OVERRUN))
        {
            fight.overrun = true;
            // JustSummoned: MovePoint(POINT_OVERRUN) toward the Overrun Target; the
            // spline end is exactly where the run (and its 10 yd damage) stops.
            if (boss->movespline && !boss->movespline->Finalized())
            {
                auto const dest = boss->movespline->FinalDestination();
                fight.charging = true;
                fight.chargeX = dest.x;
                fight.chargeY = dest.y;
            }
        }
        return fight;
    }

    WorldBossState GetState(PlayerbotAI* ai) { return ai->GetAiObjectContext()->GetValue<WorldBossState>("world boss state")->Get(); }

    bool Reservation(Player* member, WorldBossState& state)
    {
        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        if (!memberAi) return false;
        state = memberAi->GetAiObjectContext()->GetValue<WorldBossState>("world boss state")->Get();
        return state.moveReserved && sServerFacade.isMoving(member) &&
            WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 8000;
    }

    float Distance3d(Unit* unit, float x, float y, float z)
    {
        float const dx = unit->GetPositionX() - x, dy = unit->GetPositionY() - y, dz = unit->GetPositionZ() - z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    // Closest other living group member (centre distance, the chain-jump and
    // explosion metric), judged by a moving neighbour's reserved destination.
    float Clearance(PlayerbotAI* ai, float x, float y, float z, bool pets)
    {
        Player* bot = ai->GetBot();
        float clearance = 60.0f;
        Group* group = bot->GetGroup();
        if (!group) return clearance;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member == bot || !Living(bot, member)) continue;
            float distance = Distance3d(member, x, y, z);
            WorldBossState reservation;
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

    // Kazzak sits among Throne of Kil'jaeden demons: never step into an unpulled aggro radius.
    bool UnpulledNear(PlayerbotAI* ai, Unit* boss, float x, float y)
    {
        Player* bot = ai->GetBot();
        std::list<ObjectGuid> const units = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get();
        for (ObjectGuid const& guid : units)
        {
            Unit* unit = ai->GetUnit(guid);
            if (!unit || unit == boss || !unit->IsCreature() || !unit->IsAlive() || unit->IsInCombat() || unit->GetVictim())
                continue;
            Creature* creature = static_cast<Creature*>(unit);
            if (creature->IsPet() || creature->IsTotem() || creature->HasCharmer() || !creature->CanAttackOnSight(bot)) continue;
            if (sServerFacade.GetDistance2d(unit, x, y) < unit->GetAttackDistance(bot) + 5.0f) return true;
        }
        return false;
    }

    // Before (2026-10-26 first Kazzak pull): every spot had to be within 8 yd of the
    // bot's own height and in the bot's line of sight. Kazzak stands at z 310 on the
    // Throne hill; ranged bots on the slope (z ~298) rejected every ring spot
    // (195 no_safe_spot in one pull):
    //     z = bot->GetPositionZ(); ...; if (fabs(z - bot->GetPositionZ()) > 8.0f) return false;
    //     if (!bot->IsWithinLOS(x, y, z + 1.0f, true)) return false;
    // Spread spots (`spread`) are now judged against the boss's height and need only
    // boss line of sight (the path planner walks the slope). Escapes keep the bot
    // height and a straight, visible run.
    bool ValidSpot(PlayerbotAI* ai, Unit* boss, float x, float y, float& z, bool spread)
    {
        Player* bot = ai->GetBot();
        float const refZ = spread && boss ? boss->GetPositionZ() : bot->GetPositionZ();
        z = refZ;
        bot->UpdateAllowedPositionZ(x, y, z);
        if (!std::isfinite(z)) return false;
        // Spread: near the boss's height, or (local unsettled separation) near the bot's.
        bool const doomwalkerSpread = spread && boss && boss->GetEntry() == NPC_DOOMWALKER;
        bool const height = doomwalkerSpread ? std::fabs(z - refZ) <= 4.5f :
            spread ? std::fabs(z - refZ) <= 12.0f || std::fabs(z - bot->GetPositionZ()) <= 8.0f :
            std::fabs(z - refZ) <= 8.0f;
        if (!height) return false;
        if (!spread && !bot->IsWithinLOS(x, y, z + 1.0f, true)) return false;
        if (spread && boss && !boss->IsWithinLOS(x, y, z + 1.0f, true)) return false;
        return !UnpulledNear(ai, boss, x, y);
    }

    bool Settled(WorldBossEncounter const& fight, Player* mainTank)
    {
        return mainTank && !fight.overrun && fight.boss->GetVictim() == mainTank &&
            sServerFacade.GetDistance2d(mainTank, fight.boss) < fight.boss->GetCombatReach() + 8.0f;
    }

    float SupportOuter(WorldBossEncounter const& fight)
    {
        // Before (2026-10-27 08:24 pull): DoomwalkerPolicy::SupportOuter (44 yd cap).
        return fight.entry == NPC_DOOMWALKER ? DoomwalkerPolicy::SupportOuterV2(fight.boss->GetCombatReach()) :
            KazzakPolicy::SupportOuter(fight.boss->GetCombatReach());
    }

    bool HealerFar(PlayerbotAI* ai, Player* mainTank)
    {
        Player* bot = ai->GetBot();
        return PlayerbotAI::IsHeal(bot) && mainTank && mainTank != bot &&
            (sServerFacade.GetDistance2d(bot, mainTank) > DoomwalkerPolicy::HEAL_RANGE + 3.0f || !bot->IsWithinLOSInMap(mainTank));
    }

    // Where a dead, marked bot would stand up for the given revive action.
    bool ReviveSpot(Player* bot, std::string const& action, float& x, float& y)
    {
        if (action == "accept resurrect")
            if (Group* group = bot->GetGroup())
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* member = ref->getSource();
                    if (member && member != bot && member->IsInWorld() && bot->isRessurectRequestedBy(member->GetObjectGuid()))
                    {
                        x = member->GetPositionX(); y = member->GetPositionY();
                        return true;
                    }
                }
        if (Corpse* corpse = InWorldCorpse(bot))
        {
            x = corpse->GetPositionX(); y = corpse->GetPositionY();
            return true;
        }
        x = bot->GetPositionX(); y = bot->GetPositionY();
        return true;
    }

    // Kazzak's Shadow Bolt Volley (32963) is TARGET_LOS_SRC: Spell::CheckTarget casts
    // target + its collision height -> Kazzak's feet + the same height. A spot is
    // safe outside 63 yd or with that ray blocked (and blocked 2.5 yd higher, so a
    // small boss step does not open it).
    bool VolleyReaches(Player* bot, Unit* boss, float x, float y, float z)
    {
        float const bx = boss->GetPositionX(), by = boss->GetPositionY(), bz = boss->GetPositionZ();
        float const distance = std::sqrt((x - bx) * (x - bx) + (y - by) * (y - by) + (z - bz) * (z - bz));
        if (distance >= KazzakPolicy::VOLLEY_SAFE) return false;
        float const h = bot->GetCollisionHeight();
        Map* map = bot->GetMap();
        bool const los = map->IsInLineOfSight(x, y, z + h, bx, by, bz + h, true) ||
            map->IsInLineOfSight(x, y, z + h + 2.5f, bx, by, bz + h + 2.5f, true);
        return !KazzakPolicy::VolleySafe(distance, los);
    }

    // Ground for a run-out spot; downhill runs are normal on the Throne hill.
    bool VolleySpot(PlayerbotAI* ai, Unit* boss, float x, float y, float& z, bool avoidPacks)
    {
        Player* bot = ai->GetBot();
        z = std::max(bot->GetPositionZ(), boss->GetPositionZ()) + 2.0f;
        bot->UpdateAllowedPositionZ(x, y, z);
        if (!std::isfinite(z) || std::fabs(z - bot->GetPositionZ()) > 25.0f) return false;
        return !avoidPacks || !UnpulledNear(ai, boss, x, y);
    }

    // Capture Soul goes on at aggro: time_t seconds, so assume one second earlier.
    bool KazzakSinceAggro(Unit* boss, uint32& ms)
    {
        SpellAuraHolder* soul = boss->GetSpellAuraHolder(SPELL_CAPTURE_SOUL);
        if (!soul) return false;
        time_t const nowS = time(nullptr), applied = time_t(soul->GetAuraApplyTime());
        ms = (nowS > applied ? uint32(nowS - applied) * 1000 : 0) + 1000;
        return true;
    }

    // Anchor for the next Enrage: the latest cast seen by this bot or any group
    // bot (a rezzed bot lost its state), else Capture Soul's aggro application.
    bool KazzakEnrageTiming(PlayerbotAI* ai, Unit* boss, bool& up, int32& msUntil)
    {
        Player* bot = ai->GetBot();
        uint32 const now = WorldTimer::getMSTime();
        auto value = ai->GetAiObjectContext()->GetValue<WorldBossState>("world boss state");
        up = false;
        if (SpellAuraHolder* enrage = boss->GetSpellAuraHolder(SPELL_KAZZAK_ENRAGE))
        {
            up = true;
            uint32 const elapsed = uint32(std::max(0, enrage->GetAuraMaxDuration() - enrage->GetAuraDuration()));
            uint32 const cast = now - elapsed;
            WorldBossState state = value->Get();
            if (!state.kazzakEnrageCast || std::abs(int32(cast - state.kazzakEnrageCast)) > 1000)
            {
                state.kazzakEnrageCast = cast;
                value->Set(state);
            }
        }
        uint32 sinceAggro = 0;
        bool const engaged = KazzakSinceAggro(boss, sinceAggro);
        uint32 best = 0;
        bool have = false;
        auto consider = [&](uint32 cast)
        {
            if (!cast) return;
            uint32 const since = now - cast;
            // Ignore a cast from an earlier pull (before this aggro) or a stale state.
            if (since > uint32(10 * MINUTE * IN_MILLISECONDS) || (engaged && since > sinceAggro + 1000)) return;
            if (!have || since < now - best) { best = cast; have = true; }
        };
        consider(value->Get().kazzakEnrageCast);
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || member == bot || !member->IsInWorld() || member->GetMapId() != bot->GetMapId()) continue;
                if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
                    consider(memberAi->GetAiObjectContext()->GetValue<WorldBossState>("world boss state")->Get().kazzakEnrageCast);
            }
        if (have) msUntil = KazzakPolicy::MsUntilEnrage(now - best);
        else if (engaged) msUntil = KazzakPolicy::MsUntilEnrage(sinceAggro);
        else
        {
            msUntil = 0;
            return up;
        }
        return true;
    }

    bool VolleyEvacuee(Player* bot, WorldBossEncounter const& fight)
    {
        return fight.active && fight.entry == NPC_KAZZAK &&
            KazzakPolicy::Evacuates(PlayerbotAI::IsTank(bot), fight.boss->GetVictim() == bot, PlayerbotAI::IsHeal(bot));
    }

    // Where the raid stands, seen from Kazzak. Evacuees fan out along their own bearing, so
    // the Enrage run-out does not swing this; false when the raid surrounds him.
    bool KazzakRaidBearing(PlayerbotAI* ai, Unit* boss, float& bearing)
    {
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        if (!group) return false;
        float sumX = 0.0f, sumY = 0.0f;
        int count = 0;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!Living(bot, member) || PlayerbotAI::IsTank(member)) continue;
            float const dx = member->GetPositionX() - boss->GetPositionX(), dy = member->GetPositionY() - boss->GetPositionY();
            float const distance = std::hypot(dx, dy);
            if (distance < 1.0f || distance > KazzakPolicy::TURN_RAID_RANGE) continue;
            sumX += dx / distance; sumY += dy / distance;
            ++count;
        }
        return KazzakPolicy::RaidBearing(sumX, sumY, count, bearing);
    }

    bool KazzakTurnDue(PlayerbotAI* ai, WorldBossEncounter const& fight)
    {
        Player* bot = ai->GetBot();
        if (!bot->CanReachWithMeleeAttack(fight.boss)) return false;
        WorldBossState const state = GetState(ai);
        uint32 sinceAggro = 0;
        if (!KazzakSinceAggro(fight.boss, sinceAggro) || !KazzakPolicy::TurnAllowed(state.turnTries, sinceAggro)) return false;
        uint32 const now = WorldTimer::getMSTime();
        if (state.noSpotUntil && int32(state.noSpotUntil - now) > 0) return false;
        if (state.lastMove && WorldTimer::getMSTimeDiff(state.lastMove, now) < KazzakPolicy::TURN_RETRY_MS) return false;
        // Before (pull 15:02): the retry re-derived the raid's direction and went back west.
        if (state.turnTries > 0)
            return std::hypot(bot->GetPositionX() - state.turnX, bot->GetPositionY() - state.turnY) > KazzakPolicy::TURN_ARRIVED;
        float raid;
        if (!KazzakRaidBearing(ai, fight.boss, raid)) return false;
        float const bx = fight.boss->GetPositionX(), by = fight.boss->GetPositionY();
        if (!KazzakPolicy::TurnNeeded(std::atan2(bot->GetPositionY() - by, bot->GetPositionX() - bx), raid)) return false;
        // Pull 14:42: he walked out of reach of healers still closing in, and died at +13 s.
        // Pull 15:07: in range was not enough, healers on the slope cannot see the hilltop.
        float const sx = bx + KazzakPolicy::TURN_RADIUS * std::cos(raid + M_PI_F), sy = by + KazzakPolicy::TURN_RADIUS * std::sin(raid + M_PI_F);
        float const sz = fight.boss->GetPositionZ() + bot->GetCollisionHeight();
        int healers = 0, inReach = 0;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!Living(bot, member) || !PlayerbotAI::IsHeal(member)) continue;
                ++healers;
                if (std::hypot(member->GetPositionX() - sx, member->GetPositionY() - sy) <= KazzakPolicy::HEAL_RANGE &&
                    member->IsWithinLOS(sx, sy, sz, true)) ++inReach;
            }
        return KazzakPolicy::HealersInReach(inReach, healers);
    }

    // Straight through him is the shortest way and stays in melee reach, so he turns on the
    // spot instead of following. Side offsets cover the Throne hill's edges and demon packs.
    bool KazzakTurnSpot(PlayerbotAI* ai, Unit* boss, float& x, float& y, float& z)
    {
        WorldBossState const state = GetState(ai);
        if (state.turnTries > 0)
        {
            x = state.turnX; y = state.turnY; z = state.turnZ;
            return true;
        }
        float raid;
        if (!KazzakRaidBearing(ai, boss, raid)) return false;
        for (float radius : { KazzakPolicy::TURN_RADIUS, KazzakPolicy::TURN_RADIUS + 3.0f })
            for (float turn : { 0.0f, 0.35f, -0.35f, 0.7f, -0.7f })
            {
                float const angle = raid + M_PI_F + turn;
                float const sx = boss->GetPositionX() + radius * std::cos(angle), sy = boss->GetPositionY() + radius * std::sin(angle);
                float pz;
                if (!ValidSpot(ai, boss, sx, sy, pz, true)) continue;
                x = sx; y = sy; z = pz;
                return true;
            }
        return false;
    }

    // A spot near the healer's way to the tank from which it can heal, outside Thunderclap.
    // None validating: `reach party member to heal` takes over (noSpotUntil), so it never stands.
    bool KazzakHealerSpot(PlayerbotAI* ai, Unit* boss, Player* tank, float& x, float& y, float& z)
    {
        Player* bot = ai->GetBot();
        float const tx = tank->GetPositionX(), ty = tank->GetPositionY();
        float const base = std::atan2(bot->GetPositionY() - ty, bot->GetPositionX() - tx);
        for (float radius : { KazzakPolicy::HEALER_FOLLOW_SPOT, KazzakPolicy::HEALER_FOLLOW_SPOT - 4.0f, KazzakPolicy::HEALER_FOLLOW_SPOT + 4.0f })
            for (float turn : { 0.0f, 0.4f, -0.4f, 0.8f, -0.8f, 1.2f, -1.2f, 1.6f, -1.6f, 2.0f, -2.0f })
            {
                float const sx = tx + radius * std::cos(base + turn), sy = ty + radius * std::sin(base + turn);
                if (std::hypot(sx - boss->GetPositionX(), sy - boss->GetPositionY()) < KazzakPolicy::SUPPORT_INNER_TRIGGER) continue;
                float pz;
                if (!ValidSpot(ai, boss, sx, sy, pz, true) || !tank->IsWithinLOS(sx, sy, pz + bot->GetCollisionHeight(), true)) continue;
                x = sx; y = sy; z = pz;
                return true;
            }
        return false;
    }

    struct Plan { float x = 0.0f, y = 0.0f, z = 0.0f; char const* kind = ""; bool found = false; };

    // Where a DPS bot spends the volleys, best first:
    //   perch   hit him from there, out of the volley (pure uptime);
    //   cover   out of the volley near him, so the walk back is short;
    //   far     outside the 60 yd ring.
    // Before (2026-11-01 pulls): the 66/72 yd ring and cover round the bot with 24 tries, so a
    // bot found nothing and ran 68 yd unchecked, and a perch was never looked for.
    Plan PlanVolleySpot(PlayerbotAI* ai, Unit* boss)
    {
        Plan plan;
        Player* bot = ai->GetBot();
        float const px = bot->GetPositionX(), py = bot->GetPositionY();
        float const bx = boss->GetPositionX(), by = boss->GetPositionY(), bz = boss->GetPositionZ();
        bool const marked = bot->HasAura(SPELL_MARK_OF_KAZZAK), support = OutlandWorldBoss::Support(ai, bot);
        float const reach = bot->GetCombinedCombatReach(boss, true);
        float const eye = bot->GetCollisionHeight(), bossEye = boss->GetCollisionHeight();
        Map* map = bot->GetMap();
        struct Spot { float x, y, score; };
        auto add = [&](std::vector<Spot>& spots, float x, float y, float extra)
        {
            float const clearance = marked ? Clearance(ai, x, y, bot->GetPositionZ(), true) : 60.0f;
            spots.push_back({ x, y, KazzakPolicy::VolleyScore(std::hypot(x - px, y - py), clearance, marked) - extra });
        };
        auto ring = [&](std::vector<Spot>& spots, float cx, float cy, float radius, int steps, float extra)
        {
            for (int step = 0; step < steps; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / float(steps));
                float const x = cx + radius * std::cos(angle), y = cy + radius * std::sin(angle);
                if (std::hypot(x - bx, y - by) >= KazzakPolicy::SUPPORT_INNER_TRIGGER || !support) add(spots, x, y, extra);
            }
        };
        // The first validating spot of a list, cheapest walk first; LoS is the expensive part.
        auto take = [&](std::vector<Spot>& spots, uint32 tries, bool avoidPacks, char const* kind, auto const& accept)
        {
            std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
            uint32 validated = 0;
            for (Spot const& spot : spots)
            {
                if (++validated > tries) break;
                float z;
                if (!VolleySpot(ai, boss, spot.x, spot.y, z, avoidPacks) || VolleyReaches(bot, boss, spot.x, spot.y, z) || !accept(spot.x, spot.y, z)) continue;
                plan.x = spot.x; plan.y = spot.y; plan.z = z; plan.kind = kind; plan.found = true;
                return true;
            }
            return false;
        };
        std::vector<Spot> perch;
        if (support)
            for (float radius : { KazzakPolicy::SUPPORT_INNER + 0.5f, KazzakPolicy::SUPPORT_INNER + 3.5f, KazzakPolicy::SUPPORT_INNER + 6.5f })
                ring(perch, bx, by, radius, 24, 0.0f);
        else
            for (float radius : { reach - 1.5f, reach - 4.0f })
                ring(perch, bx, by, radius, 24, 0.0f);
        if (take(perch, 36, true, "kazzak_enrage_volley_perch", [&](float x, float y, float z)
            {
                if (support) return map->IsInLineOfSight(x, y, z + eye, bx, by, bz + bossEye, true);
                float const dx = x - bx, dy = y - by, dz = z - bz;
                return std::sqrt(dx * dx + dy * dy + dz * dz) < reach - 0.5f;
            })) return plan;
        // Near him first: melee pay for every yard twice, there and back.
        std::vector<Spot> cover;
        for (float radius : { 19.0f, 22.0f, 25.0f, 28.0f, 32.0f })
            ring(cover, bx, by, radius, 24, std::max(0.0f, radius - reach) * 0.5f);
        for (float radius : { 6.0f, 12.0f, 18.0f, 24.0f })
            ring(cover, px, py, radius, 16, 0.0f);
        auto anywhere = [](float, float, float) { return true; };
        if (take(cover, 60, true, "kazzak_enrage_volley_cover", anywhere)) return plan;
        // Outside the 60 yd ring, fanned around the bot's own bearing from Kazzak.
        float const base = std::atan2(py - by, px - bx);
        std::vector<Spot> outside;
        for (float radius : { KazzakPolicy::VOLLEY_TARGET, KazzakPolicy::VOLLEY_TARGET + 6.0f })
            for (int step = -8; step <= 8; ++step)
                add(outside, bx + radius * std::cos(base + step * 0.2f), by + radius * std::sin(base + step * 0.2f), 0.0f);
        // Second pass accepts a spot near an unpulled demon pack rather than standing in the volleys.
        if (take(outside, 24, true, "kazzak_enrage_volley_out", anywhere) || take(outside, 24, false, "kazzak_enrage_volley_out_near_pack", anywhere)) return plan;
        // Never stand still inside the volleys: run radially without the floor checks.
        plan.x = bx + std::cos(base) * (KazzakPolicy::VOLLEY_TARGET + 2.0f);
        plan.y = by + std::sin(base) * (KazzakPolicy::VOLLEY_TARGET + 2.0f);
        plan.z = bot->GetPositionZ(); plan.kind = "kazzak_enrage_volley_unchecked"; plan.found = true;
        return plan;
    }

    // How long before the cast this bot must leave. 0 for a bot already out of the volley.
    uint32 KazzakVolleyLead(PlayerbotAI* ai, Unit* boss)
    {
        Player* bot = ai->GetBot();
        if (!VolleyReaches(bot, boss, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ())) return 0;
        Plan const plan = PlanVolleySpot(ai, boss);
        return KazzakPolicy::LeaveLeadMs(std::hypot(plan.x - bot->GetPositionX(), plan.y - bot->GetPositionY()));
    }

    Plan PlanEscape(PlayerbotAI* ai)
    {
        Plan plan;
        Player* bot = ai->GetBot();
        float const px = bot->GetPositionX(), py = bot->GetPositionY();
        auto take = [&](float x, float y, Unit* boss, char const* kind)
        {
            float z;
            if (!ValidSpot(ai, boss, x, y, z, false)) return false;
            plan.x = x; plan.y = y; plan.z = z; plan.kind = kind; plan.found = true;
            return true;
        };
        if (MarkOfDeathDanger(ai))
        {
            Unit* boss = ResolveBoss(ai, NPC_DOOMWALKER);
            float ox, oy;
            DoomwalkerPolicy::MarkEscape(boss->GetPositionX(), boss->GetPositionY(), px, py, ox, oy);
            // Radial first, then rotated about the boss so a cliff or object has alternatives.
            float const base = std::atan2(oy - boss->GetPositionY(), ox - boss->GetPositionX());
            for (float turn : { 0.0f, 0.35f, -0.35f, 0.7f, -0.7f, 1.05f, -1.05f })
            {
                float const x = boss->GetPositionX() + std::cos(base + turn) * DoomwalkerPolicy::MARK_SAFE;
                float const y = boss->GetPositionY() + std::sin(base + turn) * DoomwalkerPolicy::MARK_SAFE;
                if (take(x, y, boss, "mark_of_death_run_out")) return plan;
            }
            // Never stand still inside the kill pulse: run radially without the floor checks.
            plan.x = ox; plan.y = oy; plan.z = bot->GetPositionZ(); plan.kind = "mark_of_death_unchecked"; plan.found = true;
            return plan;
        }
        if (OverrunDanger(ai))
        {
            WorldBossEncounter const fight = GetDoomwalkerEncounter(ai);
            float out[3][2];
            int const count = DoomwalkerPolicy::OverrunEscapes(fight.boss->GetPositionX(), fight.boss->GetPositionY(),
                fight.chargeX, fight.chargeY, px, py, out);
            for (int i = 0; i < count; ++i)
                if (take(out[i][0], out[i][1], fight.boss, i == 0 ? "overrun_dodge_side" : i == 1 ? "overrun_dodge_far_side" : "overrun_dodge_past_end"))
                    return plan;
            plan.x = out[0][0]; plan.y = out[0][1]; plan.z = bot->GetPositionZ(); plan.kind = "overrun_dodge_unchecked"; plan.found = true;
            return plan;
        }
        if (KazzakVolleyDanger(ai)) return PlanVolleySpot(ai, GetKazzakEncounter(ai).boss);
        if (KazzakMarkDanger(ai))
        {
            WorldBossEncounter const fight = GetKazzakEncounter(ai);
            // An evacuated carrier isolates without walking back into the volleys.
            bool const volleyHold = KazzakVolleyHold(ai);
            Player* mainTank = MainTank(ai);
            bool const healer = PlayerbotAI::IsHeal(bot);
            struct Spot { float x, y, score; };
            std::vector<Spot> spots;
            for (float radius : { 8.0f, 13.0f, 18.0f, 24.0f, 30.0f })
                for (int step = 0; step < 24; ++step)
                {
                    float const angle = step * (2.0f * M_PI_F / 24.0f);
                    float const x = px + radius * std::cos(angle), y = py + radius * std::sin(angle);
                    float const clearance = Clearance(ai, x, y, bot->GetPositionZ(), true);
                    if (clearance < KazzakPolicy::MARK_CLEAR) continue;
                    float const bossDistance = std::hypot(x - fight.boss->GetPositionX(), y - fight.boss->GetPositionY());
                    bool const healerFar = healer && mainTank && std::hypot(x - mainTank->GetPositionX(), y - mainTank->GetPositionY()) > KazzakPolicy::HEAL_RANGE;
                    spots.push_back({ x, y, KazzakPolicy::MarkScore(clearance, radius, bossDistance, healerFar) });
                }
            std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
            uint32 validated = 0;
            for (Spot const& spot : spots)
            {
                if (++validated > 16) break;
                if (!take(spot.x, spot.y, fight.boss, "mark_of_kazzak_isolate")) continue;
                if (volleyHold && VolleyReaches(bot, fight.boss, plan.x, plan.y, plan.z)) { plan.found = false; continue; }
                return plan;
            }
        }
        return plan;
    }
}

WorldBossEncounter OutlandWorldBoss::GetDoomwalkerEncounter(PlayerbotAI* ai) { return Fill(ai, NPC_DOOMWALKER); }
WorldBossEncounter OutlandWorldBoss::GetKazzakEncounter(PlayerbotAI* ai) { return Fill(ai, NPC_KAZZAK); }

WorldBossEncounter OutlandWorldBoss::GetWorldBossEncounter(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_OUTLAND) return WorldBossEncounter();
    WorldBossEncounter fight = GetDoomwalkerEncounter(ai);
    return fight.active ? fight : GetKazzakEncounter(ai);
}

bool OutlandWorldBoss::DoomwalkerRelevant(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_OUTLAND) return false;
    // Before (2026-10-27 08:51 pull): if (bot->IsAlive()) return GetDoomwalkerEncounter(ai).active;
    // A marked bot also needs the strategy before the pull, to hold back.
    if (bot->IsAlive()) return GetDoomwalkerEncounter(ai).active || MarkOfDeathHold(ai);
    // Dead: only a marked bot needs the revive guard, judged from body or corpse.
    if (!bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return false;
    Unit* boss = ResolveBoss(ai, NPC_DOOMWALKER);
    if (!boss || !boss->IsInCombat()) return false;
    Corpse* corpse = InWorldCorpse(bot);
    return sServerFacade.GetDistance2d(bot, boss) <= ENCOUNTER_RANGE ||
        (corpse && std::hypot(corpse->GetPositionX() - boss->GetPositionX(), corpse->GetPositionY() - boss->GetPositionY()) <= ENCOUNTER_RANGE);
}

// Before (2026-10-26 first Kazzak pull):
// Player* OutlandWorldBoss::MainTank(PlayerbotAI* ai) { return Karazhan::GetAttumenMainTank(ai); }
// The pure arbitration flipped mid-fight: Ikpi (lowest GUID) died, Jedut took the
// boss, Ikpi was battle-rezzed and became "main" again with zero threat, so every
// bot held damage against a tank Kazzak was not attacking.
// Now: a living group tank the boss is hitting is the main tank; otherwise the
// Karazhan arbitration (raid Main Tank flag, else lowest-GUID non-.offtank tank).
Player* OutlandWorldBoss::MainTank(PlayerbotAI* ai)
{
    if (Player* holder = TankHolding(ai)) return holder;
    return Karazhan::GetAttumenMainTank(ai);
}

Player* OutlandWorldBoss::TankHolding(PlayerbotAI* ai)
{
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    if (!fight.active) return nullptr;
    Player* bot = ai->GetBot();
    Unit* victim = fight.boss->GetVictim();
    Player* player = victim && victim->GetTypeId() == TYPEID_PLAYER ? static_cast<Player*>(victim) : nullptr;
    if (!player || !Living(bot, player) || !PlayerbotAI::IsTank(player)) return nullptr;
    if (player != bot && (!bot->GetGroup() || !bot->GetGroup()->IsMember(player->GetObjectGuid()))) return nullptr;
    return player;
}

bool OutlandWorldBoss::Support(PlayerbotAI* ai, Player* member)
{
    return member && !PlayerbotAI::IsTank(member) && (PlayerbotAI::IsHeal(member) || ai->IsRanged(member));
}

Unit* OutlandWorldBoss::GetWorldBossTarget(PlayerbotAI* ai)
{
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    Player* bot = ai->GetBot();
    if (!fight.active || PlayerbotAI::IsHeal(bot)) return nullptr;
    if (fight.entry == NPC_DOOMWALKER && bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return nullptr;
    return fight.boss;
}

bool OutlandWorldBoss::IsEngagedBoss(PlayerbotAI* ai, Unit* target)
{
    // The entry first: this runs for every attack of every bot.
    if (!target || (target->GetEntry() != NPC_DOOMWALKER && target->GetEntry() != NPC_KAZZAK)) return false;
    return GetWorldBossEncounter(ai).boss == target;
}

namespace
{
    bool AllowsVolleyAttack(PlayerbotAI* ai) { return !KazzakVolleyHold(ai) || KazzakVolleyCanAttack(ai); }
}

bool OutlandWorldBoss::AllowsAttack(PlayerbotAI* ai, Unit* target)
{
    if (!target) return true;
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    if (!fight.active || target != fight.boss) return true;
    Player* bot = ai->GetBot();
    // Healers that start meleeing walk into Thunderclap / the Overrun pick range.
    if (PlayerbotAI::IsHeal(bot)) return false;
    // A marked player inside 100 yd of Doomwalker dies to Aura of Death.
    if (fight.entry == NPC_DOOMWALKER && bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return false;
    // Kazzak Enrage: a bot that can hit him from where it is keeps hitting him.
    // Before (2026-11-01 pulls): if (fight.entry == NPC_KAZZAK && KazzakVolleyHold(ai)) return false;
    // which stopped ranged bots that the volley could not reach anyway, ~24 s a minute.
    if (fight.entry == NPC_KAZZAK && !AllowsVolleyAttack(ai)) return false;
    // Before (2026-10-26 first Kazzak pull): every bot but the arbitration main tank,
    // other tanks included, needed the boss on that main tank and < 90% of its threat:
    //     Player* main = MainTank(ai);
    //     if (!main || bot == main) return true;
    //     ... ThreatReady(own, pet, threat.getThreat(main), fight.boss->GetVictim() == main);
    // That held Jedut (tank, being hit) and the whole raid for 40 s.
    Unit* victim = fight.boss->GetVictim();
    bool const doomwalker = fight.entry == NPC_DOOMWALKER;
    // Before (2026-10-27 09:58 pull): Doomwalker exempted every tank,
    //     DoomwalkerPolicy::ThreatHoldExempt(victim == bot, PlayerbotAI::IsTank(bot))
    // and spare bear Jedut out-threated Ikpi, so the boss walked off and every slot moved.
    // Before (2026-11-01 Kazzak pulls): KazzakPolicy::ThreatHoldExempt(victim == bot, PlayerbotAI::IsTank(bot)),
    // so three tanks traded him. .maintank sets the raid Main Tank flag GetAttumenMainTank reads.
    bool const exempt = doomwalker ? DoomwalkerPolicy::ThreatHoldExemptV2(victim == bot, Karazhan::GetAttumenMainTank(ai) == bot,
            PlayerbotAI::IsTank(bot), victim != nullptr, TankHolding(ai) != nullptr) :
        KazzakPolicy::ThreatHoldExemptV2(victim == bot, Karazhan::GetAttumenMainTank(ai) == bot, PlayerbotAI::IsTank(bot), TankHolding(ai) != nullptr);
    if (exempt) return true;
    ThreatManager& threat = sServerFacade.GetThreatManager(fight.boss);
    float const pet = bot->GetPet() ? threat.getThreat(bot->GetPet()) : 0.0f;
    float const reference = victim ? threat.getThreat(victim) : 0.0f;
    // Under Misdirection the hunter's shots feed the tank, so they skip the opener and the
    // cap. Its pet's threat is its own.
    if (bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION))
        return doomwalker ? DoomwalkerPolicy::ThreatReady(0.0f, pet, reference, victim != nullptr) :
            KazzakPolicy::ThreatReady(0.0f, pet, reference, victim != nullptr);
    if (fight.entry == NPC_KAZZAK && KazzakOpenerHold(ai)) return false;
    // DPS stays under 90% of whoever is being hit. Overrun ends with DoResetThreat +
    // AttackClosestEnemy and the boss has no victim while running, so DPS waits then.
    float const own = threat.getThreat(bot);
    if (doomwalker) return DoomwalkerPolicy::ThreatReady(own, pet, reference, victim != nullptr);
    return PlayerbotAI::IsTank(bot) ? KazzakPolicy::SpareThreatReady(own, reference, victim != nullptr) :
        KazzakPolicy::ThreatReady(own, pet, reference, victim != nullptr);
}

bool OutlandWorldBoss::AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!spell) return true;
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    if (!fight.active) return true;
    Player* bot = ai->GetBot();
    // Before (2026-10-26 first Kazzak pull): only the arbitration main tank could
    // taunt, so nobody could take the boss back from a non-tank:
    //     bool const main = bot == MainTank(ai);
    //     if (spell->Id == 31789 && !main) return false;  ... taunt effects && !main -> false
    // Now any tank may taunt unless a tank already holds the boss (no taunt wars).
    Unit* victim = fight.boss->GetVictim();
    bool const victimIsTank = TankHolding(ai) != nullptr;
    // Before (2026-10-27 09:58 pull): DoomwalkerPolicy::TauntAllowed(victimIsTank, victim == bot), so the
    // main tank could not take him back from a spare tank. Now the raid main tank may.
    Player* raidMainTank = Karazhan::GetAttumenMainTank(ai);
    // Before (2026-11-01 pull 14:30): KazzakPolicy::TauntAllowed(victimIsTank, victim == bot) on Kazzak too.
    // Before (2026-11-01 pull 15:35): DoomwalkerPolicy::TauntAllowedV2(victimIsTank, victim == bot, raidMainTank == bot, raidMainTank && victim == raidMainTank)
    bool const taunt = fight.entry == NPC_DOOMWALKER ?
        DoomwalkerPolicy::TauntAllowedV3(victimIsTank, victim == bot, raidMainTank == bot, raidMainTank && victim == raidMainTank, victim ? victim->GetHealthPercent() : 100.0f) :
        KazzakPolicy::TauntAllowedV2(victimIsTank, victim == bot, raidMainTank == bot, raidMainTank && victim == raidMainTank, bot->GetHealthPercent());
    // Righteous Defense is a positive parent spell whose child taunts.
    if (spell->Id == 31789 && !taunt) return false;
    // Pull 14:30: Bemvaen's Consecration and Holy Shield name no boss target, so they skipped
    // the spare-tank cap below and he took Kazzak at +9 s (the Nightbane offtank problem).
    if (fight.entry == NPC_KAZZAK && PlayerbotAI::IsTank(bot) && raidMainTank != bot && (!target || target == bot || target == fight.boss) &&
        (sSpellMgr.GetFirstSpellInChain(spell->Id) == SPELL_HOLY_SHIELD_1 || !IsPositiveSpell(spell, bot, target)) && !AllowsAttack(ai, fight.boss))
        return false;
    if (IsPositiveSpell(spell, bot, target)) return true;
    // Defense-in-depth alongside Engine.cpp: hold cast-time boss spells during a committed
    // Doomwalker support move (BandExit or SlotCommit) so casts never cancel the walk.
    if (fight.entry == NPC_DOOMWALKER && (BandExitMoving(ai) || SlotCommitMoving(ai)))
    {
        bool const castTime = GetSpellCastTime(spell, bot) > 0 || (IsChanneledSpell(spell) && GetSpellDuration(spell) > 0);
        Player* mainTank = MainTank(ai);
        if (DoomwalkerPolicy::BandExitHoldsCast(castTime, PlayerbotAI::IsHeal(bot), mainTank ? mainTank->GetHealthPercent() : 100.0f))
            return false;
    }
    if (target != fight.boss) return true;
    if (!taunt)
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME) return false;
    return AllowsAttack(ai, target);
}

bool OutlandWorldBoss::OverrunDanger(PlayerbotAI* ai)
{
    WorldBossEncounter const fight = GetDoomwalkerEncounter(ai);
    if (!fight.charging) return false;
    Player* bot = ai->GetBot();
    return DoomwalkerPolicy::InOverrunPath(fight.boss->GetPositionX(), fight.boss->GetPositionY(),
        fight.chargeX, fight.chargeY, bot->GetPositionX(), bot->GetPositionY());
}

bool OutlandWorldBoss::MarkOfDeathDanger(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || bot->GetMapId() != MAP_OUTLAND || !bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return false;
    Unit* boss = ResolveBoss(ai, NPC_DOOMWALKER);
    // Before (2026-10-27 08:51 pull): only once he was engaged (37125 is applied on Aggro),
    // which left ~10 s to run 113 yd:
    // if (!boss || !(boss->HasAura(SPELL_MARK_OF_DEATH_AURA) || boss->IsInCombat())) return false;
    if (!boss) return false;
    // 2D <= 3D, so the 2D test is the conservative one.
    return sServerFacade.GetDistance2d(bot, boss) < DoomwalkerPolicy::MARK_DANGER;
}

bool OutlandWorldBoss::MarkOfDeathHold(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || bot->GetMapId() != MAP_OUTLAND || !bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return false;
    Unit* boss = ResolveBoss(ai, NPC_DOOMWALKER);
    return boss && sServerFacade.GetDistance2d(bot, boss) < DoomwalkerPolicy::MARK_HOLD;
}

void OutlandWorldBoss::AnnounceMarkOfDeath(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!group || !bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return;
    uint32 bots = 0;
    int32 minLeft = INT32_MAX, maxLeft = 0;
    std::string players;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || !member->IsInWorld() || member->GetMapId() != bot->GetMapId()) continue;
        SpellAuraHolder* holder = member->GetSpellAuraHolder(SPELL_MARK_OF_DEATH_PLAYER);
        if (!holder) continue;
        bool const isBot = !member->isRealPlayer() && member->GetPlayerbotAI();
        // One reporter per group: the marked bot with the lowest GUID.
        if (isBot && member->GetObjectGuid().GetCounter() < bot->GetObjectGuid().GetCounter()) return;
        if (isBot) ++bots;
        else
        {
            if (!players.empty()) players += ", ";
            players += member->GetName();
        }
        minLeft = std::min(minLeft, holder->GetAuraDuration());
        maxLeft = std::max(maxLeft, holder->GetAuraDuration());
    }
    static std::mutex lock;
    static std::unordered_map<uint32, uint32> lastByGroup;
    uint32 const now = WorldTimer::getMSTime();
    {
        std::lock_guard<std::mutex> guard(lock);
        auto const last = lastByGroup.find(group->GetId());
        if (last != lastByGroup.end() && WorldTimer::getMSTimeDiff(last->second, now) < DoomwalkerPolicy::MARK_ANNOUNCE_MS) return;
        lastByGroup[group->GetId()] = now;
    }
    auto const minutes = [](int32 ms) { return std::to_string((std::max(0, ms) + 59999) / 60000); };
    std::string const span = minLeft == maxLeft || minutes(minLeft) == minutes(maxLeft) ? minutes(maxLeft) : minutes(minLeft) + "-" + minutes(maxLeft);
    std::string const who = std::to_string(bots) + " bot" + (bots == 1 ? "" : "s") + (players.empty() ? "" : " and " + players);
    ai->SayToParty("Mark of Death: " + who + " marked for " + span + " more min (it only counts down while the server is up). "
        "Marked bots stay 113 yd from Doomwalker; his pulse kills anyone marked within 100 yd. .raidwipe clears the mark.");
    GroupBotTrace::LogReason(ai, "doomwalker", "mark_of_death_announce", nullptr,
        "bots=" + std::to_string(bots) + ";players=" + players + ";min_ms=" + std::to_string(minLeft) + ";max_ms=" + std::to_string(maxLeft));
}

bool OutlandWorldBoss::MarkOfDeathReviveUnsafe(PlayerbotAI* ai, std::string const& action)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->IsAlive() || !bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return false;
    Unit* boss = ResolveBoss(ai, NPC_DOOMWALKER);
    if (!boss || !(boss->HasAura(SPELL_MARK_OF_DEATH_AURA) || boss->IsInCombat())) return false;
    float x, y;
    ReviveSpot(bot, action, x, y);
    return std::hypot(x - boss->GetPositionX(), y - boss->GetPositionY()) < DoomwalkerPolicy::MARK_SAFE + 5.0f;
}

bool OutlandWorldBoss::KazzakMarkDanger(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || bot->GetPowerType() != POWER_MANA) return false;
    SpellAuraHolder* holder = bot->GetSpellAuraHolder(SPELL_MARK_OF_KAZZAK);
    WorldBossEncounter const fight = GetKazzakEncounter(ai);
    if (!holder || !fight.active) return false;
    // A tank he is hitting stays put: running drags him through the raid.
    if (PlayerbotAI::IsTank(bot) && fight.boss->GetVictim() == bot) return false;
    bool const explode = KazzakPolicy::MarkWillExplode(bot->GetPower(POWER_MANA), bot->GetMaxPower(POWER_MANA), holder->GetAuraDuration());
    return KazzakPolicy::MarkNeedsEscape(explode, Clearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), true));
}

bool OutlandWorldBoss::KazzakVolleyHold(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || bot->GetMapId() != MAP_OUTLAND) return false;
    WorldBossEncounter const fight = GetKazzakEncounter(ai);
    if (!VolleyEvacuee(bot, fight)) return false;
    // The multiplier asks per candidate action; the timing walks the group, so cache it briefly.
    auto value = ai->GetAiObjectContext()->GetValue<WorldBossState>("world boss state");
    uint32 const now = WorldTimer::getMSTime();
    {
        WorldBossState const state = value->Get();
        if (state.volleyChecked && WorldTimer::getMSTimeDiff(state.volleyChecked, now) < 250) return state.volleyWindow;
    }
    bool up = false;
    int32 msUntil = 0;
    bool const known = KazzakEnrageTiming(ai, fight.boss, up, msUntil);
    WorldBossState state = value->Get();
    // Before (2026-11-01 pulls): KazzakPolicy::EvacuationLeadMs(distance), up to 10 s of radial
    // run to 66 yd for a bot whose cover was a few yards away. Now the real walk, planned once.
    bool const planning = known && KazzakPolicy::EnrageWindow(up, msUntil, KazzakPolicy::VOLLEY_PLAN_MS);
    if (planning && !state.volleyPlanned)
    {
        state.volleyPlanned = true;
        state.volleyLead = KazzakVolleyLead(ai, fight.boss);
    }
    else if (!planning) state.volleyPlanned = false;
    uint32 const lead = state.volleyLead;
    bool const window = known && KazzakPolicy::EnrageWindow(up, msUntil, lead);
    if (window && !state.volleyWindow)
        GroupBotTrace::LogReason(ai, "kazzak", up ? "enrage_volley_up" : "enrage_volley_predicted", fight.boss,
            "ms_until=" + std::to_string(msUntil) + ";lead=" + std::to_string(lead));
    state.volleyChecked = now;
    state.volleyWindow = window;
    state.volleyCanAttack = window && KazzakPolicy::VolleyMayAttack(Support(ai, bot),
        sServerFacade.GetDistance2d(bot, fight.boss) <= SupportOuter(fight) + 3.0f && bot->IsWithinLOSInMap(fight.boss, true),
        bot->CanReachWithMeleeAttack(fight.boss));
    value->Set(state);
    return window;
}

bool OutlandWorldBoss::KazzakVolleyCanAttack(PlayerbotAI* ai)
{
    return KazzakVolleyHold(ai) && GetState(ai).volleyCanAttack;
}

bool OutlandWorldBoss::KazzakHealerFollow(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || !PlayerbotAI::IsHeal(bot) || !GetKazzakEncounter(ai).active) return false;
    Player* tank = MainTank(ai);
    if (!tank || tank == bot || !Living(bot, tank)) return false;
    return KazzakPolicy::HealerMustFollow(sServerFacade.GetDistance2d(bot, tank), bot->IsWithinLOSInMap(tank));
}

bool OutlandWorldBoss::KazzakVolleyDanger(PlayerbotAI* ai)
{
    if (!KazzakVolleyHold(ai)) return false;
    Player* bot = ai->GetBot();
    return VolleyReaches(bot, GetKazzakEncounter(ai).boss, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
}

bool OutlandWorldBoss::KazzakOpenerHold(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    // Before (2026-11-01 pull 14:30): tanks returned false here, so Bemvaen built threat
    // beside a main tank that was still walking round the boss.
    if (!bot || !bot->GetGroup()) return false;
    WorldBossEncounter const fight = GetKazzakEncounter(ai);
    uint32 sinceAggro = 0;
    // The clock first: after the opener this runs for every action of every bot.
    if (!fight.active || !KazzakSinceAggro(fight.boss, sinceAggro) || sinceAggro >= KazzakPolicy::OPENER_MAX_MS) return false;
    ThreatManager& threat = sServerFacade.GetThreatManager(fight.boss);
    float best = 0.0f;
    bool tank = false;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!Living(bot, member) || !PlayerbotAI::IsTank(member)) continue;
        tank = true;
        best = std::max(best, threat.getThreat(member));
    }
    return tank && KazzakPolicy::OpenerHold(best, sinceAggro);
}

bool OutlandWorldBoss::KazzakFrontApproach(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || PlayerbotAI::IsTank(bot) || Support(ai, bot)) return false;
    WorldBossEncounter const fight = GetKazzakEncounter(ai);
    if (!fight.active) return false;
    Unit* victim = fight.boss->GetVictim();
    if (!victim || victim == bot || bot->CanReachWithMeleeAttack(fight.boss)) return false;
    return KazzakPolicy::FrontApproach(KazzakPolicy::OffFacing(fight.boss->GetPositionX(), fight.boss->GetPositionY(),
        fight.boss->GetOrientation(), bot->GetPositionX(), bot->GetPositionY()), sServerFacade.GetDistance2d(bot, fight.boss));
}

bool OutlandWorldBoss::BlinkUnsafe(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive()) return false;
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    if (!fight.active) return false;
    // Pull 2026-10-26 21:00: Biana (mage, 26 yd, facing Kazzak to cast) blinked into his face and died.
    return sServerFacade.GetDistance2d(bot, fight.boss) < KazzakPolicy::BLINK_GUARD_RANGE && bot->HasInArc(fight.boss);
}

bool OutlandWorldBoss::NeedsEscape(PlayerbotAI* ai)
{
    // Before (2026-10-26 Kazzak pulls 20:53-21:03): no Enrage volley handling.
    // return MarkOfDeathDanger(ai) || OverrunDanger(ai) || KazzakMarkDanger(ai);
    return MarkOfDeathDanger(ai) || OverrunDanger(ai) || KazzakVolleyDanger(ai) || KazzakMarkDanger(ai);
}

bool OutlandWorldBoss::EscapeMoving(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || bot->GetMapId() != MAP_OUTLAND) return false;
    WorldBossState const state = GetState(ai);
    if (!state.escapeStarted || !sServerFacade.isMoving(bot)) return false;
    // A Mark of Death run-out can be ~110 yd; a dodge lasts one 2-3 s charge; an
    // Enrage run-out covers up to ~50 yd.
    std::string const kind = state.escapeKind;
    uint32 const limit = kind.rfind("mark_of_death", 0) == 0 ? 20000 : kind.rfind("kazzak_enrage_volley", 0) == 0 ? 12000 : 4000;
    if (WorldTimer::getMSTimeDiff(state.escapeStarted, WorldTimer::getMSTime()) > limit) return false;
    return std::hypot(bot->GetPositionX() - state.escapeX, bot->GetPositionY() - state.escapeY) > 1.5f;
}

bool OutlandWorldBoss::PlanWorldBossEscape(PlayerbotAI* ai, float& x, float& y, float& z, char const*& kind)
{
    Plan const plan = PlanEscape(ai);
    if (!plan.found) return false;
    x = plan.x; y = plan.y; z = plan.z; kind = plan.kind;
    return true;
}

void OutlandWorldBoss::CommitWorldBossEscape(PlayerbotAI* ai, float x, float y, char const* kind)
{
    auto value = ai->GetAiObjectContext()->GetValue<WorldBossState>("world boss state");
    WorldBossState state = value->Get();
    state.escapeStarted = WorldTimer::getMSTime();
    state.escapeX = x; state.escapeY = y; state.escapeKind = kind;
    value->Set(state);
}

Player* OutlandWorldBoss::GetDispelTarget(PlayerbotAI* ai)
{
    WorldBossEncounter const fight = GetKazzakEncounter(ai);
    if (!fight.active) return nullptr;
    Player* bot = ai->GetBot();
    if (bot->getClass() != CLASS_PRIEST && bot->getClass() != CLASS_PALADIN) return nullptr;
    // Twisted Reflection is Dispel=1 (magic): Dispel Magic / Cleanse remove it.
    std::string const spell = bot->getClass() == CLASS_PRIEST ? "dispel magic" : "cleanse";
    Player* best = nullptr; float score = -1.0f;
    auto consider = [&](Player* member)
    {
        if (!Living(bot, member) || !member->HasAura(SPELL_TWISTED_REFLECTION) || !ai->CanCastSpell(spell, member, 0)) return;
        // Kazzak's melee lands on his victim: that carrier heals him 25000 per swing.
        float const priority = (fight.boss->GetVictim() == member ? 50.0f : 0.0f) + 100.0f - member->GetHealthPercent();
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

std::string OutlandWorldBoss::TankHealSpell(PlayerbotAI* ai, Player*& tank)
{
    tank = nullptr;
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    Player* bot = ai->GetBot();
    if (!fight.active || !PlayerbotAI::IsHeal(bot) || !bot->IsAlive() || bot->IsNonMeleeSpellCasted(false, false, true)) return "";
    // Never stop a Mark / Overrun escape to cast (the action stops movement).
    if (EscapeMoving(ai) || NeedsEscape(ai)) return "";
    // The unit being hit if it is one of ours (a tank, or a DPS until the taunt lands), else the main tank.
    Unit* victim = fight.boss->GetVictim();
    Player* target = victim && victim->GetTypeId() == TYPEID_PLAYER ? static_cast<Player*>(victim) : nullptr;
    Group* group = bot->GetGroup();
    if (!target || !Living(bot, target) || (target != bot && (!group || !group->IsMember(target->GetObjectGuid()))))
        target = MainTank(ai);
    if (!target || target == bot || !Living(bot, target)) return "";
    // Before (2026-10-27 09:07 pull): KazzakPolicy::HEAL_RANGE + 2 (40 yd centre distance) for both
    // bosses. Doomwalker healers own inner-ring slots on every side, up to ~43 yd from the tank,
    // which is still inside the 40 yd range measured between combat reaches.
    float const healReach = fight.entry == NPC_DOOMWALKER ? DoomwalkerPolicy::HEAL_REACH : KazzakPolicy::HEAL_RANGE + 2.0f;
    if (sServerFacade.GetDistance2d(bot, target) > healReach || !bot->IsWithinLOSInMap(target)) return "";
    int busy = 0;
    if (HealCoordination::Enabled(ai))
        busy = int(HealCoordination::IncomingHeals(ai, target).casts);
    else if (group)
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !Living(bot, member) || !PlayerbotAI::IsHeal(member)) continue;
            if (Spell* cast = member->GetCurrentSpell(CURRENT_GENERIC_SPELL))
                if (cast->m_targets.getUnitTarget() == target && IsPositiveSpell(cast->m_spellInfo, member, target)) ++busy;
        }
    float const hp = target->GetHealthPercent();
    if (!KazzakPolicy::TankHealNeeded(hp, busy, bot->GetHealthPercent())) return "";
    // Earthquake survival: around a quake at most two healers stay on the tank (unless he is
    // below 65%); the others top up and rescue the raid (world boss quake heal).
    if (fight.entry == NPC_DOOMWALKER)
    {
        QuakeTiming const quake = DoomwalkerQuake(ai);
        // Before (2026-11-01 pull 15:35): only around a quake, so up to three healers could stay on
        // the tank while the raid recovered from one at 33-60%, in reach of Lightning Wrath.
        int raidBelow = 0;
        if (group)
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Living(bot, ref->getSource()) && ref->getSource()->GetHealthPercent() < DoomwalkerPolicy::RAID_HURT_PCT) ++raidBelow;
        bool const raidWindow = quake.active || quake.prep || DoomwalkerPolicy::RaidHurt(raidBelow);
        if (!DoomwalkerPolicy::QuakeTankHealAllowed(raidWindow, busy, hp, KazzakPolicy::TANK_URGENT_HP)) return "";
    }
    // Walking out of Doomwalker's Overrun pick range: the cast would stop the walk
    // inside it (StopMoving below), so only an emergency heal goes out first.
    if (fight.entry == NPC_DOOMWALKER && BandExitMoving(ai) && DoomwalkerPolicy::BandExitHoldsCast(true, true, hp)) return "";
    bool const urgent = hp < KazzakPolicy::TANK_URGENT_HP;
    auto canHeal = [&](char const* name)
    {
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        return id && bot->HasSpell(id) && ai->CanCastSpell(name, target, 0, nullptr, false, false, false) &&
            HealCoordination::AllowsHeal(ai, sServerFacade.LookupSpellInfo(id), target);
    };
#ifdef MANGOSBOT_ONE
    if (bot->getClass() == CLASS_DRUID)
    {
        // Yield a routine tank cast so the restoration rotation can establish Tree.
        if (!urgent && bot->GetShapeshiftForm() == FORM_NONE && ai->CanCastSpell("tree of life", bot, 0))
            return "";

        char const* spell = nullptr;
        if (urgent && (ai->HasAura("rejuvenation", target) || ai->HasAura("regrowth", target)) && canHeal("swiftmend"))
            spell = "swiftmend";
        else if (!urgent && !ai->HasAura("lifebloom", target, true, true, -1, false, 2000, 8) && canHeal("lifebloom"))
            spell = "lifebloom";
        else if (!urgent && !ai->HasAura("rejuvenation", target, false, true) && canHeal("rejuvenation"))
            spell = "rejuvenation";
        else if (canHeal("regrowth"))
            spell = "regrowth";
        else if (bot->GetShapeshiftForm() != FORM_TREE && canHeal("healing touch"))
            spell = "healing touch";

        if (!spell)
            return "";
        tank = target;
        return spell;
    }
#endif
    std::vector<char const*> spells;
    switch (bot->getClass())
    {
        case CLASS_PRIEST:  spells = urgent ? std::vector<char const*>{ "flash heal", "greater heal", "heal" } : std::vector<char const*>{ "greater heal", "heal", "flash heal" }; break;
        case CLASS_PALADIN: spells = urgent ? std::vector<char const*>{ "flash of light", "holy light" } : std::vector<char const*>{ "holy light", "flash of light" }; break;
        case CLASS_DRUID:   spells = urgent ? std::vector<char const*>{ "regrowth", "healing touch" } : std::vector<char const*>{ "healing touch", "regrowth" }; break;
        case CLASS_SHAMAN:  spells = urgent ? std::vector<char const*>{ "lesser healing wave", "healing wave" } : std::vector<char const*>{ "healing wave", "lesser healing wave" }; break;
        default: return "";
    }
    for (char const* name : spells)
    {
        if (canHeal(name))
        {
            tank = target;
            return name;
        }
    }
    return "";
}

bool OutlandWorldBoss::HealTargetAllowed(PlayerbotAI* ai, Unit* target)
{
    if (!target) return true;
    Player* bot = ai->GetBot();
    bool const player = target->GetTypeId() == TYPEID_PLAYER;
    Group* group = bot->GetGroup();
    bool const inGroup = target == bot || (player && group && group->IsMember(target->GetObjectGuid()));
    return KazzakPolicy::HealTargetAllowed(player, inGroup);
}

namespace
{
    // Pulls 2026-10-27 09:07/09:11: each bot's fixed Doomwalker slot (DoomwalkerPolicy
    // "fixed slots"). The roster is every living, unmarked group bot within the encounter
    // range except the arbitration main tank, sorted by GUID, so every bot computes the
    // same assignment and it only changes when someone dies, revives or arrives.
    struct DoomwalkerSlotPlan { bool ok = false, support = false; float x = 0.0f, y = 0.0f, angle = 0.0f, radius = 0.0f; };

    DoomwalkerSlotPlan PlanDoomwalkerSlot(PlayerbotAI* ai, WorldBossEncounter const& fight)
    {
        DoomwalkerSlotPlan plan;
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        if (!group || !fight.active || fight.entry != NPC_DOOMWALKER) return plan;
        // Raid Main Tank flag / lowest GUID: stable, unlike the tank he happens to be hitting.
        Player* anchor = Karazhan::GetAttumenMainTank(ai);
        if (bot == anchor) return plan;
        float const bx = fight.boss->GetPositionX(), by = fight.boss->GetPositionY();
        std::vector<std::pair<uint32, Player*>> healers, ranged, melee;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!Living(bot, member) || member == anchor || member->isRealPlayer() || !member->GetPlayerbotAI()) continue;
            if (member->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) continue;
            if (std::hypot(member->GetPositionX() - bx, member->GetPositionY() - by) > ENCOUNTER_RANGE) continue;
            auto& list = OutlandWorldBoss::Support(ai, member) ? (PlayerbotAI::IsHeal(member) ? healers : ranged) : melee;
            list.emplace_back(member->GetObjectGuid().GetCounter(), member);
        }
        // Before (Earthquake survival change): every list sorted by GUID alone.
        // for (auto* list : { &healers, &ranged, &melee })
        //     std::sort(list->begin(), list->end(), [](auto const& a, auto const& b) { return a.first < b.first; });
        // Now by raid subgroup first, so a party's members sit on adjacent slots inside the
        // 30 yd Aspect of the Wild / 20 yd Nature Resistance Totem / Prayer of Healing reach.
        auto subgroup = [&](Player* member) { return int(group->GetMemberGroup(member->GetObjectGuid())); };
        auto byParty = [&](auto const& a, auto const& b)
        {
            int const ga = subgroup(a.second), gb = subgroup(b.second);
            return ga != gb ? ga < gb : a.first < b.first;
        };
        for (auto* list : { &healers, &ranged, &melee })
            std::sort(list->begin(), list->end(), byParty);
        auto indexOf = [&](std::vector<std::pair<uint32, Player*>> const& list)
        {
            for (size_t i = 0; i < list.size(); ++i)
                if (list[i].second == bot) return int(i);
            return -1;
        };
        plan.support = OutlandWorldBoss::Support(ai, bot);
        if (plan.support)
        {
            // Before (2026-11-26 pull 20:20): AssignGroupedSupportSlots grouped support by raid
            // subgroup for Nature Resistance Totem / Aspect of the Wild. Because healers live in
            // one subgroup, all 5 healers were packed into a 51-degree arc on one side of the
            // 36 yd ring, leaving far-side ranged 60-75 yd from every healer (4 died in 13 s).
            // Earthquake 32686 is Physical (SchoolMask=1), not Nature, so subgroup grouping gave
            // 0% mitigation while creating a lethal blind spot.
            // Now: healers spread evenly 360 degrees round the 36 yd inner ring (claiming the
            // nearest unclaimed anchor slot), and ranged claim the nearest free slot on the
            // inner ring first, then the outer ring (persisted so deaths never shuffle the raid).
            int const innerSlots = std::min(64, DoomwalkerPolicy::RingSlotCount(DoomwalkerPolicy::SUPPORT_RING_INNER));
            int const outerSlots = std::min(64, DoomwalkerPolicy::RingSlotCount(DoomwalkerPolicy::SUPPORT_RING_OUTER));
            int const healerCount = std::min(int(healers.size()), innerSlots);
            int healerAnchors[64] = {};
            bool isHealerAnchor[64] = {};
            for (int h = 0; h < healerCount; ++h)
            {
                healerAnchors[h] = DoomwalkerPolicy::SpreadSlot(h, healerCount, innerSlots);
                if (healerAnchors[h] >= 0 && healerAnchors[h] < innerSlots)
                    isHealerAnchor[healerAnchors[h]] = true;
            }
            float const botAngle = std::atan2(bot->GetPositionY() - by, bot->GetPositionX() - bx);
            auto value = ai->GetAiObjectContext()->GetValue<WorldBossState>("world boss state");
            WorldBossState state = value->Get();
            if (PlayerbotAI::IsHeal(bot))
            {
                if (indexOf(healers) < 0) return plan;
                bool usedHealer[64] = {};
                for (auto const& entry : healers)
                    if (entry.second != bot)
                    {
                        WorldBossState const other = entry.second->GetPlayerbotAI()->GetAiObjectContext()->GetValue<WorldBossState>("world boss state")->Get();
                        if (other.supportRing == 0 && other.supportSlot >= 0 && other.supportSlot < innerSlots && isHealerAnchor[other.supportSlot])
                            usedHealer[other.supportSlot] = true;
                    }
                if (state.supportRing != 0 || state.supportSlot < 0 || state.supportSlot >= innerSlots ||
                    !isHealerAnchor[state.supportSlot] || usedHealer[state.supportSlot])
                {
                    state.supportRing = 0;
                    state.supportSlot = DoomwalkerPolicy::NearestFreeCandidateSlot(botAngle, healerAnchors, healerCount, usedHealer, innerSlots);
                    value->Set(state);
                }
                plan.radius = DoomwalkerPolicy::SUPPORT_RING_INNER;
                plan.angle = DoomwalkerPolicy::SlotAngle(0, state.supportSlot, innerSlots);
            }
            else
            {
                if (indexOf(ranged) < 0) return plan;
                bool usedInner[64] = {}, usedOuter[64] = {};
                for (int s = 0; s < innerSlots; ++s)
                    if (isHealerAnchor[s]) usedInner[s] = true;
                for (auto const& entry : ranged)
                    if (entry.second != bot)
                    {
                        WorldBossState const other = entry.second->GetPlayerbotAI()->GetAiObjectContext()->GetValue<WorldBossState>("world boss state")->Get();
                        if (other.supportRing == 0 && other.supportSlot >= 0 && other.supportSlot < innerSlots)
                            usedInner[other.supportSlot] = true;
                        else if (other.supportRing == 1 && other.supportSlot >= 0 && other.supportSlot < outerSlots)
                            usedOuter[other.supportSlot] = true;
                    }
                bool const keepInner = state.supportRing == 0 && state.supportSlot >= 0 && state.supportSlot < innerSlots && !usedInner[state.supportSlot];
                bool const keepOuter = state.supportRing == 1 && state.supportSlot >= 0 && state.supportSlot < outerSlots && !usedOuter[state.supportSlot];
                if (!keepInner && !keepOuter)
                {
                    DoomwalkerPolicy::RangedSlotPick const pick = DoomwalkerPolicy::NearestFreeRangedSlot(botAngle, usedInner, innerSlots, usedOuter, outerSlots);
                    state.supportRing = pick.ring;
                    state.supportSlot = pick.slot;
                    value->Set(state);
                }
                plan.radius = state.supportRing == 1 ? DoomwalkerPolicy::SUPPORT_RING_OUTER : DoomwalkerPolicy::SUPPORT_RING_INNER;
                plan.angle = DoomwalkerPolicy::SlotAngle(state.supportRing, state.supportSlot, state.supportRing == 1 ? outerSlots : innerSlots);
            }
        }
        else
        {
            if (indexOf(melee) < 0) return plan;
            plan.radius = DoomwalkerPolicy::MeleeRadius(bot->GetCombinedCombatReach(fight.boss, true));
            int const slots = std::min(64, DoomwalkerPolicy::RingSlotCount(plan.radius));
            // Before (2026-11-01 pull 15:35): the slot came from roster order,
            //     plan.angle = DoomwalkerPolicy::SlotAngle(0, DoomwalkerPolicy::SpreadSlot(index, int(melee.size()), slots), slots);
            // so Ebasto walked through him to the far side and was stopped at 7 yd of his centre.
            // Each bot now claims the free slot nearest to where it stands and keeps it (no
            // shuffle when someone dies); a slot two bots claimed goes to the first to look.
            bool used[64] = {};
            for (auto const& entry : melee)
                if (entry.second != bot)
                {
                    int const claim = entry.second->GetPlayerbotAI()->GetAiObjectContext()->GetValue<WorldBossState>("world boss state")->Get().meleeSlot;
                    if (claim >= 0 && claim < slots) used[claim] = true;
                }
            auto value = ai->GetAiObjectContext()->GetValue<WorldBossState>("world boss state");
            WorldBossState state = value->Get();
            if (state.meleeSlot < 0 || state.meleeSlot >= slots || used[state.meleeSlot])
            {
                state.meleeSlot = DoomwalkerPolicy::NearestFreeSlot(std::atan2(bot->GetPositionY() - by, bot->GetPositionX() - bx), used, slots);
                value->Set(state);
            }
            plan.angle = DoomwalkerPolicy::SlotAngle(0, state.meleeSlot, slots);
        }
        plan.x = bx + plan.radius * std::cos(plan.angle);
        plan.y = by + plan.radius * std::sin(plan.angle);
        plan.ok = true;
        return plan;
    }

    // Settled (the boss is on the main tank and not running) and the bot is off its slot.
    // Melee follow him whoever he is hitting: `reach melee` is blocked for them, so waiting
    // for the tank would leave them standing while he walks after a caster.
    bool DoomwalkerSlotMoveDue(PlayerbotAI* ai, WorldBossEncounter const& fight, DoomwalkerSlotPlan const& plan)
    {
        if (!plan.ok) return false;
        Player* mainTank = OutlandWorldBoss::MainTank(ai);
        if (plan.support ? !Settled(fight, mainTank) : (fight.charging || !fight.boss->GetVictim())) return false;
        Player* bot = ai->GetBot();
        WorldBossState const state = GetState(ai);
        uint32 const since = state.lastMove ? WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) : UINT32_MAX;
        float const distance = std::hypot(bot->GetPositionX() - plan.x, bot->GetPositionY() - plan.y);
        if (!plan.support)
            return DoomwalkerPolicy::MeleeSlotNeedsMove(distance, bot->CanReachWithMeleeAttack(fight.boss), since);
        // 2026-11-26: stay-and-cast hysteresis. Do not shuffle on every small boss step when
        // already in [34, 48.8] yd with boss LoS, >= 10.5 yd clearance, and (for healers) near
        // their 360-degree quadrant. When >= 3 healers are alive, a far-side healer keeps covering
        // far-side ranged instead of bunching onto the tank.
        if (since < DoomwalkerPolicy::SLOT_MOVE_HOLD_MS) return false;
        float const bossDistance = sServerFacade.GetDistance2d(bot, fight.boss);
        bool const hasBossLos = bot->IsWithinLOSInMap(fight.boss, true);
        bool const healer = PlayerbotAI::IsHeal(bot);
        bool healerFar = false;
        if (healer && mainTank && mainTank != bot)
        {
            int livingHealers = 0;
            if (Group* group = bot->GetGroup())
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                    if (Living(bot, ref->getSource()) && PlayerbotAI::IsHeal(ref->getSource())) ++livingHealers;
            healerFar = livingHealers < 3 && HealerFar(ai, mainTank);
        }
        float const nearest = (bossDistance >= DoomwalkerPolicy::SUPPORT_INNER_TRIGGER &&
            bossDistance <= DoomwalkerPolicy::SUPPORT_MAX_STAY_RANGE && hasBossLos && !healerFar)
            ? Clearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), true) : 60.0f;
        return DoomwalkerPolicy::SupportSlotMoveNeeded(bossDistance, nearest, distance, hasBossLos, healer, healerFar, since);
    }
}

bool OutlandWorldBoss::DoomwalkerHasSlot(PlayerbotAI* ai)
{
    return PlanDoomwalkerSlot(ai, GetDoomwalkerEncounter(ai)).ok;
}

bool OutlandWorldBoss::DoomwalkerMeleeOnRing(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || OutlandWorldBoss::Support(ai, bot)) return false;
    WorldBossEncounter const fight = GetDoomwalkerEncounter(ai);
    if (!fight.active || bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return false;
    // The main tank and the tank he is hitting stand where they fight him.
    if (PlayerbotAI::IsTank(bot) && !DoomwalkerPolicy::TankSpreads(fight.boss->GetVictim() == bot, Karazhan::GetAttumenMainTank(ai) == bot))
        return false;
    DoomwalkerSlotPlan const plan = PlanDoomwalkerSlot(ai, fight);
    return plan.ok && DoomwalkerPolicy::MeleeRingOwnsMove(std::hypot(bot->GetPositionX() - plan.x, bot->GetPositionY() - plan.y),
        bot->CanReachWithMeleeAttack(fight.boss));
}

namespace
{
    struct PickupTaunt { char const* name = nullptr; uint32 id = 0; bool onVictim = false; };

    PickupTaunt TauntOf(Player* tank)
    {
        switch (tank->getClass())
        {
            case CLASS_DRUID:   return { "growl", 6795, false };
            case CLASS_WARRIOR: return { "taunt", 355, false };
            case CLASS_PALADIN: return { "righteous defense", 31789, true };
            default:            return {};
        }
    }

    bool TauntReaches(Player* tank, Unit* boss, Unit* victim, PickupTaunt const& taunt)
    {
        return taunt.onVictim ? sServerFacade.GetDistance2d(tank, victim) <= DoomwalkerPolicy::TAUNT_ALLY_RANGE :
            tank->GetDistance(boss, true, DIST_CALC_COMBAT_REACH) <= DoomwalkerPolicy::TAUNT_MELEE_RANGE;
    }
}

DoomwalkerPolicy::PickupStep OutlandWorldBoss::DoomwalkerPickup(PlayerbotAI* ai, std::string& spell, Unit*& target)
{
    using DoomwalkerPolicy::PickupStep;
    spell.clear();
    target = nullptr;
    Player* bot = ai ? ai->GetBot() : nullptr;
    // The class first: this trigger runs on every update of every bot in the fight.
    if (!bot || !PlayerbotAI::IsTank(bot) || !bot->IsAlive()) return PickupStep::None;
    WorldBossEncounter const fight = GetDoomwalkerEncounter(ai);
    if (!fight.active || bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return PickupStep::None;
    Unit* victim = fight.boss->GetVictim();
    if (!DoomwalkerPolicy::PickupNeeded(true, victim != nullptr, TankHolding(ai) != nullptr, fight.charging,
        fight.boss->HasAuraType(SPELL_AURA_MOD_TAUNT))) return PickupStep::None;
    if (EscapeMoving(ai) || NeedsEscape(ai)) return PickupStep::None;
    PickupTaunt const own = TauntOf(bot);
    Unit* tauntTarget = own.onVictim ? victim : fight.boss;
    bool const canTaunt = own.name && TauntReaches(bot, fight.boss, victim, own) &&
        ai->CanCastSpell(own.name, tauntTarget, 0, nullptr, false, false, false);
    bool otherFirst = false;
    if (canTaunt)
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref && !otherFirst; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!Living(bot, member) || member == bot || !PlayerbotAI::IsTank(member) || !member->GetPlayerbotAI() ||
                    member->GetObjectGuid().GetCounter() >= bot->GetObjectGuid().GetCounter()) continue;
                PickupTaunt const other = TauntOf(member);
                Unit* otherTarget = other.onVictim ? victim : fight.boss;
                otherFirst = other.name && member->HasSpell(other.id) && sServerFacade.IsSpellReady(member, other.id) &&
                    !member->hasUnitState(UNIT_STAT_STUNNED | UNIT_STAT_CONFUSED | UNIT_STAT_FLEEING) &&
                    TauntReaches(member, fight.boss, victim, other) &&
                    otherTarget && member->IsWithinLOSInMap(otherTarget);
            }
    PickupStep const step = DoomwalkerPolicy::PickupAction(canTaunt, otherFirst, bot->CanReachWithMeleeAttack(fight.boss));
    if (step == PickupStep::Taunt)
    {
        spell = own.name;
        target = tauntTarget;
    }
    return step;
}

void OutlandWorldBoss::DoomwalkerPickupSpot(PlayerbotAI* ai, float& x, float& y, float& z)
{
    Player* bot = ai->GetBot();
    Unit* boss = GetDoomwalkerEncounter(ai).boss;
    float const bx = boss->GetPositionX(), by = boss->GetPositionY();
    float const radius = DoomwalkerPolicy::MeleeRadius(bot->GetCombinedCombatReach(boss, true));
    float const base = std::atan2(bot->GetPositionY() - by, bot->GetPositionX() - bx);
    for (float turn : { 0.0f, 0.3f, -0.3f, 0.6f, -0.6f })
    {
        float const sx = bx + radius * std::cos(base + turn), sy = by + radius * std::sin(base + turn);
        float pz;
        if (!ValidSpot(ai, boss, sx, sy, pz, true)) continue;
        x = sx; y = sy; z = pz;
        return;
    }
    // A tank never stands still while he is on a caster: go without the ground checks.
    x = bx + radius * std::cos(base); y = by + radius * std::sin(base); z = boss->GetPositionZ();
}

// Earthquake survival (2026-10-27): the running quake is read from the 32686 aura on any
// group member (remaining time -> ticks left, cast time shared through the group's state);
// the next one is predicted from the last cast, else from aggro (Mark of Death aura 37125 is
// applied on Aggro). Same pattern as KazzakEnrageTiming.
QuakeTiming OutlandWorldBoss::DoomwalkerQuake(PlayerbotAI* ai)
{
    QuakeTiming timing;
    Player* bot = ai ? ai->GetBot() : nullptr;
    WorldBossEncounter const fight = bot ? GetDoomwalkerEncounter(ai) : WorldBossEncounter();
    if (!fight.active) return timing;
    uint32 const now = WorldTimer::getMSTime();
    auto value = ai->GetAiObjectContext()->GetValue<WorldBossState>("world boss state");
    Group* group = bot->GetGroup();
    int32 remaining = -1;
    uint32 cast = 0;
    auto look = [&](Unit* member)
    {
        if (remaining > 0 || !member) return;
        if (SpellAuraHolder* holder = member->GetSpellAuraHolder(SPELL_EARTHQUAKE))
        {
            remaining = holder->GetAuraDuration();
            cast = now - uint32(std::max(0, holder->GetAuraMaxDuration() - holder->GetAuraDuration()));
        }
    };
    look(fight.boss);
    look(bot);
    if (group)
        for (GroupReference* ref = group->GetFirstMember(); ref && remaining <= 0; ref = ref->next())
            if (Living(bot, ref->getSource())) look(ref->getSource());
    if (remaining > 0)
    {
        timing.active = true;
        timing.ticksLeft = DoomwalkerPolicy::QuakeTicksLeft(remaining);
        WorldBossState state = value->Get();
        if (!state.quakeCast || std::abs(int32(cast - state.quakeCast)) > 1000)
        {
            state.quakeCast = cast;
            value->Set(state);
        }
        return timing;
    }
    // Aggro: 37125's apply time (seconds), rounded early.
    uint32 sinceAggro = 0;
    bool engaged = false;
    if (SpellAuraHolder* mark = fight.boss->GetSpellAuraHolder(SPELL_MARK_OF_DEATH_AURA))
    {
        time_t const nowS = time(nullptr), applied = time_t(mark->GetAuraApplyTime());
        sinceAggro = (nowS > applied ? uint32(nowS - applied) * 1000 : 0) + 1000;
        engaged = true;
    }
    uint32 best = 0;
    auto consider = [&](uint32 seen)
    {
        if (!seen) return;
        uint32 const since = now - seen;
        // Ignore an earlier pull's quake (before this aggro) and stale state.
        if (since > uint32(3 * MINUTE * IN_MILLISECONDS) || (engaged && since > sinceAggro + 1000)) return;
        if (!best || since < now - best) best = seen;
    };
    consider(value->Get().quakeCast);
    if (group)
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !member->IsInWorld() || member->GetMapId() != bot->GetMapId()) continue;
            if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
                consider(memberAi->GetAiObjectContext()->GetValue<WorldBossState>("world boss state")->Get().quakeCast);
        }
    timing.prep = DoomwalkerPolicy::QuakePrepWindow(best != 0, best ? now - best : 0, engaged, sinceAggro);
    return timing;
}

bool OutlandWorldBoss::NatureTotemShaman(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_SHAMAN || !bot->IsAlive()) return false;
    Group* group = bot->GetGroup();
    if (!group) return true;
    // One totem per party (it is a party aura): the lowest-GUID living shaman bot of the subgroup.
    uint8 const subgroup = group->GetMemberGroup(bot->GetObjectGuid());
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!Living(bot, member) || member == bot || member->getClass() != CLASS_SHAMAN || !member->GetPlayerbotAI()) continue;
        if (group->GetMemberGroup(member->GetObjectGuid()) == subgroup &&
            member->GetObjectGuid().GetCounter() < bot->GetObjectGuid().GetCounter()) return false;
    }
    return true;
}

std::string OutlandWorldBoss::NatureResistSpell(PlayerbotAI* /*ai*/)
{
    // 2026-11-26 (verified against tbcmangos.spell_template and PlayerBotDamageLog.log):
    // Earthquake 32686 is Physical (SchoolMask=1), not Nature — Aspect of the Wild and Nature
    // Resistance Totem mitigated 0% across all 466 Earthquake ticks while stripping Aspect of
    // the Hawk (+155 AP) from Hunters and Windfury / Wrath of Air / Grace of Air totems from
    // Shamans. Keep the factory/trigger wired as a no-op so Hunters and Shamans use DPS buffs.
    return "";
}

std::string OutlandWorldBoss::QuakeHealSpell(PlayerbotAI* ai, Player*& target)
{
    target = nullptr;
    Player* bot = ai ? ai->GetBot() : nullptr;
    // Auto-repeat (a wand) never counts as busy (09:58 pull: Auto Shot kept hunters "casting").
    if (!bot || !PlayerbotAI::IsHeal(bot) || !bot->IsAlive() || bot->IsNonMeleeSpellCasted(false, false, true)) return "";
    if (!GetDoomwalkerEncounter(ai).active || EscapeMoving(ai) || NeedsEscape(ai)) return "";
    QuakeTiming const quake = DoomwalkerQuake(ai);
    // Before (2026-11-01 pull 15:35): if (!quake.active && !quake.prep) return "";
    // Anyone hurt now gets healed whenever a healer is free, not only 6 s before the next
    // possible quake: Lightning Wrath has no warning and lands in the recovery between quakes.
    Group* group = bot->GetGroup();
    if (!group) return "";
    uint8 const subgroup = group->GetMemberGroup(bot->GetObjectGuid());
    // Before (2026-10-27 09:58 pull): one best target and every spell aimed at it. At the first
    // tick every caster at 100% "projected" to die, so Flash of Light / Chain Heal / Prayer of
    // Healing landed as overheal and four casters died on the 4th tick at ~23%.
    struct Candidate { float priority; Player* member; };
    std::vector<Candidate> candidates;
    int partyHurt = 0;
    bool const active = quake.active;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!Living(bot, member)) continue;
        float const health = float(member->GetHealth()), maxHealth = float(member->GetMaxHealth());
        // Before (2026-11-01 pull 15:35): QuakeHealPriority for both, so a top-up skipped anyone at 90% or more.
        float const priority = active ? DoomwalkerPolicy::QuakeHealPriority(health, maxHealth, true, quake.ticksLeft) :
            DoomwalkerPolicy::PreHealPriority(health, maxHealth);
        if (priority >= 100.0f) continue;
        float const distance = sServerFacade.GetDistance2d(bot, member);
        // Prayer of Healing: party members within 30 yd of the priest with real missing health.
        if (group->GetMemberGroup(member->GetObjectGuid()) == subgroup && distance <= 30.0f &&
            DoomwalkerPolicy::QuakeDirectHealWorthIt(health, maxHealth)) ++partyHurt;
        if (distance > DoomwalkerPolicy::HEAL_REACH) continue;
        candidates.push_back({ priority, member });
    }
    if (candidates.empty()) return "";
    std::sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b) { return a.priority < b.priority; });
    auto const instant = [](char const* name)
    {
        std::string const spell = name;
        return spell == "renew" || spell == "rejuvenation" || spell == "power word: shield";
    };
    // Pre-heal runs all fight and outranks `world boss position` (86 over 80), so a healer that
    // has to move walks first: only instants go out, and a cast-time heal would stop the walk
    // inside the Overrun pick range (08:24 review). A target under 40% and a running quake still win.
    WorldBossState const walk = GetState(ai);
    bool const walking = walk.moveReserved && sServerFacade.isMoving(bot) &&
        std::hypot(bot->GetPositionX() - walk.moveX, bot->GetPositionY() - walk.moveY) > 2.0f;
    bool const walkFirst = !active && (walking || DoomwalkerSupportMove(ai) != DoomwalkerPolicy::SupportMove::None);
    // Most urgent first; each target gets only the spells that will not be wasted on it.
    // Before (2026-11-01 pull 15:35): six targets, with line of sight and the other healers'
    // casts checked for every hurt member first. Now the group is hurt most of the fight.
    int tried = 0;
    for (Candidate const& candidate : candidates)
    {
        if (tried >= 8) break;
        Player* member = candidate.member;
        if (member != bot && !bot->IsWithinLOSInMap(member)) continue;
        // Another healer already casting on it: leave it unless it is about to die.
        int busy = 0;
        for (GroupReference* other = group->GetFirstMember(); other; other = other->next())
        {
            Player* healer = other->getSource();
            if (!healer || healer == bot || !Living(bot, healer)) continue;
            if (Spell* cast = healer->GetCurrentSpell(CURRENT_GENERIC_SPELL))
                if (cast->m_targets.getUnitTarget() == member && IsPositiveSpell(cast->m_spellInfo, healer, member)) ++busy;
        }
        if (busy > 0 && candidate.priority > 10.0f) continue;
        ++tried;
        // A committed walk out of the pick range keeps going unless this is an emergency.
        // Before (2026-11-01 pull 15:35): the target was skipped outright, HoTs included.
        bool const walkHolds = (walkFirst || BandExitMoving(ai)) && DoomwalkerPolicy::BandExitHoldsCast(true, true, member->GetHealthPercent());
        bool const direct = DoomwalkerPolicy::QuakeDirectHealWorthIt(float(member->GetHealth()), float(member->GetMaxHealth()));
        // During a quake every HoT counts. Outside one, spread them: a HoT on someone who
        // already has one (from any healer) waits until the uncovered ones have theirs.
        bool const hotHere = active || !member->HasAuraType(SPELL_AURA_PERIODIC_HEAL);
        std::vector<char const*> spells;
        switch (bot->getClass())
        {
            case CLASS_PRIEST:
                if (partyHurt >= 3) spells.push_back("prayer of healing");
                // An absorb soaks a tick whatever the target's health; Weakened Soul blocks a re-cast.
                if (active && !ai->HasAura("weakened soul", member)) spells.push_back("power word: shield");
                if (hotHere && !ai->HasAura("renew", member, false, true)) spells.push_back("renew");
                if (direct)
                    for (char const* name : active ? std::vector<char const*>{ "flash heal", "greater heal" } : std::vector<char const*>{ "greater heal", "flash heal" })
                        spells.push_back(name);
                break;
            case CLASS_PALADIN:
                if (direct)
                    spells = active ? std::vector<char const*>{ "flash of light", "holy light" } : std::vector<char const*>{ "holy light", "flash of light" };
                break;
            case CLASS_DRUID:
                // Rejuvenation ticks through the quake even on a full target.
                if (hotHere && !ai->HasAura("rejuvenation", member, false, true)) spells.push_back("rejuvenation");
                if (direct) { spells.push_back("regrowth"); spells.push_back("healing touch"); }
                break;
            case CLASS_SHAMAN:
                // Slots are 10.8 yd apart: Chain Heal's jumps reach the neighbours.
                if (direct)
                    spells = active ? std::vector<char const*>{ "chain heal", "lesser healing wave" } : std::vector<char const*>{ "chain heal", "healing wave", "lesser healing wave" };
                break;
            default: return "";
        }
        for (char const* name : spells)
        {
            if (walkHolds && !instant(name)) continue;
            Player* recipient = std::string(name) == "prayer of healing" ? bot : member;
            uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
            if (id && bot->HasSpell(id) && ai->CanCastSpell(name, recipient, 0, nullptr, false, false, false))
            {
                target = recipient;
                return name;
            }
        }
    }
    return "";
}

// 2026-10-27 09:58 pull: casters at ~23% after the 3rd tick waited for a heal that never came.
bool OutlandWorldBoss::QuakeDeathRisk(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || !GetDoomwalkerEncounter(ai).active) return false;
    // Already immune.
    if (ai->HasAura("ice block", bot) || ai->HasAura("divine shield", bot)) return false;
    QuakeTiming const quake = DoomwalkerQuake(ai);
    return quake.active && DoomwalkerPolicy::QuakeDeathRisk(float(bot->GetHealth()), float(bot->GetMaxHealth()), quake.ticksLeft);
}

std::string OutlandWorldBoss::QuakeDefensiveSpell(PlayerbotAI* ai)
{
    if (!QuakeDeathRisk(ai)) return "";
    Player* bot = ai->GetBot();
    std::vector<char const*> spells;
    switch (bot->getClass())
    {
        case CLASS_MAGE:    spells = { "ice block", "ice barrier", "mana shield" }; break;
        case CLASS_PALADIN: spells = { "divine shield" }; break;
        case CLASS_PRIEST:  spells = { "desperate prayer" }; if (!ai->HasAura("weakened soul", bot)) spells.insert(spells.begin(), "power word: shield"); break;
        case CLASS_DRUID:   spells = { "barkskin" }; break;
        case CLASS_WARRIOR: spells = { "shield wall", "last stand" }; break;
        case CLASS_SHAMAN:  spells = { "shamanistic rage" }; break;
        default: break;
    }
    for (char const* name : spells)
    {
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        if (id && bot->HasSpell(id) && !ai->HasAura(name, bot) && ai->CanCastSpell(name, bot, 0, nullptr, false, false, false)) return name;
    }
    return "";
}

bool OutlandWorldBoss::DoomwalkerMainTankTaunt(PlayerbotAI* ai, Unit* target)
{
    WorldBossEncounter const fight = GetDoomwalkerEncounter(ai);
    if (!fight.active || !target || target != fight.boss) return false;
    Player* bot = ai->GetBot();
    Player* raidMainTank = Karazhan::GetAttumenMainTank(ai);
    Unit* victim = fight.boss->GetVictim();
    bool const victimIsTank = victim && victim->GetTypeId() == TYPEID_PLAYER && PlayerbotAI::IsTank(static_cast<Player*>(victim));
    // Before (2026-11-01 pull 15:35): DoomwalkerPolicy::TauntAllowedV2(true, victim == bot, raidMainTank == bot, victim == raidMainTank)
    return victimIsTank && DoomwalkerPolicy::TauntAllowedV3(true, victim == bot, raidMainTank == bot, victim == raidMainTank, victim->GetHealthPercent());
}

bool OutlandWorldBoss::KazzakMainTankTaunt(PlayerbotAI* ai, Unit* target)
{
    WorldBossEncounter const fight = GetKazzakEncounter(ai);
    if (!fight.active || !target || target != fight.boss || !TankHolding(ai)) return false;
    Player* bot = ai->GetBot();
    Player* raidMainTank = Karazhan::GetAttumenMainTank(ai);
    Unit* victim = fight.boss->GetVictim();
    return KazzakPolicy::TauntAllowedV2(true, victim == bot, raidMainTank == bot, victim == raidMainTank, bot->GetHealthPercent());
}

bool OutlandWorldBoss::NeedsPosition(PlayerbotAI* ai)
{
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    if (!fight.active || fight.charging) return false;
    Player* bot = ai->GetBot();
    // Before (2026-10-27 08:24 pull): every tank stayed wherever generic tanking put it;
    // Doomwalker's four tanks stood on one spot and Lightning Wrath chained through them.
    // if (PlayerbotAI::IsTank(bot) || bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return false;
    if (bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER)) return false;
    // Before (2026-10-27 09:07 pull): TankSpreads(victim == bot, MainTank(ai) == bot). MainTank
    // follows whoever he is hitting, so after an Overrun pickup by Bemvaen the real main tank
    // Ikpi counted as "spare" and was walked to a spread spot. Now the arbitration main tank
    // (raid flag / lowest GUID) is never moved, nor is the tank being hit.
    // Before (2026-11-01 Kazzak pulls): tanks returned false here on both bosses, so he stayed
    // facing the raid and spare tanks stood anywhere in his front arc.
    // if (PlayerbotAI::IsTank(bot) && !(fight.entry == NPC_DOOMWALKER && DoomwalkerPolicy::TankSpreads(...))) return false;
    // Now the main tank turns him once on the pull and then holds its spot, a spare tank he
    // is hitting does not move (its walks spun him, pull 14:30), and other spare tanks take
    // rear spots with melee.
    if (fight.entry == NPC_KAZZAK && PlayerbotAI::IsTank(bot))
    {
        bool const holder = fight.boss->GetVictim() == bot, main = Karazhan::GetAttumenMainTank(ai) == bot;
        if (holder || main) return holder && main && KazzakTurnDue(ai, fight);
    }
    if (PlayerbotAI::IsTank(bot) && fight.entry == NPC_DOOMWALKER &&
        !DoomwalkerPolicy::TankSpreads(fight.boss->GetVictim() == bot, Karazhan::GetAttumenMainTank(ai) == bot))
    {
        // 2026-11-26: Ikpi (.maintank while Jedut held the boss) stood stalled at mot=8, mov=0 on
        // the eastern slope (dd=33-48 yd) for 97 s. When .maintank is not holding the boss and is
        // stalled out of melee reach, let WorldBossPositionAction route him back onto the terrace.
        if (fight.boss->GetVictim() != bot && !bot->CanReachWithMeleeAttack(fight.boss) && !sServerFacade.isMoving(bot))
        {
            WorldBossState const st = GetState(ai);
            uint32 const since = st.lastMove ? WorldTimer::getMSTimeDiff(st.lastMove, WorldTimer::getMSTime()) : UINT32_MAX;
            return since >= DoomwalkerPolicy::MELEE_OUT_OF_REACH_HOLD_MS;
        }
        return false;
    }
    // Evacuated for Kazzak's Enrage: the escape owns movement until the aura drops.
    if (fight.entry == NPC_KAZZAK && KazzakVolleyHold(ai)) return false;
    WorldBossState const state = GetState(ai);
    if (state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0) return false;
    Player* mainTank = MainTank(ai);
    bool const settled = Settled(fight, mainTank);
    float const bossDistance = sServerFacade.GetDistance2d(bot, fight.boss);
    if (Support(ai, bot))
    {
        // Before (2026-10-27 08:24 pull): Doomwalker went through the ternary below
        // (DoomwalkerPolicy::SupportNeedsMove: 10.5 yd clump trigger for everyone, the
        // pick range ignored until the tank settled).
        if (fight.entry == NPC_DOOMWALKER) return DoomwalkerSupportMove(ai) != DoomwalkerPolicy::SupportMove::None;
        // Before (pull 15:07): healers only moved once the tank had settled, so on the pull they
        // stood below the crest, unable to see the tank, while it lost 77% in 4 s.
        if (KazzakHealerFollow(ai)) return true;
        // Before (pull 21:46): healers re-spaced 10-16 times a minute for the clump trigger.
        // float const nearest = Clearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), true);
        bool const spacing = fight.entry == NPC_DOOMWALKER || KazzakPolicy::SupportSpacingApplies(PlayerbotAI::IsHeal(bot));
        float const nearest = spacing ? Clearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), true) : 60.0f;
        bool const healerFar = HealerFar(ai, mainTank);
        return fight.entry == NPC_DOOMWALKER ?
            DoomwalkerPolicy::SupportNeedsMove(bossDistance, nearest, settled, SupportOuter(fight), healerFar) :
            KazzakPolicy::SupportNeedsMove(bossDistance, nearest, settled, SupportOuter(fight), healerFar);
    }
    // Melee: generic reach brings them into contact first, except straight through
    // Kazzak's front, which goes round a flank waypoint.
    if (fight.entry == NPC_KAZZAK && KazzakFrontApproach(ai)) return true;
    // Before (2026-10-27 09:07 pull): melee re-spaced whenever anyone came within 10.5 yd,
    // about once a second for the whole fight:
    // if (fight.entry == NPC_DOOMWALKER)
    //     return DoomwalkerPolicy::MeleeNeedsMove(Clearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), false));
    // Before (2026-11-01 pull 15:35): `if (!CanReachWithMeleeAttack) return false;` came first, so
    // `reach melee` brought melee in, and its chase ends inside his 18 yd reach, not at the ring.
    if (fight.entry == NPC_DOOMWALKER)
    {
        DoomwalkerSlotPlan const plan = PlanDoomwalkerSlot(ai, fight);
        if (plan.ok) return DoomwalkerSlotMoveDue(ai, fight, plan);
        if (!bot->CanReachWithMeleeAttack(fight.boss)) return false;
        return DoomwalkerPolicy::MeleeNeedsMove(Clearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), false));
    }
    if (!bot->CanReachWithMeleeAttack(fight.boss)) return false;
    return settled && KazzakPolicy::InCleaveArc(fight.boss->GetPositionX(), fight.boss->GetPositionY(),
        fight.boss->GetOrientation(), bot->GetPositionX(), bot->GetPositionY());
}

bool OutlandWorldBoss::GetPosition(PlayerbotAI* ai, float& x, float& y, float& z)
{
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    if (!fight.active || !NeedsPosition(ai)) return false;
    Player* bot = ai->GetBot();
    Unit* boss = fight.boss;
    bool const doomwalker = fight.entry == NPC_DOOMWALKER;
    if (!doomwalker && PlayerbotAI::IsTank(bot) && boss->GetVictim() == bot) return KazzakTurnSpot(ai, boss, x, y, z);
    Player* mainTank = MainTank(ai);
    bool const support = Support(ai, bot);
    bool const healer = PlayerbotAI::IsHeal(bot);
    if (!doomwalker && KazzakHealerFollow(ai)) return KazzakHealerSpot(ai, boss, mainTank, x, y, z);
    bool const settled = Settled(fight, mainTank);
    float const bx = boss->GetPositionX(), by = boss->GetPositionY(), bz = boss->GetPositionZ();
    float const px = bot->GetPositionX(), py = bot->GetPositionY();
    float const before = Clearance(ai, px, py, bot->GetPositionZ(), support);
    // Pulls 2026-10-27 09:07/09:11: the bot's fixed slot. Support walks round the ring when
    // the straight line would cut through the Overrun pick range; melee walk straight (no
    // frontal). Small angle/radius nudges cover uneven ground; otherwise the search below runs.
    // Before (2026-11-01 pull 15:35): if (doomwalker && settled)
    if (doomwalker && (settled || !support))
    {
        // 2026-11-26: if an out-of-reach melee/tank made no progress (stuck on the eastern/northern
        // terrace slope, e.g. Ikpi 97 s / Bemvaen 72 s), route via a slope-detour waypoint first.
        if (!support && !bot->CanReachWithMeleeAttack(boss) &&
            (GetState(ai).stuckTicks >= 2 || (PlayerbotAI::IsTank(bot) && Karazhan::GetAttumenMainTank(ai) == bot)) &&
            DoomwalkerStuckDetour(ai, x, y, z))
            return true;
        DoomwalkerSlotPlan const plan = PlanDoomwalkerSlot(ai, fight);
        if (plan.ok)
        {
            float angle = plan.angle;
            if (support && KazzakPolicy::SegmentDistance(px, py, plan.x, plan.y, bx, by) < DoomwalkerPolicy::SUPPORT_INNER_TRIGGER)
                angle = DoomwalkerPolicy::ArcWaypointAngle(std::atan2(py - by, px - bx), plan.angle);
            std::vector<float> const radii = support ? std::vector<float>{ 0.0f, 2.0f, -1.5f } : std::vector<float>{ 0.0f, -1.5f };
            for (float turn : { 0.0f, 0.1f, -0.1f, 0.2f, -0.2f })
                for (float dr : radii)
                {
                    float const radius = plan.radius + dr;
                    float const sx = bx + radius * std::cos(angle + turn), sy = by + radius * std::sin(angle + turn);
                    float pz;
                    if (!ValidSpot(ai, boss, sx, sy, pz, true)) continue;
                    if (healer && mainTank && mainTank != bot && !mainTank->IsWithinLOS(sx, sy, pz + 1.0f, true)) continue;
                    x = sx; y = sy; z = pz;
                    return true;
                }
        }
    }
    struct Spot { float x, y, score; };
    std::vector<Spot> spots, crowdedSpots;
    if (support)
    {
        float const inner = doomwalker ? DoomwalkerPolicy::SUPPORT_INNER : KazzakPolicy::SUPPORT_INNER;
        float const outer = SupportOuter(fight);
        // Before (2026-10-27 08:24 pull): doomwalker ? DoomwalkerPolicy::SUPPORT_SPACING (12 yd) : ...
        float const spacing = doomwalker ? DoomwalkerPolicy::RANGED_SPACING : KazzakPolicy::SUPPORT_SPACING;
        float const bossDistance = std::hypot(px - bx, py - by);
        // Kazzak's Thunderclap and Doomwalker's Overrun pick range apply before the tank
        // settles; otherwise separate locally instead of chasing a boss that is still moving.
        // Before (2026-10-27 08:24 pull): settled || (!doomwalker && bossDistance < KazzakPolicy::SUPPORT_INNER_TRIGGER)
        bool const ring = settled || bossDistance < (doomwalker ? DoomwalkerPolicy::SUPPORT_INNER_TRIGGER : KazzakPolicy::SUPPORT_INNER_TRIGGER);
        // No spot with chain clearance: leaving the pick range (or regaining heal range)
        // still beats standing still (48 healer no_safe_spot results inside it on 10-27).
        bool const acceptCrowded = doomwalker && DoomwalkerPolicy::SupportMoveAcceptsCrowdedSpot(DoomwalkerSupportMove(ai));
        float const cx = ring ? bx : px, cy = ring ? by : py;
        std::vector<float> const radii = ring ?
            std::vector<float>{ inner + 0.5f, inner + (outer - inner) * 0.5f, outer - 0.5f } :
            std::vector<float>{ 5.0f, 9.0f, 13.0f };
        for (float radius : radii)
            for (int step = 0; step < 36; ++step)
            {
                float const angle = step * (2.0f * M_PI_F / 36.0f);
                float const sx = cx + radius * std::cos(angle), sy = cy + radius * std::sin(angle);
                float const spotBoss = std::hypot(sx - bx, sy - by);
                if (spotBoss < inner || (settled && spotBoss > outer)) continue;
                if (healer && mainTank && mainTank != bot &&
                    std::hypot(sx - mainTank->GetPositionX(), sy - mainTank->GetPositionY()) > DoomwalkerPolicy::HEAL_RANGE) continue;
                float const clearance = Clearance(ai, sx, sy, bz, true);
                // Before (2026-10-27 08:24 pull): if (clearance < spacing) continue;
                bool const crowded = clearance < spacing;
                if (crowded && !acceptCrowded) continue;
                float const travel = std::hypot(sx - px, sy - py);
                // Before (pull 21:46): KazzakPolicy::SupportScore weighed clearance x10 against
                // travel x0.25, so healers crossed Kazzak to the far side of the ring.
                if (!doomwalker && bossDistance >= KazzakPolicy::SUPPORT_INNER_TRIGGER &&
                    !KazzakPolicy::SupportPathClear(KazzakPolicy::SegmentDistance(px, py, sx, sy, bx, by))) continue;
                // 2026-11-26 (Sholse 20:24:37): Doomwalker fallback support spots also must never
                // cut straight through his Overrun pick range (walked Sholse from 34.7 to 10.9 yd).
                if (doomwalker && bossDistance >= DoomwalkerPolicy::SUPPORT_INNER_TRIGGER &&
                    KazzakPolicy::SegmentDistance(px, py, sx, sy, bx, by) < DoomwalkerPolicy::SUPPORT_INNER_TRIGGER) continue;
                // Before (2026-10-27 08:24 pull): DoomwalkerPolicy::SupportScore (clearance x10, travel x0.25).
                Spot const spot{ sx, sy, doomwalker ? DoomwalkerPolicy::SupportScoreV2(clearance, spotBoss, travel, healer) :
                    KazzakPolicy::SupportScoreV2(clearance, spotBoss, travel, healer) };
                (crowded ? crowdedSpots : spots).push_back(spot);
            }
    }
    else if (!doomwalker && KazzakFrontApproach(ai))
    {
        // Pull 2026-10-26 21:00: Welilan ran straight up the raid side into Kazzak's
        // face and died 1 s later. Go round, staying outside Thunderclap/Cleave.
        float const facing = boss->GetOrientation();
        float const bearing = std::atan2(py - by, px - bx) - facing;
        float const side = std::atan2(std::sin(bearing), std::cos(bearing));
        float const flank = KazzakPolicy::FlankAngle(facing, side);
        float const behind = side >= 0.0f ? 1.0f : -1.0f;
        // Already inside the Thunderclap ring: any sideways step beats standing in front.
        bool const inside = std::hypot(px - bx, py - by) < KazzakPolicy::SUPPORT_INNER_TRIGGER;
        for (float radius : { KazzakPolicy::FLANK_RADIUS, KazzakPolicy::FLANK_RADIUS + 6.0f })
            for (float turn : { 0.0f, 0.3f, 0.6f })
            {
                float const angle = flank + behind * turn;
                float const sx = bx + radius * std::cos(angle), sy = by + radius * std::sin(angle);
                if (!inside && !KazzakPolicy::FlankPathClear(KazzakPolicy::SegmentDistance(px, py, sx, sy, bx, by))) continue;
                spots.push_back({ sx, sy, -std::hypot(sx - px, sy - py) });
            }
    }
    else
    {
        float const reach = bot->GetCombinedCombatReach(boss, true);
        float const radius = doomwalker ? DoomwalkerPolicy::MeleeRadius(reach) : KazzakPolicy::MeleeRadius(reach);
        for (int step = 0; step < 36; ++step)
        {
            float const angle = boss->GetOrientation() + step * (2.0f * M_PI_F / 36.0f);
            float const sx = bx + radius * std::cos(angle), sy = by + radius * std::sin(angle);
            float const travel = std::hypot(sx - px, sy - py);
            if (doomwalker)
            {
                float const clearance = Clearance(ai, sx, sy, bz, false);
                if (!DoomwalkerPolicy::MeleeSpotWorthIt(before, clearance)) continue;
                spots.push_back({ sx, sy, DoomwalkerPolicy::MeleeScore(clearance, travel) });
            }
            else
            {
                if (!KazzakPolicy::MeleeSpotValid(bx, by, boss->GetOrientation(), sx, sy)) continue;
                spots.push_back({ sx, sy, KazzakPolicy::MeleeScore(KazzakPolicy::OffFacing(bx, by, boss->GetOrientation(), sx, sy), travel) });
            }
        }
    }
    auto pick = [&](std::vector<Spot>& list)
    {
        std::sort(list.begin(), list.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
        uint32 validated = 0;
        for (Spot const& spot : list)
        {
            // Height/LoS/hostile checks are the expensive part; only test the best few.
            if (++validated > 16) break;
            float pz;
            if (!ValidSpot(ai, boss, spot.x, spot.y, pz, true)) continue;
            if (healer && mainTank && mainTank != bot && !mainTank->IsWithinLOS(spot.x, spot.y, pz + 1.0f, true)) continue;
            x = spot.x; y = spot.y; z = pz;
            return true;
        }
        return false;
    };
    // Spots with chain clearance first; crowded ones only for an urgent Doomwalker move.
    return pick(spots) || (!crowdedSpots.empty() && pick(crowdedSpots));
}

DoomwalkerPolicy::SupportMove OutlandWorldBoss::DoomwalkerSupportMove(PlayerbotAI* ai)
{
    using DoomwalkerPolicy::SupportMove;
    WorldBossEncounter const fight = GetDoomwalkerEncounter(ai);
    Player* bot = ai->GetBot();
    if (!fight.active || fight.charging || !Support(ai, bot)) return SupportMove::None;
    // The bot he is hitting (after Overrun's AttackClosestEnemy) stays put for the
    // taunt instead of dragging him through the support band.
    if (fight.boss->GetVictim() == bot) return SupportMove::None;
    Player* mainTank = MainTank(ai);
    WorldBossState const state = GetState(ai);
    uint32 const since = state.lastMove ? WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) : UINT32_MAX;
    float const bossDistance = sServerFacade.GetDistance2d(bot, fight.boss);
    bool const settled = Settled(fight, mainTank), healerFar = HealerFar(ai, mainTank), healer = PlayerbotAI::IsHeal(bot);
    bool const quake = fight.boss->HasAura(SPELL_EARTHQUAKE) || bot->HasAura(SPELL_EARTHQUAKE);
    float const outer = SupportOuter(fight);
    // Pulls 2026-10-27 09:07/09:11: a fixed slot replaces the clump-triggered re-spacing
    // (Lightning Wrath grows x1.5 per jump, so clusters kill). Leaving the pick range comes first.
    if (bossDistance < DoomwalkerPolicy::SUPPORT_INNER_TRIGGER) return SupportMove::BandExit;
    DoomwalkerSlotPlan const plan = PlanDoomwalkerSlot(ai, fight);
    if (plan.ok) return DoomwalkerSlotMoveDue(ai, fight, plan) ? SupportMove::Slot : SupportMove::None;
    // Fallback without a slot (no group roster): the 08:24 review rules.
    // The group walk in Clearance is only needed when nothing else moves the bot.
    SupportMove const move = DoomwalkerPolicy::SupportMoveReason(bossDistance, 60.0f, settled, outer, healerFar, healer, quake, since);
    if (move != SupportMove::None) return move;
    return DoomwalkerPolicy::SupportMoveReason(bossDistance,
        Clearance(ai, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), true), settled, outer, healerFar, healer, quake, since);
}

bool OutlandWorldBoss::BandExitMoving(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || bot->GetMapId() != MAP_OUTLAND) return false;
    WorldBossState const state = GetState(ai);
    if (!state.bandExit || !state.moveReserved || !state.lastMove || !sServerFacade.isMoving(bot)) return false;
    if (WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) > DoomwalkerPolicy::BAND_EXIT_COMMIT_MS) return false;
    return std::hypot(bot->GetPositionX() - state.moveX, bot->GetPositionY() - state.moveY) > 2.0f;
}

bool OutlandWorldBoss::SlotCommitMoving(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || bot->GetMapId() != MAP_OUTLAND) return false;
    WorldBossState const state = GetState(ai);
    if (!state.slotCommit || !state.moveReserved || !state.lastMove || !sServerFacade.isMoving(bot)) return false;
    if (WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) > DoomwalkerPolicy::BAND_EXIT_COMMIT_MS) return false;
    return std::hypot(bot->GetPositionX() - state.moveX, bot->GetPositionY() - state.moveY) > 2.0f;
}

bool OutlandWorldBoss::HasLivingHealer(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!group) return false;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        if (Living(bot, ref->getSource()) && PlayerbotAI::IsHeal(ref->getSource()))
            return true;
    return false;
}

bool OutlandWorldBoss::DoomwalkerStuckDetour(PlayerbotAI* ai, float& x, float& y, float& z)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    WorldBossEncounter const fight = bot ? GetDoomwalkerEncounter(ai) : WorldBossEncounter();
    if (!fight.active) return false;
    float const px = bot->GetPositionX(), py = bot->GetPositionY(), pz = bot->GetPositionZ();
    float const bx = fight.boss->GetPositionX(), by = fight.boss->GetPositionY();
    float const toBoss = std::atan2(by - py, bx - px);
    auto trySpot = [&](float cx, float cy) -> bool
    {
        float cz = pz;
        bot->UpdateAllowedPositionZ(cx, cy, cz);
        if (!std::isfinite(cz) || std::fabs(cz - pz) > 6.5f) return false;
        if (UnpulledNear(ai, fight.boss, cx, cy)) return false;
        x = cx; y = cy; z = cz;
        return true;
    };
    // First try stepping toward Doomwalker's flat terrace center (-3563.34, 233.89) to climb off
    // the eastern/northern perimeter slope, then angled flank detours around the boss direction.
    float const toCenter = std::atan2(DOOMWALKER_SPAWN_Y - py, DOOMWALKER_SPAWN_X - px);
    float const centerDist = std::hypot(DOOMWALKER_SPAWN_X - px, DOOMWALKER_SPAWN_Y - py);
    if (centerDist > 8.0f)
    {
        float const step = std::min(18.0f, centerDist);
        if (trySpot(px + step * std::cos(toCenter), py + step * std::sin(toCenter))) return true;
    }
    for (float turn : { 0.9f, -0.9f, 1.4f, -1.4f, 0.45f, -0.45f })
        for (float step : { 16.0f, 10.0f })
            if (trySpot(px + step * std::cos(toBoss + turn), py + step * std::sin(toBoss + turn)))
                return true;
    DoomwalkerPickupSpot(ai, x, y, z);
    return true;
}
