#pragma once
#include "ArenaPolicy.h"
#include <string>

class Unit;
class BattleGround;
class PlayerbotAI;
struct ItemPrototype;

// Arena-only PvP decision layer (2v2/3v3/5v5). Every bot in a running arena
// (opponents and the real player's own bot teammates) reads its skill from
// the bracket and the player team's rating, then interrupts, crowd-controls,
// peels, uses defensives/trinket, bursts and repositions through these
// helpers. Pure rules live in ArenaPolicy.h; design and tuning in
// Server_Commands/Arena_PvP_Strategy.md.
namespace ai { namespace ArenaBrain
{
    struct Decision
    {
        std::string spell;        // spell name (for logs)
        uint32_t spellId = 0;
        uint64_t target = 0;        // raw guid; 0 = self
        uint32_t itemId = 0;        // item use instead of a spell (PvP trinket)
        bool move = false;        // walk to x/y/z instead of casting
        bool direct = false;      // move without a navmesh path (route already checked straight; 7 Nov 2026)
        // 9 Nov 2026 (P18 drop): a direct move off a raised edge passes through these points first
        // (edge of the surface, then a point in the air beyond it); x/y/z is the landing.
        int viaCount = 0;
        float via[2][3] = {{0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}};
        bool cancelForm = false;  // release an escape form to resume healing
        bool cancelStealth = false;
        bool applyOffhandPoison = false; // rogue: Crippling Poison on the off-hand (19 Oct 2026)
        bool attackUnit = false;         // start a melee swing on `target` (enemy Grounding Totem)
        float x = 0.f, y = 0.f, z = 0.f;
        int score = 0;
        uint64_t claimKey = 0;      // team claim written when the cast is accepted
        uint32_t claimMs = 0;
        bool ccClaim = false;
        uint32_t holdMs = 0;        // movement: reach/chase hold after the move (0 = LoS default)
        std::string reason;
    };

    bool Enabled();                                // AiPlayerbot.ArenaBrain.Enabled
    bool Active(PlayerbotAI* ai);                  // arena in progress, bot alive, brain enabled
    float Skill(PlayerbotAI* ai);
    ArenaPolicy::Profile GetProfile(PlayerbotAI* ai);

    // Shared cast gate and sub-second monitor; active arenas only, including class rotations.
    bool AllowsCast(PlayerbotAI* ai, uint32_t spellId, Unit* target);
    void OnCastStarted(PlayerbotAI* ai, uint32_t spellId);
    void UpdateCastMindGames(PlayerbotAI* ai);
    bool PetAttackAllowed(PlayerbotAI* ai, Unit* target);
    bool FindManaBurnDefense(PlayerbotAI* ai, Decision& out);

