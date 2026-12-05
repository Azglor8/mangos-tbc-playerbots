#include "playerbot/playerbot.h"
#include "MurmurDungeonHelpers.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

Unit* Murmur::FindBoss(PlayerbotAI* ai, float range)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_SHADOW_LABYRINTH)
        return nullptr;

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_MURMUR, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
    Cell::VisitAllObjects(bot, searcher, range);
    for (Unit* unit : creatures)
        if (unit && unit->IsAlive())
            return unit;
    return nullptr;
}

bool Murmur::IsCastingSonicBoom(Unit* murmur)
{
    if (!murmur)
        return false;
    Spell* spell = murmur->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    return spell && (spell->m_spellInfo->Id == SPELL_SONIC_BOOM ||
        spell->m_spellInfo->Id == SPELL_SONIC_BOOM_H);
}

Player* Murmur::FindTouchCarrier(Player* bot)
{
    if (!bot || !bot->GetGroup())
        return nullptr;

    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (member && member->IsAlive() && member->GetMapId() == bot->GetMapId() &&
            (member->HasAura(SPELL_MURMURS_TOUCH) || member->HasAura(SPELL_MURMURS_TOUCH_H)))
            return member;
    }
    return nullptr;
}
