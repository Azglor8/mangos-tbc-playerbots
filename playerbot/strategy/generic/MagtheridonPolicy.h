#pragma once
#include "GruulPolicy.h"
#include "HellfireWarderPolicy.h"
#include <array>
#include <functional>
#include <limits>
#include <utility>

// Pure Magtheridon (544) geometry, timing and cube-assignment rules. Values
// were read from the local tbcmangos world database and installed TBC DBCs on
// 13 Oct 2026; see ChangeLog/2026-10-13_Magtheridon_PlayerBots_Strategy.md.
namespace ai { namespace MagtheridonPolicy
{
    using GruulPolicy::Point; using GruulPolicy::Field; using GruulPolicy::Length; using GruulPolicy::Normal;
    using GruulPolicy::Safe; using GruulPolicy::Segment; using GruulPolicy::PI;

    // Leash centre from boss_magtheridon.cpp; Magtheridon spawns 2 yd west of it.
    constexpr Point CENTER{-16.683f, 2.345f};
    constexpr float FLOOR_Z = -0.41f;
    // Manticron Cubes (gameobject 181713), spawn order of the local DB.
    constexpr std::array<Point,5> CUBES{{{9.395f,23.239f},{-54.230f,2.328f},{-31.498f,-34.083f},{-31.795f,38.396f},{8.892f,-19.392f}}};
    constexpr size_t CUBE_COUNT = CUBES.size();

    // Cubes stand 33-39 yd from the centre, the six columns 46-50 yd.
    inline bool NavigationRoom(Point p) { return Length(p-CENTER) < 45.f; }
    inline bool CombatRoom(Point p) { return Length(p-CENTER) < 41.f; }

    // Blaze trap 181832: radius 5 (Conflagration 30757, 750/s for 8 s).
    // Debris 30632: radius 8, explodes for 87,500 (30631) after 5 s.
    constexpr float BLAZE_RADIUS = 5.f, DEBRIS_RADIUS = 8.f, MARGIN = 2.5f;

    // Spell lists 1725701/1725702: Blast Nova 55 s initial and repeat, 2 s cast
    // then a 10 s channel ticking every 2 s. Quake 40 s initial, 50 s repeat.
    constexpr uint32_t NOVA_INTERVAL = 55000, NOVA_LEAD = 12000, NOVA_GRACE = 20000;
    inline bool NovaWindow(uint32_t now, uint32_t next)
    {
        int32_t remaining = int32_t(next - now);
        return next && remaining <= int32_t(NOVA_LEAD) && remaining >= -int32_t(NOVA_GRACE);
    }
    // A missed prediction must not stage clickers forever: roll it forward.
    inline uint32_t RollNova(uint32_t now, uint32_t next)
    {
        while (next && int32_t(now - next) > int32_t(NOVA_GRACE)) next += NOVA_INTERVAL;
        return next;
    }

    enum Role : uint8_t { ROLE_TANK = 0, ROLE_RANGED, ROLE_MELEE, ROLE_HEALER };
    // penalty: extra cost (stranded on a ledge); locked: already channeling.
    struct Candidate { uint64_t id = 0; Point at; Role role = ROLE_RANGED; bool available = true; bool bot = true;
        float penalty = 0; bool locked = false; };
    // 27 Oct 2026 (12:27 pull): at 30% the ceiling collapse ends with Debris
    // Knockdown (36449, room-wide stun, ~2 s), cast on the same tick as the
    // Blast Nova that was due during the transition. Treating every stunned
    // owner as unavailable cleared all five cubes at the cast; the reassigned
    // owners were away from the cubes and only 3 clicked. A stun or fear that
    // ends within CUBE_CC_GRACE_MS keeps the owner; Mind Exhaustion never does.
    constexpr uint32_t CUBE_CC_GRACE_MS = 3000;
    inline bool CubeAvailable(bool window, bool clicking, bool exhausted, uint32_t controlRemainingMs)
    {
        return !window || clicking || (!exhausted && controlRemainingMs <= CUBE_CC_GRACE_MS);
    }
    // Ranged lose least damage at a cube; healers are needed on the tank.
    inline float RolePenalty(Role role) { return role == ROLE_RANGED ? 0.f : role == ROLE_MELEE ? 15.f : 40.f; }
    // 17 Oct (12:25 pull): Quake threw a cube owner 66 yd from its cube 15 s
    // before the Nova and it kept the cube. An owner now hands its cube to a
    // free bot that is CUBE_REBALANCE cheaper (never while it channels).
    constexpr float CUBE_REBALANCE = 12.f;
    inline float CubeScore(Candidate const& c, Point cube) { return Length(c.at - cube) + RolePenalty(c.role) + c.penalty; }
    // Sticky ownership: a still-eligible owner keeps its cube unless a free bot
    // is much closer; empty cubes take the nearest eligible bot. Tanks and real
    // players are never assigned.
    inline std::array<uint64_t,CUBE_COUNT> AssignCubes(std::array<uint64_t,CUBE_COUNT> owners,
        std::vector<Candidate> const& candidates, std::array<Point,CUBE_COUNT> const& cubes = CUBES)
    {
        auto eligible = [](Candidate const& c) { return c.bot && c.available && c.role != ROLE_TANK; };
        auto isUsed = [](std::vector<uint64_t> const& used, uint64_t id) { return std::find(used.begin(), used.end(), id) != used.end(); };
        std::array<bool,CUBE_COUNT> open{};
        std::vector<uint64_t> used;
        for (size_t i = 0; i < CUBE_COUNT; ++i)
        {
            bool keep = false;
            for (auto const& c : candidates)
                if (owners[i] && c.id == owners[i] && eligible(c) && !isUsed(used, c.id)) keep = true;
            if (keep) used.push_back(owners[i]); else { owners[i] = 0; open[i] = true; }
        }
        auto bestFree = [&](size_t i, float& best) -> Candidate const*
        {
            Candidate const* pick = nullptr; best = std::numeric_limits<float>::max();
            for (auto const& c : candidates)
            {
                if (!eligible(c) || isUsed(used, c.id)) continue;
                float score = CubeScore(c, cubes[i]);
                if (score < best || (score == best && pick && c.id < pick->id)) { best = score; pick = &c; }
            }
            return pick;
        };
        for (size_t i = 0; i < CUBE_COUNT; ++i)
        {
            if (!open[i]) continue;
            float best; Candidate const* pick = bestFree(i, best);
            if (pick) { owners[i] = pick->id; used.push_back(pick->id); }
        }
        for (size_t i = 0; i < CUBE_COUNT; ++i)
        {
            if (open[i] || !owners[i]) continue;
            Candidate const* owner = nullptr;
            for (auto const& c : candidates) if (c.id == owners[i]) owner = &c;
            if (!owner || owner->locked) continue;
            float best; Candidate const* pick = bestFree(i, best);
            if (!pick || best + CUBE_REBALANCE >= CubeScore(*owner, cubes[i])) continue;
            used.erase(std::find(used.begin(), used.end(), owners[i]));
            owners[i] = pick->id; used.push_back(pick->id);
        }
        return owners;
    }
    // A player Quake threw onto a ledge (z 10-37 above the flat floor on
    // 12:25): the navmesh has no path down, so it drops straight to the floor.
    constexpr float STRANDED_HEIGHT = 4.f, STRANDED_PENALTY = 15.f;
    inline bool Stranded(float z) { return z > FLOOR_Z + STRANDED_HEIGHT; }
    // Clicker spot: beside the cube on the room-centre side (still in casting range).
    inline Point CubeSpot(Point cube) { return cube + Normal(CENTER - cube) * 2.5f; }

