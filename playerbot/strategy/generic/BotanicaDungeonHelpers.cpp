#include "playerbot/playerbot.h"
#include "BotanicaDungeonHelpers.h"
#include "playerbot/strategy/values/PossibleTargetsValue.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

Unit* Botanica::FindThorngrin(PlayerbotAI* ai, float range)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_BOTANICA)
        return nullptr;

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_THORNGRIN_THE_TENDER, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
    Cell::VisitAllObjects(bot, searcher, range);
    for (Unit* unit : creatures)
        if (unit && unit->IsAlive())
            return unit;
    return nullptr;
}

bool Botanica::IsCastingHellfire(Unit* thorngrin)
{
    if (!thorngrin)
        return false;

    auto isHellfire = [](Spell* spell)
    {
        if (!spell || !spell->m_spellInfo)
            return false;
        uint32 const id = spell->m_spellInfo->Id;
        return id == SPELL_HELLFIRE_NORMAL || id == SPELL_HELLFIRE_HEROIC ||
            id == SPELL_HELLFIRE_HEROIC_DAMAGE;
    };

    return isHellfire(thorngrin->GetCurrentSpell(CURRENT_GENERIC_SPELL)) ||
        isHellfire(thorngrin->GetCurrentSpell(CURRENT_CHANNELED_SPELL)) ||
        thorngrin->HasAura(SPELL_HELLFIRE_NORMAL) ||
        thorngrin->HasAura(SPELL_HELLFIRE_HEROIC) ||
        thorngrin->HasAura(SPELL_HELLFIRE_HEROIC_DAMAGE);
}

Unit* Botanica::FindWarpSplinter(PlayerbotAI* ai, float range)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_BOTANICA)
        return nullptr;

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_WARP_SPLINTER, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
    Cell::VisitAllObjects(bot, searcher, range);
    for (Unit* unit : creatures)
        if (unit && unit->IsAlive())
            return unit;
    return nullptr;
}

Unit* Botanica::FindTreant(PlayerbotAI* ai, float range)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_BOTANICA)
        return nullptr;

    std::list<Unit*> treants;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_WARP_SPLINTER_TREANT, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(treants, check);
    Cell::VisitAllObjects(bot, searcher, range);

    Unit* nearest = nullptr;
    float nearestDistance = range;
    for (Unit* unit : treants)
    {
        if (!unit || !unit->IsAlive())
            continue;

        Creature* treant = dynamic_cast<Creature*>(unit);
        if (treant && (treant->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE) ||
            !PossibleTargetsValue::IsValid(treant, bot)))
        {
            continue;
        }

        const float distance = bot->GetDistance(unit);
        if (!nearest || distance < nearestDistance)
        {
            nearest = unit;
            nearestDistance = distance;
        }
    }

    return nearest;
}

bool Botanica::IsHealerOrRanged(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot)
        return false;
    return (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot)) && !PlayerbotAI::IsTank(bot);
}

bool Botanica::IsDps(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot)
        return false;
    return !PlayerbotAI::IsTank(bot) && !PlayerbotAI::IsHeal(bot);
}
