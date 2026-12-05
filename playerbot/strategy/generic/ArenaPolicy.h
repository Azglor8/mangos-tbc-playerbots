#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

// Pure arena (2v2/3v3/5v5) decision rules shared by the arena brain and the
// template-team manager. No game headers: contrib/tests/ArenaPolicyChecks.cpp
// compiles this file on its own. Design and tuning tables:
// Server_Commands/Arena_PvP_Strategy.md.
namespace ai { namespace ArenaPolicy
{
    inline float Clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
    inline float Lerp(float a, float b, float t) { return a + (b - a) * Clamp01(t); }

    // 20 October: opening coordination and escape decisions, independently testable.
    inline bool WaitForSap(bool rogueReady, bool sapDone, bool teamEngaged, bool eligibleTarget, uint32_t elapsedMs)
    {
        return rogueReady && !sapDone && !teamEngaged && eligibleTarget && elapsedMs < 30000;
    }
    // Prefer the teammate making contact; an idle mage must not anchor the healer at the gate.
    inline int OpeningAnchorRank(bool healer, bool engaged, bool moving)
    {
        return (engaged ? 4 : 0) + (healer ? 0 : 2) + (moving ? 1 : 0);
    }
    inline bool OpeningCoverAllowed(float forwardProjection, bool completePath, float endError)
    {
        return forwardProjection >= 0.f && completePath && endError <= 2.f;
    }
    inline bool RogueResetNeeded(float hp, bool recoveryWindow, bool healerAlive)
    {
        return healerAlive && (hp <= 45.f || (recoveryWindow && hp < 70.f));
    }
    inline bool EscapeMovementFirst(uint32_t ageMs, float moved, float selfHp, float otherHp)
    {
        return ageMs < 2000 && moved < 5.f && selfHp >= 30.f && otherHp >= 40.f;
    }
    // Before:
    // inline bool PeelApproachAllowed(float distance, float toHealer, float healerHp, bool doubleMelee)
    // {
    //     return distance > 5.f && distance <= 15.f && toHealer <= 30.f && (doubleMelee || healerHp <= 65.f);
    // }
    // 21 Oct 2026 (Blade's Edge /9): a single melee beating on our healer is peeled too. The partner
    // warrior stayed on the enemy healer 19 y away while Malfurionn fell from 64% to 36%. Hamstring
    // lasts 15 s, so one short walk (25 y) buys the healer a long escape once it is hurt (<= 85%).
    inline bool PeelApproachAllowed(float distance, float toHealer, float healerHp, bool doubleMelee, bool healerInContact = false)
    {
        if (distance <= 5.f || toHealer > 30.f) return false;
        if (distance <= 15.f && (doubleMelee || healerHp <= 65.f)) return true;
        return healerInContact && distance <= 25.f && healerHp <= 85.f;
    }
    // Longest validated path for that walk: the old 12 y, or the straight distance plus a short detour.
    inline float PeelApproachPathYards(float distance)
    {
        return std::min(30.f, std::max(12.f, distance + 6.f));
    }
    inline bool SeekDamageRoute(bool valid, bool firingLane, float hp, bool canMove, float arrivalMs, float distance, bool lastHealer)
    {
        return valid && !firingLane && hp >= 55.f && canMove && arrivalMs > 1800.f && distance <= (lastHealer ? 80.f : 45.f);
    }

    // ---------------------------------------------------------------- skill
    struct SkillConfig
    {
        float base2 = 0.30f, base3 = 0.40f, base5 = 0.50f;
        float ratingFloor = 1200.f, ratingCeiling = 2400.f, ratingGain = 0.55f;
        float skillMin = 0.10f, skillMax = 1.00f;
        uint32_t reactionSlowMs = 1100, reactionFastMs = 200;
    };

    // skill = clamp(base[bracket] + gain * progress(rating), min, max)
    inline float ComputeSkill(SkillConfig const& c, uint32_t teamSize, uint32_t rating)
    {
        float const base = teamSize >= 5 ? c.base5 : (teamSize >= 3 ? c.base3 : c.base2);
        float const span = c.ratingCeiling - c.ratingFloor;
        float const progress = span > 0.f ? Clamp01((float(rating) - c.ratingFloor) / span) : 1.f;
        return std::max(c.skillMin, std::min(c.skillMax, base + c.ratingGain * progress));
    }

    inline float TeamSkill(float scaled, bool humanAlly, float enemyOverride, float allyOverride)
    {
        float const opponent = enemyOverride < 0.f ? scaled : Clamp01(enemyOverride);
        return humanAlly && allyOverride >= 0.f ? Clamp01(allyOverride) : opponent;
    }

    // Estimated time before melee can connect. A ready gap closer defeats a long
    // stationary cast even when ordinary running would take several seconds.
    inline float MeleeArrivalMs(float distance, float speed, uint32_t stoppedMs, bool gapReady)
    {
        float const travel = gapReady ? 150.f + std::max(0.f, distance - 25.f) * 1000.f / std::max(0.1f, speed) :
            std::max(0.f, distance - 5.f) * 1000.f / std::max(0.1f, speed);
        return float(stoppedMs) + travel;
    }
    inline bool SafeControlCast(uint32_t castMs, float arrivalMs)
    {
        return !castMs || float(castMs) + 400.f < arrivalMs;
    }
    inline bool WarriorGapReady(bool combat, bool chargeReady, bool interceptReady, uint32_t rage,
        float distance, bool sight, bool rooted)
    {
        return sight && !rooted && distance >= 8.f && distance <= 25.f &&
            ((!combat && chargeReady) || (interceptReady && rage >= 100));
    }
    inline bool SafeHealerDestination(float distance, bool sight, float hpPct, float currentDistance)
    {
        // Never worsen an already broken leash while trying to escape.
        return sight && distance <= (hpPct < 55.f ? 28.f : 35.f) &&
            (currentDistance <= 35.f || distance < currentDistance);
    }

    // P4: personal healing access is independent of where the enemy kill target stands.
    inline bool DpsHealingLaneNeeded(float hp, float distance, bool sight, bool healerCastingOnMe = false)
    {
        if (healerCastingOnMe && hp < 92.f && (!sight || distance > 35.f)) return true;
        return hp < 85.f && (!sight || distance > (hp < 55.f ? 28.f : 35.f));
    }
    inline bool ArenaMovementStalled(uint32_t elapsedMs, float displacement, float remaining, bool prevented)
    {
        return !prevented && elapsedMs >= 2000 && displacement < 0.75f && remaining > 1.5f;
    }
    inline bool ArenaMovementLaunched(uint32_t previousSpline, uint32_t currentSpline, bool finalized)
    {
        return previousSpline != currentSpline && !finalized;
    }

    inline bool ManaPressureSafe(float lowestHp, float ownMana, float enemyMana, bool safeCast, bool controlled)
    {
        return lowestHp >= 85.f && ownMana >= 35.f && enemyMana >= 10.f && safeCast && !controlled;
    }
    inline bool PurposefulFear(float killHp, float allyHp)
    {
        return killHp <= 60.f || allyHp <= 55.f;
    }
    inline bool DruidHardHealSafe(uint32_t castMs, float meleeDistance, bool safeCast)
    {
        return !castMs || (meleeDistance >= 30.f && safeCast);
    }
    // Before:
    // inline bool RefreshArenaBloom(bool pressured, float hp, uint32_t stacks, uint32_t remainingMs)
    // {
    //     return (pressured || hp < 98.f) && (stacks < 3 || remainingMs <= 2200);
    // }
    // 19 Oct 2026: rolling three stacks on every ally below 98% left the druid at 1-20% mana
    // mid-match. Stack fully only under pressure or real damage, let a stable stack bloom on
    // a lightly injured ally, and keep just one stack below 30% mana unless the ally is in danger.
    inline bool RefreshArenaBloom(bool pressured, float hp, uint32_t stacks, uint32_t remainingMs, float manaPct = 100.f)
    {
        if (!pressured && hp >= 98.f) return false;
        uint32_t want = (pressured || hp < 85.f) ? 3u : (hp < 95.f ? 2u : 1u);
        if (manaPct < 30.f && !(pressured && hp < 70.f)) want = 1u;
        if (stacks < want) return true;
        return remainingMs <= 2200 && (pressured || hp < 92.f);
    }
    // Resto druid melee contact: shift to (Dire) Bear to absorb the hits while HoTs tick and
    // the druid keeps moving. Not while another teammate needs healing now, and not more
    // often than every three seconds (form flicker costs GCDs and mana).
    inline bool DruidBearForContact(float meleeDistance, bool targetedByMelee, bool gapReady,
        float otherAllyHp, uint32_t sinceLastFormMs)
    {
        bool const contact = meleeDistance <= 8.f && targetedByMelee;
        return (contact || (gapReady && targetedByMelee)) && otherAllyHp >= 50.f && sinceLastFormMs >= 3000;
    }
    // A healer breaks line of sight to an enemy caster that is hard-casting at it (Polymorph,
    // Fear, Cyclone or a big nuke), or is merely targeted by casters once below 90% health.
    // Low-skill thresholds still apply to DPS (losHpPct).
    inline bool HealerBreakSight(float hp, bool hardCastAtMe, uint32_t castRemainingMs, float losHpPct)
    {
        if (hardCastAtMe && castRemainingMs >= 700) return true;
        return hp <= std::max(losHpPct, 90.f);
    }
    // Healer control as a setup, not only inside a kill window: a healer CCs the enemy healer
    // while every teammate is healthy; a DPS controls it once the team is engaged on a kill
    // target that is already taking damage and no teammate is in danger.
    inline bool HealerCcSetup(bool selfIsHealer, bool targetIsHealer, float lowestAllyHp, float killTargetHp, bool killTargetEngaged)
    {
        if (!targetIsHealer) return false;
        // Before: if (selfIsHealer) return lowestAllyHp >= 85.f;
        // 19 Oct 2026 (fifth review): the druid kept rolling HoTs on a mage at 77-84% while the
        // paladin stood in Cyclone range (Nagrand match /12). Its HoTs carry a 75% team.
        if (selfIsHealer) return lowestAllyHp >= 75.f;
        return killTargetEngaged && killTargetHp <= 90.f && lowestAllyHp >= 50.f;
    }
    // ------------------------------------------- 19 Oct 2026 (second review)
    // CC window: a controlled melee (>= 1.5 s left) closer than 28 yards is the moment for a
    // healer or caster to gain distance. 28 y is past Charge/Intercept range (25 y).
    inline bool RunDuringControl(float distance, uint32_t controlMs)
    {
        return controlMs >= 1500 && distance < 28.f;
    }
    // Ranged damage while moving or under melee pressure is limited to instants; a cast is
    // started only when it can finish before the nearest melee arrives (SafeControlCast margin).
    inline bool RangedCastAllowed(uint32_t castMs, bool moving, float meleeArrivalMs)
    {
        if (!castMs) return true;
        return !moving && SafeControlCast(castMs, meleeArrivalMs);
    }
    // Anti-tunnel leash, revised: the warrior was pulled back to a kiting healer 17 times in one
    // match while chasing. Do not leash while close to the kill target (12 y) or while the kill
    // target itself is still inside our healer's reach (40 y); leash when the target drags us away.
    inline bool ShouldLeashToward(float leashYards, float distanceToAnchor, float distanceToKillTarget, float killTargetToAnchor)
    {
        if (leashYards <= 0.f || distanceToAnchor <= leashYards) return false;
        if (distanceToKillTarget <= 12.f) return false;
        return killTargetToAnchor > 40.f;
    }
    // Effective team distance to a target for kill scoring: a ready Charge/Intercept/Shadowstep/
    // Feral Charge in range makes a melee "already there" (proximity + gap closers, user request).
    inline float EffectiveReach(float distance, bool gapCloserReady)
    {
        return gapCloserReady && distance >= 8.f && distance <= 25.f ? 5.f : distance;
    }
    // Arms warrior: Mortal Strike on cooldown in PvP. Heroic Strike/Cleave queue only with rage
    // to spare for the next Mortal Strike (30) or when it is far from ready.
    inline bool HeroicStrikeAllowed(uint32_t rage, uint32_t mortalStrikeReadyInMs)
    {
        return rage >= 60 || (mortalStrikeReadyInMs > 3000 && rage >= 30);
    }

