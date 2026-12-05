#include "playerbot/playerbot.h"
#include "playerbot/FleeManager.h"
#include "playerbot/strategy/generic/PullStrategy.h"
#include "playerbot/strategy/values/AttackersValue.h"
#include "playerbot/strategy/values/PositionValue.h"
#include "playerbot/strategy/values/RtiTargetValue.h"
#include "playerbot/GroupBotTrace.h"
#include "Spells/Spell.h"
#include "PullCcActions.h"

using namespace ai;

namespace
{
    constexpr time_t PULLCC_AURA_CONFIRMATION_GRACE_SECONDS = 2;

    std::string PullCcSpellName(std::string action)
    {
        std::string const suffix = " on cc";
        if (action.size() > suffix.size() &&
            action.compare(action.size() - suffix.size(), suffix.size(), suffix) == 0)
            action.erase(action.size() - suffix.size());
        return action;
    }

    bool IsHardControlled(Unit* target)
    {
        return target && target->IsAlive() &&
            (target->HasAuraType(SPELL_AURA_MOD_CONFUSE) ||
             target->HasAuraType(SPELL_AURA_MOD_FEAR) ||
             target->HasAuraType(SPELL_AURA_MOD_STUN) ||
             target->HasAuraType(SPELL_AURA_MOD_PACIFY) ||
             target->HasAuraType(SPELL_AURA_TRANSFORM));
    }

    void ClearPendingPullCc(PlayerbotAI* ai)
    {
        if (!ai)
            return;

        AiObjectContext* context = ai->GetAiObjectContext();
        SET_AI_VALUE2(bool, "manual bool", "pullcc active", false);
        RESET_AI_VALUE2(time_t, "manual time", "pullcc deadline");
        SET_AI_VALUE2(std::string, "manual string", "pullcc controller guid", "");
        SET_AI_VALUE2(std::string, "manual string", "pullcc target guid", "");
        SET_AI_VALUE2(std::string, "manual string", "pullcc cast spell", "");
        SET_AI_VALUE2(std::string, "manual string", "pullcc cast status", "");
        RESET_AI_VALUE2(time_t, "manual time", "pullcc cast started");
    }

    void StorePullCcAssignment(PlayerbotAI* ai, Unit* target)
    {
        if (!ai || !target)
            return;

        AiObjectContext* context = ai->GetAiObjectContext();
        SET_AI_VALUE2(std::string, "manual string", "pullcc controller guid",
            std::to_string(ai->GetBot()->GetObjectGuid().GetRawValue()));
        SET_AI_VALUE2(std::string, "manual string", "pullcc target guid",
            std::to_string(target->GetObjectGuid().GetRawValue()));
    }

    Unit* GetStoredPullCcTarget(PlayerbotAI* ai)
    {
        if (!ai)
            return nullptr;

        std::string const raw = ai->GetAiObjectContext()->GetValue<std::string>(
            "manual string", "pullcc target guid")->Get();
        if (raw.empty())
            return nullptr;

        uint64 const value = std::strtoull(raw.c_str(), nullptr, 10);
        return value ? ai->GetUnit(ObjectGuid(value)) : nullptr;
    }

    bool HasStoredPullCcController(PlayerbotAI* ai)
    {
        if (!ai)
            return false;

        std::string const raw = ai->GetAiObjectContext()->GetValue<std::string>(
            "manual string", "pullcc controller guid")->Get();
        return !raw.empty() && std::strtoull(raw.c_str(), nullptr, 10) ==
            ai->GetBot()->GetObjectGuid().GetRawValue();
    }

    // pullcc is a group command. Calling "pull my target" separately on each
    // bot is unreliable because the deferred bot action no longer always
    // retains the human sender as its event owner. Resolve the human's live
    // selection once and request the tank pull directly.
    bool StartPullCcTarget(PlayerbotAI* ai, Unit* target, Event& event)
    {
        // Explicit liveness guard: a stale group selection can resolve to a
        // corpse that still passes partial attackability checks.
        if (!ai || !target || !target->IsAlive() ||
            !AttackersValue::IsValid(target, ai->GetBot(), nullptr, false))
            return false;

        PullStrategy* strategy = PullStrategy::Get(ai);
        if (!strategy || !strategy->CanDoPullAction(target))
            return false;

        Player* bot = ai->GetBot();
        AiObjectContext* context = ai->GetAiObjectContext();
        PositionMap& positions = AI_VALUE(PositionMap&, "position");
        PositionEntry pullPosition = positions["pull"];
        pullPosition.Set(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), bot->GetMapId());
        positions["pull"] = pullPosition;

