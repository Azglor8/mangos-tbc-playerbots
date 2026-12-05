#pragma once
#include "AI/ScriptDevAI/scripts/eastern_kingdoms/karazhan/ChessEventRules.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace ai { namespace ChessPolicy
{
    using namespace KarazhanChessRules;
    using Id = std::uint64_t;
    struct Point { float x = 0, y = 0; };
    inline float Distance(Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y); }
    struct Piece
    {
        Id id = 0, controller = 0;
        int side = -1;
        Kind kind = NONE;
        Point pos;
        float facing = 0, health = 100;
        int missing = 0;
        float moveRange = 8, attackRange = 8, healRange = 25, areaRange = 25, areaRadius = 6;
        bool empowered = false, moving = false, moveReady = true, primaryReady = true, secondaryReady = true;
    };
    struct Square
    {
        Id id = 0, occupied = 0, reserved = 0;
        Point pos;
        bool disabled = false, fire = false;
    };
    struct Fire { Point pos; float radius = 0; };
    struct Board
    {
        int side = 0;
        Id focus = 0;
        std::vector<Piece> pieces;
        std::vector<Square> squares;
        std::vector<Fire> fires;
    };
    inline Piece const* Find(Board const& b, Id id)
    {
        for (auto const& p : b.pieces) if (p.id == id) return &p;
        return nullptr;
    }
    inline Piece const* King(Board const& b, int side)
    {
        for (auto const& p : b.pieces) if (p.side == side && p.kind == KING) return &p;
        return nullptr;
    }
    inline bool Burning(Board const& b, Point point)
    {
        for (auto const& f : b.fires) if (Distance(point, f.pos) <= f.radius) return true;
        return false;
    }
    inline bool Available(Square const& s, Piece const& p)
    {
        return !s.disabled && !s.fire && !s.occupied && (!s.reserved || s.reserved == p.id) &&
            Distance(s.pos, p.pos) > 2 && Distance(s.pos, p.pos) <= p.moveRange - 0.15f;
    }
    // Movement is a delayed real spline. A safe landing alone is insufficient.
    inline bool RouteFireSafe(Board const& b, std::vector<Point> const& path)
    {
        if (path.size() < 2) return false;
        for (auto const& f : b.fires)
        {
            float previous = Distance(path.front(), f.pos);
            bool escaped = previous > f.radius;
            for (std::size_t segment = 1; segment < path.size(); ++segment)
            {
                Point from = path[segment - 1], to = path[segment];
                int steps = std::max(1, int(std::ceil(Distance(from, to) / 0.5f)));
                for (int i = 1; i <= steps; ++i)
                {
                    float t = float(i) / steps;
                    float d = Distance({from.x + t * (to.x - from.x), from.y + t * (to.y - from.y)}, f.pos);
                    if ((escaped && d <= f.radius) || (!escaped && d + 0.03f < previous)) return false;
                    escaped = escaped || d > f.radius;
                    previous = d;
                }
            }
            if (!escaped) return false;
        }
        return true;
    }
    inline bool FirePathSafe(Board const& b, Point from, Point to) { return RouteFireSafe(b, {from, to}); }
    inline float Danger(Board const& b, Point point)
    {
        float result = 0;
        for (auto const& p : b.pieces)
        {
            if (p.side == b.side) continue;
            float d = Distance(point, p.pos);
            float weight = p.kind == QUEEN ? 2 : p.kind == KING ? 2.2f : p.kind == ROOK ? 1.5f : 1;
            if (p.empowered) weight *= 2;
            if (d < 11) result += weight * (11 - d);
            if (p.kind == QUEEN && d < 20) result += 4;
        }
        return result;
    }
    inline Id Focus(Board const& b)
    {
        Piece const* ownKing = King(b, b.side);
        Id best = 0; float value = -1e9f;
        for (auto const& p : b.pieces)
        {
            if (p.side == b.side) continue;
            float score = p.kind == BISHOP ? 100.f : p.kind == QUEEN ? 75.f : p.kind == KING ? 65.f : 0.f;
            if (p.kind == KING && p.health < 20) score = 150;
            if (ownKing && ownKing->health < 50 && Distance(ownKing->pos, p.pos) < 11) score += 200;
            score += (100 - p.health) * 0.15f;
            if (p.id == b.focus) score += 12; // stable focus until a more urgent objective exists
            if (score > value || (score == value && p.id < best)) { value = score; best = p.id; }
        }
        return best;
    }
    inline Id AttackTarget(Board const& b, Piece const& p, float range)
    {
        Id best = 0; float value = -1e9f;
        Piece const* king = King(b, b.side);
        for (auto const& enemy : b.pieces)
        {
            float distance = Distance(p.pos, enemy.pos);
            if (enemy.side == p.side || distance > range - 0.15f) continue;
            float score = enemy.id == b.focus ? 100.f : enemy.kind == BISHOP ? 70.f : enemy.kind == QUEEN ? 55.f : enemy.kind == KING ? 50.f : 0.f;
            if (king && king->health < 50 && Distance(king->pos, enemy.pos) < 11) score += 120;
            score += (100 - enemy.health) * 0.2f - distance;
            if (score > value || (score == value && enemy.id < best)) { best = enemy.id; value = score; }
        }
        return best;
    }
    struct HealClaim { Id target = 0; int amount = 0; };
    inline Id HealTarget(Board const& b, Piece const& bishop, std::vector<HealClaim> const& claims)
    {
        Id best = 0; float value = 0;
        for (auto const& ally : b.pieces)
        {
            if (ally.side != bishop.side || Distance(ally.pos, bishop.pos) > bishop.healRange - 0.2f) continue;
            int missing = ally.missing;
            for (auto const& claim : claims) if (claim.target == ally.id) missing -= claim.amount;
            if (missing <= 0 || (missing < 4000 && ally.health > 75 && !Burning(b, ally.pos))) continue;
            float score = float(std::min(missing, 12000)) / 200;
            if (ally.kind == KING) score += 100 + (100 - ally.health) * 2;
            else if (ally.kind == QUEEN || ally.kind == BISHOP) score += 45;
            if (ally.health < 30) score += 100;
            score += Danger(b, ally.pos);
            if (score > value || (score == value && ally.id < best)) { value = score; best = ally.id; }
        }
        return best;
    }
    inline Id AreaTarget(Board const& b, Piece const& queen)
    {
        Id best = 0; float score = 0;
        for (auto const& target : b.pieces)
        {
            if (target.side == queen.side || Distance(queen.pos, target.pos) > queen.areaRange - 0.2f) continue;
            float total = 0;
            for (auto const& enemy : b.pieces)
                if (enemy.side != queen.side && Distance(target.pos, enemy.pos) < queen.areaRadius)
                    total += enemy.kind == KING ? 3 : enemy.kind == BISHOP ? 2.5f : enemy.kind == QUEEN ? 2 : 1;
            if (target.id == b.focus) total += 2;
            if (total > score || (total == score && target.id < best)) { best = target.id; score = total; }
        }
        return best;
    }
    inline Id FaceSquare(Board const& b, Piece const& p, Point toward)
    {
        float dx = toward.x - p.pos.x, dy = toward.y - p.pos.y;
        float length = std::hypot(dx, dy);
        if (length < 0.1f) return 0;
        Id best = 0; float value = -1;
        for (auto const& s : b.squares)
        {
            float d = Distance(p.pos, s.pos);
            if (d < 2 || d > 99) continue;
            float cosine = ((s.pos.x - p.pos.x) * dx + (s.pos.y - p.pos.y) * dy) / (d * length);
            if (cosine > value) { value = cosine; best = s.id; }
        }
        return value > 0.8f ? best : 0;
    }
    inline bool Faces(Piece const& p, Point toward, float halfDegrees)
    {
        float a = std::atan2(toward.y - p.pos.y, toward.x - p.pos.x) - p.facing;
        return std::abs(std::atan2(std::sin(a), std::cos(a))) <= halfDegrees * 0.01745329252f;
    }
    inline int Escapes(Board const& b, Piece const& p, Square const& landing)
    {
        int n = 0;
        Piece moved = p; moved.pos = landing.pos;
        for (auto const& s : b.squares)
            if (Available(s, moved) && FirePathSafe(b, landing.pos, s.pos)) ++n;
        return n;
    }
    inline Id MoveSquare(Board const& b, Piece const& p)
    {
        if (!p.moveReady || p.moving) return 0;
        bool fire = Burning(b, p.pos);
        Piece const* king = King(b, b.side);
        Piece const* focus = Find(b, b.focus);
        float originalDanger = Danger(b, p.pos);
        float baseline = -originalDanger * (p.kind == KING ? 4 : p.kind == BISHOP ? 2 : 0.6f);
        if (p.kind == KING || p.kind == BISHOP)
        {
            int escapes = 0;
            for (auto const& s : b.squares) if (Available(s, p) && FirePathSafe(b, p.pos, s.pos)) ++escapes;
            baseline += float(std::min(escapes, 3));
            for (auto const& ally : b.pieces)
                if (ally.side == p.side && ally.kind == BISHOP && ally.id != p.id && Distance(p.pos, ally.pos) < 24) baseline += 5;
        }
        Id best = 0; float value = -1e9f;
        for (auto const& s : b.squares)
        {
            if (!Available(s, p) || Burning(b, s.pos) || !FirePathSafe(b, p.pos, s.pos)) continue;
            float danger = Danger(b, s.pos);
            float score = -danger * (p.kind == KING ? 4 : p.kind == BISHOP ? 2 : 0.6f);
            if (fire) score += 1000 - Distance(p.pos, s.pos) * 2;
            else if (p.kind == KING)
            {
                // Preserve the king and several escape choices, rather than charging the far king.
                if (originalDanger < 5 && Escapes(b, p, s) < 2) continue;
                score += (originalDanger - danger) * 5;
                if (focus && p.health > 80 && Distance(p.pos, focus->pos) < 14)
                    score += Distance(p.pos, focus->pos) - std::abs(Distance(s.pos, focus->pos) - 8);
            }
            else if (p.kind == BISHOP)
            {
                float need = 0;
                for (auto const& ally : b.pieces)
                {
                    if (ally.side != p.side || (!ally.missing && ally.kind != KING)) continue;
                    float weight = ally.kind == KING ? 5.f : ally.kind == QUEEN ? 2.f : 1.f;
                    need += weight * (std::max(0.f, Distance(p.pos, ally.pos) - 22) - std::max(0.f, Distance(s.pos, ally.pos) - 22));
                }
                score += need;
            }
            else if (focus)
            {
                float desired = p.kind == QUEEN ? 16.f : 6.f;
                score += (std::abs(Distance(p.pos, focus->pos) - desired) - std::abs(Distance(s.pos, focus->pos) - desired)) * 3;
                if (p.kind == PAWN) score += Distance(p.pos, focus->pos) - Distance(s.pos, focus->pos);
            }
            if (p.kind == KING || p.kind == BISHOP)
            {
                for (auto const& ally : b.pieces)
                    if (ally.side == p.side && ally.kind == BISHOP && ally.id != p.id && Distance(s.pos, ally.pos) < 24) score += 5;
                score += float(std::min(Escapes(b, p, s), 3));
            }
            // Pawns must clear the initial escape/queen lanes even before an attack is in reach.
            if (p.kind == PAWN && king && Distance(p.pos, king->pos) < 9 && Distance(s.pos, king->pos) > Distance(p.pos, king->pos) + 2) score += 15;
            if (score > value || (score == value && s.id < best)) { value = score; best = s.id; }
        }
        return fire || value > baseline + 3 ? best : 0;
    }
} }
