#pragma once

#include "playerbot/PlayerbotAI.h"

namespace ai
{
    namespace Mogor
    {
        enum Npcs : uint32
        {
            NPC_MOGOR = 18069
        };

        enum Spells : uint32
        {
            SPELL_MOGOR_CHAIN_LIGHTNING = 16033
        };

        // Keep bots outside the Chain Lightning jump radius around its primary target.
        // The extra margin prevents a following healer immediately drifting back into range.
        static constexpr float MOGOR_CHAIN_LIGHTNING_SPREAD_RADIUS = 15.0f;

        static constexpr float MOGOR_CHAIN_LIGHTNING_SAFE_DISTANCE = 18.0f;

        Unit* FindCreature(PlayerbotAI* ai, uint32 entry, float range = 200.0f);

        // Returns the primary target of Mogor's Chain Lightning cast, or nullptr if he is
        // not currently casting it. Uses the spell's stored cast target (not proximity).
        Unit* GetChainLightningTarget(Unit* mogor);

        // Returns the 2D distance from a bot to the current primary Chain Lightning target.
        // Returns -1 when either unit is invalid or on a different map.
        float GetDistanceToChainTarget(Player* bot, Unit* chainTarget);
    }
}
