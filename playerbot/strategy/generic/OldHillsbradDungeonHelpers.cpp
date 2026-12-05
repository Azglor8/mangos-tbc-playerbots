#include "playerbot/playerbot.h"
#include "OldHillsbradDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include <iomanip>
#include <map>
#include "playerbot/strategy/values/PossibleTargetsValue.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "playerbot/ServerFacade.h"
#include "Entities/DynamicObject.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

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

    bool IsSkarlocEntry(Unit* unit)
    {
        if (!unit)
            return false;
        uint32 const entry = unit->GetEntry();
        return entry == OldHillsbrad::NPC_CAPTAIN_SKARLOC ||
               entry == OldHillsbrad::NPC_CAPTAIN_SKARLOC_HEROIC;
    }
}

Unit* OldHillsbrad::FindSkarloc(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_OLD_HILLSBRAD)
        return nullptr;

    const std::list<ObjectGuid> attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    for (const ObjectGuid& guid : attackers)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && IsSkarlocEntry(unit) && bot->IsWithinDistInMap(unit, range))
            return unit;
    }

    const std::list<ObjectGuid> possibleTargets =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    for (const ObjectGuid& guid : possibleTargets)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && IsSkarlocEntry(unit) && bot->IsWithinDistInMap(unit, range))
            return unit;
    }

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck checkNormal(bot, NPC_CAPTAIN_SKARLOC, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherNormal(creatures, checkNormal);
    Cell::VisitAllObjects(bot, searcherNormal, range);
    MaNGOS::AllCreaturesOfEntryInRangeCheck checkHeroic(bot, NPC_CAPTAIN_SKARLOC_HEROIC, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherHeroic(creatures, checkHeroic);
    Cell::VisitAllObjects(bot, searcherHeroic, range);
    for (Unit* unit : creatures)
        if (unit && unit->IsAlive())
            return unit;
    return nullptr;
}

DynamicObject* OldHillsbrad::FindConsecration(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_OLD_HILLSBRAD)
        return nullptr;

    std::list<DynamicObject*> fields;
    DynamicObjectOfSpellInRangeCheck check(bot, SPELL_SKARLOC_CONSECRATION, range);
    MaNGOS::DynamicObjectListSearcher<DynamicObjectOfSpellInRangeCheck> searcher(fields, check);
    Cell::VisitAllObjects(bot, searcher, range);

    DynamicObject* nearest = nullptr;
    float nearestDistance = range;
    for (DynamicObject* field : fields)
    {
        if (!field)
            continue;
        float const distance = sServerFacade.GetDistance2d(bot, field);
        if (!nearest || distance < nearestDistance)
        {
            nearest = field;
            nearestDistance = distance;
        }
    }
    return nearest;
}

bool OldHillsbrad::IsCastingConsecration(Unit* skarloc)
{
    if (!skarloc)
        return false;

    auto isConsecration = [](Spell* spell)
    {
        return spell && spell->m_spellInfo && spell->m_spellInfo->Id == SPELL_SKARLOC_CONSECRATION;
    };

    return isConsecration(skarloc->GetCurrentSpell(CURRENT_GENERIC_SPELL)) ||
           isConsecration(skarloc->GetCurrentSpell(CURRENT_CHANNELED_SPELL));
}

bool OldHillsbrad::IsInConsecrationDanger(PlayerbotAI* ai, Unit* skarloc)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || bot->GetMapId() != MAP_OLD_HILLSBRAD)
        return false;

    // Persistent ground field: authoritative origin while active.
    if (DynamicObject* field = FindConsecration(ai))
    {
        if (sServerFacade.GetDistance2d(bot, field) < CONSECRATION_DANGER_DISTANCE)
            return true;
    }

    // Cast footprint: covers the instant between cast start and field spawn.
    if (skarloc && IsCastingConsecration(skarloc) &&
        sServerFacade.GetDistance2d(bot, skarloc) < CONSECRATION_DANGER_DISTANCE)
        return true;

    return false;
}

