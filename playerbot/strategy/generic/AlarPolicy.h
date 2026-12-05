#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

// Pure Al'ar rules (no server types) so they compile in
// contrib/tests/TempestKeepPolicyChecks.cpp. Values verified 2026-11-15 against
// boss_alar.cpp, tbcmangos.creature_template / creature_ai_scripts /
// spell_template / spell_target_position, the client DBCs (SpellRadius,
// SpellDuration) and the map 550 collision model (tools/ArenaSpatialProbe).
// See Server_Commands/Alar_Raid_Strategy.md.
namespace ai { namespace AlarPolicy
{
    constexpr uint32_t NPC_ALAR = 19514, NPC_EMBER = 19551, NPC_FLAME_PATCH = 20602;
    // Restrict the Fire gate to offensive mage / warlock casts on the actual boss.
    constexpr bool BlocksCasterFire(uint32_t entry, bool activeAlar, bool mageOrWarlock, bool hostileFire)
    {
        return activeAlar && entry == NPC_ALAR && mageOrWarlock && hostileFire;
    }

    constexpr uint32_t SPELL_FLAME_QUILLS = 34229;      // 10 s aura on Al'ar, 24 impacts every second
    constexpr uint32_t SPELL_EMBER_BLAST = 34341;       // first "death": aura while he walks to the centre
    constexpr uint32_t SPELL_REBIRTH = 34342;           // 15 yd, 4375 fire + knockback at the centre
    constexpr uint32_t SPELL_MELT_ARMOR = 35410;        // phase 2, on the victim, 60 s
    constexpr uint32_t SPELL_DIVE_BOMB_VISUAL = 35367;  // phase 2 fire ball in the air
    constexpr uint32_t SPELL_FLAME_PATCH = 35380;       // 6 yd periodic, the patch lasts the whole fight
    constexpr uint32_t SPELL_FLIGHT_MODE = 31514;

    constexpr float PI = 3.14159265f, TWO_PI = 6.2831853f, DEG = PI / 180.0f;

    struct Point { float x, y, z; };

    // Lower floor (z -2.4) is flat to 60 yd from the centre; the upper ring
    // (z 20.2) starts at 84 yd and reaches in to the four landing points.
    constexpr Point CENTER{ 333.589f, -0.768249f, -2.38949f };      // rebirth point (aCenterLocation[1])
    constexpr Point QUILLS_POINT{ 330.3943f, -2.02203f, 42.4762f };  // aCenterLocation[0]
    constexpr Point DIVE_POINT{ 329.9976f, -0.2719078f, 42.42101f }; // aCenterLocation[2]
    constexpr float FLOOR_Z = -2.39f;
    constexpr int PLATFORM_COUNT = 4;
    // Landing points, left to right from the entrance (aPlatformLocation).
    constexpr Point PLATFORMS[PLATFORM_COUNT] = {
        { 335.5587f, 58.56138f, 18.30103f }, { 387.8628f, 32.18992f, 20.23814f },
        { 388.777f, -32.10653f, 20.26319f }, { 333.6099f, -60.69928f, 18.01521f } };
    // Tank spots 3 yd outward of each landing point on the ledge / balcony
    // (collision probe: 18.1 / 20.2 / 20.2 / 18.2; platforms 1 and 2 hover
    // 1 yd past the ledge edge, so a tank on the floor below cannot reach him).
    constexpr Point TANK_SPOTS[PLATFORM_COUNT] = {
        { 335.67f, 61.57f, 18.1f }, { 390.42f, 33.75f, 20.2f },
        { 391.33f, -33.60f, 20.2f }, { 333.60f, -63.70f, 18.2f } };
    constexpr float PLATFORM_MATCH = 7.0f;      // boss or his spline end this close = at / bound for that platform

    // ---- Flame Quills ------------------------------------------------------
    // 24 spells 34269-34289, 34314-34316, 35 yd radius each, at these
    // spell_target_position points (a 92 yd circle on the upper ring).
    constexpr float QUILL_RADIUS = 35.0f, QUILL_MARGIN = 3.0f;
    constexpr int QUILL_COUNT = 24;
    constexpr Point QUILLS[QUILL_COUNT] = {
        { 422.083f, 23.279f, 20.1795f }, { 412.892f, 45.4676f, 20.1799f }, { 398.272f, 64.5214f, 20.1794f },
        { 379.218f, 79.1419f, 19.8359f }, { 357.029f, 88.3328f, 20.0122f }, { 333.218f, 91.4676f, 20.3589f },
        { 309.407f, 88.3328f, 20.1796f }, { 287.218f, 79.1419f, 20.1796f }, { 268.164f, 64.5214f, 20.1797f },
        { 253.544f, 45.4676f, 20.1798f }, { 244.353f, 23.279f, 21.2296f }, { 241.218f, -0.5324f, 27.1245f },
        { 244.353f, -24.3438f, 20.8583f }, { 253.544f, -46.5324f, 20.1799f }, { 268.164f, -65.5862f, 20.1798f },
        { 287.218f, -80.2067f, 20.1798f }, { 309.407f, -89.3976f, 20.1796f }, { 333.218f, -92.5324f, 20.3633f },
        { 357.029f, -89.3976f, 20.0277f }, { 379.218f, -80.2067f, 19.8224f }, { 398.272f, -65.5862f, 20.1794f },
        { 412.892f, -46.5324f, 20.1797f }, { 422.083f, -24.3438f, 20.1794f }, { 425.218f, -0.5324f, 20.1794f } };

