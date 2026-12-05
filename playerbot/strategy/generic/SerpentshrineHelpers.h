#pragma once
#include "playerbot/strategy/Value.h"
#include "GruulPolicy.h"
#include "HydrossPolicy.h"
#include "LurkerPolicy.h"
#include "VashjPolicy.h"
#include <array>
#include <vector>

struct SpellEntry;

// Serpentshrine Cavern (map 548). Hydross the Unstable (21216): two tanks
// (frost / nature resistance) trade him across the Cleansing Field line every
// time the raid-wide mark reaches 100%; every form change wipes threat and
// spawns four elementals. See Server_Commands/Hydross_Raid_Strategy.md.
namespace ai { namespace Serpentshrine
{
    constexpr uint32 MAP_SERPENTSHRINE = 548;

    struct HydrossState
    {
        ObjectGuid boss;
        uint32 scanned = 0;
        // Form tracking: the last form seen and since when (getMSTime).
        bool formKnown = false, corrupt = false, flipSeen = false;
        uint32 formSince = 0;
        // Who of the elected tanks holds him since when (reset at each change).
        ObjectGuid holder;
        uint32 holderSince = 0;
        // Spawn scan cache.
        std::vector<ObjectGuid> spawns, elementals;
        uint32 spawnScan = 0;
        // Tank election and corrupt bearing, refreshed from the shared group store.
        ObjectGuid frost, nature;
        float bearing = 0.0f;
        bool bearingValid = false;
        uint32 electionChecked = 0;
        // Movement bookkeeping (Maiden spread pattern).
        uint32 lastMove = 0, noSpotUntil = 0, lastTankMove = 0, lastPickupMove = 0;
        // Frost tank running in for "pull" until this time (0 = no pull ordered).
        uint32 pullUntil = 0, lastPullMove = 0;
        // Everyone else stands still after "pull" until this time.
        uint32 pullHoldUntil = 0;
        // The frost tank has held him once since the pull.
        bool openingSecured = false;
        bool moveReserved = false;
        float moveX = 0.0f, moveY = 0.0f, moveZ = 0.0f;
        // Last tank anchor walk (not re-issued while it is still running).
        float tankX = 0.0f, tankY = 0.0f;
        // A spare tank switched to its DPS strategy for this fight.
        bool dpsRole = false;
        // Last step logged, so transitions log once.
        int loggedStep = -1;
        // Last tank threat record (every 10 s while this bot holds him).
        uint32 lastThreatLog = 0;
    };
    class HydrossStateValue : public ManualSetValue<HydrossState>
    {
    public:
        HydrossStateValue(PlayerbotAI* ai) : ManualSetValue<HydrossState>(ai, HydrossState(), "hydross state") {}
    };

    struct HydrossEncounter
    {
        bool active = false;
        // Pull not yet settled (HydrossPolicy::OpeningUnsettled).
        bool opening = false;
        // Drag ran DRAG_LIMIT_MS without a change: damage resumes.
        bool dragOverdue = false;
        Unit* boss = nullptr;
        HydrossPolicy::Form form = HydrossPolicy::Form::Clean;
        HydrossPolicy::Step step = HydrossPolicy::Step::Hold;
        int tier = 0;
        bool flipSeen = false, secured = false;
        uint32 msSinceFlip = 0;
        Player* frostTank = nullptr;
        Player* natureTank = nullptr;
        Player* onFormTank = nullptr;   // tank of the current form
        Player* offFormTank = nullptr;  // the other one (null with a single tank)
        float bearing = 0.0f;           // corrupt side, radians from the field centre
        bool bearingValid = false;
        std::vector<Unit*> spawns;      // living Pure/Tainted Spawns of Hydross
        // 2026-12-02: spawns plus Tainted Water Elementals; the add tank (off-form tank
        // on add duty) and where a non-tank hit by an add runs (add tank, else on-form tank).
        std::vector<Unit*> adds;
        bool addDuty = false;
        Player* addTank = nullptr;
    };

    HydrossEncounter GetHydrossEncounter(PlayerbotAI* ai);
    // Spare tanks (neither frost nor nature) fight as DPS; restore when the fight ends.
    void UpdateHydrossRole(PlayerbotAI* ai, bool fightOver);
    // Trace (every 10 s while this tank holds him): Sunder stacks, Righteous Fury, Holy Shield, threat lead.
    void LogHydrossTankThreat(PlayerbotAI* ai);
    // Elected tanks drop Earth Shield / Prayer of Mending (their heals give him to the caster).
    void HydrossDropProcHeals(PlayerbotAI* ai);
    // "pull" on Hydross: only the elected frost tank engages, in melee.
    bool HydrossRequestPull(PlayerbotAI* ai, Player* requester);
    // The boss this frost tank still has to run to, or null.
    Unit* HydrossPullTarget(PlayerbotAI* ai);
    void HydrossCancelPull(PlayerbotAI* ai);
    // "pull" was ordered and this bot waits for the frost tank.
    bool HydrossPullHolding(PlayerbotAI* ai);
    // Lasting damage (DoT, ground AoE, damage totem, oil) of `durationMs` allowed now.
    bool HydrossLastingDamageAllowed(PlayerbotAI* ai, uint32 durationMs);
    bool IsHydrossSpawn(Unit* unit);
    // This bot's elected roles.
    bool IsFrostTank(PlayerbotAI* ai, HydrossEncounter const& fight);
    bool IsNatureTank(PlayerbotAI* ai, HydrossEncounter const& fight);
    bool IsOnFormTank(PlayerbotAI* ai, HydrossEncounter const& fight);
    bool IsOffFormTank(PlayerbotAI* ai, HydrossEncounter const& fight);

