#pragma once

#include "playerbot/strategy/Action.h"
#include "ChangeStrategyAction.h"

namespace ai
{
    class BlackheartEnableFightStrategyAction : public ChangeAllStrategyAction
    {
        public: BlackheartEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable blackheart fight strategy", "+blackheart") {}
    };
    class BlackheartDisableFightStrategyAction : public ChangeAllStrategyAction
    {
        public: BlackheartDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable blackheart fight strategy", "-blackheart") {}
    };

    // Removes main hand and off hand weapons before the Incite Chaos charm
    // lands, so a charmed bot cannot hit the group with real weapons.
    class BlackheartUnequipWeaponsAction : public Action
    {
        public: BlackheartUnequipWeaponsAction(PlayerbotAI* ai) : Action(ai, "blackheart unequip weapons") {}
        bool Execute(Event& event) override;
    };

    // Puts the previously removed weapons back on once the incite window ends.
    class BlackheartReequipWeaponsAction : public Action
    {
        public: BlackheartReequipWeaponsAction(PlayerbotAI* ai) : Action(ai, "blackheart reequip weapons") {}
        bool Execute(Event& event) override;
    };
}
