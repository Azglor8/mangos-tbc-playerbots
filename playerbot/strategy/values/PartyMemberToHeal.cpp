
#include "playerbot/playerbot.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "playerbot/strategy/generic/MagtheridonDungeonHelpers.h"
#include "PartyMemberToHeal.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/generic/NetherspiteDungeonHelpers.h"
#include "playerbot/strategy/generic/ArenaPolicy.h"
#include "playerbot/strategy/generic/PrinceDungeonHelpers.h"
#include "playerbot/strategy/generic/HealCoordination.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "playerbot/strategy/generic/TankAssistPolicy.h"
#include "playerbot/strategy/generic/TempestKeepHelpers.h"
#include "playerbot/GroupBotTrace.h"

using namespace ai;

class IsTargetOfHealingSpell : public SpellEntryPredicate
{
public:
    virtual bool Check(SpellEntry const* spell) 
    {
        return PlayerbotAI::IsHealSpell(spell);
    }
};

uint32 getIncomingdamage(Unit const* pTarget)
{
    uint32 damage = 0;
    for (auto const& pAttacker : pTarget->getAttackers())
        if (pAttacker->CanReachWithMeleeAttack(pTarget))
            damage += uint32((pAttacker->GetFloatValue(UNIT_FIELD_MINDAMAGE) + pAttacker->GetFloatValue(UNIT_FIELD_MAXDAMAGE)) / 2);

    return damage;
}

bool compareByHealth(const Unit *u1, const Unit *u2)
{
    return u1->GetHealthPercent() < u2->GetHealthPercent();
}

bool compareByMissingHealth(const Unit* u1, const Unit* u2, bool incomingDamage = false)
{
    float const missing1 = float(u1->GetMaxHealth() - u1->GetHealth()) + (incomingDamage ? getIncomingdamage(u1) : 0);
    float const missing2 = float(u2->GetMaxHealth() - u2->GetHealth()) + (incomingDamage ? getIncomingdamage(u2) : 0);
    return missing1 > missing2;
}

