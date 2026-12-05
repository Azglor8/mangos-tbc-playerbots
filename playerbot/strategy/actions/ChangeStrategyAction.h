#pragma once
#include "GenericActions.h"
#include <string_view>

namespace ai
{
	class ChangeCombatStrategyAction : public ChatCommandAction
    {
	public:
		ChangeCombatStrategyAction(PlayerbotAI* ai, std::string name = "co") : ChatCommandAction(ai, name) {}
        virtual bool Execute(Event& event) override;
        virtual bool isUsefulWhenStunned() override { return true; }
    };

    class ChangeNonCombatStrategyAction : public ChatCommandAction
    {
    public:
        ChangeNonCombatStrategyAction(PlayerbotAI* ai, std::string name = "nc") : ChatCommandAction(ai, name) {}
        static bool IsHydrossGearCommand(std::string_view text);
        // 2026-12-02: same as "nc +hydross gear frost|nature" / "nc -hydross gear" from requester.
        static bool ApplyHydrossGear(PlayerbotAI* ai, Player* requester, std::string const& order);
        static bool IsFireGearCommand(std::string_view text) { return text == "+firegear" || text == "-firegear"; }
        static bool IsFireGearActive(PlayerbotAI* ai);
        static bool EnableFireGear(PlayerbotAI* ai, Player* requester = nullptr);
        // Restores a warlock's nc +firegear kit once it has fought and left combat.
        static void UpdateFireGear(PlayerbotAI* ai);
        virtual bool Execute(Event& event) override;
        virtual bool isUsefulWhenStunned() override { return true; }
    };

    class ChangeDeadStrategyAction : public ChatCommandAction
    {
    public:
        ChangeDeadStrategyAction(PlayerbotAI* ai, std::string name = "de") : ChatCommandAction(ai, name) {}
        virtual bool Execute(Event& event) override;
        virtual bool isUsefulWhenStunned() override { return true; }
    };

    class ChangeReactionStrategyAction : public ChatCommandAction
    {
    public:
        ChangeReactionStrategyAction(PlayerbotAI* ai, std::string name = "react") : ChatCommandAction(ai, name) {}
        virtual bool Execute(Event& event) override;
        virtual bool isUsefulWhenStunned() override { return true; }
    };

    class ChangeAllStrategyAction : public ChatCommandAction
    {
    public:
        ChangeAllStrategyAction(PlayerbotAI* ai, std::string name = "change strategy from all", std::string strategy = "") : ChatCommandAction(ai, name), strategy(strategy) {}
        virtual bool Execute(Event& event) override;
        virtual bool isUsefulWhenStunned() override { return true; }

    private:
        std::string strategy;
    };
}
