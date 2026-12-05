
#include "playerbot/playerbot.h"
#include "WarlockTriggers.h"
#include "WarlockActions.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/strategy/generic/ArenaPolicy.h"

using namespace ai;

bool DemonArmorTrigger::IsActive() 
{
	Unit* target = GetTarget();
	return !ai->HasAura("demon skin", target) &&
		   !ai->HasAura("demon armor", target) &&
		   !ai->HasAura("fel armor", target);
}

bool SpellstoneTrigger::IsActive() 
{
    return BuffTrigger::IsActive() && AI_VALUE2(uint32, "item count", getName()) > 0;
}

bool InfernoTrigger::IsActive()
{
	return AI_VALUE(uint8, "possible attack targets count") > 1 && bot->HasSpell(1122) && bot->HasItemCount(5565, 1) && !urand(0, 2);
}

bool CorruptionTrigger::IsActive()
{
	Unit* target = GetTarget();
	return target && !ai->HasAura("corruption", target) && !ai->HasAura("seed of corruption", target) && !HasMaxDebuffs();
}

bool LifeTapTrigger::IsActive()
{
	const uint32 mana = AI_VALUE2(uint8, "mana", "self target");
	if (mana <= sPlayerbotAIConfig.lowMana)
	{
		const uint32 health = AI_VALUE2(uint8, "health", "self target");
		if (health >= sPlayerbotAIConfig.lowHealth)
		{
			return true;
		}
	}

	return false;
}

bool DrainSoulTrigger::IsActive()
{
	// If no item cheats enabled
    if (!ai->HasCheat(BotCheatMask::item))
    {
		// Check if it has less than 5 soul shards
        if (!bot->HasItemCount(6265, 5))
        {
			// Check if it has enough bag space
			if (AI_VALUE(uint8, "bag space") > 0)
			{
                // Check if target health is less than 15%
                const uint32 targetHealth = AI_VALUE2(uint8, "health", "current target");
                if (targetHealth <= 15)
                {
                    return true;
                }
			}
        }
	}

	return false;
}

bool CorruptionOnAttackerTrigger::IsActive()
{
    if (DebuffOnAttackerTrigger::IsActive())
    {
        return !ai->HasAura("seed of corruption", GetTarget(), false, true);
	}

	return false;
}

bool SeedOfCorruptionOnAttackerTrigger::IsActive()
{
#ifdef MANGOSBOT_ONE
    return ai->HasStrategy("aoe", BotState::BOT_STATE_COMBAT) &&
        AoeCountValue::FindMaxDensity(bot, 40.0f).size() >= sPlayerbotAIConfig.aoeMinTargets &&
        DebuffOnAttackerTrigger::IsActive();
#else
    if (DebuffOnAttackerTrigger::IsActive())
    {
        return AI_VALUE(uint8, "possible attack targets count") >= 3;
    }

    return false;
#endif
}

bool NoCurseTrigger::IsActive()
{
	Unit* target = GetTarget();
	if (target)
	{
		return !ai->HasAura("curse of agony", target, false, true) &&
			   !ai->HasAura("curse of doom", target, false, true) &&
			   !ai->HasAura("curse of recklessness", target, false, true) &&
			   !ai->HasAura("curse of shadow", target, false, true) &&
			   !ai->HasAura("curse of the elements", target, false, true) &&
			   !ai->HasAura("curse of weakness", target, false, true) &&
			   !ai->HasAura("curse of tongues", target, false, true);
	}

	return false;
}

bool NoCurseOnAttackerTrigger::IsActive()
{
    std::list<ObjectGuid> attackers = AI_VALUE(std::list<ObjectGuid>, "possible attack targets");
    Unit* currentTarget = AI_VALUE(Unit*, "current target");
    for (std::list<ObjectGuid>::iterator i = attackers.begin(); i != attackers.end(); ++i)
    {
        Unit* attacker = ai->GetUnit(*i);
        if (attacker && attacker != currentTarget)
        {
			if (!ai->HasAura("curse of agony", attacker, false, true) &&
				!ai->HasAura("curse of doom", attacker, false, true) &&
				!ai->HasAura("curse of recklessness", attacker, false, true) &&
				!ai->HasAura("curse of shadow", attacker, false, true) &&
				!ai->HasAura("curse of the elements", attacker, false, true) &&
				!ai->HasAura("curse of weakness", attacker, false, true) &&
				!ai->HasAura("curse of tongues", attacker, false, true))
			{
				return true;
			}
        }
    }

	return false;
}