    inline float Dist3(float ax, float ay, float az, float bx, float by, float bz)
    {
        float const dx = ax - bx, dy = ay - by, dz = az - bz;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    inline float Dist2(float ax, float ay, float bx, float by) { return std::hypot(ax - bx, ay - by); }
    inline float CentreDistance(float x, float y) { return Dist2(x, y, CENTER.x, CENTER.y); }

    inline float QuillDistance(float x, float y, float z)
    {
        float best = 1.0e9f;
        for (Point const& q : QUILLS) best = std::min(best, Dist3(x, y, z, q.x, q.y, q.z));
        return best;
    }
    inline bool QuillSafe(float x, float y, float z, float margin = QUILL_MARGIN) { return QuillDistance(x, y, z) > QUILL_RADIUS + margin; }
    // Refuge ring on the lower floor (every point inside it is quill-safe with margin).
    constexpr float REFUGE_RADIUS = 40.0f, REFUGE_MAX = 52.0f;

    // ---- Platforms ---------------------------------------------------------
    inline int NearestPlatform(float x, float y, float maxDistance)
    {
        int best = -1;
        float bestDistance = maxDistance;
        for (int i = 0; i < PLATFORM_COUNT; ++i)
        {
            float const d = Dist2(x, y, PLATFORMS[i].x, PLATFORMS[i].y);
            if (d <= bestDistance) { best = i; bestDistance = d; }
        }
        return best;
    }
    inline int NextPlatform(int platform) { return platform < 0 ? 0 : (platform + 1) % PLATFORM_COUNT; }
    // Post-2.1 order is 0 -> 1 -> 2 -> 3 -> 0, after Flame Quills 0 or 3. Two
    // platform tanks alternate (even / odd), so the next landing point always
    // belongs to the tank that is free; with one tank it does every platform.
    inline int PlatformOwner(int platform, int platformTanks)
    {
        if (platformTanks <= 0 || platform < 0) return -1;
        return platformTanks >= 2 ? platform % 2 : 0;
    }
    inline float PlatformBearing(int platform)
    {
        Point const& p = PLATFORMS[std::clamp(platform, 0, PLATFORM_COUNT - 1)];
        return std::atan2(p.y - CENTER.y, p.x - CENTER.x);
    }
    inline Point FloorPoint(float bearing, float radius, float tangent)
    {
        return { CENTER.x + radius * std::cos(bearing) - tangent * std::sin(bearing),
            CENTER.y + radius * std::sin(bearing) + tangent * std::cos(bearing), FLOOR_Z };
    }

    // Phase 1 ranged stand on the floor inward of the landing point: 11 .. 23 yd
    // across and 22.5 yd below him (25 .. 32.5 yd in 3D, sight to him checked for
    // all four), all inside the quill refuge radius.
    // The ledge lip hides the platform tank from the floor everywhere a heal
    // reaches (collision probe: sight only from 26 yd off the centre, 43+ yd from
    // the tank), so even-numbered healers stand on the ledge behind the tank and
    // odd-numbered ones on the floor between the casters and the ember tank.
    // 2026-11-22 (16:47 pull, 13 ranged deaths to his melee): a creature's melee reach is
    // checked in 2D only (Unit::CanReachWithMeleeAttack ignores z for non-players), and his
    // combat reach is 15 (creature_model_info 18945): 15 + 1.5 + 1.33 = 17.8 yd around the
    // point he hovers at, whatever the height. Rows 48 / 44 stood 11-15 yd from it, so with
    // "ignore ranged targets" he took the top-threat caster on the floor below and meleed it.
    // Rows 34 / 30 keep >= 25.4 yd (2D) from every landing point and are still in range:
    // spell range adds both combat reaches (Spell::GetMinMaxRange), 30 + 16.5 = 46.5 yd;
    // 3D distance <= 41 yd. Sight from all 40 caster spots to all four points: clear.
    constexpr float P1_HEALER_ROW = 36.0f, P1_RANGED_ROWS[2] = { 34.0f, 30.0f };
    constexpr float MELEE_REACH_2D = 17.8f, REACH_CLEAR_2D = 21.0f;
    constexpr float P1_TANGENTS[7] = { 0.0f, -4.0f, 4.0f, -8.0f, 8.0f, -12.0f, 12.0f };
    inline bool P1HealerOnLedge(int index) { return std::max(0, index) % 2 == 0; }
    inline Point P1Spot(int platform, int index, bool healer)
    {
        int const slot = std::max(0, index);
        float const bearing = PlatformBearing(platform);
        if (healer) return FloorPoint(bearing, P1_HEALER_ROW, P1_TANGENTS[(slot / 2) % 5] * 1.5f);
        return FloorPoint(bearing, P1_RANGED_ROWS[(slot / 7) % 2], P1_TANGENTS[slot % 7]);
    }
    // Ledge healers: 7 yd outward of the tank spot (balcony / ring, collision checked).
    constexpr float LEDGE_HEALER_OUT = 7.0f, LEDGE_HEALER_TANGENTS[3] = { 0.0f, -3.0f, 3.0f };
    inline Point P1HealerLedgeSpot(int platform, int index)
    {
        int const p = std::clamp(platform, 0, PLATFORM_COUNT - 1);
        float const bearing = PlatformBearing(p);
        float const tangent = LEDGE_HEALER_TANGENTS[(std::max(0, index) / 2) % 3];
        Point const& t = TANK_SPOTS[p];
        constexpr float LEDGE_Z[PLATFORM_COUNT] = { 18.9f, 20.2f, 20.2f, 19.0f };
        return { t.x + LEDGE_HEALER_OUT * std::cos(bearing) - tangent * std::sin(bearing),
            t.y + LEDGE_HEALER_OUT * std::sin(bearing) + tangent * std::cos(bearing), LEDGE_Z[p] };
    }
    // Above this a bot is on a ledge: during Flame Quills it drops straight down.
    constexpr float LEDGE_HEIGHT = 8.0f;
    // Melee on the ledge beside the platform tank (tangential offsets, collision checked).
    constexpr float MELEE_TANGENTS[4] = { -3.0f, 3.0f, -5.5f, 5.5f };
    inline Point MeleeSpot(int platform, int index)
    {
        Point const& t = TANK_SPOTS[std::clamp(platform, 0, PLATFORM_COUNT - 1)];
        float const bearing = PlatformBearing(platform);
        float const tangent = MELEE_TANGENTS[std::max(0, index) % 4];
        return { t.x - tangent * std::sin(bearing), t.y + tangent * std::cos(bearing), t.z };
    }
    // Phase 1 ember tank: on the floor 20 yd out on the platform bearing, so an
    // Ember Blast (15 yd) reaches neither the floor healers (36) nor the casters (44+).
    // 2026-11-22: 13 yd (was 20) since the casters moved inward: still >= 17 yd from every
    // caster spot (Ember Blast 15) and < 30 yd from every floor healer.
    constexpr float P1_EMBER_ROW = 13.0f;
    inline Point P1EmberSpot(int platform) { return FloorPoint(PlatformBearing(platform), P1_EMBER_ROW, 0.0f); }

    // ---- Flame Quills tank staging (2026-11-22) -----------------------------
    // After the quills he lands on point 0 or point 3 at random (boss_alar.cpp
    // AI_EVENT_CUSTOM_A: urand(0, 1) ? 0 : 3). With nobody in melee reach he chains
    // Flame Buffet (34121: whole room, 1750 fire + 10% fire damage taken per stack):
    // the 16:29 pull wiped 16-20 s after he landed on point 3, while its tank walked
    // 123 yd from the quill refuge round by the west stairs. Each balcony is reached
    // only by a staircase from the west floor, and the whole staircase lies inside the
    // quill radius (collision probe + QuillDistance 29.9-37.7). So during the quills the
    // owner of point 0 / point 3 waits on the floor at the foot of its staircase, the
    // nearest quill-safe spot to the ramp foot (each ramp starts at about (284, +-42) and
    // climbs east), and melee split over the two feet. 2026-11-22 second pass: moved from
    // (298.0, 40.9) / (291.5, -36.9) to ~4-5 yd from the ramp foot (quill distance ~39.5,
    // floor -2.39 probed): no walk back west before the climb.
    constexpr Point QUILL_STAGES[PLATFORM_COUNT] = {
        { 288.0f, 39.0f, FLOOR_Z }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 288.5f, -40.0f, FLOOR_Z } };
    inline bool PostQuillPlatform(int platform) { return platform == 0 || platform == 3; }
    // The post-quill platform a tank covers, -1 for none (Ember tank, extra tanks).
    inline int QuillStagePlatform(int tankIndex, int platformTanks)
    {
        if (tankIndex < 0 || platformTanks <= 0) return -1;
        if (PlatformOwner(0, platformTanks) == tankIndex) return 0;
        if (PlatformOwner(3, platformTanks) == tankIndex) return 3;
        return -1;
    }
    // 2026-11-22 (19:39 pull): minimizing max(walk) swapped the tanks on from=0 (52.8 + 125.8 vs
    // 112.0 + 102.5) and from=2 (125.0 + 51.5 vs 103.1 + 109.5), sacrificing a 52 yd guaranteed
    // on-time ramp arrival so BOTH tanks walked > 102 yd and missed the 10 s quills window while
    // the catch tank can only cover one platform. Minimizing total walk keeps the nearby tank on
    // its own ramp (~52 yd, arrives before quills ends) and lets CatchPlatform cover the far tank.
    inline float RampWalk(int fromPlatform, int ramp)
    {
        Point const& t = TANK_SPOTS[std::clamp(fromPlatform, 0, PLATFORM_COUNT - 1)];
        Point const& s = QUILL_STAGES[ramp == 3 ? 3 : 0];
        return Dist2(t.x, t.y, s.x, s.y);
    }
    // True: the owner of `platform` (where the quills started) takes the north ramp.
    inline bool OwnerTakesNorthRamp(int platform)
    {
        int const p = std::clamp(platform, 0, PLATFORM_COUNT - 1), n = NextPlatform(p);
        float const keep = RampWalk(p, 0) + RampWalk(n, 3);
        float const swap = RampWalk(p, 3) + RampWalk(n, 0);
        return keep <= swap;
    }
    // Floor catch spot (third tank): his melee reach is 2D (17.8 yd), so a tank on the
    // floor under point 0 / point 3 is in his reach the moment he lands and no Flame
    // Buffet starts while the ramp tank climbs (~9 s). 46 yd from the centre on the
    // platform bearing: 13.4 / 13.9 yd (2D) from the landing point, quill distance 51,
    // floor -2.39 probed.
    constexpr float CATCH_ROW = 46.0f;
    inline Point CatchSpot(int platform)
    {
        return FloorPoint(PlatformBearing(platform == 3 ? 3 : 0), CATCH_ROW, 0.0f);
    }
    // The catch goes under the landing point whose ramp tank has the longer walk.
    inline int CatchPlatform(int platform)
    {
        int const p = std::clamp(platform, 0, PLATFORM_COUNT - 1), n = NextPlatform(p);
        bool const ownerNorth = OwnerTakesNorthRamp(p);
        float const north = ownerNorth ? RampWalk(p, 0) : RampWalk(n, 0);
        float const south = ownerNorth ? RampWalk(n, 3) : RampWalk(p, 3);
        return north >= south ? 0 : 3;
    }
    // Ownership shift so that, with tanks re-ordered (0 <-> 1 when shifted), tank 0 owns
    // the north ramp's point 0: currentShift for the quills that start on `platform`.
    inline int RampShift(int platform, int currentShift)
    {
        int const p = std::clamp(platform, 0, PLATFORM_COUNT - 1);
        int const ownerIndex = p % 2;                       // effective index of the tank on p
        int const northIndex = OwnerTakesNorthRamp(p) ? ownerIndex : 1 - ownerIndex;
        return northIndex == 0 ? currentShift : 1 - currentShift;
    }

