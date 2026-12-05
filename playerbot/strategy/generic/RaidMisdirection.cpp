#include "playerbot/playerbot.h"
#include "RaidMisdirection.h"
#include "RaidMisdirectionPolicy.h"
#include "KarazhanDungeonHelpers.h"
#include "GruulDungeonHelpers.h"
#include "SerpentshrineHelpers.h"
#include "TempestKeepHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
namespace MP = ai::RaidMisdirectionPolicy;

namespace
{
    // Raid bosses are rank 3. 5-man dungeon bosses are plain elites, so there they are the
    // skull-level creatures: at least MP::DUNGEON_BOSS_LEVEL_GAP above the tank (2026-11-07).
    bool IsBoss(Unit* unit, Player* tank)
    {
        if (!unit || !unit->IsAlive() || !unit->IsCreature()) return false;
        Creature* creature = static_cast<Creature*>(unit);
        if (creature->IsWorldBoss()) return true;
        return !creature->IsPet() && creature->IsElite() && tank->GetMap() && tank->GetMap()->IsDungeon() &&
            !tank->GetMap()->IsRaid() &&
            MP::SkullLevel(int(creature->GetLevel()), int(tank->GetLevel()));
    }

    // The boss the tank is fighting: its own target, else a boss swinging at it.
    Unit* TankBoss(Player* tank)
    {
        if (IsBoss(tank->GetVictim(), tank)) return tank->GetVictim();
        for (Unit* attacker : tank->getAttackers())
            if (IsBoss(attacker, tank)) return attacker;
        return nullptr;
    }

    // Encounters that elect their own main tank (it follows native aggro, so it can differ
    // from the group flag / lowest-GUID tank): Gruul. 2026-11-07 pulls put Misdirection on
    // the off-tank while the boss was on the other tank.
    Player* EncounterMainTank(PlayerbotAI* ai, Group* group)
    {
        Player* bot = ai->GetBot();
        // Hydross (2026-11-14): after each threat wipe the tank of the new form gets it,
        // not the old tank he is still swinging at.
        if (Player* hydross = Serpentshrine::HydrossMisdirectionTank(ai)) return hydross;
        // Lady Vashj (2026-11-14): her elected main tank, on the pull and after the phase 3 threat wipe.
        if (Player* vashj = Serpentshrine::VashjMisdirectionTank(ai)) return vashj;
        if (bot->GetMapId() != 565) return nullptr;
        ObjectGuid const main = ai->GetAiObjectContext()->GetValue<GruulsLair::GruulState>("gruul state")->Get().main;
        if (!main) return nullptr;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* member = ref->getSource())
                if (member->GetObjectGuid() == main && member->IsAlive() && member->IsInWorld() && member->GetMap() == bot->GetMap())
                    return member;
        return nullptr;
    }

    // Every other boss (2026-11-07): the group tank a boss is actually attacking. The
    // `.maintank` / generic main tank wins when it holds one, else the lowest-GUID holder,
    // so a tank that was handed the boss (swap, council boss, add) still gets the threat.
    Player* BossHolder(PlayerbotAI* ai, Group* group)
    {
        Player* bot = ai->GetBot();
        Player* generic = Karazhan::GetAttumenMainTank(ai);
        Player* best = nullptr;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !member->IsAlive() || !member->IsInWorld() || member->GetMap() != bot->GetMap() ||
                !PlayerbotAI::IsTank(member))
                continue;
            Unit* boss = TankBoss(member);
            if (!boss || boss->GetVictim() != member) continue;
            if (member == generic) return member;
            if (!best || member->GetObjectGuid() < best->GetObjectGuid()) best = member;
        }
        return best;
    }

    bool CanCastOn(Player* hunter, Player* tank)
    {
        return hunter->IsAlive() && hunter->IsInWorld() && hunter->GetMapId() == tank->GetMapId() && !hunter->IsMounted() &&
            hunter->HasSpell(MP::SPELL_MISDIRECTION) && hunter->IsSpellReady(MP::SPELL_MISDIRECTION) &&
            sServerFacade.GetDistance2d(hunter, tank) <= MP::RANGE && hunter->IsWithinLOSInMap(tank);
    }
}

