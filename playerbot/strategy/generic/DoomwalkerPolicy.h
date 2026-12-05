#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Pure Doomwalker (17711, Shadowmoon Valley world boss) rules with no server
// types, so contrib/tests/DoomwalkerPolicyChecks.cpp can compile them alone.
// Values verified 2026-10-26 against boss_doomwalker.cpp, creature_spell_list
// 1771101 and the TBC SpellRadius.dbc.
namespace ai { namespace DoomwalkerPolicy
{
    constexpr float PLAYER_REACH = 1.5f;
    // HandleOverrun: SelectAttackingTarget(RANDOM, SELECT_FLAG_RANGE_AOE_RANGE,
    // maxRange 30). That range is the centre distance minus the *player's* reach,
    // so a player farther than 31.5 yd from the boss centre is never charged at.
    constexpr float OVERRUN_PICK_RANGE = 30.0f;
    // Overrun damage 32637 (SpellRadius 13 = 10 yd, knockback), cast every 250 ms
    // while the boss runs to the Overrun Target summoned 50 yd in front of it.
    constexpr float OVERRUN_RADIUS = 10.0f;
    constexpr float OVERRUN_DANGER = OVERRUN_RADIUS + PLAYER_REACH + 1.5f;   // 13
    constexpr float OVERRUN_CLEAR = OVERRUN_DANGER + 4.0f;                     // 17
    // Lightning Wrath 33665: random non-tank, 10 targets, CHAIN_SPELL_JUMP_RADIUS 10
    // (centre distance, Spell.cpp jump filter).
    constexpr float CHAIN_JUMP = 10.0f;
    // Mark of Death: a player killed by Doomwalker carries 37128 (15 min, death
    // persistent). The boss aura 37125 pulses 37127 (100 yd) every 10 s; a marked
    // player inside it gets Aura of Death 37131 (instant kill).
    constexpr float MARK_RADIUS = 100.0f;
    constexpr float MARK_DANGER = MARK_RADIUS + PLAYER_REACH + 4.5f;          // 106
    constexpr float MARK_SAFE = MARK_DANGER + 7.0f;                           // 113
    // Pulls 2026-10-27 08:51/08:53: 33 bots still marked (the saved remaining time does
    // not tick while the server is down) followed the leader up to him, then had ~10 s
    // after aggro to run 113 yd; 27 died to the first pulse. A marked bot now stops
    // following inside this radius whenever he is alive, engaged or not.
    constexpr float MARK_HOLD = MARK_SAFE + 25.0f;                            // 138
    constexpr uint32_t MARK_ANNOUNCE_MS = 60000;

    // Ranged/healers stand outside the Overrun pick range, spaced beyond a chain jump.
    constexpr float SUPPORT_INNER_TRIGGER = OVERRUN_PICK_RANGE + PLAYER_REACH + 2.5f;  // 34
    constexpr float SUPPORT_INNER = SUPPORT_INNER_TRIGGER + 2.0f;                      // 36
    constexpr float SUPPORT_OUTER_MAX = 44.0f;
    constexpr float SUPPORT_SPACING_TRIGGER = CHAIN_JUMP + 0.5f, SUPPORT_SPACING = 12.0f;
    constexpr float MELEE_SPACING_TRIGGER = CHAIN_JUMP + 0.5f, MELEE_SPACING = 11.0f;
    // Healer-to-main-tank centre distance (40 yd heal range minus both reaches and a margin).
    constexpr float HEAL_RANGE = 38.0f;
    constexpr float THREAT_CAP = 0.90f;

