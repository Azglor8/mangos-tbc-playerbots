#pragma once

#include "ChangeStrategyAction.h"
#include "MovementActions.h"

namespace ai
{
    class MogorEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MogorEnableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable mogor fight strategy", "+mogor") {}
        bool Execute(Event& event) override;
    };

    class MogorDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MogorDisableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable mogor fight strategy", "-mogor") {}
        bool Execute(Event& event) override;
    };

    class MogorMoveOutOfChainLightningAction : public MovementAction
    {
    public:
        MogorMoveOutOfChainLightningAction(PlayerbotAI* ai)
            : MovementAction(ai, "mogor move out of chain lightning") {}
        bool Execute(Event& event) override;
    };
}
