#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

// Pure assignment and lifecycle rules for automatic raid trash crowd control
// (Serpentshrine Cavern map 548 and Tempest Keep: The Eye map 550 by default).
// Mirrors HellfireWarderPolicy.h: deterministic, server-independent policy so
// every bot in the group derives the exact same shared CC pool.
namespace ai { namespace RaidTrashCcPolicy
{
    enum class SpellKind : uint8_t
    {
        None = 0,
        // Tier 0: primary CCers (Mage & Warlock)
        Polymorph,       // 50 s, 0 s CD, Humanoid/Beast/Critter, ranged
        Banish,          // 30 s, 0 s CD, Demon/Elemental, ranged
        Fear,            // 20 s, 0 s CD, non-immune, ranged
        // Tier 1: fallback DPS CCers, ordered longest duration first
        ShackleUndead,   // 50 s, 0 s CD, Undead, ranged
        Hibernate,       // 40 s, 0 s CD, Beast/Dragonkin, ranged
        EntanglingRoots, // 27 s, 0 s CD, outdoors only, ranged
        ScareBeast,      // 20 s, 30 s CD, Beast, ranged
        FreezingTrap,    // 20 s, 30 s CD, non-freeze-immune, melee trap drop
        WyvernSting,     // 12 s, 120 s CD, Survival Hunter, ranged
        Blind,           // 10 s, 180 s CD, Rogue, 10 yd
        Repentance       //  6 s, 60 s CD, Ret Paladin (below default 10 s min)
    };

    struct SpellInfo
    {
        SpellKind kind = SpellKind::None;
        char const* name = "";
        uint8_t tier = 1;            // 0 = Mage/Warlock primary, 1 = fallback DPS
        uint32_t durationMs = 0;     // base PvE duration in ms
        uint32_t cooldownMs = 0;     // spell cooldown in ms
        bool melee = false;          // requires closing to melee (e.g. Freezing Trap)
        bool castTime = false;       // refresh before expiry (RefreshMs window)
        bool breakable = true;       // broken immediately by periodic damage / direct hit
    };

    inline SpellInfo InfoOf(SpellKind kind)
    {
        switch (kind)
        {
            case SpellKind::Polymorph:       return { kind, "polymorph",        0, 50000,      0, false, true,  true  };
            // TBC 2.1+ (Spell.cpp:1716) cancels Banish if recast while active, so never pre-refresh it.
            case SpellKind::Banish:          return { kind, "banish",           0, 30000,      0, false, false, false };
            case SpellKind::Fear:            return { kind, "fear",             0, 20000,      0, false, true,  false };
            case SpellKind::ShackleUndead:   return { kind, "shackle undead",   1, 50000,      0, false, true,  true  };
            case SpellKind::Hibernate:       return { kind, "hibernate",        1, 40000,      0, false, true,  true  };
            case SpellKind::EntanglingRoots: return { kind, "entangling roots", 1, 27000,      0, false, true,  false };
            case SpellKind::ScareBeast:      return { kind, "scare beast",      1, 20000,  30000, false, true,  false };
            case SpellKind::FreezingTrap:    return { kind, "freezing trap",    1, 20000,  30000, true,  false, true  };
            case SpellKind::WyvernSting:     return { kind, "wyvern sting",     1, 12000, 120000, false, false, true  };
            case SpellKind::Blind:           return { kind, "blind",            1, 10000, 180000, false, false, true  };
            case SpellKind::Repentance:      return { kind, "repentance",       1,  6000,  60000, false, false, true  };
            default:                         return {};
        }
    }

    struct MobInfo
    {
        uint64_t guid = 0;
        bool skull = false;
        bool cross = false;
        bool manualCc = false;   // already assigned a manual raid-icon CC marker
        bool activeCc = false;   // currently has an active CC aura
        bool hasDots = false;    // currently has periodic damage aura(s)
        float hpPct = 100.0f;
        uint8_t priority = 0;    // danger tie-breaker when MRV option counts tie
    };

    // One valid (controller, mob, spell) pairing discovered from live server state.
    struct Edge
    {
        uint64_t controller = 0;
        uint64_t mob = 0;
        SpellKind spell = SpellKind::None;
        bool ready = false;      // off cooldown (or cooldown <= 2 s) right now
        bool alreadyHolding = false; // this controller currently holds active CC on this mob
    };

