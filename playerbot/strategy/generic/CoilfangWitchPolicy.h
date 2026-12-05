#pragma once
#include <cstdint>

// Pure rules for the Coilfang Fathom-Witch pulls in Serpentshrine Cavern (2026-12-03).
// tbcmangos: 21299 casts Shadow Nova 38627 (instant, 25 yd around herself) from EventAI,
// first 8.2-13.7 s after aggro. Packs hold two witches. Melee DPS stay outside the radius
// until each engaged witch has cast her first nova.
namespace ai { namespace CoilfangWitchPolicy
{
    constexpr std::uint32_t MAP_SERPENTSHRINE = 548;
    constexpr std::uint32_t NPC_FATHOM_WITCH = 21299;
    constexpr std::uint32_t SPELL_SHADOW_NOVA = 38627;

    constexpr float SEARCH_RANGE = 80.0f;
    constexpr float UNSAFE_RANGE = 28.0f;   // 25 yd radius plus a margin
    constexpr float RETREAT_RANGE = 31.0f;
    constexpr std::uint32_t MAX_HOLD_MS = 20000;  // failsafe if a cast is never seen
    constexpr std::uint32_t STALE_MS = 10000;     // unseen this long: a new engagement

    struct WitchState
    {
        std::uint32_t engagedAt = 0, lastSeen = 0;
        bool nova = false;
    };

    // The witch was seen in combat now.
    inline void Observe(WitchState& s, std::uint32_t now)
    {
        if (!s.lastSeen || now - s.lastSeen > STALE_MS)
        {
            s.engagedAt = now;
            s.nova = false;
        }
        s.lastSeen = now;
    }

    inline bool Pending(WitchState const& s, std::uint32_t now)
    {
        return !s.nova && now - s.engagedAt < MAX_HOLD_MS;
    }
} }
