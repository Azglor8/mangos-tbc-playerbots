#pragma once
#include <algorithm>
#include <cmath>

// Pure Curator rules shared by production and contrib/tests/CuratorStrategyChecks.ps1.
namespace ai { namespace CuratorPolicy
{
    constexpr float PI = 3.141592654f;
    // Support (ranged/healer) ring around Curator, measured from the boss.
    constexpr float SUPPORT_INNER = 14.0f;     // closer than this: walk back out of the melee pack
    constexpr float SUPPORT_OUTER = 27.0f;     // farther than this: come back into spell range
    constexpr float SUPPORT_SPACING = 10.0f;   // Arcing Sear jump distance between supports
    constexpr float SUPPORT_PLACEMENT = 11.0f; // destination buffer (hysteresis over SUPPORT_SPACING)
    constexpr float HEALER_RADIUS = 18.0f, RANGED_RADIUS = 22.0f;
    // Bolt tank counts only once it is actually on Curator with real threat.
    constexpr float OFF_READY_RANGE = 10.0f, OFF_READY_SHARE = 0.25f;

    inline bool HasThreatLead(float own, float rival, float margin)
    {
        return own > 0.0f && own > rival * margin;
    }

    // Hateful Bolt hits the second threat; it is never cast during Evocation.
    // A missing/unestablished bolt tank must not freeze all boss damage (the
    // old min(main, off) cap was zero when the bolt tank had no threat).
    inline bool OffReady(bool offAlive, float offDistance, float off, float main)
    {
        return offAlive && offDistance <= OFF_READY_RANGE && main > 0.0f && off >= main * OFF_READY_SHARE;
    }
    inline bool ThreatAllowed(float own, float main, float off, bool isMain, bool isOff, bool offReady, bool evocation)
    {
        if (isMain) return true;
        if (main <= 0.0f) return false;
        if (isOff) return own < main * 0.90f;
        if (evocation) return own < main * 0.95f;
        if (offReady) return own < std::min(main * 0.90f, off * 0.92f);
        return own < main * 0.85f;
    }

    // Deterministic support slot: an arc behind Curator (opposite the main
    // tank, where the melee pack is not), evenly spaced by rank. Every bot
    // derives the same layout from live positions, so slots never collide.
    inline float SlotAngle(unsigned rank, unsigned count, float tankAngle)
    {
        count = std::max(1u, count);
        float const step = std::min(2.0f * PI / count, 50.0f * PI / 180.0f);
        return tankAngle + PI + (float(rank) - float(count - 1) * 0.5f) * step;
    }
    inline bool SupportMisplaced(float bossDistance, bool settled)
    {
        return settled && (bossDistance < SUPPORT_INNER || bossDistance > SUPPORT_OUTER);
    }
} }
