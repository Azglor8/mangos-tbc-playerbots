
#include "playerbot/playerbot.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "playerbot/strategy/generic/MagtheridonDungeonHelpers.h"
#include "playerbot/strategy/generic/HellfireWarderDungeonHelpers.h"
#include "playerbot/strategy/generic/OutlandWorldBossHelpers.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "playerbot/strategy/generic/TempestKeepHelpers.h"
#include "playerbot/strategy/generic/RaidTrashCcHelpers.h"
#include "AttackAction.h"
#include "MotionGenerators/MovementGenerator.h"
#include "AI/BaseAI/CreatureAI.h"
#include "playerbot/LootObjectStack.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/generic/CombatStrategy.h"
#include "playerbot/strategy/generic/OfftankStrategy.h"
#include "playerbot/strategy/generic/KarazhanDungeonHelpers.h"
#include "playerbot/strategy/generic/ArenaBrain.h"

using namespace ai;

bool AttackAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();

    Unit* target = GetTarget();
    if (target && target->IsInWorld() && target->GetMapId() == bot->GetMapId())
    {
        return Attack(requester, target);
    }

    return false;
}

bool AttackMyTargetAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    const bool wakeOnSuccess = event.getOwner() && event.getOwner()->isRealPlayer() &&
        ai->CanWakeForExplicitAttack();
    if(requester)
    {
        // Before:
        // const ObjectGuid guid = requester->GetSelectionGuid();
        ObjectGuid guid = requester->GetSelectionGuid();
        if (guid)
        {
            // AiPlayerbot.TankPullLogic: tanks split over the commanded pack.
            Unit* anchor = ai->GetUnit(guid);
            if (anchor && event.getOwner() && event.getOwner()->isRealPlayer() && IsTankPullLogicActive(ai))
            {
                Unit* packTarget = SelectTankPullLogicTarget(ai, anchor, TankPullLogicUsable(), "attack");
                if (!packTarget)
                {
                    ai->TellError(requester, "No free tank target near your target");
                    return false;
                }
                guid = packTarget->GetObjectGuid();
            }

            if (Attack(requester, ai->GetUnit(guid)))
            {
                SET_AI_VALUE(ObjectGuid, "attack target", guid);
                if (event.getOwner() && event.getOwner()->isRealPlayer())
                    SET_AI_VALUE(ObjectGuid, "commanded attack target", guid);
                // Attack is a reaction; its duration does not replace a previous
                // ordinary-engine movement wait. Wake only after valid engagement.
                if (wakeOnSuccess && ai->CanWakeForExplicitAttack())
                    ai->ForceImmediateInternalUpdate();
                return true;
            }
        }
        else if (verbose)
        {
            ai->TellError(requester, "You have no target");
        }
    }

    return false;
}

bool AttackRTITargetAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    const bool wakeOnSuccess = event.getOwner() && event.getOwner()->isRealPlayer() &&
        ai->CanWakeForExplicitAttack();
    Unit* rtiTarget = AI_VALUE(Unit*, "rti target");

    if (rtiTarget && rtiTarget->IsInWorld() && rtiTarget->GetMapId() == bot->GetMapId())
    {
        // AiPlayerbot.TankPullLogic: tanks split over the commanded pack.
        if (event.getOwner() && event.getOwner()->isRealPlayer() && IsTankPullLogicActive(ai))
        {
            rtiTarget = SelectTankPullLogicTarget(ai, rtiTarget, TankPullLogicUsable(), "attack rti");
            if (!rtiTarget)
            {
                ai->TellError(requester, "No free tank target near my rti target");
                return false;
            }
        }

        if (Attack(requester, rtiTarget))
        {
            SET_AI_VALUE(ObjectGuid, "attack target", rtiTarget->GetObjectGuid());
            if (event.getOwner() && event.getOwner()->isRealPlayer())
                SET_AI_VALUE(ObjectGuid, "commanded attack target", rtiTarget->GetObjectGuid());
            if (wakeOnSuccess && ai->CanWakeForExplicitAttack())
                ai->ForceImmediateInternalUpdate();
            return true;
        }
    }
    else
    {
        ai->TellError(requester, "I dont see my rti attack target");
    }

    return false;
}