    struct Band { float low = 0, high = 0, preferred = 0; };
    // Ranged stay outside Cleave/melee reach with a margin for a moving boss.
    inline Band RangedBand(float reach, float minimum, float maximum)
    {
        Band b; b.low = std::max(reach + 8.f, reach + minimum + 1.5f);
        b.high = std::max(b.low + 3.f, reach + maximum - 2.f);
        b.preferred = std::min(b.high - 1.f, b.low + 5.f);
        return b;
    }
    // Debris hits everyone within 8 yd of its target: spread ranged further in phase 3.
    inline float Spacing(bool collapse) { return collapse ? 9.5f : 5.f; }
    inline float CrowdPenalty(Point p, std::vector<Point> const& others, float spacing)
    {
        float score = 0;
        for (auto q : others) score += std::max(0.f, spacing - Length(p-q)) * 4.f;
        return score;
    }
    // Cleave is frontal: non-tank melee stands in Magtheridon's rear half.
    inline bool Behind(Point boss, float orientation, Point p)
    { return std::cos(std::atan2(p.y-boss.y, p.x-boss.x) - orientation) <= -.05f; }

    // Shortest way out of every hazard containing p. From an exact centre step
    // sideways around the room, keeping range and avoiding walls and the boss.
    inline Point EscapeDirection(std::vector<Field> const& fields, Point p)
    {
        Point side = p - CENTER; side = Length(side) < .05f ? Point{0,1} : Normal(Point{-side.y, side.x});
        Point sum{0,0};
        for (auto const& h : fields)
        {
            float d = Length(p - h.at);
            if (d >= h.radius) continue;
            Point out = d < .05f ? side : (p - h.at)*(1.f/d);
            sum = sum + out*(h.radius - d + .1f);
        }
        return Length(sum) < .001f ? side : Normal(sum);
    }
    // Damage permission against Magtheridon. He clears threat on release and
    // waits three seconds: everyone but the main tank holds for an opening.
    // 17 Oct (10:41 pull): an elemental shaman took him after a threat wipe.
    // Now the opening also waits for SNAP_THREAT on the main tank, and every
    // damage dealer keeps room for one BURST_THREAT crit below the pull line
    // (110% in melee, 130% at range). A detected wipe restarts the opening.
    constexpr uint32_t OPENING_HOLD_MS = 6000;
    constexpr float SNAP_THREAT = 4000.f, BURST_THREAT = 3000.f;
    inline bool ThreatAllowed(float own, float main, bool isMain, uint32_t sinceRelease, bool melee)
    {
        if (isMain) return true;
        if (sinceRelease < OPENING_HOLD_MS || main < SNAP_THREAT) return false;
        return own < main * (melee ? .85f : .90f) && own + BURST_THREAT < main * (melee ? 1.1f : 1.3f);
    }
    // A wipe of the boss's threat list: the main tank's threat collapsed.
    inline bool ThreatWiped(float before, float now) { return before >= 2000.f && now < before * .3f; }
    // 17 Oct (12:25 pull): heal threat was the only threat on him after the
    // wipe, so he took two healers within 4 s of release. During his 3 s
    // attack delay (+1 s), until the main tank has OPENING_HEAL_THREAT, healers
    // only heal players below OPENING_HEAL_HP.
    constexpr uint32_t OPENING_HEAL_HOLD_MS = 4000;
    constexpr float OPENING_HEAL_THREAT = 1000.f, OPENING_HEAL_HP = 50.f;
    inline bool OpeningHealHold(uint32_t sinceRelease, float mainThreat, float targetHp)
    {
        return sinceRelease < OPENING_HEAL_HOLD_MS && mainThreat < OPENING_HEAL_THREAT && targetHp >= OPENING_HEAL_HP;
    }
    // Quake (30657): 40 s after release, then every 50 s; Magtheridon stuns
    // himself for 7 s and each 1 s tick may knock players back (no casting).
    // The tank is topped up before it and before Blast Nova.
    constexpr uint32_t QUAKE_INITIAL = 40000, QUAKE_INTERVAL = 50000, QUAKE_LEAD = 8000;
    inline bool QuakeSoon(uint32_t now, uint32_t next)
    {
        int32_t remaining = int32_t(next - now);
        return next && remaining <= int32_t(QUAKE_LEAD) && remaining >= -7000;
    }
    inline uint32_t RollQuake(uint32_t now, uint32_t next)
    {
        while (next && int32_t(now - next) > 10000) next += QUAKE_INTERVAL;
        return next;
    }
    // Healers stay within this of Magtheridon (the tank is in his melee range)
    // and within HEAL_KEEP of the main tank. Before 17 Oct the band used the
    // 125 yd "heal" config distance, so healers stayed 35-45 yd away.
    constexpr float HEALER_BOSS_RANGE = 30.f, HEAL_KEEP = 34.f;
    // Main-tank top-off: urgent below TANK_URGENT_HP, and up to TANK_TOPOFF_HP
    // ahead of Quake/Nova; at most TANK_HEALERS healers on him at once then.
    constexpr float TANK_URGENT_HP = 60.f, TANK_TOPOFF_HP = 95.f;
    constexpr int TANK_HEALERS = 2;
    inline bool TankHealNeeded(float hp, bool soon, int healersOnTank)
    {
        if (hp < TANK_URGENT_HP) return true;
        return soon && hp < TANK_TOPOFF_HP && healersOnTank < TANK_HEALERS;
    }
    // Before (27 Oct 2026):
    // if (main && quakeSoon) return 900 + int(100-hp);
    // return (main ? 500 : clicking ? 300 : 100) + int(100-hp) + (collapseSoon && hp < 80 ? 60 : 0);
    // 27 Oct (20:13 pull): `quakeSoon` is also set for the whole Nova window,
    // so a 90% main tank (910) outranked a 44% clicker (356) and three
    // clickers died to Shadow Grasp. A channeling clicker loses 800/s while
    // Magtheridon is caged (no melee): it now outranks the main tank.
    inline int HealPriority(float hp, bool main, bool clicking, bool collapseSoon, bool quakeSoon = false)
    {
        if (hp >= 98) return 0;
        if (hp < 25) return 1000 + int(100-hp);
        if (clicking) return 920 + int(100-hp);
        if (main && quakeSoon) return 900 + int(100-hp);
        return (main ? 500 : 100) + int(100-hp) + (collapseSoon && hp < 80 ? 60 : 0);
    }
    // ---- Cube clicker healing (27 Oct 2026, 20:13 pull) ----
    // Shadow Grasp (30410, tbcmangos.spell_template): periodic damage aura,
    // 799+1 shadow every 1000 ms on the clicker for the 10 s channel, 8,000 in
    // all. Rultu, Oberek and Marcer died 7-11 s into their channels; Marcer
    // clicked at 52% while the healers in range topped a 90% main tank.
    // Cube owners are topped up below CLICKER_PREHEAL_HP during the Nova
    // window; channeling clickers are healed below CLICKER_HEAL_HP.
    constexpr float CLICKER_PREHEAL_HP = 95.f, CLICKER_HEAL_HP = 98.f;
    // Heal spells reach 40 yd; spare healers join a clicker below CLICKER_DOUBLE_HP.
    constexpr float CLICKER_HEAL_RANGE = 38.f, CLICKER_DOUBLE_HP = 60.f;
    struct HealerSlot { uint64_t id = 0; Point at; };
    struct ClickerSlot { uint64_t id = 0; Point at; float hp = 100; bool clicking = false; };
    inline bool ClickerNeedsHeal(ClickerSlot const& c) { return c.hp < (c.clicking ? CLICKER_HEAL_HP : CLICKER_PREHEAL_HP); }
    // ---- Cube cover (22 Nov 2026, 10:27 pull) ----
    // Sholse, Draegrian and Ferathe died to their own Shadow Grasp at cubes 3
    // and 1 while every healer stood 47-70 yd away in the band on the main
    // tank's side: ClickerHealTarget found nobody within CLICKER_HEAL_RANGE
    // and nobody walked over. During the Nova window every owned cube now gets
    // one cover healer (fewest total yards, every healer at most one cube),
    // who stands within CLICKER_COVER_RANGE of the cube's clicker spot (the
    // clicker may stand CUBE_REACH from the cube, so it stays in heal range).
    constexpr float CLICKER_COVER_RANGE = 30.f;
    struct CoverTarget { uint64_t id = 0; Point at; };
    // (healer id, target id) pairs; as many targets covered as there are
    // healers, then the fewest total yards. Ties go to the lower ids.
    inline std::vector<std::pair<uint64_t,uint64_t>> CoverClickers(std::vector<HealerSlot> healers, std::vector<CoverTarget> targets)
    {
        std::sort(healers.begin(), healers.end(), [](HealerSlot const& a, HealerSlot const& b) { return a.id < b.id; });
        std::sort(targets.begin(), targets.end(), [](CoverTarget const& a, CoverTarget const& b) { return a.id < b.id; });
        if (targets.size() > 12) targets.resize(12);
        size_t const n = targets.size(), masks = size_t(1) << n;
        constexpr float MISS = 100000.f, NONE = 1e30f;
        // best[h][mask]: cheapest way for healers h.. to cover the targets not in mask.
        std::vector<std::vector<float>> best(healers.size() + 1, std::vector<float>(masks, NONE));
        std::vector<std::vector<int>> choice(healers.size() + 1, std::vector<int>(masks, -1));
        for (size_t mask = 0; mask < masks; ++mask)
        {
            int missing = 0;
            for (size_t t = 0; t < n; ++t) if (!(mask & (size_t(1) << t))) ++missing;
            best[healers.size()][mask] = MISS * missing;
        }
        for (size_t h = healers.size(); h-- > 0;)
            for (size_t mask = 0; mask < masks; ++mask)
            {
                best[h][mask] = best[h + 1][mask]; choice[h][mask] = -1;
                for (size_t t = 0; t < n; ++t)
                {
                    if (mask & (size_t(1) << t)) continue;
                    float cost = Length(healers[h].at - targets[t].at) + best[h + 1][mask | (size_t(1) << t)];
                    if (cost < best[h][mask] - .001f) { best[h][mask] = cost; choice[h][mask] = int(t); }
                }
            }
        std::vector<std::pair<uint64_t,uint64_t>> out;
        size_t mask = 0;
        for (size_t h = 0; h < healers.size(); ++h)
        {
            int t = choice[h][mask];
            if (t < 0) continue;
            out.push_back({healers[h].id, targets[t].id});
            mask |= size_t(1) << t;
        }
        return out;
    }
    // The cover healer has to walk: out of CLICKER_COVER_RANGE of its spot.
    inline bool CoverMoveNeeded(Point healer, Point spot) { return Length(healer - spot) > CLICKER_COVER_RANGE; }
    // A spot's extra cost for a cover healer, like the main tank's HEAL_KEEP pull.
    inline float CoverPenalty(Point p, Point spot) { return 20.f * std::max(0.f, Length(p - spot) - (CLICKER_COVER_RANGE - 3.f)); }
    // Last resort (22 Nov): the fifth Shadow Grasp interrupts Blast Nova at
    // once and puts it on cooldown (boss_magtheridon.cpp, ShadowGraspMagth /
    // OnSpellInterrupt), so once Magtheridon is caged and not casting a
    // clicker who would die within CLICKER_RELEASE_TICKS ticks lets go: the
    // cage ends early instead of the clicker dying. SHADOW_GRASP_TICK_MAX is
    // the largest tick seen (800 base, 920 on a shadow priest).
    constexpr float SHADOW_GRASP_TICK_MAX = 1000.f, CLICKER_RELEASE_TICKS = 1.5f;
    inline bool ClickerRelease(float health, bool caged, bool novaCasting)
    {
        return caged && !novaCasting && health > 0.f && health <= SHADOW_GRASP_TICK_MAX * CLICKER_RELEASE_TICKS;
    }
    // The clicker `healer` heals (0: none). Clickers in order of need
    // (channeling first, then lowest health) each take their cover healer
    // when it is free and in range, else the nearest free healer in range; a
    // spare healer joins the lowest channeling clicker below
    // CLICKER_DOUBLE_HP that it reaches. Every healer computes the same table.
    inline uint64_t ClickerHealTarget(uint64_t healer, std::vector<HealerSlot> healers, std::vector<ClickerSlot> clickers,
        std::vector<std::pair<uint64_t,uint64_t>> const& cover = {})
    {
        std::sort(healers.begin(), healers.end(), [](HealerSlot const& a, HealerSlot const& b) { return a.id < b.id; });
        std::sort(clickers.begin(), clickers.end(), [](ClickerSlot const& a, ClickerSlot const& b)
        {
            if (a.clicking != b.clicking) return a.clicking;
            return a.hp != b.hp ? a.hp < b.hp : a.id < b.id;
        });
        Point at{0, 0}; bool known = false;
        for (auto const& h : healers) if (h.id == healer) { at = h.at; known = true; }
        if (!known) return 0;
        std::vector<uint64_t> taken;
        for (auto const& c : clickers)
        {
            if (!ClickerNeedsHeal(c)) continue;
            HealerSlot const* pick = nullptr;
            for (auto const& h : healers)
            {
                if (h.id == c.id || std::find(taken.begin(), taken.end(), h.id) != taken.end()) continue;
                float d = Length(h.at - c.at);
                if (d > CLICKER_HEAL_RANGE) continue;
                // Own cover healer first, then a healer that covers no other clicker, then the nearest.
                auto rank = [&](HealerSlot const& x)
                {
                    bool other = false;
                    for (auto const& pair : cover)
                        if (pair.first == x.id && pair.second != c.id)
                            for (auto const& o : clickers) if (o.id == pair.second) other = true;
                    return std::find(cover.begin(), cover.end(), std::make_pair(x.id, c.id)) != cover.end() ? 0 : other ? 2 : 1;
                };
                int const r = rank(h), pr = pick ? rank(*pick) : 3;
                if (!pick || r < pr || (r == pr && d < Length(pick->at - c.at))) pick = &h;
            }
            if (!pick) continue;
            if (pick->id == healer) return c.id;
            taken.push_back(pick->id);
        }
        if (std::find(taken.begin(), taken.end(), healer) != taken.end()) return 0;
        for (auto const& c : clickers)
            if (c.clicking && c.hp < CLICKER_DOUBLE_HP && c.id != healer && Length(at - c.at) <= CLICKER_HEAL_RANGE) return c.id;
        return 0;
    }
    // Cube duty (17 Oct: a Blaze on cube 2 left its clicker with no legal spot
    // for 8 s). A clicker may stand anywhere within CUBE_REACH of its cube and
    // only avoids the bare Blaze/Debris radius + CUBE_HAZARD_MARGIN; with the
    // Nova imminent it takes the least-burning spot rather than none.
    constexpr float CUBE_REACH = 4.5f, CUBE_HAZARD_MARGIN = .5f;
    constexpr uint32_t CUBE_FIRE_OK_MS = 4000;
    inline std::vector<Field> DutyFields(std::vector<Field> fields)
    {
        for (auto& h : fields) h.radius = std::max(0.f, h.radius - MARGIN + CUBE_HAZARD_MARGIN);
        return fields;
    }
    inline float Burn(std::vector<Field> const& fields, Point p)
    {
        float depth = 0;
        for (auto const& h : fields) depth += std::max(0.f, h.radius - Length(p - h.at));
        return depth;
    }

