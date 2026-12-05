
#include "playerbot/playerbot.h"
#include "GenericTriggers.h"
#include "CureTriggers.h"
#include "playerbot/strategy/actions/WorldBuffAction.h"

using namespace ai;

bool NeedCureTrigger::IsActive() 
{
	Unit* target = GetTarget();
	return target && ai->HasAuraToDispel(target, dispelType);
}

Value<Unit*>* PartyMemberNeedCureTrigger::GetTargetValue()
{
	return context->GetValue<Unit*>("party member to dispel", dispelType);
}

bool NeedWorldBuffTrigger::IsActive()
{
    time_t const lastAttempt = AI_VALUE2(time_t, "last spell cast time", "world buff");
    if (lastAttempt > 0 && (time(0) - lastAttempt) < 60)
        return false;

    return !WorldBuffAction::NeedWorldBuffs(bot).empty();
}
