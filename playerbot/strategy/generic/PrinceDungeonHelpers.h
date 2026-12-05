#pragma once
#include "playerbot/strategy/Value.h"
#include "PrincePolicy.h"

namespace ai { namespace Karazhan
{
    constexpr uint32 NPC_PRINCE = 15690, NPC_PRINCE_INFERNAL = 17646, NPC_PRINCE_AXE = 17650;
    // Static landing spots; infernals only fall on unused ones.
    constexpr uint32 NPC_PRINCE_INFERNAL_TARGET = 17644;
    constexpr uint32 SPELL_PRINCE_ENFEEBLE = 30843, SPELL_PRINCE_NOVA = 30852;
    constexpr uint32 SPELL_PRINCE_PAIN_1 = 30854, SPELL_PRINCE_PAIN_3 = 30898;
    constexpr uint32 SPELL_PRINCE_SUNDER = 30901, SPELL_PRINCE_AMPLIFY = 39095;
    struct PrinceState
    {
        ObjectGuid boss, tank;
        std::vector<ObjectGuid> infernals, axes, landing;
        uint32 scanned = 0, started = 0, frame = 0, phaseStarted = 0;
        int phase = 1;
        bool nova = false, thirdNovaSeen = false;
        // Enfeeble cycle: once its one Nova has finished, players without
        // Enfeeble may return while the enfeebled still hold outside.
        bool enfeebleCycle = false, novaCasting = false, novaDone = false;
    };
    class PrinceStateValue : public ManualSetValue<PrinceState>
    {
    public:
        PrinceStateValue(PlayerbotAI* ai) : ManualSetValue<PrinceState>(ai, PrinceState(), "prince state") {}
    };
    struct PrinceMovePlan
    {
        bool valid = false;
        bool relocating = false, lanesBlocked = false;
        // Committed emergency escape (may cross fire); exposure is its
        // planned fire yards, used to cancel when new fire lands on the path.
        bool escaping = false;
        float exposure = 0;
        uint32 lanesChecked = 0;
        uint32 launched = 0, attempted = 0, escapeAttempted = 0;
        // Committed multi-leg approach (melee slot, ranged band) that weaves
        // between infernals; replanned when the boss moves or fire lands on it.
        bool approaching = false;
        PrincePolicy::Point bossAt;
        // Cached "a reachable rear slot exists" check, and a hold after no
        // landing-free band spot could be reached.
        bool rearOpen = false;
        uint32 rearChecked = 0, landingHold = 0;
        // Nova knock-back aim for this cycle, and a hold after no aim launched.
        bool throwAimed = false;
        float throwAngle = 0;
        uint32 throwChecked = 0, throwHold = 0;
        // Approach through a gap narrower than the reservations.
        bool tight = false;
        // When this bot first had no way back to its role position.
        uint32 blockedSince = 0;
        PrincePolicy::Point goal;
        std::vector<PrincePolicy::Point> path;
        std::string reason;
    };
    class PrinceMovePlanValue : public ManualSetValue<PrinceMovePlan>
    {
    public:
        PrinceMovePlanValue(PlayerbotAI* ai) : ManualSetValue<PrinceMovePlan>(ai, PrinceMovePlan(), "prince movement") {}
    };
    struct PrinceEncounter
    {
        Unit* boss = nullptr;
        Player* tank = nullptr;
        bool active = false, nova = false;
        int phase = 1;
        PrinceState state;
        PrincePolicy::Scene scene;
        std::vector<Unit*> infernals, axes;
    };
    PrinceEncounter GetPrinceEncounter(PlayerbotAI* ai);
    bool PrinceGroupNeedsStrategy(PlayerbotAI* ai);
    bool PrinceEnableGroup(PlayerbotAI* ai);
    bool PrinceEscaping(PlayerbotAI* ai);
    bool PrinceNeedsPosition(PlayerbotAI* ai);
    bool PrinceMove(PlayerbotAI* ai);
    bool PrinceAllowsMovement(PlayerbotAI* ai, std::string const& name);
    bool PrinceAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool PrinceAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    Unit* GetPrinceTarget(PlayerbotAI* ai);
    Unit* GetPrinceHealTarget(PlayerbotAI* ai);
    Player* GetPrinceDispelTarget(PlayerbotAI* ai);
    std::string GetPrinceDefensiveSpell(PlayerbotAI* ai);
    int PrinceHealingPriority(PlayerbotAI* ai, Unit const* target);
    bool PrincePetNeedsRecall(PlayerbotAI* ai);
    void PrinceRecallPet(PlayerbotAI* ai);
} }
