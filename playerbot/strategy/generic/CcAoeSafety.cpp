#include "playerbot/playerbot.h"
#include "playerbot/GroupBotTrace.h"
#include "CcAoeSafety.h"
#include "KarazhanDungeonHelpers.h"
#include "OfftankStrategy.h"
#include "RaidTrashCcHelpers.h"
#include "playerbot/strategy/Action.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "playerbot/strategy/values/RtiTargetValue.h"
#include "playerbot/strategy/values/TargetValue.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

bool ai::IsCasterDamageAoeAction(Action* action)
{
    if (!action)
        return false;
    std::string const& name = action->getName();
    return name == "blizzard" || name == "flamestrike" || name == "arcane explosion" ||
        name == "cone of cold" || name == "blast wave" || name == "dragon's breath" ||
        name == "rain of fire" || name == "hellfire" || name == "shadowfury" ||
        name == "seed of corruption" || name == "seed of corruption on attacker" ||
        name == "ilhoof blizzard" || name == "ilhoof seed of corruption" ||
        name == "morogrim seed";
}

// Before:
// bool CrowdControlAoeSafetyMultiplier::IsProtectedTarget(Unit* unit) const
bool CrowdControlAoeSafetyMultiplier::IsProtectedTarget(Unit* unit, bool markerProtects) const
{
    if (!unit || !unit->IsInWorld() || !unit->IsAlive() || unit->GetMap() != bot->GetMap() || !bot->CanAttack(unit))
        return false;

    // 2026-11-29: a tank is ordered to break a CC'd Skull, so the Skull itself does
    // not veto the tank's AoE (other CC'd mobs in the radius still do).
    if (IsTankSkullCcOverride(ai, unit))
        return false;

    if (PossibleAttackTargetsValue::HasBreakableCC(unit, bot) ||
        PossibleAttackTargetsValue::HasUnBreakableCC(unit, bot) ||
        RaidTrashCc::IsPoolCcTarget(ai, unit))
        return true;

    // Tank Swipe: an RTI CC marker that has no CC applied yet does not protect
    // the unit (it sits in melee with the tank and would veto Swipe all pull).
    if (!markerProtects)
        return false;

    Group* group = bot->GetGroup();
    if (!group)
        return false;

    for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
    {
        Player* member = reference->getSource();
        PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
        if (!memberAi || !CanBotControlTarget(memberAi, unit))
            continue;

        std::string const marker = memberAi->GetAiObjectContext()->GetValue<std::string>("rti cc")->Get();
        int const index = RtiTargetValue::GetRtiIndex(marker);
        if (index >= 0 && group->GetTargetIcon(index) == unit->GetObjectGuid())
            return true;
    }

    if (group->GetTargetIcon(4) == unit->GetObjectGuid() &&
        IsManualCcMarkControllable(ai, unit, 4))
        return true;

    return false;
}

// Before:
// bool CrowdControlAoeSafetyMultiplier::IsProtectedTargetInRadius(float x, float y, float z, float radius) const
bool CrowdControlAoeSafetyMultiplier::IsProtectedTargetInRadius(float x, float y, float z, float radius, bool markerProtects) const
{
    if (radius <= 0.0f)
        return false;

    // A grid scan sees unassigned player-cast CC as well as marked bot CC,
    // including units excluded from normal attack/free-move/LoS value lists.
    float const margin = sPlayerbotAIConfig.aoeCcSafetyMargin;
    float const scanRange = bot->GetDistance(x, y, z) + radius + std::max(15.0f, margin) + 5.0f;
    std::list<Unit*> targets;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, scanRange);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(targets, check);
    Cell::VisitAllObjects(bot, searcher, scanRange);
    for (Unit* unit : targets)
    {
        // Fear moves: allow a larger buffer than stationary Polymorph/Sap.
        float const buffer = unit && sServerFacade.IsFeared(unit) ? std::max(15.0f, margin) : margin;
        // Before:
        // if (IsProtectedTarget(unit) && unit->GetDistance(x, y, z) <= radius + buffer)
        if (IsProtectedTarget(unit, markerProtects) && unit->GetDistance(x, y, z) <= radius + buffer)
            return true;
    }
    return false;
}

