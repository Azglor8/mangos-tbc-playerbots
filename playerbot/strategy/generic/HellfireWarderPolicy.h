#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>
#include "GruulPolicy.h"

// Pure Hellfire Warder (Magtheridon's Lair trash, entry 18829) interrupt rules.
// Timings come from tbcmangos.creature_spell_list_entry 1882901 (Shadow Bolt
// Volley 39175: first cast 7-18 s after combat start, then every 14-25 s) and
// spell_template (2.0 s cast, Earth Shock/Flame Shock/Frost Shock share a 6 s
// category cooldown). See ChangeLog/2026-10-13_HellfireWarder_Interrupts.md.
// Since 16 Oct 2026 the same rules coordinate the Hellfire Channelers (17256:
// Shadow Bolt Volley 30510 and Dark Mending 30528, both 2.0 s, interruptible);
// see ChangeLog/2026-10-16_Magtheridon_Channeler_Coordination.md.
namespace ai { namespace HellfireWarderPolicy
{
    constexpr float RAIN_RADIUS = 8.f, RAIN_MARGIN = 2.f;
    // Local escape geometry: the entrance ramp is far outside Magtheridon's
    // boss room. Reuse circle/segment rules without that room's coordinate clamp.
    inline std::vector<GruulPolicy::Point> RainEscapeGoals(
        std::vector<GruulPolicy::Field> const& fields, GruulPolicy::Point here)
    {
        std::vector<GruulPolicy::Point> goals;
        for (float distance : {3.f, 6.f, 9.f, 12.f, 16.f, 22.f, 28.f})
            for (int i = 0; i < 32; ++i)
            {
                float angle = i * GruulPolicy::PI / 16.f;
                auto goal = here + GruulPolicy::Point{std::cos(angle), std::sin(angle)} * distance;
                if (GruulPolicy::Safe(fields, goal) && GruulPolicy::Segment(fields, here, goal)) goals.push_back(goal);
            }
        return goals;
    }
    constexpr uint32_t VOLLEY_INITIAL_MIN = 7000, VOLLEY_INITIAL_MAX = 18000;
    constexpr uint32_t VOLLEY_REPEAT_MIN = 14000, VOLLEY_REPEAT_MAX = 25000;
    constexpr uint32_t CLAIM_MS = 750;
    constexpr uint32_t ESCALATE_MS = 800;      // after this, any ready bot may take the interrupt
    constexpr float STAGE_MARGIN = 4.0f;       // stand this far inside the interrupt's range
    constexpr float STAGE_MIN = 5.0f;
    constexpr float STAGE_SLACK = 2.0f;        // hysteresis before walking in again
    constexpr int32_t SHOCK_COOLDOWN = 6000;   // shared shock category cooldown
    constexpr int32_t SHOCK_MARGIN = 500;      // reaction slack on top of the cooldown
    constexpr int32_t SHOCK_STALE = 6000;      // a warder this overdue is not casting at all

    struct Pair { uint64_t warder = 0, owner = 0; };

    struct Rng
    {
        uint64_t state;
        uint64_t Raw()
        {   // splitmix64: deterministic, so every bot derives the same split
            uint64_t z = (state += 0x9E3779B97F4A7C15ull);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }
        size_t Next(size_t n) { return n ? size_t(Raw() % n) : 0; }
    };

    inline size_t Load(std::vector<Pair> const& pairs, uint64_t warder)
    {
        return size_t(std::count_if(pairs.begin(), pairs.end(), [&](Pair const& p) { return p.warder == warder; }));
    }
    inline uint64_t WarderOf(std::vector<Pair> const& pairs, uint64_t owner)
    {
        for (Pair const& p : pairs) if (p.owner == owner) return p.warder;
        return 0;
    }
    inline uint64_t OwnerOf(std::vector<Pair> const& pairs, uint64_t warder)
    {
        for (Pair const& p : pairs) if (p.warder == warder) return p.owner;
        return 0;
    }