    // Tank/DPS target (spawns first, boss when allowed); null = hold / healer.
    Unit* GetHydrossTarget(PlayerbotAI* ai);
    // Spawn the raid focuses (lowest health, then lowest GUID).
    Unit* GetHydrossSpawnFocus(PlayerbotAI* ai, HydrossEncounter const& fight);
    bool HydrossAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool HydrossAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    // During an unsecured pickup: may this heal go out?
    bool HydrossAllowsHeal(PlayerbotAI* ai, Unit* target);
    // Totems / pets that deal damage on their own are held during drag and pickup.
    bool HydrossTransition(PlayerbotAI* ai);

    // Elected tank anchor: where to stand now (false = no move needed).
    HydrossPolicy::Anchor HydrossTankGoal(PlayerbotAI* ai);
    bool HydrossTankNeedsMove(PlayerbotAI* ai);
    bool GetHydrossTankSpot(PlayerbotAI* ai, float& x, float& y, float& z);

    // Tank of the current form picking him (or a loose spawn) up.
    // Close: walk to `target` (the boss, or a loose add on add duty); AddHold: the add tank
    // walks its adds back next to him (spot from HydrossAddHoldSpot).
    enum class PickupStep { None, Taunt, Close, AddHold };
    bool HydrossAddHoldSpot(PlayerbotAI* ai, float& x, float& y, float& z);
    // Pets never attack Hydross (their threat took him back over the line).
    bool HydrossPetAllowed(PlayerbotAI* ai, Unit* target);
    bool IsHydrossAdd(Unit* unit);
    PickupStep HydrossPickup(PlayerbotAI* ai, std::string& spell, Unit*& target);

    // Water Tomb spread for non-tanks while he is Clean.
    bool HydrossNeedsPosition(PlayerbotAI* ai);
    // A healer still walking to its side of the line during a stage or drag (2026-12-02).
    bool HydrossHealerWalking(PlayerbotAI* ai);
    bool GetHydrossPosition(PlayerbotAI* ai, float& x, float& y, float& z);
    bool HydrossSupport(PlayerbotAI* ai, Player* member);

    // Raid Misdirection: the tank of the current form (null when not Hydross).
    Player* HydrossMisdirectionTank(PlayerbotAI* ai);
    // Outside the pull and the first seconds after a change: keep Misdirection for the next change.
    bool HydrossMisdirectionHeld(PlayerbotAI* ai);

    // ---- The Lurker Below (21217) ------------------------------------------
    struct LurkerState
    {
        ObjectGuid boss;
        uint32 scanned = 0;
        bool engaged = false;            // seen engaged this pull (kept while submerged)
        bool submerged = false;
        uint32 submergedSince = 0;
        std::vector<ObjectGuid> adds;
        uint32 addScan = 0;
        // Spout water dodge (planned once per Spout, re-planned if the bot moved).
        uint32 spoutPlanned = 0;
        bool waterFound = false;
        float waterX = 0.0f, waterY = 0.0f, waterZ = 0.0f;
        float planX = 0.0f, planY = 0.0f;
        bool inDodge = false;            // committed to a dive for the current Spout
        uint32 lastWaterMove = 0;
        // The tank he was hitting while up, and this bot's validated inner anchor.
        ObjectGuid bossTank;
        bool tankSpotKnown = false;
        float tankX = 0.0f, tankY = 0.0f, tankZ = 0.0f;
        uint32 lastTankMove = 0;
        // Geyser spread bookkeeping.
        uint32 lastMove = 0, noSpotUntil = 0;
        bool moveReserved = false;
        float moveX = 0.0f, moveY = 0.0f, moveZ = 0.0f;
        // Spout ring run (2026-11-28): running ahead of the beam around the inner ring.
        bool ringRunning = false;
        uint32 lastRingMove = 0;
        float ringX = 0.0f, ringY = 0.0f;
        // Submerge add phase (2026-11-28): pickup / Ambusher / healer spot moves.
        uint32 lastAddMove = 0, addNoSpotUntil = 0;
        float addX = 0.0f, addY = 0.0f;
        // Sixth pass (2026-11-28 16:22 pull): an out-of-water exit that makes no progress
        // (stale in-water flag, unreachable lip) gives up for a while instead of holding
        // the engine as a reaction forever (five ranged stood ~50 s without casting).
        float waterExitX = 0.0f, waterExitY = 0.0f;
        uint32 waterExitStuck = 0, waterExitPauseUntil = 0;
        // Seventh pass (17:28 pull): last "lurker coordinate" attack, so an already selected
        // target is not re-attacked every tick.
        ObjectGuid coordinateTarget;
        uint32 lastCoordinate = 0;
    };
    class LurkerStateValue : public ManualSetValue<LurkerState>
    {
    public:
        LurkerStateValue(PlayerbotAI* ai) : ManualSetValue<LurkerState>(ai, LurkerState(), "lurker state") {}
    };

