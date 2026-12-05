#pragma once
#include <algorithm>
#include <cmath>

// Pure Maiden of Virtue geometry/threat rules (no server types) so they can
// be compiled by contrib/tests/MaidenPolicyChecks.cpp.
namespace ai { namespace MaidenPolicy
{
    // SpellRadius.dbc index 32 used by Holy Ground 29512.
    constexpr float HOLY_GROUND_RADIUS = 12.0f;
    // SpellTargetMgr::GetJumpRadius(32445) overrides the generic 10 yd chain radius.
    constexpr float HOLY_WRATH_JUMP = 7.0f;
    // Support starts moving below these values and targets the larger spacing,
    // so neighbours do not oscillate on the boundary.
    constexpr float SUPPORT_INNER_TRIGGER = 13.5f, SUPPORT_INNER = 15.0f;
    constexpr float SUPPORT_OUTER_TRIGGER = 30.0f, SUPPORT_OUTER = 27.0f;
    constexpr float SUPPORT_SPACING_TRIGGER = 8.0f, SUPPORT_SPACING = 9.5f;
    constexpr float MELEE_SPACING_TRIGGER = 7.0f, MELEE_SPACING = 8.0f;
    constexpr float HEAL_RANGE = 30.0f;
    constexpr float THREAT_CAP = 0.90f;

    inline bool SupportNeedsMove(float bossDistance, float nearestMember, bool settled)
    {
        if (nearestMember < SUPPORT_SPACING_TRIGGER) return true;
        return settled && (bossDistance < SUPPORT_INNER_TRIGGER || bossDistance > SUPPORT_OUTER_TRIGGER);
    }
    inline bool MeleeNeedsMove(float nearestMember) { return nearestMember < MELEE_SPACING_TRIGGER; }
    inline bool SupportSpotValid(float bossDistance, float clearance)
    {
        return bossDistance >= SUPPORT_INNER && bossDistance <= SUPPORT_OUTER && clearance >= SUPPORT_SPACING;
    }
    // A melee move is only worth it when it actually breaks the chain link or
    // clearly improves the worst neighbour distance.
    inline bool MeleeSpotWorthIt(float before, float after)
    {
        return after >= MELEE_SPACING || after >= before + 2.0f;
    }
    // Maiden leashes at x > -10924 && y > -2071 (boss_maiden_of_virtue.cpp).
    // Keep support inside the chamber, clear of that doorway.
    inline bool InDoorway(float x, float y) { return x > -10926.0f && y > -2073.0f; }
    // Melee stands inside Maiden's 4.8 combat reach; one yard inside the real reach.
    inline float MeleeRadius(float meleeReach) { return std::max(2.0f, meleeReach - 1.5f); }
    inline bool RearArc(float bossX, float bossY, float facing, float x, float y)
    {
        return (x - bossX) * std::cos(facing) + (y - bossY) * std::sin(facing) < 0.0f;
    }
    inline float SupportScore(float clearance, float bossDistance, float travel, bool healer)
    {
        float const preferred = healer ? 18.0f : 21.0f;
        return std::min(clearance, 12.0f) * 10.0f - std::fabs(bossDistance - preferred) * 1.0f - travel * 0.25f;
    }
    inline float MeleeScore(float clearance, bool rear, float travel)
    {
        return std::min(clearance, 10.0f) * 10.0f + (rear ? 5.0f : 0.0f) - travel * 0.5f;
    }
    inline bool ThreatReady(float own, float pet, float tank, bool tankVictim)
    {
        return tankVictim && std::isfinite(own) && std::isfinite(pet) && std::isfinite(tank) &&
            tank > 0.0f && own < tank * THREAT_CAP && pet < tank * THREAT_CAP;
    }
} }
