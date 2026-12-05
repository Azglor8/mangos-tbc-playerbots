
#include "playerbot/playerbot.h"
#include "WorldPacketHandlerStrategy.h"

using namespace ai;

WorldPacketHandlerStrategy::WorldPacketHandlerStrategy(PlayerbotAI* ai) : PassTroughStrategy(ai)
{
    supported.push_back("loot start roll");
    supported.push_back("quest update add kill");
    supported.push_back("quest update add item");
    supported.push_back("quest update failed");
    supported.push_back("quest update failed timer");
    supported.push_back("quest update complete");
    supported.push_back("party command");
    supported.push_back("ready check");
    supported.push_back("uninvite");
    supported.push_back("lfg role check");
    supported.push_back("lfg teleport");
    supported.push_back("random bot update");
    supported.push_back("inventory change failure");
    supported.push_back("bg status");
    supported.push_back("confirm quest");
    supported.push_back("quest details");
}

void WorldPacketHandlerStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    PassTroughStrategy::InitNonCombatTriggers(triggers);

    // "default" is always active even when loot/RPG maintenance is off.
    // The trigger checks the current cheat setting, so runtime toggles work.
    triggers.push_back(new TriggerNode(
        "cheat inventory full",
        NextAction::array(0, new NextAction("smart destroy item", ACTION_HIGH), NULL)));
    triggers.push_back(new TriggerNode(
        "check mount state",
        NextAction::array(0, new NextAction("check mount state", 2.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "group invite",
        NextAction::array(0, new NextAction("accept invitation", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "uninvite",
        NextAction::array(0, new NextAction("uninvite", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "uninvite guid",
        NextAction::array(0, new NextAction("uninvite", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "group set leader",
        NextAction::array(0, /*new NextAction("leader", relevance),*/ new NextAction("reset ai soft", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "not enough money",
        NextAction::array(0, new NextAction("tell not enough money", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "not enough reputation",
        NextAction::array(0, new NextAction("tell not enough reputation", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "cannot equip",
        NextAction::array(0, new NextAction("tell cannot equip", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "use game object",
        NextAction::array(0,
            new NextAction("add loot", relevance),
            new NextAction("use meeting stone", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "gossip hello",
        NextAction::array(0,
            new NextAction("trainer", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "activate taxi",
        NextAction::array(0, new NextAction("remember taxi", relevance), new NextAction("taxi", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "taxi done",
        NextAction::array(0, new NextAction("taxi", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "trade status",
        NextAction::array(0, new NextAction("accept trade", relevance), new NextAction("equip upgrades", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "area trigger",
        NextAction::array(0, new NextAction("reach area trigger", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "within area trigger",
        NextAction::array(0, new NextAction("area trigger", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "loot response",
        NextAction::array(0, new NextAction("store loot", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "item push result",
        NextAction::array(0, new NextAction("query item usage", relevance), new NextAction("equip upgrades", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "ready check finished",
        NextAction::array(0, new NextAction("ready check finished", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("security check", relevance), new NextAction("check mail", relevance), NULL)));

    // Poll briefly for incomplete group summoning rituals.  The action uses
    // the normal client opcode and core-side ritual checks rather than faking
    // a summon or bypassing the required helper interaction.
    triggers.push_back(new TriggerNode(
        "very often",
        NextAction::array(0, new NextAction("assist summoning ritual", 90.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "guild accept",
        NextAction::array(0, new NextAction("guild accept", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "petition offer",
        NextAction::array(0, new NextAction("petition sign", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "lfg proposal",
        NextAction::array(0, new NextAction("lfg accept", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "lfg proposal active",
        NextAction::array(0, new NextAction("lfg accept", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "arena team invite",
        NextAction::array(0, new NextAction("arena team accept", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "xpgain",
        NextAction::array(0, new NextAction("xp gain", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "honorgain",
        NextAction::array(0, new NextAction("honor gain", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "levelup",
        NextAction::array(0, new NextAction("auto talents", relevance), new NextAction("auto learn spell", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "see spell",
        NextAction::array(0, new NextAction("see spell", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "release spirit",
        NextAction::array(0, new NextAction("release", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "revive from corpse",
        NextAction::array(0, new NextAction("revive from corpse", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "summon request",
        NextAction::array(0, new NextAction("accept summon", relevance), NULL)));

    // The default strategy is present for every grouped playerbot, including
    // class/spec combinations that do not carry the generic dungeon strategy.
    // Arm Sepethrea before combat as soon as the boss is an attacker, so the
    // Raging Flames response is available on the first dangerous movement.
    triggers.push_back(new TriggerNode(
        "start nethermancer sepethrea fight",
        NextAction::array(0, new NextAction("enable nethermancer sepethrea fight strategy", 105.0f), NULL)));

    // Universal activation covers healers/specs without the dungeon strategy.
    triggers.push_back(new TriggerNode("start attumen fight",
        NextAction::array(0, new NextAction("enable attumen fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start aran fight",
        NextAction::array(0, new NextAction("enable aran fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start ilhoof fight",
        NextAction::array(0, new NextAction("enable ilhoof fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode(
        "start curator fight",
        NextAction::array(0, new NextAction("enable curator fight strategy", 105.0f), NULL)));
    // Maiden: healers/specs without the dungeon strategy still need spread and threat holds.
    triggers.push_back(new TriggerNode("start maiden fight",
        NextAction::array(0, new NextAction("enable maiden fight strategy", 105.0f), nullptr)));
    // Nightbane: healers/specs without the dungeon strategy still need hazard escapes and flank placement.
    triggers.push_back(new TriggerNode("start nightbane fight",
        NextAction::array(0, new NextAction("enable nightbane fight strategy", 105.0f), nullptr)));
    // Doomwalker / Kazzak: specs without the dungeon strategy still need escapes and threat holds.
    // InitDeadTriggers reuses this list, which arms the Mark of Death revive guard on a dead bot.
    triggers.push_back(new TriggerNode("start doomwalker fight",
        NextAction::array(0, new NextAction("enable doomwalker fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start kazzak fight",
        NextAction::array(0, new NextAction("enable kazzak fight strategy", 105.0f), nullptr)));
    // Hydross: healers/specs without the dungeon strategy still need the transition holds.
    triggers.push_back(new TriggerNode("hydross pull",
        NextAction::array(0, new NextAction("hydross pull", 104.0f), nullptr)));
    triggers.push_back(new TriggerNode("start hydross fight",
        NextAction::array(0, new NextAction("enable hydross fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start lurker fight",
        NextAction::array(0, new NextAction("enable lurker fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start morogrim fight",
        NextAction::array(0, new NextAction("enable morogrim fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start karathress fight",
        NextAction::array(0, new NextAction("enable karathress fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start vashj fight",
        NextAction::array(0, new NextAction("enable vashj fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start leotheras fight",
        NextAction::array(0, new NextAction("enable leotheras fight strategy", 105.0f), nullptr)));
    // Tempest Keep: The Eye (2026-11-15).
    triggers.push_back(new TriggerNode("start alar fight",
        NextAction::array(0, new NextAction("enable alar fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start void reaver fight",
        NextAction::array(0, new NextAction("enable void reaver fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start solarian fight",
        NextAction::array(0, new NextAction("enable solarian fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start kaelthas fight",
        NextAction::array(0, new NextAction("enable kaelthas fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode(
        "start zereketh fight",
        NextAction::array(0, new NextAction("enable zereketh fight strategy", 105.0f), NULL)));

    // Soccothrates' felfire can form underneath stationary casters. Like the
    // Zereketh hook above, activate this for every grouped bot before combat
    // so emergency movement is available on the first felfire damage tick.
    triggers.push_back(new TriggerNode(
        "start soccothrates fight",
        NextAction::array(0, new NextAction("enable soccothrates fight strategy", 105.0f), NULL)));

    // Meteor is lethal to a lone player.  Arm the response for every grouped
    // bot before combat so its three-second cast window is not missed.
    triggers.push_back(new TriggerNode(
        "start gargantuan abyssal fight",
        NextAction::array(0, new NextAction("enable gargantuan abyssal fight strategy", 105.0f), NULL)));

    // An Arcatraz Sentinel leaves an untargetable Destroyed Sentinel that keeps
    // zapping the group after it dies, including after combat drops.  "default"
    // reaches every grouped bot in both combat and non-combat; the trigger
    // guards itself by map, alive/state, and Destroyed Sentinel proximity.
    triggers.push_back(new TriggerNode(
        "arcatraz sentinel retreat",
        NextAction::array(0, new NextAction("arcatraz sentinel retreat", ACTION_EMERGENCY + 8), NULL)));
}

// Before:
// void WorldPacketHandlerStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
// {
//     InitNonCombatTriggers(triggers);
// }
void WorldPacketHandlerStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);

    // "default" is active for every bot in combat, unlike class positioning
    // strategies whose trigger initializers may replace CombatStrategy's.
    // The trigger itself is false unless this bot owns a pending group pullcc
    // assignment, so this universal registration has no solo-bot side effect.
    triggers.push_back(new TriggerNode(
        "pullcc retry",
        NextAction::array(0, new NextAction("pullcc retry", ACTION_EMERGENCY + 10), NULL)));

    triggers.push_back(new TriggerNode(
        "pullhunter retry",
        NextAction::array(0, new NextAction("pullhunter retry", ACTION_EMERGENCY + 10), NULL)));
}

void WorldPacketHandlerStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void ReadyCheckStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode(
        "timer",
        NextAction::array(0, new NextAction("ready check", relevance), NULL)));
}

void ReadyCheckStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void ReadyCheckStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}
