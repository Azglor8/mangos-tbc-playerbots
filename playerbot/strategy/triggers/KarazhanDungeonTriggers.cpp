
#include "playerbot/playerbot.h"
#include "KarazhanDungeonTriggers.h"
#include "playerbot/strategy/generic/KarazhanDungeonHelpers.h"
#include "GenericTriggers.h"
#include "playerbot/GroupBotTrace.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

bool SpellfilcherPositionTrigger::IsActive()
{
    return Karazhan::SpellfilcherNeedsPosition(ai);
}

bool OperaSpotlightPositionTrigger::IsActive()
{
    return Karazhan::OperaSpotlightNeedsPosition(ai);
}

bool WatchmanMoveTrigger::IsActive()
{
    return Karazhan::WatchmanNeedsMove(ai, move);
}

bool WatchmanTankTrigger::IsActive()
{
    return Karazhan::WatchmanNeedsTankAction(ai);
}

bool FleshbeastTankTrigger::IsActive()
{
    return Karazhan::FleshbeastNeedsTankAction(ai);
}

bool FleshbeastMoveTrigger::IsActive()
{
    return Karazhan::FleshbeastNeedsMove(ai, urgentOnly);
}

bool FleshbeastHealTrigger::IsActive()
{
    return Karazhan::GetFleshbeastHealTarget(ai, bot->IsInCombat()) != nullptr;
}

bool FleshbeastDefensiveTrigger::IsActive()
{
    return !Karazhan::GetFleshbeastDefensiveSpell(ai).empty();
}

bool PrinceMalchezaarStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("prince malchezaar", BotState::BOT_STATE_COMBAT) && Karazhan::GetPrinceEncounter(ai).active;
}
bool PrinceMalchezaarEndFightTrigger::IsActive()
{
    return ai->HasStrategy("prince malchezaar", BotState::BOT_STATE_COMBAT) && !Karazhan::GetPrinceEncounter(ai).active;
}
bool PrinceMoveTrigger::IsActive() { return Karazhan::PrinceNeedsPosition(ai); }
bool PrinceCoordinateTrigger::IsActive() { return Karazhan::GetPrinceEncounter(ai).active; }
bool PrinceSupportTrigger::IsActive() { return Karazhan::GetPrinceEncounter(ai).active; }

bool AranStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("aran", BotState::BOT_STATE_COMBAT) && Karazhan::GetAranEncounter(ai).active;
}
bool AranEndFightTrigger::IsActive() { return !bot->IsAlive() || !Karazhan::GetAranEncounter(ai).active; }
bool AranMechanicTrigger::IsActive() { return Karazhan::GetAranEncounter(ai).active; }

bool IllhoofStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("ilhoof", BotState::BOT_STATE_COMBAT) && Karazhan::GetIllhoofEncounter(ai).active;
}
bool IllhoofEndFightTrigger::IsActive() { return !bot->IsAlive() || !Karazhan::GetIllhoofEncounter(ai).active; }
bool IllhoofCoordinateTrigger::IsActive() { return Karazhan::GetIllhoofEncounter(ai).active; }

bool MaidenStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("maiden", BotState::BOT_STATE_COMBAT) && Karazhan::GetMaidenEncounter(ai).active;
}
bool MaidenEndFightTrigger::IsActive() { return !Karazhan::GetMaidenEncounter(ai).active; }
bool MaidenCoordinateTrigger::IsActive() { return Karazhan::GetMaidenEncounter(ai).active; }
bool MaidenPositionTrigger::IsActive() { return Karazhan::MaidenNeedsPosition(ai); }
bool MaidenDispelTrigger::IsActive() { return Karazhan::GetMaidenDispelTarget(ai) != nullptr; }

bool NightbaneStartFightTrigger::IsActive()
{
    // Also during the intro flight: the tank stages and shifts before the landing (2026-10-23).
    return !ai->HasStrategy("nightbane", BotState::BOT_STATE_COMBAT) &&
        (Karazhan::GetNightbaneEncounter(ai).active || Karazhan::GetNightbaneIntroBoss(ai));
}
bool NightbaneEndFightTrigger::IsActive() { return !Karazhan::GetNightbaneEncounter(ai).active && !Karazhan::GetNightbaneIntroBoss(ai); }
bool NightbaneIntroTankFormTrigger::IsActive() { return Karazhan::NightbaneIntroNeedsTankForm(ai); }
bool NightbaneCoordinateTrigger::IsActive() { return Karazhan::GetNightbaneEncounter(ai).active; }
bool NightbaneEscapeTrigger::IsActive() { return Karazhan::NightbaneEscaping(ai); }
bool NightbanePositionTrigger::IsActive() { return Karazhan::NightbaneNeedsPosition(ai); }
bool NightbaneDispelTrigger::IsActive() { return Karazhan::GetNightbaneDispelTarget(ai) != nullptr; }
bool NightbaneFearCounterTrigger::IsActive() { return Karazhan::GetNightbaneFearCounterTarget(ai) != nullptr; }

