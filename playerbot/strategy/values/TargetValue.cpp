
#include "playerbot/playerbot.h"
#include "TargetValue.h"

#include "playerbot/ServerFacade.h"
#include "playerbot/GroupBotTrace.h"
#include "RtiTargetValue.h"
#include "PossibleAttackTargetsValue.h"
#include "AttackersValue.h"
#include "Entities/Unit.h"
#include "LastMovementValue.h"
#include "playerbot/strategy/values/Formations.h"
#include "playerbot/strategy/generic/OfftankStrategy.h"
#include "playerbot/strategy/generic/RaidTrashCcHelpers.h"
#include "Spells/Spell.h"
#include "Spells/SpellMgr.h"

using namespace ai;

Unit* ai::GetCommandedAttackTarget(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    Value<ObjectGuid>* order = ai->GetAiObjectContext()->GetValue<ObjectGuid>("commanded attack target");
    ObjectGuid const guid = order->Get();
    if (!guid)
        return nullptr;

    Unit* target = ai->GetUnit(guid);
    if (!target || !target->IsInWorld() || !target->IsAlive() || target->GetMap() != bot->GetMap())
    {
        GroupBotTrace::LogReason(ai, "commanded_target", "gone_dead_or_different_instance", target,
            "commanded_guid=" + std::to_string(guid.GetCounter()));
        order->Set(ObjectGuid());
        return nullptr;
    }

    // Temporary range/control restrictions suspend the order, not erase it.
    // Keep the normal attackability/free-movement and group CC safeguards.
    char const* blocked = !AttackersValue::IsValid(target, bot, bot, false) ? "attack_validation_failed" :
        (!bot->IsWithinDistInMap(target, sPlayerbotAIConfig.sightDistance, false) ? "outside_sight_range" :
            (IsGroupCcTarget(ai, target) ? "active_or_assigned_cc" : nullptr));
    if (blocked)
    {
        GroupBotTrace::LogReason(ai, "commanded_target", blocked, target);
        return nullptr;
    }

    GroupBotTrace::LogReason(ai, "commanded_target", "valid", target);

    return target;
}

uint32 ai::GetGroupEngagedHostileCount(PlayerbotAI* ai, uint32 stopAfter)
{
    if (!ai || !ai->GetBot())
        return 0;

    Player* observer = ai->GetBot();
    std::set<ObjectGuid> engaged;

    auto addHostile = [&](Unit* candidate)
    {
        if (!candidate || !candidate->IsInWorld() || !candidate->IsAlive() ||
            candidate->GetMapId() != observer->GetMapId() || !observer->CanAttack(candidate))
            return;

        engaged.insert(candidate->GetObjectGuid());
    };

    auto inspectMember = [&](Player* member)
    {
        if (!member || !member->IsInWorld() || !member->IsAlive() ||
            member->GetMapId() != observer->GetMapId())
            return;

        for (Unit* attacker : member->getAttackers())
            addHostile(attacker);

        addHostile(member->GetVictim());

        // The AI attackers value also contains group-combat targets which may
        // not currently have this particular member on their threat list.
        if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
        {
            std::list<ObjectGuid> const attackers =
                memberAi->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
            for (ObjectGuid const& guid : attackers)
                addHostile(memberAi->GetUnit(guid));

            // Attacker/threat sets can omit a boss while it is targeting a pet
            // or another controlled unit. An in-combat AI target is still
            // authoritative evidence that the group is fighting that unit.
            Unit* currentTarget =
                memberAi->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
            if (currentTarget && currentTarget->IsInCombat())
                addHostile(currentTarget);

            // Do not request the calculated "dps target" value here. DPS target
            // calculation applies group CC filtering, which calls this helper
            // again and recursively exhausts the map-update thread's stack.
            // Attackers, victim and the manually stored current target provide
            // non-recursive evidence of the member's active combat targets.
        }
    };

    if (Group* group = observer->GetGroup())
    {
        for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
        {
            inspectMember(reference->getSource());
            if (stopAfter && engaged.size() >= stopAfter)
                break;
        }
    }
    else
    {
        inspectMember(observer);
    }

    return static_cast<uint32>(engaged.size());
}

