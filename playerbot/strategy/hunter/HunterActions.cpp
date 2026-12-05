
#include "playerbot/playerbot.h"
#include "playerbot/strategy/actions/GenericActions.h"
#include "playerbot/strategy/generic/CombatStrategy.h"
#include "HunterActions.h"
#include "HunterShotTiming.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/GruulDungeonHelpers.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "playerbot/ServerFacade.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;

bool CastSerpentStingAction::isUseful()
{
    return CastRangedDebuffSpellAction::isUseful() && AI_VALUE2(uint8, "health", GetTargetName()) > 50 && (!(AI_VALUE2(uint8, "mana", GetTargetName()) >= 10) || (ai->HasStrategy("sting serpent", BotState::BOT_STATE_COMBAT)));
}

bool CastViperStingAction::isUseful()
{
    if (!AllowViperStingOnTarget(ai, GetTarget()))
        return false;

    return CastRangedDebuffSpellAction::isUseful() && AI_VALUE2(uint8, "mana", GetTargetName()) >= 10;
}

bool FeedPetAction::Execute(Event& event)
{
    Pet* pet = bot->GetPet();
    if (pet && pet->getPetType() == HUNTER_PET && pet->GetHappinessState() != HAPPY)
        pet->SetPower(POWER_HAPPINESS, HAPPINESS_LEVEL_SIZE * 2);

    return true;
}

Unit* HunterPetAttackAction::GetTarget() const
{
    Unit* target = AI_VALUE(Unit*, "current target");
    if (!target)
        target = bot->GetVictim();

    return target;
}

bool HunterPetAttackAction::isUseful()
{
    if (!bot->IsInCombat() || WaitForAttackStrategy::ShouldWait(ai))
        return false;

    Pet* pet = bot->GetPet();
    Unit* target = GetTarget();
    if (!pet || pet->getPetType() != HUNTER_PET || !pet->IsAlive() || !pet->IsInWorld() ||
        !target || !target->IsAlive() || !target->IsInWorld() || target->GetMapId() != bot->GetMapId() ||
        !sServerFacade.IsHostileTo(bot, target))
        return false;

    // 2026-12-02: pets never attack Hydross (their threat took him back over the line).
    if (!Serpentshrine::HydrossPetAllowed(ai, target))
        return false;

    // 2026-12-03: and never Leotheras while he whirls, before Whirlwind, in Demon form or with `co +leo pet recall`
    // (the 10:24 pull re-sent pets into Whirlwind 23 times; Serpentshrine::LeotherasPetAllowed).
    if (!Serpentshrine::LeotherasPetAllowed(ai, target))
        return false;

    // 2026-12-03: nor a Coilfang Strider (Panic fears the pet, its threat drags the Strider around).
    if (!Serpentshrine::VashjPetAllowed(ai, target))
        return false;

    // Pets must never be dispatched onto the bot's assigned crowd-control
    // target. AttackAction applies the same protection during initial pulls.
    Unit* ccTarget = AI_VALUE(Unit*, "rti cc target");
    if (ccTarget && ccTarget->GetObjectGuid() == target->GetObjectGuid())
        return false;

    // 25 Oct 2026 (arena /6): PetAI drops a victim under breakable CC only if the CC is newer than the
    // last attack command; re-sending the command onto the Freezing-Trapped rogue broke the trap.
    if (target->HasBreakableByDamageCrowdControlAura())
        return false;

    return !pet->GetVictim() || pet->GetVictim()->GetObjectGuid() != target->GetObjectGuid();
}

bool HunterPetAttackAction::Execute(Event& event)
{
    if (!isUseful() || GruulsLair::GruulPetUnsafe(ai))
        return false;

    Pet* pet = bot->GetPet();
    Unit* target = GetTarget();

    const uint8 flag = ACT_COMMAND;
    const uint32 command = (flag << 24) | COMMAND_ATTACK;

    WorldPacket data(CMSG_PET_ACTION);
    data << pet->GetObjectGuid();
    data << command;
    data << target->GetObjectGuid();
    bot->GetSession()->HandlePetAction(data);
    return true;
}

bool CastAutoShotAction::isUseful()
{
    if (ai->IsInVehicle() && !ai->IsInVehicle(false, false, true))
        return false;

#ifdef MANGOSBOT_ONE
    Spell const* autoRepeat = bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL);
    return ai->HasStrategy("ranged", BotState::BOT_STATE_COMBAT) &&
        (!autoRepeat || autoRepeat->m_spellInfo->Id != GetSpellID());
#else
    return ai->HasStrategy("ranged", BotState::BOT_STATE_COMBAT) && AI_VALUE(uint32, "active spell") != AI_VALUE2(uint32, "spell id", getName());
#endif
}

