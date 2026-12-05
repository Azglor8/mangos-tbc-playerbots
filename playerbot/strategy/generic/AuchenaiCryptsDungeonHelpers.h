#pragma once

#include "playerbot/PlayerbotAI.h"

namespace ai
{
    namespace AuchenaiCrypts
    {
        enum Npcs : uint32
        {
            NPC_SHIRRAK_THE_DEAD_WATCHER = 18371, // normal difficulty
            NPC_SHIRRAK_THE_DEAD_WATCHER_H = 20318, // heroic difficulty
            // Summoned by Shirrak's Focus Fire (32291 -> 32283) at the feet of
            // a marked non-tank. Not attackable and not selectable
            // (UnitFlags 0x2000002), so it must be found by entry search.
            NPC_FOCUS_FIRE = 18374,
            NPC_FOCUS_FIRE_H = 20308
        };

        enum Spells : uint32
        {
            SPELL_CARNIVOROUS_BITE = 36383,     // normal, creature_spell_list 1837101
            SPELL_CARNIVOROUS_BITE_H = 39382,   // heroic, creature_spell_list 2031801
            SPELL_INHIBIT_MAGIC = 32264,        // the applied debuff
            SPELL_INHIBIT_MAGIC_TRIGGER = 33460, // permanent Shirrak self-aura, pulses 32264 every 3s
            // Applied to the random non-tank Shirrak marks; the 2 s aura that
            // summons the Focus Fire NPC and the earliest warning of the blast.
            SPELL_FOCUS_FIRE_MARK = 32291,
            SPELL_FIERY_BLAST = 32302,          // the Focus Fire detonation
            SPELL_FIERY_BLAST_H = 38382
        };

        static constexpr uint32 MAP_AUCHENAI_CRYPTS = 558;

        // Verified 2026-09-15 against the TBC client DBC (Spell.dbc /
        // SpellRadius.dbc) and the live world DB (spell_template +
        // creature_spell_list in tbcmangos):
        //
        // Carnivorous Bite (36383 normal / 39382 heroic) is APPLY_AURA
        // PERIODIC_DAMAGE targeting enemies within the radius of the caster's
        // own position, EffectRadiusIndex 32 = 12 yd, 20 s, 3 s tick, 5 stacks
        // (50 on heroic). Melee stay in it and burn - see the strategy file.
        //
        // Inhibit Magic (32264, pulsed by the permanent self-aura 33460) is
        // EffectRadiusIndex 35 = 55 yd, 4 s refreshed every 3 s, 4 stacks of
        // MOD_CASTING_SPEED_NOT_STACK at -50% each (cast time x1.5 per stack,
        // x3.0 at four). The stack count comes from the
        // spell_shirrak_inhibit_magic AuraScript in ScriptDevAI
        // boss_shirrak.cpp, using the target's distance to Shirrak measured
        // WITH combat reach: >45 yd = 1, >30 = 2, >15 = 3, else 4. The fight
        // trace puts Shirrak's reach at ~3 yd, so the bands sit at roughly
        // 18 / 33 / 48 yd of raw distance.

        // Fallbacks only - the live values are read from the client spell data.
        static constexpr float SHIRRAK_BITE_RADIUS_FALLBACK = 12.0f;
        // Extra yards beyond the bite radius so a bot is not left straddling
        // the edge of the aura while the 20 s debuff ticks down. Restored
        // 2026-09-15: this was dropped when the melee bite escape was removed,
        // and is needed again by the self-heal retreat.
        static constexpr float SHIRRAK_BITE_SAFE_MARGIN = 6.0f;
        static constexpr float SHIRRAK_INHIBIT_MAGIC_RADIUS_FALLBACK = 55.0f;