    bool FindInterrupt(PlayerbotAI* ai, Decision& out);
    // 17 Nov 2026 (P19): interrupt, control, attack or walk to an enemy casting a resurrection.
    bool FindRezDenial(PlayerbotAI* ai, Decision& out);
    bool FindCrowdControl(PlayerbotAI* ai, Decision& out);
    bool FindPeel(PlayerbotAI* ai, Decision& out);
    bool FindRescueControl(PlayerbotAI* ai, Decision& out);
    bool FindDefensive(PlayerbotAI* ai, Decision& out);
    bool FindTrinket(PlayerbotAI* ai, Decision& out);
    bool FindOffensiveCooldown(PlayerbotAI* ai, Decision& out);
    bool FindLineOfSight(PlayerbotAI* ai, Decision& out);
    bool FindHealerKite(PlayerbotAI* ai, Decision& out);
    bool HealerEscapeUrgent(PlayerbotAI* ai); // pressure movement outranks routine healing
    bool FindManaPressure(PlayerbotAI* ai, Decision& out);
    bool FindDruidHeal(PlayerbotAI* ai, Decision& out);
    bool FindRogueOpener(PlayerbotAI* ai, Decision& out);
    bool FindOpening(PlayerbotAI* ai, Decision& out);
    bool MountOpener(PlayerbotAI* ai);
    // Non-healer with the gates open and a living visible enemy within 40 y keeps its combat engine (7 Nov 2026).
    bool HoldCombatState(PlayerbotAI* ai);
    bool MountCasting(PlayerbotAI* ai);
    // 19 Oct 2026 (second review): warlock DoTs/instants with its own target, Arms Mortal Strike.
    bool FindRangedPressure(PlayerbotAI* ai, Decision& out);
    bool FindMeleePressure(PlayerbotAI* ai, Decision& out);
    // 19 Oct 2026 (third review): focused damage dealer retreats/lures around cover.
    bool FindRetreat(PlayerbotAI* ai, Decision& out);
    // 19 Oct 2026 (fourth review): kill the enemy Grounding Totem with a cheap instant / swing.
    bool FindTotemKill(PlayerbotAI* ai, Decision& out);
    // AzerothCore 0005 anti-tunnel leash: a DPS too far from its healer/team walks back.
    bool FindLeash(PlayerbotAI* ai, Decision& out);
    // AzerothCore 0005 swap lag: true = keep hitting the current (valid) victim this
    // evaluation instead of following the team's new kill target.
    bool KeepVictimOnSwap(PlayerbotAI* ai, Unit* killTarget);
    // Arena enemy player we may keep hitting: alive, attackable, not immune and not
    // under our own team's damage-breakable CC. Stuns/roots/fears from others are fine.
    bool AttackableEnemy(PlayerbotAI* ai, Unit* target);
    // Casts the spell / uses the item, writes the team claim and logs `event`.
    bool ExecuteCast(PlayerbotAI* ai, Decision const& d, char const* event);
    // A movement decision was accepted: log it and (for LoS) start the hold.
    void OnMoved(PlayerbotAI* ai, Decision const& d, char const* event, bool hold);
    bool HoldingPosition(PlayerbotAI* ai);
    // 9 Nov 2026 (P18): a melee chasing a target below a raised edge steps off it (checked legs, native
    // path); true = the drop was started. Called from the arena melee chase.
    bool MeleeDrop(PlayerbotAI* ai, Unit* target);
    bool HealingLaneRecoveryNeeded(PlayerbotAI* ai);
    // Track real movement independently of logging, across generic and arena actions.
    void UpdateMovementProgress(PlayerbotAI* ai);
    bool MovementRecovery(PlayerbotAI* ai);
    void OnMovementDispatched(PlayerbotAI* ai, float x, float y, float z, std::string const& action, bool launched);

    // Burst (+boost/-boost) owned by the brain for this bot.
    bool BurstControlActive(PlayerbotAI* ai);
    bool BurstDesired(PlayerbotAI* ai);
    void OnBurstChanged(PlayerbotAI* ai, bool on);

    // Kill target shared by the whole team (consensus from shared state).
    bool SmartTargetingActive(PlayerbotAI* ai);
    Unit* SmartKillTarget(PlayerbotAI* ai);
    // Focus/kill-target value usable at all (legacy coordination or brain).
    bool FocusEnabled();

    // Patient opener: hold near the start after the gates open.
    bool OpenerHold(PlayerbotAI* ai);

    // Generic class actions the brain replaces in arena (interrupts) or must
    // not run while a reposition is held (reach/chase movement).
    bool MutesGenericAction(PlayerbotAI* ai, std::string const& actionName);
    bool IsPvpTrinket(ItemPrototype const* proto);

    void Log(PlayerbotAI* ai, char const* event, std::string const& details);
    void LogLine(std::string const& line);
    // Observational telemetry, independent of strategy activation and group tracing.
    void ObserveMatch(BattleGround* bg, int32_t winner = -1);
    void RecordDamage(Unit* victim, Unit* attacker, uint32_t damage, uint32_t healthBefore,
        uint32_t spell, uint32_t damageType, uint32_t school);
    void RecordEngineTick(PlayerbotAI* ai);
    void RecordAction(PlayerbotAI* ai, std::string const& action, char const* result);
    void RecordDecision(PlayerbotAI* ai, int state, std::string const& requested, std::string const& resolved,
        char const* stage, std::string const& reason, float priority = 0, uint32 spell = 0,
        int nativeResult = -1, Unit* target = nullptr);
    void RecordEngineResult(PlayerbotAI* ai, int state, int iterations, int budget, bool executed, uint32 queued);
    bool RecordMovement(PlayerbotAI* ai, std::string const& action, uint32 map, float x, float y, float z, int line, bool result);
}}
