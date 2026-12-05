#ifndef PLAYERBOT_CASTER_META_GEM_POLICY_H
#define PLAYERBOT_CASTER_META_GEM_POLICY_H

#include <algorithm>
#include <cstdint>
#include <vector>

namespace ai
{
    struct CasterMetaSocket
    {
        std::uint32_t slot;
        std::uint32_t socket;
        std::uint32_t color;
        std::uint32_t currentColor;
    };

    // TBC socket masks: meta=1, red=2, yellow=4, blue=8.
    // Prefer natural blue sockets, then existing blue hybrids, then red
    // sockets (Glowing still matches red), then yellow. Stable equipment
    // order prevents the supporting gems from moving on each equip event.
    inline std::vector<CasterMetaSocket> SelectCasterMetaSupportSockets(std::vector<CasterMetaSocket> sockets)
    {
        sockets.erase(std::remove_if(sockets.begin(), sockets.end(), [](CasterMetaSocket const& s)
        {
            return !(s.color & (2u | 4u | 8u)) || (s.color & 1u);
        }), sockets.end());
        auto priority = [](CasterMetaSocket const& s)
        {
            if (s.color & 8u) return 0;
            if (s.currentColor & 8u) return 1;
            if (s.color & 2u) return 2;
            return 3;
        };
        std::stable_sort(sockets.begin(), sockets.end(), [&](CasterMetaSocket const& a, CasterMetaSocket const& b)
        {
            return priority(a) < priority(b);
        });
        if (sockets.size() > 2)
            sockets.resize(2);
        return sockets;
    }
}
#endif