bool HunterEquipAmmoAction::Execute(Event& event)
{
    // Get ranged weapon
    Item* ranged = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED);
    if (!ranged)
        return false;

    uint32 ammoClass = ITEM_CLASS_PROJECTILE;
    uint32 subClass = 0;

    switch (ranged->GetProto()->SubClass)
    {
    case ITEM_SUBCLASS_WEAPON_GUN:
        subClass = ITEM_SUBCLASS_BULLET;
        break;
    case ITEM_SUBCLASS_WEAPON_BOW:
    case ITEM_SUBCLASS_WEAPON_CROSSBOW:
        subClass = ITEM_SUBCLASS_ARROW;
        break;
    case ITEM_SUBCLASS_WEAPON_THROWN:
        ammoClass = ITEM_CLASS_WEAPON;
        subClass = ITEM_SUBCLASS_WEAPON_THROWN;
        break;
    }

    uint32 currentAmmoId = bot->GetUInt32Value(PLAYER_AMMO_ID);
    const ItemPrototype* bestAmmoProto = nullptr;

    // Scan inventory for best ammo
    for (int i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
    {
        if (Bag* bag = (Bag*)bot->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
        {
            for (uint32 j = 0; j < bag->GetBagSize(); ++j)
            {
                if (Item* item = bag->GetItemByPos(j))
                {
                    const ItemPrototype* proto = item->GetProto();
                    if (!proto)
                        continue;

                    if (proto->Class == ammoClass && proto->SubClass == subClass)
                    {
                        if (!bestAmmoProto || proto->ItemLevel > bestAmmoProto->ItemLevel)
                            bestAmmoProto = proto;
                    }
                }
            }
        }
    }

    // Equip best ammo if not already equipped
    if (bestAmmoProto && currentAmmoId != bestAmmoProto->ItemId)
    {
        bot->SetUInt32Value(PLAYER_AMMO_ID, bestAmmoProto->ItemId);
        bot->UpdateDamagePhysical(RANGED_ATTACK);
        return true;
    }

    return false;
}

bool CastAutoShotAction::Execute(Event& event)
{
    if (!bot->IsStopped())
    {
        ai->StopMoving();
    }

    return CastSpellAction::Execute(event);
}

namespace
{
    bool ShouldWaitForHunterAuto(Player* bot, uint32 steadyId)
    {
#ifdef MANGOSBOT_ONE
        Spell const* autoRepeat = bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL);
        SpellEntry const* steady = sServerFacade.LookupSpellInfo(steadyId);
        if (bot->IsStopped() && autoRepeat && autoRepeat->m_spellInfo->Id == 75 && steady)
        {
            // Passing a Spell applies the same ranged-haste and spell modifiers
            // as a real cast; a null Spell would return an unhasted estimate.
            Spell probe(bot, steady, TRIGGERED_NONE);
            uint32 const castTime = GetSpellCastTime(steady, bot, &probe, false);
            return HunterShotTiming::WaitForAuto(bot->GetAutoRepeatCooldownRemaining(),
                castTime, uint32(bot->GetFloatValue(UNIT_FIELD_RANGEDATTACKTIME)));
        }
#endif
        return false;
    }

#ifdef MANGOSBOT_ONE
    // Haste- and modifier-adjusted cast time, as a real cast would get it.
    // Unknown spells report a long cast so instant-only rules reject them.
    uint32 HunterShotCastTime(Player* bot, uint32 spellId)
    {
        SpellEntry const* info = spellId ? sServerFacade.LookupSpellInfo(spellId) : nullptr;
        if (!info)
            return 60000;
        Spell probe(bot, info, TRIGGERED_NONE);
        return GetSpellCastTime(info, bot, &probe, false);
    }

    // Time until the next Auto Shot; "never due" while Auto Shot is not
    // repeating, so a short cast is never held for an auto that will not come.
    uint32 HunterAutoRemaining(Player* bot)
    {
        Spell const* autoRepeat = bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL);
        if (!autoRepeat || autoRepeat->m_spellInfo->Id != 75)
            return uint32(-1);
        return bot->GetAutoRepeatCooldownRemaining();
    }

    // Multi-Shot hits up to two more enemies beside the target: never when one
    // of them (or the target) is under damage-breakable crowd control.
    bool HunterCleaveSafe(Player* bot, Unit* target)
    {
        if (target->HasBreakableByDamageCrowdControlAura())
            return false;

        float const radius = 12.0f;
        std::list<Unit*> units;
        MaNGOS::AnyUnitInObjectRangeCheck check(target, radius);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(units, check);
        Cell::VisitAllObjects(target, searcher, radius);
        for (Unit* unit : units)
        {
            if (unit != target && unit->IsAlive() && !sServerFacade.IsFriendlyTo(unit, bot) &&
                unit->HasBreakableByDamageCrowdControlAura())
                return false;
        }
        return true;
    }

    // The weave is a PvE/BG rotation; arenas keep their own brain untouched.
    bool HunterWeaveContext(Player* bot)
    {
        return !bot->InArena();
    }
