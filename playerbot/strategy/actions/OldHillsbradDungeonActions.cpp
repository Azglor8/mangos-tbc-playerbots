#include "playerbot/playerbot.h"
#include "OldHillsbradDungeonActions.h"
#include "playerbot/strategy/generic/OldHillsbradDungeonHelpers.h"
#include "playerbot/ServerFacade.h"
#include "Entities/DynamicObject.h"
#include "Entities/Pet.h"
#include "AI/BaseAI/CreatureAI.h"
#include "Groups/Group.h"

using namespace ai;
using namespace ai::OldHillsbrad;

bool SkarlocMoveOutOfConsecrationAction::isUseful()
{
    return IsRetreating() || IsInConsecrationDanger(ai, FindSkarloc(ai));
}

bool SkarlocMoveOutOfConsecrationAction::IsRetreating()
{
    if (!retreatUntil || !bot->IsAlive() || bot->GetMapId() != MAP_OLD_HILLSBRAD ||
        int32(retreatUntil - WorldTimer::getMSTime()) <= 0 ||
        hypot(bot->GetPositionX() - retreatX, bot->GetPositionY() - retreatY) <= 1.5f ||
        !IsInConsecrationDanger(ai, FindSkarloc(ai)))
    {
        retreatUntil = 0;
        return false;
    }
    return true;
}

bool SkarlocMoveOutOfConsecrationAction::Execute(Event&)
{
    if (IsRetreating())
    {
        if (!IsConsecrationPositionUnsafe(ai, retreatX, retreatY))
        {
            TraceMovementGate(ai, getName(), FindSkarloc(ai), "evacuation", "finishing_retreat");
            return !bot->IsStopped() || MoveTo(bot->GetMapId(), retreatX, retreatY, retreatZ, false, false, false, true);
        }
        retreatUntil = 0; // A new field covered the previous destination; replan below.
    }
    Unit* skarloc = FindSkarloc(ai);
    if (!IsInConsecrationDanger(ai, skarloc))
        return false;

    // Prefer the live ground field as the evacuation origin: Consecration
    // persists ~8s after the cast, so the boss position alone goes stale.
    float originX = 0.0f, originY = 0.0f;
    float distance = 0.0f;
    if (DynamicObject* field = FindConsecration(ai))
    {
        distance = sServerFacade.GetDistance2d(bot, field);
        originX = field->GetPositionX();
        originY = field->GetPositionY();
    }
    else
    {
        // No field yet (cast just started): fall back to the boss footprint.
        if (!IsCastingConsecration(skarloc))
            return false;
        distance = sServerFacade.GetDistance2d(bot, skarloc);
        if (distance >= CONSECRATION_DANGER_DISTANCE)
            return false;
        originX = skarloc->GetPositionX();
        originY = skarloc->GetPositionY();
    }

    float dx = bot->GetPositionX() - originX;
    float dy = bot->GetPositionY() - originY;
    float length = sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        // Deterministic fallback avoids failing when bot and origin coincide.
        dx = cos(bot->GetOrientation());
        dy = sin(bot->GetOrientation());
        length = 1.0f;
    }

    float const radialAngle = atan2(dy, dx);
    float const safeDistance = ai->IsTank(bot) ? CONSECRATION_TANK_DISTANCE : CONSECRATION_SAFE_DISTANCE;
    ai->InterruptSpell();
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        // Prefer straight out, then alternate clockwise/counterclockwise routes.
        int const step = (attempt + 1) / 2;
        float const angle = radialAngle + (attempt % 2 ? 1.0f : -1.0f) * step * M_PI / 8.0f;
        float const x = originX + cos(angle) * safeDistance;
        float const y = originY + sin(angle) * safeDistance;
        float z = bot->GetPositionZ();
        bot->UpdateAllowedPositionZ(x, y, z);
        if (fabs(z - bot->GetPositionZ()) > 6.0f || !bot->IsWithinLOS(x, y, z) ||
            IsConsecrationPositionUnsafe(ai, x, y))
            continue;
        bool healerCanReach = true;
        if (ai->IsTank(bot) && bot->GetGroup())
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            {
                Player* healer = ref->getSource();
                if (healer && healer->IsAlive() && ai->IsHeal(healer) && bot->IsWithinDistInMap(healer, 40.0f))
                    healerCanReach = healerCanReach && hypot(x - healer->GetPositionX(), y - healer->GetPositionY()) < 38.0f && healer->IsWithinLOS(x, y, z);
            }
        if (!healerCanReach)
            continue;
        bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
        sLog.outString("[OldHillsbradAI] bot=%s mechanic=skarloc_consecration distance=%.2f route=%u destination=(%.2f,%.2f,%.2f) move=%u",
            bot->GetName(), distance, attempt, x, y, z, moved ? 1u : 0u);
        if (moved)
        {
            retreatX = x; retreatY = y; retreatZ = z;
            retreatUntil = WorldTimer::getMSTime() + 3000;
            TraceMovementGate(ai, getName(), skarloc, "evacuation", "retreat_started", safeDistance);
            return true;
        }
    }
    sLog.outString("[OldHillsbradAI] bot=%s mechanic=skarloc_consecration result=no_safe_route", bot->GetName());
    return false;
}



