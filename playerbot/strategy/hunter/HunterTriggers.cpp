
#include "playerbot/playerbot.h"
#include "HunterTriggers.h"
#include "HunterActions.h"

using namespace ai;

bool HunterNoStingsActiveTrigger::IsActive()
{
	Unit* target = AI_VALUE(Unit*, "current target");
    return target && AI_VALUE2(uint8, "health", "current target") > 40 &&
        !ai->HasAura("serpent sting", target) &&
        !ai->HasAura("scorpid sting", target) &&
        !ai->HasAura("viper sting", target);
}

bool HuntersPetDeadTrigger::IsActive()
{
    return AI_VALUE(bool, "pet dead") && !AI_VALUE2(bool, "mounted", "self target");
}

bool HuntersPetLowHealthTrigger::IsActive()
{
    Unit* pet = AI_VALUE(Unit*, "pet target");
    // Before 2026-12-04: < 40. Mend Pet (27046) is a 15 s heal-over-time here, not a channel
    // (AttributesEx 0, aura 8), so the hunter keeps shooting; raid healers leave pets at 35%+
    // to their owner (HealCoordinationPolicy::PetHealAllowed), so the owner now starts below 75%.
    // return pet && AI_VALUE2(uint8, "health", "pet target") < 40 &&
    // Earlier 2026-12-04 threshold: below 90%.
    // return pet && AI_VALUE2(uint8, "health", "pet target") < 90 &&
    return pet && AI_VALUE2(uint8, "health", "pet target") < 75 &&
        !AI_VALUE2(bool, "dead", "pet target") && !AI_VALUE2(bool, "mounted", "self target");
}

bool HunterPetNotHappy::IsActive()
{
    return !AI_VALUE(bool, "pet happy") && !AI_VALUE2(bool, "mounted", "self target");
}

bool ViperStingOnAttackerTrigger::IsActive()
{
    Unit* target = GetTarget();
    if (target)
    {
        if (!AllowViperStingOnTarget(ai, target))
            return false;

        const bool noStings = !ai->HasAura("serpent sting", target) &&
                              !ai->HasAura("scorpid sting", target) &&
                              !ai->HasAura("viper sting", target);
        if (noStings)
        {
            if (target->GetPower(POWER_MANA) >= 10)
            {
                return DebuffOnAttackerTrigger::IsActive();
            }
        }
    }

    return false;
}

bool SerpentStingOnAttackerTrigger::IsActive()
{
    Unit* target = GetTarget();
    if (target)
    {
        const bool noStings = !ai->HasAura("serpent sting", target) &&
                              !ai->HasAura("scorpid sting", target) &&
                              !ai->HasAura("viper sting", target);
        if (noStings)
        {
            if (target->GetPower(POWER_MANA) < 10 || ai->HasStrategy("sting serpent", BotState::BOT_STATE_COMBAT))
            {
                return DebuffOnAttackerTrigger::IsActive();
            }
        }
    }

    return false;
}

#ifdef MANGOSBOT_ONE
bool KillCommandTrigger::IsActive()
{
    if (!bot->HasAuraState(AURA_STATE_HUNTER_CRIT_STRIKE))
        return false;

    Pet* pet = bot->GetPet();
    return pet && pet->IsAlive() && pet->GetVictim() && AI_VALUE(Unit*, "current target");
}

bool HunterShotWeaveTrigger::IsActive()
{
    if (!ai->HasStrategy("ranged", BotState::BOT_STATE_COMBAT))
        return false;

    Unit* target = AI_VALUE(Unit*, "current target");
    return target && target->IsAlive();
}
#endif
