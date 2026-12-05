#pragma once
#include "playerbot/strategy/Value.h"
#include "NetherspiteDungeonHelpers.h"
#include "PrinceDungeonHelpers.h"
#include "NightbaneDungeonHelpers.h"
#include "ArcaneWatchmanPolicy.h"
#include "FleshbeastPolicy.h"
#include <vector>

namespace ai { namespace Karazhan
{
    constexpr uint32 MAP_KARAZHAN = 532;
    constexpr uint32 NPC_SPELLFILCHER = 16545, SPELL_SPELLFILCHER_VOLLEY = 37161;
    struct SpellfilcherMoveState
    {
        ObjectGuid mob;
        uint32 planned = 0, retryAfter = 0;
        float x = 0, y = 0, z = 0;
        bool moving = false;
    };
    class SpellfilcherMoveStateValue : public ManualSetValue<SpellfilcherMoveState>
    {
    public:
        SpellfilcherMoveStateValue(PlayerbotAI* ai) : ManualSetValue<SpellfilcherMoveState>(ai, SpellfilcherMoveState(), "spellfilcher movement") {}
    };
    Unit* GetTankedSpellfilcher(PlayerbotAI* ai);
    float SpellfilcherVolleyRadius();
    bool SpellfilcherNeedsPosition(PlayerbotAI* ai);
    bool SpellfilcherMoving(PlayerbotAI* ai);
    bool GetSpellfilcherPosition(PlayerbotAI* ai, float& x, float& y, float& z);
    // Opera hall trash: the Spectral Performer's Spotlight (29683) summons a
    // Theatre Spotlight (18342) whose aura (32214) buffs the mobs standing in it.
    constexpr uint32 NPC_PHANTOM_STAGEHAND = 16472, NPC_SPECTRAL_PERFORMER = 16473, NPC_THEATRE_SPOTLIGHT = 18342;
    constexpr uint32 SPELL_OPERA_SPOTLIGHT_BUFF = 32214;
    float OperaSpotlightRadius();
    Unit* GetTankedOperaMob(PlayerbotAI* ai);
    bool OperaSpotlightNeedsPosition(PlayerbotAI* ai);
    bool OperaSpotlightMoving(PlayerbotAI* ai);
    bool GetOperaSpotlightPosition(PlayerbotAI* ai, float& x, float& y, float& z);
    // Arcane Watchman trash: Overload (29768) makes a random PLAYER blast everyone
    // within 10 yd every 2 s, so bots space out and the two tanks split the pair.
    constexpr uint32 NPC_ARCANE_WATCHMAN = 16485, SPELL_WATCHMAN_OVERLOAD = 29768;
    struct WatchmanState
    {
        std::vector<ObjectGuid> watchmen, overloaded;
        uint32 scanned = 0, lastMove = 0, noSpotUntil = 0, legUntil = 0;
        float moveX = 0.0f, moveY = 0.0f, moveZ = 0.0f;
        bool moveReserved = false, escaping = false;
    };
    class WatchmanStateValue : public ManualSetValue<WatchmanState>
    {
    public:
        WatchmanStateValue(PlayerbotAI* ai) : ManualSetValue<WatchmanState>(ai, WatchmanState(), "watchman state") {}
    };
    struct WatchmanFight
    {
        std::vector<Unit*> watchmen;
        std::vector<Player*> overloaded;
        bool active = false;
    };
    WatchmanFight GetWatchmanFight(PlayerbotAI* ai);
    Unit* GetWatchmanTankTarget(PlayerbotAI* ai);
    bool WatchmanNeedsTaunt(PlayerbotAI* ai, Unit* target);
    std::string GetWatchmanTauntSpell(PlayerbotAI* ai);
    bool WatchmanNeedsTankAction(PlayerbotAI* ai);
    bool WatchmanNeedsMove(PlayerbotAI* ai, ArcaneWatchmanPolicy::Move move);
    bool GetWatchmanPosition(PlayerbotAI* ai, ArcaneWatchmanPolicy::Move move, float& x, float& y, float& z);
    bool WatchmanLegActive(PlayerbotAI* ai);
    bool WatchmanEscaping(PlayerbotAI* ai);
    bool WatchmanNearOverload(WatchmanFight const& fight, Unit* unit);
    // Fleshbeast (16595) & Greater Fleshbeast (16596) trash: Thrash melee hits 5-10k
    // on non-tanks; Gaping Maw (29935) and Infectious Poison (29939) are 10 yd frontal cones.
    struct FleshbeastState
    {
        std::vector<ObjectGuid> mobs, bleeding;
        ObjectGuid pickupTarget;
        uint32 pickupCheckAt = 0;
        bool pickupWasTaunt = false;
        uint32 scanned = 0, lastMove = 0, noSpotUntil = 0, legUntil = 0;
        float moveX = 0.0f, moveY = 0.0f, moveZ = 0.0f;
        bool moveReserved = false, escaping = false;
    };
    class FleshbeastStateValue : public ManualSetValue<FleshbeastState>
    {
    public:
        FleshbeastStateValue(PlayerbotAI* ai) : ManualSetValue<FleshbeastState>(ai, FleshbeastState(), "fleshbeast state") {}
    };
    struct FleshbeastFight
    {
        std::vector<Unit*> mobs;
        std::vector<Player*> bleeding;
        bool active = false;
    };
    FleshbeastFight GetFleshbeastFight(PlayerbotAI* ai);
    Unit* GetFleshbeastTankTarget(PlayerbotAI* ai);
    bool FleshbeastNeedsTankAction(PlayerbotAI* ai);
    bool FleshbeastNeedsMove(PlayerbotAI* ai, bool urgentOnly);
    bool GetFleshbeastPosition(PlayerbotAI* ai, bool urgentOnly, float& x, float& y, float& z);
    bool TryGreaterFleshbeastHunterStepBack(PlayerbotAI* ai, Unit* target);
    bool FleshbeastLegActive(PlayerbotAI* ai);
    bool FleshbeastEscaping(PlayerbotAI* ai);
    Player* GetFleshbeastHealTarget(PlayerbotAI* ai, bool combat);
    std::string GetFleshbeastDefensiveSpell(PlayerbotAI* ai);
    bool FleshbeastAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool FleshbeastAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    constexpr uint32 NPC_ARAN = 16524, NPC_ARAN_ELEMENTAL = 17167, NPC_ARAN_BLIZZARD = 17161;
    constexpr uint32 SPELL_ARAN_WREATH = 30004, SPELL_ARAN_WREATH_FIELD = 29946;
    constexpr uint32 SPELL_ARAN_EXPLOSION = 29973, SPELL_ARAN_BLIZZARD = 29951;
    constexpr uint32 SPELL_ARAN_CHAINS = 29991, SPELL_ARAN_SLOW = 30035, SPELL_ARAN_PYROBLAST = 29978;
    constexpr float ARAN_CENTER_X = -11164.8f, ARAN_CENTER_Y = -1912.01f, ARAN_FLOOR_Z = 232.092f;
    constexpr float ARAN_ENTRY_X = -11178.0f, ARAN_ENTRY_Y = -1893.0f; // first room spot past the library door
    struct AranHazard { float x, y, z, radius; float eta = 0.0f; bool live = false; }; // eta: seconds until a forecast pulse lands; live: an existing patch
    struct AranState
    {
        ObjectGuid boss;
        std::vector<ObjectGuid> elementals;
        std::vector<AranHazard> blizzards;
        uint32 scanned = 0, freezeUntil = 0, drinkUntil = 0, lastMove = 0;
        float moveX = 0.0f, moveY = 0.0f, moveZ = 0.0f;
        bool moveReserved = false, polymorphSeen = false;
        ObjectGuid lastInterrupter, interruptOwner;
        uint32 interruptCast = 0, interruptCreated = 0, interruptUntil = 0;
        // Escape watchdog (2026-10-14): launch point/time and trapped deadline.
        uint32 escapeLaunched = 0, trappedUntil = 0;
        float escapeX = 0.0f, escapeY = 0.0f;
        // 2026-11-26: unit the Blizzard carrier faces (forecast anchor, traced
        // with each escape) and the last aran_dispel cannot_cast trace line.
        ObjectGuid blizzardFace;
        uint32 dispelLogged = 0;
    };
    class AranStateValue : public ManualSetValue<AranState>
    {
    public:
        AranStateValue(PlayerbotAI* ai) : ManualSetValue<AranState>(ai, AranState(), "aran state") {}
    };
    struct AranEncounter
    {
        Unit* boss = nullptr;
        std::vector<Unit*> elementals;
        std::vector<AranHazard> blizzards;
        Unit* blizzardFace = nullptr;
        bool active = false, wreath = false, explosion = false, drinking = false, braceSoon = false;
    };
    AranEncounter GetAranEncounter(PlayerbotAI* ai);
    // Trace detail for an escape: what put the bot in danger (explosion, live
    // patch, forecast pulse with its ETA and the carrier's face, door lockout).
    std::string AranEscapeCause(PlayerbotAI* ai);
    Unit* GetAranTarget(PlayerbotAI* ai);
    bool AranTrapped(PlayerbotAI* ai);
    void AranMarkTrapped(PlayerbotAI* ai, uint32 duration);
    bool AranEscapeStalled(PlayerbotAI* ai);
    void AranNoteEscape(PlayerbotAI* ai);
    std::string GetAranImmunitySpell(PlayerbotAI* ai);
    Unit* GetAranBanishTarget(PlayerbotAI* ai);
    bool AranControlled(Unit* unit);
    bool AranMovementLocked(PlayerbotAI* ai);
    bool AranAllowsMovement(PlayerbotAI* ai, std::string const& actionName);
    bool AranEscaping(PlayerbotAI* ai);
    bool AranNeedsPosition(PlayerbotAI* ai);
    bool GetAranPosition(PlayerbotAI* ai, float& x, float& y, float& z);
    bool AranAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool AranAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool AranNormalCast(Unit* boss);
    bool AranNeedsInterrupt(PlayerbotAI* ai, Unit* boss);
    bool AranInterruptBusy(Player* bot);
    std::string GetAranInterruptSpell(PlayerbotAI* ai, Unit* boss);
    Player* GetAranInterrupter(PlayerbotAI* ai);
    bool AranClaimInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    void AranCompleteInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target, bool accepted);
    Player* GetAranDispelTarget(PlayerbotAI* ai);
    Unit* GetAranBraceTarget(PlayerbotAI* ai, std::string& spell);
    constexpr uint32 NPC_MIDNIGHT = 16151, NPC_ATTUMEN = 15550, NPC_ATTUMEN_MOUNTED = 16152;
    constexpr uint32 SPELL_INTANGIBLE_PRESENCE = 29833;
    struct AttumenState
    {
        ObjectGuid midnight, rider, mounted;
        uint32 scanned = 0, mountedSince = 0, lastSeen = 0;
        float awayAngle = 0.0f;
        bool anchored = false, transition = false;
    };
    class AttumenStateValue : public ManualSetValue<AttumenState>
    {
    public:
        AttumenStateValue(PlayerbotAI* ai) : ManualSetValue<AttumenState>(ai, AttumenState(), "attumen state") {}
    };
    struct AttumenEncounter
    {
        Unit* midnight = nullptr;
        Unit* rider = nullptr;
        Unit* mounted = nullptr;
        bool active = false, transition = false;
    };
    AttumenEncounter GetAttumenEncounter(PlayerbotAI* ai);
    Player* GetAttumenMainTank(PlayerbotAI* ai);
    Player* GetAttumenOffTank(PlayerbotAI* ai);
    Unit* GetAttumenTarget(PlayerbotAI* ai);
    bool AttumenDamageSafe(PlayerbotAI* ai, Unit* target);
    bool AttumenNeedsPosition(PlayerbotAI* ai);
    bool GetAttumenPosition(PlayerbotAI* ai, float& x, float& y, float& z);
    Player* GetAttumenCurseTarget(PlayerbotAI* ai);
    void StopAttumenDamage(PlayerbotAI* ai, bool clearTarget = false);
    bool AttumenAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool AttumenAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);

    constexpr uint32 NPC_CURATOR = 15691, SPELL_CURATOR_EVOCATION = 30254, SPELL_CURATOR_ENRAGE = 30403;
    constexpr uint32 NPC_MANA_WARP = 16530, SPELL_WARP_BREACH = 29919;
    struct CuratorState
    {
        ObjectGuid boss;
        std::vector<ObjectGuid> flares;
        uint32 scanned = 0, lastMove = 0;
        float moveX = 0.0f, moveY = 0.0f, moveZ = 0.0f, tankTravel = 0.0f;
        bool moveReserved = false;
    };
    class CuratorStateValue : public ManualSetValue<CuratorState>
    {
    public:
        CuratorStateValue(PlayerbotAI* ai) : ManualSetValue<CuratorState>(ai, CuratorState(), "curator state") {}
    };
    struct CuratorEncounter
    {
        Unit* boss = nullptr;
        Unit* flare = nullptr;
        bool active = false, evocation = false, enraged = false;
    };
    bool IsCuratorFlare(Unit* unit);
    CuratorEncounter GetCuratorEncounter(PlayerbotAI* ai);
    Unit* GetCuratorTarget(PlayerbotAI* ai);
    bool CuratorDamageSafe(PlayerbotAI* ai, Unit* target);
    bool CuratorTankNeedsThreat(PlayerbotAI* ai, CuratorEncounter const& fight);
    bool CuratorAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool CuratorAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool CuratorNeedsPosition(PlayerbotAI* ai);
    bool GetCuratorPosition(PlayerbotAI* ai, float& x, float& y, float& z);

    struct ManaWarpTrack
    {
        ObjectGuid warp, owner;
        uint32 claimUntil = 0, retryUntil = 0;
    };
    struct ManaWarpState
    {
        ObjectGuid lastOwner;
        std::vector<ManaWarpTrack> warps;
    };
    class ManaWarpStateValue : public ManualSetValue<ManaWarpState>
    {
    public:
        ManaWarpStateValue(PlayerbotAI* ai) : ManualSetValue<ManaWarpState>(ai, ManaWarpState(), "mana warp state") {}
    };
    Unit* FindExplodingManaWarp(PlayerbotAI* ai, float maxRange = 40.0f);
    constexpr uint32 NPC_ILLHOOF = 15688, NPC_KILREK = 17229, NPC_DEMON_CHAINS = 17248, NPC_FIENDISH_IMP = 17267, NPC_FIENDISH_PORTAL = 17265;
    constexpr uint32 SPELL_SACRIFICE = 30115;
    struct IllhoofState
    {
        ObjectGuid boss, kilrek, seedTarget;
        std::vector<ObjectGuid> chains, imps, portals;
        uint32 scanned = 0, lastMove = 0, seedCast = 0;
    };
    class IllhoofStateValue : public ManualSetValue<IllhoofState>
    {
    public:
        IllhoofStateValue(PlayerbotAI* ai) : ManualSetValue<IllhoofState>(ai, IllhoofState(), "ilhoof state") {}
    };
    struct IllhoofEncounter
    {
        Unit* boss = nullptr;
        Unit* kilrek = nullptr;
        Unit* chains = nullptr;
        Unit* imp = nullptr;
        std::vector<Unit*> imps;
        std::vector<Unit*> portals;
        bool active = false;
    };
    IllhoofEncounter GetIllhoofEncounter(PlayerbotAI* ai);
    Player* GetIllhoofOffTank(PlayerbotAI* ai);
    Unit* GetIllhoofTarget(PlayerbotAI* ai);
    Unit* GetIllhoofSeedTarget(PlayerbotAI* ai);
    Player* GetIllhoofSacrificeTarget(PlayerbotAI* ai);
    bool IllhoofAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool IllhoofAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool IllhoofImpAoe(PlayerbotAI* ai, std::string const& spell, Unit* target);
    float IllhoofBlizzardRadius(SpellEntry const* spell);
    uint32 CountIllhoofImps(IllhoofEncounter const& fight, float x, float y, float z, float radius);
    Unit* GetIllhoofBlizzardTarget(PlayerbotAI* ai);
    bool IllhoofBlizzardChannelValid(PlayerbotAI* ai);
    bool IllhoofSeedCastValid(PlayerbotAI* ai);
    bool GetIllhoofPortalAnchor(IllhoofEncounter const& fight, float& x, float& y, float& z);
    bool IllhoofOnPortalDuty(PlayerbotAI* ai);
    bool IllhoofShouldConsecrate(PlayerbotAI* ai);
    bool GetIllhoofPosition(PlayerbotAI* ai, float& x, float& y, float& z);
    bool IllhoofNeedsPosition(PlayerbotAI* ai);
    bool CastManaWarpStun(PlayerbotAI* ai, Unit* target, uint32* duration = nullptr);

    constexpr uint32 NPC_MAIDEN = 16457;
    constexpr uint32 SPELL_MAIDEN_REPENTANCE = 29511, SPELL_MAIDEN_HOLY_GROUND = 29512;
    constexpr uint32 SPELL_MAIDEN_HOLY_FIRE = 29522, SPELL_MAIDEN_HOLY_WRATH = 32445;
    struct MaidenState
    {
        ObjectGuid boss;
        uint32 scanned = 0, lastMove = 0, noSpotUntil = 0;
        float moveX = 0.0f, moveY = 0.0f, moveZ = 0.0f;
        bool moveReserved = false;
    };
    class MaidenStateValue : public ManualSetValue<MaidenState>
    {
    public:
        MaidenStateValue(PlayerbotAI* ai) : ManualSetValue<MaidenState>(ai, MaidenState(), "maiden state") {}
    };
    struct MaidenEncounter
    {
        Unit* boss = nullptr;
        bool active = false;
    };
    MaidenEncounter GetMaidenEncounter(PlayerbotAI* ai);
    Unit* GetMaidenTarget(PlayerbotAI* ai);
    bool MaidenSupport(PlayerbotAI* ai, Player* member);
    bool MaidenAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool MaidenAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool MaidenNeedsPosition(PlayerbotAI* ai);
    bool GetMaidenPosition(PlayerbotAI* ai, float& x, float& y, float& z);
    Player* GetMaidenDispelTarget(PlayerbotAI* ai);
} }
