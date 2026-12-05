#pragma once
#include <algorithm>
#include <cstdint>

// Pure Tempest Keep: The Eye (map 550) trash spacing rules, no server types, so they
// can be compiled by contrib/tests/TempestKeepTrashPolicyChecks.cpp.
//
// Phoenix-Hawk Hatchling (20038, EventAI spell list 2003801), verified in tbcmangos:
//   Silence 37160: instant, self-centred (implicit target 22), SpellRadius 13 = 10 yd,
//     6 s, on everyone around it. Every caster inside loses its heal/cast for 6 s.
//   Wing Buffet 37319: 1 s cast, knock-back (effect 98, 15 h / 17.5 v) in SpellRadius
//     18 = 15 yd around it plus ~1.6k fire in a 20 yd frontal cone.
// Tempest Falconer (20037, list 2003701):
//   Knockback 37317: instant, SpellRadius 13 = 10 yd, aimed at a random non-tank.
// Tempest-Smith (20042, list 2004201, Humanoid, MechanicImmuneMask=4):
//   Power Up 37112: channeled friendly buff (+50% dmg / +25% size, skip self).
//   Shell Shock 37118: instant, 30 yd range (RangeIndex 4), random non-tank (TargetId 101),
//     SpellRadius 13 = 10 yd AoE + 5 s stun (~3.0-4.0k Fire).
//   Fragmentation Bomb 37120: instant, 30 yd range (RangeIndex 4), random target (TargetId 100),
//     SpellRadius 32 = 12 yd splash + -5000 armor (~1.9-2.6k Fire).
//
// 2026-11-22 trace (four hatchling pulls, 24 bots): healers spent 50-60 % of each pull
// within 16 yd of a living hatchling, were silenced 5-14 s and airborne ~15 s per pull;
// every cast-time heal started then failed. Ranged and healers therefore keep out of
// these radii; tanks and melee stay on the mobs.
// 2026-11-23 trace: uncontrolled Tempest-Smiths hit stacked bots with Fragmentation
// Bomb (12 yd splash) and Shell Shock (10 yd); while any uncontrolled Tempest-Smith is
// in combat, ranged and healers also spread >= 12.5 yd from allies.
namespace ai { namespace TempestKeepTrashPolicy
{
    constexpr std::uint32_t MAP_THE_EYE = 550;
    constexpr std::uint32_t NPC_BLOODWARDER_LEGIONNAIRE = 20031, NPC_BLOODWARDER_VINDICATOR = 20032,
        NPC_ASTROMANCER = 20033, NPC_STAR_SCRYER = 20034,
        NPC_BLOODWARDER_MARSHAL = 20035, NPC_BLOODWARDER_SQUIRE = 20036,
        NPC_TEMPEST_FALCONER = 20037, NPC_PHOENIX_HAWK_HATCHLING = 20038,
        NPC_PHOENIX_HAWK = 20039,
        NPC_CRYSTALCORE_DEVASTATOR = 20040, NPC_CRYSTALCORE_SENTINEL = 20041,
        NPC_TEMPEST_SMITH = 20042, NPC_APPRENTICE_STAR_SCRYER = 20043,
        NPC_NOVICE_ASTROMANCER = 20044, NPC_NETHER_SCRYER = 20045,
        NPC_ASTROMANCER_LORD = 20046, NPC_CRIMSON_HAND_BATTLE_MAGE = 20047,
        NPC_CRIMSON_HAND_CENTURION = 20048, NPC_CRIMSON_HAND_BLOOD_KNIGHT = 20049,
        NPC_CRIMSON_HAND_INQUISITOR = 20050;
    constexpr std::uint32_t SPELL_CHARGED_ARCANE_EXPLOSION = 37106,
        SPELL_SMITH_POWER_UP = 37112,
        SPELL_SMITH_SHELL_SHOCK = 37118,
        SPELL_SMITH_FRAG_BOMB = 37120,
        SPELL_CENTURION_ARCANE_FLURRY = 37268,
        SPELL_NOVICE_FIRE_SHIELD = 37282,
        SPELL_NOVICE_FIRE_SHIELD_PULSE = 37283,
        SPELL_LORD_FIRE_SHIELD = 38732,
        SPELL_LORD_FIRE_SHIELD_PULSE = 38733;

