
#include "playerbot/playerbot.h"
#include "FollowActions.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/Formations.h"
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "playerbot/strategy/values/HazardsValue.h"
#include "AI/BaseAI/CreatureAI.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/LootObjectStack.h"
#include "playerbot/PlayerbotFactory.h"
#include "Server/DBCStores.h"

using namespace ai;

bool FollowAction::Execute(Event& event)
{
    bool moved = false;
    Unit* followTarget = AI_VALUE(Unit*, "follow target");
    Formation* formation = AI_VALUE(Formation*, "formation");

    if (ai->IsSafe(followTarget))
    {
        if (formation)
        {
            WorldLocation loc = formation->GetLocation();
            if (!Formation::IsNullLocation(loc) && loc.mapid != -1)
            {
                moved = Follow(followTarget, formation->GetOffset(), formation->GetAngle());
            }
        }
    }
    else
        moved = Follow(followTarget, 0, 0);

    return moved;
}

bool FollowAction::isUseful()
{
    if (!ai->CanMove())
        return false;

    float distance = 0;
    Unit* followTarget = AI_VALUE(Unit*, "follow target");
    Formation* formation = AI_VALUE(Formation*, "formation");

    if (followTarget && followTarget->IsPlayer())
    {
        if (AI_VALUE(GuidPosition, "rpg target") && CanFreeMoveValue::CanFreeMoveTo(ai, AI_VALUE(GuidPosition, "rpg target")))
        {
            return false;
        }
    }

    if (followTarget)
    {
        if (followTarget->IsTaxiFlying() || !CanDeadFollow(followTarget) || followTarget->GetGUIDLow() == bot->GetGUIDLow())
        {
            return false;
        }
    }

    if (followTarget)
    {
#ifndef MANGOSBOT_ZERO
        if (bot->IsFreeFlying() || bot->IsFlying() || bot->IsSwimming())
            distance = sServerFacade.GetDistance(bot, followTarget);
        else
#endif
        distance = sServerFacade.GetDistance2d(bot, followTarget);
    }
    else
    {
        WorldLocation loc = formation->GetLocation();
        if (Formation::IsNullLocation(loc) || bot->GetMapId() != loc.mapid)
        {
            return false;
        }
#ifndef MANGOSBOT_ZERO
        if (bot->IsFreeFlying() || bot->IsFlying() || bot->IsSwimming())
            distance = sServerFacade.GetDistance(bot, loc.coord_x, loc.coord_y, loc.coord_z);
        else
#endif
        distance = sServerFacade.GetDistance2d(bot, loc.coord_x, loc.coord_y);
    }

    if (sServerFacade.IsDistanceGreaterThan(distance, sPlayerbotAIConfig.sightDistance))
    {
        return true;
    }

    // maybe jump is faster?
    if (ai->HasStrategy("follow jump", BotState::BOT_STATE_NON_COMBAT) && ai->AllowActivity())
    {
        return true;
    }

    // A follow movement generator is already responsible for tracking its
    // target as that target moves.  GetChaseTarget() is not reliable for a
    // FOLLOW_MOTION_TYPE generator in this TBC core, so it made a stationary
    // bot repeatedly replace an active follow generator every update.  On
    // uneven geometry this appears as a visible up/down or side-to-side
    // shuffle.  Read the generator's actual target directly instead.
    if (followTarget &&
        bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == FOLLOW_MOTION_TYPE &&
        bot->GetMotionMaster()->GetCurrent() &&
        bot->GetMotionMaster()->GetCurrent()->GetCurrentTarget() == followTarget)
    {
        return false;
    }

    return true;
}

bool FollowAction::CanDeadFollow(Unit* target)
{
    //Move to corpse when dead and player is alive or not a ghost.
    if (!sServerFacade.IsAlive(bot) && (sServerFacade.IsAlive(target) || !target->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST)))
    {
        return false;
    }
    
    return true;
}

bool StopFollowAction::isUseful()
{
    if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() != FOLLOW_MOTION_TYPE)
        return false;

    if (sServerFacade.GetChaseTarget(bot) && !sServerFacade.GetChaseTarget(bot)->IsPlayer() && sServerFacade.GetChaseTarget(bot)->IsMoving())
        return false;

    return true;
}

