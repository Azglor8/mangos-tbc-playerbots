#include "playerbot/playerbot.h"
#include "RaidTrashCcStrategy.h"
#include "RaidTrashCcHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "Spells/SpellMgr.h"

using namespace ai;
using namespace ai::RaidTrashCc;
namespace P = ai::RaidTrashCcPolicy;

namespace
{
    bool IsPermanentCastFailure(SpellCastResult result)
    {
        return result == SPELL_FAILED_BAD_TARGETS || result == SPELL_FAILED_BAD_IMPLICIT_TARGETS ||
            result == SPELL_FAILED_IMMUNE || result == SPELL_FAILED_TARGET_ENEMY ||
            result == SPELL_FAILED_TARGET_FRIENDLY || result == SPELL_FAILED_TARGETS_DEAD ||
            result == SPELL_FAILED_ONLY_OUTDOORS || result == SPELL_FAILED_ONLY_INDOORS;
    }

    bool IsUtilityAllowedWhileControlling(std::string const& name)
    {
        return name == "raid trash cc" || name == "raid trash cc restore" ||
            name == "set combat state" || name == "set non combat state" || name == "set dead state" ||
            name == "flee" || name == "move out of enemy contact" ||
            name == "hellfire warder rain escape" || name == "underbog colossus aoe escape" || name == "wait";
    }
}

bool RaidTrashCcTrigger::IsActive()
{
    Refresh(ai);
    return GetControlDuty(ai).target != nullptr;
}

bool RaidTrashCcRestoreTrigger::IsActive()
{
    if (ai && ai->GetBot() && !ai->GetBot()->IsInCombat())
    {
        RaidTrashCcState const state = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Get();
        if (state.active || state.suppressedForPull || !state.assignments.empty() || !state.failed.empty())
            Refresh(ai);
    }
    return NeedsAoeRestore(ai);
}

bool RaidTrashCcRestoreAction::isUseful()
{
    return NeedsAoeRestore(ai);
}

bool RaidTrashCcRestoreAction::Execute(Event&)
{
    return RestoreAoe(ai);
}

bool RaidTrashCcAction::isUseful()
{
    return GetControlDuty(ai).target != nullptr;
}

bool RaidTrashCcAction::isPossible()
{
    return bot && bot->IsAlive() && !bot->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL);
}

