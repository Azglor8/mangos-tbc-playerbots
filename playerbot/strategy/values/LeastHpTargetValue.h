#pragma once
#include "playerbot/strategy/Value.h"
#include "TargetValue.h"

namespace ai
{
    class FindLeastHpTargetStrategy : public FindNonCcTargetStrategy
    {
    public:
        FindLeastHpTargetStrategy(PlayerbotAI* ai) : FindNonCcTargetStrategy(ai)
        {
            minHealth = 0;
        }
    public:
        virtual void CheckAttacker(Unit* attacker, ThreatManager* threatManager) override
        {
            // do not use this logic for pvp
            if (attacker->IsPlayer())
                return;

            if (IsCcTarget(attacker))
                return;

            // IsCcTarget already protects every assigned CC raid marker,
            // including moon. Keeping a second unconditional moon exclusion
            // here prevented the final living marked mob from ever becoming
            // the DPS target.
            if (!result || result->GetHealth() > attacker->GetHealth())
                result = attacker;
        }
    protected:
        float minHealth;
    };

    class LeastHpTargetValue : public TargetValue
    {
	public:
        LeastHpTargetValue(PlayerbotAI* ai, std::string name = "least hp target") : TargetValue(ai, name) {}

    public:
        Unit* Calculate() override;
    };

    class ArenaKillTargetValue : public TargetValue
    {
    public:
        ArenaKillTargetValue(PlayerbotAI* ai, std::string name = "arena kill target") :
            TargetValue(ai, name), retainedUntil(0) {}

        Unit* Calculate() override;

    private:
        ObjectGuid retainedTarget;
        time_t retainedUntil;
    };

    class ArenaBurstActiveValue : public CalculatedValue<bool>
    {
    public:
        ArenaBurstActiveValue(PlayerbotAI* ai, std::string name = "arena burst active") :
            CalculatedValue<bool>(ai, name, 1) {}

        bool Calculate() override;
    };
}
