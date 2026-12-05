#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// Pure Karazhan Fleshbeast (16595) & Greater Fleshbeast (16596) rules,
// no server types, so they can be compiled by contrib/tests/FleshbeastPolicyChecks.cpp.
namespace ai { namespace FleshbeastPolicy
{
    constexpr std::uint32_t NPC_FLESHBEAST = 16595;
    constexpr std::uint32_t NPC_GREATER_FLESHBEAST = 16596;
    // Gaping Maw (29935): 10 yd frontal cone (radius index 13), 1150 physical bleed / 3 s, undispellable.
    // Infectious Poison (29939): 10 yd frontal cone (radius index 13), ~850-1150 instant Nature damage.
    constexpr std::uint32_t SPELL_GAPING_MAW = 29935;
    constexpr std::uint32_t SPELL_INFECTIOUS_POISON = 29939;

    constexpr std::uint32_t PickupVerifyDelayMs = 900;
    inline bool PickupCheckPending(std::uint32_t now, std::uint32_t deadline)
    {
        return deadline != 0 && std::int32_t(deadline - now) > 0;
    }

    constexpr float CONE_RADIUS = 10.0f;
    // MaNGOS PUSH_CONE checks isInFront with M_PI (half-angle pi/2 = 1.5708 rad).
    // Add a small margin so bots on the edge clear it cleanly.
    constexpr float CONE_HALF_ANGLE = 1.65f;
    // Hysteresis between trigger and destination avoids boundary oscillation.
    constexpr float CONE_CLEAR_TRIGGER = 11.5f;
    constexpr float CONE_CLEAR_DIST = 14.5f;
    // Ranged DPS and healers stay outside the frontal cone radius from every Fleshbeast.
    constexpr float SUPPORT_MIN_RANGE = 13.0f;
    constexpr float SUPPORT_IDEAL_RANGE = 16.0f;
    constexpr float SUPPORT_MAX_RANGE = 28.0f;
    constexpr float HEAL_RANGE = 36.0f;
    // Melee DPS stand behind the Fleshbeast to avoid both frontal cones.
    constexpr float MELEE_BEHIND_DIST = 2.8f;
    // Tank turn hysteresis: turn when facing within ~75 deg of raid (dot > 0.25),
    // satisfied once facing away (dot < -0.25).
    constexpr float TANK_FACE_TRIGGER_DOT = 0.25f;
    constexpr float TANK_FACE_SAFE_DOT = -0.25f;
    constexpr float TANK_TURN_DIST = 3.2f;
    // Bounded path limits so corridor searches never drag bots across rooms.
    constexpr float MAX_ESCAPE_PATH = 20.0f;
    constexpr float MAX_POSITION_PATH = 18.0f;
    constexpr float MAX_TANK_TURN_PATH = 10.0f;
    // Non-tank threat cap on Fleshbeasts (Thrash hits 5-10k and one-shots non-tanks).
    constexpr float NON_TANK_THREAT_CAP = 0.85f;
    // Keep Gaping Maw bleed targets topped up (1150/tick in combat and after combat).
    constexpr float HEAL_BLEED_COMBAT_PCT = 88.0f;
    constexpr float HEAL_BLEED_NONCOMBAT_PCT = 95.0f;
    constexpr float DEFENSIVE_BLEED_HP_PCT = 55.0f;

    struct MobCone
    {
        float x = 0.0f, y = 0.0f, o = 0.0f;
        bool heldByTank = false;
    };

    struct Mob
    {
        std::uint64_t id = 0, victim = 0;
        bool skull = false;
        bool greater = false;
        bool victimIsTank = false;
    };

    inline float NormalizeAngleDiff(float diff)
    {
        constexpr float PI = 3.14159265358979323846f;
        while (diff > PI) diff -= 2.0f * PI;
        while (diff < -PI) diff += 2.0f * PI;
        return std::fabs(diff);
    }

