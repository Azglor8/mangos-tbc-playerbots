#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Pure Kael'thas Sunstrider rules (no server types) so they compile in
// contrib/tests/TempestKeepPolicyChecks.cpp. Values verified 2026-11-15 against
// boss_kaelthas.cpp, npcs_special.cpp (mob_phoenix), the_eye.h,
// tbcmangos.creature_template / creature / creature_spell_list (1962201-1962204,
// 2006001-2006402, 21268-21274) / spell_template, the client DBCs and the map
// 550 collision model. See Server_Commands/Kaelthas_Sunstrider_Raid_Strategy.md.
namespace ai { namespace KaelthasPolicy
{
    constexpr uint32_t NPC_KAELTHAS = 19622;
    constexpr uint32_t NPC_SANGUINAR = 20060, NPC_CAPERNIAN = 20062, NPC_TELONICUS = 20063, NPC_THALADRED = 20064;
    constexpr uint32_t NPC_LONGBOW = 21268, NPC_DEVASTATION = 21269, NPC_COSMIC_INFUSER = 21270, NPC_INFINITY_BLADES = 21271,
        NPC_WARP_SLICER = 21272, NPC_BULWARK = 21273, NPC_STAFF = 21274;
    constexpr uint32_t NPC_PHOENIX = 21362, NPC_PHOENIX_EGG = 21364, NPC_FLAME_STRIKE = 21369, NPC_NETHER_VAPOR = 21002;

    constexpr uint32_t SPELL_FIREBALL = 36805;           // 2 s, interruptible, on the victim
    constexpr uint32_t SPELL_PYROBLAST = 36819;          // 4 s, three after each Shock Barrier
    constexpr uint32_t SPELL_SHOCK_BARRIER = 36815;      // 80000 absorb, 10 s
    constexpr uint32_t SPELL_MIND_CONTROL = 36797;       // 30 s, never the victim
    constexpr uint32_t SPELL_GRAVITY_LAPSE_FLY = 39432;  // on players: flying, 30 s
    constexpr uint32_t SPELL_CAPERNIAN_FIREBALL = 36971; // 2 s, interruptible
    constexpr uint32_t SPELL_INFUSER_HEAL = 36983;       // 3.5 s, interruptible (Cosmic Infuser)
    constexpr uint32_t SPELL_STAFF_FROSTBOLT = 36990;    // 2 s, interruptible (Staff of Disintegration)
    constexpr uint32_t SPELL_DEVASTATION_WHIRLWIND = 36981; // 8 yd periodic Whirlwind (36982)
    constexpr uint32_t SPELL_TELONICUS_BOMB = 37036;     // 8 yd AoE on victim
    constexpr uint32_t SPELL_PERMANENT_FEIGN_DEATH = 29266;
    constexpr uint32_t SPELL_FEAR_WARD = 6346;

    constexpr float PI = 3.14159265f, TWO_PI = 6.2831853f, DEG = PI / 180.0f;