bool CuratorStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("curator", BotState::BOT_STATE_COMBAT) && Karazhan::GetCuratorEncounter(ai).active;
}
bool CuratorEndFightTrigger::IsActive() { return !Karazhan::GetCuratorEncounter(ai).active; }
bool CuratorCoordinateTrigger::IsActive() { return Karazhan::GetCuratorEncounter(ai).active; }
bool CuratorSpreadTrigger::IsActive() { return Karazhan::CuratorNeedsPosition(ai); }
bool CuratorTankThreatTrigger::IsActive()
{
    auto const fight = Karazhan::GetCuratorEncounter(ai);
    return fight.active && AI_VALUE(Unit*, "current target") == fight.boss &&
        bot->CanReachWithMeleeAttack(fight.boss) && Karazhan::CuratorTankNeedsThreat(ai, fight);
}
bool CuratorBurstTrigger::IsActive()
{
    auto const fight = Karazhan::GetCuratorEncounter(ai);
    Player* mainTank = Karazhan::GetAttumenMainTank(ai);
    // Evocation keeps no reliable victim; a healer shaman may still Bloodlust.
    return fight.active && !fight.flare && (fight.evocation || fight.enraged) && mainTank &&
        (fight.evocation || fight.boss->GetVictim() == mainTank) &&
        (PlayerbotAI::IsHeal(bot) || Karazhan::CuratorAllowsAttack(ai, fight.boss));
}
bool CuratorMageDamageTrigger::IsActive()
{
    auto const fight = Karazhan::GetCuratorEncounter(ai);
    return bot->getClass() == CLASS_MAGE && fight.active && Karazhan::GetCuratorTarget(ai) == fight.boss &&
        Karazhan::CuratorAllowsAttack(ai, fight.boss);
}
bool CuratorBoltSupportTrigger::IsActive()
{
    Player* tank = Karazhan::GetAttumenOffTank(ai);
    return Karazhan::GetCuratorEncounter(ai).active && PlayerbotAI::IsHeal(bot) && tank && tank->GetHealthPercent() < 80.0f;
}

bool AttumenStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("attumen", BotState::BOT_STATE_COMBAT) && Karazhan::GetAttumenEncounter(ai).active;
}
bool AttumenEndFightTrigger::IsActive()
{
    return !Karazhan::GetAttumenEncounter(ai).active;
}
bool AttumenCoordinateTrigger::IsActive() { return Karazhan::GetAttumenEncounter(ai).active; }
bool AttumenPositionTrigger::IsActive() { return Karazhan::AttumenNeedsPosition(ai); }
bool AttumenDecurseTrigger::IsActive() { return Karazhan::GetAttumenCurseTarget(ai) != nullptr; }
bool AttumenDisarmTrigger::IsActive()
{
    auto fight = Karazhan::GetAttumenEncounter(ai);
    Unit* target = Karazhan::GetAttumenTarget(ai);
    return fight.active && bot == Karazhan::GetAttumenMainTank(ai) && bot->getClass() == CLASS_WARRIOR &&
        target && (target == fight.rider || target == fight.mounted) && !target->HasAura(676) && ai->CanCastSpell(676u, target, 0);
}

bool NetherspiteStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("netherspite", BotState::BOT_STATE_COMBAT) && Karazhan::GetNetherspiteEncounter(ai).active;
}
bool NetherspiteEndFightTrigger::IsActive()
{
    return ai->HasStrategy("netherspite", BotState::BOT_STATE_COMBAT) && !Karazhan::GetNetherspiteEncounter(ai).active;
}
bool NetherspiteMoveTrigger::IsActive() { return Karazhan::NetherspiteNeedsPosition(ai); }
bool NetherspiteCoordinateTrigger::IsActive() { return Karazhan::GetNetherspiteEncounter(ai).active; }
bool NetherspiteMageDamageTrigger::IsActive()
{
    auto fight = Karazhan::GetNetherspiteEncounter(ai);
    if (bot->getClass() != CLASS_MAGE || !fight.active) return false;
    bool position = Karazhan::NetherspiteCanCastFromHere(ai);
    bool attack = Karazhan::NetherspiteAllowsAttack(ai, fight.boss);
    bool focus = AI_VALUE(Unit*, "current target") == fight.boss;
    std::ostringstream gate;
    gate << "reason=" << (!position ? "position_blocked" : !attack ? "red_control_missing" : !focus ? "focus_missing" : "damage_ready")
        << ";position_ready=" << position << ";attack_ready=" << attack << ";focus_ready=" << focus;
    GroupBotTrace::LogCcGate(ai, "netherspite_mage_damage", gate.str());
    return position && attack && focus;
}

bool ManaWarpLowHealthTrigger::IsActive()
{
    Unit* warp = Karazhan::FindExplodingManaWarp(ai);
    return warp != nullptr;
}
