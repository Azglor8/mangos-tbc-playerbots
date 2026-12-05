#include "playerbot/strategy/Action.h"
#include "ChooseTargetActions.h"
#include "MotionGenerators/MovementGenerator.h"
#include "AI/BaseAI/CreatureAI.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/strategy/generic/PullStrategy.h"
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "playerbot/strategy/generic/OfftankStrategy.h"
#include "playerbot/strategy/generic/ArenaBrain.h"
#include "playerbot/strategy/generic/BgDirector.h"

bool TankAssistAction::Execute(Event& event)
{
    // BG director owns the victim: do not switch back to the stock tank target.
    if (BgDirector::OwnsVictim(ai))
        return false;

    if (IsOfftankGeneralCombat(ai) && !GetTarget())
    {
        // No eligible non-skull target: clear an existing autoattack rather than falling back to skull.
        ai->InterruptSpell();
        bot->AttackStop();
        bot->SetSelectionGuid(ObjectGuid());
        SET_AI_VALUE(Unit*, "current target", nullptr);
        return true;
    }
    return AttackAction::Execute(event);
}

bool DpsAssistAction::isUseful()
{
    // BG director owns the victim: do not switch back to the stock dps target.
    if (BgDirector::OwnsVictim(ai))
        return false;

    // if carry flag, do not start fight
    if (bot->HasAura(23333) || bot->HasAura(23335) || bot->HasAura(34976))
        return false;

    return true;
}

bool AttackAnythingAction::isUseful() 
{
    if (!ai->AllowActivity(GRIND_ACTIVITY)) //Bot not allowed to be active
        return false;

    if (!AI_VALUE(bool, "can move around"))
        return false;

    Unit* target = GetTarget();

    if (!target || !ai->IsSafe(target))
        return false;

    if (ai->ContainsStrategy(STRATEGY_TYPE_HEAL) && !ai->HasStrategy("offdps", BotState::BOT_STATE_COMBAT))
        return false;

    Map* map = bot->GetMap();
    if (map && (map->IsDungeon() || map->IsRaid()) && !ai->IsManualGrindStrategy())
        return false;

    if(!target->IsPlayer() && bot->isInFront(target,target->GetAttackDistance(bot)*1.5f, M_PI_F*0.5f) && target->CanAttackOnSight(bot) && target->GetLevel() < bot->GetLevel() + 3.0) //Attack before being attacked.
        return true;

    if (AI_VALUE(bool, "travel target traveling") && CanFreeMoveValue::CanFreeMoveTo(ai, *AI_VALUE(TravelTarget*,"travel target")->GetPosition())) //Bot is traveling
        return false;

    return true;
}

bool AttackAggroTargetAction::isUseful()
{
    if (!ai->AllowActivity(GRIND_ACTIVITY) || !AI_VALUE(bool, "can move around"))
        return false;

    Unit* target = GetTarget();
    if (!target || !ai->IsSafe(target))
        return false;

    // .aggro is an explicit party command. Healers are included so all bots
    // participate; their ordinary combat strategies still decide their spells.
    return true;
}

// 2026-09-07: Engagement latch for the party ".aggro" clearing mode.
//
// Problem observed in PlayerBotGroupTrace.log (09:37-09:40): bots executed
// "attack aggro target" on neutral felboars, but the engine flipped back to
// non-combat within a second and the target was cleared, so only pets kept
// fighting. Root cause: AttackAnythingAction::Execute() re-fetches the target
// through GetTarget() ("aggro target") AFTER the attack starts. The aggro
// target value is recalculated every AI tick (interval 1) and can resolve to
// no creature on that refetch, so "attack target" was never latched. For a
// neutral creature that has not yet retaliated there is no threat on the bot,
// so AttackersValue::InCombat() only recognises the fight through the
// "attack target"/"pull target" values. With neither set, "has attackers"
// stayed false, the combat-end reaction fired, PlayerbotAI::DoNextAction()
// Reset() the target, and the bot disengaged.
//
// Fix: after a successful attack, latch "attack target" from the unit the bot
// is actually attacking ("current target", set by AttackAction::Attack),
// instead of relying on the flaky re-fetch. "attack target" is cleared again
// by SelectNewTargetAction / Reset once the creature dies or the mode ends.
bool AttackAggroTargetAction::Execute(Event& event)
{
    bool result = AttackAnythingAction::Execute(event);
    if (result)
    {
        Unit* current = AI_VALUE(Unit*, "current target");
        if (current)
        {
            context->GetValue<ObjectGuid>("attack target")->Set(current->GetObjectGuid());
        }
    }

    return result;
}

bool ai::AttackAnythingAction::isPossible()
{
    return AttackAction::isPossible() && GetTarget();
}

