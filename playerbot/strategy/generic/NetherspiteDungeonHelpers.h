#pragma once
#include "playerbot/strategy/Value.h"
#include "NetherspitePolicy.h"
#include <map>
#include <string>

namespace ai { namespace Karazhan
{
    struct NetherspiteState
    {
        ObjectGuid boss;
        std::array<ObjectGuid, 3> portals{}, owners{}, incoming{};
        std::array<std::vector<ObjectGuid>, 3> retired{};
        std::array<uint32, 3> pendingSince{}, blockedUntil{};
        std::array<std::map<ObjectGuid, uint32>, 3> retryAfter{};
        std::array<bool, 3> relocate{};
        bool recentering = false;
        NetherspitePolicy::Point recenterGoal;
        uint32 recenterStarted = 0;
        bool recentered = false;
        uint32 redSoakStarted = 0;
        uint32 sessionStarted = 0, generation = 0, frame = 0;
        uint32 scanned = 0, phaseStarted = 0, reported = 0, diagnosed = 0;
        bool banish = false, awaitingPortals = false;
        std::vector<NetherspitePolicy::Circle> voids;
    };
    class NetherspiteStateValue : public ManualSetValue<NetherspiteState>
    {
    public:
        NetherspiteStateValue(PlayerbotAI* ai) : ManualSetValue<NetherspiteState>(ai, NetherspiteState(), "netherspite state") {}
    };
    struct NetherspiteMovePlan
    {
        bool valid = false;
        uint32 launched = 0;
        int colour = -1;
        NetherspitePolicy::Point goal;
        std::vector<NetherspitePolicy::Point> path;
        std::string reason;
    };
    class NetherspiteMovePlanValue : public ManualSetValue<NetherspiteMovePlan>
    {
    public:
        NetherspiteMovePlanValue(PlayerbotAI* ai) : ManualSetValue<NetherspiteMovePlan>(ai, NetherspiteMovePlan(), "netherspite movement") {}
    };
    struct NetherspiteEncounter
    {
        Unit* boss = nullptr;
        std::array<Unit*, 3> portals{};
        bool active = false, banish = false;
        NetherspiteState state;
        NetherspitePolicy::Scene scene;
    };
    NetherspiteEncounter GetNetherspiteEncounter(PlayerbotAI* ai);
    int NetherspiteHealingPriority(NetherspiteEncounter const& fight, Unit const* target);
    bool NetherspiteGroupNeedsStrategy(PlayerbotAI* ai);
    bool NetherspiteEnableGroup(PlayerbotAI* ai);
    bool NetherspiteAllowsMovement(PlayerbotAI* ai, std::string const& name);
    bool NetherspiteAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool NetherspiteAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    Unit* GetNetherspiteTarget(PlayerbotAI* ai);
    bool NetherspiteNeedsPosition(PlayerbotAI* ai);
    bool NetherspiteCanCastFromHere(PlayerbotAI* ai);
    bool NetherspiteMove(PlayerbotAI* ai);
    void NetherspiteReportBlocked(PlayerbotAI* ai);
} }
