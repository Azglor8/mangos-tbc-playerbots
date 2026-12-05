#pragma once
#include <cstdint>

// Pure rules for hunters' Misdirection on a raid boss pull, so
// contrib/tests/KazzakPolicyChecks.cpp can compile them without server types.
// Spell data verified 2026-11-01: 34477 (100 yd, 2 min, 3 charges) carries effect 130
// REDIRECT_THREAT; 35079 sits on the target, and a second Misdirection on a target that
// has it fails (patch 2.3.0, Hunter.cpp), so hunters take turns.
namespace ai { namespace RaidMisdirectionPolicy
{
    constexpr uint32_t SPELL_MISDIRECTION = 34477, SPELL_ON_TANK = 35079;
    constexpr float RANGE = 100.0f;
    // Tanks build ~500 threat/s, so this is about the first 30 s, and it comes round again
    // after a threat wipe. Beyond it the tank no longer needs the help.
    constexpr float PULL_TANK_THREAT = 15000.0f;

    // 5-man dungeon bosses are rank-1 elites one or more levels (skull) above the tank.
    constexpr int DUNGEON_BOSS_LEVEL_GAP = 2;
    inline bool SkullLevel(int creatureLevel, int tankLevel) { return creatureLevel >= tankLevel + DUNGEON_BOSS_LEVEL_GAP; }

    inline bool TankEngaged(bool bossOnTank, bool tankInMelee) { return bossOnTank || tankInMelee; }
    inline bool PullWindow(float tankThreat) { return tankThreat < PULL_TANK_THREAT; }
    // The lowest GUID among hunters ready to cast goes first, so two bots updating in one
    // tick cannot collide on the tank's single 35079.
    inline bool MyTurn(uint32_t ownGuid, uint32_t lowestReadyGuid) { return ownGuid <= lowestReadyGuid; }
} }
