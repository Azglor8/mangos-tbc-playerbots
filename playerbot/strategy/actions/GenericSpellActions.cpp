
#include "playerbot/playerbot.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "GenericActions.h"
#include "UseItemAction.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/ArenaBrain.h"
#include "playerbot/strategy/generic/CcAoeSafety.h"
#include "playerbot/strategy/generic/ThreatStrategy.h"
#include "playerbot/strategy/generic/ShatteredHallsDungeonHelpers.h"
#include "playerbot/strategy/generic/OfftankStrategy.h"
#include "playerbot/strategy/generic/KarazhanDungeonHelpers.h"
#include "playerbot/strategy/generic/GruulDungeonHelpers.h"
#include "playerbot/strategy/generic/MagtheridonDungeonHelpers.h"
#include "playerbot/strategy/generic/HellfireWarderDungeonHelpers.h"
#include "playerbot/strategy/generic/OutlandWorldBossHelpers.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "playerbot/strategy/generic/TempestKeepHelpers.h"
#include "playerbot/strategy/generic/TempestKeepTrashStrategy.h"
#include "playerbot/strategy/generic/RaidTrashCcHelpers.h"
#include "playerbot/strategy/generic/HealCoordination.h"
#include "playerbot/strategy/generic/SkullFocus.h"

using namespace ai;

CastSpellAction::CastSpellAction(PlayerbotAI* ai, std::string spell)
: Action(ai, spell)
, range(ai->GetRange("spell"))
{
    SetSpellName(spell);

    float spellRange;
    if (ai->GetSpellRange(spell, &spellRange))
    {
        range = spellRange;
    }
}

bool CastSpellAction::Execute(Event& event)
{
    bool const gruul=GruulsLair::GetGruulEncounter(ai).active;
    if (!GruulsLair::GruulAllowsSpell(ai,sServerFacade.LookupSpellInfo(spellId),GetTarget())) return false;
    if (!Magtheridon::MagAllowsSpell(ai,sServerFacade.LookupSpellInfo(spellId),GetTarget())) return false;
    if (!HellfireWarder::WarderAllowsSpell(ai,sServerFacade.LookupSpellInfo(spellId),GetTarget())) return false;
    if (!Karazhan::AttumenAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::NetherspiteAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::PrinceAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!GruulsLair::MaulgarAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::AranAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::IllhoofAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::CuratorAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::MaidenAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::NightbaneAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::FleshbeastAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!OutlandWorldBoss::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Serpentshrine::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!TempestKeep::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!RaidTrashCc::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    // 2026-11-29: Skull focus: no harmful AoE / DoT spreading while the group Skull is engaged.
    if (!SkullFocus::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget(), getName())) return false;
    if (IsOfftankGeneralCombat(ai))
    {
        Unit* target = GetTarget();
        SpellEntry const* spell = sServerFacade.LookupSpellInfo(spellId);
        if ((IsOfftankSkullTarget(ai, target) && spell && !IsPositiveSpell(spell, bot, target)) ||
            !OfftankAllowsControlSpell(ai, spell, target)) return false;
    }
#ifdef MANGOSBOT_ONE
    if ((bot->getClass() == CLASS_MAGE || bot->getClass() == CLASS_WARLOCK) && IsCasterDamageAoeAction(this))
    {
        CrowdControlAoeSafetyMultiplier safety(ai);
        if (safety.GetValue(this) == 0.0f)
            return false;
        if (ThreatStrategy::CombatThreatCap(ai))
        {
            ThreatMultiplier threat(ai);
            if (threat.GetValue(this) == 0.0f)
                return false;
        }
    }
#endif
    bool executed = false;
    uint32 spellDuration = sPlayerbotAIConfig.globalCoolDown;
    if (spellName == "conjure food" || spellName == "conjure water")
    {
        uint32 castId = 0;
        for (PlayerSpellMap::iterator itr = bot->GetSpellMap().begin(); itr != bot->GetSpellMap().end(); ++itr)
        {
            uint32 spellId = itr->first;

            const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(spellId);
            if (!pSpellInfo)
                continue;

            std::string namepart = pSpellInfo->SpellName[0];
            strToLower(namepart);

            if (namepart.find(spellName) == std::string::npos)
                continue;

            if (pSpellInfo->Effect[0] != SPELL_EFFECT_CREATE_ITEM)
                continue;

            uint32 itemId = pSpellInfo->EffectItemType[0];
            ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
            if (!proto)
                continue;

            if (bot->CanUseItem(proto) != EQUIP_ERR_OK)
                continue;

            if (pSpellInfo->Id > castId)
                castId = pSpellInfo->Id;
        }

        executed = ai->CastSpell(castId, bot, nullptr, false, &spellDuration);
    }
    else
    {
        if (GetTargetName() == "current target" && (!bot->GetCurrentSpell(CURRENT_MELEE_SPELL) && !bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL)))
        {
            // Before 2026-11-24 (third pass):
            // if (bot->getClass() == CLASS_HUNTER && spellName != "auto shot" && !TempestKeep::VoidReaverMoving(ai) &&
            //     sServerFacade.GetDistance2d(bot, GetTarget()) > 5.0f)
            // Also not during a Tempest Keep trash spacing leg (an instant shot runs there).
            if (bot->getClass() == CLASS_HUNTER && spellName != "auto shot" && !TempestKeep::VoidReaverMoving(ai) &&
                !TempestKeepTrash::LegActive(ai) && sServerFacade.GetDistance2d(bot, GetTarget()) > 5.0f)
                ai->CastSpell("auto shot", GetTarget());
        }

        executed = ai->CastSpell(spellName, GetTarget(), nullptr, false, &spellDuration);
    }

    if (executed)
    {
        if (ai->HasCheat(BotCheatMask::attackspeed))
            spellDuration = 1;
#ifndef MANGOSBOT_ZERO
        // 10 Nov 2026 (session 17943394054161432): after a class instant the engine slept the whole
        // global cooldown (1.5 s), so the bot could not move, kite or use an ability off the cooldown
        // (arena brain casts already woke after the react delay). In arenas an instant now waits
        // AiPlayerbot.ArenaBrain.InstantWaitMs (default 300, 0 = as before); Spell::CheckCast still
        // rejects spells on the global cooldown. A cast bar or channel keeps its full wait.
        else if (bot->InArena())
            spellDuration = ai::ArenaPolicy::ArenaInstantWaitMs(spellDuration,
                bot->IsNonMeleeSpellCasted(false, false, true), sPlayerbotAIConfig.arenaBrain.instantWaitMs);
#endif

        SetDuration(spellDuration);
    }

    if(gruul)
        GroupBotTrace::LogCcGate(ai,"gruul_cast","action="+getName()+";spell="+std::to_string(spellId)+
            ";result="+(executed ? "accepted" : "failed")+";mana="+std::to_string(bot->GetPower(POWER_MANA)));
    return executed;
}

