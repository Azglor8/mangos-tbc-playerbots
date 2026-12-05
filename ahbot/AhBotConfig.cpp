
#include "AhBotConfig.h"
#include "SystemConfig.h"
#include "Entities/ItemPrototype.h"
#include "Server/SQLStorages.h"
#include "Server/DBCStructure.h"
#include <algorithm>
#include <fstream>
std::vector<std::string> split(const std::string &s, char delim);

INSTANTIATE_SINGLETON_1(AhBotConfig);

AhBotConfig::AhBotConfig()
{
}

template <class T>
void LoadSet(std::string value, T &res)
{
    std::vector<std::string> ids = split(value, ',');
    for (std::vector<std::string>::iterator i = ids.begin(); i != ids.end(); i++)
    {
        uint32 id = atoi((*i).c_str());
        if (!id)
            continue;

        res.insert(id);
    }
}

bool AhBotConfig::Initialize()
{
    if (!config.SetSource(SYSCONFDIR"ahbot.conf", "AHBot_"))
    {
        sLog.outString("AhBot is Disabled. Unable to open configuration file ahbot.conf");
        return false;
    }

    enabled = config.GetBoolDefault("AhBot.Enabled", true);

    if (!enabled)
        sLog.outString("AhBot is Disabled in ahbot.conf");

    guid = (uint64)config.GetIntDefault("AhBot.GUID", 0);
    updateInterval = config.GetIntDefault("AhBot.UpdateIntervalInSeconds", 900);
    historyDays = config.GetIntDefault("AhBot.History.Days", 30);
    itemBuyMinInterval = config.GetIntDefault("AhBot.ItemBuyMinInterval", 600);
    itemBuyMaxInterval = config.GetIntDefault("AhBot.ItemBuyMaxInterval", 7200);
    itemSellMinInterval = config.GetIntDefault("AhBot.ItemSellMinInterval", 600);
    itemSellMaxInterval = config.GetIntDefault("AhBot.ItemSellMaxInterval", 7200);
    maxSellInterval = config.GetIntDefault("AhBot.MaxSellInterval", 3600 * 8);
    alwaysAvailableMoney = config.GetIntDefault("AhBot.AlwaysAvailableMoney", 200000);
    priceMultiplier = config.GetFloatDefault("AhBot.PriceMultiplier", 1.0f);
    defaultMinPrice = config.GetIntDefault("AhBot.DefaultMinPrice", 20);
    maxItemLevel = config.GetIntDefault("AhBot.MaxItemLevel", 199);
    maxRequiredLevel = config.GetIntDefault("AhBot.MaxRequiredLevel", 80);
    stackReducePrice = config.GetIntDefault("AhBot.StackReducePrice", 1000000);
    priceQualityMultiplier = config.GetFloatDefault("AhBot.PriceQualityMultiplier", 1.0f);
    underPriceProbability = config.GetFloatDefault("AhBot.UnderPriceProbability", 0.05f);
    minSellPriceFactor = config.GetFloatDefault("AhBot.MinSellPriceFactor", 1.0f);
    regularLeatherSupplyMultiplier = config.GetFloatDefault("AhBot.RegularLeatherSupplyMultiplier", 4.0f);
    LoadSet<std::set<uint32> >(config.GetStringDefault("AhBot.IgnoreItemIds", "49283,52200,8494,6345,6891,2460,37164,34835"), ignoreItemIds);
    LoadSet<std::set<uint32> >(config.GetStringDefault("AhBot.IgnoreVendorItemIds", "755,858,4592,4593,1710,3827,2455,3385"), ignoreVendorItemIds);
    sendmail = config.GetBoolDefault("AhBot.SendMail", true);

    eventsLogEnabled = config.GetBoolDefault("AhBot.EventsLog.Enabled", true);
    eventsLogFile = config.GetStringDefault("AhBot.EventsLog.File", "AuctionEvents.log");
    if (eventsLogFile.empty())
        eventsLogEnabled = false;

    // Offline catch-up (2026-09-13): offline time acts as a catch-up
    // multiplier for bot buy/sell rates after a restart, spread over a
    // clamped online window and decayed linearly to avoid a first-minutes
    // burst. See AhBot::GetCatchUpMultiplier.
    catchUpEnabled = config.GetBoolDefault("AhBot.CatchUp.Enabled", true);
    catchUpMinWindowSeconds = config.GetIntDefault("AhBot.CatchUp.MinWindowSeconds", 3600);
    catchUpMaxWindowSeconds = config.GetIntDefault("AhBot.CatchUp.MaxWindowSeconds", 3600 * 6);
    catchUpMaxMultiplier = config.GetFloatDefault("AhBot.CatchUp.MaxMultiplier", 4.0f);

    // TBC era buyer preference (2026-09-17)
    buyerTbcEraPreference = config.GetFloatDefault("AhBot.Buyer.TbcEraPreference", 0.90f);
    buyerTbcEraMinItemLevel = config.GetIntDefault("AhBot.Buyer.TbcEraMinItemLevel", 60);
    buyerTbcEraMinRequiredLevel = config.GetIntDefault("AhBot.Buyer.TbcEraMinRequiredLevel", 58);
    buyerTbcEraBuyDelayFactor = config.GetFloatDefault("AhBot.Buyer.TbcEraBuyDelayFactor", 0.20f);

    // High-skill profession recipe priority (2026-09-24)
    recipeMinSkillRank = uint32(std::max(350, config.GetIntDefault("AhBot.LootSupply.RecipeMinSkillRank", 350)));
    highSkillRecipeSellDelayFactor = config.GetFloatDefault("AhBot.HighSkillRecipeSellDelayFactor", 0.10f);
    int32 phase = sConfig.GetIntDefault("AuctionRecipiePhase", 1);
    if (phase < 1 || phase > 4)
    {
        sLog.outError("AuctionRecipiePhase must be 1..4 (got %d); using phase 1", phase);
        phase = 1;
    }
    auctionRecipePhase = uint32(phase);

    referenceBuyPrices.clear();
    std::ifstream referenceFile(SYSCONFDIR"ahbot-reference-prices.csv");
    if (!referenceFile.is_open())
    {
        sLog.outError("AhBot reference price file is missing: %s", SYSCONFDIR"ahbot-reference-prices.csv");
    }
    else
    {
        std::string line;
        while (std::getline(referenceFile, line))
        {
            std::string::size_type comma = line.find(',');
            if (comma == std::string::npos)
                continue;

            uint32 itemId = (uint32)strtoul(line.substr(0, comma).c_str(), NULL, 10);
            uint32 price = (uint32)strtoul(line.substr(comma + 1).c_str(), NULL, 10);
            if (itemId && price)
                referenceBuyPrices[itemId] = price;
        }
        sLog.outString("AhBot loaded %u fixed reference buy prices", (uint32)referenceBuyPrices.size());
    }


    return enabled;
}

