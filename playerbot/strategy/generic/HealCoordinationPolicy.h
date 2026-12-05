#pragma once
#include <algorithm>
#include <cstdint>

// Pure rules for multi-healer cast awareness (no game types; unit-tested in
// contrib/tests/HealCoordinationPolicyChecks.cpp).
//
// 7 Nov 2026 Maulgar pull: in 93 of 249 target-seconds with a heal being cast,
// two to four healers were casting on the same target at once (Jedut 19:05:02:
// Greater Heal + Lesser Healing Wave + Regrowth). A healer may start a direct
// heal on a target only when the heals other group members are already casting
// on it do not cover what the target is missing plus the damage expected before
// those heals land. Emergencies and encounter-owned healer assignments are
// never deduplicated.
namespace ai
{
    namespace HealCoordinationPolicy
    {
        struct Settings
        {
            float emergencyPct = 35.f;     // any target below this may be stacked on
            float tankEmergencyPct = 50.f; // tanks below this may be stacked on
            float coverRatio = 1.f;        // incoming must cover need * ratio to be redundant
        };

        // 2026-12-04 (Vashj 08:21 pull review): healers only rescue pets below PET_RAID_HEAL_PCT.
        static constexpr float PET_RAID_HEAL_PCT = 35.f;
        // 2026-12-04 (Vashj 15:53 pull): at 15:55:35 Hemo and Jenusade both started Healing Wave
        // on Ikpi at 100% within 9 ms because expected melee damage > 1 heal. Give one healer first
        // claim on routine tank heals (>= ROUTINE_TANK_SINGLE_HEALER_PCT) when incoming covers
        // current missing HP; below it normal stacking and < tankEmergencyPct emergency override apply.
        static constexpr float ROUTINE_TANK_SINGLE_HEALER_PCT = 75.f;
        static constexpr float HEAVY_HEAL_HIGH_HP_PCT = 80.f;

        struct Target
        {
            float health = 0, maxHealth = 0;
            // Estimated healing of heals other group members are casting on this target.
            float incomingOthers = 0;
            // Damage expected before those heals land (e.g. one melee round).
            float expectedDamage = 0;
            bool tank = false;
            bool pet = false;
            // A boss strategy assigned this healer to this target (dedicated pair,
            // mage tank, cube clicker...). The encounter decides, not this rule.
            bool encounterOwned = false;
        };

        enum class Verdict
        {
            Invalid,
            NoOtherHeal,
            EncounterOwned,
            Emergency,
            StillNeeded,
            Redundant
        };

        inline char const* Name(Verdict v)
        {
            switch (v)
            {
                case Verdict::Invalid: return "invalid";
                case Verdict::NoOtherHeal: return "no_other_heal";
                case Verdict::EncounterOwned: return "encounter_owned";
                case Verdict::Emergency: return "emergency";
                case Verdict::StillNeeded: return "still_needed";
                case Verdict::Redundant: return "redundant";
            }
            return "unknown";
        }

        inline float Need(Target const& t)
        {
            return std::max(0.f, t.maxHealth - t.health) + std::max(0.f, t.expectedDamage);
        }

        inline Verdict Evaluate(Target const& t, Settings const& s)
        {
            if (t.maxHealth <= 0 || t.health <= 0)
                return Verdict::Invalid;
            if (t.incomingOthers <= 0)
                return Verdict::NoOtherHeal;
            if (t.encounterOwned)
                return Verdict::EncounterOwned;
            // 2026-12-04 (Vashj 12:01 pull): one healer covers a critical (< 35%) pet unless
            // in-flight heals fail to lift it back to the rescue floor after expected damage.
            if (t.pet)
            {
                float const rescueFloor = t.maxHealth * (PET_RAID_HEAL_PCT / 100.f);
                float const petNeed = std::max(0.f, rescueFloor - t.health) + std::max(0.f, t.expectedDamage);
                return t.incomingOthers >= petNeed * std::max(0.f, s.coverRatio) ? Verdict::Redundant
                                                                                : Verdict::StillNeeded;
            }
            float pct = t.health * 100.f / t.maxHealth;
            if (pct < s.emergencyPct || (t.tank && pct < s.tankEmergencyPct))
                return Verdict::Emergency;
            if (t.tank && pct >= ROUTINE_TANK_SINGLE_HEALER_PCT)
            {
                float const missing = std::max(0.f, t.maxHealth - t.health);
                return t.incomingOthers >= missing * std::max(0.f, s.coverRatio) ? Verdict::Redundant
                                                                                 : Verdict::StillNeeded;
            }
            return t.incomingOthers >= Need(t) * std::max(0.f, s.coverRatio) ? Verdict::Redundant
                                                                            : Verdict::StillNeeded;
        }

