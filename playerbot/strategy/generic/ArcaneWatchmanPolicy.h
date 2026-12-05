#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// Pure Arcane Watchman (Karazhan trash 16485) rules, no server types, so they
// can be compiled by contrib/tests/ArcaneWatchmanPolicyChecks.cpp.
namespace ai { namespace ArcaneWatchmanPolicy
{
    enum class Move { Escape, Spread, Separate };

    // Overload 29768: 10 s aura on a random threat-list player. Every 2 s the
    // PLAYER detonates 29766 (SpellRadius index 13 = 10 yd, friendly AoE around
    // that player) for 400/800/1600/3200/3200 (SpellAuras.cpp caps at 3200).
    constexpr float OVERLOAD_RADIUS = 10.0f;
    // The core adds both bounding radii (~0.39 each), so centres need > 10.8.
    // Move below the trigger and aim for the larger spacing so that neighbours
    // do not oscillate on the boundary.
    constexpr float SPACING_TRIGGER = 11.5f, SPACING = 12.5f;
    // Tanks stay apart so that an Overload on one never reaches the other.
    constexpr float TANK_TRIGGER = 13.0f, TANK_SPACING = 14.5f;
    constexpr float SUPPORT_RANGE = 28.0f, HEAL_RANGE = 36.0f;
    // A position check that fails retries after this, so a bot is never frozen.
    constexpr float MAX_ESCAPE_PATH = 22.0f, MAX_SPREAD_PATH = 18.0f, MAX_TANK_PATH = 14.0f;

    inline bool NeedsSpacing(float nearest) { return nearest < SPACING_TRIGGER; }
    inline bool TanksTooClose(float distance) { return distance < TANK_TRIGGER; }
    inline float MoveSpacing(Move move) { return move == Move::Separate ? TANK_SPACING : SPACING; }
    inline float MaxPath(Move move)
    {
        return move == Move::Escape ? MAX_ESCAPE_PATH : move == Move::Spread ? MAX_SPREAD_PATH : MAX_TANK_PATH;
    }
    // Partial steps count too: a narrow gallery may not fit every bot at full
    // spacing, and being outside one extra blast still halves the damage taken.
    inline bool SpotWorthIt(float before, float after, float spacing)
    {
        return after >= spacing || after >= before + 2.0f;
    }
    // Clearance is capped at the spacing: once a spot is safe, a shorter walk wins.
    inline float SpotScore(float clearance, float spacing, float travel)
    {
        return std::min(clearance, spacing) * 10.0f - travel;
    }

    struct Mob
    {
        std::uint64_t id = 0, victim = 0;
        bool skull = false;
    };

    // tanks: main tank first. mobs: ascending id. Returns one mob id per tank
    // (0 = none). The skull stays on the main tank (an offtank must not melee
    // skull); every tank then keeps a mob it already holds, so the result does
    // not swap mobs between tanks once they are split.
    inline std::vector<std::uint64_t> AssignTanks(std::vector<std::uint64_t> const& tanks, std::vector<Mob> const& mobs)
    {
        std::vector<std::uint64_t> assigned(tanks.size(), 0);
        std::vector<bool> taken(mobs.size(), false);
        auto claim = [&](std::size_t tank, std::size_t mob) { assigned[tank] = mobs[mob].id; taken[mob] = true; };
        if (!tanks.empty() && mobs.size() >= 2)
            for (std::size_t m = 0; m < mobs.size() && !assigned[0]; ++m)
                if (mobs[m].skull) claim(0, m);
        for (std::size_t t = 0; t < tanks.size(); ++t)
            for (std::size_t m = 0; m < mobs.size() && !assigned[t]; ++m)
                if (!taken[m] && mobs[m].victim == tanks[t]) claim(t, m);
        for (std::size_t t = 0; t < tanks.size(); ++t)
            for (std::size_t m = 0; m < mobs.size() && !assigned[t]; ++m)
                if (!taken[m]) claim(t, m);
        return assigned;
    }
} }
