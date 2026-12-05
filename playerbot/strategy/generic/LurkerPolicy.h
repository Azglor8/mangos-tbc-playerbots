#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Pure The Lurker Below rules (no server types) so they compile in
// contrib/tests/LurkerPolicyChecks.cpp. Values verified 2026-11-14 against
// boss_the_lurker_below.cpp, serpent_shrine.cpp, Spell.cpp (Spout water
// exception), tbcmangos.spell_template / spell_cone / creature_movement_template.
// See Server_Commands/Lurker_Below_Raid_Strategy.md.
namespace ai { namespace LurkerPolicy
{
    constexpr uint32_t NPC_LURKER = 21217, NPC_AMBUSHER = 21865, NPC_GUARDIAN = 21873;
    // Summoned when fished up (instance afLurkerSpawnPos); immobile, swims in the pool.
    constexpr float SPAWN_X = 38.4567f, SPAWN_Y = -417.324f, SPAWN_Z = -18.9167f;
    // Platform floor around the pool (add waypoint ends z -19.3 .. -19.8).
    constexpr float PLATFORM_Z = -19.6f;

    constexpr uint32_t SPELL_SPOUT_CAST = 37431;   // cast, then one of the turning auras
    constexpr uint32_t SPELL_SPOUT_LEFT = 37429;   // +5 degrees per 200 ms
    constexpr uint32_t SPELL_SPOUT_RIGHT = 37430;  // -5 degrees per 200 ms
    constexpr uint32_t SPELL_SPOUT_DAMAGE = 37433; // 100 yd, spell_cone 10 degrees; skips swimmers
    constexpr uint32_t SPELL_WHIRL = 37660;
    constexpr uint32_t SPELL_GEYSER = 37478;       // random player, 10 yd knock-back
    constexpr uint32_t SPELL_WATERBOLT = 37138;    // when nobody is in melee range
    constexpr uint32_t SPELL_SUBMERGE = 28819;

    // Spout: 10 degree cone turning 5 degrees each 200 ms tick (25 deg/s), 16 s.
    constexpr float PI = 3.14159265f, TWO_PI = 6.2831853f;
    constexpr float DEG = PI / 180.0f;
    constexpr float SPOUT_CONE = 10.0f * DEG;
    constexpr float SPOUT_RATE = 25.0f * DEG;      // radians per second
    constexpr float SPOUT_RANGE = 100.0f;
    constexpr float SPOUT_REACTION_S = 0.8f;       // decision + spline start
    constexpr float SPOUT_LEAD_MARGIN = 12.0f * DEG;
    constexpr float SPOUT_TRAIL = 12.0f * DEG;     // stay in after it passed
    constexpr float SWIM_SPEED = 4.7f, RUN_SPEED = 7.0f;
    constexpr float DEEP_WATER = 2.2f;             // water above ground (swim needs ~1.5)

    // Timers from the script.
    constexpr uint32_t FIRST_SUBMERGE_MS = 90000, SUBMERGE_EVERY_MS = 120000, SUBMERGED_MS = 60000;
    // The boss tank walks back to its spot before he comes up (Water Bolt otherwise).
    constexpr uint32_t TANK_RETURN_MS = 50000;

    // Geyser 10 yd: support prefers 10.5 yd from everyone; the dry outer band cannot hold
    // 15 support bots at that spacing, so 6 yd is accepted and only < 5 yd forces a move
    // (third pass; tighter rules churned "no_safe_spot").
    constexpr float GEYSER_RADIUS = 10.0f;
    // Fourth pass: 8 yd accepted, move below 6.5 yd (6 / 5 let one Geyser catch two or three).
    constexpr float SPREAD_TRIGGER = 8.25f, SPREAD = 10.5f, SPREAD_MIN = 9.0f;
    constexpr float HEAL_RANGE = 36.0f;
    // Support within this of him does not use generic "reach spell" / "reach party member to heal".
    constexpr float SUPPORT_REACH_BLOCK = 38.0f;
    constexpr float THREAT_CAP = 0.90f;

    inline float Normalize(float a)
    {
        a = std::fmod(a, TWO_PI);
        return a < 0.0f ? a + TWO_PI : a;
    }
    // Signed angle a - b in (-pi, pi].
    inline float SignedDiff(float a, float b)
    {
        float const d = Normalize(a - b);
        return d > PI ? d - TWO_PI : d;
    }

    // ---- The platform ring around the pool (2026-11-28) ----------------------
    // Inner / outer edge of the walkable platform, measured from the spawn point
    // every 5 degrees (angle 0 = +x, counter-clockwise, same as orientation).
    // Measured offline from the 548 VMap (tools/ArenaSpatial.py --map 548, floor
    // -21.2..-18.3, 0.5 yd steps); inside RING_INNER is the pool (floor -116).
    // Bridges to the small platforms make the outer edge longer at 45, 100-105,
    // 160-175 and 205-215 degrees. 315-320: the height probe misses a strip at 22 yd, but
    // the liquid survey (third pass) finds floor out to 31-32.5 yd, so those use 32.5 / 31.
    constexpr float RING_INNER[72] = {
        12.5f, 12.5f, 12.0f, 12.0f, 12.0f, 12.0f, 12.0f, 12.0f, 12.5f, 12.5f, 13.0f, 13.5f,
        14.5f, 14.5f, 15.0f, 15.0f, 15.5f, 16.0f, 17.0f, 18.0f, 19.0f, 19.0f, 18.5f, 18.0f,
        18.0f, 18.0f, 18.0f, 17.5f, 17.0f, 17.0f, 16.5f, 16.0f, 15.5f, 14.5f, 14.5f, 14.0f,
        14.0f, 13.5f, 13.5f, 14.0f, 14.0f, 14.5f, 15.0f, 14.0f, 13.5f, 13.0f, 12.5f, 12.0f,
        12.0f, 12.0f, 12.0f, 12.0f, 12.5f, 12.5f, 13.0f, 13.5f, 14.0f, 15.5f, 17.0f, 17.5f,
        17.0f, 16.5f, 16.0f, 16.0f, 16.5f, 16.0f, 15.5f, 15.0f, 15.0f, 14.5f, 14.0f, 13.0f };
    constexpr float RING_OUTER[72] = {
        29.0f, 28.5f, 28.5f, 29.0f, 29.0f, 28.5f, 29.0f, 29.0f, 29.5f, 30.5f, 31.5f, 30.5f,
        30.0f, 29.5f, 29.0f, 29.0f, 29.0f, 29.5f, 30.5f, 31.0f, 32.5f, 33.0f, 31.5f, 31.0f,
        30.5f, 30.0f, 30.0f, 30.5f, 31.0f, 31.0f, 31.5f, 32.0f, 33.0f, 34.0f, 34.5f, 33.5f,
        32.5f, 32.0f, 32.0f, 32.0f, 32.0f, 32.5f, 33.5f, 34.0f, 32.5f, 31.5f, 30.5f, 30.0f,
        29.5f, 29.5f, 30.0f, 30.0f, 30.0f, 30.5f, 31.5f, 32.5f, 33.5f, 34.0f, 33.5f, 33.0f,
        33.0f, 33.0f, 33.5f, 32.5f, 31.0f, 31.5f, 31.0f, 31.0f, 31.0f, 31.0f, 30.5f, 29.5f };

