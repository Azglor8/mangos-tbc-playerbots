
#include "playerbot/playerbot.h"
#include "DpsTargetValue.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/OldHillsbradDungeonHelpers.h"
#include "playerbot/strategy/generic/ThreatStrategy.h"
#include "LeastHpTargetValue.h"
#include "playerbot/strategy/generic/KarazhanDungeonHelpers.h"
#include "playerbot/strategy/generic/MagtheridonDungeonHelpers.h"
#include "playerbot/strategy/generic/OutlandWorldBossHelpers.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "playerbot/strategy/generic/TempestKeepHelpers.h"
#include "playerbot/strategy/generic/TempestKeepTrashStrategy.h"
#include "playerbot/strategy/generic/TidewalkerTrash.h"

using namespace ai;


Unit* DpsTargetValue::Calculate()
{
    // Reason trace (23 Oct): names the branch that chose the target so an
    // off-skull pick can be explained from the log (.bottrace reasons on).
    auto chose = [this](Unit* unit, char const* branch) -> Unit*
    {
        GroupBotTrace::LogReason(ai, "dps_target", branch, unit);
        return unit;
    };

    if (Karazhan::GetNetherspiteEncounter(ai).active) return chose(Karazhan::GetNetherspiteTarget(ai), "netherspite_encounter");
    if (Karazhan::GetAttumenEncounter(ai).active) return chose(Karazhan::GetAttumenTarget(ai), "attumen_encounter");
    if (Karazhan::GetAranEncounter(ai).active) return chose(Karazhan::GetAranTarget(ai), "aran_encounter");
    if (Karazhan::GetIllhoofEncounter(ai).active) return chose(Karazhan::GetIllhoofTarget(ai), "illhoof_encounter");
    if (Karazhan::GetCuratorEncounter(ai).active) return chose(Karazhan::GetCuratorTarget(ai), "curator_encounter");
    if (Karazhan::GetMaidenEncounter(ai).active) return chose(Karazhan::GetMaidenTarget(ai), "maiden_encounter");
    if (Karazhan::GetNightbaneEncounter(ai).active) return chose(Karazhan::GetNightbaneTarget(ai), "nightbane_encounter");
    if (OutlandWorldBoss::GetWorldBossEncounter(ai).active) return chose(OutlandWorldBoss::GetWorldBossTarget(ai), "world_boss_encounter");
    // Serpentshrine Cavern encounters (Hydross, The Lurker Below) own their targets.
    if (Unit* ssc = nullptr; Serpentshrine::EncounterTarget(ai, ssc)) return chose(ssc, "serpentshrine_encounter");
    if (Unit* eye = nullptr; TempestKeep::EncounterTarget(ai, eye)) return chose(eye, "tempest_keep_encounter");
    if (Unit* encounter = OldHillsbrad::FindSkarlocFocusTarget(ai))
        return chose(encounter, "skarloc_focus");
    // Magtheridon channeler phase: one raid-wide kill target (skull, else the
    // lowest-health channeler) so Dark Mending windows stay short (17 Oct).
    if (Unit* focus = Magtheridon::MagKillTarget(ai))
        return chose(focus, "magtheridon_kill_target");

    if (Unit* commanded = GetCommandedAttackTarget(ai))
        return chose(commanded, "commanded");

    Unit* rti = RtiTargetValue::Calculate();
    if (rti) return chose(rti, "rti_marked");

    if (Unit* tkTrash = TempestKeepTrash::SelectTrashPriorityTarget(ai, false))
        return chose(tkTrash, "tk_trash_priority");

    // 2026-11-27: Coilfang Shatterer packs: Priestesses first, then the rest.
    if (Unit* shatterPack = Serpentshrine::SelectShattererPackTarget(ai))
        return chose(shatterPack, "ssc_shatterer_pack");

    // 2026-11-29: Tidewalker murloc packs: Depth-Seers, loose Warriors, Hydromancers, ...
    if (Unit* tidewalker = TidewalkerTrash::SelectKillTarget(ai))
        return chose(tidewalker, "ssc_tidewalker_pack");

    if (ThreatStrategy::CombatThreatCap(ai))
    {
        if (Unit* threatSafe = ThreatStrategy::FindThreatSafeTarget(ai))
            return chose(threatSafe, "threat_safe");
    }

    FindLeastHpTargetStrategy strategy(ai);
    return chose(TargetValue::FindTarget(&strategy), "least_hp_fallback");
}

class FindMaxHpTargetStrategy : public FindNonCcTargetStrategy
{
public:
    FindMaxHpTargetStrategy(PlayerbotAI* ai) : FindNonCcTargetStrategy(ai)
    {
        maxHealth = 0;
    }

public:
    virtual void CheckAttacker(Unit* attacker, ThreatManager* threatManager) override
    {
        // Before: AoE target selection could choose a group-assigned CC target.
        // if (!result || result->GetHealth() < attacker->GetHealth())

        // After: share the same group-wide CC protection as normal DPS assist.
        if (IsCcTarget(attacker))
            return;

        Group* group = ai->GetBot()->GetGroup();
        if (group)
        {
            uint64 guid = group->GetTargetIcon(4);
            if (guid && attacker->GetObjectGuid() == ObjectGuid(guid))
                return;
        }
        if (!result || result->GetHealth() < attacker->GetHealth())
            result = attacker;
    }

protected:
    float maxHealth;
};

Unit* DpsAoeTargetValue::Calculate()
{
    if (Karazhan::GetAttumenEncounter(ai).active) return Karazhan::GetAttumenTarget(ai);
    if (Karazhan::GetMaidenEncounter(ai).active) return Karazhan::GetMaidenTarget(ai);
    if (Karazhan::GetNightbaneEncounter(ai).active) return Karazhan::GetNightbaneTarget(ai);
    if (OutlandWorldBoss::GetWorldBossEncounter(ai).active) return OutlandWorldBoss::GetWorldBossTarget(ai);
    if (Unit* ssc = nullptr; Serpentshrine::EncounterTarget(ai, ssc)) return ssc;
    if (Unit* eye = nullptr; TempestKeep::EncounterTarget(ai, eye)) return eye;
    if (Unit* commanded = GetCommandedAttackTarget(ai))
        return commanded;

    Unit* rti = RtiTargetValue::Calculate();
    if (rti) return rti;

    if (Unit* tkTrashAoe = TempestKeepTrash::SelectTrashPriorityTarget(ai, true))
        return tkTrashAoe;

    // 2026-11-27: Coilfang Shatterer packs are single-target (no AoE anchor).
    if (Unit* shatterPack = Serpentshrine::SelectShattererPackTarget(ai))
        return shatterPack;

    if (ThreatStrategy::CombatThreatCap(ai))
    {
        if (Unit* threatSafe = ThreatStrategy::FindThreatSafeTarget(ai))
            return threatSafe;
    }

    FindMaxHpTargetStrategy strategy(ai);
    return TargetValue::FindTarget(&strategy);
}
