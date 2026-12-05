#pragma once
#include "DungeonTriggers.h"

namespace ai
{
    class RampartsStartFightTrigger : public Trigger { public: RampartsStartFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class RampartsEndFightTrigger : public Trigger { public: RampartsEndFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    // Fires on the bot itself when it carries Bane of Treachery and stands too
    // close to another group member (the carrier pulse hits friends within
    // 15 yards of the carrier).
    class RampartsBaneDangerTrigger : public Trigger { public: RampartsBaneDangerTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class RampartsBaneClusterTrigger : public Trigger { public: RampartsBaneClusterTrigger(PlayerbotAI* ai); bool IsActive() override; };
}
