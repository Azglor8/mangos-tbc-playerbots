#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Pure Leotheras the Blind rules (no server types) so they compile in
// contrib/tests/LeotherasPolicyChecks.cpp. Values verified 2026-11-28 against
// boss_leotheras_the_blind.cpp, tbcmangos.creature_template (21215) and
// tbcmangos.spell_template (37640/37641 Whirlwind, 37674/37675 Chaos Blast,
// 30459 Searing Pain), and measured in the 22:57 pull of 2026-11-28
// (PlayerBotGroupTrace.log / PlayerBotDamageLog.log). See
// Server_Commands/Leotheras_The_Blind_Raid_Strategy.md.
namespace ai { namespace LeotherasPolicy
{
    // ---- Verified mechanics -------------------------------------------------
    // creature_template 21215 SpeedRun 2.14286 x 7 yd/s. The trace measured 11-18 yd/s
    // while he whirled between targets: twice a player's run speed, so a chased player
    // can never outrun him.
    constexpr float BOSS_SPEED = 15.0f;
    // 37641 (triggered every 1000 ms by 37640 for 12 s): 3000 damage plus a 2500 per 3 s
    // bleed for 15 s to every player within EffectRadiusIndex 13 = 10 yd.
    constexpr float WHIRLWIND_RADIUS = 10.0f;
    constexpr uint32_t WHIRLWIND_MS = 12000;
    // Metamorphosis every 60 s each way (first 60 s after the aggro). Whirlwind 18 s after
    // the aggro, then every 32 s; after each return from Demon form urand(1000, 10000).
    constexpr uint32_t PHASE_MS = 60000;
    constexpr uint32_t FIRST_WHIRLWIND_MS = 18000;
    constexpr uint32_t WHIRLWIND_REPEAT_MS = 32000;
    constexpr uint32_t POST_DEMON_WHIRLWIND_MAX_MS = 10000;

    // ---- Threat --------------------------------------------------------------
    constexpr float PICKUP_THREAT = 1500.0f;
    constexpr float THREAT_CAP = 0.90f;
    // A hunter keeps Misdirection (2 min cooldown) for the warlock's Demon pickup: Demon
    // form starts every 120 s, so one Misdirection per hunter fits every transform.
    constexpr float MISDIRECT_SECURED_THREAT = 6000.0f;

    // Demon form, 2026-11-28 fourth pass. Before: a bot only hit the demon when its victim
    // was the elected warlock with >= 1500 threat, so the raid idled while a human warrior
    // (31 s) or a healer that healed first (3-13 s) held him. Now, when another player
    // holds him, a bot keeps its threat below 90 % of both the holder and the warlock: it
    // never takes him (Chaos Blast stacks kill a non-resistant target) and the warlock
    // stays second on threat, so he gets the demon as soon as the holder drops off.
    // 2026-11-29 (ninth pass): melee take a target at 110 % (ranged 130 %), and a Stormstrike + Earth Shock burst
    // covered 90 -> 110 % in one global cooldown (Cish, 09:51:54). Melee keep under 70 %.
    constexpr float MELEE_THREAT_CAP = 0.70f;
    inline bool DemonDpsAllowed(bool victimIsDemonTank, bool victimIsPlayer, bool warlockTank,
        float own, float pet, float victimThreat, float tankThreat, bool melee = false)
    {
        float const cap = melee ? MELEE_THREAT_CAP : THREAT_CAP;
        if (!std::isfinite(own) || !std::isfinite(pet) || !std::isfinite(victimThreat) || !std::isfinite(tankThreat))
            return false;
        float reference = victimThreat;
        if (!victimIsDemonTank)
        {
            if (!victimIsPlayer) return false;
            if (warlockTank) reference = std::min(reference, tankThreat);
        }
        return reference >= PICKUP_THREAT && own < reference * cap && pet < reference * cap;
    }