    inline float RingLookup(float const* table, float angle)
    {
        float const a = Normalize(angle) / (5.0f * DEG);
        int const i = int(a) % 72;
        float const f = a - std::floor(a);
        return table[i] * (1.0f - f) + table[(i + 1) % 72] * f;
    }
    inline float InnerEdge(float angle) { return RingLookup(RING_INNER, angle); }
    inline float OuterEdge(float angle) { return RingLookup(RING_OUTER, angle); }
    // Highest inner edge over the arc angle .. angle + sweep (a straight leg cuts inward).
    inline float MaxInner(float angle, float sweep)
    {
        float best = InnerEdge(angle);
        int const steps = std::max(1, int(std::fabs(sweep) / (2.5f * DEG)));
        for (int k = 1; k <= steps; ++k)
            best = std::max(best, InnerEdge(angle + sweep * float(k) / float(steps)));
        return best;
    }

    // ---- Dry floor (2026-11-28, third pass) -----------------------------------
    // The water surface over the whole platform is -19.88 (VMap liquid, measured with
    // the ArenaSpatialProbe `liquid` op). Feet below it = "in water" = Scalding Water
    // 37284 (500 every 3 s, Player::UpdateTerainEnvironmentFlags). The inner lip and
    // the west side (145-190 degrees) are shallow water. DRY_INNER / DRY_OUTER = the
    // widest dry stretch per 5 degrees (floor >= -19.63), 0 = no dry floor there.
    constexpr float WATER_LEVEL = -19.88f, DRY_MARGIN = 0.25f;
    constexpr float DRY_INNER[72] = {
        20.0f, 20.5f, 21.0f, 22.0f, 22.0f, 21.0f, 20.0f, 19.5f, 18.5f, 16.5f, 14.0f, 14.5f,
        15.0f, 15.0f, 15.0f, 15.5f, 16.5f, 17.0f, 18.5f, 19.5f, 21.5f, 21.0f, 20.0f, 19.5f,
        19.0f, 19.0f, 19.0f, 19.0f, 19.0f, 27.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 15.5f, 15.5f, 16.0f, 16.5f, 15.5f, 14.5f, 14.0f, 13.5f, 13.0f,
        13.0f, 13.0f, 13.0f, 13.0f, 13.0f, 13.5f, 14.0f, 30.0f, 31.0f, 31.5f, 25.5f, 21.5f,
        20.0f, 19.0f, 18.0f, 17.5f, 17.5f, 17.5f, 17.5f, 18.0f, 19.0f, 19.5f, 19.5f, 20.0f };
    constexpr float DRY_OUTER[72] = {
        28.0f, 28.0f, 28.0f, 28.5f, 29.0f, 28.5f, 29.0f, 29.0f, 29.5f, 30.0f, 31.0f, 30.5f,
        29.5f, 29.5f, 29.0f, 29.0f, 29.0f, 29.5f, 30.5f, 31.0f, 32.5f, 32.0f, 31.0f, 30.0f,
        29.5f, 29.5f, 29.5f, 29.5f, 30.0f, 30.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 20.0f, 27.5f, 29.5f, 32.0f, 32.5f, 31.0f, 30.0f, 29.5f, 29.0f,
        28.5f, 28.5f, 28.5f, 29.0f, 27.5f, 27.0f, 16.5f, 31.5f, 33.0f, 33.5f, 28.0f, 28.5f,
        29.0f, 30.0f, 31.5f, 32.5f, 31.0f, 30.0f, 29.5f, 29.5f, 29.0f, 29.0f, 28.5f, 28.0f };
    // Dry stretch at `angle`, conservative between the two neighbouring bins.
    inline bool DryAt(float angle, float& lo, float& hi)
    {
        float const a = Normalize(angle) / (5.0f * DEG);
        int const i = int(a) % 72, j = (i + 1) % 72;
        if (DRY_INNER[i] <= 0.0f || DRY_INNER[j] <= 0.0f) return false;
        lo = std::max(DRY_INNER[i], DRY_INNER[j]);
        hi = std::min(DRY_OUTER[i], DRY_OUTER[j]);
        return hi - lo >= 0.5f;
    }
    inline bool DryRadius(float angle, float radius)
    {
        float lo, hi;
        return DryAt(angle, lo, hi) && radius >= lo && radius <= hi;
    }

    // Whirl 37660 -> 37363: radius 25 yd (SpellRadius 20), knock-back 10 xy / 10 z
    // (~10.4 yd of flight), every 18 s and 2 s after each Spout. Standing near the
    // inner edge, the knock-back lands on the platform; near the outer edge it
    // throws the bot into the outer water.
    constexpr float WHIRL_RADIUS = 25.0f, WHIRL_KNOCK = 10.5f;
    // His combat reach is 22 (creature_model_info 20216): melee reach ~24.8 yd from his centre.
    constexpr float BOSS_COMBAT_REACH = 22.0f;
    constexpr float BAND_PAD = 1.5f, BAND_DEPTH = 6.0f;