Unit* OldHillsbrad::FindSkarlocFocusTarget(PlayerbotAI* ai)
{
    Unit* boss = FindSkarloc(ai);
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !boss || !boss->IsInCombat() || !bot->GetGroup())
        return nullptr;
    // Rescue is a tank-only override; DPS retain the shared add kill order.
    if (ai->IsTank(bot))
        if (Unit* attacker = FindHealerAttacker(ai))
            return attacker;
    Unit* best = nullptr;
    int bestPriority = 0;
    for (uint32 entry : {17833u, 20530u, 17860u, 20529u})
    {
        std::list<Unit*> units;
        MaNGOS::AllCreaturesOfEntryInRangeCheck check(boss, entry, 50.0f);
        MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(units, check);
        Cell::VisitAllObjects(boss, searcher, 50.0f);
        for (Unit* unit : units)
        {
            if (!unit || !unit->IsAlive() || !unit->IsInCombat() ||
                !PossibleAttackTargetsValue::IsPossibleTarget(unit, bot, 100.0f, true) || !unit->GetVictim())
                continue;
            Unit* victim = unit->GetVictim();
            Player* player = dynamic_cast<Player*>(victim);
            bool const escortVictim = victim->GetEntry() == 17876 || victim->GetEntry() == 20548;
            if (!escortVictim && (!player || player->GetGroup() != bot->GetGroup()))
                continue;
            if (PossibleAttackTargetsValue::HasBreakableCC(unit, bot) ||
                PossibleAttackTargetsValue::HasUnBreakableCC(unit, bot))
                continue;
            int const priority = (entry == 17833 || entry == 20530) ? 2 : 1;
            // Same ordering for every bot: Warden, then Veteran; no distance-dependent split.
            if (!best || priority > bestPriority ||
                (priority == bestPriority && unit->GetObjectGuid() < best->GetObjectGuid()))
            {
                best = unit;
                bestPriority = priority;
            }
        }
    }
    return best ? best : boss;
}

Player* OldHillsbrad::FindEncounterTank(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->GetGroup())
        return nullptr;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (member && member->IsAlive() && bot->IsWithinDistInMap(member, SKARLOC_SEARCH_RANGE) && ai->IsTank(member))
            return member;
    }
    return nullptr;
}

Unit* OldHillsbrad::FindHealerAttacker(PlayerbotAI* ai)
{
    Unit* boss = FindSkarloc(ai);
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !boss || !boss->IsInCombat() || !bot->GetGroup())
        return nullptr;
    auto attacksParty = [ai, bot](Unit* enemy, bool healerOnly)
    {
        if (!enemy || !enemy->IsAlive() || !enemy->IsInCombat())
            return false;
        Player* victim = dynamic_cast<Player*>(enemy->GetVictim());
        if (!victim || !victim->IsAlive() || victim->GetGroup() != bot->GetGroup())
            return false;
        if (healerOnly)
            return ai->IsHeal(victim);
        return !ai->IsTank(victim);
    };

    auto const targets = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get();

    // Priority 1: Rescue healers under attack
    if (attacksParty(boss, true))
        return boss;
    for (ObjectGuid const& guid : targets)
    {
        Unit* enemy = ai->GetUnit(guid);
        if (attacksParty(enemy, true) && !sServerFacade.IsFriendlyTo(bot, enemy) &&
            !PossibleAttackTargetsValue::HasBreakableCC(enemy, bot) &&
            !PossibleAttackTargetsValue::HasUnBreakableCC(enemy, bot))
            return enemy;
    }

    // Priority 2: Rescue other non-tank party members (DPS or player) under attack
    if (attacksParty(boss, false))
        return boss;
    for (ObjectGuid const& guid : targets)
    {
        Unit* enemy = ai->GetUnit(guid);
        if (attacksParty(enemy, false) && !sServerFacade.IsFriendlyTo(bot, enemy) &&
            !PossibleAttackTargetsValue::HasBreakableCC(enemy, bot) &&
            !PossibleAttackTargetsValue::HasUnBreakableCC(enemy, bot))
            return enemy;
    }

    return nullptr;
}

