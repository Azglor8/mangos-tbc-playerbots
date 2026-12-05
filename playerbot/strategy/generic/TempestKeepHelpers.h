#pragma once
#include "playerbot/strategy/Value.h"
#include "AlarPolicy.h"
#include "VoidReaverPolicy.h"
#include "SolarianPolicy.h"
#include "KaelthasPolicy.h"
#include <string>
#include <vector>

struct SpellEntry;
namespace G3D { class Vector3; }

// Tempest Keep: The Eye (map 550). Al'ar (19514), Void Reaver (19516), High
// Astromancer Solarian (18805) and Kael'thas Sunstrider (19622). Pure rules live in
// AlarPolicy.h / VoidReaverPolicy.h / SolarianPolicy.h / KaelthasPolicy.h; this
// layer reads the server state.
// See Server_Commands/Alar_Raid_Strategy.md, Void_Reaver_Raid_Strategy.md and
// High_Astromancer_Solarian_Raid_Strategy.md, Kaelthas_Sunstrider_Raid_Strategy.md.
namespace ai { namespace TempestKeep
{
    constexpr uint32 MAP_THE_EYE = 550;
    enum class Boss { None, Alar, VoidReaver, Solarian, Kaelthas };

    // Per-bot memory, reset when a fight strategy is switched off.
    struct TempestKeepState
    {
        Boss kind = Boss::None;
        ObjectGuid boss, engaged;
        uint32 bossScan = 0, addScan = 0;
        std::vector<ObjectGuid> adds;               // embers + flame patches / agents + priests + spotlights
        // Al'ar: phase 2 seen (sticky), last platform he reached or headed to.
        bool sawPhaseTwo = false;
        int platform = -1;
        // Al'ar quills ramps (2026-11-22): tanks 0/1 swapped for platform ownership,
        // ramps assigned for the current quills, floor catch platform (-1: none).
        // tankOrder pins initial tank sorting so mid-fight HP/form changes never swap roles.
        int alarShift = 0;
        bool quillsAssigned = false;
        int catchPlatform = -1;
        std::vector<ObjectGuid> tankOrder;
        std::vector<std::pair<ObjectGuid, uint32>> alarDots;
        ObjectGuid alarMdEmber, alarMdTank;
        uint32 alarMdStarted = 0;
        // Ring anchor (boss position the ring spots were built around).
        bool anchored = false;
        float anchorX = 0.0f, anchorY = 0.0f;
        // Movement bookkeeping (Karathress pattern).
        uint32 lastMove = 0, lastNoPath = 0;
        float moveX = 0.0f, moveY = 0.0f;
        bool urgentMove = false;
        // Kael'thas: weapons seen, Kael attackable seen, transition seen (all sticky).
        bool sawWeapons = false, sawSolo = false, kaelTransition = false;
        int loggedPhase = -1;
        uint32 lastInterrupt = 0;
        // 2026-12-01 (21:37 pull): Sanguinar Roar clock, Earth totem override restore, sticky Longbow hunter.
        bool sanguinarUp = false, sawRoarCast = false, roarWasReady = false, hasSeenRoar = false;
        uint32 sanguinarStartMs = 0, lastRoarLandedMs = 0;
        uint8 savedEarthTotem = 0;
        ObjectGuid longbowHunterGuid;
    };
    class TempestKeepStateValue : public ManualSetValue<TempestKeepState>
    {
    public:
        TempestKeepStateValue(PlayerbotAI* ai) : ManualSetValue<TempestKeepState>(ai, TempestKeepState(), "tempest keep state") {}
    };

    struct OrbThreat { float x, y, z; int32 etaMs; };
    struct WrathCarrier { Player* player; int32 remainingMs; };

