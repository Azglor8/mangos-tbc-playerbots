#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// Pure Nightbane (17225) geometry/threat rules (no server types) so they can
// be compiled by contrib/tests/NightbanePolicyChecks.cpp.
// Data verified 2026-10-15 against boss_nightbane.cpp, tbcmangos.spell_template,
// tbcmangos.spell_cone and SpellRadius/SpellDuration.dbc.
namespace ai { namespace NightbanePolicy
{
    constexpr float PI = 3.14159265f;
    constexpr float Deg(float degrees) { return degrees * PI / 180.0f; }

    // Terrace geometry: ground helpers 17260 sit at z 91.556; landing path 1
    // ends at point 6 then falls; the air phase hovers at POINT_ID_AIR_PHASE.
    constexpr float FLOOR_Z = 91.56f;
    constexpr float LAND_X = -11162.2f, LAND_Y = -1900.33f;
    constexpr float HOVER_X = -11160.13f, HOVER_Y = -1870.683f, HOVER_Z = 97.739f;
    // Intro: script_waypoint 17225 path 0 ends at point 11 (-11142.7, -1891.19, 92.25)
    // after a 3 s hover at point 10; 2 s later the boss attacks the closest player.
    constexpr float INTRO_LAND_X = -11142.7f, INTRO_LAND_Y = -1891.19f;
    // The main tank waits this far from a landing point, on the side that gives the best
    // facing; everyone else keeps INTRO_CLEAR away so the tank is the closest player.
    constexpr float LAND_TANK_RADIUS = 6.0f, LAND_SPOT_TRIGGER = 3.0f, INTRO_CLEAR = 16.0f;
    // Only bots near the terrace scan for the boss (spawn is ~210 yd away).
    constexpr float TERRACE_SCAN_RANGE = 120.0f, TERRACE_SCAN_HEIGHT = 40.0f;

    // spell_cone: Smoldering Breath 30210 = 82 deg in front (radius idx 11 = 45 yd),
    // Tail Sweep 25653 = -82 deg behind (radius idx 10 = 30 yd). HasInArc uses arc/2.
    constexpr float BREATH_HALF_ARC = Deg(41.0f), BREATH_RANGE = 45.0f;
    constexpr float TAIL_HALF_ARC = Deg(41.0f), TAIL_RANGE = 30.0f;
    // Flank band. Destinations stay 19 deg inside both cone edges; a bot only
    // moves once it drifts within 11 deg of an edge (hysteresis).
    constexpr float FLANK_MIN = Deg(60.0f), FLANK_MAX = Deg(120.0f);
    constexpr float FLANK_TRIGGER_MIN = Deg(52.0f), FLANK_TRIGGER_MAX = Deg(128.0f);

    // Ground support ring around the boss. The terrace is a ~20 yd wide U around
    // a raised block (mmaps 532, 2026-10-23), so the ideal ring often has no floor:
    // a relaxed tier (closer/wider, still 14 deg inside both cone edges) backs it up.
    constexpr float SUPPORT_INNER = 16.0f, SUPPORT_OUTER = 28.0f;
    constexpr float RELAXED_INNER = 12.0f, RELAXED_OUTER = 33.0f;
    constexpr float RELAXED_MIN = Deg(55.0f), RELAXED_MAX = Deg(125.0f);
    constexpr float SUPPORT_INNER_TRIGGER = 10.0f, SUPPORT_OUTER_TRIGGER = 36.0f;
    constexpr float HEAL_RANGE = 34.0f;
    // Smoldering Breath has a 2.0 s cast (SpellCastTimes 5): step out of the cone.
    constexpr float BREATH_DODGE_MARGIN = Deg(8.0f);
    // Charred Earth hits 10 yd around a random player: spread, softly.
    constexpr float SPACING = 8.0f, SPACING_MIN = 5.5f, SPACING_TRIGGER = 4.5f, RELAXED_SPACING = 5.0f;

