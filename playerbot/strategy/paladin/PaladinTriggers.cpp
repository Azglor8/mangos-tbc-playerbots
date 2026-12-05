
#include "playerbot/playerbot.h"
#include "PaladinTriggers.h"
#include "playerbot/strategy/actions/PullCcActions.h"
#include "PaladinActions.h"

using namespace ai;

bool RepentanceCcTrigger::IsActive()
{
    Unit* target = AI_VALUE2(Unit*, "cc target", "repentance");
    if (!target || !HasCcTargetTrigger::IsActive())
        return false;

    // Re-run the same compatibility and deterministic health/GUID election
    // used by the pullcc command. This makes the assignment persistent without
    // allowing every bot assigned to the same marker to retry simultaneously.
    return IsSelectedPullCcBot(ai, target, AI_VALUE(std::string, "rti cc"));
}

bool SealTrigger::IsActive()
{
	Unit* target = GetTarget();
    Unit* currentTarget = AI_VALUE(Unit*, "current target");
    bool keepCrusaderSeal = ai->HasAura("seal of the crusader", target) &&
        currentTarget && currentTarget->IsAlive() && !HasJudgementOfTheCrusader(currentTarget);
    bool keepWisdomSeal = ai->HasAura("seal of wisdom", target) &&
        AI_VALUE2(uint8, "mana", "self target") < sPlayerbotAIConfig.lowMana + 15;

	return !ai->HasAura("seal of justice", target) &&
        !ai->HasAura("seal of command", target) &&
        !ai->HasAura("seal of vengeance", target) &&
		!ai->HasAura("seal of righteousness", target) &&
        !keepCrusaderSeal &&
		!ai->HasAura("seal of light", target) &&
        !ai->HasAura("seal of blood", target) &&
        !keepWisdomSeal &&
        AI_VALUE2(bool, "combat", "self target");
}

bool NeedJudgementOfTheCrusaderTrigger::IsActive()
{
    Unit* target = AI_VALUE(Unit*, "current target");
    if (!target || !target->IsAlive() || !AI_VALUE2(bool, "combat", "self target"))
        return false;

    if (!bot->IsWithinDistInMap(target, 15.0f))
        return false;

    if (ai->HasAura("seal of wisdom", bot))
        return false;

    if (AI_VALUE2(uint8, "mana", "self target") < sPlayerbotAIConfig.lowMana + 5)
        return false;

    if (HasJudgementOfTheCrusader(target))
        return false;

    if (ai->HasAnyAuraOf(bot, "seal of the crusader", NULL))
        return false;

    uint32 sealId = AI_VALUE2(uint32, "spell id", "seal of the crusader");
    uint32 judgeId = AI_VALUE2(uint32, "spell id", "judgement");
    if (!sealId || !judgeId || !bot->IsSpellReady(judgeId))
        return false;

    return true;
}

bool BlessingTrigger::IsActive()
{
    Unit* target = GetTarget();
    if (target)
    {
        std::vector<std::string> altBlessings;
        std::vector<std::string> haveBlessings;
        altBlessings.push_back("blessing of might");
        altBlessings.push_back("blessing of wisdom");
        altBlessings.push_back("blessing of kings");
        altBlessings.push_back("blessing of sanctuary");
        altBlessings.push_back("blessing of salvation");
        altBlessings.push_back("blessing of light");

        for (auto blessing : altBlessings)
        {
            if (AI_VALUE2(uint32, "spell id", blessing))
            {
                haveBlessings.push_back(blessing);

                const std::string greaterBlessing = "greater " + blessing;
                if (AI_VALUE2(uint32, "spell id", greaterBlessing))
                {
                    haveBlessings.push_back(greaterBlessing);
                }
            }
        }

        if (haveBlessings.empty())
        {
            return false;
        }

        bool noBlessings = true;
        for (auto blessing : haveBlessings)
        {
            if (ai->HasFreshBuff(blessing, bot, true))
            {
                noBlessings = false;
            }
        }

        return noBlessings;
    }

    return false;
}

bool GreaterBlessingTrigger::IsActive()
{
    Unit* target = GetTarget();
    if (target)
    {
        if (!bot->GetMap()->IsDungeon() && !bot->GetMap()->IsBattleGround())
            return false;

        std::vector<std::string> altBlessings;
        std::vector<std::string> haveBlessings;
        altBlessings.push_back("blessing of might");
        altBlessings.push_back("blessing of wisdom");
        altBlessings.push_back("blessing of kings");
        altBlessings.push_back("blessing of sanctuary");
        altBlessings.push_back("blessing of salvation");
        altBlessings.push_back("blessing of light");

        for (auto blessing : altBlessings)
        {
            const std::string greaterBlessing = "greater " + blessing;
            if (AI_VALUE2(uint32, "spell id", greaterBlessing))
            {
                haveBlessings.push_back(greaterBlessing);
            }
        }

        if (haveBlessings.empty())
        {
            return false;
        }

        bool noBlessings = true;
        for (auto blessing : haveBlessings)
        {
            if (ai->HasFreshBuff(blessing, bot, true))
            {
                noBlessings = false;
            }
        }

        return noBlessings;
    }

    return false;
}

