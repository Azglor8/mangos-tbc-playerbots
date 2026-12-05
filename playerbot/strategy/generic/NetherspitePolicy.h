#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

// Pure encounter policy: also compiled by the standalone encounter checks.
namespace ai { namespace NetherspitePolicy
{
    constexpr int RED = 0, GREEN = 1, BLUE = 2;
    constexpr float PI = 3.14159265358979323846f;
    struct Point { float x = 0, y = 0; };
    inline Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y}; }
    inline Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
    inline Point operator*(Point a, float s) { return {a.x * s, a.y * s}; }
    inline float Dot(Point a, Point b) { return a.x * b.x + a.y * b.y; }
    inline float Length(Point a) { return std::sqrt(Dot(a, a)); }
    inline Point Normal(Point a) { return a * (1.0f / std::max(0.01f, Length(a))); }
    // These are boss-centre distances, with both units' combat reach already
    // included in the limits. Test the shared firing band in 3D.
    inline bool HunterShotDistance(float xy, float dz, float low, float high, float margin)
    {
        float const distance = std::sqrt(xy * xy + dz * dz);
        return distance >= low + margin && distance < high - margin;
    }
    struct Beam
    {
        Point portal, boss; float facing = 0; bool present = false;
        // A fresh, geometrically verified interceptor protects players farther
        // downstream. Keep the full boss endpoint for assignment calculations.
        float interceptedAt = 0;
        // A red pickup may cross this beam: a stray green/blue tick costs a
        // tank nothing, while the boss loose on the raid can cost the fight.
        bool passable = false;
    };
    struct Circle { Point center; float radius = 0; };
    struct Scene
    {
        Point boss;
        std::array<Beam, 3> beams{};
        std::vector<Circle> voids;
        // Live breath only: set while Netherbreath is being cast at someone
        // else, with facing pointing at that target. The boss's own facing
        // between casts is noise (see GetNetherspiteEncounter).
        bool banish = false;
        float facing = 0;
    };
    inline bool InterceptsBeam(Beam const& b, Point p)
    {
        if (!b.present || Length(p - b.portal) + 0.5f >= Length(b.boss - b.portal)) return false;
        float angle = std::atan2(p.y - b.portal.y, p.x - b.portal.x);
        return std::abs(std::remainder(angle - b.facing, 2 * PI)) <= 2.5f * PI / 180;
    }
    inline float BeamRisk(Beam const& b, Point p, float margin)
    {
        if (!b.present) return 0;
        Point delta = p - b.portal;
        float limit = b.interceptedAt > 0 ? b.interceptedAt : Length(b.boss - b.portal);
        if (b.interceptedAt > 0 && Length(delta) > limit + margin) return 0;
        float result = 0;
        // Account for the portal's one-second orientation update lag as well
        // as the current boss position. The closest target wins the cone.
        for (Point axis : {Normal(b.boss - b.portal), Point{std::cos(b.facing), std::sin(b.facing)}})
        {
            float along = Dot(delta, axis);
            if (along < -margin || along > limit + margin) continue;
            float across = std::abs(delta.x * axis.y - delta.y * axis.x);
            float width = std::max(0.0f, along) * std::tan(2.5f * PI / 180.0f) + margin;
            result = std::max(result, width - across);
        }
        // Cover the whole angular sweep between the observed orientation
        // and the current boss direction, rather than two disconnected rays.
        float desired = std::atan2(b.boss.y - b.portal.y, b.boss.x - b.portal.x);
        float sweep = std::remainder(desired - b.facing, 2 * PI);
        float middle = b.facing + sweep * 0.5f;
        Point axis{std::cos(middle), std::sin(middle)};
        float along = Dot(delta, axis);
        float across = std::abs(delta.x * axis.y - delta.y * axis.x);
        float halfAngle = std::min(89.0f * PI / 180, std::abs(sweep) * 0.5f + 2.5f * PI / 180);
        if (along >= -margin && Length(delta) <= limit + margin)
            result = std::max(result, std::max(0.0f, along) * std::tan(halfAngle) + margin - across);
        return std::max(0.0f, result);
    }
    inline float Risk(Scene const& s, Point p, int allowedColour)
    {
        float risk = 0;
        for (int c = 0; c < 3; ++c)
            if (c != allowedColour && !s.beams[c].passable) risk += BeamRisk(s.beams[c], p, 1.8f);
        for (Circle const& v : s.voids) risk += std::max(0.0f, v.radius - Length(p - v.center));
        if (s.banish)
        {
            Point d = p - s.boss;
            float distance = Length(d);
            Point axis{std::cos(s.facing), std::sin(s.facing)};
            // Local 38524 has a 45-degree cone and radius 200, not 40. The
            // margin must stay narrower than the banish slot spacing (36
            // degrees for ten bots) or neighbours dodge every breath.
            if (distance < 202 && Dot(d, axis) > 0)
                risk += std::max(0.0f, distance * std::sin(27.5f * PI / 180.0f) -
                    std::abs(d.x * axis.y - d.y * axis.x) + 1.5f);
        }
        return risk;
    }
    inline bool SegmentSafe(Scene const& s, Point a, Point b, int colour, bool escaping = false)
    {
        float allowance = escaping ? Risk(s, a, colour) : 0.0f;
        int samples = std::max(1, int(std::ceil(Length(b - a) * 2)));
        for (int i = 1; i <= samples; ++i)
        {
            float risk = Risk(s, a + (b - a) * (float(i) / samples), colour);
            if (risk > allowance + 0.03f) return false;
            allowance = std::min(allowance, risk);
        }
        return true;
    }
    inline bool InRoom(Point p)
    {
        return std::isfinite(p.x) && std::isfinite(p.y) &&
            p.x > -11212 && p.x < -11065 && p.y > -1703 && p.y < -1570;
    }
    // A visibility graph routes around both ends of each live beam, rather
    // than assuming the straight line to a safe destination is also safe.
    inline std::vector<Point> Route(Scene const& s, Point start, Point goal, int colour)
    {
        if (!InRoom(goal) || Risk(s, goal, colour) > 0.03f) return {};
        if (SegmentSafe(s, start, goal, colour, true)) return {start, goal};
        std::vector<Point> nodes{start, goal};
        for (Beam const& b : s.beams)
        {
            if (!b.present) continue;
            Point axis = Normal(b.boss - b.portal), side{-axis.y, axis.x};
            float width = Length(b.boss - b.portal) * std::tan(2.5f * PI / 180.0f) + 4.5f;
            for (float sign : {-1.0f, 1.0f})
            {
                nodes.push_back(b.portal - axis * 5 + side * (5 * sign));
                nodes.push_back(b.boss + axis * 6 + side * (width * sign));
                nodes.push_back(b.portal + axis * (Length(b.boss - b.portal) * 0.5f) + side * (width * sign));
            }
        }
        for (Circle const& v : s.voids)
            for (int i = 0; i < 8; ++i)
            {
                float a = i * PI / 4;
                nodes.push_back(v.center + Point{std::cos(a), std::sin(a)} * (v.radius + 2));
            }
        // These also provide a lateral escape from an initial beam/cone.
        for (int i = 0; i < 16; ++i)
        {
            float a = i * PI / 8;
            Point axis{std::cos(a), std::sin(a)};
            nodes.push_back(start + axis * 6);
            nodes.push_back(s.boss + axis * 12);
            if (s.banish) nodes.push_back(s.boss + axis * 25);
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
            if (from == n || cost[from] == std::numeric_limits<float>::max()) break;
            if (from == 1) break;
            visited[from] = true;
            for (size_t to = 1; to < n; ++to)
            {
                if (visited[to] || !InRoom(nodes[to]) || !SegmentSafe(s, nodes[from], nodes[to], colour, from == 0)) continue;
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
    struct Member
    {
        uint64_t id = 0;
        bool tank = false, healer = false, ranged = false, manaless = false;
        bool feral = false, offtank = false;
        bool alive = true, controlled = false;
        float health = 100;
        float travel = 0;
        // mana is the maximum pool; manaPct is what is left of it right now.
        uint32_t mana = 0, maxHealth = 0, manaPct = 100;
        std::array<bool, 3> exhausted{}, retired{};
        std::array<uint32_t, 3> stacks{};
    };
    inline bool Eligible(Member const& m, int c)
    {
        return m.alive && !m.controlled && !m.exhausted[c] && !m.retired[c] &&
            m.health > (c == BLUE ? 55 : 25) && (c != RED || m.tank) &&
            (c != GREEN || m.manaless || m.mana >= 3500) && (c != BLUE || (!m.healer && !m.tank)) &&
            (c != RED || m.stacks[c] < 30) && (c != BLUE || m.stacks[c] < 25) &&
            (c != GREEN || m.manaless || m.stacks[c] < 20);
    }
    inline bool Retire(Member const& m, int c)
    {
        if (!m.alive || m.controlled || m.exhausted[c]) return true;
        if (c == RED) return m.stacks[c] >= 30 || m.health < 35 || (m.stacks[c] && m.maxHealth < 8000);
        if (c == GREEN) return !m.manaless && (m.stacks[c] >= 20 || m.mana < 3500);
        return m.stacks[c] >= 25 || m.health < 50;
    }
    inline bool NeedsGreenMana(Member const& m) { return m.healer && m.manaPct < 40; }
    inline uint64_t Choose(std::vector<Member> const& roster, int c, std::vector<uint64_t> const& busy, bool handoff, bool emergency = false)
    {
        uint64_t best = 0; float score = -1e9f;
        for (Member const& m : roster)
        {
            if (!Eligible(m, c) || std::find(busy.begin(), busy.end(), m.id) != busy.end()) continue;
            float value = m.health - std::min(100.0f, m.travel * 2);
            if (c == GREEN && emergency)
                value += (m.manaless ? 80 : m.healer ? 40 : 10) + (m.exhausted[BLUE] ? 20 : 0) - m.travel * 25;
            else if (c == GREEN) value += (handoff && m.manaless ? 1000 : m.healer ? 700 : m.manaless ? 500 : 0);
            // Every Serenity tick refills mana, so a drained healer outranks
            // a manaless DPS: both healers ran dry by the second generation.
            if (c == GREEN && !emergency && NeedsGreenMana(m)) value += 1500;
            if (c == GREEN && m.tank) value -= 1500; // Reserve both tanks for red recovery/next phase.
            if (c == BLUE) value += m.ranged ? 400 : 0;
            if (c == RED)
                value += std::min(300.0f, float(m.maxHealth) / 100) +
                    (handoff ? (m.offtank ? 1200 : 0) : (m.feral && !m.offtank ? 1600 : m.offtank ? -200 : 0));
            if (value > score || (value == score && (!best || m.id < best))) { best = m.id; score = value; }
        }
        return best;
    }
    inline bool RedStepOut(uint32_t elapsed, uint32_t stacks, int32_t remaining, float health)
    {
        // Six five-second windows in a sixty-second phase give about thirty
        // native ticks. Begin the final exit at 29 to allow one in-flight tick
        // while the tank physically clears the cone. Never re-enter at the cap.
        return stacks >= 29 || (stacks >= 5 && remaining > 8000 && health > 60 && (elapsed % 10000) >= 5000);
    }
    // Banish slots: one spoke per bot around the boss. A 45-degree breath then
    // hits its target alone instead of a clump, and the healers sit as far
    // apart as the raid allows so no single breath can reach both.
    inline std::vector<uint64_t> BanishOrder(std::vector<Member> const& roster)
    {
        std::vector<uint64_t> healers, others;
        for (Member const& m : roster) (m.healer ? healers : others).push_back(m.id);
        std::vector<uint64_t> order(roster.size(), 0);
        for (size_t i = 0; i < healers.size(); ++i) order[i * order.size() / healers.size()] = healers[i];
        size_t next = 0;
        for (uint64_t& slot : order)
            if (!slot) slot = others[next++];
        return order;
    }
    inline float BanishAngle(size_t index, size_t count) { return index * 2 * PI / std::max<size_t>(1, count); }
} }
