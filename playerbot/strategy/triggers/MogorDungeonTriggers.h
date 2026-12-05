#pragma once

#include "DungeonTriggers.h"

namespace ai
{
    class MogorStartFightTrigger : public Trigger
    {
    public:
        MogorStartFightTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class MogorEndFightTrigger : public Trigger
    {
    public:
        MogorEndFightTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class MogorChainLightningTrigger : public Trigger
    {
    public:
        MogorChainLightningTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };
}