        strategy->RequestPull(target);
        ai->OnCombatStarted();

        // Before (2026-09-02): OnCombatStarted() switched the engine to the
        // combat state, but the bot is not in server combat yet, so the
        // AI internal update delay kept running at the passive cadence and
        // the combat engine did not tick for seconds after the pullcc
        // command (trace 2026-09-02, Ikpi, seq 587-677: engine_ticks all 0,
        // stale last_engine=noncombat). The queued pull actions and the
        // reach-pull movement never ran, so the tank stood still instead of
        // engaging. Reset the throttle so the pull proceeds immediately:
        // the combat engine retries the pull spell and, when the target is
        // out of pull range, keeps moving the tank toward the pull target
        // until the cast succeeds.
        ai->ForceImmediateInternalUpdate();

        // pullcc is an explicit command to engage now. Do not wait for later
        // AI trigger passes to advance the normal staged pull state. Complete
        // setup immediately, try the pull spell, and begin closing to pull
        // range at once when the spell cannot yet be cast.
        bool const setupReady = ai->DoSpecificAction("pull start", event, true);
        if (setupReady && !ai->DoSpecificAction("pull action", event, true))
            ai->DoSpecificAction("reach pull", event, true);

        return true;
    }

    void LogPullCcAttempt(PlayerbotAI* ai, Unit* target, std::string const& spell, char const* result)
    {
        GroupBotTrace::LogPullCcAttempt(ai, target, spell, result);
    }

    void LogPullCcCastTransition(PlayerbotAI* ai, Unit* target, std::string const& spell, char const* result)
    {
        if (!ai || !target)
            return;

        AiObjectContext* context = ai->GetAiObjectContext();
        std::string const previous = context->GetValue<std::string>("manual string", "pullcc cast status")->Get();
        if (previous == result)
            return;

        SET_AI_VALUE2(std::string, "manual string", "pullcc cast status", result);
        LogPullCcAttempt(ai, target, spell, result);
    }

    void StorePullCcCastStart(PlayerbotAI* ai, std::string const& spell)
    {
        if (!ai)
            return;

        AiObjectContext* context = ai->GetAiObjectContext();
        SET_AI_VALUE2(std::string, "manual string", "pullcc cast spell", spell);
        SET_AI_VALUE2(std::string, "manual string", "pullcc cast status", "cast_started");
        SET_AI_VALUE2(time_t, "manual time", "pullcc cast started", time(nullptr));
    }

    bool AwaitPullCcCastOutcome(PlayerbotAI* ai, Unit* target)
    {
        if (!ai || !target)
            return false;

        AiObjectContext* context = ai->GetAiObjectContext();
        std::string const spell = context->GetValue<std::string>("manual string", "pullcc cast spell")->Get();
        time_t const started = context->GetValue<time_t>("manual time", "pullcc cast started")->Get();
        if (spell.empty() || !started)
            return false;

        if (IsPullCcApplied(ai, target))
        {
            LogPullCcCastTransition(ai, target, spell, "cc_confirmed");
            ClearPendingPullCc(ai);
            return true;
        }

        uint32 const spellId = context->GetValue<uint32>("spell id", spell)->Get();
        Spell* currentSpell = ai->GetBot()->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (currentSpell && currentSpell->m_spellInfo && currentSpell->m_spellInfo->Id == spellId &&
            currentSpell->getState() != SPELL_STATE_FINISHED)
        {
            LogPullCcCastTransition(ai, target, spell, "cast_in_progress");
            return true;
        }

        // CastSpell() returning true proves only that SpellStart accepted the
        // request. Wait briefly for the server to apply the aura before
        // declaring the cast unsuccessful and trying again.
        if (time(nullptr) < started + PULLCC_AURA_CONFIRMATION_GRACE_SECONDS)
        {
            LogPullCcCastTransition(ai, target, spell, "awaiting_cc_aura");
            return true;
        }

        LogPullCcCastTransition(ai, target, spell, "cast_finished_without_cc_aura_retry");
        SET_AI_VALUE2(std::string, "manual string", "pullcc cast spell", "");
        SET_AI_VALUE2(std::string, "manual string", "pullcc cast status", "");
        RESET_AI_VALUE2(time_t, "manual time", "pullcc cast started");
        return false;
    }

    // Controller election must only use stable facts. Spell::CheckCast also
    // checks transient state (combat, GCD, position, movement and range), so
    // using CanCastSpell here can reject the correct controller before its
    // movement/retry state is armed. Creature-type compatibility is stable
    // and filters class-specific spells such as Shackle and Hibernate.
    bool IsStablePullCcCandidate(PlayerbotAI* ai, std::string const& spell, Unit* target)
    {
        if (!ai || !target || !ai->HasSpell(spell))
            return false;

        uint32 const spellId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", spell)->Get();
        SpellEntry const* spellInfo = spellId ? sServerFacade.LookupSpellInfo(spellId) : nullptr;
        return spellInfo && Spell::CheckTargetCreatureType(target, spellInfo);
    }
}