NextAction** CastSpellAction::getContinuers()
{
    if (GruulsLair::GetGruulEncounter(ai).active) return nullptr;
    // Ranged utility/healing must not leave a melee bot parked at spell range.
    // Queue normal guarded pursuit after the cast's duration; no damage gate
    // is bypassed and higher-priority heals/interrupts can still run first.
    Unit* enemy = AI_VALUE(Unit*, "current target");
    if (ai->IsStateActive(BotState::BOT_STATE_COMBAT) && !ai->IsRanged(bot) &&
        enemy && enemy->IsInWorld() && enemy->IsAlive() && enemy->GetMap() == bot->GetMap() && bot->CanAttack(enemy))
    {
        GroupBotTrace::LogReason(ai, "cast_continuation|" + getName(), "resume_melee", enemy);
        return NextAction::array(0, new NextAction("reach melee", static_cast<float>(ACTION_MOVE) + (ai->IsTank(bot) ? 0.0f : 5.0f)), nullptr);
    }
    return nullptr;
}

bool CastHealingSpellAction::Execute(Event& event)
{
    Unit* target = GetTarget();
    bool result = CastAuraSpellAction::Execute(event);
    // Recipient proof for the Pathaleon review: generic heal decisions only
    // log the bot's current (enemy) target, never who actually got healed.
    // Trace starts (not landings) so missing landings stay distinguishable
    // from mis-targeted casts.
    if (result && target && ai->HasStrategy("pathaleon the calculator", BotState::BOT_STATE_COMBAT))
    {
        std::string canonical = getName();
        size_t suffix = canonical.find(" on party");
        if (suffix != std::string::npos)
            canonical.erase(suffix);
        uint32 id = context->GetValue<uint32>("spell id", canonical)->Get();
        std::ostringstream trace;
        trace << "result=cast;spell=" << id << ";target=" << target->GetName()
            << ";target_health=" << target->GetHealthPercent()
            << ";distance=" << bot->GetDistance(target)
            << ";los=" << bot->IsWithinLOSInMap(target)
            << ";moving=" << bot->IsMoving();
        GroupBotTrace::LogCcGate(ai, "pathaleon_healing", trace.str());
    }
    if (result && target && HealCoordination::UsesRaidTriage(ai))
        GroupBotTrace::LogReason(ai, "raid_healing", "cast_started", target,
            "spell=" + std::to_string(GetSpellID()) + ";action=" + getName() +
            ";target_hp=" + std::to_string(int(target->GetHealthPercent())) +
            ";form=" + std::to_string(bot->GetShapeshiftForm()));
    return result;
}