Player* RaidMisdirection::PullTarget(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_HUNTER) return nullptr;
    Group* group = bot->GetGroup();
    if (!group || !bot->GetMap() || !bot->GetMap()->IsDungeon()) return nullptr; // raid or 5-man instance only
    if (bot->GetMapId() == Serpentshrine::MAP_SERPENTSHRINE && bot->IsInCombat())
    {
        auto const morogrim = Serpentshrine::GetMorogrimEncounter(ai);
        // The pull hunter can redirect normally. Save the other cooldown once the boss is secured.
        if (morogrim.collector && morogrim.dpsEverOpened) return nullptr;
    }
    // 2026-12-02: Hydross keeps it for the pickups (pull, first 12 s after each change).
    if (Serpentshrine::HydrossMisdirectionHeld(ai)) return nullptr;
    Unit* boss = nullptr;
    Player* tank = nullptr;
    // Before 2026-11-28: bool const leotheras = Serpentshrine::LeotherasMisdirection(ai, boss, tank);
    // Lurker Below adds use the same shape: the add to shoot and the tank to give it to.
    bool const guardianPickup = Serpentshrine::LurkerMisdirection(ai, boss, tank);
    bool const leotherasPickup = !guardianPickup && Serpentshrine::LeotherasMisdirection(ai, boss, tank);
    bool const caribdisPickup = !guardianPickup && !leotherasPickup && Serpentshrine::CaribdisMisdirection(ai, boss, tank);
    bool const tidalvessPickup = !guardianPickup && !leotherasPickup && !caribdisPickup && Serpentshrine::TidalvessMisdirection(ai, boss, tank);
    bool const bossPickup = !guardianPickup && !leotherasPickup && !caribdisPickup && !tidalvessPickup &&
        Serpentshrine::KarathressBossPickupMisdirection(ai, boss, tank);
    // 2026-12-01: Kael'thas, Grand Astromancer Capernian: Misdirection onto her warlock tank.
    Unit* capernian = nullptr;
    Player* capernianWarlock = nullptr;
    bool const capernianPickup = !guardianPickup && !leotherasPickup && !caribdisPickup && !tidalvessPickup && !bossPickup &&
        TempestKeep::CapernianMisdirection(ai, capernian, capernianWarlock);
    if (capernianPickup)
    {
        boss = capernian;
        tank = capernianWarlock;
    }
    // 2026-12-01: one hunter keeps its Misdirection for Capernian's warlock tank (not the other advisors' tanks).
    if (!capernianPickup && TempestKeep::CapernianMisdirectionReserved(ai)) return nullptr;
    // 2026-12-01 (21:37 pull): Longbow's dedicated hunter tank never transfers threat off itself.
    if (TempestKeep::KaelLongbowHunterReserved(ai)) return nullptr;
    // 2026-12-04 (15:53 pull): Lady Vashj Phase 2 loose/new Coilfang Elites redirected onto their assigned tank.
    Unit* vashjElite = nullptr;
    Player* vashjEliteTank = nullptr;
    bool const vashjElitePickup = !guardianPickup && !leotherasPickup && !caribdisPickup && !tidalvessPickup &&
        !bossPickup && !capernianPickup && Serpentshrine::VashjEliteMisdirection(ai, vashjElite, vashjEliteTank);
    if (vashjElitePickup)
    {
        boss = vashjElite;
        tank = vashjEliteTank;
    }
    bool const councilPickup = caribdisPickup || tidalvessPickup;
    // Before (2026-12-01): bool const assignedPickup = guardianPickup || leotherasPickup || councilPickup || bossPickup;
    bool const assignedPickup = guardianPickup || leotherasPickup || councilPickup || bossPickup || capernianPickup || vashjElitePickup;
    if (!assignedPickup)
    {
        if (bot->GetMapId() == TempestKeep::MAP_THE_EYE)
        {
            auto const tk = TempestKeep::GetActiveEncounter(ai);
            if (tk.active && tk.kind == TempestKeep::Boss::Kaelthas && tk.kaelPhase == ai::KaelthasPolicy::Phase::Weapons)
                tank = tk.weaponAoeTank ? tk.weaponAoeTank : tk.devastationTank;
        }
        if (!tank) tank = EncounterMainTank(ai, group);
        if (!tank) tank = BossHolder(ai, group);
        if (!tank) tank = Karazhan::GetAttumenMainTank(ai);
    }
    if (!tank || tank == bot || !tank->IsAlive() || tank->IsMounted() || tank->HasAura(MP::SPELL_ON_TANK) || !CanCastOn(bot, tank)) return nullptr;
    // Any cast in progress or the global cooldown would refuse it; the next tick retries.
    SpellEntry const* spell = sServerFacade.LookupSpellInfo(MP::SPELL_MISDIRECTION);
    if (!spell || bot->HasGCD(spell) || bot->IsNonMeleeSpellCasted(false, false, true)) return nullptr;
    // Encounter pickups give us the actual shoot target and enforce their own
    // threat/timing window (e.g. post-Whirlwind or Demon tanking outside melee).
    // On Karathress `@tank attack`, pre-cast the friendly Misdirection buff on the tank
    // before the tank reaches melee (no pull until combat starts); during Karathress
    // combat allow casting the 30 s friendly buff up to 65 yd from the boss so hunters
    // standing back on pull still MD immediately as they move into shot range.
    if (!assignedPickup) boss = TankBoss(tank);
    bool const prePullCouncil = councilPickup && boss && !boss->IsInCombat();
    float const pickupRange = (councilPickup || bossPickup) ? 65.0f : vashjElitePickup ? 55.0f : 37.0f;
    if (!boss || (!prePullCouncil && !boss->IsInCombat()) ||
        (!assignedPickup && !MP::TankEngaged(boss->GetVictim() == tank, tank->CanReachWithMeleeAttack(boss))) ||
        (assignedPickup && !prePullCouncil && (!bot->IsWithinLOSInMap(boss) || !bot->IsWithinDistInMap(boss, pickupRange)))) return nullptr;
    if (!assignedPickup && !MP::PullWindow(sServerFacade.GetThreatManager(boss).getThreat(tank))) return nullptr;
    uint32 lowest = bot->GetObjectGuid().GetCounter();
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        // 2026-11-28 (Leotheras fourth pass): the hunter keeping Misdirection for the Demon pickup
        // does not take a Humanoid turn, so it must not block the other hunters' turn either.
        if (member && member != bot && member->getClass() == CLASS_HUNTER && !member->isRealPlayer() && member->GetPlayerbotAI() &&
            CanCastOn(member, tank) && (!assignedPickup || prePullCouncil || (member->IsWithinLOSInMap(boss) &&
                member->IsWithinDistInMap(boss, pickupRange) && member->GetMap() == boss->GetMap() &&
                !member->HasAura(37676) && !member->HasAura(37749))) &&
            !(leotherasPickup && Serpentshrine::LeotherasMisdirectionReserved(ai, member)) &&
            !(capernianPickup && !member->IsSpellReady(MP::SPELL_MISDIRECTION)) &&
            !TempestKeep::KaelLongbowHunterReserved(member->GetPlayerbotAI()))
            lowest = std::min(lowest, member->GetObjectGuid().GetCounter());
    }
    return MP::MyTurn(bot->GetObjectGuid().GetCounter(), lowest) ? tank : nullptr;
}