    // Support band at `angle`: just inside the inner edge, deep enough that a
    // Whirl knock-back from the far side still lands on the platform.
    inline void SupportBand(float angle, float& lo, float& hi)
    {
        lo = InnerEdge(angle) + BAND_PAD;
        hi = std::max(lo, std::min(lo + BAND_DEPTH, OuterEdge(angle) - WHIRL_KNOCK - 0.5f));
    }
    inline bool InSupportBand(float angle, float radius, float slack = 1.0f)
    {
        float lo, hi;
        SupportBand(angle, lo, hi);
        return radius >= lo - slack && radius <= hi + slack;
    }
    // A Whirl knock-back from here still lands on the platform (rules out the
    // 315-320 degree gap and the outer half of the ring).
    inline bool KnockSafe(float angle, float radius) { return radius + WHIRL_KNOCK <= OuterEdge(angle) + 0.25f; }

    // Third pass (user, 2026-11-28 11:22 pull): ranged and healers stand OUT of the
    // Whirl on the dry outer part of the platform (the aura is 25 yd from his centre
    // plus the target's bounding radius), never in the water. 137 Whirl hits (407k)
    // and constant Scalding Water came from the inner band.
    constexpr float WHIRL_SAFE = 26.5f, SUPPORT_EDGE_PAD = 0.75f;
    inline bool OuterSupportBand(float angle, float& lo, float& hi)
    {
        float dl, dh;
        if (!DryAt(angle, dl, dh)) return false;
        lo = std::max(WHIRL_SAFE, dl + 0.5f);
        hi = dh - SUPPORT_EDGE_PAD;
        return hi >= lo;
    }
    inline bool InOuterSupportBand(float angle, float radius, float slack = 0.75f)
    {
        float lo, hi;
        return OuterSupportBand(angle, lo, hi) && radius >= lo - slack && radius <= hi + slack;
    }
    // Melee and tanks: dry floor inside his melee reach (24.8 yd); they step out for Whirl.
    constexpr float MELEE_MAX_RADIUS = 23.5f;
    inline bool MeleeBand(float angle, float& lo, float& hi)
    {
        float dl, dh;
        if (!DryAt(angle, dl, dh)) return false;
        lo = dl + 0.5f;
        hi = std::min(dh - 0.5f, MELEE_MAX_RADIUS);
        return hi >= lo;
    }
    inline bool InMeleeBand(float angle, float radius, float slack = 0.75f)
    {
        float lo, hi;
        return MeleeBand(angle, lo, hi) && radius >= lo - slack && radius <= hi + slack;
    }

    // Whirl forecast (third pass). Damage log 11:22 pull: 18 s into combat, then every
    // 18 s; 2 s after each Spout ends (script: ResetCombatAction(WHIRL, 2000)); 2 s after
    // he is seen up again (emerged 11:24:51, Whirl 11:24:53). The newest event wins.
    constexpr int32_t WHIRL_FIRST_MS = 18000, WHIRL_EVERY_MS = 18000, WHIRL_AFTER_SPOUT_MS = 2000, WHIRL_AFTER_EMERGE_MS = 2000;
    constexpr int32_t WHIRL_LEAD_MS = 3500, WHIRL_GRACE_MS = 2000, WHIRL_IMPACT_MS = 1000;
    inline int32_t WhirlDueIn(int32_t sinceCombat, int32_t sinceWhirl, int32_t sinceSpoutEnd, int32_t sinceEmerge)
    {
        int32_t newest = -1, due = 1 << 30;
        if (sinceWhirl >= 0) { newest = sinceWhirl; due = WHIRL_EVERY_MS + WHIRL_IMPACT_MS - sinceWhirl; }
        if (sinceSpoutEnd >= 0 && (newest < 0 || sinceSpoutEnd < newest)) { newest = sinceSpoutEnd; due = WHIRL_AFTER_SPOUT_MS - sinceSpoutEnd; }
        if (sinceEmerge >= 0 && (newest < 0 || sinceEmerge < newest)) { newest = sinceEmerge; due = WHIRL_AFTER_EMERGE_MS - sinceEmerge; }
        if (newest < 0) return sinceCombat < 0 ? (1 << 30) : WHIRL_FIRST_MS - sinceCombat;
        return due;
    }
    inline bool WhirlWindow(int32_t dueIn) { return dueIn <= WHIRL_LEAD_MS && dueIn >= -WHIRL_GRACE_MS; }
    inline bool WhirlImpactPending(int32_t sinceAura) { return sinceAura >= 0 && sinceAura <= WHIRL_IMPACT_MS + 500; }

    // ---- Spout: run the inner ring ahead of the beam (2026-11-28) -------------
    // Reference: the player's own laps on 2026-11-28 09:43:57 / 09:44:42 / 09:45:27
    // (PlayerBotGroupTrace player_snapshot): before the turn is known he stood about
    // 130 degrees from the facing; once it turned he ran the same way, 80-110 degrees
    // ahead of the beam, 14-17 yd from the centre (25 deg/s at run speed).
    // 37431 casts 3 s (SpellCastTimes 14); the script ends the Spout 16 s after the
    // cast starts, so the beam turns for 13 s (325 degrees). The turning aura's own
    // duration is 300 s (SpellDuration 5): elapsed = 300 - remaining aura time.
    constexpr float SPOUT_DURATION_S = 16.0f, SPOUT_CAST_S = 3.0f, SPOUT_TURN_S = 13.0f;
    constexpr uint32_t SPOUT_AURA_MS = 300000;
    constexpr float RING_PAD = 2.0f;               // run lane: inner edge + 2 yd
    constexpr float RING_MAX_RADIUS = 37.0f;       // farther out: a small platform, use water
    constexpr float RING_RUN_LEAD = 60.0f * DEG;   // start running this far ahead of the beam
    constexpr float RING_RUN_HYST = 45.0f * DEG;   // keep running until this much more lead
    constexpr float CAST_CLEAR = 90.0f * DEG;      // while he casts: clear his facing by this
    constexpr float CAST_TARGET = 120.0f * DEG;    // ... aiming here (both turns stay safe)
    constexpr float RING_STEP_MIN = 20.0f * DEG, RING_STEP_MAX = 40.0f * DEG;