bool ai::IsOnlyGroupEngagedHostile(PlayerbotAI* ai, Unit* target)
{
    if (!ai || !ai->GetBot() || !target || !target->IsInWorld() || !target->IsAlive())
        return false;

    Player* observer = ai->GetBot();
    if (target->GetMapId() != observer->GetMapId() || !observer->CanAttack(target))
        return false;

    ObjectGuid const targetGuid = target->GetObjectGuid();
    bool targetEngaged = false;
    bool otherEngaged = false;

    auto inspectHostile = [&](Unit* candidate)
    {
        if (!candidate || !candidate->IsInWorld() || !candidate->IsAlive() ||
            candidate->GetMapId() != observer->GetMapId() || !observer->CanAttack(candidate))
            return;

        if (candidate->GetObjectGuid() == targetGuid)
            targetEngaged = true;
        else
            otherEngaged = true;
    };

    auto inspectMember = [&](Player* member)
    {
        if (!member || !member->IsInWorld() || !member->IsAlive() ||
            member->GetMapId() != observer->GetMapId())
            return;

        for (Unit* attacker : member->getAttackers())
            inspectHostile(attacker);

        inspectHostile(member->GetVictim());

        if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
        {
            std::list<ObjectGuid> const attackers =
                memberAi->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
            for (ObjectGuid const& guid : attackers)
                inspectHostile(memberAi->GetUnit(guid));

            // Before: only attacker lists and player victims contributed here.
            // A boss actively targeted by a bot could be missed while the boss
            // attacked a pet, making a separate CC add look like the sole foe.
            Unit* currentTarget =
                memberAi->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
            if (currentTarget && currentTarget->IsInCombat())
                inspectHostile(currentTarget);

            // A calculated "dps target" cannot be consumed by this helper:
            // DpsTargetValue -> IsGroupCcTarget -> IsOnlyGroupEngagedHostile
            // would immediately re-enter this block. Keep this scan limited to
            // raw combat relationships and the manual current-target value.
        }
    };

    if (Group* group = observer->GetGroup())
    {
        for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
            inspectMember(reference->getSource());
    }
    else
    {
        inspectMember(observer);
    }

    return targetEngaged && !otherEngaged;
}

Unit* TargetValue::FindTarget(FindTargetStrategy* strategy)
{
    std::list<ObjectGuid> attackers = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    for (std::list<ObjectGuid>::iterator i = attackers.begin(); i != attackers.end(); ++i)
    {
        Unit* unit = ai->GetUnit(*i);
        if (!unit)
            continue;

        ThreatManager &threatManager = sServerFacade.GetThreatManager(unit);
        strategy->CheckAttacker(unit, &threatManager);
    }

    return strategy->GetResult();
}

namespace
{
    constexpr uint32 SPELL_FREEZING_TRAP_EFFECT_ID = 14309;

    bool IsRealPlayerClassAbleToControl(Player const* player, Unit* target)
    {
        if (!player || !target)
            return false;
        if (!target->IsCreature())
            return true;

        CreatureInfo const* cinfo = static_cast<Creature const*>(target)->GetCreatureInfo();
        if (!cinfo)
            return false;

        auto immune = [&](Mechanics mech) -> bool
        {
            return (cinfo->MechanicImmuneMask & (1u << (uint32(mech) - 1))) != 0;
        };

        uint32 const ctype = cinfo->CreatureType;
        switch (player->getClass())
        {
            case CLASS_MAGE:
                return !immune(MECHANIC_POLYMORPH) &&
                    (ctype == CREATURE_TYPE_HUMANOID || ctype == CREATURE_TYPE_BEAST || ctype == CREATURE_TYPE_CRITTER);
            case CLASS_WARLOCK:
                if (!immune(MECHANIC_BANISH) && (ctype == CREATURE_TYPE_DEMON || ctype == CREATURE_TYPE_ELEMENTAL))
                    return true;
                return !immune(MECHANIC_FEAR);
            case CLASS_PRIEST:
                if (!immune(MECHANIC_SHACKLE) && ctype == CREATURE_TYPE_UNDEAD)
                    return true;
                return !immune(MECHANIC_CHARM) && ctype == CREATURE_TYPE_HUMANOID;
            case CLASS_DRUID:
                if (!immune(MECHANIC_SLEEP) && (ctype == CREATURE_TYPE_BEAST || ctype == CREATURE_TYPE_DRAGONKIN))
                    return true;
                return !immune(MECHANIC_ROOT) && player->GetTerrain() &&
                    player->GetTerrain()->IsOutdoors(player->GetPositionX(), player->GetPositionY(), player->GetPositionZ());
            case CLASS_HUNTER:
                if (!immune(MECHANIC_FREEZE))
                    return true;
                if (!immune(MECHANIC_FEAR) && ctype == CREATURE_TYPE_BEAST)
                    return true;
                return !immune(MECHANIC_SLEEP);
            case CLASS_ROGUE:
                if (!target->IsInCombat() && !immune(MECHANIC_SAPPED) && ctype == CREATURE_TYPE_HUMANOID)
                    return true;
                return !immune(MECHANIC_DISORIENTED);
            case CLASS_PALADIN:
                if (!immune(MECHANIC_KNOCKOUT))
                    return true;
                return !immune(MECHANIC_TURN) && ctype == CREATURE_TYPE_UNDEAD;
            default:
                return false;
        }
    }
}

