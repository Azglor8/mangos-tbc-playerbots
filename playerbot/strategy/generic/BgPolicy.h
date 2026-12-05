#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

// Pure battleground "director" rules (WSG / AB / AV / EotS): team-level
// objective assignment, posture, BG kill ranking, peel and healer-follow
// thresholds. No game headers: contrib/tests/BgPolicyChecks.cpp compiles this
// file on its own. Game side: BgDirector.h/.cpp. Documentation:
// Server_Commands/BG_Director_Strategy.md.
//
// Re-implementation (TBC APIs, no copied code) of the algorithm of the
// lathcf/azerothcore-playerbots-docker-automated battleground director.
// Choke seats are not ported (they need hand-verified coordinates).
namespace ai { namespace BgPolicy
{
    // ------------------------------------------------------------ vocabulary
    enum class Kind { None, Warsong, Arathi, Alterac, Eye };
    enum class Job { None, Guard, Assault, EscortFc, ChaseFc, Reinforce, Roam };
    enum class Stance { OnFlag, Stage };
    enum class Role { Melee, Ranged, Heal, Tank };
    enum class Posture { Offensive, Balanced, Defensive };
    enum class Owner { Neutral, Us, Enemy };
    enum class Side { Neutral, Alliance, Horde };

    struct Params
    {
        int guardMin = 2;
        int guardMaxPct = 50;
        uint32_t contestMs = 30000;
        float contestDist = 300.f;
        int escortN = 2;
        int chaseN = 3;
        int reinforceMax = 4;
        int squadSize = 4;
        int squadMinPresent = 3;
        uint32_t stageTimeoutMs = 20000;
        uint32_t refocusCdMs = 45000;
        int roamPct = 15;
        uint32_t openingMs = 60000;
        float humanGuardRadius = 40.f;
        float stageRadius = 20.f;
        float stageBackoff = 60.f;     // staging point distance from the objective toward home
        float nearRadius = 40.f;       // census radius around an objective
        // Score margins (our - their) that flip the posture, per battleground.
        float marginWs = 1.f, marginAb = 300.f, marginAv = 150.f, marginEy = 300.f;
        int avEndgameTowers = 2;       // AV: stock logic (boss kill) takes over at or below this many enemy towers
    };

    // ------------------------------------------------------- objective data
    // Coordinates are 2D yards on the BG map (z only for movement). Verified
    // against tbcmangos.gameobject (AB banners 180087..180091, EotS capture
    // points 184080..184083 and flag 184141) and tbcmangos.ai_playerbot_named_location
    // (AV). WSG flag rooms come from the existing BattleGroundTactics constants.
    struct ObjectiveDef
    {
        int id;                 // core node index (event1) where one exists; equals the vector index
        char const* name;
        float x, y, z;
        Side home;              // fixed owner side for WSG bases / AV towers
        bool tower;             // AV bunkers & towers: assaulted = destroyed
        bool flag;              // WSG flag room / EotS centre flag
    };