        inline bool Redundant(Target const& t, Settings const& s)
        {
            return Evaluate(t, s) == Verdict::Redundant;
        }

        // 2026-11-23 (Al'ar 07:48:51-07:49:03): a tank at 5-27% under Al'ar's 3.5-4.5k swings got
        // Regrowth and two 3.5 s Healing Touches and died mid-cast. A long cast never starts on a
        // dying player who is being hit while the healer has a faster rescue spell ready for it.
        static constexpr unsigned LONG_CAST_MS = 2800, FAST_CAST_MS = 2000;
        static constexpr float DYING_PCT = 35.f;
        static constexpr unsigned RAID_TRIAGE_MS = 1500;

        inline unsigned CastCoverageWindow(unsigned castMs)
        {
            return std::max(500u, castMs) + 100u;
        }

        static constexpr unsigned STABLE_HOT_WINDOW_MS = 6000;
        static constexpr unsigned LIFEBLOOM_MAX_REMAINING_MS = 7500;

        inline unsigned GuaranteedHotTicks(int remainingMs, unsigned periodMs)
        {
            return remainingMs > 0 && periodMs ? std::min(unsigned(remainingMs), STABLE_HOT_WINDOW_MS) / periodMs : 0;
        }

        inline float EstimateLifebloomBloom(float healingPower, int takenPct = 0)
        {
            float const amount = (600.f + std::max(0.f, healingPower) * 0.343f) * (100.f + float(takenPct)) / 100.f;
            return std::max(0.f, amount);
        }

        inline bool StableRaidCovered(float healthPct, bool underPressure, float maxHealth, float direct, float periodic)
        {
            return healthPct >= 65.f && !underPressure && maxHealth > 0.f &&
                direct + periodic > 0.f && healthPct + (direct + periodic) * 100.f / maxHealth >= 90.f;
        }

        inline bool LandsBefore(unsigned remainingMs, unsigned deadlineMs)
        {
            return !deadlineMs || remainingMs + 100u < deadlineMs;
        }

        inline bool HoldLongCast(unsigned castMs, float targetPct, bool underAttack, bool fasterReady)
        {
            return castMs >= LONG_CAST_MS && targetPct >= 0.f && targetPct < DYING_PCT && underAttack && fasterReady;
        }

        // 2026-12-02 (Hydross 20:22 rotation review): 44-50% of three raid healers' heals came
        // from the "party member almost full health" band (70-90%), two thirds of them on
        // non-tanks nothing was hitting. In raid combat, a non-tank at or above the top-up line
        // with no attacker and no damage-over-time is not healed (direct heal or HoT): it costs
        // mana and adds heal threat, which takes threat-wipe bosses off their tank.
        inline bool IdleTopUp(bool raidCombat, bool tank, bool encounterOwned, float healthPct,
                              bool underPressure, float topUpPct)
        {
            return raidCombat && !tank && !encounterOwned && !underPressure && healthPct >= topUpPct;
        }

        // DPS and tank specs (shadow priest Renew out of Shadowform, moonkin Rejuvenation, ret
        // Flash of Light) heal in raid combat only below the off-heal line while a healer is up.
        inline bool OffHealAllowed(bool raidCombat, bool healerSpec, bool healerAlive, float healthPct,
                                   float offHealPct)
        {
            return !raidCombat || healerSpec || !healerAlive || healthPct < offHealPct;
        }