bool ai::CanBotControlTarget(PlayerbotAI* controllerAi, Unit* target)
{
    if (!controllerAi || !target || !target->IsInWorld() || !target->IsAlive())
        return false;

    Player* bot = controllerAi->GetBot();
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || target->GetMap() != bot->GetMap() || !bot->CanAttack(target))
        return false;

    if (!target->IsCreature())
        return true;

    CreatureInfo const* cinfo = static_cast<Creature const*>(target)->GetCreatureInfo();
    static char const* const ccSpells[] = {
        "polymorph", "polymorph: turtle", "polymorph: pig",
        "fear", "banish", "shackle undead",
        "hibernate", "entangling roots", "freezing trap",
        "scare beast", "wyvern sting", "sap",
        "blind", "repentance", "turn undead"
    };

    AiObjectContext* ctx = controllerAi->GetAiObjectContext();
    for (char const* name : ccSpells)
    {
        if (std::strcmp(name, "sap") == 0 && target->IsInCombat())
            continue;

        uint32 const spellId = ctx->GetValue<uint32>("spell id", name)->Get();
        if (!spellId || !bot->HasSpell(spellId))
            continue;

        SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
        if (!spellInfo)
            continue;

        if (std::strcmp(name, "freezing trap") == 0)
        {
            if (cinfo && (cinfo->MechanicImmuneMask & (1u << (MECHANIC_FREEZE - 1))))
                continue;
            if (SpellEntry const* eff = sSpellTemplate.LookupEntry<SpellEntry>(SPELL_FREEZING_TRAP_EFFECT_ID))
            {
                if (target->IsImmuneToSpell(eff, false, (1 << MAX_EFFECT_INDEX) - 1, bot))
                    continue;
            }
            if (OfftankAllowsControlSpell(controllerAi, spellInfo, target))
                return true;
            continue;
        }

        if (!Spell::CheckTargetCreatureType(target, spellInfo))
            continue;

        if (spellInfo->HasAttribute(SPELL_ATTR_ONLY_OUTDOORS))
        {
            if (!bot->GetTerrain() || !bot->GetTerrain()->IsOutdoors(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))
                continue;
        }

        uint8 effectMask = 0;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spellInfo->Effect[i]) effectMask |= uint8(1 << i);
        if (target->IsImmuneToSpell(spellInfo, false, effectMask, bot))
            continue;

        bool anyEffectLandable = false;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (spellInfo->Effect[i] && !target->IsImmuneToSpellEffect(spellInfo, SpellEffectIndex(i), false))
            {
                anyEffectLandable = true;
                break;
            }
        }
        if (!anyEffectLandable)
            continue;

        if (OfftankAllowsControlSpell(controllerAi, spellInfo, target))
            return true;
    }

    return false;
}

bool ai::IsManualCcMarkControllable(PlayerbotAI* observerAi, Unit* target, int rtiIndex)
{
    if (!observerAi || !observerAi->GetBot() || !target || !target->IsInWorld() || !target->IsAlive())
        return false;
    if (!target->IsCreature())
        return true;

    Player* bot = observerAi->GetBot();
    Group* group = bot->GetGroup();
    if (!group)
        return false;

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || !member->IsInWorld() || !sServerFacade.IsAlive(member) || member->GetMap() != bot->GetMap())
            continue;

        if (PlayerbotAI* memberAi = member->GetPlayerbotAI(); memberAi && !memberAi->IsRealPlayer())
        {
            std::string const rti = memberAi->GetAiObjectContext()->GetValue<std::string>("rti cc")->Get();
            if (RtiTargetValue::GetRtiIndex(rti) == rtiIndex && CanBotControlTarget(memberAi, target))
                return true;
        }
        else if (rtiIndex == 4 && IsRealPlayerClassAbleToControl(member, target))
        {
            return true;
        }
    }

    return false;
}