    // ---- Whirlwind geometry ----------------------------------------------------
    // 2026-11-28 fourth pass: 60 of 64 direct Whirlwind hits in the 22:57 pull landed on
    // bystanders in the boss's path, 4 on the chased player: he re-targets about every
    // 3 s (a third of the 1 s ticks) and crosses the room at 15 yd/s. Danger is the
    // circle around him plus the corridor toward his current victim for the next 2 s.
    constexpr float WW_NEAR = 15.0f;          // bystanders stay this far from the boss
    constexpr float WW_CORRIDOR = 12.0f;      // ... and this far from his path
    constexpr float WW_TANK_NEAR = 13.0f;     // main tank: closer, to pick him up afterwards
    constexpr float WW_TANK_CORRIDOR = 10.5f;
    constexpr float WW_LOOKAHEAD_S = 2.0f;
    constexpr float WW_GOAL_MARGIN = 3.5f;    // an escape goal clears the danger by this much
    constexpr float WW_CHASED_ALLY = 13.0f;   // a chased player moves only when an ally is this close
    constexpr float WW_CHASED_GAIN = 3.0f;    // ... and only to a spot this much farther from allies
    // Ranged damage during Whirlwind: his threat is a random 100000 and wiped when it ends,
    // so damage is free while it lasts. Stop starting casts 3.5 s before the end (the
    // aura or the predicted Demon transform) so nothing lands after the wipe.
    constexpr float WW_DPS_MIN_BOSS = 18.0f;
    constexpr uint32_t WW_DPS_STOP_MS = 3500;

    inline float SegmentDistance(float px, float py, float ax, float ay, float bx, float by)
    {
        float const dx = bx - ax, dy = by - ay;
        float const len2 = dx * dx + dy * dy;
        float t = len2 > 1e-6f ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0f;
        t = std::max(0.0f, std::min(1.0f, t));
        return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
    }

    // End of the boss's path toward his victim over the look-ahead window.
    inline void PathEnd(float bx, float by, float vx, float vy, float& ex, float& ey)
    {
        float const dx = vx - bx, dy = vy - by;
        float const d = std::hypot(dx, dy);
        if (d < 0.5f) { ex = bx; ey = by; return; }
        float const reach = std::min(d, BOSS_SPEED * WW_LOOKAHEAD_S);
        ex = bx + dx * (reach / d);
        ey = by + dy * (reach / d);
    }

    inline float CorridorDistance(float x, float y, float bx, float by, bool hasVictim, float vx, float vy)
    {
        if (!hasVictim) return std::hypot(x - bx, y - by);
        float ex, ey;
        PathEnd(bx, by, vx, vy, ex, ey);
        return SegmentDistance(x, y, bx, by, ex, ey);
    }

    inline bool WhirlwindUnsafe(float x, float y, float bx, float by, bool hasVictim, float vx, float vy,
        float nearRadius, float corridor)
    {
        if (std::hypot(x - bx, y - by) < nearRadius) return true;
        return hasVictim && CorridorDistance(x, y, bx, by, true, vx, vy) < corridor;
    }

    inline float NearRadius(bool mainTank) { return mainTank ? WW_TANK_NEAR : WW_NEAR; }
    inline float CorridorRadius(bool mainTank) { return mainTank ? WW_TANK_CORRIDOR : WW_CORRIDOR; }

    // A chased player cannot outrun him; moving only helps when it takes the whirlwind
    // away from others.
    inline bool ChasedShouldMove(float nearestAlly, float bossDistance)
    {
        return nearestAlly < WW_CHASED_ALLY && bossDistance < 40.0f;
    }