Unit* PartyMemberToHeal::Calculate()
{
    // Mage top-ups must precede the ordinary almost-full-health filter and
    // healer rotation. The encounter owns this recipient until actually full.
    if (GruulsLair::MaulgarMageHealInRange(ai))
        if (Unit* mage = GruulsLair::MaulgarMageHealTarget(ai))
            if (Check(static_cast<Player*>(mage)))
                return mage;
    std::vector<Unit*> needHeals;
    std::vector<Unit*> tankTargets;
    bool const raidTriage = HealCoordination::UsesRaidTriage(ai);
    bool const worldBossHeals = ai->HasStrategy("kazzak", BotState::BOT_STATE_COMBAT) ||
        ai->HasStrategy("doomwalker", BotState::BOT_STATE_COMBAT);
    auto netherspiteFight = Karazhan::GetNetherspiteEncounter(ai);
    bool netherspite = netherspiteFight.active;
    auto const morogrim = Serpentshrine::GetMorogrimEncounter(ai);
    // Make assignments visible to class healing triggers even when another healer has a cast in flight.
    if ((morogrim.tankHealer || (morogrim.tankBackup && morogrim.tankBurst)) && morogrim.mainTank && morogrim.mainTank->GetHealthPercent() < 97.0f)
        return morogrim.mainTank;
    if (morogrim.gravePatient && morogrim.gravePatient->IsAlive() && morogrim.gravePatient->GetHealthPercent() < 95.0f)
        return morogrim.gravePatient;
    auto const karathress = Serpentshrine::GetKarathressEncounter(ai);
    // Lady Vashj (2026-11-14): the platform rim hides the steps, and a core carrier must not die.
    auto const vashj = Serpentshrine::GetVashjEncounter(ai);
    auto const leotheras = Serpentshrine::GetLeotherasEncounter(ai);
    TempestKeep::Encounter solarian;
    if (bot->GetMapId() == TempestKeep::MAP_THE_EYE && ai->HasStrategy("solarian", BotState::BOT_STATE_COMBAT))
        solarian = TempestKeep::GetEncounter(ai, TempestKeep::Boss::Solarian);
    if (bot->GetSelectionGuid())
    {
        Unit* target = ai->GetUnit(bot->GetSelectionGuid());
        // Before (2026-11-23): no alive check here; a dead selection (0% < 100%) became a heal target
        // and "reach party member to heal" walked a resto druid to a corpse (Al'ar, 07:14:32).
        // if (target &&
        if (target && (!worldBossHeals || (target->IsPlayer() && bot->IsInGroup(target))) &&
            sServerFacade.IsAlive(target) &&
            target->GetObjectGuid() != bot->GetObjectGuid() &&
            sServerFacade.IsFriendlyTo(bot, target) &&
            target->GetHealthPercent() < 100 && 
            Check(target) && (!raidTriage || !HealCoordination::TargetCovered(ai, target)) &&
            !HealCoordination::IsIdleTopUp(ai, target)) // 2026-12-02: raid top-ups
        {
            needHeals.push_back(target);
        }
    }

    if (!worldBossHeals)
    {
        if (GuidPosition rpgTarget = AI_VALUE(GuidPosition, "rpg target"))
        {
            Unit* target = rpgTarget.GetCreature(bot->GetInstanceId());
            if (target && sServerFacade.IsFriendlyTo(bot, target) && target->GetHealthPercent() < 100 && Check(target))
                needHeals.push_back(target);
        }
    }

    const std::vector<Player*> partyMembers = GetPartyMembers();
    if (partyMembers.empty() && needHeals.empty())
    {
        return nullptr;
    }

    if (!partyMembers.empty())
    {
        IsTargetOfHealingSpell predicate;
        bool const coordinated = HealCoordination::Enabled(ai);
        bool const preheal = ai->HasStrategy("preheal", BotState::BOT_STATE_COMBAT);
        for (Player* player : partyMembers)
        {
            if (!Check(player) || !sServerFacade.IsAlive(player))
            {
                continue;
            }
            // Before Lady Vashj: if (karathress.active && !bot->IsWithinLOSInMap(player)) continue;
            if ((karathress.active || vashj.active || leotheras.phase != Serpentshrine::LeotherasPhase::None || solarian.active) &&
                !bot->IsWithinLOSInMap(player)) continue;
            if (leotheras.phase != Serpentshrine::LeotherasPhase::None && player->HasAura(37749)) continue;

            // Before 2026-12-03: `player == leotheras.demonTank`; both warlocks of the demon pair now tank him.
            bool isTank = ai->IsTank(player) || Serpentshrine::LeotherasDemonCaster(leotheras, player);

            // do not heal dueling members
            if (player->duel && player->duel->opponent)
            {
                continue;
            }

            uint32 incomingDamage = 0;
            if (preheal)
                incomingDamage = std::min(player->GetHealth(), getIncomingdamage(player));

            uint8 health = (((player->GetHealth() - incomingDamage) * 100.0f) / player->GetMaxHealth());
            // An in-flight heal alone proves neither enough healing nor a
            // timely landing. Keep Netherspite emergencies eligible until
            // their real health recovers; ordinary deconfliction is unchanged.
            bool emergency = Karazhan::NetherspiteHealingPriority(netherspiteFight, player) >= 2 ||
                Serpentshrine::MorogrimHealPriority(morogrim, player) >= 2 ||
                Serpentshrine::KarathressHealPriority(bot, karathress, player) >= 4 ||
                Serpentshrine::VashjHealPriority(vashj, player) >= 4 ||
                Serpentshrine::LeotherasHealPriority(leotheras, player) >= 3 ||
                TempestKeep::SolarianHealingPriority(solarian, player).tier >= SolarianPolicy::URGENT_HEAL_TIER;
            // 7 Nov 2026: with multi-healer coordination on, a target counts as
            // taken only when the heals others are casting cover what it is
            // missing (HealCoordinationPolicy); the old rule dropped it on any
            // heal in flight and the tank fallback below re-added it for everyone.
            bool covered = coordinated ? HealCoordination::TargetCovered(ai, player)
                                       : IsTargetOfSpellCast(player, predicate);
            // 2026-12-02: a non-tank nothing damages above the raid top-up line is not a heal target
            // (HealCoordination::IsIdleTopUp); the healer takes the next one instead of stalling on it.
            if ((isTank || health < sPlayerbotAIConfig.almostFullHealth) && (emergency || !covered) &&
                (emergency || !HealCoordination::IsIdleTopUp(ai, player)) &&
                std::find(needHeals.begin(), needHeals.end(), player) == needHeals.end())
            {
                needHeals.push_back(player);
            }

            Pet* pet = player->GetPet();
            if (!worldBossHeals && pet && leotheras.phase == Serpentshrine::LeotherasPhase::None && CanHealPet(pet))
            {
                health = pet->GetHealthPercent();
                if ((health < sPlayerbotAIConfig.almostFullHealth || health < 100) &&
                    !(coordinated ? HealCoordination::TargetCovered(ai, pet) : IsTargetOfSpellCast(player, predicate)) &&
                    // Before 2026-12-04 a raid healer took any pet under 100% (see PetHealWithheld).
                    // !HealCoordination::IsIdleTopUp(ai, pet))
                    !HealCoordination::IsIdleTopUp(ai, pet) && !HealCoordination::PetHealWithheld(ai, pet))
                {
                    needHeals.push_back(pet);
                }
            }

            if (isTank && bot->IsInGroup(player) && !(coordinated && covered))
            {
                tankTargets.push_back(player);
            }
        }
    }

    if (needHeals.empty() && tankTargets.empty())
    {
        return nullptr;
    }

    if (needHeals.empty() && !tankTargets.empty())
    {
        needHeals = tankTargets;
    }

    if (solarian.active)
    {
        Unit* urgent = nullptr;
        auto best = SolarianPolicy::HealPriority{};
        for (Unit* candidate : needHeals)
        {
            if (!bot->IsWithinLOSInMap(candidate)) continue;
            auto const priority = TempestKeep::SolarianHealingPriority(solarian, candidate);
            if (priority.tier < SolarianPolicy::URGENT_HEAL_TIER) continue;
            if (!urgent || priority.tier > best.tier || (priority.tier == best.tier && priority.projectedPct < best.projectedPct))
            {
                urgent = candidate;
                best = priority;
            }
        }
        if (urgent)
        {
            if (ai->IsHeal(bot))
                GroupBotTrace::LogReason(ai, "solarian", "heal_triage", urgent,
                    "tier=" + std::to_string(best.tier) + ";projected_pct=" + std::to_string(int(best.projectedPct)));
            return urgent;
        }
    }

    // 23 Oct 2026 (arena, user request): pets are healed only when no player is in danger
    // (AP::PetHealAllowed); a pet missing more absolute health must not outrank a hurt player.
    if (bot->InArena())
    {
        float lowestPlayer = 100.f;
        for (Unit* u : needHeals)
            if (u->IsPlayer()) lowestPlayer = std::min(lowestPlayer, u->GetHealthPercent());
        needHeals.erase(std::remove_if(needHeals.begin(), needHeals.end(), [lowestPlayer](Unit* u)
            { return !u->IsPlayer() && !ArenaPolicy::PetHealAllowed(lowestPlayer, false, u->GetHealthPercent()); }), needHeals.end());
        if (needHeals.empty()) return nullptr;
    }
    // 2026-11-23: raids and dungeons too - pets wait while any player is hurt (Al'ar 07:48:48,
    // Jenusade re-selected a hunter pet through a dying tank).
    else if (bot->GetMap()->IsDungeon() || raidTriage)
    {
        float lowestPlayer = 100.f;
        for (Unit* u : needHeals)
            if (u->IsPlayer()) lowestPlayer = std::min(lowestPlayer, u->GetHealthPercent());
        if (!HealThreatPolicy::PetHealAllowed(lowestPlayer))
            needHeals.erase(std::remove_if(needHeals.begin(), needHeals.end(), [](Unit* u) { return !u->IsPlayer(); }), needHeals.end());
        if (needHeals.empty()) return nullptr;
    }

    bool preHealing = ai->HasStrategy("preheal", BotState::BOT_STATE_COMBAT);
    bool prince = Karazhan::GetPrinceEncounter(ai).active;
    if (prince)
    {
        needHeals.erase(std::remove_if(needHeals.begin(), needHeals.end(), [](Unit* u)
            { return u->HasAura(Karazhan::SPELL_PRINCE_ENFEEBLE); }), needHeals.end());
        if (needHeals.empty()) return nullptr;
    }
    // Magtheridon channeler phase (17 Oct): an off-tank out of reach inside
    // its own channelers' zone is healed by its covering healer only.
    if (Magtheridon::GetMagEncounter(ai).channeling)
    {
        needHeals.erase(std::remove_if(needHeals.begin(), needHeals.end(), [this](Unit* u)
            { return !Magtheridon::MagHealReachable(ai, u); }), needHeals.end());
        if (needHeals.empty()) return nullptr;
    }
    if (morogrim.boss)
    {
        needHeals.erase(std::remove_if(needHeals.begin(), needHeals.end(), [&](Unit* unit)
            { return !Serpentshrine::MorogrimAllowsHeal(morogrim, unit) ||
                ((!bot->IsWithinDistInMap(unit, 36.0f) || !bot->IsWithinLOSInMap(unit)) && !Serpentshrine::MorogrimAllowsHealReach(ai, morogrim, unit)); }), needHeals.end());
        if (needHeals.empty()) return nullptr;
    }
    bool maulgar = GruulsLair::GetMaulgarEncounter(ai).active;
    bool gruul = GruulsLair::GetGruulEncounter(ai).active;
    if (gruul)
        if (Unit* assigned = GruulsLair::GetGruulHealTarget(ai)) return assigned;
    bool magtheridon = Magtheridon::GetMagEncounter(ai).released;
    // Before Lady Vashj the capture list ended with &karathress.
    sort(needHeals.begin(), needHeals.end(), [this, preHealing, netherspite, &netherspiteFight, prince, maulgar, gruul, magtheridon, &morogrim, &karathress, &vashj, &leotheras, &solarian](Unit* u1, Unit* u2)
    {
        if (solarian.active)
        {
            auto const p1 = TempestKeep::SolarianHealingPriority(solarian, u1);
            auto const p2 = TempestKeep::SolarianHealingPriority(solarian, u2);
            if (p1.tier != p2.tier) return p1.tier > p2.tier;
            if (p1.tier && p1.projectedPct != p2.projectedPct) return p1.projectedPct < p2.projectedPct;
        }
        if (leotheras.phase != Serpentshrine::LeotherasPhase::None)
        {
            int const p1 = Serpentshrine::LeotherasHealPriority(leotheras, u1);
            int const p2 = Serpentshrine::LeotherasHealPriority(leotheras, u2);
            if (p1 != p2) return p1 > p2;
        }
        if (vashj.active)
        {
            int const p1 = Serpentshrine::VashjHealPriority(vashj, u1);
            int const p2 = Serpentshrine::VashjHealPriority(vashj, u2);
            if (p1 != p2) return p1 > p2;
        }
        if (karathress.active)
        {
            int const p1 = Serpentshrine::KarathressHealPriority(bot, karathress, u1);
            int const p2 = Serpentshrine::KarathressHealPriority(bot, karathress, u2);
            if (p1 != p2) return p1 > p2;
        }
        if (morogrim.boss)
        {
            int const p1 = Serpentshrine::MorogrimHealPriority(morogrim, u1);
            int const p2 = Serpentshrine::MorogrimHealPriority(morogrim, u2);
            if (p1 != p2) return p1 > p2;
        }
        if (magtheridon)
        {
            int p1 = Magtheridon::MagHealPriority(ai, u1), p2 = Magtheridon::MagHealPriority(ai, u2);
            if (p1 != p2) return p1 > p2;
        }
        if (gruul)
        {
            int p1=GruulsLair::GruulHealPriority(ai,u1),p2=GruulsLair::GruulHealPriority(ai,u2);
            if (p1!=p2) return p1>p2;
        }
        if (maulgar)
        {
            int p1=GruulsLair::MaulgarHealPriority(ai,u1),p2=GruulsLair::MaulgarHealPriority(ai,u2);
            if (p1!=p2) return p1>p2;
        }
        if (prince)
        {
            int p1 = Karazhan::PrinceHealingPriority(ai, u1), p2 = Karazhan::PrinceHealingPriority(ai, u2);
            if (p1 != p2) return p1 > p2;
        }
        if (netherspite)
        {
            int p1 = Karazhan::NetherspiteHealingPriority(netherspiteFight, u1);
            int p2 = Karazhan::NetherspiteHealingPriority(netherspiteFight, u2);
            if (p1 != p2) return p1 > p2;
        }
        return compareByMissingHealth(u1, u2, preHealing);
    });

    // Assigned council coverage must not be shifted by the ordinary healer-index rotation.
    if (maulgar) return needHeals.empty() ? nullptr : needHeals.front();
    // Spreading normal heals must never rotate past a Netherspite emergency.
    if (netherspite && !needHeals.empty() &&
        Karazhan::NetherspiteHealingPriority(netherspiteFight, needHeals.front()) >= 2) return needHeals.front();
    // 27 Oct 2026: nor past a Magtheridon emergency below 25% (a clicker under
    // Shadow Grasp loses 800/s); "magtheridon cube heal" spreads the rest.
    if (magtheridon && !needHeals.empty() && Magtheridon::MagHealPriority(ai, needHeals.front()) >= 1000) return needHeals.front();
    if (morogrim.boss && !needHeals.empty() && Serpentshrine::MorogrimHealPriority(morogrim, needHeals.front()) > 0) return needHeals.front();
    if (karathress.active && !needHeals.empty() && Serpentshrine::KarathressHealPriority(bot, karathress, needHeals.front()) >= 4) return needHeals.front();
    if (vashj.active && !needHeals.empty() && Serpentshrine::VashjHealPriority(vashj, needHeals.front()) >= 4) return needHeals.front();
    if (!needHeals.empty() && Serpentshrine::LeotherasHealPriority(leotheras, needHeals.front()) >= 3) return needHeals.front();

    // First keep a reachable injured player in front of routine targets that
    // would require movement. Fall back to the normal reach action when everyone
    // who needs healing is behind cover.
    if (raidTriage && std::any_of(needHeals.begin(), needHeals.end(), [&](Unit* target)
        { return target->IsPlayer() && target->GetHealth() < target->GetMaxHealth() && HealCoordination::InHealReach(bot, target); }))
        needHeals.erase(std::remove_if(needHeals.begin(), needHeals.end(), [&](Unit* target)
            { return !HealCoordination::InHealReach(bot, target); }), needHeals.end());
    // 20 Nov 2026: a member below 35% outranks the absolute-missing-health order and the
    // healer rotation (BotStallAndFreezeGuide class 3 / target selection). Only players
    // count; pets keep the ordinary order.
    if (!needHeals.empty() && !prince && !magtheridon && !gruul)
    {
        Unit* lowest = nullptr;
        for (Unit* u : needHeals)
            if (u->IsPlayer() && (!lowest || u->GetHealthPercent() < lowest->GetHealthPercent()))
                lowest = u;
        if (lowest && HealThreatPolicy::PreferEmergency(lowest->GetHealthPercent(), needHeals.front()->GetHealthPercent()))
            return lowest;
        // 2026-11-23 (Al'ar 07:48:50, Ikpi): converge instead of rotating when the lowest player is
        // already the front candidate and below the emergency line, or a tank under attack is
        // below 50% (lowest such tank first).
        if (lowest && HealThreatPolicy::Converge(lowest->GetHealthPercent(), false))
            return lowest;
        Unit* tank = nullptr;
        for (Unit* u : needHeals)
            if (u->IsPlayer() && ai->IsTank(static_cast<Player*>(u)) && !u->getAttackers().empty() &&
                HealThreatPolicy::Converge(u->GetHealthPercent(), true) && (!tank || u->GetHealthPercent() < tank->GetHealthPercent()))
                tank = u;
        if (tank)
            return tank;
    }
    if (raidTriage)
        return HealCoordination::SelectRaidTarget(ai, needHeals);
    int healerIndex = 0;
    if (!partyMembers.empty())
    {
        for (Player* player : partyMembers)
        {
            if (!ai->IsSafe(player))
            {
                continue;
            }
            // 2026-11-23: a healer that cannot heal (dead, crowd controlled) takes no rotation slot,
            // or its share of the heal targets is left to nobody.
            else if (player != bot && (!player->IsAlive() || player->IsCrowdControlled()))
            {
                continue;
            }
            else if (player == bot)
            {
                break;
            }
            else if (ai->IsHeal(player) && player->GetPlayerbotAI())
            {
                float percent = (float)player->GetPower(POWER_MANA) / (float)player->GetMaxPower(POWER_MANA) * 100.0;
                if (percent > sPlayerbotAIConfig.lowMana)
                {
                    healerIndex++;
                }
            }
        }
    }
    else
    {
        healerIndex = 1;
    }

    healerIndex = healerIndex % needHeals.size();
    return needHeals[healerIndex];
}

