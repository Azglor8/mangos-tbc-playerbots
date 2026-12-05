#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Pure High Astromancer Solarian rules (no server types) so they compile in
// contrib/tests/TempestKeepPolicyChecks.cpp. Values verified 2026-11-15 against
// boss_astromancer.cpp, tbcmangos.creature_template / spell_template, the
// client DBCs (SpellRadius 13 = 10 yd, 14 = 8 yd; SpellDuration 32 = 6 s;
// SpellCastTimes 5 = 2 s) and the map 550 collision model.
// See Server_Commands/High_Astromancer_Solarian_Raid_Strategy.md.
namespace ai { namespace SolarianPolicy
{
    constexpr uint32_t NPC_SOLARIAN = 18805, NPC_AGENT = 18925, NPC_PRIEST = 18806, NPC_SPOTLIGHT = 18928;
    constexpr uint32_t SPELL_WRATH = 42783;          // 6 s on a random non-top-threat player
    constexpr uint32_t SPELL_WRATH_BLAST = 42787;    // on expiry: 10 yd, 5400–6600 arcane + knockback
    constexpr uint32_t SPELL_ARCANE_MISSILES = 33031;
    constexpr uint32_t MISSILE_INTERVAL_MS = 1000;
    constexpr float MISSILE_TICK_DAMAGE = 3000.0f;
    constexpr uint32_t SPELL_PSYCHIC_SCREAM = 34322; // void form, 8 yd fear every 20 s
    constexpr uint32_t SPELL_VOID_BOLT = 39329;
    constexpr uint32_t SPELL_TRANSFORM = 39117;      // below 20%
    constexpr uint32_t SPELL_GREAT_HEAL = 33387;     // priest, 2 s, interruptible
    constexpr uint32_t SPELL_ARCANE_TORRENT = 33390; // priest, 8 yd silence
    constexpr uint32_t SPELL_FEAR_WARD = 6346;

    constexpr float PI = 3.14159265f, TWO_PI = 6.2831853f, DEG = PI / 180.0f;

    // Room: a 12 yd dais (z 18.0), a shallow dish to 14.9 at 44 yd, rising to
    // 19.9 at 84 yd; no obstacles. Split phase teleports her to the centre.
    constexpr float CENTER_X = 432.909f, CENTER_Y = -373.424f, CENTER_Z = 17.96f;
    constexpr float ROOM_RADIUS = 52.0f, ENCOUNTER_RADIUS = 110.0f;

    constexpr float VOID_HEALTH = 20.0f;
    enum class Phase { Normal, Split, Void };
    inline Phase PhaseOf(bool bossVisible, float healthPct, bool transformed)
    {
        if (transformed || (bossVisible && healthPct < VOID_HEALTH)) return Phase::Void;
        return bossVisible ? Phase::Normal : Phase::Split;
    }

    constexpr float WRATH_RADIUS = 10.0f, WRATH_CLEAR = 14.0f, WRATH_GOOD = 18.0f;
    constexpr float SCREAM_RADIUS = 8.0f, SCREAM_CLEAR = 12.0f;
    constexpr float RING_HEALER = 20.0f, RING_RANGED = 27.0f;   // both outside Psychic Scream
    constexpr float SPOT_TOLERANCE = 4.0f, ANCHOR_SHIFT = 6.0f;
    constexpr float WRATH_MAX_DAMAGE = 6600.0f;
    inline float SlotBearing(int index, int count, float offset)
    {
        return offset + TWO_PI * float(std::max(0, index)) / float(std::max(1, count));
    }

    // Wrath carrier: the best spot keeps every other player out of the blast
    // (clearance capped at WRATH_GOOD so a far corner does not beat a near
    // safe one) and is reached before the aura runs out.
    inline float WrathTravel(float runSpeed, int32_t remainingMs)
    {
        return std::max(0.0f, runSpeed) * float(std::max(0, remainingMs - 300)) / 1000.0f;
    }

    inline float WrathSpotScore(float clearance, float travel, int32_t remainingMs, float runSpeed)
    {
        float score = std::min(clearance, WRATH_GOOD) * 10.0f - travel;
        if (travel > WrathTravel(runSpeed, remainingMs)) score -= 500.0f;
        if (clearance < WRATH_CLEAR) score -= 1000.0f;
        return score;
    }

    // Kill order: priests (they heal her), agents on healers, loose agents,
    // tanked agents, then Solarian herself.
    enum class Add { Agent, Priest, Boss };
    inline int KillPriority(Add add, bool victimIsTank, bool healerVictim)
    {
        switch (add)
        {
            case Add::Priest: return 90;
            case Add::Agent: return healerVictim ? 80 : victimIsTank ? 60 : 70;
            case Add::Boss: return 10;
        }
        return 0;
    }

