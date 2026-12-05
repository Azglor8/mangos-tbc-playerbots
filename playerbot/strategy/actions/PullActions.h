#pragma once
#include "GenericSpellActions.h"
#include "GenericActions.h"

namespace ai
{
    class PullRequestAction : public ChatCommandAction
    {
    public:
        PullRequestAction(PlayerbotAI* ai, std::string name) : ChatCommandAction(ai, name) {}

    protected:
        virtual bool Execute(Event& event) override;
        virtual Unit* GetTarget(Event& event) = 0;
    };

    class PullMyTargetAction : public PullRequestAction
    {
    public:
        PullMyTargetAction(PlayerbotAI* ai) : PullRequestAction(ai, "pull my target") {}
    
    private:
        Unit* GetTarget(Event& event) override;
    };

    class PullRTITargetAction : public PullRequestAction
    {
    public:
        PullRTITargetAction(PlayerbotAI* ai) : PullRequestAction(ai, "pull rti target") {}

    private:
        Unit* GetTarget(Event& event) override;
    };

    class PullStartAction : public Action
    {
    public:
        PullStartAction(PlayerbotAI* ai, std::string name = "pull start") : Action(ai, name) {}
        bool Execute(Event& event) override;
        NextAction** getContinuers() override;
    };

    class PullAction : public CastSpellAction
    {
    public:
        PullAction(PlayerbotAI* ai, std::string name = "pull action");
        bool Execute(Event& event) override;
        bool isPossible() override;
    private:
        void InitPullAction();
        std::string GetTargetName() override { return "pull target"; }
        std::string GetReachActionName() override { return "reach pull"; }
    };

    class PullEndAction : public Action
    {
    public:
        PullEndAction(PlayerbotAI* ai, std::string name = "pull end") : Action(ai, name) {}
        bool Execute(Event& event) override;
    };

    bool DispatchPullHunter(PlayerbotAI* receiverAi, Player& fromPlayer);
    void ClearPullHunter(PlayerbotAI* ai);

    class PullHunterAction : public ChatCommandAction
    {
    public:
        PullHunterAction(PlayerbotAI* ai) : ChatCommandAction(ai, "pullhunter") {}
        bool Execute(Event& event) override;
    };

    class PullHunterRetryTrigger : public Trigger
    {
    public:
        PullHunterRetryTrigger(PlayerbotAI* ai) : Trigger(ai, "pullhunter retry") {}
        bool IsActive() override;
    };

    class PullHunterRetryAction : public MovementAction
    {
    public:
        PullHunterRetryAction(PlayerbotAI* ai) : MovementAction(ai, "pullhunter retry") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override;
    };
}
