#include "playerbot/playerbot.h"
#include "RaidTankPoolHelpers.h"
#include "OfftankStrategy.h"
#include "RaidTrashCcHelpers.h"
#include "TempestKeepTrashPolicy.h"
#include "TempestKeepTrashStrategy.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/actions/PullCcActions.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "playerbot/strategy/values/RtiTargetValue.h"
#include "playerbot/strategy/values/TargetValue.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include <algorithm>
#include <set>
#include <sstream>

using namespace ai;
using namespace ai::RaidTankPool;
namespace P = ai::RaidTankPoolPolicy;

namespace
{
    constexpr uint32 SCAN_INTERVAL_MS = 250;
    constexpr float SCAN_RANGE = 100.0f;

    uint64 Raw(ObjectGuid guid) { return guid.GetRawValue(); }

    bool IsInstanceMap(Player const* bot)
    {
        return bot && bot->GetMap() && (bot->GetMap()->IsDungeon() || bot->GetMap()->IsRaid());
    }

    std::vector<Player*> LivingGroupMembers(PlayerbotAI* ai)
    {
        std::vector<Player*> out;
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || !bot->IsInWorld()) return out;
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* p = ref->getSource();
                if (!p || !p->IsInWorld() || !p->IsAlive() || p->GetMap() != bot->GetMap()) continue;
                out.push_back(p);
            }
        }
        std::sort(out.begin(), out.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return out;
    }

    void Share(PlayerbotAI* ai, RaidTankPoolState const& state)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot) return;
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* p = ref->getSource();
                if (p && p->IsInWorld() && p->GetMap() == bot->GetMap() && p->GetPlayerbotAI())
                    p->GetPlayerbotAI()->GetAiObjectContext()->GetValue<RaidTankPoolState>("raid tank pool state")->Set(state);
            }
        }
        else
        {
            ai->GetAiObjectContext()->GetValue<RaidTankPoolState>("raid tank pool state")->Set(state);
        }
    }

    bool HasAnyCcOnUnit(PlayerbotAI* ai, Player* bot, Unit* u)
    {
        return IsPullCcApplied(ai, u) ||
            PossibleAttackTargetsValue::HasBreakableCC(u, bot) ||
            PossibleAttackTargetsValue::HasUnBreakableCC(u, bot);
    }

    bool IsPoolCcEmergencyHealer(PlayerbotAI* ai, Unit* u)
    {
        if (!ai || !u || !u->IsAlive() || !u->IsInCombat()) return false;
        Player* bot = ai->GetBot();
        if (!bot || !bot->GetGroup()) return false;
        if (HasAnyCcOnUnit(ai, bot, u)) return false;
        if (RaidTrashCc::HasActivePoolCcController(ai, u)) return false;
        Unit* victim = u->GetVictim();
        Player* victimPlayer = victim ? victim->GetBeneficiaryPlayer() : nullptr;
        return victimPlayer && victimPlayer->IsInWorld() && victimPlayer->IsAlive() &&
            victimPlayer->GetMap() == bot->GetMap() &&
            victimPlayer->GetGroup() == bot->GetGroup() &&
            PlayerbotAI::IsHeal(victimPlayer) &&
            u->CanReachWithMeleeAttack(victim);
    }

    std::set<uint64> ManualCcMarkedGuids(PlayerbotAI* ai, Group* group, std::vector<Player*> const& members)
    {
        std::set<uint64> marked;
        if (!group || !ai) return marked;
        for (Player* m : members)
        {
            PlayerbotAI* mai = m->GetPlayerbotAI();
            if (!mai || mai->IsRealPlayer()) continue;
            std::string const rti = mai->GetAiObjectContext()->GetValue<std::string>("rti cc")->Get();
            int const idx = RtiTargetValue::GetRtiIndex(rti);
            if (idx >= 0 && idx < 7)
            {
                if (ObjectGuid const guid = group->GetTargetIcon(idx))
                {
                    Unit* u = ai->GetUnit(guid);
                    if (!u || CanBotControlTarget(mai, u))
                        marked.insert(Raw(guid));
                }
            }
        }
        if (ObjectGuid const moon = group->GetTargetIcon(4))
        {
            Unit* u = ai->GetUnit(moon);
            if (!u || IsManualCcMarkControllable(ai, u, 4))
                marked.insert(Raw(moon));
        }
        return marked;
    }

    bool AnyGroupBotOverridden(std::vector<Player*> const& members)
    {
        for (Player* m : members)
        {
            PlayerbotAI* mai = m->GetPlayerbotAI();
            if (mai && !mai->IsRealPlayer() && IsOfftankOverridden(mai))
                return true;
        }
        return false;
    }

    void CollectEngagedMobs(PlayerbotAI* ai, std::vector<Player*> const& members,
                            std::set<uint64> const& manualMarked,
                            std::vector<Unit*>& outMobs, std::set<uint64>& outPoolEmergency)
    {
        outMobs.clear();
        outPoolEmergency.clear();
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        std::set<uint64> seen;

        auto inOurGroup = [&](Unit const* u) -> bool
        {
            if (!u) return false;
            Unit const* owner = u->GetOwner();
            Player const* p = u->IsPlayer() ? static_cast<Player const*>(u) :
                (owner && owner->IsPlayer() ? static_cast<Player const*>(owner) : nullptr);
            if (!p) return false;
            if (p == bot) return true;
            return group && group->IsMember(p->GetObjectGuid());
        };

        auto consider = [&](Unit* u)
        {
            if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature()) return;
            if (u->GetMap() != bot->GetMap() || !bot->CanAttack(u)) return;
            if (u->IsControlledByPlayer()) return;
            if (u->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE)) return;
            CreatureInfo const* cinfo = static_cast<Creature const*>(u)->GetCreatureInfo();
            if (!cinfo || cinfo->CreatureType == CREATURE_TYPE_CRITTER ||
                cinfo->CreatureType == CREATURE_TYPE_NOT_SPECIFIED ||
                cinfo->CreatureType == CREATURE_TYPE_TOTEM)
                return;
            if (static_cast<Creature const*>(u)->IsTotem()) return;
            if (!u->IsInCombat()) return;

            uint64 const raw = Raw(u->GetObjectGuid());
            if (!seen.insert(raw).second) return;

            if (HasAnyCcOnUnit(ai, bot, u)) return;
            if (TempestKeepTrash::IsSmithClaimedForMindControl(ai, u)) return;

            ObjectGuid const skullGuid = group ? group->GetTargetIcon(7) : ObjectGuid();
            bool const isSkull = skullGuid && u->GetObjectGuid() == skullGuid;
            if (!isSkull && manualMarked.count(raw) > 0) return;

            if (RaidTrashCc::IsPoolCcTarget(ai, u))
            {
                if (!IsPoolCcEmergencyHealer(ai, u)) return;
                outPoolEmergency.insert(raw);
            }
            outMobs.push_back(u);
        };

        for (Player* m : members)
        {
            for (Unit* a : m->getAttackers()) consider(a);
            consider(m->GetVictim());
            if (Pet* pet = m->GetPet())
            {
                if (pet->IsInWorld() && pet->IsAlive())
                {
                    for (Unit* a : pet->getAttackers()) consider(a);
                    consider(pet->GetVictim());
                }
            }
        }

        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, SCAN_RANGE);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, SCAN_RANGE);
        for (Unit* u : nearby)
        {
            if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature() || !u->IsInCombat()) continue;
            if (!bot->CanAttack(u)) continue;
            bool fightingUs = inOurGroup(u->GetVictim());
            if (!fightingUs)
            {
                ThreatList const& tl = u->getThreatManager().getThreatList();
                for (HostileReference* ref : tl)
                {
                    if (ref && inOurGroup(ref->getTarget()))
                    {
                        fightingUs = true;
                        break;
                    }
                }
            }
            if (fightingUs) consider(u);
        }

        std::sort(outMobs.begin(), outMobs.end(), [](Unit* a, Unit* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
    }

    std::string DescribeAssignments(std::vector<P::Assignment> const& list)
    {
        std::ostringstream out;
        for (P::Assignment const& a : list)
        {
            if (out.tellp()) out << ",";
            out << ObjectGuid(a.tank).GetCounter() << ">" << ObjectGuid(a.mob).GetCounter()
                << "(" << (a.primaryOwner ? "owner" : "assist") << ")";
        }
        return out.str();
    }

    P::Assignment const* FindAssignmentForTank(RaidTankPoolState const& state, Player const* tank)
    {
        if (!state.active || !tank) return nullptr;
        uint64 const raw = Raw(tank->GetObjectGuid());
        for (P::Assignment const& a : state.assignments)
            if (a.tank == raw) return &a;
        return nullptr;
    }

    P::Assignment const* FindPrimaryOwnerForMob(RaidTankPoolState const& state, Unit const* mob)
    {
        if (!state.active || !mob) return nullptr;
        uint64 const raw = Raw(mob->GetObjectGuid());
        for (P::Assignment const& a : state.assignments)
            if (a.primaryOwner && a.mob == raw) return &a;
        return nullptr;
    }
}

