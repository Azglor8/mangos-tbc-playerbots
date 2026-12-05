#pragma once
#include "playerbot/strategy/Strategy.h"
#include "playerbot/strategy/Multiplier.h"

namespace ai
{
    // 2026-10-23: an explicit "@tank attack" makes every tank run into melee
    // contact with its commanded mob before any ability (Consecration, Holy
    // Shield, Exorcism, grenades...) is used.
    class TankContactFirstMultiplier : public Multiplier
    {
    public:
        TankContactFirstMultiplier(PlayerbotAI* ai) : Multiplier(ai, "tank contact first") {}
        float GetValue(Action* action) override;

    private:
        ObjectGuid holdTarget;
        time_t holdStart = 0;
        time_t lastCall = 0;
        bool contacted = false;
        uint32 lastDriveMs = 0;
    };

    class TankAssistStrategy : public Strategy
    {
    public:
        TankAssistStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "tank assist"; }
        int GetType() override { return STRATEGY_TYPE_TANK; }

    private:
        void InitCombatTriggers(std::list<TriggerNode*> &triggers) override;
        void InitCombatMultipliers(std::list<Multiplier*> &multipliers) override;
    };
}