    // Outer edge of the support band: a 30 yd spell measured between combat reaches,
    // three yards inside, never narrower than four yards.
    inline float SupportOuter(float bossReach)
    {
        float const inRange = 30.0f + std::max(0.0f, bossReach) + PLAYER_REACH - 3.0f;
        return std::max(SUPPORT_INNER + 4.0f, std::min(SUPPORT_OUTER_MAX, inRange));
    }
    inline bool SupportNeedsMove(float bossDistance, float nearestMember, bool settled, float outer, bool healerFar)
    {
        if (nearestMember < SUPPORT_SPACING_TRIGGER) return true;
        if (!settled) return false;
        return bossDistance < SUPPORT_INNER_TRIGGER || bossDistance > outer + 3.0f || healerFar;
    }
    inline bool SupportSpotValid(float bossDistance, float clearance, float outer)
    {
        return bossDistance >= SUPPORT_INNER && bossDistance <= outer && clearance >= SUPPORT_SPACING;
    }
    // ---- 2026-10-27 pull review (08:24:22, wipe at 60%) -------------------------
    // Support spent 30-90% of the fight inside the pick range: every 1 s re-space was
    // cancelled by the next cast-time spell (PlayerbotAI::CastSpell stops movement),
    // and the 12 yd spot spacing could not fit 28 support bots in a 36-44 yd band, so
    // healers walked instead of casting (16-50% cast uptime) or found no spot at all.
    // The rules below supersede SupportOuter / SupportNeedsMove for Doomwalker.
    constexpr float SUPPORT_OUTER_MAX_V2 = 46.0f;
    // Spot clearance just beats the 10 yd chain jump; the trigger has hysteresis.
    constexpr float RANGED_SPACING_TRIGGER = 9.0f, RANGED_SPACING = CHAIN_JUMP + 0.5f;
    // Healers only re-space when practically stacked on someone.
    constexpr float HEALER_STACK_TRIGGER = 5.0f;
    constexpr uint32_t SPACING_HOLD_MS = 4000;
    // Leaving the pick range is committed: cast-time spells wait until arrival.
    constexpr uint32_t BAND_EXIT_COMMIT_MS = 5000;
    constexpr float BAND_EXIT_HEAL_OVERRIDE_HP = 40.0f;

    inline float SupportOuterV2(float bossReach)
    {
        float const inRange = 30.0f + std::max(0.0f, bossReach) + PLAYER_REACH - 3.0f;
        return std::max(SUPPORT_INNER + 4.0f, std::min(SUPPORT_OUTER_MAX_V2, inRange));
    }
    // Slot (09:07 pulls): settled and away from the owned slot; supersedes BandReturn,
    // HealerRange and Spacing whenever a slot can be computed.
    enum class SupportMove { None, BandExit, BandReturn, HealerRange, Spacing, Slot };
    // BandExit applies even before the tank settles (after Overrun the boss walks to
    // the closest player); the others wait for a settled tank. Spacing is rate-limited
    // and, for healers, paused during Earthquake (raid damage: heal, do not walk).
    inline SupportMove SupportMoveReason(float bossDistance, float nearestMember, bool settled, float outer,
        bool healerFar, bool healer, bool quake, uint32_t sinceLastMove)
    {
        if (bossDistance < SUPPORT_INNER_TRIGGER) return SupportMove::BandExit;
        if (settled && bossDistance > outer + 3.0f) return SupportMove::BandReturn;
        if (settled && healerFar) return SupportMove::HealerRange;
        float const trigger = healer ? HEALER_STACK_TRIGGER : RANGED_SPACING_TRIGGER;
        if (nearestMember < trigger && sinceLastMove >= SPACING_HOLD_MS && !(healer && quake)) return SupportMove::Spacing;
        return SupportMove::None;
    }
    // A spot without chain clearance is still better than staying in the pick range
    // or out of heal range; a pure spacing move needs the clearance.
    inline bool SupportMoveAcceptsCrowdedSpot(SupportMove move) { return move != SupportMove::Spacing && move != SupportMove::None; }
    // Short exits beat roomier spots (the old x10 clearance weight sent bots across the ring).
    inline float SupportScoreV2(float clearance, float bossDistance, float travel, bool healer)
    {
        float const preferred = healer ? SUPPORT_INNER + 1.0f : SUPPORT_INNER + 4.0f;
        return std::min(clearance, RANGED_SPACING + 4.0f) * 3.0f - std::fabs(bossDistance - preferred) - travel;
    }
    inline bool BandExitHoldsCast(bool castTime, bool healer, float tankHp)
    {
        return castTime && !(healer && tankHp < BAND_EXIT_HEAL_OVERRIDE_HP);
    }
    // Four tanks stood on one spot (Ikpi/Jedut 0.4 yd apart): a tank that neither
    // holds the boss nor is the main tank spreads like melee DPS.
    inline bool TankSpreads(bool isVictim, bool isMainTank) { return !isVictim && !isMainTank; }