    struct Assignment
    {
        uint64_t controller = 0;
        uint64_t mob = 0;
        SpellKind spell = SpellKind::None;

        bool operator==(Assignment const& o) const
        {
            return controller == o.controller && mob == o.mob && spell == o.spell;
        }
        bool operator!=(Assignment const& o) const { return !(*this == o); }
    };

    struct Limits
    {
        uint32_t minMobs = 3;
        uint32_t maxMobs = 8;           // exclusive: >= maxMobs suppresses auto-CC for the pull
        uint32_t leaveUncontrolled = 1; // always keep at least this many mobs free to kill
        uint32_t maxTargets = 0;        // 0 = unlimited up to (mobs - leaveUncontrolled)
        uint32_t minDurationMs = 10000; // minimum CC duration for fallback DPS spells
    };

    // Better edge ordering:
    //  1. Tier 0 (Mage/Warlock) strictly ahead of Tier 1 (fallback DPS).
    //  2. Longer CC duration first (50 s > 40 s > 30 s > 27 s > 20 s > 12 s > 10 s).
    //  3. Ranged CC ahead of melee-drop CC (e.g. Scare Beast over Freezing Trap on a Beast).
    //  4. Shorter cooldown first (repeatable 0 s CD ahead of 30 s / 120 s / 180 s CD).
    //  5. Deterministic tie-breaker on controller GUID.
    inline bool EdgeBetter(Edge const& a, Edge const& b)
    {
        SpellInfo const ia = InfoOf(a.spell);
        SpellInfo const ib = InfoOf(b.spell);
        if (ia.tier != ib.tier) return ia.tier < ib.tier;
        if (ia.durationMs != ib.durationMs) return ia.durationMs > ib.durationMs;
        if (ia.melee != ib.melee) return !ia.melee;
        if (ia.cooldownMs != ib.cooldownMs) return ia.cooldownMs < ib.cooldownMs;
        if (a.controller != b.controller) return a.controller < b.controller;
        return uint8_t(a.spell) < uint8_t(b.spell);
    }

    // Lifecycle update for the pull latch:
    // - liveCount == 0: reset everything (combat ended).
    // - liveCount >= maxMobs: suppress auto-CC for the rest of this pull (AoE pack).
    // - !suppressed && !active && liveCount >= minMobs: latch active.
    // - active && liveCount <= leaveUncontrolled: release (only final kill target(s) remain).
    inline void UpdatePullPhase(uint32_t liveCount, Limits const& lim, bool& active, bool& suppressed)
    {
        if (liveCount == 0)
        {
            active = false;
            suppressed = false;
            return;
        }
        if (liveCount >= lim.maxMobs)
        {
            active = false;
            suppressed = true;
            return;
        }
        if (suppressed)
        {
            active = false;
            return;
        }
        if (!active && liveCount >= lim.minMobs)
            active = true;
        if (active && liveCount <= lim.leaveUncontrolled)
            active = false;
    }

    // 2026-12-03: end-of-pull cleanup (any dungeon or raid). Once the free mobs are
    // dead and only crowd controlled mobs remain, tanks Skull one and kill it.
    constexpr int32_t CLEANUP_MIN_CC_MS = 8000; // shorter auras (fear shouts, stuns) are not "held in CC"

    struct CleanupMob
    {
        uint64_t guid = 0;
        uint32_t health = 0;
        bool heldInCc = false;  // long crowd control aura
        bool immune = false;    // banished: cannot be damaged until a warlock recasts Banish
    };

