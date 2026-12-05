#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

// Pure Serpentshrine Cavern Tidewalker murloc trash rules (2026-11-29), no server types,
// so contrib/tests/TidewalkerTrashPolicyChecks.cpp can compile and verify them directly.
//
// Verified in tbcmangos (creature_template / creature_ai_scripts / spell_template):
//   21224 Tidewalker Depth-Seer  EventAI: Rejuvenation 38657 (Magic) / Healing Touch 38658
//                                (instant) on hurt friends, Tranquility 38659 at 20% HP.
//                                Mechanic mask: immune to everything but bleed (15) -> no
//                                interrupt, silence or stun. Only killing it fast works.
//   21225 Tidewalker Warrior     Bloodthirst, Uppercut, Frenzy 38664 (Enrage, dispel 9) and
//                                "Reset Threat and Attack New Target" every 7.5-20 s. A loose
//                                warrior killed 6 casters/healers on 2026-11-29 20:16-20:17.
//                                Not immune to fear, snare, polymorph.
//   21226 Tidewalker Shaman      Lightning Shield 39067 (Magic), Chain Lightning, Lightning
//                                Bolt (instant). Interrupt immune.
//   21227 Tidewalker Harpooner   Net (root), Impale (bleed DoT), Throw.
//   21228 Tidewalker Hydromancer Frostbolt 39064 (2 s cast), Frost Shock, Frost Nova.
//                                Interruptible: interrupt (26), silence (9), stun (12).
// All five share HealthMultiplier 25 (same health pool).
namespace ai { namespace TidewalkerTrashPolicy
{
    constexpr std::uint32_t MAP_SERPENTSHRINE = 548;
    constexpr std::uint32_t NPC_DEPTH_SEER = 21224, NPC_WARRIOR = 21225, NPC_SHAMAN = 21226,
        NPC_HARPOONER = 21227, NPC_HYDROMANCER = 21228;

    constexpr std::uint32_t SPELL_REJUVENATION = 38657, SPELL_HEALING_TOUCH = 38658,
        SPELL_TRANQUILITY = 38659, SPELL_FRENZY = 38664, SPELL_LIGHTNING_SHIELD = 39067,
        SPELL_FROSTBOLT = 39064;

    // Claim windows so one bot (not the whole raid) answers each event.
    constexpr std::uint32_t PURGE_CLAIM_MS = 2500;
    constexpr std::uint32_t INTERRUPT_CLAIM_MS = 1500;
    constexpr std::uint32_t TRANQ_CLAIM_MS = 2000;
    constexpr std::uint32_t TAUNT_CLAIM_MS = 3000;
    // A tank only taunts a loose warrior it can reach quickly.
    constexpr float TAUNT_RANGE = 30.0f;

    inline bool IsPackEntry(std::uint32_t entry)
    {
        return entry >= NPC_DEPTH_SEER && entry <= NPC_HYDROMANCER;
    }

    // Buffs worth an offensive dispel (Purge / Dispel Magic / Spellsteal).
    inline bool IsPurgeAura(std::uint32_t spellId)
    {
        return spellId == SPELL_REJUVENATION || spellId == SPELL_LIGHTNING_SHIELD;
    }
    // Rejuvenation (heal) before Lightning Shield (damage reflect).
    inline std::uint8_t PurgeRank(std::uint32_t spellId)
    {
        return spellId == SPELL_REJUVENATION ? 2 : spellId == SPELL_LIGHTNING_SHIELD ? 1 : 0;
    }

    // Casts the raid interrupts (only the Hydromancer can be interrupted).
    inline bool IsInterruptCast(std::uint32_t entry, std::uint32_t spellId)
    {
        return entry == NPC_HYDROMANCER && spellId == SPELL_FROSTBOLT;
    }

    // 2026-11-30: ranged non-damage interrupts (Counterspell, Silence) answer first so an
    // interrupted caster walks into the tank's pack; melee / damaging interrupts (Kick, Pummel,
    // Shield Bash, Earth Shock, Silencing Shot, Hammer of Justice) only once the cast has run this
    // long (Frostbolt 39064 is a 2 s cast).
    constexpr unsigned INTERRUPT_FALLBACK_MS = 700;
    inline bool IsSoftInterrupt(std::string_view name) { return name == "counterspell" || name == "silence"; }
    inline bool InterruptAllowedNow(bool soft, unsigned castElapsedMs) { return soft || castElapsedMs >= INTERRUPT_FALLBACK_MS; }

    struct PackMob
    {
        std::uint64_t guid = 0;
        std::uint32_t entry = 0;
        bool looseOnNonTank = false;  // attacking a group member who is not a tank
        float hpPct = 100.0f;
    };

    // Kill order when no Skull is set: Depth-Seers (healers, Tranquility cannot be
    // interrupted), loose Warriors (they are killing the back line), Hydromancers
    // (Frost Nova + Frostbolt), Shamans, then tanked Warriors and Harpooners.
    inline std::uint8_t KillPriority(PackMob const& m)
    {
        switch (m.entry)
        {
            case NPC_DEPTH_SEER:  return 5;
            case NPC_WARRIOR:     return m.looseOnNonTank ? 4 : 1;
            case NPC_HYDROMANCER: return 3;
            case NPC_SHAMAN:      return 2;
            case NPC_HARPOONER:   return 1;
            default:              return 0;
        }
    }

    inline bool KillBetter(PackMob const& a, PackMob const& b)
    {
        std::uint8_t const pa = KillPriority(a), pb = KillPriority(b);
        if (pa != pb) return pa > pb;
        // 2026-12-03: Depth-Seers in a fixed order by GUID (healing flips their HP%).
        if (a.entry != NPC_DEPTH_SEER && a.hpPct != b.hpPct) return a.hpPct < b.hpPct;
        return a.guid < b.guid;
    }

    inline PackMob const* BestKill(std::vector<PackMob> const& mobs)
    {
        PackMob const* best = nullptr;
        for (PackMob const& m : mobs)
            if (!best || KillBetter(m, *best)) best = &m;
        return best;
    }

    // Claim table entry: free when nobody holds it, the holder asks again, or it expired.
    inline bool ClaimFree(std::uint64_t holder, std::uint32_t untilMs, std::uint64_t self, std::uint32_t nowMs)
    {
        return holder == 0 || holder == self || static_cast<std::int32_t>(untilMs - nowMs) <= 0;
    }
} }
