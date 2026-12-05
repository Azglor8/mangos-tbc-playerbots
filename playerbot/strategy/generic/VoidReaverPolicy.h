#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

// Pure Void Reaver rules (no server types) so they compile in
// contrib/tests/TempestKeepPolicyChecks.cpp. Values verified 2026-11-15 against
// boss_void_reaver.cpp, tbcmangos.spell_template, the client DBCs (SpellRadius
// 9 = 20 yd, 19 = 18 yd; SpellDuration 27 = 3 s, 32 = 6 s) and the map 550
// collision model. See Server_Commands/Void_Reaver_Raid_Strategy.md.
namespace ai { namespace VoidReaverPolicy
{
    constexpr uint32_t NPC_VOID_REAVER = 19516;
    constexpr uint32_t SPELL_POUNDING = 34162;       // 3 s, 34164 every second: 18 yd around him
    constexpr uint32_t SPELL_ARCANE_ORB = 34172;     // missile at a player > 18 yd away, every 3 s
    constexpr uint32_t SPELL_ORB_BLAST = 34190;      // 20 yd at the impact point, 6 s silence
    constexpr uint32_t SPELL_KNOCK_AWAY = 25778;     // victim, -25% threat, every 30 s
    constexpr uint32_t SPELL_BERSERK = 26662;        // 10 min

    constexpr float PI = 3.14159265f, TWO_PI = 6.2831853f, DEG = PI / 180.0f;

    // Leash centre (105 yd); the floor is flat (z 14.9) to 42 yd, then climbs
    // evenly to 20.2 at 84 yd; the wall stands at ~96 yd. No pillars.
    constexpr float CENTER_X = 432.59f, CENTER_Y = 371.93f, CENTER_Z = 14.9f;
    constexpr float LEASH_RADIUS = 105.0f, SPOT_RADIUS = 72.0f;
    inline float FloorZ(float radius)
    {
        return radius <= 42.0f ? CENTER_Z : std::min(20.2f, CENTER_Z + (radius - 42.0f) * 0.126f);
    }

    constexpr float POUNDING_RADIUS = 18.0f, ORB_MIN_TARGET = 18.0f;
    constexpr float ORB_RADIUS = 20.0f, ORB_CLEAR = 22.5f, ORB_SPEED = 7.0f;
    constexpr float RUN_SPEED = 7.0f;

    // Ranged and healers on two interleaved rings around him, outside Pounding:
    // healers 26 yd (14 yd inside their 40 yd heals), ranged 32 yd.
    constexpr float RING_HEALER = 26.0f, RING_RANGED = 32.0f, RING_MIN = 21.0f, RING_MAX = 37.0f;
    constexpr float SPOT_TOLERANCE = 4.0f, ANCHOR_SHIFT = 6.0f;
    inline float SlotBearing(int index, int count, float offset)
    {
        return offset + TWO_PI * float(std::max(0, index)) / float(std::max(1, count));
    }
    // Healers sit half a slot off the ranged so the two rings never line up.
    inline float HealerOffset(int rangedCount) { return PI / float(std::max(1, rangedCount)); }

    // Before: EscapeInTime compared final travel / RUN_SPEED * 1000 to etaMs + 400.
    // Allow for the bot update and movement launch before the spline gains distance.
    inline float DodgeTravel(float speed, int32_t etaMs)
    {
        return std::max(0.0f, speed) * float(std::max(0, etaMs - 150)) / 1000.0f;
    }

    // Danger ends once the orb has landed (a few hundred ms of slack for the hit).
    inline bool OrbDanger(float distance, int32_t etaMs) { return distance < ORB_CLEAR && etaMs > -300; }

    // Fewer predicted hits win. Depth breaks ties when some hits are unavoidable.
    template<class Orbs, class PositionAtImpact>
    std::pair<int, float> OrbExposure(Orbs const& orbs, PositionAtImpact positionAtImpact)
    {
        std::pair<int, float> exposure{};
        for (auto const& orb : orbs)
        {
            if (!OrbDanger(0.0f, orb.etaMs)) continue;
            auto const point = positionAtImpact(orb.etaMs);
            float const distance = std::hypot(point.x - orb.x, point.y - orb.y, point.z - orb.z);
            if (!OrbDanger(distance, orb.etaMs)) continue;
            ++exposure.first;
            exposure.second += ORB_CLEAR - distance;
        }
        return exposure;
    }

    // Before: all DPS had to stay below 70% of the current tank's threat.
    // Knock Away cuts the holder's threat by 25%. A backup in melee can cover the handoff.
    constexpr float BOSS_THREAT_FLOOR = 2000.0f, KNOCK_AWAY_REMAINING = 0.75f;
    inline bool ThreatReady(float own, float holder, float backup, bool tankHolds, bool inMelee)
    {
        if (!tankHolds || !std::isfinite(own) || !std::isfinite(holder) || holder < BOSS_THREAT_FLOOR)
            return false;

        float const afterKnockAway = std::max(holder * KNOCK_AWAY_REMAINING, backup);
        // Keep headroom below the core's 110% melee and 130% ranged pull thresholds.
        float const cap = inMelee ? 1.0f : 1.15f;
        return own < std::min(holder, afterKnockAway) * cap;
    }
} }