    // Angle the beam still has to turn to reach a bot at `bearing`.
    inline float BeamLead(float beam, float bearing, int dir)
    {
        return dir >= 0 ? Normalize(bearing - beam) : Normalize(beam - bearing);
    }
    inline float RingOmega(float speed, float radius) { return speed / std::max(4.0f, radius); }
    // Does the beam reach a bot that stands still before the Spout ends?
    inline bool BeamReaches(float lead, float half, float remainingS)
    {
        return lead - half <= SPOUT_RATE * std::max(0.0f, remainingS);
    }
    inline float RunThreshold(float half, float omega, float remainingS)
    {
        return half + RING_RUN_LEAD + std::max(0.0f, SPOUT_RATE - omega) * std::max(0.0f, remainingS);
    }
    // Start (or keep) running ahead of the beam.
    inline bool RingRunNeeded(float lead, float half, float omega, float remainingS, bool running)
    {
        if (!BeamReaches(lead, half, remainingS)) return false;
        return lead < RunThreshold(half, omega, remainingS) + (running ? RING_RUN_HYST : 0.0f);
    }
    // Running keeps the bot ahead until the Spout ends (else: water if any).
    inline bool RingRunHolds(float lead, float half, float omega, float remainingS)
    {
        float const worst = lead + std::min(0.0f, omega - SPOUT_RATE) * std::max(0.0f, remainingS);
        return worst - SPOUT_RATE * SPOUT_REACTION_S >= half + 3.0f * DEG;
    }
    // While he casts (turn unknown): bots within CAST_CLEAR of his facing step sideways.
    inline bool CastClearNeeded(float beam, float bearing) { return std::fabs(SignedDiff(bearing, beam)) < CAST_CLEAR; }
    inline float CastClearTarget(float beam, float bearing)
    {
        return Normalize(beam + (SignedDiff(bearing, beam) >= 0.0f ? CAST_TARGET : -CAST_TARGET));
    }
    // Next waypoint: about 1.2 s of running, 20-40 degrees around the ring.
    inline float RingStep(float speed, float radius)
    {
        return std::clamp(speed * 1.2f / std::max(4.0f, radius), RING_STEP_MIN, RING_STEP_MAX);
    }
    // Run lane at `angle`: inner edge + 2 yd, moved out onto dry floor when that is at
    // most 4 yd further (third pass; 0-35 and 145-190 degrees stay in the shallow water,
    // a dry lane there would be too slow to keep ahead of the beam).
    inline float LaneRadius(float angle)
    {
        float lane = InnerEdge(angle) + RING_PAD, dl, dh;
        if (DryAt(angle, dl, dh) && dl + 0.5f <= lane + 4.0f) lane = std::max(lane, dl + 0.5f);
        return lane;
    }
    // Lane radius for a leg from `angle` sweeping `sweep` (signed): the widest lane on the arc.
    inline float RunRadius(float angle, float sweep)
    {
        float best = LaneRadius(angle);
        int const steps = std::max(1, int(std::fabs(sweep) / (2.5f * DEG)));
        for (int k = 1; k <= steps; ++k)
            best = std::max(best, LaneRadius(angle + sweep * float(k) / float(steps)));
        return best;
    }
    // A cast of `castS` seconds would still be running when the bot has to move.
    inline bool RingCastBlocked(float lead, float half, float omega, float remainingS, float castS, bool running)
    {
        if (running) return true;
        if (!BeamReaches(lead, half, remainingS)) return false;
        float const slack = lead - RunThreshold(half, omega, remainingS);
        return slack < SPOUT_RATE * (castS + SPOUT_REACTION_S);
    }

    // ---- Spout forecast and pre-positioning (2026-11-28, second pass) --------
    // Script timers: Spout 42 s into combat, then 45 s after each cast; after an
    // emerge it comes ~3 s after the bots see him up again (aura off at 60 s, flag
    // off +2 s, Spout timer reset to 2 s at +3 s). Pull 10:25 confirmed: emerged
    // 10:27:50, cast 10:27:53.
    constexpr int32_t SPOUT_FIRST_MS = 42000, SPOUT_EVERY_MS = 45000, SPOUT_AFTER_EMERGE_MS = 3000;
    constexpr int32_t SPOUT_PREP_LEAD_MS = 6000, SPOUT_PREP_GRACE_MS = 4000;
    constexpr int32_t SPOUT_NOT_DUE = 1 << 30;
    // Before the cast every bot but the boss tank stands beside or behind him
    // (he faces his victim), on the run lane, like the player at 130 degrees.
    constexpr float PREP_SIDE = 100.0f * DEG, PREP_TARGET = 125.0f * DEG, PREP_LANE_SLACK = 4.0f;

    // Milliseconds until the next Spout cast starts (negative: overdue).
    // `sinceSpout` / `sinceEmerge` < 0 mean "none this pull".
    inline int32_t SpoutDueIn(int32_t sinceCombat, int32_t sinceSpout, int32_t sinceEmerge)
    {
        if (sinceEmerge >= 0 && (sinceSpout < 0 || sinceEmerge < sinceSpout)) return SPOUT_AFTER_EMERGE_MS - sinceEmerge;
        if (sinceSpout >= 0) return SPOUT_EVERY_MS - sinceSpout;
        if (sinceCombat < 0) return SPOUT_NOT_DUE;
        return SPOUT_FIRST_MS - sinceCombat;
    }
    inline bool SpoutPrepWindow(int32_t dueIn) { return dueIn <= SPOUT_PREP_LEAD_MS && dueIn >= -SPOUT_PREP_GRACE_MS; }
    // Cast start from what a bot sees now: `remainingS` = turning left (+ cast left while casting).
    inline int32_t SpoutStartedAgoMs(float remainingS)
    {
        return int32_t((SPOUT_DURATION_S - std::clamp(remainingS, 0.0f, SPOUT_DURATION_S)) * 1000.0f);
    }
    inline bool PrepMoveNeeded(float facing, float bearing, float radius, float lane)
    {
        return std::fabs(SignedDiff(bearing, facing)) < PREP_SIDE || radius > lane + PREP_LANE_SLACK;
    }
    inline float PrepTarget(float facing, float bearing)
    {
        float const diff = SignedDiff(bearing, facing);
        if (std::fabs(diff) >= PREP_SIDE) return Normalize(bearing);
        return Normalize(facing + (diff >= 0.0f ? PREP_TARGET : -PREP_TARGET));
    }
    // Ring walks: near 180 degrees the shorter way flips as the bot moves; keep counter-clockwise.
    constexpr float RING_WALK_FLIP = 150.0f * DEG;
    inline float RingWalkTurn(float from, float to)
    {
        float const turn = SignedDiff(to, from);
        return std::fabs(turn) > RING_WALK_FLIP ? Normalize(to - from) : turn;
    }