    inline bool IsSwarmCasterAdd(std::uint32_t entry)
    {
        return entry == NPC_APPRENTICE_STAR_SCRYER || entry == NPC_NOVICE_ASTROMANCER;
    }

    // 2026-11-24 (second pass): the swarm-caster threat exemption starts only after
    // this opener. Exempt from the first second, Seed of Corruption / Blizzard landed
    // 1 s after the first Consecration (12:11:38) and pulled casters onto the ranged
    // stack, where their 10 yd Arcane Explosion killed two healers.
    constexpr unsigned SWARM_OPENER_HOLD_S = 4;
    inline bool SwarmThreatExempt(long combatSeconds)
    {
        return combatSeconds >= long(SWARM_OPENER_HOLD_S);
    }

    // 2026-11-26: Phoenix-Hawk (20039) adds +1,000,000 threat spikes (Dive / random-aggro),
    // pinning both DPS and tanks at ~1.0M-2.0M threat (95-100% ratio) and triggering the
    // 90% ThreatMultiplier cap across the raid. Hold only for the 4 s opener.
    inline bool IsPhoenixHawkThreatExempt(std::uint32_t mapId, std::uint32_t entry, long combatSeconds)
    {
        return mapId == MAP_THE_EYE && entry == NPC_PHOENIX_HAWK && SwarmThreatExempt(combatSeconds);
    }

    inline bool IsExemptFireShieldPulse(std::uint32_t mapId, std::uint32_t entry,
                                          std::uint32_t auraId, std::uint32_t triggeredId)
    {
        if (mapId != MAP_THE_EYE)
            return false;
        return (entry == NPC_NOVICE_ASTROMANCER && auraId == SPELL_NOVICE_FIRE_SHIELD &&
                triggeredId == SPELL_NOVICE_FIRE_SHIELD_PULSE) ||
            (entry == NPC_ASTROMANCER_LORD && auraId == SPELL_LORD_FIRE_SHIELD &&
                triggeredId == SPELL_LORD_FIRE_SHIELD_PULSE);
    }

    inline std::uint8_t CcPriority(std::uint32_t entry)
    {
        switch (entry)
        {
            case NPC_STAR_SCRYER:
            case NPC_TEMPEST_SMITH:
                return 3; // Domination MC + Starfall / Shell Shock + Frag Bomb AoE
            case NPC_ASTROMANCER:
            case NPC_CRIMSON_HAND_BATTLE_MAGE:
                return 2; // 45-yd Fireball Volley / caster AoE
            case NPC_BLOODWARDER_LEGIONNAIRE:
            case NPC_CRIMSON_HAND_CENTURION:
                return 1; // Whirlwind / Arcane Flurry
            default:
                return 0;
        }
    }

    // Before 2026-12-01 the Crimson Hand Blood Knight had no kill priority (0):
    //     case NPC_NOVICE_ASTROMANCER:
    //     case NPC_TEMPEST_SMITH:
    //         return 3;
    inline std::uint8_t KillPriority(std::uint32_t entry)
    {
        switch (entry)
        {
            case NPC_STAR_SCRYER:
            case NPC_NETHER_SCRYER:
                return 5; // Uncontrolled Mind Control casters
            case NPC_APPRENTICE_STAR_SCRYER:
                return 4; // 22k HP, 50-yd Arcane Volley
            case NPC_NOVICE_ASTROMANCER:
            case NPC_TEMPEST_SMITH:
            case NPC_CRIMSON_HAND_BLOOD_KNIGHT:
                return 3; // 26k HP Fire Nova+Rain / uncontrolled Shell Shock+Frag Bomb /
                          // Blood Knight: uninterruptible Flash of Light + Renew on the pack
            case NPC_BLOODWARDER_VINDICATOR:
            case NPC_ASTROMANCER:
            case NPC_ASTROMANCER_LORD:
                return 2;
            case NPC_BLOODWARDER_SQUIRE:
                return 1;
            default:
                return 0;
        }
    }
    constexpr float HATCHLING_PICKUP_RANGE = 24.0f;
    constexpr uint32_t HATCHLING_VERIFY_MS = 750, HATCHLING_RETRY_MS = 4000;
    enum class PickupStatus { Pending, Confirmed, Failed };

