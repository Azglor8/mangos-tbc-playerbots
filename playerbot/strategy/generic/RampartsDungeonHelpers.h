#pragma once

#include "playerbot/PlayerbotAI.h"

namespace ai
{
    namespace Ramparts
    {
        enum Npcs : uint32 { NPC_OMOR_THE_UNSCARRED = 17308 };
        enum Spells : uint32
        {
            // Treacherous Aura / Bane of Treachery: 15s debuff on a random player;
            // the carrier periodically inflicts 2700-3300 shadow damage to friendly
            // targets within 15 yards of ITSELF.
            // 30695 normal aura (triggers 30697 pulse), 37566 heroic aura (triggers 39298 pulse).
            SPELL_TREACHEROUS_AURA = 30695,
            SPELL_TREACHEROUS_AURA_EFFECT = 30697,
            SPELL_BANE_OF_TREACHERY = 37566,
            SPELL_BANE_OF_TREACHERY_H = 39298
        };

        static constexpr uint32 MAP_HELLFIRE_RAMPARTS = 543;
        // Danger radius of the carrier pulse: DBC SpellRadius index 18 = 15
        // yards (both the heroic pulse 39298 and the regular pulse 30697 use
        // it). Note the debuff's spell range index 14 (=100yd) is the aura
        // application range, not the damage radius.
        static constexpr float BANE_SPREAD_DISTANCE = 15.0f;
        // Bots keep fleeing until every living member is beyond this distance:
        // 10-yard margin over the 15-yard pulse radius so movement jitter,
        // bounding-radius distance calc and combat-AI interruptions between
        // pulses cannot leave allies inside the damage area.
        static constexpr float BANE_SAFE_DISTANCE = 25.0f;
        // Non-carrier bots flee if within 18 yards of any carrier (15yd pulse + 3yd buffer).
        static constexpr float BANE_CLUSTER_DISTANCE = 18.0f;

        Unit* FindBoss(PlayerbotAI* ai, float range = 120.0f);
        Player* FindNearestOtherGroupMember(Player* bot, float maxDistance);
        Player* FindNearestBaneCarrier(Player* bot, float maxDistance);
        bool HasBaneOfTreachery(Unit* unit);
    }
}