    // ---- 2026-10-27 pulls 09:07 / 09:11: fixed slots -------------------------------
    // Lightning Wrath 33665 has DmgMultiplier 1.5 ("greater Nature damage to each
    // successive target"): ~2000, 3000, 4500, 6750, 10125... so the 4th-5th bot of any
    // 10 yd cluster dies from full health (09:08:14 Doly/Ebasto/Jedut in melee, 09:11:46
    // Galos/Hemo/Sholse/Zahtian at 40 yd). The clump-triggered re-spacing above moved
    // melee and tanks about once a second (140 moves) and still left clusters, so every
    // bot now owns a fixed slot: world-fixed angles 10.8 yd apart on a melee ring and two
    // support rings. A bot only moves when its slot moved (boss moved) or the roster changed.
    constexpr float CHAIN_DAMAGE_MULTIPLIER = 1.5f;
    constexpr float SLOT_SPACING = CHAIN_JUMP + 0.8f;                               // 10.8
    constexpr float SUPPORT_RING_INNER = SUPPORT_INNER;                             // 36
    // A full slot spacing outward, so inner/outer slots never line up inside a chain jump.
    constexpr float SUPPORT_RING_OUTER = SUPPORT_RING_INNER + SLOT_SPACING;         // 46.8
    constexpr float SLOT_TOLERANCE = 4.0f;
    constexpr uint32_t SLOT_MOVE_HOLD_MS = 2000;
    // Support walking between slots goes round the ring, never through the pick range.
    constexpr float SLOT_ARC_STEP = 0.8f;                                           // rad
    // Heal range is 40 yd between combat reaches: centre distance 40 + 1.5 + 1.5.
    constexpr float HEAL_REACH = 43.0f;

    inline float ChainHitDamage(float firstHit, int position)
    {
        float damage = firstHit;
        for (int i = 1; i < position; ++i) damage *= CHAIN_DAMAGE_MULTIPLIER;
        return damage;
    }
    inline int RingSlotCount(float radius)
    {
        return std::max(1, int(2.0f * 3.14159265f * radius / SLOT_SPACING));
    }
    // Spread `index` of `count` users evenly over `slots` positions.
    inline int SpreadSlot(int index, int count, int slots)
    {
        if (slots <= 0) return 0;
        if (count <= 0 || count >= slots) return index % slots;
        return int(std::floor(float(index) * float(slots) / float(count) + 0.5f)) % slots;
    }
    struct SupportSlotChoice { int ring = 0, slot = 0, slots = 1; };
    // Healers spread evenly round the inner ring (heal range to the tank from any side);
    // ranged DPS take the free inner slots in order, then the outer ring.
    inline SupportSlotChoice SupportSlot(bool healer, int index, int healers, int ranged)
    {
        int const inner = RingSlotCount(SUPPORT_RING_INNER), outer = RingSlotCount(SUPPORT_RING_OUTER);
        SupportSlotChoice choice;
        choice.slots = inner;
        if (healer)
        {
            choice.slot = SpreadSlot(index, std::min(healers, inner), inner);
            return choice;
        }
        bool taken[64] = {};
        for (int h = 0; h < std::min(healers, inner) && h < 64; ++h) taken[SpreadSlot(h, std::min(healers, inner), inner)] = true;
        int free = 0;
        for (int s = 0; s < inner && s < 64; ++s)
        {
            if (taken[s]) continue;
            if (free == index) { choice.slot = s; return choice; }
            ++free;
        }
        // Inner ring full: spread the rest over the outer ring.
        int const rest = std::max(1, ranged - free);
        choice.ring = 1;
        choice.slots = outer;
        choice.slot = SpreadSlot(index - free, rest, outer);
        return choice;
    }
    // Outer ring is offset by half a slot.
    inline float SlotAngle(int ring, int slot, int slots)
    {
        float const step = 2.0f * 3.14159265f / float(std::max(1, slots));
        return step * float(slot) + (ring == 1 ? step * 0.5f : 0.0f);
    }
    inline bool SlotNeedsMove(float distanceToSlot, uint32_t sinceLastMove)
    {
        return distanceToSlot > SLOT_TOLERANCE && sinceLastMove >= SLOT_MOVE_HOLD_MS;
    }
    // Next support waypoint on the ring: straight to the slot when the walk stays out of
    // the pick range, else at most SLOT_ARC_STEP round the ring toward it.
    inline float ArcWaypointAngle(float botAngle, float slotAngle)
    {
        float const delta = std::atan2(std::sin(slotAngle - botAngle), std::cos(slotAngle - botAngle));
        return botAngle + std::clamp(delta, -SLOT_ARC_STEP, SLOT_ARC_STEP);
    }

