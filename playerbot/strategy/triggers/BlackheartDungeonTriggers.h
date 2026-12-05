#pragma once

#include "DungeonTriggers.h"

namespace ai
{
    class BlackheartStartFightTrigger : public Trigger
    {
        public: BlackheartStartFightTrigger(PlayerbotAI* ai); bool IsActive() override;
    };
    class BlackheartEndFightTrigger : public Trigger
    {
        public: BlackheartEndFightTrigger(PlayerbotAI* ai); bool IsActive() override;
    };
    // Fires during the Incite Chaos cast/window while the bot still has a
    // weapon equipped, so the unequip happens BEFORE the charm lands.
    class BlackheartInciteChaosIncomingTrigger : public Trigger
    {
        public: BlackheartInciteChaosIncomingTrigger(PlayerbotAI* ai); bool IsActive() override;
    };
    // Fires once the incite window is over (or the boss is gone/dead) and the
    // bot has recorded removed weapons to put back on.
    class BlackheartInciteChaosOverTrigger : public Trigger
    {
        public: BlackheartInciteChaosOverTrigger(PlayerbotAI* ai); bool IsActive() override;
    };
}