    // Returns the mob to Skull and attack, or 0 to keep holding. freeMobDied: a mob
    // that was fighting uncontrolled in this pull has died (a lone pre-pull sheep
    // never qualifies). A Skull already on a remaining mob is kept.
    // When only banished mobs remain, one of them is returned: its Skull is what makes
    // one warlock recast Banish to release it ("unbanish"). `roll` picks among equal health.
    inline uint64_t PickCleanupTarget(std::vector<CleanupMob> const& living, uint64_t skull, bool freeMobDied,
        uint32_t roll = 0)
    {
        if (!freeMobDied || living.empty()) return 0;

        CleanupMob const* marked = nullptr;
        size_t loose = 0;
        bool damageable = false;
        for (CleanupMob const& m : living)
        {
            if (skull && m.guid == skull) marked = &m;
            if (!m.heldInCc) ++loose;
            else if (!m.immune) damageable = true;
        }
        // The Skull has just been released (hit or unbanished) and the rest are held: stay on it.
        if (loose)
            return loose == 1 && marked && !marked->heldInCc ? skull : 0;
        if (marked && (!marked->immune || !damageable)) return skull;

        std::vector<CleanupMob const*> lowest;
        for (CleanupMob const& m : living)
        {
            if (damageable && m.immune) continue;
            if (!lowest.empty() && m.health > lowest.front()->health) continue;
            if (!lowest.empty() && m.health < lowest.front()->health) lowest.clear();
            lowest.push_back(&m);
        }
        if (lowest.empty()) return 0;
        // Equal health: damageable mobs by guid (all tanks agree), banished mobs at random.
        if (damageable)
        {
            CleanupMob const* best = lowest.front();
            for (CleanupMob const* m : lowest)
                if (m->guid < best->guid) best = m;
            return best->guid;
        }
        return lowest[roll % lowest.size()]->guid;
    }

