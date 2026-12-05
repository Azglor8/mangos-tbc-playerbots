#pragma once
#include "playerbot/strategy/Value.h"
#include "RaidTrashCcPolicy.h"
#include <set>
#include <string>
#include <utility>
#include <vector>

struct SpellEntry;

namespace ai { namespace RaidTrashCc
{
    constexpr uint32 MAP_SERPENTSHRINE = 548;
    constexpr uint32 MAP_TEMPEST_KEEP = 550;

    // Shared group state replicated to every bot in the group on refresh
    // (same pattern as HellfireWarder::WarderState).
    struct FailedPair
    {
        uint64 mob = 0;
        RaidTrashCcPolicy::SpellKind spell = RaidTrashCcPolicy::SpellKind::None;
        uint32 until = 0;
    };

    struct RaidTrashCcState
    {
        bool active = false;            // CC pool currently latched for this trash pull
        bool suppressedForPull = false; // pull reached MaxMobs (8+); AoE pack until combat ends
        uint32 scanned = 0;
        uint32 generation = 0;
        uint32 liveCount = 0;
        std::vector<RaidTrashCcPolicy::Assignment> assignments;
        std::vector<FailedPair> failed; // transient/permanent cast failures for this pull
    };

    class RaidTrashCcStateValue : public ManualSetValue<RaidTrashCcState>
    {
    public:
        RaidTrashCcStateValue(PlayerbotAI* ai)
            : ManualSetValue<RaidTrashCcState>(ai, RaidTrashCcState(), "raid trash cc state") {}
    };

    // Per-tank memory for the end-of-pull cleanup (2026-12-03).
    struct RaidTrashCcCleanup
    {
        uint32 scanned = 0;
        std::set<uint64> freeSeen; // mobs seen fighting uncontrolled in this pull
        uint64 target = 0;         // CC'd mob to Skull and kill, 0 = none
    };

    class RaidTrashCcCleanupValue : public ManualSetValue<RaidTrashCcCleanup>
    {
    public:
        RaidTrashCcCleanupValue(PlayerbotAI* ai)
            : ManualSetValue<RaidTrashCcCleanup>(ai, RaidTrashCcCleanup(), "raid trash cc cleanup state") {}
    };

    struct ControlDuty
    {
        Unit* target = nullptr;
        RaidTrashCcPolicy::SpellKind spell = RaidTrashCcPolicy::SpellKind::None;
        std::string spellName;
        uint32 spellId = 0;
        bool melee = false;
        bool refresh = false;
    };

    // Refresh shared group state (rate-limited to ~250 ms across the group) and
    // manage temporary combat "-aoe" suspension / "+aoe" restoration.
    void Refresh(PlayerbotAI* ai);

    // Ensure a bot whose combat "aoe" strategy was suspended by RaidTrashCc gets
    // "+aoe" restored when out of combat, dead, or no longer in an active CC pull.
    bool NeedsAoeRestore(PlayerbotAI* ai);
    bool RestoreAoe(PlayerbotAI* ai);

    // Fast cached queries (NEVER trigger target/possible-targets calculation; safe
    // inside IsGroupCcTarget, RtiCcTargetValue, PossibleAttackTargetsValue, multipliers).
    bool IsActive(PlayerbotAI* ai);
    bool IsPoolCcTarget(PlayerbotAI* ai, Unit const* unit);
    bool HasActivePoolCcController(PlayerbotAI* ai, Unit const* unit);
    Unit* GetAssignedTarget(PlayerbotAI* ai);

    // Returns the active CC duty for this bot right now (target != nullptr when the
    // assigned mob needs CC applied or refreshed and this bot's spell is usable).
    ControlDuty GetControlDuty(PlayerbotAI* ai);

    // Records a failed CC cast on (target, spell) so the coordinator can blacklist
    // an immune/unusable pairing instead of looping.
    void RecordFailure(PlayerbotAI* ai, Unit* target, RaidTrashCcPolicy::SpellKind spell, bool permanent);

    // True when `spell` is a harmful AoE, cleave, chain, or splash damage spell that
    // could prematurely break crowd control. Positive heals/buffs and Freezing Trap
    // return false.
    bool IsCcBreakingAoeSpell(Player* bot, SpellEntry const* spell, Unit* target);
    bool IsCcBreakingAoeActionName(std::string const& actionName);

    // Tank bots in a dungeon or raid: the CC'd mob to kill once every other engaged
    // mob is dead (nullptr = nothing to clean up). Rescans every 500 ms.
    Unit* GetCleanupTarget(PlayerbotAI* ai);
    // A banished cleanup target is only marked; the Skull makes one warlock unbanish it.
    bool IsBanished(Unit const* unit);
    // True for the current cleanup target (lets off-tanks hit its Skull).
    bool IsCleanupTarget(PlayerbotAI* ai, Unit const* unit);

    // Global spell and attack guards wired into AttackAction, GenericSpellActions,
    // PlayerbotAI::CastSpell, and RaidTrashCcControlMultiplier.
    bool AllowsAttack(PlayerbotAI* ai, Unit* target);
    bool AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
} }