bool RaidTrashCcAction::Execute(Event&)
{
    ControlDuty const duty = GetControlDuty(ai);
    if (!duty.target || !duty.spellId) return false;
    Unit* target = duty.target;

    // Never auto-attack or leave our pet on our assigned CC target.
    if (bot->GetVictim() == target)
        bot->AttackStop();
    if (Pet* pet = bot->GetPet())
    {
        if (pet->IsInWorld() && pet->IsAlive() && pet->GetVictim() == target)
            pet->AttackStop();
    }

    // Druid Hibernate requires caster form.
    if (duty.spell == P::SpellKind::Hibernate && bot->HasAuraType(SPELL_AURA_MOD_SHAPESHIFT))
        bot->RemoveSpellsCausingAura(SPELL_AURA_MOD_SHAPESHIFT);

    // Freezing Trap is dropped at the hunter's feet beside the assigned mob.
    if (duty.spell == P::SpellKind::FreezingTrap)
    {
        float const dist = bot->GetDistance(target);
        if (dist > 4.0f)
        {
            if (!ai->CanMove()) return false;
            bool moved = MoveTo(target, 2.0f);
            if (!moved)
            {
                bot->GetMotionMaster()->MovePoint(bot->GetMapId(),
                    target->GetPositionX(), target->GetPositionY(), target->GetPositionZ(), FORCED_MOVEMENT_RUN, true);
                moved = true;
            }
            SetDuration(500);
            GroupBotTrace::LogCcGate(ai, "raid_trash_cc",
                "action=approach_trap;target=" + std::string(target->GetName()) +
                ";guid=" + std::to_string(target->GetObjectGuid().GetCounter()) +
                ";dist=" + std::to_string(dist));
            return moved;
        }

        uint32 spellDuration = sPlayerbotAIConfig.globalCoolDown;
        bool const castOk = ai->CastSpell(duty.spellId, bot, nullptr, false, &spellDuration);
        if (castOk)
        {
            SetDuration(spellDuration);
            GroupBotTrace::LogCcGate(ai, "raid_trash_cc",
                "action=cast;spell=freezing trap;target=" + std::string(target->GetName()) +
                ";guid=" + std::to_string(target->GetObjectGuid().GetCounter()) + ";result=accepted");
            return true;
        }
        RecordFailure(ai, target, duty.spell, false);
        GroupBotTrace::LogCcGate(ai, "raid_trash_cc",
            "action=cast;spell=freezing trap;target=" + std::string(target->GetName()) +
            ";guid=" + std::to_string(target->GetObjectGuid().GetCounter()) + ";result=failed");
        return false;
    }

    // Ranged / short-range targeted CC spells.
    float range = 30.0f;
    if (!ai->GetSpellRange(duty.spellName, &range) || range <= 0.0f)
        range = duty.spell == P::SpellKind::Fear ? 20.0f : (duty.spell == P::SpellKind::Blind ? 10.0f : 30.0f);

    float const dist = bot->GetDistance(target);
    bool const los = bot->IsWithinLOSInMap(target, true);
    if (!los || dist > range - 1.5f)
    {
        if (!ai->CanMove()) return false;
        float const standDist = std::max(5.0f, range - 4.0f);
        bool moved = MoveTo(target, standDist);
        if (!moved)
        {
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(),
                target->GetPositionX(), target->GetPositionY(), target->GetPositionZ(), FORCED_MOVEMENT_RUN, true);
            moved = true;
        }
        SetDuration(500);
        GroupBotTrace::LogCcGate(ai, "raid_trash_cc",
            "action=approach;spell=" + duty.spellName +
            ";target=" + std::string(target->GetName()) +
            ";guid=" + std::to_string(target->GetObjectGuid().GetCounter()) +
            ";dist=" + std::to_string(dist) + ";los=" + std::to_string(los ? 1 : 0));
        return moved;
    }

    // Verify spell cast legality before casting so permanent failures blacklist immediately.
    SpellCastResult castResult = SPELL_CAST_OK;
    if (!ai->CanCastSpell(duty.spellName, target, 0, nullptr, true, false, false, &castResult))
    {
        if (IsPermanentCastFailure(castResult))
        {
            RecordFailure(ai, target, duty.spell, true);
            GroupBotTrace::LogCcGate(ai, "raid_trash_cc",
                "action=blacklist;spell=" + duty.spellName +
                ";target=" + std::string(target->GetName()) +
                ";guid=" + std::to_string(target->GetObjectGuid().GetCounter()) +
                ";cast_result=" + std::to_string(uint32(castResult)));
            return false;
        }
    }

    if (!bot->IsStopped())
        ai->StopMoving();
    if (!sServerFacade.IsInFront(bot, target, sPlayerbotAIConfig.sightDistance, CAST_ANGLE_IN_FRONT))
        sServerFacade.SetFacingTo(bot, target);

    uint32 spellDuration = sPlayerbotAIConfig.globalCoolDown;
    bool const accepted = ai->CastSpell(duty.spellId, target, nullptr, false, &spellDuration);
    if (accepted)
    {
        SetDuration(spellDuration);
        GroupBotTrace::LogCcGate(ai, "raid_trash_cc",
            "action=" + std::string(duty.refresh ? "refresh" : "cast") +
            ";spell=" + duty.spellName +
            ";target=" + std::string(target->GetName()) +
            ";guid=" + std::to_string(target->GetObjectGuid().GetCounter()) + ";result=accepted");
        return true;
    }

    RecordFailure(ai, target, duty.spell, IsPermanentCastFailure(castResult));
    GroupBotTrace::LogCcGate(ai, "raid_trash_cc",
        "action=cast;spell=" + duty.spellName +
        ";target=" + std::string(target->GetName()) +
        ";guid=" + std::to_string(target->GetObjectGuid().GetCounter()) +
        ";cast_result=" + std::to_string(uint32(castResult)) + ";result=failed");
    return false;
}

