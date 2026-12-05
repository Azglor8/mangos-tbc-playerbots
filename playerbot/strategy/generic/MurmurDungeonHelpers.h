#pragma once

#include "playerbot/PlayerbotAI.h"

namespace ai
{
    namespace Murmur
    {
        enum Npcs : uint32 { NPC_MURMUR = 18708 };
        enum Spells : uint32
        {
            SPELL_SONIC_BOOM = 33923,
            SPELL_SONIC_BOOM_H = 38796,
            SPELL_MURMURS_TOUCH = 33711,
            SPELL_MURMURS_TOUCH_H = 38794
        };

        static constexpr uint32 MAP_SHADOW_LABYRINTH = 555;
        static constexpr float SONIC_BOOM_DANGER_DISTANCE = 36.0f;
        static constexpr float SONIC_BOOM_SAFE_DISTANCE = 39.0f;
        static constexpr float TOUCH_SPREAD_DISTANCE = 21.0f;

        Unit* FindBoss(PlayerbotAI* ai, float range = 120.0f);
        bool IsCastingSonicBoom(Unit* murmur);
        Player* FindTouchCarrier(Player* bot);
    }
}
