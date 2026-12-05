#include "playerbot/playerbot.h"
#include "SteamvaultDungeonHelpers.h"
#include "playerbot/strategy/values/PossibleTargetsValue.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Entities/DynamicObject.h"
#include "playerbot/AiFactory.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"

using namespace ai;

bool Steamvault::IsSteamriggerRangedCaster(PlayerbotAI* ai, Player* player)
{
    if (!player || ai->IsTank(player) || ai->IsHeal(player))
        return false;
    switch (player->getClass())
    {
        case CLASS_MAGE:
        case CLASS_WARLOCK:
            return true;
        case CLASS_SHAMAN:
        case CLASS_DRUID:
            // Real-player IsRanged does not distinguish Enhancement from
            // Elemental; use the talent tab for players without a bot AI.
            return player->GetPlayerbotAI() ? ai->IsRanged(player) : AiFactory::GetPlayerSpecTab(player) == 0;
        case CLASS_PRIEST:
            return ai->IsRanged(player);
        default:
            return false;
    }
}

bool Steamvault::IsSteamriggerMechanicThreatExempt(PlayerbotAI* ai, Unit* target)
{
    if (!ai || !target || !target->IsInWorld() || !target->IsAlive() ||
        target->GetEntry() != NPC_STEAMRIGGER_MECHANIC ||
        ai->GetBot()->GetMapId() != MAP_STEAMVAULT || target->GetMap() != ai->GetBot()->GetMap() ||
        !ai->HasStrategy("mekgineer steamrigger", BotState::BOT_STATE_COMBAT))
        return false;
    Unit* boss = FindCreature(ai, NPC_MEKGINEER_STEAMRIGGER);
    return boss && boss->IsInCombat();
}

Unit* Steamvault::GetSteamriggerFocusTarget(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_STEAMVAULT || ai->IsHeal(bot))
        return nullptr;
    Unit* boss = FindCreature(ai, NPC_MEKGINEER_STEAMRIGGER);
    if (!boss || !boss->IsInCombat() || !PossibleTargetsValue::IsValid(boss, bot))
        return nullptr;
    if (IsSteamriggerRangedCaster(ai, bot))
        return boss;

    AiObjectContext* context = ai->GetAiObjectContext();
    Unit* current = AI_VALUE(Unit*, "current target");
    if (ai->IsTank(bot))
    {
        float const tankThreat = sServerFacade.GetThreatManager(boss).getThreat(bot);
        // Recover initial/lost aggro. A different tank holding the boss is safe.
        Unit* victim = boss->GetVictim();
        if (tankThreat <= 0.0f || (victim && victim != bot &&
            (victim->GetTypeId() != TYPEID_PLAYER || !ai->IsTank(static_cast<Player*>(victim)))))
            return boss;

        float const threshold = current == boss ? 0.60f : 0.80f;
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || !member->IsInWorld() || !member->IsAlive() ||
                    member->GetMap() != bot->GetMap() || !IsSteamriggerRangedCaster(ai, member))
                    continue;
                float casterThreat = sServerFacade.GetThreatManager(boss).getThreat(member);
                if (Pet* pet = member->GetPet())
                    casterThreat = std::max(casterThreat, sServerFacade.GetThreatManager(boss).getThreat(pet));
                if (casterThreat >= tankThreat * threshold)
                    return boss;
            }
        }
    }

    // Keep a valid assigned add; otherwise select the closest attackable add.
    // Keep existing attack/CC restrictions; movement owns path and LoS checks.
    auto validMechanic = [bot](Unit* unit)
    {
        return unit && unit->IsInWorld() && unit->IsAlive() && unit->GetMap() == bot->GetMap() &&
            unit->GetEntry() == NPC_STEAMRIGGER_MECHANIC &&
            PossibleTargetsValue::IsValid(unit, bot) &&
            PossibleAttackTargetsValue::IsPossibleTarget(unit, bot, sPlayerbotAIConfig.sightDistance, false) &&
            !PossibleAttackTargetsValue::HasBreakableCC(unit, bot) &&
            !PossibleAttackTargetsValue::HasUnBreakableCC(unit, bot);
    };
    if (validMechanic(current))
        return current;
    std::list<Unit*> mechanics;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_STEAMRIGGER_MECHANIC, sPlayerbotAIConfig.sightDistance);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(mechanics, check);
    Cell::VisitAllObjects(bot, searcher, sPlayerbotAIConfig.sightDistance);
    Unit* nearest = nullptr;
    float distance = sPlayerbotAIConfig.sightDistance;
    for (Unit* unit : mechanics)
    {
        if (validMechanic(unit) && bot->GetDistance(unit) <= distance)
        {
            nearest = unit;
            distance = bot->GetDistance(unit);
        }
    }
    return nearest ? nearest : boss;
}