    // ---- Channeler phase (16 Oct 2026 pull review) ----
    // The raid engages the channelers from the entrance corridor, 55-75 yd
    // from the centre: the encounter must already be live out there.
    constexpr float LAIR_RANGE = 90.f;
    inline bool LairRange(Point p) { return Length(p - CENTER) < LAIR_RANGE; }

    // Channeler tanks. With T tanks and N channelers every tank takes N/T and
    // the N%T healthiest one more (3 tanks, 5 channelers: 2/2/1).
    struct TankSlot { uint64_t id = 0; float maxHealth = 0; Point at; };
    struct ChannelerSlot { uint64_t id = 0; Point at; };
    inline std::vector<TankSlot> RankTanks(std::vector<TankSlot> tanks)
    {
        std::sort(tanks.begin(), tanks.end(), [](TankSlot const& a, TankSlot const& b)
        { return a.maxHealth != b.maxHealth ? a.maxHealth > b.maxHealth : a.id < b.id; });
        return tanks;
    }
    inline size_t TankCapacity(size_t rank, size_t tanks, size_t channelers)
    {
        if (!tanks || rank >= tanks) return 0;
        return channelers / tanks + (rank < channelers % tanks ? 1 : 0);
    }
    constexpr float OVER_CAPACITY = 1000.f, TRAVEL_WEIGHT = .5f;
    constexpr size_t MAX_RANKED_TANKS = 6;
    // owners[i] tanks channelers[i] (0: none); `tanks` are the living bot
    // tanks. Sticky: an owner that is still a tank keeps its channelers, so a
    // death elsewhere never reshuffles anyone. Orphans are placed by
    // exhaustive search: capacity overflow, then group cohesion (a tank's
    // channelers close together), then travel from the tank.
    inline std::vector<uint64_t> AssignChannelerTanks(std::vector<uint64_t> owners, std::vector<TankSlot> tanks,
        std::vector<ChannelerSlot> const& channelers)
    {
        owners.resize(channelers.size());
        tanks = RankTanks(tanks);
        if (tanks.size() > MAX_RANKED_TANKS) tanks.resize(MAX_RANKED_TANKS);
        auto rankOf = [&](uint64_t id) -> int
        {
            for (size_t r = 0; r < tanks.size(); ++r) if (tanks[r].id == id) return int(r);
            return -1;
        };
        std::vector<size_t> orphans;
        for (size_t i = 0; i < channelers.size(); ++i)
            if (!owners[i] || rankOf(owners[i]) < 0) { owners[i] = 0; orphans.push_back(i); }
        if (orphans.empty() || tanks.empty()) return owners;
        std::vector<size_t> choice(orphans.size(), 0), best;
        float bestScore = std::numeric_limits<float>::max();
        for (;;)
        {
            std::vector<uint64_t> trial = owners;
            float travel = 0;
            for (size_t k = 0; k < orphans.size(); ++k)
            {
                trial[orphans[k]] = tanks[choice[k]].id;
                travel += Length(tanks[choice[k]].at - channelers[orphans[k]].at);
            }
            float overflow = 0, cohesion = 0;
            for (size_t r = 0; r < tanks.size(); ++r)
            {
                size_t load = 0;
                for (size_t i = 0; i < channelers.size(); ++i)
                {
                    if (trial[i] != tanks[r].id) continue;
                    ++load;
                    for (size_t j = i + 1; j < channelers.size(); ++j)
                        if (trial[j] == tanks[r].id) cohesion += Length(channelers[i].at - channelers[j].at);
                }
                size_t cap = TankCapacity(r, tanks.size(), channelers.size());
                if (load > cap) overflow += float(load - cap);
            }
            float score = overflow * OVER_CAPACITY + cohesion + travel * TRAVEL_WEIGHT;
            if (score < bestScore) { bestScore = score; best = choice; }
            size_t k = 0;
            while (k < choice.size() && ++choice[k] == tanks.size()) choice[k++] = 0;
            if (k == choice.size()) break;
        }
        for (size_t k = 0; k < orphans.size(); ++k) owners[orphans[k]] = tanks[best[k]].id;
        return owners;
    }