    inline PickupStatus HatchlingPickupStatus(uint32_t elapsed, bool tankHasVictim)
    {
        if (tankHasVictim) return PickupStatus::Confirmed;
        return elapsed < HATCHLING_VERIFY_MS ? PickupStatus::Pending : PickupStatus::Failed;
    }

    inline int HatchlingPickupRank(bool assigned, bool otherDuty, bool holdingPosition, bool taunt, bool opener)
    {
        if (otherDuty) return holdingPosition && taunt ? 1 : 0;
        if (taunt) return assigned ? 5 : 4;
        if (opener) return assigned ? 3 : 2;
        return 0;
    }

    constexpr float HATCHLING_RADIUS = 15.0f;          // Wing Buffet knock-back (Silence is 10)
    constexpr float FALCONER_RADIUS = 10.0f;           // Knockback
    constexpr float TEMPEST_SMITH_RADIUS = 12.0f;      // Shell Shock (10 yd + margin)
    constexpr float DEVASTATOR_RADIUS = 15.0f;         // Knock Away / splash buffer
    constexpr float SENTINEL_RADIUS = 20.0f;           // Charged Arcane Explosion (37106) 20 yd AoE
    constexpr float CENTURION_FLURRY_RADIUS = 10.0f;   // Arcane Flurry (37270) melee-range Arcane AoE
    constexpr float FRAGMENTATION_BOMB_RADIUS = 12.0f; // Fragmentation Bomb 37120 splash around target
    constexpr float MIND_CONTROL_RANGE = 18.5f;        // 20 yd Mind Control range minus margin
    constexpr float SMITH_SPELL_RANGE = 28.0f;         // 30 yd Tempest-Smith spell range minus margin
    constexpr float SMITH_OUTRANGE_DIST = 31.5f;       // > 30 yd Shell Shock / Frag Bomb range (soft healer bonus)
    constexpr float HEALER_SMITH_OUTRANGE_BONUS = 15.0f;
    constexpr float ALLY_OVERLAP_PENALTY = 6.0f;       // per-ally splash overlap penalty when spreading
    constexpr float SPACING_MAX_Z_DELTA = 3.5f;        // allow Crucible ramps/ledges (healers stood at z=21.3..22.1 vs 20.2 floor)

    inline bool IsCrystalcoreGolem(std::uint32_t entry)
    {
        return entry == NPC_CRYSTALCORE_DEVASTATOR || entry == NPC_CRYSTALCORE_SENTINEL;
    }
    inline bool DevastatorWallPack(bool raidDevastator, bool bossActive)
    {
        return raidDevastator && !bossActive;
    }

    inline bool IgnoreForDevastatorWall(bool wallPack, std::uint32_t entry, bool explosion, bool spin)
    {
        return wallPack && entry == NPC_CRYSTALCORE_DEVASTATOR && !explosion && !spin;
    }

    // The core adds the target's bounding radius; allow both radii.
    constexpr float REACH = 1.5f;
    // Hysteresis: leave below +0.5 yd of clearance, aim for +3.5 so neighbours and
    // mobs drifting a yard do not make the bot shuffle on the boundary.
    constexpr float TRIGGER_CLEARANCE = 0.5f, TARGET_CLEARANCE = 3.5f;
    // Healers keep the tank in range, ranged DPS their target (both with sight).
    constexpr float HEAL_RANGE = 36.0f, DPS_RANGE = 30.5f;
    constexpr float MAX_LEG_PATH = 20.0f;
    // Throttles: a leg runs at most ~travel/7 s; a failed search backs off so the bot
    // is never frozen by this rule (BotStallAndFreezeGuide).
    constexpr unsigned MOVE_GAP_MS = 1200, NO_SPOT_BACKOFF_MS = 3000;