    struct LurkerEncounter
    {
        bool active = false;
        Unit* boss = nullptr;
        bool submerged = false;
        uint32 msSubmerged = 0;
        bool spout = false;
        int spoutDir = 0;                // +1 / -1 turning, 0 while casting
        float spoutRemaining = 0.0f;     // seconds of turning left (16 while casting)
        int32 spoutDueIn = 1 << 30;      // ms until the next Spout cast (shared forecast)
        bool spoutPrep = false;          // pre-position window before that cast
        int32 whirlDueIn = 1 << 30;      // ms until the next Whirl (shared forecast)
        bool whirlSoon = false;          // step-out window around it
        std::vector<Unit*> guardians, ambushers;
        std::vector<Unit*> walkingGuardians;  // still walking in, immune to players
        bool walkingAmbushers = false;
        Player* bossTank = nullptr;      // tank he is hitting, else the raid main tank
    };

    LurkerEncounter GetLurkerEncounter(PlayerbotAI* ai);
    bool IsLurkerAdd(Unit* unit);
    Unit* GetLurkerTarget(PlayerbotAI* ai);
    bool LurkerAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool LurkerAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    // Spout: the beam will reach this bot before it could get into deep water.
    bool LurkerSpoutDanger(PlayerbotAI* ai);
    // In / out of the water for the Spout: destination and why.
    bool LurkerNeedsWaterMove(PlayerbotAI* ai);
    bool GetLurkerWaterMove(PlayerbotAI* ai, float& x, float& y, float& z, char const*& reason);
    // Hold still in the water while the beam is near.
    bool LurkerHoldInWater(PlayerbotAI* ai);
    // Boss tank reclaims the inner anchor after knockback and before emerge.
    bool LurkerTankNeedsReturn(PlayerbotAI* ai);
    bool GetLurkerTankSpot(PlayerbotAI* ai, float& x, float& y, float& z);
    // Geyser spacing for ranged and healers (inner band of the platform).
    bool LurkerNeedsPosition(PlayerbotAI* ai);
    bool GetLurkerPosition(PlayerbotAI* ai, float& x, float& y, float& z);
    // Spout ring run (2026-11-28): next waypoint around the inner ring ahead of the beam.
    bool GetLurkerRingMove(PlayerbotAI* ai, float& x, float& y, float& z, char const*& reason);
    bool LurkerNeedsRingMove(PlayerbotAI* ai);
    // Submerge add phase (2026-11-28): shared tank split, pickup / Ambusher / healer spots.
    bool GetLurkerAddMove(PlayerbotAI* ai, float& x, float& y, float& z, char const*& reason);
    bool LurkerNeedsAddMove(PlayerbotAI* ai);
    // Ring-walk waypoint from the bot toward x, y (never across the pool).
    bool LurkerRingWaypoint(Player* bot, float& x, float& y, float& z);
    // A Lurker move (ring run, water dodge, Whirl step-out, add / tank move) is running:
    // casting must turn without an in-place spline (PlayerbotAI::CastSpell preserveRoute).
    bool LurkerMoving(PlayerbotAI* ai);

    // ---- Morogrim Tidewalker (21213) ---------------------------------------
    struct MorogrimState
    {
        ObjectGuid boss;
        uint32 bossScan = 0, summonScan = 0, lastQuake = 0, lastMove = 0, lastNoPath = 0;
        float moveX = 0.0f, moveY = 0.0f;
        std::vector<ObjectGuid> summons;
        bool retreat = false, sawQuake = false, waveLoose = false;
        ObjectGuid latestLurker;
        bool rounderReturning = false, rounderDelivered = false;
        ObjectGuid rounderRescue;
        uint32 healScan = 0;
        bool tankHealer = false, tankBackup = false;
        uint8 bloomStacks = 0;
        std::vector<std::pair<ObjectGuid, uint32>> recentGraves;
        ObjectGuid gravePatient;
        uint32 packDropAt = 0; // 2026-11-30: last Magma Totem / Explosive Trap on a murloc pack
        uint32 waveRedirectAt = 0, waveShotAt = 0;
        uint32 tankHoldSince = 0; // 2026-11-30 (11:20): boss tank holds Morogrim since (DPS start gate)
        bool dpsOpened = false;
        uint32 dpsOpenAt = 0; // 2026-11-30 (11:40 review): first gate opening (opening threat cap)
        uint32 waveSpawnAt = 0;
        unsigned blessOpenerCasts = 0;
    };
    class MorogrimStateValue : public ManualSetValue<MorogrimState>
    {
    public:
        MorogrimStateValue(PlayerbotAI* ai) : ManualSetValue<MorogrimState>(ai, MorogrimState(), "morogrim state") {}
    };

    struct MorogrimEncounter
    {
        Unit* boss = nullptr;
        Player* mainTank = nullptr;
        Player* addTanks[2] = {nullptr, nullptr};
        std::vector<Unit*> murlocs, globules;
        bool quake = false, waveLoose = false, retreat = false;
        // 2026-11-30 (11:20) layout: murloc tank (prot paladin at AddTankSpot) and the second add
        // tank that rounds loose murlocs up for it; both null without AddTankSpot.
        Player* collector = nullptr;
        Player* rounder = nullptr;
        bool rounderReturning = false, rounderIntercept = false;
        Unit* rounderRescue = nullptr;
        bool tankHealer = false, tankBackup = false;
        bool tankBurst = false; // current Tidal Wave cast or main tank below 65%
        Player* gravePatient = nullptr; // this bot's current waterfall assignment
        bool bossDpsOpen = false;
        bool dpsEverOpened = false;     // 2026-11-30 (11:40 review)
        uint32 msSinceDpsOpen = 0;      // since the first opening (0 before it)
        uint32 msSinceWaveSpawn = UINT32_MAX;
        unsigned availableRaidHealers = 0;
        Player* HealStationTarget() const { return tankHealer || tankBackup ? mainTank : gravePatient; }
    };

