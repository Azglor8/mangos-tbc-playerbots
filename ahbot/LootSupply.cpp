#include "LootSupply.h"
#include "AhBotConfig.h"
#include "ahbot/AhBot.h"
#include "Common.h"
#include "Database/DatabaseEnv.h"
#include "Globals/ObjectMgr.h"
#include "Globals/SharedDefines.h"
#include "Log/Log.h"
#include "Loot/LootMgr.h"
#include "Server/SQLStorages.h"
#include "Util/ProgressBar.h"
#include "World/World.h"

#include <algorithm>
#include <memory>
#include <sstream>
#include <string>

using namespace ahbot;

LootSupply::LootSupply() :
    m_enabled(false), m_refreshMinutes(30), m_baselineWeight(1),
    m_demandMultiplier(1.0f), m_demandCap(10), m_demandWindowHours(24),
    m_lastRefresh(0), m_totalSupplyUnits(0)
{
}

void LootSupply::Initialize()
{
    m_enabled = sAhBotConfig.GetBoolDefault("AhBot.LootSupply.Enabled", false);
    if (!m_enabled)
    {
        sLog.outString("AhBot loot supply simulation disabled");
        return;
    }

    m_refreshMinutes = (uint32)sAhBotConfig.GetIntDefault("AhBot.LootSupply.RefreshMinutes", 30);
    m_baselineWeight = (uint32)sAhBotConfig.GetIntDefault("AhBot.LootSupply.BaselineWeight", 1);
    m_demandMultiplier = sAhBotConfig.GetFloatDefault("AhBot.LootSupply.DemandMultiplier", 1.0f);
    m_demandCap = (uint32)sAhBotConfig.GetIntDefault("AhBot.LootSupply.DemandCap", 10);
    m_demandWindowHours = (uint32)sAhBotConfig.GetIntDefault("AhBot.LootSupply.DemandWindowHours", 24);
    m_tbcEraMultiplier = sAhBotConfig.GetFloatDefault("AhBot.LootSupply.TbcEraMultiplier", 0.0f);
    m_tbcEraMinItemLevel = (uint32)sAhBotConfig.GetIntDefault("AhBot.LootSupply.TbcEraMinItemLevel", 60);
    m_classicTradeGoodsDivisor = sAhBotConfig.GetFloatDefault("AhBot.LootSupply.ClassicEraTradeGoodsDivisor", 1.0f);
    m_highSkillRecipeMultiplier = sAhBotConfig.GetFloatDefault("AhBot.LootSupply.HighSkillRecipeMultiplier", 50.0f);
    m_recipeMinSkillRank = (uint32)sAhBotConfig.GetIntDefault("AhBot.LootSupply.RecipeMinSkillRank", 350);
    m_classicRecipeDivisor = sAhBotConfig.GetFloatDefault("AhBot.LootSupply.ClassicRecipeDivisor", 5.0f);

    // 2026-09-08: per-item supply multipliers, format "itemId:factor,itemId:factor".
    // Applied last in GetWeight, multiplies the final pick weight. Intended for
    // TBC mats whose base simulated supply is far below classic-era mats
    // (Knothide 21887 lives in only 29 skinning tables vs 237-387 for the
    // classic leathers, so its base weight is ~6x lower). No DB changes.
    std::string itemMultCfg = sAhBotConfig.GetStringDefault("AhBot.LootSupply.ItemSupplyMultipliers", "");
    if (!itemMultCfg.empty())
    {
        std::stringstream pairStream(itemMultCfg);
        std::string pair;
        uint32 loaded = 0;
        while (getline(pairStream, pair, ','))
        {
            size_t sep = pair.find(':');
            if (sep == std::string::npos)
                continue;
            uint32 itemId = uint32(atoi(pair.substr(0, sep).c_str()));
            float factor = float(atof(pair.substr(sep + 1).c_str()));
            if (itemId && factor > 0.0f)
            {
                m_itemMultipliers[itemId] = factor;
                ++loaded;
            }
        }
        sLog.outString("AhBot loot supply: loaded %u per-item supply multipliers", loaded);
    }

    // creature loot
    ParseLootConfig("AuctionHouseBot.Loot.Creature.Normal", m_creatureLootNormalConfig);
    ParseLootConfig("AuctionHouseBot.Loot.Creature.Elite", m_creatureLootEliteConfig);
    ParseLootConfig("AuctionHouseBot.Loot.Creature.RareElite", m_creatureLootRareEliteConfig);
    ParseLootConfig("AuctionHouseBot.Loot.Creature.WorldBoss", m_creatureLootWorldBossConfig);
    ParseLootConfig("AuctionHouseBot.Loot.Creature.Rare", m_creatureLootRareConfig);
    FillUintVectorFromQuery("SELECT entry FROM creature_template WHERE `rank` = 0 AND entry IN (SELECT entry FROM creature_loot_template)", m_creatureLootNormalTemplates);
    FillUintVectorFromQuery("SELECT entry FROM creature_template WHERE `rank` = 1 AND entry IN (SELECT entry FROM creature_loot_template)", m_creatureLootEliteTemplates);
    FillUintVectorFromQuery("SELECT entry FROM creature_template WHERE `rank` = 2 AND entry IN (SELECT entry FROM creature_loot_template)", m_creatureLootRareEliteTemplates);
    FillUintVectorFromQuery("SELECT entry FROM creature_template WHERE `rank` = 3 AND entry IN (SELECT entry FROM creature_loot_template)", m_creatureLootWorldBossTemplates);
    FillUintVectorFromQuery("SELECT entry FROM creature_template WHERE `rank` = 4 AND entry IN (SELECT entry FROM creature_loot_template)", m_creatureLootRareTemplates);

    // disenchant loot
    ParseLootConfig("AuctionHouseBot.Loot.Disenchant", m_disenchantLootConfig);
    FillUintVectorFromQuery("SELECT DISTINCT entry FROM disenchant_loot_template", m_disenchantLootTemplates);

    // fishing loot
    ParseLootConfig("AuctionHouseBot.Loot.Fishing", m_fishingLootConfig);
    FillUintVectorFromQuery("SELECT DISTINCT entry FROM fishing_loot_template", m_fishingLootTemplates);

    // gameobject loot
    ParseLootConfig("AuctionHouseBot.Loot.Gameobject", m_gameobjectLootConfig);
    FillUintVectorFromQuery("SELECT DISTINCT entry FROM gameobject_loot_template WHERE entry IN (SELECT data1 FROM gameobject_template WHERE entry IN (SELECT id FROM gameobject WHERE spawntimesecsmax > 0))", m_gameobjectLootTemplates);

    // skinning loot
    ParseLootConfig("AuctionHouseBot.Loot.Skinning", m_skinningLootConfig);
    FillUintVectorFromQuery("SELECT DISTINCT entry FROM skinning_loot_template", m_skinningLootTemplates);

    Refresh();
}