    // Agent AoE stack (2026-11-27). Each split summons 5 Agents per spotlight
    // (33362 base points 4 -> 15 Agents, 26-28k HP each, rank 0, no mechanic
    // immunity), each on a random player with 100000 threat. Single-target focus
    // on a raid spread over 10-27 yd rings kept them alive 60-90 s, through the
    // whole 70 s boss window (11:55 wipe, 9 splits, boss never reached 20%).
    // The raid now collapses onto the room centre for the split and while at least
    // AGENT_STACK_MIN Agents live, so the Agents converge on one spot and the
    // generic AoE (Blizzard, Rain of Fire, Consecration, Swipe, Multi-Shot...)
    // hits them all. No split in void form, so the stack never applies there.
    constexpr unsigned AGENT_STACK_MIN = 3;
    constexpr float STACK_TANK = 1.5f, STACK_MELEE = 2.5f, STACK_HEALER = 3.5f, STACK_RANGED = 5.0f;
    constexpr float STACK_TOLERANCE = 2.5f;
    // In the stack a Wrath carrier runs out alone; the rest only step away when
    // it is still close this near the blast (it failed to get clear).
    constexpr int32_t STACK_WRATH_GRACE_MS = 2500;
    inline bool AgentStack(Phase phase, unsigned agents)
    {
        return phase == Phase::Split || (phase == Phase::Normal && agents >= AGENT_STACK_MIN);
    }
    inline bool CarrierHazard(bool stack, int32_t remainingMs)
    {
        return !stack || remainingMs <= STACK_WRATH_GRACE_MS;
    }
    inline float StackRing(bool tank, bool healer, bool ranged)
    {
        return tank ? STACK_TANK : healer ? STACK_HEALER : ranged ? STACK_RANGED : STACK_MELEE;
    }
    // Melee DPS stay in the stack on the Agents; the Priests at the spotlights are
    // left to ranged DPS, the Priest tanks and the Great Heal interrupters.
    constexpr int STACK_MELEE_PRIEST = 50;
    inline int StackKillPriority(Add add, int priority, bool stack, bool melee)
    {
        return stack && melee && add == Add::Priest ? STACK_MELEE_PRIEST : priority;
    }
    // A ranged DPS holds its stack spot while its target is in range from there.
    inline bool HoldStackForTarget(float spotToTarget, float range)
    {
        return spotToTarget <= std::max(0.0f, range - 1.0f);
    }

    inline int PriestTank(unsigned priestSlot, int tanks)
    {
        return tanks > 1 ? 1 + int(priestSlot % unsigned(tanks - 1)) : -1;
    }

    // Give the raid a shared focus within each priority tier. Proximity only
    // breaks ties for tanks picking up loose adds.
    inline int FocusScore(int priority, float healthPct)
    {
        return priority * 1000 - int(healthPct * 4.0f);
    }

    struct HealPriority
    {
        int tier = 0;
        float projectedPct = 100.0f;
    };

    constexpr int URGENT_HEAL_TIER = 3;
    inline float MissileDamage(unsigned ticks, float absorb)
    {
        return std::max(0.0f, float(ticks) * MISSILE_TICK_DAMAGE - absorb);
    }

    // Deadline to prevent lethal damage, or to stabilize an injured player
    // projected to finish the channel below 35%. Zero means no rescue needed.
    inline uint32_t MissileHealDeadline(float health, float maxHealth, float absorb, unsigned ticks, uint32_t nextTickMs)
    {
        for (unsigned tick = 1; tick <= ticks; ++tick)
            if (MissileDamage(tick, absorb) >= health)
                return nextTickMs + (tick - 1) * MISSILE_INTERVAL_MS;
        if (ticks && health < maxHealth && health - MissileDamage(ticks, absorb) < maxHealth * 0.35f)
            return nextTickMs + (ticks - 1) * MISSILE_INTERVAL_MS;
        return 0;
    }

    inline HealPriority HealingPriority(float health, float maxHealth, float missileDamage, bool wrath, bool tanking, float addDamage)
    {
        if (health <= 0.0f || maxHealth <= 0.0f) return {};
        // Budget for the next two remaining missile ticks, the Wrath blast if imminent,
        // and one swing from each Agent close enough to hit this player.
        float const projected = (health - missileDamage - (wrath ? WRATH_MAX_DAMAGE : 0.0f) - addDamage) * 100.0f / maxHealth;
        float const current = health * 100.0f / maxHealth;
        bool const pressured = missileDamage > 0.0f || wrath || tanking || addDamage > 0.0f;
        if (health >= maxHealth) return {}; // the separate rescue can shield a full-health target
        if (projected <= 0.0f || current < 30.0f) return { 4, projected };
        if (pressured && (projected < 40.0f || current < 55.0f)) return { URGENT_HEAL_TIER, projected };
        if (pressured && current < 90.0f) return { 2, projected };
        return {};
    }

    constexpr float BOSS_THREAT_FLOOR = 1200.0f, THREAT_CAP = 0.85f;
    inline bool ThreatReady(float own, float tank, bool tankHolds)
    {
        return tankHolds && std::isfinite(own) && std::isfinite(tank) && tank >= BOSS_THREAT_FLOOR && own < tank * THREAT_CAP;
    }
} }