    // Tank outer-wall dragging for Smiths and Devastators (keeps Knock Away / AoE clear of raid).
    constexpr float CRUCIBLE_CENTER_X = 432.59f, CRUCIBLE_CENTER_Y = 371.93f, CRUCIBLE_MAX_RADIUS = 135.0f;
    // Use the room radius from Void Reaver's encounter leash, not the larger legacy tank-wall envelope.
    inline bool InVoidReaverTrashRoom(float x, float y, float z)
    {
        constexpr float radius = 105.0f;
        float const dx = x - CRUCIBLE_CENTER_X, dy = y - CRUCIBLE_CENTER_Y;
        return dx * dx + dy * dy <= radius * radius && z >= 13.0f && z <= 25.0f;
    }

    inline bool IsVoidReaverRoomTrash(std::uint32_t entry)
    {
        return IsCrystalcoreGolem(entry) || entry == NPC_TEMPEST_SMITH || entry == 20052; // Crystalcore Mechanic
    }

    inline bool HoldVoidReaverRoomSpacing(bool inRoom, bool roomTrashEngaged, bool bossActive)
    {
        return inRoom && roomTrashEngaged && !bossActive;
    }

    // An approaching idle pack takes priority over non-urgent Smith/ally spacing.
    inline bool HoldRoomSoftSpacing(bool roomTrash, bool idlePackNearby, bool activeHazard)
    {
        return roomTrash && idlePackNearby && !activeHazard;
    }

    constexpr float ROOM_PACK_PATH_CLEARANCE = 30.0f;

    inline bool RoomLegClearsIdle(float startX, float startY, float ax, float ay, float bx, float by,
                                  float hostileX, float hostileY, float margin)
    {
        float const sx = startX - hostileX, sy = startY - hostileY;
        // If already inside the margin, allow holding distance or moving away, never deeper.
        float const start = std::sqrt(sx * sx + sy * sy);
        float const floor = std::min(margin, std::max(0.0f, start - 0.25f));
        float const vx = bx - ax, vy = by - ay;
        float const len2 = vx * vx + vy * vy;
        float const t = len2 > 0.0f ? std::max(0.0f, std::min(1.0f,
            ((hostileX - ax) * vx + (hostileY - ay) * vy) / len2)) : 0.0f;
        float const dx = ax + t * vx - hostileX, dy = ay + t * vy - hostileY;
        return dx * dx + dy * dy >= floor * floor;
    }

    constexpr float TANK_WALL_BACKOFF = 1.5f, TANK_WALL_MIN_SHIFT = 4.5f, TANK_WALL_STEP = 14.0f, TANK_WALL_MAX_PULL = 28.0f;
    constexpr unsigned TANK_WALL_RECHECK_MS = 4000;

    // Solarian-wing swarm packs (2 Bloodwarder Squire + 5 Apprentice Star Scryer + 5 Novice
    // Astromancer), verified in tbcmangos 2026-11-24:
    //   Arcane Explosion 38725 (Scryer, self, SpellRadius 13 = 10 yd)    -> keep 12 yd away.
    //   Fire Shield 37282 -> 37283 (Novice, 5 yd pulse, SpellRadius 8)  -> keep 6 yd away.
    //   Fire Nova 38728 (Novice, self, SpellRadius 10 = 30 yd)           -> healers only, who
    //     can stand at 32-36 yd and still reach the tank; DPS range is inside it anyway.
    //   Rain of Fire 37279 (Novice, random target, persistent area, SpellRadius 14 = 8 yd,
    //     6 s, ~700 per 2 s tick)                                       -> leave at once and
    //     spread >= 9 yd so one cast catches one bot, not the whole ranged stack.
    // 12:03 / 12:11 wipes: ranged and healers stood stacked 2-3 yd apart behind the player;
    // every Rain of Fire hit all of them (59k / 61k), and they stayed inside (Blizzard
    // channel, 3 s generic flee check), so the healers died at +21..+24 s.
    constexpr float APPRENTICE_EXPLOSION_RADIUS = 12.0f;
    constexpr float NOVICE_FIRE_SHIELD_RADIUS = 6.0f;
    constexpr float NOVICE_FIRE_NOVA_RADIUS = 30.0f;
    constexpr std::uint32_t SPELL_NOVICE_RAIN_OF_FIRE = 37279;
    constexpr float RAIN_OF_FIRE_RADIUS = 8.0f;
    constexpr float SWARM_SPREAD_RADIUS = 9.0f;