float CrowdControlAoeSafetyMultiplier::GetValue(Action* action)
{
    if (!action)
        return 1.0f;

    std::string actionName = action->getName();
    bool const ilhoofAoe = actionName == "ilhoof blizzard" || actionName == "ilhoof seed of corruption" ||
        actionName == "ilhoof consecration";
    if (ilhoofAoe) actionName.erase(0, 7);
    bool const morogrimSeed = actionName == "morogrim seed";
    if (morogrimSeed) actionName = "seed of corruption";
    bool const casterDamageAoe = IsCasterDamageAoeAction(action) &&
        (bot->getClass() == CLASS_MAGE || bot->getClass() == CLASS_WARLOCK);
    uint32 const spellId = AI_VALUE2(uint32, "spell id", actionName);
    SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
    // Before: only Swipe was special-cased when the spell record did not
    // describe the harmful area correctly.
    // bool const explicitSwipe = actionName == "swipe" || actionName == "swipe (bear)";
    bool const explicitSwipe = actionName == "swipe" || actionName == "swipe (bear)";
    bool const explicitMagmaTotem = actionName == "magma totem";
    bool const explicitConsecration = actionName == "consecration";
    bool const explicitMultiShot = actionName == "multi-shot";
    bool const explicitChainLightning = actionName == "chain lightning";
    bool const chainDamage = explicitChainLightning ||
        (spellInfo && (spellInfo->EffectChainTarget[0] > 1 || spellInfo->EffectChainTarget[1] > 1 || spellInfo->EffectChainTarget[2] > 1) &&
         !IsPositiveSpell(spellInfo, bot, action->GetTarget()));
    bool const seed = actionName == "seed of corruption" || actionName == "seed of corruption on attacker";
    if (!spellInfo && !explicitSwipe && !explicitMagmaTotem && !explicitMultiShot && !explicitChainLightning && !casterDamageAoe)
        return 1.0f;
    // Before: a self-targeted Magma Totem summon could be classified as
    // positive before its harmful pulse was evaluated.
    // if (spellInfo && IsPositiveSpell(spellInfo, bot, action->GetTarget()))
    if (spellInfo && !explicitMagmaTotem && !explicitConsecration && IsPositiveSpell(spellInfo, bot, action->GetTarget()))
        return 1.0f;

    // TBC Consecration is represented as a persistent-area aura and is not
    // consistently reported by IsAreaOfEffectSpell(). Treat it explicitly as
    // harmful caster-centred AoE so it cannot break an RTI CC assignment.
    // Before: Magma Totem was not recognised because its cast spell only
    // summons a totem; the damaging periodic AoE belongs to that totem.
    // bool const harmfulAoe = explicitSwipe || actionName == "consecration" ||
    //     (spellInfo && IsAreaOfEffectSpell(spellInfo));
    bool const harmfulAoe = casterDamageAoe || explicitSwipe || explicitMagmaTotem || explicitMultiShot || chainDamage || actionName == "consecration" ||
        (spellInfo && IsAreaOfEffectSpell(spellInfo));
    if (!harmfulAoe)
        return 1.0f;

    float radius = 0.0f;
    for (uint32 effect = 0; spellInfo && effect < MAX_EFFECT_INDEX; ++effect)
    {
        radius = std::max(radius,
            GetSpellRadius(sSpellRadiusStore.LookupEntry(spellInfo->EffectRadiusIndex[effect])));
    }

    if (explicitSwipe)
        radius = std::max(radius, 5.0f);
    // Magma Totem's harmful pulse has an 8-yard radius. Its self-cast
    // summon spell does not expose that footprint through EffectRadiusIndex.
    if (explicitMagmaTotem)
        radius = std::max(radius, 8.0f);
    if (explicitConsecration)
        radius = std::max(radius, 8.0f);
    // Multi-Shot selects additional hostile units around its primary target.
    // Treat that selection area explicitly because it is not consistently
    // exposed as an AoE radius by the player-cast spell record.
    if (explicitMultiShot)
        radius = std::max(radius, 10.0f);
    // Chain damage spells (such as Chain Lightning) jump between targets within CHAIN_SPELL_JUMP_RADIUS (10yd).
    if (chainDamage)
        radius = std::max(radius, (float)CHAIN_SPELL_JUMP_RADIUS);
    // Seed's application is a single-target aura; its later explosion is 15yd.
    if (seed)
        radius = std::max(radius, 15.0f);
    if (radius <= 0.0f)
        radius = casterDamageAoe ? std::max(10.0f, sPlayerbotAIConfig.aoeRadius) : sPlayerbotAIConfig.aoeRadius;

    Unit* actionTarget = action->GetTarget();
    float x = actionTarget ? actionTarget->GetPositionX() : bot->GetPositionX();
    float y = actionTarget ? actionTarget->GetPositionY() : bot->GetPositionY();
    float z = actionTarget ? actionTarget->GetPositionZ() : bot->GetPositionZ();
    if (spellInfo && !explicitConsecration && !ilhoofAoe && (spellInfo->Targets & TARGET_FLAG_DEST_LOCATION))
    {
        // Match PlayerbotAI::CastSpell's destination selection exactly.
        WorldLocation const aoe = AI_VALUE(WorldLocation, "aoe position");
        if (aoe.coord_x != 0)
        {
            x = aoe.coord_x;
            y = aoe.coord_y;
            z = aoe.coord_z;
        }
    }
    else if (actionName == "arcane explosion" || actionName == "hellfire" ||
        dynamic_cast<CastMeleeAoeSpellAction*>(action) || explicitSwipe || explicitMagmaTotem || actionName == "consecration")
    {
        x = bot->GetPositionX();
        y = bot->GetPositionY();
        z = bot->GetPositionZ();
    }
#ifdef MANGOSBOT_ONE
    if (casterDamageAoe && !morogrimSeed)
    {
        bool const impMechanic = ilhoofAoe && Karazhan::IllhoofImpAoe(ai, actionName, actionTarget);
        if (ilhoofAoe && !impMechanic) return 0.0f;
        if (!impMechanic && !ai->HasStrategy("aoe", BotState::BOT_STATE_COMBAT))
            return 0.0f;
        uint32 count = 0;
        if (impMechanic)
        {
            count = Karazhan::CountIllhoofImps(Karazhan::GetIllhoofEncounter(ai), x, y, z, radius);
        }
        else
            for (ObjectGuid const& guid : AI_VALUE(std::list<ObjectGuid>, "possible targets no los"))
            {
                Unit* unit = ai->GetUnit(guid);
                if (IsGroupEngagedAoeTarget(ai, unit) && unit->GetDistance(x, y, z) <= radius) ++count;
            }
        uint32 const required = impMechanic ? 3 : sPlayerbotAIConfig.aoeMinTargets;
        if (count < required)
        {
            GroupBotTrace::LogReason(ai, "aoe|" + actionName, "insufficient_group_combat_targets", actionTarget,
                "targets=" + std::to_string(count) + ";required=" + std::to_string(required));
            return 0.0f;
        }
    }
#endif
    // Before:
    // if (IsProtectedTargetInRadius(x, y, z, radius))
    if (IsProtectedTargetInRadius(x, y, z, radius, !explicitSwipe))
    {
        GroupBotTrace::LogReason(ai, "aoe|" + actionName, "crowd_control_safety_barrier", actionTarget,
            "radius=" + std::to_string(radius) + ";margin=" + std::to_string(sPlayerbotAIConfig.aoeCcSafetyMargin));
        return 0.0f;
    }

    return 1.0f;
}