Unit* Steamvault::FindCreature(PlayerbotAI* ai, uint32 entry, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_STEAMVAULT)
        return nullptr;

    const std::list<ObjectGuid> attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    for (const ObjectGuid& guid : attackers)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && unit->GetEntry() == entry && bot->IsWithinDistInMap(unit, range))
            return unit;
    }

    const std::list<ObjectGuid> possibleTargets =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    for (const ObjectGuid& guid : possibleTargets)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && unit->GetEntry() == entry && bot->IsWithinDistInMap(unit, range))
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

Creature* Steamvault::FindActiveDistiller(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_STEAMVAULT)
        return nullptr;

    std::list<Unit*> distillers;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, NPC_NAGA_DISTILLER, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(distillers, check);
    Cell::VisitAllObjects(bot, searcher, range);

    Creature* nearest = nullptr;
    float nearestDistance = range;
    for (Unit* unit : distillers)
    {
        Creature* distiller = dynamic_cast<Creature*>(unit);
        if (!distiller || !distiller->IsAlive() ||
            distiller->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE) ||
            !PossibleTargetsValue::IsValid(distiller, bot))
        {
            continue;
        }

        const float distance = bot->GetDistance(distiller);
        if (!nearest || distance < nearestDistance)
        {
            nearest = distiller;
            nearestDistance = distance;
        }
    }

    return nearest;
}

namespace
{
    class DynamicObjectOfSpellInRangeCheck
    {
    public:
        DynamicObjectOfSpellInRangeCheck(WorldObject const* obj, uint32 spellId, float range)
            : i_obj(obj), i_spellId(spellId), i_range(range) {}
        WorldObject const& GetFocusObject() const { return *i_obj; }
        bool operator()(DynamicObject* u)
        {
            return u && u->GetSpellId() == i_spellId && i_obj->IsWithinDistInMap(u, i_range);
        }
    private:
        WorldObject const* i_obj;
        uint32 i_spellId;
        float i_range;
    };
}

DynamicObject* Steamvault::FindLightningCloud(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_STEAMVAULT)
        return nullptr;

    std::list<DynamicObject*> clouds;
    DynamicObjectOfSpellInRangeCheck check(bot, SPELL_THESPIA_LIGHTNING_CLOUD, 100.0f);
    MaNGOS::DynamicObjectListSearcher<DynamicObjectOfSpellInRangeCheck> searcher(clouds, check);
    Cell::VisitAllObjects(bot, searcher, 100.0f);

    DynamicObject* nearest = nullptr;
    float nearestDistance = 100.0f;
    for (DynamicObject* cloud : clouds)
    {
        if (!cloud)
            continue;

        float const distance = bot->GetDistance(cloud);
        if (!nearest || distance < nearestDistance)
        {
            nearest = cloud;
            nearestDistance = distance;
        }
    }

    return nearest;
}

bool Steamvault::IsKalithreshReflecting(PlayerbotAI* ai)
{
    Unit* kalithresh = FindCreature(ai, NPC_WARLORD_KALITHRESH);
    return kalithresh && kalithresh->HasAura(SPELL_KALITHRESH_REFLECTION);
}