    // Melee: even slots at the point 0 foot, odd at the point 3 foot, spread 3 yd.
    inline Point MeleeQuillStage(int index)
    {
        int const slot = std::max(0, index);
        Point const& base = QUILL_STAGES[slot % 2 == 0 ? 0 : 3];
        // East and toward the room centre: west of the foot is inside the quill radius.
        constexpr float OFFSET_X[3] = { 3.0f, 3.0f, 0.0f }, OFFSET_Y[3] = { 0.0f, 3.0f, 3.0f };
        int const k = (slot / 2) % 3;
        float const towardCentre = base.y > CENTER.y ? -1.0f : 1.0f;
        return { base.x + OFFSET_X[k], base.y + OFFSET_Y[k] * towardCentre, base.z };
    }

    // ---- Phases ------------------------------------------------------------
    enum class Phase { One, Quills, Rebirth, Two, DiveBomb };
    // rebirth: the Ember Blast aura is up, or he is uninteractible on the floor
    // before phase 2 was seen. A Dive Bomb is only phase 2.
    inline Phase PhaseOf(bool sawPhaseTwo, bool quills, bool rebirth, bool diving)
    {
        if (rebirth) return Phase::Rebirth;
        if (sawPhaseTwo) return diving ? Phase::DiveBomb : Phase::Two;
        return quills ? Phase::Quills : Phase::One;
    }

