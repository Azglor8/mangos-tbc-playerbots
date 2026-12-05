#pragma once

#include "ChangeStrategyAction.h"
#include "MovementActions.h"
#include "AttackAction.h"

namespace ai
{
    class ThorngrinEnableFightStrategyAction : public ChangeAllStrategyAction
    { public: ThorngrinEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable thorngrin fight strategy", "+thorngrin") {} };
    class ThorngrinDisableFightStrategyAction : public ChangeAllStrategyAction
    { public: ThorngrinDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable thorngrin fight strategy", "-thorngrin") {} };
    class ThorngrinEscapeHellfireAction : public MovementAction
    {
    public:
        ThorngrinEscapeHellfireAction(PlayerbotAI* ai) : MovementAction(ai, "thorngrin escape hellfire") {}
        bool Execute(Event&) override;
    };

    class WarpSplinterEnableFightStrategyAction : public ChangeAllStrategyAction
    { public: WarpSplinterEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable warp splinter fight strategy", "+warp splinter") {} };
    class WarpSplinterDisableFightStrategyAction : public ChangeAllStrategyAction
    { public: WarpSplinterDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable warp splinter fight strategy", "-warp splinter") {} };
    class WarpSplinterMaintainDistanceAction : public MovementAction
    {
    public:
        WarpSplinterMaintainDistanceAction(PlayerbotAI* ai) : MovementAction(ai, "warp splinter maintain distance") {}
        bool Execute(Event&) override;
        bool isUseful() override;
    };
    class WarpSplinterAttackTreantAction : public AttackAction
    {
    public:
        WarpSplinterAttackTreantAction(PlayerbotAI* ai) : AttackAction(ai, "warp splinter attack treant") {}
        bool Execute(Event&) override;
        bool isUseful() override;
    };
    class WarpSplinterTankBossAction : public AttackAction
    {
    public:
        WarpSplinterTankBossAction(PlayerbotAI* ai) : AttackAction(ai, "warp splinter tank boss") {}
        bool Execute(Event&) override;
    };
}
