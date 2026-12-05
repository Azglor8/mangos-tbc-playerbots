#pragma once
#include "playerbot/strategy/Action.h"
#include "playerbot/strategy/Trigger.h"

// Hunters feed Misdirection to the raid main tank (.maintank) on a boss pull. Runs in the
// reaction engine through the always-active "dungeon" strategy, because a hunter held back
// from the boss may not be in combat yet. Server_Commands/Raid_Misdirection.md.
namespace ai
{
    namespace RaidMisdirection
    {
        // The tank this hunter should cast on right now, or nullptr.
        Player* PullTarget(PlayerbotAI* ai);
    }

    class RaidMisdirectionTrigger : public Trigger
    {
    public:
        RaidMisdirectionTrigger(PlayerbotAI* ai) : Trigger(ai, "raid misdirection", 1) {}
        bool IsActive() override;
    };

    class RaidMisdirectionAction : public Action
    {
    public:
        RaidMisdirectionAction(PlayerbotAI* ai) : Action(ai, "raid misdirection") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };
}
