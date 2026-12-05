#include "playerbot/playerbot.h"
#include "MogorDungeonTriggers.h"
#include "playerbot/strategy/generic/MogorDungeonHelpers.h"

using namespace ai;
using namespace ai::Mogor;

MogorStartFightTrigger::MogorStartFightTrigger(PlayerbotAI* ai)
    : Trigger(ai, "start mogor fight", 1) {}

bool MogorStartFightTrigger::IsActive()
{
    if (ai->HasStrategy("mogor", BotState::BOT_STATE_COMBAT) ||
        !bot->IsInWorld() || bot->IsBeingTeleported())
    {
        return false;
    }

    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;

    Unit* mogor = FindCreature(ai, NPC_MOGOR);
    if (!mogor)
        return false;

    sLog.outString("[MogorAI] bot=%s event=encounter_detected map=%u zone=%u mogor_guid=%u",
        bot->GetName(), bot->GetMapId(), bot->GetZoneId(), mogor->GetObjectGuid().GetCounter());
    return true;
}

MogorEndFightTrigger::MogorEndFightTrigger(PlayerbotAI* ai)
    : Trigger(ai, "end mogor fight", 5) {}

bool MogorEndFightTrigger::IsActive()
{
    if (!ai->HasStrategy("mogor", BotState::BOT_STATE_COMBAT))
        return false;

    // The fight is over once the bot is no longer in combat.
    return !ai->IsStateActive(BotState::BOT_STATE_COMBAT);
}

MogorChainLightningTrigger::MogorChainLightningTrigger(PlayerbotAI* ai)
    : Trigger(ai, "mogor chain lightning", 1) {}

bool MogorChainLightningTrigger::IsActive()
{
    Unit* mogor = FindCreature(ai, NPC_MOGOR);
    if (!mogor)
        return false;

    Spell* chainSpell = mogor->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    if (!chainSpell || chainSpell->m_spellInfo->Id != SPELL_MOGOR_CHAIN_LIGHTNING)
        return false;

    Unit* chainTarget = chainSpell->m_targets.getUnitTarget();
    if (!chainTarget)
    {
        sLog.outString("[MogorAI] bot=%s event=chain_detected spell=%u result=target_missing",
            bot->GetName(), SPELL_MOGOR_CHAIN_LIGHTNING);
        return false;
    }

    // The primary target holds position. Every other bot inside jump range moves
    // away from that target, including healers whose normal strategy is follow.
    if (chainTarget->GetObjectGuid() == bot->GetObjectGuid())
    {
        sLog.outString("[MogorAI] bot=%s event=chain_decision target=%s distance=0.0 result=primary_target_holds",
            bot->GetName(), chainTarget->GetName());
        return false;
    }

    float const distance = GetDistanceToChainTarget(bot, chainTarget);
    bool const mustMove = distance >= 0.0f && distance < MOGOR_CHAIN_LIGHTNING_SPREAD_RADIUS;
    sLog.outString("[MogorAI] bot=%s event=chain_decision target=%s target_guid=%u distance=%.2f threshold=%.2f result=%s",
        bot->GetName(), chainTarget->GetName(), chainTarget->GetObjectGuid().GetCounter(), distance,
        MOGOR_CHAIN_LIGHTNING_SPREAD_RADIUS, mustMove ? "move" : "safe");
    return mustMove;
}