    inline bool InFrontalCone(float mobX, float mobY, float mobO, float px, float py,
        float radius = CONE_CLEAR_TRIGGER, float halfAngle = CONE_HALF_ANGLE)
    {
        float const dx = px - mobX, dy = py - mobY;
        float const dist = std::hypot(dx, dy);
        if (dist > radius) return false;
        // Standing essentially on top of the mob's centre is unsafe regardless of facing.
        if (dist < 0.5f) return true;
        float const angleToPoint = std::atan2(dy, dx);
        return NormalizeAngleDiff(angleToPoint - mobO) <= halfAngle;
    }

    // An escape can start inside a cone, but must move outward until it
    // clears it. It may neither enter another cone nor re-enter one it left.
    inline bool HunterStepConeSafe(MobCone const& m, float ax, float ay, float bx, float by)
    {
        if (!InFrontalCone(m.x, m.y, m.o, bx, by)) return true;
        if (!InFrontalCone(m.x, m.y, m.o, ax, ay)) return false;
        return std::hypot(bx - m.x, by - m.y) >= std::hypot(ax - m.x, ay - m.y);
    }

    inline bool HunterFiringSpot(float distance, float near, float far)
    {
        return distance >= near + 1.0f && distance <= far - 1.0f;
    }

    // Distance to the closest engaged Fleshbeast.
    inline float NearestMobDistance(std::vector<MobCone> const& mobs, float px, float py)
    {
        float best = 999.0f;
        for (MobCone const& m : mobs)
            best = std::min(best, std::hypot(px - m.x, py - m.y));
        return best;
    }

    // True if (px, py) is inside ANY Fleshbeast's frontal cone.
    inline bool InAnyFrontalCone(std::vector<MobCone> const& mobs, float px, float py,
        float radius = CONE_CLEAR_TRIGGER)
    {
        for (MobCone const& m : mobs)
            if (InFrontalCone(m.x, m.y, m.o, px, py, radius))
                return true;
        return false;
    }

    // Ranged/healers are unsafe if inside any Fleshbeast's frontal cone OR within SUPPORT_MIN_RANGE
    // (because a Fleshbeast can turn or target-switch and instantly spray Infectious Poison / Gaping Maw).
    inline bool SupportNeedsMove(std::vector<MobCone> const& mobs, float px, float py)
    {
        if (mobs.empty()) return false;
        return NearestMobDistance(mobs, px, py) < SUPPORT_MIN_RANGE || InAnyFrontalCone(mobs, px, py, CONE_CLEAR_TRIGGER);
    }

    // Score a candidate support spot: outside all cones and >= SUPPORT_IDEAL_RANGE wins,
    // breaking ties by shorter travel distance.
    inline float SupportSpotScore(std::vector<MobCone> const& mobs, float px, float py, float travel)
    {
        float const nearest = NearestMobDistance(mobs, px, py);
        bool const inCone = InAnyFrontalCone(mobs, px, py, CONE_CLEAR_DIST);
        float const conePenalty = inCone ? -100.0f : 0.0f;
        return conePenalty + std::min(nearest, SUPPORT_IDEAL_RANGE) * 10.0f - travel;
    }

    inline bool SupportSpotWorthIt(bool beforeInCone, float beforeDist, bool afterInCone, float afterDist)
    {
        if (beforeInCone && !afterInCone) return true;
        if (afterInCone && !beforeInCone) return false;
        return afterDist >= SUPPORT_IDEAL_RANGE || afterDist >= beforeDist + 2.0f;
    }

    // Cosine of angle between mob's facing vector and vector from mob toward raid centroid.
    // > TANK_FACE_TRIGGER_DOT means the mob is facing toward the raid and should be turned.
    inline float MobFacingRaidDot(float mobX, float mobY, float mobO, float raidX, float raidY)
    {
        float const dx = raidX - mobX, dy = raidY - mobY;
        float const len = std::hypot(dx, dy);
        if (len < 1.0f) return 0.0f;
        return (std::cos(mobO) * dx + std::sin(mobO) * dy) / len;
    }

    inline bool TankShouldTurnMob(float mobX, float mobY, float mobO, float raidX, float raidY)
    {
        return MobFacingRaidDot(mobX, mobY, mobO, raidX, raidY) > TANK_FACE_TRIGGER_DOT;
    }

