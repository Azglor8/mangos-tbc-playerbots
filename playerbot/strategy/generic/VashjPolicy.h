#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// Pure Lady Vashj rules (no server types) so they compile in
// contrib/tests/VashjPolicyChecks.cpp. Values verified 2026-11-14 against
// boss_lady_vashj.cpp, tbcmangos.creature_template / creature / gameobject /
// item_template / spell_template / creature_ai_scripts, the client DBCs
// (SpellRadius, SpellRange, SpellCastTimes, Lock) and the map 548 collision
// model (tools/ArenaSpatialProbe). See Server_Commands/Lady_Vashj_Raid_Strategy.md.
namespace ai { namespace VashjPolicy
{
    constexpr uint32_t NPC_VASHJ = 21212, NPC_ENCHANTED = 21958, NPC_TAINTED = 22009, NPC_ELITE = 22055,
        NPC_STRIDER = 22056, NPC_SPOREBAT = 22140, NPC_SPORE_TRIGGER = 22207;
    constexpr uint32_t GO_GENERATOR_FIRST = 185051, GENERATOR_COUNT = 4;

    // Tainted Core: spell slot 0 = Throw Key (40 yd, creates the item on a friend),
    // slot 1 = Opening (5 s cast, 5 yd, broken by damage) on a Shield Generator
    // (door, lock 1718 = key item 31088). Carrying it applies Paralyze (root).
    constexpr uint32_t ITEM_TAINTED_CORE = 31088;
    constexpr uint8_t CORE_THROW_INDEX = 0, CORE_USE_INDEX = 1;
    constexpr uint32_t SPELL_THROW_KEY = 38134, SPELL_OPENING = 3366, SPELL_PARALYZE = 38132;

    constexpr uint32_t SPELL_MAGIC_BARRIER = 38112;   // phase 2: all schools immune
    constexpr uint32_t SPELL_STATIC_CHARGE = 38280;   // 20 s, 38281 every 2 s, 10 yd around the carrier
    // 2026-12-04: Shock Blast (38509) is a magic spell on her victim with NO_REFLECTION but not
    // NO_REDIRECTION, so Unit::SelectMagnetTarget sends it to a Grounding Totem (8177; its effect
    // 8178 is a 20 yd party aura with SPELL_AURA_SPELL_MAGNET; 15 s category cooldown, 45 s).
    constexpr uint32_t SPELL_GROUNDING_TOTEM = 8177;   // SPELL_SHOCK_BLAST (38509) is defined below
    // Surge (38044): an Enchanted Elemental within interaction range of her casts it; it stacks a
    // permanent damage buff on her (up to 99) and its third effect instakills the elemental.
    constexpr uint32_t SPELL_SURGE = 38044;
    constexpr float GROUNDING_RADIUS = 20.0f, GROUNDING_DROP_RANGE = GROUNDING_RADIUS - 3.0f;
    // A shaman in the tank's party drops it when the tank has no magnet yet. Phase 2 has no
    // Shock Blast (she channels Forked Lightning behind her shield).
    inline bool GroundingDue(bool shockPhase, bool sameParty, bool tankGrounded, bool ready, float distanceToTank)
    {
        return shockPhase && sameParty && !tankGrounded && ready && distanceToTank <= GROUNDING_DROP_RANGE;
    }
    // 2026-12-04 (08:26 pull): a charged Oberek escaped, then his phase 1 spread spot (and a
    // Vampiric Touch "reach spell") walked him back into the ranged group three times: 82.7k
    // Static Charge splash on others. A charged bot that is clear holds where it is until the
    // aura ends; only the escape moves it. Her current victim (the tank) keeps tanking.
    inline bool ChargedHold(bool charged, bool tank) { return charged && !tank; }
    constexpr uint32_t SPELL_ENTANGLE = 38316;        // 15 yd root, melee mode only
    constexpr uint32_t SPELL_SHOCK_BLAST = 38509;     // victim, 5 s stun
    constexpr uint32_t SPELL_PANIC = 38258;           // strider, 11 yd fear every 2 s
    constexpr uint32_t SPELL_TOXIC_SPORES = 38575;    // 5 yd cloud, 30 s

    // Room: she stands on a flat platform (z 41.1 .. 42.9) that ends 58 yd from the
    // centre; steps then drop evenly to the outer ring (z 22.7 at 89 yd) where
    // every add of phase 2 appears.
    constexpr float CENTER_X = 29.8326f, CENTER_Y = -923.274f, CENTER_Z = 42.9f;
    constexpr float PLATFORM_Z = 41.3f, RIM_RADIUS = 57.0f, RIM_Z = 41.1f, OUTER_RADIUS = 89.5f, OUTER_Z = 22.7f;
    constexpr float ROOM_RADIUS = 96.0f;

    constexpr float PI = 3.14159265f, TWO_PI = 6.2831853f;
    constexpr float DEG = PI / 180.0f;

    // Expected floor height `radius` yards from the centre: inner dais, platform, steps.
    inline float FloorZ(float radius)
    {
        if (radius <= 22.0f) return CENTER_Z;
        if (radius <= 58.0f) return PLATFORM_Z;
        return std::max(OUTER_Z - 2.5f, RIM_Z - (radius - 58.0f) * 0.606f);
    }

