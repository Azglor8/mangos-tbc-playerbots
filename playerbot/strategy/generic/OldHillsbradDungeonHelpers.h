#pragma once

#include "playerbot/PlayerbotAI.h"

class DynamicObject;

namespace ai
{
    namespace OldHillsbrad
    {
        enum Npcs : uint32
        {
            NPC_CAPTAIN_SKARLOC = 17862,
            NPC_CAPTAIN_SKARLOC_HEROIC = 20521
        };

        enum Spells : uint32
        {
            // Heroic-only ground AoE (creature_spell_list 2052101, position 5:
            // initial 3-9s, repeat 11-13s). Normal list 1786201 has no entry.
            SPELL_SKARLOC_CONSECRATION = 38385,
            // Hammer of Justice on current victim (creature_spell_list position 2:
            // repeat 10-13s, stun duration 6s, magic dispel type).
            SPELL_SKARLOC_HAMMER_OF_JUSTICE = 13005
        };

        static constexpr uint32 MAP_OLD_HILLSBRAD = 560;
        // Verified live SpellRadius.dbc: index 13 is 10 yards.
        // Consecration hazard zone is 11.0f (1-yard boundary margin).
        static constexpr float CONSECRATION_DANGER_DISTANCE = 11.0f;
        // Safe reposition distance for DPS / ranged just outside the field.
        static constexpr float CONSECRATION_SAFE_DISTANCE = 14.0f;
        // Tank reposition distance: 13.0f (3y outside the 10y field).
        // Keeps the boss within melee/taunt reach and preserves healer LoS.
        static constexpr float CONSECRATION_TANK_DISTANCE = 13.0f;
        static constexpr float SKARLOC_SEARCH_RANGE = 120.0f;
        static constexpr float CONSECRATION_SEARCH_RANGE = 100.0f;

        Unit* FindSkarloc(PlayerbotAI* ai, float range = SKARLOC_SEARCH_RANGE);
        DynamicObject* FindConsecration(PlayerbotAI* ai, float range = CONSECRATION_SEARCH_RANGE);
        bool IsCastingConsecration(Unit* skarloc);
        // All roles evacuate; tank and DPS share add-first target selection.
        Unit* FindSkarlocFocusTarget(PlayerbotAI* ai);
        Unit* FindHealerAttacker(PlayerbotAI* ai);
        Player* FindEncounterTank(PlayerbotAI* ai);
        bool ShouldHoldDps(PlayerbotAI* ai);
        // Shared danger predicate so trigger, action and multiplier agree:
        // inside a live consecration field, or inside the cast footprint.
        bool IsInConsecrationDanger(PlayerbotAI* ai, Unit* skarloc);
        bool IsConsecrationPositionUnsafe(PlayerbotAI* ai, float x, float y);
        std::string SkarlocTaunt(Player* bot);
        std::string SkarlocDispelSpell(Player* bot);
        Unit* FindHammerOfJusticeTarget(PlayerbotAI* ai);
        void TraceMovementGate(PlayerbotAI* ai, std::string const& action, Unit* target,
            char const* phase, char const* reason, float range = -1.0f, float chaseDistance = -1.0f);
    }
}