    // ---- Phase 2 -----------------------------------------------------------
    constexpr float REBIRTH_RADIUS = 15.0f, REBIRTH_CLEAR = 21.0f;
    constexpr float PATCH_RADIUS = 6.0f, PATCH_CLEAR = 8.5f, PATCH_SPOT_CLEAR = 9.5f;
    constexpr float EMBER_BLAST_RADIUS = 15.0f, EMBER_CLEAR = 17.5f;
    // 2026-11-22: 3rd-tank Ember handling + ranged-only focus.
    // Below EMBER_HOLD_HP, ranged hold killing blows if the Ember is still inside EMBER_CLEAR
    // of melee or platform tanks; below EMBER_KITE_HOLD_HP, the Ember tank keeps a dying Ember
    // parked away from the raid rather than dragging it toward a fresh spawn.
    constexpr float EMBER_HOLD_HP = 25.0f, EMBER_KITE_HOLD_HP = 35.0f;
    // Leave time for already-applied DoTs to tick while the pack moves out of melee.
    constexpr float EMBER_WITHDRAW_HP = 40.0f, EMBER_STACK_RADIUS = 8.0f;
    inline bool MayStackEmbers(float lowestHp) { return lowestHp > EMBER_WITHDRAW_HP; }
    inline bool MayFinishDiveEmber(bool melee, bool isolated, float hp)
    {
        return MayStackEmbers(hp) || (!melee && isolated);
    }
    inline bool MayApplyEmberDot(bool refreshing, bool isolated, bool withdrawing, float hp)
    {
        return !withdrawing && (isolated || (!refreshing && MayStackEmbers(hp)));
    }
    constexpr float FIGHT_RADIUS = 52.0f;                  // phase 2 floor area used for spots
    constexpr float P2_HEALER_RING = 20.0f, P2_RANGED_RING = 25.0f, P2_EMBER_RING = 22.0f;
    inline bool EmberNeedsPickup(bool hasEmberTank, bool heldByEmberTank, bool heldByAnyTank)
    {
        return hasEmberTank ? !heldByEmberTank : !heldByAnyTank;
    }
    // ---- Flame Quills downtime: kill the Embers (2026-11-22, 21:38 pull) -----
    // During the quills he is out of reach for ~13 s while 2-4 Embers (one per platform
    // move) sit on the Ember tank: at 21:41 four of them killed it. The Ember tank holds
    // them on a kill spot on the floor 35 yd out on the catch platform's bearing: 24.4 yd
    // (2D) from that landing point (outside his 17.8 yd reach, so nobody fighting there is
    // in his reach when he lands), 11 yd from the catch spot it takes right after, quill-safe.
    // Ranged stand toward the centre, 23-26 yd from it (Ember Blast 15, clear 17.5);
    // melee help while every Ember is above EMBER_KITE_HOLD_HP and step away below it.
    constexpr float QUILL_KILL_ROW = 35.0f, QUILL_RANGED_ROW = 12.0f;
    inline Point QuillKillSpot(int catchPlatform)
    {
        return FloorPoint(PlatformBearing(catchPlatform == 3 ? 3 : 0), QUILL_KILL_ROW, 0.0f);
    }
    inline Point QuillRangedSpot(int catchPlatform, int index)
    {
        constexpr float T[7] = { 0.0f, -4.0f, 4.0f, -8.0f, 8.0f, -12.0f, 12.0f };
        return FloorPoint(PlatformBearing(catchPlatform == 3 ? 3 : 0), QUILL_RANGED_ROW, T[std::max(0, index) % 7]);
    }
    // 2026-11-23 (07:42 pull): an Ember falls from 30% to 10% in ~2 s under raid damage, so the
    // old 20% step-away left one second (07:52:48: six bots in one Ember Blast). Bots that are not
    // the Ember's handler or its own target step 17.5 yd away from EMBER_AVOID_HP, and melee stop
    // hitting at the same line.
    constexpr float EMBER_AVOID_HP = 40.0f;
    inline bool MeleeMayHitEmberInQuills(float lowestEmberHpPct)
    {
        // Before (2026-11-22): return lowestEmberHpPct >= EMBER_KITE_HOLD_HP;
        return lowestEmberHpPct >= EMBER_AVOID_HP;
    }
    // Ranged stay under this share of the handler's threat on an Ember (07:52:46: an Ember at 25%
    // left Jedut for a caster while he walked to his parking spot, and blew up in the raid).
    constexpr float EMBER_THREAT_CAP = 0.8f;
    inline bool EmberThreatOk(float own, float handler)
    {
        return std::isfinite(own) && std::isfinite(handler) && own < handler * EMBER_THREAT_CAP;
    }
    // ---- Phase 1 end: his own Ember Blast (2026-11-23, 07:42 pull) ---------
    // At 0 health in phase 1 he casts Ember Blast 34341 (SpellRadius 14 = 8 yd around him; bots
    // were hit up to 9.9 yd, missed from 10.4): ~10.5k fire, it killed Poison, Welilan, Cish and
    // Kinarin on the platform 2 ledge at 07:47:33. From P1_BLAST_HP every bot except the platform
    // owner leaves P1_BLAST_CLEAR around him (3D); a ledge bot drops to the floor.
    constexpr float P1_BLAST_HP = 3.0f, P1_BLAST_CLEAR = 13.0f;
    inline bool P1BlastImminent(float bossHpPct) { return bossHpPct > 0.0f && bossHpPct <= P1_BLAST_HP; }
    // Quills: ranged hit Embers held by the Ember tank; a killing blow (<= EMBER_HOLD_HP)
    // only once no melee / platform tank is within EMBER_CLEAR of it.
    inline bool RangedMayHitEmberInQuills(bool heldByEmberTank, bool clearOfMeleeAndTanks, float emberHpPct)
    {
        return heldByEmberTank && (clearOfMeleeAndTanks || emberHpPct > EMBER_HOLD_HP);
    }
    // Phase 2: a ranged / healer an Ember is hitting runs to the Ember tank (the tank meets
    // it half way and taunts) instead of being chased around the raid (21:45-21:50: 50-66k
    // Ember melee on Draegrian, Sholse, Marcer, Cassezo).
    inline bool KiteEmberToTank(bool emberOnSelf, bool hasEmberTank, bool selfIsTank)
    {
        return emberOnSelf && hasEmberTank && !selfIsTank;
    }
    // Phase 2 melee: the boss tank walks him off a patch; melee at his feet would stand in
    // it, so melee hold while any patch is within PATCH_CLEAR + 5 yd of him.
    inline bool MeleeHoldForPatch(float nearestPatchToBoss2D) { return nearestPatchToBoss2D < PATCH_CLEAR + 5.0f; }