    // 0: not a hazard for this rule.
    // Before 2026-11-24 (second pass), swarm casters had no radius:
    // inline float Radius(std::uint32_t entry)
    // {
    //     return entry == NPC_PHOENIX_HAWK_HATCHLING ? HATCHLING_RADIUS :
    //         entry == NPC_TEMPEST_FALCONER ? FALCONER_RADIUS :
    //         entry == NPC_TEMPEST_SMITH ? TEMPEST_SMITH_RADIUS :
    //         entry == NPC_CRYSTALCORE_DEVASTATOR ? DEVASTATOR_RADIUS :
    //         entry == NPC_CRYSTALCORE_SENTINEL ? SENTINEL_RADIUS : 0.0f;
    // }
    inline float Radius(std::uint32_t entry)
    {
        return entry == NPC_PHOENIX_HAWK_HATCHLING ? HATCHLING_RADIUS :
            entry == NPC_TEMPEST_FALCONER ? FALCONER_RADIUS :
            entry == NPC_TEMPEST_SMITH ? TEMPEST_SMITH_RADIUS :
            entry == NPC_CRYSTALCORE_DEVASTATOR ? DEVASTATOR_RADIUS :
            entry == NPC_CRYSTALCORE_SENTINEL ? SENTINEL_RADIUS :
            entry == NPC_APPRENTICE_STAR_SCRYER ? APPRENTICE_EXPLOSION_RADIUS :
            entry == NPC_NOVICE_ASTROMANCER ? NOVICE_FIRE_SHIELD_RADIUS : 0.0f;
    }

    // Healers also stay out of the Novice Astromancer's 30 yd Fire Nova (they heal at 40).
    // Before 2026-11-24 (third pass):
    // inline float RoleRadius(std::uint32_t entry, bool healer)
    // {
    //     return (healer && entry == NPC_NOVICE_ASTROMANCER) ? NOVICE_FIRE_NOVA_RADIUS : Radius(entry);
    // }
    // 12:25:46 pull: the Novices are rarely all on the tanks, so a spot 32+ yd from every
    // Novice and <= 36 yd from a tank seldom existed. Healers made ~30 legs of 12-18 yd in
    // 34 s (no heals during a leg), still took 6.6-6.8k Fire Nova, and one 18 yd leg took
    // Jenusade toward Solarian's platform and pulled the boss. Healers now use the DPS radii.
    constexpr bool HEALERS_AVOID_FIRE_NOVA = false;
    inline float RoleRadius(std::uint32_t entry, bool healer)
    {
        return (HEALERS_AVOID_FIRE_NOVA && healer && entry == NPC_NOVICE_ASTROMANCER)
            ? NOVICE_FIRE_NOVA_RADIUS : Radius(entry);
    }

    // Optional (non-urgent) moves: a healer casts heals with cast times, and no heal lands
    // during a leg, so a healer re-spaces at most every 3 s; urgent moves (inside Rain of
    // Fire, Charged Arcane Explosion) ignore the gap.
    constexpr unsigned HEALER_MOVE_GAP_MS = 3000;
    inline unsigned MoveGapMs(bool healer) { return healer ? HEALER_MOVE_GAP_MS : MOVE_GAP_MS; }

    // Never walk closer than this to a hostile that is not yet fighting. Solarian pulled at
    // 32 yd (12:26:34) while the old 22 yd margin let a healer approach her.
    constexpr float OOC_SAFE_MARGIN = 22.0f, OOC_BOSS_SAFE_MARGIN = 45.0f;
    inline float OocSafeMargin(bool boss) { return boss ? OOC_BOSS_SAFE_MARGIN : OOC_SAFE_MARGIN; }

    // Ally spread: 12 yd against Fragmentation Bomb (Smith / golem pulls), 9 yd against
    // Rain of Fire (Novice Astromancer in combat); 0 = no spread.
    inline float SpreadRadius(bool smithFamily, bool rainOfFireCaster)
    {
        return smithFamily ? FRAGMENTATION_BOMB_RADIUS : rainOfFireCaster ? SWARM_SPREAD_RADIUS : 0.0f;
    }