    // ---- Submerge: shared add plan (2026-11-28) ------------------------------
    // Path ends (creature_movement_template point 6): Guardians stop on the outer
    // edge of the ring about 120 degrees apart, Ambushers on the three small platforms.
    constexpr int GUARDIANS = 3, AMBUSHERS = 6;
    constexpr float GUARDIAN_END[GUARDIANS][2] = { { 63.7295f, -432.938f }, { 39.9846f, -388.567f }, { 10.4855f, -427.236f } };
    constexpr float AMBUSHER_END[AMBUSHERS][2] = { { 63.843f, -380.102f }, { 78.4312f, -381.565f }, { 62.2606f, -455.59f },
        { 52.1948f, -457.649f }, { 1.21768f, -459.337f }, { 14.1296f, -458.148f } };
    constexpr float PICKUP_INSET = 4.0f;            // tank waits this far inside the Guardian's path end
    constexpr float AMBUSHER_RANGE = 28.0f;         // ranged stand this close to their Ambusher
    // ... but no closer than this: at 6-9 yd "enemy too close for spell" fled every
    // 3 s and held Atrando's engine for 18 s (pull 2026-11-28 10:27:05).
    constexpr float AMBUSHER_MIN = 16.0f, AMBUSHER_PREFERRED = 23.0f;
    inline bool AmbusherSpotOk(float distance) { return distance >= AMBUSHER_MIN && distance <= AMBUSHER_RANGE; }
    inline float AmbusherSpotScore(float distance, float travel) { return std::fabs(distance - AMBUSHER_PREFERRED) + travel * 0.3f; }
    // Melee only join a Guardian once a tank holds it.
    inline bool MeleeMayHit(bool victimIsTank) { return victimIsTank; }
    // Fifth pass (2026-11-28 14:14 pull, user): a bot a Guardian is hitting runs round
    // the ring to the main tank and stops this close to it; ranged move to finish a
    // Guardian they cannot shoot (9-28 yd, outside its Arcing Smash); add spots 6 yd apart.
    constexpr float KITE_ARRIVED = 4.0f;
    // Sixth pass: min 10 -> 13 yd, outside the wider GUARDIAN_AVOID (only hunters with
    // Misdirection still shoot Guardians).
    constexpr float RANGED_GUARDIAN_MIN = 13.0f, RANGED_GUARDIAN_MAX = 28.0f, RANGED_GUARDIAN_PREFERRED = 22.0f;
    constexpr float ADD_SPOT_SPACING = 6.0f;
    inline bool RangedGuardianSpotOk(float distance) { return distance >= RANGED_GUARDIAN_MIN && distance <= RANGED_GUARDIAN_MAX; }
    // Before: 9 yd. Arcing Smash (28168, the Guardian's EventAI cast every 10-12 s) is a 10 yd
    // cone (radius index 13) plus the Guardian's reach; 9 yd was inside it.
    constexpr float GUARDIAN_AVOID = 12.0f;         // support keeps this far from Guardians (Arcing Smash)
    constexpr uint32_t PLAN_STALE_MS = 70000;

    // ---- Sixth pass (2026-11-28 16:22 pull, user) -------------------------------
    // Ranged DPS kill the Ambushers (ranged adds) until every one is dead; the Guardians
    // (melee adds) are the tanks' and melee's job. Only a hunter with Misdirection running
    // shoots a Guardian (to hand its threat to the main tank).
    inline bool RangedMayTargetGuardian(bool misdirecting) { return misdirecting; }
    // Arcing Smash: spell_cone 82 = 82 degrees in total in front of the Guardian. Melee stand
    // at least BEHIND_MIN off its facing (behind it), BEHIND_SPOT degrees off when they move.
    constexpr float ARCING_SMASH_HALF = 41.0f * DEG, ARCING_SMASH_RANGE = 10.0f;
    constexpr float BEHIND_MIN = 100.0f * DEG, BEHIND_SPOT = 150.0f * DEG;
    inline bool InFrontArc(float facing, float bearingFromAdd, float halfArc) { return std::fabs(SignedDiff(bearingFromAdd, facing)) < halfArc; }
    inline bool BehindOk(float facing, float bearingFromAdd) { return !InFrontArc(facing, bearingFromAdd, BEHIND_MIN); }
    // Support (ranged / healers) keep this far from the path end of a Guardian still walking
    // in: at the end it zone-aggros and hit the nearest player (Knumocke, Welilan, Mahpussissu,
    // Hemo at 16:24:31-35, two of them dead 15 s later).
    constexpr float GUARDIAN_END_AVOID = 16.0f;
    // A kiting bot runs this far past the main tank (away from the Guardian), not to 4 yd in
    // front of it: once taunted the Guardian faced the tank and the kiter, and Arcing Smash
    // killed three bots there at 16:30:55.
    constexpr float KITE_PAST = 8.0f;
    inline void KitePastTank(float gx, float gy, float tx, float ty, float& x, float& y)
    {
        float dx = tx - gx, dy = ty - gy;
        float const len = std::hypot(dx, dy);
        if (len < 0.5f) { dx = 1.0f; dy = 0.0f; }
        else { dx /= len; dy /= len; }
        x = tx + dx * KITE_PAST;
        y = ty + dy * KITE_PAST;
    }
    // The main tank walks to a loose Guardian beyond this distance (it waited under `stay`
    // or for the Guardian to come to it; Ikpi stood 42-57 s per submerge on 16:22).
    constexpr float MAIN_PICKUP_REACH = 7.0f;
    // Out-of-water exit progress: under 1 yd in 4 s, three times, pauses the exit 5 s.
    constexpr float WATER_EXIT_PROGRESS = 1.0f;
    constexpr uint32_t WATER_EXIT_WINDOW_MS = 4000, WATER_EXIT_TRIES = 3, WATER_EXIT_PAUSE_MS = 5000;
    inline bool WaterExitNoProgress(float moved, uint32_t sinceLastMs) { return moved < WATER_EXIT_PROGRESS && sinceLastMs < WATER_EXIT_WINDOW_MS; }

