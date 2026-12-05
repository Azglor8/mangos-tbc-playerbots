#pragma once

#include "DungeonTriggers.h"

namespace ai
{
    class ThorngrinStartFightTrigger : public Trigger
    { public: ThorngrinStartFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class ThorngrinEndFightTrigger : public Trigger
    { public: ThorngrinEndFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class ThorngrinHellfireTrigger : public Trigger
    { public: ThorngrinHellfireTrigger(PlayerbotAI* ai); bool IsActive() override; };

    class WarpSplinterStartFightTrigger : public Trigger
    { public: WarpSplinterStartFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class WarpSplinterEndFightTrigger : public Trigger
    { public: WarpSplinterEndFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class WarpSplinterMaintainDistanceTrigger : public Trigger
    { public: WarpSplinterMaintainDistanceTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class WarpSplinterTreantPriorityTrigger : public Trigger
    { public: WarpSplinterTreantPriorityTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class WarpSplinterTankBossTrigger : public Trigger
    { public: WarpSplinterTankBossTrigger(PlayerbotAI* ai); bool IsActive() override; };
}