void RaidTankPool::Refresh(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot()) return;
    Player* bot = ai->GetBot();
    if (!bot->IsInWorld()) return;

    auto stateVal = ai->GetAiObjectContext()->GetValue<RaidTankPoolState>("raid tank pool state");
    RaidTankPoolState state = stateVal->Get();
    uint32 const now = WorldTimer::getMSTime();

    if (!IsInstanceMap(bot) || !bot->GetGroup())
    {
        if (state.active || !state.assignments.empty())
        {
            state = RaidTankPoolState();
            state.scanned = now;
            Share(ai, state);
        }
        return;
    }

    if (state.scanned && WorldTimer::getMSTimeDiff(state.scanned, now) < SCAN_INTERVAL_MS)
        return;

    // Keep RaidTrashCc pool fresh before filtering CC'd mobs so tick-1 tanks see CC assignments.
    RaidTrashCc::Refresh(ai);

    std::vector<Player*> const members = LivingGroupMembers(ai);
    bool const wasActive = state.active;

    if (AnyGroupBotOverridden(members))
    {
        state.active = false;
        state.tankCount = 0;
        state.mobCount = 0;
        state.assignments.clear();
        state.scanned = now;
        if (wasActive)
            GroupBotTrace::LogCcGate(ai, "raid_tank_pool", "result=ended;reason=encounter_override");
        Share(ai, state);
        return;
    }

    bool anyBotHasMaintank = false;
    std::vector<Player*> tankPlayers;
    for (Player* m : members)
    {
        if (!PlayerbotAI::IsTank(m)) continue;
        tankPlayers.push_back(m);
        PlayerbotAI* mai = m->GetPlayerbotAI();
        if (mai && !mai->IsRealPlayer() && IsMaintank(mai))
            anyBotHasMaintank = true;
    }

    if (tankPlayers.size() < 2)
    {
        state.active = false;
        state.tankCount = uint32(tankPlayers.size());
        state.mobCount = 0;
        state.assignments.clear();
        state.scanned = now;
        if (wasActive)
            GroupBotTrace::LogCcGate(ai, "raid_tank_pool", "result=ended;reason=insufficient_tanks");
        Share(ai, state);
        return;
    }

    Group* group = bot->GetGroup();
    std::set<uint64> const manualMarked = ManualCcMarkedGuids(ai, group, members);
    std::vector<Unit*> liveMobs;
    std::set<uint64> poolEmergencyMobs;
    CollectEngagedMobs(ai, members, manualMarked, liveMobs, poolEmergencyMobs);

    if (liveMobs.empty())
    {
        state.active = false;
        state.tankCount = uint32(tankPlayers.size());
        state.mobCount = 0;
        state.assignments.clear();
        state.scanned = now;
        if (wasActive)
            GroupBotTrace::LogCcGate(ai, "raid_tank_pool", "result=ended;reason=combat_cleared");
        Share(ai, state);
        return;
    }

    std::vector<P::TankInfo> tankInfos;
    tankInfos.reserve(tankPlayers.size());
    for (Player* m : tankPlayers)
    {
        P::TankInfo ti;
        ti.guid = Raw(m->GetObjectGuid());
        PlayerbotAI* mai = m->GetPlayerbotAI();
        bool const human = !mai || mai->IsRealPlayer();
        ti.human = human;
        if (human)
        {
            ti.role = anyBotHasMaintank ? P::TankRole::Offtank1 : P::TankRole::MainTank;
            if (Unit* v = m->GetVictim())
                if (v->IsInWorld() && v->IsAlive() && v->IsCreature() && m->CanAttack(v))
                    ti.humanVictim = Raw(v->GetObjectGuid());
        }
        else if (IsMaintank(mai))
            ti.role = P::TankRole::MainTank;
        else if (IsOfftank2(mai))
            ti.role = P::TankRole::Offtank2;
        else if (IsOfftank(mai))
            ti.role = P::TankRole::Offtank1;
        else
            ti.role = P::TankRole::Unassigned;
        tankInfos.push_back(ti);
    }

    ObjectGuid const skullGuid = group->GetTargetIcon(7);
    ObjectGuid const crossGuid = group->GetTargetIcon(6);
    std::set<uint64> commandedGuids;
    for (Player* m : tankPlayers)
    {
        if (PlayerbotAI* mai = m->GetPlayerbotAI())
            if (ObjectGuid cmd = mai->GetAiObjectContext()->GetValue<ObjectGuid>("commanded attack target")->Get())
                commandedGuids.insert(Raw(cmd));
    }

    std::vector<P::MobInfo> mobInfos;
    std::vector<P::TankMobThreat> threats;
    mobInfos.reserve(liveMobs.size());
    threats.reserve(liveMobs.size() * tankPlayers.size());

    for (Unit* u : liveMobs)
    {
        uint64 const raw = Raw(u->GetObjectGuid());
        P::MobInfo mi;
        mi.guid = raw;
        mi.skull = skullGuid && u->GetObjectGuid() == skullGuid;
        mi.cross = crossGuid && u->GetObjectGuid() == crossGuid;
        mi.commanded = commandedGuids.count(raw) > 0;
        mi.poolCcEmergency = poolEmergencyMobs.count(raw) > 0;
        mi.swarmCaster = (bot->GetMapId() == TempestKeepTrashPolicy::MAP_THE_EYE) &&
            TempestKeepTrashPolicy::IsSwarmCasterAdd(u->GetEntry());

        Unit* victim = u->GetVictim();
        Player* victimPlayer = victim ? victim->GetBeneficiaryPlayer() : nullptr;
        if (victimPlayer && victimPlayer->IsInWorld() && victimPlayer->IsAlive() &&
            victimPlayer->GetMap() == bot->GetMap() && victimPlayer->GetGroup() == group)
        {
            mi.victimGuid = Raw(victimPlayer->GetObjectGuid());
            mi.victimHpPct = victimPlayer->GetHealthPercent();
            mi.victimIsTank = PlayerbotAI::IsTank(victimPlayer);
            mi.victimIsHealer = !mi.victimIsTank && PlayerbotAI::IsHeal(victimPlayer);
            mi.victimIsDps = !mi.victimIsTank && !mi.victimIsHealer;
        }

        ThreatManager& mgr = sServerFacade.GetThreatManager(u);
        for (Player* m : members)
        {
            if (PlayerbotAI::IsTank(m))
            {
                float const t = mgr.getThreat(m);
                if (t > 0.0f)
                {
                    threats.push_back({ Raw(m->GetObjectGuid()), raw, t });
                    if (t > mi.maxTankThreat)
                    {
                        mi.maxTankThreat = t;
                        mi.topThreatTank = Raw(m->GetObjectGuid());
                    }
                }
            }
            else
            {
                float const threshold = u->CanReachWithMeleeAttack(m) ? 1.10f : 1.30f;
                mi.maxSupportThreat = std::max(mi.maxSupportThreat, mgr.getThreat(m) / threshold);
            }
            if (Pet* pet = m->GetPet())
            {
                if (pet->IsInWorld() && pet->IsAlive() && pet->GetMap() == bot->GetMap())
                {
                    float const threshold = u->CanReachWithMeleeAttack(pet) ? 1.10f : 1.30f;
                    mi.maxSupportThreat = std::max(mi.maxSupportThreat, mgr.getThreat(pet) / threshold);
                }
            }
        }
        mobInfos.push_back(mi);
    }

    std::vector<P::Assignment> next = P::Assign(state.assignments, tankInfos, mobInfos, threats, now);
    bool const changed = !wasActive || !P::SamePairs(next, state.assignments);

    state.active = !next.empty();
    state.tankCount = uint32(tankInfos.size());
    state.mobCount = uint32(mobInfos.size());
    state.assignments = std::move(next);
    state.scanned = now;
    if (changed && state.active)
    {
        ++state.generation;
        GroupBotTrace::LogCcGate(ai, "raid_tank_pool",
            "generation=" + std::to_string(state.generation) +
            ";tanks=" + std::to_string(state.tankCount) +
            ";mobs=" + std::to_string(state.mobCount) +
            ";pairs=" + DescribeAssignments(state.assignments));
    }
    Share(ai, state);
}

