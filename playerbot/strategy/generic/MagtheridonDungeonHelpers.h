#pragma once
#include "playerbot/strategy/Value.h"
#include "MagtheridonPolicy.h"

class GameObject;
struct SpellEntry;

namespace ai { namespace Magtheridon
{
    constexpr uint32 MAP_MAGTHERIDONS_LAIR = 544;
    constexpr uint32 NPC_MAGTHERIDON = 17257, NPC_CHANNELER = 17256, NPC_ABYSSAL = 17454;
    constexpr uint32 NPC_HELLFIRE_WARDER = 18829;   // 13 Nov: linked to the channeler group (pull guard)
    constexpr uint32 GO_CUBE = 181713, GO_BLAZE = 181832;
    constexpr uint32 SPELL_BLAST_NOVA = 30616, SPELL_SHADOW_GRASP = 30410, SPELL_MIND_EXHAUSTION = 44032;
    constexpr uint32 SPELL_SHADOW_CAGE = 30168, SPELL_DEBRIS_ZONE = 30632, SPELL_CONFLAGRATION = 30757;
    constexpr uint32 SPELL_QUAKE = 30657, SPELL_BLAZE = 30541, SPELL_DEBRIS = 30629;

    // Channeler phase: one record per living, engaged Hellfire Channeler.
    struct ChannelerTrack
    {
        ObjectGuid guid, tank;                      // health-ranked tank that holds it
        uint64 curseClaim = 0;                      // warlock about to cast Curse of Tongues
        uint32 curseClaimUntil = 0;
        uint8 station = 0xFF;                       // MagtheridonPolicy::Station of its group (17 Oct)
    };
    // One record per living Burning Abyssal: crowd-control owner and spell.
    struct InfernalTrack
    {
        ObjectGuid guid, owner;
        uint8 spell = 0;                            // MagtheridonPolicy::CcSpell
        uint32 seen = 0, assigned = 0, attempted = 0, controlled = 0;
        uint8 failures = 0;
        std::vector<uint64> excluded;               // owners that could not control it
        std::vector<std::pair<uint64, uint32>> rolls;
    };
    struct MagState
    {
        ObjectGuid boss, main;
        std::array<ObjectGuid, MagtheridonPolicy::CUBE_COUNT> cubes{}, owners{};
        std::vector<MagtheridonPolicy::Field> fields;
        uint32 scanned = 0, released = 0, nextNova = 0, lastNova = 0, novaCreated = 0, clicks = 0, frame = 0;
        bool collapse = false;
        std::vector<ChannelerTrack> channelers;     // sorted by guid
        std::vector<InfernalTrack> infernals;       // in detection order
        uint32 engaged = 0;                         // first scan with channelers in combat
        ObjectGuid killTarget;                      // DPS focus: skull, else the kill-order plan
        ObjectGuid killTank;                        // tank of the kill group (its partner is next)
        // 17 Oct (10:41 pull): threat opening restarts on a wipe; Quake tracking.
        uint32 threatReset = 0, nextQuake = 0, lastQuake = 0;
        float mainThreat = 0;
        ObjectGuid mainThreatOf;
        // 17 Oct (12:25 pull): most channelers tracked at once; fewer later
        // means one died and the raid has left K (stations stop swapping).
        size_t peak = 0;
        bool firstKill = false;
    };
    class MagStateValue : public ManualSetValue<MagState>
    {
    public:
        MagStateValue(PlayerbotAI* ai) : ManualSetValue<MagState>(ai, MagState(), "magtheridon state") {}
    };
    struct MagPrepullGoal
    {
        ObjectGuid tank;
        MagtheridonPolicy::Point at;
        float o = -1.f;                 // facing on arrival, < 0: none (27 Oct)
    };
    struct MagPrepull
    {
        ObjectGuid leader, boss;
        uint32 issued = 0, started = 0, attempted = 0;
        uint32 pulled = 0;              // 27 Oct: target-less "pull" sent the tanks in
        uint32 warderRefused = 0;       // 13 Nov: pull refused for living Warders (one reply per command)
        bool armed = false;
        std::vector<ChannelerTrack> channelers;
        std::vector<MagPrepullGoal> goals;
    };
    class MagPrepullValue : public ManualSetValue<MagPrepull>
    {
    public:
        MagPrepullValue(PlayerbotAI* ai) : ManualSetValue<MagPrepull>(ai, MagPrepull(), "magtheridon prepull") {}
    };
    bool MagPreparePositions(PlayerbotAI* ai, Player* requester, bool cancel);
    bool MagPrepullHolding(PlayerbotAI* ai);
    bool MagNeedsPrepullPosition(PlayerbotAI* ai);
    bool MagPrepullPosition(PlayerbotAI* ai);
    void MagCancelPrepull(PlayerbotAI* ai);
    // 27 Oct: "pull" in the lair before the channelers engage needs no target.
    // Stages (or reuses) the tank plan and sends every staged tank onto its
    // nearest reserved channeler at once. False: not this encounter's pull.
    // Before (27 Oct 2026):
    // bool MagRequestPull(PlayerbotAI* ai, Player* requester);
    // 13 Nov 2026: refuses (true, with the pack locations) while any Hellfire
    // Warder lives, because the channeler pull engages every living Warder;
    // "pull force" (force = true) pulls anyway.
    bool MagRequestPull(PlayerbotAI* ai, Player* requester, bool force = false);
    // "" when no Hellfire Warder lives in the lair, else the player-facing
    // list of living Warder packs ("3 on the west ledge (-1, 68)").
    std::string MagLiveWarders(PlayerbotAI* ai, uint32* count = nullptr);
    // The reserved channeler this staged tank attacks after the pull, or null.
    Unit* MagPrepullAttackTarget(PlayerbotAI* ai);