    // Random split of every interrupter across the live warders.
    // - Pairs that are still valid are kept (assignment is sticky).
    // - Interrupters without a warder go to a random least-loaded warder, so the
    //   split is even (counts differ by at most one) but not predictable.
    // - A warder with no interrupter (a newly joined pack, or an orphaned one)
    //   takes one from the most-loaded warder as long as that one has two or more.
    // Each interrupter owns exactly one warder; a warder may have several owners.
    inline std::vector<Pair> Assign(std::vector<Pair> const& previous, std::vector<uint64_t> interrupters,
                                    std::vector<uint64_t> warders, uint64_t seed)
    {
        std::vector<Pair> out;
        std::sort(interrupters.begin(), interrupters.end());
        interrupters.erase(std::unique(interrupters.begin(), interrupters.end()), interrupters.end());
        std::sort(warders.begin(), warders.end());
        warders.erase(std::unique(warders.begin(), warders.end()), warders.end());
        if (interrupters.empty() || warders.empty()) return out;
        auto has = [](std::vector<uint64_t> const& v, uint64_t id) { return std::binary_search(v.begin(), v.end(), id); };

        std::vector<uint64_t> placed;
        for (Pair const& p : previous)
            if (has(warders, p.warder) && has(interrupters, p.owner) &&
                std::find(placed.begin(), placed.end(), p.owner) == placed.end())
            { out.push_back(p); placed.push_back(p.owner); }

        Rng rng{seed};
        std::vector<uint64_t> pending;
        for (uint64_t id : interrupters)
            if (std::find(placed.begin(), placed.end(), id) == placed.end()) pending.push_back(id);
        for (size_t i = pending.size(); i > 1; --i) std::swap(pending[i - 1], pending[rng.Next(i)]);

        for (uint64_t owner : pending)
        {
            std::vector<uint64_t> lowest;
            size_t bestLoad = 0;
            for (uint64_t warder : warders)
            {
                size_t load = Load(out, warder);
                if (lowest.empty() || load < bestLoad) { lowest.assign(1, warder); bestLoad = load; }
                else if (load == bestLoad) lowest.push_back(warder);
            }
            out.push_back({lowest[rng.Next(lowest.size())], owner});
        }

        // Level the split: counts may differ by at most one. Before 16 Oct only
        // empty casters were filled, so channelers that joined the fight one by
        // one left the first with 5 owners and the other four with 1 each.
        for (;;)
        {
            uint64_t light = 0, heavy = 0;
            size_t lightLoad = SIZE_MAX, heavyLoad = 0;
            for (uint64_t warder : warders)
            {
                size_t load = Load(out, warder);
                if (load < lightLoad) { lightLoad = load; light = warder; }
                if (load > heavyLoad) { heavyLoad = load; heavy = warder; }
            }
            if (heavyLoad < lightLoad + 2) break;
            std::vector<size_t> movable;
            for (size_t i = 0; i < out.size(); ++i) if (out[i].warder == heavy) movable.push_back(i);
            out[movable[rng.Next(movable.size())]].warder = light;
        }
        std::sort(out.begin(), out.end(), [](Pair const& a, Pair const& b)
        { return a.warder != b.warder ? a.warder < b.warder : a.owner < b.owner; });
        return out;
    }

    // Milliseconds from `now` until a warder can (earliest) and must (latest)
    // start its next Volley. Negative means already past that point.
    struct VolleyWindow { int32_t earliest = 0, latest = 0; };
    inline VolleyWindow NextVolley(uint32_t now, uint32_t engaged, uint32_t lastVolley)
    {
        uint32_t const lo = lastVolley ? lastVolley + VOLLEY_REPEAT_MIN : engaged + VOLLEY_INITIAL_MIN;
        uint32_t const hi = lastVolley ? lastVolley + VOLLEY_REPEAT_MAX : engaged + VOLLEY_INITIAL_MAX;
        return {int32_t(lo - now), int32_t(hi - now)};
    }
    // A flame/frost shock locks Earth Shock for SHOCK_COOLDOWN. It is only
    // acceptable if the owned warder cannot start a Volley before the lock ends,
    // or if it has plainly stopped casting (out of range, crowd controlled).
    inline bool ShockSafe(VolleyWindow w)
    {
        return w.earliest >= SHOCK_COOLDOWN + SHOCK_MARGIN || w.latest <= -SHOCK_STALE;
    }
    // Interrupt choice for one Volley, in priority order:
    //  1. DPS owners of that warder, rotating round-robin after `lastInterrupter`;
    //  2. healer-shaman backups of that warder (same rotation);
    //  3. any other ready bot, preferring the one from the most-staffed warder.
    // The whole interrupt queue for one cast; Pick is its head. Every ready
    // bot appears once: owners (rotating after `lastInterrupter`), healer
    // backups (same rotation), then everyone else, most-staffed warder first.
    inline std::vector<uint64_t> Queue(std::vector<Pair> const& pairs, std::vector<Pair> const& backups, uint64_t warder,
                                       std::vector<uint64_t> ready, uint64_t lastInterrupter)
    {
        std::vector<uint64_t> out;
        std::sort(ready.begin(), ready.end());
        ready.erase(std::unique(ready.begin(), ready.end()), ready.end());
        auto isReady = [&](uint64_t id) { return std::binary_search(ready.begin(), ready.end(), id); };
        auto queued = [&](uint64_t id) { return std::find(out.begin(), out.end(), id) != out.end(); };
        for (std::vector<Pair> const* tier : {&pairs, &backups})
        {
            std::vector<uint64_t> owners;
            for (Pair const& p : *tier)
                if (p.warder == warder && isReady(p.owner) && !queued(p.owner)) owners.push_back(p.owner);
            std::sort(owners.begin(), owners.end());
            for (uint64_t id : owners) if (id > lastInterrupter) out.push_back(id);
            for (uint64_t id : owners) if (id <= lastInterrupter) out.push_back(id);
        }
        std::vector<uint64_t> rest;
        for (uint64_t id : ready) if (!queued(id)) rest.push_back(id);
        auto load = [&](uint64_t id) { uint64_t const w = WarderOf(pairs, id); return w ? Load(pairs, w) : size_t(0); };
        std::stable_sort(rest.begin(), rest.end(), [&](uint64_t a, uint64_t b) { return load(a) > load(b); });
        out.insert(out.end(), rest.begin(), rest.end());
        return out;
    }
    inline uint64_t Pick(std::vector<Pair> const& pairs, std::vector<Pair> const& backups, uint64_t warder,
                         std::vector<uint64_t> ready, uint64_t lastInterrupter)
    {
        auto queue = Queue(pairs, backups, warder, std::move(ready), lastInterrupter);
        return queue.empty() ? 0 : queue.front();
    }
    // Chosen interrupter plus escalation: once the Volley is `elapsed` ms into
    // its cast without an interrupt, every ready bot may fire (the claim in the
    // helpers lets exactly one cast go out).
    inline bool IsChosen(std::vector<Pair> const& pairs, std::vector<Pair> const& backups, uint64_t warder,
                         std::vector<uint64_t> const& ready, uint64_t lastInterrupter, uint64_t self, uint32_t elapsed)
    {
        if (std::find(ready.begin(), ready.end(), self) == ready.end()) return false;
        if (elapsed >= ESCALATE_MS) return true;
        return Pick(pairs, backups, warder, ready, lastInterrupter) == self;
    }