    inline std::vector<ObjectiveDef> const& Objectives(Kind k)
    {
        static std::vector<ObjectiveDef> const none;
        // WSG: 0 = Alliance flag room, 1 = Horde flag room.
        static std::vector<ObjectiveDef> const ws = {
            {0, "Alliance flag room", 1539.219f, 1481.747f, 352.458f, Side::Alliance, false, true},
            {1, "Horde flag room",     915.958f, 1433.925f, 346.193f, Side::Horde,    false, true},
        };
        // AB: core node order stables, blacksmith, farm, lumber mill, gold mine.
        static std::vector<ObjectiveDef> const ab = {
            {0, "Stables",    1166.790f, 1200.130f,  -56.709f, Side::Neutral, false, false},
            {1, "Blacksmith",  977.016f, 1046.620f,  -44.809f, Side::Neutral, false, false},
            {2, "Farm",        806.182f,  874.272f,  -55.994f, Side::Neutral, false, false},
            {3, "Lumber Mill", 856.142f, 1148.900f,   11.185f, Side::Neutral, false, false},
            {4, "Gold Mine",  1146.920f,  848.178f, -110.917f, Side::Neutral, false, false},
        };
        // EotS: core node order Fel Reaver, Blood Elf, Draenei, Mage; 4 = centre flag.
        static std::vector<ObjectiveDef> const ey = {
            {0, "Fel Reaver Ruins", 2024.600f, 1742.820f, 1195.160f, Side::Neutral, false, false},
            {1, "Blood Elf Tower",  2050.490f, 1372.240f, 1194.560f, Side::Neutral, false, false},
            {2, "Draenei Ruins",    2301.010f, 1386.930f, 1197.180f, Side::Neutral, false, false},
            {3, "Mage Tower",       2282.120f, 1760.010f, 1189.710f, Side::Neutral, false, false},
            {4, "Centre flag",      2174.780f, 1569.050f, 1160.360f, Side::Neutral, false, true},
        };
        // AV: core node ids 0..14 (BG_AV_NODES_*).
        static std::vector<ObjectiveDef> const av = {
            { 0, "Stormpike Aid Station",    638.6f,  -32.4f,  46.1f, Side::Alliance, false, false},
            { 1, "Stormpike Graveyard",      669.0f, -294.1f,  30.3f, Side::Alliance, false, false},
            { 2, "Stonehearth Graveyard",     77.5f, -404.6f,  46.8f, Side::Alliance, false, false},
            { 3, "Snowfall Graveyard",      -202.3f, -113.2f,  78.5f, Side::Neutral,  false, false},
            { 4, "Iceblood Graveyard",      -612.7f, -396.7f,  60.9f, Side::Horde,    false, false},
            { 5, "Frostwolf Graveyard",    -1082.5f, -346.6f,  55.0f, Side::Horde,    false, false},
            { 6, "Frostwolf Relief Hut",   -1402.2f, -307.5f,  89.4f, Side::Horde,    false, false},
            { 7, "Dun Baldar South Bunker",  553.8f,  -78.7f,  51.9f, Side::Alliance, true,  false},
            { 8, "Dun Baldar North Bunker",  674.0f, -143.1f,  63.7f, Side::Alliance, true,  false},
            { 9, "Icewing Bunker",           203.2f, -360.3f,  56.4f, Side::Alliance, true,  false},
            {10, "Stonehearth Bunker",      -152.4f, -441.6f,  40.4f, Side::Alliance, true,  false},
            {11, "Iceblood Tower",          -571.9f, -262.8f,  75.0f, Side::Horde,    true,  false},
            {12, "Tower Point",             -768.1f, -362.7f,  90.9f, Side::Horde,    true,  false},
            {13, "East Frostwolf Tower",   -1302.9f, -317.0f, 113.9f, Side::Horde,    true,  false},
            {14, "West Frostwolf Tower",   -1297.7f, -266.7f, 114.2f, Side::Horde,    true,  false},
        };
        switch (k)
        {
            case Kind::Warsong: return ws;
            case Kind::Arathi:  return ab;
            case Kind::Eye:     return ey;
            case Kind::Alterac: return av;
            default:            return none;
        }
    }

    inline float MarginFor(Params const& p, Kind k)
    {
        switch (k)
        {
            case Kind::Warsong: return p.marginWs;
            case Kind::Arathi:  return p.marginAb;
            case Kind::Alterac: return p.marginAv;
            case Kind::Eye:     return p.marginEy;
            default:            return 1.f;
        }
    }

    inline float Dist2(float ax, float ay, float bx, float by)
    {
        float const dx = ax - bx, dy = ay - by;
        return std::sqrt(dx * dx + dy * dy);
    }

    // Point `dist` yards from (x, y) toward home.
    inline void StagingPoint(float x, float y, float homeX, float homeY, float dist, float& ox, float& oy)
    {
        float const d = Dist2(x, y, homeX, homeY);
        if (d < 1.f || d <= dist) { ox = x; oy = y; return; }
        ox = x + (homeX - x) / d * dist;
        oy = y + (homeY - y) / d * dist;
    }

    // Deterministic per-bot spread around a post so guards do not stack.
    inline void PostOffset(uint64_t key, float& dx, float& dy)
    {
        uint64_t const h = key * 0x9E3779B97F4A7C15ull;
        float const angle = float((h >> 20) % 360) * 3.14159265f / 180.f;
        float const radius = 3.f + float((h >> 40) % 5);
        dx = std::cos(angle) * radius;
        dy = std::sin(angle) * radius;
    }