bool FearPvpTrigger::IsActive()
{
    Unit* target = AI_VALUE(Unit*, "current target");
	if (target && target->IsPlayer())
	{
		// Check if low health
        const uint8 health = AI_VALUE2(uint8, "health", "self target");
        if (health <= sPlayerbotAIConfig.lowHealth)
        {
			// Check if targeting bot
			if (target->GetSelectionGuid() == bot->GetObjectGuid())
			{
                // Check if the bot has feared anyone
                bool alreadyFeared = false;
                std::list<ObjectGuid> attackers = AI_VALUE(std::list<ObjectGuid>, "attackers");
                for (std::list<ObjectGuid>::iterator i = attackers.begin(); i != attackers.end(); ++i)
                {
                    Unit* attacker = ai->GetUnit(*i);
                    if (ai->HasAura("fear", attacker, false, true))
                    {
                        alreadyFeared = true;
                        break;
                    }
                }

                if (!alreadyFeared)
                {
                    const float distance = target->GetDistance(bot);
                    return distance <= 10.0f;
                }
			}
		}
	}

	return false;
}

bool ConflagrateTrigger::IsActive()
{
	Unit* target = AI_VALUE(Unit*, "current target");
	if (target)
	{
		// Check if immolate in target
		Aura* aura = ai->GetAura("immolate", target, true);
		if (aura)
		{
			// Check if immolate is about to expire
			if (aura->GetAuraDuration() <= 7000)
			{
				return true;
			}
		}
	}

	return false;
}

bool ai::HasDemonicSacrificeAura(PlayerbotAI* ai, Player* bot)
{
    return ai->HasAura(18789, bot) || // Burning Wish (Imp)
           ai->HasAura(18790, bot) || // Fel Stamina (Voidwalker)
           ai->HasAura(18791, bot) || // Touch of Shadow (Succubus)
           ai->HasAura(18792, bot) || // Fel Energy (Felhunter)
           ai->HasAura(35701, bot);   // Touch of Shadow (Felguard)
}

bool DemonicSacrificeTrigger::IsActive()
{
    bool hasSacrificeStrategy = ai->HasStrategy("demonic sacrifice", BotState::BOT_STATE_NON_COMBAT) ||
                                ai->HasStrategy("demonic sacrifice", BotState::BOT_STATE_COMBAT);
    bool hasAutoPet = ai->HasStrategy("pet", BotState::BOT_STATE_COMBAT);

    if (!hasSacrificeStrategy && !hasAutoPet)
        return false;

    if (!ai->HasSpell(18788) || HasDemonicSacrificeAura(ai, bot))
        return false;

    if (hasSacrificeStrategy && !hasAutoPet)
        return AI_VALUE(Unit*, "pet target") != nullptr;

    return true;
}

bool SoulLinkTrigger::IsActive()
{
	return ai->HasSpell(19028) && !ai->HasAura(19028, bot) && AI_VALUE(Unit*, "pet target");
}

bool NoSpecificPetTrigger::IsActive()
{
    if ((ai->HasStrategy("demonic sacrifice", BotState::BOT_STATE_NON_COMBAT) ||
         ai->HasStrategy("demonic sacrifice", BotState::BOT_STATE_COMBAT)) &&
        HasDemonicSacrificeAura(ai, bot))
    {
        return false;
    }

    Unit* pet = AI_VALUE(Unit*, "pet target");
    if (pet)
    {
        return pet->GetEntry() != entry;
    }

    return true;
}

bool WarlockPetHealthFunnelTrigger::IsActive()
{
    Unit* pet = AI_VALUE(Unit*, "pet target");
    if (!pet || AI_VALUE2(bool, "dead", "pet target"))
        return false;

    if (AI_VALUE2(bool, "mounted", "self target"))
        return false;

    // Out of combat: keep the pet topped up to full. In combat: only funnel
    // when the pet drops below 20%, since it drains the warlock's health.
    const uint8 healthPct = AI_VALUE2(uint8, "health", "pet target");
    // 23 Oct 2026 (Blade's Edge /7 + /8): the arena warlock channelled at a 95% pet through the whole
    // preparation. In PvP: out of combat below 60% only, in combat only if the warlock can afford it.
    if (bot->InBattleGround() || bot->InArena())
        return ArenaPolicy::HealthFunnelWanted(bot->IsInCombat(), float(healthPct), bot->GetHealthPercent());
    return healthPct < (bot->IsInCombat() ? 20 : 100);
}

uint32 SoulstoneTrigger::GetItemId()
{
    uint32 itemId = 0;
    const uint32 level = bot->GetLevel();
    if (level >= 18 && level < 30)
    {
        itemId = 5232;
    }
    else if (level >= 30 && level < 40)
    {
        itemId = 16892;
    }
    else if (level >= 40 && level < 50)
    {
        itemId = 16893;
    }
    else if (level >= 50 && level < 60)
    {
        itemId = 16895;
    }
    else if (level >= 60 && level < 70)
    {
        itemId = 16896;
    }
    else if (level >= 70 && level < 76)
    {
        itemId = 22116;
    }
    else if (level >= 76)
    {
        itemId = 36895;
    }

    return itemId;
}