    // Before 2026-12-03 (tenth pass): `whirlwindLeftMs > WW_DPS_STOP_MS` (3.5 s) for every spell.
    // `stopMs` is WhirlwindStopMs(cast time) below: instants run to 1.5 s, a 3 s Starfire stops at 4 s.
    inline bool WhirlwindDpsAllowed(bool ranged, bool tankOrHealer, bool chased, float bossDistance,
        uint32_t whirlwindLeftMs, bool demonSoon, uint32_t stopMs = WW_DPS_STOP_MS)
    {
        return ranged && !tankOrHealer && !chased && bossDistance >= WW_DPS_MIN_BOSS &&
            whirlwindLeftMs > stopMs && !demonSoon;
    }

    // ---- Timing ----------------------------------------------------------------
    // Before (2026-11-28 second pass) the first Whirlwind of every Humanoid phase was
    // expected 14.5-20 s in; after a Demon phase it comes 1-10 s in (trace: 11, 7, 4 s),
    // while melee still stood on him and every first tick hit them.
    inline bool WhirlwindSoon(bool postDemon, bool hadWhirlwind, uint32_t sinceHumanoid, uint32_t sinceWhirlwind)
    {
        if (hadWhirlwind)
            return sinceWhirlwind >= WHIRLWIND_REPEAT_MS - 3500 && sinceWhirlwind <= WHIRLWIND_REPEAT_MS + 2500;
        if (postDemon)
            return sinceHumanoid <= POST_DEMON_WHIRLWIND_MAX_MS + 1000;
        return sinceHumanoid >= FIRST_WHIRLWIND_MS - 3500 && sinceHumanoid <= FIRST_WHIRLWIND_MS + 2000;
    }

    // The Demon transform is due PHASE_MS after the Humanoid phase began.
    inline bool DemonSoon(uint32_t sinceHumanoid, uint32_t leadMs)
    {
        return sinceHumanoid + leadMs >= PHASE_MS && sinceHumanoid <= PHASE_MS + 3000;
    }

    // Threat wipes (Demon start, Whirlwind end): healers wait this long before a
    // non-emergency heal unless the tank already holds him (every Demon phase of the
    // 22:57 pull opened on a healer: Jenusade, Celsilla).
    // Heal priority >= 2 (bleed under 80 %, Chaos Blast victim, tank under 70 %) is urgent: never held, and
    // healers take no spacing move while such a player is in reach (2026-11-29 sixth pass).
    constexpr int URGENT_HEAL_PRIORITY = 2;
    constexpr uint32_t DEMON_WIPE_HEAL_HOLD_MS = 2500;
    // Before 2026-12-03 (thirteenth pass): 2000. In the 12:14 pull the boss went from healer to healer every
    // 1-2 s after each Whirlwind and a tank only held him after 7-11 s: healers resumed at 2 s while the
    // tanks were still running in. Non-urgent heals now wait until a tank holds him, at most 5 s.
    // constexpr uint32_t WHIRLWIND_WIPE_HEAL_HOLD_MS = 2000;
    constexpr uint32_t WHIRLWIND_WIPE_HEAL_HOLD_MS = 5000;
    // Before 2026-11-29 (sixth pass): `priority < 3` also held heals on bleeding players at 50-80 %.
    inline bool HealHold(bool wipeRecent, bool tankHolds, int priority)
    {
        return wipeRecent && !tankHolds && priority < URGENT_HEAL_PRIORITY;
    }

    // ---- Bear pickup after a threat wipe (thirteenth pass) ------------------------
    // The generic bear rotation ranks Faerie Fire (Feral) (ACTION_HIGH + 1) and Lacerate (ACTION_HIGH) above
    // Mangle (Bear) (ACTION_NORMAL + 2) and queues Maul only at 45 rage, so after each Whirlwind the bears opened
    // with their two lowest-threat abilities (12:14 pull: Lacerate 39-40, Faerie Fire 37-38, Mangle 25-33,
    // Maul 2). In melee reach of Leotheras a bear tank now uses Mangle whenever it is ready, and otherwise
    // queues Maul (off the global cooldown) from 30 rage, keeping 15 rage for the next Mangle.
    constexpr uint32_t MAUL_PICKUP_RAGE = 30;
    enum class BearPickup { None, Mangle, Maul };
    inline BearPickup BearPickupSpell(bool inMelee, bool mangleReady, uint32_t rage, bool maulQueued)
    {
        if (!inMelee) return BearPickup::None;
        if (mangleReady) return BearPickup::Mangle;
        if (!maulQueued && rage >= MAUL_PICKUP_RAGE) return BearPickup::Maul;
        return BearPickup::None;
    }