bool PartyMemberToHeal::CanHealPet(Pet* pet)
{
    return MINI_PET != pet->getPetType();
}

bool PartyMemberToHeal::Check(Unit* player)
{
    bool isBg = bot->InBattleGround();

    float maxDist = ai->GetRange("heal");
    if (isBg)
    {
        maxDist *= 0.5f;
    }

    if (!player)
        return false;

    if (player->GetMapId() == 532 && player->HasAura(Karazhan::SPELL_PRINCE_ENFEEBLE))
        return false;

    if (player->GetObjectGuid() == bot->GetObjectGuid())
        return false;

    if (player->GetMapId() != bot->GetMapId())
        return false;

    if (!player->IsInWorld())
        return false;
                                                     
    if (sServerFacade.GetDistance2d(bot, player) > maxDist)
        return false;

    return true;
}

std::vector<Player*> PartyMemberToHeal::GetPartyMembers()
{
    std::vector<Player*> partyMembers;
    if (ai->HasStrategy("focus heal targets", BotState::BOT_STATE_COMBAT))
    {
        Unit* player = nullptr;
        const std::list<ObjectGuid> focusHealTargets = AI_VALUE(std::list<ObjectGuid>, "focus heal targets");
        for(const ObjectGuid& focusHealTarget : focusHealTargets)
        {
            Player* player = (Player*)ai->GetUnit(focusHealTarget);
            if (player && player->IsInGroup(bot) && ai->IsSafe(player))
            {
                partyMembers.push_back(player);
            }
        }
    }
    else
    {
        Group* group = bot->GetGroup();
        if (group)
        {
            for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
            {
                Player* player = gref->getSource();
                if (player && ai->IsSafe(player))
                {
                    partyMembers.push_back(player);
                }
            }
        }
    }

    return partyMembers;
}

