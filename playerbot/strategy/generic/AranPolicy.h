#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// Pure Shade of Aran rules shared by production and contrib/tests/AranStrategyChecks.ps1.
namespace ai { namespace AranPolicy
{
    // Arcane Explosion 29973: locally verified 21-yard damage radius.
    constexpr float EXPLOSION_RADIUS = 21.0f;
    // Escape below this; destinations sit on SAFE. The gap is hysteresis: before
    // 2026-10-14 escape began below 24 yards, so bots stopping at ~23 yards
    // re-triggered the reaction forever, losing casts and heals.
    constexpr float EXPLOSION_ESCAPE = 22.5f;
    constexpr float EXPLOSION_SAFE = 26.5f;
    // Inside a Blizzard patch counts from +1 yard; destinations need +2.
    constexpr float BLIZZARD_INSIDE = 1.0f, BLIZZARD_CLEAR = 2.0f;
    // Escape watchdog: no 1-yard progress within 1.2 s of launching = trapped.
    constexpr uint32_t STALL_MS = 1200, LAUNCH_WINDOW_MS = 4000, TRAPPED_MS = 2500, NO_DESTINATION_MS = 1000;
    constexpr float STALL_PROGRESS = 1.0f;
    // Immunity is only spent in the last moments of an Explosion that will hit.
    constexpr uint32_t IMMUNITY_WINDOW_MS = 2500;

    // Private Library Door (-11189.5, -1880.9, 39.7 yd from the centre) locks on
    // aggro. Bots still at or behind it have no LoS to any room spot, so before
    // 2026-10-31 every position was rejected and the encounter's movement gate
    // froze them there: 4-5 of 9 bots idle for whole pulls on 30-31 Oct. The farthest traced
    // in-room spot was 28.4 yd; the door only blocks LoS, not server movement.
    constexpr float LIBRARY_RADIUS = 30.5f;
    inline bool OutsideLibrary(float fromCentre) { return fromCentre > LIBRARY_RADIUS; }

    // Wreath and Explosion forbid moving, so a ranged bot can only use a target
    // it already reaches. Holding focus on a farther elemental cost three bots
    // 10.7 s of damage on 31 Oct. Every nuke the bots use reaches 30 yards.
    constexpr float LOCKED_REACH = 30.0f;
    inline bool ReachableWhileLocked(bool locked, float distance) { return !locked || distance <= LOCKED_REACH; }

    // Mass Polymorph (below 20 % mana) leaves the raid unable to act until the
    // ~6800 fire Pyroblast lands, so the drink window opens too late to brace:
    // one shield in the 31 Oct kill, and a healer died from 96 % with under 7100
    // health. Aran drinks once, and his mana falls about 0.4 %/s.
    constexpr float BRACE_MANA_PCT = 23.0f;
    inline bool BraceBeforePolymorph(float manaPct, bool polymorphSeen) { return !polymorphSeen && manaPct <= BRACE_MANA_PCT; }

    // Interrupt on the *projected* health after the cast, not the health now.
    // Until 2026-11-04 the rule was "recipient <= 50 % now": a 4.4k Fireball or
    // 3.6k Frostbolt on an 8k cloth bot at 100 % was never interrupted, and
    // Missiles were only cut after two of five ticks (claims 3-5 s into the 5 s
    // channel). That pull: 8 interrupts for ~50 casts, three deaths. Hits are the
    // 2026-11-04 damage log maxima on 8.0-8.3k health bots.
    constexpr uint32_t SPELL_FIREBALL = 29953, SPELL_FROSTBOLT = 29954, SPELL_MISSILES = 29955;
    constexpr float FIREBALL_HIT = 4500.0f, FROSTBOLT_HIT = 4000.0f, MISSILE_TICK_HIT = 1750.0f;
    constexpr uint32_t MISSILE_TICK_MS = 1000;
    // Projected health at or below this after the hit -> interrupt. A big tank
    // pool (e.g. 18k bear: Fireball leaves 75 %) is still healed through.
    constexpr float INTERRUPT_FLOOR_PCT = 50.0f;
    inline float ExpectedHit(uint32_t spellId, uint32_t remainingMs)
    {
        switch (spellId)
        {
            case SPELL_FIREBALL: return FIREBALL_HIT;
            case SPELL_FROSTBOLT: return FROSTBOLT_HIT;
            case SPELL_MISSILES: return MISSILE_TICK_HIT * float(std::max<uint32_t>(1, (remainingMs + MISSILE_TICK_MS - 1) / MISSILE_TICK_MS));
            default: return 0.0f;
        }
    }
    inline bool InterruptWorthy(float healthPct, float maxHealth, float expectedHit)
    {
        if (maxHealth <= 0.0f) return true;
        return healthPct - expectedHit * 100.0f / maxHealth <= INTERRUPT_FLOOR_PCT;
    }