    // ---- Late-Whirlwind close-in (fourteenth pass) ----------------------------------
    // The tanks shadow him on the 19.5-22.5 yd ring, and at each Whirlwind end of the 12:14 pull they were
    // 8-36 yd away; the boss reached a healer first. The pickup tank (not a paladin: Righteous Defense works
    // from 40 yd) now leaves the ring and closes to 14.5-16 yd for the last seconds, timed by distance:
    // it starts once the run (7 yd/s) plus a 0.5 s lead is no shorter than the Whirlwind time left, and never
    // more than 5 s before the end. 14.5 yd stays outside his 10 yd Whirlwind and the tank's 13 yd near
    // radius (+1 yd margin), and spots still have to clear his next 2 s of path. The other tanks stay on the ring.
    constexpr float WW_CLOSE_IN = 14.5f;
    constexpr float WW_CLOSE_IN_OUT = 16.0f;
    constexpr float WW_CLOSE_IN_MARGIN = 1.0f;     // goal margin for close-in spots (the ring uses WW_GOAL_MARGIN)
    constexpr float WW_CLOSE_IN_SLACK = 2.0f;      // already this close to the close-in ring: no move
    constexpr float WW_CLOSE_RUN_YPS = 7.0f;
    constexpr uint32_t WW_CLOSE_LEAD_MS = 500;
    constexpr uint32_t WW_CLOSE_MAX_MS = 5000;
    inline uint32_t CloseInRunMs(float dist)
    {
        float const yards = std::max(0.0f, dist - WW_CLOSE_IN);
        return uint32_t(yards / WW_CLOSE_RUN_YPS * 1000.0f) + WW_CLOSE_LEAD_MS;
    }
    inline bool PickupCloseIn(uint32_t whirlwindLeftMs, float dist)
    {
        if (!whirlwindLeftMs || whirlwindLeftMs > WW_CLOSE_MAX_MS) return false;
        if (dist <= WW_CLOSE_IN + WW_CLOSE_IN_SLACK) return false;
        return whirlwindLeftMs <= CloseInRunMs(dist);
    }
    // At the Whirlwind end a bear out of melee charges the boss (Feral Charge - Bear, 8-25 yd, rangeIndex 95)
    // while he runs at a non-tank, before the generic `reach spell` walk, then Growls / Mangles in melee.
    constexpr float FERAL_CHARGE_MIN = 8.0f, FERAL_CHARGE_MAX = 25.0f;
    inline bool FeralChargePickup(bool whirlwind, bool inMelee, bool victimIsTank, float dist)
    {
        return !whirlwind && !inMelee && !victimIsTank && dist >= FERAL_CHARGE_MIN && dist <= FERAL_CHARGE_MAX;
    }

    // ---- Positions -----------------------------------------------------------
    // Before: ranged rings 29-32 yd around the room centre, up to 33.5 yd from the boss;
    // most spells reach 30 yd, so ranged stood out of range 35-56 % of the time.
    constexpr float RANGED_MIN = 20.5f;
    constexpr float CASTER_MAX = 28.0f;
    constexpr float HUNTER_MAX = 33.0f;
    inline float RangedMax(bool hunter) { return hunter ? HUNTER_MAX : CASTER_MAX; }
    constexpr float HEALER_RING_IN = 21.0f, HEALER_RING_OUT = 24.0f;
    constexpr float RANGED_RING_IN = 24.5f, RANGED_RING_OUT = 27.5f;
    constexpr float HUNTER_RING_IN = 27.0f, HUNTER_RING_OUT = 30.5f;
    constexpr float SUPPORT_GAP = 10.0f;      // peer spacing in every phase (was 7 yd in Demon)
    // The warlock stands inside Searing Pain range (30 yd) before the Demon transform.
    constexpr float WARLOCK_MIN = 17.0f, WARLOCK_MAX = 27.0f;
    constexpr uint32_t WARLOCK_STAGE_MS = 6000;