    // Air phase: stay near the landing spot but leave it to the main tank, who
    // must be the closest player when the boss lands (AttackClosestEnemy after
    // DoResetThreat). Fireball Barrage fires if anyone is >= 60 yd away measured
    // with DIST_CALC_COMBAT_REACH (boss combat_reach 10.5, model 18062), i.e. ~72 yd centre to centre.
    constexpr float BOSS_COMBAT_REACH = 10.5f;
    constexpr float AIR_INNER = 13.0f, AIR_OUTER = 24.0f, AIR_INNER_TRIGGER = 10.0f;
    constexpr float AIR_HOVER_MAX = 50.0f, AIR_HOVER_TRIGGER = 54.0f;
    constexpr float LAND_TANK_TRIGGER = 6.0f;
    constexpr float BARRAGE_RANGE = 60.0f, RAID_MAX_DISTANCE = 45.0f;

    // Hazards: Charred Earth 30129 (radius idx 13 = 10 yd, 30 s, 2187 fire / 3 s);
    // Rain of Bones 37091 school damage (radius idx 29 = 6 yd every 400 ms for 11 s).
    constexpr float CHARRED_RADIUS = 10.0f, RAIN_RADIUS = 6.0f;
    constexpr float HAZARD_INSIDE = 1.0f, HAZARD_CLEAR = 3.5f;

    constexpr float THREAT_CAP = 0.90f;
    // 2026-10-23 pull 3: right after the landing reset a Righteous Fury offtank
    // passed the 90% check with one Exorcism. Non-main tanks keep a lower cap, and
    // nobody hits the boss until the main tank has held it this long.
    constexpr float OFFTANK_THREAT_CAP = 0.60f;
    constexpr uint32_t PICKUP_HOLD_MS = 2500;
    // First pickup of a ground phase (pull or landing): the tank starts from zero threat
    // while the boss swaps between the closest players; a shaman's opening Earth Shock
    // came 2 s after the pickup on 2026-10-23.
    constexpr uint32_t OPENER_HOLD_MS = 5000;

    // Main tank placement (drag/turn). Tail Sweep 25653 is a knockback: on
    // 2026-10-23 it threw 13 bots in the rear cone off the balcony (+14 z, ~25 yd).
    // The tank picks a spot T; the boss chases to TANK_REACH of T and faces it.
    constexpr float TANK_REACH = 9.0f;
    constexpr float TANK_GAIN = 12.0f;               // hysteresis over the current placement
    constexpr uint32_t TANK_MOVE_INTERVAL_MS = 10000, TANK_PLAN_MS = 1000, TANK_DRAG_MS = 4000;
    // Routine turns only fix bad geometry (fewer flank floor samples than this, of 24),
    // never chase the raid: pull 4 turned 7 times in 70 s and swung both cones onto it.
    constexpr int TANK_FLANK_MIN = 8;
    // Breath repeats every 14-20 s (boss_nightbane.cpp; 9-13 s after the pull, 5 s after
    // landing). A routine turn is only safe 2.5-8 s after a breath was seen: the raid then
    // has at least 6 s to re-flank. Pull 4: three swings came 3-7 s before a breath/tail.
    constexpr uint32_t TURN_WINDOW_OPEN_MS = 2500, TURN_WINDOW_CLOSE_MS = 8000;
    // Minimum boss-centre margin for a Charred Earth drag, in addition to a usable flank.
    constexpr float PATCH_BOSS_MARGIN = 8.0f;
    // After a turn/drag the plan is committed until the tank arrives or this passes.
    // Pull 8/9: a patch drag re-planned every second while the boss walked (3 moves in 5 s).
    constexpr uint32_t TANK_COMMIT_MS = 4000;
    constexpr float TANK_ARRIVED = 2.0f;
    constexpr uint32_t DRAG_MIN_FOLLOW_MS = 2000, DRAG_MAX_FOLLOW_MS = 8000;
    constexpr float DRAG_MIN_ADVANCE = 2.0f, DRAG_RETRY_SEPARATION = 3.0f;
    // Escape watchdog (Aran 2026-10-14 lesson: a reaction that cannot finish freezes the bot).
    constexpr uint32_t STALL_MS = 1200, LAUNCH_WINDOW_MS = 4000, TRAPPED_MS = 2500, NO_DESTINATION_MS = 1000;
    constexpr float STALL_PROGRESS = 1.0f;
    constexpr uint32_t NO_SPOT_BACKOFF_MS = 3000;

