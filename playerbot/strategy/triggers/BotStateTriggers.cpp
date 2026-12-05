
#include "playerbot/playerbot.h"
#include "playerbot/ServerFacade.h"
#include "BotStateTriggers.h"
#include "playerbot/strategy/generic/ArenaBrain.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"

using namespace ai;

bool CombatStartTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) && !ai->IsStateActive(BotState::BOT_STATE_DEAD))
    {
        // 7 Nov 2026 (arena 17940495014351317/9, Arena/Lessons.md L7): an arena DPS with a visible enemy in
        // reach fights in its combat engine even before anyone has hit it.
        if (ArenaBrain::HoldCombatState(ai)) return true;
        // 2026-11-28 (Leotheras fourth pass): back into the combat engine at once after a threat wipe.
        if (Serpentshrine::LeotherasHoldCombatState(ai)) return true;
        // Check if any member of the group (near this bot) is getting attacked
        return AI_VALUE(bool, "has attackers");
    }

    return false;
}

bool CombatEndTrigger::IsActive()
{
    // Check if the bot is currently in combat
    if (ai->IsStateActive(BotState::BOT_STATE_COMBAT))
    {
        // Before: return !AI_VALUE(bool, "has attackers");
        // A flickering "has attackers" must not drop an arena DPS into follow/food/drink mid-fight.
        if (ArenaBrain::HoldCombatState(ai)) return false;
        // 2026-11-28 (Leotheras fourth pass, 22:57 pull): each Whirlwind end / Demon start wiped threat,
        // "has attackers" went empty for ~2 s and the non-combat engine (no Leotheras rules) ran
        // follow (42x), caster form + Thorns / Mark of the Wild on the bear tank, Totemic Call, drinks.
        if (Serpentshrine::LeotherasHoldCombatState(ai)) return false;
        // Check if any member of the group (near this bot) is getting attacked
        return !AI_VALUE(bool, "has attackers");
    }

    return false;
}

bool DeathTrigger::IsActive()
{
    return !ai->IsStateActive(BotState::BOT_STATE_DEAD) && !sServerFacade.IsAlive(bot);
}

bool ResurrectTrigger::IsActive()
{
    return ai->IsStateActive(BotState::BOT_STATE_DEAD) && sServerFacade.IsAlive(bot);
}