    // ---- 2026-10-27 Earthquake survival ----------------------------------------------
    // Earthquake 32686: persistent area aura, 100 yd, 2000 nature per 2 s tick for 8 s,
    // first cast 25-35 s after aggro, then every 30-55 s (creature_spell_list 1771101).
    // Casters near 7.6k HP died from full in the 09:08 pull. Nature resistance 70 (Aspect
    // of the Wild 27045 / Nature Resistance Totem 25574 -> 25573, both exclusive party
    // auras, 30 / 20 yd) takes ~14% off each tick at boss level 73 and also off Lightning
    // Wrath. Party auras only reach party members nearby, so support slots are grouped by
    // raid subgroup (contiguous arcs) instead of the GUID order used before.
    constexpr uint32_t QUAKE_FIRST_MIN_MS = 25000, QUAKE_REPEAT_MIN_MS = 30000;
    constexpr uint32_t QUAKE_DURATION_MS = 8000, QUAKE_TICK_MS = 2000;
    constexpr float QUAKE_TICK_DAMAGE = 2000.0f;
    // Top-ups start this long before the earliest possible cast.
    constexpr uint32_t QUAKE_PREP_LEAD_MS = 6000;
    constexpr float QUAKE_TOPUP_PCT = 90.0f;
    // During the quake: heal anyone the remaining ticks would leave under this share.
    constexpr float QUAKE_SURVIVE_PCT = 25.0f;
    // Tank heals stay capped at two healers while the raid needs the rest.
    constexpr int QUAKE_TANK_HEALERS = 2;

    inline bool QuakePrepWindow(bool seenCast, uint32_t sinceCast, bool engaged, uint32_t sinceAggro)
    {
        if (seenCast) return sinceCast + QUAKE_PREP_LEAD_MS >= QUAKE_REPEAT_MIN_MS;
        return engaged && sinceAggro + QUAKE_PREP_LEAD_MS >= QUAKE_FIRST_MIN_MS;
    }
    inline int QuakeTicksLeft(int32_t remainingMs)
    {
        if (remainingMs <= 0) return 0;
        return int((uint32_t(remainingMs) + QUAKE_TICK_MS - 1) / QUAKE_TICK_MS);
    }
    // Lower is more urgent; > 100 means no heal needed.
    inline float QuakeHealPriority(float health, float maxHealth, bool active, int ticksLeft)
    {
        if (maxHealth <= 0.0f) return 1000.0f;
        if (!active) return health * 100.0f / maxHealth < QUAKE_TOPUP_PCT ? health * 100.0f / maxHealth : 1000.0f;
        float const projected = (health - QUAKE_TICK_DAMAGE * float(ticksLeft)) * 100.0f / maxHealth;
        return projected < QUAKE_SURVIVE_PCT ? projected : 1000.0f;
    }
    inline bool QuakeTankHealAllowed(bool quakeWindow, int healersOnTank, float tankHp, float urgentHp)
    {
        return !quakeWindow || tankHp < urgentHp || healersOnTank < QUAKE_TANK_HEALERS;
    }

    // ---- 2026-10-27 09:58 pull review ------------------------------------------------
    // Rescue heals went to full-health targets at the first tick (everyone "projected" to
    // die), so the heals landed as overheal and four casters died on the 4th tick at ~23%.
    // A direct heal now needs this much missing health; HoTs and absorbs may go on anyone
    // who would not survive the remaining ticks.
    constexpr float QUAKE_DIRECT_HEAL_DEFICIT = 1500.0f;
    // A bot the remaining ticks would leave below this share uses its own defensive /
    // healthstone / potion.
    constexpr float QUAKE_DEFENSIVE_PCT = 10.0f;
    inline bool QuakeDirectHealWorthIt(float health, float maxHealth)
    {
        return maxHealth - health >= QUAKE_DIRECT_HEAL_DEFICIT;
    }
    inline bool QuakeDeathRisk(float health, float maxHealth, int ticksLeft)
    {
        if (maxHealth <= 0.0f || ticksLeft <= 0) return false;
        return (health - QUAKE_TICK_DAMAGE * float(ticksLeft)) * 100.0f / maxHealth < QUAKE_DEFENSIVE_PCT;
    }
    // Spare tanks out-threated the main tank (Jedut over Ikpi at 09:58:40) and the boss
    // walked to them, dragging every slot. Only the raid main tank and the tank being hit
    // are exempt from the 90% hold.
    // Before (2026-11-01): return isVictim || isMainTank; After Overrun he can be on a caster
    // (AttackClosestEnemy), the victim holds the top threat, and the hold also blocked the
    // spare tank's taunt. A tank is free while he hits a non-tank; with no victim (running,
    // threat reset) it still waits, so it cannot take him during an Overrun.
    inline bool ThreatHoldExemptV2(bool isVictim, bool isMainTank, bool isTank, bool hasVictim, bool victimIsTank)
    {
        return isVictim || isMainTank || (isTank && hasVictim && !victimIsTank);
    }
    // The raid main tank may also taunt him back off a spare tank.
    inline bool TauntAllowedV2(bool victimIsTank, bool isVictim, bool isMainTank, bool victimIsMainTank)
    {
        if (isVictim) return false;
        if (!victimIsTank) return true;
        return isMainTank && !victimIsMainTank;
    }

