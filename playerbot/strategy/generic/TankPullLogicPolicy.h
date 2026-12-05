#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

// AiPlayerbot.TankPullLogic (2026-10-16): pure ordering policy used when a real
// player's attack/pull command reaches tank-specialisation bots. Kept free of
// world types so contrib/tests/TankPullLogicPolicyChecks.ps1 can compile it.
namespace ai
{
    namespace TankPullLogicPolicy
    {
        struct Candidate
        {
            bool isAnchor = false;   // The unit the player commanded (selection or RTI target).
            bool isSkull = false;    // Carries the group skull icon.
            bool ccMarked = false;   // Carries a CC raid icon (configured CC icons or a bot's "rti cc").
            bool activeCc = false;   // Already polymorphed/sapped/stunned/etc.
            unsigned claims = 0;     // Other tanks already attacking/pulling it.
            unsigned tieBreak = 0;   // Random value; lowest wins among equals.
        };

        // Order in which a tank should try the candidates; the caller takes the
        // first one that passes its own usability checks. Empty = no free target.
        //  - maintank: skull (when it is in the commanded pack), then the anchor.
        //  - other tanks: never a reserved skull, never a CC-marked/controlled unit.
        //    An unreserved skull nobody holds yet goes first (kill target), then
        //    the least-claimed units in random order, so tanks spread over the pack.
        inline std::vector<std::size_t> Order(std::vector<Candidate> const& candidates, bool selfMaintank, bool skullReserved)
        {
            std::vector<std::size_t> order;
            if (selfMaintank)
            {
                for (std::size_t i = 0; i < candidates.size(); ++i)
                    if (candidates[i].isSkull && !candidates[i].activeCc)
                        order.push_back(i);
                // The explicit anchor stays valid for the maintank even if it carries a CC
                // icon: the player chose it and no skull is available in that pack.
                for (std::size_t i = 0; i < candidates.size(); ++i)
                    if (candidates[i].isAnchor && !candidates[i].isSkull)
                        order.push_back(i);
                return order;
            }

            for (std::size_t i = 0; i < candidates.size(); ++i)
            {
                Candidate const& c = candidates[i];
                if ((c.isSkull && skullReserved) || c.ccMarked || c.activeCc)
                    continue;
                order.push_back(i);
            }

            std::stable_sort(order.begin(), order.end(), [&candidates](std::size_t l, std::size_t r)
            {
                Candidate const& a = candidates[l];
                Candidate const& b = candidates[r];
                bool const aFreeSkull = a.isSkull && a.claims == 0;
                bool const bFreeSkull = b.isSkull && b.claims == 0;
                if (aFreeSkull != bFreeSkull) return aFreeSkull;
                if (a.claims != b.claims) return a.claims < b.claims;
                return a.tieBreak < b.tieBreak;
            });
            return order;
        }
    }
}