    enum class Phase { One, Two, Three };

    // Magic Barrier is phase 2. Each generator removes 5% (70 -> 50), so no
    // barrier at or below 50% is phase 3 even for a bot that never saw the barrier.
    // Between 70% and the barrier she is walking to the centre.
    inline Phase PhaseOf(float healthPct, bool barrier, bool sawBarrier)
    {
        if (barrier) return Phase::Two;
        if (sawBarrier || healthPct <= 50.5f) return Phase::Three;
        return healthPct > 70.0f ? Phase::One : Phase::Two;
    }

    // ---- Hazards -----------------------------------------------------------
    constexpr float STATIC_RADIUS = 10.0f, STATIC_CLEAR = 12.5f;
    constexpr float SPORE_RADIUS = 5.0f, SPORE_CLEAR = 7.5f;
    // Before 2026-12-04 (07:55 pull): PANIC_RADIUS = 11, STRIDER_CLEAR = 15. Panic was not the
    // killer: Coilfang Strider (22056) has combat reach 9 (creature_model_info 18194), so its
    // melee lands at 9 + 1.5 (player) + 1.33 = 11.8 yd centre to centre, and at 14.5 yd while
    // both run (MELEE_LEEWAY 2.67). 13 of 29 deaths were Strider melee from 12-14.5 yd.
    // constexpr float PANIC_RADIUS = 11.0f, STRIDER_CLEAR = 15.0f;
    constexpr float STRIDER_MELEE_REACH = 9.0f + 1.5f + 1.33f;
    constexpr float STRIDER_RUN_REACH = STRIDER_MELEE_REACH + 8.0f / 3.0f;
    constexpr float PANIC_RADIUS = 11.0f, STRIDER_CLEAR = 20.0f;
    constexpr float ENTANGLE_RADIUS = 15.0f;

    // ---- Kill assignments --------------------------------------------------
    enum class Role { MainTank, EliteTank, Melee, Ranged, Healer };
    enum class Add { Tainted, Enchanted, Elite, Strider, Sporebat };

    constexpr float RANGED_REACH = 36.0f, SPOREBAT_REACH = 40.0f, MELEE_CHASE = 40.0f;
    constexpr float ELITE_RANGED_REACH = 46.0f;     // ranged help on a tanked Elite only this close
    constexpr float ATTACK_SIGHT = 58.0f;           // AttackAction refuses targets past SightDistance (60, 2D)
    constexpr float MAIN_TANK_LEASH = 18.0f;        // main tank stays by her in phase 2
    // Before 2026-12-04 (08:21 pull): 3. The second Tainted Elemental despawned at 12.6%: one shooter
    // became core crew 2 s after being picked and another walked 55 yd, so one warlock did most of it.
    // constexpr int TAINTED_SHOOTERS = 3;
    constexpr int TAINTED_SHOOTERS = 4;             // nearest ranged sent to each Tainted Elemental
    // 2026-12-04 (16:32 pull): Tainted 1 (88.8 yd from centre) had only 2 shooters inside ATTACK_SIGHT
    // (58 yd) and despawned at 61.6%. Assign up to 78 yd so all 4 shooters always walk in onto the rim.
    constexpr float TAINTED_SHOOTER_RANGE = 78.0f;
    // Bots with no other target join it from further out (lowest priority, so only when idle).
    constexpr int TAINTED_IDLE_PRIORITY = 30;
    // 2026-12-04 (09:03 pull) phase 2 damage split, updated 2026-12-04 (10:27 review):
    // All ranged (casters and hunters) focus-fire the Strider unless an Enchanted Elemental
    // comes within ENCHANTED_CLOSE of her (or the Tainted Elemental is up). Melee stand around
    // the centre and intercept Enchanted Elementals from all directions within MELEE_ENCHANTED_CLOSE
    // ahead of far Elites. Ranged never take an Elite.
    // Before 2026-12-04 (12:01 review): ENCHANTED_CLOSE = 22.0f (too low: 12 Surged Vashj); MELEE_ENCHANTED_CLOSE = 36.0f.
    // Before 2026-12-04 (11:41 review): ENCHANTED_CLOSE = 35.0f (elementals <= 35 yd were present 81% of Strider 1's life and hijacked all 11 ranged off the Strider).
    // Before 2026-12-04 (10:27 review): ENCHANTED_CLOSE = 30.0f;
    constexpr float ENCHANTED_CLOSE = 28.0f;
    constexpr float MELEE_ENCHANTED_CLOSE = 26.0f;
    // 2026-12-04 (12:27 pull): any elemental inside ENCHANTED_CLOSE pulled every ranged bot within
    // 36 yd off the Strider at once (12 bots on one 7k HP elemental, then all back), so the raid
    // flipped Strider <-> elemental every 2-5 s, re-opening with DoTs each time, and the 6 s between
    // 28 yd and her (they walk about 2.3 yd/s and reach her about 14-16 yd from her centre) was too
    // short. Now each elemental within ENCHANTED_WARN of her (about 10 s out) gets its own
    // ENCHANTED_INTERCEPTORS nearest ranged (AssignInterceptors, sticky to bots already on it); the
    // rest keep burning the Strider. Inside ENCHANTED_LAST anyone in reach takes it (last resort).
    // Before 2026-12-04 (13:28 review): ENCHANTED_WARN = 40.0f (assigned high-burst interceptors only ~10 s from Surge).
    constexpr float ENCHANTED_WARN = 50.0f;
    constexpr float ENCHANTED_LAST = 21.0f;
    constexpr int ENCHANTED_INTERCEPTORS = 3;
    constexpr float INTERCEPT_STICKY_YD = 15.0f;    // a bot already on the elemental counts this much nearer
    constexpr float MELEE_ELITE_LEASH = 44.0f;
    constexpr float STRIDER_REACH_SPELL_MIN = 26.0f;
    constexpr uint32_t STRIDER_OPEN_MS = 2000;
    // 2026-12-04 (09:30 pull): ranged with nothing in reach stood on quiet rim spots (Draegrian 150 s,
    // other casters 65-83 s with no target). They now walk toward an elemental in sight instead.
    constexpr int ENCHANTED_IDLE_PRIORITY = 20;
    // Tainted Elemental 22009 has SchoolImmuneMask 16 (Frost): a frost mage's Frostbolts did
    // nothing to it (Biana, 09:06:23-29, three casts at 2 yd, still 100%).
    inline bool TaintedImmune(bool mage, bool frostSpec) { return mage && frostSpec; }
    // Core crew in reach of the Tainted Elemental: the looter (its spot is the corpse), crew
    // already standing on their relay spot, and relay receivers already in range and sight
    // shoot it before walking off to relay spots. 2026-12-04 (08:44, updated 10:27).
    // Before 2026-12-04 (10:27 review): inline bool CrewShootsTainted(bool looter, bool atSpot) { return looter || atSpot; }
    inline bool CrewShootsTainted(bool looter, bool atSpot, bool inRangeAndSight = false)
    {
        return looter || atSpot || inRangeAndSight;
    }