    MorogrimEncounter GetMorogrimEncounter(PlayerbotAI* ai);
    bool MorogrimAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool MorogrimAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool MorogrimAllowsHeal(MorogrimEncounter const& fight, Unit* target);
    int MorogrimHealPriority(MorogrimEncounter const& fight, Unit* target);
    bool MorogrimAllowsHealReach(PlayerbotAI* ai, MorogrimEncounter const& fight, Unit* target);
    bool MorogrimNeedsEscape(PlayerbotAI* ai, MorogrimEncounter const& fight);
    // 2026-11-30: center is a held murloc with no loose murloc within 16 yd (area damage allowed).
    bool MorogrimPackAoeSafe(MorogrimEncounter const& fight, Unit* center);
    bool MorogrimHasAddPack(PlayerbotAI* ai, MorogrimEncounter const& fight, bool forConsecration);
    Unit* MorogrimSeedTarget(PlayerbotAI* ai, MorogrimEncounter const& fight);
    bool MorogrimAddInRoom(Unit* target);
    Unit* GetMorogrimTarget(PlayerbotAI* ai, MorogrimEncounter const& fight);
    Unit* GetMorogrimTaunt(PlayerbotAI* ai, MorogrimEncounter const& fight, std::string& spell);
    Unit* MorogrimInterceptSwipe(PlayerbotAI* ai, MorogrimEncounter const& fight);
    bool MorogrimRedirecting(Player* hunter, MorogrimEncounter const& fight);
    Unit* MorogrimMisdirectionShot(PlayerbotAI* ai, MorogrimEncounter const& fight, bool& applyRedirect);
    bool MorogrimTankHealerForTrace(Player* player);
    bool MorogrimCollectedForTrace(PlayerbotAI* observer, Unit* add);
    Player* MorogrimConsecrationTank(MorogrimEncounter const& fight);
    char const* MorogrimConsecrationRejection(Player* caster, MorogrimEncounter const& fight);
    bool MorogrimKeepWisdom(Player* caster, MorogrimEncounter const& fight);
    void RecordMorogrimConsecration(Unit* boss, Player* collector, char const* rejection, bool cast = false);
    uint32 MorogrimBlessOpener(PlayerbotAI* ai, MorogrimEncounter const& fight, Player*& outTarget);
    void RecordMorogrimBlessOpener(Unit* boss, Player* collector);
    // 2026-11-30: the add tank a non-tank should walk its loose murlocs to (nullptr: no kite).
    Player* MorogrimKiteTank(PlayerbotAI* ai, MorogrimEncounter const& fight);
    // 2026-12-03: Morogrim is casting Tidal Wave and this bot is his victim (or the boss tank): stand still.
    bool MorogrimTidalWaveFreeze(Player* bot, MorogrimEncounter const& fight);
    // 2026-12-03: the boss tank takes Morogrim back from anyone (murloc tanks included); LoseAggroTrigger seam.
    bool MorogrimMainTankTaunt(PlayerbotAI* ai, Unit* target);
    // 2026-11-30: the bot stands inside a Watery Grave Explosion (graved ally, or a grave spot for ranged/healers).
    bool MorogrimNeedsGraveSpace(PlayerbotAI* ai, MorogrimEncounter const& fight);
    // 2026-11-30: shaman/hunter drop on a held murloc pack: the add tank to drop beside and the
    // spell ("magma totem" / "explosive trap"); nullptr = nothing to drop now.
    Player* MorogrimPackDrop(PlayerbotAI* ai, MorogrimEncounter const& fight, std::string& spell);
    // 2026-11-30 (11:20): the configured layout spot this bot belongs at now (boss drag, murloc tank
    // spot, rounder bring/idle, ranged / healer stack); false = no layout rule for it right now.
    bool MorogrimLayoutSpot(PlayerbotAI* ai, MorogrimEncounter const& fight, float& x, float& y, float& radius, char const*& why);

    // 2026-11-30: Morogrim pre-pull staging (bot chat "positions", "pull", "positions cancel").
    struct MorogrimPrepull
    {
        ObjectGuid leader, boss, puller, bossTank;
        uint32 issued = 0, pulled = 0, attempted = 0;
        bool armed = false, hasSpot = false;
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };
    class MorogrimPrepullValue : public ManualSetValue<MorogrimPrepull>
    {
    public:
        MorogrimPrepullValue(PlayerbotAI* ai) : ManualSetValue<MorogrimPrepull>(ai, MorogrimPrepull(), "morogrim prepull") {}
    };
    // False: not Morogrim's room or no layout spots (the caller tries the next encounter / default pull).
    bool MorogrimPreparePositions(PlayerbotAI* ai, Player* requester, bool cancel);
    bool MorogrimRequestPull(PlayerbotAI* ai, Player* requester);
    void MorogrimCancelPrepull(PlayerbotAI* ai);
    bool MorogrimPrepullHolding(PlayerbotAI* ai);
    bool MorogrimNeedsPrepullPosition(PlayerbotAI* ai);
    bool MorogrimPrepullPosition(PlayerbotAI* ai);
    // The puller's target while the pull window is open (bossTank: the Misdirection target).
    Unit* MorogrimPrepullAttackTarget(PlayerbotAI* ai, Player** bossTank = nullptr);
    bool MorogrimNeedsPosition(PlayerbotAI* ai, MorogrimEncounter const& fight);
    bool FindMorogrimPath(PlayerbotAI* ai, MorogrimEncounter const& fight, std::vector<G3D::Vector3>& route);