Unit* PartyMemberToProtect::Calculate()
{
    Group* group = bot->GetGroup();
    if (!group)
        return NULL;

    std::vector<Unit*> needProtect;

    std::list<ObjectGuid> attackers = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    for (std::list<ObjectGuid>::iterator i = attackers.begin(); i != attackers.end(); ++i)
    {
        Unit* unit = ai->GetUnit(*i);
        if (!unit)
            continue;

        bool isRanged = false;
        if (unit->AI())
        {
            if (unit->AI()->IsRangedUnit())
                isRanged = true;
        }

        Unit* pVictim = unit->GetVictim();
        if (!pVictim || !pVictim->IsPlayer())
            continue;

        if (pVictim == bot)
            continue;

        if (sServerFacade.GetDistance2d(pVictim, bot) > 30.0f)
            continue;

        float attackDistance = isRanged ? 30.0f : 10.0f;
        if (sServerFacade.GetDistance2d(pVictim, unit) > attackDistance)
            continue;

        if (ai->IsTank((Player*)pVictim) && pVictim->GetHealthPercent() > 25)
            continue;
        else if ((ai->IsMelee((Player*)pVictim) || pVictim->getClass() != CLASS_HUNTER) && pVictim->GetHealthPercent() > 50)
            continue;

        if (find(needProtect.begin(), needProtect.end(), pVictim) == needProtect.end())
            needProtect.push_back(pVictim);
    }

    if (needProtect.empty())
        return NULL;

    sort(needProtect.begin(), needProtect.end(), compareByHealth);

    return needProtect[0];
}

Unit* PartyMemberToRemoveRoots::Calculate()
{
    Unit* target = nullptr;
    Group* group = bot->GetGroup();
    if(group)
    {
        for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
        {
            Player* player = gref->getSource();
            if (sServerFacade.IsAlive(player))
            {
                if (player->duel && player->duel->opponent)
                    continue;

                // 6 Nov 2026 (arena 17940061533075591/8): Freedom went on the human rogue while he was feared
                // (fear + Hamstring). Freedom does not break fear/stun/charm/confuse; save the cooldown.
                if (FreedomCannotHelp(player))
                    continue;

                if (player->HasAuraType(SPELL_AURA_MOD_ROOT) || player->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED))
                {
                    if (!ai->HasAura("stealth", player) && !ai->HasAura("prowl", player) && !ai->HasAura("tree of life", player))
                    {
                        target = player;
                        break;
                    }
                }
            }
        }
    }

    return target;
}