    struct MagMove
    {
        bool valid = false;
        uint8 stage = 0;                // 1 native navmesh route, 2 native MovePoint
        uint32 launched = 0, attempted = 0, failures = 0, clicked = 0;
        MagtheridonPolicy::Point goal;
        std::vector<MagtheridonPolicy::Point> path;
        std::string positionReason, attackReason, spellReason;
        uint32 positionLogged = 0, attackLogged = 0, spellLogged = 0;
        uint64 tankTarget = 0;          // channeler phase: last channeler picked, and when
        uint32 tankSwitched = 0;
        uint32 foreignSince = 0;        // station tank: first held a foreign channeler (17 Oct)
    };
    class MagMoveValue : public ManualSetValue<MagMove>
    {
    public:
        MagMoveValue(PlayerbotAI* ai) : ManualSetValue<MagMove>(ai, MagMove(), "magtheridon movement") {}
    };
    struct MagEncounter
    {
        bool active = false;            // channelers or Magtheridon engaged by this group
        bool released = false;          // Magtheridon attackable (cage broken)
        bool channeling = false;        // caged with live channelers: tank/curse/infernal rules apply
        bool tankDanger = false;        // released: Quake or Blast Nova close (or Quake running)
        bool novaCasting = false, novaWindow = false, collapse = false;
        Unit* boss = nullptr;
        Player* main = nullptr;
        int cube = -1;                  // this bot's cube, -1 if none
        std::array<GameObject*, MagtheridonPolicy::CUBE_COUNT> cubes{};
        std::vector<Player*> members;
        MagState state;
    };

