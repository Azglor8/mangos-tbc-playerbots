#pragma once
#include <string>

namespace ai
{
    // Pure rules for TankContactFirstMultiplier (checked by contrib/tests/TankContactFirstChecks.ps1).
    namespace TankContactPolicy
    {
        // Form shifts are how a feral tank becomes able to melee at all, and
        // moving in does not need them held back.
        inline bool IsFormShift(std::string const& name)
        {
            return name == "bear form" || name == "dire bear form" || name == "cat form" || name == "caster form" ||
                name.find(" form") != std::string::npos;
        }

        // Actions that stay available while a tank has not made contact yet.
        inline bool IsExemptName(std::string const& name)
        {
            return name == "melee" || name == "tank assist" || name == "select new target" || name == "reach melee" ||
                name.find("charge") != std::string::npos || name.find("intercept") != std::string::npos ||
                IsFormShift(name);
        }

        // Blocking an ability also blocks the "reach target" step the ability
        // would have run first, so a far tank stood still until the 25 s hold
        // expired. Whenever an ability is blocked the multiplier must drive the
        // move into melee itself; throttled while a path is already running.
        inline bool ShouldDriveMove(bool botMoving, unsigned msSinceLastDrive, unsigned throttleMs = 700)
        {
            return !botMoving && msSinceLastDrive >= throttleMs;
        }
    }

    // Pure rule for ThreatMultiplier. ThreatValue::GetTankThreat leaves the bot itself out, so
    // a tank ahead of the other tanks read as "high threat" and lost every threat ability,
    // Growl included (Kazzak 2026-11-01: Jedut held him with my_threat=819, tank_threat=0).
    namespace TankThreatPolicy
    {
        // The cap exists to stop a spare tank pulling the boss off another tank; a tank being
        // hit, or one whose target is not on a tank, always builds threat. So does the main
        // tank: at 14:30 a capped Jedut could not even Growl the boss back from a spare tank.
        inline bool Exempt(bool isTank, bool isVictim, bool victimIsOtherTank, bool isMainTank)
        {
            return isTank && (isVictim || !victimIsOtherTank || isMainTank);
        }
    }

    // Pure rule for the AoE threat cap on heals (CastHealingSpellAction is ACTION_THREAT_AOE).
    // The generic "threat aoe" value reads 100 for any engaged mob the tank has no threat
    // on and for any mob hitting this bot. Adds that fixate random players (Aran's
    // elementals, 2026-11-04: ~130 heals zeroed, three deaths) therefore silenced every
    // healer. Holding a heal can only matter for a mob the tank holds: a mob with no
    // tank threat or already on the healer cannot be "pulled" by healing it through.
    namespace HealThreatPolicy
    {
        inline bool Counts(float tankThreat, bool attackingHealer, bool fleeing)
        {
            return tankThreat > 0.0f && !attackingHealer && !fleeing;
        }
        // Relative threat (0..100) of the healer on one counted mob.
        inline float Ratio(float healerThreat, float tankThreat)
        {
            float const ratio = healerThreat * 100.0f / tankThreat;
            return ratio > 100.0f ? 100.0f : ratio;
        }
        // 2026-11-22 Tempest Keep (Phoenix-Hawk Hatchling packs): the hatchlings sat on a
        // DPS or the off-tank, whose threat was far above the main tank's, yet heals were
        // measured against the tank alone, so the holy paladin lost 51 heals and the
        // shamans 73-85 to a cap they could never break. A heal can only take a mob from
        // whoever holds it, so measure against the larger of the tank's threat and the
        // current victim's (victimThreat < 0: unknown or the healer itself).
        inline float HolderThreat(float tankThreat, float victimThreat)
        {
            return victimThreat > tankThreat ? victimThreat : tankThreat;
        }
        // 2026-11-19 Kargath: once the tank's own threat dropped, the paladin's
        // heal threat sat at 96-100 % of it and every heal on the tank was zeroed
        // for ~10 s until the tank died. Withholding a heal from the tank (or from
        // anyone about to die) cannot protect the healer: when they die the mob
        // turns to the healer anyway. Such heals never wait for the cap.
        static constexpr float EMERGENCY_HEALTH_PCT = 35.0f;
        inline bool Exempt(bool targetIsTank, float targetHealthPct)
        {
            return targetIsTank || (targetHealthPct >= 0.0f && targetHealthPct < EMERGENCY_HEALTH_PCT);
        }
        // 2026-11-20 (Steamvault 19:51, holy paladin): the ordinary heal sort is by absolute
        // missing health, so a tank at 80% outranked a warrior at 20% and a player at 11%
        // (both died). A candidate below the emergency line wins over any candidate that is not.
        inline bool PreferEmergency(float lowestPct, float frontPct)
        {
            return lowestPct >= 0.0f && lowestPct < EMERGENCY_HEALTH_PCT && lowestPct < frontPct;
        }
        // 2026-11-23 (Al'ar 07:48:50-07:49:03): when the dying member IS the front candidate,
        // PreferEmergency is false and the healer rotation still sent every healer but the first
        // to someone else (Hemo topped up 90% casters, Ikpi sat at 5-27% for 13 s and died).
        // Every healer converges on a member below the emergency line, and on a tank under
        // attack below TANK_CONVERGE_PCT; ordinary spreading resumes above that.
        static constexpr float TANK_CONVERGE_PCT = 50.0f;
        inline bool Converge(float healthPct, bool tankUnderAttack)
        {
            return healthPct >= 0.0f && (healthPct < EMERGENCY_HEALTH_PCT || (tankUnderAttack && healthPct < TANK_CONVERGE_PCT));
        }
        // Pets of the group (raids / dungeons, as in arenas): only while no player is hurt
        // (07:48:48 a shaman kept re-selecting a hunter pet while a tank was dying).
        static constexpr float PET_HEAL_PLAYER_MIN = 80.0f;
        inline bool PetHealAllowed(float lowestPlayerPct) { return lowestPlayerPct >= PET_HEAL_PLAYER_MIN; }
    }
}