        // Ranged / healer stand-off. The aura is 55 yd and the longest TBC
        // range is 41 yd, so it can not be outranged. 22 yd is the largest
        // separation every class can hold while still casting; it lifts a bot
        // pulled into melee out of the 4-stack band (<=18 yd raw) and clear of
        // the 12 yd bite. The 2-stack band needs >33 yd raw, which is outside
        // the reach of every 30 yd caster (Frostbolt / Shadow Bolt / Incinerate
        // / Wrath / Lightning Bolt). Raise to 34.0f if the long-range casters
        // matter more than the short-range ones.
        static constexpr float SHIRRAK_RANGED_MIN_SEPARATION = 22.0f;
        // Slack kept inside the bot's own cast range so ordinary facing and
        // position jitter does not turn every cast into a range failure.
        static constexpr float SHIRRAK_STANDOFF_RANGE_SLACK = 1.0f;
        static constexpr float SHIRRAK_RANGED_SPACING_TOLERANCE = 4.0f;

        // One retreat step, recomputed from the bot's CURRENT position each
        // cycle: the tank drags the boss around this room (the trace shows him
        // moving ~12 yd every 3 s), so an absolute destination is stale by the
        // time the path lands.
        static constexpr float SHIRRAK_RETREAT_STEP = 10.0f;
        // A candidate whose floor differs from the bot's by more than this is
        // rejected - the room has a large pit and stairs.
        static constexpr float SHIRRAK_RETREAT_MAX_Z_DELTA = 12.0f;

        // Tank spacing. The room is tight, so a healer pulled to the boss can
        // not always run 22 yd clear on its own. The tank controls where the
        // boss stands because the boss follows its victim, so while a group
        // healer is closer than the trigger to Shirrak the tank leads to the
        // far side of the boss (opposite the healer) and drags the boss away.
        static constexpr float SHIRRAK_TANK_SPACING_TRIGGER = 30.0f;
        // How far the tank steps directly away from the healer per cycle.
        static constexpr float SHIRRAK_TANK_LEAD_STEP = 8.0f;
        // The tank only leads while it is still this close to the boss, so the
        // boss is dragged along instead of being left behind.
        static constexpr float SHIRRAK_TANK_LEAD_MAX_BOSS_DISTANCE = 12.0f;

        // ---------------------------------------------------------------------
        // Fiery Blast (2026-09-15, requested).
        //
        // Shirrak marks a random non-tank with Focus Fire (32291, a 2 s aura
        // that fires 32283 every second), which summons the Focus Fire NPC
        // (18374) at that player's feet. SpellEffects.cpp's 32300 handler then
        // makes the NPC cast Fiery Blast on itself: effect SCHOOL_DAMAGE,
        // EffectRadiusIndex 32 = 12 yd, centred on the NPC, instant. 1585-1665
        // normal, 3705-3895 heroic. That is the ground-placed fire - anyone
        // standing within 12 yd of the Focus Fire when it goes off eats it in
        // full. The fight trace shows the shaman standing 4.04 yd from the
        // Focus Fire while the priest (23.21) and the warlock (16.14) were
        // outside, which is exactly why only the shaman took the hit.
        // ---------------------------------------------------------------------
        static constexpr float SHIRRAK_FIERY_BLAST_FALLBACK_RADIUS = 12.0f;
        // Extra yards beyond the blast radius so a bot is not straddling the
        // edge when the instant detonation lands.
        static constexpr float SHIRRAK_FIERY_BLAST_MARGIN = 5.0f;
        // Step cap for the blast escape. The warning is the 2 s Focus Fire aura
        // plus the visible NPC, so the escape has to cover the distance fast.
        static constexpr float SHIRRAK_FIERY_BLAST_STEP = 18.0f;
        // When only the MARK exists (32291) there is no NPC to measure a ring
        // from, so the escape is a bounded lead away from the boss: far enough
        // to be clear of the melee pile the Focus Fire will land in, no further.
        // Without the cap this walks the bot across the room and fights the
        // melee reach action on every cycle.
        static constexpr float SHIRRAK_FIERY_BLAST_MARK_LEAD_MAX = 14.0f;
        static constexpr float SHIRRAK_FIERY_BLAST_MARK_STEP = 12.0f;

