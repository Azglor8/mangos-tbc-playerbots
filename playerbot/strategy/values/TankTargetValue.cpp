
#include "playerbot/playerbot.h"
#include "TankTargetValue.h"
#include "playerbot/strategy/generic/OldHillsbradDungeonHelpers.h"
#include "playerbot/strategy/generic/MechanarDungeonHelpers.h"
#include "playerbot/strategy/generic/SteamvaultDungeonHelpers.h"
#include "PossibleAttackTargetsValue.h"
#include "PossibleTargetsValue.h"
#include "playerbot/strategy/actions/PullCcActions.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/OfftankStrategy.h"
#include "playerbot/strategy/generic/OfftankPolicy.h"
#include "playerbot/strategy/generic/RaidTankPoolHelpers.h"
#include "playerbot/strategy/generic/KarazhanDungeonHelpers.h"
#include "playerbot/strategy/generic/MagtheridonDungeonHelpers.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "playerbot/strategy/generic/OutlandWorldBossHelpers.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "playerbot/strategy/generic/TempestKeepHelpers.h"
#include "AoeValues.h"

using namespace ai;

namespace
{
    int RescuePriority(PlayerbotAI* ai, Player* member)
    {
        return (ai->IsHeal(member) ? 100 : 0) +
            (member->GetHealthPercent() < 35.0f ? 2 : (member->GetHealthPercent() < 65.0f ? 1 : 0));
    }

    bool IsSafeRescueTarget(PlayerbotAI* ai, Unit* creature)
    {
        Player* bot = ai->GetBot();
        return creature && creature->IsInWorld() && creature->GetMap() == bot->GetMap() &&
            !PlayerbotAI::IsGroupMember(bot, creature) && PossibleTargetsValue::IsValid(creature, bot) &&
            bot->IsWithinDistInMap(creature, sPlayerbotAIConfig.sightDistance, false) &&
            !IsPullCcApplied(ai, creature) && !PossibleAttackTargetsValue::HasBreakableCC(creature, bot) &&
            !PossibleAttackTargetsValue::HasUnBreakableCC(creature, bot) &&
            !RaidTankPool::IsPoolCcBlockedForRescue(ai, creature);
    }

    bool IsValidTankTarget(PlayerbotAI* ai, Unit* creature)
    {
        Player* bot = ai->GetBot();
        if (PossibleAttackTargetsValue::IsValid(creature, bot))
            return true;

        std::list<ObjectGuid> const attackers =
            ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
        return std::find(attackers.begin(), attackers.end(), creature->GetObjectGuid()) != attackers.end();
    }
}

// A skull is the normal tank priority, but it must not prevent the tank from
// collecting a second enemy that is actively hitting a healer or DPS member.
// This pass only considers direct victims in the tank's own group, so it
// cannot pull unrelated packs. A raid icon alone does not protect a hostile
// that is actively hitting the healer: only confirmed control does.
class FindGroupMemberRescueTargetStrategy : public FindNonCcTargetStrategy
{
public:
    FindGroupMemberRescueTargetStrategy(PlayerbotAI* ai) : FindNonCcTargetStrategy(ai),
        bestPriority(0), bestDistance(0.0f) {}
    int GetPriority() const { return bestPriority; }

    void CheckAttacker(Unit* creature, ThreatManager* /*threatManager*/) override
    {
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        Player* victim = creature ? dynamic_cast<Player*>(creature->GetVictim()) : nullptr;
        bool const eligible = group && victim && victim != bot && victim->GetGroup() == group &&
            victim->IsAlive() && !ai->IsTank(victim) && IsSafeRescueTarget(ai, creature);
        if (GroupBotTrace::IsReasonTrace(ai) && creature)
        {
            std::ostringstream details;
            details << "victim_health_pct=" << (victim ? victim->GetHealthPercent() : -1.0f)
                << ";distance=" << bot->GetDistance(creature)
                << ";priority=" << (eligible ? RescuePriority(ai, victim) : -1)
                << ";tank_threat=" << sServerFacade.GetThreatManager(creature).getThreat(bot)
                << ";victim_threat=" << (victim ? sServerFacade.GetThreatManager(creature).getThreat(victim) : 0.0f);
            GroupBotTrace::LogReason(ai, "rescue_candidate|" + std::to_string(creature->GetObjectGuid().GetCounter()),
                eligible ? "eligible" : (!victim ? "victim_not_player" :
                    (victim == bot || ai->IsTank(victim) ? "victim_is_tank" : "victim_or_target_restricted")), creature, details.str());
        }
        if (!eligible)
            return;

        int const priority = RescuePriority(ai, victim);
        float const distance = bot->GetDistance(creature);
        Unit* current = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();

        // Healers always outrank DPS. Within that role, injury bands outrank
        // current-target/distance tie breaking so a dying DPS is not starved.
        bool const replace = !result || priority > bestPriority ||
            (priority == bestPriority && creature == current && result != current) ||
            (priority == bestPriority && result != current && distance < bestDistance);
        if (replace)
        {
            result = creature;
            bestPriority = priority;
            bestDistance = distance;
        }
    }

private:
    int bestPriority;
    float bestDistance;
};