    // ----------------------------------------------------------- engine I/O
    struct BotIn
    {
        uint64_t key = 0;
        bool alive = true, inCombat = false, human = false, isFc = false;
        Role role = Role::Melee;
        float x = 0.f, y = 0.f;
    };

    struct ObjIn
    {
        int id = 0;
        float x = 0.f, y = 0.f;
        Owner owner = Owner::Neutral;
        int friendlyNear = 0, enemyNear = 0;
        bool enemySeen = false;
        uint32_t lastEnemySeenMs = 0;
        float stageX = 0.f, stageY = 0.f;
        bool dead = false;
    };

    struct FlagIn
    {
        bool ourAlive = false, enemyAlive = false;       // our / enemy flag carrier alive
        float ourX = 0.f, ourY = 0.f, enemyX = 0.f, enemyY = 0.f;
    };

    struct Assignment
    {
        Job job = Job::None;
        Stance stance = Stance::OnFlag;
        int objectiveId = -1;
        int squadId = -1;
        float x = 0.f, y = 0.f;
        uint32_t epoch = 0;
    };

    struct Squad { int objectiveId = -1; uint32_t stageStartMs = 0; bool pushing = false; };

    struct TeamState
    {
        Posture posture = Posture::Balanced;
        Posture pending = Posture::Balanced;
        int pendingTicks = 0;
        std::map<uint64_t, Assignment> assign;
        std::map<int, Squad> squads;
        int nextSquadId = 1;
        std::map<int, uint32_t> lostAtMs;
        std::map<int, Owner> lastOwner;
        uint32_t epoch = 0;
    };

    // ------------------------------------------------------------- posture
    // Hysteresis: a flip needs two consecutive ticks agreeing on the candidate.
    // Frozen during the opening window.
    inline Posture ComputePosture(TeamState& t, float scoreDiff, float margin, int objMargin,
                                  uint32_t nowMs, uint32_t openingMs)
    {
        if (nowMs < openingMs) return t.posture;
        Posture desired = Posture::Balanced;
        if (scoreDiff < -margin || objMargin < 0) desired = Posture::Offensive;
        else if (scoreDiff > margin && objMargin >= 0) desired = Posture::Defensive;

        if (desired == t.posture) { t.pendingTicks = 0; t.pending = t.posture; return t.posture; }
        if (t.pendingTicks > 0 && t.pending == desired) ++t.pendingTicks;
        else { t.pending = desired; t.pendingTicks = 1; }
        if (t.pendingTicks >= 2) { t.posture = desired; t.pendingTicks = 0; }
        return t.posture;
    }

    // AV: once few enemy towers stand, the stock logic (generals) takes over.
    inline bool AvEndgameActive(int enemyLiveTowers, int threshold) { return enemyLiveTowers <= threshold; }

    // ---------------------------------------------------------- the engine
    namespace detail
    {
        inline int GuardBase(Params const& p, Posture post)
        {
            float f = 1.f;
            if (post == Posture::Defensive) f = 1.5f;
            else if (post == Posture::Offensive) f = 0.5f;
            return std::max(1, int(std::lround(float(p.guardMin) * f)));
        }
        inline bool Fresh(uint32_t nowMs, uint32_t atMs, uint32_t windowMs) { return nowMs >= atMs && nowMs - atMs <= windowMs; }
    }

