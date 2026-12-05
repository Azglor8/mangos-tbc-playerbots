#pragma once
#include "playerbot/strategy/Value.h"
#include "DoomwalkerPolicy.h"
#include "KazzakPolicy.h"

struct SpellEntry;

// Outland world bosses on map 530: Doomwalker (Shadowmoon Valley) and Doom Lord
// Kazzak (Hellfire Peninsula). Both are open-world raid fights, so activation
// goes through the universal "dungeon" bootstrap like Mogor. See
// Server_Commands/Doomwalker_Kazzak_Raid_Strategy.md.
namespace ai { namespace OutlandWorldBoss
{
    constexpr uint32 MAP_OUTLAND = 530;
    constexpr uint32 NPC_DOOMWALKER = 17711, NPC_KAZZAK = 18728, NPC_OVERRUN_TARGET = 18665;
    // Doomwalker (spell list 1771101).
    constexpr uint32 SPELL_OVERRUN = 32636, SPELL_EARTHQUAKE = 32686, SPELL_LIGHTNING_WRATH = 33665;
    constexpr uint32 SPELL_CRUSH_ARMOR = 33661, SPELL_DOOMWALKER_ENRAGE = 33653;
    constexpr uint32 SPELL_MARK_OF_DEATH_PLAYER = 37128, SPELL_MARK_OF_DEATH_AURA = 37125;
    // Kazzak (spell list 1872801).
    constexpr uint32 SPELL_MARK_OF_KAZZAK = 32960, SPELL_TWISTED_REFLECTION = 21063;
    constexpr uint32 SPELL_THUNDERCLAP = 36706, SPELL_VOID_BOLT = 21066, SPELL_KAZZAK_BERSERK = 32965;
    // Enrage = 10 s of Shadow Bolt Volleys; Capture Soul is applied on Aggro (passive, permanent).
    constexpr uint32 SPELL_KAZZAK_ENRAGE = 32964, SPELL_CAPTURE_SOUL = 48473;
    constexpr uint32 SPELL_HOLY_SHIELD_1 = 20925;
    // Spawn points (tbcmangos.creature); Doomwalker patrols ~120 yd from his.
    constexpr float DOOMWALKER_SPAWN_X = -3563.34f, DOOMWALKER_SPAWN_Y = 233.887f;
    constexpr float KAZZAK_SPAWN_X = 943.49f, KAZZAK_SPAWN_Y = 2269.77f;
    constexpr float SPAWN_SCAN_RANGE = 350.0f;

    struct WorldBossState
    {
        ObjectGuid doomwalker, kazzak;
        uint32 scanned = 0;
        // Spread reservation (Maiden pattern).
        uint32 lastMove = 0, noSpotUntil = 0;
        bool moveReserved = false;
        float moveX = 0.0f, moveY = 0.0f, moveZ = 0.0f;
        // Doomwalker: the reserved move leaves the Overrun pick range or commits a support slot move.
        bool bandExit = false;
        bool slotCommit = false;
        // Doomwalker: last observed Earthquake cast (getMSTime), shared through the group.
        uint32 quakeCast = 0;
        // Doomwalker: melee / support ring slot this bot claimed for the fight (-1: none yet).
        int meleeSlot = -1;
        int supportRing = -1, supportSlot = -1;
        // Doomwalker: slope/cliff stuck detector for out-of-reach melee/tanks.
        float stuckX = 0.0f, stuckY = 0.0f;
        uint8 stuckTicks = 0;
        // Committed escape (Overrun dodge, Mark of Death run-out, Mark of Kazzak).
        uint32 escapeStarted = 0;
        float escapeX = 0.0f, escapeY = 0.0f;
        char const* escapeKind = "";
        // Kazzak Enrage: last observed cast (getMSTime) and the cached window test.
        uint32 kazzakEnrageCast = 0, volleyChecked = 0;
        bool volleyWindow = false, volleyCanAttack = false;
        // Planned once per Enrage: how long before the cast this bot must leave.
        bool volleyPlanned = false;
        uint32 volleyLead = 0;
        // Kazzak: walks the main tank has started to turn him, and where the first one aimed
        // (reset with the strategy).
        int turnTries = 0;
        float turnX = 0.0f, turnY = 0.0f, turnZ = 0.0f;
    };
    class WorldBossStateValue : public ManualSetValue<WorldBossState>
    {
    public:
        WorldBossStateValue(PlayerbotAI* ai) : ManualSetValue<WorldBossState>(ai, WorldBossState(), "world boss state") {}
    };