bool ai::IsPullCcApplied(PlayerbotAI* ai, Unit* target)
{
    if (!ai || !target)
        return false;

    if (IsHardControlled(target))
        return true;

    for (std::string const& action : PullCcAction::GetCcActions(ai->GetBot()))
        if (ai->HasMyAura(PullCcSpellName(action), target))
            return true;

    return false;
}

Unit* ai::GetPullCcMarkedTarget(PlayerbotAI* ai)
{
    if (!ai)
        return nullptr;

    // RtiTargetValue intentionally requires a normal possible-target entry.
    // Before the pull, a marked creature may not be in that list yet, even
    // though the group icon is valid and visible. pullcc must be able to
    // acquire that pre-pull target directly from the group's raid icon.
    Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("rti cc target")->Get();
    if (target)
        return target;

    Player* bot = ai->GetBot();
    Group* group = bot ? bot->GetGroup() : nullptr;
    std::string const marker = ai->GetAiObjectContext()->GetValue<std::string>("rti cc")->Get();
    int const index = RtiTargetValue::GetRtiIndex(marker);
    if (!group || index < 0)
        return nullptr;

    ObjectGuid const guid = group->GetTargetIcon(index);
    target = guid ? ai->GetUnit(guid) : nullptr;
    if (!target || !target->IsInWorld() || !target->IsAlive() ||
        target->GetMapId() != bot->GetMapId() || !bot->CanAttack(target))
        return nullptr;

    return target;
}

std::vector<std::string> PullCcAction::GetCcActions(Player* player)
{
    if (!player)
        return {};

    switch (player->getClass())
    {
        case CLASS_MAGE:
            return { "polymorph" };
        case CLASS_WARLOCK:
            return { "banish on cc", "fear on cc" };
        case CLASS_DRUID:
            return { "hibernate on cc", "entangling roots on cc" };
        case CLASS_PRIEST:
            return { "shackle undead" };
        case CLASS_PALADIN:
            return { "repentance on cc" };
        case CLASS_HUNTER:
            return { "freezing trap on cc", "scare beast on cc" };
        case CLASS_ROGUE:
            return { "sap" };
        default:
            return {};
    }
}