    // ------------------------------------------- 19 Oct 2026 (third review)
    // Single-target-limited control (Polymorph, warlock Fear, Hibernate, Banish): a second cast
    // moves it off the first target. The mage Polymorphed the healer for the burst and two
    // seconds later Polymorphed the shaman, freeing the healer. Only moving it from a DPS onto a
    // healer is allowed; a life-saving rescue (ally <= 30%) may still move it.
    inline bool LimitedCcBlocks(bool ownOnOther, bool otherIsHealer, bool newIsHealer, bool rescueAllyHp30)
    {
        if (!ownOnOther || rescueAllyHp30) return false;
        return otherIsHealer || !newIsHealer;
    }
    // While the team is finishing its kill target (<= 50%) and nobody of ours is below 60%, control
    // any off-target enemy (their healer or the DPS peeling for it), from healers too.
    inline bool OffTargetCcDuringKill(float killTargetHp, float lowestAllyHp)
    {
        return killTargetHp <= 50.f && lowestAllyHp >= 60.f;
    }
    // 21 Oct 2026 (Ruins /12): the rogue Blinded its own kill target (warrior 29%) to save itself
    // (46%) with both enemy casters in control; the team then dropped the kill. Breakable or
    // immunity control (Blind/Fear/Poly/Cyclone...) on the kill target only when the ally is much
    // lower than the kill target. Stuns and disarms keep the kill going and are not limited.
    inline bool BreakableCcOnKillTarget(float killTargetHp, float allyHp)
    {
        return allyHp + 25.f <= killTargetHp;
    }
    // 21 Oct 2026 (Nagrand /7): the bot resto walked off its pillar into the open (heal_reach, ally
    // already in sight at 35 y) and stood 7 y from a free mage: Polymorphed. The human resto crossed
    // between pillars only briefly and outside the warlock's reach. Player CC reach by class
    // (mage Polymorph 30 y, warlock Fear 20 y, caster druid Cyclone 20 y); 0 = no ranged hard CC.
    inline float CasterCcReach(uint8_t cls, bool melee)
    {
        switch (cls)
        {
            case 8: return 30.f;           // CLASS_MAGE
            case 9: return 20.f;           // CLASS_WARLOCK
            case 11: return melee ? 0.f : 20.f; // CLASS_DRUID
            default: return 0.f;
        }
    }
    // A healer reposition never steps into a free enemy caster's CC reach and sight from a spot that
    // was not exposed, unless the teammate it goes for is about to die.
    inline bool CasterExposureAllowed(bool exposedThere, bool exposedHere, float allyHp)
    {
        return !exposedThere || exposedHere || allyHp < 35.f;
    }
    // Melee standing inside a rooted enemy melee's reach while hitting someone else steps clear
    // (Nagrand /7: our warrior took 22% from a rooted warrior 4.2 y away for 12 s).
    inline bool StepClearOfRooted(float distanceToRooted, float rootedReach, uint32_t rootedMs, bool rootedIsOwnTarget)
    {
        return !rootedIsOwnTarget && rootedMs >= 2000 && distanceToRooted < rootedReach + 1.f;
    }
    // 21 Oct 2026 (Ruins /8): the human resto, chased by the rogue, looped its pillar back onto its
    // rooted warrior so the rogue followed it into the warrior's swings. Healer escape spots near a
    // free friendly melee score higher; a rooted one cannot come to us, so it scores most.
    inline float FriendlyMeleeKiteBonus(float spotToAlly, bool allyRooted)
    {
        if (spotToAlly > 12.f) return 0.f;
        return (allyRooted ? 14.f : 8.f) * (1.f - std::max(0.f, spotToAlly - 4.f) / 8.f);
    }
    // CC rotation: a target hidden behind a pillar (or a relay pre-position) never blocks a control
    // castable right now on another off-target; only urgent moves (chain finish, stopping a heal on
    // a low ally, Blind finish) keep priority. Ruins /8: the druid chased the pillar-hiding healer
    // at 33-40 y while the free mage stood at 19-23 y.
    inline bool CcMoveYields(bool chainFinish, bool stopHeal, bool blindFinish)
    {
        return !chainFinish && !stopHeal && !blindFinish;
    }
    // Ruins /8 (victim_los + positions): the bot resto stood still for 10 s in contact with a
    // warrior, looping bear (snare_break) -> cancel (snare_reshift) -> bear while Hamstring was
    // reapplied each time; it was idle in an attacker's sight in 16% of combat samples (human
    // 3%). A bear in melee contact keeps the form and runs (cover / friendly melee); it only
    // reshifts to clear a snare once it has opened a gap.
    inline bool DruidSnareReshift(bool inBear, float meleeDistance)
    {
        return !inBear || meleeDistance > 8.f;
    }
    // Rogue Sap at the start: run for the out-of-combat enemy healer anywhere in the first 18 s of
    // stealth (80 y), other out-of-combat enemies only nearby (30 y); never once the opener is old.
    inline float SapApproachRange(bool targetIsHealer, uint32_t stealthAgeMs)
    {
        // Before: if (stealthAgeMs >= 18000) return 0.f;
        // 19 Oct 2026 (fifth review): finish a close approach on the healer (25 y) until 26 s.
        if (stealthAgeMs >= 18000) return targetIsHealer && stealthAgeMs < 26000 ? 25.f : 0.f;
        return targetIsHealer ? 80.f : 30.f;
    }
    // Retreat / lure: a focused damage dealer (attacked by at least one enemy) gives ground toward
    // cover. Casters start at 70% health, melee only at 45% (their damage is the pressure).
    inline bool ShouldRetreat(bool selfIsHealer, int attackers, float hpPct, bool selfIsMelee)
    {
        return !selfIsHealer && attackers >= 1 && hpPct <= (selfIsMelee ? 45.f : 70.f);
    }
    // Score of a retreat spot: own healer sight is required; breaking the enemy healer's sight to the
    // spot (where a chasing melee will stand) is worth most, then cover from enemy casters.
    inline float RetreatSpotScore(bool ownHealerSight, bool enemyHealerSight, bool enemyCasterSight, float length)
    {
        if (!ownHealerSight) return -1000.f;
        return (enemyHealerSight ? 0.f : 20.f) + (enemyCasterSight ? 0.f : 8.f) - length * 0.4f;
    }
    // Resto druid snared or rooted with a melee on it: any shapeshift clears movement impairment in
    // TBC. Travel Form (+40% speed) first, bear otherwise; then run for cover. Not while the other
    // teammate is in danger (< 40%), and not more often than every 1.5 s.
    inline bool DruidSnareBreak(bool snared, float meleeDistance, bool targetedByMelee, float otherAllyHp, uint32_t sinceLastFormMs)
    {
        return snared && meleeDistance <= 15.f && targetedByMelee && otherAllyHp >= 40.f && sinceLastFormMs >= 1500;
    }
    // Resto druid in melee contact: a HoT top-up that is not about to expire yields to movement
    // (match /14: the druid stood still in 240 of 273 samples refreshing instants in the open).
    inline bool DruidContactYield(bool meleeContact, float lowestAllyHp, uint32_t stacks, uint32_t remainingMs)
    {
        return meleeContact && lowestAllyHp >= 50.f && stacks > 0 && remainingMs > 1500;
    }
    // ------------------------------------------- 19 Oct 2026 (fourth review)
    // CC chain finish: an enemy at <= 45% is held by our control (Cyclone/Fear/stun). Put the enemy
    // healer into control so it lands as that control ends: the low target comes back with no heals.
    inline bool HealerCcChain(float heldTargetHp, uint32_t heldRemainingMs, uint32_t ourCastMs)
    {
        return heldTargetHp <= 45.f && heldRemainingMs > 0 && heldRemainingMs <= ourCastMs + 1500;
    }
    // Resto druid: Travel Form as soon as a melee comes for it (5-25 y, not yet in contact), not only
    // after a snare has landed; the teammate must be able to spare a GCD (>= 50%).
    inline bool DruidTravelEarly(float meleeDistance, bool targetedByMelee, float otherAllyHp, uint32_t sinceLastFormMs)
    {
        return targetedByMelee && meleeDistance > 5.f && meleeDistance <= 25.f && otherAllyHp >= 50.f && sinceLastFormMs >= 3000;
    }
    // Melee peel discipline: a melee keeps pressure on its own target; it peels another enemy only
    // within reach (8 y), or runs back (Intercept/Charge) only when the protected ally is very low.
    inline bool MeleePeelAllowed(bool selfIsMelee, bool enemyIsOwnVictim, float distanceToEnemy, float protecteeHp)
    {
        return !selfIsMelee || enemyIsOwnVictim || distanceToEnemy <= 8.f || protecteeHp <= 40.f;
    }
    // Healer escape stays with the team: a spot may be at most 28 y from the team's damage dealers
    // (centroid), or closer than now. Running away from the threat led back into the start room.
    inline bool HealerTeamSpot(float spotToTeam, float currentToTeam)
    {
        return spotToTeam <= 28.f || spotToTeam < currentToTeam;
    }
    // Regroup: a healer more than 32 y from its nearest damage dealer, with nothing on it, walks back.
    inline bool HealerRegroup(float nearestDpsDistance, bool underPressure)
    {
        return !underPressure && nearestDpsDistance > 32.f;
    }

    // Recovery selects the injured ally, independently of the nearest healthy DPS.
    inline bool HealReachNeeded(float hp, float distance, bool sight)
    {
        return hp < 85.f && (distance > 35.f || !sight);
    }
    inline bool HealReachRoute(float distance, float currentDistance, bool sight,
        float hp, bool endpoint)
    {
        // An already broken lane must be allowed to cross a blind pillar leg.
        return endpoint ? sight && distance <= (hp < 55.f ? 28.f : 35.f) :
            distance <= std::max(35.f, currentDistance) + 6.f;
    }

    // ------------------------------------------- 21 Oct 2026 (Blade's Edge human resto review, match /9)
    // A cast-time spell is range-checked again when it completes (Spell::CheckRange): past max range,
    // the 3 y completion tolerance and both bounding radii it fails exactly like a pillar-blocked cast.
    inline bool OutsideCastRange(float distance, float maxRange)
    {
        return maxRange > 0.f && distance >= maxRange + 4.5f;
    }
    // Yards still coverable before an enemy cast at us completes; farther dodge spots arrive too late.
    inline float ControlDodgeReach(float runSpeed, uint32_t remainingMs)
    {
        return runSpeed * float(remainingMs) / 1000.f + 1.5f;
    }
    // A healer dodging Cyclone/Polymorph/Fear gives up a healthy teammate's sight for the rest of the
    // cast: a 1.5 s blind spot costs less than a 6 s control. The bot druid stood still and took
    // Cyclone because the caster stood 8 y from its teammate (no spot hidden from one, seen by other).
    inline bool ControlDodgeKeepsAllySight(float allyHp)
    {
        return allyHp < 50.f;
    }
    // Resto self-peel (the human druid: 13 Cyclones and 8 Entangling Roots on the chasing warrior):
    // control the melee coming for the druid before it connects, while the cast still finishes first.
    inline bool HealerSelfPeel(bool targetedByMelee, float meleeDistance, float otherAllyHp, bool castFinishesFirst)
    {
        return targetedByMelee && meleeDistance >= 7.f && meleeDistance <= 25.f && otherAllyHp >= 45.f && castFinishesFirst;
    }
    // Roots only hold a melee that has not reached the druid yet.
    inline bool SelfPeelRootsUseful(float meleeDistance)
    {
        return meleeDistance >= 10.f;
    }

    // An actual reachable partner slow saves the shared shock cooldown for Earth Shock.
    inline bool FrostShockNeeded(bool alreadySlowed, bool partnerSlowReady, bool urgentRescue)
    {
        return !alreadySlowed && (!partnerSlowReady || urgentRescue);
    }
    inline bool HoldHealerEscape(bool pursued, float distance, bool gapReady, float otherHp, float ownHp, uint32_t ageMs)
    {
        return pursued && (distance <= 18.f || gapReady) && otherHp >= 40.f && (ageMs < 5000 || ownHp >= 55.f);
    }
    inline bool EnterHealerWolf(float otherHp, uint32_t sinceFormMs)
    {
        return otherHp >= 45.f && sinceFormMs >= 3000;
    }
    // Tangential legs can gain cover without gaining straight-line distance. Never run through melee.
    inline bool HealerEscapeStep(float currentSeparation, float nextSeparation, bool hidden, bool nearCover)
    {
        if (nextSeparation >= currentSeparation + 1.f) return true;
        return (hidden || nearCover) && nextSeparation >= std::min(6.f, currentSeparation) &&
            nextSeparation + 1.5f >= currentSeparation;
    }
    inline bool PressNumbersAdvantage(size_t allies, size_t enemies, float hp)
    {
        return enemies > 0 && allies > enemies && hp >= 30.f;
    }

    // Arena air choices are based on living teammates, not whichever queued action runs last.
    inline bool ArenaWindfuryPreferred(bool meleePartner, bool windfuryKnown, bool manualWindfury, bool manualWrath)
    {
        return windfuryKnown && !manualWrath && (manualWindfury || meleePartner);
    }
    inline bool RepentanceTargetAllowed(bool enemyHealer, float threatenedAllyHp, bool ccOnFriendlyHealer, float otherAllyHp)
    {
        return enemyHealer || threatenedAllyHp <= 55.f || (ccOnFriendlyHealer && otherAllyHp <= 55.f);
    }
    inline bool SeekDamageSight(bool targetValid, bool targetSight, float selfHp, bool canMove, float meleeArrivalMs, float targetDistance)
    {
        return targetValid && !targetSight && selfHp >= 55.f && canMove && meleeArrivalMs > 1800.f && targetDistance <= 45.f;
    }
    inline float RangedKiteSightBonus(bool targetCastable, bool healerLocked, float selfHp)
    {
        return targetCastable ? (healerLocked && selfHp >= 55.f ? 24.f : 8.f) : 0.f;
    }

    // ------------------------------------------- 19 Oct 2026 (fifth review)
    // Healer CC relay (Ruins match /10): an enemy healer held by a teammate's control (Polymorph,
    // Fear, ...) is the next lockdown target. With our team healthy and no melee on us, walk into
    // range while that control runs (Prepare), then cast so ours lands as theirs ends (Cast).
    enum class RelayStep : uint8_t { None, Prepare, Cast };
    inline bool CcApproachSpell(bool selfIsHealer, bool isCyclone, float range)
    {
        // Healers never approach for bear/cat stuns; resto's primary ranged control is Cyclone.
        return !selfIsHealer || isCyclone || range >= 15.f;
    }
    inline bool KidneyWorthSpending(int comboPoints, int drLevel, bool emergency)
    {
        if (drLevel >= 2 || comboPoints == 0) return false;
        return emergency || (drLevel == 0 && comboPoints >= 4);
    }
    inline bool RogueRecovering(float hp, bool recoveryWindow)
    {
        return recoveryWindow && hp < 70.f;
    }
    inline RelayStep HealerCcRelay(uint32_t heldByAllyMs, uint32_t ourCastMs, float lowestAllyHp, bool underMeleePressure)
    {
        if (heldByAllyMs == 0 || underMeleePressure || lowestAllyHp < 60.f) return RelayStep::None;
        if (heldByAllyMs <= ourCastMs + 300) return RelayStep::Cast;
        if (heldByAllyMs <= 9000) return RelayStep::Prepare;
        return RelayStep::None;
    }
    // Leash only a damage dealer that needs its healer: hurt, targeted by an enemy other than the
    // one it is chasing, or with its healer under pressure. A healthy rogue chasing the last enemy
    // DPS jittered between leash and chase for 20 s on Blade's Edge (match /9).
    inline bool LeashNeeded(float selfHp, bool targetedByOtherEnemy, bool anchorPressured)
    {
        return selfHp < 70.f || targetedByOtherEnemy || anchorPressured;
    }
    // Enemy totems worth an instant or a swing: Grounding (eats our control), Earthbind while it
    // slows one of us (ally within its 10 y pulse), Tremor when our team relies on Fear.
    inline bool TotemWorthKilling(uint32_t entry, float nearestAllyToTotem, bool teamUsesFear)
    {
        if (entry == 5925) return true;
        if (entry == 2630) return nearestAllyToTotem <= 11.f;
        if (entry == 5913) return teamUsesFear;
        return false;
    }
    // Ranged DPS dodge: a hard cast at us leaves its cast time to step out of sight (Phokion stayed
    // in sight of 29 Frostbolt samples on Ruins). Control casts always; damage casts of 2 s or more
    // when hurt or focused by two enemies.
    inline bool DpsDodgeCast(bool control, uint32_t totalMs, uint32_t remainingMs, float hp, int threatsOnMe)
    {
        if (remainingMs < 600) return false;
        if (control) return true;
        return totalMs >= 2000 && (hp <= 90.f || threatsOnMe >= 2);
    }
    // Rogue finish: Blind the enemy healer (spending the Blind kept for rescues) when the kill target
    // is low, nobody of ours is in danger, and the healer is a short step away (10 y + 5 y walk).
    inline bool RogueBlindHealerFinish(float killTargetHp, float lowestAllyHp, float healerDistance)
    {
        return killTargetHp <= 45.f && lowestAllyHp >= 50.f && healerDistance <= 15.f;
    }