bool ai::AttackAnythingAction::Execute(Event& event)
{
    bool result = AttackAction::Execute(event);
    if (result)
    {
        Unit* grindTarget = GetTarget();
        if (grindTarget)
        {
            std::string grindName = grindTarget->GetName();
            if (!grindName.empty())
            {
                sPlayerbotAIConfig.logEvent(ai, "AttackAnythingAction", grindName, std::to_string(grindTarget->GetEntry()));

                if (ai->HasStrategy("pull", BotState::BOT_STATE_COMBAT))
                {
                    if (PullStrategy* strategy = PullStrategy::Get(ai))
                    {
                        if (strategy->CanDoPullAction(grindTarget) && (ai->GetBot()->getClass() == CLASS_DRUID || ai->GetBot()->getClass() == CLASS_PALADIN || AI_VALUE2(uint32, "item count", "ammo")))
                        {
                            Event pullEvent("attack anything", grindTarget->GetObjectGuid());
                            bool doAction = ai->DoSpecificAction("pull my target", pullEvent, true);

                            if (doAction)
                            {
                                return true;
                            }
                        }
                    }
                }

                context->GetValue<ObjectGuid>("attack target")->Set(grindTarget->GetObjectGuid());
                ai->StopMoving();
            }
        }
    }

    return result;
}

bool AttackEnemyPlayerAction::isUseful()
{
    if (ArenaBrain::Active(ai))
    {
        // Healers keep their healing role; DPS focus is owned by the team value.
        if (PlayerbotAI::IsHeal(bot, true) ||
            (ArenaBrain::FocusEnabled() && AI_VALUE(Unit*, "arena kill target"))) return false;
    }
    return !sPlayerbotAIConfig.IsInPvpProhibitedZone(sServerFacade.GetAreaId(bot));
}

bool AttackArenaKillTargetAction::isUseful()
{
    if (!ArenaBrain::FocusEnabled() || !bot->InArena() ||
        ai->ContainsStrategy(STRATEGY_TYPE_HEAL))
        return false;

    Unit* killTarget = AI_VALUE(Unit*, "arena kill target");
    return killTarget && bot->GetVictim() != killTarget;
}

bool AttackEnemyFlagCarrierAction::isUseful()
{
    Unit* target = context->GetValue<Unit*>("enemy flag carrier")->Get();
    return target && sServerFacade.IsDistanceLessOrEqualThan(sServerFacade.GetDistance2d(bot, target), 75.0f) && (bot->HasAura(23333) || bot->HasAura(23335) || bot->HasAura(34976));
}

bool SelectNewTargetAction::Execute(Event& event)
{
    Unit* target = AI_VALUE(Unit*, "current target");
    if (target && sServerFacade.UnitIsDead(target))
    {
        // Save the dead target for later looting
        ObjectGuid guid = target->GetObjectGuid();
        if (guid)
        {
            AI_VALUE(LootObjectStack*, "available loot")->Add(guid);
        }
    }

    // Clear the target variables
    ObjectGuid attackTarget = AI_VALUE(ObjectGuid, "attack target");
    std::list<ObjectGuid> possible = AI_VALUE(std::list<ObjectGuid>, "possible targets no los");
    if (attackTarget && find(possible.begin(), possible.end(), attackTarget) == possible.end())
    {
        SET_AI_VALUE(ObjectGuid, "attack target", ObjectGuid());
    }

    // Save the old target and clear the current target
    if(target)
    {
        SET_AI_VALUE(Unit*, "old target", target);
        SET_AI_VALUE(Unit*, "current target", nullptr);
    }
    
    // Stop attacking
    bot->SetSelectionGuid(ObjectGuid());
    ai->InterruptSpell();
    bot->AttackStop();
    // Stop pet attacking
    Pet* pet = bot->GetPet();
    if (pet)
    {
        UnitAI* creatureAI = ((Creature*)pet)->AI();
        if (creatureAI)
        {
            // Send pet action packet
            const ObjectGuid& petGuid = pet->GetObjectGuid();
            const ObjectGuid& targetGuid = ObjectGuid();
            const uint8 flag = ACT_COMMAND;
            const uint32 spellId = COMMAND_FOLLOW;
            const uint32 command = (flag << 24) | spellId;

            WorldPacket data(CMSG_PET_ACTION);
            data << petGuid;
            data << command;
            data << targetGuid;
            bot->GetSession()->HandlePetAction(data);
        }
    }

    bool moreAttackers = false;
    // Check if there is any enemy targets available to attack
    if (AI_VALUE(bool, "has attackers"))
    {
        if (ai->HasStrategy("pvp", BotState::BOT_STATE_COMBAT) ||
            ai->HasStrategy("duel", BotState::BOT_STATE_COMBAT))
        {
            // Check if there is an enemy player nearby
            if (AI_VALUE(bool, "has enemy player targets"))
            {
                moreAttackers = true;
                return ai->DoSpecificAction("attack enemy player", event, true);
            }
        }

        // Let the dps/tank assist pick a target to attack
        if (ai->HasStrategy("dps assist", BotState::BOT_STATE_NON_COMBAT))
        {
            moreAttackers = true;
            return ai->DoSpecificAction("dps assist", event, true);
        }
        else if (ai->HasStrategy("tank assist", BotState::BOT_STATE_NON_COMBAT))
        {
            moreAttackers = true;
            return ai->DoSpecificAction("tank assist", event, true);
        }
    }

    return false;
}
