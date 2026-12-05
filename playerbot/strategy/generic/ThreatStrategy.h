#pragma once
#include "playerbot/strategy/Multiplier.h"
#include "playerbot/strategy/Strategy.h"

namespace ai
{
    class ThreatMultiplier : public Multiplier
    {
    public:
        ThreatMultiplier(PlayerbotAI* ai) : Multiplier(ai, "threat") {}

    public:
        float GetValue(Action* action) override;
    };

    class ThreatStrategy : public Strategy
    {
    public:
        explicit ThreatStrategy(PlayerbotAI* ai, bool conservative = false) : Strategy(ai), conservative(conservative) {}
        std::string getName() override { return conservative ? "threat70" : "threat"; }

        // Returns zero when neither combat threat strategy is active.
        static uint32 CombatThreatCap(PlayerbotAI* ai);

        // Tank-secured target selection under either combat threat strategy
        static Player* GetGroupTank(PlayerbotAI* ai);
        static Unit* FindThreatSafeTarget(PlayerbotAI* ai);

    private:
        void InitCombatMultipliers(std::list<Multiplier*> &multipliers) override;
        bool const conservative;
    };
}
