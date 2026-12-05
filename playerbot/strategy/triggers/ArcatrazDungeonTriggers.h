#pragma once

#include "DungeonTriggers.h"

namespace ai
{
    class ZerekethStartFightTrigger : public StartBossFightTrigger
    {
    public:
        ZerekethStartFightTrigger(PlayerbotAI* ai) : StartBossFightTrigger(ai, "start zereketh fight", "zereketh", 20870) {}
    };

    class ZerekethEndFightTrigger : public EndBossFightTrigger
    {
    public:
        ZerekethEndFightTrigger(PlayerbotAI* ai) : EndBossFightTrigger(ai, "end zereketh fight", "zereketh", 20870) {}
    };

    class SoccothratesStartFightTrigger : public StartBossFightTrigger
    {
    public:
        SoccothratesStartFightTrigger(PlayerbotAI* ai) : StartBossFightTrigger(ai, "start soccothrates fight", "soccothrates", 20886) {}
    };

    class SoccothratesEndFightTrigger : public EndBossFightTrigger
    {
    public:
        SoccothratesEndFightTrigger(PlayerbotAI* ai) : EndBossFightTrigger(ai, "end soccothrates fight", "soccothrates", 20886) {}
    };

    class GargantuanAbyssalStartFightTrigger : public StartBossFightTrigger
    {
    public:
        GargantuanAbyssalStartFightTrigger(PlayerbotAI* ai) : StartBossFightTrigger(ai, "start gargantuan abyssal fight", "gargantuan abyssal", 20898) {}
    };

    class GargantuanAbyssalEndFightTrigger : public EndBossFightTrigger
    {
    public:
        GargantuanAbyssalEndFightTrigger(PlayerbotAI* ai) : EndBossFightTrigger(ai, "end gargantuan abyssal fight", "gargantuan abyssal", 20898) {}
    };

    class ZerekethVoidZoneTrigger : public Trigger
    {
    public:
        ZerekethVoidZoneTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class ZerekethRangedSpreadTrigger : public Trigger
    {
    public:
        ZerekethRangedSpreadTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class SoccothratesFelfireTrigger : public Trigger
    {
    public:
        SoccothratesFelfireTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class SoccothratesRangedSpreadTrigger : public Trigger
    {
    public:
        SoccothratesRangedSpreadTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class GargantuanAbyssalMeteorTrigger : public Trigger
    {
    public:
        GargantuanAbyssalMeteorTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // The Arcatraz Sentinel is untargetable after death and keeps damaging the
    // group with Energy Discharge.  When the bot is in combat near a live
    // Destroyed Sentinel, retreat toward the player and drop combat.
    class ArcatrazSentinelRetreatTrigger : public Trigger
    {
    public:
        ArcatrazSentinelRetreatTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };
}