    struct Candidate
    {
        Add add;
        float botDistance;      // bot -> add, 3D
        float centreDistance;   // add -> platform centre, 2D
        bool tankHolds;         // Elite: a group tank is its victim (or no tank is left)
        bool mine;              // Elite assigned to this tank / Tainted assigned to this shooter
    };

    // 0 = not this bot's target; higher wins, ties go to the nearer add.
    // Striders fear everything within 11 yd, so nothing melees them. Elites
    // are for the tanks and melee only. Enchanted Elementals must never reach her:
    // hunters take every one in reach (nearest to her first); casters burn the
    // Strider and switch to an elemental only once it is within ENCHANTED_CLOSE of her.
    // Before 2026-12-04: "hunters take every one in reach, other ranged those already on the platform."
    inline int AddPriority(Role role, bool hunter, bool sporebatDuty, Candidate const& c)
    {
        if (role == Role::Healer) return 0;
        bool const onPlatform = c.centreDistance <= RIM_RADIUS + 2.0f;
        switch (c.add)
        {
            case Add::Tainted:
                if (role == Role::MainTank || role == Role::EliteTank) return 0;
                // Before 2026-12-04 (08:21): nothing past 20 yd (melee) / 36 yd (ranged) unless assigned,
                // while 30-50% of every DPS bot's phase 2 snapshots had no target at all.
                // if (role == Role::Melee) return c.botDistance <= 20.0f ? 100 : 0;
                // return c.mine || c.botDistance <= RANGED_REACH ? 100 : 0;
                if (role == Role::Melee) return c.botDistance <= 20.0f ? 100 : c.botDistance <= MELEE_CHASE ? TAINTED_IDLE_PRIORITY : 0;
                return c.mine || c.botDistance <= RANGED_REACH ? 100 : c.botDistance <= ATTACK_SIGHT ? TAINTED_IDLE_PRIORITY : 0;
            case Add::Enchanted:
                // Before 2026-12-04 (09:30 pull): only within 18 yd of her.
                // Before 2026-12-04 (10:27 review): if (role == Role::MainTank) return c.centreDistance <= ENCHANTED_CLOSE ? 60 : 0;
                if (role == Role::MainTank) return c.centreDistance <= MELEE_ENCHANTED_CLOSE ? 60 : 0;
                if (role == Role::EliteTank) return onPlatform && c.botDistance <= 25.0f ? 40 : 0;
                // Before 2026-12-04 (10:27 review): if (role == Role::Melee) return onPlatform && c.botDistance <= MELEE_CHASE ? 50 : 0;
                if (role == Role::Melee)
                {
                    if (c.centreDistance <= MELEE_ENCHANTED_CLOSE) return 85;
                    return onPlatform && c.botDistance <= MELEE_CHASE ? 50 : 0;
                }
                // Before 2026-12-04 (10:27 review): hunters took every elemental in reach (80) ahead of Striders.
                // if (c.botDistance > RANGED_REACH) return c.botDistance <= ATTACK_SIGHT ? ENCHANTED_IDLE_PRIORITY : 0;
                // if (hunter) return 80;
                // return c.centreDistance <= ENCHANTED_CLOSE ? 90 : 60;
                // Before 2026-12-04 (12:01 review): allowed ranged up to ATTACK_SIGHT (58 yd) to drop Strider for a close elemental.
                // Only ranged already within RANGED_REACH (36 yd) switch off Strider for an elemental <= ENCHANTED_CLOSE (28 yd).
                // Before 2026-12-04 (12:27 review): every ranged bot in reach dropped the Strider for any
                // elemental within ENCHANTED_CLOSE (raid-wide Strider <-> elemental flip every 2-5 s).
                // if (c.centreDistance <= ENCHANTED_CLOSE && c.botDistance <= RANGED_REACH)
                //     return 92;
                // Assigned interceptor (mine): this elemental first, walking to it if needed.
                if (c.mine && c.botDistance <= ATTACK_SIGHT) return 92;
                if (c.centreDistance <= ENCHANTED_LAST && c.botDistance <= RANGED_REACH)
                    return 92;
                if (c.botDistance > RANGED_REACH) return c.botDistance <= ATTACK_SIGHT ? ENCHANTED_IDLE_PRIORITY : 0;
                return 60;
            case Add::Elite:
                if (role == Role::MainTank) return c.mine ? 90 : 0;
                if (role == Role::EliteTank) return c.mine ? 90 : (c.tankHolds ? 0 : 85);
                if (!c.tankHolds) return 0;
                // 2026-12-04 (09:03 pull): ranged never take an Elite.
                if (role == Role::Ranged) return 0;
                // Before 2026-12-04 (10:27 review): if (role == Role::Melee) return 70;
                if (role == Role::Melee) return c.centreDistance <= MELEE_ELITE_LEASH ? 70 : 40;
                return c.botDistance <= ELITE_RANGED_REACH ? 40 : 0;
            case Add::Strider:
                // Before 2026-12-04 (10:27 review): casters 88, hunters 70/55.
                // Now all ranged (casters and hunters) focus the Strider unless an elemental is close to her.
                if (role != Role::Ranged) return 0;
                (void)hunter;
                return 88;
            case Add::Sporebat:
                return role == Role::Ranged && sporebatDuty && c.botDistance <= SPOREBAT_REACH ? 75 : 0;
        }
        return 0;
    }