    // ---- 2026-11-01 pulls 15:24-15:38 --------------------------------------------------
    // Before: TauntAllowedV2, which let the main tank Growl him off a spare tank at any health.
    // 15:37:54: Growl on Bemvaen at 69%, still on cooldown when Bemvaen died at 15:38:01 and he
    // went to Kinarin. The main tank now only relieves a spare tank that is losing the fight.
    constexpr float RETAKE_HOLDER_HP = 50.0f;
    inline bool TauntAllowedV3(bool victimIsTank, bool isVictim, bool isMainTank, bool victimIsMainTank, float victimHp)
    {
        if (isVictim) return false;
        if (!victimIsTank) return true;
        return isMainTank && !victimIsMainTank && victimHp < RETAKE_HOLDER_HP;
    }
    // Growl and Taunt reach 5 yd between combat reaches (SpellRange 2), Righteous Defense
    // 40 yd to the ally he is hitting (SpellRange 5; a yard of margin for a moving ally).
    constexpr float TAUNT_MELEE_RANGE = 5.0f, TAUNT_ALLY_RANGE = 39.0f;
    enum class PickupStep { None, Taunt, Close };
    // He is on a non-tank, not mid-charge, and no taunt is already fixing him.
    inline bool PickupNeeded(bool isTank, bool hasVictim, bool victimIsTank, bool charging, bool tauntUp)
    {
        return isTank && hasVictim && !victimIsTank && !charging && !tauntUp;
    }
    // One taunt per pickup: the lowest GUID that can land one now, so the rest keep theirs
    // for the next charge (10 s Growl/Taunt, 15 s Righteous Defense). A tank that cannot land
    // one closes in, unless it is already in melee reach.
    inline PickupStep PickupAction(bool canTaunt, bool otherGoesFirst, bool inMeleeReach)
    {
        if (canTaunt) return otherGoesFirst ? PickupStep::None : PickupStep::Taunt;
        return inMeleeReach ? PickupStep::None : PickupStep::Close;
    }

    // Melee hold the ring. A chase with offset 0 ends inside his 18 yd reach (11 units within
    // 10 yd of his centre at 15:35:42, so Lightning Wrath ran its full 10 hops: 80846 on the
    // main tank). Each bot keeps the nearest free ring slot for the fight; the old slot came
    // from roster order and walked melee straight through him to the far side.
    // `used` holds at least `slots` entries, slots <= 64. Full ring: the nearest slot anyway.
    inline int NearestFreeSlot(float angle, bool const* used, int slots)
    {
        int best = -1, nearest = 0;
        float bestGap = 1000.0f, nearestGap = 1000.0f;
        for (int s = 0; s < slots && s < 64; ++s)
        {
            float const slotAngle = SlotAngle(0, s, slots);
            float const gap = std::fabs(std::atan2(std::sin(slotAngle - angle), std::cos(slotAngle - angle)));
            if (gap < nearestGap) { nearestGap = gap; nearest = s; }
            if (!used[s] && gap < bestGap) { bestGap = gap; best = s; }
        }
        return best >= 0 ? best : nearest;
    }

    // SLOT_TOLERANCE alone would leave a bot 4 yd beyond its slot out of his ~20.8 yd melee range
    // with `reach melee` blocked. A bot that cannot reach him goes all the way to the slot.
    constexpr float MELEE_SLOT_ARRIVED = 1.5f;
    constexpr uint32_t MELEE_OUT_OF_REACH_HOLD_MS = 1000;
    inline bool MeleeSlotNeedsMove(float distanceToSlot, bool inMeleeReach, uint32_t sinceLastMove)
    {
        if (inMeleeReach) return SlotNeedsMove(distanceToSlot, sinceLastMove);
        return distanceToSlot > MELEE_SLOT_ARRIVED && sinceLastMove >= MELEE_OUT_OF_REACH_HOLD_MS;
    }
    // On its slot and still out of reach (uneven ground): generic `reach melee` takes over, so
    // the bot never stands idle. Everywhere else the ring owns its movement.
    inline bool MeleeRingOwnsMove(float distanceToSlot, bool inMeleeReach)
    {
        return inMeleeReach || distanceToSlot > MELEE_SLOT_ARRIVED;
    }

