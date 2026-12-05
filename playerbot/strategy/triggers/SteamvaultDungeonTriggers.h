#pragma once

#include "DungeonTriggers.h"

namespace ai
{
    class SteamvaultEnterDungeonTrigger : public EnterDungeonTrigger
    {
    public:
        SteamvaultEnterDungeonTrigger(PlayerbotAI* ai);
    };

    class SteamvaultLeaveDungeonTrigger : public LeaveDungeonTrigger
    {
    public:
        SteamvaultLeaveDungeonTrigger(PlayerbotAI* ai);
    };

    class ThespiaLightningCloudTrigger : public Trigger
    {
    public:
        ThespiaLightningCloudTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class MekgineerSteamriggerStartFightTrigger : public StartBossFightTrigger
    {
    public:
        MekgineerSteamriggerStartFightTrigger(PlayerbotAI* ai);
    };

    class MekgineerSteamriggerEndFightTrigger : public EndBossFightTrigger
    {
    public:
        MekgineerSteamriggerEndFightTrigger(PlayerbotAI* ai);
    };

    class SteamriggerMechanicPriorityTrigger : public Trigger
    {
    public:
        SteamriggerMechanicPriorityTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class SteamriggerFocusTargetTrigger : public Trigger
    {
    public:
        SteamriggerFocusTargetTrigger(PlayerbotAI* ai) : Trigger(ai, "steamrigger focus target", 1) {}
        bool IsActive() override;
    };

    class SteamriggerTankBossTrigger : public Trigger
    {
    public:
        SteamriggerTankBossTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class WarlordKalithreshStartFightTrigger : public StartBossFightTrigger
    {
    public:
        WarlordKalithreshStartFightTrigger(PlayerbotAI* ai);
    };

    class WarlordKalithreshEndFightTrigger : public EndBossFightTrigger
    {
    public:
        WarlordKalithreshEndFightTrigger(PlayerbotAI* ai);
    };

    class KalithreshActiveDistillerTrigger : public Trigger
    {
    public:
        KalithreshActiveDistillerTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class KalithreshSpellReflectionTrigger : public Trigger
    {
    public:
        KalithreshSpellReflectionTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class KalithreshTankBossTrigger : public Trigger
    {
    public:
        KalithreshTankBossTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };
}
