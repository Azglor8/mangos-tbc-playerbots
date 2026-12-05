
#include "playerbot/playerbot.h"
#include "LeastHpTargetValue.h"
#include "TargetValue.h"
#include "playerbot/strategy/generic/ArenaBrain.h"

using namespace ai;

Unit* LeastHpTargetValue::Calculate()
{
    FindLeastHpTargetStrategy strategy(ai);
    return FindTarget(&strategy);
}

namespace
{
    bool IsValidArenaEnemy(Player* bot, Player* candidate, BattleGround* bg)
    {
        return candidate && candidate != bot && candidate->IsInWorld() && candidate->IsAlive() &&
            candidate->GetMapId() == bot->GetMapId() && candidate->GetBattleGround() == bg &&
            candidate->GetBGTeam() != bot->GetBGTeam() && bot->CanAttack(candidate);
    }

    bool HasTbcArenaBurstAura(Player* player)
    {
        static uint32 const burstAuras[] =
        {
            1719,   // Recklessness
            12292,  // Death Wish
            31884,  // Avenging Wrath
            12472,  // Icy Veins
            12042,  // Arcane Power
            11129,  // Combustion
            10060,  // Power Infusion
            13750,  // Adrenaline Rush
            13877,  // Blade Flurry
            14177,  // Cold Blood
            19574,  // Bestial Wrath
            3045,   // Rapid Fire
            2825,   // Bloodlust
            32182,  // Heroism
            16166   // Elemental Mastery
        };

        for (uint32 spellId : burstAuras)
        {
            if (player->HasAura(spellId))
                return true;
        }

        return false;
    }
}

Unit* ArenaKillTargetValue::Calculate()
{
    if (!ArenaBrain::FocusEnabled() || !bot->InArena())
        return nullptr;

    BattleGround* bg = bot->GetBattleGround();
    if (!bg || bg->GetStatus() != STATUS_IN_PROGRESS)
        return nullptr;

    time_t const now = time(nullptr);

    // A real teammate calls the target simply by attacking it. Iterating the
    // battleground's guid-ordered map resolves multiple human callers in the
    // same deterministic way for every bot on the team.
    for (BattleGround::BattleGroundPlayerMap::const_iterator itr = bg->GetPlayers().begin();
         itr != bg->GetPlayers().end(); ++itr)
    {
        Player* member = sObjectMgr.GetPlayer(itr->first);
        if (!member || member->GetBGTeam() != bot->GetBGTeam())
            continue;

        PlayerbotAI* memberAI = member->GetPlayerbotAI();
        if (memberAI && !memberAI->IsRealPlayer())
            continue;

        Unit* victim = member->GetVictim();
        Player* enemy = victim && victim->IsPlayer() ? static_cast<Player*>(victim) : nullptr;
        if (!IsValidArenaEnemy(bot, enemy, bg))
            continue;

        retainedTarget = enemy->GetObjectGuid();
        retainedUntil = now + sPlayerbotAIConfig.arenaFocusTargetRetentionSeconds;
        return enemy;
    }

    // Arena brain: team-shared, plan-biased scoring with hysteresis that
    // skips immune targets and never breaks our own CC (ArenaBrain.cpp).
    if (ArenaBrain::SmartTargetingActive(ai))
        return ArenaBrain::SmartKillTarget(ai);

    // Keep the previous selection briefly to avoid switching every time two
    // enemies cross adjacent health buckets. Invalid targets fail immediately.
    if (retainedTarget && now < retainedUntil)
    {
        Player* retained = sObjectMgr.GetPlayer(retainedTarget);
        if (IsValidArenaEnemy(bot, retained, bg))
            return retained;
    }

    retainedTarget = ObjectGuid();
    retainedUntil = 0;

    Player* best = nullptr;
    uint32 bestScore = std::numeric_limits<uint32>::max();

    // BattleGroundPlayerMap is guid ordered. Healers occupy score range 0-6;
    // all other roles occupy 1000-1006. The 15% buckets damp small health
    // changes while guid order provides a stable tie-breaker.
    for (BattleGround::BattleGroundPlayerMap::const_iterator itr = bg->GetPlayers().begin();
         itr != bg->GetPlayers().end(); ++itr)
    {
        Player* enemy = sObjectMgr.GetPlayer(itr->first);
        if (!IsValidArenaEnemy(bot, enemy, bg))
            continue;

        uint32 const healthBucket = static_cast<uint32>(enemy->GetHealthPercent()) / 15;
        uint32 const score = (PlayerbotAI::IsHeal(enemy, true) ? 0 : 1000) + healthBucket;
        if (score < bestScore)
        {
            best = enemy;
            bestScore = score;
        }
    }

    if (best)
    {
        retainedTarget = best->GetObjectGuid();
        retainedUntil = now + sPlayerbotAIConfig.arenaFocusTargetRetentionSeconds;
    }

    return best;
}

bool ArenaBurstActiveValue::Calculate()
{
    // Arena brain owns burst windows (healers included) when enabled.
    if (ArenaBrain::BurstControlActive(ai))
        return ArenaBrain::BurstDesired(ai);

    if (!sPlayerbotAIConfig.arenaCoordination || !sPlayerbotAIConfig.arenaBurstSync ||
        !bot->InArena() || !bot->IsAlive())
        return false;

    BattleGround* bg = bot->GetBattleGround();
    if (!bg || bg->GetStatus() != STATUS_IN_PROGRESS)
        return false;

    for (BattleGround::BattleGroundPlayerMap::const_iterator itr = bg->GetPlayers().begin();
         itr != bg->GetPlayers().end(); ++itr)
    {
        Player* member = sObjectMgr.GetPlayer(itr->first);
        if (!member || !member->IsInWorld() || !member->IsAlive() ||
            member->GetMapId() != bot->GetMapId() || member->GetBattleGround() != bg ||
            member->GetBGTeam() != bot->GetBGTeam())
            continue;

        if (HasTbcArenaBurstAura(member))
            return true;
    }

    Unit* killTarget = AI_VALUE(Unit*, "arena kill target");
    return killTarget && killTarget->GetHealthPercent() <= sPlayerbotAIConfig.arenaBurstHealthPct;
}