    // Hall: a dais (z 48.7) to 33 yd around the centre, lower floor (46.8) to
    // ~45 yd north / south and 75+ yd west toward the entrance. From 26 yd out
    // the east half and the north / south structures block sight to the centre;
    // the west arc (bearings 120-240) sees it from every ring (collision probe).
    constexpr float CENTER_X = 796.641f, CENTER_Y = -0.588817f, CENTER_Z = 48.72847f;
    // Before (2026-12-01): constexpr float ENCOUNTER_RADIUS = 100.0f, FIGHT_RADIUS = 42.0f;
    // The hall continues west of the dais into a round room (collision probe 2026-12-01:
    // centre ~(700, 0), walls ~66 yd out, west wall x ~631). The 14:43 pull fought the
    // advisors at x 685-720, partly outside the old 100 yd radius.
    constexpr float ENCOUNTER_RADIUS = 165.0f, FIGHT_RADIUS = 42.0f;
    constexpr float WEST = PI;
    constexpr float WEST_HALL_X = 700.0f, WEST_HALL_Y = 0.0f, WEST_HALL_RADIUS = 60.0f, FLOOR_Z = 46.78f;
    // 2026-12-01 (16:16 pull): the west room has a north-west and a south-west passage, closed by
    // the combat doors Arcane Door Horiz 4 (676.7, 43.2) and Horiz 3 (676.5, -44.5) while the
    // encounter runs. Bot paths ignore the closed doors (dynamic objects, not in the vmap): Jedut,
    // Poison and Kinarin walked through to (659-674, 49-56) and Thaladred followed his target.
    // Collision probe: room floor never reaches |y| 46 west of x 679; past that line lie only the
    // ~12 yd wide diagonal passages and their stairs (z 50-60).
    constexpr float DOOR_EAST_X = 679.0f, DOOR_NORTH_Y = 46.0f, DOOR_SOUTH_Y = -46.0f, DOOR_MARGIN = 2.0f;
    inline bool BeyondDoor(float x, float y, float margin = 0.0f)
    {
        return x < DOOR_EAST_X + margin && (y > DOOR_NORTH_Y - margin || y < DOOR_SOUTH_Y + margin);
    }
    // Anywhere a bot may be sent in the hall: the dais circle or the west round room.
    // Before (2026-12-01, 16:16 pull):
    // inline bool InHall(float x, float y)
    // {
    //     return std::hypot(x - CENTER_X, y - CENTER_Y) <= FIGHT_RADIUS + 15.0f ||
    //         std::hypot(x - WEST_HALL_X, y - WEST_HALL_Y) <= WEST_HALL_RADIUS;
    // }
    inline bool InHall(float x, float y)
    {
        return (std::hypot(x - CENTER_X, y - CENTER_Y) <= FIGHT_RADIUS + 15.0f ||
            std::hypot(x - WEST_HALL_X, y - WEST_HALL_Y) <= WEST_HALL_RADIUS) && !BeyondDoor(x, y, DOOR_MARGIN);
    }

    // Thaladred (run speed 0.786 = 5.5 yd/s, creature_template 20064) fixates a player; a bot
    // runs 7 yd/s. 16:16 pull: Inisto stepped 15 yd at a time, stopped to wand him and was
    // caught each time (Rend + 5 melee, dead in 17 s); Jedut fled through the north door.
    // The fixate target never stops: it runs a 34 yd circle round the west room (flat floor,
    // clear straight runs between 15-degree points, collision probe) aiming 16 yd ahead, in the
    // direction that ends farther from him. A straight-line chaser then trails ~21 yd behind
    // (R * sqrt(1 - 0.786^2)). While running only instant spells are cast.
    constexpr float KITE_X = WEST_HALL_X, KITE_Y = WEST_HALL_Y, KITE_RADIUS = 34.0f, KITE_LEAD = 16.0f;
    struct KitePoint { float x, y; };
    inline KitePoint KiteAhead(float botX, float botY, float thalX, float thalY)
    {
        float const own = std::atan2(botY - KITE_Y, botX - KITE_X);
        float const step = KITE_LEAD / KITE_RADIUS;
        KitePoint const a{ KITE_X + KITE_RADIUS * std::cos(own + step), KITE_Y + KITE_RADIUS * std::sin(own + step) };
        KitePoint const b{ KITE_X + KITE_RADIUS * std::cos(own - step), KITE_Y + KITE_RADIUS * std::sin(own - step) };
        return std::hypot(a.x - thalX, a.y - thalY) >= std::hypot(b.x - thalX, b.y - thalY) ? a : b;
    }
    // While kiting: no cast bar, no channel, no auto-repeat (wand / Auto Shot).
    inline bool KiteSpellAllowed(int castMs, bool channeled, bool autoRepeat)
    {
        return castMs <= 0 && !channeled && !autoRepeat;
    }

