#pragma once
#include "ChangeStrategyAction.h"
#include "MovementActions.h"

namespace ai
{
    class MurmurEnableFightStrategyAction : public ChangeAllStrategyAction
    { public: MurmurEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable murmur fight strategy", "+murmur") {} };
    class MurmurDisableFightStrategyAction : public ChangeAllStrategyAction
    { public: MurmurDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable murmur fight strategy", "-murmur") {} };
    class MurmurEscapeSonicBoomAction : public MovementAction
    { public: MurmurEscapeSonicBoomAction(PlayerbotAI* ai) : MovementAction(ai, "murmur escape sonic boom") {} bool Execute(Event&) override; };
    class MurmurSpreadFromTouchAction : public MovementAction
    { public: MurmurSpreadFromTouchAction(PlayerbotAI* ai) : MovementAction(ai, "murmur spread from touch") {} bool Execute(Event&) override; };
}
