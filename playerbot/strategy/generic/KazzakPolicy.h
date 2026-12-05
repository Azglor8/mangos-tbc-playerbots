#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Pure Doom Lord Kazzak (18728, Hellfire Peninsula world boss) rules with no
// server types, so contrib/tests/KazzakPolicyChecks.cpp can compile them alone.
// Values verified 2026-10-26 against boss_doomlord_kazzak.cpp, creature_spell_list
// 1872801 and the TBC SpellRadius/SpellDuration DBCs.
namespace ai { namespace KazzakPolicy
{
    constexpr float PLAYER_REACH = 1.5f;
    // Thunderclap 36706: SpellRadius 9 = 20 yd around Kazzak, 2344 nature + slow.
    constexpr float THUNDERCLAP_RADIUS = 20.0f;
    // Mark of Kazzak 32960 (random mana user, 10 s, drains 5% max mana per 1 s
    // tick). At zero mana the carrier explodes: 32961, 5000 shadow, SpellRadius
    // 18 = 15 yd around the carrier. Not dispellable (Dispel 0).
    constexpr float MARK_EXPLOSION_RADIUS = 15.0f;
    constexpr uint32_t MARK_TICK_PERCENT = 5;
    constexpr float MARK_CLEAR_TRIGGER = MARK_EXPLOSION_RADIUS + PLAYER_REACH + 1.0f;  // 17.5
    constexpr float MARK_CLEAR = MARK_CLEAR_TRIGGER + 3.5f;                            // 21
    // Twisted Reflection 21063 (45 s, Dispel 1 = magic): Kazzak heals 25000
    // (21064) every time he damages the carrier.

    constexpr float SUPPORT_INNER_TRIGGER = THUNDERCLAP_RADIUS + PLAYER_REACH + 1.5f;  // 23
    constexpr float SUPPORT_INNER = SUPPORT_INNER_TRIGGER + 2.5f;                       // 25.5
    constexpr float SUPPORT_OUTER_MAX = 33.0f;
    // Not a chain fight: spacing only keeps a failed Mark escape from hitting a clump.
    constexpr float SUPPORT_SPACING_TRIGGER = 6.0f, SUPPORT_SPACING = 8.0f;
    constexpr float HEAL_RANGE = 38.0f;
    constexpr float THREAT_CAP = 0.90f;
    // Cleave 16044 chains through the front arc; melee keeps 100 degrees off the face.
    constexpr float FRONT_HALF_ARC = 1.745f;   // 100 deg
    constexpr float REAR_HALF_ARC = 1.396f;    // 80 deg either side of straight behind