bool ai::IsGroupCcTarget(PlayerbotAI* ai, Unit* attacker)
{
    // CC marks protect a pack while there is another valid enemy to fight.
    // Once only one living hostile remains, preserving that mark would leave
    // the whole group idle while the marked creature attacks a group member.
    if (!ai || !attacker)
        return false;

    // 2026-11-29: Skull overrides CC protection for tanks (explicit kill order).
    if (IsTankSkullCcOverride(ai, attacker))
    {
        if (PossibleAttackTargetsValue::HasBreakableCC(attacker, ai->GetBot()) ||
            PossibleAttackTargetsValue::HasUnBreakableCC(attacker, ai->GetBot()) ||
            RaidTrashCc::IsPoolCcTarget(ai, attacker))
            GroupBotTrace::LogReason(ai, "skull_cc_override", "tank_attacks_cc_skull", attacker);
        return false;
    }

    // Before: the per-bot final-hostile count ran before active aura
    // protection. A bot whose local attackers list contained only the sheeped
    // unit could therefore DoT it while another group member still reported
    // the CC as active.
    if (PossibleAttackTargetsValue::HasBreakableCC(attacker, ai->GetBot()) ||
        PossibleAttackTargetsValue::HasUnBreakableCC(attacker, ai->GetBot()))
        return true;

    // Before: only this bot's local attackers list decided whether the marked
    // target was the final hostile.
    // std::list<ObjectGuid> const attackers = ...;
    // uint32 livingHostiles = ...;
    // if (livingHostiles <= 1)
    // Before: a count of one did not prove that the marked target was the one
    // counted. If only the boss appeared in group attacker caches while the CC
    // target was transitioning out of Fear, protection was removed too early.
    // if (GetGroupEngagedHostileCount(ai) <= 1)
    if (IsOnlyGroupEngagedHostile(ai, attacker))
        return false;

    if (RaidTrashCc::IsPoolCcTarget(ai, attacker))
        return true;

    Group* group = ai->GetBot()->GetGroup();
    if (group)
    {
        Group::MemberSlotList const& groupSlot = group->GetMemberSlots();
        for (Group::member_citerator itr = groupSlot.begin(); itr != groupSlot.end(); itr++)
        {
            Player *player = sObjectMgr.GetPlayer(itr->guid);
            if (!player || !sServerFacade.IsAlive(player) || !ai->IsSafe(player))
                continue;

            if (PlayerbotAI* memberAi = player->GetPlayerbotAI())
            {
                if (!CanBotControlTarget(memberAi, attacker))
                    continue;

                if (PAI_VALUE(Unit*,"rti cc target") == attacker)
                    return true;

                std::string rti = PAI_VALUE(std::string,"rti cc");
                int index = RtiTargetValue::GetRtiIndex(rti);
                if (index != -1)
                {
                    uint64 guid = group->GetTargetIcon(index);
                    if (guid && attacker->GetObjectGuid() == ObjectGuid(guid))
                        return true;
                }
            }
        }

        uint64 guid = group->GetTargetIcon(4);
        if (guid && attacker->GetObjectGuid() == ObjectGuid(guid) &&
            IsManualCcMarkControllable(ai, attacker, 4))
            return true;
    }

    return false;
}

bool ai::IsTankSkullCcOverride(PlayerbotAI* ai, Unit const* target)
{
    if (!ai || !target || !target->IsAlive())
        return false;
    Player* bot = ai->GetBot();
    if (!bot || !PlayerbotAI::IsTank(bot))
        return false;
    Group* group = bot->GetGroup();
    if (!group)
        return false;
    ObjectGuid const skull(group->GetTargetIcon(7));
    return skull && skull == target->GetObjectGuid();
}

bool FindNonCcTargetStrategy::IsCcTarget(Unit* attacker)
{
    return IsGroupCcTarget(ai, attacker);
}