    // Rewrites t.assign for every bot of the team. Returns the number of bots
    // that received a director job (not None/Roam).
    inline int Tick(TeamState& t, std::vector<BotIn> const& bots, std::vector<ObjIn> const& objs,
                    FlagIn const& flags, Params const& p, uint32_t nowMs)
    {
        auto findObj = [&](int id) -> ObjIn const* { for (ObjIn const& o : objs) if (o.id == id) return &o; return nullptr; };
        auto findBot = [&](uint64_t key) -> BotIn const* { for (BotIn const& b : bots) if (b.key == key) return &b; return nullptr; };

        // 0. ownership bookkeeping
        for (ObjIn const& o : objs)
        {
            auto it = t.lastOwner.find(o.id);
            if (it != t.lastOwner.end() && it->second == Owner::Us && o.owner != Owner::Us)
                t.lostAtMs[o.id] = nowMs;
            t.lastOwner[o.id] = o.owner;
        }

        // 1. prune assignments of bots no longer present
        for (auto it = t.assign.begin(); it != t.assign.end();)
            it = findBot(it->first) ? std::next(it) : t.assign.erase(it);

        std::map<uint64_t, Assignment> prev = t.assign;       // last tick, for epochs / stickiness
        std::map<uint64_t, Assignment> next;
        std::vector<BotIn const*> pool;
        int combatLiving = 0;

        // 2. pool
        for (BotIn const& b : bots)
        {
            if (b.human || b.isFc) { continue; }
            auto old = prev.find(b.key);
            if (!b.alive || b.inCombat)
            {
                if (old != prev.end()) next[b.key] = old->second;
                if (b.alive) ++combatLiving;
                continue;
            }
            if (int(b.key % 100) < p.roamPct)
            {
                Assignment a; a.job = Job::Roam; next[b.key] = a;
                continue;
            }
            pool.push_back(&b);
        }

        auto removeFromPool = [&](uint64_t key) { pool.erase(std::remove_if(pool.begin(), pool.end(),
            [&](BotIn const* b) { return b->key == key; }), pool.end()); };
        auto nearestPool = [&](float x, float y, bool healerFirst) -> BotIn const*
        {
            BotIn const* best = nullptr; float bd = 1e30f;
            for (BotIn const* b : pool)
            {
                float d = Dist2(b->x, b->y, x, y);
                if (healerFirst && b->role == Role::Heal) d -= 1e6f;
                if (d < bd) { bd = d; best = b; }
            }
            return best;
        };

        // 3. guards
        std::vector<ObjIn const*> held;
        std::vector<ObjIn const*> enemyHeld;
        for (ObjIn const& o : objs)
        {
            if (o.owner == Owner::Us && !o.dead) held.push_back(&o);
            if (o.owner == Owner::Enemy && !o.dead) enemyHeld.push_back(&o);
        }
        auto exposure = [&](ObjIn const* o)
        {
            float best = 1e9f;
            for (ObjIn const* e : enemyHeld) best = std::min(best, Dist2(o->x, o->y, e->x, e->y));
            return best;
        };
        std::stable_sort(held.begin(), held.end(), [&](ObjIn const* a, ObjIn const* b) { return exposure(a) < exposure(b); });

        int const assignable = int(pool.size()) + combatLiving;
        int const budget = std::max(int(held.size()), assignable * p.guardMaxPct / 100);
        int const base = detail::GuardBase(p, t.posture);
        std::vector<int> quota(held.size(), 0), baseQ(held.size(), 0);
        for (size_t i = 0; i < held.size(); ++i)
        {
            ObjIn const* o = held[i];
            int q = base;
            baseQ[i] = base;
            bool contested = (o->enemySeen && detail::Fresh(nowMs, o->lastEnemySeenMs, p.contestMs)) || exposure(o) < p.contestDist;
            if (contested) ++q;
            int humans = 0;
            for (BotIn const& b : bots)
                if (b.human && b.alive && Dist2(b.x, b.y, o->x, o->y) <= p.humanGuardRadius) ++humans;
            quota[i] = std::max(0, q - humans);
        }
        auto total = [&] { int s = 0; for (int q : quota) s += q; return s; };
        for (int tier = 1; tier <= 3 && total() > budget; ++tier)
        {
            for (int i = int(held.size()) - 1; i >= 0 && total() > budget; --i)
            {
                int cap = tier == 1 ? baseQ[size_t(i)] : (tier == 2 ? p.guardMin : 1);
                quota[size_t(i)] = std::min(quota[size_t(i)], cap);
            }
        }
        for (size_t i = 0; i < held.size(); ++i)
        {
            ObjIn const* o = held[i];
            int kept = 0;
            for (auto const& kv : next)
                if (kv.second.job == Job::Guard && kv.second.objectiveId == o->id) ++kept;
            // sticky: previous guards of this post first
            std::vector<uint64_t> sticky;
            for (BotIn const* b : pool)
            {
                auto old = prev.find(b->key);
                if (old != prev.end() && old->second.job == Job::Guard && old->second.objectiveId == o->id) sticky.push_back(b->key);
            }
            for (uint64_t key : sticky)
            {
                if (kept >= quota[i]) break;
                Assignment a; a.job = Job::Guard; a.stance = Stance::OnFlag; a.objectiveId = o->id; next[key] = a;
                removeFromPool(key); ++kept;
            }
            while (kept < quota[i])
            {
                BotIn const* b = nearestPool(o->x, o->y, false);
                if (!b) break;
                Assignment a; a.job = Job::Guard; a.stance = Stance::OnFlag; a.objectiveId = o->id; next[b->key] = a;
                removeFromPool(b->key); ++kept;
            }
        }

        // 4. flag jobs
        if (flags.ourAlive)
        {
            for (int n = 0; n < p.escortN; ++n)
            {
                BotIn const* b = nearestPool(flags.ourX, flags.ourY, n == 0);
                if (!b) break;
                Assignment a; a.job = Job::EscortFc; a.stance = Stance::OnFlag; next[b->key] = a;
                removeFromPool(b->key);
            }
        }
        if (flags.enemyAlive)
        {
            for (int n = 0; n < p.chaseN; ++n)
            {
                BotIn const* b = nearestPool(flags.enemyX, flags.enemyY, false);
                if (!b) break;
                Assignment a; a.job = Job::ChaseFc; a.stance = Stance::OnFlag; next[b->key] = a;
                removeFromPool(b->key);
            }
        }

        // 5. reinforce outnumbered posts
        for (ObjIn const* o : held)
        {
            if (o->enemyNear <= o->friendlyNear) continue;
            int need = std::min(o->enemyNear - o->friendlyNear + 1, p.reinforceMax);
            while (need-- > 0)
            {
                BotIn const* b = nearestPool(o->x, o->y, false);
                if (!b) break;
                Assignment a; a.job = Job::Reinforce; a.stance = Stance::OnFlag; a.objectiveId = o->id; next[b->key] = a;
                removeFromPool(b->key);
            }
        }

        // 6a. dissolve squads
        std::map<int, int> livingMembers;            // squad id -> living members last tick
        for (auto const& kv : prev)
        {
            if (kv.second.squadId < 0) continue;
            BotIn const* b = findBot(kv.first);
            if (b && b->alive) ++livingMembers[kv.second.squadId];
        }
        for (auto it = t.squads.begin(); it != t.squads.end();)
        {
            ObjIn const* o = findObj(it->second.objectiveId);
            if (!o || o->owner == Owner::Us || o->dead || livingMembers[it->first] == 0) it = t.squads.erase(it);
            else ++it;
        }

        // 6b. focus
        ObjIn const* focus = nullptr;
        if (!pool.empty())
        {
            float cx = 0.f, cy = 0.f;
            for (BotIn const* b : pool) { cx += b->x; cy += b->y; }
            cx /= float(pool.size()); cy /= float(pool.size());
            float bestScore = 1e30f;
            for (ObjIn const& o : objs)
            {
                if (o.owner == Owner::Us || o.dead) continue;
                auto lost = t.lostAtMs.find(o.id);
                if (lost != t.lostAtMs.end() && detail::Fresh(nowMs, lost->second, p.refocusCdMs)) continue;
                float const score = float(o.enemyNear) * 3.f + Dist2(cx, cy, o.x, o.y) / 100.f;
                if (score < bestScore) { bestScore = score; focus = &o; }
            }
        }

        // 6c. survivors keep their squad
        std::vector<uint64_t> leftovers;
        for (BotIn const* b : pool)
        {
            auto old = prev.find(b->key);
            if (old != prev.end() && old->second.squadId >= 0 && t.squads.count(old->second.squadId))
            {
                Assignment a = old->second;
                a.job = Job::Assault;
                next[b->key] = a;
            }
            else leftovers.push_back(b->key);
        }

        // 6d. leftovers
        auto squadSize = [&](int id) { int n = 0; for (auto const& kv : next) if (kv.second.squadId == id) ++n; return n; };
        if (focus && !leftovers.empty())
        {
            std::vector<int> onFocus;
            for (auto const& kv : t.squads) if (kv.second.objectiveId == focus->id) onFocus.push_back(kv.first);
            if (!onFocus.empty() && int(leftovers.size()) < p.squadSize)
            {
                for (uint64_t key : leftovers)
                {
                    int target = onFocus.front();
                    for (int id : onFocus) if (squadSize(id) < squadSize(target)) target = id;
                    Assignment a; a.job = Job::Assault; a.objectiveId = focus->id; a.squadId = target; next[key] = a;
                }
            }
            else
            {
                int const squads = (int(leftovers.size()) + p.squadSize - 1) / p.squadSize;
                std::vector<int> ids;
                for (int s = 0; s < squads; ++s)
                {
                    int const id = t.nextSquadId++;
                    Squad sq; sq.objectiveId = focus->id; sq.stageStartMs = nowMs;
                    t.squads[id] = sq; ids.push_back(id);
                }
                std::vector<uint64_t> healers, rest;
                for (uint64_t key : leftovers)
                {
                    BotIn const* b = findBot(key);
                    (b && b->role == Role::Heal ? healers : rest).push_back(key);
                }
                size_t rr = 0;
                for (std::vector<uint64_t>* group : {&healers, &rest})
                    for (uint64_t key : *group)
                    {
                        Assignment a; a.job = Job::Assault; a.objectiveId = focus->id; a.squadId = ids[rr++ % ids.size()];
                        next[key] = a;
                    }
            }
        }
        else if (!leftovers.empty())
        {
            for (uint64_t key : leftovers)
            {
                BotIn const* b = findBot(key);
                ObjIn const* best = nullptr; float bd = 1e30f;
                for (ObjIn const* o : held)
                {
                    float const d = Dist2(b->x, b->y, o->x, o->y);
                    if (d < bd) { bd = d; best = o; }
                }
                Assignment a;
                if (best) { a.job = Job::Guard; a.objectiveId = best->id; }
                else a.job = Job::Roam;
                next[key] = a;
            }
        }

        // 6e. squad stance and positions
        for (auto& sq : t.squads)
        {
            ObjIn const* o = findObj(sq.second.objectiveId);
            if (!o) continue;
            if (!sq.second.pushing)
            {
                int present = 0, living = 0;
                for (auto const& kv : next)
                {
                    if (kv.second.squadId != sq.first) continue;
                    BotIn const* b = findBot(kv.first);
                    if (!b || !b->alive) continue;
                    ++living;
                    if (Dist2(b->x, b->y, o->stageX, o->stageY) <= p.stageRadius) ++present;
                }
                if (present >= p.squadMinPresent || (living > 0 && present == living) ||
                    nowMs - sq.second.stageStartMs >= p.stageTimeoutMs)
                    sq.second.pushing = true;
            }
        }

        // positions + epochs
        int directed = 0;
        for (auto& kv : next)
        {
            Assignment& a = kv.second;
            if (a.squadId >= 0 && t.squads.count(a.squadId))
            {
                a.stance = t.squads[a.squadId].pushing ? Stance::OnFlag : Stance::Stage;
                ObjIn const* o = findObj(a.objectiveId);
                if (o) { a.x = a.stance == Stance::Stage ? o->stageX : o->x; a.y = a.stance == Stance::Stage ? o->stageY : o->y; }
            }
            else if ((a.job == Job::Guard || a.job == Job::Reinforce) && a.objectiveId >= 0)
            {
                ObjIn const* o = findObj(a.objectiveId);
                if (o) { float dx, dy; PostOffset(kv.first, dx, dy); a.x = o->x + dx; a.y = o->y + dy; }
            }
            else if (a.job == Job::EscortFc) { a.x = flags.ourX; a.y = flags.ourY; }
            else if (a.job == Job::ChaseFc) { a.x = flags.enemyX; a.y = flags.enemyY; }

            auto old = prev.find(kv.first);
            if (old != prev.end() && old->second.job == a.job && old->second.stance == a.stance &&
                old->second.objectiveId == a.objectiveId && old->second.squadId == a.squadId)
                a.epoch = old->second.epoch;
            else
                a.epoch = ++t.epoch;
            if (a.job != Job::None && a.job != Job::Roam) ++directed;
        }
        t.assign = next;
        return directed;
    }

