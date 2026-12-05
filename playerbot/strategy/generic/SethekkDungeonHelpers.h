#pragma once

#include "playerbot/PlayerbotAI.h"

namespace ai
{
    namespace Sethekk
    {
        enum Npcs : uint32
        {
            NPC_CHARMING_TOTEM = 20343,
            NPC_CHARMING_TOTEM_ALT = 20687,
            NPC_TALON_KING_IKISS = 18473,
            NPC_TALON_KING_IKISS_ALT = 20706
        };

        enum Spells : uint32
        {
            SPELL_SUMMON_CHARMING_TOTEM = 32764,
            SPELL_ARCANE_EXPLOSION = 38197,
            SPELL_ARCANE_EXPLOSION_H = 40425,
            SPELL_ARCANE_VOLLEY = 35059,
            SPELL_ARCANE_VOLLEY_H = 40424
        };

        static constexpr uint32 MAP_SETHEKK_HALLS = 556;

        // Arcane Explosion is a 5 second cast, so the cast itself is the escape
        // window: bots must be moving the moment it starts. The blast radius is
        // read from the spell data (35yd normal / 50yd heroic); this value is
        // only the fallback when the DBC entry cannot be resolved.
        static constexpr float IKISS_EXPLOSION_FALLBACK_RADIUS = 35.0f;
        // Extra yards beyond the blast radius so a bot is not left straddling
        // the edge of the effect when the cast completes.
        static constexpr float IKISS_EXPLOSION_MARGIN = 6.0f;
        // How close to its pillar watch point a healer/ranged bot must already
        // be before it is considered positioned. Also the dead-band that stops
        // the bot shuffling between pillars every tick.
        static constexpr float IKISS_WATCH_POINT_TOLERANCE = 4.0f;

        // Fixed positions for the Ikiss fight (user-verified 2026-09-23).
        // These replace the dynamic LoS/watch-point scanning with known-good
        // coordinates.

        // Safe spot: behind the pillar near the tank position (user-verified 2026-09-23).
        // ALL bots run here during the Arcane Explosion cast to break line of sight.
        static constexpr float IKISS_SAFE_SPOT_X = 17.5137f;
        static constexpr float IKISS_SAFE_SPOT_Y = 313.2578f;
        static constexpr float IKISS_SAFE_SPOT_Z = 26.2742f;

        // Tank position: the tank moves here after 5 seconds of initial aggro
        // build, dragging the boss along. Close to the pillar safe spot.
        static constexpr float IKISS_TANK_POS_X = 25.0868f;
        static constexpr float IKISS_TANK_POS_Y = 300.5443f;
        static constexpr float IKISS_TANK_POS_Z = 25.0800f;

        // Ranged/healer position: healers and ranged DPS stand here for the
        // entire fight and override the normal "reach spell" behaviour.
        static constexpr float IKISS_RANGED_POS_X = 5.09f;
        static constexpr float IKISS_RANGED_POS_Y = 292.45f;
        static constexpr float IKISS_RANGED_POS_Z = 26.69f;

        // Time (ms) after combat with Ikiss begins before the tank moves to
        // the fixed tank position; the delay lets the tank build enough
        // threat so the boss follows when the tank repositions.
        static constexpr uint32 IKISS_TANK_ENGAGE_DELAY_MS = 5000;

        // The totem is not a normal hostile creature in every database state, so
        // discovery must not require the standard attackable-target filter.
        // Only liveness, instance and interactivity are verified; both tanks and
        // non-healer damage roles use the same helper.
        Unit* FindCharmingTotem(PlayerbotAI* ai, float range = 120.0f);

        // Talon King Ikiss (upper Sethekk Halls): find the live boss. The core
        // keeps the normal entry (18473) in heroic mode, but 20706 is checked
        // as well for alternate database states.
        Unit* FindIkiss(PlayerbotAI* ai, float range = 120.0f);

        // True while the big arcane explosion is being cast; the escape window
        // is the cast duration itself (~5s), so detection must be exact.
        bool IsCastingArcaneExplosion(Unit* ikiss);

        // The exact spell id of the arcane explosion currently being cast, or 0
        // when Ikiss is casting something else (Blink, Arcane Bubble, ...).
        // Normal and heroic use different ids and different blast radii.
        uint32 GetCastingArcaneExplosionSpell(Unit* ikiss);

        // Blast radius for a specific arcane explosion spell id, taken from the
        // client spell data. Returns IKISS_EXPLOSION_FALLBACK_RADIUS when the id
        // is unknown or the radius cannot be resolved.
        float GetArcaneExplosionRadius(uint32 spellId);

        // Closest reachable point around the bot that breaks line of sight to
        // Ikiss. Selection is by smallest displacement, never "first direction
        // that works": the earlier version walked bots to whichever pillar came
        // up first in the scan, which sent the healer to the opposite pillar and
        // kept the tank out of melee range for most of the explosion window.
        bool FindNearestCoverFromIkiss(Player* bot, Unit* ikiss, float& outX, float& outY, float& outZ,
            float maxSearchDistance = 30.0f, float minSearchDistance = 6.0f);

        // From a cover point, walks back toward Ikiss until line of sight is
        // restored. The result is the pillar edge ("watch point") where the bot
        // can still see and heal the boss/tank but only has to step a few yards
        // to be safe when the explosion cast starts.
        bool FindPillarWatchPoint(Player* bot, Unit* ikiss, float coverX, float coverY, float coverZ,
            float& outX, float& outY, float& outZ);

        // Convenience wrapper: nearest cover, then the reachable point on the way
        // back that restores line of sight. This is the single expensive call
        // (it pathfinds), so callers that evaluate per tick must cache the
        // result instead of invoking it every update.
        bool FindIkissWatchPoint(Player* bot, Unit* ikiss, float& outX, float& outY, float& outZ);

        // Talon King Ikiss: the priest's renew (HoT) must already be rolling on
        // every party member - including the priest herself - when the arcane
        // explosion lands, so the blast damage is partially healed back during
        // the escape. Unlike the health-gated priest triggers ("party member
        // almost full health" is the 70-90% band only), this deliberately
        // ignores health: the whole point is to renew members that are near or
        // at full health. Returns the lowest-health party member that is alive,
        // within renew range (40 yd) and currently without the renew aura, or
        // nullptr when nobody needs it. Only the priest has a HoT in this
        // implementation; other classes can be added later.
        Player* FindPartyMemberToRenew(PlayerbotAI* ai);

        // 2026-09-14: explosion pre-cast absorb target - any alive in-range
        // party member without the Weakened Soul debuff (the PW:S recast
        // gate), lowest health first. Health is deliberately not a gate: the
        // shield must be ON someone before the blast lands, and the generic
        // low-health shield triggers only fire after the damage.
        // Range is PW:S's fixed TBC 30 yd (shorter than renew's 40), so the
        // watch-point priest may be out of range for far members - the helper
        // filters honestly instead of queueing a cast that cannot land.
        Player* FindPartyMemberToShield(PlayerbotAI* ai);

        // Returns the first tank-role player in the bot's group. Used by the
        // aggro-drop action so the non-tank bot runs to the tank's position
        // after the threat reset, instead of guessing where the tank is.
        Player* FindGroupTank(PlayerbotAI* ai);
    }
}
