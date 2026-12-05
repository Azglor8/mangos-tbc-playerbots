#include "playerbot/playerbot.h"
#include "BotanicaDungeonStrategies.h"
#include "BotanicaDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::Botanica;

namespace
{
    class ThorngrinHellfireEvacuationMultiplier : public Multiplier
    {
    public:
        ThorngrinHellfireEvacuationMultiplier(PlayerbotAI* ai) : Multiplier(ai, "thorngrin hellfire evacuation") {}

        float GetValue(Action* action) override
        {
            Unit* thorngrin = FindThorngrin(ai);
            if (!action || !IsCastingHellfire(thorngrin))
                return 1.0f;

            std::string const& name = action->getName();
            return name == "thorngrin escape hellfire" || name == "disable thorngrin fight strategy" ? 1.0f : 0.0f;
        }
    };

    bool IsAutomaticTargetSelection(const std::string& name)
    {
        // Same automatic target-selection actions the Steamvault encounter uses.
        // Suppressing them keeps a bot on its assigned target (boss for tanks,
        // treant for DPS) instead of letting the assist/retarget loop override it.
        return name == "dps assist" || name == "tank assist" ||
               name == "attack anything" || name == "select new target";
    }

    // While a healer/ranged DPS is inside the minimum distance, ordinary combat
    // positioning (assist movement, reach-spell approach, follow) must not pull
    // the bot back toward Warp Splinter. Only the reposition action and the
    // encounter teardown remain eligible.
    class WarpSplinterPositioningMultiplier : public Multiplier
    {
    public:
        WarpSplinterPositioningMultiplier(PlayerbotAI* ai) : Multiplier(ai, "warp splinter positioning") {}

        float GetValue(Action* action) override
        {
            if (!action || !IsHealerOrRanged(ai))
                return 1.0f;

            Unit* warpSplinter = FindWarpSplinter(ai);
            if (!warpSplinter || sServerFacade.GetDistance2d(bot, warpSplinter) >= WARP_SPLINTER_MIN_DISTANCE)
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "warp splinter maintain distance" || name == "disable warp splinter fight strategy")
                return 1.0f;

            // "reach spell" walks a caster into spell range and "follow" trails
            // the master into melee; both pull the bot back inside 30 yards.
            return (IsAutomaticTargetSelection(name) || name == "reach spell" || name == "follow") ? 0.0f : 1.0f;
        }
    };

    // While the boss is alive, tanks keep automatic target selection so they
    // stay on Warp Splinter. Non-tank DPS keeps automatic target selection only
    // while a treant add exists, so they continue to prioritise treants until
    // the adds are gone. Movement actions are not suppressed: tanks and DPS may
    // still approach their assigned target.
    class WarpSplinterTargetControlMultiplier : public Multiplier
    {
    public:
        WarpSplinterTargetControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "warp splinter target control") {}

        float GetValue(Action* action) override
        {
            if (!action || !FindWarpSplinter(ai))
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "warp splinter attack treant" || name == "disable warp splinter fight strategy")
                return 1.0f;

            if (PlayerbotAI::IsTank(bot))
            {
                Unit* warpSplinter = FindWarpSplinter(ai);
                if (warpSplinter && sServerFacade.GetDistance2d(bot, warpSplinter) <= sPlayerbotAIConfig.sightDistance)
                    return IsAutomaticTargetSelection(name) ? 0.0f : 1.0f;
                return 1.0f;
            }

            if (IsDps(ai) && FindTreant(ai))
                return IsAutomaticTargetSelection(name) ? 0.0f : 1.0f;

            return 1.0f;
        }
    };
}

void ThorngrinFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("thorngrin hellfire",
        NextAction::array(0, new NextAction("thorngrin escape hellfire", 105.0f), NULL)));
}

void ThorngrinFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    InitCombatTriggers(triggers);
}

void ThorngrinFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new ThorngrinHellfireEvacuationMultiplier(ai));
}

void ThorngrinFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

void ThorngrinFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end thorngrin fight",
        NextAction::array(0, new NextAction("disable thorngrin fight strategy", 100.0f), NULL)));
}

void ThorngrinFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void WarpSplinterFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Repositioning must out-prioritise ordinary combat positioning so the
    // mechanic cannot be immediately overwritten by assist or reach-spell
    // movement. 105 matches the Thorngrin/Murmur emergency escapes.
    triggers.push_back(new TriggerNode("warp splinter maintain distance",
        NextAction::array(0, new NextAction("warp splinter maintain distance", 105.0f), NULL)));

    triggers.push_back(new TriggerNode("warp splinter treant priority",
        NextAction::array(0, new NextAction("warp splinter attack treant", 101.0f), NULL)));

    // The tank holds Warp Splinter and must not be dragged onto treants.
    triggers.push_back(new TriggerNode("warp splinter tank boss",
        NextAction::array(0, new NextAction("warp splinter tank boss", 102.0f), NULL)));
}

void WarpSplinterFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // The reaction engine runs before the normal combat update and can interrupt
    // an in-progress cast or movement, so a bot inside the minimum distance
    // starts repositioning immediately instead of waiting for its current action.
    triggers.push_back(new TriggerNode("warp splinter maintain distance",
        NextAction::array(0, new NextAction("warp splinter maintain distance", 105.0f), NULL)));
}

void WarpSplinterFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new WarpSplinterPositioningMultiplier(ai));
    multipliers.push_back(new WarpSplinterTargetControlMultiplier(ai));
}

void WarpSplinterFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new WarpSplinterPositioningMultiplier(ai));
}

void WarpSplinterFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end warp splinter fight",
        NextAction::array(0, new NextAction("disable warp splinter fight strategy", 100.0f), NULL)));
}

void WarpSplinterFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}