void FindTargetStrategy::GetPlayerCount(Unit* creature, int* tankCount, int* dpsCount)
{
    Player* bot = ai->GetBot();
    if (tankCountCache.find(creature) != tankCountCache.end())
    {
        *tankCount = tankCountCache[creature];
        *dpsCount = dpsCountCache[creature];
        return;
    }

    *tankCount = 0;
    *dpsCount = 0;

    Unit::AttackerSet attackers(creature->getAttackers());
    for (std::set<Unit*>::const_iterator i = attackers.begin(); i != attackers.end(); i++)
    {
        Unit* attacker = *i;
        if (!attacker || !sServerFacade.IsAlive(attacker) || attacker == bot)
            continue;

        Player* player = dynamic_cast<Player*>(attacker);
        if (!player)
            continue;

        if (ai->IsTank(player))
            (*tankCount)++;
        else
            (*dpsCount)++;
    }

    tankCountCache[creature] = *tankCount;
    dpsCountCache[creature] = *dpsCount;
}

TravelTarget* LeaderTravelTargetValue::Calculate()
{
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");

    Player* player = ai->GetGroupMaster();
    if (!player || player == bot || !player->GetPlayerbotAI() || !ai->IsSafe(player))
        return target;

    if (bot->GetGroup() && !ai->IsGroupLeader())
        if (!(ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) ||
            ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT)) &&
            !ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT) &&
            !ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT))
            return target;

     TravelTarget* leaderTarget = PAI_VALUE(TravelTarget*, "travel target");

     if (!leaderTarget)
         return target;

     return leaderTarget;
}

WorldPosition LastLongMoveValue::Calculate()
{
    LastMovement& lastMove = *context->GetValue<LastMovement&>("last movement");

    if (lastMove.lastPath.empty())
        return WorldPosition();

    return lastMove.lastPath.getBack();
}

WorldPosition HomeBindValue::Calculate()
{
    float x, y, z;
    uint32 mapId;
    bot->GetHomebindLocation(x, y, z, mapId);
    return WorldPosition(mapId, x, y, z, 0.0);
}

std::string HomeBindValue::Format()
{
    WorldPosition pos = this->Calculate();
    return chat->formatWorldPosition(pos);
}

void PullTargetValue::Set(Unit* unit)
{
    guid = unit ? unit->GetObjectGuid() : ObjectGuid();
}

Unit* PullTargetValue::Get()
{
    Unit* unit = nullptr;
    if (!guid.IsEmpty())
    {
        unit = sObjectAccessor.GetUnit(*bot, guid);
    }
    
    return unit;
}

Unit* FollowTargetValue::Calculate()
{
    Unit* followTarget = AI_VALUE(GuidPosition, "manual follow target").GetUnit(bot->GetInstanceId());
    if (followTarget == nullptr)
    {
        Formation* formation = AI_VALUE(Formation*, "formation");
        if (formation && !formation->GetTargetName().empty())
        {
            followTarget = AI_VALUE(Unit*, formation->GetTargetName());
        }
        else
        {
            followTarget = AI_VALUE(Unit*, "master target");
        }
    }

    return followTarget;
}

Unit* ClosestAttackerTargetingMeTargetValue::Calculate()
{
    Unit* result = nullptr;
    float closest = 9999.0f;

    const std::list<ObjectGuid>& attackers = AI_VALUE(std::list<ObjectGuid>, "attackers targeting me");
    for (const ObjectGuid& attackerGuid : attackers)
    {
        Unit* attacker = ai->GetUnit(attackerGuid);
        if (attacker)
        {
            const float distance = bot->GetDistance(attacker, true, DIST_CALC_COMBAT_REACH);
            if (distance < closest)
            {
                closest = distance;
                result = attacker;
            }
        }
    }

    return result;
}

std::list<ObjectGuid> FriendlyManualTargetsValue::Get()
{
    value.remove_if([&](const ObjectGuid& playerGuid)
    {
        Unit* player = ai->GetUnit(playerGuid);
        if (ai->IsSafe(player))
        {
            if (bot->IsInGroup(player))
            {
                return false;
            }
        }

        return true;
    });

    return value;
}

std::list<ObjectGuid> FriendlyManualTargetsValue::LazyGet()
{
    return Get();
}