    enum class Phase { Advisors, Weapons, Council, Solo, Transition, Ground, Gravity };
    // weapons: any legendary weapon alive. sawSolo: Kael has been attackable.
    // transition: Kael became unattackable again after sawSolo (below 50%).
    inline Phase PhaseOf(bool kaelAttackable, bool weapons, bool sawWeapons, bool sawSolo, bool transition, bool gravity)
    {
        if (weapons && !sawSolo) return Phase::Weapons;
        if (!sawSolo) return kaelAttackable ? Phase::Solo : (sawWeapons ? Phase::Council : Phase::Advisors);
        if (!transition) return Phase::Solo;
        if (!kaelAttackable) return Phase::Transition;
        return gravity ? Phase::Gravity : Phase::Ground;
    }
    inline bool KaelFight(Phase phase) { return phase == Phase::Solo || phase == Phase::Ground || phase == Phase::Gravity; }

    // ---- Kill order --------------------------------------------------------
    // Council: Thaladred (fixates random players, cannot be tanked) first, then
    // Capernian (ranged only), Telonicus, Sanguinar.
    inline int AdvisorPriority(uint32_t entry, bool melee)
    {
        switch (entry)
        {
            case NPC_THALADRED: return 100;
            case NPC_CAPERNIAN: return melee ? 0 : 90;    // Arcane Burst: 10 yd around her
            case NPC_TELONICUS: return 80;
            case NPC_SANGUINAR: return 70;
        }
        return 0;
    }
    // Weapons: the healer first, then the casters and hard hitters.
    inline int WeaponPriority(uint32_t entry)
    {
        switch (entry)
        {
            case NPC_COSMIC_INFUSER: return 100;
            case NPC_STAFF: return 90;
            case NPC_LONGBOW: return 85;
            case NPC_DEVASTATION: return 80;
            case NPC_BULWARK: return 70;
            case NPC_WARP_SLICER: return 65;
            case NPC_INFINITY_BLADES: return 60;
        }
        return 0;
    }
    inline bool IsWeapon(uint32_t entry) { return entry >= NPC_LONGBOW && entry <= NPC_STAFF; }
    inline bool IsAdvisor(uint32_t entry)
    {
        return entry == NPC_SANGUINAR || entry == NPC_CAPERNIAN || entry == NPC_TELONICUS || entry == NPC_THALADRED;
    }
    // Kael phases: an egg must die inside 15 s or the phoenix is reborn at full
    // health; a Shock Barrier is burned by everyone so the Pyroblasts can be kicked.
    enum class KaelAdd { Egg, Phoenix, Kael };
    inline int KaelPriority(KaelAdd add, bool melee, bool barrier)
    {
        switch (add)
        {
            case KaelAdd::Egg: return 100;
            case KaelAdd::Phoenix: return melee ? 0 : 70;  // Burn: 8 yd around it every 2 s
            case KaelAdd::Kael: return barrier ? 90 : 50;
        }
        return 0;
    }
    // Council tanks: tank 0 Sanguinar, tank 1 Telonicus, tank 2 Capernian (else
    // she is left to the ranged). Thaladred is never taunted (his fixate wins).
    inline int CouncilTankFor(uint32_t entry, int tanks)
    {
        int slot = -1;
        switch (entry)
        {
            case NPC_SANGUINAR: slot = 0; break;
            case NPC_TELONICUS: slot = 1; break;
            case NPC_CAPERNIAN: slot = 2; break;
            default: return -1;
        }
        if (slot < tanks) return slot;
        return entry == NPC_CAPERNIAN ? -1 : (tanks > 0 ? 0 : -1);
    }
    inline int WeaponTankFor(int weaponIndex, int tanks) { return tanks > 0 && weaponIndex >= 0 ? weaponIndex % tanks : -1; }

    // ---- Hazards -----------------------------------------------------------
    constexpr float FLAME_STRIKE_RADIUS = 10.0f, FLAME_STRIKE_CLEAR = 12.5f;  // 6 yd blast after 5 s, then 10 yd fire 8 s
    constexpr float VAPOR_RADIUS = 8.0f, VAPOR_CLEAR = 10.0f;
    constexpr float BURN_RADIUS = 8.0f, BURN_CLEAR = 11.0f;                    // phoenix
    constexpr float ARCANE_BURST_RADIUS = 10.0f, ARCANE_BURST_CLEAR = 13.0f;   // Capernian
    constexpr float GAZE_CLEAR = 15.0f;                                        // Thaladred's fixate target
    constexpr float CONFLAGRATION_RADIUS = 8.0f;

