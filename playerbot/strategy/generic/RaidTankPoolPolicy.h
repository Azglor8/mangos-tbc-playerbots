#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// Pure multi-tank coordination rules for dungeon and raid trash pulls.
// Standalone (no server headers) so contrib/tests/RaidTankPoolPolicyChecks.cpp
// can compile and verify all invariants directly.
namespace ai { namespace RaidTankPoolPolicy
{
    constexpr uint32_t STICKY_HOLD_MS = 3000;

    enum class TankRole : uint8_t
    {
        MainTank = 0,
        Offtank1 = 1,
        Offtank2 = 2,
        Unassigned = 3
    };

    struct TankInfo
    {
        uint64_t guid = 0;
        TankRole role = TankRole::Unassigned;
        bool human = false;
        uint64_t humanVictim = 0;
    };

    struct MobInfo
    {
        uint64_t guid = 0;
        bool skull = false;
        bool cross = false;
        bool commanded = false;
        bool poolCcEmergency = false;
        uint64_t victimGuid = 0;
        bool victimIsTank = false;
        bool victimIsHealer = false;
        bool victimIsDps = false;
        float victimHpPct = 100.0f;
        float maxSupportThreat = 0.0f;
        float maxTankThreat = 0.0f;
        uint64_t topThreatTank = 0;
        bool swarmCaster = false;
    };

    struct TankMobThreat
    {
        uint64_t tank = 0;
        uint64_t mob = 0;
        float threat = 0.0f;
    };

    struct Assignment
    {
        uint64_t tank = 0;
        uint64_t mob = 0;
        bool primaryOwner = true;
        uint32_t assignedAtMs = 0;

        bool SamePair(Assignment const& o) const
        {
            return tank == o.tank && mob == o.mob && primaryOwner == o.primaryOwner;
        }
    };

    inline bool SamePairs(std::vector<Assignment> const& a, std::vector<Assignment> const& b)
    {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (!a[i].SamePair(b[i])) return false;
        return true;
    }

    inline int Urgency(MobInfo const& m)
    {
        if (m.victimIsHealer) return 4;
        if (m.victimIsDps) return 3;
        if (m.cross) return 2;
        if (m.maxTankThreat <= 0.0f || m.maxSupportThreat >= m.maxTankThreat * 0.85f) return 1;
        return 0;
    }

    namespace detail
    {
        inline MobInfo const* FindMob(std::vector<MobInfo> const& mobs, uint64_t guid)
        {
            for (MobInfo const& m : mobs)
                if (m.guid == guid) return &m;
            return nullptr;
        }

        inline Assignment const* FindPrev(std::vector<Assignment> const& prev, uint64_t tankGuid)
        {
            for (Assignment const& a : prev)
                if (a.tank == tankGuid) return &a;
            return nullptr;
        }

        inline float ThreatOf(std::vector<TankMobThreat> const& threats, uint64_t tank, uint64_t mob)
        {
            for (TankMobThreat const& entry : threats)
                if (entry.tank == tank && entry.mob == mob) return entry.threat;
            return 0.0f;
        }

        inline bool ContainsGuid(std::vector<uint64_t> const& list, uint64_t guid)
        {
            return std::find(list.begin(), list.end(), guid) != list.end();
        }

        inline bool SwarmDeprioritized(MobInfo const& m)
        {
            return m.swarmCaster && !(m.victimIsHealer && m.victimHpPct < 50.0f);
        }

        inline uint64_t SelectPrimaryMob(
            TankInfo const& primaryTank,
            std::vector<MobInfo> const& mobs,
            std::vector<Assignment> const& previous,
            std::vector<TankMobThreat> const& threats)
        {
            if (primaryTank.human && primaryTank.humanVictim && FindMob(mobs, primaryTank.humanVictim))
                return primaryTank.humanVictim;

            uint64_t bestSkull = 0;
            uint64_t bestCommanded = 0;
            uint64_t bestCross = 0;
            uint64_t bestNonSwarmThreatMob = 0;
            float bestNonSwarmThreat = 0.0f;
            uint64_t lowestNonSwarmGuid = 0;
            uint64_t bestThreatMob = 0;
            float bestThreat = 0.0f;
            uint64_t lowestGuid = 0;

            for (MobInfo const& m : mobs)
            {
                if (m.skull && (!bestSkull || m.guid < bestSkull)) bestSkull = m.guid;
                if (m.commanded && (!bestCommanded || m.guid < bestCommanded)) bestCommanded = m.guid;
                if (m.cross && (!bestCross || m.guid < bestCross)) bestCross = m.guid;
                float const t = ThreatOf(threats, primaryTank.guid, m.guid);
                if (!m.swarmCaster)
                {
                    if (t > bestNonSwarmThreat + 0.1f || (t > 0.0f && t >= bestNonSwarmThreat - 0.1f && (!bestNonSwarmThreatMob || m.guid < bestNonSwarmThreatMob)))
                    {
                        bestNonSwarmThreat = t;
                        bestNonSwarmThreatMob = m.guid;
                    }
                    if (!lowestNonSwarmGuid || m.guid < lowestNonSwarmGuid) lowestNonSwarmGuid = m.guid;
                }
                if (t > bestThreat + 0.1f || (t > 0.0f && t >= bestThreat - 0.1f && (!bestThreatMob || m.guid < bestThreatMob)))
                {
                    bestThreat = t;
                    bestThreatMob = m.guid;
                }
                if (!lowestGuid || m.guid < lowestGuid) lowestGuid = m.guid;
            }

            if (bestSkull) return bestSkull;
            if (bestCommanded) return bestCommanded;
            if (Assignment const* prev0 = FindPrev(previous, primaryTank.guid))
                if (prev0->primaryOwner && FindMob(mobs, prev0->mob))
                    return prev0->mob;
            if (bestCross) return bestCross;
            if (bestNonSwarmThreatMob) return bestNonSwarmThreatMob;
            if (lowestNonSwarmGuid) return lowestNonSwarmGuid;
            if (bestThreatMob) return bestThreatMob;
            return lowestGuid;
        }
    }

