
#include "playerbot/playerbot.h"
#include "DruidTriggers.h"
#include "DruidActions.h"
#include "playerbot/ServerFacade.h"
#include "Spells/Spell.h"

using namespace ai;

bool MarkOfTheWildOnPartyTrigger::IsActive()
{
    return bot->GetGroup() ? FindWildBuffGroupTarget(ai, false) != nullptr : BuffOnPartyTrigger::IsActive();
}

bool GiftOfTheWildOnPartyTrigger::IsActive()
{
    return FindWildBuffGroupTarget(ai, true) != nullptr;
}

bool EntanglingRootsKiteTrigger::IsActive() 
{ 
	if (!DebuffTrigger::IsActive())
		return false;

    if (AI_VALUE(uint8, "attackers count") > 3)
        return false;

	if (!GetTarget()->HasMana())
		return false;

    std::list<ObjectGuid> attackers = context->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    for (std::list<ObjectGuid>::iterator i = attackers.begin(); i != attackers.end(); i++)
    {
        Unit* unit = ai->GetUnit(*i);
        if (!unit || !sServerFacade.IsAlive(unit))
            continue;

        if (ai->HasMyAura("entangling roots", unit))
            return false;
    }

    return !HasMaxDebuffs();
}

Value<Unit*>* LifebloomTankTrigger::GetTargetValue()
{
    return context->GetValue<Unit*>("party tank without lifebloom", "lifebloom");
}

bool RebirthTrigger::IsTargetValid(Unit* target)
{
    if (!SpellTargetTrigger::IsTargetValid(target) || !target->IsDead())
        return false;

    uint32 const spellId = AI_VALUE2(uint32, "spell id", spell);
    SpellEntry const* spellInfo = spellId ? sServerFacade.LookupSpellInfo(spellId) : nullptr;
    if (!spellInfo)
        return false;

    // Do not drop Moonkin/Feral form via the "caster form" prerequisite if Rebirth
    // cannot actually be cast right now (moving, out of range, OOM, or encounter-gated).
    if (bot->IsMoving())
        return false;

    if (bot->GetPower(POWER_MANA) < Spell::CalculatePowerCost(spellInfo, bot))
        return false;

    float maxRange = 0.0f;
    float minRange = 0.0f;
    if (ai->GetSpellRange(spell, &maxRange, &minRange))
    {
        float const dist = bot->GetDistance(target, true, ai->IsRanged(bot) ? DIST_CALC_COMBAT_REACH : DIST_CALC_COMBAT_REACH_WITH_MELEE);
        if (dist >= maxRange || dist < minRange)
            return false;
    }

    if (!CastSpellAction::AllowsEncounterSpell(ai, spellInfo, target))
        return false;

    if (bot->GetShapeshiftForm() == FORM_NONE && !ai->CanCastSpell(spell, target, 0, nullptr, true))
        return false;

    return true;
}
