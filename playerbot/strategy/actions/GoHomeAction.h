#pragma once
#include "GenericActions.h"

namespace ai
{
    // Custom TBC feature: the "gohome" chat command teleports a bot to
    // Shattrath City when it has reached the level 70 cap.
    class GoHomeAction : public ChatCommandAction
    {
    public:
        GoHomeAction(PlayerbotAI* ai) : ChatCommandAction(ai, "gohome") {}
        virtual bool Execute(Event& event) override;
    };
}