    // Explicit pre-pull plan: with three tanks the west/entrance single goes
    // to rank 3 and the two same-side pairs to ranks 1/2. Combat still uses
    // AssignChannelerTanks; these are merely its initial sticky owners.
    inline std::vector<uint64_t> PrepullOwners(std::vector<TankSlot> tanks, std::vector<ChannelerSlot> const& adds)
    {
        tanks = RankTanks(tanks);
        if (tanks.size() < 3 || adds.size() != 5) return {};
        if (tanks.size() != 3) return AssignChannelerTanks({}, tanks, adds);
        size_t entrance = 0;
        for (size_t i = 1; i < adds.size(); ++i)
            if (adds[i].at.x < adds[entrance].at.x) entrance = i;
        std::vector<size_t> north, south;
        for (size_t i = 0; i < adds.size(); ++i)
            if (i != entrance) (adds[i].at.y > CENTER.y ? north : south).push_back(i);
        if (north.size() != 2 || south.size() != 2) return {};
        // Before (27 Oct 2026): the two pair tanks were swapped to minimise
        // their walk to the pair midpoints. The stations are now fixed
        // (PREPULL_NORTH/SOUTH): rank 1 takes north, rank 2 south.
        // Point n = (adds[north[0]].at + adds[north[1]].at) * .5f;
        // Point s = (adds[south[0]].at + adds[south[1]].at) * .5f;
        // bool swap = Length(tanks[0].at - s) + Length(tanks[1].at - n) <
        //     Length(tanks[0].at - n) + Length(tanks[1].at - s);
        std::vector<uint64_t> owners(5, tanks[2].id);
        for (size_t i : north) owners[i] = tanks[0].id;
        for (size_t i : south) owners[i] = tanks[1].id;
        return owners;
    }
    // 27 Oct 2026 (user stations): the first pair tank (highest health) stands
    // beside the north-west channeler, the second beside the south-west one
    // (map 544, z 0.6309), facing as given. The entrance single keeps its
    // 8 yd stand-off toward the door; other layouts use the owned midpoint.
    struct PrepullStation { Point at; float o = -1.f; };
    constexpr PrepullStation PREPULL_NORTH{{-33.0517f, 39.3402f}, 0.7854f}, PREPULL_SOUTH{{-31.4324f, -35.0950f}, 4.8538f};
    inline PrepullStation PrepullGoal(std::vector<ChannelerSlot> const& adds, std::vector<size_t> const& owned)
    {
        if (owned.empty() || adds.empty()) return {CENTER, -1.f};
        size_t entrance = 0;
        for (size_t i = 1; i < adds.size(); ++i)
            if (adds[i].at.x < adds[entrance].at.x) entrance = i;
        Point mid{0, 0};
        for (size_t i : owned) mid = mid + adds[i].at;
        mid = mid * (1.f / float(owned.size()));
        if (owned.size() == 1) return {mid + Normal(mid - CENTER) * 8.f, -1.f};
        if (owned.size() == 2 && adds.size() == 5 && owned[0] != entrance && owned[1] != entrance)
        {
            bool north = adds[owned[0]].at.y > CENTER.y, south = adds[owned[0]].at.y < CENTER.y;
            if (north && adds[owned[1]].at.y > CENTER.y) return PREPULL_NORTH;
            if (south && adds[owned[1]].at.y < CENTER.y) return PREPULL_SOUTH;
        }
        return {mid, -1.f};
    }