    // ---- Phase 2 Ember handler, parking, Dive Bomb, recovery (2026-11-23, 07:06 pull) ----
    // The Ember tank existed only with 3+ living tanks. Ikpi died at 07:13:26, the raid had 2
    // tanks, and from then on Jedut had no parking spot (stood 45 s at the west wall), targeted
    // Al'ar 70 yd away, and ranged refused to finish Embers because Jedut counted as a tank in
    // blast range. In phase 2 with two tanks the one NOT holding Al'ar handles the Embers (the
    // Melt Armor swap flips it). Index into the tank list, -1 for none.
    inline int EmberHandlerIndex(int tankCount, bool floorPhase, int bossVictimIndex)
    {
        if (tankCount >= 3) return 2;
        if (tankCount < 2 || !floorPhase) return -1;
        return bossVictimIndex == 1 ? 0 : 1;
    }
    // Parking: the old spot was 22 yd from Al'ar on the side away from the room centre, i.e.
    // 40+ yd from the healers (who stand 20 yd from him toward the centre). The handler now
    // parks where no ranged / healer / melee is within an Ember Blast (15 + margin), Al'ar's
    // melee crowd is clear, and a healer is within PARK_HEALER_MAX (heal range 40 minus margin).
    // 2026-11-23 second pass (07:42 pull): 19.5 yd left the trailing Embers 16-17 yd from casters,
    // plus a knockback; raised to 24. Healers flank wider (75 deg) to stay outside it.
    // Before: constexpr float PARK_RAID_CLEAR = EMBER_CLEAR + 2.0f;    // 19.5 yd from every non-tank
    constexpr float PARK_RAID_CLEAR = 24.0f;                 // from every non-tank
    constexpr float PARK_BOSS_CLEAR = EMBER_CLEAR + 5.0f;    // 22.5 yd from Al'ar (melee + boss tank at his feet)
    // Before: constexpr float PARK_HEALER_MAX = 30.0f, PARK_HEALER_KEEP = 34.0f;
    constexpr float PARK_HEALER_MAX = 32.0f, PARK_HEALER_KEEP = 36.0f;
    constexpr float PARK_RADII[4] = { 22.5f, 26.0f, 30.0f, 34.0f };
    inline bool ParkClear(float nearestRaid, float bossDistance, bool bossOnFloor)
    {
        return nearestRaid >= PARK_RAID_CLEAR && (!bossOnFloor || bossDistance >= PARK_BOSS_CLEAR);
    }
    // nearestHealer 0 when no healer lives (no healer term).
    inline bool ParkKeep(float nearestRaid, float bossDistance, bool bossOnFloor, float nearestHealer, float centreDistance)
    {
        return ParkClear(nearestRaid, bossDistance, bossOnFloor) && nearestHealer <= PARK_HEALER_KEEP &&
            centreDistance <= FIGHT_RADIUS + 2.0f;
    }
    // Raid members inside PARK_RAID_CLEAR are a heavy cost, not a wall: with 10 ranged on the 200 deg
    // arc there is often no fully clear spot near a healer, and the casters / healers step off an
    // Ember-holding handler themselves (P2 role spots treat it as a PARK_RAID_CLEAR hazard).
    // conflicts: members inside PARK_RAID_CLEAR, depth: sum of (PARK_RAID_CLEAR - distance).
    inline float ParkScore(float nearestHealer, float travel, int conflicts = 0, float depth = 0.0f)
    {
        return -0.5f * travel - 4.0f * std::max(0.0f, nearestHealer - PARK_HEALER_MAX) -
            12.0f * float(conflicts) - 3.0f * depth;
    }
    // Healers on the handler's flank: 20 yd from Al'ar (boss tank in reach), 75-91 deg either side
    // of the handler's bearing from him, so 26-40 yd from a handler parked 22.5-34 yd out.
    // Before: constexpr float HEAL_FLANK = 65.0f * DEG, HEAL_FLANK_STEP = 8.0f * DEG;
    constexpr float HEAL_FLANK = 75.0f * DEG, HEAL_FLANK_STEP = 8.0f * DEG;
    inline float HealerFlankBearing(float handlerBearing, int index)
    {
        int const slot = std::max(0, index);
        float const side = slot % 2 ? 1.0f : -1.0f;
        return handlerBearing + side * (HEAL_FLANK + float((slot / 2) % 3) * HEAL_FLANK_STEP);
    }
    // Dive Bomb ranged move into range of an eligible Ember.
    constexpr float DIVE_RANGED_REACH = 30.0f, DIVE_RANGED_MAX = 38.0f;
    // Recovery: an Ember Blast threw Jedut to (260, 32) and (350, 70), 72-80 yd from the centre,
    // and Knumocke walked up to the platform 1 ledge; neither had a spot back. Beyond this (or on a
    // ledge) any bot in phase 2 is sent back onto the fight floor (ledges: a straight drop).
    constexpr float P2_RECOVER_RADIUS = FIGHT_RADIUS + 6.0f, P2_RECOVER_TO = FIGHT_RADIUS - 8.0f;
    inline bool NeedsRecovery(float centreDistance, float z)
    {
        return z > LEDGE_HEIGHT || centreDistance > P2_RECOVER_RADIUS;
    }
    // Knockback rim guard (core PlayerbotAI knockback): the floor is flat to 60 yd, then the wall
    // base rises. A bot has no client to hit the wall, so a throw from the floor keeps only the
    // arc samples inside THROW_RIM (or inside the launch radius, when the bot already stands
    // further out). Returns how many samples to keep.
    constexpr float THROW_RIM = 56.0f;
    inline bool FloorLaunch(float x, float y, float z) { return z < LEDGE_HEIGHT && CentreDistance(x, y) <= 62.0f; }
    inline std::size_t ThrowKeep(float launchX, float launchY, Point const* arc, std::size_t count)
    {
        float const limit = std::max(THROW_RIM, CentreDistance(launchX, launchY));
        for (std::size_t i = 0; i < count; ++i)
            if (CentreDistance(arc[i].x, arc[i].y) > limit) return i;
        return count;
    }

