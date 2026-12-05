#include "playerbot/playerbot.h"
#include "playerbot/ServerFacade.h"
#include "MogorDungeonHelpers.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

Unit* Mogor::FindCreature(PlayerbotAI* ai, uint32 entry, float range)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld())
        return nullptr;

    const std::list<ObjectGuid> attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    for (const ObjectGuid& guid : attackers)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && unit->GetEntry() == entry)
            return unit;
    }

    const std::list<ObjectGuid> possibleTargets =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    for (const ObjectGuid& guid : possibleTargets)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && unit->GetEntry() == entry)
            return unit;
    }

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
    Cell::VisitAllObjects(bot, searcher, range);

    for (Unit* unit : creatures)
    {
        if (unit && unit->IsAlive())
            return unit;
    }

    return nullptr;
}

Unit* Mogor::GetChainLightningTarget(Unit* mogor)
{
    if (!mogor)
        return nullptr;

    // Chain Lightning is a generic (non-channeled) cast, so inspect the generic spell slot.
    // Return the spell's primary cast target (not proximity) so only the targeted bot reacts.
    if (Spell* spell = mogor->GetCurrentSpell(CURRENT_GENERIC_SPELL))
    {
        if (spell->m_spellInfo->Id == SPELL_MOGOR_CHAIN_LIGHTNING)
            return spell->m_targets.getUnitTarget();
    }

    return nullptr;
}

float Mogor::GetDistanceToChainTarget(Player* bot, Unit* chainTarget)
{
    if (!bot || !chainTarget || !bot->IsInWorld() || !chainTarget->IsInWorld() ||
        bot->GetMapId() != chainTarget->GetMapId())
        return -1.0f;

    return sServerFacade.GetDistance2d(bot, chainTarget);
}
