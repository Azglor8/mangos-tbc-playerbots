#include "playerbot/playerbot.h"
#include "BlackheartDungeonTriggers.h"
#include "playerbot/strategy/generic/BlackheartDungeonHelpers.h"

using namespace ai;
using namespace ai::Blackheart;

BlackheartStartFightTrigger::BlackheartStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start blackheart fight", 1) {}
bool BlackheartStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("blackheart", BotState::BOT_STATE_COMBAT) &&
        ai->IsStateActive(BotState::BOT_STATE_COMBAT) && FindBoss(ai);
}

BlackheartEndFightTrigger::BlackheartEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end blackheart fight", 3) {}
bool BlackheartEndFightTrigger::IsActive()
{
    if (HasRemovedWeapons(bot))
        return false;

    return ai->HasStrategy("blackheart", BotState::BOT_STATE_COMBAT) &&
        (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) || !FindBoss(ai));
}

BlackheartInciteChaosIncomingTrigger::BlackheartInciteChaosIncomingTrigger(PlayerbotAI* ai)
    : Trigger(ai, "blackheart incite chaos incoming", 1) {}
bool BlackheartInciteChaosIncomingTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;

    // FIX 2026-09-05 (in-game validation): the original design detected the
    // boss casting Incite Chaos (GetCurrentSpell / HasAura 33676) to strip
    // weapons during a 5s cast. Group trace from the first live encounter
    // proved that in this core the cast -> trigger spawn -> charm chain is
    // effectively instant: the boss never exposes a generic spell or the
    // 33676 aura (current_spell=0 across the whole window), so the charm
    // lands with no observable pre-cast. However the bot AI keeps ticking
    // while charmed, so the window is detected via the charm itself.
    //
    // Detection now: the bot is charmed while Blackheart is alive and in
    // range. Weapons come off one AI tick into the ~19s scripted window, so
    // the charmed bot hits the group bare-handed for all but the first
    // moments of the charm.
    // --- original code commented out, do not remove ---
    // Unit* blackheart = FindBoss(ai);
    // if (!IsInciteChaosActive(blackheart))
    //     return false;
    //
    // // Only melee bots strip weapons, and only while something is still
    // // equipped. The unequip must complete during the 5s cast before the
    // // charm (33684) takes control of the bot.
    // if (!IsMeleeClass(bot))
    //     return false;

    if (!IsMeleeClass(bot))
        return false;

    if (!bot->HasCharmer())
        return false;

    Unit* blackheart = FindBoss(ai);
    if (!blackheart)
        return false;

    bool hasWeapon = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND) ||
        bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
    return hasWeapon;
}

BlackheartInciteChaosOverTrigger::BlackheartInciteChaosOverTrigger(PlayerbotAI* ai)
    : Trigger(ai, "blackheart incite chaos over", 2) {}
bool BlackheartInciteChaosOverTrigger::IsActive()
{
    if (!bot->IsAlive() || bot->HasCharmer() || bot->IsStunned() ||
        bot->IsNonMeleeSpellCasted(false, false, false, false, false, true))
        return false;

    // While the boss is present, wait until the whole incite window is over.
    // If the boss is gone or dead the window is over by definition, so weapons
    // are restored immediately (also covers post-fight revive).
    Unit* blackheart = FindBoss(ai);
    if (blackheart && IsInciteChaosActive(blackheart))
        return false;

    return HasRemovedWeapons(bot);
}