    constexpr float P2_ARC = 200.0f * DEG;                 // ranged half facing the room centre
    // Bearing of slot `index` of `count` on the arc centred on `centre`.
    inline float ArcBearing(float centre, int index, int count, float arc = P2_ARC)
    {
        if (count <= 1) return centre;
        float const step = std::min(arc / float(count - 1), 25.0f * DEG);
        return centre + (float(std::max(0, index)) - float(count - 1) * 0.5f) * step;
    }
    // Melt Armor swap: the other tank takes him while the holder carries it.
    inline bool ShouldTaunt(bool holderHasMelt, bool selfHasMelt, bool selfIsHolder)
    {
        return !selfIsHolder && holderHasMelt && !selfHasMelt;
    }

    // Boss damage after the pull and after the phase 2 threat reset.
    constexpr float BOSS_THREAT_FLOOR = 1200.0f, THREAT_CAP = 0.85f;
    // In phase 1 "tankHolds" means the owner of the current platform holds him: at the
    // 16:28 platform switch he sat on a ranged shaman and then on the previous tank
    // (60 yd away, no melee reach, so Flame Buffet) while damage went on.
    inline bool PhaseOneHolder(int victimTankIndex, int platform, int platformTanks)
    {
        return victimTankIndex >= 0 && victimTankIndex == PlatformOwner(platform, platformTanks);
    }
    // 17:33 pull: after the move to platform 1 the ranged waited ~16 s while the new tank
    // (who took him without a taunt, from ~0 threat) built 1200 threat and passed 85% of
    // their old threat. In phase 1 he only picks targets in his 2D melee reach
    // (SetIgnoreRangedTargets), so a damage dealer outside it can never take him: it only
    // waits for the platform owner to hold him. Bots (or pets) inside it keep the cap.
    inline bool PhaseOneThreatReady(float own, float tank, bool ownerHolds, bool inReach)
    {
        if (!ownerHolds) return false;
        if (!inReach) return true;
        return std::isfinite(own) && std::isfinite(tank) && tank >= BOSS_THREAT_FLOOR && own < tank * THREAT_CAP;
    }
    inline bool InReach2D(float distance2D) { return distance2D <= MELEE_REACH_2D + 2.0f; }
    inline bool ThreatReady(float own, float tank, bool tankHolds)
    {
        return tankHolds && std::isfinite(own) && std::isfinite(tank) && tank >= BOSS_THREAT_FLOOR && own < tank * THREAT_CAP;
    }