uint32 AhBotConfig::GetReferenceBuyPrice(uint32 itemId) const
{
    std::map<uint32, uint32>::const_iterator i = referenceBuyPrices.find(itemId);
    return i == referenceBuyPrices.end() ? 0 : i->second;
}

bool AhBotConfig::HasReferenceBuyPrice(uint32 itemId) const
{
    return referenceBuyPrices.find(itemId) != referenceBuyPrices.end();
}

bool AhBotConfig::IsTbcEra(const ItemPrototype* proto) const
{
    if (!proto)
        return false;

    if (proto->ItemLevel >= buyerTbcEraMinItemLevel)
        return true;

    if (proto->RequiredLevel >= buyerTbcEraMinRequiredLevel)
        return true;

    if (HasReferenceBuyPrice(proto->ItemId))
        return true;

    return false;
}

bool AhBotConfig::IsHighSkillProfessionRecipe(const ItemPrototype* proto) const
{
    if (!proto || proto->Class != ITEM_CLASS_RECIPE)
        return false;

    return proto->RequiredSkill != 0 && proto->RequiredSkillRank >= recipeMinSkillRank;
}

uint32 AhBotConfig::GetProfessionRecipePhase(const ItemPrototype* proto) const
{
    if (!proto || proto->Class != ITEM_CLASS_RECIPE)
        return 1;

    uint32 phase = 1;
    // Inspect the taught crafting spell, not the recipe's item level or ID.
    // This also covers alternate tradable copies (e.g. Swiftstrike 32747/35528).
    for (uint32 slot = 0; slot < MAX_ITEM_PROTO_SPELLS; ++slot)
    {
        uint32 spellId = proto->Spells[slot].SpellId;
        switch (spellId)
        {
            // SSC / Tempest Keep belts and boots; boots use Primal Nether,
            // so checking Nether Vortex alone would let them leak into phase 1.
            case 36315: case 36316: case 36317: case 36318:
            case 36349: case 36351: case 36352: case 36353:
            case 36355: case 36357: case 36358: case 36359:
            case 36389: case 36390: case 36391: case 36392:
                phase = std::max(phase, 2u);
                break;
            // Sunwell goggles, jewellery and armour. Many robes/chests and
            // necklaces use no Sunmotes; their source still requires phase 4.
            case 46106: case 46107: case 46108: case 46109: case 46110:
            case 46111: case 46112: case 46113: case 46114: case 46115: case 46116:
            case 46122: case 46123: case 46124: case 46125: case 46126: case 46127:
            case 46128: case 46129: case 46130: case 46131: case 46132:
            case 46133: case 46134: case 46135: case 46136: case 46137:
            case 46138: case 46139: case 46140: case 46141: case 46142: case 46144:
            // Shattered Sun alchemist stones, figurines and later epic cuts.
            case 46775: case 46776: case 46777: case 46778: case 46779:
            case 47046: case 47048: case 47049: case 47050: case 47051:
            case 47053: case 47054: case 47055: case 47056: case 48789:
                phase = 4;
                break;
        }

        SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(spellId);
        if (!spell)
            continue;
        for (uint32 reagent = 0; reagent < MAX_SPELL_REAGENTS; ++reagent)
        {
            switch (spell->Reagent[reagent])
            {
                case 30183: // Nether Vortex
                    phase = std::max(phase, 2u);
                    break;
                case 32428: // Heart of Darkness: Hyjal / Black Temple
                case 32227: case 32228: case 32229: // Epic uncut gems
                case 32230: case 32231: case 32249:
                    phase = std::max(phase, 3u);
                    break;
                case 34664: // Sunmote
                case 35128: // Hardened Khorium
                    phase = 4;
                    break;
            }
        }
    }
    return phase;
}

bool AhBotConfig::CanPostProfessionRecipe(const ItemPrototype* proto) const
{
    return IsHighSkillProfessionRecipe(proto) && GetProfessionRecipePhase(proto) <= auctionRecipePhase;
}