bool OldHillsbrad::ShouldHoldDps(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || bot->GetMapId() != MAP_OLD_HILLSBRAD || ai->IsTank(bot) || ai->IsHeal(bot))
        return false;
    Unit* boss = FindSkarloc(ai);
    Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    Player* tank = FindEncounterTank(ai);
    if (!boss || !boss->IsInCombat() || !target || !target->IsAlive() || !tank)
        return false;
    Unit* focus = FindSkarlocFocusTarget(ai);
    if (target == boss && focus && focus != boss)
        return true;
    if (target != focus)
        return false;

    struct Hold { ObjectGuid target; bool active = false; uint32 started = 0; uint32 released = 0; };
    static std::map<uint32, Hold> holds;
    Hold& hold = holds[bot->GetGUIDLow()];
    if (hold.target != target->GetObjectGuid())
    {
        hold = Hold();
        hold.target = target->GetObjectGuid();
    }
    float const ours = target->getThreatManager().getThreat(bot);
    float const tankThreat = target->getThreatManager().getThreat(tank);
    bool const high = (tankThreat > 0.0f && ours >= tankThreat * 0.90f) || target->GetVictim() == bot;
    bool const recovered = target->GetVictim() != bot && (tankThreat <= 0.0f || ours < tankThreat * 0.75f);
    uint32 const now = WorldTimer::getMSTime();
    if (hold.active && (recovered || now - hold.started >= 2500))
    {
        hold.active = false;
        hold.released = now;
    }
    else if (!hold.active && high && (!hold.released || now - hold.released >= 1500))
    {
        hold.active = true;
        hold.started = now;
    }
    return hold.active;
}

bool OldHillsbrad::IsConsecrationPositionUnsafe(PlayerbotAI* ai, float x, float y)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_OLD_HILLSBRAD)
        return false;
    std::list<DynamicObject*> fields;
    DynamicObjectOfSpellInRangeCheck check(bot, SPELL_SKARLOC_CONSECRATION, CONSECRATION_SEARCH_RANGE);
    MaNGOS::DynamicObjectListSearcher<DynamicObjectOfSpellInRangeCheck> searcher(fields, check);
    Cell::VisitAllObjects(bot, searcher, CONSECRATION_SEARCH_RANGE);
    for (DynamicObject* field : fields)
        if (field && hypot(x - field->GetPositionX(), y - field->GetPositionY()) < CONSECRATION_DANGER_DISTANCE)
            return true;
    Unit* boss = FindSkarloc(ai);
    return boss && IsCastingConsecration(boss) &&
        hypot(x - boss->GetPositionX(), y - boss->GetPositionY()) < CONSECRATION_DANGER_DISTANCE;
}

std::string OldHillsbrad::SkarlocTaunt(Player* bot)
{
    if (!bot)
        return "";
    switch (bot->getClass())
    {
        case CLASS_DRUID: return "growl";
        case CLASS_WARRIOR: return "taunt";
        case CLASS_PALADIN: return "righteous defense";
        default: return "";
    }
}

std::string OldHillsbrad::SkarlocDispelSpell(Player* bot)
{
    if (!bot)
        return "";
    switch (bot->getClass())
    {
        case CLASS_PRIEST: return "dispel magic";
        case CLASS_PALADIN: return "cleanse";
        default: return "";
    }
}

