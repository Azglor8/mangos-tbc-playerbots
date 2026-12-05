
#include "playerbot/playerbot.h"
#include "ThreatStrategy.h"
#include "TankAssistPolicy.h"
#include "RaidMisdirectionPolicy.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "playerbot/strategy/values/TargetValue.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/strategy/values/ThreatValues.h"
#include "SteamvaultDungeonHelpers.h"
#include "ShatteredHallsDungeonHelpers.h"
#include "TempestKeepTrashStrategy.h"
#include "TempestKeepHelpers.h"
#include "CcAoeSafety.h"
#include "KarazhanDungeonHelpers.h"
#include "GruulsLairDungeonHelpers.h"
#include "SerpentshrineHelpers.h"
#include "playerbot/strategy/generic/MagtheridonDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"

using namespace ai;

float ThreatMultiplier::GetValue(Action* action)
{
    // Player-controlled arena bots can carry their PvE threat strategy into the match.
    // Enemy players choose their own targets, so raid aggro rules must not gate PvP actions.
    if (bot->InArena())
        return 1.0f;

    // Snares are typed NONE so a chased bot can always slow its attacker, but
    // they still generate threat; they get only the opening gate below.
    bool const isSnare = dynamic_cast<CastSnareSpellAction*>(action) != nullptr;
    if (action == NULL || (!isSnare && (action->getThreatType() == ActionThreatType::ACTION_THREAT_NONE || action->getThreatType() == ActionThreatType::ACTION_THREAT_LOW)))
        return 1.0f;
    // Under Misdirection this hunter's threat lands on the tank, which is why it was cast.
    if (bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION))
        return 1.0f;
    // Gruul owns primary/secondary melee threat. Comparing to the first tank
    // in group iteration can suppress his real main tank and ordinary DPS.
    if (GruulsLair::GetGruulEncounter(ai).active)
        return 1.0f; // Actual spell, melee and pet gates enforce the live budgets.
    // Magtheridon resets threat on release; his own gates enforce the main-tank budget.
    if (action->GetTarget() && action->GetTarget()->GetEntry() == Magtheridon::NPC_MAGTHERIDON &&
        Magtheridon::GetMagEncounter(ai).released) return 1.0f;

    // Krosh and Kiggler have ranged specialists rather than the group's
    // physical main tank. The encounter's final gates enforce each owner's
    // actual victim/threat budget, including Olm's enslaved demon tank.
    if (GruulsLair::GetMaulgarEncounter(ai).active &&
        action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE && action->GetTarget() &&
        GruulsLair::IsCouncilMember(action->GetTarget()->GetEntry())) return 1.0f;

    // Aran casts at random players; elementals start with 100000 fixation threat.
    // Tank-victim/threat gating would silence DPS for the entire encounter.
    auto const aran = Karazhan::GetAranEncounter(ai);
    // Real red interception fixes the boss on its tank; banish has no melee.
    auto const netherspite = Karazhan::GetNetherspiteEncounter(ai);
    if (netherspite.active && action->GetTarget() == netherspite.boss &&
        action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE)
        return 1.0f; // Encounter spell/attack gates enforce red ownership.
    if (aran.active && action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE &&
        action->GetTarget() && (action->GetTarget() == aran.boss ||
        std::find(aran.elementals.begin(), aran.elementals.end(), action->GetTarget()) != aran.elementals.end())) return 1.0f;
    // Heals are ACTION_THREAT_AOE, and "threat aoe" is 100 for any engaged mob
    // the tank has no threat on: every elemental, by design. From the elemental
    // spawn every heal on every bot was zeroed (2026-11-04: ~130 suppressed
    // heals, two healers idle ~20 s, three deaths). Damaging AoE stays
    // forbidden by AranAllowsSpell, and caster AoE keeps its own check below.
    if (aran.active && action->getThreatType() == ActionThreatType::ACTION_THREAT_AOE && !IsCasterDamageAoeAction(action))
        return 1.0f;

    auto const ilhoof = Karazhan::GetIllhoofEncounter(ai);
    if (ilhoof.active && action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE)
    {
        Unit* target = action->GetTarget();
        // Chains have no tank threat, and small imps are explicitly assigned
        // to caster control. Keep boss DoTs subject to actual boss threat,
        // rather than the lock's current imp target's cached threat trigger.
        if (target && (target == ilhoof.chains ||
            std::find(ilhoof.imps.begin(), ilhoof.imps.end(), target) != ilhoof.imps.end())) return 1.0f;
        if (target == ilhoof.boss && !PlayerbotAI::IsTank(bot))
        {
            Player* tank = Karazhan::GetAttumenMainTank(ai);
            if (!tank || target->GetVictim() != tank) return 0.0f;
            ThreatManager& tm = sServerFacade.GetThreatManager(target);
            float const cap = tm.getThreat(tank) * 0.85f;
            return cap > 0.0f && tm.getThreat(bot) < cap &&
                (!bot->GetPet() || tm.getThreat(bot->GetPet()) < cap) ? 1.0f : 0.0f;
        }
    }

    // Astral Flares start with massive fixation threat on a random player.
    // Waiting for tank threat leaves the raid unable to kill its priority add.
    if (Karazhan::GetCuratorEncounter(ai).active && Karazhan::IsCuratorFlare(action->GetTarget()) &&
        action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE) return 1.0f;

    if (!AI_VALUE(bool, "group"))
        return 1.0f;

    if (isSnare)
    {
        // Opening gate only: a non-tank must not start threat on a mob the
        // tank has not touched yet (the mob is not already chasing this bot).
        Unit* target = action->GetTarget();
        if (target && !ai->IsTank(bot) && target->GetVictim() != bot &&
            !Steamvault::IsSteamriggerMechanicThreatExempt(ai, target) &&
            !Serpentshrine::IsKarathressSpitfireTotem(target) &&
            !Serpentshrine::LeotherasThreatExempt(ai, target) &&
            !Serpentshrine::VashjThreatExempt(ai, target))      // 2026-12-03: Strider slows
        {
            // A snare adds damage threat and the victim is someone else, so a
            // token amount of tank threat (a ranged pull, a taunt) is not
            // enough: hold until the tank has solid threat. Same bar as
            // FindThreatSafeTarget's "tank has substantial threat buffer".
            constexpr float SNARE_SOLID_TANK_THREAT = 500.0f;
            float const tankThreat = ThreatValue::GetTankThreat(ai, target);
            if (tankThreat >= 0.0f && tankThreat < SNARE_SOLID_TANK_THREAT) // -1 = no living tank: never hold
            {
                GroupBotTrace::LogReason(ai, "threat|" + action->getName(), "snare_no_tank_threat", target,
                    "tank_threat=" + std::to_string(tankThreat));
                return 0.0f;
            }
        }
        return 1.0f;
    }

    bool const ilhoofImpAoe = ilhoof.active &&
        (action->getName() == "ilhoof blizzard" || action->getName() == "ilhoof seed of corruption");
    bool const healing = dynamic_cast<CastHealingSpellAction*>(action) != nullptr;
    if (healing && bot->GetMapId() == TempestKeep::MAP_THE_EYE && ai->HasStrategy("solarian", BotState::BOT_STATE_COMBAT) &&
        TempestKeep::SolarianHealingPriority(TempestKeep::GetEncounter(ai, TempestKeep::Boss::Solarian), action->GetTarget()).tier >=
            SolarianPolicy::URGENT_HEAL_TIER) return 1.0f;
    bool const casterAoe = IsCasterDamageAoeAction(action) &&
        (bot->getClass() == CLASS_MAGE || bot->getClass() == CLASS_WARLOCK);
    if (action->getThreatType() == ActionThreatType::ACTION_THREAT_AOE || casterAoe)
    {
        if (action->getName() == "morogrim seed")
            return 1.0f;
        // Tanks build pack threat; comparing an offtank's AoE to the other
        // tank's threat would suppress Consecration on precisely the loose
        // mobs it needs to pick up. CC and encounter multipliers still apply.
        if (action->getName() == "consecration" && ai->IsTank(bot))
            return 1.0f;
        // Missing living tank means there is no safe comparison for caster AoE.
        if (casterAoe && !ThreatStrategy::GetGroupTank(ai))
        {
            GroupBotTrace::LogReason(ai, "threat|" + action->getName(), "aoe_no_living_tank", action->GetTarget());
            return 0.0f;
        }
        float threat = 0.0f;
        if (casterAoe)
        {
            // Fresh per-enemy ratios avoid cached/rounded threat admitting a
            // cast at the cap. Include group/pet enemies from the same source
            // as AoE target counting, restricted to the AoE blast footprint.
            float cx = bot->GetPositionX(), cy = bot->GetPositionY(), cz = bot->GetPositionZ();
            SpellEntry const* aoeSpell = sServerFacade.LookupSpellInfo(AI_VALUE2(uint32, "spell id", action->getName()));
            if (aoeSpell && (aoeSpell->Targets & TARGET_FLAG_DEST_LOCATION))
            {
                WorldLocation const aoePos = AI_VALUE(WorldLocation, "aoe position");
                if (aoePos.coord_x != 0)
                {
                    cx = aoePos.coord_x;
                    cy = aoePos.coord_y;
                    cz = aoePos.coord_z;
                }
                else if (Unit* at = action->GetTarget())
                {
                    cx = at->GetPositionX();
                    cy = at->GetPositionY();
                    cz = at->GetPositionZ();
                }
            }
            else if (Unit* at = action->GetTarget(); at && at != bot)
            {
                cx = at->GetPositionX();
                cy = at->GetPositionY();
                cz = at->GetPositionZ();
            }

            std::list<ObjectGuid> const targets = AI_VALUE(std::list<ObjectGuid>, "possible targets no los");
            for (ObjectGuid const& guid : targets)
            {
                Unit* target = ai->GetUnit(guid);
                if (!IsGroupEngagedAoeTarget(ai, target) ||
                    Steamvault::IsSteamriggerMechanicThreatExempt(ai, target) ||
                    TempestKeepTrash::IsSwarmCasterThreatExempt(ai, target) ||
                    TempestKeepTrash::IsPhoenixHawkThreatExempt(ai, target) ||
                    TempestKeep::KaelThreatExempt(ai, target) ||
                    Serpentshrine::LeotherasThreatExempt(ai, target) ||
                    Serpentshrine::VashjThreatExempt(ai, target))       // 2026-12-03: untanked Vashj adds
                    continue;
                if (target->GetDistance(cx, cy, cz) > 20.0f)
                    continue;
                if (ilhoofImpAoe && (target == ilhoof.chains ||
                    std::find(ilhoof.imps.begin(), ilhoof.imps.end(), target) != ilhoof.imps.end())) continue;
                if (Karazhan::NightbaneThreatExempt(ai, target)) continue;
                float const tankThreat = ThreatValue::GetTankThreat(ai, target);
                float const ratio = tankThreat > 0.0f ? ThreatValue::GetThreat(bot, target) * 100.0f / tankThreat : 100.0f;
                threat = std::max(threat, ratio);
            }
        }
        else if (healing)
        {
            // 2026-11-19: heals on a tank, or on anyone below 35 %, are never
            // held by the threat cap (HealThreatPolicy::Exempt).
            if (Unit* healTarget = action->GetTarget())
            {
                Player* healPlayer = healTarget->GetBeneficiaryPlayer();
                if (HealThreatPolicy::Exempt(healPlayer && PlayerbotAI::IsTank(healPlayer), healTarget->GetHealthPercent()))
                    return 1.0f;
            }
            // Heals: only mobs the tank actually holds (HealThreatPolicy).
            std::list<ObjectGuid> const targets = AI_VALUE(std::list<ObjectGuid>, "possible attack targets");
            for (ObjectGuid const& guid : targets)
            {
                Unit* target = ai->GetUnit(guid);
                if (!target || !sServerFacade.IsAlive(target) || target->GetObjectGuid().IsPlayer() ||
                    Steamvault::IsSteamriggerMechanicThreatExempt(ai, target) ||
                    TempestKeepTrash::IsSwarmCasterThreatExempt(ai, target) ||
                    TempestKeepTrash::IsPhoenixHawkThreatExempt(ai, target) ||
                    TempestKeep::KaelThreatExempt(ai, target) ||
                    Serpentshrine::LeotherasThreatExempt(ai, target) ||
                    Serpentshrine::VashjThreatExempt(ai, target))       // 2026-12-03
                    continue;
                MovementGeneratorType const motion = target->GetMotionMaster()->GetCurrentMovementGeneratorType();
                float const tankThreat = ThreatValue::GetTankThreat(ai, target);
                if (!HealThreatPolicy::Counts(tankThreat, target->GetVictim() == bot,
                        motion == FLEEING_MOTION_TYPE || motion == TIMED_FLEEING_MOTION_TYPE))
                    continue;
                // Compare with whoever holds the mob, not only the tank (HolderThreat).
                Unit* const holder = target->GetVictim();
                float const holderThreat = holder && holder != bot ?
                    sServerFacade.GetThreatManager(target).getThreat(holder) : -1.0f;
                threat = std::max(threat, HealThreatPolicy::Ratio(ThreatValue::GetThreat(bot, target),
                    HealThreatPolicy::HolderThreat(tankThreat, holderThreat)));
            }
        }
        else
            threat = AI_VALUE2(uint8, "threat", "aoe");
        // The configured cap still applies to heals and can further limit damage AoE.
        uint32 const modeCap = ThreatStrategy::CombatThreatCap(ai);
        uint32 const cap = healing || !modeCap ? sPlayerbotAIConfig.aoeThreatCap :
            std::min(sPlayerbotAIConfig.aoeThreatCap, modeCap);
        if (threat >= cap)
        {
            GroupBotTrace::LogReason(ai, "threat|" + action->getName(), "aoe_threat_limit", action->GetTarget(),
                "relative_threat=" + std::to_string(threat) + ";cap=" + std::to_string(cap));
            return 0.0f;
        }
        // AoE uses its own per-enemy threat check.
        return 1.0f;
    }

    // Dark Spin holds the tank outside melee range, so ordinary threat control
    // can otherwise silence ranged DPS for the entire finishing phase.
    // Check the actual action target; AoE and all hazard locks remain intact.
    if (action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE &&
        action->GetTarget() && action->GetTarget() == ShatteredHalls::FindActiveKargath(ai))
    {
        // This encounter deliberately uses a 95% cap instead of the normal
        // high-threat threshold. Keep it here too so multipliers agree.
        if (!ShatteredHalls::KargathBossThreatSafe(ai, action->GetTarget()))
        {
            ShatteredHalls::KargathStopBossDamage(ai);
            return 0.0f;
        }
        return 1.0f;
    }
    if (action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE &&
        ShatteredHalls::IsNethekurseDarkSpinThreatExempt(ai, action->GetTarget()))
    {
        GroupBotTrace::LogReason(ai, "threat|" + action->getName(), "nethekurse_dark_spin_ranged_exempt",
            action->GetTarget());
        return 1.0f;
    }

    // Single-target add damage bypasses threat entirely. AoE still evaluates
    // every non-exempt target (especially the boss) before it can proceed.
    if (action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE &&
        (Steamvault::IsSteamriggerMechanicThreatExempt(ai, action->GetTarget()) ||
         TempestKeepTrash::IsSwarmCasterThreatExempt(ai, action->GetTarget()) ||
         TempestKeepTrash::IsPhoenixHawkThreatExempt(ai, action->GetTarget()) ||
         TempestKeep::SolarianAddThreatExempt(ai, action->GetTarget()) ||
         TempestKeep::KaelThreatExempt(ai, action->GetTarget()) ||         // 2026-12-01: Capernian warlock / Longbow hunter
         Serpentshrine::LeotherasThreatExempt(ai, action->GetTarget()) ||
         Serpentshrine::VashjThreatExempt(ai, action->GetTarget())))     // 2026-12-03: Enchanted/Tainted/Strider/Sporebat
        return 1.0f;
    // Nightbane: loose Restless Skeletons and the hovering boss (2026-10-23).
    if (action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE &&
        Karazhan::NightbaneThreatExempt(ai, action->GetTarget()))
    {
        GroupBotTrace::LogReason(ai, "threat|" + action->getName(), "nightbane_loose_skeleton_or_air_boss", action->GetTarget());
        return 1.0f;
    }

    // During group combat with a living tank, hold offensive actions on an unengaged mob
    // until the tank lands a hit or establishes initial threat, preventing pull-aggro snaps.
    if (action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE || action->getThreatType() == ActionThreatType::ACTION_THREAT_AOE)
    {
        Player* bot = ai->GetBot();
        if (bot && !ai->IsTank(bot))
        {
            if (Player* tank = ThreatStrategy::GetGroupTank(ai))
            {
                if (tank != bot && tank->IsAlive() && !tank->IsStunned() && !sServerFacade.IsFeared(tank))
                {
                    if (Unit* current = AI_VALUE(Unit*, "current target"))
                    {
                        ThreatManager& tm = sServerFacade.GetThreatManager(current);
                        float const tankThreat = tm.getThreat(tank);
                        // Being the victim is not enough: a ranged Faerie Fire pull
                        // leaves the tank as victim with zero threat, and the first
                        // DPS hit takes the mob (Ilhoof, 2026-10-25).
                        if (!Steamvault::IsSteamriggerMechanicThreatExempt(ai, current) &&
                            !TempestKeepTrash::IsSwarmCasterThreatExempt(ai, current) &&
                            !TempestKeepTrash::IsPhoenixHawkThreatExempt(ai, current) &&
                            !TempestKeep::KaelThreatExempt(ai, current) &&
                            !Serpentshrine::IsKarathressSpitfireTotem(current) &&
                            !Serpentshrine::LeotherasThreatExempt(ai, current) &&
                            !Serpentshrine::VashjThreatExempt(ai, current) &&
                            tankThreat <= 0.0f)
                        {
                            time_t combatStartTime = AI_VALUE(time_t, "combat start time");
                            if (combatStartTime > 0 && (time(0) - combatStartTime) < 4)
                            {
                                GroupBotTrace::LogReason(ai, "threat|" + action->getName(), "opening_no_tank_threat", current,
                                    "tank_threat=" + std::to_string(tankThreat));
                                if (bot->GetVictim())
                                    bot->AttackStop();
                                return 0.0f;
                            }
                        }
                    }
                }
            }
        }
    }

    // Kazzak pulls 2026-11-01: 300+ tank abilities per pull died here. The tank holding him was
    // "above" tanks that had no threat yet, so it stopped at ~800 threat and DPS took the boss.
    if (ai->IsTank(bot))
    {
        Unit* const threatTarget = AI_VALUE(Unit*, "current target");
        Unit* const victim = threatTarget ? threatTarget->GetVictim() : nullptr;
        bool const otherTank = victim && victim != bot && victim->GetTypeId() == TYPEID_PLAYER &&
            ai->IsTank(static_cast<Player*>(victim));
        if (TankThreatPolicy::Exempt(true, victim == bot, otherTank, Karazhan::GetAttumenMainTank(ai) == bot))
            return 1.0f;
    }

    if (ai->HasStrategy("debug threat", BotState::BOT_STATE_COMBAT))
    {
        if (ai->GetMaster())
        {
            if (AI_VALUE2(bool, "trigger active", "high threat"))
            {
                ai->GetMaster()->GetSession()->SendPlaySpellVisual(ai->GetBot()->GetObjectGuid(), 6372);
            }
            else if (AI_VALUE2(bool, "trigger active", "medium threat"))
            {
                ai->GetMaster()->GetSession()->SendPlaySpellVisual(ai->GetBot()->GetObjectGuid(), 5036);
            }
        }
    }

    if (AI_VALUE2(bool, "trigger active", "high threat"))
    {
        if (GroupBotTrace::IsReasonTrace(ai))
        {
            Unit* target = AI_VALUE(Unit*, "current target");
            std::ostringstream details;
            details << "my_threat=" << AI_VALUE2(float, "my threat", "current target")
                << ";tank_threat=" << AI_VALUE2(float, "tank threat", "current target")
                << ";relative_threat=" << uint32(AI_VALUE2(uint8, "threat", "current target"))
                << ";cap=" << ThreatStrategy::CombatThreatCap(ai);
            GroupBotTrace::LogReason(ai, "threat|" + action->getName(), "high_threat", target, details.str());
        }
        Player* bot = ai->GetBot();
        if (bot && !ai->IsTank(bot) && bot->GetVictim())
            bot->AttackStop();
        return 0.0f;
    }

    return 1.0f;
}

