#pragma once

// Boss fights and a player `stay` that is still on in combat (2026-11-28).
//
// The `stay` chat command (StayChatShortcutAction) adds `+stay` to the non-combat AND the
// combat engine. In combat it makes MovementAction::isUseful and ReachTargetAction::isUseful
// return false (trace `movement_useful|reach melee|reach spell reason=stay`), so every boss
// strategy that relies on generic reach melee / reach spell silently does nothing: at the
// Lurker 16:22 pull the main tank stood 42-57 s per submerge and ranged never walked into
// range (2331 `reach spell reason=stay` gates). Players type `stay` before nearly every pull.
//
// Pattern (first used by the Lurker): when a boss fight strategy is enabled for a bot, drop
// its combat `stay` (trace reason `stay_suspended`); when the strategy is disabled, give the
// combat `stay` back while the non-combat `stay` is still set (trace `stay_restored`), so the
// bot keeps holding its spot out of combat exactly as the player ordered.
// Call these only from action execution (never from a trigger or multiplier).

#include "playerbot/PlayerbotAI.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/actions/ChangeStrategyAction.h"

namespace ai
{
    namespace BossCombatStay
    {
        // Drops the combat `stay` of `ai` for a boss fight. Returns true when it was on.
        inline bool Suspend(PlayerbotAI* ai, std::string const& scope, Unit const* boss = nullptr)
        {
            if (!ai || !ai->HasStrategy("stay", BotState::BOT_STATE_COMBAT))
                return false;
            ai->ChangeStrategy("-stay", BotState::BOT_STATE_COMBAT);
            GroupBotTrace::LogReason(ai, scope, "stay_suspended", boss);
            return true;
        }

        // Gives the combat `stay` back after a boss fight while the player's non-combat
        // `stay` is still set (a later `follow` clears that one, so nothing is restored).
        inline bool Restore(PlayerbotAI* ai, std::string const& scope)
        {
            if (!ai || !ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT) ||
                ai->HasStrategy("stay", BotState::BOT_STATE_COMBAT))
                return false;
            ai->ChangeStrategy("+stay", BotState::BOT_STATE_COMBAT);
            GroupBotTrace::LogReason(ai, scope, "stay_restored");
            return true;
        }
    }

    // A plain "+<boss>" enable action that also suspends the combat `stay`.
    class BossFightEnableStrategyAction : public ChangeAllStrategyAction
    {
    public:
        BossFightEnableStrategyAction(PlayerbotAI* ai, std::string const& name, std::string const& strategy, std::string const& scope)
            : ChangeAllStrategyAction(ai, name, strategy), scope(scope) {}
        bool Execute(Event& event) override
        {
            bool const result = ChangeAllStrategyAction::Execute(event);
            BossCombatStay::Suspend(ai, scope);
            return result;
        }

    private:
        std::string scope;
    };
}
