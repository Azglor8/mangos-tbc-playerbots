#pragma once
#include <cstdint>
#include <vector>

// Pure Serpentshrine Cavern (map 548) trash rules, no server types.
//
// Coilfang Shatterer packs (verified in tbcmangos 2026-11-27): a Vashj'ir Honor Guard
// (21218, creature_linking master of both Shatterers) with 2x Coilfang Shatterer
// (21301, 179k HP, MechanicImmuneMask 652427263: CC immune), 2x Coilfang Priestess
// (21220, 143.6k HP, healer, mask 1088 = root/snare only, Polymorph-able) and
// 4x Greyheart Technician (21263, 14k HP, mask 1 = charm only). Nine mobs is above the
// default AiPlayerbot.RaidTrashCc.MaxMobs (8), so the pool used to skip these pulls
// (`skipped_upper_limit`, 2026-11-27 17:06 / 17:08 traces) and the raid AoE'd while
// the Priestesses healed. Rules here: CC still runs for these packs, one Priestess is
// always left free as the kill target, and DPS kill Priestesses first, then the rest.
namespace ai { namespace SerpentshrineTrashPolicy
{
    constexpr std::uint32_t MAP_SERPENTSHRINE = 548;
    constexpr std::uint32_t NPC_VASHJIR_HONOR_GUARD = 21218, NPC_COILFANG_PRIESTESS = 21220,
        NPC_GREYHEART_TECHNICIAN = 21263, NPC_COILFANG_SERPENTGUARD = 21298,
        NPC_COILFANG_FATHOM_WITCH = 21299, NPC_COILFANG_SHATTERER = 21301;

    // Auto-CC upper limit used while a Shatterer pack is engaged (9 mobs + a stray add).
    constexpr std::uint32_t SHATTERER_PACK_MAX_MOBS = 12;

    inline bool IsShattererPackEntry(std::uint32_t entry)
    {
        return entry == NPC_VASHJIR_HONOR_GUARD || entry == NPC_COILFANG_PRIESTESS ||
            entry == NPC_GREYHEART_TECHNICIAN || entry == NPC_COILFANG_SERPENTGUARD ||
            entry == NPC_COILFANG_FATHOM_WITCH || entry == NPC_COILFANG_SHATTERER;
    }

    inline bool IsSingleTargetTrashEntry(std::uint32_t entry)
    {
        return entry == NPC_COILFANG_SERPENTGUARD || entry == NPC_COILFANG_FATHOM_WITCH ||
            entry == NPC_COILFANG_SHATTERER;
    }

    // A pull is a Shatterer pack once any Coilfang Shatterer is engaged.
    inline bool IsShattererPack(std::vector<std::uint32_t> const& entries)
    {
        for (std::uint32_t e : entries)
            if (e == NPC_COILFANG_SHATTERER) return true;
        return false;
    }

    // Pulls containing Shatterers, Fathom-Witches, or Serpentguards focus single-target.
    inline bool IsFocusTrashPack(std::vector<std::uint32_t> const& entries)
    {
        for (std::uint32_t e : entries)
            if (IsSingleTargetTrashEntry(e)) return true;
        return false;
    }

    inline std::uint32_t PackMaxMobs(bool shattererPack, std::uint32_t configured)
    {
        return shattererPack && configured < SHATTERER_PACK_MAX_MOBS ? SHATTERER_PACK_MAX_MOBS : configured;
    }

    // RaidTrashCcPolicy MRV tie-breaker: CC the spare Priestess (healer) before Technicians.
    inline std::uint8_t CcPriority(std::uint32_t entry)
    {
        switch (entry)
        {
            case NPC_COILFANG_PRIESTESS:   return 3;
            case NPC_GREYHEART_TECHNICIAN: return 1;
            default:                       return 0;
        }
    }

    // 2026-12-03: Fathom-Witches die first, one after the other (see KillBetter).
    // DPS kill order inside a Shatterer / Coilfang trash pack: Witches, Priestesses, then
    // Technicians, then CC-immune Coilfang elites (Shatterer / Fathom-Witch /
    // Serpentguard, tied so lowest HP% wins), and the Honor Guard last.
    inline std::uint8_t KillPriority(std::uint32_t entry)
    {
        switch (entry)
        {
            case NPC_COILFANG_FATHOM_WITCH: return 5;
            case NPC_COILFANG_PRIESTESS:    return 4;
            case NPC_GREYHEART_TECHNICIAN:  return 3;
            case NPC_COILFANG_SHATTERER:
            // Before 2026-12-03 the Fathom-Witch was tied here: case NPC_COILFANG_FATHOM_WITCH:
            case NPC_COILFANG_SERPENTGUARD: return 2;
            case NPC_VASHJIR_HONOR_GUARD:   return 1;
            default:                        return 0;
        }
    }

    struct PackMob
    {
        std::uint64_t guid = 0;
        std::uint32_t entry = 0;
        bool controlled = false; // under active crowd control
        float hpPct = 100.0f;
    };

    // Better kill target: higher KillPriority, then not controlled, then lower HP%, then GUID.
    inline bool KillBetter(PackMob const& a, PackMob const& b)
    {
        std::uint8_t const pa = KillPriority(a.entry), pb = KillPriority(b.entry);
        if (pa != pb) return pa > pb;
        if (a.controlled != b.controlled) return !a.controlled;
        // Witches: a fixed order by GUID, so the raid does not swap between the two on HP.
        if (a.entry != NPC_COILFANG_FATHOM_WITCH && a.hpPct != b.hpPct) return a.hpPct < b.hpPct;
        return a.guid < b.guid;
    }

    // The Priestess the raid is killing; the CC pool must never control it. An
    // uncontrolled Priestess is preferred; once only controlled ones are left the
    // lowest-HP one is released into the kill so Priestesses still die first.
    inline std::uint64_t FocusPriestess(std::vector<PackMob> const& mobs)
    {
        PackMob const* best = nullptr;
        for (PackMob const& m : mobs)
        {
            if (m.entry != NPC_COILFANG_PRIESTESS) continue;
            if (!best || KillBetter(m, *best)) best = &m;
        }
        return best ? best->guid : 0;
    }
} }