    // Interceptor assignment (2026-12-04, 12:27 review). dist[e][b] = 2D distance from elemental e
    // (sorted most urgent first: nearest to her) to ranged bot b, negative = not eligible;
    // onIt[e][b] = bot b already has elemental e selected. Round robin: every urgent elemental gets
    // one bot before any gets a second, so two elementals arriving together are both covered.
    // Returns, per bot, the elemental index it intercepts or -1 (stays on the Strider).
    // 2026-12-04 (user, 12:27 review): split the damage by how fast it lands. Instant / front-loaded
    // damage (hunters, mages, elemental shamans) switches onto an elemental or the Tainted Elemental
    // at once; DoT ramp-up (shadow priests, affliction warlocks) is wasted on adds that die in
    // seconds, so those stay on the Strider and are picked only when nobody else is near.
    // The penalty is added to the bot's distance (yd) when choosing interceptors and Tainted shooters.
    enum class Burst { High, Medium, Low };
    inline Burst BurstOf(bool hunter, bool mage, bool elementalShaman, bool shadowPriest, bool afflictionWarlock)
    {
        if (hunter || mage || elementalShaman) return Burst::High;
        if (shadowPriest || afflictionWarlock) return Burst::Low;
        return Burst::Medium;                       // destruction / demonology warlocks, balance druids
    }
    constexpr float BURST_MEDIUM_PENALTY = 12.0f, BURST_LOW_PENALTY = 45.0f;
    inline float BurstPenalty(Burst burst)
    {
        return burst == Burst::High ? 0.0f : burst == Burst::Medium ? BURST_MEDIUM_PENALTY : BURST_LOW_PENALTY;
    }

    // Before 2026-12-04 (burst split): no per-bot penalty.
    template <typename DistanceGrid, typename FlagGrid>
    inline std::vector<int> AssignInterceptors(DistanceGrid const& dist, FlagGrid const& onIt, size_t bots,
        int perElemental = ENCHANTED_INTERCEPTORS, std::vector<float> const* penalty = nullptr)
    {
        std::vector<int> assigned(bots, -1);
        for (int round = 0; round < perElemental; ++round)
            for (size_t e = 0; e < dist.size(); ++e)
            {
                int pick = -1;
                float pickKey = 0.0f;
                for (size_t b = 0; b < bots; ++b)
                {
                    if (assigned[b] >= 0 || dist[e][b] < 0.0f || dist[e][b] > ATTACK_SIGHT) continue;
                    // Before 2026-12-04 (burst split): float const key = dist[e][b] - (onIt[e][b] ? INTERCEPT_STICKY_YD : 0.0f);
                    float const key = dist[e][b] - (onIt[e][b] ? INTERCEPT_STICKY_YD : 0.0f) +
                        (penalty && b < penalty->size() ? (*penalty)[b] : 0.0f);
                    if (pick < 0 || key < pickKey) { pick = int(b); pickKey = key; }
                }
                if (pick >= 0) assigned[pick] = int(e);
            }
        return assigned;
    }