bool RaidTankPool::IsActive(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot() || !IsInstanceMap(ai->GetBot())) return false;
    RaidTankPoolState const state = ai->GetAiObjectContext()->GetValue<RaidTankPoolState>("raid tank pool state")->Get();
    return state.active && !state.assignments.empty();
}

Unit* RaidTankPool::GetAssignedTarget(PlayerbotAI* ai, bool* outPrimaryOwner)
{
    if (outPrimaryOwner) *outPrimaryOwner = false;
    if (!ai || !ai->GetBot() || !IsInstanceMap(ai->GetBot()) || IsOfftankOverridden(ai))
        return nullptr;

    Player* bot = ai->GetBot();
    auto stateVal = ai->GetAiObjectContext()->GetValue<RaidTankPoolState>("raid tank pool state");
    RaidTankPoolState state = stateVal->Get();
    P::Assignment const* a = FindAssignmentForTank(state, bot);
    if (!a) return nullptr;

    Unit* u = ai->GetUnit(ObjectGuid(a->mob));
    if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsInCombat() ||
        u->GetMap() != bot->GetMap() || !bot->CanAttack(u) || HasAnyCcOnUnit(ai, bot, u))
    {
        state.scanned = 0;
        stateVal->Set(state);
        return nullptr;
    }

    if (outPrimaryOwner) *outPrimaryOwner = a->primaryOwner;
    return u;
}

