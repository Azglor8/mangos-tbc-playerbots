#include "playerbot/playerbot.h"
#include "GruulsLairDungeonTriggers.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "playerbot/strategy/generic/GruulDungeonHelpers.h"

using namespace ai;
using namespace ai::GruulsLair;

bool GruulStartFightTrigger::IsActive() { return GetGruulEncounter(ai).active && GruulGroupNeedsStrategy(ai); }
bool GruulEndFightTrigger::IsActive() { return !bot->IsAlive() || !GetGruulEncounter(ai).active; }
bool GruulActiveTrigger::IsActive() { return bot->IsAlive() && GetGruulEncounter(ai).active; }

GruulsLairEnterDungeonTrigger::GruulsLairEnterDungeonTrigger(PlayerbotAI* ai)
    : EnterDungeonTrigger(ai, "enter gruul's lair", "gruul's lair", MAP_GRUULS_LAIR) {}

GruulsLairLeaveDungeonTrigger::GruulsLairLeaveDungeonTrigger(PlayerbotAI* ai)
    : LeaveDungeonTrigger(ai, "leave gruul's lair", "gruul's lair", MAP_GRUULS_LAIR) {}

HighKingMaulgarStartFightTrigger::HighKingMaulgarStartFightTrigger(PlayerbotAI* ai)
    : Trigger(ai, "start high king maulgar fight", 1) {}

bool HighKingMaulgarStartFightTrigger::IsActive()
{
    return GetMaulgarEncounter(ai).active && MaulgarGroupNeedsStrategy(ai);
}

HighKingMaulgarEndFightTrigger::HighKingMaulgarEndFightTrigger(PlayerbotAI* ai)
    : EndBossFightTrigger(ai, "end high king maulgar fight", "high king maulgar", NPC_HIGH_KING_MAULGAR) { checkInterval=1; }

bool HighKingMaulgarEndFightTrigger::IsActive() { return !bot->IsAlive() || !GetMaulgarEncounter(ai).active; }
bool MaulgarActiveTrigger::IsActive() { return bot->IsAlive() && GetMaulgarEncounter(ai).active; }
bool MaulgarPreparationTrigger::IsActive() { return MaulgarPreparationNeeded(ai); }

HighKingMaulgarMainTankTrigger::HighKingMaulgarMainTankTrigger(PlayerbotAI* ai)
    : Trigger(ai, "high king maulgar main tank", 1) {}

bool HighKingMaulgarMainTankTrigger::IsActive()
{
    return GetTank(ai, 0) == bot && FindCreature(ai, NPC_HIGH_KING_MAULGAR);
}

HighKingMaulgarBlindeyeTankTrigger::HighKingMaulgarBlindeyeTankTrigger(PlayerbotAI* ai)
    : Trigger(ai, "high king maulgar blindeye tank", 1) {}

bool HighKingMaulgarBlindeyeTankTrigger::IsActive()
{
    return GetTank(ai, 1) == bot && FindCreature(ai, NPC_BLINDEYE_THE_SEER);
}

HighKingMaulgarOlmTankTrigger::HighKingMaulgarOlmTankTrigger(PlayerbotAI* ai)
    : Trigger(ai, "high king maulgar olm tank", 1) {}

bool HighKingMaulgarOlmTankTrigger::IsActive()
{
    return GetTank(ai, 2) == bot && FindCreature(ai, NPC_OLM_THE_SUMMONER);
}

HighKingMaulgarKroshMageTankTrigger::HighKingMaulgarKroshMageTankTrigger(PlayerbotAI* ai)
    : Trigger(ai, "high king maulgar krosh mage tank", 1) {}

bool HighKingMaulgarKroshMageTankTrigger::IsActive()
{
    return GetKroshMageTank(ai) == bot && FindCreature(ai, NPC_KROSH_FIREHAND);
}

HighKingMaulgarKigglerMoonkinTankTrigger::HighKingMaulgarKigglerMoonkinTankTrigger(PlayerbotAI* ai)
    : Trigger(ai, "high king maulgar kiggler moonkin tank", 1) {}

bool HighKingMaulgarKigglerMoonkinTankTrigger::IsActive()
{
    return GetKigglerMoonkinTank(ai) == bot && FindCreature(ai, NPC_KIGGLER_THE_CRAZED);
}

HighKingMaulgarDpsPriorityTrigger::HighKingMaulgarDpsPriorityTrigger(PlayerbotAI* ai)
    : Trigger(ai, "high king maulgar dps priority", 1) {}

bool HighKingMaulgarDpsPriorityTrigger::IsActive()
{
    return !PlayerbotAI::IsHeal(bot) && !IsAssignedCouncilSpecialist(ai, bot) &&
           FindCreature(ai, NPC_HIGH_KING_MAULGAR);
}

HighKingMaulgarWhirlwindTrigger::HighKingMaulgarWhirlwindTrigger(PlayerbotAI* ai)
    : Trigger(ai, "high king maulgar whirlwind", 1) {}

bool HighKingMaulgarWhirlwindTrigger::IsActive()
{
    Unit* maulgar = FindCreature(ai, NPC_HIGH_KING_MAULGAR);
    return maulgar && maulgar->HasAura(SPELL_MAULGAR_WHIRLWIND) && GetTank(ai, 0) != bot &&
           bot->GetDistance(maulgar, true, DIST_CALC_COMBAT_REACH) < 10.0f;
}

HighKingMaulgarKroshDangerTrigger::HighKingMaulgarKroshDangerTrigger(PlayerbotAI* ai)
    : Trigger(ai, "high king maulgar krosh danger", 1) {}

bool HighKingMaulgarKroshDangerTrigger::IsActive()
{
    Unit* krosh = FindCreature(ai, NPC_KROSH_FIREHAND);
    return krosh && GetKroshMageTank(ai) != bot && GetTank(ai, 0) != bot &&
           GetTank(ai, 1) != bot && GetTank(ai, 2) != bot &&
           bot->GetDistance(krosh, true, DIST_CALC_COMBAT_REACH) < 20.0f;
}

HighKingMaulgarFelStalkerTrigger::HighKingMaulgarFelStalkerTrigger(PlayerbotAI* ai)
    : Trigger(ai, "high king maulgar fel stalker", 2) {}

bool HighKingMaulgarFelStalkerTrigger::IsActive()
{
    return bot->getClass() == CLASS_WARLOCK && FindCreature(ai, NPC_WILD_FEL_STALKER, 60.0f);
}