    // Raid healing outside Earthquake. After each quake the raid sat at 33-60% for 20-30 s and
    // Lightning Wrath picked off whoever was low (15:37:50 Welilan 1896 HP, 15:38:38 four dead
    // at 2400-6900 HP), while healers only worked the raid 6 s ahead of the next possible quake.
    // Both spells do flat damage, so a 7k caster at 60% comes before a 15k warrior at 60%.
    constexpr float RAID_SAFE_HP = 10000.0f;
    // A raid this hurt also gets the tank-healer cap that applies around a quake.
    constexpr float RAID_HURT_PCT = 70.0f;
    constexpr int RAID_HURT_COUNT = 3;
    // Lower is more urgent; > 100 means full health, no heal needed.
    inline float PreHealPriority(float health, float maxHealth)
    {
        if (maxHealth <= 0.0f || health >= maxHealth) return 1000.0f;
        return std::min(health * 100.0f / maxHealth, health * 100.0f / RAID_SAFE_HP);
    }
    inline bool RaidHurt(int membersBelow) { return membersBelow >= RAID_HURT_COUNT; }

    // Support slots grouped by party. `members` is sorted by (subgroup, healer first, GUID);
    // member i aims at angle 2*pi*(i+0.5)/count, so a party's members sit on adjacent slots.
    // Healers pick the nearest free inner slot first (heal range to the tank); ranged then
    // take the nearest free slot on either ring by angle (inner on a tie).
    struct SupportMember { int group; bool healer; };
    inline void AssignGroupedSupportSlots(SupportMember const* members, int count, int* rings, int* slots)
    {
        int const inner = RingSlotCount(SUPPORT_RING_INNER), outer = RingSlotCount(SUPPORT_RING_OUTER);
        bool usedInner[64] = {}, usedOuter[64] = {};
        float const twoPi = 2.0f * 3.14159265f;
        auto gap = [&](float a, float b) { return std::fabs(std::atan2(std::sin(a - b), std::cos(a - b))); };
        for (int pass = 0; pass < 2; ++pass)
            for (int i = 0; i < count; ++i)
            {
                if (members[i].healer != (pass == 0)) continue;
                float const want = twoPi * (float(i) + 0.5f) / float(std::max(1, count));
                int bestRing = -1, bestSlot = 0;
                float best = 1000.0f;
                for (int ring = 0; ring < (pass == 0 ? 1 : 2); ++ring)
                {
                    int const n = ring == 0 ? inner : outer;
                    bool* used = ring == 0 ? usedInner : usedOuter;
                    for (int s = 0; s < n && s < 64; ++s)
                    {
                        if (used[s]) continue;
                        float const d = gap(SlotAngle(ring, s, n), want) + (ring == 1 ? 0.001f : 0.0f);
                        if (d < best) { best = d; bestRing = ring; bestSlot = s; }
                    }
                }
                // Healers overflowing the inner ring (more than 20) share the outer one.
                if (bestRing < 0)
                    for (int s = 0; s < outer && s < 64; ++s)
                        if (!usedOuter[s]) { bestRing = 1; bestSlot = s; break; }
                if (bestRing < 0) { bestRing = 0; bestSlot = i % inner; }
                (bestRing == 0 ? usedInner : usedOuter)[bestSlot] = true;
                rings[i] = bestRing;
                slots[i] = bestSlot;
            }
    }

    inline bool MeleeNeedsMove(float nearestMember) { return nearestMember < MELEE_SPACING_TRIGGER; }
    inline bool MeleeSpotWorthIt(float before, float after) { return after >= MELEE_SPACING || after >= before + 2.0f; }
    inline float MeleeRadius(float meleeReach) { return std::max(2.0f, meleeReach - 1.5f); }
    inline float SupportScore(float clearance, float bossDistance, float travel, bool healer)
    {
        float const preferred = healer ? SUPPORT_INNER + 1.0f : SUPPORT_INNER + 3.0f;
        return std::min(clearance, 16.0f) * 10.0f - std::fabs(bossDistance - preferred) - travel * 0.25f;
    }
    inline float MeleeScore(float clearance, float travel) { return std::min(clearance, 14.0f) * 10.0f - travel * 0.5f; }
    // Before (2026-10-26 first Kazzak pull): `tank` was the arbitration main tank's
    // threat and `tankVictim` required the boss to be on that tank.
    // `victim` is now the threat of whoever the boss is hitting; `hasVictim` is false
    // while the boss has no victim (Overrun run, DoResetThreat).
    inline bool ThreatReady(float own, float pet, float victim, bool hasVictim)
    {
        return hasVictim && std::isfinite(own) && std::isfinite(pet) && std::isfinite(victim) &&
            victim > 0.0f && own < victim * THREAT_CAP && pet < victim * THREAT_CAP;
    }
    // The unit being hit and every tank are never threat-held (see KazzakPolicy).
    inline bool ThreatHoldExempt(bool isVictim, bool isTank) { return isVictim || isTank; }
    // Taunts are blocked only while another tank already holds the boss. After
    // Overrun's AttackClosestEnemy lands on a non-tank, any tank may taunt it back.
    inline bool TauntAllowed(bool victimIsTank, bool isVictim) { return !isVictim && !victimIsTank; }

