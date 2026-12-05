#pragma once
#include "GenericActions.h"

namespace ai
{
    class BuffAction : public ChatCommandAction
    {
    public:
        BuffAction(PlayerbotAI* ai) : ChatCommandAction(ai, "buff") {}

#ifdef GenerateBotHelp
        virtual std::string GetHelpName() { return "buff"; }
        virtual std::string GetHelpDescription()
        {
            return "This command list the items that provide some kind of buff when used\n"
                   "Included are things like flags, scrolls and food.";
        }
        virtual std::vector<std::string> GetUsedActions() { return {}; }
        virtual std::vector<std::string> GetUsedValues() { return {}; }
#endif 
        virtual bool Execute(Event& event) override;
        virtual bool isUsefulWhenStunned() override { return true; }

    private:
        void TellHeader(uint32 subClass, Player* requester);
    };

    // "rebuff": strip this bot's own long buffs from itself and nearby party/raid members so the
    // standard buff logic recasts them (see PlayerbotAI::StartRebuff).
    class RebuffAction : public ChatCommandAction
    {
    public:
        RebuffAction(PlayerbotAI* ai) : ChatCommandAction(ai, "rebuff") {}

#ifdef GenerateBotHelp
        virtual std::string GetHelpName() { return "rebuff"; }
        virtual std::string GetHelpDescription()
        {
            return "This command makes the bot recast all of its buffs on itself and on\n"
                   "party and raid members, even if they are already buffed.\n"
                   "Forms, stances, auras and other permanent effects are left alone.";
        }
        virtual std::vector<std::string> GetUsedActions() { return {}; }
        virtual std::vector<std::string> GetUsedValues() { return {}; }
#endif
        virtual bool Execute(Event& event) override;
        virtual bool isUsefulWhenStunned() override { return true; }
    };
}