    // ---- Seventh pass (2026-11-28, 17:28 pull) --------------------------------
    // "lurker coordinate" re-asserts an already selected target at most every 3 s
    // (`ageMs` < 0: never attacked this target).
    constexpr int32_t COORDINATE_REPEAT_MS = 3000;
    inline bool CoordinateRepeatDue(int32_t ageMs) { return ageMs < 0 || ageMs >= COORDINATE_REPEAT_MS; }
    // Ground-targeted channels (Rain of Fire, Blizzard, Hurricane, Volley) while any
    // Ambusher lives: the pairs stand apart on their platforms, and the 8-10 s channel
    // roots the caster through Spout / Whirl / Geyser while the focus Ambusher lives on
    // (Rain of Fire 19x on Ambushers in the 17:28 pull; Spread Shot did 437k damage).
    inline bool GroundChannelRefused(bool channeled, bool persistentArea, int ambushersAlive)
    {
        return channeled && persistentArea && ambushersAlive > 0;
    }

    inline float RingRadius(float x, float y) { return std::hypot(x - SPAWN_X, y - SPAWN_Y); }
    inline float RingAngle(float x, float y) { return Normalize(std::atan2(y - SPAWN_Y, x - SPAWN_X)); }
    inline void RingPoint(float angle, float radius, float& x, float& y)
    {
        x = SPAWN_X + std::cos(angle) * radius;
        y = SPAWN_Y + std::sin(angle) * radius;
    }
    inline void PickupSpot(int slot, float& x, float& y)
    {
        float const gx = GUARDIAN_END[slot][0], gy = GUARDIAN_END[slot][1];
        RingPoint(RingAngle(gx, gy), RingRadius(gx, gy) - PICKUP_INSET, x, y);
    }
    // Walking distance around the ring (never across the pool).
    inline float RingTravel(float ax, float ay, float bx, float by)
    {
        float const ra = RingRadius(ax, ay), rb = RingRadius(bx, by);
        float const turn = std::fabs(SignedDiff(RingAngle(bx, by), RingAngle(ax, ay)));
        return turn * std::max(InnerEdge(RingAngle(ax, ay)) + 3.0f, 0.5f * (ra + rb)) + std::fabs(ra - rb);
    }
    // Guardian slot of a Guardian standing (or walking) at x, y: nearest path end.
    inline int GuardianSlot(float x, float y)
    {
        int best = 0;
        for (int g = 1; g < GUARDIANS; ++g)
            if (std::hypot(x - GUARDIAN_END[g][0], y - GUARDIAN_END[g][1]) < std::hypot(x - GUARDIAN_END[best][0], y - GUARDIAN_END[best][1]))
                best = g;
        return best;
    }
    // Shared tank split: cost[t * GUARDIANS + g] = ring travel of tank t to pickup g.
    // With three or more tanks every Guardian gets its own tank (cheapest ordered
    // triple); with fewer, every tank gets at least one and the cheapest doubles up.
    inline void AssignGuardians(float const* cost, int tanks, int out[GUARDIANS])
    {
        for (int g = 0; g < GUARDIANS; ++g) out[g] = -1;
        if (tanks <= 0) return;
        float best = 1e30f;
        int pick[GUARDIANS];
        for (int a = 0; a < tanks; ++a)
            for (int b = 0; b < tanks; ++b)
                for (int c = 0; c < tanks; ++c)
                {
                    pick[0] = a; pick[1] = b; pick[2] = c;
                    bool const distinct = a != b && b != c && a != c;
                    if (tanks >= GUARDIANS && !distinct) continue;
                    if (tanks < GUARDIANS)
                    {
                        bool used[GUARDIANS] = { false, false, false };
                        for (int g = 0; g < GUARDIANS; ++g) used[pick[g]] = true;
                        bool all = true;
                        for (int t = 0; t < tanks; ++t) all = all && used[t];
                        if (!all) continue;
                    }
                    float total = 0.0f;
                    for (int g = 0; g < GUARDIANS; ++g) total += cost[pick[g] * GUARDIANS + g];
                    if (total < best - 0.01f)
                    {
                        best = total;
                        for (int g = 0; g < GUARDIANS; ++g) out[g] = pick[g];
                    }
                }
    }
    // Healers stand between two pickup spots on the inner band (~25 yd from both tanks).
    inline float HealerSubmergeAngle(int healerIndex)
    {
        int const g = ((healerIndex % GUARDIANS) + GUARDIANS) % GUARDIANS;
        int const h = (g + 1) % GUARDIANS;
        float const a = RingAngle(GUARDIAN_END[g][0], GUARDIAN_END[g][1]);
        float const b = RingAngle(GUARDIAN_END[h][0], GUARDIAN_END[h][1]);
        float const span = Normalize(b - a);
        return Normalize(a + (span <= PI ? span : span - TWO_PI) * 0.5f);
    }
    // ---- Add phase v2 (2026-11-28, fourth pass, user design) ------------------
    // One main tank (the boss tank) holds every Guardian; hunters Misdirect any Guardian
    // that is not on it onto it. The other tanks go to the Ambusher pairs the ranged are
    // NOT killing, hold them until both are dead, then come back to the main platform.
    constexpr int PAIRS = 3;   // 0 north-east, 1 south, 2 south-west (AMBUSHER_END 0-1, 2-3, 4-5)
    // Tank spots on the small platforms (VMap floor -19.79, checked with ArenaSpatial):
    // the NE "platform" is an arc; (71, -382) is its south walkway ~7.5 yd from both.
    constexpr float PAIR_TANK_SPOT[PAIRS][2] = { { 71.0f, -382.0f }, { 57.2f, -456.6f }, { 7.7f, -458.7f } };
    constexpr float PAIR_SPOT_ARRIVED = 3.0f;
    inline int AmbusherPair(float x, float y)
    {
        int best = 0;
        for (int k = 1; k < AMBUSHERS; ++k)
            if (std::hypot(x - AMBUSHER_END[k][0], y - AMBUSHER_END[k][1]) < std::hypot(x - AMBUSHER_END[best][0], y - AMBUSHER_END[best][1]))
                best = k;
        return best / 2;
    }
    inline void PairCenter(int pair, float& x, float& y)
    {
        x = 0.5f * (AMBUSHER_END[pair * 2][0] + AMBUSHER_END[pair * 2 + 1][0]);
        y = 0.5f * (AMBUSHER_END[pair * 2][1] + AMBUSHER_END[pair * 2 + 1][1]);
    }
    // cost[t * PAIRS + p]: travel of platform tank t to pair p. Every pair but `focus`
    // gets its own tank (cheapest), out[p] = tank index or -1.
    inline void AssignPlatformTanks(float const* cost, int tanks, int focus, int out[PAIRS])
    {
        for (int p = 0; p < PAIRS; ++p) out[p] = -1;
        int pairs[PAIRS], n = 0;
        for (int p = 0; p < PAIRS; ++p) if (p != focus) pairs[n++] = p;
        if (tanks <= 0 || n == 0) return;
        float best = 1e30f;
        int bestA = -1, bestB = -1;
        for (int a = 0; a < tanks; ++a)
        {
            if (n == 1 || tanks == 1)
            {
                // One pair (or one tank): the cheapest match.
                for (int k = 0; k < n; ++k)
                    if (cost[a * PAIRS + pairs[k]] < best) { best = cost[a * PAIRS + pairs[k]]; bestA = a; bestB = k; }
                continue;
            }
            for (int b = 0; b < tanks; ++b)
            {
                if (a == b) continue;
                float const total = cost[a * PAIRS + pairs[0]] + cost[b * PAIRS + pairs[1]];
                if (total < best) { best = total; bestA = a; bestB = b; }
            }
        }
        if (bestA < 0) return;
        if (n == 1 || tanks == 1) { out[pairs[bestB]] = bestA; return; }
        out[pairs[0]] = bestA;
        out[pairs[1]] = bestB;
    }
    inline bool PairCleared(bool seen, int alive) { return seen && alive <= 0; }
    inline int AmbusherFocusPriority(int pair, int preferredPair, bool stillWalking)
    {
        if (pair == preferredPair) return 0;
        return stillWalking ? 2 : 1;
    }
    // A Guardian not on the main tank is loose: a hunter Misdirects it over.
    inline bool GuardianLoose(bool onMainTank) { return !onMainTank; }

