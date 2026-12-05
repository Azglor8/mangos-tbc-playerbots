#pragma once

#include "playerbot/PlayerbotAI.h"

namespace ai
{
    namespace Arcatraz
    {
        enum Npcs : uint32
        {
            NPC_ZEREKETH_THE_UNBOUND = 20870,
            NPC_UNBOUND_VOID_ZONE = 21101,
            NPC_WRATH_SCRYER_SOCCOTHRATES = 20886,
            NPC_WRATH_SCRYER_FELFIRE = 20978,
            NPC_GARGANTUAN_ABYSSAL = 20898,
            NPC_ARCATRAZ_SENTINEL = 20869,
            NPC_DESTROYED_SENTINEL = 21761
        };

        static constexpr uint32 MAP_ARCATRAZ = 552;
        static constexpr float VOID_ZONE_DANGER_DISTANCE = 6.0f;
        static constexpr float VOID_ZONE_SAFE_DISTANCE = 10.0f;
        static constexpr float RANGED_SPREAD_MIN_DISTANCE = 8.0f;
        static constexpr float RANGED_SPREAD_SAFE_DISTANCE = 10.0f;
        static constexpr float SOCCOTHRATES_FELFIRE_DANGER_DISTANCE = 8.0f;
        static constexpr float SOCCOTHRATES_FELFIRE_SAFE_DISTANCE = 12.0f;
        static constexpr float SOCCOTHRATES_SPREAD_MIN_DISTANCE = 10.0f;
        static constexpr float SOCCOTHRATES_SPREAD_SAFE_DISTANCE = 12.0f;
        static constexpr uint32 SPELL_GARGANTUAN_ABYSSAL_METEOR = 36837;
        static constexpr float GARGANTUAN_METEOR_STACK_DISTANCE = 2.0f;
        // Energy Discharge (36716 normal / 38828 heroic) is a periodic lightning
        // aura the Destroyed Sentinel keeps casting after the Arcatraz Sentinel
        // dies.  It is untargetable, so the only safe response is to leave its
        // radius and drop combat.
        static constexpr uint32 SPELL_ENERGY_DISCHARGE = 36716;
        static constexpr uint32 SPELL_ENERGY_DISCHARGE_HEROIC = 38828;
        static constexpr float DESTROYED_SENTINEL_DANGER_DISTANCE = 12.0f;
        static constexpr float DESTROYED_SENTINEL_SAFE_DISTANCE = 20.0f;

        Unit* FindZereketh(PlayerbotAI* ai, float range = 120.0f);
        Unit* FindNearestUnboundVoidZone(PlayerbotAI* ai, float range);
        Unit* FindSoccothrates(PlayerbotAI* ai, float range = 120.0f);
        Unit* FindNearestSoccothratesFelfire(PlayerbotAI* ai, float range);
        Unit* FindGargantuanAbyssal(PlayerbotAI* ai, float range = 120.0f);
        bool IsGargantuanMeteorCasting(Unit* abyssal);
        Player* FindGargantuanMeteorStackAnchor(PlayerbotAI* ai);
        bool IsRangedOrHealer(PlayerbotAI* ai, Player* player);
        Player* FindNearestRangedOrHealerGroupMember(PlayerbotAI* ai, float range);
        Unit* FindNearestDestroyedSentinel(PlayerbotAI* ai, float range);
    }
}