GuidPosition ClosestEntryValue::Calculate()
{
    // Implement the logic to calculate the closest entry target
    WorldPosition botPos(bot);

    if (!Qualified::isValidNumberString(qualifier))
        return GuidPosition();

    int32 entry = stoi(qualifier);

    if (entry > 0)
    {
        std::vector<CreatureDataPair const*> creatures = botPos.getCreaturesNear(0.0f, entry);

        float minDistance = std::numeric_limits<float>::max();
        GuidPosition closestTarget;

        for (auto& creature : creatures)
        {
            GuidPosition target(creature);
            float distance = botPos.sqDistance2d(target);
            if (distance < minDistance)
            {
                minDistance = distance;
                closestTarget = target;
            }
        }

        return closestTarget;
    }
    else
    {
        std::vector<GameObjectDataPair const*> gameObjects = botPos.getGameObjectsNear(0.0f, -entry);
        float minDistance = std::numeric_limits<float>::max();
        GuidPosition closestTarget;
        for (auto& gameObject : gameObjects)
        {
            GuidPosition target(gameObject);
            float distance = botPos.sqDistance2d(target);
            if (distance < minDistance)
            {
                minDistance = distance;
                closestTarget = target;
            }
        }
        return closestTarget;
    }

    return GuidPosition();
}

Unit* UnbanishTargetValue::Calculate()
{
    if (!ai)
        return nullptr;

    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported())
        return nullptr;

    // Check if bot can cast banish in general (spell known and ready).
    // NOTE: do NOT probe this with CanCastSpell("banish", bot): banish is a
    // hostile spell, so targeting the bot itself always fails the
    // friendliness check (TARGET_FRIENDLY) and the value would never fire.
    uint32 const banishId = AI_VALUE2(uint32, "spell id", "banish");
    if (!banishId || !ai->HasSpell(banishId) || !bot->IsSpellReady(banishId))
        return nullptr;

    SpellEntry const* banishInfo = sServerFacade.LookupSpellInfo(banishId);
    int32 const minRemainingMs = static_cast<int32>((banishInfo ? GetSpellCastTime(banishInfo, bot) : 1500) + 1500);

    Group* group = bot->GetGroup();

    auto isBanished = [banishId, minRemainingMs](Unit* target) -> bool
    {
        if (!target)
            return false;
        for (auto const& pair : target->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* holder = pair.second;
            if (!holder || holder->IsDeleted())
                continue;
            SpellEntry const* proto = holder->GetSpellProto();
            if (!proto)
                continue;
            if ((proto->Mechanic == MECHANIC_BANISH || proto->Id == banishId) &&
                holder->GetAuraDuration() >= minRemainingMs)
                return true;
        }
        return false;
    };

    auto isValidUnbanishTarget = [this, bot](Unit* target) -> bool
    {
        if (!target || !target->IsInWorld() || !target->IsAlive())
            return false;
        if (target->GetMapId() != bot->GetMapId())
            return false;
        if (!ai->CanCastSpell("banish", target, 0, nullptr, false, true, true))
            return false;
        if (!bot->IsWithinLOSInMap(target))
            return false;
        return true;
    };

    auto shouldThisBotUnbanish = [this, bot, group, &isValidUnbanishTarget](Unit* candidate) -> bool
    {
        if (!candidate || !isValidUnbanishTarget(candidate))
            return false;
        if (!group)
            return true;

        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !member->IsInWorld() || !member->IsAlive() ||
                member->GetMapId() != bot->GetMapId())
                continue;

            if (Spell const* cur = member->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            {
                if (cur->m_spellInfo &&
                    (cur->m_spellInfo->Mechanic == MECHANIC_BANISH ||
                     cur->m_spellInfo->Id == 710 || cur->m_spellInfo->Id == 18647))
                    return false;
            }

            if (member->isRealPlayer() || member->getClass() != CLASS_WARLOCK)
                continue;

            PlayerbotAI* memberAi = member->GetPlayerbotAI();
            if (!memberAi)
                continue;

            uint32 const memberBanishId = memberAi->GetAiObjectContext()->GetValue<uint32>("spell id", "banish")->Get();
            if (!memberBanishId || !memberAi->HasSpell(memberBanishId) || !member->IsSpellReady(memberBanishId))
                continue;

            if (!member->IsWithinLOSInMap(candidate) ||
                !memberAi->CanCastSpell("banish", candidate, 0, nullptr, false, true, true))
                continue;

            if (member->GetObjectGuid().GetCounter() < bot->GetObjectGuid().GetCounter())
                return false;
        }
        return true;
    };

    // 1. Skull target check (RTI 8 / index 7)
    if (group)
    {
        ObjectGuid skullGuid = group->GetTargetIcon(7);
        if (skullGuid)
        {
            Unit* skullTarget = ai->GetUnit(skullGuid);
            if (skullTarget && isBanished(skullTarget) && shouldThisBotUnbanish(skullTarget))
                return skullTarget;
        }
    }

    // 2. Check warlock's assigned CC target first if it is the only remaining hostile
    Unit* rtiCcTarget = AI_VALUE(Unit*, "rti cc target");
    if (rtiCcTarget && isBanished(rtiCcTarget) && IsOnlyGroupEngagedHostile(ai, rtiCcTarget) && shouldThisBotUnbanish(rtiCcTarget))
        return rtiCcTarget;

    // 3. Check all nearby potential hostile targets
    std::list<ObjectGuid> possible = AI_VALUE(std::list<ObjectGuid>, "possible targets no los");
    for (ObjectGuid const& guid : possible)
    {
        Unit* candidate = ai->GetUnit(guid);
        if (!candidate || !candidate->IsInWorld() || !candidate->IsAlive() || candidate->GetMapId() != bot->GetMapId())
            continue;

        if (!isBanished(candidate))
            continue;

        bool const isSkull = group && (group->GetTargetIcon(7) == candidate->GetObjectGuid());
        bool const isLastHostile = IsOnlyGroupEngagedHostile(ai, candidate);

        if ((isSkull || isLastHostile) && shouldThisBotUnbanish(candidate))
            return candidate;
    }

    return nullptr;
}