    // 2026-12-04 (12:27 pull): about 300 phase 2 GCDs went on debuffs and DoTs with no direct damage
    // on Enchanted Elementals (Corruption 68, Hunter's Mark 48, Faerie Fire 47, Insect Swarm 32,
    // curses 27, Vampiric Embrace 27, Shadow Word: Pain 20...). They die within seconds of coming in
    // range (Tainted: 15 s life), so only direct damage counts. Slows, roots, stuns, fears and
    // channels (Mind Flay, Drain) stay allowed.
    inline bool ShortLivedAdd(uint32_t entry) { return entry == NPC_ENCHANTED || entry == NPC_TAINTED; }
    inline bool WastedOnShortLived(bool harmful, bool auraOnly, bool channeled, bool controls)
    {
        return harmful && auraOnly && !channeled && !controls;
    }

    // 2026-12-03 (first pull, 15:47): no tank ever holds these adds, so the generic
    // threat cap read "tank threat 0 = 100% relative" and silenced every DPS spell
    // on them. Enchanted Elementals walked into her (Surge, Forked Lightning 2.5k ->
    // 27k) and the Tainted Elemental despawned at 35%. Only Elites are tanked.
    inline bool ThreatExempt(uint32_t entry)
    {
        return entry == NPC_ENCHANTED || entry == NPC_TAINTED || entry == NPC_STRIDER || entry == NPC_SPOREBAT;
    }

    // Hazard escape fallback: how deep a spot sits inside one hazard (0 = clear).
    // When no spot clears every hazard without going deeper into another (a charged
    // bot in a crowd), the spot with the least total depth below the current one wins.
    inline float HazardDepth(float distance, float radius) { return std::max(0.0f, radius - distance); }
    constexpr float ESCAPE_MIN_RELIEF = 1.5f;

    // 2026-12-04 (07:38 pull): a Strider kiter on the far side of the platform stood still for
    // 50 s. Kite routes may not dip inside 44 yd of the centre (the core relay), and a navmesh
    // path between two rim spots is a straight chord. The fallback walks the rim in legs of at
    // most RIM_ARC_STEP, whose chords stay outside that limit.
    constexpr float KITE_INNER_LIMIT = 44.0f;
    constexpr float RIM_ARC_RADIUS = RIM_RADIUS - 2.0f;
    constexpr float RIM_ARC_STEP = 30.0f * DEG;
    inline int RimArcLegs(float sweep) { return std::max(1, int(std::ceil(std::fabs(sweep) / RIM_ARC_STEP - 1e-4f))); }
    // Closest approach to the centre of a straight leg between two points `radius` from it.
    inline float ChordInnerRadius(float radius, float angle) { return radius * std::cos(0.5f * angle); }

    // A slow is cast from outside the Panic clear distance; inside it the bot steps out first
    // (the backup shaman cast Frost Shock from 10.9 yd and died in the same second, 07:41:07).
    inline bool SlowFromSafeRange(float distance, bool canMove) { return distance >= STRIDER_CLEAR || !canMove; }

    // Elite i (sorted by GUID) belongs to tank (i mod tanks).
    inline int EliteTankFor(int eliteIndex, int tanks) { return tanks > 0 && eliteIndex >= 0 ? eliteIndex % tanks : -1; }

    // 2026-12-04 (15:53 pull): first tank target alone does not count as a successful Elite pickup;
    // keep backup rescue active until real tank threat or hold duration confirms it.
    constexpr float ELITE_HOLD_THREAT = 600.0f;
    constexpr uint32_t ELITE_HOLD_MS = 2000;
    inline bool ElitePickupHeld(bool victimIsTank, float victimThreat, uint32_t heldMs)
    {
        return victimIsTank && (victimThreat >= ELITE_HOLD_THREAT || heldMs >= ELITE_HOLD_MS);
    }

    // 2026-12-04 (15:53 pull): Welilan held core #2 > 4.8 yd from the generator with plan.crew.size() == 1
    // and logged core_wait_receiver (tgt=none) for 33 s with no replan. Rebuild immediately whenever a rooted
    // holder cannot reach a generator and has no valid next receiver in throw range/sight.
    inline bool CoreNeedsReplan(bool hasHolder, bool holderAtGenerator, size_t spotsCount, bool nextSpotReachable)
    {
        return hasHolder && !holderAtGenerator && (spotsCount < 2 || !nextSpotReachable);
    }

    // A Strider is not a raid-tank target. Gate support against its actual kiter's
    // threat, including the bot's pet, even though the generic raid cap is exempt.
    inline bool StriderSupportReady(bool kiterHolds, float kiter, float own, float pet)
    {
        return kiterHolds && kiter >= 650.0f && std::max(own, pet) < 0.65f * kiter;
    }