bool CastSpellAction::AllowsEncounterSpell(PlayerbotAI* ai, SpellEntry const* spellInfo, Unit* target)
{
    if (!GruulsLair::GruulAllowsSpell(ai, spellInfo, target)) return false;
    if (!Magtheridon::MagAllowsSpell(ai, spellInfo, target)) return false;
    if (!HellfireWarder::WarderAllowsSpell(ai, spellInfo, target)) return false;
    if (!Karazhan::NetherspiteAllowsSpell(ai, spellInfo, target)) return false;
    if (!Karazhan::PrinceAllowsSpell(ai, spellInfo, target)) return false;
    if (!GruulsLair::MaulgarAllowsSpell(ai, spellInfo, target)) return false;
    if (!Karazhan::AranAllowsSpell(ai, spellInfo, target)) return false;
    if (!Karazhan::IllhoofAllowsSpell(ai, spellInfo, target)) return false;
    if (!Karazhan::CuratorAllowsSpell(ai, spellInfo, target)) return false;
    if (!Karazhan::MaidenAllowsSpell(ai, spellInfo, target)) return false;
    if (!Karazhan::NightbaneAllowsSpell(ai, spellInfo, target)) return false;
    if (!Karazhan::FleshbeastAllowsSpell(ai, spellInfo, target)) return false;
    if (!OutlandWorldBoss::AllowsSpell(ai, spellInfo, target)) return false;
    if (!Serpentshrine::AllowsSpell(ai, spellInfo, target)) return false;
    if (!TempestKeep::AllowsSpell(ai, spellInfo, target)) return false;
    if (!RaidTrashCc::AllowsSpell(ai, spellInfo, target)) return false;
    return true;
}