Unit* DeathCoilTargetValue::Calculate()
{
    if (!ai || !bot)
        return nullptr;

    uint32 const spellId = AI_VALUE2(uint32, "spell id", "death coil");
    if (!spellId || !bot->HasSpell(spellId) || !bot->IsSpellReady(spellId))
        return nullptr;

    Group* group = bot->GetGroup();
    std::vector<Player*> healers;
    if (group)
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member && member->IsAlive() && member->GetMapId() == bot->GetMapId() && ai->IsHeal(member))
            {
                healers.push_back(member);
            }
        }
    }

    std::list<ObjectGuid> attackers = AI_VALUE(std::list<ObjectGuid>, "possible attack targets");
    Unit* bestTarget = nullptr;
    bool isHealerAttacker = false;
    float lowestHp = 101.0f;

    for (ObjectGuid const& guid : attackers)
    {
        Unit* candidate = ai->GetUnit(guid);
        if (!candidate || !candidate->IsInWorld() || !candidate->IsAlive() || candidate->GetMapId() != bot->GetMapId())
            continue;

        if (!sServerFacade.IsHostileTo(candidate, bot) || !bot->CanAttack(candidate))
            continue;

        if (sServerFacade.GetDistance2d(bot, candidate) > 30.0f || !bot->IsWithinLOSInMap(candidate))
            continue;

        if (PossibleAttackTargetsValue::HasBreakableCC(candidate, bot) ||
            PossibleAttackTargetsValue::HasUnBreakableCC(candidate, bot) ||
            candidate->IsStunned())
            continue;

        // Check if attacking a healer
        bool attackingHealer = false;
        for (Player* healer : healers)
        {
            if (candidate->GetVictim() == healer ||
                healer->getAttackers().find(candidate) != healer->getAttackers().end() ||
                candidate->GetTarget() == healer)
            {
                attackingHealer = true;
                break;
            }
        }

        // Check if attacking the warlock
        bool attackingSelf = false;
        if (!attackingHealer)
        {
            if (candidate->GetVictim() == bot ||
                bot->getAttackers().find(candidate) != bot->getAttackers().end() ||
                candidate->GetTarget() == bot)
            {
                attackingSelf = true;
            }
        }

        if (!attackingHealer && !attackingSelf)
            continue;

        // Healer attacker takes priority over self attacker
        if (attackingHealer && !isHealerAttacker)
        {
            bestTarget = candidate;
            isHealerAttacker = true;
            lowestHp = candidate->GetHealthPercent();
        }
        else if (attackingHealer == isHealerAttacker)
        {
            if (!bestTarget || candidate->GetHealthPercent() < lowestHp)
            {
                bestTarget = candidate;
                lowestHp = candidate->GetHealthPercent();
            }
        }
    }

    return bestTarget;
}