    // 2026-12-03 (21:31 pull): neither Strider died; the first lived two minutes and Strider
    // melee landed 13 killing blows. Support waited for the kiter to hold it, but heal threat
    // kept it on the healers, so only the kiter's slows ever hit it. A Strider that is off its
    // kiter this long (or has no living kiter) is burned by every ranged bot instead.
    constexpr uint32_t STRIDER_BURN_LOOSE_MS = 4000;
    inline bool StriderBurn(bool kiterAlive, uint32_t looseMs)
    {
        return !kiterAlive || looseMs >= STRIDER_BURN_LOOSE_MS;
    }
    // 2026-12-04 (10:27 review): open full ranged focus once the Strider is controlled,
    // after STRIDER_OPEN_MS, or when StriderBurn applies (a single Distracting Shot gave
    // 900 threat so StriderSupportReady locked out casters after one spell).
    inline bool StriderDamageOpen(bool isOwner, bool kiterAlive, uint32_t sinceMs, uint32_t looseMs, bool controlled)
    {
        return isOwner || controlled || sinceMs >= STRIDER_OPEN_MS || StriderBurn(kiterAlive, looseMs);
    }

    // Hunters kite first: Distracting Shot (27020: 900 threat, instant, 8 s cooldown) takes the
    // Strider back from a healer and Concussive Shot is instant. Subtracted from the kiter cost.
    constexpr float KITER_HUNTER_BONUS = 60.0f;
    constexpr uint32_t STRIDER_BACKUP_GRAB_MS = 2000;   // backup grabs once it has been loose this long
    // Take the Strider back with Distracting Shot: it chases someone else, the hunter stands
    // outside Panic with sight, inside the shot's range.
    inline bool StriderGrab(bool victimIsHunter, float distance, bool sight)
    {
        // Before 2026-12-04 (12:01 review): distance >= STRIDER_CLEAR (20 yd); Rultu grabbed at 18.5 yd while closing and died.
        // Before 2026-12-04 (15:53 review): distance >= STRIDER_CLEAR + 5.0f (too restrictive at 20-24 yd).
        // Before 2026-12-04: distance > PANIC_RADIUS + 2 (13 yd): the Strider turns on the
        // hunter already inside its running melee reach (14.5 yd).
        // return !victimIsHunter && sight && distance > PANIC_RADIUS + 2.0f && distance <= 35.0f;
        // return !victimIsHunter && sight && distance >= STRIDER_CLEAR + 5.0f && distance <= 35.0f;
        return !victimIsHunter && sight && distance >= STRIDER_CLEAR && distance <= 35.0f;
    }

    // 2026-12-04 (15:53 pull): backup ranged slows immediately if primary has no instant snare window
    // ready right away, or after 500 ms (replaced the 2000 ms backup slow delay).
    inline bool BackupSlowReady(bool unslowed, bool primaryHasInstantWindow, uint32_t sinceMs)
    {
        return unslowed && (!primaryHasInstantWindow || sinceMs >= 500u);
    }

    constexpr uint32_t FAST_FROSTBOLT = 116; // rank 1, only the opening/peel slow
    inline bool StriderFastCastSafe(float distance, bool chasingCaster, uint32_t castMs)
    {
        if (distance < STRIDER_CLEAR + 2.0f) return false;
        // Before 2026-12-04: PANIC_RADIUS + 2 + 7 yd/s * cast (Panic, not the melee reach).
        // return !chasingCaster || distance >= PANIC_RADIUS + 2.0f + 7.0f * float(castMs) / 1000.0f;
        return !chasingCaster || distance >= STRIDER_RUN_REACH + 2.0f + 7.0f * float(castMs) / 1000.0f;
    }

    // 2026-12-04 (07:55 pull): the chased kiter stopped for Multi-Shot / Steady Shot with the
    // Strider 16-20 yd away; it closes 7 yd/s while he stands. A bot the Strider chases starts
    // a spell only if the Strider is still outside its running melee reach when the cast ends.
    inline bool StriderChaseCastSafe(float distance, uint32_t castMs)
    {
        if (castMs == 0) return distance >= STRIDER_RUN_REACH + 1.0f;   // instants cast on the move
        return distance >= STRIDER_RUN_REACH + 2.0f + 7.0f * float(castMs) / 1000.0f;
    }

    // 2026-12-04 (07:55 pull): the chased kiter (Rultu) escaped in 4-5 yd hops: the escape
    // scored the nearest spot that cleared the hazard, and every 0.8 s a new hop stopped him
    // first (MotionMaster Clear + StopMoving). Net 4 yd/s against the Strider's 7; it caught
    // him. A bot the Strider chases runs one long leg (at least STRIDER_FLEE_MIN_LEG) to the spot
    // farthest from it, and is not re-planned while the leg's end is still clear of it.
    constexpr float STRIDER_FLEE_MIN_LEG = 17.0f;
    inline bool StriderFleeLeg(float legLength) { return legLength >= STRIDER_FLEE_MIN_LEG; }
    inline float StriderFleeScore(float strider, float legLength) { return strider - 0.1f * legLength; }
    // endMargin: how far the leg's end lies outside the nearest hazard (negative: inside).
    inline bool KeepFlight(bool moving, float leftToGo, float endMargin)
    {
        return moving && leftToGo > 3.0f && endMargin >= 0.0f;
    }

    // Corpse pickup favors immediate loot or real walking distance. Keep a moving
    // incumbent unless the alternative saves enough route to justify a handoff.
    inline bool BetterCorePickup(float candidate, float incumbent, bool immediate)
    {
        return std::isfinite(candidate) && (immediate ? candidate < incumbent : candidate + 5.0f < incumbent);
    }

