#pragma once
#include "playerbot/strategy/Strategy.h"

namespace ai
{
    class RTSCStrategy : public Strategy
    {
    public:
        RTSCStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "rtsc"; }
    };

    class RTSCSJumptrategy : public Strategy
    {
    public:
        RTSCSJumptrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "rtsc jump"; }

    protected:
        virtual void InitNonCombatTriggers(std::list<TriggerNode*> &triggers) override;
    };

    // Present only while an rtsc go <mouseover> order is running.
    class RTSCMoveStrategy : public Strategy
    {
    public:
        RTSCMoveStrategy(PlayerbotAI* ai) : Strategy(ai) {}
        std::string getName() override { return "rtsc move"; }

    protected:
        virtual void InitCombatTriggers(std::list<TriggerNode*> &triggers) override;
        virtual void InitNonCombatTriggers(std::list<TriggerNode*> &triggers) override;
    };
}
