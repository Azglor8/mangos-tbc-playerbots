#pragma once
#include <cmath>
#include <cstdint>

// Pure rules for walking through The Crucible (Tempest Keep: The Eye, map 550, Void
// Reaver's room) on its outer ring without pulling the idle trash or Void Reaver.
// No server types, so contrib/tests/CrucibleRingPolicyChecks.cpp compiles it alone.
//
// Room geometry (2026-11-27, tools/ArenaSpatial.py --map 550, 24 rays from the centre):
//   inner floor  r <= 42      z 14.9
//   ramp         r 42 .. 84   z 14.9 -> 20.2 (VoidReaverPolicy::FloorZ uses the same slope)
//   outer ring   r 84 .. 92+  z 20.2; wall at r 92-96 (45/165/225/345 deg), deeper alcoves
//                to r 100-120; entrance corridor near 285-315 deg, ramp up to z 30 at 90 deg.
// Spawns (tbcmangos.creature, map 550): 8 Crystalcore Mechanic 20052, 4 Sentinel 20041,
// 3 Devastator 20040, 6 Tempest-Smith 20042 at r 36-67; Void Reaver 19516 at r 32.6,
// 105 deg. Detection 28 (trash) / 50 (Void Reaver).
// Aggro (Unit::GetAttackDistance, UnitAI::DetectOrAttack): 3D centre distance <=
//   Detection + (creature level - player level), i.e. ~30 yd for the trash and ~53 yd for
//   Void Reaver against a level 70 bot. At r 88.5 the ring clears every idle mob except
//   the Smith/Devastator pack at 330 deg (r 59-67): 316-348 deg are inside its radius, and
//   Void Reaver (105 deg) is cleared by under a yard (the ramp top at r 84 pulls him), so a ring spot is picked per angle from several radii
//   by the live clearance of every idle mob. Past that pack only the outer edge (r 92-100,
//   ~33 yd) is clear; the margin is kept small (2.5 yd) because the core check is exact.
namespace ai { namespace CrucibleRingPolicy
{
    constexpr std::uint32_t MAP_THE_EYE = 550;
    constexpr std::uint32_t NPC_VOID_REAVER = 19516, NPC_CRYSTALCORE_DEVASTATOR = 20040,
        NPC_CRYSTALCORE_SENTINEL = 20041, NPC_TEMPEST_SMITH = 20042, NPC_CRYSTALCORE_MECHANIC = 20052;

    constexpr float CENTER_X = 432.59f, CENTER_Y = 371.93f;
    // Inside the room: within this radius of the centre and on the room's floors.
    constexpr float ROOM_RADIUS = 135.0f, ROOM_MIN_Z = 13.0f, ROOM_MAX_Z = 25.0f;
    // Ring floor and the radii tried for a ring spot (preferred first). 88.5 and 91 exist
    // at every angle; the larger ones are validated against the floor in game.
    constexpr float RING_INNER_R = 84.0f, RING_TARGET_R = 88.5f;
    constexpr float RING_FLOOR_Z = 20.2f, RING_FLOOR_TOLERANCE = 1.3f;
    constexpr float RING_RADII[] = { 88.5f, 91.0f, 86.0f, 94.0f, 97.0f, 100.0f };
    constexpr unsigned RING_RADIUS_COUNT = sizeof(RING_RADII) / sizeof(RING_RADII[0]);
    // Arc safety uses a once-built table of ring floor heights per BIN_DEG and radius.
    constexpr float BIN_DEG = 4.0f;
    constexpr unsigned BIN_COUNT = 90;
    inline unsigned Bin(float angleDeg)
    {
        int b = int(std::lround((angleDeg + 180.0f) / BIN_DEG)) % int(BIN_COUNT);
        return unsigned(b < 0 ? b + int(BIN_COUNT) : b);
    }
    inline float BinAngle(unsigned bin) { return -180.0f + float(bin) * BIN_DEG; }
    // Below this radius a bot is off the ring and walks straight out first. Lower than the
    // ring floor so a bot that follows the master on the ring edge does not ping-pong.
    constexpr float OFF_RING_R = 76.0f;
    // The master counts as "on the ring or outside" from here (follow formation slack).
    constexpr float MASTER_RING_R = 80.0f;
    // One leg covers at most this arc (18.5 yd chord at r 88.5, 1.6 yd sagitta).
    constexpr float STEP_DEG = 12.0f, SAMPLE_DEG = 4.0f;
    // A bot within this arc of its goal has arrived; within RELEASE_DEG of an on-ring
    // master it follows normally (a short follow cannot cut across the room).
    constexpr float ARRIVE_DEG = 4.0f, RELEASE_DEG = 8.0f;
    // Extra yards beyond the aggro radius.
    constexpr float AGGRO_MARGIN = 2.5f;
    // Idle mobs are scanned this far around the bot, refreshed every SCAN_MS.
    constexpr float SCAN_RANGE = 150.0f;
    constexpr unsigned SCAN_MS = 2000, NO_LEG_BACKOFF_MS = 2000;
    // A master this far outside the room is left to normal follow (summon / teleport).
    constexpr float MASTER_GONE_DISTANCE = 250.0f;

