#pragma once
#include "playerbot/strategy/Value.h"
#include "NightbanePolicy.h"
#include <vector>

// Nightbane (Karazhan, Master's Terrace). See Server_Commands/Nightbane_Raid_Strategy.md.
namespace ai { namespace Karazhan
{
    constexpr uint32 NPC_NIGHTBANE = 17225, NPC_RESTLESS_SKELETON = 17261;
    constexpr uint32 SPELL_NIGHTBANE_CHARRED_EARTH = 30129, SPELL_NIGHTBANE_BELLOWING_ROAR = 36922;
    constexpr uint32 SPELL_NIGHTBANE_RAIN_OF_BONES = 37098, SPELL_NIGHTBANE_RAIN_OF_BONES_PULSE = 37091;
    constexpr uint32 SPELL_NIGHTBANE_SEARING_CINDERS = 30127;
    constexpr uint32 SPELL_NIGHTBANE_DISTRACTING_ASH_AIR = 30130, SPELL_NIGHTBANE_DISTRACTING_ASH_GROUND = 30280;
    constexpr uint32 SPELL_NIGHTBANE_SMOLDERING_BREATH = 30210;
    constexpr uint32 SPELL_FEAR_WARD = 6346, SPELL_TREMOR_TOTEM = 8143;
    struct NightbaneHazard { float x = 0.0f, y = 0.0f, z = 0.0f, radius = 0.0f; bool rain = false; };
    struct NightbaneState
    {
        ObjectGuid boss;
        std::vector<ObjectGuid> skeletons;
        std::vector<NightbaneHazard> hazards;
        uint32 scanned = 0, addScan = 0, lastEngaged = 0;
        uint32 lastMove = 0, noSpotUntil = 0, escapeLaunched = 0, trappedUntil = 0;
        float moveX = 0.0f, moveY = 0.0f, moveZ = 0.0f, escapeX = 0.0f, escapeY = 0.0f;
        bool moveReserved = false;
        // Set once the boss reached the hover point; moving away from it afterwards is the landing path.
        bool hovered = false;
        // Ground: since when the boss has been on the main tank (0 = not on it).
        uint32 mainVictimSince = 0;
        // Main tank placement: last move launched, cached plan (valid while fresh).
        uint32 tankMoveAt = 0, tankPlanAt = 0;
        float tankX = 0.0f, tankY = 0.0f, tankZ = 0.0f;
        bool tankPlanValid = false, tankPlanPatch = false;
        bool tankDragPending = false, tankDragRejected = false;
        float tankDragBossX = 0.0f, tankDragBossY = 0.0f;
        float tankRejectedX = 0.0f, tankRejectedY = 0.0f;
        // Start of the last Smoldering Breath cast seen this ground phase (0 = none).
        uint32 lastBreathAt = 0;
        // Main-tank pickups this ground phase (1 = the opener).
        uint32 groundPickups = 0;
        // Landing/intro tank spot (best facing) and the last plan-log time.
        uint32 landPlanAt = 0, tankLogAt = 0;
        float landX = 0.0f, landY = 0.0f, landZ = 0.0f, landForX = 0.0f, landForY = 0.0f;
        bool landPlanValid = false;
    };
    class NightbaneStateValue : public ManualSetValue<NightbaneState>
    {
    public:
        NightbaneStateValue(PlayerbotAI* ai) : ManualSetValue<NightbaneState>(ai, NightbaneState(), "nightbane state") {}
    };
    struct NightbaneEncounter
    {
        Unit* boss = nullptr;
        std::vector<Unit*> skeletons;
        std::vector<NightbaneHazard> hazards;
        bool active = false, air = false, raining = false;
        // breathing: Smoldering Breath cast in progress (2.0 s), facing frozen at cast start.
        // landing: the boss left the hover point and is flying landing path 1.
        bool breathing = false, landing = false;
        float facing = 0.0f;
        uint32 mainHeldMs = 0;
        uint32 sinceBreathMs = 0;
        bool breathSeen = false, opener = false;
    };
    NightbaneEncounter GetNightbaneEncounter(PlayerbotAI* ai);
    bool NightbaneSupport(PlayerbotAI* ai, Player* member);
    Unit* GetNightbaneTarget(PlayerbotAI* ai);
    bool NightbaneAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool NightbaneAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool NightbaneEscaping(PlayerbotAI* ai);
    // Intro flight (boss levitating, not yet in combat) or the 2 s after it touches down.
    Unit* GetNightbaneIntroBoss(PlayerbotAI* ai);
    // Intro: the main tank should be in its tank form before the boss lands.
    bool NightbaneIntroNeedsTankForm(PlayerbotAI* ai);
    // Destination still clear of patches and, during the cast, of the breath cone.
    bool NightbaneSpotSafe(PlayerbotAI* ai, float x, float y);
    // Main tank takes the ground boss back from anyone, including another tank.
    bool NightbaneMainTankTaunt(PlayerbotAI* ai, Unit* target);
    bool NightbaneEscapeStalled(PlayerbotAI* ai);
    void NightbaneMarkTrapped(PlayerbotAI* ai, uint32 duration);
    void NightbaneNoteEscape(PlayerbotAI* ai);
    bool NightbaneBackoff(PlayerbotAI* ai);
    // Main tank owns the move while Nightbane follows.
    bool NightbaneTankDragging(PlayerbotAI* ai);
    // Threat holds that only keep skeletons alive: a skeleton no tank holds, or the
    // hovering (support-threat-only) boss.
    bool NightbaneThreatExempt(PlayerbotAI* ai, Unit* target);
    bool NightbaneNeedsPosition(PlayerbotAI* ai);
    bool GetNightbanePosition(PlayerbotAI* ai, bool escape, float& x, float& y, float& z, bool& charredDrag);
    Player* GetNightbaneDispelTarget(PlayerbotAI* ai);
    // Priest Fear Ward on the main tank, shaman Tremor Totem (Bellowing Roar).
    Unit* GetNightbaneFearCounterTarget(PlayerbotAI* ai);
} }