bool ai::IsSelectedPullCcBot(PlayerbotAI* ai, Unit* ccTarget, std::string const& marker)
{
    if (!ai || !ccTarget || marker.empty() || marker == "none")
        return false;

    Player* bot = ai->GetBot();
    Group* group = bot->GetGroup();
    if (!group)
        return false;

    Player* selected = nullptr;
    int selectedRolePriority = 3;
    float selectedHealth = 101.0f;

    for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
    {
        Player* member = reference->getSource();
        PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
        if (!memberAi || !member->IsAlive() || member->GetMapId() != bot->GetMapId())
            continue;

        std::vector<std::string> const ccActions = PullCcAction::GetCcActions(member);
        if (ccActions.empty())
            continue;

        AiObjectContext* context = memberAi->GetAiObjectContext();
        if (context->GetValue<std::string>("rti cc")->Get() != marker)
            continue;

        // Use the same direct raid-icon fallback as the command itself. The
        // ordinary "rti cc target" value is intentionally restricted to
        // possible combat targets and is commonly empty before the pull. If
        // election uses that value, an out-of-combat mage is rejected before
        // its persistent movement/cast state can ever be armed.
        Unit* memberTarget = GetPullCcMarkedTarget(memberAi);
        if (!memberTarget || memberTarget->GetObjectGuid() != ccTarget->GetObjectGuid())
            continue;

        bool hasUsableCc = false;
        for (std::string const& action : ccActions)
        {
            std::string const spell = PullCcSpellName(action);

            // Election uses spell ownership plus the DBC creature-type mask,
            // not action usefulness or Spell::CheckCast. Those runtime checks
            // include temporary range, GCD, movement and combat state. Normal
            // retry/cast execution still retains every server validation.
            if (IsStablePullCcCandidate(memberAi, spell, memberTarget))
            {
                hasUsableCc = true;
                break;
            }
        }

        if (!hasUsableCc)
            continue;

        // Preserve combat roles when several bots share a marker: DPS CC is
        // preferred over a healer, and a healer over the tank. Health/GUID
        // remain deterministic tie-breakers within the same role.
        int const rolePriority = memberAi->IsTank(member) ? 2 :
            (memberAi->IsHeal(member) ? 1 : 0);
        float const health = member->GetHealthPercent();
        if (!selected || rolePriority < selectedRolePriority ||
            (rolePriority == selectedRolePriority && health < selectedHealth) ||
            (rolePriority == selectedRolePriority && health == selectedHealth &&
                member->GetObjectGuid() < selected->GetObjectGuid()))
        {
            selected = member;
            selectedRolePriority = rolePriority;
            selectedHealth = health;
        }
    }

    return selected == bot;
}

bool ai::HasPendingPullCc(PlayerbotAI* ai)
{
    if (!ai || !ai->GetAiObjectContext()->GetValue<bool>("manual bool", "pullcc active")->Get())
        return false;

    time_t const deadline = ai->GetAiObjectContext()->GetValue<time_t>("manual time", "pullcc deadline")->Get();
    if (deadline && time(nullptr) >= deadline)
        return false;

    Group* group = ai->GetBot()->GetGroup();
    if (!group)
        return false;

    for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
    {
        Player* member = reference->getSource();
        PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
        if (!memberAi || !member->IsAlive())
            continue;

        AiObjectContext* memberContext = memberAi->GetAiObjectContext();
        if (!memberContext->GetValue<bool>("manual bool", "pullcc active")->Get() ||
            !HasStoredPullCcController(memberAi))
            continue;

        time_t const memberDeadline = memberContext->GetValue<time_t>(
            "manual time", "pullcc deadline")->Get();
        Unit* target = GetStoredPullCcTarget(memberAi);
        if (!target || !target->IsAlive() || target->GetMapId() != ai->GetBot()->GetMapId())
        {
            ClearPendingPullCc(memberAi);
            continue;
        }

        if (memberDeadline && time(nullptr) >= memberDeadline)
        {
            std::string const spell = memberContext->GetValue<std::string>("manual string", "pullcc cast spell")->Get();
            LogPullCcCastTransition(memberAi, target, spell.empty() ? "unknown" : spell, "cc_timeout_without_aura");
            ClearPendingPullCc(memberAi);
            continue;
        }

        // The assignment is fixed when pullcc is issued. Temporary range,
        // cooldown, GCD and movement state must never re-elect the controller.
        if (IsPullCcApplied(memberAi, target))
        {
            AiObjectContext* memberContext = memberAi->GetAiObjectContext();
            std::string const spell = memberContext->GetValue<std::string>("manual string", "pullcc cast spell")->Get();
            LogPullCcCastTransition(memberAi, target, spell.empty() ? "confirmed control" : spell, "cc_confirmed");
            ClearPendingPullCc(memberAi);
            continue;
        }

        return true;
    }

    return false;
}