    // ---- 2026-11-29 sixth pass (08:56 pull) -----------------------------------
    // Threat to take a target from its holder: 110 % from melee range, 130 % from range. While a melee
    // player (holder within this distance of the demon) holds him, the warlock stands in melee.
    constexpr float WARLOCK_MELEE_HOLDER = 6.0f;
    constexpr float WARLOCK_MELEE_REACH = 3.5f;
    inline float TakeOverFactor(bool inMelee) { return inMelee ? 1.10f : 1.30f; }
    // Split: the Shadow's Chaos Blast lands on its tank (8 yd); that tank keeps clear of the humanoid fight.
    constexpr float SPLIT_TANK_GAP = 18.0f;
    // Tanks follow him during Whirlwind on a 19.5-22.5 yd ring once farther than 26 yd (were 40-75 yd away
    // at every Whirlwind end).
    constexpr float WW_SHADOW_TRIGGER = 26.0f;
    constexpr float WW_SHADOW_IN = 19.5f, WW_SHADOW_OUT = 22.5f;

    // ---- 2026-11-29 seventh pass (09:19 pull) -------------------------------
    // Aura types 3 (PERIODIC_DAMAGE), 53 (PERIODIC_LEECH), 89 (PERIODIC_DAMAGE_PERCENT).
    inline bool IsPeriodicDamage(uint32_t a0, uint32_t a1, uint32_t a2)
    {
        auto periodic = [](uint32_t a) { return a == 3 || a == 53 || a == 89; };
        return periodic(a0) || periodic(a1) || periodic(a2);
    }
    // Next threat wipe in the Humanoid phase: the end of the next Whirlwind (or the Demon transform). The first
    // Whirlwind after a Demon phase can come 1 s in. Split has no Demon transform.
    inline uint32_t HumanoidNextWipeMs(bool postDemon, bool hadWhirlwind, uint32_t sinceHumanoid,
        uint32_t sinceWhirlwind, bool split)
    {
        auto left = [](uint32_t at, uint32_t now) { return at > now ? at - now : 0u; };
        uint32_t start;
        if (hadWhirlwind) start = left(WHIRLWIND_REPEAT_MS, sinceWhirlwind);
        else if (postDemon) start = left(1000u, sinceHumanoid);
        else start = left(FIRST_WHIRLWIND_MS, sinceHumanoid);
        uint32_t const wwEnd = start + WHIRLWIND_MS;
        return split ? wwEnd : std::min(wwEnd, left(PHASE_MS, sinceHumanoid));
    }
    inline uint32_t DemonNextWipeMs(uint32_t sinceDemon) { return sinceDemon < PHASE_MS ? PHASE_MS - sinceDemon : 0u; }