bool CastSpellAction::isPossible()
{
    bool const gruul=GruulsLair::GetGruulEncounter(ai).active;
    if (!AllowsEncounterSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (spellName == "mount")
    {
        if (!bot->IsMounted() && !bot->IsInCombat())
        {
            return true;
        }
        if (bot->IsInCombat())
        {
            ai->Unmount();
            return false;
        }
    }

    Unit* spellTarget = GetTarget();
    if (!spellTarget)
    {
        ArenaBrain::RecordDecision(ai, -1, getName(), getName(), "spell_gate", "missing_target", 0, spellId);
        return false;
    }

    if (IsOfftankGeneralCombat(ai) && !OfftankAllowsControlSpell(ai, sServerFacade.LookupSpellInfo(spellId), spellTarget))
        return false;

    bool canReach = false;
    if (spellTarget == bot)
    {
        canReach = true;
    }
    else
    {
        float dist = bot->GetDistance(spellTarget, true, ai->IsRanged(bot) ? DIST_CALC_COMBAT_REACH : DIST_CALC_COMBAT_REACH_WITH_MELEE);
        if (range == ATTACK_DISTANCE) 
        {
            canReach = bot->CanReachWithMeleeAttack(spellTarget);
        }
        else 
        {
            canReach = dist <= (range + sPlayerbotAIConfig.contactDistance);
            if (!spellId)
            {
                ArenaBrain::RecordDecision(ai, -1, getName(), getName(), "spell_gate", "unresolved_spell", 0, spellId, SPELL_FAILED_NOT_KNOWN, spellTarget);
                return false;
            }

            const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(spellId);
            if (!pSpellInfo)
            {
                ArenaBrain::RecordDecision(ai, -1, getName(), getName(), "spell_gate", "missing_spell_template", 0, spellId, SPELL_FAILED_NOT_KNOWN, spellTarget);
                return false;
            }

            if (range != ATTACK_DISTANCE && pSpellInfo->rangeIndex != SPELL_RANGE_IDX_COMBAT && pSpellInfo->rangeIndex != SPELL_RANGE_IDX_SELF_ONLY && pSpellInfo->rangeIndex != SPELL_RANGE_IDX_ANYWHERE)
            {
                float max_range, min_range;
                if (ai->GetSpellRange(GetSpellName(), &max_range, &min_range))
                {
                    canReach = dist < max_range && dist >= min_range;
                }
            }
        }
    }

    if(!canReach)
    {
        ArenaBrain::RecordDecision(ai, -1, getName(), getName(), "spell_gate", "native_range", 0, spellId, SPELL_FAILED_OUT_OF_RANGE, spellTarget);
        if(gruul) GroupBotTrace::LogCcGate(ai,"gruul_native_cast","reason=native_range;action="+getName()+
            ";spell="+std::to_string(spellId)+";range="+std::to_string(range)+";distance="+std::to_string(bot->GetDistance(spellTarget)));
        return false;
    }
    
    // Check if the spell can be casted
    SpellCastResult native=SPELL_CAST_OK;
    bool ready=ai->CanCastSpell(spellName,spellTarget,0,nullptr,true,false,false,&native);
    if (!ready)
        ArenaBrain::RecordDecision(ai, -1, getName(), getName(), "spell_gate",
            native == SPELL_FAILED_NOT_KNOWN ? "not_known" : "native_check", 0, spellId, int(native), spellTarget);
    if(gruul && !ready) GroupBotTrace::LogCcGate(ai,"gruul_native_cast","reason=native_check;action="+getName()+
        ";spell="+std::to_string(spellId)+";native_result="+std::to_string(native)+";mana="+std::to_string(bot->GetPower(POWER_MANA)));
    return ready;
}

bool CastSpellAction::isUseful()
{
    // Reject reserved spells before the engine queues reach or form prerequisites.
    if (!ai->AllowsDungeonCombatSpell(sServerFacade.LookupSpellInfo(spellId))) return false;
    if (!GruulsLair::GruulAllowsSpell(ai,sServerFacade.LookupSpellInfo(spellId),GetTarget())) return false;
    if (!Magtheridon::MagAllowsSpell(ai,sServerFacade.LookupSpellInfo(spellId),GetTarget())) return false;
    if (!HellfireWarder::WarderAllowsSpell(ai,sServerFacade.LookupSpellInfo(spellId),GetTarget())) return false;
    if (!Karazhan::NetherspiteAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::PrinceAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!GruulsLair::MaulgarAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::AranAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::IllhoofAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::CuratorAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::MaidenAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::NightbaneAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Karazhan::FleshbeastAllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!OutlandWorldBoss::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!Serpentshrine::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!TempestKeep::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (!RaidTrashCc::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    // 2026-11-29: Skull focus: no harmful AoE / DoT spreading while the group Skull is engaged.
    if (!SkullFocus::AllowsSpell(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget(), getName())) return false;
    // Multi-healer cast awareness: skip a direct heal that other healers' casts already cover.
    if (!HealCoordination::AllowsHeal(ai, sServerFacade.LookupSpellInfo(spellId), GetTarget())) return false;
    if (ai->IsInVehicle() && !ai->IsInVehicle(false, false, true))
        return false;

    if(!AI_VALUE2(bool, "spell cast useful", spellName))
    {
        ArenaBrain::RecordDecision(ai, -1, getName(), getName(), "spell_gate",
            spellId ? "spell_cast_useful_false" : "unresolved_spell", 0, spellId);
        return false;
    }

    Unit* spellTarget = GetTarget();
    if (!spellTarget)
        return false;

    if (!spellTarget->IsInWorld() || spellTarget->GetMapId() != bot->GetMapId())
        return false;

    if (IsOfftankGeneralCombat(ai))
    {
        SpellEntry const* spell = sServerFacade.LookupSpellInfo(spellId);
        if ((IsOfftankSkullTarget(ai, spellTarget) && spell && !IsPositiveSpell(spell, bot, spellTarget)) ||
            !OfftankAllowsControlSpell(ai, spell, spellTarget)) return false;
    }

    return true;
}

NextAction** CastSpellAction::getPrerequisites()
{
    // Gruul's validated planner owns hostile approaches and tank-healer reach.
    // Queuing a generic reach action here cannot improve the cast and can
    // otherwise make the ordinary rotation wait on an intentionally blocked move.
    if (GruulsLair::GetGruulEncounter(ai).active) return nullptr;
    // Set the reach action as the cast spell prerequisite when needed
    std::string reachAction = GetReachActionName();
    if (dynamic_cast<CastCrowdControlSpellAction*>(this) && ShatteredHalls::FindActiveKargath(ai))
        reachAction = "kargath reach cc";
    if (!reachAction.empty())
    {
        const std::string targetName = GetTargetName();

        // No need for a reach action when target is self
        if (targetName != "self target")
        {
            const std::string spellName = GetSpellName();
            const std::string targetQualifier = GetTargetQualifier();

            // Generate the reach action with qualifiers
            std::vector<std::string> qualifiers = { spellName, targetName };
            if (!targetQualifier.empty())
            {
                qualifiers.push_back(targetQualifier);
            }

            const std::string qualifiersStr = Qualified::MultiQualify(qualifiers, "::");
            return NextAction::merge(NextAction::array(0, new NextAction(reachAction + "::" + qualifiersStr), NULL), Action::getPrerequisites());
        }
    }

    return Action::getPrerequisites();
}

void CastSpellAction::SetSpellName(const std::string& name, std::string spellIDContextName /*= "spell id"*/, bool force)
{
    if (force || spellName != name)
    {
        spellName = name;
        spellId = ai->GetAiObjectContext()->GetValue<uint32>(spellIDContextName, name)->Get();

        float spellRange;
        if (ai->GetSpellRange(spellName, &spellRange))
        {
            range = spellRange;
        }
    }
}

Unit* CastSpellAction::GetTarget()
{
    std::string targetName = GetTargetName();
    std::string targetNameQualifier = GetTargetQualifier();
    return targetNameQualifier.empty() ? AI_VALUE(Unit*, targetName) : AI_VALUE2(Unit*, targetName, targetNameQualifier);
}

bool CastPetSpellAction::isPossible()
{
    Unit* spellTarget = GetTarget();
    if (!spellTarget)
        return false;

    Unit* pet = AI_VALUE(Unit*, "pet target");
    if (pet && ai->IsSafe(pet))
    {
        const uint32& spellId = GetSpellID();
        if (pet->HasSpell(spellId) && pet->IsSpellReady(spellId))
        {
            // Check if the pet is not too far from the owner
            if (bot->GetDistance(pet) <= sPlayerbotAIConfig.sightDistance)
            {
                bool canReach = false;
                const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(spellId);
                if (pSpellInfo)
                {
                    const float dist = pet->GetDistance(spellTarget, true, DIST_CALC_COMBAT_REACH);
                    canReach = dist <= (range + sPlayerbotAIConfig.contactDistance);

                    if (pSpellInfo->rangeIndex != SPELL_RANGE_IDX_COMBAT && pSpellInfo->rangeIndex != SPELL_RANGE_IDX_SELF_ONLY && pSpellInfo->rangeIndex != SPELL_RANGE_IDX_ANYWHERE)
                    {
                        float max_range, min_range;
                        if (ai->GetSpellRange(GetSpellName(), &max_range, &min_range))
                        {
                            canReach = dist < max_range&& dist >= min_range;
                        }
                    }
                }

                if (canReach)
                {
                    return ai->CanCastSpell(spellId, spellTarget, 0, true);
                }
            }
        }
    }

    return false;
}

bool CastBuffSpellAction::Execute(Event& event)
{
    Unit* target = GetTarget();
    bool executed = CastAuraSpellAction::Execute(event);
    if (executed && target && target != bot)
    {
        std::string const key = GetSpellName() + ":" + std::to_string(target->GetObjectGuid().GetRawValue());
        context->GetValue<time_t>("last spell cast time", key)->Set(time(0));
    }
    return executed;
}

bool CastBuffSpellAction::isUseful()
{
    return CastSpellAction::isUseful() && !ai->HasFreshBuff(GetSpellName(), GetTarget(), isOwner);
}

bool CastAuraSpellAction::isUseful()
{
    return CastSpellAction::isUseful() && !ai->HasAura(GetSpellName(), GetTarget(), false, isOwner);
}

bool CastMeleeAoeSpellAction::isUseful()
{
    return CastSpellAction::isUseful() && sServerFacade.IsDistanceLessOrEqualThan(AI_VALUE2(float, "distance", GetTargetName()), radius);
}

bool CastEnchantItemAction::isPossible()
{
    if (!CastSpellAction::isPossible())
        return false;

    return GetSpellID() && AI_VALUE2(Item*, "item for spell", GetSpellID());
}

bool CastAoeHealSpellAction::isUseful()
{
    return CastSpellAction::isUseful();
}

bool HealHotPartyMemberAction::isUseful()
{
    return HealPartyMemberAction::isUseful() && !ai->HasAura(GetSpellName(), GetTarget());
}

bool CastVehicleSpellAction::isPossible()
{
    return ai->CanCastVehicleSpell(GetSpellID(), GetTarget());
}

bool CastVehicleSpellAction::isUseful()
{
    return ai->IsInVehicle(false, true);
}

bool CastVehicleSpellAction::Execute(Event& event)
{
    return ai->CastVehicleSpell(GetSpellID(), GetTarget(), speed, needTurn);
}

bool CastFrozenDeathboltAction::isPossible()
{
    Unit* target = GetTarget();

    if (!target)
        return false;

    if (target->GetDistance(bot) > range)
        return false;

    return CastVehicleSpellAction::isPossible();
}

bool CastWarStompAction::isUseful()
{
    // ignore distance check in pvp or duel
    if (!ai->HasStrategy("pvp", BotState::BOT_STATE_COMBAT) &&
        !ai->HasStrategy("duel", BotState::BOT_STATE_COMBAT))
    {
        Unit* target = AI_VALUE(Unit*, "current target");
        if (target)
            return AI_VALUE2(float, "distance", "current target") <= 8.0f;
        return false;
    }

    return true;
}

bool CastDevourHumanoidAction::isPossible()
{
    Unit* target = GetTarget();

    if (!target)
        return false;

    if (target->GetDistance(bot) > range)
        return false;

    return CastVehicleSpellAction::isPossible();
}

bool CastShootAction::isPossible()
{
    // Check if the bot has a ranged weapon equipped and has ammo
    UpdateWeaponInfo();
    if (rangedWeapon && !needsAmmo)
    {
        // Check if the target exist and it can be shot
        Unit* target = GetTarget();
        if (target && sServerFacade.IsWithinLOSInMap(bot, target))
        {
            return CastSpellAction::isPossible();
        }
    }

    return false;
}

bool CastShootAction::Execute(Event& event)
{
    bool succeeded = false;

    UpdateWeaponInfo();
    if (rangedWeapon && !needsAmmo)
    {
        // Prevent calling the shoot spell when already active
        Spell* autoRepeatSpell = ai->GetBot()->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL);
        if (autoRepeatSpell && (autoRepeatSpell->m_spellInfo->Id == GetSpellID()))
        {
            succeeded = true;
        }
        else if (CastSpellAction::Execute(event))
        {
            succeeded = true;
        }

        if (succeeded)
        {
            SetDuration(weaponDelay);
        }
    }

    return succeeded;
}

void CastShootAction::UpdateWeaponInfo()
{
    // Check if we have a new ranged weapon equipped
    const Item* equippedWeapon = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED);
    if (equippedWeapon)
    {
        if (equippedWeapon != rangedWeapon)
        {
            std::string spellName = "shoot";
            bool isRangedWeapon = false;

#ifdef MANGOSBOT_ZERO
            needsAmmo = true;
#endif

            const ItemPrototype* itemPrototype = equippedWeapon->GetProto();
            switch (itemPrototype->SubClass)
            {
                case ITEM_SUBCLASS_WEAPON_GUN:
                {
                    isRangedWeapon = true;
#ifdef MANGOSBOT_ZERO
                    spellName += " gun";
#endif
                    break;
                }
                case ITEM_SUBCLASS_WEAPON_BOW:
                {
                    isRangedWeapon = true;
#ifdef MANGOSBOT_ZERO
                    spellName += " bow";
#endif
                    break;
                }
                case ITEM_SUBCLASS_WEAPON_CROSSBOW:
                {
                    isRangedWeapon = true;
#ifdef MANGOSBOT_ZERO
                    spellName += " crossbow";
#endif
                    break;
                }
                case ITEM_SUBCLASS_WEAPON_WAND:
                {
                    isRangedWeapon = true;
#ifdef MANGOSBOT_ZERO
                    needsAmmo = false;
#endif
                    break;
                }
                case ITEM_SUBCLASS_WEAPON_THROWN:
                {
                    isRangedWeapon = true;
                    spellName = "throw";
                    break;
                }

                default: break;
            }

            // Set the new weapon parameters
            if (isRangedWeapon)
            {
                SetSpellName(spellName);
                rangedWeapon = equippedWeapon;
                weaponDelay = itemPrototype->Delay + sPlayerbotAIConfig.globalCoolDown;
            }
        }

        // Check the ammunition
#ifdef MANGOSBOT_ZERO
        needsAmmo = (GetSpellName() != "shoot") ? (AI_VALUE2(uint32, "item count", "ammo") <= 0) : false;
#endif
    }
    else
    {
        rangedWeapon = nullptr;
    }
}

bool RemoveBuffAction::isUseful()
{
    return ai->HasAura(name, bot);
}

bool RemoveBuffAction::Execute(Event& event)
{
    ai->RemoveAura(name);
    return !ai->HasAura(name, bot);
}

bool InterruptCurrentSpellAction::isUseful()
{
    for (int type = CURRENT_MELEE_SPELL; type < CURRENT_CHANNELED_SPELL; type++)
    {
        Spell* currentSpell = bot->GetCurrentSpell((CurrentSpellTypes)type);
        if (currentSpell && currentSpell->CanBeInterrupted())
            return true;
    }
    return false;
}

bool InterruptCurrentSpellAction::Execute(Event& event)
{
    bool interrupted = false;
    for (int type = CURRENT_MELEE_SPELL; type < CURRENT_CHANNELED_SPELL; type++)
    {
        Spell* currentSpell = bot->GetCurrentSpell((CurrentSpellTypes)type);
        if (currentSpell && currentSpell->CanBeInterrupted())
        {
            bot->InterruptSpell((CurrentSpellTypes)type);
            ai->SpellInterrupted(currentSpell->m_spellInfo->Id);
            interrupted = true;
        }
    }
    return interrupted;
}

Unit* CastSpellTargetAction::GetTarget()
{
    // Check for assigned targets
    const std::list<ObjectGuid>& possibleTargets = AI_VALUE(std::list<ObjectGuid>, targetsValue);
    if (!possibleTargets.empty())
    {
        for (const ObjectGuid& possibleTargetGuid : possibleTargets)
        {
            Unit* possibleTarget = ai->GetUnit(possibleTargetGuid);
            if (IsTargetValid(possibleTarget))
            {
                return possibleTarget;
            }
        }
    }
    else
    {
        // Check for the default target
        Unit* possibleTarget = CastSpellAction::GetTarget();
        if (IsTargetValid(possibleTarget))
        {
            return possibleTarget;
        }
    }

    return nullptr;
}

bool CastSpellTargetAction::IsTargetValid(Unit* target)
{
    return target &&
           ai->IsSafe(target) &&
           (bot == target || sServerFacade.GetDistance2d(bot, target) < sPlayerbotAIConfig.sightDistance) &&
           bot->IsInGroup(target) &&
           (!aliveCheck || !target->IsDead()) &&
           (!auraCheck || !ai->HasAura(GetSpellID(), target));
}

bool CastItemTargetAction::IsTargetValid(Unit* target)
{
    if (CastSpellTargetAction::IsTargetValid(target))
    {
        if (itemAuraCheck)
        {
            const uint32 itemId = GetItemId();
            const ItemPrototype* proto = sObjectMgr.GetItemPrototype(itemId);
            if (proto)
            {
                for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
                {
#ifdef MANGOSBOT_ZERO
                    if (proto->Spells[i].SpellTrigger == ITEM_SPELLTRIGGER_ON_USE || proto->Spells[i].SpellTrigger == ITEM_SPELLTRIGGER_ON_NO_DELAY_USE)
#else
                    if (proto->Spells[i].SpellTrigger == ITEM_SPELLTRIGGER_ON_USE)
#endif
                    {
                        if (proto->Spells[i].SpellId > 0 && ai->HasAura(proto->Spells[i].SpellId, target))
                        {
                            return false;
                        }
                    }
                }

                return true;
            }
        }
        else
        {
            return true;
        }
    }

    return false;
}

bool CastItemTargetAction::isUseful()
{
    const ItemPrototype* proto = sObjectMgr.GetItemPrototype(GetItemId());
    if (proto)
    {
        std::set<uint32>& skipSpells = AI_VALUE(std::set<uint32>&, "skip spells list");
        if (!skipSpells.empty())
        {
            for (int i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
            {
                const _Spell& spellData = proto->Spells[i];
                if (spellData.SpellId)
                {
                    if (skipSpells.find(spellData.SpellId) != skipSpells.end())
                    {
                        return false;
                    }
                }
            }
        }

        return true;
    }

    return false;
}

bool CastItemTargetAction::isPossible()
{
    uint32 itemId = GetItemId();
    if (!itemId)
        return false;

    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);

    if (!proto)
        return false;

    if (HasSpellCooldown(itemId))
        return false;

    if (!ai->HasCheat(BotCheatMask::item) && !bot->HasItemCount(itemId, 1))
        return false;

    uint32 spellCount = 0;

    for (int i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
    {
        _Spell const& spellData = proto->Spells[i];

        // no spell
        if (!spellData.SpellId)
            continue;

        // wrong triggering type
#ifdef MANGOSBOT_ZERO
        if (spellData.SpellTrigger != ITEM_SPELLTRIGGER_ON_USE && spellData.SpellTrigger != ITEM_SPELLTRIGGER_ON_NO_DELAY_USE)
#else
        if (spellData.SpellTrigger != ITEM_SPELLTRIGGER_ON_USE)
#endif
            continue;

        SpellEntry const* spellInfo = sSpellTemplate.LookupEntry<SpellEntry>(spellData.SpellId);
        if (!spellInfo)
        {
            continue;
        }

        spellCount++;
    }

    return spellCount;
}

bool CastItemTargetAction::Execute(Event& event)
{
    uint32 itemId = GetItemId();
    Unit* target = GetTarget();
    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);

    if (!proto)
        return false;

    Item* item = nullptr;

    if (!ai->HasCheat(BotCheatMask::item)) //If bot has no item cheat it needs an item to cast.
    {
        std::list<Item*> items = AI_VALUE2(std::list<Item*>, "inventory items", chat->formatQItem(itemId));

        if (items.empty())
            return false;

        item = items.front();
    }

    SpellCastTargets targets;
    if (target)
    {
        targets.setUnitTarget(target);
        targets.setDestination(target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());
    }
    else
        targets.m_targetMask = TARGET_FLAG_SELF;

    // use triggered flag only for items with many spell casts and for not first cast
    int count = 0;

    for (int i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
    {
        _Spell const& spellData = proto->Spells[i];

        // no spell
        if (!spellData.SpellId)
            continue;

        // wrong triggering type
#ifdef MANGOSBOT_ZERO
        if (spellData.SpellTrigger != ITEM_SPELLTRIGGER_ON_USE && spellData.SpellTrigger != ITEM_SPELLTRIGGER_ON_NO_DELAY_USE)
#else
        if (spellData.SpellTrigger != ITEM_SPELLTRIGGER_ON_USE)
#endif
            continue;

        SpellEntry const* spellInfo = sSpellTemplate.LookupEntry<SpellEntry>(spellData.SpellId);
        if (!spellInfo)
        {
            continue;
        }

        if (spellInfo->Targets & TARGET_FLAG_DEST_LOCATION)
            targets.m_targetMask = TARGET_FLAG_DEST_LOCATION;

        BotUseItemSpell* spell = new BotUseItemSpell(bot, spellInfo, (count > 0) ? TRIGGERED_OLD_TRIGGERED : TRIGGERED_NONE);

        Item* tItem = nullptr;

        if (item)
        {
            spell->SetCastItem(item);
            item->SetUsedInSpell(true);
        }

        spell->m_clientCast = true;

        bool result = (spell->ForceSpellStart(&targets) == SPELL_CAST_OK);

        if (!result)
            return false;

        if (ai->HasCheat(BotCheatMask::item))
        {
            if (!HasSpellCooldown(itemId))
            {
                bot->RemoveSpellCooldown(*spellInfo, false);
                bot->AddCooldown(*spellInfo, proto, false);
            }
        }

        ++count;
    }

    return count;
}

bool CastItemTargetAction::HasSpellCooldown(uint32 itemId)
{
    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);

    if (!proto)
        return false;

    uint32 spellId = 0;
    for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
    {
        if (proto->Spells[i].SpellTrigger != ITEM_SPELLTRIGGER_ON_USE)
        {
            continue;
        }

        if (proto->Spells[i].SpellId > 0)
        {
            if (!sServerFacade.IsSpellReady(bot, proto->Spells[i].SpellId))
                return true;

            if (!sServerFacade.IsSpellReady(bot, proto->Spells[i].SpellId, itemId))
                return true;
        }
    }

    return false;
}