    // Overrun corridor: the boss runs from (sx,sy) to (ex,ey) hitting everything
    // within OVERRUN_RADIUS of its centre on the way.
    struct Projection { float along, lateral, length; };
    inline Projection Project(float sx, float sy, float ex, float ey, float px, float py)
    {
        float const dx = ex - sx, dy = ey - sy;
        float const length = std::sqrt(dx * dx + dy * dy);
        if (length < 0.01f) return { 0.0f, std::hypot(px - sx, py - sy), 0.0f };
        float const ux = dx / length, uy = dy / length;
        float const rx = px - sx, ry = py - sy;
        return { rx * ux + ry * uy, rx * -uy + ry * ux, length };
    }
    inline float CorridorDistance(float sx, float sy, float ex, float ey, float px, float py)
    {
        Projection const p = Project(sx, sy, ex, ey, px, py);
        if (p.length < 0.01f) return p.lateral;
        float const t = std::clamp(p.along, 0.0f, p.length);
        float const dx = ex - sx, dy = ey - sy;
        float const cx = sx + dx * (t / p.length), cy = sy + dy * (t / p.length);
        return std::hypot(px - cx, py - cy);
    }
    inline bool InOverrunPath(float sx, float sy, float ex, float ey, float px, float py)
    {
        return CorridorDistance(sx, sy, ex, ey, px, py) < OVERRUN_DANGER;
    }
    // Escape points, best first: sideways on the bot's own side, the other side,
    // then straight past the end of the run. Moving along the line is never offered.
    inline int OverrunEscapes(float sx, float sy, float ex, float ey, float px, float py, float out[3][2])
    {
        Projection const p = Project(sx, sy, ex, ey, px, py);
        if (p.length < 0.01f)
        {
            float const d = std::max(0.01f, p.lateral);
            out[0][0] = sx + (px - sx) / d * OVERRUN_CLEAR; out[0][1] = sy + (py - sy) / d * OVERRUN_CLEAR;
            return 1;
        }
        float const ux = (ex - sx) / p.length, uy = (ey - sy) / p.length;
        float const nx = -uy, ny = ux;
        float const t = std::clamp(p.along, 0.0f, p.length);
        float const bx = sx + ux * t, by = sy + uy * t;
        float const side = p.lateral >= 0.0f ? 1.0f : -1.0f;
        out[0][0] = bx + nx * side * OVERRUN_CLEAR; out[0][1] = by + ny * side * OVERRUN_CLEAR;
        out[1][0] = bx - nx * side * OVERRUN_CLEAR; out[1][1] = by - ny * side * OVERRUN_CLEAR;
        out[2][0] = ex + ux * OVERRUN_CLEAR; out[2][1] = ey + uy * OVERRUN_CLEAR;
        return 3;
    }
    // ---- 2026-11-26 pull review (20:20:33, 338 s kill, 7 deaths) ----------------------
    // 1. Earthquake 32686 is Physical (SchoolMask=1), not Nature: Nature Resistance Totem
    //    and Aspect of the Wild mitigated 0% across all 466 ticks while costing Aspect of
    //    the Hawk and Windfury / Wrath of Air / Grace of Air totems.
    // 2. Party-grouped slots put all healers (same raid subgroup) into a 51-degree arc on
    //    one side of the 36 yd ring, leaving the far-side ranged 60-75 yd from every healer
    //    (Mahpussissu, Cassezo, Atrando, Alesthis died in 13 s with zero heals).
    //    Healers now spread evenly round the 36 yd inner ring (every point on both rings is
    //    within 22-28 yd of a healer) and claim the nearest unclaimed healer anchor slot;
    //    ranged claim the nearest free slot on the inner ring first, then the outer ring.
    // 3. Support stay-and-cast hysteresis: a support bot already outside 34 yd, inside
    //    48.8 yd, with boss LoS, safe clearance (>= 10.5 yd), and (for healers) near its
    //    quadrant does not interrupt casts to shuffle every time the boss shifts slightly.
    constexpr float SUPPORT_SAFE_CLEARANCE = CHAIN_JUMP + 0.5f;         // 10.5 yd
    constexpr float SUPPORT_MAX_STAY_RANGE = SUPPORT_RING_OUTER + 2.0f; // 48.8 yd
    constexpr float HEALER_QUADRANT_TOLERANCE = 12.0f;
    // Hybrid DPS self-heal floor when dedicated healers are alive: stay on boss DPS
    // above this health instead of dropping Shadowform / Moonkin Form / melee uptime.
    constexpr float HYBRID_SELF_HEAL_HP = 25.0f;