    enum KarathressRole { KARATHRESS, TIDALVESS, SHARKKIS, CARIBDIS, COUNCIL_SIZE };
    struct KarathressState
    {
        std::vector<ObjectGuid> summons;
        uint32 summonScan = 0, lastMove = 0, lastNoPath = 0, started = 0;
        ObjectGuid caribdisTank;
        ObjectGuid spitfirePriority; // Retained when escaping clears the combat target.
        std::vector<ObjectGuid> committedSpitfireRelief;
        bool caribdisTankChecked = false;
        bool lastMoveUrgent = false;
    };
    class KarathressStateValue : public ManualSetValue<KarathressState>
    {
    public:
        KarathressStateValue(PlayerbotAI* ai) : ManualSetValue<KarathressState>(ai, KarathressState(), "karathress state") {}
    };
    struct KarathressEncounter
    {
        bool active = false;
        std::array<Unit*, COUNCIL_SIZE> council{};
        std::array<Player*, COUNCIL_SIZE> tanks{};
        Player* healer = nullptr;
        Player* bossHealer = nullptr;
        Player* interruptBackup = nullptr;
        Player* interruptBackup2 = nullptr;
        Player* tonguesWarlock = nullptr;
        std::array<Player*, 3> totemDps{};
        std::vector<Unit*> totems, pets, cyclones;
    };

    KarathressEncounter GetKarathressEncounter(PlayerbotAI* ai);
    Unit* GetKarathressTarget(PlayerbotAI* ai, KarathressEncounter const& fight);
    Unit* GetKarathressSpitfirePriority(PlayerbotAI* ai, KarathressEncounter const& fight);
    void RememberKarathressSpitfireTarget(PlayerbotAI* ai, KarathressEncounter const& fight, Unit* target);
    bool IsKarathressSpitfireTotem(Unit const* target);
    bool KarathressMoving(Player* bot, KarathressState const& state);
    bool KarathressMoving(PlayerbotAI* ai);
    bool KarathressDutyHoldsPosition(PlayerbotAI* ai, KarathressEncounter const& fight);
    bool KarathressAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool KarathressAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    int KarathressHealPriority(Player* healer, KarathressEncounter const& fight, Unit const* target);
    bool KarathressUrgent(Player* bot, KarathressEncounter const& fight);
    bool KarathressNeedsPosition(PlayerbotAI* ai, KarathressEncounter const& fight);
    bool FindKarathressPath(PlayerbotAI* ai, KarathressEncounter const& fight, std::vector<G3D::Vector3>& route, Unit*& approachTarget);
    Unit* GetKarathressTaunt(PlayerbotAI* ai, KarathressEncounter const& fight, std::string& spell);
    std::string GetCaribdisInterrupt(PlayerbotAI* ai, KarathressEncounter const& fight);
    Unit* GetCaribdisTonguesTarget(PlayerbotAI* ai, KarathressEncounter const& fight);
    bool CaribdisMisdirection(PlayerbotAI* ai, Unit*& guard, Player*& tank);
    bool TidalvessMisdirection(PlayerbotAI* ai, Unit*& guard, Player*& tank);
    bool KarathressBossPickupMisdirection(PlayerbotAI* ai, Unit*& boss, Player*& tank);
    Unit* GetKarathressPullTarget(PlayerbotAI* ai, Unit* anchor);
    bool KarathressHoldingTank(Player* bot, KarathressEncounter const& fight);

    // ---- Lady Vashj (21212) -------------------------------------------------
    // Server_Commands/Lady_Vashj_Raid_Strategy.md. Pure rules: VashjPolicy.h.
    struct VashjSpot { float x = 0.0f, y = 0.0f, z = 0.0f; };
    struct VashjState
    {
        std::vector<ObjectGuid> adds;
        uint32 addScan = 0, lastMove = 0, lastNoPath = 0, lastCoreLog = 0, lastCoreFail = 0;
        float moveX = 0.0f, moveY = 0.0f;
        bool sawBarrier = false;
        bool moveFlight = false;   // the last move was an escape or a Strider kite leg (2026-12-04)
        // Ring anchor (follows her in phase 1 / 3) and the validated standing spot.
        bool anchorSet = false, spotValid = false;
        float anchorX = 0.0f, anchorY = 0.0f;
        int spotKey = -1;
        uint32 spotStamp = 0;
        VashjSpot spot;
        int loggedPhase = 0, loggedCoreStep = 0;
    };
    class VashjStateValue : public ManualSetValue<VashjState>
    {
    public:
        VashjStateValue(PlayerbotAI* ai) : ManualSetValue<VashjState>(ai, VashjState(), "vashj state") {}
    };

