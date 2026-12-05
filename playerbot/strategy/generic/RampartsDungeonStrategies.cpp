#include "playerbot/playerbot.h"
#include "RampartsDungeonStrategies.h"
#include "RampartsDungeonHelpers.h"

using namespace ai;
using namespace ai::Ramparts;

namespace
{
    // While the bot carries Bane of Treachery and is still inside the pulse
    // radius of another member, the escape movement must not be replaced by
    // attack, chase, heal, or follow actions. The flee action remains eligible
    // in both combat and reaction engines.
    class RampartsBaneEvacuationMultiplier : public Multiplier
    {
    public:
        RampartsBaneEvacuationMultiplier(PlayerbotAI* ai) : Multiplier(ai, "ramparts bane evacuation") {}

        float GetValue(Action* action) override
        {
            if (!action)
                return 1.0f;

            std::string const& name = action->getName();

            // Carrier: this bot holds the debuff and must flee from the group.
            // Only the carrier's own flee action and strategy teardown are
            // allowed; everything else (attacks, heals, follow) is suppressed
            // so the bot does not stop mid-escape to cast or re-engage.
            if (HasBaneOfTreachery(bot))
            {
                return (name == "ramparts flee from bane" ||
                        name == "disable ramparts fight strategy") ? 1.0f : 0.0f;
            }

            // Non-carrier too close to the carrier: suppress other actions
            // while the bot evacuates. Tanks are exempt — they stay on the
            // boss and the carrier is expected to move away from them.
            if (!PlayerbotAI::IsTank(bot) &&
                FindNearestBaneCarrier(bot, BANE_CLUSTER_DISTANCE))
            {
                return (name == "ramparts flee from carrier" ||
                        name == "disable ramparts fight strategy") ? 1.0f : 0.0f;
            }

            return 1.0f;
        }
    };
}

void RampartsFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Combat-engine fallback for bots taking a normal combat update while the
    // debuff is active.
    triggers.push_back(new TriggerNode("ramparts bane danger",
        NextAction::array(0, new NextAction("ramparts flee from bane", 104.0f), NULL)));
    triggers.push_back(new TriggerNode("ramparts bane cluster",
        NextAction::array(0, new NextAction("ramparts flee from carrier", 105.0f), NULL)));
    triggers.push_back(new TriggerNode("end ramparts fight",
        NextAction::array(0, new NextAction("disable ramparts fight strategy", 100.0f), NULL)));
}

void RampartsFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // The reaction engine is evaluated first and can interrupt an in-progress
    // cast or movement, so the carrier escape must live here as well.
    triggers.push_back(new TriggerNode("ramparts bane danger",
        NextAction::array(0, new NextAction("ramparts flee from bane", 104.0f), NULL)));
    triggers.push_back(new TriggerNode("ramparts bane cluster",
        NextAction::array(0, new NextAction("ramparts flee from carrier", 105.0f), NULL)));
}

void RampartsFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new RampartsBaneEvacuationMultiplier(ai));
}

void RampartsFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

void RampartsFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end ramparts fight",
        NextAction::array(0, new NextAction("disable ramparts fight strategy", 100.0f), NULL)));
}

void RampartsFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end ramparts fight",
        NextAction::array(0, new NextAction("disable ramparts fight strategy", 100.0f), NULL)));
}
