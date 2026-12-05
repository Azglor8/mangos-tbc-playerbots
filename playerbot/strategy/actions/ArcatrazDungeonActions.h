#pragma once

#include "ChangeStrategyAction.h"
#include "MovementActions.h"

namespace ai
{
    class ZerekethEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        ZerekethEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable zereketh fight strategy", "+zereketh") {}
    };

    class ZerekethDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        ZerekethDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable zereketh fight strategy", "-zereketh") {}
    };

    class SoccothratesEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        SoccothratesEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable soccothrates fight strategy", "+soccothrates") {}
    };

    class SoccothratesDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        SoccothratesDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable soccothrates fight strategy", "-soccothrates") {}
    };

    class GargantuanAbyssalEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        GargantuanAbyssalEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable gargantuan abyssal fight strategy", "+gargantuan abyssal") {}
    };

    class GargantuanAbyssalDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        GargantuanAbyssalDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable gargantuan abyssal fight strategy", "-gargantuan abyssal") {}
    };

    class ZerekethEscapeVoidZoneAction : public MovementAction
    {
    public:
        ZerekethEscapeVoidZoneAction(PlayerbotAI* ai) : MovementAction(ai, "zereketh escape void zone"), m_lastEscapeTime(0) {}
        bool isUseful() override;
        bool Execute(Event&) override;

    private:
        uint32 m_lastEscapeTime;
        static constexpr uint32 ESCAPE_COOLDOWN_MS = 2000;
    };

    class ZerekethSpreadRangedAction : public MovementAction
    {
    public:
        ZerekethSpreadRangedAction(PlayerbotAI* ai) : MovementAction(ai, "zereketh spread ranged"), m_lastSpreadTime(0) {}
        bool isUseful() override;
        bool Execute(Event&) override;

    private:
        uint32 m_lastSpreadTime;
        static constexpr uint32 SPREAD_COOLDOWN_MS = 4000;
    };

    class SoccothratesEscapeFelfireAction : public MovementAction
    {
    public:
        SoccothratesEscapeFelfireAction(PlayerbotAI* ai) : MovementAction(ai, "soccothrates escape felfire"), m_lastEscapeTime(0) {}
        bool isUseful() override;
        bool Execute(Event&) override;

    private:
        uint32 m_lastEscapeTime;
        static constexpr uint32 ESCAPE_COOLDOWN_MS = 2000;
    };

    class SoccothratesSpreadRangedAction : public MovementAction
    {
    public:
        SoccothratesSpreadRangedAction(PlayerbotAI* ai) : MovementAction(ai, "soccothrates spread ranged"), m_lastSpreadTime(0) {}
        bool isUseful() override;
        bool Execute(Event&) override;

    private:
        uint32 m_lastSpreadTime;
        static constexpr uint32 SPREAD_COOLDOWN_MS = 4000;
    };

    class GargantuanAbyssalMeteorStackAction : public MovementAction
    {
    public:
        GargantuanAbyssalMeteorStackAction(PlayerbotAI* ai) : MovementAction(ai, "gargantuan abyssal stack for meteor") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };

    // When the Arcatraz Sentinel dies it leaves an untargetable Destroyed
    // Sentinel that keeps dealing lightning damage.  Retreat toward the real
    // player, pushed beyond the lightning radius, to drop out of combat.
    class ArcatrazSentinelRetreatAction : public MovementAction
    {
    public:
        ArcatrazSentinelRetreatAction(PlayerbotAI* ai) : MovementAction(ai, "arcatraz sentinel retreat"), m_lastRetreatTime(0) {}
        bool isUseful() override;
        bool Execute(Event&) override;

    private:
        uint32 m_lastRetreatTime;
        static constexpr uint32 RETREAT_COOLDOWN_MS = 2000;
    };
}