    inline float SupportOuter(float bossReach)
    {
        float const inRange = 30.0f + std::max(0.0f, bossReach) + PLAYER_REACH - 3.0f;
        return std::max(SUPPORT_INNER + 4.0f, std::min(SUPPORT_OUTER_MAX, inRange));
    }
    inline bool SupportNeedsMove(float bossDistance, float nearestMember, bool settled, float outer, bool healerFar)
    {
        if (nearestMember < SUPPORT_SPACING_TRIGGER) return true;
        if (bossDistance < SUPPORT_INNER_TRIGGER) return true;  // Thunderclap even before the tank settles
        if (!settled) return false;
        return bossDistance > outer + 3.0f || healerFar;
    }
    inline bool SupportSpotValid(float bossDistance, float clearance, float outer)
    {
        return bossDistance >= SUPPORT_INNER && bossDistance <= outer && clearance >= SUPPORT_SPACING;
    }
    // Angle between the boss facing and the bot, 0 = in front, pi = straight behind.
    inline float OffFacing(float bossX, float bossY, float facing, float x, float y)
    {
        float const a = std::atan2(y - bossY, x - bossX) - facing;
        float const wrapped = std::atan2(std::sin(a), std::cos(a));
        return std::fabs(wrapped);
    }
    inline bool InCleaveArc(float bossX, float bossY, float facing, float x, float y)
    {
        return OffFacing(bossX, bossY, facing, x, y) < FRONT_HALF_ARC;
    }
    inline bool MeleeSpotValid(float bossX, float bossY, float facing, float x, float y)
    {
        return OffFacing(bossX, bossY, facing, x, y) >= 3.14159265f - REAR_HALF_ARC;
    }
    inline float MeleeRadius(float meleeReach) { return std::max(2.0f, meleeReach - 1.5f); }
    inline float SupportScore(float clearance, float bossDistance, float travel, bool healer)
    {
        float const preferred = healer ? SUPPORT_INNER + 1.0f : SUPPORT_INNER + 3.0f;
        return std::min(clearance, 12.0f) * 10.0f - std::fabs(bossDistance - preferred) - travel * 0.25f;
    }
    inline float MeleeScore(float offFacing, float travel) { return offFacing * 20.0f - travel * 0.5f; }
    // Before (2026-10-26 first pull): `tank` was the arbitration main tank's threat
    // and `tankVictim` required the boss to be on that tank.
    // `victim` is now the threat of whoever the boss is hitting; `hasVictim` is false
    // while the boss has no victim (reset, evade).
    inline bool ThreatReady(float own, float pet, float victim, bool hasVictim)
    {
        return hasVictim && std::isfinite(own) && std::isfinite(pet) && std::isfinite(victim) &&
            victim > 0.0f && own < victim * THREAT_CAP && pet < victim * THREAT_CAP;
    }
    // Pull 2026-10-26 16:36: the 90% hold stopped Jedut (an extra tank that had
    // taken aggro while the arbitration tank was dead) and then kept him idle while
    // Kazzak hit him. The unit being hit and every tank are never held.
    inline bool ThreatHoldExempt(bool isVictim, bool isTank) { return isVictim || isTank; }
    // Taunts are blocked only while another tank already holds the boss.
    inline bool TauntAllowed(bool victimIsTank, bool isVictim) { return !isVictim && !victimIsTank; }
    // The carrier explodes when the remaining drain (plus one tick of margin for
    // its own casting) empties its mana before the 10 s mark expires.
    inline bool MarkWillExplode(uint32_t mana, uint32_t maxMana, int32_t remainingMs)
    {
        if (!maxMana) return false;
        if (!mana) return true;
        uint32_t const ticks = remainingMs <= 0 ? 0u : uint32_t((remainingMs + 999) / 1000);
        uint64_t const drain = uint64_t(maxMana) * MARK_TICK_PERCENT / 100u;
        return uint64_t(mana) <= drain * (ticks + 1u);
    }
    inline bool MarkNeedsEscape(bool willExplode, float nearestMember)
    {
        return willExplode && nearestMember < MARK_CLEAR_TRIGGER;
    }
    inline float MarkScore(float clearance, float travel, float bossDistance, bool healerFar)
    {
        return std::min(clearance, 30.0f) * 10.0f - travel * 0.5f -
            (bossDistance < SUPPORT_INNER ? 100.0f : 0.0f) - (healerFar ? 25.0f : 0.0f);
    }

    // Enrage 32964 (spell list 1872801: first at 60 s from aggro, then every 60 s;
    // SpellDuration 1 = 10 s): +30% damage and periodic 32963 every 2 s = five
    // Shadow Bolt Volleys, 1489-2013 shadow (+30%), SpellRadius 48 = 60 yd around
    // Kazzak, TARGET_LOS_SRC (terrain between Kazzak and the target blocks it).
    // Pulls 2026-10-26 20:53/20:57/21:00 all wiped on the first one: ~15 bots died
    // and Capture Soul (48473 -> 32966) healed Kazzak 150000 per kill to full.
    constexpr uint32_t ENRAGE_PERIOD_MS = 60000, ENRAGE_DURATION_MS = 10000;
    // The spell list re-checks every 1.2 s and waits out other casts.
    constexpr uint32_t ENRAGE_LATE_GRACE_MS = 6000;
    constexpr float VOLLEY_RADIUS = 60.0f;
    constexpr float VOLLEY_SAFE = VOLLEY_RADIUS + 3.0f;     // 63, centre distance accepted as clear
    constexpr float VOLLEY_TARGET = VOLLEY_RADIUS + 6.0f;   // 66, ring the run-out aims for
    constexpr float RUN_SPEED = 7.0f;
    constexpr uint32_t EVACUATE_MARGIN_MS = 2500, EVACUATE_MIN_MS = 3000, EVACUATE_MAX_MS = 10000;

