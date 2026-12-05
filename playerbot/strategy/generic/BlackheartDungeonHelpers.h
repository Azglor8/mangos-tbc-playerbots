#pragma once

#include "playerbot/PlayerbotAI.h"

namespace ai
{
    namespace Blackheart
    {
        enum Npcs : uint32 { NPC_BLACKHEART_THE_INCITER = 18667 };
        enum Spells : uint32
        {
            // Incite Chaos: 5s cast on the boss; spawns trigger NPCs which each
            // charm one group member via SPELL_INCITE_CHARM. The boss script
            // (boss_blackheart_the_inciter.cpp) keeps the encounter in the
            // scripted incite window for 19s after the cast completes.
            SPELL_INCITE_CHAOS = 33676,
            SPELL_INCITE_CHARM = 33684
        };

        static constexpr uint32 MAP_SHADOW_LABYRINTH = 555;

        Unit* FindBoss(PlayerbotAI* ai, float range = 120.0f);
        // True while Blackheart is casting Incite Chaos or still under the
        // root/stun aura applied by it, i.e. the whole mind-control window.
        bool IsInciteChaosActive(Unit* blackheart);
        // Melee classes whose bots should strip weapons before the charm.
        bool IsMeleeClass(Player* bot);

        // Per-bot storage of the weapon guids removed for the incite phase.
        void StoreRemovedWeapon(Player* bot, uint8 slot, ObjectGuid itemGuid);
        bool HasRemovedWeapons(Player* bot);
        bool PeekRemovedWeapon(Player* bot, uint8 slot, ObjectGuid& itemGuid);
        void EraseRemovedWeapon(Player* bot, uint8 slot);
        bool TakeRemovedWeapon(Player* bot, uint8 slot, ObjectGuid& itemGuid);
    }
}