    // ---- Standing spots ----------------------------------------------------
    // Kael phases: ranged in two rows and healers on a west-facing arc around
    // him (he holds the dais), the phoenix tank 18 yd to his north or south.
    constexpr float RING_HEALER = 20.0f, RING_RANGED[2] = { 26.0f, 32.0f };
    constexpr float ARC = 110.0f * DEG;
    constexpr float PHOENIX_RING = 18.0f, PHOENIX_SIDE = 110.0f * DEG;
    // Capernian: ranged and healers on a ring around her, 9 yd apart for Conflagration.
    constexpr float CAPERNIAN_HEALER = 20.0f, CAPERNIAN_RANGED = 25.0f;
    constexpr float SPOT_TOLERANCE = 4.0f, ANCHOR_SHIFT = 6.0f;
    inline float ArcBearing(float centre, int index, int count, float arc = ARC)
    {
        if (count <= 1) return centre;
        float const step = std::min(arc / float(count - 1), 20.0f * DEG);
        return centre + (float(std::max(0, index)) - float(count - 1) * 0.5f) * step;
    }
    inline float RangedRow(int index) { return RING_RANGED[std::max(0, index) % 2]; }

    // Fireball / Pyroblast kicks only land once the barrier is gone; Infuser Heal always; Staff Frostbolt when far off-pack.
    inline bool KickWorthIt(uint32_t spellId, bool barrier, bool staffFarFromTank = false)
    {
        if (spellId == SPELL_INFUSER_HEAL) return true;
        if (spellId == SPELL_STAFF_FROSTBOLT) return staffFarFromTank;
        return !barrier && (spellId == SPELL_FIREBALL || spellId == SPELL_PYROBLAST || spellId == SPELL_CAPERNIAN_FIREBALL);
    }

    // ---- Lord Sanguinar & Master Engineer Telonicus (2026-12-01) -----------
    // Bellowing Roar (44863, 35 yd fear, creature_spell_list 2006001: 10 s initial, 30 s repeat).
    // Pre-emptive Tremor Totem: shamans override their current Earth totem just before each
    // Roar and restore it once the safe window resumes. Sanguinar is tanked at the south wall
    // of the west entrance (738, -43), keeping Phase 1 / 3 compact without crossing the hall.
    constexpr uint32_t SPELL_BELLOWING_ROAR = 44863;
    constexpr uint32_t SPELL_TREMOR_TOTEM = 8143;
    constexpr uint32_t ROAR_INITIAL_MS = 10000u, ROAR_REPEAT_MS = 30000u;
    constexpr uint32_t ROAR_PREEMPT_FIRST_MS = 6000u, ROAR_PREEMPT_REPEAT_MS = 25500u, ROAR_POST_HOLD_MS = 1500u;
    constexpr float ROAR_RADIUS = 35.0f, TREMOR_SUBGROUP_REACH = 38.0f;
    // Before (2026-12-01): constexpr float SANGUINAR_WALL_X = 700.0f, SANGUINAR_WALL_Y = -60.0f;
    constexpr float SANGUINAR_WALL_X = 738.0f, SANGUINAR_WALL_Y = -43.0f;
    constexpr float WALL_TOLERANCE = 5.0f;
    constexpr float PREWARD_THALADRED_HP = 35.0f;   // Sanguinar is next: ward his tank now
    constexpr float TELONICUS_TANK_X = 775.0f, TELONICUS_TANK_Y = 14.0f, TELONICUS_BOMB_CLEAR = 10.0f;
    constexpr float STAGE_DAIS_WEST_X = 756.0f, STAGE_DAIS_WEST_Y = 2.0f;
    // Fear Ward for Sanguinar's tank: while Sanguinar is up, or just before his release.
    inline bool WardSanguinarTank(bool sanguinarActive, bool thaladredActive, float thaladredHp, Phase phase)
    {
        if (sanguinarActive) return phase == Phase::Advisors || phase == Phase::Council;
        return phase == Phase::Advisors && thaladredActive && thaladredHp <= PREWARD_THALADRED_HP;
    }
    // Pre-emptive Tremor window around each Bellowing Roar.
    inline bool TremorPreemptWindow(bool sanguinarActive, Phase phase, bool castingRoar, bool roarReady,
        bool subgroupFeared, bool hasSeenRoar, uint32_t sinceStartMs, uint32_t sinceLastRoarMs)
    {
        if (!sanguinarActive || (phase != Phase::Advisors && phase != Phase::Council)) return false;
        if (castingRoar || roarReady || subgroupFeared) return true;
        if (!hasSeenRoar) return sinceStartMs >= ROAR_PREEMPT_FIRST_MS;
        return sinceLastRoarMs < ROAR_POST_HOLD_MS || sinceLastRoarMs >= ROAR_PREEMPT_REPEAT_MS;
    }
    inline bool ShouldRestoreEarthTotem(bool tremorWindow, bool subgroupFeared, uint8_t savedTotem)
    {
        return !tremorWindow && !subgroupFeared && savedTotem != 0;
    }