    // Signed ms until the next Enrage, measured from the latest anchor (aggro or
    // the last observed cast). Negative = overdue but inside the late grace.
    inline int32_t MsUntilEnrage(uint32_t sinceAnchor)
    {
        if (sinceAnchor < ENRAGE_PERIOD_MS) return int32_t(ENRAGE_PERIOD_MS - sinceAnchor);
        uint32_t const phase = (sinceAnchor - ENRAGE_PERIOD_MS) % ENRAGE_PERIOD_MS;
        return phase < ENRAGE_LATE_GRACE_MS ? -int32_t(phase) : int32_t(ENRAGE_PERIOD_MS - phase);
    }
    // Head start a bot needs to run radially out of the volley ring.
    inline uint32_t EvacuationLeadMs(float bossDistance)
    {
        float const need = std::max(0.0f, VOLLEY_TARGET - bossDistance);
        float const ms = need / RUN_SPEED * 1000.0f + float(EVACUATE_MARGIN_MS);
        return uint32_t(std::max(float(EVACUATE_MIN_MS), std::min(float(EVACUATE_MAX_MS), ms)));
    }
    inline bool EnrageWindow(bool enrageUp, int32_t msUntil, uint32_t leadMs)
    {
        return enrageUp || (msUntil <= int32_t(leadMs) && msUntil > -int32_t(ENRAGE_LATE_GRACE_MS));
    }
    // Tanks and the unit being hit hold the boss; healers keep them alive. Everyone
    // else leaves: each death heals Kazzak 150000 (11.5%).
    inline bool Evacuates(bool isTank, bool isVictim, bool isHealer) { return !isTank && !isVictim && !isHealer; }
    inline bool VolleySafe(float bossDistance, bool losToBoss) { return !losToBoss || bossDistance >= VOLLEY_SAFE; }
    inline float VolleyScore(float travel, float clearance, bool marked)
    {
        float const wanted = marked ? MARK_CLEAR : 8.0f;
        return -travel - (clearance < wanted ? (wanted - clearance) * (marked ? 10.0f : 2.0f) : 0.0f);
    }

    // Melee walking straight in from the raid side arrive in Kazzak's face (Cleave,
    // pull 2026-10-26 21:00 Welilan died 1 s after arriving). Inside 60 yd and in the
    // front arc they first go round to a flank waypoint outside Thunderclap.
    constexpr float APPROACH_RANGE = 60.0f;
    constexpr float FLANK_OFF_FACING = FRONT_HALF_ARC + 0.35f;  // ~120 deg off the face
    constexpr float FLANK_RADIUS = SUPPORT_INNER_TRIGGER + 1.0f; // 24
    inline bool FrontApproach(float offFacing, float bossDistance)
    {
        return offFacing < FRONT_HALF_ARC && bossDistance < APPROACH_RANGE;
    }
    // Waypoint angle on the bot's own side of the boss.
    inline float FlankAngle(float facing, float signedOffFacing)
    {
        return facing + (signedOffFacing >= 0.0f ? FLANK_OFF_FACING : -FLANK_OFF_FACING);
    }
    // Closest approach of the straight walk a->b to the boss centre p.
    inline float SegmentDistance(float ax, float ay, float bx, float by, float px, float py)
    {
        float const dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
        float t = len2 > 0.0f ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0f;
        t = std::max(0.0f, std::min(1.0f, t));
        return std::hypot(ax + t * dx - px, ay + t * dy - py);
    }
    // The flank walk must stay outside Thunderclap (and so outside Cleave reach).
    inline bool FlankPathClear(float closest) { return closest >= SUPPORT_INNER_TRIGGER - 1.0f; }
    // Blink jumps 20 yd along the facing; never toward Kazzak's front from close range.
    constexpr float BLINK_GUARD_RANGE = 45.0f;

