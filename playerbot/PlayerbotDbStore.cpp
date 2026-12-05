
#include "playerbot/playerbot.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/PlayerbotFactory.h"
#include "PlayerbotDbStore.h"
#include <cstdlib>
#include <iostream>

#include "LootObjectStack.h"
#include "strategy/values/Formations.h"
#include "strategy/values/PositionValue.h"
INSTANTIATE_SINGLETON_1(PlayerbotDbStore);

using namespace ai;

void PlayerbotDbStore::Load(PlayerbotAI *ai, std::string preset)
{
    uint64 guid = ai->GetBot()->GetObjectGuid().GetRawValue();

    auto results = CharacterDatabase.PQuery("SELECT `key`,`value` FROM `ai_playerbot_db_store` WHERE `guid` = '%lu' AND `preset` = '%s'", guid, preset.c_str());
    if (results)
    {
        std::list<std::string> values;
        std::string coStrategies, ncStrategies, deadStrategies, reactStrategies;
        do
        {
            Field* fields = results->Fetch();
            std::string key = fields[0].GetString();
            std::string value = fields[1].GetString();
            if (key == "value") values.push_back(value);
            else if (key == "co") coStrategies = value;
            else if (key == "nc") ncStrategies = value;
            else if (key == "dead") deadStrategies = value;
            else if (key == "react") reactStrategies = value;
        } while (results->NextRow());

        // Only replace the default strategies of an engine when a usable saved list exists.
        // A preset holding only "value" rows (e.g. the LLM personality row written for named
        // characters) or an empty/chat-threat-only list must not wipe the class defaults,
        // otherwise a character joining a group ends up with just "chat, threat".
        auto hasSavedStrategies = [](std::string const& list)
        {
            size_t pos = 0;
            while (pos <= list.size())
            {
                size_t end = list.find(',', pos);
                if (end == std::string::npos)
                    end = list.size();
                std::string name = list.substr(pos, end - pos);
                if (!name.empty() && name[0] == '+')
                    name.erase(0, 1);
                if (!name.empty() && name != "chat" && name != "threat")
                    return true;
                pos = end + 1;
            }
            return false;
        };

        if (hasSavedStrategies(coStrategies))
        {
            ai->ClearStrategies(BotState::BOT_STATE_COMBAT);
            ai->ChangeStrategy("+chat", BotState::BOT_STATE_COMBAT);
            ai->ChangeStrategy(coStrategies, BotState::BOT_STATE_COMBAT);
        }
        if (hasSavedStrategies(ncStrategies))
        {
            ai->ClearStrategies(BotState::BOT_STATE_NON_COMBAT);
            ai->ChangeStrategy("+chat", BotState::BOT_STATE_NON_COMBAT);
            ai->ChangeStrategy(ncStrategies, BotState::BOT_STATE_NON_COMBAT);
        }
        if (!deadStrategies.empty())
            ai->ChangeStrategy(deadStrategies, BotState::BOT_STATE_DEAD);
        if (!reactStrategies.empty())
            ai->ChangeStrategy(reactStrategies, BotState::BOT_STATE_REACTION);

        ai->GetAiObjectContext()->Load(values);
    }
}

void PlayerbotDbStore::Save(PlayerbotAI *ai, std::string preset)
{
    uint64 guid = ai->GetBot()->GetObjectGuid().GetRawValue();

    Reset(ai, preset);

    std::list<std::string> data = ai->GetAiObjectContext()->Save();
    for (std::list<std::string>::iterator i = data.begin(); i != data.end(); ++i)
    {
        SaveValue(guid, preset, "value", *i);
    }

    SaveValue(guid, preset, "co", FormatStrategies("co", ai->GetStrategies(BotState::BOT_STATE_COMBAT)));
    SaveValue(guid, preset, "nc", FormatStrategies("nc", ai->GetStrategies(BotState::BOT_STATE_NON_COMBAT)));
    SaveValue(guid, preset, "dead", FormatStrategies("dead", ai->GetStrategies(BotState::BOT_STATE_DEAD)));
    SaveValue(guid, preset, "react", FormatStrategies("react", ai->GetStrategies(BotState::BOT_STATE_REACTION)));
}

std::string PlayerbotDbStore::FormatStrategies(std::string type, std::list<std::string_view> strategies)
{
    std::ostringstream out;
    for(const auto& strategy : strategies)
        out << "+" << strategy << ",";

    std::string res = out.str();
    return res.substr(0, res.size() - 1);
}

void PlayerbotDbStore::Reset(PlayerbotAI *ai, std::string preset)
{
    uint64 guid = ai->GetBot()->GetObjectGuid().GetRawValue();
    uint32 account = sObjectMgr.GetPlayerAccountIdByGUID(ObjectGuid(guid));

    CharacterDatabase.PExecute("DELETE FROM `ai_playerbot_db_store` WHERE `guid` = '%lu' AND `preset` = '%s'", guid, preset.c_str());
}

void PlayerbotDbStore::SaveValue(uint64 guid, std::string preset, std::string key, std::string value)
{
    CharacterDatabase.PExecute("INSERT INTO `ai_playerbot_db_store` (`guid`, `preset`, `key`, `value`) VALUES ('%lu', '%s', '%s', '%s')", guid, preset.c_str(), key.c_str(), value.c_str());
}