    // Boss damage after the pull and after the phase 3 threat wipe.
    constexpr float BOSS_THREAT_FLOOR = 1500.0f, THREAT_CAP = 0.90f;
    inline bool BossThreatReady(float own, float pet, float tank, bool tankHolds)
    {
        return tankHolds && std::isfinite(own) && std::isfinite(pet) && std::isfinite(tank) &&
            tank >= BOSS_THREAT_FLOOR && own < tank * THREAT_CAP && pet < tank * THREAT_CAP;
    }

    // ---- Standing spots ----------------------------------------------------
    // Phase 1 / 3: ranged at 26 yd and healers at 21 yd around her (outside the
    // 15 yd Entangle). Phase 2: idle ranged on the rim where they see down the
    // steps, healers at 38 yd between rim and centre, idle melee at 22 yd.
    // The rings follow her once she is ANCHOR_SHIFT from their centre, so a caster
    // on the 26 yd ring is 20 .. 32 yd from her (inside every nuke range).
    // Before 2026-12-04 (12:01 review): RING_MELEE_P2 = 15.0f;
    // Before 2026-12-04 (11:41 review): RING_RANGED_P2 = 36.0f (left ranged >= 53.5 yd from 89.5 yd Tainted/Enchanted spawns; Tainted 2/3 despawned and Elementals walked untouched to 21 yd).
    // Before 2026-12-04 (10:27 review): RIM_RADIUS (57 yd) placed opposite ranged > 58 yd
    // from Striders and behind columns; RING_HEALER_P2 = 38.0f, RING_MELEE_P2 = 22.0f, RING_ELITE_P2 = 34.0f.
    constexpr float RING_RANGED = 26.0f, RING_RANGED_P2 = 46.0f, RING_HEALER = 21.0f, RING_HEALER_P2 = 26.0f, RING_MELEE_P2 = 12.0f;
    constexpr float MAIN_TANK_P2 = 5.0f;
    // Idle Elite tanks in phase 2 wait spread on this ring instead of wherever the last add
    // died: the 21:31 pull's second Elite reached the rim casters 15 s before its tank.
    constexpr float RING_ELITE_P2 = 28.0f;
    constexpr float ANCHOR_SHIFT = 6.0f;
    constexpr float SLOPE_VIEW_RADIUS = 80.0f;      // a rim spot must see this far down its own bearing
    constexpr float SPOT_TOLERANCE = 5.0f, SPOT_SHIFT = 6.0f * DEG;
    // 2026-12-04 (16:32 pull): P2 healer leash. Allow healers a wide P2 leash (16 yd from
    // spot, up to 56 yd from centre) unless urgent or carrying coreHealer duty.
    // Before 2026-12-04: constexpr float HEALER_P2_TOLERANCE = 16.0f, HEALER_P2_MAX_RADIUS = 42.0f;
    constexpr float HEALER_P2_TOLERANCE = 16.0f, HEALER_P2_MAX_RADIUS = 56.0f;
    inline bool HealerP2NeedsSpot(float spotDist, float centreDist)
    {
        return centreDist > HEALER_P2_MAX_RADIUS || spotDist > HEALER_P2_TOLERANCE;
    }

    // Phase 2 four-stairhead pods (cardinal bearings 0, 90, 180, 270 deg; generators/columns sit
    // on the diagonals +-45, +-135 deg). Up to 3 ranged (54 yd) and 1 healer (38 yd) anchor each
    // staircase; extra bots act as floaters and backfill dead primary seats without rotating
    // living pods.
    constexpr int STATION_COUNT = 4;
    constexpr int STATION_MAX_RANGED = 3;
    constexpr int STATION_MAX_HEALERS = 1;
    constexpr float STATION_RANGED_RADIUS = 54.0f;
    constexpr float STATION_HEALER_RADIUS = 38.0f;
    constexpr float STATION_RANGED_SPREAD = 12.0f * DEG;

    struct StationAssignment
    {
        bool floater = false;
        int station = 0;        // 0..STATION_COUNT-1 when !floater
        int seat = 0;           // 0..maxPerStation-1 when !floater
        int floaterIndex = 0;   // living index among remaining floaters when floater
        int floaterCount = 0;   // total remaining living floaters when floater
    };

    inline StationAssignment AssignStation(std::vector<bool> const& rosterAlive, int myRosterIndex, int maxPerStation)
    {
        int const size = int(rosterAlive.size());
        int const cap = std::min(size, STATION_COUNT * std::max(1, maxPerStation));
        if (myRosterIndex < 0 || myRosterIndex >= size)
            return { true, 0, 0, 0, 1 };
        if (myRosterIndex < cap)
            return { false, myRosterIndex % STATION_COUNT, myRosterIndex / STATION_COUNT, 0, 0 };

        std::vector<int> vacant;
        for (int i = 0; i < cap; ++i)
            if (!rosterAlive[i]) vacant.push_back(i);

        int myLivingFloaterIdx = 0;
        int totalLivingFloaters = 0;
        for (int j = cap; j < size; ++j)
        {
            if (!rosterAlive[j]) continue;
            if (j < myRosterIndex) ++myLivingFloaterIdx;
            ++totalLivingFloaters;
        }
        if (myLivingFloaterIdx < int(vacant.size()))
        {
            int const slot = vacant[myLivingFloaterIdx];
            return { false, slot % STATION_COUNT, slot / STATION_COUNT, 0, 0 };
        }
        return { true, 0, 0, myLivingFloaterIdx - int(vacant.size()),
            std::max(1, totalLivingFloaters - int(vacant.size())) };
    }