    // Tank healing. Pull 2026-10-26 21:46: Kazzak's swings took 35-45% of a bear per
    // hit (Ikpi 65% -> 21% in 1 s) while six healers cast 15-54% of the time, mostly
    // "almost full health" top-offs on pets and DPS; Ikpi died 25 s in, Jedut 36 s
    // later. Keep up to TANK_HEALERS heals in flight on him below TANK_TOPOFF_HP and
    // every healer below TANK_URGENT_HP; a healer in danger heals itself first.
    constexpr float TANK_URGENT_HP = 65.0f, TANK_TOPOFF_HP = 98.0f, SELF_FIRST_HP = 40.0f;
    constexpr int TANK_HEALERS = 3;
    inline bool TankHealNeeded(float tankHp, int healersOnTank, float selfHp)
    {
        if (selfHp < SELF_FIRST_HP && tankHp >= TANK_URGENT_HP - 15.0f) return false;
        if (tankHp < TANK_URGENT_HP) return true;
        return tankHp < TANK_TOPOFF_HP && healersOnTank < TANK_HEALERS;
    }
    // Pets and players outside the raid are not worth a healer's cast here.
    inline bool HealTargetAllowed(bool isPlayer, bool inGroup) { return isPlayer && inGroup; }
    // Support re-spacing: the walk must stay outside Thunderclap (healers crossed
    // the boss to a roomier far-side spot and stopped there to cast), and travel
    // costs more than extra clearance.
    inline bool SupportPathClear(float closest) { return closest >= SUPPORT_INNER_TRIGGER; }
    inline float SupportScoreV2(float clearance, float bossDistance, float travel, bool healer)
    {
        float const preferred = healer ? SUPPORT_INNER + 1.0f : SUPPORT_INNER + 3.0f;
        return std::min(clearance, SUPPORT_SPACING + 4.0f) * 3.0f - std::fabs(bossDistance - preferred) - travel;
    }
    // Healers ignore the clump trigger: spacing only guards against a failed Mark
    // of Kazzak escape, and every re-space stops their casting.
    inline bool SupportSpacingApplies(bool healer) { return !healer; }

    // Pulls 2026-11-01 12:32-12:47: his victim changed 4-6 times in the first 15 s of each full
    // pull (tanks, pets, a mage, a healer). Tanks reach ~500 threat/s once they are free to
    // act (the ~1000 first measured was inflated by taunts), so DPS waits for the tanks'
    // first seconds of threat, never past OPENER_MAX_MS. Spare tanks wait too.
    constexpr float OPENER_TANK_THREAT = 3000.0f;
    constexpr uint32_t OPENER_MAX_MS = 10000;
    inline bool OpenerHold(float bestTankThreat, uint32_t sinceAggroMs)
    {
        return sinceAggroMs < OPENER_MAX_MS && bestTankThreat < OPENER_TANK_THREAT;
    }
    // Before (same pulls): every tank was exempt, so three tanks traded him and he turned
    // to each in turn, sweeping Cleave across melee. Spare tanks now cap at 90% of the
    // victim like DPS. The victim and the assigned main tank are exempt, and so is any tank
    // while he is not on a tank: the victim holds the top threat, so a hold would block the taunt.
    inline bool ThreatHoldExemptV2(bool isVictim, bool isMainTank, bool isTank, bool victimIsTank)
    {
        return isVictim || isMainTank || (isTank && !victimIsTank);
    }
    // Pull 14:30: a 90% cap still let Bemvaen take him at +9 s (a Judgement and Exorcism spike
    // from ~85%), and Ikpi and Jedut sat at 84% of him all fight. A taunt copies the top
    // threat, so a spare tank needs no threat of its own to pick him up.
    constexpr float SPARE_THREAT_CAP = 0.60f;
    inline bool SpareThreatReady(float own, float victim, bool hasVictim)
    {
        return hasVictim && std::isfinite(own) && std::isfinite(victim) && victim > 0.0f && own < victim * SPARE_THREAT_CAP;
    }
    // Before (pull 14:30): TauntAllowed only, so once a spare tank took him the .maintank could
    // not take him back. Not below 50%: Kazzak swings for 35-45% of a bear.
    constexpr float RETAKE_MIN_HP = 50.0f;
    inline bool TauntAllowedV2(bool victimIsTank, bool isVictim, bool isMainTank, bool victimIsMainTank, float hp)
    {
        if (isVictim) return false;
        if (!victimIsTank) return true;
        return isMainTank && !victimIsMainTank && hp >= RETAKE_MIN_HP;
    }