    struct Circle { float x, y, radius; };

    inline float Normalize(float angle)
    {
        while (angle > PI) angle -= 2.0f * PI;
        while (angle < -PI) angle += 2.0f * PI;
        return angle;
    }
    // Absolute angle (0..pi) between the boss facing and the direction to (x, y).
    inline float RelativeArc(float bossX, float bossY, float facing, float x, float y)
    {
        return std::fabs(Normalize(std::atan2(y - bossY, x - bossX) - facing));
    }
    inline bool InBreath(float rel, float distance, float margin = 0.0f)
    {
        return rel <= BREATH_HALF_ARC + margin && distance <= BREATH_RANGE + 2.0f;
    }
    inline bool InTail(float rel, float distance, float margin = 0.0f)
    {
        return rel >= PI - TAIL_HALF_ARC - margin && distance <= TAIL_RANGE + 2.0f;
    }
    inline bool FlankNeedsMove(float rel) { return rel < FLANK_TRIGGER_MIN || rel > FLANK_TRIGGER_MAX; }
    inline bool FlankSpotValid(float rel) { return rel >= FLANK_MIN && rel <= FLANK_MAX; }

    inline bool InHazard(std::vector<Circle> const& hazards, float x, float y, float margin)
    {
        for (Circle const& c : hazards)
            if (std::hypot(x - c.x, y - c.y) < c.radius + margin) return true;
        return false;
    }
    inline bool CharredPlacementClear(std::vector<Circle> const& hazards, float bossX, float bossY,
        float tankX, float tankY, bool safeFlank)
    {
        return safeFlank && !InHazard(hazards, bossX, bossY, PATCH_BOSS_MARGIN) &&
            !InHazard(hazards, tankX, tankY, HAZARD_CLEAR);
    }
    inline bool DragWaiting(uint32_t elapsed, bool tankMoving, bool bossMoving, bool bossCasting)
    {
        return elapsed < DRAG_MAX_FOLLOW_MS &&
            (elapsed < DRAG_MIN_FOLLOW_MS || tankMoving || bossMoving || bossCasting);
    }
    inline bool DragAdvanced(float startX, float startY, float bossX, float bossY)
    {
        return std::hypot(bossX - startX, bossY - startY) >= DRAG_MIN_ADVANCE;
    }
    // Straight walk exposure in 1 yd samples (start point excluded).
    inline int PathExposure(std::vector<Circle> const& hazards, float fromX, float fromY, float toX, float toY)
    {
        float const travel = std::hypot(toX - fromX, toY - fromY);
        int const samples = std::max(1, int(std::ceil(travel)));
        int exposure = 0;
        for (int n = 1; n <= samples; ++n)
        {
            float const t = float(n) / samples;
            if (InHazard(hazards, fromX + (toX - fromX) * t, fromY + (toY - fromY) * t, 0.5f)) ++exposure;
        }
        return exposure;
    }

