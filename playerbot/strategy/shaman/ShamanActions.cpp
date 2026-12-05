
#include "playerbot/playerbot.h"
#include "ShamanActions.h"
#include "playerbot/strategy/generic/ArenaBrain.h"

using namespace ai;

namespace
{
    bool HasManualCombatAirTotemOverride(PlayerbotAI* ai)
    {
        static char const* const overrides[] = {
            "totem air grace",
            "totem air grounding",
            "totem air resistance",
            "totem air tranquil",
            "totem air windwall",
            "totem air wrath",
        };
        for (char const* strategy : overrides)
        {
            if (ai->HasStrategy(strategy, BotState::BOT_STATE_COMBAT))
                return true;
        }
        return false;
    }
}

bool CastFlametongueTotemAction::isUseful()
{
    // Respect the Windfury selection even before the air totem is placed, out of range, or during Grounding.
    if (ai->HasStrategy("totem air windfury", BotState::BOT_STATE_COMBAT) ||
        (ai->IsStateActive(BotState::BOT_STATE_NON_COMBAT) &&
            ai->HasStrategy("totem air windfury", BotState::BOT_STATE_NON_COMBAT)) ||
        AI_VALUE2(bool, "has totem", "windfury totem"))
        return false;

    if (ai->HasStrategy("totems", BotState::BOT_STATE_COMBAT) &&
        !HasManualCombatAirTotemOverride(ai))
    {
        uint32 const windfury = AI_VALUE2(uint32, "spell id", "windfury totem");
        if (windfury && bot->HasSpell(windfury) &&
            !ArenaBrain::MutesGenericAction(ai, "windfury totem"))
            return false;
    }

    return CastTotemAction::isUseful() && !AI_VALUE2(bool, "has totem", "magma totem");
}
