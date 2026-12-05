#pragma once

#include "playerbot/PlayerbotAI.h"

class DynamicObject;

namespace ai
{
    namespace Steamvault
    {
        enum Npcs : uint32
        {
            NPC_HYDROMANCER_THESPIA = 17797,
            NPC_MEKGINEER_STEAMRIGGER = 17796,
            NPC_WARLORD_KALITHRESH = 17798,
            NPC_STEAMRIGGER_MECHANIC = 17951,
            NPC_NAGA_DISTILLER = 17954
        };

        enum Spells : uint32
        {
            SPELL_THESPIA_LIGHTNING_CLOUD = 25033,
            SPELL_KALITHRESH_REFLECTION = 31534
        };

        static constexpr uint32 MAP_STEAMVAULT = 545;
        static constexpr float LIGHTNING_CLOUD_DANGER_DISTANCE = 11.5f;
        static constexpr float LIGHTNING_CLOUD_SAFE_DISTANCE = 14.0f;

        Unit* FindCreature(PlayerbotAI* ai, uint32 entry, float range = 200.0f);
        bool IsSteamriggerRangedCaster(PlayerbotAI* ai, Player* player);
        bool IsSteamriggerMechanicThreatExempt(PlayerbotAI* ai, Unit* target);
        Unit* GetSteamriggerFocusTarget(PlayerbotAI* ai);
        Creature* FindActiveDistiller(PlayerbotAI* ai, float range = 120.0f);
        DynamicObject* FindLightningCloud(PlayerbotAI* ai);
        bool IsKalithreshReflecting(PlayerbotAI* ai);
    }
}