bool RaidTrashCcCleanupTrigger::IsActive()
{
    Unit* target = GetCleanupTarget(ai);
    if (!target) return false;
    Player* bot = ai->GetBot();
    // Before: return bot->GetVictim() != target || icon != target;
    if (bot->GetGroup()->GetTargetIcon(7) != target->GetObjectGuid()) return true;
    return bot->GetVictim() != target && !IsBanished(target);
}

bool RaidTrashCcCleanupAction::isUseful()
{
    return GetCleanupTarget(ai) != nullptr;
}

bool RaidTrashCcCleanupAction::Execute(Event&)
{
    Unit* target = GetCleanupTarget(ai);
    Group* group = bot->GetGroup();
    if (!target || !group) return false;

    // Skull first: the tank CC override (IsTankSkullCcOverride) keys on the icon.
    if (group->GetTargetIcon(7) != target->GetObjectGuid())
    {
        group->SetTargetIcon(7, target->GetObjectGuid());
        GroupBotTrace::LogCcGate(ai, "raid_trash_cc_cleanup",
            "action=mark_skull;target=" + std::string(target->GetName()) +
            ";guid=" + std::to_string(target->GetObjectGuid().GetCounter()) +
            ";health=" + std::to_string(target->GetHealth()));
    }

    // Banished: the mark is enough. Attack once the warlock has released it.
    if (bot->GetVictim() == target || IsBanished(target)) return true;
    bool const accepted = Attack(GetMaster(), target);
    if (accepted)
        SET_AI_VALUE(ObjectGuid, "attack target", target->GetObjectGuid());
    GroupBotTrace::LogCcGate(ai, "raid_trash_cc_cleanup",
        "action=attack;target=" + std::string(target->GetName()) +
        ";guid=" + std::to_string(target->GetObjectGuid().GetCounter()) +
        ";result=" + (accepted ? "accepted" : "failed"));
    return accepted;
}

void RaidTrashCcControlMultiplier::RefreshCache()
{
    uint32 const now = WorldTimer::getMSTime();
    if (stamp && WorldTimer::getMSTimeDiff(stamp, now) < 100)
        return;
    stamp = now;
    active = IsActive(ai);
    needControlNow = active && (GetControlDuty(ai).target != nullptr);
}

float RaidTrashCcControlMultiplier::GetValue(Action* action)
{
    if (!action) return 1.0f;
    RefreshCache();
    if (!active) return 1.0f;

    std::string const name = action->getName();
    if (name == "raid trash cc")
        return needControlNow ? 10.0f : 1.0f;
    if (name == "raid trash cc restore")
        return 1.0f;
    if (!needControlNow && (name == "tempest keep mind control" || name == "tempest keep power up stop"))
        return 1.0f;

    // Suppress all CC-breaking AoE / cleave / chain actions across the raid.
    if (IsCcBreakingAoeActionName(name))
        return 0.0f;

    if (dynamic_cast<AttackAction*>(action))
    {
        Unit* t = action->GetTarget();
        if (t && !AllowsAttack(ai, t))
            return 0.0f;
    }

    if (dynamic_cast<CastSpellAction*>(action))
    {
        uint32 const spellId = AI_VALUE2(uint32, "spell id", name);
        SpellEntry const* spell = sServerFacade.LookupSpellInfo(spellId);
        if (spell && !AllowsSpell(ai, spell, action->GetTarget()))
            return 0.0f;
    }

    // While this bot's assigned CC target needs immediate control and the CC spell is
    // ready, suppress ordinary combat rotation actions so the CC lands first.
    // Only suppress while in combat so out-of-combat ReactionEngine chat commands
    // (stay, follow, etc.) are never blocked by a pre-pull CC assignment.
    if (needControlNow && ai->GetBot() && ai->GetBot()->IsInCombat() && !IsUtilityAllowedWhileControlling(name))
        return 0.0f;

    return 1.0f;
}
