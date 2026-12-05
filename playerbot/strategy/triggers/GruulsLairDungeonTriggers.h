#pragma once

#include "DungeonTriggers.h"

namespace ai
{
    class GruulStartFightTrigger : public Trigger
    {
    public:
        GruulStartFightTrigger(PlayerbotAI* ai) : Trigger(ai,"start gruul fight",1) {}
        bool IsActive() override;
    };
    class GruulEndFightTrigger : public Trigger
    {
    public:
        GruulEndFightTrigger(PlayerbotAI* ai) : Trigger(ai,"end gruul fight",1) {}
        bool IsActive() override;
    };
    class GruulActiveTrigger : public Trigger
    {
    public:
        GruulActiveTrigger(PlayerbotAI* ai) : Trigger(ai,"gruul active",0) {}
        bool IsActive() override;
    };
    class GruulsLairEnterDungeonTrigger : public EnterDungeonTrigger
    {
    public:
        GruulsLairEnterDungeonTrigger(PlayerbotAI* ai);
    };

    class GruulsLairLeaveDungeonTrigger : public LeaveDungeonTrigger
    {
    public:
        GruulsLairLeaveDungeonTrigger(PlayerbotAI* ai);
    };

    class HighKingMaulgarStartFightTrigger : public Trigger
    {
    public:
        HighKingMaulgarStartFightTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class HighKingMaulgarEndFightTrigger : public EndBossFightTrigger
    {
    public:
        HighKingMaulgarEndFightTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };
    class MaulgarPreparationTrigger : public Trigger
    {
    public:
        MaulgarPreparationTrigger(PlayerbotAI* ai) : Trigger(ai, "maulgar preparation", 1) {}
        bool IsActive() override;
    };
    class MaulgarActiveTrigger : public Trigger
    {
    public:
        MaulgarActiveTrigger(PlayerbotAI* ai) : Trigger(ai,"maulgar active",0) {}
        bool IsActive() override;
    };

    class HighKingMaulgarMainTankTrigger : public Trigger
    {
    public:
        HighKingMaulgarMainTankTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class HighKingMaulgarBlindeyeTankTrigger : public Trigger
    {
    public:
        HighKingMaulgarBlindeyeTankTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class HighKingMaulgarOlmTankTrigger : public Trigger
    {
    public:
        HighKingMaulgarOlmTankTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class HighKingMaulgarKroshMageTankTrigger : public Trigger
    {
    public:
        HighKingMaulgarKroshMageTankTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class HighKingMaulgarKigglerMoonkinTankTrigger : public Trigger
    {
    public:
        HighKingMaulgarKigglerMoonkinTankTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class HighKingMaulgarDpsPriorityTrigger : public Trigger
    {
    public:
        HighKingMaulgarDpsPriorityTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class HighKingMaulgarWhirlwindTrigger : public Trigger
    {
    public:
        HighKingMaulgarWhirlwindTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class HighKingMaulgarKroshDangerTrigger : public Trigger
    {
    public:
        HighKingMaulgarKroshDangerTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class HighKingMaulgarFelStalkerTrigger : public Trigger
    {
    public:
        HighKingMaulgarFelStalkerTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };
}