void ThreatStrategy::InitCombatMultipliers(std::list<Multiplier*> &multipliers)
{
    multipliers.push_back(new ThreatMultiplier(ai));
}

uint32 ThreatStrategy::CombatThreatCap(PlayerbotAI* ai)
{
    if (ai->GetBot()->InArena())
        return 0;

    if (ai->HasStrategy("threat70", BotState::BOT_STATE_COMBAT))
        return 70;
    if (ai->HasStrategy("threat", BotState::BOT_STATE_COMBAT))
        return 90;
    return 0;
}

Player* ThreatStrategy::GetGroupTank(PlayerbotAI* ai)
{
    if (!ai)
        return nullptr;

    Player* bot = ai->GetBot();
    if (!bot)
        return nullptr;

    Group* group = bot->GetGroup();
    if (!group)
        return nullptr;

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (member && member->IsInWorld() && member->IsAlive() && member->GetMapId() == bot->GetMapId() && ai->IsTank(member))
            return member;
    }

    return nullptr;
}

Unit* ThreatStrategy::FindThreatSafeTarget(PlayerbotAI* ai)
{
    if (!ai)
        return nullptr;

    Player* bot = ai->GetBot();
    if (!bot)
        return nullptr;

    Group* group = bot->GetGroup();
    if (!group)
        return nullptr; // Solo bot: no group tank to coordinate with

    // Tank bots do not use DPS threat-safe assist rules on themselves
    if (ai->IsTank(bot))
        return nullptr;

    Player* tank = GetGroupTank(ai);
    if (!tank || !tank->IsAlive())
        return nullptr; // No living tank in group -> fallback to normal targeting

    // Deadlock Prevention 1: If tank is incapacitated, tank cannot hold aggro or build threat.
    // DPS must defend the group immediately rather than waiting on tank threat.
    if (tank->IsStunned() || tank->HasAuraType(SPELL_AURA_MOD_STUN) ||
        sServerFacade.IsFeared(tank) || sServerFacade.IsCharmed(tank))
    {
        return nullptr;
    }

    // Deadlock Prevention 2: Single target combat has no extra adds to mistakenly split onto.
    if (GetGroupEngagedHostileCount(ai, 2) <= 1)
        return nullptr;

    // Retrieve active combat attackers
    std::list<ObjectGuid> const attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    if (attackers.empty())
        return nullptr;

    Unit* tankVictim = tank->GetVictim();
    Unit* tankCurrentTarget = nullptr;
    if (PlayerbotAI* tankAi = tank->GetPlayerbotAI())
        tankCurrentTarget = tankAi->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();

    Unit* bestSecured = nullptr;
    Unit* bestHealerAttacker = nullptr;
    Unit* tankIntendedTarget = nullptr;

    for (ObjectGuid const& guid : attackers)
    {
        Unit* candidate = ai->GetUnit(guid);
        if (!candidate || !candidate->IsInWorld() || !candidate->IsAlive() || candidate->GetMapId() != bot->GetMapId())
            continue;

        if (candidate->IsPlayer() || !bot->CanAttack(candidate))
            continue;

        if (IsGroupCcTarget(ai, candidate))
            continue;

        if (PossibleAttackTargetsValue::HasBreakableCC(candidate, bot) ||
            PossibleAttackTargetsValue::HasUnBreakableCC(candidate, bot))
            continue;

        if (!bot->IsWithinDistInMap(candidate, sPlayerbotAIConfig.sightDistance, false))
            continue;

        // Check if this candidate is the tank's current or intended target
        if (candidate == tankVictim || candidate == tankCurrentTarget)
            tankIntendedTarget = candidate;

        ThreatManager& threatManager = sServerFacade.GetThreatManager(candidate);
        float const tankThreat = threatManager.getThreat(tank);
        float const botThreat = threatManager.getThreat(bot);
        Unit* candidateVictim = candidate->GetVictim();

        // 1. Is the candidate actively attacking a group healer?
        Player* healerPlayer = dynamic_cast<Player*>(candidateVictim);
        bool const attackingHealer = healerPlayer && healerPlayer->IsAlive() &&
            healerPlayer->GetGroup() == group && ai->IsHeal(healerPlayer);
        if (attackingHealer)
        {
            if (!bestHealerAttacker || candidate->GetHealth() < bestHealerAttacker->GetHealth())
                bestHealerAttacker = candidate;
        }

        // 2. Is this candidate Tank-Secured?
        // Criteria:
        // - Mob is actively targeting/attacking the tank (tank holds primary aggro)
        // - OR tank is attacking the mob and has established threat (> 50.0f)
        // - OR tank has substantial threat buffer (>= 500.0f, or tankThreat > botThreat)
        bool const tankHoldingAggro = (candidateVictim == tank);
        bool const tankAttackingWithThreat = ((candidate == tankVictim || candidate == tankCurrentTarget) && tankThreat > 50.0f);
        bool const tankHasSolidThreat = (tankThreat >= 500.0f || (tankThreat > 0.0f && tankThreat >= botThreat));

        if (tankHoldingAggro || tankAttackingWithThreat || tankHasSolidThreat)
        {
            // Among secured candidates:
            // Prefer the mob the tank is actively hitting, then lowest health to focus fire
            if (!bestSecured)
            {
                bestSecured = candidate;
            }
            else if (candidate == tankVictim && bestSecured != tankVictim)
            {
                bestSecured = candidate;
            }
            else if (bestSecured != tankVictim && candidate->GetHealth() < bestSecured->GetHealth())
            {
                bestSecured = candidate;
            }
        }
    }

    // Priority 1: A Tank-Secured target exists. DPS MUST focus fire this target.
    if (bestSecured)
        return bestSecured;

    // Priority 2: Healer is being attacked and tank has not secured threat yet (Emergency peel).
    if (bestHealerAttacker)
        return bestHealerAttacker;

    // Priority 3: Pull phase / Tank in transit.
    // The tank hasn't generated 50+ threat or established aggro yet, but has targeted a mob.
    // Assist the tank's chosen target instead of splitting onto unrelated adds.
    if (tankIntendedTarget)
        return tankIntendedTarget;

    // Priority 4: Deadlock prevention fallback.
    // If no candidate satisfies the above, returning nullptr lets DpsTargetValue
    // fall back to standard FindLeastHpTargetStrategy so bots never idle.
    return nullptr;
}