    // Only ranged non-tanks move: tanks hold the pack and melee must stand in it.
    inline bool Mover(bool tank, bool ranged) { return !tank && ranged; }

    // A mob that is attacking this bot follows it, so it cannot be left behind;
    // a crowd-controlled one casts nothing.
    inline bool Counts(std::uint32_t entry, bool alive, bool inCombat, bool victimIsSelf, bool controlled)
    {
        return Radius(entry) > 0.0f && alive && inCombat && !victimIsSelf && !controlled;
    }

    // Clearance of one point from one mob hazard (negative = inside its radius).
    inline float Clearance(std::uint32_t entry, float distance)
    {
        return distance - Radius(entry) - REACH;
    }
    inline float Clearance(std::uint32_t entry, float distance, bool healer)
    {
        return distance - RoleRadius(entry, healer) - REACH;
    }

    // Clearance from a ground area (Rain of Fire): the bot's own bounding radius counts.
    inline float ZoneClearance(float distance, float radius)
    {
        return distance - radius - REACH;
    }
    // Standing inside the area itself: move now, even out of a cast.
    inline bool InsideZone(float distance2d, float radius)
    {
        return distance2d <= radius + 1.0f;
    }

    // Clearance from an ally for Fragmentation Bomb splash (negative = inside 12 yd splash).
    inline float AllyClearance(float distance)
    {
        return distance - FRAGMENTATION_BOMB_RADIUS;
    }
    inline float AllyClearance(float distance, float spreadRadius)
    {
        return distance - spreadRadius;
    }

    // Tanks, melee, and real players stay put so ranged/healer bots always yield to them.
    // Between two ranged/healer bots, only the higher GUID yields to prevent ping-pong.
    inline bool AllyCountsForTrigger(bool otherIsMover, std::uint64_t selfGuid, std::uint64_t otherGuid)
    {
        return !otherIsMover || selfGuid > otherGuid;
    }

    inline bool NeedsMove(float clearance) { return clearance < TRIGGER_CLEARANCE; }

    // A spot is worth the walk when it is safe, or at least 2 yd better (a narrow
    // corridor may not fit everyone; one blast fewer still helps).
    inline bool SpotWorthIt(float before, float after)
    {
        return after >= TARGET_CLEARANCE || after >= before + 2.0f;
    }

    // Crowd-aware overload: escaping a multi-ally splash stack is also worth the walk
    // when it strictly reduces overlap count without materially worsening min clearance.
    inline bool SpotWorthIt(float before, float after, int beforeOverlaps, int afterOverlaps)
    {
        return SpotWorthIt(before, after) || (after >= before - 0.5f && afterOverlaps < beforeOverlaps);
    }

    // Staggered Tempest-Smith Mind Control release (2026-11-27):
    // Never release two Mind Controlled Tempest-Smiths simultaneously when the golem dies.
    // Keep N-1 Smiths under Mind Control so the raid fights them one by one while the
    // remaining charmed Smith bombs/stuns the free Smith and casts Power Up on allies.
    inline bool ShouldReleaseSmithMc(bool bossActive, std::size_t liveGolems,
                                     std::size_t uncharmedSmiths, std::size_t charmedSmiths,
                                     bool isDesignatedRelease)
    {
        if (bossActive)
            return true;
        if (liveGolems > 0)
            return false;
        if (uncharmedSmiths + charmedSmiths <= 1)
            return true;
        if (uncharmedSmiths > 0)
            return false;
        return isDesignatedRelease;
    }

    // Once safe, a shorter walk wins.
    inline float SpotScore(float clearance, float travel)
    {
        return std::min(clearance, TARGET_CLEARANCE) * 10.0f - travel;
    }

