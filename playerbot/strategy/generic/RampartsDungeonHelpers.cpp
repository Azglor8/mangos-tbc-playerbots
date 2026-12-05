#include "playerbot/playerbot.h"
#include "RampartsDungeonHelpers.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

Unit* Ramparts::FindBoss(PlayerbotAI* ai, float range)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_HELLFIRE_RAMPARTS)
        return nullptr;

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_OMOR_THE_UNSCARRED, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
    Cell::VisitAllObjects(bot, searcher, range);
    for (Unit* unit : creatures)
        if (unit && unit->IsAlive())
            return unit;
    return nullptr;
}

bool Ramparts::HasBaneOfTreachery(Unit* unit)
{
    return unit && (unit->HasAura(SPELL_BANE_OF_TREACHERY) ||
                    unit->HasAura(SPELL_BANE_OF_TREACHERY_H) ||
                    unit->HasAura(SPELL_TREACHEROUS_AURA) ||
                    unit->HasAura(SPELL_TREACHEROUS_AURA_EFFECT));
}

Player* Ramparts::FindNearestOtherGroupMember(Player* bot, float maxDistance)
{
    if (!bot || !bot->GetGroup())
        return nullptr;

    Player* nearest = nullptr;
    float nearestDistance = maxDistance;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || member == bot || !member->IsAlive() || member->GetMapId() != bot->GetMapId())
            continue;

        float const distance = bot->GetDistance(member, false);
        if (distance < nearestDistance)
        {
            nearestDistance = distance;
            nearest = member;
        }
    }
    return nearest;
}

Player* Ramparts::FindNearestBaneCarrier(Player* bot, float maxDistance)
{
    if (!bot || !bot->GetGroup())
        return nullptr;

    Player* nearest = nullptr;
    float nearestDistance = maxDistance;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || member == bot || !member->IsAlive() || member->GetMapId() != bot->GetMapId() ||
            !HasBaneOfTreachery(member))
            continue;

        float const distance = bot->GetDistance(member, false);
        if (distance < nearestDistance)
        {
            nearestDistance = distance;
            nearest = member;
        }
    }
    return nearest;
}
