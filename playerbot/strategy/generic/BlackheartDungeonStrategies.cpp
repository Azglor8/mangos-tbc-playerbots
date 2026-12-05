#include "playerbot/playerbot.h"
#include "BlackheartDungeonStrategies.h"

using namespace ai;

void BlackheartFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Highest relevance: stripping weapons must win against any normal combat
    // action once the incite cast begins.
    triggers.push_back(new TriggerNode("blackheart incite chaos incoming",
        NextAction::array(0, new NextAction("blackheart unequip weapons", 106.0f), NULL)));
    triggers.push_back(new TriggerNode("blackheart incite chaos over",
        NextAction::array(0, new NextAction("blackheart reequip weapons", 105.0f), NULL)));
}

void BlackheartFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // The reaction engine runs first and can interrupt queued work, so both
    // mechanics live here as well (same pattern as the Murmur sonic boom
    // evacuation). Critical for the charm window: a bot mid-cast of something
    // else must still drop its weapons before the charm lands.
    triggers.push_back(new TriggerNode("blackheart incite chaos incoming",
        NextAction::array(0, new NextAction("blackheart unequip weapons", 106.0f), NULL)));
    triggers.push_back(new TriggerNode("blackheart incite chaos over",
        NextAction::array(0, new NextAction("blackheart reequip weapons", 105.0f), NULL)));
}

void BlackheartFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end blackheart fight",
        NextAction::array(0, new NextAction("disable blackheart fight strategy", 100.0f), NULL)));
    // Covers boss dying during the incite window (FindBoss returns null) and
    // bots reviving after the fight with weapons still in bags.
    triggers.push_back(new TriggerNode("blackheart incite chaos over",
        NextAction::array(0, new NextAction("blackheart reequip weapons", 105.0f), NULL)));
}

void BlackheartFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end blackheart fight",
        NextAction::array(0, new NextAction("disable blackheart fight strategy", 100.0f), NULL)));
}
