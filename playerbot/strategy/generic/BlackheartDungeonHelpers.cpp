#include "playerbot/playerbot.h"
#include "BlackheartDungeonHelpers.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

namespace
{
    // Boss-specific, per-bot record of unequipped weapons. Keyed by bot guid so
    // it survives the charm (during which bot AI does not run) and is cleaned
    // up when the weapon is put back on.
    std::map<uint64, std::map<uint8, ObjectGuid>>& RemovedWeaponStore()
    {
        static std::map<uint64, std::map<uint8, ObjectGuid>> store;
        return store;
    }
}

Unit* Blackheart::FindBoss(PlayerbotAI* ai, float range)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_SHADOW_LABYRINTH)
        return nullptr;

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_BLACKHEART_THE_INCITER, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
    Cell::VisitAllObjects(bot, searcher, range);
    for (Unit* unit : creatures)
        if (unit && unit->IsAlive())
            return unit;
    return nullptr;
}

bool Blackheart::IsInciteChaosActive(Unit* blackheart)
{
    if (!blackheart)
        return false;

    if (Spell* spell = blackheart->GetCurrentSpell(CURRENT_GENERIC_SPELL))
        if (spell->m_spellInfo->Id == SPELL_INCITE_CHAOS)
            return true;

    // The cast itself roots/stuns Blackheart; the aura marks the full scripted
    // incite window (~19s), including the charm applied to group members.
    return blackheart->HasAura(SPELL_INCITE_CHAOS);
}

bool Blackheart::IsMeleeClass(Player* bot)
{
    if (!bot)
        return false;

    switch (bot->getClass())
    {
        case CLASS_WARRIOR:
        case CLASS_ROGUE:
        case CLASS_PALADIN:
        case CLASS_SHAMAN:
        case CLASS_DRUID:
            return true;
        default:
            return false;
    }
}

void Blackheart::StoreRemovedWeapon(Player* bot, uint8 slot, ObjectGuid itemGuid)
{
    if (!bot)
        return;
    RemovedWeaponStore()[bot->GetObjectGuid()][slot] = itemGuid;
}

bool Blackheart::HasRemovedWeapons(Player* bot)
{
    if (!bot)
        return false;
    auto itr = RemovedWeaponStore().find(bot->GetObjectGuid());
    return itr != RemovedWeaponStore().end() && !itr->second.empty();
}

bool Blackheart::PeekRemovedWeapon(Player* bot, uint8 slot, ObjectGuid& itemGuid)
{
    itemGuid = ObjectGuid();
    if (!bot)
        return false;

    auto& store = RemovedWeaponStore();
    auto itr = store.find(bot->GetObjectGuid());
    if (itr == store.end())
        return false;

    auto slotItr = itr->second.find(slot);
    if (slotItr == itr->second.end())
        return false;

    itemGuid = slotItr->second;
    return true;
}

void Blackheart::EraseRemovedWeapon(Player* bot, uint8 slot)
{
    if (!bot)
        return;

    auto& store = RemovedWeaponStore();
    auto itr = store.find(bot->GetObjectGuid());
    if (itr == store.end())
        return;

    itr->second.erase(slot);
    if (itr->second.empty())
        store.erase(itr);
}

bool Blackheart::TakeRemovedWeapon(Player* bot, uint8 slot, ObjectGuid& itemGuid)
{
    if (!PeekRemovedWeapon(bot, slot, itemGuid))
        return false;
    EraseRemovedWeapon(bot, slot);
    return true;
}