class FindTargetForTankStrategy : public FindNonCcTargetStrategy
{
public:
    FindTargetForTankStrategy(PlayerbotAI* ai) : FindNonCcTargetStrategy(ai)
    {
        minThreat = 0;
    }

public:
    virtual void CheckAttacker(Unit* creature, ThreatManager* threatManager) override
    {
        Player* bot = ai->GetBot();
        AiObjectContext* context = ai->GetAiObjectContext();

        if (IsCcTarget(creature)) return;

        if (!IsValidTankTarget(ai, creature))
            return;

        float threat = threatManager->getThreat(bot);
        if (!result || (minThreat - threat) > 0.1f)
        {
            minThreat = threat;
            result = creature;
        }
    }

protected:
    float minThreat;
};


bool TankTargetValue::IsBuildingRescueThreat(PlayerbotAI* ai, Unit* target)
{
    // Inspect the stored commitment without calculating the target again.
    TankTargetValue* value = ai ? dynamic_cast<TankTargetValue*>(ai->GetAiObjectContext()->GetValue<Unit*>("tank target")) : nullptr;
    return value && target && value->rescueGuid == target->GetObjectGuid() &&
        WorldTimer::getMSTime() - value->rescueStartedMs < 8000;
}

Unit* TankTargetValue::CalculateOfftankTarget()
{
    Group* group = bot->GetGroup();
    if (!group) return nullptr;
    ObjectGuid const skull(group->GetTargetIcon(7));
    std::set<ObjectGuid> candidates;
    for (ObjectGuid const& guid : AI_VALUE(std::list<ObjectGuid>, "possible targets no los"))
        candidates.insert(guid);
    // Include direct attackers immediately, even before the nearby-target cache refreshes.
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || !member->IsInWorld() || !member->IsAlive() || member->GetMap() != bot->GetMap()) continue;
        for (Unit* attacker : member->getAttackers()) candidates.insert(attacker->GetObjectGuid());
        if (Pet* pet = member->GetPet())
            for (Unit* attacker : pet->getAttackers()) candidates.insert(attacker->GetObjectGuid());
    }
    Unit* best = nullptr;
    Unit* held = nullptr;
    OfftankPolicy::Threat bestThreat, heldThreat;
    for (ObjectGuid const& guid : candidates)
    {
        Unit* enemy = ai->GetUnit(guid);
        if (guid == skull || !IsSafeRescueTarget(ai, enemy) || !IsGroupEngagedAoeTarget(ai, enemy) ||
            IsGroupCcTarget(ai, enemy)) continue;
        OfftankPolicy::Threat threat;
        ThreatManager& manager = sServerFacade.GetThreatManager(enemy);
        threat.own = manager.getThreat(bot);
        threat.attackingSupport = IsOfftankSupportVictim(ai, enemy);
        Player* victim = enemy->GetVictim() ? enemy->GetVictim()->GetBeneficiaryPlayer() : nullptr;
        threat.attackingHealer = threat.attackingSupport && PlayerbotAI::IsHeal(victim);
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !member->IsInWorld() || !member->IsAlive() || member->GetMap() != bot->GetMap()) continue;
            if (PlayerbotAI::IsTank(member))
                threat.otherTank = std::max(threat.otherTank, manager.getThreat(member));
            else
            {
                float const threshold = enemy->CanReachWithMeleeAttack(member) ? 1.10f : 1.30f;
                threat.supportPressure = std::max(threat.supportPressure, manager.getThreat(member) / threshold);
            }
            if (Pet* pet = member->GetPet())
                if (pet->IsInWorld() && pet->IsAlive() && pet->GetMap() == bot->GetMap())
                    threat.supportPressure = std::max(threat.supportPressure,
                        manager.getThreat(pet) / (enemy->CanReachWithMeleeAttack(pet) ? 1.10f : 1.30f));
        }
        if (guid == offtankGuid) { held = enemy; heldThreat = threat; }
        if (!best || OfftankPolicy::Prefer(threat, bestThreat)) { best = enemy; bestThreat = threat; }
        if (GroupBotTrace::IsReasonTrace(ai))
        {
            std::ostringstream details;
            details << "own_threat=" << threat.own << ";other_tank_threat=" << threat.otherTank
                << ";support_pressure=" << threat.supportPressure << ";urgency=" << OfftankPolicy::Urgency(threat);
            GroupBotTrace::LogReason(ai, "offtank_candidate|" + std::to_string(guid.GetCounter()), "eligible", enemy, details.str());
        }
    }
    uint32 const now = WorldTimer::getMSTime();
    // Permit a higher-urgency rescue immediately; otherwise finish a short threat-building window.
    if (held && best && OfftankPolicy::Urgency(heldThreat) >= OfftankPolicy::Urgency(bestThreat) &&
        now - offtankStartedMs < 2000) best = held;
    if (!best || best->GetObjectGuid() != offtankGuid)
    {
        offtankGuid = best ? best->GetObjectGuid() : ObjectGuid();
        offtankStartedMs = now;
    }
    return best;
}

