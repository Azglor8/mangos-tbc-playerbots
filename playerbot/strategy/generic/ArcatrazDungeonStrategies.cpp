#include "playerbot/playerbot.h"
#include "ArcatrazDungeonStrategies.h"
#include "ArcatrazDungeonHelpers.h"

using namespace ai;
using namespace ai::Arcatraz;

namespace
{
    class ZerekethMovementMultiplier : public Multiplier
    {
    public:
        ZerekethMovementMultiplier(PlayerbotAI* ai) : Multiplier(ai, "zereketh movement protection") {}

        float GetValue(Action* action) override
        {
            if (!action || !FindZereketh(ai))
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "zereketh escape void zone" || name == "zereketh spread ranged" ||
                name == "disable zereketh fight strategy")
            {
                return 1.0f;
            }

            if (FindNearestUnboundVoidZone(ai, VOID_ZONE_DANGER_DISTANCE))
            {
                return name == "follow" || name == "reach spell" || name == "reach melee" ? 0.0f : 1.0f;
            }

            if (FindNearestRangedOrHealerGroupMember(ai, RANGED_SPREAD_MIN_DISTANCE))
            {
                return name == "follow" || name == "reach spell" ? 0.0f : 1.0f;
            }

            return 1.0f;
        }
    };
}

void ZerekethFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("zereketh void zone",
        NextAction::array(0, new NextAction("zereketh escape void zone", 110.0f), NULL)));
    triggers.push_back(new TriggerNode("zereketh ranged spread",
        NextAction::array(0, new NextAction("zereketh spread ranged", 80.0f), NULL)));
}

void ZerekethFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // Void Zones can appear under a stationary caster. Reaction handling lets
    // the escape interrupt that cast rather than waiting for normal combat AI.
    triggers.push_back(new TriggerNode("zereketh void zone",
        NextAction::array(0, new NextAction("zereketh escape void zone", 110.0f), NULL)));
}

void ZerekethFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end zereketh fight",
        NextAction::array(0, new NextAction("disable zereketh fight strategy", 100.0f), NULL)));
}

void ZerekethFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void ZerekethFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new ZerekethMovementMultiplier(ai));
}

void ZerekethFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new ZerekethMovementMultiplier(ai));
}

namespace
{
    class SoccothratesMovementMultiplier : public Multiplier
    {
    public:
        SoccothratesMovementMultiplier(PlayerbotAI* ai) : Multiplier(ai, "soccothrates movement protection") {}

        float GetValue(Action* action) override
        {
            if (!action || !FindSoccothrates(ai))
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "soccothrates escape felfire" || name == "soccothrates spread ranged" ||
                name == "disable soccothrates fight strategy")
            {
                return 1.0f;
            }

            if (FindNearestSoccothratesFelfire(ai, SOCCOTHRATES_FELFIRE_DANGER_DISTANCE))
                return name == "follow" || name == "reach spell" || name == "reach melee" ? 0.0f : 1.0f;

            if (FindNearestRangedOrHealerGroupMember(ai, SOCCOTHRATES_SPREAD_MIN_DISTANCE))
                return name == "follow" || name == "reach spell" ? 0.0f : 1.0f;

            return 1.0f;
        }
    };
}

void SoccothratesFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("soccothrates felfire",
        NextAction::array(0, new NextAction("soccothrates escape felfire", 110.0f), NULL)));
    triggers.push_back(new TriggerNode("soccothrates ranged spread",
        NextAction::array(0, new NextAction("soccothrates spread ranged", 80.0f), NULL)));
}

void SoccothratesFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("soccothrates felfire",
        NextAction::array(0, new NextAction("soccothrates escape felfire", 110.0f), NULL)));
}

void SoccothratesFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end soccothrates fight",
        NextAction::array(0, new NextAction("disable soccothrates fight strategy", 100.0f), NULL)));
}

void SoccothratesFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void SoccothratesFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new SoccothratesMovementMultiplier(ai));
}

void SoccothratesFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new SoccothratesMovementMultiplier(ai));
}

namespace
{
    class GargantuanAbyssalMeteorMultiplier : public Multiplier
    {
    public:
        GargantuanAbyssalMeteorMultiplier(PlayerbotAI* ai) : Multiplier(ai, "gargantuan abyssal meteor movement protection") {}

        float GetValue(Action* action) override
        {
            if (!action || !IsGargantuanMeteorCasting(FindGargantuanAbyssal(ai)))
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "gargantuan abyssal stack for meteor" || name == "disable gargantuan abyssal fight strategy")
                return 1.0f;

            return name == "follow" || name == "reach spell" || name == "reach melee" ? 0.0f : 1.0f;
        }
    };
}

void GargantuanAbyssalFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("gargantuan abyssal meteor",
        NextAction::array(0, new NextAction("gargantuan abyssal stack for meteor", 110.0f), NULL)));
}

void GargantuanAbyssalFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("gargantuan abyssal meteor",
        NextAction::array(0, new NextAction("gargantuan abyssal stack for meteor", 110.0f), NULL)));
}

void GargantuanAbyssalFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end gargantuan abyssal fight",
        NextAction::array(0, new NextAction("disable gargantuan abyssal fight strategy", 100.0f), NULL)));
}

void GargantuanAbyssalFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void GargantuanAbyssalFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new GargantuanAbyssalMeteorMultiplier(ai));
}

void GargantuanAbyssalFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new GargantuanAbyssalMeteorMultiplier(ai));
}