bool RaidMisdirectionTrigger::IsActive() { return RaidMisdirection::PullTarget(ai) != nullptr; }
bool RaidMisdirectionAction::isUseful() { return RaidMisdirection::PullTarget(ai) != nullptr; }

bool RaidMisdirectionAction::Execute(Event&)
{
    Player* tank = RaidMisdirection::PullTarget(ai);
    if (!tank) return false;
    Unit* guard = nullptr;
    Player* guardTank = nullptr;
    bool const caribdisPickup = Serpentshrine::CaribdisMisdirection(ai, guard, guardTank) && guardTank == tank;
    bool const tidalvessPickup = !caribdisPickup && Serpentshrine::TidalvessMisdirection(ai, guard, guardTank) && guardTank == tank;
    bool const bossPickup = !caribdisPickup && !tidalvessPickup &&
        Serpentshrine::KarathressBossPickupMisdirection(ai, guard, guardTank) && guardTank == tank;
    bool const vashjElitePickup = !caribdisPickup && !tidalvessPickup && !bossPickup &&
        Serpentshrine::VashjEliteMisdirection(ai, guard, guardTank) && guardTank == tank;
    bool const cast = ai->CastSpell(MP::SPELL_MISDIRECTION, tank);
    GroupBotTrace::LogReason(ai, "raid_misdirection", cast ? "cast" : "cast_failed", tank,
        caribdisPickup ? "pickup=caribdis" : tidalvessPickup ? "pickup=tidalvess" :
        bossPickup ? "pickup=karathress_replacement" : vashjElitePickup ? "pickup=vashj_elite" : "");
    return cast;
}
