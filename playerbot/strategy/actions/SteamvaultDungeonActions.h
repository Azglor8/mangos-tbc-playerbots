#pragma once

#include "AttackAction.h"
#include "ChangeStrategyAction.h"
#include "MovementActions.h"

namespace ai
{
    class SteamvaultEnableDungeonStrategyAction : public ChangeAllStrategyAction
    {
    public:
        SteamvaultEnableDungeonStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable steamvault strategy", "+steamvault") {}
    };

    class SteamvaultDisableDungeonStrategyAction : public ChangeAllStrategyAction
    {
    public:
        SteamvaultDisableDungeonStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable steamvault strategy",
                "-steamvault,-mekgineer steamrigger,-warlord kalithresh") {}
    };

    class ThespiaMoveOutOfLightningCloudAction : public MovementAction
    {
    public:
        ThespiaMoveOutOfLightningCloudAction(PlayerbotAI* ai)
            : MovementAction(ai, "move out of thespia lightning cloud") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };

    class MekgineerSteamriggerEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MekgineerSteamriggerEnableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable mekgineer steamrigger fight strategy", "+mekgineer steamrigger") {}
    };

    class MekgineerSteamriggerDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MekgineerSteamriggerDisableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable mekgineer steamrigger fight strategy", "-mekgineer steamrigger") {}
    };

    class WarlordKalithreshEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        WarlordKalithreshEnableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable warlord kalithresh fight strategy", "+warlord kalithresh") {}
    };

    class WarlordKalithreshDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        WarlordKalithreshDisableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable warlord kalithresh fight strategy", "-warlord kalithresh") {}
    };

    class SteamriggerMechanicPriorityAction : public AttackAction
    {
    public:
        SteamriggerMechanicPriorityAction(PlayerbotAI* ai)
            : AttackAction(ai, "steamrigger mechanic priority") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };

    class SteamriggerFocusTargetAction : public AttackAction
    {
    public:
        SteamriggerFocusTargetAction(PlayerbotAI* ai) : AttackAction(ai, "steamrigger focus target") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        NextAction** getContinuers() override;
        // Target assignment must be possible even when the old target is
        // threat-throttled. Offensive actions retain their own threat checks.
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class SteamriggerTankBossAction : public AttackAction
    {
    public:
        SteamriggerTankBossAction(PlayerbotAI* ai) : AttackAction(ai, "steamrigger tank boss") {}
        bool Execute(Event& event) override;
    };

    class KalithreshAttackActiveDistillerAction : public AttackAction
    {
    public:
        KalithreshAttackActiveDistillerAction(PlayerbotAI* ai)
            : AttackAction(ai, "attack active distiller") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };

    class KalithreshStopReflectedCastAction : public Action
    {
    public:
        KalithreshStopReflectedCastAction(PlayerbotAI* ai)
            : Action(ai, "stop casting at reflected kalithresh") {}
        bool Execute(Event& event) override;
    };

    class KalithreshTankBossAction : public AttackAction
    {
    public:
        KalithreshTankBossAction(PlayerbotAI* ai) : AttackAction(ai, "kalithresh tank boss") {}
        bool Execute(Event& event) override;
    };
}