bool CrowdControlPriorityMultiplier::NeedsImmediateControl(Unit* target) const
{
    if (!target || !target->IsInWorld() || !target->IsAlive())
        return false;

    bool const hasBreakableCc = PossibleAttackTargetsValue::HasBreakableCC(target, bot);
    bool const hasUnbreakableCc = PossibleAttackTargetsValue::HasUnBreakableCC(target, bot);
    if (!hasBreakableCc && !hasUnbreakableCc)
        return true;

    // Before: an assigned Polymorph/Fear was allowed to expire completely
    // before its normal trigger became active again.
    if (bot->getClass() == CLASS_MAGE && ai->HasAura("polymorph", target))
        return !ai->HasAura("polymorph", target, false, false, -1, false, 3000);

    if (bot->getClass() == CLASS_WARLOCK && ai->HasAura("fear", target))
        return !ai->HasAura("fear", target, false, false, -1, false, 3000);

    return false;
}

bool CrowdControlPriorityMultiplier::IsControlAction(std::string const& actionName) const
{
    // Before: the warlock action objects report their runtime names as "fear"
    // and "banish". Matching only their descriptive ActionNode names left them
    // at normal emergency relevance instead of the intended CC-priority boost.
    // return actionName == "polymorph" || actionName == "fear on cc" ||
    //     actionName == "banish on cc" || actionName == "hibernate" ||
    return actionName == "polymorph" || actionName == "fear" ||
        actionName == "fear on cc" || actionName == "banish" ||
        actionName == "banish on cc" || actionName == "hibernate" ||
        actionName == "entangling roots" || actionName == "freezing trap" ||
        actionName == "scare beast" || actionName == "sap" ||
        actionName == "shackle undead" || actionName == "repentance" ||
        actionName == "turn undead" || actionName == "pullcc retry" ||
        actionName == "raid trash cc" || actionName == "tempest keep mind control" ||
        actionName == "tempest keep power up stop";
}