    // ------------------------------------------------------------ kill rank
    struct Cand
    {
        bool isFc = false, capturing = false, siege = false;
        bool attackingMe = false, healer = false, unreachable = false, attacksProtectee = false;
        bool isHint = false, isVictim = false;
        float hpPct = 100.f, dist = 0.f;
    };

    struct RankParams
    {
        bool healerPriority = true;
        float healerMaxDist = 35.f;     // melee bots use healerRangeMelee (see HealerReach)
        float healerRangeMelee = 12.f, healerRangeRanged = 35.f;
        bool underPressure = false;
        float lowHpPct = 35.f;
        int pressureAttackers = 2;
        float pressureHpPct = 50.f;
    };

    inline float HealerReach(RankParams const& r, bool botIsMelee) { return botIsMelee ? r.healerRangeMelee : r.healerRangeRanged; }

    inline bool UnderPressure(RankParams const& r, int attackersOnMe, float myHpPct)
    {
        return attackersOnMe >= r.pressureAttackers || myHpPct < r.pressureHpPct;
    }

    // 1 = highest priority, 0 = not a target.
    inline int Tier(Cand const& c, RankParams const& r)
    {
        if (c.isFc || c.capturing || c.siege) return 1;
        if (c.attackingMe) return 2;
        if (c.healer && !c.unreachable && r.healerPriority && !r.underPressure && c.dist <= r.healerMaxDist) return 3;
        if (c.hpPct < r.lowHpPct) return 4;
        if (c.attacksProtectee) return 5;
        return 0;
    }

