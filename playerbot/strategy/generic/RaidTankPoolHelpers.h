#pragma once
#include "playerbot/strategy/Value.h"
#include "RaidTankPoolPolicy.h"
#include <vector>

namespace ai { namespace RaidTankPool
{
    struct RaidTankPoolState
    {
        bool active = false;
        uint32 scanned = 0;
        uint32 generation = 0;
        uint32 tankCount = 0;
        uint32 mobCount = 0;
        std::vector<RaidTankPoolPolicy::Assignment> assignments;
    };

    class RaidTankPoolStateValue : public ManualSetValue<RaidTankPoolState>
    {
    public:
        RaidTankPoolStateValue(PlayerbotAI* ai)
            : ManualSetValue<RaidTankPoolState>(ai, RaidTankPoolState(), "raid tank pool state") {}
    };

    // Refresh shared group tank assignments (rate-limited to ~250 ms across the group).
    void Refresh(PlayerbotAI* ai);

    bool IsActive(PlayerbotAI* ai);

    // Returns this tank's assigned living in-combat target (or nullptr if pool is inactive).
    Unit* GetAssignedTarget(PlayerbotAI* ai, bool* outPrimaryOwner = nullptr);

    // True when a spare tank is explicitly assigned to assist on Skull (only 1 live mob left).
    bool AllowsSkullAssist(PlayerbotAI* ai, Unit const* target);

    // True when this tank is the primaryOwner of `target` and another group tank currently holds aggro.
    bool ShouldTauntOwnAssignment(PlayerbotAI* ai, Unit const* target);

    // True when `creature` is protected by RaidTrashCc and should not hijack tank rescue
    // (returns false only if CC has dropped, controller is dead/missing/far, and a healer is in melee).
    bool IsPoolCcBlockedForRescue(PlayerbotAI* ai, Unit* creature);
} }
