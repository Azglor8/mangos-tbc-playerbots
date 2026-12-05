#include "playerbot/playerbot.h"
#include "ArcatrazDungeonHelpers.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

namespace
{
    Unit* FindNearestCreatureByEntry(Player* bot, uint32 entry, float range)
    {
        if (!bot || !bot->IsInWorld())
            return nullptr;

        std::list<Unit*> creatures;
        MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, range);
        MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
        Cell::VisitAllObjects(bot, searcher, range);

        Unit* nearest = nullptr;
        float nearestDistance = range;
        for (Unit* unit : creatures)
        {
            if (!unit || !unit->IsAlive())
                continue;

            float const distance = bot->GetDistance(unit);
            if (!nearest || distance < nearestDistance)
            {
                nearest = unit;
                nearestDistance = distance;
            }
        }

        return nearest;
    }
}

Unit* Arcatraz::FindZereketh(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_ARCATRAZ)
        return nullptr;

    return FindNearestCreatureByEntry(bot, NPC_ZEREKETH_THE_UNBOUND, range);
}

Unit* Arcatraz::FindNearestUnboundVoidZone(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_ARCATRAZ)
        return nullptr;

    return FindNearestCreatureByEntry(bot, NPC_UNBOUND_VOID_ZONE, range);
}

Unit* Arcatraz::FindSoccothrates(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_ARCATRAZ)
        return nullptr;

    return FindNearestCreatureByEntry(bot, NPC_WRATH_SCRYER_SOCCOTHRATES, range);
}

Unit* Arcatraz::FindNearestSoccothratesFelfire(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_ARCATRAZ)
        return nullptr;

    return FindNearestCreatureByEntry(bot, NPC_WRATH_SCRYER_FELFIRE, range);
}

Unit* Arcatraz::FindGargantuanAbyssal(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_ARCATRAZ)
        return nullptr;

    return FindNearestCreatureByEntry(bot, NPC_GARGANTUAN_ABYSSAL, range);
}

bool Arcatraz::IsGargantuanMeteorCasting(Unit* abyssal)
{
    if (!abyssal)
        return false;

    Spell* spell = abyssal->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    return spell && spell->m_spellInfo && spell->m_spellInfo->Id == SPELL_GARGANTUAN_ABYSSAL_METEOR;
}

Player* Arcatraz::FindGargantuanMeteorStackAnchor(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!bot || !group)
        return bot;

    // The tank is deliberately the deterministic anchor: it is already at
    // the Abyssal and every group member can converge on one known position
    // during Meteor's three-second cast.  The movement is limited to the cast
    // window so ranged players return to their normal Fire Shield-safe range.
    for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
    {
        Player* member = reference->getSource();
        if (member && member->IsAlive() && member->IsInMap(bot) && PlayerbotAI::IsTank(member))
            return member;
    }

    return bot;
}

bool Arcatraz::IsRangedOrHealer(PlayerbotAI* ai, Player* player)
{
    if (!ai || !player || PlayerbotAI::IsTank(player))
        return false;

    return PlayerbotAI::IsHeal(player) || ai->IsRanged(player);
}

Player* Arcatraz::FindNearestRangedOrHealerGroupMember(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!bot || !group || !IsRangedOrHealer(ai, bot))
        return nullptr;

    Player* nearest = nullptr;
    float nearestDistance = range;
    for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
    {
        Player* member = reference->getSource();
        if (!member || member == bot || !member->IsAlive() || !member->IsInMap(bot) ||
            !IsRangedOrHealer(ai, member))
        {
            continue;
        }

        float const distance = bot->GetDistance(member);
        if (distance < nearestDistance)
        {
            nearest = member;
            nearestDistance = distance;
        }
    }

    return nearest;
}

Unit* Arcatraz::FindNearestDestroyedSentinel(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_ARCATRAZ)
        return nullptr;

    // The Destroyed Sentinel is NOT_ATTACKABLE + NOT_SELECTABLE but is still a
    // real grid creature, so the standard entry search finds it.  It survives
    // after the Arcatraz Sentinel dies and keeps emitting Energy Discharge.
    return FindNearestCreatureByEntry(bot, NPC_DESTROYED_SENTINEL, range);
}
