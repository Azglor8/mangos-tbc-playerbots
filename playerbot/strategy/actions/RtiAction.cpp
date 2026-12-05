
#include "playerbot/playerbot.h"
#include "RtiAction.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/strategy/values/RtiTargetValue.h"

#include <set>
#include <vector>

using namespace ai;

namespace
{
    void AssignUnusedPartyRti(PlayerbotAI* ai)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        Group* group = bot ? bot->GetGroup() : nullptr;
        if (!group)
            return;

        static char const* const partyMarkers[] = { "star", "moon", "diamond", "triangle" };
        std::set<std::string> used;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !member->GetPlayerbotAI())
                continue;
            std::string const marker = member->GetPlayerbotAI()->GetAiObjectContext()
                ->GetValue<std::string>("rti")->Get();
            for (char const* candidate : partyMarkers)
                if (marker == candidate)
                    used.insert(marker);
        }

        std::vector<std::string> available;
        for (char const* marker : partyMarkers)
            if (!used.count(marker))
                available.emplace_back(marker);
        if (!available.empty())
            ai->GetAiObjectContext()->GetValue<std::string>("rti")->Set(
                available[urand(0, static_cast<uint32>(available.size() - 1))]);
    }
}

bool RtiAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();
    std::string type = "rti";
    if (text.find("cc ") == 0)
    {
        type = "rti cc";
        text = text.substr(3);
    }
    if (text.empty() && type == "rti")
        AssignUnusedPartyRti(ai);

    if (text.empty() || text == "?" || text == "cc ?")
    {
        std::ostringstream outRti; outRti << "rti" << ": ";
        AppendRti(outRti, "rti");
        ai->TellPlayer(requester, outRti);

        std::ostringstream outRtiCc; outRtiCc << "rti cc" << ": ";
        AppendRti(outRtiCc, "rti cc");
        ai->TellPlayer(requester, outRtiCc);
        return true;
    }

    context->GetValue<std::string>(type)->Set(text);
    std::ostringstream out; out << type << " set to: ";
    AppendRti(out, type);
    ai->TellPlayer(requester, out);
    return true;
}

void RtiAction::AppendRti(std::ostringstream & out, std::string type)
{
    out << AI_VALUE(std::string, type);

    std::ostringstream n; n << type << " target";
    Unit* target = AI_VALUE(Unit*, n.str());
    if (target)
        out << " (" << target->GetName() << ")";
}

bool MarkRtiAction::Execute(Event& event)
{
    Group *group = bot->GetGroup();
    if (!group) return false;

    if (bot->InBattleGround())
        return false;

    Unit* target = NULL;
    std::list<ObjectGuid> attackers = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    for (std::list<ObjectGuid>::iterator i = attackers.begin(); i != attackers.end(); ++i)
    {
        Unit* unit = ai->GetUnit(*i);
        if (!unit)
            continue;

        // do not mark players
        if (unit->IsPlayer())
            continue;

        bool marked = false;
        for (int i = 0; i < 8; i++)
        {
            ObjectGuid guid = group->GetTargetIcon(i);
            if (guid == unit->GetObjectGuid())
            {
                marked = true;
                break;
            }
        }

        if (marked) continue;

        if (!target || (int)target->GetHealth() > (int)unit->GetHealth()) target = unit;
    }

    if (!target) return false;

    std::string rti = AI_VALUE(std::string, "rti");

    // Add the default rti if the bot is setup to ignore rti targets
    if (rti == "none")
    {
        rti = "skull";
    }

    int index = RtiTargetValue::GetRtiIndex(rti);
#ifndef MANGOSBOT_TWO
    group->SetTargetIcon(index, target->GetObjectGuid());
#else
    group->SetTargetIcon(index, bot->GetObjectGuid(), target->GetObjectGuid());
#endif
    return true;
}