Unit* TankTargetValue::Calculate()
{
    if (Karazhan::GetAranEncounter(ai).active) return Karazhan::GetAranTarget(ai);
    if (Karazhan::GetNetherspiteEncounter(ai).active) return Karazhan::GetNetherspiteTarget(ai);
    if (Karazhan::GetIllhoofEncounter(ai).active) return Karazhan::GetIllhoofTarget(ai);
    if (Karazhan::GetCuratorEncounter(ai).active) return Karazhan::GetCuratorTarget(ai);
    if (Karazhan::GetMaidenEncounter(ai).active) return Karazhan::GetMaidenTarget(ai);
    if (Karazhan::GetNightbaneEncounter(ai).active) return Karazhan::GetNightbaneTarget(ai);
    if (OutlandWorldBoss::GetWorldBossEncounter(ai).active) return OutlandWorldBoss::GetWorldBossTarget(ai);
    if (Unit* ssc = nullptr; Serpentshrine::EncounterTarget(ai, ssc)) return ssc;
    if (Unit* eye = nullptr; TempestKeep::EncounterTarget(ai, eye)) return eye;
    auto selected = [this](Unit* target, char const* reason) -> Unit*
    {
        if (GroupBotTrace::IsReasonTrace(ai))
        {
            Unit* current = AI_VALUE(Unit*, "current target");
            ObjectGuid order = AI_VALUE(ObjectGuid, "commanded attack target");
            std::ostringstream details;
            details << "current_guid=" << (current ? current->GetObjectGuid().GetCounter() : 0)
                << ";commanded_guid=" << order.GetCounter()
                << ";rescue_age_ms=" << (rescueGuid ? WorldTimer::getMSTime() - rescueStartedMs : 0);
            GroupBotTrace::LogReason(ai, "tank_target", reason, target, details.str());
        }
        return target;
    };
    if (Karazhan::GetAttumenEncounter(ai).active)
    {
        rescueGuid = ObjectGuid();
        return selected(Karazhan::GetAttumenTarget(ai), "attumen_role_override");
    }
    // Magtheridon channeler phase: a health-ranked tank holds its own
    // channelers. The rescue pass below bounced the 16 Oct tanks between
    // channelers and abyssals every few seconds.
    if (Unit* channeler = Magtheridon::MagChannelerTankTarget(ai))
    {
        rescueGuid = ObjectGuid();
        return selected(channeler, "magtheridon_channeler_assignment");
    }
    // High King Maulgar: a physical council owner holds its own council member.
    // 7 Nov pull: the rescue pass below sent the Blindeye tank to Krosh (whose
    // victim is the assigned mage tank), so Blindeye was left on a rogue.
    if (Unit* council = GruulsLair::MaulgarTankTarget(ai))
    {
        rescueGuid = ObjectGuid();
        return selected(council, "maulgar_council_assignment");
    }
    if (ai->HasStrategy("mekgineer steamrigger", BotState::BOT_STATE_COMBAT))
        if (Unit* encounter = Steamvault::GetSteamriggerFocusTarget(ai))
        {
            rescueGuid = ObjectGuid();
            return selected(encounter, "steamrigger_role_override");
        }
    if (Unit* encounter = OldHillsbrad::FindSkarlocFocusTarget(ai))
    {
        rescueGuid = ObjectGuid();
        return selected(encounter, "encounter_override");
    }

    // Sepethrea: Raging Flames fixate random players and must be kited, never
    // tanked. The rescue pass below would otherwise drag the tank off the boss
    // onto a fixated flame (rescue runs before the commanded target), into its
    // Inferno aura. Hold the tank on the boss for the whole fight.
    if (ai->HasStrategy("nethermancer sepethrea", BotState::BOT_STATE_COMBAT))
        if (Unit* sepethrea = Mechanar::FindSepethrea(ai))
            if (PossibleTargetsValue::IsValid(sepethrea, bot))
            {
                rescueGuid = ObjectGuid();
                return selected(sepethrea, "encounter_override");
            }

    RaidTankPool::Refresh(ai);
    if (sPlayerbotAIConfig.tankPullLogic && !IsOfftankOverridden(ai) && PlayerbotAI::IsTank(bot))
        if (Unit* commanded = GetCommandedAttackTarget(ai))
            if (!IsOfftankSkullTarget(ai, commanded) && !IsGroupEngagedAoeTarget(ai, commanded))
            {
                rescueGuid = ObjectGuid();
                offtankGuid = ObjectGuid();
                return selected(commanded, "tank_pull_logic_hold");
            }

    bool poolPrimaryOwner = false;
    if (Unit* poolTarget = RaidTankPool::GetAssignedTarget(ai, &poolPrimaryOwner))
    {
        rescueGuid = ObjectGuid();
        offtankGuid = ObjectGuid();
        return selected(poolTarget, poolPrimaryOwner ? "raid_tank_pool_owner" : "raid_tank_pool_assist");
    }

    if (IsOfftankGeneralCombat(ai))
    {
        rescueGuid = ObjectGuid();
        // AiPlayerbot.TankPullLogic: threat coverage only considers engaged mobs, so it
        // would cancel a commanded run/pull onto a not-yet-engaged pack mob. Hold that
        // non-skull commanded mob until the group is engaged with it; then coverage decides.
        if (sPlayerbotAIConfig.tankPullLogic)
            if (Unit* commanded = GetCommandedAttackTarget(ai))
                if (!IsOfftankSkullTarget(ai, commanded) && !IsGroupEngagedAoeTarget(ai, commanded))
                    return selected(commanded, "tank_pull_logic_hold");
        return selected(CalculateOfftankTarget(), "offtank_threat_coverage");
    }
    offtankGuid = ObjectGuid();

    if (!bot->IsInCombat())
        rescueGuid = ObjectGuid();

    FindGroupMemberRescueTargetStrategy rescueStrategy(ai);
    // Raw victim relationships cannot disappear between cached attacker-list
    // updates, and do not require the tank to have threat before rescuing.
    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || !member->IsInWorld() || !member->IsAlive() || member->GetMap() != bot->GetMap())
                continue;
            for (Unit* attacker : member->getAttackers())
                rescueStrategy.CheckAttacker(attacker, nullptr);
        }
    }
    Unit* rescueTarget = FindTarget(&rescueStrategy);
    uint32 const now = WorldTimer::getMSTime();
    Unit* held = rescueGuid ? ai->GetUnit(rescueGuid) : nullptr;
    Player* rescuedMember = rescueMemberGuid ? dynamic_cast<Player*>(ai->GetUnit(rescueMemberGuid)) : nullptr;
    Player* holdingTank = held ? dynamic_cast<Player*>(held->GetVictim()) : nullptr;
    if (!IsSafeRescueTarget(ai, held) || !rescuedMember || !rescuedMember->IsAlive() ||
        !rescuedMember->IsInWorld() || rescuedMember->GetMap() != bot->GetMap() ||
        rescuedMember->GetGroup() != bot->GetGroup() || now - rescueStartedMs >= 8000 ||
        (holdingTank && holdingTank != bot && ai->IsTank(holdingTank)))
    {
        if (rescueGuid)
            GroupBotTrace::LogReason(ai, "rescue_hold", "expired_or_invalid", held);
        rescueGuid = ObjectGuid();
        held = nullptr;
        securedSinceMs = 0;
    }
    if (held)
    {
        Player* heldVictim = dynamic_cast<Player*>(held->GetVictim());
        // A changing victim can increase the urgency of the committed pickup.
        int const heldPriority = heldVictim && heldVictim->GetGroup() == bot->GetGroup() &&
            !ai->IsTank(heldVictim) ? RescuePriority(ai, heldVictim) : RescuePriority(ai, rescuedMember);
        bool const healerWaiting = rescueTarget && rescueTarget != held && rescueStrategy.GetPriority() >= 100;
        bool const preempt = rescueTarget && rescueTarget != held &&
            (rescueStrategy.GetPriority() > heldPriority ||
                (healerWaiting && (!heldVictim || !ai->IsHeal(heldVictim))));
        if (!preempt)
        {
            float const ownThreat = sServerFacade.GetThreatManager(held).getThreat(bot);
            float otherThreat = 0.0f;
            if (Group* group = bot->GetGroup())
            {
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* member = ref->getSource();
                    if (!member || member == bot || !member->IsInWorld() || !member->IsAlive() || member->GetMap() != bot->GetMap())
                        continue;
                    otherThreat = std::max(otherThreat, sServerFacade.GetThreatManager(held).getThreat(member));
                    if (Pet* pet = member->GetPet())
                        otherThreat = std::max(otherThreat, sServerFacade.GetThreatManager(held).getThreat(pet));
                }
            }
            bool const secured = held->GetVictim() == bot && ownThreat > 0.0f && ownThreat >= otherThreat * 1.10f;
            if (!secured) securedSinceMs = 0;
            else if (!securedSinceMs) securedSinceMs = now;
            bool const stabilizing = !secured || now - securedSinceMs < 2000;
            if (GroupBotTrace::IsReasonTrace(ai))
            {
                std::ostringstream details;
                details << "tank_threat=" << ownThreat << ";max_other_threat=" << otherThreat
                    << ";priority=" << heldPriority << ";secured=" << secured;
                GroupBotTrace::LogReason(ai, "rescue_hold", stabilizing ? "approach_or_build_threat" : "secured", held, details.str());
            }
            if (stabilizing)
                return selected(held, "committed_rescue");
        }
        else
            GroupBotTrace::LogReason(ai, "rescue_hold", "higher_urgency_preempts", rescueTarget);
        rescueGuid = ObjectGuid();
        securedSinceMs = 0;
    }
    if (rescueTarget)
    {
        rescueGuid = rescueTarget->GetObjectGuid();
        rescueMemberGuid = rescueTarget->GetVictim()->GetObjectGuid();
        rescueStartedMs = now;
        securedSinceMs = 0;
        return selected(rescueTarget, rescueStrategy.GetPriority() >= 100 ? "healer_rescue" : "dps_rescue");
    }

    // A taunt only forces a short victim change. Use its remaining duration to
    // build threat on the pickup before returning to the commanded target.
    Unit* current = AI_VALUE(Unit*, "current target");
    if (current && current->GetVictim() == bot && PossibleTargetsValue::IsValid(current, bot) &&
        !IsPullCcApplied(ai, current) &&
        !PossibleAttackTargetsValue::HasBreakableCC(current, bot) &&
        !PossibleAttackTargetsValue::HasUnBreakableCC(current, bot))
    {
        for (Aura* aura : current->GetAurasByType(SPELL_AURA_MOD_TAUNT))
            if (aura->GetHolder()->GetCasterGuid() == bot->GetObjectGuid())
                return selected(current, "own_taunt_stabilization");
    }

    if (Unit* commanded = GetCommandedAttackTarget(ai))
        return selected(commanded, "commanded_focus");

    Unit* rti = RtiTargetValue::Calculate();
    if (rti) return selected(rti, "raid_icon_focus");

    FindTargetForTankStrategy strategy(ai);
    return selected(FindTarget(&strategy), "lowest_tank_threat");
}