bool AttackMyTargetAction::isUseful()
{
    return !ai->ContainsStrategy(STRATEGY_TYPE_HEAL) || ai->HasStrategy("offdps", BotState::BOT_STATE_COMBAT);
}

bool AttackRTITargetAction::isUseful()
{
    return !ai->ContainsStrategy(STRATEGY_TYPE_HEAL) || ai->HasStrategy("offdps", BotState::BOT_STATE_COMBAT);
}

bool AttackAction::Attack(Player* requester, Unit* target)
{
    if (!Karazhan::AttumenAllowsAttack(ai, target)) return false;
    if (!Karazhan::NetherspiteAllowsAttack(ai, target)) return false;
    if (!Karazhan::PrinceAllowsAttack(ai, target)) return false;
    if (!GruulsLair::MaulgarAllowsAttack(ai, target)) return false;
    if (!GruulsLair::GruulAllowsAttack(ai, target)) return false;
    if (!Magtheridon::MagAllowsAttack(ai, target)) return false;
    if (!HellfireWarder::WarderAllowsAttack(ai, target)) return false;
    if (!Karazhan::AranAllowsAttack(ai, target)) return false;
    if (!Karazhan::IllhoofAllowsAttack(ai, target)) return false;
    if (!Karazhan::CuratorAllowsAttack(ai, target)) return false;
    if (!Karazhan::MaidenAllowsAttack(ai, target)) return false;
    if (!Karazhan::NightbaneAllowsAttack(ai, target)) return false;
    if (!Karazhan::FleshbeastAllowsAttack(ai, target)) return false;
    if (!OutlandWorldBoss::AllowsAttack(ai, target)) return false;
    if (!Serpentshrine::AllowsAttack(ai, target)) return false;
    if (!TempestKeep::AllowsAttack(ai, target)) return false;
    if (!RaidTrashCc::AllowsAttack(ai, target)) return false;
    if (IsOfftankSkullTarget(ai, target)) return false;
    MotionMaster &mm = *bot->GetMotionMaster();
	if (mm.GetCurrentMovementGeneratorType() == TAXI_MOTION_TYPE || (bot->IsFlying() && WorldPosition(bot).currentHeight() > 10.0f))
    {
        if (verbose)
        {
            ai->TellPlayerNoFacing(requester, "I cannot attack in flight");
        }

        return false;
    }

    if (IsTargetValid(requester, target))
    {
        // 3 Nov 2026 (arena /10): the arena opening rush rides the mount toward the enemy, but the
        // "attack arena kill target" action dismounted it here every time and the mount opener then
        // recast the mount (mount/dismount loop, bots never arrived). While the opener still wants
        // the mount (no enemy within 30 y in LOS, not in combat) keep it and only select the target.
        bool const arenaRush = bot->IsMounted() && bot->InArena() && !bot->IsFlying() && ArenaBrain::MountOpener(ai);

        // Before:
        // if (bot->IsMounted() && (sServerFacade.GetDistance2d(bot, target) <= sPlayerbotAIConfig.sightDistance || bot->IsFlying()))
        if (!arenaRush && bot->IsMounted() && (sServerFacade.GetDistance2d(bot, target) <= sPlayerbotAIConfig.sightDistance || bot->IsFlying()))
        {
            ai->Unmount();

            if (bot->IsFlying())
            {
                return true;
            }
        }

        ObjectGuid guid = target->GetObjectGuid();
        bot->SetSelectionGuid(target->GetObjectGuid());

        Unit* oldTarget = AI_VALUE(Unit*, "current target");
        if(oldTarget)
        {
            SET_AI_VALUE(Unit*, "old target", oldTarget);
        }

        SET_AI_VALUE(Unit*, "current target", target);
        AI_VALUE(LootObjectStack*, "available loot")->Add(guid);

        // Mounted rush: target chosen, no melee/pet engage yet (that would dismount); tactics keep riding.
        if (arenaRush)
            return true;

        WaitForAttackStrategy* strategy = WaitForAttackStrategy::Get(ai);
        bool isWaitingForAttack = false;
        if (strategy)
            isWaitingForAttack = strategy->ShouldWait(ai);

        // Pet attack dispatch must not depend on a wait-for-attack strategy
        // being installed. Ordinary dps assist uses this action too, and most
        // groups have no such strategy; previously their pets were never sent
        // to the freshly acquired target.
        Pet* pet = bot->GetPet();
        if (pet)
        {
            UnitAI* creatureAI = ((Creature*)pet)->AI();
            if (creatureAI)
            {
                // Don't send the pet to attack if the bot is waiting for attack
                // Previously this pet dispatch had no SSC encounter check.
                // 2026-12-02: pets never attack Hydross (Serpentshrine::HydrossPetAllowed).
                // 2026-12-03: and never a Coilfang Strider at Lady Vashj (Serpentshrine::VashjPetAllowed).
                if (Serpentshrine::LeotherasPetAllowed(ai, target) && Serpentshrine::HydrossPetAllowed(ai, target) &&
                    Serpentshrine::VashjPetAllowed(ai, target) &&
                    !GruulsLair::GruulPetUnsafe(ai) &&
                    ArenaBrain::PetAttackAllowed(ai, target) && !isWaitingForAttack &&
                    (!ai->HasStrategy("stay", BotState::BOT_STATE_COMBAT) || AI_VALUE2(float, "distance", "current target") < ai->GetRange("spell")))
                {
                    // Reset the pet state if no master
                    if (creatureAI->GetReactState() == REACT_PASSIVE && !ai->GetMaster() &&
                        !(bot->getClass() == CLASS_WARLOCK && ArenaBrain::Active(ai)))
                    {
                        creatureAI->SetReactState(REACT_DEFENSIVE);
                    }
                    else
                    {
                        // If we're done waiting to attack and there's mobs to cc, we can't use defensive/aggressive
                        // because non passive pets will ignore our cc
                        // Therefore, we'll keep passive so we can only attack the current target specifically
                        // In other words, pet only attacks what owner can attack
                        Unit* ccTarget = AI_VALUE(Unit*, "rti cc target");
                        // 25 Oct 2026: never command the pet onto a target held by breakable CC (trap, Sap, Polymorph).
                        // 2026-12-01: also never send melee pets into Longbow (0..8 yd threat wipe) or Capernian (10 yd Arcane Burst).
                        if ((!ccTarget || (ccTarget && target->GetObjectGuid() != ccTarget->GetObjectGuid())) &&
                            !target->HasBreakableByDamageCrowdControlAura() &&
                            target->GetEntry() != ai::KaelthasPolicy::NPC_LONGBOW &&
                            target->GetEntry() != ai::KaelthasPolicy::NPC_CAPERNIAN)
                        {
                            constexpr uint32 PET_IMP = 416;
                            constexpr uint32 PHASE_SHIFT = 4511;
                            if (!(bot->getClass() == CLASS_WARLOCK &&
                                pet->AI() && pet->AI()->HasReactState(REACT_PASSIVE) &&
                                pet->GetEntry() == PET_IMP && pet->HasAura(PHASE_SHIFT)))
                            {
                                // Send pet action packet
                                const ObjectGuid& petGuid = pet->GetObjectGuid();
                                const ObjectGuid& targetGuid = target->GetObjectGuid();
                                const uint8 flag = ACT_COMMAND;
                                const uint32 spellId = COMMAND_ATTACK;
                                const uint32 command = (flag << 24) | spellId;

                                WorldPacket data(CMSG_PET_ACTION);
                                data << petGuid;
                                data << command;
                                data << targetGuid;
                                bot->GetSession()->HandlePetAction(data);
                            }
                        }
                    }
                }
                else if (strategy)
                {
                    strategy->SetPetReactState(creatureAI->GetReactState() != REACT_PASSIVE ? creatureAI->GetReactState() : REACT_PASSIVE);
                    creatureAI->SetReactState(REACT_PASSIVE);

                    // Send pet action packet
                    const ObjectGuid& petGuid = pet->GetObjectGuid();
                    const uint8 flag = ACT_REACTION;
                    const uint32 spellId = REACT_PASSIVE;
                    const uint32 data = (flag << 24) | spellId;

                    WorldPacket packet(CMSG_PET_ACTION);
                    packet << petGuid;
                    packet << data;
                    packet << uint64(0);
                    bot->GetSession()->HandlePetAction(packet);
                    bot->PetSpellInitialize();
                }
            }
        }

        if (ai->CanMove() && !sServerFacade.IsInFront(bot, target, sPlayerbotAIConfig.sightDistance, CAST_ANGLE_IN_FRONT))
        {
            // The in-place facing spline would replace a running Orb dodge.
            // 2026-11-28 (Lurker seventh pass): the same spline cancelled Lurker ring runs and dodges.
            sServerFacade.SetFacingTo(bot, target, TempestKeep::VoidReaverMoving(ai) || Serpentshrine::LurkerMoving(ai) ||
                Serpentshrine::LeotherasMoving(ai) || Serpentshrine::VashjMoving(ai));
        }

        bool result = true;

        // Don't attack target if it is waiting for attack or in stealth
        // Before: if (!ai->HasStrategy("stealthed", BotState::BOT_STATE_COMBAT) && !isWaitingForAttack)
        // The "stealthed" strategy lingers until "check stealth" runs; after an opener
        // has already broken stealth that suppressed auto-attack (arena rogue, 2026-10-19).
        bool const stealthed = ai->HasStrategy("stealthed", BotState::BOT_STATE_COMBAT) && bot->HasStealthAura();
        if (!stealthed && !isWaitingForAttack)
        {
            ai->PlayAttackEmote(1);
            result = bot->Attack(target, !ai->IsRanged(bot) || (sServerFacade.GetDistance2d(bot, target) < 5.0f));
        }

        if (result)
        {
            // Force change combat state to have a faster reaction time
            ai->OnCombatStarted();
        }

        return result;
    }

    return false;
}