    // Ground: settled means the main tank holds the boss in melee. Before that
    // (pull, landing threat reset) only leave an actual cone; the facing still swings.
    inline bool SupportNeedsMove(float rel, float bossDistance, float nearest, bool settled)
    {
        if (nearest < SPACING_TRIGGER) return true;
        if (!settled) return InBreath(rel, bossDistance, Deg(8.0f)) || InTail(rel, bossDistance, Deg(8.0f));
        if (bossDistance < SUPPORT_INNER_TRIGGER || bossDistance > SUPPORT_OUTER_TRIGGER) return true;
        return FlankNeedsMove(rel);
    }
    inline bool SupportSpotValid(float rel, float bossDistance, float clearance)
    {
        return FlankSpotValid(rel) && bossDistance >= SUPPORT_INNER && bossDistance <= SUPPORT_OUTER && clearance >= SPACING_MIN;
    }
    // 0 = ideal ring, 1 = relaxed ring, -1 = unusable. The relaxed tier stays
    // inside every SupportNeedsMove trigger so a bot placed there does not re-plan.
    inline int SupportSpotTier(float rel, float bossDistance, float clearance)
    {
        if (SupportSpotValid(rel, bossDistance, clearance)) return 0;
        if (rel >= RELAXED_MIN && rel <= RELAXED_MAX && bossDistance >= RELAXED_INNER && bossDistance <= RELAXED_OUTER &&
            clearance >= RELAXED_SPACING) return 1;
        return -1;
    }
    // Score cost of a relaxed support spot versus an ideal one.
    constexpr float RELAXED_PENALTY = 40.0f;
    // A bot inside the front cone (plus margin) while the breath is being cast.
    inline bool BreathDodge(float rel, float distance) { return InBreath(rel, distance, BREATH_DODGE_MARGIN); }
    // Melee walks to its flank slot once settled; before that it only steps out of a cone.
    inline bool MeleeNeedsMove(float rel, bool inReach, bool settled)
    {
        return settled ? (!inReach || FlankNeedsMove(rel)) : (inReach && FlankNeedsMove(rel));
    }
    inline float MeleeRadius(float meleeReach) { return std::max(2.0f, meleeReach - 1.5f); }

    // Air: everyone but the main tank keeps off the landing spot, inside barrage range.
    inline bool AirNeedsMove(float landDistance, float hoverDistance, float nearest)
    {
        return nearest < SPACING_TRIGGER || landDistance < AIR_INNER_TRIGGER || hoverDistance > AIR_HOVER_TRIGGER;
    }
    inline bool AirSpotValid(float landDistance, float hoverDistance, float clearance)
    {
        return landDistance >= AIR_INNER && landDistance <= AIR_OUTER && hoverDistance <= AIR_HOVER_MAX && clearance >= SPACING_MIN;
    }
    inline bool LandingTankNeedsMove(float landDistance) { return landDistance > LAND_TANK_TRIGGER; }

    inline bool Air(bool flyAnimation, float bossZ) { return flyAnimation || bossZ > FLOOR_Z + 3.0f; }

    inline bool ThreatReady(float own, float pet, float tank, bool tankVictim, float cap = THREAT_CAP)
    {
        return tankVictim && std::isfinite(own) && std::isfinite(pet) && std::isfinite(tank) &&
            tank > 0.0f && own < tank * cap && pet < tank * cap;
    }
    inline bool PickupHeld(uint32_t heldMs, bool opener = false) { return heldMs >= (opener ? OPENER_HOLD_MS : PICKUP_HOLD_MS); }
    inline bool LandingSpotNeedsMove(float spotDistance) { return spotDistance > LAND_SPOT_TRIGGER; }
    inline bool IntroNeedsClear(float landDistance) { return landDistance < INTRO_CLEAR - 2.0f; }
    inline bool TankCommitted(uint32_t sinceMove, float toTarget) { return sinceMove < TANK_COMMIT_MS && toTarget > TANK_ARRIVED; }
    inline bool Stalled(float progress, uint32_t sinceLaunch)
    {
        return sinceLaunch >= STALL_MS && sinceLaunch < LAUNCH_WINDOW_MS && progress < STALL_PROGRESS;
    }

