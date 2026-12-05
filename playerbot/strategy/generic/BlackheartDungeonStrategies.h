#pragma once

#include "playerbot/strategy/Strategy.h"

namespace ai
{
    // Shadow Labyrinth - Blackheart the Inciter (NPC 18667).
    // Handles the Incite Chaos mind-control: melee bots unequip their weapons
    // during the cast so the charmed bot cannot damage the group, and put them
    // back on once the incite window ends.
    class BlackheartFightStrategy : public Strategy
    {
        public:
            BlackheartFightStrategy(PlayerbotAI* ai) : Strategy(ai) {}
            std::string getName() override { return "blackheart"; }

        private:
            void InitCombatTriggers(std::list<TriggerNode*>& triggers) override;
            void InitReactionTriggers(std::list<TriggerNode*>& triggers) override;
            void InitNonCombatTriggers(std::list<TriggerNode*>& triggers) override;
            void InitDeadTriggers(std::list<TriggerNode*>& triggers) override;
    };
}
