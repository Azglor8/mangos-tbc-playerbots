#pragma once
#include "DungeonTriggers.h"

namespace ai
{
    class MurmurStartFightTrigger : public Trigger { public: MurmurStartFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class MurmurEndFightTrigger : public Trigger { public: MurmurEndFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class MurmurSonicBoomTrigger : public Trigger { public: MurmurSonicBoomTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class MurmurTouchDangerTrigger : public Trigger { public: MurmurTouchDangerTrigger(PlayerbotAI* ai); bool IsActive() override; };
}
