
#include "playerbot/playerbot.h"
#include "TankAssistStrategy.h"
#include "OfftankStrategy.h"
#include "TankAssistPolicy.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "playerbot/GroupBotTrace.h"

using namespace ai;

void TankAssistStrategy::InitCombatTriggers(std::list<TriggerNode*> &triggers)
{
    triggers.push_back(new TriggerNode(
        "tank assist",
        NextAction::array(0, new NextAction("tank assist", 60.0f), NULL)));
}

float TankContactFirstMultiplier::GetValue(Action* action)
{
    if (!action || !ai->IsTank(bot) || !bot->GetGroup())
        return 1.0f;

    time_t const now = time(0);
    // Combat multipliers are only evaluated in combat: a long gap is a new fight.
    if (now - lastCall > 5)
    {
        holdTarget = ObjectGuid();
        contacted = false;
    }
    lastCall = now;

    ObjectGuid const commanded = AI_VALUE(ObjectGuid, "commanded attack target");
    Unit* target = commanded ? ai->GetUnit(commanded) : nullptr;
    if (!target || !target->IsAlive() || !sServerFacade.IsHostileTo(bot, target) ||
        AI_VALUE(Unit*, "current target") != target || IsOfftankOverridden(ai))
    {
        holdTarget = ObjectGuid();
        return 1.0f;
    }

    if (holdTarget != commanded)
    {
        holdTarget = commanded;
        holdStart = now;
        contacted = false;
    }
    if (contacted)
        return 1.0f;
    if (bot->CanReachWithMeleeAttack(target))
    {
        contacted = true;
        return 1.0f;
    }

    // Never trap a tank that cannot get there (unreachable caster, kiting mob),
    // that is badly hurt, or that is already being hit.
    if (now - holdStart > 25 || AI_VALUE2(uint8, "health", "self target") < sPlayerbotAIConfig.lowHealth ||
        target->GetVictim() == bot)
    {
        contacted = true;
        return 1.0f;
    }

    // Movement into contact, targeting and gap closers stay available.
    std::string const& name = action->getName();
    if (TankContactPolicy::IsExemptName(name))
        return 1.0f;

    bool const ability = dynamic_cast<CastSpellAction*>(action) != nullptr ||
        name == "throw grenade" || name == "oil of immolation" || name == "mana tap";
    if (!ability)
        return 1.0f;

    GroupBotTrace::LogReason(ai, "tank_contact_first|" + name, "no_melee_contact_yet", target,
        "distance=" + std::to_string(bot->GetDistance(target)));

    // The blocked ability's own reach step is blocked with it, and plain
    // "melee" does not path: 23 Oct Hostess pull, both tanks stood 34-40 yd
    // away for the whole 25 s hold. Walk in ourselves.
    uint32 const nowMs = WorldTimer::getMSTime();
    if (TankContactPolicy::ShouldDriveMove(bot->IsMoving(), WorldTimer::getMSTimeDiff(lastDriveMs, nowMs)))
    {
        lastDriveMs = nowMs;
        bool const moved = ai->DoSpecificAction("reach melee", Event(), true);
        GroupBotTrace::LogReason(ai, "tank_contact_first|drive_move", moved ? "reach_melee_issued" : "reach_melee_refused", target,
            "distance=" + std::to_string(bot->GetDistance(target)));
    }
    return 0.0f;
}

void TankAssistStrategy::InitCombatMultipliers(std::list<Multiplier*> &multipliers)
{
    multipliers.push_back(new TankContactFirstMultiplier(ai));
}
