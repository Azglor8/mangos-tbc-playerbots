#pragma once

#include "GenericActions.h"
#include "MovementActions.h"

namespace ai
{
    // Shared by the command and combat retry triggers so only one compatible
    // bot owns a particular marked target throughout the pull.
    bool IsSelectedPullCcBot(PlayerbotAI* ai, Unit* ccTarget, std::string const& marker);
    Unit* GetPullCcMarkedTarget(PlayerbotAI* ai);
    bool HasPendingPullCc(PlayerbotAI* ai);
    bool HasPendingPullCcForBot(PlayerbotAI* ai);
    bool IsPullCcApplied(PlayerbotAI* ai, Unit* target);
    Unit* GetControlledPullCcTarget(PlayerbotAI* ai);

    class PullCcRetryTrigger : public Trigger
    {
    public:
        PullCcRetryTrigger(PlayerbotAI* ai) : Trigger(ai, "pullcc retry") {}
        bool IsActive() override;
    };

    // Re-enters the elected controller's native CC action while it is moving
    // into range. It deliberately works in both combat and non-combat states:
    // the target is usually not fighting the caster until the first spell lands.
    class PullCcRetryAction : public MovementAction
    {
    public:
        PullCcRetryAction(PlayerbotAI* ai) : MovementAction(ai, "pullcc retry") {}
        bool Execute(Event& event) override;
    };

    class PullCcTankSeparationTrigger : public Trigger
    {
    public:
        PullCcTankSeparationTrigger(PlayerbotAI* ai) : Trigger(ai, "separate tank from cc") {}
        bool IsActive() override;
    };

    class PullCcTankSeparationAction : public MovementAction
    {
    public:
        PullCcTankSeparationAction(PlayerbotAI* ai) : MovementAction(ai, "separate tank from cc") {}
        bool Execute(Event& event) override;
    };

    // Starts the normal tank pull and, independently, asks the selected
    // raid-icon CC assignee to control its marked target.
    class PullCcAction : public ChatCommandAction
    {
    public:
        PullCcAction(PlayerbotAI* ai) : ChatCommandAction(ai, "pullcc") {}

        bool Execute(Event& event) override;
        static std::vector<std::string> GetCcActions(Player* player);
    };
}