    // ---- Grand Astromancer Capernian (2026-12-01) ---------------------------
    // Capernian uses TYPE_FULL_CASTER (30 yd, boss_kaelthas.cpp:1182): she never walks from
    // her spawn (792.41, -13.24) while her warlock stands at (806, -6) (15.4 yd east, outside
    // 10 yd Arcane Burst, clear LoS to Capernian and healers). Ranged spread at true max range
    // (outside 30 yd Conflagration where talents allow); melee / idle tanks take separated watch slots.
    constexpr uint32_t SPELL_SEARING_PAIN = 27210;   // rank 8; the bot casts its best rank by name
    constexpr float CAPERNIAN_SPAWN_X = 792.41f, CAPERNIAN_SPAWN_Y = -13.24f;
    constexpr float CAPERNIAN_WARLOCK_X = 806.0f, CAPERNIAN_WARLOCK_Y = -6.0f;
    constexpr float CONFLAGRATION_RANGE = 30.0f, CONFLAGRATION_CLEAR = 31.5f;
    constexpr float WARLOCK_CHASE_SLACK = 3.0f;     // warlock steps this far inside his Searing Pain range
    constexpr float HEALER_CLEAR = 34.0f;           // healers stand outside Conflagration, in LoS of warlock
    constexpr float WATCH_RING_INNER = 35.5f, WATCH_RING_OUTER = 39.0f;
    constexpr float MIN_CAPERNIAN_SPREAD = 9.5f;    // >= 8 yd Conflagration splash radius
    // Tank choice (2026-12-01): the warlock with the most Fire Resistance, then max health, then
    // lowest GUID. The warlock she already attacks is kept unless another has this much more.
    constexpr int CAPERNIAN_TANK_RES_MARGIN = 25;
    struct WarlockKit { int fireRes; uint32_t maxHealth; uint64_t guid; };
    inline bool CapernianTankBetter(WarlockKit a, WarlockKit b)   // a is preferred over b
    {
        if (a.fireRes != b.fireRes) return a.fireRes > b.fireRes;
        if (a.maxHealth != b.maxHealth) return a.maxHealth > b.maxHealth;
        return a.guid < b.guid;
    }
    inline bool CapernianTankKeep(int bestRes, int incumbentRes)
    {
        return bestRes < incumbentRes + CAPERNIAN_TANK_RES_MARGIN;
    }
    // Before (2026-12-01): dragged her to (648, 0) (which left the raid 105-145 yd from Telonicus).
    // Now tanked in place at her spawn; settled as soon as the warlock holds or leads threat.
    inline bool CapernianSettled(bool hasWarlock, bool victimIsWarlock, bool warlockLead = false)
    {
        return !hasWarlock || victimIsWarlock || warlockLead;
    }
    // Ranged threat margin is 130% of the holder; the warlock leads when above 130% of the best other.
    constexpr float CAPERNIAN_LEAD_RATIO = 1.3f, CAPERNIAN_DPS_RATIO = 0.8f;
    inline bool CapernianLead(float warlockThreat, float bestOtherThreat)
    {
        return warlockThreat > 0.0f && warlockThreat >= bestOtherThreat * CAPERNIAN_LEAD_RATIO;
    }
    // A bot may keep damaging her while its own threat stays under 80% of the warlock's.
    inline bool CapernianDpsSafe(float ownThreat, float warlockThreat)
    {
        return warlockThreat > 0.0f && ownThreat < warlockThreat * CAPERNIAN_DPS_RATIO;
    }
    // Sanguinar / Telonicus (2026-12-01): DPS waits until a tank is the victim with real threat,
    // then stays under 85% of it; a non-tank victim runs to the tank instead.
    constexpr float ADVISOR_DPS_RATIO = 0.85f, ADVISOR_MIN_TANK_THREAT = 300.0f, ADVISOR_EMERGENCY_THREAT = 600.0f;
    inline bool AdvisorThreatReady(float ownThreat, float tankThreat, bool tankHolds)
    {
        return tankHolds && tankThreat >= ADVISOR_MIN_TANK_THREAT && ownThreat < tankThreat * ADVISOR_DPS_RATIO;
    }
    // Conflagration 37018 on the target, 37019 spreads to everyone within 8 yd of a carrier.
    constexpr uint32_t SPELL_CONFLAGRATION = 37018, SPELL_CONFLAGRATION_SPREAD = 37019;
    constexpr float CONFLAGRATION_CARRIER_CLEAR = 12.0f;
    // Thaladred (2026-12-01): a ranged / healer who is not his fixate target keeps this far from him
    // and otherwise stays put and casts instead of following or fleeing at every pass.
    constexpr float THALADRED_STAND_CLEAR = 13.0f, THALADRED_STAND_RING = 16.0f;
    // Ranged: true maximum spell/shot range less a small buffer, never inside Arcane Burst reach.
    inline float RangedMaxRing(float spellRange)
    {
        return std::max(ARCANE_BURST_CLEAR + 8.0f, std::min(40.0f, spellRange - 0.6f));
    }
    // Who may damage her: the warlock always; ranged only once she is settled (or always if
    // no warlock is in the raid); melee and tanks never.
    inline bool CapernianDamage(bool isWarlock, bool ranged, bool hasWarlock, bool settled)
    {
        if (isWarlock) return true;
        if (!ranged) return false;
        return !hasWarlock || settled;
    }
    // With a warlock tank no warrior / druid / paladin tank is sent to her.
    inline int CouncilTankFor(uint32_t entry, int tanks, bool warlockTank)
    {
        if (entry == NPC_CAPERNIAN && warlockTank) return -1;
        return CouncilTankFor(entry, tanks);
    }