    // ---- 2026-12-03 tenth pass (10:24 pull) ----------------------------------
    // Chaos Blast 37675 (DurationIndex 22 = 45 s, StackAmount 20): 100 Fire damage plus +1675 Fire damage taken
    // per stack, refreshed by every hit. The damage log of the 10:24 pull: 100, 1775, 3450, 5125, 6800, ...,
    // 11825 on the Fire Resistance warlock (about 10.5k health). 37675 is a binary spell (damage + debuff on the
    // same target, IsBinarySpell): Fire Resistance never reduces a hit, it makes whole casts miss (about 330 FR:
    // ~68 % resisted; measured 1.3 landed hits per 10 s on the FR warlock vs 2.8-4.3 on everyone else), so it
    // slows the stacking. One warlock died after
    // 36 s of Demon form (10:27:01) and after 40 s of the Shadow in Split (10:33:09), then the Shadow wiped
    // the raid. Two warlocks now share the demon: the first holds the first half of Demon form and stops
    // casting just before the swap; the second keeps Searing Pain going under 115 % of the holder's threat
    // (a ranged pull needs 130 %), so a cast or two after the stop hands him over.
    constexpr uint32_t CHAOS_STACK_MS = 45000;
    constexpr float CHAOS_BASE_DAMAGE = 100.0f;
    constexpr float CHAOS_STACK_DAMAGE = 1675.0f;
    constexpr uint32_t DEMON_SWAP_MS = PHASE_MS / 2;
    constexpr uint32_t SWAP_STOP_LEAD_MS = 2500;   // the holder stops starting Searing Pain this long before
    constexpr float OFF_TURN_THREAT_CAP = 1.15f;
    // Safety hand-off: once the holder's next hit would take 60 % of its health and the other warlock carries
    // at least two stacks fewer, the other warlock takes the turn early (both halves and the whole of Split).
    constexpr float HANDOFF_HP = 0.60f;
    constexpr uint32_t HANDOFF_STACK_GAP = 2;

    inline float ChaosNextHit(uint32_t stacks) { return CHAOS_BASE_DAMAGE + CHAOS_STACK_DAMAGE * float(stacks); }

    inline bool StackHandoff(uint32_t holderStacks, float holderMaxHp, uint32_t otherStacks)
    {
        return holderMaxHp > 0.0f && ChaosNextHit(holderStacks) >= holderMaxHp * HANDOFF_HP &&
            otherStacks + HANDOFF_STACK_GAP <= holderStacks;
    }

    // Whose turn it is. victimSlot: 0 = neither warlock holds him, 1 = the first (lead) warlock, 2 = the partner.
    // Demon form is split by time; Split (the Shadow lives until the humanoid dies) keeps the current holder
    // and hands off by stacks only.
    // Twelfth pass (11:48 pull, Demon form 1): the lead was still leaving the last Whirlwind when Demon form
    // began, the partner took him first at 6 s and then stopped (not its turn) and a healer held him for 5 s.
    // partnerFirst: the partner was the first of the pair to hold him in this Demon form, so the halves swap.
    // Before: (no partnerFirst parameter)
    // bool partner = split ? victimSlot == 2 : sinceDemon + SWAP_STOP_LEAD_MS >= DEMON_SWAP_MS;
    inline bool PartnerTurn(bool split, uint32_t sinceDemon, int victimSlot, uint32_t leadStacks, float leadMaxHp,
        uint32_t partnerStacks, float partnerMaxHp, bool partnerFirst = false)
    {
        bool partner = split ? victimSlot == 2 : (sinceDemon + SWAP_STOP_LEAD_MS >= DEMON_SWAP_MS) != partnerFirst;
        bool const handoff = partner ? StackHandoff(partnerStacks, partnerMaxHp, leadStacks) :
            StackHandoff(leadStacks, leadMaxHp, partnerStacks);
        return handoff ? !partner : partner;
    }

    // Searing Pain for a warlock of the pair. victimSlot: 0 = someone else holds him, 1 = this warlock,
    // 2 = the other warlock. Off its turn a warlock holding him stops (while the turn holder can cast on him),
    // and under the other warlock it stays below 115 % of that warlock's threat.
    inline bool PairCastAllowed(bool myTurn, int victimSlot, bool turnHolderInReach, float own, float other)
    {
        if (myTurn) return true;
        if (!std::isfinite(own) || !std::isfinite(other)) return false;
        if (victimSlot == 1) return !turnHolderInReach;
        if (victimSlot == 2) return own < other * OFF_TURN_THREAT_CAP;
        return true;
    }