bool ai::HasPendingPullCcForBot(PlayerbotAI* ai)
{
    if (!ai || !ai->GetAiObjectContext()->GetValue<bool>("manual bool", "pullcc active")->Get())
        return false;

    AiObjectContext* context = ai->GetAiObjectContext();
    time_t const deadline = context->GetValue<time_t>("manual time", "pullcc deadline")->Get();
    Unit* target = GetStoredPullCcTarget(ai);

    if (!ai->GetBot()->IsAlive() || !target || !target->IsAlive() ||
        target->GetMapId() != ai->GetBot()->GetMapId() || !HasStoredPullCcController(ai))
    {
        ClearPendingPullCc(ai);
        return false;
    }

    if (deadline && time(nullptr) >= deadline)
    {
        std::string const spell = context->GetValue<std::string>("manual string", "pullcc cast spell")->Get();
        LogPullCcCastTransition(ai, target, spell.empty() ? "unknown" : spell, "cc_timeout_without_aura");
        ClearPendingPullCc(ai);
        return false;
    }

    if (IsPullCcApplied(ai, target))
    {
        std::string const spell = context->GetValue<std::string>("manual string", "pullcc cast spell")->Get();
        LogPullCcCastTransition(ai, target, spell.empty() ? "confirmed control" : spell, "cc_confirmed");
        ClearPendingPullCc(ai);
        return false;
    }

    return true;
}

bool PullCcRetryTrigger::IsActive()
{
    return HasPendingPullCcForBot(ai);
}

bool PullCcRetryAction::Execute(Event& event)
{
    if (!HasPendingPullCcForBot(ai))
        return false;

    // The generic class CC actions resolve their target through the ordinary
    // combat "cc target" value. During a pre-pull that value may be empty,
    // which previously made the action fail without scheduling reach spell.
    // Here the stored pullcc target is authoritative: first approach it at
    // the outer edge of the selected spell's real range, then cast directly
    // on that exact unit.
    Unit* target = GetStoredPullCcTarget(ai);
    if (!target)
        return false;

    if (AwaitPullCcCastOutcome(ai, target))
        return true;

    for (std::string const& action : PullCcAction::GetCcActions(bot))
    {
        std::string const spell = PullCcSpellName(action);
        if (!ai->HasSpell(spell))
            continue;

        float maxRange = ai->GetRange("spell");
        float minRange = 0.0f;
        ai->GetSpellRange(spell, &maxRange, &minRange);
        float const distance = bot->GetDistance(target, true, DIST_CALC_COMBAT_REACH);
        float const castDistance = std::max(minRange, maxRange - sPlayerbotAIConfig.contactDistance);

        // CastSpellAction uses a strict max-range check. Stop just inside the
        // maximum so the caster stays as far back as possible while retaining
        // a reliable cast margin.
        if (!bot->IsWithinLOSInMap(target, true) || distance >= castDistance)
        {
            LogPullCcAttempt(ai, target, spell, "moving_to_max_range");
            return ChaseTo(target, castDistance, bot->GetAngle(target));
        }

        SpellCastResult result = SPELL_CAST_OK;
        if (!ai->CanCastSpell(spell, target, 0, nullptr, true, true, true, &result))
        {
            std::string const check = "cast_check_failed_" + std::to_string(uint32(result));
            LogPullCcAttempt(ai, target, spell, check.c_str());
            continue;
        }

        if (ai->CastSpell(spell, target))
        {
            StorePullCcCastStart(ai, spell);
            LogPullCcAttempt(ai, target, spell, "cast_started");
            return true;
        }

        LogPullCcAttempt(ai, target, spell, "cast_failed");
    }

    // Consume this AI tick while the elected controller is still pending, so
    // ordinary follow/wander cannot overwrite CC movement.
    return HasPendingPullCcForBot(ai);
}

Unit* ai::GetControlledPullCcTarget(PlayerbotAI* ai)
{
    if (!ai || !ai->IsTank(ai->GetBot()))
        return nullptr;

    // Some TBC crowd-control spells do not expose one of the generic aura
    // types above for their full lifetime. The assigned controller's own aura
    // is the authoritative indication that pullcc succeeded.
    Group* group = ai->GetBot()->GetGroup();
    if (!group)
        return nullptr;

    for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
    {
        Player* member = reference->getSource();
        PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
        if (!memberAi || !member->IsAlive())
            continue;

        AiObjectContext* context = memberAi->GetAiObjectContext();
        Unit* memberTarget = context->GetValue<Unit*>("rti cc target")->Get();
        if (!memberTarget || !memberTarget->IsAlive() ||
            memberTarget->GetMapId() != ai->GetBot()->GetMapId())
            continue;

        // Once control is visibly active, keep tanks separating from that
        // marked target for the aura's full combat lifetime. Election is only
        // needed before the cast; requiring it here made separation disappear
        // when group state changed after the pull began.
        if (IsPullCcApplied(memberAi, memberTarget))
            return memberTarget;
    }

    return nullptr;
}

