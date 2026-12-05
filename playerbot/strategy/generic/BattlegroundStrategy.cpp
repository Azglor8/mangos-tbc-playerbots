
#include "playerbot/playerbot.h"
#include "BattlegroundStrategy.h"
#include "ArenaBrainStrategy.h"
#include "BgDirectorStrategy.h"

using namespace ai;

// Battleground director seams (Server_Commands/BG_Director_Strategy.md). Inert
// unless AiPlayerbot.BgDirector.Enabled = 1: every trigger checks the config,
// the battleground state and that the bot is not in an arena.
static void AddBgDirectorTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "bg priority target",
        NextAction::array(0, new NextAction("attack bg priority target", static_cast<float>(ACTION_HIGH) + 5.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "bg peel",
        NextAction::array(0, new NextAction("bg peel for ally", static_cast<float>(ACTION_HIGH) + 7.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "bg healer follow",
        NextAction::array(0, new NextAction("bg healer follow squad", static_cast<float>(ACTION_NORMAL) / 2.0f), NULL)));
}

void BGStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode(
        "random",
        NextAction::array(0, new NextAction("bg join", relevance), NULL)));

    triggers.push_back(new TriggerNode(
        "bg invite active",
        NextAction::array(0, new NextAction("bg status check", relevance), NULL)));
}

void BattlegroundStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode(
        "bg waiting",
        NextAction::array(0, new NextAction("bg move to start", 1.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "player has flag",
        NextAction::array(0, new NextAction("jump::position bg objective", 3.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "bg active",
        NextAction::array(0, new NextAction("check mount state", 2.0f), new NextAction("bg move to objective", 1.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "very often",
        NextAction::array(0, new NextAction("bg check objective", 10.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "bg active",
        NextAction::array(0, new NextAction("bg check flag", ACTION_HIGH), NULL)));

    triggers.push_back(new TriggerNode(
        "bg ended",
        NextAction::array(0, new NextAction("bg leave", ACTION_HIGH), NULL)));

    /*triggers.push_back(new TriggerNode(
        "enemy flagcarrier near",
        NextAction::array(0, new NextAction("attack enemy flag carrier", 80.0f), NULL)));*/

    /*triggers.push_back(new TriggerNode(
        "team flagcarrier near",
        NextAction::array(0, new NextAction("bg protect fc", 40.0f), NULL)));*/

    /*triggers.push_back(new TriggerNode(
        "player has flag",
        NextAction::array(0, new NextAction("bg move to objective", 90.0f), NULL)));*/
}

void WarsongStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode(
        "bg active",
        NextAction::array(0, new NextAction("bg check flag", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("bg use buff", 30.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "low health",
        NextAction::array(0, new NextAction("bg use buff", 30.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "low mana",
        NextAction::array(0, new NextAction("bg use buff", 30.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enemy flagcarrier near",
        NextAction::array(0, new NextAction("attack enemy flag carrier", 80.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "player has flag",
        NextAction::array(0,
            new NextAction("jump::position bg objective", 80.5f),
            new NextAction("bg move to objective", 80.0f),
            NULL)));

    triggers.push_back(new TriggerNode(
        "player has flag",
        NextAction::array(0, new NextAction("rocket boots", 81.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "very often",
        NextAction::array(0, new NextAction("bg banner", 10.0f), NULL)));

    AddBgDirectorTriggers(triggers);
}

void WarsongStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void AlteracStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    AddBgDirectorTriggers(triggers);
}

void AlteracStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "very often",
        NextAction::array(0, new NextAction("bg banner", ACTION_NORMAL), NULL)));
    AddBgDirectorTriggers(triggers);
}

void ArathiStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode(
        "bg active",
        NextAction::array(0, new NextAction("bg check flag", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("bg use buff", 30.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "low health",
        NextAction::array(0, new NextAction("bg use buff", 30.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "low mana",
        NextAction::array(0, new NextAction("bg use buff", 30.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "very often",
        NextAction::array(0, new NextAction("bg banner", 10.0f), NULL)));

    AddBgDirectorTriggers(triggers);
}

void ArathiStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void EyeStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "bg active",
        NextAction::array(0, new NextAction("bg check flag", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("bg use buff", 30.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "low health",
        NextAction::array(0, new NextAction("bg use buff", 30.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "low mana",
        NextAction::array(0, new NextAction("bg use buff", 30.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enemy flagcarrier near",
        NextAction::array(0, new NextAction("attack enemy flag carrier", 80.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "player has flag",
        NextAction::array(0, new NextAction("bg move to objective", 80.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "player has flag",
        NextAction::array(0, new NextAction("rocket boots", 81.0f), NULL)));

    AddBgDirectorTriggers(triggers);
}

void EyeStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void IsleStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "bg active",
        NextAction::array(0, new NextAction("bg check flag", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "timer",
        NextAction::array(0, new NextAction("enter vehicle", 85.0f), NULL)));

    /*triggers.push_back(new TriggerNode(
        "random",
        NextAction::array(0, new NextAction("leave vehicle", 80.0f), NULL)));*/

    triggers.push_back(new TriggerNode(
        "in vehicle",
        NextAction::array(0, new NextAction("hurl boulder", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "in vehicle",
        NextAction::array(0, new NextAction("fire cannon", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "in vehicle",
        NextAction::array(0, new NextAction("napalm", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enemy is close",
        NextAction::array(0, new NextAction("steam blast", 80.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "in vehicle",
        NextAction::array(0, new NextAction("ram", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enemy is close",
        NextAction::array(0, new NextAction("ram", 79.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enemy out of melee",
        NextAction::array(0, new NextAction("steam rush", 81.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "in vehicle",
        NextAction::array(0, new NextAction("incendiary rocket", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "in vehicle",
        NextAction::array(0, new NextAction("rocket blast", 70.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "in vehicle",
        NextAction::array(0, new NextAction("blade salvo", 71.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "in vehicle",
        NextAction::array(0, new NextAction("glaive throw", 70.0f), NULL)));
}

void IsleStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void ArenaStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode("arena opening",
        NextAction::array(0, new NextAction("arena opening", static_cast<float>(ACTION_MOVE)+5.0f), NULL)));
    triggers.push_back(new TriggerNode("arena mount",
        NextAction::array(0, new NextAction("check mount state", static_cast<float>(ACTION_INTERRUPT)+20.0f), NULL)));
    // Vanish can clear combat; recovery movement must remain available in both engines.
    triggers.push_back(new TriggerNode(
        "arena retreat",
        NextAction::array(0, new NextAction("arena retreat", static_cast<float>(ACTION_INTERRUPT) + 22.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "arena rescue cc",
        NextAction::array(0, new NextAction("arena rescue cc", static_cast<float>(ACTION_EMERGENCY) + 1.0f), NULL)));
    // 17 Nov 2026 (P19): deny an enemy resurrection (10 s Redemption) in both engines, above interrupts (79)
    // and line of sight (85), below survival (defensive/trinket/rescue control).
    triggers.push_back(new TriggerNode(
        "arena rez denial",
        NextAction::array(0, new NextAction("arena rez denial", static_cast<float>(ACTION_EMERGENCY) - 2.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena druid heal",
        NextAction::array(0, new NextAction("arena druid heal", static_cast<float>(ACTION_LIGHT_HEAL) + 15.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena mana pressure",
        NextAction::array(0, new NextAction("arena mana pressure", static_cast<float>(ACTION_DISPEL) + 4.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena rogue opener",
        NextAction::array(0, new NextAction("arena rogue opener", static_cast<float>(ACTION_DISPEL) + 6.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena healer kite",
        NextAction::array(0, new NextAction("arena healer kite", static_cast<float>(ACTION_LIGHT_HEAL) + 4.0f), NULL)));
    // Before:
    // triggers.push_back(new TriggerNode(
    //     "no possible targets",
    //     NextAction::array(0, new NextAction("arena tactics", 1.0f), NULL)));
    // Once an enemy player entered 75y sight range, "no possible targets" turned false,
    // stopping "arena tactics" while the enemy was still outside the old 40y attack range.
    triggers.push_back(new TriggerNode(
        "no possible targets",
        NextAction::array(0, new NextAction("arena tactics", 1.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "bg active",
        NextAction::array(0, new NextAction("arena tactics", static_cast<float>(ACTION_HIGH) + 2.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena focus",
        NextAction::array(0, new NextAction("attack arena kill target", static_cast<float>(ACTION_MOVE) + 3.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "enemy player near",
        NextAction::array(0, new NextAction("attack enemy player", static_cast<float>(ACTION_HIGH) + 4.0f), NULL)));
}

void ArenaStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
    triggers.push_back(new TriggerNode(
        "arena burst window",
        NextAction::array(0, new NextAction("arena burst sync", static_cast<float>(ACTION_HIGH) + 6.0f), NULL)));
    // Below emergency healing, interrupts and control; above damage rotations and routine HoTs.
    triggers.push_back(new TriggerNode(
        "arena offensive cooldown",
        NextAction::array(0, new NextAction("arena offensive cooldown", static_cast<float>(ACTION_LIGHT_HEAL) + 2.0f), NULL)));

    // Arena brain (Server_Commands/Arena_PvP_Strategy.md). Survival first,
    // then line of sight and urgent healing. Safe CC setup/relay outranks routine
    // HoT maintenance, with health/cast-safety gates in the decision itself.
    triggers.push_back(new TriggerNode(
        "arena trinket",
        NextAction::array(0, new NextAction("arena trinket", static_cast<float>(ACTION_EMERGENCY) + 3.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena defensive",
        NextAction::array(0, new NextAction("arena defensive", static_cast<float>(ACTION_EMERGENCY) + 2.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena los",
        NextAction::array(0, new NextAction("arena los", static_cast<float>(ACTION_EMERGENCY) - 5.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena interrupt",
        NextAction::array(0, new NextAction("arena interrupt", static_cast<float>(ACTION_CRITICAL_HEAL) - 1.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena peel",
        NextAction::array(0, new NextAction("arena peel", static_cast<float>(ACTION_INTERRUPT) + 26.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena cc",
        NextAction::array(0, new NextAction("arena cc", static_cast<float>(ACTION_MEDIUM_HEAL) + 6.0f), NULL)));
    // 19 Oct 2026 (second review): warlock DoTs/filler on its own target above generic flee/reach
    // (30) and the class rotation; Arms Mortal Strike above Heroic Strike/Execute, below reach melee.
    triggers.push_back(new TriggerNode(
        "arena ranged pressure",
        NextAction::array(0, new NextAction("arena ranged pressure", static_cast<float>(ACTION_MOVE) + 2.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "arena melee pressure",
        NextAction::array(0, new NextAction("arena melee pressure", static_cast<float>(ACTION_HIGH) + 3.0f), NULL)));
    // 19 Oct 2026 (fourth review): kill an enemy Grounding Totem before spending control/damage into it.
    triggers.push_back(new TriggerNode(
        "arena totem kill",
        NextAction::array(0, new NextAction("arena totem kill", static_cast<float>(ACTION_CRITICAL_HEAL) - 2.0f), NULL)));
    // AzerothCore patch 0005 anti-tunnel leash: above the chase/rotation, below peels and interrupts.
    triggers.push_back(new TriggerNode(
        "arena leash",
        NextAction::array(0, new NextAction("arena leash", static_cast<float>(ACTION_INTERRUPT) + 20.0f), NULL)));
}

void ArenaStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new ArenaBrainGateMultiplier(ai));
}

void ArenaStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new ArenaBrainGateMultiplier(ai));
}