    struct WorldBossEncounter
    {
        bool active = false;      // alive, in combat and engaged by this group
        Unit* boss = nullptr;
        uint32 entry = 0;
        // Doomwalker Overrun: aura up (all 5 charges) / boss running right now.
        bool overrun = false, charging = false;
        float chargeX = 0.0f, chargeY = 0.0f;
    };

    WorldBossEncounter GetDoomwalkerEncounter(PlayerbotAI* ai);
    WorldBossEncounter GetKazzakEncounter(PlayerbotAI* ai);
    // Whichever of the two is active for this bot (Doomwalker first).
    WorldBossEncounter GetWorldBossEncounter(PlayerbotAI* ai);
    // Doomwalker is alive and in combat near the bot or its corpse (keeps the
    // strategy on a dead, marked bot so its revive guard stays armed).
    bool DoomwalkerRelevant(PlayerbotAI* ai);

    Player* MainTank(PlayerbotAI* ai);
    // Living group tank the boss is hitting right now, or null.
    Player* TankHolding(PlayerbotAI* ai);
    bool Support(PlayerbotAI* ai, Player* member);
    // Tank/DPS target for the active fight; null for healers.
    Unit* GetWorldBossTarget(PlayerbotAI* ai);
    // The boss of this bot's active fight: a valid attack target past AiPlayerbot.SightDistance.
    bool IsEngagedBoss(PlayerbotAI* ai, Unit* target);
    bool AllowsAttack(PlayerbotAI* ai, Unit* target);
    bool AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);

    // Doomwalker Overrun: the bot stands in the running boss's path.
    bool OverrunDanger(PlayerbotAI* ai);
    // Doomwalker Mark of Death: alive, marked and inside the 100 yd kill pulse.
    bool MarkOfDeathDanger(PlayerbotAI* ai);
    // Alive, marked and within MARK_HOLD of a living Doomwalker (engaged or not):
    // no following or walking in.
    bool MarkOfDeathHold(PlayerbotAI* ai);
    // One marked bot per group tells the party who is marked and for how long.
    void AnnounceMarkOfDeath(PlayerbotAI* ai);
    // Dead, marked bot whose corpse / resurrection spot is inside the kill pulse.
    bool MarkOfDeathReviveUnsafe(PlayerbotAI* ai, std::string const& action);
    // Kazzak Mark of Kazzak: this carrier will explode next to other players.
    bool KazzakMarkDanger(PlayerbotAI* ai);
    // Kazzak Enrage volleys: this bot (DPS, not tank/victim/healer) must be out of
    // the 60 yd / line-of-sight ring now, predicted from aggro or the last cast.
    bool KazzakVolleyHold(PlayerbotAI* ai);
    // During the hold: this bot can still hit him from where it stands.
    bool KazzakVolleyCanAttack(PlayerbotAI* ai);
    // A healer that cannot heal the tank from where it stands goes to it.
    bool KazzakHealerFollow(PlayerbotAI* ai);
    // ...and it is still standing where a volley reaches.
    bool KazzakVolleyDanger(PlayerbotAI* ai);
    // Kazzak melee DPS approaching through his front (Cleave) arc.
    bool KazzakFrontApproach(PlayerbotAI* ai);
    // Opening seconds: DPS waits until the tanks have threat to spare.
    bool KazzakOpenerHold(PlayerbotAI* ai);
    // Blink (20 yd along the facing) would land the bot in front of the boss.
    bool BlinkUnsafe(PlayerbotAI* ai);
    // Escape for the three urgent cases above (shared commitment state).
    bool NeedsEscape(PlayerbotAI* ai);
    bool EscapeMoving(PlayerbotAI* ai);
    // Destination for the escape action (MovementAction::MoveTo lives there).
    bool PlanWorldBossEscape(PlayerbotAI* ai, float& x, float& y, float& z, char const*& kind);
    void CommitWorldBossEscape(PlayerbotAI* ai, float x, float y, char const* kind);