    // He walks to the pull and ends up facing the raid, so melee come in through Cleave and
    // the 2026-11-01 pulls lost 7 bots to it (all within 20 deg of his facing, 9-15k each).
    // The main tank walks just past his centre, staying in melee reach so he only turns.
    // Before (pulls 14:30-14:43): any tank he was hitting, every 2.5 s, all fight, 9 yd past him.
    // Bemvaen spun him for a minute (7 tries, always interrupted), Jedut dragged him into the
    // raid at 14:37 (three casters died to Cleave) and walked out of heal range at 14:42 (healers
    // 33-46 yd away, 0-3 heals a second, dead at +13 s). So: the .maintank only, at most twice,
    // on the pull only, 5 yd past him, and once healers can reach the spot.
    constexpr float TURN_TRIGGER = 1.047f;     // tank > 60 deg off straight away from the raid
    constexpr float TURN_RADIUS = 5.0f;
    constexpr float TURN_RAID_RANGE = 80.0f;   // also counts the raid before it closes in
    constexpr float TURN_MIN_SPREAD = 0.35f;   // below this the raid surrounds him: nowhere is "away"
    constexpr int TURN_MIN_MEMBERS = 3;
    constexpr uint32_t TURN_RETRY_MS = 2500, TURN_WINDOW_MS = 15000;
    constexpr int TURN_MAX_TRIES = 2;
    inline bool TurnAllowed(int tries, uint32_t sinceAggroMs) { return tries < TURN_MAX_TRIES && sinceAggroMs < TURN_WINDOW_MS; }
    inline bool HealersInReach(int inReach, int healers) { return healers == 0 || inReach * 2 >= healers; }
    inline float AngleGap(float a, float b)
    {
        float const d = a - b;
        return std::fabs(std::atan2(std::sin(d), std::cos(d)));
    }
    // sumX/sumY: unit vectors from him to each raid member, added up.
    inline bool RaidBearing(float sumX, float sumY, int count, float& bearing)
    {
        if (count < TURN_MIN_MEMBERS || std::hypot(sumX, sumY) / float(count) < TURN_MIN_SPREAD) return false;
        bearing = std::atan2(sumY, sumX);
        return true;
    }
    inline bool TurnNeeded(float tankBearing, float raidBearing)
    {
        return AngleGap(tankBearing, raidBearing + 3.14159265f) > TURN_TRIGGER;
    }
    // Before (pull 15:02): a second walk re-derived the raid's direction, which had moved, and
    // took Ikpi back west. A retry only finishes the walk the first one started.
    constexpr float TURN_ARRIVED = 3.0f;

    // Pull 15:07: healers stood on the slope with no line of sight to the tank on top of the
    // hill, no band spot validated (`no_safe_spot`), and 4 heals started in 8 s. Healers now go
    // to the tank whenever they cannot heal it, settled or not, keeping out of Thunderclap.
    constexpr float HEALER_FOLLOW_RANGE = 36.0f, HEALER_FOLLOW_SPOT = 28.0f;
    inline bool HealerMustFollow(float tankDistance, bool los) { return !los || tankDistance > HEALER_FOLLOW_RANGE; }

    // Enrage, measured 2026-11-01 over 19 volleys: he casts on time (60 s period) and the first
    // volley lands 2 s later, the last 10 s after the cast. Bots left 14 s before that first
    // volley and stopped attacking for ~24 s a minute. So: leave to arrive just before it.
    constexpr uint32_t VOLLEY_FIRST_TICK_MS = 2000, VOLLEY_ARRIVE_MARGIN_MS = 800, VOLLEY_PLAN_MS = 8000;
    inline uint32_t LeaveLeadMs(float travel)
    {
        uint32_t const walk = uint32_t(std::max(0.0f, travel) / RUN_SPEED * 1000.0f) + VOLLEY_ARRIVE_MARGIN_MS;
        return walk > VOLLEY_FIRST_TICK_MS ? walk - VOLLEY_FIRST_TICK_MS : 0;
    }
    // The volley's line of sight runs at the target's own height, so the crest blocks it, while
    // a spell aims at his far taller body: bots 12 yd below him at 20-36 yd took 1 hit in 278
    // and landed 453 casts on him. A perched bot keeps attacking through the whole Enrage.
    inline bool VolleyMayAttack(bool support, bool seesBoss, bool inMelee) { return support ? seesBoss : inMelee; }
} }