    // Index of the first candidate that is our victim and nearly dead, or -1.
    inline int CommitIndex(std::vector<Cand> const& cs, RankParams const& r)
    {
        for (size_t i = 0; i < cs.size(); ++i)
            if (cs[i].isVictim && cs[i].hpPct < r.lowHpPct) return int(i);
        return -1;
    }

    // Index of the best candidate or -1. Within a tier: team hint, current
    // victim, then nearest. A nearly dead victim is finished unless a tier-1
    // target (FC / capper / siege) exists.
    inline int Best(std::vector<Cand> const& cs, RankParams const& r)
    {
        int best = -1, bestTier = 99;
        for (size_t i = 0; i < cs.size(); ++i)
        {
            int const tier = Tier(cs[i], r);
            if (tier == 0) continue;
            if (best < 0 || tier < bestTier) { best = int(i); bestTier = tier; continue; }
            if (tier > bestTier) continue;
            Cand const& a = cs[i]; Cand const& b = cs[size_t(best)];
            if (a.isHint != b.isHint) { if (a.isHint) best = int(i); continue; }
            if (a.isVictim != b.isVictim) { if (a.isVictim) best = int(i); continue; }
            if (a.dist < b.dist) best = int(i);
        }
        if (best >= 0 && bestTier > 1)
        {
            int const commit = CommitIndex(cs, r);
            if (commit >= 0) return commit;
        }
        return best;
    }