        // Melee self-heal retreat (2026-09-15, requested).
        //
        // Carnivorous Bite is a 12 yd area bleed that stacks to 5 and ticks for
        // ~450 per stack per 3 s, so a melee damage dealer that can heal itself
        // is better off leaving the aura at 3 stacks, topping itself up and
        // coming back, than standing in it and casting a 3 s heal. The 13:17
        // trace is exactly that: Cish stood 3.25 yd from a Focus Fire at 17.7%
        // health casting Healing Wave on himself and died on the last tick.
        static constexpr int SHIRRAK_BITE_HEAL_STACKS = 3;
        static constexpr float SHIRRAK_SELF_HEAL_HEALTH_PCT = 85.0f;

        // Shirrak himself. Both entries are checked because heroic mode swaps
        // the creature entirely (HeroicEntry 20318).
        Unit* FindShirrak(PlayerbotAI* ai, float range = 120.0f);

        // Radius of a spell's area effect, read from the client spell data with
        // a fallback when the DBC entry cannot be resolved.
        float GetAuraRadius(uint32 spellId, float fallback);

        // Current Carnivorous Bite stack count on the bot, for the trace only.
        int GetCarnivorousBiteStacks(PlayerbotAI* ai);

        // The closest living group healer to the boss, or nullptr.
        Unit* FindGroupHealer(PlayerbotAI* ai, Unit* shirrak);

        // One validated retreat step directly away from the boss, computed from
        // the bot's current position. The step is the remaining distance to
        // `desired`, capped at maxStep. The bot's current bearing is tried
        // first, then the heading is scanned in 45 degree steps. False when the
        // bot is already at/inside `desired` or no candidate validates.
        bool FindRetreatStep(Player* bot, Unit* shirrak, float desired, float maxStep,
            float& outX, float& outY, float& outZ, Unit* mustNotClose = nullptr);

        // The live Focus Fire NPC (18374 / 20308) closest to the bot, or
        // nullptr. Searched by creature entry because the NPC is flagged
        // not-attackable and not-selectable.
        Unit* FindFocusFire(PlayerbotAI* ai, float range = 40.0f);

        // True while the bot is carrying Shirrak's Focus Fire mark (32291).
        // This lands ~1-2 s before the Focus Fire NPC exists and is the earliest
        // signal that a blast is coming.
        bool IsFocusFireMarked(PlayerbotAI* ai);

        // The stand-off a caster/healer should hold from the boss: the far edge
        // of its SHORTEST-ranged core spell, so the whole toolkit keeps working.
        //
        // 2026-09-15: this deliberately uses the MINIMUM, not the maximum, of
        // the bot's spell ranges. Spell-specific range talents only extend the
        // school they name - Destructive Reach (17918) gives a warlock 20% more
        // range on Destruction spells, taking Shadow Bolt to 36 yd, but
        // Corruption and Curse of Agony are Affliction and stay at 30. Sizing
        // the stand-off from the longest spell would silently cost the warlock
        // his DoTs, which is a worse trade than the extra Inhibit Magic stack.
        // GetSpellRange applies SPELLMOD_RANGE, so whatever the correct per-bot
        // answer is, it is read rather than guessed.
        float GetPreferredStandOffDistance(PlayerbotAI* ai);

        // Blast radius of the Fiery Blast the Focus Fire will detonate, read
        // from the client spell data with a fallback.
        float GetFieryBlastRadius();

        // Melee damage dealers that can heal themselves: enhancement shaman and
        // retribution paladin. The tank is excluded (it can not leave the boss)
        // and so are healers.
        bool IsMeleeSelfHealer(PlayerbotAI* ai);

        // True when no Focus Fire is close enough for its Fiery Blast to reach
        // the bot. This is the guard on the bite retreat, so a bot never runs
        // out of the bleed and straight into the fire.
        bool IsClearOfFieryBlast(PlayerbotAI* ai);

        // Priest renew pre-cast: the lowest-health alive party member within
        // renew range (40 yd) without the HoT. Health is NOT a gate - renew is
        // instant, so it is refreshed on the move.
        Player* FindPartyMemberToRenew(PlayerbotAI* ai);
    }
}