    inline float SupportScore(float clearance, float bossDistance, float rel, float travel, bool healer)
    {
        float const preferred = healer ? 19.0f : 23.0f;
        return std::min(clearance, SPACING + 2.0f) * 8.0f - std::fabs(bossDistance - preferred) -
            std::fabs(rel - PI * 0.5f) * 6.0f - travel * 0.3f;
    }
    inline float MeleeScore(float rel, float travel, float clearance)
    {
        return -std::fabs(rel - PI * 0.5f) * 10.0f - travel * 0.5f + std::min(clearance, 4.0f);
    }
    inline float AirScore(float clearance, float hoverDistance, float travel, bool ranged)
    {
        return std::min(clearance, SPACING + 2.0f) * 8.0f - travel * 0.3f -
            (ranged ? std::max(0.0f, hoverDistance - 30.0f) * 2.0f : 0.0f);
    }
    // Escape: shortest clean exit, mildly preferring the bot's normal zone.
    inline float EscapeScore(float travel, int exposure, bool roleZone)
    {
        return -travel - exposure * 3.0f + (roleZone ? 4.0f : 0.0f);
    }
    // Tank escape: keep the boss's front (towards the tank) pointing away
    // from the raid. awayAngle = direction raid centroid -> boss.
    inline float TankEscapeScore(float travel, int exposure, float spotAngleFromBoss, float awayAngle)
    {
        return -travel - exposure * 3.0f - std::fabs(Normalize(spotAngleFromBoss - awayAngle)) * 4.0f;
    }

    // Where the boss ends up when the tank stands at (tx, ty): it turns in place
    // while the tank is within TANK_REACH, otherwise it chases along the line to the tank.
    inline void PredictBoss(float bossX, float bossY, float tx, float ty, float& px, float& py, float reach = TANK_REACH)
    {
        float const d = std::hypot(bossX - tx, bossY - ty);
        if (d <= reach) { px = bossX; py = bossY; return; }
        px = tx + (bossX - tx) / d * reach; py = ty + (bossY - ty) / d * reach;
    }
    // Floor sample directions (degrees from the boss facing) and radii used by TankSpotScore.
    constexpr float TANK_FLANK_RELS[] = {65.0f, 80.0f, 95.0f, 110.0f, -65.0f, -80.0f, -95.0f, -110.0f};
    constexpr float TANK_FRONT_RELS[] = {0.0f, 20.0f, -20.0f, 35.0f, -35.0f};
    constexpr float TANK_TAIL_RELS[] = {180.0f, 160.0f, -160.0f, 145.0f, -145.0f};
    constexpr float TANK_SAMPLE_RADII[] = {14.0f, 20.0f, 26.0f};
    constexpr float TANK_CONE_RADII[] = {12.0f, 20.0f, 28.0f};
    // Flank floor is where support can stand. Floor inside the cones is where a bot
    // can be breathed on or swept off the edge; raid members already in a cone and
    // a boss or tank on Charred Earth weigh most. Validated offline against the
    // mmaps (2026-10-23): the landing corner turns from 242 deg (0 flank floor) to 150 deg.
    // The tail weighs more than the breath: the breath is a 2 s cast bots dodge, the
    // Tail Sweep is instant. turn = facing change in radians; a big swing sweeps both
    // cones across everyone standing on the flanks.
    inline float TankSpotScore(int flankFloor, int frontFloor, int tailFloor, int raidFront, int raidTail, bool patch, float travel,
        float turn = 0.0f)
    {
        return flankFloor * 2.0f - frontFloor * 1.0f - tailFloor * 1.5f - raidFront * 20.0f - raidTail * 30.0f -
            (patch ? 60.0f : 0.0f) - travel - std::fabs(turn) * 12.0f;
    }
    // Ring of tank spots around the boss: 8 yd only turns it, the rest drag it.
    constexpr float TANK_TURN_MAX_RING = 32.0f;
    constexpr float TANK_RINGS[] = {8.0f, 14.0f, 20.0f, 26.0f, TANK_TURN_MAX_RING, 38.0f, 44.0f};
    // Off Charred Earth any improvement counts. Otherwise only bad geometry (too little
    // flank floor) is worth a turn, and only for a clear gain.
    inline bool TankShouldMove(float best, float current, bool patch, int currentFlank)
    {
        if (patch) return best > current;
        return currentFlank < TANK_FLANK_MIN && best > current + TANK_GAIN;
    }
    // sinceBreathMs: time since the last Smoldering Breath cast began; 0 = none seen this ground phase.
    inline bool TurnWindowOpen(uint32_t sinceBreathMs, bool breathSeen)
    {
        return breathSeen && sinceBreathMs >= TURN_WINDOW_OPEN_MS && sinceBreathMs <= TURN_WINDOW_CLOSE_MS;
    }
} }