    // Grounding Totem answers a Control cast on an ally (healer first) when the cast cannot be
    // kicked: no interrupt in range/ready. Totem radius is 30 y; keep a margin.
    inline bool GroundingForControl(bool controlCast, float allyDistance, bool interruptAvailable, uint32_t castRemainingMs)
    {
        return controlCast && !interruptAvailable && allyDistance <= 25.f && castRemainingMs >= 300;
    }

    // Nature's Swiftness -> instant Cyclone on the enemy healer to finish a kill when a normal
    // Cyclone cannot finish safely (melee on the druid).
    inline bool SwiftCycloneForKill(float killTargetHp, float lowestAllyHp, bool normalCastSafe)
    {
        return !normalCastSafe && killTargetHp <= 35.f && lowestAllyHp >= 50.f;
    }
    inline bool StealthArenaAction(std::string const& name)
    {
        return name == "arena rogue opener" || name == "attack arena kill target" || name == "arena tactics" ||
            name == "arena trinket" || name == "arena defensive" || name == "arena rescue cc" || name == "arena leash" || name == "arena retreat";
    }
    inline bool ReleaseStalledOpener(uint32_t ageMs, float distance, bool sight, bool engaged = true)
    {
        return engaged && ageMs >= 8000 && distance <= 5.f && sight;
    }
    inline bool RescueNeeded(float hp, bool attacked) { return attacked && hp <= 55.f; }
    inline bool SpendReservedControl(bool reserved, bool rescue) { return !reserved || rescue; }

    // ------------------------------------------- 23 Oct 2026 (Blade's Edge /7 + /8, human resto pillar play)
    // P2: a healthy teammate (>= 90%) needs the healer's range, not its sight. The human resto stood
    // behind one pillar for all of match /8 (never a visible enemy victim) and stepped out only to
    // heal; heal_reach owns that step below 85%.
    inline bool HealerLaneSightNeeded(float allyHp) { return allyHp < 90.f; }
    // P2: pillar home. A healer that two free enemies can see, or one while it stands in the open,
    // moves to a cover spot that fewer of them see (bot resto /8: 16 s in the open at 6213,250).
    inline bool PillarHomeWanted(int seenHere, bool nearCoverHere)
    {
        return seenHere >= 2 || (seenHere >= 1 && !nearCoverHere);
    }
    inline float PillarHomeScore(int seenBy, int casterSight, bool nearCover, float length)
    {
        return (nearCover ? 10.f : 0.f) - 12.f * float(seenBy) - 8.f * float(casterSight) - 0.4f * length;
    }
    // P3: an instant-cast healer (resto druid: Lifebloom, Rejuvenation, Swiftmend) keeps moving while
    // a teammate is in danger and HoTs on the run. /8: Bedaavussi stood at 6198,252 for 10 s, 100% -> 40%,
    // because its mage was at 35% and every escape was gated on the other ally >= 40%.
    inline bool HealerKeepsMoving(bool instantHealer, float otherHp, float ownHp)
    {
        return instantHealer || (otherHp >= 40.f && ownHp >= 30.f);
    }
    // P3/P9: the healer runs to its melee from farther than contact range (the user: "the healer should
    // run to the melee if it is reasonably close"), most to a rooted one standing next to the spot.
    inline float FriendlyMeleeKiteBonusFar(float spotToAlly, float currentToAlly, bool allyRooted)
    {
        if (allyRooted || currentToAlly > 30.f || spotToAlly <= 12.f || spotToAlly > 20.f) return 0.f;
        return 3.f * (20.f - spotToAlly) / 8.f + std::min(6.f, std::max(0.f, currentToAlly - spotToAlly) * 0.5f);
    }
    // P8/P9: peel commitment. /7: Thudio hit Xewun off Malfurionn for 8 s, then went back to the enemy
    // healer 4-20 y away for the last 20 s while the rogue took our healer from 68% to dead. The melee
    // nearest the enemy melee in contact with our healer switches onto it (swings, Hamstring, Disarm,
    // stuns) once the healer is hurt, or at once when it stands next to it, unless our kill is nearly done.
    inline bool PeelCommitNeeded(float healerHp, float pursuerToHealer, float selfToPursuer, float killTargetHp)
    {
        if (pursuerToHealer > 8.f || selfToPursuer > 30.f) return false;
        if (killTargetHp <= 25.f && healerHp >= 50.f) return false;
        return healerHp <= 85.f || selfToPursuer <= 10.f;
    }
    // Stay on the pursuer until the healer is safe: topped up, or the pursuer has left it.
    inline bool PeelCommitHold(float healerHp, float pursuerToHealer)
    {
        return healerHp < 95.f && pursuerToHealer <= 12.f;
    }
    // P16: a ranged DPS plays the pillar (hug) or the depth (out of the enemy healer's sight or > 40 y
    // from it, so the melee chasing it fights unhealed and pulls its healer out of cover), never the
    // halfway house: open ground inside the enemy healer's lane (enemy rogue and mage in /8).
    enum class RangedStance : uint8_t { Hug, Deep, Halfway };
    inline RangedStance ClassifyRangedStance(bool nearCover, bool enemyHealer, bool enemyHealerSight, float enemyHealerDistance)
    {
        if (nearCover) return RangedStance::Hug;
        if (enemyHealer && (!enemyHealerSight || enemyHealerDistance > 40.f)) return RangedStance::Deep;
        return RangedStance::Halfway;
    }
    inline char const* RangedStanceName(RangedStance s)
    {
        return s == RangedStance::Hug ? "hug" : (s == RangedStance::Deep ? "deep" : "halfway");
    }
    // Leave the halfway house only between casts and not more than every 4 s; a focused caster at
    // <= 70% belongs to FindRetreat (P12), contact to the kite.
    inline bool RangedStanceMoveWanted(RangedStance here, float selfHp, uint32_t sinceLastMs)
    {
        return here == RangedStance::Halfway && selfHp > 70.f && sinceLastMs >= 4000;
    }
    // Damage on the kill target is the point of standing anywhere: a firing lane scores most.
    inline float RangedStanceSpotScore(RangedStance s, bool killTargetCastable, int seenBy, float length)
    {
        if (s == RangedStance::Halfway) return -1000.f;
        return (killTargetCastable ? 14.f : 0.f) + (s == RangedStance::Hug ? 4.f : 0.f) - 5.f * float(seenBy) - 0.4f * length;
    }
    // Pets of our team: healed only when no player is in danger (the user, /8).
    inline bool PetHealAllowed(float lowestPlayerHp, bool playerUnderAttack, float petHp)
    {
        return lowestPlayerHp >= 80.f && !playerUnderAttack && petHp < 70.f;
    }
    // Warlock Health Funnel costs the warlock health: out of combat only for a really hurt pet (it
    // channelled at a 95% pet through the whole preparation of /7 and /8), in combat only an emergency
    // the warlock can afford.
    inline bool HealthFunnelWanted(bool inCombat, float petHp, float ownHp)
    {
        return inCombat ? (petHp < 20.f && ownHp >= 50.f) : petHp < 60.f;
    }

    // ------------------------------------------- 23 Oct 2026 (second review: 17927804402387465/7-9)
    // P6/P8: a 1.5 s control cast (Cyclone, Polymorph, Fear) left only the last 350 ms after the
    // anti-juke wait (~70% of the cast); the enemy mage never Counterspelled the human's Cyclones.
    // Control casts may be kicked from 800 ms before they land.
    inline uint32_t InterruptLastChanceMs(bool controlCast) { return controlCast ? 800u : 350u; }
    // P8: a melee guards its healer against a hard-cast control: gap closer (Shadowstep/Intercept)
    // onto the caster while there is time for the kick to follow.
    inline bool GuardHealerGapClose(bool controlOnOurHealer, float distance, uint32_t remainingMs, bool kickReady)
    {
        return controlOnOurHealer && kickReady && distance > 6.f && distance <= 25.f && remainingMs >= 600;
    }
    // P8: a healer hitting someone is not a threat worth a rescue control (/7 19:37:00: the rogue at
    // 49% Blinded the human resto because it was the resto's attack victim, wasting Blind).
    inline bool RescueThreat(bool attackerIsHealer) { return !attackerIsHealer; }
    // P6: a teammate's control on an enemy is about to end and we can follow it: hold a position in
    // range instead of a proactive cover move (/8 19:42:34-38: druid in "arena los" at 24.8 y while
    // the Polymorph on the warrior ran out, no Cyclone followed).
    inline bool RelayHoldsPosition(uint32_t heldByAllyMs, uint32_t ourCastMs)
    {
        return heldByAllyMs > 0 && heldByAllyMs <= ourCastMs + 4000;
    }
    // P3/P2: a pursuer that is still far (gap closer ready) is answered by breaking its sight at the
    // pillar, not by running into open ground (Nagrand /7: kites from Thudio at 21-25 y).
    inline bool FarPursuerSpotAllowed(float pursuerDistance, bool hiddenFromPursuer, bool nearCover)
    {
        return pursuerDistance <= 15.f || hiddenFromPursuer || nearCover;
    }
    // Arms Sunder Armor in arena (the user): keep 5 stacks on cloth/leather targets (armor class
    // 0 cloth, 1 leather) while Mortal Strike is cooling down and rage is left for it.
    // 3 Nov 2026 (user): Sunder is the filler between Mortal Strikes on every armor class, keeping 5 stacks.
    // Before:
    // inline bool SunderWanted(int armorClass, uint32_t stacks, uint32_t remainingMs, uint32_t rage, uint32_t mortalStrikeReadyInMs)
    // {
    //     if (armorClass > 1 || rage < 45 || mortalStrikeReadyInMs < 1500) return false;
    //     return stacks < 5 || remainingMs < 6000;
    // }
    // Now: Sunder costs 15 (13 with Improved Sunder); when Mortal Strike (30) is about to be ready,
    // keep the rage for it, otherwise spend rage >= 15 on the stack.
    inline bool SunderWanted(int armorClass, uint32_t stacks, uint32_t remainingMs, uint32_t rage, uint32_t mortalStrikeReadyInMs)
    {
        (void)armorClass;
        uint32_t const need = mortalStrikeReadyInMs < 1500 ? 45u : 15u;
        if (rage < need) return false;
        return stacks < 5 || remainingMs < 6000;
    }

    // ------------------------------------------- 25 Oct 2026 (Ruins 17929283304905103/6, Nagrand /7)
    // P3: a druid shifts out of caster form before an enemy Mana Burn lands; in cat/bear/travel its
    // power type is not mana and EffectPowerBurn burns nothing (/6: Weezhe 100% -> 14% mana, 11 burns).
    // A dying ally still gets the heal first.
    inline bool DruidManaBurnShift(bool burnAtMe, uint32_t remainingMs, float lowestAllyHp, bool casterForm)
    {
        // Before: waited for <= 2000 ms and required every ally >= 50%, often missing the GCD window.
        return burnAtMe && casterForm && remainingMs >= 150 && lowestAllyHp >= 35.f;
    }
    inline bool ArenaPetRecall(float distance, bool visible, uint32_t hiddenMs, float hp, bool attacked)
    {
        return distance > 35.f || (!visible && hiddenMs >= 800) || (attacked && hp < 45.f && distance > 8.f);
    }
    inline bool ArenaPetRecovered(float distance, bool visible, float hp, bool attacked, uint32_t recallMs)
    {
        return distance <= 8.f && visible && recallMs >= 1500 && (hp >= 65.f || (!attacked && hp >= 35.f));
    }
    // P3: Viper Sting drains a healer for 8 s; the druid cures itself unless an ally is dying.
    inline bool CureViperSting(bool viperOnMe, float lowestAllyHp, bool casterForm)
    {
        return viperOnMe && casterForm && lowestAllyHp >= 35.f;
    }
    // P8: a hunter walks in and drops Freezing Trap at the feet of the melee on its healer once the
    // healer is low; earlier when the other team cannot dispel magic (the trap then holds to the end).
    inline bool HunterTrapRescue(float healerHp, bool enemyCanDispelMagic, float selfHp, float walkYards, int drLevel)
    {
        return healerHp <= (enemyCanDispelMagic ? 50.f : 70.f) && selfHp >= 35.f && walkYards <= 25.f && drLevel < 2;
    }
    constexpr float TRAP_DROP_YARDS = 2.f; // Freezing Trap GO diameter 5 (radius 2.5)
    // P6/P8: Feral Charge (off the GCD, 8-25 y) on an enemy healer's heal on a low target while our team
    // is healthy, when the charge lands before the heal (a caster-form druid first spends the shift GCD).
    inline bool DruidChargeInterrupt(float healTargetHp, float lowestAllyHp, float distance, uint32_t remainingMs,
        bool inBear, uint32_t shiftMs)
    {
        if (healTargetHp > 50.f || lowestAllyHp < 70.f || distance < 8.f || distance > 25.f) return false;
        return remainingMs >= (inBear ? 0u : shiftMs) + 300u;
    }
    // P9: Entangling Roots on an enemy melee its team cannot free (no priest/paladin/felhunter dispel,
    // not a druid/paladin/mage/rogue that frees itself) and that our damage is not hitting (it breaks).
    inline bool RootMeleeWanted(bool dispellable, bool selfFree, bool hitByOurDamage, float distance,
        uint32_t rootRemainingMs, bool castSafe, float lowestAllyHp)
    {
        return !dispellable && !selfFree && !hitByOurDamage && distance <= 30.f && rootRemainingMs <= 500 && castSafe &&
            lowestAllyHp >= 35.f;
    }
    // P2/P4: a healer below 75% mana goes behind a pillar nobody sees to drop combat and drink, while
    // every teammate is >= 85% and nothing is on it.
    inline bool PillarDrinkWanted(float manaPct, float lowestAllyHp, bool pressured)
    {
        return manaPct < 75.f && lowestAllyHp >= 85.f && !pressured;
    }
    // P3 (/7, human rogue Dagger): chased by Vernard it stayed a median 1.5 y from the pillar surface
    // (80% of samples within 8 y) and circled it; the bot resto stayed 8.7 y off it (42%).
    inline float PillarOrbitBonus(float surfaceYards, bool hiddenFromPursuer)
    {
        if (surfaceYards > 3.f) return 0.f;
        return 8.f + (hiddenFromPursuer ? 6.f : 0.f);
    }
    // P14 (/7): both druids kited into Nagrand's boundary rocks (12.66 floor -> 18.6). A route step that
    // climbs steeper than ~45 degrees climbs a wall, not a ramp.
    inline bool WalkableStep(float rise, float run) { return rise <= 0.3f + run; }

