#include "playerbot/playerbot.h"
#include "OldHillsbradDungeonTriggers.h"
#include "playerbot/strategy/generic/OldHillsbradDungeonHelpers.h"
#include "playerbot/strategy/actions/OldHillsbradDungeonActions.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::OldHillsbrad;

SkarlocStartFightTrigger::SkarlocStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start skarloc fight", 1) {}
bool SkarlocStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("skarloc", BotState::BOT_STATE_COMBAT) &&
        bot->IsAlive() && (FindConsecration(ai) || (FindSkarloc(ai) && FindSkarloc(ai)->IsInCombat()));
}

SkarlocEndFightTrigger::SkarlocEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end skarloc fight", 3) {}
bool SkarlocEndFightTrigger::IsActive()
{
    return ai->HasStrategy("skarloc", BotState::BOT_STATE_COMBAT) &&
        (!bot->IsAlive() || (!FindConsecration(ai) && (!FindSkarloc(ai) || !FindSkarloc(ai)->IsInCombat())));
}

bool SkarlocRescueHealerTrigger::IsActive()
{
    if (!bot->IsAlive() || !ai->IsTank(bot))
        return false;
    return FindHealerAttacker(ai) != nullptr;
}

SkarlocConsecrationTrigger::SkarlocConsecrationTrigger(PlayerbotAI* ai) : Trigger(ai, "skarloc consecration", 1) {}
bool SkarlocConsecrationTrigger::IsActive()
{
    if (!bot->IsAlive())
        return false;

    auto* evacuation = dynamic_cast<SkarlocMoveOutOfConsecrationAction*>(
        ai->GetAiObjectContext()->GetAction("skarloc move out of consecration"));
    if (evacuation && evacuation->IsRetreating())
        return true;

    Unit* skarloc = FindSkarloc(ai);
    if (!IsInConsecrationDanger(ai, skarloc))
        return false;

    float const distance = skarloc ? sServerFacade.GetDistance2d(bot, skarloc) : -1.0f;
    sLog.outString("[OldHillsbradAI] bot=%s phase=consecration_trigger distance=%.2f threshold=%.2f result=queue_escape",
        bot->GetName(), distance, CONSECRATION_DANGER_DISTANCE);
    return true;
}

bool SkarlocDispelHammerOfJusticeTrigger::IsActive()
{
    if (!bot->IsAlive())
        return false;
    std::string const dispel = SkarlocDispelSpell(bot);
    if (dispel.empty())
        return false;
    return FindHammerOfJusticeTarget(ai) != nullptr;
}
