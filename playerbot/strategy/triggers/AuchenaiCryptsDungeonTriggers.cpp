#include "playerbot/playerbot.h"
#include "AuchenaiCryptsDungeonTriggers.h"
#include "playerbot/strategy/generic/AuchenaiCryptsDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::AuchenaiCrypts;

AuchenaiCryptsStartFightTrigger::AuchenaiCryptsStartFightTrigger(PlayerbotAI* ai)
    : Trigger(ai, "start auchenai crypts fight", 1) {}

bool AuchenaiCryptsStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("auchenai crypts", BotState::BOT_STATE_COMBAT) &&
        FindShirrak(ai) != nullptr;
}

AuchenaiCryptsEndFightTrigger::AuchenaiCryptsEndFightTrigger(PlayerbotAI* ai)
    : Trigger(ai, "end auchenai crypts fight", 3) {}

bool AuchenaiCryptsEndFightTrigger::IsActive()
{
    return ai->HasStrategy("auchenai crypts", BotState::BOT_STATE_COMBAT) &&
        !FindShirrak(ai);
}

ShirrakRangedSpacingTrigger::ShirrakRangedSpacingTrigger(PlayerbotAI* ai)
    : Trigger(ai, "shirrak ranged spacing", 1) {}

bool ShirrakRangedSpacingTrigger::IsActive()
{
    if (!bot->IsAlive())
        return false;

    if (!PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot))
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak || !shirrak->IsInCombat())
        return false;

    return sServerFacade.GetDistance2d(bot, shirrak) <
        GetPreferredStandOffDistance(ai) - SHIRRAK_RANGED_SPACING_TOLERANCE;
}

ShirrakTankSpacingTrigger::ShirrakTankSpacingTrigger(PlayerbotAI* ai)
    : Trigger(ai, "shirrak tank spacing", 1) {}

bool ShirrakTankSpacingTrigger::IsActive()
{
    if (!bot->IsAlive() || !PlayerbotAI::IsTank(bot))
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak || !shirrak->IsAlive() || !shirrak->IsInCombat())
        return false;

    // Dragging only works while the boss is following this bot.
    if (shirrak->GetVictim() != bot)
        return false;

    Unit* healer = FindGroupHealer(ai, shirrak);
    if (!healer)
        return false;

    bool const armed = sServerFacade.GetDistance2d(healer, shirrak) < SHIRRAK_TANK_SPACING_TRIGGER;

    // Edge-triggered diagnostic. The 11:58 fight produced exactly one tank
    // spacing line and there was no way to tell whether the trigger never armed
    // again or the action refused to move - so record each entry into the band.
    if (armed != m_wasArmed)
    {
        m_wasArmed = armed;
        sLog.outString("[AuchenaiCryptsAI] bot=%s mechanic=shirrak_tank_spacing healer=%s healer_distance=%.2f band=%s",
            bot->GetName(), healer->GetName(), sServerFacade.GetDistance2d(healer, shirrak),
            armed ? "entered" : "left");
    }

    return armed;
}

ShirrakFieryBlastTrigger::ShirrakFieryBlastTrigger(PlayerbotAI* ai)
    : Trigger(ai, "shirrak fiery blast", 1) {}

bool ShirrakFieryBlastTrigger::IsActive()
{
    if (!bot->IsAlive())
        return false;

    Unit* focusFire = FindFocusFire(ai);
    if (focusFire)
    {
        return sServerFacade.GetDistance2d(bot, focusFire) <
            GetFieryBlastRadius() + SHIRRAK_FIERY_BLAST_MARGIN;
    }

    // 2026-09-15: also arm on the mark itself. 32291 lands on the marked player
    // about 1-2 s before the Focus Fire NPC exists, and the NPC is summoned at
    // the marked player's feet, so a bot that starts moving on the mark has
    // already cleared most of the 12 yd radius by the time it appears. Waiting
    // for the NPC spent the whole warning window standing still.
    return IsFocusFireMarked(ai);
}

ShirrakRenewPartyTrigger::ShirrakRenewPartyTrigger(PlayerbotAI* ai)
    : Trigger(ai, "shirrak renew party", 1) {}

bool ShirrakRenewPartyTrigger::IsActive()
{
    // Only the priest has a HoT in this implementation, and a shadowform priest
    // cannot cast renew at all.
    if (!PlayerbotAI::IsHeal(bot) || bot->getClass() != CLASS_PRIEST || !bot->IsAlive())
        return false;

    if (ai->HasAura("shadowform", bot))
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak || !shirrak->IsAlive() || !shirrak->IsInCombat())
        return false;

    return FindPartyMemberToRenew(ai) != nullptr;
}

ShirrakBiteRetreatTrigger::ShirrakBiteRetreatTrigger(PlayerbotAI* ai)
    : Trigger(ai, "shirrak bite retreat", 1) {}

bool ShirrakBiteRetreatTrigger::IsActive()
{
    if (!bot->IsAlive() || !IsMeleeSelfHealer(ai))
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak || !shirrak->IsInCombat())
        return false;

    if (GetCarnivorousBiteStacks(ai) < SHIRRAK_BITE_HEAL_STACKS)
        return false;

    // Never trade the bleed for the fire: while a Focus Fire is inside its ring
    // the blast escape owns the bot's movement.
    if (!IsClearOfFieryBlast(ai))
        return false;

    float const biteRadius = GetAuraRadius(SPELL_CARNIVOROUS_BITE, SHIRRAK_BITE_RADIUS_FALLBACK);
    return sServerFacade.GetDistance2d(bot, shirrak) < biteRadius + SHIRRAK_BITE_SAFE_MARGIN;
}

ShirrakSelfHealTrigger::ShirrakSelfHealTrigger(PlayerbotAI* ai)
    : Trigger(ai, "shirrak self heal", 1) {}

bool ShirrakSelfHealTrigger::IsActive()
{
    if (!bot->IsAlive() || !IsMeleeSelfHealer(ai))
        return false;

    if (bot->GetHealthPercent() >= SHIRRAK_SELF_HEAL_HEALTH_PCT)
        return false;

    Unit* shirrak = FindShirrak(ai);
    if (!shirrak || !shirrak->IsInCombat())
        return false;

    // Only while the bot is actually carrying the bleed it just retreated from,
    // and only once it is outside the aura - the point is to heal from safety,
    // not to stand in the DoT and cast.
    if (GetCarnivorousBiteStacks(ai) <= 0)
        return false;

    float const biteRadius = GetAuraRadius(SPELL_CARNIVOROUS_BITE, SHIRRAK_BITE_RADIUS_FALLBACK);
    return sServerFacade.GetDistance2d(bot, shirrak) >= biteRadius + SHIRRAK_BITE_SAFE_MARGIN;
}