    // Everything the bots do differently by skill. Built once per bot per match.
    struct Profile
    {
        float skill = 0.f;
        uint32_t reactionMs = 1000;        // mean reaction to a new opportunity (+-25% jitter)
        float missChance = 0.3f;           // chance to overlook an opportunity entirely
        int interruptMinScore = 0;         // cast importance needed to spend an interrupt
        float jukeWaitMin = 0.f, jukeWaitMax = 0.f; // fraction of a long cast to wait (anti-juke)
        bool saveInterruptForHealer = false;
        bool ccEnabled = false;
        bool ccWindowOnly = false;         // CC the healer only inside a kill window / to stop a heal
        int ccMaxDr = 3;                   // highest diminishing level still worth casting into (3 = immune)
        float defensiveHpPct = 20.f, externalHpPct = 15.f;
        bool trinketEnabled = false, trinketSmart = false;
        bool burstGreedy = true;
        float burstHealthPct = 60.f;
        bool smartTargeting = false;
        bool losEnabled = false;
        float losHpPct = 35.f;
        bool peelEnabled = false;
        float killWindowHealthPct = 55.f;
        float healerCcTeamSafePct = 70.f;
        // AzerothCore patch 0005 ports (18 Oct 2026):
        int tunnelPct = 60;                // per evaluation, keep hitting the current victim after a team swap
        float leashYards = 0.f;            // DPS stay within this of their healer/team (0 = no leash)
    };

    inline Profile MakeProfile(float s, SkillConfig const& c)
    {
        Profile p;
        p.skill = Clamp01(s);
        s = p.skill;
        p.reactionMs = uint32_t(std::lround(Lerp(float(c.reactionSlowMs), float(c.reactionFastMs), s)));
        p.missChance = Lerp(0.30f, 0.03f, s);
        p.interruptMinScore = int(std::lround(Lerp(0.f, 60.f, (s - 0.15f) / 0.70f)));
        if (s >= 0.45f)
        {
            float const t = (s - 0.45f) / 0.50f;
            p.jukeWaitMin = Lerp(0.35f, 0.55f, t);
            p.jukeWaitMax = Lerp(0.60f, 0.85f, t);
        }
        p.saveInterruptForHealer = s >= 0.60f;
        p.ccEnabled = s >= 0.15f;
        p.ccWindowOnly = s >= 0.50f;
        p.ccMaxDr = s >= 0.60f ? 1 : (s >= 0.35f ? 2 : 3);
        p.defensiveHpPct = Lerp(20.f, 38.f, s);
        p.externalHpPct = Lerp(15.f, 35.f, s);
        p.trinketEnabled = s >= 0.25f;
        p.trinketSmart = s >= 0.55f;
        p.burstGreedy = s < 0.30f;
        p.burstHealthPct = Lerp(60.f, 50.f, s);
        p.smartTargeting = s >= 0.35f;
        p.losEnabled = s >= 0.40f;
        p.losHpPct = Lerp(35.f, 60.f, (s - 0.40f) / 0.60f);
        p.peelEnabled = s >= 0.25f;
        p.killWindowHealthPct = Lerp(55.f, 70.f, s);
        p.healerCcTeamSafePct = Lerp(70.f, 60.f, s);
        // AzerothCore 0005 "TunnelPct" bands 60/30/10/0 by sharpness quartile: a lagging bot
        // follows the team's swap after ~1/(1-p) evaluations (geometric decay, not one-shot).
        p.tunnelPct = s < 0.25f ? 60 : (s < 0.50f ? 30 : (s < 0.75f ? 10 : 0));
        // AzerothCore 0005 anti-tunnel leash (30 y from the team), anchored on our healer here.
        p.leashYards = s >= 0.30f ? 30.f : 0.f;
        return p;
    }

    // ------------------------------------------------------- deterministic RNG
    struct Rng
    {
        uint64_t state;
        uint64_t Raw()
        {   // splitmix64: identical inputs give identical rolls on every bot
            uint64_t z = (state += 0x9E3779B97F4A7C15ull);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }
        float Unit() { return float(Raw() >> 40) / float(1ull << 24); } // [0,1)
        uint32_t Range(uint32_t lo, uint32_t hi) { return hi <= lo ? lo : lo + uint32_t(Raw() % (uint64_t(hi - lo) + 1)); }
    };
    inline uint64_t Mix(uint64_t a, uint64_t b) { return Rng{a * 0x100000001B3ull ^ b}.Raw(); }

    // Human-like reaction: the mean for this skill with +-25% jitter.
    inline uint32_t ReactionMs(Profile const& p, uint64_t seed)
    {
        Rng r{seed};
        return uint32_t(float(p.reactionMs) * (0.75f + 0.5f * r.Unit()));
    }
    inline bool Overlooked(Profile const& p, uint64_t seed) { Rng r{seed ^ 0xA5A5A5A5ull}; return r.Unit() < p.missChance; }
    inline float JukeWait(Profile const& p, uint64_t seed)
    {
        if (p.jukeWaitMax <= 0.f) return 0.f;
        Rng r{seed ^ 0x5A5A5A5Aull};
        // Before: return p.jukeWaitMin + (p.jukeWaitMax - p.jukeWaitMin) * r.Unit();
        // Mix early kicks with patient ones. A fixed late window is trivial to bait.
        if (r.Unit() < Lerp(0.45f, 0.30f, p.skill)) return Lerp(0.12f, 0.32f, r.Unit());
        return Lerp(0.38f, 0.72f, r.Unit());
    }

    // ---------------------------------------- AzerothCore patch 0005 ports
    // Target-swap lag: re-rolled per focus evaluation, so a low-skill bot stays on its
    // current victim for a while after the team swaps instead of snapping over instantly.
    inline bool KeepCurrentVictim(Profile const& p, uint64_t seed)
    {
        if (p.tunnelPct <= 0) return false;
        Rng r{seed ^ 0x7E57ull};
        return int(r.Raw() % 100) < p.tunnelPct;
    }
    // Anti-tunnel leash: a DPS more than leashYards from its anchor (our healer, else the
    // team centroid) walks back unless it is already in melee range of the kill target.
    inline bool ShouldLeash(Profile const& p, float distanceToAnchor, bool inMeleeOfTarget)
    {
        return p.leashYards > 0.f && distanceToAnchor > p.leashYards && !inMeleeOfTarget;
    }

    struct TrinketFacts
    {
        uint32_t ccMs = 0;              // loss of control left on the bot
        float hpPct = 100.f;
        bool attacked = false;
        bool selfIsHealer = false;
        float lowestAllyHpPct = 100.f;  // excluding the bot
        bool ourHealerControlled = false;
        float killTargetHpPct = 100.f;  // 100 when none
    };
    // Returns the reason ("" = keep the trinket). Low skill trinkets any long CC; smart bots
    // only when it saves a life, finishes a kill, or breaks a cross-CC on their team (our
    // healer locked down too, AzerothCore 0005 "matters" rule).
    inline char const* TrinketReason(Profile const& p, TrinketFacts const& f)
    {
        if (!p.trinketSmart) return f.ccMs >= 4000 ? "long_cc" : "";
        if (f.hpPct <= 50.f && f.attacked) return "in_danger";
        if (f.selfIsHealer && f.lowestAllyHpPct <= 45.f) return "ally_dying";
        if (!f.selfIsHealer && f.ourHealerControlled && f.ccMs >= 2000) return "cross_cc";
        if (!f.selfIsHealer && f.killTargetHpPct <= 35.f && f.ccMs >= 3000) return "finish_kill";
        return "";
    }

    // ------------------------------------------------------------ interrupts
    // Before: enum class CastKind : uint8_t { Other, Heal, Control, Damage };
    // 17 Nov 2026 (P19, Blade's Edge 17949058018939065/12): a 10 s Redemption was "Other" (score 20) and
    // nobody stopped it. Resurrection casts are their own kind.
    enum class CastKind : uint8_t { Other, Heal, Control, Damage, Resurrect };
    struct CastFacts
    {
        CastKind kind = CastKind::Other;
        bool bigCast = false;          // cast time >= 2 s or channelled
        float targetHpPct = 100.f;     // health of the cast's target (heal or damage)
        bool targetIsOurHealer = false;
        bool casterIsHealer = false;
    };

    // Shared by cast admission and the monitor that runs during the AI cast wait.
    struct CastRisk
    {
        bool casterDps = false, control = false, heal = false, channel = false;
        bool interruptThreat = false, meleeInterrupt = false, urgent = false, fakeEligible = false;
        float selfHp = 100.f, allyHp = 100.f, mana = 100.f;
        uint32_t castMs = 0;
    };
    inline bool CanAffordFake(CastRisk const& f)
    {
        return f.fakeEligible && !f.control && !f.channel && !f.urgent && f.castMs >= 1000 &&
            f.interruptThreat && f.selfHp >= 60.f && f.allyHp >= 55.f && f.mana >= 25.f;
    }
    inline bool ChooseFake(Profile const& p, CastRisk const& f, uint64_t seed, bool coolingDown)
    {
        if (coolingDown || !CanAffordFake(f)) return false;
        Rng r{seed ^ 0xFA4ECA57ull};
        return r.Unit() < Lerp(0.10f, 0.75f, p.skill);
    }
    inline uint32_t FakeStopMs(Profile const& p, uint32_t castMs, uint64_t seed)
    {
        Rng r{seed ^ 0x57A11ull};
        // Low skill tends to stop later; even experts sometimes get kicked first.
        float const fraction = Lerp(0.40f, 0.20f, p.skill) + 0.22f * r.Unit();
        return std::min(castMs > 250 ? castMs - 250 : 0u,
            std::max(200u, uint32_t(float(castMs) * fraction)));
    }
    inline uint32_t FakeCooldownMs(Profile const& p) { return uint32_t(Lerp(8000.f, 4000.f, p.skill)); }
    inline uint32_t InterruptCommitMs(Profile const& p) { return uint32_t(Lerp(180.f, 70.f, p.skill)); }
    inline bool BitesOnFake(Profile const& p, uint64_t seed)
    {
        Rng r{seed ^ 0xB17Eull};
        return r.Unit() < Lerp(0.75f, 0.12f, p.skill);
    }
    // Before: AllowRiskyCast(f, fake, settling) -> !f.casterDps || !f.meleeInterrupt || fake.
    // 6 Nov 2026 (P11, Ruins 17940061533075591/15): with a warrior in contact and Pummel ready, a caster DPS
    // could start a hard cast only as a fake, and every fake was cancelled, so it never committed
    // (Kush: 6 hard casts in a row cancelled 23:43:54-23:44:08) and the warrior just held Pummel.
    // `committed` = the cast that follows unbitten fakes (CommitAfterFake).
    inline bool AllowRiskyCast(CastRisk const& f, bool fake, bool settling, bool committed = false)
    {
        if ((!f.castMs && !f.channel) || f.control) return true;
        // 10 Nov 2026: a healer (!f.casterDps) never hard-casts a long heal (> 1.7 s: Greater Heal, Heal,
        // Lesser Heal, Holy Light, Healing Wave) into a ready melee interrupt unless faking or committed.
        if (!f.casterDps && f.heal && f.meleeInterrupt && f.castMs > 1700 && !fake && !committed) return false;
        if (f.heal && f.urgent) return true;
        if (settling) return false;
        return !f.casterDps || !f.meleeInterrupt || fake || committed;
    }
    // After a fake the interrupter did not bite, the next hard cast goes through: it either lands or
    // burns the kick (Pummel 10 s, Kick 10 s, Counterspell 24 s), which opens free casting. One unbitten
    // fake commits with a skill-scaled chance (45% -> 80%); two in a row always commit.
    inline bool CommitAfterFake(Profile const& p, uint32_t unbittenFakes, uint64_t seed)
    {
        if (unbittenFakes == 0) return false;
        if (unbittenFakes >= 2) return true;
        Rng r{seed ^ 0xC0331Full};
        return r.Unit() < Lerp(0.45f, 0.80f, p.skill);
    }
    constexpr uint32_t FAKE_COMMIT_WINDOW_MS = 3000;   // commit window opened by an unbitten fake
    constexpr uint32_t FAKE_STREAK_RESET_MS = 8000;    // fakes further apart do not form a streak
    // A badly hurt caster does not stand and commit a hard cast into melee; it escapes instead.
    inline bool CommitAllowed(CastRisk const& f) { return !f.channel && f.selfHp >= 45.f; }

    inline int InterruptScore(CastFacts const& f)
    {
        int score = 10;
        switch (f.kind)
        {
            case CastKind::Heal:
                score = f.targetHpPct < 35.f ? 100 : (f.targetHpPct < 55.f ? 85 : (f.targetHpPct < 75.f ? 60 : 40));
                break;
            case CastKind::Control:
                score = f.targetIsOurHealer ? 95 : 80;
                break;
            case CastKind::Damage:
                score = f.bigCast ? (f.targetHpPct < 40.f ? 85 : 50) : (f.targetHpPct < 25.f ? 60 : 25);
                break;
            case CastKind::Resurrect: // P19: a resurrection turns a won fight round; always worth the kick
                score = 100;
                break;
            default:
                break;
        }
        if (f.casterIsHealer) score += 10;
        return std::min(score, 100);
    }

    struct InterruptTiming
    {
        uint32_t seenMs = 0;       // how long this bot has seen the cast
        uint32_t reactionMs = 0;   // this opportunity's rolled reaction
        float progress = 0.f;      // fraction of the cast already done (0 for channels)
        uint32_t remainingMs = 0;  // cast time left (channels: channel time left)
        float jukeWait = 0.f;
        bool channel = false;
        bool control = false;      // 23 Oct 2026: control cast (Cyclone/Polymorph/Fear), longer last chance
        bool urgent = false;       // lethal damage/heal or CC on our healer: react, do not play chicken
    };