    // ---- Phase 2 Weapons: role tanks & AoE pack (2026-12-01) ----------------
    // Hunter tanks Netherstrand Longbow (21268) facing away from raid (0..8 yd drops aggro,
    // 10 yd Multi-Shot); Warrior/Druid tanks Devastation (21269) away from raid (8 yd Whirlwind);
    // Paladin AoE tank gathers the remaining 5 weapons at (782, 2) for raid AoE burn.
    constexpr float LONGBOW_SPAWN_X = 795.0f, LONGBOW_SPAWN_Y = -17.0f;
    constexpr float LONGBOW_HUNTER_X = 810.0f, LONGBOW_HUNTER_Y = -18.0f;
    constexpr float LONGBOW_MIN_DIST = 10.5f, LONGBOW_TANK_RING = 15.5f, LONGBOW_HUNTER_SPREAD = 12.0f;
    constexpr float DEVASTATION_TANK_X = 756.0f, DEVASTATION_TANK_Y = -22.0f, DEVASTATION_WHIRLWIND_CLEAR = 11.0f;
    constexpr float WEAPON_PACK_X = 782.0f, WEAPON_PACK_Y = 2.0f, WEAPON_AOE_RADIUS = 10.0f;
    constexpr float WEAPON_TANK_THREAT = 250.0f;
    struct TankCandidate
    {
        uint8_t cls;
        bool maintank;
        bool offtank;
        uint32_t maxHealth;
        uint64_t guid;
    };
    inline int PickDevastationTank(TankCandidate const* tanks, int count)
    {
        if (!tanks || count <= 0) return -1;
        for (int i = 0; i < count; ++i)
            if (tanks[i].cls == 1 || tanks[i].cls == 11) return i;
        return 0;
    }
    inline int PickWeaponAoeTank(TankCandidate const* tanks, int count, int devastationIdx)
    {
        if (!tanks || count <= 0) return -1;
        for (int i = 0; i < count; ++i)
            if (i != devastationIdx && tanks[i].cls == 2) return i;
        for (int i = 0; i < count; ++i)
            if (tanks[i].cls == 2) return i;
        for (int i = 0; i < count; ++i)
            if (i != devastationIdx) return i;
        return 0;
    }
    inline bool IsPackWeapon(uint32_t entry)
    {
        return IsWeapon(entry) && entry != NPC_LONGBOW && entry != NPC_DEVASTATION;
    }
    inline int WeaponTargetPriority(uint32_t entry, bool melee, bool hasLongbowHunter, bool hasOtherWeapons)
    {
        switch (entry)
        {
            case NPC_COSMIC_INFUSER: return 100;
            case NPC_STAFF: return 92;
            case NPC_WARP_SLICER: return 82;
            case NPC_BULWARK: return 76;
            case NPC_INFINITY_BLADES: return 72;
            case NPC_DEVASTATION: return melee ? (hasOtherWeapons ? 0 : 60) : 85;
            case NPC_LONGBOW: return melee ? (hasLongbowHunter ? 0 : 65) : 80;
        }
        return 0;
    }