bool CrowdControlPriorityMultiplier::CanControlTarget(Unit* target)
{
    uint32 const now = WorldTimer::getMSTime();
    if (cachedAtMs && cachedTarget == target->GetObjectGuid() && WorldTimer::getMSTimeDiff(cachedAtMs, now) < 250)
        return cachedResult;

    if (!CanBotControlTarget(ai, target))
    {
        cachedTarget = target->GetObjectGuid();
        cachedAtMs = now ? now : 1;
        cachedResult = false;
        return false;
    }

    // Only failures that can never resolve on this target count as "cannot
    // control". Cooldown, mana, range and casting state are transient and keep
    // the controller waiting for its retry as before.
    auto permanent = [](SpellCastResult result)
    {
        return result == SPELL_FAILED_BAD_TARGETS || result == SPELL_FAILED_BAD_IMPLICIT_TARGETS ||
            result == SPELL_FAILED_IMMUNE || result == SPELL_FAILED_TARGET_ENEMY ||
            result == SPELL_FAILED_TARGET_FRIENDLY || result == SPELL_FAILED_TARGETS_DEAD ||
            result == SPELL_FAILED_ONLY_OUTDOORS || result == SPELL_FAILED_ONLY_INDOORS;
    };
    static char const* const spells[] = { "polymorph", "fear", "banish", "hibernate", "entangling roots",
        "freezing trap", "scare beast", "sap", "shackle undead", "repentance", "turn undead" };
    bool controllable = false;
    for (char const* name : spells)
    {
        uint32 const spellId = context->GetValue<uint32>("spell id", name)->Get();
        if (!spellId || !bot->HasSpell(spellId))
            continue;
        // Hibernate on an undead, Shackle on a beast, etc.: never valid.
        if (!Spell::CheckTargetCreatureType(target, sServerFacade.LookupSpellInfo(spellId)))
            continue;
        SpellCastResult result = SPELL_CAST_OK;
        if (ai->CanCastSpell(name, target, 0, nullptr, true, true, true, &result) || !permanent(result))
        {
            // Offtanks only crowd-control a mob that is beating on a non-tank
            // (OfftankAllowsControlSpell); otherwise the CC can never be cast
            // and holding every other action would freeze the tank.
            if (OfftankAllowsControlSpell(ai, sServerFacade.LookupSpellInfo(spellId), target))
            {
                controllable = true;
                break;
            }
        }
    }
    cachedTarget = target->GetObjectGuid();
    cachedAtMs = now ? now : 1;
    cachedResult = controllable;
    return controllable;
}

float CrowdControlPriorityMultiplier::GetValue(Action* action)
{
    if (!action)
        return 1.0f;

    Unit* target = AI_VALUE(Unit*, "rti cc target");
    bool const needsImmediateControl = NeedsImmediateControl(target);
    // 25 Oct Spell Shade pulls: Hibernate (undead) and the offtank Turn Undead
    // veto could never be cast, so the "must control" state zeroed every other
    // action and the tanks stood frozen. No usable CC means nothing to prioritise.
    if (needsImmediateControl && !CanControlTarget(target))
        return 1.0f;
    if (!needsImmediateControl)
    {
        std::string const actionName = action->getName();
        if (actionName == "banish" || actionName == "banish on cc" ||
            actionName == "fear" || actionName == "fear on cc")
        {
            std::ostringstream ccGate;
            ccGate << "stage=priority;action=" << actionName
                << ";rti_target=" << (target ? target->GetName() : "none")
                << ";rti_target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
                << ";needs_immediate_control=0;control_action="
                << (IsControlAction(actionName) ? 1 : 0)
                << ";multiplier=1;result=control_not_needed";
            GroupBotTrace::LogCcGate(ai, "priority|" + actionName, ccGate.str());
        }
        return 1.0f;
    }

    std::string const actionName = action->getName();
    bool const controlAction = IsControlAction(actionName);
    float multiplier = 0.0f;
    if (controlAction)
        multiplier = 10.0f;

    // Keep the controller able to approach its assignment and survive close
    // contact, but do not let ordinary damage casts occupy the next CC retry.
    else if (actionName == "reach spell" || actionName == "flee" ||
        actionName == "move out of enemy contact" || actionName == "wait")
        multiplier = 1.0f;

    // Banish/Fear are the two warlock actions affected by the runtime-name
    // mismatch. Emit an edge-triggered record that shows the exact multiplier
    // applied without flooding the trace on every combat update.
    if (actionName == "banish" || actionName == "banish on cc" ||
        actionName == "fear" || actionName == "fear on cc")
    {
        std::ostringstream ccGate;
        ccGate << "stage=priority;action=" << actionName
            << ";rti_target=" << (target ? target->GetName() : "none")
            << ";rti_target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
            << ";needs_immediate_control=" << (needsImmediateControl ? 1 : 0)
            << ";control_action=" << (controlAction ? 1 : 0)
            << ";multiplier=" << multiplier
            << ";result=" << (controlAction ? "promoted" : "not_control_action");
        GroupBotTrace::LogCcGate(ai, "priority|" + actionName, ccGate.str());
    }

    return multiplier;
}