    // Healer bots only spend their GCD on an interrupt for critical casts.
    constexpr int HEALER_INTERRUPT_MIN = 80;
    constexpr int SAVE_FOR_HEALER_BELOW = 70;
    constexpr uint32_t LAST_CHANCE_MS = 350;

    inline bool ShouldInterrupt(Profile const& p, int score, InterruptTiming const& t, bool selfIsHealer)
    {
        if (score < p.interruptMinScore) return false;
        if (selfIsHealer && score < HEALER_INTERRUPT_MIN) return false;
        if (t.seenMs < t.reactionMs) return false;
        // Anti-juke: wait into a long cast unless it is about to land.
        // Before: ... && t.remainingMs > LAST_CHANCE_MS) return false;
        if (!t.urgent && !t.channel && t.jukeWait > 0.f && t.progress < t.jukeWait &&
            t.remainingMs > std::max(LAST_CHANCE_MS, InterruptLastChanceMs(t.control))) return false;
        return true;
    }

    // ------------------------------------------------------- crowd control
    struct CcFacts
    {
        bool targetImmune = false;
        uint32_t targetCcRemainingMs = 0;
        int drLevel = 0;              // 0 full, 1 50%, 2 25%, 3 immune
        bool killWindow = false;
        bool healerCastingOnLow = false;
        bool teamSafe = true;         // every teammate above healerCcTeamSafePct
        bool selfIsHealer = false;
        bool setupWindow = false;     // HealerCcSetup: control their healer to start a burst
    };
    inline bool ShouldCrowdControl(Profile const& p, CcFacts const& f)
    {
        if (!p.ccEnabled || f.targetImmune) return false;
        if (f.targetCcRemainingMs > 1000) return false;   // never overwrite a running CC
        if (f.drLevel > p.ccMaxDr) return false;
        if (f.selfIsHealer && !f.teamSafe) return false;
        // Before: if (p.ccWindowOnly) return f.killWindow || f.healerCastingOnLow;
        if (p.ccWindowOnly) return f.killWindow || f.healerCastingOnLow || f.setupWindow;
        return true;
    }
    inline bool KillWindow(Profile const& p, float killTargetHp, bool burstActive)
    {
        return burstActive || killTargetHp <= p.killWindowHealthPct;
    }

    // ------------------------------------------------------------- burst
    // A shared pressure window is distinct from low-health/CC opportunism.
    inline bool CoordinatedBurstReady(size_t damageDealers, size_t readyDamageDealers,
        bool alliesFree, float lowestAllyHp)
    {
        return damageDealers > 0 && readyDamageDealers == damageDealers && alliesFree && lowestAllyHp >= 40.f;
    }
    inline bool BurstContact(bool engaged, bool controlled, bool immune, bool inRange, bool sight, bool resources)
    {
        return engaged && !controlled && !immune && inRange && sight && resources;
    }
    inline bool InfusionCaster(uint8_t cls, bool healer, bool melee)
    {
        // TBC class IDs: priest, mage, warlock, elemental shaman, balance druid.
        return !healer && !melee && (cls == 5 || cls == 8 || cls == 9 || cls == 7 || cls == 11);
    }
    struct BurstFacts
    {
        bool hasKillTarget = false;
        bool targetImmune = false;      // immune to this bot's damage type
        bool teammateBurstAura = false;
        bool coordinatedPressure = false;
        float killTargetHp = 100.f;
        bool enemyHasHealer = true;
        uint32_t enemyHealerCcMs = 0;
    };
    constexpr uint32_t BURST_HEALER_CC_MS = 2500;
    inline bool BurstWindow(Profile const& p, BurstFacts const& f)
    {
        if (!f.hasKillTarget || f.targetImmune) return false;
        if (p.burstGreedy || f.teammateBurstAura) return true;
        // Start our own go after contact instead of waiting for another bot to burst first.
        if (f.coordinatedPressure && f.killTargetHp <= 95.f) return true;
        if (f.killTargetHp <= p.burstHealthPct) return true;
        if (f.enemyHasHealer && f.enemyHealerCcMs >= BURST_HEALER_CC_MS) return true;
        return !f.enemyHasHealer && f.killTargetHp <= 85.f;
    }
    constexpr float HEALER_BOOST_ALLY_HP = 40.f;

    // ------------------------------------------------- kill target / plans
    enum class Plan : uint8_t { TrainDps = 0, KillHealer = 1, Opportunist = 2 };
    inline char const* PlanName(Plan p)
    {
        return p == Plan::TrainDps ? "train_dps" : (p == Plan::KillHealer ? "kill_healer" : "opportunist");
    }

    struct TargetFacts
    {
        bool reserveForPolymorph = false; // mage team controls a dispelling healer, damages DPS
        float hpPct = 100.f;
        bool isHealer = false;
        bool immune = false;           // Divine Shield, Ice Block, Cyclone, Banish ...
        bool immuneToTeam = false;     // BoP vs a melee team, Cloak vs a caster team
        bool defensive = false;        // Evasion, Pain Suppression, Shield Wall, Barkskin ...
        bool ccByUs = false;           // breakable CC from our own team: never break it
        bool theirHealerLocked = false;
        float avgTeamDistance = 0.f;
        float minDpsDistance = 0.f;    // closest non-healer ally distance (0 = unknown)
        float losShare = 1.f;          // fraction of our team with line of sight
        int armor = 0;                 // 0 cloth, 1 leather, 2 mail, 3 plate
        bool breaksOurHealerLane = false; // 10 Nov 2026: chasing this target pulls our hurt/healed DPS out of our healer's sight/range
    };

    constexpr float SWITCH_MARGIN = 15.f, OPPORTUNIST_SWITCH_MARGIN = 8.f;
    constexpr float UNTARGETABLE_SCORE = 10000.f;

    inline float TargetScore(Plan plan, TargetFacts const& t)
    {
        if (t.immune) return UNTARGETABLE_SCORE;
        float s = t.hpPct;
        if (t.reserveForPolymorph) s += 120.f;
        switch (plan)
        {
            case Plan::KillHealer: if (t.isHealer) s -= 40.f; break;
            case Plan::TrainDps: if (t.isHealer) s += 25.f; s += float(t.armor) * 4.f; break;
            case Plan::Opportunist: s *= 1.2f; break;
        }
        if (t.immuneToTeam) s += 300.f;
        if (t.ccByUs) s += 500.f;
        // Before: if (t.defensive) s += 25.f;
        // Increased defensive penalty from 25 -> 45 so DPS actively switch off targets that pop
        // Barkskin, Pain Suppression, Evasion, Shield Wall, Deterrence, etc.
        if (t.defensive) s += 45.f;
        if (t.breaksOurHealerLane) s += 45.f;
        if (t.theirHealerLocked && !t.isHealer) s -= 20.f;
        if (t.avgTeamDistance > 40.f) s += 20.f;
        else if (t.avgTeamDistance > 30.f) s += 8.f;
        // Before: <= 8: -12, <= 15: -6, > 30: +18, > 20: +8.
        // 19 Oct 2026: the warrior ran 30-57 y at a healer (kill_healer) while the enemy DPS stood
        // next to the team. Proximity (with ready gap closers, EffectiveReach) now weighs more.
        if (t.minDpsDistance > 0.f)
        {
            if (t.minDpsDistance <= 8.f) s -= 18.f;
            else if (t.minDpsDistance <= 15.f) s -= 8.f;
            else if (t.minDpsDistance > 30.f) s += 30.f;
            else if (t.minDpsDistance > 20.f) s += 12.f;
        }
        // Before: s += (1.f - Clamp01(t.losShare)) * 15.f;
        s += (1.f - Clamp01(t.losShare)) * 25.f;
        return s;
    }
    inline float SwitchMargin(Plan plan) { return plan == Plan::Opportunist ? OPPORTUNIST_SWITCH_MARGIN : SWITCH_MARGIN; }
    // Keep the team's current target unless the best candidate is clearly better.
    inline bool ShouldSwitch(Plan plan, float currentScore, float bestScore)
    {
        return currentScore >= UNTARGETABLE_SCORE || bestScore + SwitchMargin(plan) < currentScore;
    }

    inline Plan RollPlan(uint64_t seed, float skill, bool enemyHasHealer)
    {
        float train = enemyHasHealer ? Lerp(15.f, 55.f, skill) : 0.f;
        float healer = enemyHasHealer ? Lerp(55.f, 25.f, skill) : 0.f;
        float opportunist = Lerp(30.f, 20.f, skill);
        Rng r{seed};
        float roll = r.Unit() * (train + healer + opportunist);
        if (roll < train) return Plan::TrainDps;
        if (roll < train + healer) return Plan::KillHealer;
        return Plan::Opportunist;
    }
    inline bool RollPatientOpener(uint64_t seed, float skill, Plan plan)
    {
        if (plan != Plan::TrainDps) return false;
        Rng r{seed ^ 0x0BADC0DEull};
        return r.Unit() < Lerp(0.15f, 0.50f, skill);
    }
    inline uint32_t PatientHoldMs(uint64_t seed) { Rng r{seed ^ 0xC0FFEEull}; return r.Range(4000, 10000); }
    constexpr uint32_t REPLAN_AFTER_MS = 45000;

    // 7 Nov 2026: ranged DPS (warlock, mage, caster) and non-stealth healers ran into the middle ahead of their
    // melee and died first. They hold the start side until a friendly melee DPS is in contact, or an enemy
    // comes within reach, or RANGED_HOLD_MAX_MS passes. No living friendly melee DPS -> no hold (nobody to wait for).
    constexpr uint32_t RANGED_HOLD_MAX_MS = 25000;
    constexpr float RANGED_HOLD_ENEMY_RANGE = 34.f;
    inline bool RangedOpenerHold(bool rangedOrHealer, bool stealthClass, bool allyMeleeAlive, bool allyMeleeEngaged,
        uint32_t sinceGatesMs, float nearestEnemy)
    {
        if (!rangedOrHealer || stealthClass || !allyMeleeAlive || allyMeleeEngaged) return false;
        if (sinceGatesMs >= RANGED_HOLD_MAX_MS) return false;
        return nearestEnemy < 0.f || nearestEnemy > RANGED_HOLD_ENEMY_RANGE;
    }

    // ------------------------------------------------------ team claims
    constexpr uint32_t INTERRUPT_CLAIM_MS = 700;
    constexpr uint32_t CC_CLAIM_MS = 3000;
    constexpr uint32_t LOS_HOLD_MS = 3000;
    constexpr uint32_t LOS_EVAL_MS = 1500;
    constexpr float CHASE_MARGIN = 2.f;
    constexpr float HEALER_LEASH = 35.f;

    // --------------------------------------------------- template teams
    enum : uint8_t
    {
        CLS_WARRIOR = 1, CLS_PALADIN = 2, CLS_HUNTER = 3, CLS_ROGUE = 4, CLS_PRIEST = 5,
        CLS_SHAMAN = 7, CLS_MAGE = 8, CLS_WARLOCK = 9, CLS_DRUID = 11
    };
    enum class Faction : uint8_t { Random, Opposite, Same };

    struct SlotSpec
    {
        uint8_t cls = 0;
        int tab = -1;
        std::string talents;           // optional exact Wowhead-style link
    };
    struct TemplateSpec
    {
        int id = 0;
        std::string name;
        uint32_t bracket = 2;
        uint32_t weight = 1;
        uint32_t minRating = 0, maxRating = 0;   // maxRating 0 = no upper limit
        std::vector<SlotSpec> slots;
        float damageBuff = 1.f, healingBuff = 1.f, healthBuff = 1.f;
    };

    // Buff-only multipliers. Never turn bad config into zero damage/healing.
    inline bool ValidCompositionBuff(float value)
    { return std::isfinite(value) && value >= 1.f && value <= 10.f; }

    inline int CompositionBuffPercent(float value)
    { return ValidCompositionBuff(value) ? int(std::lround((double(value) - 1.0) * 100.0)) : 0; }

    inline bool CompositionHealer(uint8_t cls, int tab)
    {
        return (cls == 2 && tab == 0) || (cls == 5 && (tab == 0 || tab == 1)) ||
            ((cls == 7 || cls == 11) && tab == 2);
    }

    inline bool SameComposition(std::vector<SlotSpec> const& expected, std::vector<SlotSpec> const& actual)
    {
        if (expected.size() != actual.size()) return false;
        std::vector<bool> used(actual.size(), false);
        for (SlotSpec const& slot : expected)
        {
            size_t i = 0;
            for (; i < actual.size(); ++i)
                if (!used[i] && slot.cls == actual[i].cls && slot.tab == actual[i].tab) break;
            if (i == actual.size()) return false;
            used[i] = true;
        }
        return true;
    }

    inline std::string Trim(std::string s)
    {
        size_t b = s.find_first_not_of(" \t\r\n");
        size_t e = s.find_last_not_of(" \t\r\n");
        return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
    }
    inline std::string Lower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
        return s;
    }

    inline uint8_t ParseClass(std::string const& raw)
    {
        std::string const s = Lower(Trim(raw));
        if (s == "warrior") return CLS_WARRIOR;
        if (s == "paladin") return CLS_PALADIN;
        if (s == "hunter") return CLS_HUNTER;
        if (s == "rogue") return CLS_ROGUE;
        if (s == "priest") return CLS_PRIEST;
        if (s == "shaman") return CLS_SHAMAN;
        if (s == "mage") return CLS_MAGE;
        if (s == "warlock") return CLS_WARLOCK;
        if (s == "druid") return CLS_DRUID;
        return 0;
    }