    // ---- Hellfire Channelers (17 Oct 2026, from the 16 Oct 23:57 pull) ----
    // A creature spell-list cooldown only starts when the cast completes
    // (Spell::cast -> SendSpellCooldown), so an interrupted Volley or Dark
    // Mending is retried on the next 1.2 s list tick once the interrupt's
    // school lockout ends. Dark Mending (Holy, position 1) is retried by every
    // channeler while any channeler within 30 yd is below 50%. Lockouts:
    // Counterspell 8 s, Spell Lock/Shield Bash 6 s, Kick 5 s, Pummel 4 s,
    // Earth Shock 2 s; Volley is Shadow, so neither lockout covers the other.
    struct ReadyBot { uint64_t id = 0; uint32_t lockout = 0, cooldown = 0; };
    constexpr uint32_t RESERVED_COOLDOWN = 20000;  // Counterspell, Spell Lock (24 s)
    // Dark Mending: longest lockout first (owner rotation breaks ties).
    // Volley: never a reserved interrupt; owners, backups, then the rest.
    inline std::vector<uint64_t> ChannelerQueue(std::vector<Pair> const& pairs, std::vector<Pair> const& backups,
        uint64_t caster, std::vector<ReadyBot> const& ready, uint64_t lastInterrupter, bool mending)
    {
        std::vector<uint64_t> ids;
        for (ReadyBot const& r : ready)
            if (mending || r.cooldown < RESERVED_COOLDOWN) ids.push_back(r.id);
        auto queue = Queue(pairs, backups, caster, ids, lastInterrupter);
        if (!mending) return queue;
        auto lockout = [&](uint64_t id)
        {
            for (ReadyBot const& r : ready) if (r.id == id) return r.lockout;
            return 0u;
        };
        std::stable_sort(queue.begin(), queue.end(), [&](uint64_t a, uint64_t b) { return lockout(a) > lockout(b); });
        return queue;
    }
    // As IsChosen, over the channeler queue: escalation only ever opens the
    // cast to bots in that queue, so a reserved interrupt never hits a Volley.
    inline bool IsChosenChanneler(std::vector<Pair> const& pairs, std::vector<Pair> const& backups, uint64_t caster,
        std::vector<ReadyBot> const& ready, uint64_t lastInterrupter, uint64_t self, uint32_t elapsed, bool mending)
    {
        auto queue = ChannelerQueue(pairs, backups, caster, ready, lastInterrupter, mending);
        if (std::find(queue.begin(), queue.end(), self) == queue.end()) return false;
        return elapsed >= ESCALATE_MS || queue.front() == self;
    }
    // After an accepted interrupt the claim only waits this long for the cast
    // to stop; a resisted interrupt (level 73: ~17% spell miss) hands over.
    constexpr uint32_t MISS_RELEASE_MS = 350, PET_MISS_RELEASE_MS = 1000;

    // Ranged interrupters (Earth Shock 20 yd, Counterspell 30 yd) must be inside
    // their spell's range with line of sight when the Volley starts.
    inline float StageDistance(float spellRange) { return std::max(STAGE_MIN, spellRange - STAGE_MARGIN); }
    inline bool NeedsStage(float distance, bool los, float spellRange)
    {
        return !los || distance > spellRange - STAGE_SLACK;
    }
} }