    struct VashjEncounter
    {
        bool active = false;
        Unit* boss = nullptr;
        VashjPolicy::Phase phase = VashjPolicy::Phase::One;
        Player* mainTank = nullptr;
        std::vector<Player*> eliteTanks;                    // every other living tank
        std::vector<Unit*> enchanted, elites, striders, sporebats, spores;
        // Live-only assignments resolved from the per-instance GUID plan.
        // looseSince: when the Strider last left its kiter / backup (0 = one of them holds it).
        struct StriderDuty { Unit* add; Player* primary; Player* backup; uint32 since; uint32 looseSince; };
        std::vector<StriderDuty> striderDuties;
        std::vector<Player*> eliteOwners;                   // indexed alongside elites
        std::vector<Player*> eliteBackups;                  // backup tank while an Elite is not securely held
        std::vector<bool> eliteHeld;                        // confirmed hold (threat >= ELITE_HOLD_THREAT or >= 2 s)
        Unit* tainted = nullptr;                            // living Tainted Elemental
        std::vector<Creature*> coreCorpses;                 // dead ones that still hold their core
        Creature* coreCorpse = nullptr;                     // the one the relay is built on
        std::vector<Player*> taintedShooters;               // nearest ranged sent to kill it
        // 2026-12-04 (12:27 review): ranged assigned to an Enchanted Elemental within
        // VashjPolicy::ENCHANTED_WARN of her (VashjPolicy::AssignInterceptors).
        std::vector<std::pair<Unit*, Player*>> enchantedInterceptors;
        std::vector<GameObject*> generators;                // Shield Generators still usable
        Player* coreHolder = nullptr;                       // group member carrying a Tainted Core
        // Core relay: spot i belongs to crew i (looter / carrier first, generator user last).
        GameObject* coreGenerator = nullptr;
        std::vector<VashjSpot> coreSpots;
        std::vector<Player*> coreCrew;
        Player* coreHealer = nullptr;                       // healer sent to the rim above a carrier on the steps
    };

    enum class VashjCoreStep { None, Move, Loot, Throw, Use, Hold, Drop };
    struct VashjCoreDuty
    {
        VashjCoreStep step = VashjCoreStep::None;
        int index = -1;                 // place in the relay, -1 = not in it
        VashjSpot spot;
        Player* receiver = nullptr;
        GameObject* generator = nullptr;
        Creature* corpse = nullptr;
    };

    VashjEncounter GetVashjEncounter(PlayerbotAI* ai);
    VashjPolicy::Role VashjRole(PlayerbotAI* ai, VashjEncounter const& fight, Player* player);
    Unit* GetVashjTarget(PlayerbotAI* ai, VashjEncounter const& fight);
    bool VashjAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool VashjAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    // Untanked Vashj adds (Enchanted / Tainted Elemental, Strider, Toxic Spore Bat):
    // skipped by the generic threat cap (ThreatStrategy, ThreatValue). 2026-12-03.
    bool VashjThreatExempt(PlayerbotAI* ai, Unit* target);
    // A Vashj unit (boss, Elite, Strider, Tainted) has this bot as its victim.
    bool VashjHunted(Player* bot, VashjEncounter const& fight);
    // Smallest margin of (x, y, z) outside a Vashj hazard (negative: inside one). 2026-12-04.
    float VashjHazardClearance(PlayerbotAI* ai, VashjEncounter const& fight, float x, float y, float z);
    // A shaman in her victim's party should drop Grounding Totem for Shock Blast now. 2026-12-04.
    bool VashjGroundingDue(PlayerbotAI* ai, VashjEncounter const& fight);
    Unit* GetVashjTaunt(PlayerbotAI* ai, VashjEncounter const& fight, std::string& spell);
    // Static Charge, Toxic Spores or a Coilfang Strider too close.
    bool VashjUrgent(PlayerbotAI* ai, VashjEncounter const& fight);
    bool VashjMoving(PlayerbotAI* ai);
    bool VashjNeedsPosition(PlayerbotAI* ai, VashjEncounter const& fight);
    bool FindVashjPath(PlayerbotAI* ai, VashjEncounter const& fight, std::vector<G3D::Vector3>& route, char const*& reason);
    // Tainted Core relay: what this bot does now.
    VashjCoreDuty GetVashjCoreDuty(PlayerbotAI* ai, VashjEncounter const& fight);
    bool VashjCoreBusy(PlayerbotAI* ai);            // casting Opening on a generator
    bool VashjCrewShootsLiveTainted(PlayerbotAI* ai, VashjEncounter const& fight);
    // Navmesh route to a spot, straight line when the mesh has none (never empty).
    bool VashjRouteTo(PlayerbotAI* ai, VashjSpot const& spot, std::vector<G3D::Vector3>& route);
    void VashjCoreThrown(PlayerbotAI* ai);          // keeps the relay standing while the core flies
    bool VashjLootCore(PlayerbotAI* ai, Creature* corpse);
    // Coilfang Strider this bot should slow (it is being kited), null otherwise.
    Unit* GetVashjSlowTarget(PlayerbotAI* ai, VashjEncounter const& fight, char const** spell = nullptr, uint32* exactId = nullptr);
    // Safe ranged root / stun on a Coilfang Strider (Water Elemental Freeze, Warlock Shadowfury).
    Unit* GetVashjStriderCc(PlayerbotAI* ai, VashjEncounter const& fight, char const** spell = nullptr, uint32* exactId = nullptr);
    Unit* GetVashjEliteTag(PlayerbotAI* ai, VashjEncounter const& fight, char const** spell = nullptr);
    // 2026-12-03: Coilfang Strider its hunter kiter takes back with Distracting Shot, null otherwise.
    Unit* GetVashjStriderGrab(PlayerbotAI* ai, VashjEncounter const& fight);
    // 2026-12-03: pets never attack a Coilfang Strider (Panic fears them, their threat drags it around).
    bool VashjPetAllowed(PlayerbotAI* ai, Unit* target);
    int VashjHealPriority(VashjEncounter const& fight, Unit const* target);
    bool VashjHoldingTank(Player* bot, VashjEncounter const& fight);
    Player* VashjMisdirectionTank(PlayerbotAI* ai);
    // 2026-12-04 (15:53 pull): Phase 2 loose/new Coilfang Elite Misdirection onto its assigned Elite tank.
    bool VashjEliteMisdirection(PlayerbotAI* ai, Unit*& outElite, Player*& outTank);
    // Force immediate core relay replan when a holder has no valid next receiver.
    void VashjCoreForceReplan(PlayerbotAI* ai);