bool SkarlocFocusTargetAction::isUseful()
{
    if (!bot->IsAlive() || (ai->IsHeal(bot) && !ai->IsTank(bot)) ||
        IsInConsecrationDanger(ai, FindSkarloc(ai)))
        return false;
    Unit* target = FindSkarlocFocusTarget(ai);
    if (!target)
        return false;
    Unit* current = AI_VALUE(Unit*, "current target");
    if (current != target || bot->GetVictim() != target || ConfigurePet(false))
        return true;
    std::string const taunt = SkarlocTaunt(bot);
    return ai->IsTank(bot) && target->GetVictim() != bot &&
        !taunt.empty() && ai->CanCastSpell(taunt, target, EFFECT_MASK_ALL);
}

bool SkarlocFocusTargetAction::Execute(Event&)
{
    if (!isUseful())
        return false;
    Unit* target = FindSkarlocFocusTarget(ai);
    if (!target)
        return false;
    ConfigurePet(true);
    if (!Attack(ai->GetMaster(), target))
        return false;
    std::string const taunt = SkarlocTaunt(bot);
    bool const taunted = ai->IsTank(bot) &&
        target->GetVictim() != bot && !taunt.empty() &&
        ai->CanCastSpell(taunt, target, EFFECT_MASK_ALL) && ai->CastSpell(taunt, target);
    sLog.outString("[OldHillsbradAI] bot=%s mechanic=skarloc_focus entry=%u target=%s taunted=%u",
        bot->GetName(), target->GetEntry(), target->GetName(), taunted ? 1u : 0u);
    return true;
}

bool SkarlocRescueHealerAction::isUseful()
{
    if (!bot->IsAlive() || !ai->IsTank(bot))
        return false;
    Unit* target = FindHealerAttacker(ai);
    if (!target)
        return false;
    std::string const taunt = SkarlocTaunt(bot);
    if (!taunt.empty() && ai->CanCastSpell(taunt, target, EFFECT_MASK_ALL))
        return true;
    if (IsInConsecrationDanger(ai, FindSkarloc(ai)))
        return false;
    return !bot->IsWithinLOSInMap(target, true) || sServerFacade.GetDistance2d(bot, target) > 5.0f;
}

bool SkarlocRescueHealerAction::Execute(Event&)
{
    Unit* target = FindHealerAttacker(ai);
    if (!target || !isUseful())
        return false;
    std::string const taunt = SkarlocTaunt(bot);
    if (!taunt.empty() && ai->CanCastSpell(taunt, target, EFFECT_MASK_ALL))
    {
        bot->SetSelectionGuid(target->GetObjectGuid());
        SET_AI_VALUE(Unit*, "current target", target);
        bot->Attack(target, false);
        bool const cast = ai->CastSpell(taunt, target);
        TraceMovementGate(ai, getName(), target, "rescue", cast ? "taunt_cast" : "taunt_failed");
        return cast;
    }
    // Approach a safe melee/taunt point rather than chasing the attacker into the field.
    float const angleToBot = atan2(bot->GetPositionY() - target->GetPositionY(), bot->GetPositionX() - target->GetPositionX());
    float const approachDistance = 4.0f;
    for (int attempt = 0; attempt < 8; ++attempt)
    {
        float const angle = angleToBot + ((attempt + 1) / 2) * (attempt % 2 ? 1.0f : -1.0f) * M_PI / 4.0f;
        float const x = target->GetPositionX() + cos(angle) * approachDistance;
        float const y = target->GetPositionY() + sin(angle) * approachDistance;
        float z = bot->GetPositionZ();
        bot->UpdateAllowedPositionZ(x, y, z);
        if (fabs(z - bot->GetPositionZ()) > 6.0f || !bot->IsWithinLOS(x, y, z) ||
            !target->IsWithinLOS(x, y, z) || IsConsecrationPositionUnsafe(ai, x, y))
            continue;
        // Do not cut through a live field to reach the safe endpoint.
        bool safe = true;
        for (int sample = 1; sample <= 8 && safe; ++sample)
            safe = !IsConsecrationPositionUnsafe(ai, bot->GetPositionX() + (x - bot->GetPositionX()) * sample / 8.0f,
                bot->GetPositionY() + (y - bot->GetPositionY()) * sample / 8.0f);
        if (!safe)
            continue;
        bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
        TraceMovementGate(ai, getName(), target, "rescue", moved ? "approach_taunt_range" : "approach_failed", approachDistance);
        if (moved)
            return true;
    }
    TraceMovementGate(ai, getName(), target, "rescue", "no_safe_taunt_position");
    return false;
}