#endif
}

#ifdef MANGOSBOT_ONE
bool CastKillCommandAction::isUseful()
{
    // The core only accepts the cast inside the hunter-crit window, and the
    // script's bonus attack lands on the pet's victim.
    if (!bot->HasAuraState(AURA_STATE_HUNTER_CRIT_STRIKE))
        return false;

    Pet* pet = bot->GetPet();
    if (!pet || !pet->IsAlive() || !pet->GetVictim() ||
        pet->GetVictim()->HasBreakableByDamageCrowdControlAura())
        return false;

    return CastSpellAction::isUseful();
}
#endif

bool HunterWeaveMultiShotAction::isUseful()
{
#ifdef MANGOSBOT_ONE
    if (!HunterWeaveContext(bot) || !CastMultiShotAction::isUseful())
        return false;

    Unit* target = GetTarget();
    if (!target)
        return false;

    uint8 const mana = AI_VALUE2(uint8, "mana", "self target");
    uint32 const interval = uint32(bot->GetFloatValue(UNIT_FIELD_RANGEDATTACKTIME));
    // Cheap rules first; the grid search for crowd control runs last.
    if (!HunterShotTiming::MultiShotAllowed(!bot->IsStopped(), mana, true,
        HunterAutoRemaining(bot), HunterShotCastTime(bot, GetSpellID()), interval))
        return false;

    return HunterCleaveSafe(bot, target);
#else
    return CastMultiShotAction::isUseful();
#endif
}

bool HunterWeaveArcaneShotAction::isUseful()
{
#ifdef MANGOSBOT_ONE
    if (!HunterWeaveContext(bot) || !CastArcaneShotAction::isUseful())
        return false;

    uint32 const steadyId = AI_VALUE2(uint32, "spell id", "steady shot");
    bool const moving = !bot->IsStopped();
    bool const hold = steadyId && ShouldWaitForHunterAuto(bot, steadyId);
    return HunterShotTiming::ArcaneShotAllowed(moving, AI_VALUE2(uint8, "mana", "self target"),
        hold, HunterAutoRemaining(bot), uint32(bot->GetFloatValue(UNIT_FIELD_RANGEDATTACKTIME)));
#else
    return CastArcaneShotAction::isUseful();
#endif
}

bool HunterWeaveAimedShotAction::isUseful()
{
#ifdef MANGOSBOT_ONE
    if (!HunterWeaveContext(bot) || !CastAimedShotAction::isUseful())
        return false;

    return HunterShotTiming::AimedShotAllowed(!bot->IsStopped(),
        AI_VALUE2(uint8, "mana", "self target"), HunterShotCastTime(bot, GetSpellID()));
#else
    return CastAimedShotAction::isUseful();
#endif
}

bool CastSteadyShotAction::isUseful()
{
    return CastSpellAction::isUseful() && !ShouldWaitForHunterAuto(bot, GetSpellID());
}

bool CastSteadyShotAction::Execute(Event& event)
{
    if (ShouldWaitForHunterAuto(bot, GetSpellID()))
        return false;

    // Generic casting already waits for max(actual cast time, GCD) + reaction
    // delay. A base weapon delay here added seconds of unnecessary downtime.
    return CastSpellAction::Execute(event);
}

bool HunterWaitForAutoShotAction::isUseful()
{
    return CastSpellAction::isUseful() && ShouldWaitForHunterAuto(bot, GetSpellID());
}

bool HunterWaitForAutoShotAction::Execute(Event& event)
{
    if (!isUseful())
        return false;
    GroupBotTrace::LogReason(ai, "hunter_shot_timing", "wait_for_auto", GetTarget(),
        "auto_remaining_ms=" + std::to_string(bot->GetAutoRepeatCooldownRemaining()));
    SetDuration(50);
    return true;
}

bool TrapOnTargetAction::isUseful()
{
#ifdef MANGOSBOT_ONE
    // Offensive trap weaving must not send a PvE ranged hunter into melee.
    // Keep close-range drops, CC traps, in-place traps and PvP behavior.
    if (!bot->InBattleGround() && !bot->InArena() &&
        ai->HasStrategy("ranged", BotState::BOT_STATE_COMBAT) &&
        GetTrapTargetName() == "current target" &&
        (trapSpell == "explosive trap" || trapSpell == "immolation trap"))
    {
        Unit* target = AI_VALUE(Unit*, "current target");
        if (target && !target->IsControlledByPlayer() && !bot->CanReachWithMeleeAttack(target))
        {
            GroupBotTrace::LogReason(ai, "hunter_trap", "preserve_ranged_uptime", target);
            return false;
        }
    }
#endif
    return CastSpellAction::isUseful();
}
