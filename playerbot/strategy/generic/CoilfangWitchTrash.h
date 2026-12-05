#pragma once

#include "playerbot/strategy/Multiplier.h"
#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/actions/MovementActions.h"

class WorldPacket;

// Coilfang Fathom-Witch pulls (SSC), 2026-12-03. Always on in map 548 through DungeonStrategy.
// Melee DPS bots stay out of Shadow Nova until every engaged witch has used it once; the kill
// order (witches first, one at a time) is in SerpentshrineTrashPolicy.h.
namespace ai
{
    namespace CoilfangWitchTrash
    {
        // SMSG_SPELL_GO as received by any bot: records a witch's Shadow Nova.
        void ObserveSpellGo(Player* bot, WorldPacket const& packet);
        // True while this melee DPS bot must not close in.
        bool HoldingMelee(PlayerbotAI* ai);
    }

    class CoilfangWitchNovaTrigger : public Trigger
    {
    public:
        CoilfangWitchNovaTrigger(PlayerbotAI* ai) : Trigger(ai, "coilfang witch nova", 1) {}
        bool IsActive() override;
    };

    class CoilfangWitchNovaAction : public MovementAction
    {
    public:
        CoilfangWitchNovaAction(PlayerbotAI* ai) : MovementAction(ai, "coilfang witch nova") {}
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event&) override;
    };

    // No approach (movement or gap closer) while the hold is on.
    class CoilfangWitchNovaMultiplier : public Multiplier
    {
    public:
        CoilfangWitchNovaMultiplier(PlayerbotAI* ai) : Multiplier(ai, "coilfang witch nova") {}
        float GetValue(Action* action) override;
    };
}