    // ---- Whirlwind ranged damage per spell (tenth pass) -------------------------
    // Before: every cast stopped 3.5 s before Whirlwind ended. A spell only has to land before the end wipe:
    // its cast time plus 1 s of travel, at least 1.5 s (instant shots, Arcane Shot, Fire Blast, Earth Shock).
    // Periodic damage stays blocked by IsPeriodicDamage/HumanoidNextWipeMs: no TBC DoT is shorter than the 12 s
    // Whirlwind, and a tick after the wipe hands the boss to its caster (seventh pass).
    constexpr uint32_t WW_DPS_LAND_MS = 1000;
    constexpr uint32_t WW_DPS_MIN_LEFT_MS = 1500;
    inline uint32_t WhirlwindStopMs(uint32_t castMs)
    {
        return std::max(WW_DPS_MIN_LEFT_MS, castMs + WW_DPS_LAND_MS);
    }

    // ---- Pets (tenth pass) --------------------------------------------------------
    // Hunters re-sent their pets with `hunter pet attack` 23 times during Whirlwinds and revived them 9 times
    // in the 10:24 pull. A melee pet attacks the boss only in Humanoid/Split outside Whirlwind and its
    // warning window, above half health, and never with `co +leo pet recall` (pets stay on their owner).
    constexpr float PET_RECALL_HP = 50.0f;
    inline bool PetMayAttackBoss(bool alwaysRecall, bool humanoid, bool whirlwind, bool whirlwindSoon, float petHpPct)
    {
        return !alwaysRecall && humanoid && !whirlwind && !whirlwindSoon && petHpPct >= PET_RECALL_HP;
    }

    // ---- Inner Demons (eleventh pass) ---------------------------------------------
    // Inner Demon 21857: about 10,400 health (class 1 level 70 x 1.4875), runs at normal speed, melees and casts
    // Shadow Bolt 39309 at any range every 8-12.5 s. Only its marked player can hurt it, and if it is alive
    // after 30 s that player gets Consuming Madness. In the 11:43 pull the hunter kited an unslowed demon for
    // 9 s straight (equal run speed: it never gained a yard) and fired about five shots in 30 s.
    // A hunter kites only a slowed demon (Wing Clip / Concussive Shot) inside the dead zone. An unslowed demon
    // is slowed first: Concussive Shot from 5.5 yd, Wing Clip in melee. Without a slow the hunter stands and
    // fights (running cannot gain distance).
    // Before 2026-12-03 (twelfth pass, user: "hunters use melee straight away and raptor strike"):
    // constexpr float DEMON_KITE_RANGE = 8.5f;
    // inline bool HunterDemonKite(float dist, bool slowed)
    // {
    //     return dist < DEMON_KITE_RANGE && slowed;
    // }
    // Twelfth pass: a marked hunter never kites. It switches to its `close` strategy at once and melees the
    // demon (Raptor Strike, Mongoose Bite, melee swings), then goes back to `ranged` when the demon is dead.
    inline bool HunterDemonMelee(bool hunter, bool ownDemon) { return hunter && ownDemon; }

    // A pet sees its owner's demon as hostile (Unit::GetReactionTo uses the controlling player's forced
    // rank), so it can hit it. But npc_inner_demonAI::JustDied removes Insidious Whisper only when the killer
    // is the marked player (or the demon itself): a pet killing blow leaves the whisper to expire into
    // Consuming Madness. Pets help while the demon is above 25 % (about 2,600 health, several pet swings of
    // margin) and are recalled below it, so the owner lands the killing blow.
    constexpr float PET_DEMON_STOP_PCT = 25.0f;
    inline bool PetMayAttackInnerDemon(bool ownersDemon, float demonHpPct)
    {
        return ownersDemon && demonHpPct > PET_DEMON_STOP_PCT;
    }

}}