    inline std::vector<Assignment> Assign(
        std::vector<Assignment> const& previous,
        std::vector<TankInfo> const& rawTanks,
        std::vector<MobInfo> const& mobs,
        std::vector<TankMobThreat> const& threats,
        uint32_t nowMs)
    {
        std::vector<Assignment> out;
        if (rawTanks.size() < 2 || mobs.empty())
            return out;

        std::vector<TankInfo> tanks = rawTanks;
        std::sort(tanks.begin(), tanks.end(), [](TankInfo const& a, TankInfo const& b)
        {
            if (a.role != b.role) return uint8_t(a.role) < uint8_t(b.role);
            return a.guid < b.guid;
        });

        std::vector<uint64_t> assignedTanks;
        std::vector<uint64_t> claimedMobs;
        assignedTanks.reserve(tanks.size());
        claimedMobs.reserve(mobs.size());

        auto record = [&](uint64_t tankGuid, uint64_t mobGuid, bool primaryOwner, uint32_t stamp)
        {
            out.push_back({ tankGuid, mobGuid, primaryOwner, stamp });
            assignedTanks.push_back(tankGuid);
            if (primaryOwner) claimedMobs.push_back(mobGuid);
        };

        // 1. Primary tank (MainTank or lowest-GUID tank) owns Skull / primary mob.
        TankInfo const& primaryTank = tanks[0];
        uint64_t const primaryMob = detail::SelectPrimaryMob(primaryTank, mobs, previous, threats);
        Assignment const* prevPrimary = detail::FindPrev(previous, primaryTank.guid);
        uint32_t const primaryStamp = (prevPrimary && prevPrimary->primaryOwner && prevPrimary->mob == primaryMob)
            ? prevPrimary->assignedAtMs : nowMs;
        record(primaryTank.guid, primaryMob, true, primaryStamp);

        // 2. Respect human secondary tanks' active targets when unclaimed.
        for (size_t i = 1; i < tanks.size(); ++i)
        {
            TankInfo const& t = tanks[i];
            if (!t.human || !t.humanVictim) continue;
            if (detail::ContainsGuid(claimedMobs, t.humanVictim)) continue;
            if (!detail::FindMob(mobs, t.humanVictim)) continue;
            Assignment const* prev = detail::FindPrev(previous, t.guid);
            uint32_t const stamp = (prev && prev->primaryOwner && prev->mob == t.humanVictim)
                ? prev->assignedAtMs : nowMs;
            record(t.guid, t.humanVictim, true, stamp);
        }

        // 3. Sticky retention for remaining bot tanks to prevent ping-pong.
        uint32_t unclaimedHealerEmergencies = 0;
        uint32_t unclaimedHeavyLoose = 0;
        uint32_t unclaimedCount = 0;
        for (MobInfo const& m : mobs)
        {
            if (detail::ContainsGuid(claimedMobs, m.guid)) continue;
            ++unclaimedCount;
            if (m.victimIsHealer) ++unclaimedHealerEmergencies;
            if (!m.swarmCaster && !m.victimIsTank) ++unclaimedHeavyLoose;
        }
        uint32_t freeTankCount = uint32_t(tanks.size() - assignedTanks.size());
        uint32_t nonStickyFree = 0;
        for (size_t i = 1; i < tanks.size(); ++i)
        {
            TankInfo const& t = tanks[i];
            if (detail::ContainsGuid(assignedTanks, t.guid)) continue;
            Assignment const* prev = detail::FindPrev(previous, t.guid);
            if (!prev || !prev->primaryOwner || detail::ContainsGuid(claimedMobs, prev->mob) ||
                !detail::FindMob(mobs, prev->mob))
                ++nonStickyFree;
        }

        uint32_t preemptedCount = 0;
        uint32_t swarmPreemptedCount = 0;
        for (size_t i = 1; i < tanks.size(); ++i)
        {
            TankInfo const& t = tanks[i];
            if (t.human || detail::ContainsGuid(assignedTanks, t.guid)) continue;
            Assignment const* prev = detail::FindPrev(previous, t.guid);
            if (!prev || !prev->primaryOwner || detail::ContainsGuid(claimedMobs, prev->mob))
                continue;
            MobInfo const* held = detail::FindMob(mobs, prev->mob);
            if (!held) continue;

            bool const needRescueRunner = (unclaimedCount > freeTankCount) &&
                !held->victimIsHealer &&
                (nonStickyFree + preemptedCount < unclaimedHealerEmergencies);
            bool const needHeavyPickup = held->swarmCaster && !held->victimIsHealer &&
                (nonStickyFree + preemptedCount + swarmPreemptedCount < unclaimedHeavyLoose);
            bool const holdElapsed = (nowMs - prev->assignedAtMs >= STICKY_HOLD_MS) ||
                (held->maxSupportThreat <= 0.0f
                    ? detail::ThreatOf(threats, t.guid, held->guid) > 0.0f
                    : detail::ThreatOf(threats, t.guid, held->guid) >= held->maxSupportThreat * 1.10f);

            if ((needRescueRunner || needHeavyPickup) && holdElapsed)
            {
                if (needRescueRunner) ++preemptedCount;
                else ++swarmPreemptedCount;
                continue;
            }

            record(t.guid, held->guid, true, prev->assignedAtMs);
            --unclaimedCount;
            --freeTankCount;
        }

        // 4. Assign remaining unclaimed mobs 1:1 to free tanks by urgency.
        std::vector<MobInfo> remainingMobs;
        for (MobInfo const& m : mobs)
            if (!detail::ContainsGuid(claimedMobs, m.guid))
                remainingMobs.push_back(m);

        std::sort(remainingMobs.begin(), remainingMobs.end(), [](MobInfo const& a, MobInfo const& b)
        {
            bool const da = detail::SwarmDeprioritized(a), db = detail::SwarmDeprioritized(b);
            if (da != db) return !da;
            int const ua = Urgency(a), ub = Urgency(b);
            if (ua != ub) return ua > ub;
            if (ua >= 3 && std::abs(a.victimHpPct - b.victimHpPct) > 0.1f)
                return a.victimHpPct < b.victimHpPct;
            if (std::abs(a.maxTankThreat - b.maxTankThreat) > 0.1f)
                return a.maxTankThreat < b.maxTankThreat;
            return a.guid < b.guid;
        });

        for (MobInfo const& m : remainingMobs)
        {
            if (assignedTanks.size() >= tanks.size()) break;

            TankInfo const* bestTank = nullptr;
            float bestThreat = -1.0f;
            bool bestHasAggro = false;

            for (size_t i = 1; i < tanks.size(); ++i)
            {
                TankInfo const& t = tanks[i];
                if (t.human || detail::ContainsGuid(assignedTanks, t.guid)) continue;
                bool const hasAggro = (m.victimGuid == t.guid);
                float const threat = detail::ThreatOf(threats, t.guid, m.guid);
                if (!bestTank)
                {
                    bestTank = &t;
                    bestHasAggro = hasAggro;
                    bestThreat = threat;
                    continue;
                }
                if (hasAggro != bestHasAggro)
                {
                    if (hasAggro) { bestTank = &t; bestHasAggro = true; bestThreat = threat; }
                    continue;
                }
                if (threat > bestThreat + 0.1f)
                {
                    bestTank = &t;
                    bestThreat = threat;
                }
            }

            if (!bestTank) break;
            record(bestTank->guid, m.guid, true, nowMs);
        }

        // 5. Spare tank fallback: never leave a living tank with target=none.
        for (size_t i = 1; i < tanks.size(); ++i)
        {
            TankInfo const& t = tanks[i];
            if (t.human || detail::ContainsGuid(assignedTanks, t.guid)) continue;

            uint64_t fallbackMob = primaryMob;
            if (mobs.size() >= 2)
            {
                MobInfo const* bestSecondary = nullptr;
                for (MobInfo const& m : mobs)
                {
                    if (m.guid == primaryMob) continue;
                    if (!bestSecondary)
                    {
                        bestSecondary = &m;
                        continue;
                    }
                    int const um = Urgency(m), ub = Urgency(*bestSecondary);
                    if (um != ub)
                    {
                        if (um > ub) bestSecondary = &m;
                        continue;
                    }
                    if (std::abs(m.maxTankThreat - bestSecondary->maxTankThreat) > 0.1f)
                    {
                        if (m.maxTankThreat < bestSecondary->maxTankThreat) bestSecondary = &m;
                        continue;
                    }
                    if (m.guid < bestSecondary->guid)
                        bestSecondary = &m;
                }
                if (bestSecondary) fallbackMob = bestSecondary->guid;
            }

            Assignment const* prev = detail::FindPrev(previous, t.guid);
            uint32_t const stamp = (prev && !prev->primaryOwner && prev->mob == fallbackMob)
                ? prev->assignedAtMs : nowMs;
            record(t.guid, fallbackMob, false, stamp);
        }

        std::sort(out.begin(), out.end(), [](Assignment const& a, Assignment const& b)
        {
            return a.tank < b.tank;
        });
        return out;
    }
} }