    // Talent tree index (0..2) for a class/spec name; -1 when unknown.
    inline int ParseSpec(uint8_t cls, std::string const& raw)
    {
        std::string const s = Lower(Trim(raw));
        if (s == "0" || s == "1" || s == "2") return s[0] - '0';
        if (s == "default")
        {
            switch (cls)
            {
            case CLS_WARRIOR: return 0;
            case CLS_PALADIN: return 0;
            case CLS_HUNTER:  return 0;
            case CLS_ROGUE:   return 2;
            case CLS_PRIEST:  return 0;
            case CLS_SHAMAN:  return 2;
            case CLS_MAGE:    return 2;
            case CLS_WARLOCK: return 1;
            case CLS_DRUID:   return 2;
            default:          return 0;
            }
        }
        struct Name { uint8_t cls; char const* name; int tab; };
        static Name const names[] =
        {
            {CLS_WARRIOR, "arms", 0}, {CLS_WARRIOR, "fury", 1}, {CLS_WARRIOR, "prot", 2}, {CLS_WARRIOR, "protection", 2},
            {CLS_PALADIN, "holy", 0}, {CLS_PALADIN, "prot", 1}, {CLS_PALADIN, "protection", 1}, {CLS_PALADIN, "ret", 2}, {CLS_PALADIN, "retribution", 2},
            {CLS_HUNTER, "bm", 0}, {CLS_HUNTER, "beast", 0}, {CLS_HUNTER, "beastmastery", 0}, {CLS_HUNTER, "mm", 1}, {CLS_HUNTER, "marksmanship", 1}, {CLS_HUNTER, "surv", 2}, {CLS_HUNTER, "survival", 2},
            {CLS_ROGUE, "assa", 0}, {CLS_ROGUE, "assassination", 0}, {CLS_ROGUE, "combat", 1}, {CLS_ROGUE, "sub", 2}, {CLS_ROGUE, "subtlety", 2},
            {CLS_PRIEST, "disc", 0}, {CLS_PRIEST, "discipline", 0}, {CLS_PRIEST, "holy", 1}, {CLS_PRIEST, "shadow", 2},
            {CLS_SHAMAN, "ele", 0}, {CLS_SHAMAN, "elemental", 0}, {CLS_SHAMAN, "enh", 1}, {CLS_SHAMAN, "enhancement", 1}, {CLS_SHAMAN, "resto", 2}, {CLS_SHAMAN, "restoration", 2},
            {CLS_MAGE, "arcane", 0}, {CLS_MAGE, "fire", 1}, {CLS_MAGE, "frost", 2},
            {CLS_WARLOCK, "affli", 0}, {CLS_WARLOCK, "affliction", 0}, {CLS_WARLOCK, "demo", 1}, {CLS_WARLOCK, "demonology", 1}, {CLS_WARLOCK, "pvp dps demo", 1}, {CLS_WARLOCK, "destro", 2}, {CLS_WARLOCK, "destruction", 2},
            {CLS_DRUID, "balance", 0}, {CLS_DRUID, "feral", 1}, {CLS_DRUID, "resto", 2}, {CLS_DRUID, "restoration", 2},
        };
        for (Name const& n : names)
            if (n.cls == cls && s == n.name) return n.tab;
        return -1;
    }