    // Circular Blizzard (29952 -> 29951): the 17161 carrier walks a ~16-yard
    // circle round the library centre (~4.5 yd/s, one lap ~22 s) and every 2 s
    // drops a 13-yard, 10-second patch (1313 dmg / 2 s, -66 % speed) 13 yards
    // behind its *orientation* (TARGET_LOCATION_CASTER_BACK). The patches are
    // owned by the carrier, not Aran.
    // 2026-10-25 live pull: the carrier is a combat creature, so
    // Unit::SelectHostileTarget turns it to face its top-threat player every
    // update (SetInFront). Its orientation tracked that player (Celsilla 1.3 deg
    // mean error over 90 s, later Oberek 7.8 deg), not its walking heading, so
    // each patch lands on the far side of the carrier from that player. With the
    // player inside the carrier circle every patch lands outward (~26-29 yd from
    // the centre, near the wall); a player standing outside the circle drags the
    // patches inward over Aran and the caster ring. The old heading-based
    // forecast put pulses ~20 yd out on the wrong arc.
    constexpr float PI = 3.14159265f;
    constexpr float BLIZZARD_RADIUS = 13.0f, BLIZZARD_BACK = 13.0f, PULSE_S = 2.0f;
    constexpr float WALL_RADIUS = 29.5f;         // patch centres clamp at the library wall (observed max ~29.9)
    constexpr int FORECAST_PULSES = 4;           // 0 (collision-checked), then the next three ticks
    constexpr float ESCAPE_ETA = 2.0f;           // escape/avoid hard: live + landing within 2 s
    constexpr float AVOID_ETA = 4.0f;            // routine relocation when covered within 4 s
    constexpr float CLEAR_HORIZON = 8.0f;        // destinations prefer spots clear this long
    // Support band while Blizzard runs: inside the carrier circle (~15.6 yd) a
    // carrier facing you always drops its patch outward, away from the raid.
    // 10.5 yd from Aran keeps casters outside his 9-yard Counterspell.
    constexpr float COUNTERSPELL_CLEAR = 10.5f, INNER_BAND = 13.5f;
    struct Pulse { float x, y, eta; };
    // Travel sense round the centre (rx, ry): +1 counter-clockwise, -1 clockwise,
    // from a carrier at (cx, cy) moving along (hx, hy).
    inline float TravelSense(float rx, float ry, float cx, float cy, float hx, float hy)
    {
        return (cx - rx) * hy - (cy - ry) * hx >= 0.0f ? 1.0f : -1.0f;
    }
    // Patch centre BLIZZARD_BACK behind a carrier at (px, py) that faces (fx, fy).
    inline Pulse BehindFacing(float rx, float ry, float px, float py, float fx, float fy, float eta)
    {
        float dx = px - fx, dy = py - fy, len = std::hypot(dx, dy);
        if (len < 0.5f) { dx = px - rx; dy = py - ry; len = std::max(0.5f, std::hypot(dx, dy)); }
        float x = px + dx / len * BLIZZARD_BACK, y = py + dy / len * BLIZZARD_BACK;
        float const d = std::hypot(x - rx, y - ry);
        if (d > WALL_RADIUS) { x = rx + (x - rx) * WALL_RADIUS / d; y = ry + (y - ry) * WALL_RADIUS / d; }
        return { x, y, eta };
    }
    // Predicted patch centres for the next FORECAST_PULSES-1 ticks (the first in
    // `firstEta` seconds) of a carrier at (cx, cy) travelling with `sense` at
    // `speed` round (rx, ry) while it keeps facing its threat target (fx, fy).
    inline std::vector<Pulse> ForecastFacing(float rx, float ry, float cx, float cy, float sense, float speed,
        float fx, float fy, float firstEta = PULSE_S)
    {
        std::vector<Pulse> pulses;
        float const r = std::max(1.0f, std::hypot(cx - rx, cy - ry)), theta = std::atan2(cy - ry, cx - rx), omega = speed / r;
        for (int k = 1; k < FORECAST_PULSES; ++k)
        {
            float const t = firstEta + (k - 1) * PULSE_S, th = theta + sense * omega * t;
            pulses.push_back(BehindFacing(rx, ry, rx + r * std::cos(th), ry + r * std::sin(th), fx, fy, t));
        }
        return pulses;
    }
    // Which unit the carrier faces. 2026-11-26 pull: the trace showed the carrier
    // with no victim all fight (victim=none) while SetInFront kept its orientation
    // within 0-5 deg of a healer inside the circle, yet all nine bots, melee at
    // Aran's feet included, escaped together every ~3 s in every Blizzard (~150
    // escapes, 5 real Blizzard hits). Every escape cancelled a cast and blocked
    // attacks, and the elementals lost almost no health in their first 11 s.
    // A face point fitted to those escapes lay outside the room (33-39 yd), so
    // the forecast had a face that the carrier was not facing. Only accept a
    // candidate the carrier's orientation actually points at.
    constexpr float FACE_TOLERANCE = 0.44f;      // ~25 deg; live alignment was 0-17 deg
    inline float AngleGap(float a, float b)
    {
        float d = std::fmod(std::fabs(a - b), 2.0f * PI);
        return d > PI ? 2.0f * PI - d : d;
    }
    // Bearing error from the carrier at (cx, cy) with orientation o to (fx, fy);
    // a negative value means the point cannot be judged (on top of the carrier).
    inline float FacingError(float cx, float cy, float o, float fx, float fy)
    {
        if (std::hypot(fx - cx, fy - cy) < 0.5f) return -1.0f;
        return AngleGap(std::atan2(fy - cy, fx - cx), o);
    }
    inline bool FacesToward(float cx, float cy, float o, float fx, float fy)
    {
        float const gap = FacingError(cx, cy, o, fx, fy);
        return gap >= 0.0f && gap <= FACE_TOLERANCE;
    }
    // Fallback without a threat target: the carrier faces its heading `o`.
    inline std::vector<Pulse> Forecast(float rx, float ry, float cx, float cy, float o, float speed, float firstEta = PULSE_S)
    {
        std::vector<Pulse> pulses;
        float const r = std::max(1.0f, std::hypot(cx - rx, cy - ry));
        float const theta = std::atan2(cy - ry, cx - rx);
        float const dir = TravelSense(rx, ry, cx, cy, std::cos(o), std::sin(o));
        float const omega = speed / r;
        for (int k = 1; k < FORECAST_PULSES; ++k)
        {
            float const t = firstEta + (k - 1) * PULSE_S, th = theta + dir * omega * t, heading = th + dir * PI * 0.5f;
            pulses.push_back({ rx + r * std::cos(th) - std::cos(heading) * BLIZZARD_BACK,
                ry + r * std::sin(th) - std::sin(heading) * BLIZZARD_BACK, t });
        }
        return pulses;
    }
    // Seconds until the carrier aura's next periodic tick (ticks every PULSE_S
    // from application), from the holder's elapsed time.
    inline float NextPulseEta(int32_t maxDuration, int32_t duration)
    {
        int32_t const pulseMs = int32_t(PULSE_S * 1000.0f), elapsed = std::max<int32_t>(0, maxDuration - duration);
        return float(pulseMs - elapsed % pulseMs) / 1000.0f;
    }
    // Destination penalty: prefer spots that stay clear longest (the arc the
    // trail has just left, ahead of the carrier) over the nearest gap.
    // Routine moves additionally reject spots swept within AVOID_ETA (they would
    // re-trigger relocation at once).
    inline float ClearPenalty(float clearFor) { return (CLEAR_HORIZON - std::min(clearFor, CLEAR_HORIZON)) * 3.0f; }

