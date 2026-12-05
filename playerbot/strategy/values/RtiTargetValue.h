#pragma once
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/Value.h"
#include "Groups/Group.h"
#include "TargetValue.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/RaidTrashCcHelpers.h"

namespace ai
{
    class RtiTargetValue : public TargetValue
    {
    public:
        RtiTargetValue(PlayerbotAI* ai, std::string type = "rti", std::string name = "rti target") : type(type), TargetValue(ai,name)
        {}

    public:
        static int GetRtiIndex(std::string rti)
        {
            int index = -1;
            if(rti == "star") index = 0;
            else if(rti == "circle") index = 1;
            else if(rti == "diamond") index = 2;
            else if(rti == "triangle") index = 3;
            else if(rti == "moon") index = 4;
            else if(rti == "square") index = 5;
            else if(rti == "cross") index = 6;
            else if(rti == "skull") index = 7;
            return index;
        }

        Unit *Calculate() override
        {
            Group *group = bot->GetGroup();
            if(!group)
                return NULL;

            std::string rti = AI_VALUE(std::string, type);
            int index = GetRtiIndex(rti);

            // Reason trace (23 Oct): explains why a marked target was not returned
            // (dps/tank then fall through to the lowest-health fallback).
            std::string const scope = "rti_target|" + type;

            if (index == -1)
            {
                if (type == "rti cc")
                {
                    if (Unit* poolTarget = RaidTrashCc::GetAssignedTarget(ai))
                        return poolTarget;
                }
                GroupBotTrace::LogReason(ai, scope, "rti_setting_invalid", nullptr, "rti=" + rti);
                return NULL;
            }

            ObjectGuid guid = group->GetTargetIcon(index);
            if (!guid)
            {
                if (type == "rti cc")
                {
                    if (Unit* poolTarget = RaidTrashCc::GetAssignedTarget(ai))
                        return poolTarget;
                }
                return NULL;
            }

            std::list<ObjectGuid> attackers = context->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get();
            Unit* unit = ai->GetUnit(ObjectGuid(guid));
            if (std::find(attackers.begin(), attackers.end(), guid) == attackers.end())
            {
                if (type == "rti cc")
                {
                    if (Unit* poolTarget = RaidTrashCc::GetAssignedTarget(ai))
                        return poolTarget;
                }
                GroupBotTrace::LogReason(ai, scope, "marked_not_in_possible_targets", unit,
                    "rti=" + rti + ";possible_targets=" + std::to_string(attackers.size()));
                return NULL;
            }

            if (!unit || sServerFacade.UnitIsDead(unit) ||
                !bot->IsWithinDistInMap(unit, sPlayerbotAIConfig.sightDistance, false))
            {
                if (type == "rti cc")
                {
                    if (Unit* poolTarget = RaidTrashCc::GetAssignedTarget(ai))
                        return poolTarget;
                }
                GroupBotTrace::LogReason(ai, scope, "marked_dead_or_out_of_sight", unit, "rti=" + rti);
                return NULL;
            }

            // Before: ordinary RTI selection returned a marked CC target directly.
            // return unit;

            // After: `rti cc target` remains available to the assigned controller,
            // but ordinary DPS/tank RTI selection must not bypass the group's active
            // CC protection. This prevents target selection and all follow-up direct
            // spells from breaking another bot's crowd control.
            if (type != "rti cc" && IsGroupCcTarget(ai, unit))
            {
                GroupBotTrace::LogReason(ai, scope, "marked_group_cc_target", unit, "rti=" + rti);
                return NULL;
            }

            return unit;
        }

    private:
    std::string type;
    };

    class RtiCcTargetValue : public RtiTargetValue
    {
    public:
        RtiCcTargetValue(PlayerbotAI* ai, std::string name = "rti cc target") : RtiTargetValue(ai, "rti cc", name) {}
    };
}
