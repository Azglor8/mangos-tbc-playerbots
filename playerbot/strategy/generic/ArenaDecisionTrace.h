#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>
#include <string>
#include <unordered_map>

namespace ai
{
    // Observation only. Separate reserved slots prevent ordinary candidates from
    // crowding out factory mismatches, unknown spells and fallback evidence.
    struct ArenaDecisionTrace
    {
        static constexpr size_t NormalLimit = 96, CriticalLimit = 32;
        struct Entry
        {
            std::string requested, resolved, stage, reason;
            int state = -1, nativeResult = -1;
            uint32_t spell = 0, firstMs = 0, lastMs = 0;
            uint64_t target = 0, count = 0, firstTick = 0, lastTick = 0;
            float minPriority = 0, maxPriority = 0, distance = -1;
            uint32_t moveMap = 0;
            bool movement = false;
            float firstX=0, firstY=0, firstZ=0, lastX=0, lastY=0, lastZ=0;
        };
        std::unordered_map<std::string, Entry> entries;
        size_t normal = 0, critical = 0;
        uint64_t dropped = 0, occurrences = 0;

        Entry* Record(int state, std::string const& requested, std::string const& resolved,
            std::string const& stage, std::string const& reason, float priority, uint32_t now,
            uint64_t tick, uint32_t spell = 0, int nativeResult = -1, uint64_t target = 0, float distance = -1)
        {
            ++occurrences;
            auto cut = [](std::string const& s) { return s.substr(0, 96); };
            std::string const req = cut(requested), res = cut(resolved), st = cut(stage), why = cut(reason);
            std::string const key = std::to_string(state) + '\t' + req + '\t' + res + '\t' + st + '\t' + why +
                '\t' + std::to_string(spell) + '\t' + std::to_string(nativeResult) + '\t' + std::to_string(target);
            auto it = entries.find(key);
            if (it == entries.end())
            {
                bool const important = req != res || st == "alternative" || st == "prerequisite" ||
                    st == "engine_budget" || why == "not_known" || why == "unresolved_spell";
                size_t& used = important ? critical : normal;
                if (used >= (important ? CriticalLimit : NormalLimit)) { ++dropped; return nullptr; }
                ++used;
                Entry e;
                e.requested=req; e.resolved=res; e.stage=st; e.reason=why; e.state=state;
                e.spell=spell; e.nativeResult=nativeResult; e.target=target; e.distance=distance;
                e.firstMs=now; e.firstTick=tick; e.minPriority=priority; e.maxPriority=priority;
                it = entries.emplace(key, std::move(e)).first;
            }
            Entry& e = it->second;
            ++e.count; e.lastMs=now; e.lastTick=tick;
            e.minPriority=std::min(e.minPriority, priority); e.maxPriority=std::max(e.maxPriority, priority);
            return &e;
        }

        void Clear()
        {
            entries.clear(); normal=0; critical=0; dropped=0; occurrences=0;
        }
    };
}
