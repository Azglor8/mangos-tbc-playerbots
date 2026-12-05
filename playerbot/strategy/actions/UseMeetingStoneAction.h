#pragma once
#include "MovementActions.h"

namespace ai
{
    class SummonAction : public MovementAction
    {
    public:
        SummonAction(PlayerbotAI* ai, std::string name = "summon") : MovementAction(ai, name) {}
        bool isPossible() override { return true; }
        bool isUseful() override { return true; }
        bool isUsefulWhenStunned() override { return true; }
        virtual bool Execute(Event& event) override;

    protected:
        bool Teleport(Player* requester, Player *summoner, Player *player);
        bool SummonUsingGos(Player* requester, Player *summoner, Player *player);
        bool SummonUsingNpcs(Player* requester, Player *summoner, Player *player);
    };

    class UseMeetingStoneAction : public SummonAction
    {
    public:
        UseMeetingStoneAction(PlayerbotAI* ai) : SummonAction(ai, "use meeting stone") {}
        virtual bool Execute(Event& event) override;
    };

    // Helps activate the temporary ritual object created by a Warlock or a
    // summoning stone.  This deliberately uses the ordinary game-object
    // opcode, so the core remains responsible for all ritual validation.
    class AssistSummoningRitualAction : public MovementAction
    {
    public:
        AssistSummoningRitualAction(PlayerbotAI* ai) : MovementAction(ai, "assist summoning ritual") {}
        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        GameObject* FindEligibleRitual();
        ObjectGuid assistedRitual;
    };

    class AcceptSummonAction : public Action
    {
    public:
        AcceptSummonAction(PlayerbotAI* ai) : Action(ai, "accept summon") {}
        virtual bool Execute(Event& event) override;
    };
}