        // 2026-12-04 (Vashj 08:21 pull review): six of seven healer casts on pets went to pets at
        // 88-94% (Lesser Healing Wave and Rejuvenation on one 88% Ravager within 111 ms), and no
        // Mend Pet ran all fight: it only starts below 40%, so healers kept the pets above it.
        // In raid combat a raid healer rescues a pet only below PET_RAID_HEAL_PCT; above it
        // (and whenever an owner casts Mend Pet / Health Funnel on their own pet) the owner handles it.
        // Chain Heal bounces are not affected.
        inline bool PetHealAllowed(bool raidCombat, float healthPct, bool ownPet = false)
        {
            return ownPet || !raidCombat || healthPct < PET_RAID_HEAL_PCT;
        }

        // 2026-12-04: balance raid healer mana by letting higher-mana idle healers
        // claim the highest-priority wounded targets first (e.g. a full-mana Holy Paladin
        // picks ahead of a 40% mana Priest/Shaman). Bucket by 5% mana steps so tiny
        // regen ticks do not churn order; tie-break deterministically by GUID.
        inline bool HealerActsBefore(float aManaPct, uint64_t aGuid, float bManaPct, uint64_t bGuid)
        {
            int const aBucket = int(std::max(0.f, aManaPct) / 5.f);
            int const bBucket = int(std::max(0.f, bManaPct) / 5.f);
            return aBucket != bBucket ? aBucket > bBucket : aGuid < bGuid;
        }

        inline bool AllowReservedFallback(bool isTank, float healthPct, unsigned attackersCount,
                                          float emergencyPct = 35.f, float tankEmergencyPct = 50.f)
        {
            if (isTank)
                return healthPct < tankEmergencyPct || (attackersCount > 1 && healthPct < ROUTINE_TANK_SINGLE_HEALER_PCT);
            return healthPct < emergencyPct || (attackersCount > 0 && healthPct < 65.f);
        }

        inline bool HeavyHealHighHpBlocked(bool raidCombat, float healthPct, unsigned attackersCount, bool encounterOwned)
        {
            return raidCombat && !encounterOwned && healthPct >= HEAVY_HEAL_HIGH_HP_PCT && attackersCount <= 1;
        }

        // TBC Innervate: 20 s of 5x spirit regen (+400% extra, 100% while casting).
        // Cast once missing mana covers the expected restore so it does not overcap.
        inline bool NeedsInnervate(float currentMana, float maxMana, float regenPerSec, float lowManaPct = 15.f)
        {
            if (maxMana <= 0.f)
                return false;
            float const missing = std::max(0.f, maxMana - std::max(0.f, currentMana));
            float const pct = std::max(0.f, currentMana) * 100.f / maxMana;
            float const expectedRestore = std::min(maxMana * 0.70f, std::max(2000.f, std::max(0.f, regenPerSec) * 4.5f * 20.f));
            return pct < lowManaPct || missing >= expectedRestore;
        }

        // Damage mitigated by TBC level-73 armor DR (cap 75%): capped against raid bosses
        // so ExpectedMeleeDamage reflects mitigated tank hits (~2.5k) rather than raw ~8k.
        inline float MitigateMeleeByArmor(float rawDamage, float targetArmor)
        {
            if (rawDamage <= 0.f)
                return 0.f;
            float const armor = std::max(0.f, targetArmor);
            float const dr = std::min(0.75f, armor / (armor + 10557.5f));
            return rawDamage * (1.f - dr);
        }

        // Average direct heal: base + (dieSides + 1) / 2, plus +healing scaled by
        // the standard cast-time coefficient (castMs / 3500, capped at 1), then the
        // target's healing-taken percent modifier (Mortal Strike = -50).
        inline float EstimateDirectHeal(int basePoints, int dieSides, float healingPower, int castMs,
                                        int takenPct = 0)
        {
            float base = float(basePoints) + 1.f + float(std::max(0, dieSides)) / 2.f;
            float coeff = std::min(1.f, std::max(0, castMs) / 3500.f);
            // Instant direct heals use the 1.5 s global-cooldown coefficient.
            if (castMs <= 0)
                coeff = 1500.f / 3500.f;
            float amount = (base + std::max(0.f, healingPower) * coeff) * (100.f + float(takenPct)) / 100.f;
            return std::max(0.f, amount);
        }
    } // namespace HealCoordinationPolicy
} // namespace ai