    enum class LeotherasPhase { None, Banish, Humanoid, Demon, Transition, Split };

    struct LeotherasState
    {
        ObjectGuid shadow, innerDemon, binder;
        std::vector<ObjectGuid> binders;
        uint32 scan = 0, lastMove = 0, lastNoPath = 0, humanoidSince = 0, lastWwStart = 0, lastSpread = 0;
        // 2026-11-28 fourth pass: threat-wipe clocks (Demon start, Whirlwind end).
        uint32 demonSince = 0, wwEndAt = 0;
        float goalX = 0.0f, goalY = 0.0f;
        LeotherasPhase phase = LeotherasPhase::None;
        LeotherasPhase loggedPhase = LeotherasPhase::None;
        bool whirlwind = false;
        bool loggedWhirlwind = false;
        bool escaping = false;
        bool hadDemon = false;
        ObjectGuid loggedTurn;   // 2026-12-03 (tenth pass): last demon-pair turn holder this bot logged
        bool hunterMelee = false; // 2026-12-03 (twelfth pass): this hunter switched to `close` for its Inner Demon
        ObjectGuid firstHolder;   // 2026-12-03 (twelfth pass): first demon-pair warlock to hold him this Demon form
        uint32 firstHolderDemon = 0; // demonSince of the Demon form firstHolder belongs to
    };

    class LeotherasStateValue : public ManualSetValue<LeotherasState>
    {
    public:
        LeotherasStateValue(PlayerbotAI* ai) : ManualSetValue<LeotherasState>(ai, LeotherasState(), "leotheras state") {}
    };

    struct LeotherasEncounter
    {
        LeotherasPhase phase = LeotherasPhase::None;
        Unit* boss = nullptr;
        Unit* shadow = nullptr;
        Unit* innerDemon = nullptr;
        Unit* binder = nullptr;
        std::vector<Unit*> binders;
        Player* mainTank = nullptr;
        // 2026-12-03 (tenth pass): `demonTank` is the warlock whose turn it is to hold the demon / Shadow;
        // `demonPartner` is the second Searing Pain warlock of the pair (off its turn, building threat).
        // Before: one elected demon tank and no partner.
        Player* demonTank = nullptr;
        Player* demonPartner = nullptr;
        bool whirlwind = false;
    };

    LeotherasEncounter GetLeotherasEncounter(PlayerbotAI* ai);
    Unit* GetLeotherasTarget(PlayerbotAI* ai, LeotherasEncounter const& fight);
    bool LeotherasAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool LeotherasAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool LeotherasPetAllowed(PlayerbotAI* ai, Unit* target);
    Unit* LeotherasDemonTarget(LeotherasEncounter const& fight);
    // 2026-12-03 (tenth pass): either warlock of the demon pair, and the one actually holding the demon
    // (the boss's victim when it is one of the pair, otherwise the warlock whose turn it is).
    bool LeotherasDemonCaster(LeotherasEncounter const& fight, Player const* player);
    Player* LeotherasDemonHolder(LeotherasEncounter const& fight);
    bool LeotherasNeedsPosition(PlayerbotAI* ai, LeotherasEncounter const& fight, bool urgent);
    bool FindLeotherasPath(PlayerbotAI* ai, LeotherasEncounter const& fight, std::vector<G3D::Vector3>& route, bool urgent);
    int LeotherasHealPriority(LeotherasEncounter const& fight, Unit const* target);
    bool LeotherasMisdirection(PlayerbotAI* ai, Unit*& boss, Player*& tank);
    bool LeotherasMoving(PlayerbotAI* ai);
    bool LeotherasEscaping(PlayerbotAI* ai);
    bool LeotherasWhirlwindSoon(PlayerbotAI* ai, LeotherasEncounter const& fight);
    bool LeotherasThreatExempt(PlayerbotAI* ai, Unit* target);
    bool LeotherasHasLivingHealers(PlayerbotAI* ai, int minCount = 2);
    bool LeotherasCastingBlocked(PlayerbotAI* ai, LeotherasEncounter const& fight);
    bool LeotherasAddsPulling(PlayerbotAI* ai);
    bool EnsureLeotherasFireGear(Player* actor, Player* requester = nullptr);
    bool LeotherasFireGearHold(PlayerbotAI* ai);
    // 2026-12-03: nc +firegear health consumables (ChangeStrategyAction.cpp); world buffs never replace them.
    constexpr uint32 FIREGEAR_FLASK_AURA = 28518;   // Flask of Fortification: +500 health, +10 defense
    constexpr uint32 FIREGEAR_FOOD_AURA = 33257;    // Well Fed (Fisherman's Feast): +30 Stamina, +20 Spirit
    // 2026-11-28 fourth pass (22:57 pull review):
    // keeps every bot in its combat engine for the whole encounter. Each threat wipe
    // (Whirlwind end, Demon start) emptied "has attackers" for ~2 s and the non-combat
    // engine ran follow, buffs and shapeshifts with no Leotheras rule (tank left bear form).
    bool LeotherasHoldCombatState(PlayerbotAI* ai);
    // 2026-11-29 (sixth pass): a tank following him on a safe ring during Whirlwind.
    bool LeotherasWhirlwindShadow(PlayerbotAI* ai, LeotherasEncounter const& fight);
    // 2026-11-29 (seventh pass): no Salvation on warlocks while an FR warlock is in the room (Greater
    // Blessings cover the class); the FR warlock strips it in the fight; BoP only for a healer under 30 %.
    bool LeotherasNoSalvation(Player* caster, Player* target);
    bool LeotherasSalvationToRemove(PlayerbotAI* ai);
    bool LeotherasBlockProtection(PlayerbotAI* ai, Unit* target);
    // A player in reach needs urgent healing (heal priority >= 2): healers skip spacing moves.
    bool LeotherasHealUrgent(PlayerbotAI* ai, LeotherasEncounter const& fight);
    // A committed Whirlwind escape goal still clears his circle and path.
    bool LeotherasWhirlwindGoalSafe(PlayerbotAI* ai, LeotherasEncounter const& fight, float x, float y);
    // A healer holds a non-emergency heal for a moment after a threat wipe.
    bool LeotherasHealHold(PlayerbotAI* ai, LeotherasEncounter const& fight, Unit* target);
    // 2026-11-29 (fifth pass): the raid tank that holds the humanoid boss, else the nearest usable tank
    // picking him up (any of the raid's tanks, main tank preferred, shared per instance).
    Player* LeotherasHumanoidTank(PlayerbotAI* ai, LeotherasEncounter const& fight);
    // The pickup tank's taunt when the humanoid boss attacks a non-tank (after a threat wipe).
    Unit* LeotherasTaunt(PlayerbotAI* ai, LeotherasEncounter const& fight, std::string& spell);
    // The hunter that keeps Misdirection for the warlock's Demon pickup sits out Humanoid ones.
    bool LeotherasMisdirectionReserved(PlayerbotAI* ai, Player* hunter);
    // The Fire Resistance warlock is raised first (rank 0) while Leotheras is engaged.
    bool LeotherasResurrectFirst(Player* bot, Player* dead);
    // Lurker Below (2026-11-28, fourth pass): a hunter Misdirects a Guardian that is not on
    // the add main tank onto it; `add` is the Guardian to shoot, `tank` the main tank.
    bool LurkerMisdirection(PlayerbotAI* ai, Unit*& add, Player*& tank);