    // Boss tank (fourth pass): Water Bolt killed 7 bots in the 11:56 pull, each 4-7 s
    // after a Whirl had thrown the boss tank from ~19 yd out of his 24.8 yd reach. Close
    // enough that the ~10.5 yd knock-back still lands in reach (even on the wet lip).
    constexpr float BOSS_TANK_MAX_RADIUS = 14.0f;
    inline bool BossTankBand(float angle, float& lo, float& hi)
    {
        lo = InnerEdge(angle) + 0.75f;
        hi = std::min(InnerEdge(angle) + 2.5f, BOSS_TANK_MAX_RADIUS);
        return hi >= lo;
    }
    // Spread the pre-Spout / Whirl moves so bots do not land on one spot (a Geyser hit
    // 10 bots at 11:57:08 after everybody went to the same prep point).
    inline float PrepSpreadTarget(float facing, float bearing, uint32_t slot)
    {
        float const diff = SignedDiff(bearing, facing);
        if (std::fabs(diff) >= PREP_SIDE) return Normalize(bearing);
        float const offset = PREP_SIDE + 10.0f * DEG + float(slot % 6) * 12.0f * DEG;   // 110-170 degrees
        return Normalize(facing + (diff >= 0.0f ? offset : -offset));
    }

    // Ranged kill order during the submerge: Ambushers (immobile, Spread Shot) first.
    inline bool RangedAddBefore(bool guardianA, float hpA, uint32_t guidA, bool guardianB, float hpB, uint32_t guidB)
    {
        if (guardianA != guardianB) return !guardianA;
        if (std::fabs(hpA - hpB) > 0.5f) return hpA < hpB;
        return guidA < guidB;
    }
    // Melee kill order: the boss tank's Guardian first (it must hand him back at 50 s).
    inline bool MeleeAddBefore(bool guardianA, bool bossTanksA, float hpA, uint32_t guidA,
        bool guardianB, bool bossTanksB, float hpB, uint32_t guidB)
    {
        if (guardianA != guardianB) return guardianA;
        if (bossTanksA != bossTanksB) return bossTanksA;
        if (std::fabs(hpA - hpB) > 0.5f) return hpA < hpB;
        return guidA < guidB;
    }

    // Half angular width of the beam for a unit `distance` away with `radius`.
    inline float HalfWidth(float distance, float radius)
    {
        return SPOUT_CONE * 0.5f + std::atan2(std::max(0.5f, radius), std::max(1.0f, distance));
    }

    // How far ahead of the beam the bot must already be moving.
    inline float Lead(float etaSeconds)
    {
        return SPOUT_RATE * (std::max(0.0f, etaSeconds) + SPOUT_REACTION_S) + SPOUT_LEAD_MARGIN;
    }