bool LootSupply::Update()
{
    if (!m_enabled)
        return false;

    if (time(nullptr) - m_lastRefresh < m_refreshMinutes * 60)
        return false;

    Refresh();
    return true;
}

uint32 LootSupply::GetWeight(uint32 itemId, std::string const& categoryName) const
{
    auto itr = m_weight.find(itemId);
    uint32 weight = m_baselineWeight + (itr != m_weight.end() ? itr->second : 0);
    if (IsRegularLeather(itemId) && sAhBotConfig.regularLeatherSupplyMultiplier > 0.0f)
        weight = uint32(weight * sAhBotConfig.regularLeatherSupplyMultiplier);
    // TBC-era trade goods priority: items at/above the item-level threshold
    // get a flat multiplier so TBC mats compete with the classic-era loot
    // simulation's high supply weights. Regular-leather items are excluded
    // to keep the two multipliers from compounding.
    else if (m_tbcEraMultiplier > 1.0f &&
             categoryName.compare(0, 6, "trade.") == 0 &&
             IsTbcEra(itemId))
        weight = uint32(weight * m_tbcEraMultiplier);
    // 2026-09-08: classic-era trade goods still dominate the pool even with
    // the TBC boost (user: "I still cannot see any knothide leather"). Divide
    // the pick weight of every trade.* item that is NOT TBC-era (ilvl below
    // the threshold) by the configured divisor. Applied AFTER the
    // regular-leather boost, so the classic leathers from that list are
    // reduced back to roughly their natural weight (4x boost / 4 divisor).
    // Knothide (21887, ilvl 70) is TBC-era and unaffected. Clamped to 1 so
    // items never vanish entirely.
    if (m_classicTradeGoodsDivisor > 1.0f &&
        categoryName.compare(0, 6, "trade.") == 0 &&
        !IsTbcEra(itemId))
        weight = std::max<uint32>(1, uint32(weight / m_classicTradeGoodsDivisor));
    // High-skill profession recipe priority (2026-09-24): boost recipes/patterns
    // requiring profession skill >= 350 so AhBot frequently picks and lists them.
    if (categoryName.compare(0, 6, "recipe") == 0)
    {
        if (m_highSkillRecipeMultiplier > 1.0f && IsHighSkillProfessionRecipe(itemId))
            weight = uint32(weight * m_highSkillRecipeMultiplier);
        else if (m_classicRecipeDivisor > 1.0f && !IsHighSkillProfessionRecipe(itemId))
            weight = std::max<uint32>(1, uint32(weight / m_classicRecipeDivisor));
    }
    // 2026-09-08: per-item override, applied last so it stacks with the
    // regular-leather / TBC-era / classic-divisor logic above.
    auto itemMult = m_itemMultipliers.find(itemId);
    if (itemMult != m_itemMultipliers.end())
        weight = std::max<uint32>(1, uint32(weight * itemMult->second + 0.5f));
    return weight;
}