bool SkarlocHoldDpsAction::isUseful()
{
    if (!ShouldHoldDps(ai))
        return false;
    Pet* pet = bot->GetPet();
    return bot->GetVictim() || (pet && pet->GetVictim());
}

bool SkarlocHoldDpsAction::Execute(Event&)
{
    if (!ShouldHoldDps(ai))
        return false;
    bot->AttackStop();
    if (Pet* pet = bot->GetPet())
        pet->AttackStop();
    TraceMovementGate(ai, getName(), AI_VALUE(Unit*, "current target"), "threat", "brief_dps_pause");
    return true;
}

bool SkarlocFocusTargetAction::ConfigurePet(bool apply)
{
    Pet* pet = bot->GetPet();
    if (!pet || !FindEncounterTank(ai))
        return false;
    bool change = false;
    // Work on a copy because ToggleAutocast mutates m_autospells.
    auto const spells = pet->m_autospells;
    for (uint32 id : spells)
    {
        SpellEntry const* spell = sServerFacade.LookupSpellInfo(id);
        if (!spell)
            continue;
        bool competing = IsAreaOfEffectSpell(spell);
        for (int effect = 0; effect < 3; ++effect)
            competing = competing || spell->Effect[effect] == SPELL_EFFECT_ATTACK_ME ||
                spell->Effect[effect] == SPELL_EFFECT_THREAT || spell->EffectApplyAuraName[effect] == SPELL_AURA_MOD_TAUNT;
        if (!competing)
            continue;
        change = true;
        if (apply)
        {
            if (petGuid != pet->GetObjectGuid())
            {
                disabledPetSpells.clear();
                petGuid = pet->GetObjectGuid();
            }
            disabledPetSpells.push_back(id);
            pet->ToggleAutocast(id, false);
        }
    }
    return change;
}

void SkarlocFocusTargetAction::RestorePet()
{
    if (Pet* pet = bot->GetPet())
        if (petGuid == pet->GetObjectGuid())
            for (uint32 spell : disabledPetSpells)
                if (pet->HasSpell(spell))
                    pet->ToggleAutocast(spell, true);
    disabledPetSpells.clear();
    petGuid.Clear();
}

bool SkarlocDisableFightStrategyAction::Execute(Event& event)
{
    if (auto* focus = dynamic_cast<SkarlocFocusTargetAction*>(ai->GetAiObjectContext()->GetAction("skarloc focus target")))
        focus->RestorePet();
    if (Action* escape = ai->GetAiObjectContext()->GetAction("skarloc move out of consecration"))
        escape->Reset();
    return ChangeAllStrategyAction::Execute(event);
}

bool SkarlocDispelHammerOfJusticeAction::isUseful()
{
    if (!bot->IsAlive())
        return false;
    std::string const dispel = SkarlocDispelSpell(bot);
    if (dispel.empty())
        return false;
    Unit* target = FindHammerOfJusticeTarget(ai);
    return target != nullptr && ai->CanCastSpell(dispel, target, EFFECT_MASK_ALL);
}

bool SkarlocDispelHammerOfJusticeAction::Execute(Event&)
{
    std::string const dispel = SkarlocDispelSpell(bot);
    if (dispel.empty())
        return false;
    Unit* target = FindHammerOfJusticeTarget(ai);
    if (!target)
        return false;

    if (bot->IsNonMeleeSpellCasted(true))
        ai->InterruptSpell();

    bool const cast = ai->CastSpell(dispel, target);
    sLog.outString("[OldHillsbradAI] bot=%s mechanic=dispel_hoj target=%s spell=%s success=%u",
        bot->GetName(), target->GetName(), dispel.c_str(), cast ? 1u : 0u);
    return cast;
}