    struct Encounter
    {
        Boss kind = Boss::None;
        bool active = false;
        Unit* boss = nullptr;
        // Living group tanks in the room: main tank flag, off-tank, off-tank 2, then max health.
        std::vector<Player*> tanks;
        // Al'ar
        AlarPolicy::Phase alarPhase = AlarPolicy::Phase::One;
        int platform = -1;                       // landing point he is at or bound for
        bool quillsInbound = false;
        int alarCatch = -1;                      // floor catch platform of the third tank
        std::vector<Unit*> embers, patches;
        // Void Reaver: Arcane Orbs in flight (impact point, ms to impact).
        std::vector<OrbThreat> orbs;
        // Solarian
        SolarianPolicy::Phase solPhase = SolarianPolicy::Phase::Normal;
        ObjectGuid missileTarget;
        uint32 missileTicks = 0, nextMissileMs = 0;
        std::vector<Unit*> agents, priests, spotlights;
        std::vector<WrathCarrier> carriers;
        // Kael'thas
        KaelthasPolicy::Phase kaelPhase = KaelthasPolicy::Phase::Advisors;
        bool barrier = false;                    // Shock Barrier on Kael
        std::vector<Unit*> advisors;             // attackable advisors (not feigning)
        std::vector<Unit*> weapons, phoenixes, eggs, flameStrikes, vapors;
        // 2026-12-01: Capernian and her warlock tank (living bot warlock in the hall with the most Fire Resistance).
        Unit* capernian = nullptr;
        Unit* sanguinar = nullptr;
        Unit* thaladred = nullptr;
        Unit* telonicus = nullptr;
        Unit* longbow = nullptr;
        Unit* devastation = nullptr;
        Unit* cosmicInfuser = nullptr;
        Unit* staffWeapon = nullptr;
        Player* capernianWarlock = nullptr;
        Player* longbowHunter = nullptr;
        Player* devastationTank = nullptr;
        Player* weaponAoeTank = nullptr;
        bool capernianSettled = false;           // attacks the warlock (or he leads the threat)
        bool capernianLead = false;              // the warlock's threat is 130%+ of anyone else's
        bool longbowSettled = false;             // Longbow attacks its hunter tank (or hunter leads threat)
        bool tremorWindow = false;               // pre-emptive Tremor Totem override active around Bellowing Roar
    };

    char const* BossName(Boss kind);
    Encounter GetEncounter(PlayerbotAI* ai, Boss kind);
    // Whichever of the three is active for this bot.
    Encounter GetActiveEncounter(PlayerbotAI* ai);