    // --------------------------------------------------------- configuration
    // AiPlayerbot.BgDirector.* (PlayerbotAIConfig::LoadBgDirectorSettings). Off by default.
    struct DirectorConfig
    {
        bool enabled = false;
        bool log = false;
        uint32_t tickMs = 2000;
        uint32_t retargetCooldownMs = 3000;
        bool killRank = true, peel = true, healerFollow = true;
        float engageRange = 40.f;      // non-tier-1 kill targets farther than this are ignored
        Params params;
        RankParams rank;
    };

    // ----------------------------------------------------- peel & follow
    constexpr float kPeelRange = 15.f;
    constexpr float kHealerFollowDist = 20.f;     // healer farther than this from the squad anchor walks back
    constexpr float kHealerFollowStop = 10.f;     // ...to this distance

    inline bool PeelEligible(float dist, bool attackerIsMelee, bool attacksProtectee)
    {
        return attackerIsMelee && attacksProtectee && dist <= kPeelRange;
    }
    inline bool HealerNeedsFollow(float distToAnchor) { return distToAnchor > kHealerFollowDist; }

    // Retarget lockout so bots commit instead of flip-flopping.
    inline bool RetargetAllowed(uint32_t nowMs, uint32_t lastMs, uint32_t cooldownMs)
    {
        return lastMs == 0 || nowMs < lastMs || nowMs - lastMs >= cooldownMs;
    }
}}
