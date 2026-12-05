#pragma once
#include "playerbot/strategy/Value.h"
#include "GruulPolicy.h"

namespace ai { namespace GruulsLair
{
    constexpr uint32 NPC_GRUUL = 19044, SPELL_GRUUL_CAVE = 36240, SPELL_GRUUL_GROWTH = 36300;
    constexpr uint32 SPELL_GRUUL_SLAM = 33525, SPELL_GRUUL_GRASP = 33572, SPELL_GRUUL_STONED = 33652;
    constexpr uint32 SPELL_GRUUL_SHATTER = 33654, SPELL_GRUUL_REVERB = 36297;
    struct GruulState
    {
        ObjectGuid boss, main, off;
        std::vector<GruulPolicy::Field> fields;
        uint32 scanned = 0, started = 0, nextSlam = 0, slamCreated = 0, frame = 0, nextSilence = 0;
        uint32 pullRequested = 0, slamStarted = 0, shatterCreated = 0;
        bool engaged = false, shatterSeen = false, shatterCompleted = false;
        bool slamSeen = false, silenceSeen = false;
    };
    class GruulStateValue : public ManualSetValue<GruulState>
    {
    public:
        GruulStateValue(PlayerbotAI* ai) : ManualSetValue<GruulState>(ai, GruulState(), "gruul state") {}
    };
    struct GruulMove
    {
        bool valid = false, spread = false;
        uint32 launched = 0, attempted = 0;
        // 0 strict route, 1 native route, 2 native MovePoint, 3 sampled mesh re-entry step.
        uint8 stage = 0;
        uint32 failures = 0;
        GruulPolicy::Point goal;
        std::vector<GruulPolicy::Point> path;
        std::string attackReason, spellReason, positionReason;
        uint32 attackLogged = 0, spellLogged = 0, positionLogged = 0;
    };
    class GruulMoveValue : public ManualSetValue<GruulMove>
    {
    public:
        GruulMoveValue(PlayerbotAI* ai) : ManualSetValue<GruulMove>(ai, GruulMove(), "gruul movement") {}
    };
    struct GruulEncounter
    {
        bool active = false, spread = false, preSpread = false, engaged = false, shatter = false, silenceSoon = false;
        Unit* boss = nullptr;
        Player* main = nullptr;
        Player* off = nullptr;
        unsigned growth = 0;
        GruulState state;
        std::vector<Player*> members;
    };
    struct GruulSpell { std::string name; Unit* target = nullptr; bool urgent = false; };
    GruulEncounter GetGruulEncounter(PlayerbotAI* ai);
    bool GruulGroupNeedsStrategy(PlayerbotAI* ai);
    bool GruulEnableGroup(PlayerbotAI* ai);
    bool GruulRequestPull(PlayerbotAI* ai,Player* requester);
    bool GruulAllowsDamage(PlayerbotAI* ai);
    bool GruulMayStartAttack(PlayerbotAI* ai);
    bool GruulDanger(PlayerbotAI* ai);
    bool GruulNeedsPosition(PlayerbotAI* ai);
    bool GruulPosition(PlayerbotAI* ai);
    bool GruulAllowsMovement(PlayerbotAI* ai, std::string const& name);
    bool GruulAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool GruulAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    Unit* GetGruulTarget(PlayerbotAI* ai);
    Unit* GetGruulHealTarget(PlayerbotAI* ai);
    int GruulHealPriority(PlayerbotAI* ai, Unit const* target);
    GruulSpell GruulSupport(PlayerbotAI* ai);
    bool GruulSupportPossible(PlayerbotAI* ai, std::string const& name, Unit* target);
    bool GruulPetUnsafe(PlayerbotAI* ai);
    void GruulRecallPet(PlayerbotAI* ai);
} }
