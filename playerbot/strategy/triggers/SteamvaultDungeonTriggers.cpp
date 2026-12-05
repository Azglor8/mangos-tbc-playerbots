#include "playerbot/playerbot.h"
#include "SteamvaultDungeonTriggers.h"
#include "playerbot/strategy/generic/SteamvaultDungeonHelpers.h"
#include "Entities/DynamicObject.h"

using namespace ai;
using namespace ai::Steamvault;

SteamvaultEnterDungeonTrigger::SteamvaultEnterDungeonTrigger(PlayerbotAI* ai)
    : EnterDungeonTrigger(ai, "enter steamvault", "steamvault", MAP_STEAMVAULT) {}

SteamvaultLeaveDungeonTrigger::SteamvaultLeaveDungeonTrigger(PlayerbotAI* ai)
    : LeaveDungeonTrigger(ai, "leave steamvault", "steamvault", MAP_STEAMVAULT) {}

ThespiaLightningCloudTrigger::ThespiaLightningCloudTrigger(PlayerbotAI* ai)
    : Trigger(ai, "thespia lightning cloud", 1) {}

bool ThespiaLightningCloudTrigger::IsActive()
{
    DynamicObject* cloud = FindLightningCloud(ai);
    return cloud && bot->GetDistance(cloud) < LIGHTNING_CLOUD_DANGER_DISTANCE;
}

MekgineerSteamriggerStartFightTrigger::MekgineerSteamriggerStartFightTrigger(PlayerbotAI* ai)
    : StartBossFightTrigger(ai, "start mekgineer steamrigger fight", "mekgineer steamrigger", NPC_MEKGINEER_STEAMRIGGER) {}

MekgineerSteamriggerEndFightTrigger::MekgineerSteamriggerEndFightTrigger(PlayerbotAI* ai)
    : EndBossFightTrigger(ai, "end mekgineer steamrigger fight", "mekgineer steamrigger", NPC_MEKGINEER_STEAMRIGGER) {}

SteamriggerMechanicPriorityTrigger::SteamriggerMechanicPriorityTrigger(PlayerbotAI* ai)
    : Trigger(ai, "steamrigger mechanic priority", 1) {}

bool SteamriggerMechanicPriorityTrigger::IsActive()
{
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && !PlayerbotAI::IsTank(bot) &&
           !PlayerbotAI::IsHeal(bot) && FindCreature(ai, NPC_STEAMRIGGER_MECHANIC);
}

bool SteamriggerFocusTargetTrigger::IsActive()
{
    Unit* target = GetSteamriggerFocusTarget(ai);
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && target && AI_VALUE(Unit*, "current target") != target;
}

SteamriggerTankBossTrigger::SteamriggerTankBossTrigger(PlayerbotAI* ai)
    : Trigger(ai, "steamrigger tank boss", 1) {}

bool SteamriggerTankBossTrigger::IsActive()
{
    Unit* boss = FindCreature(ai, NPC_MEKGINEER_STEAMRIGGER);
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && PlayerbotAI::IsTank(bot) && boss &&
           AI_VALUE(Unit*, "current target") != boss;
}

WarlordKalithreshStartFightTrigger::WarlordKalithreshStartFightTrigger(PlayerbotAI* ai)
    : StartBossFightTrigger(ai, "start warlord kalithresh fight", "warlord kalithresh", NPC_WARLORD_KALITHRESH) {}

WarlordKalithreshEndFightTrigger::WarlordKalithreshEndFightTrigger(PlayerbotAI* ai)
    : EndBossFightTrigger(ai, "end warlord kalithresh fight", "warlord kalithresh", NPC_WARLORD_KALITHRESH) {}

KalithreshActiveDistillerTrigger::KalithreshActiveDistillerTrigger(PlayerbotAI* ai)
    : Trigger(ai, "kalithresh active distiller", 1) {}

bool KalithreshActiveDistillerTrigger::IsActive()
{
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && !PlayerbotAI::IsTank(bot) &&
           !PlayerbotAI::IsHeal(bot) && FindActiveDistiller(ai);
}

KalithreshSpellReflectionTrigger::KalithreshSpellReflectionTrigger(PlayerbotAI* ai)
    : Trigger(ai, "kalithresh spell reflection", 1) {}

bool KalithreshSpellReflectionTrigger::IsActive()
{
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && IsKalithreshReflecting(ai);
}

KalithreshTankBossTrigger::KalithreshTankBossTrigger(PlayerbotAI* ai)
    : Trigger(ai, "kalithresh tank boss", 1) {}

bool KalithreshTankBossTrigger::IsActive()
{
    Unit* boss = FindCreature(ai, NPC_WARLORD_KALITHRESH);
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && PlayerbotAI::IsTank(bot) && boss &&
           AI_VALUE(Unit*, "current target") != boss;
}
