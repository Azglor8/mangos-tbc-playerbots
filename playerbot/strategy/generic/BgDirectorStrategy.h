#pragma once

#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/MovementActions.h"

// Battleground director combat seams (WSG / AB / AV / EotS): BG kill ranking,
// melee peel on our flag carrier / healers, healers staying near their squad
// anchor. Wired into the battleground strategies (BattlegroundStrategy.cpp);
// every check early-outs unless AiPlayerbot.BgDirector.Enabled = 1 and the bot
// is in a battleground in progress (never an arena). See BgDirector.h.
namespace ai
{
    class BgPriorityTargetTrigger : public Trigger
    {
    public:
        BgPriorityTargetTrigger(PlayerbotAI* ai) : Trigger(ai, "bg priority target", 2) {}
        bool IsActive() override;
    };

    class BgPeelTrigger : public Trigger
    {
    public:
        BgPeelTrigger(PlayerbotAI* ai) : Trigger(ai, "bg peel", 1) {}
        bool IsActive() override;
    };

    class BgHealerFollowTrigger : public Trigger
    {
    public:
        BgHealerFollowTrigger(PlayerbotAI* ai) : Trigger(ai, "bg healer follow", 3) {}
        bool IsActive() override;
    };

    // Switches to the ranked BG kill target (flag carrier / node capper / attacker / healer / low hp).
    class AttackBgPriorityTargetAction : public AttackAction
    {
    public:
        AttackBgPriorityTargetAction(PlayerbotAI* ai) : AttackAction(ai, "attack bg priority target") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
    };

    // Melee bots stun / slow / interrupt, then hit, the enemy melee attacking our flag carrier or healer.
    class BgPeelForAllyAction : public AttackAction
    {
    public:
        BgPeelForAllyAction(PlayerbotAI* ai) : AttackAction(ai, "bg peel for ally") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
    };

    class BgHealerFollowSquadAction : public MovementAction
    {
    public:
        BgHealerFollowSquadAction(PlayerbotAI* ai) : MovementAction(ai, "bg healer follow squad") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
    };
}