bool LootSupply::IsHighSkillProfessionRecipe(uint32 itemId) const
{
    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
    return proto && proto->Class == ITEM_CLASS_RECIPE &&
           proto->RequiredSkill != 0 && proto->RequiredSkillRank >= m_recipeMinSkillRank;
}

bool LootSupply::IsTbcEra(uint32 itemId) const
{
    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);
    return proto && proto->ItemLevel >= m_tbcEraMinItemLevel;
}

bool LootSupply::IsRegularLeather(uint32 itemId) const
{
    return itemId == 2318 || itemId == 2319 || itemId == 4234 ||
        itemId == 4304 || itemId == 8170 || itemId == 21887;
}

void LootSupply::Refresh()
{
    // Simulated looting session, ported from AuctionHouseBot::AddLootToItemMap
    std::unordered_map<uint32, uint32> supply;
    AddLootToSupply(&LootTemplates_Creature, m_creatureLootNormalConfig, m_creatureLootNormalTemplates, supply);
    AddLootToSupply(&LootTemplates_Creature, m_creatureLootEliteConfig, m_creatureLootEliteTemplates, supply);
    AddLootToSupply(&LootTemplates_Creature, m_creatureLootRareEliteConfig, m_creatureLootRareEliteTemplates, supply);
    AddLootToSupply(&LootTemplates_Creature, m_creatureLootWorldBossConfig, m_creatureLootWorldBossTemplates, supply);
    AddLootToSupply(&LootTemplates_Creature, m_creatureLootRareConfig, m_creatureLootRareTemplates, supply);
    AddLootToSupply(&LootTemplates_Disenchant, m_disenchantLootConfig, m_disenchantLootTemplates, supply);
    AddLootToSupply(&LootTemplates_Fishing, m_fishingLootConfig, m_fishingLootTemplates, supply);
    AddLootToSupply(&LootTemplates_Gameobject, m_gameobjectLootConfig, m_gameobjectLootTemplates, supply);
    AddLootToSupply(&LootTemplates_Skinning, m_skinningLootConfig, m_skinningLootTemplates, supply);

    m_supply = supply;
    m_totalSupplyUnits = 0;
    for (auto const& entry : m_supply)
        m_totalSupplyUnits += entry.second;

    LoadDemand();

    // Final pick weight: supply amplified by recent player demand.
    m_weight.clear();
    for (auto const& entry : m_supply)
    {
        uint32 demandCount = 0;
        auto itr = m_demand.find(entry.first);
        if (itr != m_demand.end())
            demandCount = std::min(itr->second, m_demandCap);
        m_weight[entry.first] = entry.second + uint32(entry.second * demandCount * m_demandMultiplier);
    }
    m_lastRefresh = time(nullptr);

    sLog.outString("AhBot loot supply refreshed: %u items, %u simulated units, %u items with recent player demand",
        uint32(m_supply.size()), m_totalSupplyUnits, uint32(m_demand.size()));

    std::ostringstream ev;
    ev << "supply_items=" << m_supply.size() << ";total_units=" << m_totalSupplyUnits
        << ";demand_items=" << m_demand.size()
        << ";demand_window_hours=" << m_demandWindowHours
        << ";refresh_minutes=" << m_refreshMinutes
        << ";baseline_weight=" << m_baselineWeight;

    std::vector<std::pair<uint32, uint32>> top(m_weight.begin(), m_weight.end());
    if (top.size() > 5)
    {
        std::nth_element(top.begin(), top.begin() + 5, top.end(),
            [](std::pair<uint32, uint32> const& a, std::pair<uint32, uint32> const& b) { return a.second > b.second; });
        top.resize(5);
    }
    for (auto const& entry : top)
    {
        ItemPrototype const* proto = sObjectMgr.GetItemPrototype(entry.first);
        std::string name = proto ? proto->Name1 : "unknown";
        for (char& c : name)
        {
            if (c == ';' || c == '\r' || c == '\n')
                c = ' ';
        }
        ev << ";top=" << entry.first << ":" << name << ":" << entry.second;
    }
    AhBot::LogEvent("loot_supply_refresh", ev.str());
}