    // "warrior:arms, druid:resto" -> slots. Returns false (and the reason) on
    // the first bad entry; an empty list is an error too.
    inline bool ParseSlots(std::string const& line, std::vector<SlotSpec>& out, std::string* error)
    {
        out.clear();
        size_t start = 0;
        while (start <= line.size())
        {
            size_t comma = line.find(',', start);
            std::string item = Trim(line.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
            start = comma == std::string::npos ? line.size() + 1 : comma + 1;
            if (item.empty()) continue;
            size_t colon = item.find(':');
            SlotSpec slot;
            slot.cls = ParseClass(item.substr(0, colon));
            if (!slot.cls) { if (error) *error = "unknown class '" + item + "'"; return false; }
            if (colon == std::string::npos) { if (error) *error = "missing spec in '" + item + "'"; return false; }
            slot.tab = ParseSpec(slot.cls, item.substr(colon + 1));
            if (slot.tab < 0) { if (error) *error = "unknown spec in '" + item + "'"; return false; }
            out.push_back(slot);
        }
        if (out.empty()) { if (error) *error = "no slots"; return false; }
        return true;
    }

    inline bool TemplateUsable(TemplateSpec const& t, uint32_t bracket, uint32_t rating)
    {
        return t.bracket == bracket && t.weight > 0 && t.slots.size() == bracket &&
            rating >= t.minRating && (!t.maxRating || rating <= t.maxRating);
    }

    // User-facing syntax: Restoration_Druid,Frost_Mage,Subtlety_Rogue.
    inline bool ParseComposition(std::string const& line, uint32_t bracket, std::vector<SlotSpec>& out, std::string* error)
    {
        std::string canonical;
        size_t start = 0;
        while (start <= line.size())
        {
            size_t comma = line.find(',', start);
            std::string item = Trim(line.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
            start = comma == std::string::npos ? line.size() + 1 : comma + 1;
            size_t split = item.rfind('_');
            if (split == std::string::npos || split == 0 || split + 1 == item.size())
            { out.clear(); if (error) *error = "expected Specialisation_Class in '" + item + "'"; return false; }
            if (!canonical.empty()) canonical += ',';
            canonical += item.substr(split + 1) + ':' + item.substr(0, split);
        }
        if (!ParseSlots(canonical, out, error)) { out.clear(); return false; }
        if ((bracket != 2 && bracket != 3 && bracket != 5) || out.size() != bracket)
        { out.clear(); if (error) *error = "composition size does not match bracket"; return false; }
        return true;
    }

    // Weighted pick among usable templates (index into `templates`), -1 if none.
    // `skip` lists template ids that already failed for this request.
    inline int PickTemplate(std::vector<TemplateSpec> const& templates, uint32_t bracket, uint32_t rating,
        uint64_t seed, std::vector<int> const& skip = {})
    {
        uint64_t total = 0;
        for (TemplateSpec const& t : templates)
            if (TemplateUsable(t, bracket, rating) && std::find(skip.begin(), skip.end(), t.id) == skip.end())
                total += t.weight;
        if (!total) return -1;
        Rng r{seed};
        uint64_t roll = r.Raw() % total;
        for (size_t i = 0; i < templates.size(); ++i)
        {
            TemplateSpec const& t = templates[i];
            if (!TemplateUsable(t, bracket, rating) || std::find(skip.begin(), skip.end(), t.id) != skip.end())
                continue;
            if (roll < t.weight) return int(i);
            roll -= t.weight;
        }
        return -1;
    }

    // Bot team rating for a rated template team: the player's rating, jittered.
    inline uint32_t TemplateTeamRating(uint32_t playerRating, uint32_t spread, uint64_t seed)
    {
        if (!spread) return playerRating;
        Rng r{seed};
        int32_t const delta = int32_t(r.Range(0, spread * 2)) - int32_t(spread);
        return uint32_t(std::max<int32_t>(0, int32_t(playerRating) + delta));
    }

    // ------------------------------------------------------- engine cadence
    // 10 Nov 2026 (session 17943394054161432, arenas 8-12): the main engine slept ~1.1 s after every
    // accepted move and the whole 1.5 s global cooldown after a class instant, so bots spent 38-82% of
    // a match unable to decide anything (healers chained 10-18 kite steps without a cast). The sleep
    // after a move or an instant is now a short, configured wait; cast bars and channels keep theirs.
    constexpr uint32_t ENGINE_WAIT_FLOOR_MS = 100;   // AiPlayerbot.ReactDelay
    constexpr uint32_t MOVE_WAIT_LEGACY_MS = 1200;   // the 19 Oct 2026 cap

    // Engine sleep after an accepted arena move that needs `travelMs` to arrive.
    // capMs 0 restores the 1.2 s cap; other values are held to 100-1200 ms.
    inline uint32_t ArenaMoveWaitMs(uint32_t travelMs, uint32_t capMs)
    {
        uint32_t const cap = capMs ? std::max(ENGINE_WAIT_FLOOR_MS, std::min(capMs, MOVE_WAIT_LEGACY_MS)) : MOVE_WAIT_LEGACY_MS;
        return std::min(travelMs, cap);
    }

    // Engine sleep after a class spell was accepted. `spellWaitMs` is the cast time or the global
    // cooldown, whichever is longer. A cast bar or channel keeps it; an instant sleeps capMs so the
    // bot can move and use abilities off the global cooldown. capMs 0 = the whole global cooldown.
    inline uint32_t ArenaInstantWaitMs(uint32_t spellWaitMs, bool castBarOrChannel, uint32_t capMs)
    {
        if (castBarOrChannel || !capMs) return spellWaitMs;
        return std::min(spellWaitMs, std::max(ENGINE_WAIT_FLOOR_MS, capMs));
    }

    // ------------------------------------------------- configuration blocks
    // Loaded by PlayerbotAIConfig::LoadArenaSettings (AiPlayerbot.ArenaBrain.* /
    // AiPlayerbot.ArenaTemplate.*).
    struct BrainConfig
    {
        bool enabled = false, log = false;
        SkillConfig skill;
        uint32_t skirmishRating = 0;   // 0 = the player's team rating for the bracket, else 1500
        float allySkill = -1.f;        // bots on a real player's side; < 0 = same as opponents
        float enemySkill = 1.f;        // all-bot teams: maximum skill; < 0 = rating scaling
        bool interrupts = true, healerCc = true, peels = true, defensives = true, trinket = true;
        bool burstWindows = true, smartTargeting = true, lineOfSight = true, plans = true;
        // 9 Nov 2026: caster ebb/flow around pillars (P17) and raised ground with drop-offs (P18).
        bool pillarDance = true, highGround = true;
        // 10 Nov 2026: engine sleep after an arena move / a class instant (ArenaMoveWaitMs, ArenaInstantWaitMs).
        uint32_t moveWaitMs = 500, instantWaitMs = 300;
    };
    // Opponent gear ladder thresholds (AiPlayerbot.ArenaTemplate.GearRating*, 2026-11-02).
    struct GearTiers
    {
        uint32_t honorRating = 1600;        // lowest rating that gets Honor PvP gear at all
        uint32_t season1Rating = 1800;      // lowest rating that mixes in Season 1 Gladiator gear
        uint32_t fullSeason1Rating = 2000;  // rating that gets the full Season 1 set & weapons
        float midSeason1ShareMin = 0.40f;   // Season 1 share of set/weapon slots at season1Rating
        float midSeason1ShareMax = 0.80f;   // ... at fullSeason1Rating - 1
    };
    struct TemplateConfig
    {
        bool enabled = false;
        std::vector<uint32_t> brackets{2, 3, 5};
        uint32_t minLevel = 70;
        Faction faction = Faction::Random;
        bool rated = true, allowLevelUp = true, allowRespec = true, legacyFallback = true;
        bool season1Gear = true;
        // 2026-11-02: temporary opponent bots, created for one queue and deleted after the match.
        bool temporaryBots = false;
        // 2026-11-02: rating ladder for opponent gear, all thresholds operator-configurable.
        GearTiers gearTiers;
        std::vector<uint32_t> customBrackets;
        uint32_t ratingSpread = 50, queueDelaySec = 5, loginTimeoutSec = 60, maxActive = 4, queueTimeoutSec = 900;
        std::vector<TemplateSpec> templates;
    };
    inline bool BracketAllowed(TemplateConfig const& c, uint32_t bracket)
    {
        return std::find(c.brackets.begin(), c.brackets.end(), bracket) != c.brackets.end();
    }
    // Before (custom compositions suppressed the legacy fill for their bracket):
    // inline bool AllowLegacyFallback(TemplateConfig const& c, uint32_t bracket)
    // {
    //     return c.legacyFallback && std::find(c.customBrackets.begin(), c.customBrackets.end(), bracket) == c.customBrackets.end();
    // }
    // Now: a failed template (custom or numbered) lets the captain-based fill answer the queue.
    inline bool AllowLegacyFallback(TemplateConfig const& c, uint32_t /*bracket*/)
    {
        return c.legacyFallback;
    }

    // ----------------------------------------------------- line of sight
    struct Point { float x = 0.f, y = 0.f; };
    // Rings around `here`, nearest ring first.
    inline std::vector<Point> RingCandidates(Point here, std::vector<float> const& radii, int perRing)
    {
        std::vector<Point> out;
        float const step = 6.2831853f / float(perRing > 0 ? perRing : 1);
        for (float r : radii)
            for (int i = 0; i < perRing; ++i)
                out.push_back({here.x + std::cos(step * float(i)) * r, here.y + std::sin(step * float(i)) * r});
        return out;
    }

    // ------------------------------------------------- rating-scaled gear tiers
    // 2026-11-02: four bands, all thresholds configurable (AiPlayerbot.ArenaTemplate.GearRating*).
    //   PveOnly          < GearRatingHonor  (1600): PvE Dungeon/Karazhan gear only (rare PvP Medallion kept)
    //   HonorOnly        1600..1799: Honor PvP gear, no Season 1
    //   MidHonorAndSeason1  1800..1999: Honor PvP gear + a Season 1 share (0.40 -> 0.80)
    //   HighFullSeason1AndEpicHonor >= 2000: full Season 1 Gladiator set/weapons + Epic Honor accessories
    enum class GearBracket : uint8_t
    {
        PveOnly = 0,
        HonorOnly = 1,
        MidHonorAndSeason1 = 2,
        HighFullSeason1AndEpicHonor = 3
    };

    // GearTiers (thresholds for the bands above) is declared with the configuration blocks.
    // Kept for the pre-2026-11 defaults used by party-roster sync when no config is available.
    constexpr uint32_t GEAR_HONOR_RATING = 1600;
    constexpr uint32_t GEAR_MID_RATING = 1800;
    constexpr uint32_t GEAR_HIGH_RATING = 2000;

    inline GearTiers DefaultGearTiers() { return GearTiers(); }

    inline bool Season1ItemAllowed(uint32_t id, std::string const& name, uint32_t level, bool gladiator, bool medallion)
    {
        return (gladiator && level <= 123 && name.compare(0, 12, "Gladiator's ") == 0) ||
            ((name.compare(0, 10, "General's ") == 0 || name.compare(0, 10, "Marshal's ") == 0) && level >= 100 && level <= 123) ||
            name.compare(0, 17, "Sergeant's Heavy ") == 0 ||
            id == 28244 || id == 28245 || id == 28246 || id == 28247 || id == 28553 || id == 28555 ||
            (medallion && level == 115);
    }

    inline GearBracket ClassifyGearBracket(uint32_t rating, GearTiers const& tiers = DefaultGearTiers())
    {
        if (rating >= tiers.fullSeason1Rating) return GearBracket::HighFullSeason1AndEpicHonor;
        if (rating >= tiers.season1Rating) return GearBracket::MidHonorAndSeason1;
        if (rating >= tiers.honorRating) return GearBracket::HonorOnly;
        return GearBracket::PveOnly;
    }

    // 2026-11-07: low-rating PvE gear scaling. Below the Honor threshold bots used 25-70% Karazhan/T4 raid
    // epics (ilvl up to 125) picked by ilvl-weighted score, i.e. near-BiS for a 1200 team. The item level
    // cap rises with rating: <=1000 -> 70, 1500 -> 115 (heroic blues), flat 115 up to the Honor band.
    // Raid epics (ilvl >= 105) therefore only appear from ~1400 and only in a small share of slots.
    inline uint32_t PveItemLevelCap(uint32_t rating)
    {
        if (rating >= 1500) return 115;
        if (rating <= 1000) return 70;
        return 70 + uint32_t((float(rating - 1000) / 500.f) * 45.f);
    }
    inline float PveRaidEpicShare(uint32_t rating)
    {
        if (rating < 1400) return 0.f;
        return Clamp01(float(rating - 1400) / 200.f) * 0.30f; // 0 at 1400 -> 0.30 at 1600
    }

    // Fraction of set/weapon slots upgraded to Season 1 Gladiator in the mid band
    // (scales midSeason1ShareMin -> midSeason1ShareMax, 0.40 -> 0.80 by default).
    inline float MidBracketSeason1Share(uint32_t rating, GearTiers const& tiers = DefaultGearTiers())
    {
        if (rating < tiers.season1Rating) return 0.f;
        if (rating >= tiers.fullSeason1Rating) return 1.f;
        float const span = float(std::max<uint32_t>(1, tiers.fullSeason1Rating - tiers.season1Rating));
        float const t = Clamp01(float(rating - tiers.season1Rating) / span);
        return Lerp(tiers.midSeason1ShareMin, tiers.midSeason1ShareMax, t);
    }

    // ------------------------------------------- 6 Nov 2026 (Blade's Edge 2v2 review, 17940061533075591/6-8)
    // P10: a personal melee cooldown (Recklessness, Death Wish, Adrenaline Rush...) is spent in contact with
    // its target in sight, never while kited (Uljei: Death Wish at 18.8 y, Recklessness at 12.4 y, no sight).
    inline bool MeleeCooldownInReach(float distance, float meleeReach, bool sight)
    {
        return sight && distance >= 0.f && distance <= meleeReach + 1.f;
    }
    // P14: inside pillar/bridge collision nearly every waist-height ray is blocked within 2.5 y (vmap
    // triangles are double-sided). A corner or a wall blocks at most about half.
    inline bool EmbeddedInGeometry(int blockedRays, int totalRays)
    {
        return totalRays > 0 && blockedRays * 8 >= totalRays * 7;
    }
    // P3 (human rogue vs Arms warrior, /8): the rogue orbited a ~5 y pillar 8.2 y from its centre; the
    // warrior had no sight 46% of the time, median 35-40 degrees apart around the pillar. Spots on the far
    // side of the pillar from the pursuer score up to +10 (0 within 60 degrees, the same side).
    inline float PillarShadowBonus(float separationDeg)
    {
        if (separationDeg <= 60.f) return 0.f;
        return 10.f * std::min(1.f, (separationDeg - 60.f) / 120.f);
    }
    // Signed smallest angle a - b in radians, in (-pi, pi].
    inline float AngleDiff(float a, float b)
    {
        float d = std::fmod(a - b, 6.28318531f);
        if (d > 3.14159265f) d -= 6.28318531f;
        if (d <= -3.14159265f) d += 6.28318531f;
        return d;
    }
    // The rogue reversed direction 37 times in 129 orbit steps: when the pursuer cuts round the pillar
    // ahead of the bot, continuing that way runs into it. True = this step heads round the pillar toward
    // the pursuer's side (within 150 degrees ahead), so the orbit should reverse instead.
    inline bool OrbitHeadsIntoPursuer(float botAngle, float stepAngle, float pursuerAngle)
    {
        float const step = AngleDiff(stepAngle, botAngle), toPursuer = AngleDiff(pursuerAngle, botAngle);
        return std::fabs(step) > 0.05f && std::fabs(toPursuer) < 2.62f && (step > 0.f) == (toPursuer > 0.f);
    }
    // P2: with a stealthed rogue still setting up Sap, a non-rogue healer stays well back: cover spots
    // at least 35 y from every enemy (route 33 y). Kinarin leap-frogged 40 y forward to 6225,271 and was
    // trained at 23:03:47 before his rogue had opened. Other roles keep 20 y (route 18 y).
    inline float StealthOpenerClearance(bool healer, bool route)
    {
        return healer ? (route ? 33.f : 35.f) : (route ? 18.f : 20.f);
    }

    // ---- 7 Nov 2026 review (Arena/Lessons.md L1-L8) ----
    // P14 (Blade's Edge 17940495014351317/7): the resto druid Pakie stood 68 s at z 2.43 while the floor two
    // yards away was z 4.47 (the warrior on it). Waist-height rays pass under the surface, so EmbeddedInGeometry
    // never fired; every navmesh path from below the mesh failed (miss_path=8). A walkable surface 0.6-2.6 y
    // above the feet is a ceiling at head height: no arena has one, the bot is under the floor.
    inline bool BelowFloor(float feetZ, float floorAboveZ)
    {
        float const d = floorAboveZ - feetZ;
        return d >= 0.6f && d <= 2.6f;
    }
    // P3 (L4): every kite candidate failed the path check because the route could not start on the
    // navmesh. Then a straight, walkable leg is taken with a native MovePoint instead of standing still.
    inline bool KiteDirectFallback(int pathFailures, int noPathStarts, bool straightWalkable)
    {
        return pathFailures > 0 && noPathStarts == pathFailures && straightWalkable;
    }
    // P10 (L6, Nagrand 3v3 /9 and every recorded match): the Arena Preparation buff (32727) carries an
    // invisibility aura, so the mount opener's stealth check rejected every bot until the gates opened and
    // melee spent the first 3 s of the match casting a mount. Mount in the preparation phase, leaving the
    // first seconds for buffs/drinking and finishing the 3 s cast before the gates (window <= 20 s left).
    // Prep top-ups must not repeatedly interrupt casts or dismount an opening rider.
    inline bool PrepRestBlocked(bool mountWindow, bool mounted, bool casting, float resourcePct)
    {
        return mountWindow || mounted || casting || resourcePct >= 90.f;
    }
    inline bool PrepMountWindow(int startDelayMs)
    {
        return startDelayMs > 0 && startDelayMs <= 20000;
    }
    // P5/P7 (L7, Nagrand 3v3 /9): Cish (Enhancement) ran its non-combat engine (follow/food/drink) for most of
    // the fight because "has attackers" flickered; the 35% Ret paladin stood 4-8 y away for 20 s. A non-healer
    // with the gates open keeps its combat engine while a living, visible enemy is within 40 y.
    inline bool ArenaHoldCombatState(bool healer, bool gatesOpen, float nearestVisibleEnemyYards)
    {
        return !healer && gatesOpen && nearestVisibleEnemyYards >= 0.f && nearestVisibleEnemyYards <= 40.f;
    }
    // P5/P7 (L8, /9): the Enhancement shaman hard-cast Healing Wave (2.5 s) on the warrior at 44% and 29% while
    // the holy paladin was free and healing, with the Ret paladin at 35-44% in melee reach. A DPS hard-casts a
    // heal only to save a life: ally <= 15% in a kill window (reachable enemy <= 40%), <= 20% while a teammate
    // healer is free (alive, not controlled), <= 50% when no healer can act.
    inline bool DpsHardHealAllowed(float allyHp, bool freeHealer, bool killWindow)
    {
        if (killWindow) return allyHp <= 15.f;
        if (freeHealer) return allyHp <= 20.f;
        return allyHp <= 50.f;
    }
    // Kill window for the rule above: an enemy at or below 40% that this DPS can hit now (melee within 6 y,
    // ranged within 30 y) with sight.
    inline bool DpsKillWindow(float enemyHp, float distance, bool melee, bool sight)
    {
        return sight && enemyHp <= 40.f && distance >= 0.f && distance <= (melee ? 6.f : 30.f);
    }

    // ---- 9 Nov 2026: caster cat and mouse (P17) and high ground (P18) ----
    // Evidence: the user's Affliction warlock Guldanl, session 17942561643281854 /8../19 (10 wins of 12),
    // against the bot warlocks of the same builds (Idonrin /18, Grohluz /13, Gaggetom and Tanzaen 8 Nov).
    // With a free enemy melee within 15 y, the bot warlocks were in that melee's sight in 100% of samples, never
    // broke its sight once and moved in 8-44% of them; the human was seen 59-100%, broke sight up to 8 times a
    // match and moved in about half. He gives ground as the melee closes (ebb), stops as soon as the pillar is
    // between them, and steps back out to cast when the melee turns away (flow).

    // P17 ebb: distance at which a ranged DPS starts giving ground to a free melee. A melee that is not after
    // it is answered at contact (10 y, the old rule for every case). One that targets it is answered at 15 y,
    // and at 20 y while its Charge/Intercept is ready: the pillar must already be between them when it lands.
    // A snared pursuer is outrun anyway, so the caster keeps casting until 10 y.
    inline float RangedEbbStart(bool targetedByMelee, bool gapCloserReady, bool pursuerSnared)
    {
        if (!targetedByMelee || pursuerSnared) return 10.f;
        return gapCloserReady ? 20.f : 15.f;
    }
    // The pillar is already between us and the pursuer still has to come round it (> 12 y): stand and cast
    // instead of running on into the open (/8 t=72-81: Guldanl unseen by all three enemies for 9 s, then out).
    inline bool RangedEbbHold(bool hiddenFromPursuer, float pursuerDistance)
    {
        return hiddenFromPursuer && pursuerDistance > 12.f;
    }
    // A step that puts the pillar between us need not open distance (/8 t=65-67: 8.7-9.6 y from the warrior,
    // unseen); it may close at most 4 y and never ends within 6 y. Any other step opens at least a yard (old rule).
    inline bool RangedEbbStep(float pursuerDistance, float separation, bool hidden)
    {
        if (separation >= pursuerDistance + 1.f) return true;
        return hidden && separation >= 6.f && separation >= pursuerDistance - 4.f;
    }
    // Before: a hidden kite spot was worth 16 to healers and gap/CC runs, 6 to a ranged DPS in contact, so the
    // DPS ran straight away from the melee across open floor. Breaking the pursuer's sight is the point (P17).
    inline float KiteHiddenBonus(bool healer, bool gapOrControlRun)
    {
        return (healer || gapOrControlRun) ? 16.f : 14.f;
    }

    // P17 flow: a ranged DPS with a valid target but no firing lane (no sight, or out of range) steps to a
    // peek spot instead of walking at the target ("reach spell" took the bot casters into the middle).
    inline bool PeekWanted(bool validTarget, bool firingLane, float selfHp, bool canMove, float meleeArrivalMs, float targetDistance)
    {
        return validTarget && !firingLane && selfHp >= 55.f && canMove && meleeArrivalMs > 1800.f && targetDistance <= 60.f;
    }
    // A peek spot has sight of the target. Best: beside cover (one step from hidden), unseen by the nearest
    // free melee, far from it, seen by few other enemies, a short walk, and at range rather than close in.
    inline float PeekSpotScore(bool nearCover, bool hiddenFromMelee, float meleeYards, int seenByOthers, float pathYards, float targetYards)
    {
        return (nearCover ? 10.f : 0.f) + (hiddenFromMelee ? 8.f : 0.f) + 0.5f * std::min(meleeYards, 30.f) -
            3.f * float(seenByOthers) - 0.5f * pathYards + 0.15f * std::min(targetYards, 36.f);
    }

    // P18 high ground (Blade's Edge bridge; any raised walkable surface, found from collision and the navmesh).
    // /17, /18, /19: Guldanl ran up the ramp in the first 5 s and spent 26-43% of each match at z 11-12.5 over
    // a floor at z 1-3; enemy melee stood 4.5-9 y (2D) under him for 25 s without reaching him (/18 t=7-32)
    // and enemies below rarely had sight. Bots spent 1.5% of all Blade's Edge samples up there: every spot
    // finder discarded candidates more than 4 y above or below the bot.
    constexpr float HIGH_GROUND_MIN_RISE = 5.f, HIGH_GROUND_MAX_RISE = 15.f;
    // Standing this far above (or below) a unit puts it a ramp away, whatever the 2D distance says.
    inline bool AboveReach(float selfZ, float otherZ) { return selfZ - otherZ >= HIGH_GROUND_MIN_RISE; }
    inline bool HighGroundSurface(float riseYards)
    {
        return riseYards >= HIGH_GROUND_MIN_RISE && riseYards <= HIGH_GROUND_MAX_RISE;
    }
    // Go up while it is free: healthy, not already up, a free enemy melee exists (height is about melee) and
    // none is within 18 y; evaluated at most every 3 s.
    inline bool HighGroundWanted(bool rangedDps, float selfHp, bool perched, int freeEnemyMelee, float nearestFreeMeleeYards,
        uint32_t sinceLastMs)
    {
        return rangedDps && !perched && selfHp >= 80.f && freeEnemyMelee > 0 && nearestFreeMeleeYards > 18.f && sinceLastMs >= 3000;
    }
    // The spot is worth the walk when the way up from the floor under it is a real detour (>= 15 y of route),
    // our route is at most 70 y, and the nearest free melee cannot get there before us (its route at least as
    // long as ours, plus 5 y).
    inline bool HighGroundRouteAllowed(float routeYards, float climbYards, float meleeRouteYards)
    {
        return routeYards <= 70.f && climbYards >= 15.f && meleeRouteYards >= routeYards + 5.f;
    }
    // Something to shoot at from up there (an enemy within 40 y in 2D, or, at the opening, a spot at least
    // 5 y nearer the enemies than we stand) and healing still in range. Healer sight is restored by the P4
    // lane recovery when the caster gets hurt; the user stood at 100% without healer sight for most of it.
    inline bool HighGroundUseful(float spotEnemyYards2d, float selfEnemyYards2d, bool hasHealer, float healerYards)
    {
        return (spotEnemyYards2d <= 40.f || spotEnemyYards2d <= selfEnemyYards2d - 5.f) && (!hasHealer || healerYards <= 40.f);
    }
    // Best raised spot: enemies about 20 y away in 2D (in range from the edge, not straight underneath where
    // the surface blocks the shot), a short walk, the healer within 30 y.
    inline float HighGroundSpotScore(float enemyYards2d, float straightYards, float healerYards)
    {
        return -std::fabs(std::min(enemyYards2d, 80.f) - 20.f) - 0.25f * straightYards - 0.5f * std::max(0.f, healerYards - 30.f);
    }

    // P18 drop: leaving the high ground by stepping off its edge (/18 t=33, /19 t=47: 11.2 -> 3.0 in one
    // sample) instead of running the whole ramp with the melee behind. 5-13 y down (no fall damage below
    // ~14.5 y), onto open floor, both legs clear of collision, no free melee waiting within 8 y.
    inline bool DropAllowed(float dropYards, bool landingOpen, bool legsClear, float meleeAtLandingYards)
    {
        return dropYards >= HIGH_GROUND_MIN_RISE && dropYards <= 13.f && landingOpen && legsClear && meleeAtLandingYards >= 8.f;
    }
    // A caster drops when a free melee has come up to its level and is close; a melee drops onto a target
    // below whose route is a real detour (>= 12 y longer than the straight line) and that is close in 2D.
    inline bool CasterDropWanted(bool perched, bool pursuerSameLevel, float pursuerDistance)
    {
        return perched && pursuerSameLevel && pursuerDistance <= 14.f;
    }
    inline bool MeleeDropWanted(float targetBelowYards, float distance2d, float routeYards, float straightYards)
    {
        return targetBelowYards >= HIGH_GROUND_MIN_RISE && distance2d <= 16.f && routeYards >= straightYards + 12.f;
    }
    // P4 for a healthy caster: like a healer's healthy anchor (HealerLaneSightNeeded), a DPS at >= 90% needs
    // its healer in range (38 y), not in sight; below that the full lane rule applies (sight, 35/28 y).
    inline bool DpsLaneSightNeeded(float selfHp) { return selfHp < 90.f; }
    inline bool DpsLaneRangeOk(float healerYards) { return healerYards <= 38.f; }
    // Between contact (10 y) and the earlier ebb start, only a step that hides the caster is worth the lost
    // casting time: with no pillar to use it keeps casting until contact, as before.
    inline bool EarlyEbbStepAllowed(float pursuerDistance, bool hidden)
    {
        return pursuerDistance <= 10.f || hidden;
    }
    // A perched caster does not walk down after a target ("reach spell") while it had a firing lane in the
    // last 6 s or arrived less than 6 s ago; after that the height is not paying and it may come down.
    inline bool PerchHoldsReach(uint32_t sinceLaneMs, uint32_t sinceArrivalMs)
    {
        return sinceLaneMs < 6000 || sinceArrivalMs < 6000;
    }
    // A melee chase has "arrived" only on the target's level: 2D reach under a bridge is not contact.
    inline bool ChaseArrived(float distance2d, float heightDifference, float reach)
    {
        return distance2d <= reach && std::fabs(heightDifference) < HIGH_GROUND_MIN_RISE;
    }

    // ---- 10 Nov 2026: mount opener gate, druid travel-form pillar orbit, DPS healer-lane discipline, priest long-heal gate ----
    // Sessions 17943327861265030/8 and 17943332195609615/8-9:
    // 1. Nikanon (Demo Warlock, /8) cast Dreadsteed 3 times after the gates opened because MountOpener still
    //    allowed mounting for 20 s of STATUS_IN_PROGRESS whenever enemies were out of sight behind a pillar,
    //    fighting HoldCombatState's dismount at 40 y. Mounting is strictly for STATUS_WAIT_JOIN (prep countdown).
    inline bool ArenaMountOpenerAllowed(bool waitJoin, int startDelayMs)
    {
        return waitJoin && PrepMountWindow(startDelayMs);
    }
    inline bool ArenaUnmountedCheckMuted(bool inProgress, bool mounted)
    {
        return inProgress && !mounted;
    }

    // 2. Resto druids (Fodral /8, Knumocke /8-/9) stayed in melee range or shifted into Dire Bear instead of
    //    Travel Form (+40% speed), cancelled Travel Form after 0.4-1.0 s for routine Lifebloom refreshes while
    //    the warrior was still in sight at 2-11 y, and picked 0.1-0.7 y zero-distance orbit steps.
    //    When mobile (not rooted) and >= 35% HP, a resto druid pursued by melee within 25 y prefers Travel Form
    //    even in melee contact (<= 8 y) so it can outrun the melee around the pillar; Bear is for immobilized
    //    contact (!canMove) or critical self HP (< 35%).
    inline bool DruidTravelWanted(float meleeDistance, bool targetedByMelee, bool canMove,
        float selfHp, float otherAllyHp, uint32_t sinceLastFormMs, bool inTravel)
    {
        if (!canMove || selfHp < 35.f || otherAllyHp < 40.f) return false;
        if (inTravel) return targetedByMelee && meleeDistance <= 22.f;
        return targetedByMelee && meleeDistance <= 25.f && sinceLastFormMs >= 1500;
    }
    inline bool DruidHoldTravelForm(bool inTravel, bool pursued, float pursuerDistance, bool pursuerInSight,
        bool gapReady, float selfHp, float otherHp, uint32_t formAgeMs)
    {
        if (!inTravel || !pursued || selfHp < 35.f || otherHp < 45.f) return false;
        if (formAgeMs < 3500) return true;
        if (pursuerInSight && pursuerDistance <= 20.f) return true;
        return (pursuerDistance <= 14.f || gapReady) && (formAgeMs < 6000 || otherHp >= 75.f);
    }
    inline bool DruidTravelYieldsToBloom(bool inTravel, bool pursuedByMelee, float pursuerDistance, bool pursuerInSight,
        uint32_t formAgeMs, float movedYards, float allyHp, uint32_t bloomStacks, uint32_t bloomRemainingMs)
    {
        if (!inTravel || !pursuedByMelee) return true;
        if (allyHp < 45.f) return bloomStacks == 0 || bloomRemainingMs <= 2200;
        if (formAgeMs < 2500 || movedYards < 8.f) return false;
        if ((pursuerInSight && pursuerDistance <= 18.f) || pursuerDistance <= 10.f)
            return allyHp < 55.f && (bloomStacks == 0 || bloomRemainingMs <= 1800);
        return allyHp < 80.f && (bloomStacks == 0 || bloomRemainingMs <= 2200);
    }
    inline float KiteStepMinYards(bool inTravelOrWolf, bool inContact)
    {
        return inTravelOrWolf ? 5.5f : (inContact ? 4.0f : 3.5f);
    }
    inline bool KitePillarDirectFallback(int pathFailures, bool straightWalkable)
    {
        return pathFailures > 0 && straightWalkable;
    }

    // 3. DPS (Donso /9, Haalen /8) repeatedly chased Knumocke/Fodral behind the pillar while their own healer
    //    (Keelestra Disc Priest / Joannie Holy Paladin) was mid-cast on them (42 failed heal casts in /9).
    //    Hold the healing lane when our healer is alive and in sight/range, chasing the target would break that
    //    lane, and either our healer is actively casting a heal on us (< 92% HP) or we are hurt (< 75% HP).
    inline bool DpsHoldHealingLane(float selfHpPct, bool healerAlive, bool inHealerSight, float healerDistance,
        bool healerCastingOnMe, bool targetInHealerSight, float targetToHealerDistance, float targetHpPct)
    {
        if (!healerAlive || !inHealerSight || healerDistance > 36.f) return false;
        bool const chaseBreaksLane = !targetInHealerSight || targetToHealerDistance > 34.f || healerDistance > 30.f;
        if (!chaseBreaksLane) return false;
        if (healerCastingOnMe && selfHpPct < 92.f && targetHpPct > 15.f) return true;
        return selfHpPct < 75.f && targetHpPct > 25.f;
    }

    // 4. Discipline Priest Keelestra (/9) hard-cast Greater Heal (25213), Heal (6064), and Lesser Heal (2053)
    //    42 times while human Warrior Rus was in melee range attacking her with interrupt ready.
    //    Any heal > 1700 ms is muted while a melee is on the healer and the cast cannot finish before contact.
    inline bool HealerLongCastMuted(bool meleeOnHealer, uint32_t castMs, bool safeCast)
    {
        return meleeOnHealer && castMs > 1700 && !safeCast;
    }

    // ------------------------------------------- 17 Nov 2026 (session 17949058018939065, /8-/12)
    // P2/P16/P20: the outer ring of an arena is not cover. Bot healers and casters spent 50-100% of the match
    // more than 10 y from any pillar, against the outer wall or on the start ramps (Saleriana /12: 100%;
    // Laehzakul /9: 97%); "near cover" was any collision within 5 y, the wall included. Over the archive human
    // healers were in combat beyond 0.62 of the centre-to-start distance 0-19% of the time, bot healers 24-37%.
    // The arena centre and size come from the map's own start locations (midpoint, half distance); the
    // outer faces of the Nagrand pillars sit at 0.62, the walls at 0.75-0.9, Blade's Edge walls at 0.79+.
    // Ray-based wall tests were tried offline and failed on Blade's Edge (bridge, ramps and rocks block 8-16
    // of 16 rays round the pillars, as many as at the wall).
    constexpr float ARENA_OUTER_RING = 0.68f;
    inline float ArenaRingFraction(float centreDistance, float startHalfDistance)
    {
        return startHalfDistance > 1.f ? centreDistance / startHalfDistance : 0.f;
    }
    inline bool OuterRing(float ringFraction) { return ringFraction >= ARENA_OUTER_RING; }
    // Score cost of a spot toward the edge: nothing inside 0.6, 10 at 0.7, 20 at 0.8, 40 at the start (1.0).
    inline float OuterRingPenalty(float ringFraction)
    {
        return ringFraction <= 0.6f ? 0.f : (ringFraction - 0.6f) * 100.f;
    }
    // A healer at the outer ring goes home to a pillar even when no enemy sees it (it is out of the fight).
    inline bool PillarHomeWanted(int seenHere, bool nearCoverHere, bool outerHere)
    {
        return outerHere || PillarHomeWanted(seenHere, nearCoverHere);
    }
    // Leaving the outer ring for a pillar spot may keep the same exposure; any other home must be seen less.
    inline bool PillarHomeCandidateAllowed(int seen, int seenHere, bool outerHere, bool outerThere)
    {
        if (outerThere) return false;
        if (outerHere) return seen <= std::max(seenHere, 0);
        return seenHere > 0 ? seen < seenHere : seen == 0;
    }
    inline float PillarHomeScore(int seenBy, int casterSight, bool nearCover, float length, float ringFraction)
    {
        return PillarHomeScore(seenBy, casterSight, nearCover, length) - OuterRingPenalty(ringFraction);
    }
    // Cover at the outer ring is no hug: it classifies as the halfway house, so a caster there moves to a pillar.
    inline RangedStance ClassifyRangedStance(bool nearCover, bool outerRing, bool enemyHealer, bool enemyHealerSight,
        float enemyHealerDistance)
    {
        if (outerRing) return RangedStance::Halfway;
        return ClassifyRangedStance(nearCover, enemyHealer, enemyHealerSight, enemyHealerDistance);
    }
    // Healer kite cover bonus (+18) only for pillar cover inside the ring.
    inline float KiteCoverBonus(bool nearCover, bool outerRing) { return nearCover && !outerRing ? 18.f : 0.f; }

    // P19: deny the resurrection. Every DPS that is not finishing a kill answers an enemy resurrection cast:
    // interrupt, then hard control, then damage (pushback), walking into sight/reach first. A healer joins only
    // with no DPS of ours alive. Redemption is 10 s: there is time to walk round a pillar.
    inline bool RezDenialResponder(bool selfHealer, bool dpsAlive, bool inKillWindow)
    {
        if (inKillWindow) return false;
        return !selfHealer || !dpsAlive;
    }
    // Ranged reach used to walk into: spell range minus margin; melee closes to contact.
    inline float RezDenialReach(bool selfMelee) { return selfMelee ? 4.f : 25.f; }

    // P20: a DPS caught in the open by enemy casters while its partner is controlled and its own kill target is
    // healthy (>= 70%: nothing to finish) breaks their sight at a pillar until the partner is free. Blade's Edge
    // /12 t=13-23: human warrior Polymorphed, the Enhancement shaman stood at 6253,269 in sight of the Frost Mage
    // (10.7 y) and Elemental Shaman (19 y), no Grounding Totem, 81% -> dead in 7 s with its target at 92-100%.
    // Two or more casters on it: also at <= 60% whatever the partner does (caster cleave); one caster: only with
    // the partner controlled and at <= 85%.
    inline bool CasterLosRetreatWanted(int castersOnMe, bool partnerControlled, float killTargetHp, float selfHp)
    {
        if (castersOnMe <= 0) return false;
        bool const noPressure = killTargetHp >= 70.f;
        if (castersOnMe >= 2)
            return (partnerControlled && noPressure) || selfHp <= 60.f;
        return partnerControlled && noPressure && selfHp <= 85.f;
    }
    // Hold behind the pillar while the partner's control lasts (1.5-5 s), then the rotation takes over again.
    inline uint32_t CasterLosHoldMs(uint32_t partnerControlMs)
    {
        return std::min<uint32_t>(5000u, std::max<uint32_t>(1500u, partnerControlMs));
    }
    // A shaman under caster fire drops Grounding Totem before it walks (instant, absorbs the next spell).
    inline bool GroundingVsCasters(bool shaman, int castersCastingAtMe, bool groundingActive)
    {
        return shaman && castersCastingAtMe >= 1 && !groundingActive;
    }

    // P2/P16 opening: a healer or ranged DPS does not wait in the start room; it walks to the nearest pillar
    // spot on its side that no enemy sees, inside the ring and within reach of its melee, and waits there.
    // Ends when anyone of ours is in combat (the engage), an enemy is within 30 y, or 25 s after the gates.
    inline bool OpeningPillarWanted(bool rangedOrHealer, bool stealthed, bool inCombat, bool allyInCombat,
        uint32_t sinceGatesMs, float nearestEnemy)
    {
        if (!rangedOrHealer || stealthed || inCombat || allyInCombat || sinceGatesMs >= 25000) return false;
        return nearestEnemy < 0.f || nearestEnemy > 30.f;
    }
    inline float OpeningPillarScore(float length, float toTeamMelee, float ringFraction)
    {
        return -0.5f * length - 0.3f * std::max(0.f, toTeamMelee - 20.f) - OuterRingPenalty(ringFraction);
    }
}}