    // Which owned channeler a tank attacks. Pick-ups first (healers, then
    // other non-tanks, then a tank holding it, nearest first); a tank that
    // holds all of them stays put TANK_DWELL_MS, then moves to its thinnest
    // threat lead. Swipe/Consecration keep the other one meanwhile.
    struct HeldChanneler { uint64_t id = 0; bool mine = false, onHealer = false, onTank = false; float distance = 0, own = 0, other = 0; };
    constexpr uint32_t TANK_DWELL_MS = 4000;
    constexpr float LEAD_HYSTERESIS = .8f;
    inline float Lead(HeldChanneler const& c) { return c.own / std::max(1.f, c.other); }
    inline uint64_t PickTankTarget(std::vector<HeldChanneler> const& held, uint64_t current, uint32_t sinceSwitch)
    {
        // Pick-up order: urgency, then the one already targeted (no flapping
        // between two pick-ups), then distance, then guid.
        auto urgency = [](HeldChanneler const& c) { return c.onHealer ? 2 : c.onTank ? 0 : 1; };
        auto before = [&](HeldChanneler const& a, HeldChanneler const& b)
        {
            if (urgency(a) != urgency(b)) return urgency(a) > urgency(b);
            if ((a.id == current) != (b.id == current)) return a.id == current;
            return a.distance != b.distance ? a.distance < b.distance : a.id < b.id;
        };
        HeldChanneler const* pickup = nullptr;
        for (auto const& c : held)
            if (!c.mine && (!pickup || before(c, *pickup))) pickup = &c;
        if (pickup) return pickup->id;
        HeldChanneler const* now = nullptr; HeldChanneler const* thin = nullptr;
        for (auto const& c : held)
        {
            if (c.id == current) now = &c;
            if (!thin || Lead(c) < Lead(*thin) || (Lead(c) == Lead(*thin) && c.id < thin->id)) thin = &c;
        }
        if (!thin) return 0;
        if (!now) return thin->id;
        if (sinceSwitch < TANK_DWELL_MS || Lead(*thin) >= Lead(*now) * LEAD_HYSTERESIS) return now->id;
        return thin->id;
    }