    // Compute sticky, deterministic shared CC assignments for the active pull.
    inline std::vector<Assignment> Assign(
        std::vector<Assignment> const& previous,
        std::vector<MobInfo> const& mobs,
        std::vector<Edge> const& rawEdges,
        Limits const& lim)
    {
        std::vector<Assignment> out;
        if (mobs.size() <= lim.leaveUncontrolled)
            return out;

        uint32_t manualCcCount = 0;
        for (MobInfo const& m : mobs)
            if (m.manualCc && !m.skull) ++manualCcCount;

        uint32_t const maxControlledTotal = uint32_t(mobs.size()) > lim.leaveUncontrolled
            ? uint32_t(mobs.size()) - lim.leaveUncontrolled : 0u;
        uint32_t slotBudget = maxControlledTotal > manualCcCount ? maxControlledTotal - manualCcCount : 0u;
        if (lim.maxTargets > 0 && slotBudget > lim.maxTargets)
            slotBudget = lim.maxTargets;
        if (slotBudget == 0)
            return out;

        auto findMob = [&](uint64_t guid) -> MobInfo const*
        {
            for (MobInfo const& m : mobs)
                if (m.guid == guid) return &m;
            return nullptr;
        };

        // Filter edges:
        // - Drop spells below minDurationMs (except Tier 0 Mage/Warlock, which are >= 20 s anyway).
        // - Drop Skull / manual-CC mobs.
        // - For breakable CC on a mob with active DoTs and no existing CC, skip so we don't spam-break.
        // - Deduplicate to the single best spell per (controller, mob).
        std::vector<Edge> edges;
        for (Edge const& e : rawEdges)
        {
            SpellInfo const info = InfoOf(e.spell);
            if (info.kind == SpellKind::None) continue;
            if (info.tier > 0 && info.durationMs < lim.minDurationMs) continue;
            MobInfo const* m = findMob(e.mob);
            if (!m || m->skull || m->manualCc) continue;
            if (info.breakable && m->hasDots && !m->activeCc && !e.alreadyHolding) continue;

            // Keep best spell for this (controller, mob) pair.
            auto it = std::find_if(edges.begin(), edges.end(), [&](Edge const& x)
            { return x.controller == e.controller && x.mob == e.mob; });
            if (it == edges.end())
                edges.push_back(e);
            else if (EdgeBetter(e, *it))
                *it = e;
        }

        auto hasController = [&](uint64_t c)
        {
            return std::any_of(out.begin(), out.end(), [&](Assignment const& a) { return a.controller == c; });
        };
        auto hasMob = [&](uint64_t m)
        {
            return std::any_of(out.begin(), out.end(), [&](Assignment const& a) { return a.mob == m; });
        };

        // Step 1: Sticky preservation of existing valid assignments.
        // A preserved assignment stays valid while the mob is alive and either:
        //  - this controller's spell is ready now, OR
        //  - the mob currently has active CC (keep protecting it until CC ends).
        for (Assignment const& prev : previous)
        {
            if (hasController(prev.controller) || hasMob(prev.mob)) continue;
            MobInfo const* m = findMob(prev.mob);
            if (!m || m->skull || m->manualCc) continue;
            Edge const* match = nullptr;
            for (Edge const& e : edges)
            {
                if (e.controller == prev.controller && e.mob == prev.mob)
                {
                    if (e.ready || e.alreadyHolding || m->activeCc)
                        match = &e;
                    break;
                }
            }
            if (match)
                out.push_back({ match->controller, match->mob, match->spell });
        }

        // If the raid killed uncontrolled mobs and preserved assignments exceed
        // the remaining slot budget, release the lowest-value CC target(s) first
        // so the raid immediately gets a clean kill target:
        //   1. Cross-marked mobs release first;
        //   2. Mobs NOT currently under active CC release before actively CC'd mobs;
        //   3. Lower HP% releases first;
        //   4. Shorter CC duration releases first;
        //   5. Higher GUID breaks ties.
        while (out.size() > slotBudget)
        {
            auto worst = out.begin();
            for (auto it = out.begin() + 1; it != out.end(); ++it)
            {
                MobInfo const* ma = findMob(worst->mob);
                MobInfo const* mb = findMob(it->mob);
                bool const crossA = ma && ma->cross, crossB = mb && mb->cross;
                bool const actA = ma && ma->activeCc, actB = mb && mb->activeCc;
                float const hpA = ma ? ma->hpPct : 100.0f, hpB = mb ? mb->hpPct : 100.0f;
                uint32_t const durA = InfoOf(worst->spell).durationMs;
                uint32_t const durB = InfoOf(it->spell).durationMs;
                bool betterToDrop = false;
                if (crossB != crossA) betterToDrop = crossB;
                else if (actB != actA) betterToDrop = !actB;
                else if (hpB != hpA) betterToDrop = hpB < hpA;
                else if (durB != durA) betterToDrop = durB < durA;
                else betterToDrop = it->mob > worst->mob;
                if (betterToDrop) worst = it;
            }
            out.erase(worst);
        }

        // Step 2: Fill remaining slots using Minimum-Remaining-Values (MRV) mob ordering
        // so specialized mobs (e.g. Demon -> Banish only, Inquisitor -> Polymorph only,
        // Beast -> Hibernate / Scare Beast) get matched before general Humanoids.
        while (out.size() < slotBudget)
        {
            uint64_t chosenMob = 0;
            size_t fewestOptions = SIZE_MAX;
            bool chosenCross = true;
            uint8_t chosenPriority = 0;
            float chosenHp = -1.0f;

            for (MobInfo const& m : mobs)
            {
                if (m.skull || m.manualCc || hasMob(m.guid)) continue;
                size_t options = 0;
                for (Edge const& e : edges)
                {
                    if (e.mob == m.guid && !hasController(e.controller) && (e.ready || e.alreadyHolding))
                        ++options;
                }
                if (options == 0) continue;

                bool better = false;
                if (chosenMob == 0) better = true;
                else if (m.cross != chosenCross) better = !m.cross;
                else if (options != fewestOptions) better = options < fewestOptions;
                else if (m.priority != chosenPriority) better = m.priority > chosenPriority;
                else if (m.hpPct != chosenHp) better = m.hpPct > chosenHp;
                else better = m.guid < chosenMob;

                if (better)
                {
                    chosenMob = m.guid;
                    fewestOptions = options;
                    chosenCross = m.cross;
                    chosenPriority = m.priority;
                    chosenHp = m.hpPct;
                }
            }

            if (chosenMob == 0) break;

            Edge const* bestEdge = nullptr;
            for (Edge const& e : edges)
            {
                if (e.mob != chosenMob || hasController(e.controller)) continue;
                if (!e.ready && !e.alreadyHolding) continue;
                if (!bestEdge || EdgeBetter(e, *bestEdge))
                    bestEdge = &e;
            }
            if (!bestEdge) break;

            out.push_back({ bestEdge->controller, bestEdge->mob, bestEdge->spell });
        }

        std::sort(out.begin(), out.end(), [](Assignment const& a, Assignment const& b)
        { return a.mob != b.mob ? a.mob < b.mob : a.controller < b.controller; });
        return out;
    }
} }