bool FleeToMasterAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    Unit* fTarget = AI_VALUE(Unit*, "master target");
    bool canFollow = Follow(fTarget);
    if (!canFollow)
    {
        //SetDuration(5000);
        return false;
    }

    WorldPosition targetPos(fTarget);
    WorldPosition bosPos(bot);
    float distance = bosPos.fDist(targetPos);


    uint32 scale = 5;
    if (bot->GetGroup() && bot->GetGroup()->GetMembersCount() > 5)
        scale = bot->GetGroup()->GetMembersCount();
        

    if (distance > sPlayerbotAIConfig.reactDistance && bot->IsInCombat())
    {
        if (!urand(0, scale))
            ai->TellPlayerNoFacing(requester, "I'm heading to your location but I'm in combat", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
            //ai->TellPlayer(BOT_TEXT("wait_travel_combat"), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }
    else if (distance < sPlayerbotAIConfig.reactDistance * 3)
    {
        if (!urand(0, scale))
            ai->TellPlayerNoFacing(requester, BOT_TEXT("wait_travel_close"), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }
    else if (distance < 1000)
    {
        if (!urand(0, scale*4))
            ai->TellPlayerNoFacing(requester, BOT_TEXT("wait_travel_medium"), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }
    else
        if (!urand(0, scale*6))
            ai->TellPlayerNoFacing(requester, BOT_TEXT("wait_travel_medium"), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
           
    SetDuration(3000U);
    return true;
}

bool FleeToMasterAction::isUseful()
{
    if (!ai->CanMove())
        return false;

    if (!ai->GetGroupMaster())
        return false;

    if (ai->GetGroupMaster() == bot)
        return false;

    Unit* target = AI_VALUE(Unit*, "current target");

    if (target && ai->GetGroupMaster()->HasTarget(target->GetObjectGuid()))
        return false;

    if (!(ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) ||
      ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT)))
        return false;

    Unit* fTarget = AI_VALUE(Unit*, "master target");
    
    if (!CanDeadFollow(fTarget))
        return false;

    if (fTarget && fTarget->IsPlayer())
    {
        if (AI_VALUE(GuidPosition, "rpg target") && CanFreeMoveValue::CanFreeMoveTo(ai, AI_VALUE(GuidPosition, "rpg target")))
            return false;
    }

    LootObject loot = AI_VALUE(LootObject, "loot target");
    if (loot.IsLootPossible(bot))
        return false;

    return true;
}

bool PartyRetreatAction::Execute(Event& event)
{
    Player* master = ai->GetMaster();
    if (!master || master == bot || !sServerFacade.IsAlive(master))
        return false;

    // Ignore the mobs: stop attacking and let the pet disengage.
    // Before:
    // (ordinary follow/combat actions kept the bot engaged, so it fought or
    //  walked straight through hostile packs while the player moved on)
    bot->AttackStop();

    Pet* pet = bot->GetPet();
    if (pet && pet->IsAlive())
    {
        // Before:
        // if (Creature* petCreature = pet->ToCreature())
        // {
        //     if (petCreature->AI())
        //         petCreature->AI()->SetReactState(REACT_PASSIVE);
        // }
        if (pet->AI())
            pet->AI()->SetReactState(REACT_PASSIVE);

        pet->AttackStop();
    }

    // Mark nearby hostiles that are not attacking the bot as hazards, so the route to the
    // player sidesteps them (DispatchMovement applies GeneratePathAvoidingHazards on the path).
    for (auto& guid : AI_VALUE(std::list<ObjectGuid>, "possible targets"))
    {
        Unit* unit = ai->GetUnit(guid);
        if (!unit || !sServerFacade.IsAlive(unit) || unit->GetVictim() == bot)
            continue;

        const float radius = std::max(unit->GetAttackDistance(bot), 10.0f);
        SET_AI_VALUE(Hazard, "add hazard", Hazard(guid, 5, radius));
    }

    // Run to the player; the movement path avoids the hazards registered above.
    return MoveTo(master);
}

bool PartyRetreatAction::isUseful()
{
    if (!ai->CanMove())
        return false;

    // Only for bots grouped with a real (non-bot) player.
    if (!ai->HasRealPlayerMaster())
        return false;

    Player* master = ai->GetMaster();
    if (!master || master == bot || master->GetPlayerbotAI() || !sServerFacade.IsAlive(master))
        return false;

    if (bot->GetMapId() != master->GetMapId() || bot->IsBeingTeleported())
        return false;

    // Keep custom dungeon/raid strategies untouched.
    if (bot->GetMap()->IsDungeon() || bot->GetMap()->IsRaid())
        return false;

    // Only retreat while engaged (attacked or in combat) ...
    if (!bot->IsInCombat() && !AI_VALUE(bool, "has attackers"))
        return false;

    // ... and only when the player is at least 200 yards away (left the bot behind).
    // Before:
    // return sServerFacade.IsDistanceGreaterThan(sServerFacade.GetDistance2d(bot, master), sPlayerbotAIConfig.sightDistance);
    return sServerFacade.IsDistanceGreaterOrEqualThan(sServerFacade.GetDistance2d(bot, master), 200.0f);
}

// ============================================================================
// Staged Outland travel (2026-09-07)
//
// Behaviour: level 70 party bot + real player master in the Outland overworld
// (map 530) + bot far away -> grant the faction's Outland flight points, stage
// the bot next to the Shattrath flight master (the Outland taxi node nearest
// the Shattrath centre), then hand movement back to the ordinary follow chain
// (MovementAction::Follow -> MoveTo2 -> ResolveMovePath), which routes through
// the travel-node graph: taxi (UseTaxi) or teleport-stepping (MinimalMove).
// Combat avoidance en route is handled by the existing "party retreat" combat
// trigger (2026-09-04).
// ============================================================================

WorldPosition StagedOutlandTravelAction::GetShattrathStagingPoint()
{
    // Resolved once: the Outland overworld taxi node nearest the Shattrath
    // centre (-2050, 5290, -38; verified coordinates from the 2026-09-05
    // Shattrath neutral auctioneer work). The DBC node position sits at the
    // flight master, so staging there lets UseTaxi find the NPC.
    static WorldPosition stagingPoint;

    if (!stagingPoint) // unset: default-constructed position has all-zero coords
    {
        WorldPosition const shattrathCentre(530, -2050.0f, 5290.0f, -38.0f);

        for (uint32 i = 1; i < sTaxiNodesStore.GetNumRows(); ++i)
        {
            TaxiNodesEntry const* taxiNode = sTaxiNodesStore.LookupEntry(i);
            if (!taxiNode)
                continue;

            WorldPosition nodePos(taxiNode);

            if (nodePos.getMapId() != 530 || !nodePos.isOverworld())
                continue;

            if (!stagingPoint || nodePos.distance(shattrathCentre) < stagingPoint.distance(shattrathCentre))
                stagingPoint = nodePos;
        }
    }

    return stagingPoint;
}

bool StagedOutlandTravelAction::isUseful()
{
    if (!ai->CanMove() || bot->IsBeingTeleported() || bot->IsTaxiFlying())
        return false;

    Player* master = ai->GetMaster();
    if (!master || master == bot || !sServerFacade.IsAlive(master))
        return false;

    // Different map (e.g. bot left in Azeroth) always needs staging travel.
    if (bot->GetMapId() != master->GetMapId())
        return true;

    return sServerFacade.IsDistanceGreaterThan(sServerFacade.GetDistance2d(bot, master), sPlayerbotAIConfig.outlandStagedTravelTriggerDistance);
}

bool StagedOutlandTravelAction::Execute(Event& event)
{
    Player* master = ai->GetMaster();
    if (!master || master == bot || !sServerFacade.IsAlive(master) || master->GetMapId() != 530)
        return false;

    if (bot->IsBeingTeleported() || bot->IsTaxiFlying())
        return false;

    // 1. Flight point knowledge: without the Outland nodes the travel graph has
    //    no route (the destination node must already be known, see
    //    TravelNode.cpp taxi link checks) - the exact cause of Cish standing
    //    still in Shattrath on 2026-09-07.
    if (sPlayerbotAIConfig.outlandStagedTravelLearnTaxiNodes)
        PlayerbotFactory::GrantOverworldTaxiNodes(bot, 530);

    // 2. Stage next to the Shattrath flight master when not already near it.
    //    Never teleport while engaged: combat handling belongs to "party retreat".
    WorldPosition stagingPos = GetShattrathStagingPoint();

    // 2026-09-07 anti-underground: taxi DBC nodes carry flight altitude; snap
    // the staging point to the real map height before teleporting.
    stagingPos = MovementAction::SnapToGround(stagingPos);

    // 2026-09-08 fix (bots teleported away from the master): staging is only
    // for bots that are NOT on the master's Outland map. Previously
    //     (bot->GetMapId() != 530 || distance(stagingPos) > StageRadius)
    // also yanked same-map bots (e.g. following in Nagrand) to Shattrath
    // whenever the master got >TriggerDistance away - the bots abandoned the
    // player and went "back the other way". Same-map bots now fall through to
    // Follow(), which routes them via the travel graph (taxi/walk).
    //
    // Before:
    // if (!bot->IsInCombat() && stagingPos &&
    //     (bot->GetMapId() != 530 || WorldPosition(bot).distance(stagingPos) > sPlayerbotAIConfig.outlandStagedTravelStageRadius))
    if (!bot->IsInCombat() && stagingPos && bot->GetMapId() != 530)
    {
        // Guard against oscillation: never re-stage more than once per 30 s.
        static std::map<uint32, time_t> nextStageAllowed;
        time_t now = time(0);

        auto it = nextStageAllowed.find(bot->GetGUIDLow());
        if (it != nextStageAllowed.end() && now < it->second)
            return false;

        nextStageAllowed[bot->GetGUIDLow()] = now + 30;

        ai->StopMoving();
        ai->Unmount();

        bot->TeleportTo(stagingPos.getMapId(), stagingPos.getX(), stagingPos.getY(), stagingPos.getZ(), stagingPos.getO());

        return true; // Teleport completes asynchronously; continue next tick.
    }

    // 3. Already staged: let the ordinary follow chain route through the
    //    travel-node graph (taxi to the flight point nearest the player).
    return Follow(master, 0, 0);
}

