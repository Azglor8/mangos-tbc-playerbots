#pragma once
#include <cmath>
#include <cstdint>

namespace ai { namespace AttumenPolicy
{
    inline bool ThreatReady(float own, float pet, float tank, bool tankVictim, std::uint32_t age, bool mounted)
    {
        return tankVictim && (!mounted || age >= 3000) && std::isfinite(own) && std::isfinite(pet) &&
            std::isfinite(tank) && tank > 0.0f && own < tank * 0.95f && pet < tank * 0.95f;
    }
    inline bool MountPending(bool horse, bool rider, float horseHealth, float riderHealth)
    {
        return horse && rider && (horseHealth <= 25.0f || riderHealth <= 25.0f);
    }
    // A ranged damage dealer that cannot see its focus target, or stands beyond
    // spell range, must walk to its stack slot; the encounter multiplier blocks
    // the generic reach-spell movement that would otherwise fix this.
    inline bool RangedNeedsCloser(bool lineOfSight, float distance)
    {
        return !lineOfSight || !(distance <= 30.0f);
    }
    inline bool Behind(float bossX, float bossY, float facing, float x, float y, bool close)
    {
        float const dx = x - bossX, dy = y - bossY;
        float const distance = std::sqrt(dx * dx + dy * dy);
        // A wide rear cone leaves margin for facing jitter and the frontal cleave.
        return distance > 1.0f && (!close || distance < 7.5f) &&
            dx * std::cos(facing) + dy * std::sin(facing) < -distance * 0.35f;
    }
    inline void Position(float bossX, float bossY, float angle, float radius, float& x, float& y)
    {
        x = bossX + std::cos(angle) * radius;
        y = bossY + std::sin(angle) * radius;
    }
} }