    // Nearest unclaimed slot among `candidates[0..candidateCount-1]` on a ring of `slots`.
    inline int NearestFreeCandidateSlot(float angle, int const* candidates, int candidateCount, bool const* used, int slots)
    {
        if (candidateCount <= 0 || slots <= 0) return 0;
        int best = -1, nearest = candidates[0] % slots;
        float bestGap = 1000.0f, nearestGap = 1000.0f;
        for (int i = 0; i < candidateCount; ++i)
        {
            int const s = candidates[i];
            if (s < 0 || s >= slots || s >= 64) continue;
            float const slotAngle = SlotAngle(0, s, slots);
            float const gap = std::fabs(std::atan2(std::sin(slotAngle - angle), std::cos(slotAngle - angle)));
            if (gap < nearestGap) { nearestGap = gap; nearest = s; }
            if (!used[s] && gap < bestGap) { bestGap = gap; best = s; }
        }
        return best >= 0 ? best : nearest;
    }

    // Nearest free ranged slot across inner ring (free non-healer slots) and outer ring.
    // Prefers inner ring on a small tie so ranged stay close to healers.
    struct RangedSlotPick { int ring = 0, slot = 0; };
    inline RangedSlotPick NearestFreeRangedSlot(float angle, bool const* usedInner, int innerSlots,
        bool const* usedOuter, int outerSlots)
    {
        RangedSlotPick best{ 0, 0 };
        float bestGap = 1000.0f;
        auto consider = [&](int ring, bool const* used, int slots, float penalty)
        {
            for (int s = 0; s < slots && s < 64; ++s)
            {
                if (used[s]) continue;
                float const slotAngle = SlotAngle(ring, s, slots);
                float const gap = std::fabs(std::atan2(std::sin(slotAngle - angle), std::cos(slotAngle - angle))) + penalty;
                if (gap < bestGap) { bestGap = gap; best = { ring, s }; }
            }
        };
        consider(0, usedInner, innerSlots, 0.0f);
        consider(1, usedOuter, outerSlots, 0.05f);
        if (bestGap < 999.0f) return best;
        // Both rings full: pick nearest outer slot anyway.
        int nearest = 0;
        float nearestGap = 1000.0f;
        for (int s = 0; s < outerSlots && s < 64; ++s)
        {
            float const gap = std::fabs(std::atan2(std::sin(SlotAngle(1, s, outerSlots) - angle), std::cos(SlotAngle(1, s, outerSlots) - angle)));
            if (gap < nearestGap) { nearestGap = gap; nearest = s; }
        }
        return { 1, nearest };
    }

    // Support stay-and-cast rule: stay put and keep casting/healing when already safe,
    // instead of shuffling on every minor boss step (75-82 position moves per caster).
    inline bool SupportSlotMoveNeeded(float bossDistance, float nearestMember, float distanceToSlot,
        bool hasBossLos, bool healer, bool healerFar, uint32_t sinceLastMove)
    {
        if (sinceLastMove < SLOT_MOVE_HOLD_MS) return false;
        if (bossDistance < SUPPORT_INNER_TRIGGER) return true;
        if (bossDistance > SUPPORT_MAX_STAY_RANGE) return true;
        if (!hasBossLos) return true;
        if (nearestMember < SUPPORT_SAFE_CLEARANCE) return distanceToSlot > SLOT_TOLERANCE;
        if (healer && (healerFar || distanceToSlot > HEALER_QUADRANT_TOLERANCE)) return true;
        return false;
    }

    // Non-healer DPS skip party off-healing (and keep Shadowform / Moonkin Form) while
    // dedicated healers are alive; below HYBRID_SELF_HEAL_HP they may still self-heal.
    inline bool HybridHealAllowed(bool isHealer, bool hasLivingHealer, bool targetIsSelf, float selfHp)
    {
        if (isHealer || !hasLivingHealer) return true;
        return targetIsSelf && selfHp < HYBRID_SELF_HEAL_HP;
    }

    // Radial run-out for a marked player.
    inline void MarkEscape(float bx, float by, float px, float py, float& ox, float& oy)
    {
        float dx = px - bx, dy = py - by;
        float d = std::hypot(dx, dy);
        if (d < 0.01f) { dx = 1.0f; dy = 0.0f; d = 1.0f; }
        ox = bx + dx / d * MARK_SAFE; oy = by + dy / d * MARK_SAFE;
    }
} }
