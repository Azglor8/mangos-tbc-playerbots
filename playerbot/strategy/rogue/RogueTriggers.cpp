
#include "playerbot/playerbot.h"
#include "RogueTriggers.h"
#include "RogueActions.h"

using namespace ai;

bool RiposteCastTrigger::IsActive()
{
	Unit* target = GetTarget();
	if (!target)
		return false;

	bool isMelee = true;
	if (target->IsPlayer())
	{
		isMelee = !ai->IsRanged((Player*)target);
	}

	return SpellCanBeCastedTrigger::IsActive() && isMelee;
}
// Own Deadly Poison doses on the target (same lookup as the core Envenom handler)
static uint32 GetOwnDeadlyPoisonDoses(Player* bot, Unit* target)
{
    Unit::AuraList const& auras = target->GetAurasByType(SPELL_AURA_PERIODIC_DAMAGE);
    for (auto aura : auras)
    {
        SpellEntry const* proto = aura->GetSpellProto();
        if (proto->SpellFamilyName == SPELLFAMILY_ROGUE && (proto->SpellFamilyFlags & uint64(0x10000)) &&
                proto->SpellVisual == 5100 && aura->GetCasterGuid() == bot->GetObjectGuid())
            return aura->GetStackAmount();
    }

    return 0;
}

// Remaining Slice and Dice time in ms (-1 when the bot's own Slice and Dice is not up)
static int32 GetSliceAndDiceRemaining(Player* bot)
{
    Unit::SpellAuraHolderMap const& holders = bot->GetSpellAuraHolderMap();
    for (auto& holderItr : holders)
    {
        SpellAuraHolder* holder = holderItr.second;
        if (!holder->IsDeleted() && holder->GetSpellProto()->IsFitToFamily(SPELLFAMILY_ROGUE, uint64(0x40000)) &&
                holder->GetCasterGuid() == bot->GetObjectGuid())
            return holder->GetAuraDuration();
    }

    return -1;
}

static bool KnowsEnvenom(Player* bot)
{
    return bot->HasSpell(32645) || bot->HasSpell(32684);
}

bool EnvenomTrigger::IsActive()
{
    if (!ComboPointsAvailableTrigger::IsActive())
        return false;

    Unit* target = AI_VALUE(Unit*, "current target");
    if (!target)
        return false;

    // Slice and Dice must already be running so Envenom can refresh it
    if ((bot->HasSpell(5171) || bot->HasSpell(6774)) && !ai->HasAura("slice and dice", bot))
        return false;

    return GetOwnDeadlyPoisonDoses(bot, target) >= minDoses;
}

bool EnvenomRefreshTrigger::IsActive()
{
    if (!ComboPointsAvailableTrigger::IsActive())
        return false;

    // Cut to the Chase is a dagger baseline: only a main-hand dagger lets Envenom refresh Slice and Dice
    if (!bot->IsWieldingDaggerFor(BASE_ATTACK))
        return false;

    Unit* target = AI_VALUE(Unit*, "current target");
    if (!target)
        return false;

    const int32 remaining = GetSliceAndDiceRemaining(bot);
    if (remaining < 0 || remaining > int32(refreshWindowMs))
        return false;

    return GetOwnDeadlyPoisonDoses(bot, target) >= 1;
}

bool AssassinationEviscerateTrigger::IsActive()
{
    if (!EviscerateTrigger::IsActive())
        return false;

    if (!KnowsEnvenom(bot))
        return true;

    Unit* target = AI_VALUE(Unit*, "current target");
    return target && AI_VALUE2(uint8, "combo", "current target") >= 5 && !GetOwnDeadlyPoisonDoses(bot, target);
}

bool AssassinationRuptureTrigger::IsActive()
{
    return !KnowsEnvenom(bot) && ComboPointsAvailableTrigger::IsActive();
}

bool AssassinationExposeArmorTrigger::IsActive()
{
    // A living warrior in any party or raid subgroup owns the armor-reduction role.
    // Do not spend combo points on Expose Armor even before Sunder Armor lands.
    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member && member->IsAlive() && member->getClass() == CLASS_WARRIOR)
                return false;
        }
    }

    if (!NoDebuffAndComboPointsAvailableTrigger::IsActive())
        return false;

    Unit* target = GetTarget();
    return target && !ai->HasAura("sunder armor", target);
}
