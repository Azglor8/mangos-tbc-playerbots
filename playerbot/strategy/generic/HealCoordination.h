#pragma once

#include "HealCoordinationPolicy.h"
#include <vector>

class Unit;
class Player;
class PlayerbotAI;
struct SpellEntry;

namespace ai
{
    // Multi-healer cast awareness (7 Nov 2026). Every bot healer can see what
    // every group member (bots and real players) is casting right now. Before a
    // bot starts a single-target direct heal it sums the heals other group
    // members are already casting on that target; if they cover what is missing
    // plus the melee damage expected before they land, the extra heal is skipped
    // and the healer picks another target. Pure rules: HealCoordinationPolicy.h.
    // Config: AiPlayerbot.HealCoordination.* (aiplayerbot.conf).
    namespace HealCoordination
    {
        struct Incoming
        {
            float amount = 0;        // estimated healing of the heals in flight
            unsigned casts = 0;      // how many heals are being cast on the target
            Unit* firstCaster = nullptr;
            unsigned firstSpell = 0;
        };

        // Coordination is on for this bot (config, grouped, not an arena unless enabled).
        bool Enabled(PlayerbotAI* ai);
        // PvE raid triage. World raids use the same coordination as instance raids.
        bool UsesRaidTriage(PlayerbotAI* ai);
        bool ReadyRaidHealer(Player* healer, Player* bot);
        bool InHealReach(Player* healer, Unit* target);
        Unit* SelectRaidTarget(PlayerbotAI* ai, std::vector<Unit*> const& orderedTargets);
        // A single-target spell with a direct SPELL_EFFECT_HEAL (not HoT-only, AoE or chain).
        bool IsCoordinatedHeal(SpellEntry const* spell);
        // Heals other group members (never this bot) are casting on target right now.
        Incoming IncomingHeals(PlayerbotAI* ai, Unit* target, unsigned beforeMs = 0);
        // A boss strategy assigned this healer to this target; never deduplicated.
        bool EncounterOwned(PlayerbotAI* ai, Unit* target);
        // Rule evaluation for target (spell independent).
        HealCoordinationPolicy::Verdict Evaluate(PlayerbotAI* ai, Unit* target, Incoming* outIncoming = nullptr,
                                                unsigned beforeMs = 0);
        // Heal-target selection: others' heals already cover this target.
        bool TargetCovered(PlayerbotAI* ai, Unit* target);
        // Cast gate: false when this heal on target would duplicate heals already
        // being cast by other healers. Logs heal_coordination reasons when blocking.
        bool AllowsHeal(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
        // 2026-12-02: raid combat, a non-tank at/above TopUpPct that nothing damages
        // (HealCoordinationPolicy::IdleTopUp). Heal-target selection skips it.
        bool IsIdleTopUp(PlayerbotAI* ai, Unit* target);
        // 2026-12-04: raid combat, a pet at/above PET_RAID_HEAL_PCT is left to its owner
        // (HealCoordinationPolicy::PetHealAllowed). Heal-target selection and the cast gate skip it.
        bool PetHealWithheld(PlayerbotAI* ai, Unit* target);
    }
}
