#pragma once

#include "playerbot/PlayerbotAI.h"

namespace ai
{
    namespace ShatteredHalls
    {
        enum Npcs : uint32
        {
            NPC_GRAND_WARLOCK_NETHEKURSE = 16807,
            NPC_WARBRINGER_OMROGG = 16809,
            NPC_WARCHIEF_KARGATH_BLADEFIST = 16808,
            NPC_SHATTERED_HAND_ASSASSIN = 17695,
            NPC_KARGATH_HEATHEN_GUARD = 17621,
            NPC_KARGATH_SHARPSHOOTER_GUARD = 17622,
            NPC_KARGATH_REAVER_GUARD = 17623,

            // Ground-hazard trigger creatures. All four are handled by the shared
            // npc_aoe_damage_trigger AI: they apply a self "Consumption" aura that
            // periodically damages everything around them. They are passive and
            // never attackable, so discovery must not filter on target validity.
            NPC_LESSER_SHADOW_FISSURE = 17471,
            NPC_LESSER_SHADOW_FISSURE_H = 20570,
            NPC_WILD_SHADOW_FISSURE = 18370,
            NPC_WILD_SHADOW_FISSURE_H = 20598
        };

        enum Spells : uint32
        {
            // Nethekurse: player-targeted ground hazard. 30496 summons the
            // normal-mode Lesser Shadow Fissure; the heroic variant summons
            // 20570. The Wild Shadow Fissures (30744 via Target Fissures 30745)
            // are placed on Fel Orc Converts during the intro taunts.
            SPELL_SHADOW_FISSURE = 30496,
            SPELL_SHADOW_FISSURE_WILD = 30744,
            SPELL_DARK_SPIN = 30502,

            // O'mrogg: Burning Maul self-cast triggers an immediate Blast Wave
            // through the spell_burning_maul_trigger SpellScript.
            SPELL_BURNING_MAUL = 30598,
            SPELL_BURNING_MAUL_H = 36056,
            SPELL_BLAST_WAVE = 30600,

            // Kargath: Blade Dance - the boss stops melee combat and charges up
            // to eight targets, whirling at each one.
            SPELL_BLADE_DANCE_TARGETING = 30738,
            SPELL_BLADE_DANCE = 30739,
            SPELL_BLADE_DANCE_CHARGE = 30751
        };

        // Consumption self-auras applied by the npc_aoe_damage_trigger AI
        // (documented here because the danger origin is the creature itself).
        enum FissureAuras : uint32
        {
            SPELL_CONSUMPTION_LESSER_NORMAL = 30497,
            SPELL_CONSUMPTION_LESSER_HEROIC = 35952,
            SPELL_CONSUMPTION_WILD = 32250
        };

        static constexpr uint32 MAP_SHATTERED_HALLS = 540;

        // The exact Consumption radius lives in DBC data that is not fully
        // available locally; 8 yards is the conservative retail void-zone
        // damage radius. The safe distance adds hysteresis so a bot that just
        // left a fissure does not oscillate at the boundary.
        static constexpr float FISSURE_DANGER_DISTANCE = 8.0f;
        static constexpr float FISSURE_SAFE_DISTANCE = 13.0f;
        static constexpr float FISSURE_SEARCH_RANGE = 60.0f;

        static constexpr float DARK_SPIN_DANGER_DISTANCE = 10.0f;
        static constexpr float DARK_SPIN_SAFE_DISTANCE = 14.0f;

        // The local Blast Wave radius is data-driven and not verifiable in this
        // workspace; 12 yards conservatively covers a standard 10-yard blast
        // wave with margin.
        static constexpr float BURNING_MAUL_DANGER_DISTANCE = 12.0f;
        static constexpr float BURNING_MAUL_SAFE_DISTANCE = 16.0f;

        // Blade Dance whirls on charged targets around the boss.
        static constexpr float BLADE_DANCE_DANGER_DISTANCE = 12.0f;
        static constexpr float BLADE_DANCE_SAFE_DISTANCE = 16.0f;

        Unit* FindBoss(PlayerbotAI* ai, uint32 entry, float range = 200.0f);
        Creature* FindNearestShadowFissure(PlayerbotAI* ai, float range = FISSURE_SEARCH_RANGE);
        bool IsBotInShadowFissureDanger(PlayerbotAI* ai);
        bool IsDamagedByShadowFissure(PlayerbotAI* ai);
        bool IsCastingDarkSpin(Unit* nethekurse);
        bool IsNethekurseDarkSpinThreatExempt(PlayerbotAI* ai, Unit* target);
        bool IsBurningMaulActive(Unit* omrogg);
        bool IsBladeDancing(Unit* kargath);

        // Per-bot danger predicates used by the evacuation multipliers: the
        // multiplier may only lock a bot to its escape action when THIS bot
        // is actually inside the hazard, never group-wide.
        bool IsBotInDarkSpinDanger(PlayerbotAI* ai);
        bool IsBotInBladeDanceDanger(PlayerbotAI* ai);

        // Fixed arena policy: never derive the permitted room from a moving boss.
        static constexpr float KARGATH_HOME_X = 231.25f;
        static constexpr float KARGATH_HOME_Y = -83.64489f;
        static constexpr float KARGATH_HOME_Z = 5.023408f;
        static constexpr float KARGATH_MIN_X = 195.0f;
        static constexpr float KARGATH_MAX_X = 260.0f;
        static constexpr float KARGATH_PICKUP_RADIUS = 10.0f;
        // 2026-11-19: an add outside the room is only the tank's business once
        // it is this close to the tank (e.g. hugging the doorway edge).
        static constexpr float KARGATH_ADD_REACH = 10.0f;
        // 2026-11-19: support range to its anchor (healer -> tank, ranged -> boss).
        static constexpr float KARGATH_HEAL_RANGE = 30.0f;
        bool IsKargathArenaPoint(float x, float y);
        bool IsKargathPickupPoint(float x, float y);
        bool KargathAddInReach(float addX, float addY, float tankX, float tankY);
        void KargathSupportRangePoint(float anchorX, float anchorY, float limit, float& x, float& y);
        bool KargathSupportAnchor(PlayerbotAI* ai, float& anchorX, float& anchorY, float& limit);
        Unit* FindActiveKargath(PlayerbotAI* ai);
        Unit* SelectKargathTarget(PlayerbotAI* ai);
        bool KargathBossNeedsThreat(PlayerbotAI* ai);
        bool KargathBossThreatSafe(PlayerbotAI* ai, Unit* target);
        bool KargathThreatBelow(float threat, float tankThreat, float limit);
        void KargathSupportPoint(uint32 slot, uint32 count, float radius, float& x, float& y);
        void KargathSupportGuide(uint32 slot, uint32 count, float& x, float& y);
        void KargathTankApproachPoint(float targetX, float targetY, float& x, float& y);
        void KargathStopBossDamage(PlayerbotAI* ai);
        bool KargathHasBossDamage(PlayerbotAI* ai);
        bool IsKargathCcProtected(PlayerbotAI* ai, Unit* target);
        bool KargathPosition(PlayerbotAI* ai, float& x, float& y);
        bool KargathNeedsPosition(PlayerbotAI* ai);
    }
}
