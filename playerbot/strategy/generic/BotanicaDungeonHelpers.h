#pragma once

#include "playerbot/PlayerbotAI.h"

namespace ai
{
    namespace Botanica
    {
        enum Npcs : uint32
        {
            NPC_THORNGRIN_THE_TENDER = 17978,
            NPC_WARP_SPLINTER = 17977,
            NPC_WARP_SPLINTER_TREANT = 19949
        };
        enum Spells : uint32
        {
            SPELL_HELLFIRE_NORMAL = 34659,
            SPELL_HELLFIRE_HEROIC = 39131,
            SPELL_HELLFIRE_HEROIC_DAMAGE = 39132
        };

        static constexpr uint32 MAP_BOTANICA = 553;
        static constexpr float HELLFIRE_DANGER_DISTANCE = 20.0f;
        static constexpr float HELLFIRE_SAFE_DISTANCE = 24.0f;

        // Warp Splinter positional mechanic: healers and ranged DPS must stay at
        // least 30 yards away. The reposition destination is 4 yards beyond the
        // threshold so the trigger naturally deactivates once the bot crosses 30
        // yards, giving a built-in hysteresis band against jitter at the edge.
        static constexpr float WARP_SPLINTER_MIN_DISTANCE = 30.0f;
        static constexpr float WARP_SPLINTER_SAFE_DISTANCE = 34.0f;
        static constexpr float WARP_SPLINTER_BOSS_SEARCH_RANGE = 45.0f;
        static constexpr float WARP_SPLINTER_TREANT_SEARCH_RANGE = 120.0f;

        Unit* FindThorngrin(PlayerbotAI* ai, float range = 120.0f);
        bool IsCastingHellfire(Unit* thorngrin);
        Unit* FindWarpSplinter(PlayerbotAI* ai, float range = WARP_SPLINTER_BOSS_SEARCH_RANGE);
        Unit* FindTreant(PlayerbotAI* ai, float range = WARP_SPLINTER_TREANT_SEARCH_RANGE);
        bool IsHealerOrRanged(PlayerbotAI* ai);
        bool IsDps(PlayerbotAI* ai);
    }
}