    // ---- Underbog Colossus (21251, Serpentshrine Cavern trash) -------------
    // Combat AoE: Acid Geyser (38971) -> Acid Spray (38973, 55 yd 71-deg frontal cone),
    // Spore Quake (38976 -> 38977, 30 yd AoE + knockdown; ranged/healers step out).
    // On-death AoE: Toxic Pool (38718, 25 yd PersistentAreaAura DynamicObject, 10 s,
    // Underbog Colossus (21251) & Rancid Mushroom (22250) SSC trash AoE avoidance:
    // Acid Geyser / Acid Spray frontal cone, Spore Quake ranged/healer spacing,
    // post-death Toxic Pool (38718, 25 yd), and Rancid Mushroom (22250) / Spore
    // Cloud (38652, 8 yd PersistentAreaAura -> 38653 stacking DoT) -- runs in both
    // combat and non-combat so bots step out before/during clouds and do not
    // follow/loot/melee back in until the hazard expires.
    struct ColossusAcidCone
    {
        GruulPolicy::Point origin;
        float z = 0.0f;
        float facing = 0.0f;
        float range = 57.0f;
        float halfAngle = 0.785398f; // 45 deg (71 deg actual cone + safety margin)
    };
    struct ColossusAoeState
    {
        std::vector<GruulPolicy::Field> toxicPools;
        std::vector<GruulPolicy::Field> sporeClouds;
        std::vector<GruulPolicy::Field> sporeQuakes;
        std::vector<ColossusAcidCone> acidCones;
        std::vector<GruulPolicy::Point> path;
        GruulPolicy::Point goal;
        uint32 scanned = 0, launched = 0, noRouteUntil = 0;
        bool moving = false;
        // 2026-12-03: this bot is the Acid Geyser channel target (the cone follows it);
        // a live in-combat Colossus is in range; the current escape crosses a pool.
        bool geyserTarget = false, colossusNear = false, crossing = false;
    };
    class ColossusAoeStateValue : public ManualSetValue<ColossusAoeState>
    {
    public:
        ColossusAoeStateValue(PlayerbotAI* ai) : ManualSetValue<ColossusAoeState>(ai, ColossusAoeState(), "colossus aoe state") {}
    };

    bool ColossusAoeDanger(PlayerbotAI* ai);
    bool ColossusAoeMoving(PlayerbotAI* ai);
    bool ColossusAoeInNoRouteBackoff(PlayerbotAI* ai);
    bool ColossusAoeEscape(PlayerbotAI* ai);
    bool ColossusToxicPoolBlocksAction(PlayerbotAI* ai, class Action* action);

    // ---- Shared hooks for every Serpentshrine encounter --------------------
    bool AllowsAttack(PlayerbotAI* ai, Unit* target);
    bool AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    // True when a Serpentshrine encounter owns targeting; `target` is its choice (may be null).
    bool EncounterTarget(PlayerbotAI* ai, Unit*& target);

    // ---- Coilfang Shatterer trash packs (2026-11-27) ----------------------
    // Single-target kill order while a Coilfang Shatterer is engaged: Priestesses
    // first, then Technicians, Shatterers and the Honor Guard. Skips crowd-controlled
    // and CC-pool targets. Null when no Shatterer pack is engaged or the bot is a tank.
    Unit* SelectShattererPackTarget(PlayerbotAI* ai);
} }