    Player* GetDispelTarget(PlayerbotAI* ai);
    // Healer tank focus: the spell to cast now on the group player the boss is
    // hitting (empty when not needed); `tank` receives the target.
    std::string TankHealSpell(PlayerbotAI* ai, Player*& tank);
    // A heal on this unit is worth the cast during the fight (group players only).
    bool HealTargetAllowed(PlayerbotAI* ai, Unit* target);
    bool NeedsPosition(PlayerbotAI* ai);
    bool GetPosition(PlayerbotAI* ai, float& x, float& y, float& z);
    // Doomwalker support re-space reason right now (DoomwalkerPolicy::SupportMove).
    DoomwalkerPolicy::SupportMove DoomwalkerSupportMove(PlayerbotAI* ai);
    // A committed walk out of the Overrun pick range or to a support slot is still under way.
    bool BandExitMoving(PlayerbotAI* ai);
    bool SlotCommitMoving(PlayerbotAI* ai);
    // At least one living dedicated healer is in the group (hybrid DPS stay on DPS).
    bool HasLivingHealer(PlayerbotAI* ai);
    // Slope/cliff detour spot for an out-of-reach Doomwalker melee/tank that made no progress.
    bool DoomwalkerStuckDetour(PlayerbotAI* ai, float& x, float& y, float& z);
    // This bot owns a fixed Doomwalker slot (melee ring or support rings).
    bool DoomwalkerHasSlot(PlayerbotAI* ai);
    // A melee bot or spare tank that walks to its ring slot instead of `reach melee`.
    bool DoomwalkerMeleeOnRing(PlayerbotAI* ai);
    // Doomwalker is on a non-tank: this tank taunts (`spell` on `target`) or closes in.
    DoomwalkerPolicy::PickupStep DoomwalkerPickup(PlayerbotAI* ai, std::string& spell, Unit*& target);
    // A melee spot on this tank's own side of him, for the close-in.
    void DoomwalkerPickupSpot(PlayerbotAI* ai, float& x, float& y, float& z);

    // Doomwalker Earthquake: running now (ticks left) or about to be cast (top-up window).
    struct QuakeTiming { bool active = false, prep = false; int ticksLeft = 0; };
    QuakeTiming DoomwalkerQuake(PlayerbotAI* ai);
    // Aspect of the Wild (hunters) / Nature Resistance Totem (one shaman per party) to cast now.
    std::string NatureResistSpell(PlayerbotAI* ai);
    // This shaman drops its party's Nature Resistance Totem (other air totems are held).
    bool NatureTotemShaman(PlayerbotAI* ai);
    // Healer top-up before / rescue heal during Earthquake; `target` receives the recipient.
    std::string QuakeHealSpell(PlayerbotAI* ai, Player*& target);
    // The remaining Earthquake ticks would kill this bot: its own defensive to cast ("" if none).
    bool QuakeDeathRisk(PlayerbotAI* ai);
    std::string QuakeDefensiveSpell(PlayerbotAI* ai);
    // The raid main tank should taunt Doomwalker back off a spare tank (generic lose-aggro hook).
    bool DoomwalkerMainTankTaunt(PlayerbotAI* ai, Unit* target);
    bool KazzakMainTankTaunt(PlayerbotAI* ai, Unit* target);
} }
