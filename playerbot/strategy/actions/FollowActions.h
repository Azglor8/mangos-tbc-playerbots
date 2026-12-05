#pragma once

#include "playerbot/strategy/Action.h"
#include "MovementActions.h"

namespace ai
{
	class FollowAction : public MovementAction {
	public:
		FollowAction(PlayerbotAI* ai, std::string name = "follow") : MovementAction(ai, name) {}
		virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
        virtual bool CanDeadFollow(Unit* target);
	};

	class StopFollowAction : public MovementAction {
	public:
		StopFollowAction(PlayerbotAI* ai, std::string name = "stop follow") : MovementAction(ai, name) {}
		virtual bool Execute(Event& event) override { ai->StopMoving(); return true; }
        virtual bool isUseful() override;
	};

    class FleeToMasterAction : public FollowAction {
    public:
        FleeToMasterAction(PlayerbotAI* ai) : FollowAction(ai, "flee to master") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    };

    // Retreat to the real player while ignoring mobs, sidestepping hostile packs on the way.
    class PartyRetreatAction : public MovementAction {
    public:
        PartyRetreatAction(PlayerbotAI* ai) : MovementAction(ai, "party flee to master") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    };

    // Staged Outland travel (2026-09-07): grant Outland flight points, stage in
    // Shattrath, then let the travel-node graph taxi the bot to the player.
    class StagedOutlandTravelAction : public MovementAction {
    public:
        StagedOutlandTravelAction(PlayerbotAI* ai) : MovementAction(ai, "staged outland travel") {}

        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;

    private:
        WorldPosition GetShattrathStagingPoint();
    };

}