    // ---- Channeler separation (17 Oct 2026, from the 09:55 pull) ----
    // Dark Mending (30528) heals the lowest friendly missing >=50% within 30 yd
    // (+ reach); Shadow Bolt Volley (30510) hits every player whose centre is
    // within 30.0 yd of the caster (Spell.h, PUSH_SRC_CENTER: no reach added
    // for a creature caster). On 09:55 all three tanks stood within 10 yd, the
    // skull was healed from 36-47% back to 93% three times and never died.
    // Stations: K by the entrance where the raid starts (the first kill group),
    // N and S either side of the caged boss, E a spare for a fourth group.
    // K-N 48 yd, K-S 47.6 yd, N-S 65 yd: channelers held within ~4 yd of their
    // tank stay >= 39 yd apart, so no group can heal another.
    enum Station : uint8_t { STATION_K = 0, STATION_N = 1, STATION_S = 2, STATION_E = 3, STATION_NONE = 0xFF };
    constexpr std::array<Point,4> STATIONS{{{-46.f, 2.f}, {-11.f, 34.8f}, {-11.f, -30.2f}, {17.f, 2.3f}}};
    constexpr float ZONE_RADIUS = 32.5f;       // keep-out around an off-group channeler (volley 30 + 2.5)
    constexpr float ZONE_ACTIVE = 15.f;        // a channeler is a zone once this close to its station
    constexpr float KILL_GROUP_RADIUS = 8.f;   // standing on the kill target makes a channeler part of it
    constexpr float STATION_HOLD = 5.f;        // a station tank is "there" inside this
    constexpr float STATION_LEASH = 9.f;       // and may not wander further while holding
    // 27 Oct 2026 (12:27 pull): a tank's AoE threat or AoE taunt (Consecration,
    // Righteous Defense, Swipe, Challenging/Demoralizing Roar) inside this of
    // another tank's channeler takes it off its owner.
    constexpr float SPLASH_FOREIGN_RADIUS = 12.f;
    // Ranged pick-up (Faerie Fire (Feral), Feral Charge, Avenger's Shield,
    // Shoot/Throw) for an own channeler held by someone else: melee taunts
    // (Growl/Taunt, range index 2 = 5 yd) cannot reach a channeler running past.
    constexpr float PICKUP_RANGE = 30.f;
    constexpr float HEAL_REACH = 37.f;         // heal spells 40 yd, kept to the tank's centre
    constexpr uint32_t SETTLE_MS = 3000;       // channelers join over ~3 s (09:55: 1 at +0 s, 5 at +3 s)
    constexpr uint32_t SETTLE_MAX_MS = 6000;   // ...or after this, whatever has joined
    constexpr size_t CHANNELER_COUNT = 5;
    inline bool Settled(uint32_t sinceEngaged, size_t channelers)
    {
        return sinceEngaged >= SETTLE_MAX_MS || (sinceEngaged >= SETTLE_MS && channelers >= CHANNELER_COUNT);
    }
    // Raid floor for the channeler phase: the room plus the entrance corridor
    // (logged bot positions, x -100..-50, |y-2| <= 10; door at x -72.6).
    inline bool RaidFloor(Point p)
    {
        return MagtheridonPolicy::NavigationRoom(p) || (p.x >= -100.f && p.x <= -50.f && std::abs(p.y - 2.3f) <= 10.f);
    }