    inline bool Stalled(float progress, uint32_t sinceLaunch)
    {
        return sinceLaunch >= STALL_MS && sinceLaunch < LAUNCH_WINDOW_MS && progress < STALL_PROGRESS;
    }
    // Last resort when every collision-checked spot is rejected during Explosion.
    // 2026-11-17: a core vmap regression (BIH.h rejected the +inf "inside this WMO"
    // ray) made IsOutdoors() true for the whole library, so GetAranPosition found
    // nothing and all nine bots stood at Aran's feet through two Explosions
    // (47 no_escape_destination, 0 escapes; 137 escapes on 2026-11-13). Run
    // straight away from Aran to EXPLOSION_SAFE, turning in 22.5-degree steps
    // either side until the spot stays inside the room. Pure geometry, no vmaps.
    constexpr float ROOM_RADIUS = 28.0f;
    inline bool ExplosionFallback(float rx, float ry, float bossX, float bossY, float botX, float botY, float& x, float& y)
    {
        float const dx = botX - bossX, dy = botY - bossY;
        // A bot on top of Aran (Magnetic Pull) runs away from the centre, else +X.
        float const away = std::hypot(dx, dy) > 0.5f ? std::atan2(dy, dx) :
            (std::hypot(bossX - rx, bossY - ry) > 0.5f ? std::atan2(bossY - ry, bossX - rx) : 0.0f);
        for (int step = 0; step <= 8; ++step)
            for (int side : { 1, -1 })
            {
                if (step == 0 && side < 0) continue;
                float const a = away + side * step * PI / 8.0f;
                float const px = bossX + std::cos(a) * EXPLOSION_SAFE, py = bossY + std::sin(a) * EXPLOSION_SAFE;
                if (std::hypot(px - rx, py - ry) <= ROOM_RADIUS) { x = px; y = py; return true; }
            }
        return false;
    }
    // Can a bot `distance` yards from Aran clear the radius before it lands?
    inline bool CanOutrun(float distance, float speed, uint32_t remainingMs)
    {
        float const needed = EXPLOSION_RADIUS + 0.5f - distance;
        return needed <= 0.0f || speed * remainingMs / 1000.0f >= needed + 1.0f;
    }
    // Candidate rings. Before 2026-10-14 melee only tried a 3-yard ring: a 13-yard
    // Blizzard patch over Aran rejected every spot and the bot stood in it.
    // 2026-10-25: support escapes try the inner band (11.5/12.5) before the outer
    // ring; outer spots are last resort (see OuterPenalty).
    inline std::vector<float> Radii(bool explosion, bool support, bool emergency)
    {
        if (explosion) return { EXPLOSION_SAFE, 25.0f };
        if (support) return emergency ? std::vector<float>{ 11.5f, 12.5f, 15.0f, 19.0f, 23.0f } : std::vector<float>{ 11.5f, 12.5f };
        return emergency ? std::vector<float>{ 3.0f, 6.0f, 10.0f, 14.0f, 17.0f } : std::vector<float>{ 3.0f };
    }
    // While Blizzard runs, a support spot outside the carrier circle is where the
    // patches land and, if the carrier targets that bot, pulls them over the raid.
    inline float OuterPenalty(float fromCentre)
    {
        return fromCentre > INNER_BAND ? 10.0f + (fromCentre - INNER_BAND) * 2.0f : 0.0f;
    }
    // Support spot out of place: inside Counterspell or (during Blizzard) outside the band.
    inline bool SupportMisplaced(float fromBoss, float fromCentre, bool blizzard)
    {
        return fromBoss < COUNTERSPELL_CLEAR - 0.5f || (blizzard && fromCentre > INNER_BAND + 1.0f);
    }
} }