bool BlessingOnPartyTrigger::IsActive()
{
    std::vector<std::string> altBlessings;
    std::vector<std::string> haveBlessings;
    altBlessings.push_back("blessing of might");
    altBlessings.push_back("blessing of wisdom");
    altBlessings.push_back("blessing of kings");
    altBlessings.push_back("blessing of sanctuary");
    altBlessings.push_back("blessing of salvation");
    altBlessings.push_back("blessing of light");

    for (auto blessing : altBlessings)
    {
        if (AI_VALUE2(uint32, "spell id", blessing))
        {
            haveBlessings.push_back(blessing);

            const std::string greaterBlessing = "greater " + blessing;
            if (AI_VALUE2(uint32, "spell id", greaterBlessing))
            {
                haveBlessings.push_back(greaterBlessing);
            }
        }
    }

    if (haveBlessings.empty())
    {
        return false;
    }

    std::string blessings = "";
    for (auto blessing : haveBlessings)
    {
        blessings += blessing;
        if (blessing != haveBlessings[haveBlessings.size() - 1])
        {
            blessings += ",";
        }
    }

    // Doesn't have any of my blessings
    return AI_VALUE2(Unit*, "party member without my aura", blessings);
}

bool GreaterBlessingOnPartyTrigger::IsActive()
{
    if (!bot->GetMap()->IsDungeon() && !bot->GetMap()->IsBattleGround())
        return false;

    std::vector<std::string> altBlessings;
    std::vector<std::string> haveBlessings;
    altBlessings.push_back("blessing of might");
    altBlessings.push_back("blessing of wisdom");
    altBlessings.push_back("blessing of kings");
    altBlessings.push_back("blessing of sanctuary");
    altBlessings.push_back("blessing of salvation");
    altBlessings.push_back("blessing of light");

    for (auto blessing : altBlessings)
    {
        const std::string greaterBlessing = "greater " + blessing;
        if (AI_VALUE2(uint32, "spell id", greaterBlessing))
        {
            haveBlessings.push_back(greaterBlessing);
        }
    }

    if (haveBlessings.empty())
    {
        return false;
    }

    std::string blessings = "";
    for (auto blessing : haveBlessings)
    {
        blessings += blessing;
        if (blessing != haveBlessings[haveBlessings.size() - 1])
        {
            blessings += ",";
        }
    }

    // Doesn't have any of my blessings
    Unit* target = AI_VALUE2(Unit*, "party member without my aura", blessings);
    return target && bot->IsInGroup(target);
}

bool NoPaladinAuraTrigger::IsActive()
{
    std::vector<std::string> altAuras;
    std::vector<std::string> haveAuras;
    altAuras.push_back("devotion aura");
    altAuras.push_back("retribution aura");
    altAuras.push_back("concentration aura");
    altAuras.push_back("sanctity aura");
    altAuras.push_back("shadow resistance aura");
    altAuras.push_back("fire resistance aura");
    altAuras.push_back("frost resistance aura");
    altAuras.push_back("crusader aura");

    for (auto aura : altAuras)
    {
        if (AI_VALUE2(uint32, "spell id", aura))
        {
            haveAuras.push_back(aura);
        }
    }

    if (haveAuras.empty())
    {
        return false;
    }

    bool hasAura = false;
    for (auto aura : haveAuras)
    {
        if (ai->HasMyAura(aura, bot))
        {
            hasAura = true;
            break;
        }
    }

    if (hasAura)
    {
        return false;
    }

    bool needAura = false;
    for (auto aura : haveAuras)
    {
        if (!ai->HasAura(aura, bot))
        {
            needAura = true;
            break;
        }
    }

    return needAura;
}

bool HammerOfJusticeOnEnemyTrigger::IsActive()
{
    Unit* target = GetTarget();
    if (!target)
        return false;

    uint8 targetHP = AI_VALUE2(uint8, "health", GetTargetName());
    uint8 selfHP = AI_VALUE2(uint8, "health", "self target");
    uint8 selfMP = AI_VALUE2(uint8, "mana", "self target");
    bool isMoving = AI_VALUE2(bool, "moving", GetTargetName());

    if (isMoving && target->IsPlayer())
        return true;

    if (targetHP < 10)
        return true;

    if (selfHP < sPlayerbotAIConfig.lowHealth && selfMP > 10)
        return true;

    return false;
}

bool ConsecrationPackTrigger::IsActive()
{
    // Pack threat takes precedence over the ordinary >40% mana rotation gate.
    // The spell action still checks actual mana cost, GCD and cast legality.
    if (!SpellNoCooldownTrigger::IsActive())
        return false;
    CastConsecrationAction action(ai);
    return action.HasSafeTargets(3) && action.isPossible();
}

bool ConsecrationTrigger::IsActive()
{
    if (SpellNoCooldownTrigger::IsActive())
    {
#ifdef MANGOSBOT_TWO
        return true;
#else
        return AI_VALUE2(uint8, "mana", "self target") > sPlayerbotAIConfig.mediumMana;
#endif
    }

    return false;
}

bool ExorcismTrigger::IsActive()
{
    if (SpellNoCooldownTrigger::IsActive())
    {
#ifdef MANGOSBOT_TWO
        return ai->HasAura("the art of war", bot);
#else
        return AI_VALUE2(uint8, "mana", "self target") > sPlayerbotAIConfig.mediumMana;
#endif
    }

    return false;
}