    // ---- Legendary weapons (2026-12-01) -------------------------------------
    // Each weapon corpse drops its item (creature_loot_template 21268-21274, 100%). The items
    // have the party-loot flag 0x800 (every raid member gets one copy), Map 550 and a 15 min
    // duration (item_template 30311-30318). Bots loot the one(s) their role uses, store the
    // item they replace and put it back after the fight.
    constexpr uint32_t ITEM_WARP_SLICER = 30311, ITEM_INFINITY_BLADE = 30312, ITEM_STAFF = 30313, ITEM_BULWARK = 30314,
        ITEM_DEVASTATION = 30316, ITEM_COSMIC_INFUSER = 30317, ITEM_LONGBOW = 30318;
    inline uint32_t WeaponItemOf(uint32_t npcEntry)
    {
        switch (npcEntry)
        {
            case NPC_LONGBOW: return ITEM_LONGBOW;
            case NPC_DEVASTATION: return ITEM_DEVASTATION;
            case NPC_COSMIC_INFUSER: return ITEM_COSMIC_INFUSER;
            case NPC_INFINITY_BLADES: return ITEM_INFINITY_BLADE;
            case NPC_WARP_SLICER: return ITEM_WARP_SLICER;
            case NPC_BULWARK: return ITEM_BULWARK;
            case NPC_STAFF: return ITEM_STAFF;
        }
        return 0;
    }
    inline bool IsWeaponItem(uint32_t item)
    {
        return item == ITEM_WARP_SLICER || item == ITEM_INFINITY_BLADE || item == ITEM_STAFF || item == ITEM_BULWARK ||
            item == ITEM_DEVASTATION || item == ITEM_COSMIC_INFUSER || item == ITEM_LONGBOW;
    }
    // Class ids (SharedDefines.h): warrior 1, paladin 2, hunter 3, rogue 4, priest 5, shaman 7,
    // mage 8, warlock 9, druid 11. Slots (EQUIPMENT_SLOT_*): main hand 15, off hand 16, ranged 17.
    enum class Kit { Tank, Melee, Caster, Healer, Hunter };
    struct WeaponPick { uint32_t item; uint8_t slot; };
    constexpr uint8_t SLOT_MAINHAND = 15, SLOT_OFFHAND = 16, SLOT_RANGED = 17;
    // Up to two items per bot. `shield`: a tank that already carries a shield.
    inline int WeaponKit(uint8_t cls, Kit kit, bool shield, WeaponPick out[2])
    {
        int n = 0;
        auto add = [&](uint32_t item, uint8_t slot) { if (n < 2) out[n++] = { item, slot }; };
        switch (kit)
        {
            case Kit::Hunter: add(ITEM_LONGBOW, SLOT_RANGED); break;
            case Kit::Healer: add(ITEM_COSMIC_INFUSER, SLOT_MAINHAND); break;
            case Kit::Caster: add(ITEM_STAFF, SLOT_MAINHAND); break;      // two-hander: off hand stored too
            case Kit::Tank:
                if (cls == 11) add(ITEM_STAFF, SLOT_MAINHAND);           // bear: +1459 feral attack power
                else if (shield) add(ITEM_BULWARK, SLOT_OFFHAND);        // Arcane Barrier on use
                break;
            case Kit::Melee:
                if (cls == 11) add(ITEM_STAFF, SLOT_MAINHAND);           // cat
                else if (cls == 4) add(ITEM_INFINITY_BLADE, SLOT_MAINHAND);
                else add(ITEM_DEVASTATION, SLOT_MAINHAND);               // warrior, paladin, shaman
                break;
        }
        return n;
    }
    inline bool TwoHanded(uint32_t item) { return item == ITEM_STAFF || item == ITEM_DEVASTATION; }
    // Loot only when it costs nothing: not a hazard, not the active target of a weapon (tanks),
    // a corpse within reach of the bot's area.
    constexpr float LOOT_REACH = 4.0f, LOOT_SEARCH = 45.0f;

