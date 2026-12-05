#pragma once

#include "SeeSpellAction.h"
#include "playerbot/strategy/values/RTSCValues.h"

namespace ai
{    
    #define RTSC_MOVE_SPELL 30758 //Aedm (Awesome Energetic do move)

    class RTSCAction : public SeeSpellAction, public Qualified
    {
    public:
        RTSCAction(PlayerbotAI* ai) : SeeSpellAction(ai, "rtsc"), Qualified() {}
        virtual bool Execute(Event& event) override;

        // A command is what arms an order, so it cannot depend on one already
        // being armed or on the optional rtsc strategy (see SeeSpellAction::isUseful).
        virtual bool isUseful() override { return true; }

        static void StartActiveMove(PlayerbotAI* botAi, WorldPosition destination);
        static void CancelActiveMove(PlayerbotAI* botAi);
    };

    // Drives an rtsc go <mouseover> order until the bot arrives. A one-shot MoveTo
    // is replaced by the next combat or follow movement.
    class RTSCActiveMoveAction : public MovementAction
    {
    public:
        RTSCActiveMoveAction(PlayerbotAI* ai) : MovementAction(ai, "rtsc active move") {}
        virtual bool Execute(Event& event) override;

        virtual bool isPossible() override { return true; }
        virtual bool isUseful() override { return true; }
    };
}