    // ---- Pre-pull staging ("positions" / "pull", 2026-11-22) ---------------
    // Out of combat he circles the room at z 44 (creature_movement_template 19514,
    // 8 points ~48 yd from the centre). On aggro he always flies to landing point 0
    // (boss_alar.cpp Aggro, m_uiCurrentPlatformId = 0) and the next is point 1
    // (m_uiFuturePlatformId = 1). So the pre-pull layout is exactly the phase 1
    // platform 0 layout: tank 0 at point 0, tank 1 already at point 1, the Ember tank
    // on the floor, melee and even healers on the point 0 ledge, ranged and odd
    // healers on the floor below it.
    constexpr int PREPULL_PLATFORM = 0;
    constexpr unsigned PREPULL_HOLD_MS = 600000;     // staging expires after 10 min
    // He circles once in roughly 30-40 s and is in shot range of the pull spot only on
    // one stretch, so the pull order waits up to 90 s for him to come round.
    constexpr unsigned PULL_WINDOW_MS = 90000;
    constexpr unsigned PREPULL_RETRY_MS = 2000;      // a failed or interrupted walk is retried
    constexpr unsigned COMMAND_DEDUPE_MS = 3000;     // one raid-chat command reaches every bot
    constexpr float PREPULL_ARRIVED = 2.5f;

