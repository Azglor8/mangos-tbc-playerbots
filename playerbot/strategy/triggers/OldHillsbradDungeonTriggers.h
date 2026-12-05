#pragma once

#include "DungeonTriggers.h"
#include "playerbot/strategy/generic/OldHillsbradDungeonHelpers.h"

namespace ai
{
    class SkarlocStartFightTrigger : public Trigger
    { public: SkarlocStartFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class SkarlocEndFightTrigger : public Trigger
    { public: SkarlocEndFightTrigger(PlayerbotAI* ai); bool IsActive() override; };
    class SkarlocRescueHealerTrigger : public Trigger
    {
    public:
        SkarlocRescueHealerTrigger(PlayerbotAI* ai) : Trigger(ai, "skarloc rescue healer", 1) {}
        bool IsActive() override;
    };
    class SkarlocConsecrationTrigger : public Trigger
    { public: SkarlocConsecrationTrigger(PlayerbotAI* ai); bool IsActive() override; };
}

namespace ai
{
    class SkarlocFocusTargetTrigger : public Trigger
    {
    public:
        SkarlocFocusTargetTrigger(PlayerbotAI* ai) : Trigger(ai, "skarloc focus target", 1) {}
        bool IsActive() override { return OldHillsbrad::FindSkarlocFocusTarget(ai) != nullptr; }
    };
    class SkarlocHoldDpsTrigger : public Trigger
    {
    public:
        SkarlocHoldDpsTrigger(PlayerbotAI* ai) : Trigger(ai, "skarloc hold dps", 1) {}
        bool IsActive() override { return OldHillsbrad::ShouldHoldDps(ai); }
    };
    class SkarlocDispelHammerOfJusticeTrigger : public Trigger
    {
    public:
        SkarlocDispelHammerOfJusticeTrigger(PlayerbotAI* ai) : Trigger(ai, "skarloc dispel hammer of justice", 1) {}
        bool IsActive() override;
    };
}