    // ---- Legendary weapon on-use effects (2026-12-01) -----------------------
    // Staff of Disintegration, item spell 2: Mental Protection Field, a 30 yd friendly area
    // aura that grants immunity to stun (12), disorient (2) and silence (9). On this server it
    // does NOT stop Mind Control (36797 is an AoE charm aura 177 without a mechanic); it stops
    // Kael's Arcane Disruption (36834, confuse aura, mechanic 2, every 60 s in phases 4 and 5).
    // No item / spell cooldown: kept up while it is missing.
    // Phaseshift Bulwark, item spell 0: Arcane Barrier, absorbs 100000 and grants fear and
    // snare immunity, 30 s item cooldown. Saved for Kael's Pyroblast on the holder, a
    // Bellowing Roar on Sanguinar's tank, or a tank under 40% health.
    // Netherstrand Longbow, item spell 2 (Summon Nether Spikes) is not used: it creates a
    // lootable bundle (30320) that has to be opened, and bots keep their own arrows.
    constexpr uint32_t SPELL_MENTAL_PROTECTION_FIELD = 36480, SPELL_ARCANE_BARRIER = 36481, SPELL_ARCANE_DISRUPTION = 36834;
    constexpr uint8_t STAFF_FIELD_INDEX = 2, BULWARK_BARRIER_INDEX = 0;
    constexpr float BARRIER_HP = 40.0f;
    enum class WeaponUse { None, Field, Barrier };
    // fieldOn: the holder already stands in a field (its own or another staff's).
    inline bool UseField(Phase phase, bool kaelAlive, bool fieldOn)
    {
        return kaelAlive && !fieldOn && (phase == Phase::Solo || phase == Phase::Ground);
    }
    // pyroOnMe: Kael is casting Pyroblast at the holder. roarOnMe: Sanguinar is casting
    // Bellowing Roar while the holder tanks him. tanking: a boss / weapon / advisor hits the holder.
    inline bool UseBarrier(bool barrierOn, bool pyroOnMe, bool roarOnMe, bool tanking, float hpPct)
    {
        if (barrierOn) return false;
        if (pyroOnMe || roarOnMe) return true;
        return tanking && hpPct < BARRIER_HP;
    }

    // After phase 3 and the transition his threat list is fresh.
    constexpr float BOSS_THREAT_FLOOR = 1500.0f, THREAT_CAP = 0.85f;
    inline bool ThreatReady(float own, float tank, bool tankHolds)
    {
        return tankHolds && std::isfinite(own) && std::isfinite(tank) && tank >= BOSS_THREAT_FLOOR && own < tank * THREAT_CAP;
    }
} }