    // He ignores ranged attackers when choosing a target and goes to point 0 anyway,
    // so the pull only has to start combat: a hunter (range, Misdirection onto the
    // point 0 tank), else a ranged damage dealer, else the point 0 tank. Lowest id
    // wins within a class of candidate. 0: nobody can pull.
    struct PullCandidate { std::uint64_t id = 0; bool hunter = false, rangedDps = false, pointZeroTank = false; };
    inline std::uint64_t PickPuller(PullCandidate const* candidates, int count)
    {
        std::uint64_t best = 0;
        int bestRank = 4;
        for (int i = 0; i < count; ++i)
        {
            PullCandidate const& c = candidates[i];
            int const rank = c.hunter ? 0 : c.rangedDps ? 1 : c.pointZeroTank ? 2 : 4;
            if (rank < bestRank || (rank == bestRank && rank < 4 && c.id < best)) { best = c.id; bestRank = rank; }
        }
        return bestRank < 4 ? best : 0;
    }

    // Staging holds a bot until it enters combat. After the pull order everyone,
    // the puller included (it waits on its pull spot), holds for PULL_WINDOW_MS at
    // most (a bot that never enters combat).
    inline bool PrepullHolds(bool armed, bool hasSpot, unsigned sinceIssuedMs, bool inCombat, bool pulled,
        unsigned sincePullMs)
    {
        if (!armed || !hasSpot || inCombat || sinceIssuedMs >= PREPULL_HOLD_MS) return false;
        return !pulled || sincePullMs < PULL_WINDOW_MS;
    }

    // ---- Ranged pull (2026-11-22) -------------------------------------------
    // From the floor he is out of reach: his patrol runs at z ~44, 46 yd above it,
    // beyond Auto Shot (35 yd, 41 with Hawk Eye). From the point 0 ledge his north
    // patrol point (332.5, 45.8, 43.7) is ~30 yd away. Collision probe
    // (tools/ArenaSpatial.py --map 550): floor 17.88 at the pull spot, clear sight to
    // patrol points 3, 4 and 5 and the stretches between them.
    // The pull spot is the outer melee spot on the point 0 ledge (tangent +5.5 yd from
    // the tank), ~(330.2, 61.8, 18.1).
    inline Point PullSpot() { return MeleeSpot(PREPULL_PLATFORM, 3); }
    constexpr float PULL_SHOT_RANGE = 34.0f;       // Auto/Arcane Shot 35 yd, minus a margin
    constexpr float PULL_MISDIRECT_RANGE = 45.0f;  // cast Misdirection as he approaches (30 s buff)
    constexpr float PULL_MELEE_RANGE = 30.0f;      // a non-hunter puller (spells 30 yd)
    enum class PullStep { Wait, Misdirect, Shoot };
    // misdirectUsable: a hunter that knows Misdirection, has it ready, is not already
    // carrying it, and the point 0 tank is alive and not this bot.
    // arrived: standing still on the pull spot (16:18 test: the hunter shot from the
    // stairs on the way up, missed the window, and Misdirection would expire unused).
    inline PullStep NextPullStep(bool hunter, float distance, bool los, bool misdirectUsable, bool arrived)
    {
        if (!arrived || distance < 0.0f) return PullStep::Wait;
        float const shot = hunter ? PULL_SHOT_RANGE : PULL_MELEE_RANGE;
        if (hunter && misdirectUsable && distance <= PULL_MISDIRECT_RANGE) return PullStep::Misdirect;
        return distance <= shot && los ? PullStep::Shoot : PullStep::Wait;
    }
} }