    inline bool IsCrucibleMob(std::uint32_t entry)
    {
        return entry == NPC_VOID_REAVER || entry == NPC_CRYSTALCORE_DEVASTATOR ||
            entry == NPC_CRYSTALCORE_SENTINEL || entry == NPC_TEMPEST_SMITH ||
            entry == NPC_CRYSTALCORE_MECHANIC;
    }

    // The trash the rule walks around. Void Reaver alone does not keep the rule on: once
    // every trash mob is dead (or fighting) the raid walks down to pull him (2026-11-27).
    inline bool IsCrucibleTrash(std::uint32_t entry)
    {
        return IsCrucibleMob(entry) && entry != NPC_VOID_REAVER;
    }
    // The rule owns follow only while at least one trash mob is alive and idle; Void Reaver
    // is avoided while it is on, but never turns it on by himself.
    inline bool RuleActive(unsigned idleTrash) { return idleTrash > 0; }

    inline float Radius(float x, float y) { return std::hypot(x - CENTER_X, y - CENTER_Y); }
    inline float AngleDeg(float x, float y)
    {
        return std::atan2(y - CENTER_Y, x - CENTER_X) * 57.29578f;
    }
    inline float PointX(float angleDeg, float r) { return CENTER_X + std::cos(angleDeg / 57.29578f) * r; }
    inline float PointY(float angleDeg, float r) { return CENTER_Y + std::sin(angleDeg / 57.29578f) * r; }

    inline bool InRoom(float x, float y, float z)
    {
        return Radius(x, y) <= ROOM_RADIUS && z >= ROOM_MIN_Z && z <= ROOM_MAX_Z;
    }

    // (-180, 180]
    inline float WrapDeg(float a)
    {
        while (a > 180.0f) a -= 360.0f;
        while (a <= -180.0f) a += 360.0f;
        return a;
    }

    // Arc (degrees, 0..360) from `from` to `to` going in `dir` (+1 counter-clockwise, -1 clockwise).
    inline float ArcDeg(float from, float to, int dir)
    {
        float a = WrapDeg(to - from) * float(dir);
        if (a < 0.0f) a += 360.0f;
        return a;
    }

    // Next leg's angle: at most STEP_DEG towards the goal along `dir`.
    inline float NextAngle(float from, float to, int dir)
    {
        float const arc = ArcDeg(from, to, dir);
        float const step = arc < STEP_DEG ? arc : STEP_DEG;
        return WrapDeg(from + float(dir) * step);
    }

    // Shorter safe arc first; 0 = both arcs pass inside an aggro radius (hold).
    inline int ChooseDirection(float from, float to, bool ccwSafe, bool cwSafe)
    {
        float const ccw = ArcDeg(from, to, +1), cw = ArcDeg(from, to, -1);
        if (ccwSafe && cwSafe) return ccw <= cw ? +1 : -1;
        if (ccwSafe) return +1;
        if (cwSafe) return -1;
        return 0;
    }

    // Distance beyond the aggro radius plus margin (negative = would pull).
    inline float AggroClearance(float distance3d, float aggroRadius)
    {
        return distance3d - aggroRadius - AGGRO_MARGIN;
    }

    // Spot preference: safe first (clearance capped so a safer but farther radius does not
    // win), then the radius nearest the ring centre line.
    inline float SpotScore(float clearance, float radius)
    {
        float const capped = clearance < 3.0f ? clearance : 3.0f;
        return capped * 10.0f - std::fabs(radius - RING_TARGET_R);
    }

    inline bool RingFloor(float z) { return std::fabs(z - RING_FLOOR_Z) <= RING_FLOOR_TOLERANCE; }
    inline bool OffRing(float r) { return r < OFF_RING_R; }

    // The master stands near the centre: its angle means nothing, so the bot keeps its own.
    constexpr float MASTER_CENTRE_R = 5.0f;
    inline float GoalAngle(float botAngle, float masterAngle, float masterR, unsigned slot)
    {
        if (masterR < MASTER_CENTRE_R) return botAngle;
        // Small fan so a group does not stack on one point (+-3 deg = +-4.6 yd).
        return WrapDeg(masterAngle + (float(slot % 5u) - 2.0f) * 1.5f);
    }

    // Normal follow is safe: bot and master are both on (or outside) the ring and close
    // in angle, so the follow path stays on the ring.
    inline bool Released(float botR, float masterR, float botAngle, float masterAngle)
    {
        return !OffRing(botR) && masterR >= MASTER_RING_R &&
            std::fabs(WrapDeg(botAngle - masterAngle)) <= RELEASE_DEG;
    }

    // Leg needed: off the ring, away from the goal, or standing inside an aggro radius.
    inline bool NeedsLeg(float botR, float botAngle, float goalAngle, float clearanceHere)
    {
        return OffRing(botR) || std::fabs(WrapDeg(goalAngle - botAngle)) > ARRIVE_DEG || clearanceHere < 0.0f;
    }

    // Duration of one leg (run speed 7 yd/s) plus a margin for path corners.
    inline unsigned LegMs(float travel) { return unsigned(travel / 7.0f * 1000.0f) + 600u; }
} }