    // One group per tank holding live channelers.
    struct ChannelerGroup { uint64_t tank = 0; size_t size = 0; Point at; uint8_t station = STATION_NONE; bool kill = false; };
    // Stations are sticky. The kill group takes K when it is free; every other
    // unplaced group takes the free N/S/E station that minimises total travel
    // (K only if nothing else is left).
    // `killTakesK` (17 Oct, 12:25 pull): before the first channeler dies the
    // raid still stands at K. A player moved the skull to a pair already sent
    // to S, the kill group fought 70 yd from the healers (trapped behind K's
    // zone) and its tank fell to 15%. Until the first kill the kill group
    // swaps stations with whoever holds K.
    inline std::vector<uint8_t> AssignStations(std::vector<ChannelerGroup> const& groups, bool killTakesK = false)
    {
        std::vector<uint8_t> out(groups.size(), STATION_NONE);
        std::array<bool,STATIONS.size()> used{};
        for (size_t i = 0; i < groups.size(); ++i)
            if (groups[i].station < STATIONS.size() && !used[groups[i].station]) { out[i] = groups[i].station; used[groups[i].station] = true; }
        if (killTakesK)
            for (size_t i = 0; i < groups.size(); ++i)
                if (groups[i].kill && out[i] != STATION_K)
                {
                    for (size_t j = 0; j < groups.size(); ++j) if (out[j] == STATION_K) out[j] = out[i];
                    out[i] = STATION_K;
                    used = {};
                    for (uint8_t s : out) if (s < STATIONS.size()) used[s] = true;
                    break;
                }
        for (size_t i = 0; i < groups.size(); ++i)
            if (out[i] == STATION_NONE && groups[i].kill && !used[STATION_K]) { out[i] = STATION_K; used[STATION_K] = true; }
        std::vector<size_t> open;
        for (size_t i = 0; i < groups.size(); ++i) if (out[i] == STATION_NONE) open.push_back(i);
        if (open.empty()) return out;
        std::vector<uint8_t> free;
        for (uint8_t s : {STATION_N, STATION_S, STATION_E}) if (!used[s]) free.push_back(s);
        if (!used[STATION_K]) free.push_back(STATION_K);
        // Exhaustive over the (at most 4) free stations: least total travel.
        std::vector<uint8_t> best, trial(open.size(), STATION_NONE);
        float bestCost = std::numeric_limits<float>::max();
        std::array<bool,STATIONS.size()> taken{};
        std::function<void(size_t, float)> place = [&](size_t k, float cost)
        {
            if (cost >= bestCost) return;
            if (k == open.size()) { bestCost = cost; best = trial; return; }
            bool any = false;
            for (uint8_t s : free)
            {
                if (taken[s]) continue;
                any = true; taken[s] = true; trial[k] = s;
                place(k + 1, cost + Length(groups[open[k]].at - STATIONS[s]) + (s == STATION_K ? 1000.f : 0.f));
                taken[s] = false;
            }
            if (!any) { trial[k] = STATION_NONE; place(k + 1, cost); }
        };
        place(0, 0);
        for (size_t k = 0; k < open.size() && k < best.size(); ++k) out[open[k]] = best[k];
        return out;
    }
    // Kill order. A live skull wins; then the current target while it lives;
    // then the lowest-health channeler of the group that just lost its target
    // (its partner is already beside the raid); then the next group: the
    // smallest (the single), then Magtheridon's main tank's group (he is free
    // when the cage breaks), then by tank guid. Lowest health inside a group.
    // Before the split settles (`sticky` false) the current target is re-planned.
    struct KillOption { uint64_t id = 0, tank = 0; float hp = 100; bool skull = false; size_t groupSize = 0; bool mainTank = false; };
    inline uint64_t PickKillTargetPlan(std::vector<KillOption> const& live, uint64_t current, uint64_t previousTank, bool sticky)
    {
        for (auto const& c : live) if (c.skull) return c.id;
        if (sticky) for (auto const& c : live) if (c.id == current) return c.id;
        auto lowest = [&](uint64_t tank) -> uint64_t
        {
            KillOption const* best = nullptr;
            for (auto const& c : live)
                if (c.tank == tank && (!best || c.hp < best->hp || (c.hp == best->hp && c.id < best->id))) best = &c;
            return best ? best->id : 0;
        };
        if (sticky && previousTank)
            if (uint64_t id = lowest(previousTank)) return id;
        KillOption const* first = nullptr;
        auto before = [](KillOption const& a, KillOption const& b)
        {
            if (a.groupSize != b.groupSize) return a.groupSize < b.groupSize;
            if (a.mainTank != b.mainTank) return a.mainTank;
            return a.tank < b.tank;
        };
        for (auto const& c : live) if (!first || before(c, *first)) first = &c;
        return first ? lowest(first->tank) : 0;
    }
    // Main-tank pre-stage (17 Oct, 12:25 pull): his channelers died a minute
    // before release and he chased abyssals into the corridor; at release he
    // was 52 yd from Magtheridon and needed 20 s. From PRESTAGE_MS after the
    // pull (release at +120 s) the free main tank waits within PRESTAGE_LEASH
    // of the boss, outside every zone.
    constexpr uint32_t PRESTAGE_MS = 80000;
    constexpr float PRESTAGE_LEASH = 10.f;
    inline bool Prestage(bool isMain, bool holdsChannelers, uint32_t sinceEngaged)
    {
        return isMain && !holdsChannelers && sinceEngaged >= PRESTAGE_MS;
    }
    // A station tank waits for its foreign channeler to be taunted off, but at
    // most FOREIGN_WAIT_MS (12:25: Jedut's own AoE kept a foreign channeler on
    // him for 30 s while he waited beside it); then it leaves and the owner
    // picks it up on the way.
    constexpr uint32_t FOREIGN_WAIT_MS = 6000;
    // Channeler-phase spot moves with no zone-free route (12:25: healers
    // escaped K's zone into the corridor and could not reach the kill group
    // for 30 s) cross the zone after this many failed attempts (~0.7 s each).
    constexpr uint32_t ZONE_CROSS_FAILURES = 6;
    // Off-tank healers: the first healers (guid order) each cover one off-tank.
    inline std::vector<std::pair<uint64_t,uint64_t>> CoverOffTanks(std::vector<uint64_t> healers, std::vector<uint64_t> offTanks)
    {
        std::sort(healers.begin(), healers.end());
        std::sort(offTanks.begin(), offTanks.end());
        std::vector<std::pair<uint64_t,uint64_t>> out;                    // (healer, off-tank)
        for (size_t i = 0; i < offTanks.size() && i < healers.size(); ++i) out.push_back({healers[i], offTanks[i]});
        return out;
    }