Unit* OldHillsbrad::FindHammerOfJusticeTarget(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->GetGroup())
        return nullptr;

    std::string const dispel = SkarlocDispelSpell(bot);
    if (dispel.empty())
        return nullptr;

    Unit* bestTarget = nullptr;
    int bestScore = 0;

    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || !member->IsAlive() || !member->IsInWorld() || member->GetMapId() != MAP_OLD_HILLSBRAD)
            continue;

        bool const hasHoJ = member->HasAura(SPELL_SKARLOC_HAMMER_OF_JUSTICE);
        bool const isStunnedMagic = (member->IsStunned() || member->HasAuraType(SPELL_AURA_MOD_STUN)) &&
                                     ai->HasAuraToDispel(member, DISPEL_MAGIC);
        if (!hasHoJ && !isStunnedMagic)
            continue;

        if (!ai->CanCastSpell(dispel, member, EFFECT_MASK_ALL))
            continue;

        int score = 1;
        // Priority 1: In Consecration danger (highest urgency - sitting in fire)
        if (IsConsecrationPositionUnsafe(ai, member->GetPositionX(), member->GetPositionY()) ||
            member->HasAura(SPELL_SKARLOC_CONSECRATION))
            score += 10;
        // Priority 2: Is the tank (tank needs to reposition and hold aggro)
        if (ai->IsTank(member))
            score += 5;

        if (score > bestScore)
        {
            bestScore = score;
            bestTarget = member;
        }
    }

    return bestTarget;
}

void OldHillsbrad::TraceMovementGate(PlayerbotAI* ai, std::string const& action, Unit* target,
    char const* phase, char const* reason, float range, float chaseDistance)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->GetMapId() != MAP_OLD_HILLSBRAD || !GroupBotTrace::IsEnabledFor(ai) ||
        !ai->HasStrategy("skarloc", BotState::BOT_STATE_COMBAT))
        return;
    std::string const gate = "skarloc_move|" + action + "|" + phase + "|" + reason;
    std::string const key = std::to_string(bot->GetGUIDLow()) + "|" + gate;
    static std::map<std::string, uint32> lastSample;
    uint32 const now = WorldTimer::getMSTime();
    auto const previous = lastSample.find(key);
    if (previous != lastSample.end() && now - previous->second < 1000)
        return;
    lastSample[key] = now;
    DynamicObject* field = FindConsecration(ai);
    std::ostringstream trace;
    trace << std::fixed << std::setprecision(1)
          << "reason=" << reason << ";phase=" << phase << ";action=" << action
          << ";target_guid=" << (target ? target->GetObjectGuid().GetRawValue() : 0)
          << ";target_entry=" << (target ? target->GetEntry() : 0)
          << ";distance=" << (target ? sServerFacade.GetDistance2d(bot, target) : -1.0f)
          << ";los=" << (target && bot->IsWithinLOSInMap(target, true) ? 1 : 0)
          << ";range=" << range << ";chase_distance=" << chaseDistance
          << ";moving=" << (bot->IsStopped() ? 0 : 1)
          << ";motion=" << bot->GetMotionMaster()->GetCurrentMovementGeneratorType()
          << ";bot_x=" << bot->GetPositionX() << ";bot_y=" << bot->GetPositionY() << ";bot_z=" << bot->GetPositionZ()
          << ";target_x=" << (target ? target->GetPositionX() : 0.0f)
          << ";target_y=" << (target ? target->GetPositionY() : 0.0f)
          << ";target_z=" << (target ? target->GetPositionZ() : 0.0f)
          << ";victim_guid=" << (target && target->GetVictim() ? target->GetVictim()->GetObjectGuid().GetRawValue() : 0)
          << ";field_present=" << (field ? 1 : 0)
          << ";field_distance=" << (field ? sServerFacade.GetDistance2d(bot, field) : -1.0f)
          << ";field_x=" << (field ? field->GetPositionX() : 0.0f)
          << ";field_y=" << (field ? field->GetPositionY() : 0.0f)
          << ";field_z=" << (field ? field->GetPositionZ() : 0.0f);
    GroupBotTrace::LogCcGate(ai, gate, trace.str());
}
