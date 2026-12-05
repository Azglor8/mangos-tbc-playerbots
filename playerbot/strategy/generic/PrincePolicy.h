#pragma once
#include "NetherspitePolicy.h"

// Reuse the encounter geometry primitives; Prince has no portal/beam rules.
namespace ai { namespace PrincePolicy
{
    using NetherspitePolicy::Point;
    using NetherspitePolicy::Circle;
    using NetherspitePolicy::Length;
    using NetherspitePolicy::Normal;
    constexpr float PI = NetherspitePolicy::PI;
    constexpr float NOVA_RADIUS = 30.0f, NOVA_SAFE = 33.0f;
    constexpr float FIRE_RADIUS = 20.0f, FIRE_SAFE = 22.5f;
    constexpr Point HOME{-10926.3f, -2011.54f};
    struct Scene
    {
        Point boss;
        std::vector<Circle> fire;
        bool evacuate = false;
        // Unused Infernal Target spawns: the only places a new infernal can land.
        std::vector<Point> landing;
    };
    inline bool InArena(Point p)
    {
        // Conservative search envelope, not a substitute for floor/MMap tests.
        return std::isfinite(p.x) && std::isfinite(p.y) && Length(p - HOME) < 85;
    }
    inline float Penetration(Circle const& h, Point p)
    {
        return std::max(0.0f, h.radius - Length(p - h.center));
    }
    inline float FireRisk(Scene const& s, Point p)
    {
        float result = 0;
        for (Circle const& h : s.fire) result = std::max(result, Penetration(h, p));
        return result;
    }
    inline bool Safe(Scene const& s, Point p)
    {
        return InArena(p) && FireRisk(s, p) <= 0.03f &&
            (!s.evacuate || Length(p - s.boss) >= NOVA_SAFE);
    }
    inline bool SegmentSafe(Scene const& s, Point a, Point b, bool escape)
    {
        // Check each hazard independently: falling total risk must never hide
        // walking deeper into a second infernal while leaving the first one.
        std::vector<float> allowance;
        for (Circle const& h : s.fire) allowance.push_back(escape ? Penetration(h, a) : 0);
        float novaAllowance = escape ? std::max(0.0f, NOVA_SAFE - Length(a - s.boss)) : 0;
        int count = std::max(1, int(std::ceil(Length(b - a) * 2)));
        for (int i = 1; i <= count; ++i)
        {
            Point p = a + (b - a) * (float(i) / count);
            if (!InArena(p)) return false;
            for (size_t j = 0; j < s.fire.size(); ++j)
            {
                float risk = Penetration(s.fire[j], p);
                if (risk > allowance[j] + 0.03f) return false;
                allowance[j] = std::min(allowance[j], risk);
            }
            if (s.evacuate)
            {
                float risk = std::max(0.0f, NOVA_SAFE - Length(p - s.boss));
                if (risk > novaAllowance + 0.03f) return false;
                novaAllowance = std::min(novaAllowance, risk);
            }
        }
        return true;
    }
    inline std::vector<Point> Route(Scene const& s, Point start, Point goal)
    {
        if (!Safe(s, goal)) return {};
        if (SegmentSafe(s, start, goal, true)) return {start, goal};
        std::vector<Point> nodes{start, goal};
        for (Circle const& h : s.fire)
            for (int i = 0; i < 16; ++i)
            {
                float a = i * PI / 8;
                nodes.push_back(h.center + Point{std::cos(a), std::sin(a)} * (h.radius + 2));
            }
        for (int i = 0; i < 24; ++i)
        {
            float a = i * PI / 12;
            Point axis{std::cos(a), std::sin(a)};
            nodes.push_back(start + axis * 8);
            if (s.evacuate) nodes.push_back(s.boss + axis * (NOVA_SAFE + 2));
        }
        size_t n = nodes.size();
        std::vector<float> cost(n, std::numeric_limits<float>::max());
        std::vector<int> previous(n, -1);
        std::vector<bool> visited(n, false);
        cost[0] = 0;
        for (size_t iteration = 0; iteration < n; ++iteration)
        {
            size_t from = n;
            for (size_t i = 0; i < n; ++i)
                if (!visited[i] && (from == n || cost[i] < cost[from])) from = i;
            if (from == n || cost[from] == std::numeric_limits<float>::max() || from == 1) break;
            visited[from] = true;
            for (size_t to = 1; to < n; ++to)
            {
                if (visited[to] || !InArena(nodes[to]) || !SegmentSafe(s, nodes[from], nodes[to], from == 0)) continue;
                float next = cost[from] + Length(nodes[to] - nodes[from]);
                if (next < cost[to]) { cost[to] = next; previous[to] = int(from); }
            }
        }
        if (previous[1] < 0) return {};
        std::vector<Point> result;
        for (int i = 1; i >= 0; i = previous[i]) result.push_back(nodes[i]);
        std::reverse(result.begin(), result.end());
        return result;
    }
    inline bool OpenMeleeLane(Scene const& s, Point start, float facing, float reach)
    {
        std::vector<Point> slots;
        for (int i = -4; i <= 4; ++i)
        {
            float a = facing + PI + i * PI / 16;
            Point axis{std::cos(a), std::sin(a)}, slot = s.boss + axis * reach;
            if (!Safe(s, slot) || !SegmentSafe(s, slot, s.boss + axis * 35, false)) continue;
            if (SegmentSafe(s, start, slot, true)) return true;
            slots.push_back(slot);
        }
        // A detour counts as access; do not move a boss just because the
        // shortest line intersects fire. Two representative lanes bound cost.
        for (size_t i = 0; i < slots.size(); i += std::max(size_t(1), slots.size() / 2))
            if (!Route(s, start, slots[i]).empty()) return true;
        return false;
    }
    inline bool RelocationArea(Scene const& s, Point tankGoal, Point direction, float reach)
    {
        Point bossGoal = tankGoal - direction * reach;
        if (!Safe(s, tankGoal) || !InArena(bossGoal)) return false;
        // Leave room for Prince, his tank, and a rear melee pocket.
        for (auto const& h : s.fire)
            if (Length(bossGoal - h.center) < h.radius + reach + 3) return false;
        Scene landing = s; landing.boss = bossGoal; landing.evacuate = false;
        return OpenMeleeLane(landing, bossGoal - direction * reach,
            std::atan2(direction.y, direction.x), reach);
    }
    inline std::vector<Point> RemainingRoute(std::vector<Point> const& path, Point here)
    {
        if (path.size() < 2) return {};
        size_t next = 1; float best = std::numeric_limits<float>::max();
        for (size_t i = 1; i < path.size(); ++i)
        {
            Point d = path[i] - path[i - 1], offset = here - path[i - 1];
            float t = std::clamp((offset.x * d.x + offset.y * d.y) / std::max(.001f, d.x * d.x + d.y * d.y), 0.0f, 1.0f);
            float distance = Length(here - (path[i - 1] + d * t));
            if (distance < best) { best = distance; next = i; }
        }
        std::vector<Point> remaining{here};
        remaining.insert(remaining.end(), path.begin() + next, path.end()); return remaining;
    }
    inline float FireExposure(Scene const& s, std::vector<Point> const& path)
    {
        float exposure = 0;
        for (size_t i = 1; i < path.size(); ++i)
        {
            float distance = Length(path[i] - path[i - 1]);
            int samples = std::max(1, int(std::ceil(distance * 2)));
            for (int j = 1; j <= samples; ++j)
            {
                Point p = path[i - 1] + (path[i] - path[i - 1]) * ((j - .5f) / samples);
                if (!InArena(p)) return std::numeric_limits<float>::max();
                // Count overlapping infernals separately, in yard-infernal
                // units. This ranks brief crossings over deep overlapping fire.
                for (auto const& h : s.fire)
                    if (Length(p - h.center) < FIRE_RADIUS) exposure += distance / samples;
            }
        }
        return exposure;
    }
    // Emergency escape. Hellfire hit at a 20.0-yard center distance on
    // 15 Oct 2026 (target bounding radius), so damage is costed to 21.5 yards.
    // The 22.5-yard reservation stays the hard rule for destinations only.
    constexpr float FIRE_HIT = 21.5f;
    // Players stood 88 yards from HOME; floor/MMap tests bound the real edge.
    constexpr float TERRACE = 100.0f;
    constexpr float ESCAPE_REACH = 45.0f;
    constexpr float COST_FIRE = 4.0f, COST_BUFFER = 0.5f, COST_NOVA = 6.0f;
    inline bool InTerrace(Point p)
    {
        return std::isfinite(p.x) && std::isfinite(p.y) && Length(p - HOME) < TERRACE;
    }
    inline bool EscapeSafe(Scene const& s, Point p)
    {
        return InTerrace(p) && FireRisk(s, p) <= 0.03f &&
            (!s.evacuate || Length(p - s.boss) >= NOVA_SAFE);
    }
    // The walled main floor, from the connected navmesh region of tile
    // 5325235.mmtile (one radial sample every 5 degrees, about a yard inside
    // the real edge). Same-height strips outside the rim wall pass a height
    // test, so a goal must be on this floor. Goals only: bots really stand
    // just outside this outline, so never use it to reject their own splines.
    constexpr Point FLOOR_OUTLINE[] = {
        {-10909.8f, -1992.0f}, {-10910.7f, -1987.9f}, {-10911.2f, -1983.8f}, {-10913.6f, -1980.1f}, {-10915.9f, -1976.7f}, {-10918.1f, -1973.4f},
        {-10920.3f, -1970.2f}, {-10922.4f, -1967.0f}, {-10924.7f, -1964.0f}, {-10926.5f, -1960.5f}, {-10928.3f, -1956.6f}, {-10930.2f, -1952.3f},
        {-10933.6f, -1949.8f}, {-10937.2f, -1947.4f}, {-10940.8f, -1944.8f}, {-10944.8f, -1942.7f}, {-10949.0f, -1940.8f}, {-10953.5f, -1940.7f},
        {-10958.0f, -1941.5f}, {-10962.4f, -1941.9f}, {-10966.7f, -1942.5f}, {-10971.0f, -1943.5f}, {-10974.6f, -1946.4f}, {-10977.9f, -1949.4f},
        {-10981.0f, -1952.2f}, {-10984.1f, -1954.7f}, {-10987.1f, -1957.3f}, {-10990.0f, -1960.0f}, {-10992.7f, -1962.9f}, {-10995.3f, -1965.9f},
        {-10998.1f, -1968.9f}, {-11001.0f, -1971.9f}, {-11005.2f, -1974.8f}, {-11015.0f, -1976.7f}, {-11012.7f, -1982.4f}, {-11011.5f, -1987.3f},
        {-11011.8f, -1992.0f}, {-11007.1f, -1996.3f}, {-11005.8f, -2000.4f}, {-11004.1f, -2004.4f}, {-11002.6f, -2008.2f}, {-11001.0f, -2012.1f},
        {-10999.1f, -2015.8f}, {-10997.1f, -2019.4f}, {-10995.5f, -2023.5f}, {-10993.9f, -2027.9f}, {-10989.2f, -2029.2f}, {-10984.4f, -2029.7f},
        {-10980.1f, -2030.3f}, {-10976.1f, -2030.7f}, {-10972.3f, -2031.2f}, {-10968.6f, -2031.6f}, {-10965.1f, -2032.1f}, {-10961.6f, -2032.6f},
        {-10958.0f, -2032.8f}, {-10954.4f, -2032.6f}, {-10950.9f, -2032.4f}, {-10947.4f, -2031.6f}, {-10944.0f, -2030.5f}, {-10940.7f, -2029.2f},
        {-10937.4f, -2027.7f}, {-10934.1f, -2026.2f}, {-10930.7f, -2024.6f}, {-10927.1f, -2022.9f}, {-10923.5f, -2020.9f}, {-10919.7f, -2018.8f},
        {-10915.1f, -2016.8f}, {-10911.3f, -2013.8f}, {-10908.0f, -2010.2f}, {-10907.8f, -2005.5f}, {-10908.3f, -2000.8f}, {-10909.2f, -1996.3f},
    };
    constexpr size_t FLOOR_POINTS = sizeof(FLOOR_OUTLINE) / sizeof(FLOOR_OUTLINE[0]);
    inline bool OnFloor(Point p)
    {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
        bool inside = false;
        for (size_t i = 0, j = FLOOR_POINTS - 1; i < FLOOR_POINTS; j = i++)
        {
            Point a = FLOOR_OUTLINE[i], b = FLOOR_OUTLINE[j];
            if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) inside = !inside;
        }
        return inside;
    }
    // Length of segment a-b inside circle (c, r), solved analytically.
    inline float Chord(Point a, Point b, Point c, float r)
    {
        Point d = b - a, f = a - c;
        float A = d.x * d.x + d.y * d.y;
        if (A < 1e-6f) return 0;
        float B = 2 * (f.x * d.x + f.y * d.y), C = f.x * f.x + f.y * f.y - r * r;
        float disc = B * B - 4 * A * C;
        if (disc <= 0) return 0;
        float root = std::sqrt(disc);
        float t0 = std::max(0.0f, (-B - root) / (2 * A)), t1 = std::min(1.0f, (-B + root) / (2 * A));
        return t1 > t0 ? (t1 - t0) * std::sqrt(A) : 0;
    }
    struct Exposure
    {
        float fire = 0, buffer = 0, nova = 0;
        float Cost() const { return COST_FIRE * fire + COST_BUFFER * buffer + COST_NOVA * nova; }
    };
    inline Exposure SegmentExposure(Scene const& s, Point a, Point b)
    {
        // Overlapping infernals are counted separately (yard-infernal units).
        Exposure e;
        for (Circle const& h : s.fire)
        {
            float hit = Chord(a, b, h.center, std::min(FIRE_HIT, h.radius));
            e.fire += hit; e.buffer += std::max(0.0f, Chord(a, b, h.center, h.radius) - hit);
        }
        if (s.evacuate) e.nova = Chord(a, b, s.boss, NOVA_SAFE);
        return e;
    }
    inline Exposure PathExposure(Scene const& s, std::vector<Point> const& path)
    {
        Exposure total;
        for (size_t i = 1; i < path.size(); ++i)
        {
            Exposure e = SegmentExposure(s, path[i - 1], path[i]);
            total.fire += e.fire; total.buffer += e.buffer; total.nova += e.nova;
        }
        return total;
    }
    inline bool InFireHit(Scene const& s, Point p)
    {
        for (Circle const& h : s.fire)
            if (Length(p - h.center) < std::min(FIRE_HIT, h.radius)) return true;
        return false;
    }
    // Planned fire yards an escape may spend. A player already being burned
    // has no budget: staying is the worst option. Otherwise crossing is an
    // emergency trade bounded by health (about 32 yards at full health).
    inline float EscapeBudget(float hp, bool amplify, bool burning)
    {
        if (burning) return std::numeric_limits<float>::max();
        float budget = std::clamp((hp - 20) * 0.4f, 0.0f, 32.0f);
        return amplify ? budget * 0.5f : budget;
    }
    // Every terrace point the scan considers: a polar grid around the player
    // (the whole free area within ESCAPE_REACH, not only infernal edges) plus
    // the ranged band around Prince.
    inline std::vector<Point> EscapeGoals(Scene const& s, Point start)
    {
        std::vector<Point> goals;
        for (int ring = 1; ring <= 15; ++ring)
        {
            float r = ring * ESCAPE_REACH / 15;
            int count = std::max(8, int(std::round(2 * PI * r / 4)));
            for (int i = 0; i < count; ++i)
            {
                float a = (i + (ring & 1) * 0.5f) * 2 * PI / count;
                Point p = start + Point{std::cos(a), std::sin(a)} * r;
                // Before:
                // if (EscapeSafe(s, p)) goals.push_back(p);
                // Off-floor points scored cheapest and filled the floor test, so
                // the tank burned 24 s beside the rim with floor_ok=0 (31 Oct 2026).
                if (EscapeSafe(s, p) && OnFloor(p)) goals.push_back(p);
            }
        }
        for (int i = 0; i < 48; ++i)
        {
            float a = i * PI / 24;
            Point p = s.boss + Point{std::cos(a), std::sin(a)} * 34.5f;
            if (EscapeSafe(s, p) && OnFloor(p) && Length(p - start) <= ESCAPE_REACH + 15) goals.push_back(p);
        }
        return goals;
    }
    struct EscapeOption
    {
        std::vector<Point> path;
        Point goal;
        float cost = 0;
        Exposure exposure;
    };
    // Weighted shortest paths from start over infernal/Nova rim waypoints.
    // Unlike Route, crossing fire is allowed at COST_FIRE per yard, so a
    // player trapped between infernals and the edge still finds the cheapest
    // way out. Returned options are sorted by route cost.
    inline std::vector<EscapeOption> EscapeOptions(Scene const& s, Point start, std::vector<Point> const& goals)
    {
        std::vector<EscapeOption> result;
        if (!InTerrace(start)) return result;
        std::vector<Point> nodes{start};
        auto rim = [&](Point center, float radius, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                float a = i * 2 * PI / count;
                Point p = center + Point{std::cos(a), std::sin(a)} * radius;
                if (InTerrace(p) && Length(p - start) <= ESCAPE_REACH + 15) nodes.push_back(p);
            }
        };
        for (Circle const& h : s.fire) rim(h.center, h.radius + 1.5f, 16);
        if (s.evacuate) rim(s.boss, NOVA_SAFE + 1.5f, 16);
        auto edge = [&](Point a, Point b) { return Length(b - a) + SegmentExposure(s, a, b).Cost(); };
        size_t n = nodes.size();
        std::vector<float> cost(n, std::numeric_limits<float>::max());
        std::vector<int> previous(n, -1);
        std::vector<bool> done(n, false);
        cost[0] = 0;
        for (size_t iteration = 0; iteration < n; ++iteration)
        {
            size_t from = n;
            for (size_t i = 0; i < n; ++i)
                if (!done[i] && (from == n || cost[i] < cost[from])) from = i;
            if (from == n || cost[from] == std::numeric_limits<float>::max()) break;
            done[from] = true;
            for (size_t to = 1; to < n; ++to)
            {
                if (done[to]) continue;
                float next = cost[from] + edge(nodes[from], nodes[to]);
                if (next < cost[to]) { cost[to] = next; previous[to] = int(from); }
            }
        }
        for (Point goal : goals)
        {
            if (!EscapeSafe(s, goal)) continue;
            int via = -1; float best = std::numeric_limits<float>::max();
            for (size_t i = 0; i < n; ++i)
            {
                if (cost[i] == std::numeric_limits<float>::max()) continue;
                float total = cost[i] + edge(nodes[i], goal);
                if (total < best) { best = total; via = int(i); }
            }
            if (via < 0) continue;
            EscapeOption option; option.goal = goal; option.cost = best;
            for (int i = via; i >= 0; i = previous[i]) option.path.push_back(nodes[i]);
            std::reverse(option.path.begin(), option.path.end());
            option.path.push_back(goal);
            option.exposure = PathExposure(s, option.path);
            result.push_back(option);
        }
        std::sort(result.begin(), result.end(), [](EscapeOption const& a, EscapeOption const& b) { return a.cost < b.cost; });
        return result;
    }
    // Melee arcs relative to Prince's facing (26 Oct 2026). The rear is
    // preferred; when infernals close it, the flanks and front flanks are
    // used instead (Prince has no frontal cleave). On the 26 Oct kill the
    // human attacked from 30-60 degrees off the front for the last 80 s while
    // every bot held at 15 yards waiting for a rear slot. The tank's front
    // cone stays closed.
    constexpr float MELEE_FRONT_CONE = 30 * PI / 180, MELEE_FLANK = 60 * PI / 180, MELEE_REAR = 100 * PI / 180;
    inline float OffFacing(Point boss, float facing, Point p)
    {
        return std::abs(std::remainder(std::atan2(p.y - boss.y, p.x - boss.x) - facing, 2 * PI));
    }
    // Soft slot cost in walked-yard units; negative means not a melee slot.
    inline float MeleeArcCost(float off)
    {
        if (off < MELEE_FRONT_CONE) return -1;
        if (off >= MELEE_REAR) return 0;
        return off >= MELEE_FLANK ? 3.0f : 7.0f;
    }
    // Infernals only land on the twelve static Infernal Target spawns (17644)
    // without a live infernal on them (Spell.cpp, spell 30835). Standing near
    // an unused one turns the next landing into a long escape: the holy
    // paladin died 4.8 yards from one on 26 Oct 2026.
    constexpr float LANDING_WARN = 9.0f, LANDING_CLEAR = 12.0f;
    inline float LandingClearance(Scene const& s, Point p)
    {
        float best = std::numeric_limits<float>::max();
        for (Point l : s.landing) best = std::min(best, Length(p - l));
        return best;
    }
    inline float LandingCost(Scene const& s, Point p)
    {
        float cost = 0;
        for (Point l : s.landing) cost += std::max(0.0f, FIRE_SAFE - Length(p - l)) * 0.6f;
        return cost;
    }
    inline float SegmentDistance(Point a, Point b, Point c)
    {
        Point d = b - a;
        float l = d.x * d.x + d.y * d.y;
        float t = l < 1e-6f ? 0 : std::clamp(((c.x - a.x) * d.x + (c.y - a.y) * d.y) / l, 0.0f, 1.0f);
        return Length(a + d * t - c);
    }
    // Analytic form of SegmentSafe without an escape allowance: the segment
    // never enters a reservation (or Nova while evacuating). The arena is a
    // disk, so two inside endpoints keep the whole segment inside.
    inline bool SegmentClear(Scene const& s, Point a, Point b)
    {
        if (!InArena(a) || !InArena(b)) return false;
        for (Circle const& h : s.fire)
            if (SegmentDistance(a, b, h.center) < h.radius - 0.03f) return false;
        return !s.evacuate || SegmentDistance(a, b, s.boss) >= NOVA_SAFE - 0.03f;
    }
    struct RoutePlan
    {
        std::vector<Point> path;
        size_t goal = 0;
        float length = 0, cost = 0;
    };
    // One shortest-path search from start to many candidate goals. Waypoints
    // hug every reservation 1.2 yards outside it (20 per infernal, so each
    // chord stays outside the 22.5-yard radius) and the path weaves between
    // infernals like a player does, instead of needing a clear straight line.
    // walkable(point) is asked lazily for waypoints the search settles.
    // Results are sorted by length plus the goal's soft cost.
    template <class Walkable>
    std::vector<RoutePlan> RouteAny(Scene const& s, Point start, std::vector<Point> const& goals,
        std::vector<float> const& goalCost, Walkable walkable, float maxLength = 90)
    {
        std::vector<RoutePlan> result;
        if (!InArena(start)) return result;
        std::vector<Point> nodes{start};
        auto rim = [&](Point center, float radius)
        {
            for (int i = 0; i < 20; ++i)
            {
                float a = i * PI / 10;
                Point p = center + Point{std::cos(a), std::sin(a)} * radius;
                if (Safe(s, p) && Length(p - start) <= maxLength) nodes.push_back(p);
            }
        };
        for (Circle const& h : s.fire) rim(h.center, h.radius + 1.2f);
        if (s.evacuate) rim(s.boss, NOVA_SAFE + 1.2f);
        // Leaving the start may use the outward escape allowance; later legs
        // must stay outside every hazard.
        auto open = [&](size_t from, Point to)
        {
            return from == 0 ? SegmentSafe(s, start, to, true) : SegmentClear(s, nodes[from], to);
        };
        size_t n = nodes.size();
        std::vector<float> cost(n, std::numeric_limits<float>::max());
        std::vector<int> previous(n, -1);
        std::vector<bool> done(n, false), usable(n, false);
        cost[0] = 0;
        for (size_t iteration = 0; iteration < n; ++iteration)
        {
            size_t from = n;
            for (size_t i = 0; i < n; ++i)
                if (!done[i] && (from == n || cost[i] < cost[from])) from = i;
            if (from == n || cost[from] == std::numeric_limits<float>::max()) break;
            done[from] = true;
            if (from != 0 && !walkable(nodes[from])) continue;
            usable[from] = true;
            for (size_t to = 1; to < n; ++to)
            {
                if (done[to]) continue;
                float next = cost[from] + Length(nodes[to] - nodes[from]);
                if (next < cost[to] && open(from, nodes[to])) { cost[to] = next; previous[to] = int(from); }
            }
        }
        for (size_t g = 0; g < goals.size(); ++g)
        {
            if (!Safe(s, goals[g])) continue;
            int via = -1; float best = std::numeric_limits<float>::max();
            for (size_t i = 0; i < n; ++i)
            {
                if (!usable[i]) continue;
                float total = cost[i] + Length(goals[g] - nodes[i]);
                if (total < best && total <= maxLength && open(i, goals[g])) { best = total; via = int(i); }
            }
            if (via < 0) continue;
            RoutePlan plan; plan.goal = g; plan.length = best;
            plan.cost = best + (g < goalCost.size() ? goalCost[g] : 0);
            for (int i = via; i >= 0; i = previous[i]) plan.path.push_back(nodes[i]);
            std::reverse(plan.path.begin(), plan.path.end());
            plan.path.push_back(goals[g]);
            result.push_back(plan);
        }
        std::sort(result.begin(), result.end(), [](RoutePlan const& a, RoutePlan const& b) { return a.cost < b.cost; });
        return result;
    }
    // A committed approach stays valid while what is left of it is clear.
    inline bool RemainingClear(Scene const& s, std::vector<Point> const& path, Point here)
    {
        auto rest = RemainingRoute(path, here);
        for (size_t i = 1; i < rest.size(); ++i)
            if (!(i == 1 ? SegmentSafe(s, rest[0], rest[1], true) : SegmentClear(s, rest[i - 1], rest[i]))) return false;
        return rest.size() > 1;
    }
    // Yards to the rim wall; zero off the floor.
    inline float WallClearance(Point p)
    {
        if (!OnFloor(p)) return 0;
        float best = std::numeric_limits<float>::max();
        for (size_t i = 0, j = FLOOR_POINTS - 1; i < FLOOR_POINTS; j = i++)
            best = std::min(best, SegmentDistance(FLOOR_OUTLINE[i], FLOOR_OUTLINE[j], p));
        return best;
    }
    // Shadow Nova 30852 has a knock-back effect (98). On 31 Oct 2026 every free
    // throw flew 26.8-28 yards exactly along Prince->tank, and Prince chased.
    // Six unaimed throws per pull reached the rim, where the throw stopped at
    // 10 yards and Prince walked into the wall: no sight for anyone for 16 s
    // and then 134 s. The tank walks round Prince before the cast to aim it.
    constexpr float NOVA_THROW = 27.5f, THROW_WALL = 12.0f, THROW_TOLERANCE = 20 * PI / 180;
    // Prince was out of sight at 0.2 and 0.7 yards from this outline and back
    // in sight at 1.4; above this z he has climbed the base of the wall.
    constexpr float WEDGE_WALL = 1.2f, WEDGE_Z = 277.0f;
    inline bool Wedged(Point boss, float z)
    {
        return z > WEDGE_Z || WallClearance(boss) < WEDGE_WALL;
    }
    // A bot has no client to stop it at the rim: at 23:23:36 on 31 Oct 2026 the
    // tank landed on the wall base and Prince followed it off the floor. Bots
    // stop this far inside the outline; a throw back inward always completes.
    constexpr float THROW_EDGE = 5.0f;
    inline bool OnTerrace(Point p, float z)
    {
        return InTerrace(p) && z > 273 && z < 279;
    }
    // How many samples of a flight arc to keep.
    inline size_t ThrowKeep(Point launch, std::vector<Point> const& arc)
    {
        float clearance = WallClearance(launch);
        for (size_t i = 0; i < arc.size(); ++i)
        {
            float next = WallClearance(arc[i]);
            if (next < THROW_EDGE && next <= clearance) return i;
            clearance = next;
        }
        return arc.size();
    }
    // Spots to step to from the wall base, nearest first. A bot up there fails
    // every spline check, so it needs a native move back onto the floor (the
    // shaman stood at (-11004.0, -1970.7, 276.9) for a whole pull).
    inline std::vector<Point> FloorSteps(Scene const& s, Point here)
    {
        std::vector<Point> steps;
        for (float r : {3.0f, 5.0f, 8.0f, 12.0f, 16.0f})
            for (int i = 0; i < 16; ++i)
            {
                float a = i * PI / 8;
                Point p = here + Point{std::cos(a), std::sin(a)} * r;
                if (WallClearance(p) >= 3 && !InFireHit(s, p)) steps.push_back(p);
            }
        return steps;
    }
    // With ThrowKeep a rim throw is short, not fatal, so it now beats landing
    // deep in Hellfire. The stand spot must be out of the fire: the 23:23:26
    // aim stood 2 yards inside it, no route launched and the tank never moved.
    constexpr float THROW_RIM = 60.0f, THROW_STAND_FIRE = 200.0f;
    inline float ThrowCost(Scene const& s, float angle, float reach, Point camp)
    {
        Point axis{std::cos(angle), std::sin(angle)};
        Point from = s.boss + axis * reach, land = from + axis * NOVA_THROW;
        float stand = 0;
        for (Circle const& h : s.fire)
            if (Length(from - h.center) < h.radius) stand = THROW_STAND_FIRE;
        // Before:
        // if (!OnFloor(from + axis * d)) return 1000 + (NOVA_THROW - d) * 10;
        // A shorter flight is worse.
        for (float d = 0; d <= NOVA_THROW; d += 2.5f)
            if (!OnFloor(from + axis * d)) return stand + THROW_RIM + (NOVA_THROW - d) * 2;
        float cost = stand + std::max(0.0f, THROW_WALL - WallClearance(land)) * 4;
        for (Circle const& h : s.fire)
        {
            float gap = Length(land - h.center);
            if (gap < h.radius + 1) cost += 30 + (h.radius + 1 - gap) * 2;
            // Prince stops one reach short: keep a melee pocket around him.
            else if (Length(land - axis * reach - h.center) < h.radius + reach + 3) cost += 6;
        }
        cost += LandingCost(s, land);
        // Stay inside the raid's band so healers keep the tank on landing.
        return cost + std::max(0.0f, Length(land - camp) - 30) * 0.75f;
    }
    struct ThrowAim { float angle = 0, cost = std::numeric_limits<float>::max(); };
    // current is where the tank stands now: a short walk breaks ties.
    inline ThrowAim BestThrow(Scene const& s, float reach, Point camp, float current)
    {
        ThrowAim best;
        for (int i = 0; i < 48; ++i)
        {
            float angle = i * PI / 24;
            float cost = ThrowCost(s, angle, reach, camp) + std::abs(std::remainder(angle - current, 2 * PI)) * 1.5f;
            if (cost < best.cost) { best.cost = cost; best.angle = angle; }
        }
        return best;
    }
    // The walk round Prince to the aimed side: the short way first, because
    // fire can close it while the long way stays open.
    inline std::vector<RoutePlan> AimRoutes(Point here, Point boss, float reach, float angle)
    {
        std::vector<RoutePlan> routes;
        float from = std::atan2(here.y - boss.y, here.x - boss.x);
        float turn = std::remainder(angle - from, 2 * PI);
        for (float way : {turn, turn - std::copysign(2 * PI, turn)})
        {
            int steps = std::max(1, int(std::ceil(std::abs(way) / (PI / 6))));
            RoutePlan route; route.path.push_back(here);
            for (int i = 1; i <= steps; ++i)
            {
                float step = from + way * i / steps;
                route.path.push_back(boss + Point{std::cos(step), std::sin(step)} * reach);
            }
            routes.push_back(route);
        }
        return routes;
    }
    inline std::vector<Point> BandSpots(Scene const& s, float radius)
    {
        std::vector<Point> band;
        for (int i = 0; i < 48; ++i)
        {
            float a = i * PI / 24;
            Point p = s.boss + Point{std::cos(a), std::sin(a)} * radius;
            if (Safe(s, p) && OnFloor(p)) band.push_back(p);
        }
        return band;
    }
    // Infernals 45 yards apart close the 22.5-yard reservations but leave a
    // real gap: Hellfire stops at 21.5. Only used when no clear route exists.
    inline Scene Tight(Scene s)
    {
        for (Circle& h : s.fire) h.radius = std::min(h.radius, FIRE_HIT + 0.3f);
        return s;
    }
    // Hellfire Effect 30860 does 875 a second: 125 a yard at run speed. A
    // deliberate crossing back to the fight may spend health down to 35%.
    constexpr float FIRE_YARD_DAMAGE = 125.0f;
    inline float RegroupBudget(float hp, float maxHealth, bool amplify)
    {
        float budget = std::max(0.0f, hp - 35) * 0.01f * maxHealth / FIRE_YARD_DAMAGE;
        return amplify ? budget * 0.5f : budget;
    }
    inline int Phase(float hp, bool axes, bool wield)
    {
        return axes || hp < 30 ? 3 : wield || hp < 60 ? 2 : 1;
    }
    inline int HealPriority(float hp, bool enfeeble, bool tank, int phase, bool axe, bool amplify)
    {
        if (enfeeble) return -1;
        if (hp < 25) return 5;
        if (tank && phase == 2 && hp < 80) return 4;
        if ((axe || amplify) && hp < 65) return 3;
        if (tank && hp < 65) return 2;
        return 0;
    }
} }