void LootSupply::LoadDemand()
{
    m_demand.clear();
    uint32 window = m_demandWindowHours * 3600;
    // Demand signals: players buying bot stock (WON_PLAYER) and the bot
    // buying player stock (WON_SELF/WON_BID). Same history table the buy
    // and pricing gates already use.
    auto result = CharacterDatabase.PQuery(
        "SELECT item, COUNT(*) FROM ahbot_history WHERE won IN (1, 2, 3) AND buytime > '%u' GROUP BY item",
        uint32(time(nullptr) - window));
    if (result)
    {
        do
        {
            Field* fields = result->Fetch();
            m_demand[fields[0].GetUInt32()] = fields[1].GetUInt32();
        } while (result->NextRow());
    }
}

void LootSupply::ParseLootConfig(char const* fieldname, std::vector<int32>& lootConfig)
{
    std::stringstream includeStream(sAhBotConfig.GetStringDefault(fieldname, ""));
    std::string temp;
    lootConfig.clear();
    while (getline(includeStream, temp, ','))
        lootConfig.push_back(atoi(temp.c_str()));
    if (lootConfig.size() > 4)
        sLog.outError("AhBot LootSupply error: Too many values specified for field %s (%zu), 4 values required. Additional values ignored.", fieldname, lootConfig.size());
    else if (lootConfig.size() < 4)
    {
        sLog.outError("AhBot LootSupply error: Too few values specified for field %s (%zu), 4 values required. Setting 0 for remaining values.", fieldname, lootConfig.size());
        while (lootConfig.size() < 4)
            lootConfig.push_back(0);
    }
    for (uint32 index = 1; index < 4; ++index)
    {
        if (lootConfig[index] < 0)
        {
            sLog.outError("AhBot LootSupply error: %s value (%d) for field %s should not be a negative number, setting value to 0.",
                (index == 1 ? "Second" : (index == 2 ? "Third" : "Fourth")), lootConfig[index], fieldname);
            lootConfig[index] = 0;
        }
    }
    if (lootConfig[0] > lootConfig[1])
    {
        sLog.outError("AhBot LootSupply error: First value (%d) must be less than or equal to second value (%d) for field %s. Setting first value to second value.",
            lootConfig[0], lootConfig[1], fieldname);
        lootConfig[0] = lootConfig[1];
    }
    if (lootConfig[2] > lootConfig[3])
    {
        sLog.outError("AhBot LootSupply error: Third value (%d) must be less than or equal to fourth value (%d) for field %s. Setting third value to fourth value.",
            lootConfig[2], lootConfig[3], fieldname);
        lootConfig[2] = lootConfig[3];
    }
}

void LootSupply::FillUintVectorFromQuery(char const* query, std::vector<uint32>& lootTemplates)
{
    lootTemplates.clear();
    if (auto queryResult = WorldDatabase.PQuery("%s", query))
    {
        BarGoLink bar(queryResult->GetRowCount());
        do
        {
            bar.step();
            Field* fields = queryResult->Fetch();
            uint32 entry = fields[0].GetUInt32();
            if (!entry)
                continue;
            lootTemplates.push_back(entry);
        } while (queryResult->NextRow());
    }
}

void LootSupply::AddLootToSupply(LootStore* store, std::vector<int32> const& lootConfig,
                                 std::vector<uint32> const& lootTemplates,
                                 std::unordered_map<uint32, uint32>& supply) const
{
    if (lootConfig[1] <= 0 || lootConfig[3] <= 0 || lootTemplates.size() <= 0)
        return;
    int32 maxTemplates = lootConfig[0] < 0 ? urand(0, lootConfig[1] - lootConfig[0]) + lootConfig[0] : urand(lootConfig[0], lootConfig[1]);
    if (maxTemplates <= 0)
        return;
    for (int32 templateCounter = 0; templateCounter < maxTemplates; ++templateCounter)
    {
        uint32 lootTemplate = urand(0, lootTemplates.size() - 1);
        LootTemplate const* lootTable = store->GetLootFor(lootTemplates[lootTemplate]);
        if (!lootTable)
            continue;
        std::unique_ptr<Loot> loot = std::make_unique<Loot>(LOOT_DEBUG);
        for (uint32 repeat = urand(lootConfig[2], lootConfig[3]); repeat > 0; --repeat)
            lootTable->Process(*loot, nullptr, store->IsRatesAllowed());

        LootItem* lootItem;
        for (uint32 slot = 0; (lootItem = loot->GetLootItemInSlot(slot)); ++slot)
        {
            ItemPrototype const* prototype = sItemStorage.LookupEntry<ItemPrototype>(lootItem->itemId);
            if (prototype &&
                (prototype->RequiredLevel > sAhBotConfig.maxRequiredLevel ||
                 prototype->ItemLevel > sAhBotConfig.maxItemLevel))
                continue; // skip items the AhBot pool would reject anyway

            supply[lootItem->itemId] += lootItem->count;
        }
    }
}