bool PullCcTankSeparationTrigger::IsActive()
{
    Unit* target = GetControlledPullCcTarget(ai);
    return target && bot->GetDistance(target) < 12.0f;
}

bool PullCcTankSeparationAction::Execute(Event& event)
{
    Unit* target = GetControlledPullCcTarget(ai);
    if (!target || bot->GetDistance(target) >= 12.0f)
        return false;

    FleeManager manager(bot, 15.0f, bot->GetAngle(target) + M_PI, true);
    float x, y, z;
    return manager.CalculateDestination(&x, &y, &z) &&
        MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
}

bool PullCcAction::Execute(Event& event)
{
    std::string const marker = AI_VALUE(std::string, "rti cc");
    Unit* ccTarget = GetPullCcMarkedTarget(ai);
    bool const selectedCcBot = IsSelectedPullCcBot(ai, ccTarget, marker);

    bool const tank = ai->IsTank(bot);

    // Before: the tank was placed in the same pending pullcc state as the
    // controller. PullMultiplier used that state to suppress reach/pull/attack
    // actions until control landed or the ten-second deadline expired.
    // if (tank)
    // {
    //     SET_AI_VALUE2(bool, "manual bool", "pullcc active", true);
    //     SET_AI_VALUE2(time_t, "manual time", "pullcc deadline", time(nullptr) + 10);
    // }

    // The tank now starts its normal pull immediately. Only the elected CC bot
    // owns pending pullcc state, so its dedicated cast/retry remains protected
    // without making Fear or another control spell become the effective pull.

    // The elected controller needs its own persistent state. The original
    // implementation only armed the tank, so a caster that had to move into
    // range fell back into non-combat follow before receiving another CC try.
    if (selectedCcBot)
    {
        SET_AI_VALUE2(bool, "manual bool", "pullcc active", true);
        SET_AI_VALUE2(time_t, "manual time", "pullcc deadline", time(nullptr) + 10);
        StorePullCcAssignment(ai, ccTarget);
    }

    // Pull the normal RTI attack target (normally skull) when one exists.
    // Otherwise pull the player who issued the command's current selection.
    // This is intentionally resolved here rather than by "pull my target":
    // pullcc is broadcast to the group and deferred bot actions can lose the
    // original human event owner before they execute.
    Unit* pullTarget = AI_VALUE(Unit*, "rti target");
    if (!pullTarget)
    {
        Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
        if (requester)
            pullTarget = ai->GetUnit(requester->GetSelectionGuid());
    }

    // A stale selection can resolve to a dead or despawned unit (for example
    // a corpse left over from the previous fight). Never announce or request
    // a pull against it: fall back to the nearest valid living hostile near
    // the group so the tank proceeds with a real pull.
    if (!pullTarget || !pullTarget->IsAlive() || !pullTarget->IsInWorld())
    {
        if (PullStrategy* strategy = PullStrategy::Get(ai))
        {
            Unit* fallback = strategy->ResolveLiveFallbackTarget(PullStrategy::GetFallbackSearchRange());
            if (fallback)
                pullTarget = fallback;
        }
    }

    // Only the tank starts the pull. CC controllers should only establish
    // their assigned control and must not independently request a pull.
    bool const pullStarted = tank && StartPullCcTarget(ai, pullTarget, event);

    if (tank && !pullStarted)
    {
        ClearPendingPullCc(ai);
    }
    else if (tank && pullTarget)
    {
        // Announce through the group's normal chat channel so the player can
        // distinguish a deliberate pullcc hold from a missed command.
        ai->TellPlayerNoFacing(event.getOwner() ? event.getOwner() : GetMaster(),
            std::string("Pulling ") + pullTarget->GetName() + ".",
            PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false, true);
    }

    // A pull transition can copy a temporary combat stay strategy from the
    // pull setup. Non-tanks must be free to reach their normal combat target;
    // tanks retain the standard pull positioning managed by PullStrategy.
    if (!tank)
        ai->ChangeStrategy("-stay", BotState::BOT_STATE_COMBAT);

    if (!selectedCcBot)
        return pullStarted;

    // Switch promptly into combat processing. Existing class CC actions retain
    // their own creature-type, immunity, range and spell-readiness checks.
    ai->OnCombatStarted();

    PullCcRetryAction retry(ai);
    return retry.Execute(event) || pullStarted;
}