    // Compute the desired tank spot on the opposite side of the mob from the raid centroid.
    inline void TankTurnSpot(float mobX, float mobY, float raidX, float raidY, float dist, float& outX, float& outY)
    {
        float const dx = mobX - raidX, dy = mobY - raidY;
        float const len = std::hypot(dx, dy);
        if (len < 0.01f) { outX = mobX + dist; outY = mobY; return; }
        outX = mobX + (dx / len) * dist;
        outY = mobY + (dy / len) * dist;
    }

    // Compute the spot directly behind a Fleshbeast for melee DPS.
    inline void MeleeBehindSpot(float mobX, float mobY, float mobO, float dist, float& outX, float& outY)
    {
        outX = mobX - std::cos(mobO) * dist;
        outY = mobY - std::sin(mobO) * dist;
    }

    // Non-tank DPS wait if a Fleshbeast is not held by a tank while a living tank exists,
    // or if it is currently hitting the bot itself (don't generate more threat on a Thrash mob).
    inline bool DpsShouldHoldDamage(bool mobHeldByTank, bool anyTankAlive, bool mobOnSelf)
    {
        if (!anyTankAlive) return false;
        return !mobHeldByTank || mobOnSelf;
    }

    // Assign engaged Fleshbeasts to living tanks (main tank first).
    // Priority:
    //  1) On 2+ mobs, skull goes to main tank (index 0).
    //  2) Any mob currently loose on a non-tank is urgently claimed by a free tank
    //     (so a loose Fleshbeast never kills mages/healers while both tanks stack on one mob).
    //  3) Tanks keep a mob they already hold (prevents swapping).
    //  4) Remaining unassigned mobs go to remaining free tanks.
    // On a 1-mob pull: only tank 0 (or whichever tank holds it) is assigned; if loose on a
    // non-tank, main tank (index 0) is assigned to taunt it immediately.
    inline std::vector<std::uint64_t> AssignTanks(std::vector<std::uint64_t> const& tanks, std::vector<Mob> const& mobs)
    {
        std::vector<std::uint64_t> assigned(tanks.size(), 0);
        if (tanks.empty() || mobs.empty()) return assigned;
        std::vector<bool> taken(mobs.size(), false);
        auto claim = [&](std::size_t t, std::size_t m) { assigned[t] = mobs[m].id; taken[m] = true; };

        // Single mob: keep it on whichever tank already holds it, else main tank (index 0).
        if (mobs.size() == 1)
        {
            for (std::size_t t = 0; t < tanks.size(); ++t)
                if (mobs[0].victim == tanks[t]) { claim(t, 0); return assigned; }
            claim(0, 0);
            return assigned;
        }

        // 2+ mobs: skull stays on main tank.
        for (std::size_t m = 0; m < mobs.size() && !assigned[0]; ++m)
            if (mobs[m].skull) claim(0, m);

        // Preserve existing tank ownership so split tanks never swap.
        for (std::size_t t = 0; t < tanks.size(); ++t)
            for (std::size_t m = 0; m < mobs.size() && !assigned[t]; ++m)
                if (!taken[m] && mobs[m].victim == tanks[t]) claim(t, m);

        // Claim loose mobs (hitting non-tanks or nobody), Greater Fleshbeast first.
        for (bool const greaterPass : {true, false})
            for (std::size_t m = 0; m < mobs.size(); ++m)
                if (!taken[m] && !mobs[m].victimIsTank && mobs[m].greater == greaterPass)
                    for (std::size_t t = 0; t < tanks.size(); ++t)
                        if (!assigned[t]) { claim(t, m); break; }

        // Any remaining untaken mob (e.g. second mob stacked on tank 0) goes to a free tank.
        for (std::size_t t = 0; t < tanks.size(); ++t)
            for (std::size_t m = 0; m < mobs.size() && !assigned[t]; ++m)
                if (!taken[m]) claim(t, m);

        return assigned;
    }
} }
