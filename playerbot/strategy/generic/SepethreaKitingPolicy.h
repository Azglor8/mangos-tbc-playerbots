#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>
#include <utility>

// Pure geometry shared by the live encounter and standalone regression tests.
namespace ai { namespace Mechanar { namespace Kiting
{
    struct Point { float x, y; };
    inline float Distance(Point a, Point b)
    {
        float x = a.x - b.x, y = a.y - b.y;
        return std::sqrt(x * x + y * y);
    }
    inline Point Towards(Point from, Point to, float distance)
    {
        float length = Distance(from, to);
        if (length < 0.001f) return from;
        float fraction = std::min(1.0f, distance / length);
        return {from.x + (to.x - from.x) * fraction, from.y + (to.y - from.y) * fraction};
    }
    struct Danger
    {
        Point position;
        Point victim;
        float speed;
        float radius;
        bool chasingBot;
        float stationaryFor = 0.0f;
        float lifetime = 60.0f;
        float damagePerSecond = 1000.0f;
        std::vector<Point> victimPath;
        float victimSpeed = 0.0f;
        bool createsTrail = false;
    };
    inline float CastWindow(Point bot, std::vector<Danger> const& dangers)
    {
        float window = 60.0f;
        for (Danger const& danger : dangers)
        {
            float clearance = Distance(bot, danger.position) - danger.radius;
            if (clearance <= 0.0f) return 0.0f;
            // Conservative: even another player's flame might turn towards us.
            if (danger.speed > 0.01f)
                window = std::min(window, danger.stationaryFor + clearance / danger.speed);
        }
        return window;
    }
    inline bool CanFinishCast(float window, float castSeconds)
    {
        return window > castSeconds + 1.25f;
    }
    inline float PathLength(std::vector<Point> const& path)
    {
        float length = 0;
        for (size_t i = 1; i < path.size(); ++i) length += Distance(path[i-1], path[i]);
        return length;
    }
    inline Point AtTime(std::vector<Point> const& path, float speed, float seconds)
    {
        if (path.empty()) return {0, 0};
        float remaining = std::max(0.0f, seconds) * speed;
        for (size_t i = 1; i < path.size(); ++i)
        {
            float length = Distance(path[i-1], path[i]);
            if (remaining <= length) return Towards(path[i-1], path[i], remaining);
            remaining -= length;
        }
        return path.back();
    }
    struct Traffic
    {
        std::vector<Point> path;
        float speed = 0;
        float radius = 3.0f;
        bool healer = false;
    };
    struct Evaluation
    {
        float exposure = 0;
        float collision = 0;
        float clearance = 100;
        float endClearance = 100;
        float duration = 0;
        bool escaped = true;
        bool valid = false;
        bool newContact = false;
        bool newCollision = false;
        float endCollision = 0;
    };
    // The same time-based simulation drives route selection and emergency rechecks.
    // Keeping a constant overlap is exposure, never a "safe" route.
    inline Evaluation Evaluate(std::vector<Point> const& path, float speed,
        std::vector<Danger> dangers, std::vector<Traffic> const& traffic = {}, float horizon = 6.0f)
    {
        Evaluation result;
        if (path.size() < 2 || speed < 0.1f || PathLength(path) < 0.1f) return result;
        result.valid = true;
        result.duration = horizon; // Include waiting at an endpoint: short dead ends are not safe continuations.
        std::vector<float> initial;
        for (auto const& d : dangers) initial.push_back(Distance(path.front(),d.position)-d.radius);
        struct ProjectedPatch { Point position; float born; bool newContact; };
        std::vector<ProjectedPatch> trail;
        float nextTrail = 1.0f;
        float time = 0;
        while (time < result.duration)
        {
            float dt = std::min(0.2f, result.duration - time);
            time += dt;
            Point bot = AtTime(path, speed, time);
            float endClearance = 100;
            for (size_t index=0; index<dangers.size(); ++index)
            {
                Danger& d=dangers[index];
                if (time >= d.lifetime) continue;
                float movingTime = std::max(0.0f, time - std::max(time - dt, d.stationaryFor));
                // Inferno expiry may retarget anyone: conservatively approach this bot.
                Point victim = (d.chasingBot || d.stationaryFor > 0) ? bot :
                    (d.victimPath.empty() ? d.victim : AtTime(d.victimPath, d.victimSpeed, time));
                d.position = Towards(d.position, victim, d.speed * movingTime);
                if (d.createsTrail && movingTime>0 && time+0.001f>=nextTrail)
                    trail.push_back({d.position,time,initial[index]>=0});
                float clearance = Distance(bot, d.position) - d.radius;
                result.clearance = std::min(result.clearance, clearance);
                endClearance = std::min(endClearance, clearance);
                if (clearance < 0)
                {
                    result.newContact |= initial[index]>=0;
                    result.exposure += dt * d.damagePerSecond * (1.0f + std::min(1.0f, -clearance / d.radius));
                }
            }
            for (auto const& patch : trail)
                if (time-patch.born<6.0f && Distance(bot,patch.position)<6.5f)
                { result.exposure+=dt*875.0f; result.newContact |= patch.newContact; }
            if (time+0.001f>=nextTrail) nextTrail+=1.0f;
            result.endCollision=0;
            for (Traffic const& other : traffic)
            {
                if (other.path.empty()) continue;
                float gap = Distance(bot, AtTime(other.path, other.speed, time));
                if (gap < other.radius)
                {
                    result.newCollision |= Distance(path.front(),other.path.front())>=other.radius;
                    result.endCollision=std::max(result.endCollision,other.radius-gap);
                    result.collision += dt * (other.radius - gap) * (other.healer ? 2.0f : 1.0f);
                }
            }
            result.endClearance = endClearance;
        }
        result.escaped = result.endClearance >= 0;
        return result;
    }
    // Survival and time-separated corridors take precedence over role preferences.
    inline bool Better(Evaluation const& a, float preferenceA, Evaluation const& b, float preferenceB)
    {
        if (!a.valid) return false;
        if (!b.valid) return true;
        bool safeA = a.exposure < 1.0f, safeB = b.exposure < 1.0f;
        if (safeA != safeB) return safeA;
        if (!safeA && std::abs(a.exposure - b.exposure) > 150.0f) return a.exposure < b.exposure;
        if (a.escaped != b.escaped) return a.escaped;
        if ((a.collision<0.1f)!=(b.collision<0.1f)) return a.collision<0.1f;
        if (std::abs(a.collision - b.collision) > 0.5f) return a.collision < b.collision;
        return preferenceA > preferenceB;
    }
    inline float PointSegmentDistance(Point p, Point a, Point b)
    {
        float dx = b.x - a.x, dy = b.y - a.y;
        float length2 = dx * dx + dy * dy;
        if (length2 < 0.001f) return Distance(p, a);
        float t = std::max(0.0f, std::min(1.0f, ((p.x - a.x) * dx + (p.y - a.y) * dy) / length2));
        return Distance(p, {a.x + dx * t, a.y + dy * t});
    }
    inline float CorridorSeparation(Point a, Point b, Point c, Point d)
    {
        auto cross = [](Point p, Point q, Point r) { return (q.x-p.x)*(r.y-p.y)-(q.y-p.y)*(r.x-p.x); };
        if (cross(a,b,c) * cross(a,b,d) < 0 && cross(c,d,a) * cross(c,d,b) < 0) return 0;
        return std::min(std::min(PointSegmentDistance(a,c,d), PointSegmentDistance(b,c,d)),
            std::min(PointSegmentDistance(c,a,b), PointSegmentDistance(d,a,b)));
    }
    // Reject unsafe crossings, but permit a monotonic escape from an existing overlap.
    inline float RouteClearance(std::vector<Point> const& path, float botSpeed,
        std::vector<Danger> dangers)
    {
        if (path.size() < 2 || botSpeed < 0.1f) return -10000.0f;
        std::vector<float> previous;
        for (Danger const& d : dangers) previous.push_back(Distance(path.front(), d.position) - d.radius);
        std::vector<float> const initial = previous;
        float minimum = 100.0f;
        float totalLength = 0.0f;
        for (size_t segment = 1; segment < path.size(); ++segment)
        {
            Point start = path[segment - 1], end = path[segment];
            float length = Distance(start, end);
            totalLength += length;
            int samples = std::max(1, static_cast<int>(std::ceil(length / 1.0f)));
            for (int step = 1; step <= samples; ++step)
            {
                float fraction = static_cast<float>(step) / samples;
                Point bot = {start.x + (end.x - start.x) * fraction, start.y + (end.y - start.y) * fraction};
                float dt = length / samples / botSpeed;
                for (size_t i = 0; i < dangers.size(); ++i)
                {
                    Danger& d = dangers[i];
                    d.position = Towards(d.position, d.chasingBot ? bot : d.victim, d.speed * dt);
                    float clearance = Distance(bot, d.position) - d.radius;
                    if (clearance < 0.0f && (previous[i] >= 0.0f || clearance < previous[i] - 0.05f ||
                        clearance < initial[i] - 0.05f))
                        return -10000.0f;
                    previous[i] = clearance;
                    minimum = std::min(minimum, clearance);
                }
            }
        }
        return totalLength > 0.1f ? minimum : -10000.0f;
    }
}}}