    // Curse of Tongues: every ready warlock takes a different uncovered
    // channeler. A live claim reserves its channeler for the claimant, the
    // rest pair greedily by distance so the curse spreads instead of stacking.
    constexpr uint32_t COT_REFRESH_MS = 3000, COT_CLAIM_MS = 2500;
    struct CurseSlot { uint64_t id = 0; Point at; bool covered = false; uint64_t claim = 0; };
    struct CurseCaster { uint64_t id = 0; Point at; };
    inline std::vector<std::pair<uint64_t,uint64_t>> AssignCurses(std::vector<CurseCaster> const& casters,
        std::vector<CurseSlot> const& slots)
    {
        std::vector<std::pair<uint64_t,uint64_t>> out;        // (warlock, channeler)
        std::vector<uint64_t> busy, taken;
        auto has = [](std::vector<uint64_t> const& v, uint64_t id) { return std::find(v.begin(), v.end(), id) != v.end(); };
        for (auto const& s : slots)
            if (!s.covered && s.claim)
                for (auto const& c : casters)
                    if (c.id == s.claim && !has(busy, c.id)) { out.push_back({c.id, s.id}); busy.push_back(c.id); taken.push_back(s.id); }
        struct Option { float d; uint64_t caster, slot; };
        std::vector<Option> options;
        for (auto const& c : casters)
            for (auto const& s : slots)
                if (!s.covered && !(s.claim && s.claim != c.id)) options.push_back({Length(c.at - s.at), c.id, s.id});
        std::sort(options.begin(), options.end(), [](Option const& a, Option const& b)
        { return a.d != b.d ? a.d < b.d : a.caster != b.caster ? a.caster < b.caster : a.slot < b.slot; });
        for (auto const& o : options)
            if (!has(busy, o.caster) && !has(taken, o.slot)) { out.push_back({o.caster, o.slot}); busy.push_back(o.caster); taken.push_back(o.slot); }
        return out;
    }

    // Burning Abyssal control. Banish (preferred) and Fear are single-target
    // per warlock (SPELL_ATTR_EX5_LIMIT_N), so each warlock holds at most one
    // banished and one feared abyssal. A new abyssal is rolled for among the
    // warlocks with a free banish slot, else a free fear slot; a warlock
    // already controlling one never drops it for a new one.
    enum CcSpell : uint8_t { ABYSSAL_NONE = 0, ABYSSAL_BANISH = 1, ABYSSAL_FEAR = 2 };
    struct CcCaster { uint64_t id = 0; bool available = true, banish = false, fear = false; uint64_t banishing = 0, fearing = 0; };
    struct CcAssignment { uint64_t owner = 0; CcSpell spell = ABYSSAL_NONE; std::vector<std::pair<uint64_t,uint32_t>> rolls; };
    inline uint32_t CcRoll(uint64_t seed, uint64_t abyssal, uint64_t caster)
    {
        HellfireWarderPolicy::Rng rng{seed ^ (abyssal * 0x9E3779B97F4A7C15ull) ^ (caster * 0xC2B2AE3D27D4EB4Full)};
        return uint32_t(rng.Next(100)) + 1;
    }
    inline CcAssignment AssignInfernal(uint64_t abyssal, uint64_t seed, std::vector<CcCaster> const& casters,
        std::vector<uint64_t> const& excluded = {})
    {
        CcAssignment out;
        for (CcSpell spell : {ABYSSAL_BANISH, ABYSSAL_FEAR})
        {
            uint32_t best = 0;
            for (auto const& c : casters)
            {
                bool knows = spell == ABYSSAL_BANISH ? c.banish : c.fear;
                bool free = spell == ABYSSAL_BANISH ? !c.banishing : !c.fearing;
                if (!c.available || !knows || !free || std::find(excluded.begin(), excluded.end(), c.id) != excluded.end()) continue;
                uint32_t roll = CcRoll(seed, abyssal, c.id);
                out.rolls.push_back({c.id, roll});
                if (roll > best || (roll == best && c.id < out.owner)) { best = roll; out.owner = c.id; }
            }
            if (out.owner) { out.spell = spell; return out; }
        }
        return out;
    }
    // Recasting Banish on a banished unit removes it (Spell.cpp, TBC 2.1
    // "unbanish"): the refresh may only land after the old one expired.
    // Fear refreshes in place. `remaining` < 0: no such aura on the unit.
    constexpr int32_t BANISH_LAND_MARGIN = 300, FEAR_REFRESH_MS = 2500;
    inline bool CcDue(CcSpell spell, int32_t remaining, uint32_t castMs)
    {
        if (remaining <= 0) return true;
        if (spell == ABYSSAL_BANISH) return remaining + BANISH_LAND_MARGIN <= int32_t(castMs);
        return remaining <= FEAR_REFRESH_MS;
    }
    // Owner swaps after this many failed attempts in range.
    constexpr uint8_t ABYSSAL_MAX_FAILURES = 3;

    // 13 Nov 2026: tbcmangos.spawn_group_linked_group links the channeler
    // group 5440005 (CREATURE_GROUP_AGGRO_TOGETHER) to all four Hellfire
    // Warder groups 5440001-5440004, so the first channeler aggro engages
    // every living Warder in the lair (CreatureGroup::TriggerLinkingEvent,
    // SpawnGroup.cpp). The coordinated pull refuses while any Warder lives
    // and names each pack once: a pack is every Warder within
    // WARDER_PACK_RADIUS of its first member (packs stand >= 45 yd apart).
    constexpr float WARDER_PACK_RADIUS = 20.f;
    // The Warder ledges stand 22-45 yd above the floor; the patrol walks it.
    constexpr float WARDER_LEDGE_HEIGHT = 8.f;
    struct WarderSpot { Point at; float z = 0.f; };
    struct WarderPack { Point at; float z = 0.f; uint32_t count = 0; };
    inline std::vector<WarderPack> WarderPacks(std::vector<WarderSpot> const& warders)
    {
        std::vector<WarderPack> packs;
        for (WarderSpot const& w : warders)
        {
            auto it = std::find_if(packs.begin(), packs.end(),
                [&w](WarderPack const& p) { return Length(p.at - w.at) <= WARDER_PACK_RADIUS; });
            if (it == packs.end()) packs.push_back({w.at, w.z, 1});
            else ++it->count;
        }
        return packs;
    }
    inline bool WarderOnLedge(WarderPack const& p) { return p.z > FLOOR_Z + WARDER_LEDGE_HEIGHT; }
    // Compass side of the room (world +x is north, +y is west).
    inline char const* WarderSide(Point at)
    {
        static char const* const names[8] = {"north", "north-west", "west", "south-west", "south", "south-east", "east", "north-east"};
        Point const d = at - CENTER;
        float a = std::atan2(d.y, d.x);          // 0 = north, +PI/2 = west
        if (a < 0) a += 2.f * PI;
        int sector = int(std::floor((a + PI / 8.f) / (PI / 4.f))) % 8;
        return names[sector];
    }
} }