    // 2026-12-01: Crimson Hand / Bloodwarder packs (verified in tbcmangos creature_spell_list +
    // spell_template). Every one of these mobs is immune to interrupt (26) and silence (9):
    //   Bloodwarder Marshal 20035   Whirlwind 36132: self aura 6 s, triggers 15589 every 1 s,
    //                                 SpellRadius 14 = 8 yd around the Marshal (300 % weapon).
    //   Bloodwarder Legionnaire 20031 Whirlwind 33500 -> 15578 every 2 s, also 8 yd.
    //   Crimson Hand Centurion 20048 Arcane Flurry 37268: channel (the mob stands still),
    //                                 melee component 37270 ~5.5k Arcane per second around it.
    //   Crimson Hand Battle Mage 20047 Blizzard 37263: persistent area, SpellRadius 14 = 8 yd.
    //   Crimson Hand Blood Knight 20049 Renew 37260 (Magic), Flash of Light at 50 %.
    //   Crimson Hand Inquisitor 20050 Power Infusion 37274 (Magic, self).
    // 14:29 pull: Arcane Flurry killed 14 bots in 7 s (376k), the Marshal's Whirlwind 92k, Blizzard 122k.
    constexpr std::uint32_t SPELL_MARSHAL_WHIRLWIND = 36132, SPELL_LEGIONNAIRE_WHIRLWIND = 33500,
        SPELL_BATTLE_MAGE_BLIZZARD = 37263, SPELL_BLOOD_KNIGHT_RENEW = 37260,
        SPELL_INQUISITOR_POWER_INFUSION = 37274;
    constexpr float WHIRLWIND_RADIUS = 8.0f;
    constexpr float BLIZZARD_RADIUS = 8.0f;

    // Radius of a spinning / channelled self-centred AoE aura, 0 = not a spin.
    inline float SpinRadius(std::uint32_t auraId)
    {
        return (auraId == SPELL_MARSHAL_WHIRLWIND || auraId == SPELL_LEGIONNAIRE_WHIRLWIND) ? WHIRLWIND_RADIUS :
            auraId == SPELL_CENTURION_ARCANE_FLURRY ? CENTURION_FLURRY_RADIUS : 0.0f;
    }
    // Arcane Flurry is a channel: the Centurion stands still, so everyone steps out, its tank
    // included (it keeps aggro and walks back afterwards). A whirlwinding warrior keeps chasing
    // its victim, so its victim and every tank hold; all other bots, melee included, step out.
    inline bool SpinCounts(bool channelled, bool tank, bool victimIsSelf)
    {
        return channelled || (!tank && !victimIsSelf);
    }
    // Clearance of a point from a spinning mob (negative = inside the blades).
    inline float SpinClearance(float distance, float radius)
    {
        return distance - radius - REACH;
    }
    // Within this distance of a counted spin, movement actions (reach melee, follow...) wait so a
    // bot that stepped out does not walk straight back in; held while the spin lasts plus a margin.
    inline bool SpinHoldsMovement(float distance, float radius)
    {
        return distance <= radius + REACH + TARGET_CLEARANCE + 4.0f;
    }
    constexpr unsigned SPIN_HOLD_MS = 800;

    // Ground areas everyone (ranged / healers) leaves at once.
    inline bool IsGroundZoneSpell(std::uint32_t spellId)
    {
        return spellId == SPELL_NOVICE_RAIN_OF_FIRE || spellId == SPELL_BATTLE_MAGE_BLIZZARD;
    }
    inline float GroundZoneRadius(std::uint32_t spellId)
    {
        return spellId == SPELL_BATTLE_MAGE_BLIZZARD ? BLIZZARD_RADIUS : RAIN_OF_FIRE_RADIUS;
    }

    // Offensive dispels (Purge / Dispel Magic / Spellsteal): the heal first, then the buff.
    inline std::uint8_t PurgeRank(std::uint32_t entry, std::uint32_t auraId)
    {
        if (entry == NPC_CRIMSON_HAND_BLOOD_KNIGHT && auraId == SPELL_BLOOD_KNIGHT_RENEW) return 2;
        if (entry == NPC_CRIMSON_HAND_INQUISITOR && auraId == SPELL_INQUISITOR_POWER_INFUSION) return 1;
        return 0;
    }

    inline bool JobInReach(bool healer, float distance)
    {
        return distance >= 0.0f && distance <= (healer ? HEAL_RANGE : DPS_RANGE);
    }

    // Duration of one leg (run speed 7 yd/s) plus a margin for path corners.
    inline unsigned LegMs(float travel) { return unsigned(travel / 7.0f * 1000.0f) + 600u; }
} }