    // Seconds to reach a water spot `distance` away (run, then a little swim).
    inline float Eta(float distance) { return distance / RUN_SPEED + 0.3f; }

    // `beam`: boss facing; `bearing`: angle boss -> bot; `dir`: +1 / -1 turning,
    // 0 = still casting (direction not chosen yet).
    inline bool SpoutDanger(float beam, float bearing, int dir, float half, float lead)
    {
        float const diff = Normalize(bearing - beam);  // ccw angle from beam to bot
        if (dir == 0)
            return std::min(diff, TWO_PI - diff) <= half + lead;
        float const ahead = dir > 0 ? diff : Normalize(-diff);   // beam travel to reach the bot
        float const behind = TWO_PI - ahead;                      // how far it has gone past
        return ahead <= half + lead || behind <= half + SPOUT_TRAIL;
    }

    // Water spot score: shorter travel first; a melee bot (or the tank) wants melee reach.
    inline float WaterScore(float travel, bool inReach, bool wantsReach)
    {
        return travel + (wantsReach && !inReach ? 25.0f : 0.0f);
    }

    // The boss tank must stay in melee reach in the water (Water Bolt otherwise).
    inline bool WaterSpotAllowed(bool bossTank, bool inReach) { return !bossTank || inReach; }

    // Submerge: is the boss tank due back at its spot?
    inline bool TankReturnDue(uint32_t msSubmerged) { return msSubmerged >= TANK_RETURN_MS; }

    // Add focus: Guardians before Ambushers, then lowest health, then lowest GUID.
    inline bool AddBefore(bool guardianA, float hpA, uint32_t guidA, bool guardianB, float hpB, uint32_t guidB)
    {
        if (guardianA != guardianB) return guardianA;
        if (std::fabs(hpA - hpB) > 0.5f) return hpA < hpB;
        return guidA < guidB;
    }

    // Guardian tank i of n takes guardian (i mod count).
    inline int GuardianFor(int tankIndex, int guardians) { return guardians > 0 && tankIndex >= 0 ? tankIndex % guardians : -1; }

    // Ranged and healers hold the inner band (2026-11-28; was 12-34 yd from him,
    // where Whirl knocked them off the outer edge into the water).
    inline bool SupportNeedsMove(bool inBand, float nearest, bool settled)
    {
        if (nearest < SPREAD_TRIGGER) return true;
        return settled && !inBand;
    }
    inline bool SupportSpotValid(bool inBand, float clearance) { return inBand && clearance >= SPREAD_MIN; }
    // `depth`: yards outside the inner edge pad (0 = right at the inner edge).
    inline float SupportScore(float clearance, float depth, float travel)
    {
        return std::min(clearance, 14.0f) * 10.0f - std::max(0.0f, depth) * 2.0f - travel * 0.25f;
    }

    inline bool ThreatReady(float own, float pet, float tank, bool tankHolds)
    {
        return tankHolds && std::isfinite(own) && std::isfinite(pet) && std::isfinite(tank) &&
            tank > 0.0f && own < tank * THREAT_CAP && pet < tank * THREAT_CAP;
    }

    // ---- "fishlurker" (2026-11-28): four bots fish him up from the Strange Pool ----
    // Verified 2026-11-28: tbcmangos.gameobject 5480025 = GO 184956 "Strange Pool"
    // (type 25 fishing hole, data0 radius 20, ScriptName go_strange_pool, 10% a catch);
    // skill_fishing_base_level 3607 = 300; Fishing rangeIndex 8; SpellMgr refuses
    // Fishing below skill 300 on TBC maps; SkillFail.Possible.FishingPool = 1, so a
    // low-skill cast can still miss (chance = skill - 300 + 5).
    constexpr uint32_t GO_STRANGE_POOL = 184956;
    constexpr float POOL_X = 38.6884f, POOL_Y = -418.089f, POOL_Z = -19.8813f;
    constexpr float POOL_HOLE_RADIUS = 20.0f;      // bobber must land this close to the hole
    constexpr float COMMAND_RANGE = 90.0f;         // requester this close to the pool
    constexpr float BOBBER_MIN = 10.0f, BOBBER_MAX = 20.0f;
    constexpr float FISH_SPOT_ARRIVED = 2.0f;
    constexpr uint32_t FISH_SKILL_MIN = 300, FISH_SKILL_GRANT = 375;
    constexpr uint32_t ITEM_FISHING_POLE = 6256;
    constexpr uint32_t FISH_TIMEOUT_MS = 20u * 60u * 1000u;
    constexpr uint32_t FISH_DEDUPE_MS = 4000;
    // 2026-11-28: four bots fish together (four catches at a time, 10% each), each on
    // its own spot this far from the other fishers' spots.
    constexpr uint32_t FISHER_COUNT = 4;
    constexpr float FISH_SPOT_SPACING = 4.0f;
    // Fishing cast ranks, best first (Master, Artisan, Expert, Journeyman, Apprentice).
    constexpr uint32_t FISHING_SPELLS[] = { 33095, 18248, 7732, 7731, 7620 };

    // Catch chance per bite at the pool (percent): skill must be 300 to cast at all.
    inline int CatchChance(uint32_t skill)
    {
        return skill < FISH_SKILL_MIN ? 0 : std::min(100, int(skill) - int(FISH_SKILL_MIN) + 5);
    }

    // Fisher tiers (lower is better): ready DPS, ready anyone, random-bot DPS that
    // can be given skill/pole, random bot. -1 = cannot fish.
    inline int FisherTier(bool hasSkill, bool hasPole, bool randomBot, bool tankOrHealer)
    {
        if (hasSkill && hasPole) return tankOrHealer ? 1 : 0;
        if (randomBot) return tankOrHealer ? 3 : 2;
        return -1;
    }

    // A dry platform spot is a fishing spot when the bobber band toward the hole
    // (10..20 yd ahead) is water and the band ends inside the hole radius.
    inline bool FishSpotRadiusOk(float spotToHole)
    {
        return spotToHole >= BOBBER_MIN + 1.0f && spotToHole - BOBBER_MIN <= POOL_HOLE_RADIUS - 1.0f;
    }
} }