    MagEncounter GetMagEncounter(PlayerbotAI* ai);
    bool MagGroupNeedsStrategy(PlayerbotAI* ai);
    bool MagEnableGroup(PlayerbotAI* ai);
    bool MagClicking(Player* bot);
    bool MagDanger(PlayerbotAI* ai);
    bool MagNeedsCube(PlayerbotAI* ai);
    bool MagUseCube(PlayerbotAI* ai);
    bool MagNeedsPosition(PlayerbotAI* ai);
    bool MagPosition(PlayerbotAI* ai);
    bool MagNeedsCoordinate(PlayerbotAI* ai);
    bool MagCoordinate(PlayerbotAI* ai);
    bool MagOwnsMovement(PlayerbotAI* ai);
    bool MagAllowsMovement(PlayerbotAI* ai, std::string const& name);
    bool MagAllowsDestination(PlayerbotAI* ai, float x, float y);
    bool MagAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool MagAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    int MagHealPriority(PlayerbotAI* ai, Unit const* target);

    // Channeler phase. Tanks: the owned channeler to hold now (null: no
    // assignment, ordinary tank AI). Also feeds the "tank target" value.
    Unit* MagChannelerTankTarget(PlayerbotAI* ai);
    // 27 Oct: ranged threat spell that pulls `pick` (own channeler held by
    // someone else, out of melee, within PICKUP_RANGE) onto this tank; "" none.
    std::string MagChannelerPickupSpell(PlayerbotAI* ai, Unit* pick);
    bool MagOwnsChanneler(PlayerbotAI* ai);
    // Everyone but the tanks: the raid's single kill target (skull-marked
    // channeler or abyssal, else the lowest-health channeler). Feeds "dps target".
    Unit* MagKillTarget(PlayerbotAI* ai);
    // Warlocks: Curse of Tongues target (uncovered channeler assigned to this
    // warlock) and the claim/result bookkeeping around the cast.
    Unit* MagCurseTarget(PlayerbotAI* ai);
    void MagClaimCurse(PlayerbotAI* ai, Unit* target);
    // Warlocks: owned abyssal whose Banish/Fear is missing or due, with the
    // spell to use; `urgent` when it is not controlled at all.
    Unit* MagInfernalTarget(PlayerbotAI* ai, std::string* spell = nullptr, bool* urgent = nullptr);
    void MagInfernalResult(PlayerbotAI* ai, Unit* target, bool cast);

    // Channeler separation (17 Oct). A channeler outside the kill group that
    // sits at its station is a keep-out zone (Volley/Dark Mending reach) and
    // is ignored by the interrupt coordinator and Curse of Tongues.
    bool MagChannelerRelevant(PlayerbotAI* ai, Unit* channeler);
    // Heal targets this healer may chase: not an off-tank it cannot reach
    // without entering that tank's zone (unless it covers that tank).
    bool MagHealReachable(PlayerbotAI* ai, Unit* target);
    // Station tanks walking to/holding their station; everyone else escaping
    // a zone or taking a spot in range of the kill group.
    bool MagNeedsChannelerPosition(PlayerbotAI* ai);
    bool MagChannelerPosition(PlayerbotAI* ai);
    bool MagChannelerUrgent(PlayerbotAI* ai);
    // Released phase (17 Oct): healer top-off of the main tank before Quake
    // and Blast Nova, urgent below 60%. Spell to cast on the main tank, or "".
    std::string MagTankHealSpell(PlayerbotAI* ai);
    // 27 Oct (20:13 pull): the cube owner (Nova window) or channeling clicker
    // this healer covers, and the spell for it ("" none). Shadow Grasp costs
    // the clicker 800 shadow per second for 10 s.
    Unit* MagCubeHealTarget(PlayerbotAI* ai);
    std::string MagCubeHealSpell(PlayerbotAI* ai, Unit* target);
    // 22 Nov: a channeling clicker about to die lets go once Magtheridon is
    // caged and not casting (MagtheridonPolicy::ClickerRelease). True: released.
    bool MagCubeRelease(PlayerbotAI* ai);
    // Caged phase (17 Oct, 11:02 pull): this tank owns `target` and may taunt
    // it off another tank (the generic lose-aggro gate refuses that).
    bool MagTauntOwnChanneler(PlayerbotAI* ai, Unit* target);
    Unit* MagMainTank(PlayerbotAI* ai);
} }