bool RaidTankPool::AllowsSkullAssist(PlayerbotAI* ai, Unit const* target)
{
    if (!ai || !target || !ai->GetBot() || !IsInstanceMap(ai->GetBot()) || IsOfftankOverridden(ai))
        return false;

    Player* bot = ai->GetBot();
    Group* group = bot->GetGroup();
    if (!group || ObjectGuid(group->GetTargetIcon(7)) != target->GetObjectGuid())
        return false;

    RaidTankPoolState const state = ai->GetAiObjectContext()->GetValue<RaidTankPoolState>("raid tank pool state")->Get();
    P::Assignment const* a = FindAssignmentForTank(state, bot);
    return a && !a->primaryOwner && a->mob == Raw(target->GetObjectGuid());
}

bool RaidTankPool::ShouldTauntOwnAssignment(PlayerbotAI* ai, Unit const* target)
{
    if (!ai || !target || !ai->GetBot() || !IsInstanceMap(ai->GetBot()) || IsOfftankOverridden(ai))
        return false;

    Player* bot = ai->GetBot();
    RaidTankPoolState const state = ai->GetAiObjectContext()->GetValue<RaidTankPoolState>("raid tank pool state")->Get();
    P::Assignment const* a = FindPrimaryOwnerForMob(state, target);
    if (!a || a->tank != Raw(bot->GetObjectGuid()))
        return false;

    Unit* victim = target->GetVictim();
    Player* victimPlayer = victim ? victim->GetBeneficiaryPlayer() : nullptr;
    return victimPlayer && victimPlayer != bot &&
        bot->GetGroup() && victimPlayer->GetGroup() == bot->GetGroup() &&
        PlayerbotAI::IsTank(victimPlayer);
}

bool RaidTankPool::IsPoolCcBlockedForRescue(PlayerbotAI* ai, Unit* creature)
{
    if (!ai || !creature || !RaidTrashCc::IsPoolCcTarget(ai, creature))
        return false;
    return !IsPoolCcEmergencyHealer(ai, creature);
}