bool AttackAction::IsTargetValid(Player* requester, Unit* target)
{
    if (!target)
    {
        if (verbose) 
        {
            ai->TellPlayerNoFacing(requester, "I have no target");
        }

        return false;
    }
    else if (sServerFacade.IsFriendlyTo(bot, target))
    {
        if (verbose)
        {
            std::ostringstream msg;
            msg << target->GetName();
            msg << " is friendly to me";
            ai->TellPlayerNoFacing(requester, msg.str());
        }

        return false;
    }
    else if (PlayerbotAI::IsGroupMember(bot, target) && (!bot->duel || bot->duel->opponent != target) &&
        !(target->HasCharmer() && bot->CanAttack(target)))
    {
        if (verbose)
        {
            std::ostringstream msg;
            msg << target->GetName();
            msg << " is in my group";
            ai->TellPlayerNoFacing(requester, msg.str());
        }

        return false;
    }
    else if (sServerFacade.UnitIsDead(target))
    {
        if (verbose)
        {
            std::ostringstream msg;
            msg << target->GetName();
            msg << " is dead";
            ai->TellPlayerNoFacing(requester, msg.str());
        }

        return false;
    }
    // verbose == explicit player command (attack my target / attack rti target): allow long raid pulls.
    // 1 Nov 2026 (Doomwalker pull 15:35): after five Overrun charges he stood 66 yd from Jedut, past
    // AiPlayerbot.SightDistance (60). `world boss coordinate` failed here every 2 s, so with no current
    // target there was no taunt, no reach and no attack for 20 s while he killed casters.
    else if (sServerFacade.GetDistance2d(bot, target) > (verbose || OutlandWorldBoss::IsEngagedBoss(ai, target) ?
        sPlayerbotAIConfig.explicitAttackDistance : sPlayerbotAIConfig.sightDistance))
    {
        if (verbose)
        {
            std::ostringstream msg;
            msg << target->GetName();
            msg << " is too far away";
            ai->TellPlayerNoFacing(requester, msg.str());
        }

        return false;
    }

    return true;
}

std::function<bool(Unit*)> AttackAction::TankPullLogicUsable()
{
    return [this](Unit* unit)
    {
        return unit && unit->IsInWorld() && unit->GetMapId() == bot->GetMapId() &&
            !IsOfftankSkullTarget(ai, unit) &&
            !sServerFacade.IsFriendlyTo(bot, unit) &&
            !PlayerbotAI::IsGroupMember(bot, unit) &&
            !sServerFacade.UnitIsDead(unit) &&
            sServerFacade.GetDistance2d(bot, unit) <= sPlayerbotAIConfig.explicitAttackDistance;
    };
}

bool AttackDuelOpponentAction::isUseful()
{
    return AI_VALUE(Unit*, "duel target");
}

bool AttackDuelOpponentAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    return Attack(requester, AI_VALUE(Unit*, "duel target"));
}