    inline float StationBearing(int station, int seat, bool healer)
    {
        float const base = float(std::max(0, station) % STATION_COUNT) * (0.5f * PI);
        if (healer || seat <= 0) return base;
        int const step = (seat + 1) / 2;
        float const sign = (seat % 2) ? 1.0f : -1.0f;
        return base + sign * float(step) * STATION_RANGED_SPREAD;
    }

    inline float RingBearing(int index, int count, float offset)
    {
        return offset + TWO_PI * float(std::max(0, index)) / float(std::max(1, count));
    }

    // k-th alternative bearing when a spot has no floor or no sight: 0, +1, -1, +2, -2 ... steps.
    inline float ShiftedBearing(float bearing, int attempt)
    {
        int const step = (attempt + 1) / 2;
        return bearing + (attempt % 2 ? 1.0f : -1.0f) * float(step) * SPOT_SHIFT;
    }

    // ---- Tainted Core relay ------------------------------------------------
    // Throw range 40 yd; 37 yd centre to centre leaves room for a step of drift.
    constexpr float THROW_RANGE = 40.0f, THROW_LIMIT = 37.0f, THROW_CHECK = 39.0f;
    constexpr float LOOT_STAND = 3.0f, LOOT_REACH = 4.5f;
    // The generator sits 2.7 yd above the floor: 2.2 yd beside it is 3.5 yd away in 3D.
    constexpr float GENERATOR_STAND = 2.2f, GENERATOR_REACH = 4.8f;
    constexpr uint32_t CORE_RETRY_MS = 1500;        // after a failed loot / throw / opening the bot does other things this long
    constexpr float CREW_SPOT_TOLERANCE = 2.5f, CREW_READY = 5.0f;
    constexpr uint32_t CORE_FLIGHT_GRACE_MS = 3500;
    // 2026-12-04 (16:32 pull): Biana logged core_wait_receiver on Inisto for 25 s when a Strider
    // forced Inisto off generator #4. Replan onto an alternate generator if the carrier holds
    // out of generator reach with an unready receiver this long.
    constexpr uint32_t CORE_HOLD_REPLAN_MS = 4000;
    inline bool CoreHoldStalled(bool hasHolder, bool holderAtGen, uint32_t heldMs, bool nextReady)
    {
        return hasHolder && !holderAtGen && !nextReady && heldMs >= CORE_HOLD_REPLAN_MS;
    }
    constexpr int MAX_CHAIN = 7;

    // A carrier below the platform throws up to the rim first.
    inline bool OnSlope(float z) { return z < PLATFORM_Z - 3.0f; }
    inline int Hops(float distance) { return std::max(1, int(std::ceil(distance / THROW_LIMIT))); }

    // Rim candidates lean from the source bearing toward the generator: k = -6 .. 12 steps of 2 degrees.
    constexpr int RIM_FIRST = -6, RIM_LAST = 12;
    inline float RimBearing(float sourceBearing, float generatorBearing, int k)
    {
        float diff = std::fmod(generatorBearing - sourceBearing + PI, TWO_PI);
        if (diff < 0.0f) diff += TWO_PI;
        diff -= PI;
        return sourceBearing + (diff < 0.0f ? -1.0f : 1.0f) * float(k) * 2.0f * DEG;
    }

    // Sideways offsets tried for a relay spot between two platform points.
    constexpr float CHAIN_OFFSETS[] = { 0.0f, 6.0f, -6.0f, 12.0f, -12.0f };

    // Crew preference: melee damage dealers first (they have the least to do in
    // phase 2), healers last. Added to the walking distance.
    inline float CrewPenalty(Role role, bool hunter)
    {
        switch (role)
        {
            case Role::Melee: return 0.0f;
            case Role::Ranged: return hunter ? 35.0f : 20.0f;
            case Role::Healer: return 60.0f;
            default: return 1000.0f;
        }
    }

    // 2026-12-04 (09:03 pull): the looter stands on the live Tainted Elemental, where a hunter is
    // inside its dead zone and a frost mage's school is immune. Both cost as much as a healer.
    constexpr float LOOTER_NO_DAMAGE_PENALTY = 40.0f;
    inline float LooterPenalty(bool looterSlot, bool hunter, bool taintedImmune)
    {
        return looterSlot && (hunter || taintedImmune) ? LOOTER_NO_DAMAGE_PENALTY : 0.0f;
    }

    inline bool ThrowReady(bool receiverAlive, bool receiverHasCore, bool receiverCanStore, float receiverFromSpot,
        float distance, bool sight)
    {
        return receiverAlive && !receiverHasCore && receiverCanStore && receiverFromSpot <= CREW_READY &&
            distance <= THROW_CHECK && sight;
    }
} }