    // Target ownership (null: no damage for this bot right now).
    Unit* GetTarget(PlayerbotAI* ai, Encounter const& fight);
    Unit* GetTaunt(PlayerbotAI* ai, Encounter const& fight, std::string& spell);
    bool AlarSupport(PlayerbotAI* ai, Encounter const& fight, bool execute);
    // Solarium Priest Great Heal: the elected interrupter's spell, or empty.
    std::string GetInterrupt(PlayerbotAI* ai, Encounter const& fight, Unit*& target);
    // Solarian void form: a priest bot's Fear Ward for the boss tank.
    Unit* GetFearWard(PlayerbotAI* ai, Encounter const& fight);
    // Kael'thas, Lord Sanguinar (2026-12-01): pre-emptive Tremor override and restore previous Earth totem.
    bool GetTremor(PlayerbotAI* ai, Encounter const& fight);
    char const* GetRestoreEarthTotem(PlayerbotAI* ai, Encounter const& fight);
    void RecordPreviousEarthTotem(PlayerbotAI* ai);
    void ClearRestoredEarthTotem(PlayerbotAI* ai);
    // Fear Ward is saved for Sanguinar's tank while Kael'thas is alive in his hall.
    bool KaelFearWardReserved(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    // Capernian's warlock tank: Searing Pain target (in range and sight), else null.
    Unit* CapernianSearingPain(PlayerbotAI* ai, Encounter const& fight);
    // Hunters: Misdirection onto the warlock (RaidMisdirection pickup).
    bool CapernianMisdirection(PlayerbotAI* ai, Unit*& capernian, Player*& warlock);
    // Her warlock tank / Longbow hunter tank and capped ranged DPS ignore the generic threat cap.
    bool KaelThreatExempt(PlayerbotAI* ai, Unit* target);
    // 2026-12-01: one hunter (lowest GUID with Misdirection ready) keeps it for her warlock tank.
    bool CapernianMisdirectionReserved(PlayerbotAI* ai);
    // Phase 2 Weapons: Longbow Hunter Distracting Shot / pet pull-off, Paladin Consecration, Raid AoE burn.
    bool KaelWeaponCombatWork(PlayerbotAI* ai, Encounter const& fight);
    bool KaelWeaponCombatAct(PlayerbotAI* ai, Encounter const& fight);
    // Longbow's dedicated hunter tank keeps its Misdirection / focus on Longbow.
    bool KaelLongbowHunterReserved(PlayerbotAI* ai);
    // Legendary weapons (2026-12-01): loot the role's weapon, wear it, put the stored set back.
    bool KaelWeaponWork(PlayerbotAI* ai, Encounter const& fight);
    // 2026-12-01: on-use effects of the worn legendaries (Staff field, Bulwark barrier).
    // 2026-12-01 (16:16 pull): Thaladred's fixate target kites him round the west room.
    bool KaelKiter(Player* bot);
    // The kiter is on its kite run: an instant cast turns it without ending the run.
    bool KaelKiting(PlayerbotAI* ai);
    bool KaelWeaponUseWork(PlayerbotAI* ai, Encounter const& fight);
    bool KaelWeaponUseAct(PlayerbotAI* ai, Encounter const& fight);
    bool KaelWeaponAct(PlayerbotAI* ai, Encounter const& fight);
    bool KaelWeaponsStored(Player* bot);
    // Puts every stored item back (true while something is still to restore).
    bool KaelRestoreWeapons(PlayerbotAI* ai);
    SolarianPolicy::HealPriority SolarianHealingPriority(Encounter const& fight, Unit* target);
    float SolarianArcaneAbsorb(Unit const* target);
    bool SolarianAddThreatExempt(PlayerbotAI* ai, Unit* target);

    bool Urgent(PlayerbotAI* ai, Encounter const& fight);
    // 2026-11-22: a unit in an active fall (FALL_MOTION_TYPE or IsFalling(); never normal
    // walking splines) must not be given another move; a unit left hanging in the air is
    // dropped down onto safe floor.
    bool Falling(Unit const* unit);
    bool Floating(Unit* unit);
    // Al'ar Flame Quills: this pet stands on a ledge inside the quills (its owner may be on
    // the floor: melee pets fight him on the platform); drop point on the safe floor.
    bool PetInQuills(Encounter const& fight, Unit* pet);
    void PetQuillsDrop(Unit* pet, float& x, float& y, float& z);
    bool VoidReaverMoving(PlayerbotAI* ai);
    bool NeedsPosition(PlayerbotAI* ai, Encounter const& fight);
    bool DestinationMoved(PlayerbotAI* ai, Encounter const& fight, TempestKeepState const& state);
    // The strategy places this bot itself (generic follow / reach actions stay off).
    bool OwnsMovement(PlayerbotAI* ai, Encounter const& fight);
    bool FindRoute(PlayerbotAI* ai, Encounter const& fight, std::vector<G3D::Vector3>& route, char const*& reason);

    // Al'ar pre-pull staging (2026-11-22): bot chat "positions" in his room before the
    // pull walks every bot to its phase 1 platform 0 spot (AlarPolicy PREPULL_*),
    // "pull" sends one bot (hunter > ranged DPS > point 0 tank) at him, "positions
    // cancel" / "follow" cancel. Per-bot plan, written for the whole group by the
    // first bot that hears the command.
    struct AlarPrepull
    {
        ObjectGuid leader, boss, puller;
        uint32 issued = 0, pulled = 0, attempted = 0;
        bool armed = false, hasSpot = false;
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };
    class AlarPrepullValue : public ManualSetValue<AlarPrepull>
    {
    public:
        AlarPrepullValue(PlayerbotAI* ai) : ManualSetValue<AlarPrepull>(ai, AlarPrepull(), "alar prepull") {}
    };
    // False: not Al'ar's room (the caller tries the next encounter / the default pull).
    bool AlarPreparePositions(PlayerbotAI* ai, Player* requester, bool cancel);
    bool AlarRequestPull(PlayerbotAI* ai, Player* requester);
    void AlarCancelPrepull(PlayerbotAI* ai);
    bool AlarPrepullHolding(PlayerbotAI* ai);
    bool AlarNeedsPrepullPosition(PlayerbotAI* ai);
    bool AlarPrepullPosition(PlayerbotAI* ai);
    // The puller's target (Al'ar) during the pull window, else null; tank0 = Misdirection target.
    Unit* AlarPrepullAttackTarget(PlayerbotAI* ai, Player** tank0 = nullptr);

    bool AllowsAttack(PlayerbotAI* ai, Unit* target);
    bool AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool EncounterTarget(PlayerbotAI* ai, Unit*& target);
} }
