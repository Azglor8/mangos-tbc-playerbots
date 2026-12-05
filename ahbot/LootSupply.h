#pragma once

#include "Common.h"
#include <string>
#include <unordered_map>

class LootStore;

namespace ahbot
{
    // Supply-side simulation for the AhBot sell pipeline. Ports the loot
    // simulation loop of the (disabled, BUILD_AHBOT=OFF) game-side
    // AuctionHouseBot into the live PlayerBots AhBot.
    //
    // Reads the existing "AuctionHouseBot.Loot.<source>[.<rank>]" keys from
    // ahbot.conf (same minSources,maxSources,minLootings,maxLootings format)
    // and periodically rolls simulated looting sessions to produce a per-item
    // supply amount. The amount is converted into a pick weight used by
    // AhBot::AddAuctions, optionally amplified by recent player demand from
    // ahbot_history. Items not produced by the simulation keep a small
    // baseline weight so crafted goods stay in circulation.
    class LootSupply
    {
    public:
        LootSupply();
        static LootSupply& instance()
        {
            static LootSupply instance;
            return instance;
        }

        void Initialize();

        // Rebuilds supply weights when the refresh interval has elapsed.
        // Returns true when a refresh actually ran. Called once per AhBot
        // auction cycle from ForceUpdate().
        bool Update();

        // Pick weight for an item; baseline weight is always included so
        // items without simulated supply remain listable. categoryName
        // enables the TBC-era boost for trade.* categories only.
        uint32 GetWeight(uint32 itemId, std::string const& categoryName = std::string()) const;

        bool IsEnabled() const { return m_enabled; }
        uint32 GetItemCount() const { return uint32(m_supply.size()); }
        uint32 GetTotalSupplyUnits() const { return m_totalSupplyUnits; }

    private:
        void Refresh();
        void ParseLootConfig(char const* fieldname, std::vector<int32>& lootConfig);
        void FillUintVectorFromQuery(char const* query, std::vector<uint32>& lootTemplates);
        void AddLootToSupply(LootStore* store, std::vector<int32> const& lootConfig,
                             std::vector<uint32> const& lootTemplates,
                             std::unordered_map<uint32, uint32>& supply) const;
        void LoadDemand();
        bool IsRegularLeather(uint32 itemId) const;
        bool IsTbcEra(uint32 itemId) const;
        bool IsHighSkillProfessionRecipe(uint32 itemId) const;

        bool m_enabled;
        uint32 m_refreshMinutes;
        uint32 m_baselineWeight;
        float m_demandMultiplier;
        uint32 m_demandCap;
        uint32 m_demandWindowHours;
        float m_tbcEraMultiplier;
        uint32 m_tbcEraMinItemLevel;
        float m_classicTradeGoodsDivisor;
        // 2026-09-24: high-skill profession recipe priority
        float m_highSkillRecipeMultiplier;
        uint32 m_recipeMinSkillRank;
        float m_classicRecipeDivisor;
        // 2026-09-08: per-item supply multipliers at pick time
        // (config "AhBot.LootSupply.ItemSupplyMultipliers" = "id:factor,id:factor").
        // Closes the base-supply gap for rare TBC mats like Knothide (21887)
        // without touching DB data.
        std::unordered_map<uint32, float> m_itemMultipliers;
        time_t m_lastRefresh;

        // loot config: minSources, maxSources, minLootings, maxLootings
        std::vector<int32> m_creatureLootNormalConfig;
        std::vector<int32> m_creatureLootEliteConfig;
        std::vector<int32> m_creatureLootRareEliteConfig;
        std::vector<int32> m_creatureLootWorldBossConfig;
        std::vector<int32> m_creatureLootRareConfig;
        std::vector<int32> m_disenchantLootConfig;
        std::vector<int32> m_fishingLootConfig;
        std::vector<int32> m_gameobjectLootConfig;
        std::vector<int32> m_skinningLootConfig;

        std::vector<uint32> m_creatureLootNormalTemplates;
        std::vector<uint32> m_creatureLootEliteTemplates;
        std::vector<uint32> m_creatureLootRareEliteTemplates;
        std::vector<uint32> m_creatureLootWorldBossTemplates;
        std::vector<uint32> m_creatureLootRareTemplates;
        std::vector<uint32> m_disenchantLootTemplates;
        std::vector<uint32> m_fishingLootTemplates;
        std::vector<uint32> m_gameobjectLootTemplates;
        std::vector<uint32> m_skinningLootTemplates;

        std::unordered_map<uint32, uint32> m_supply; // itemId -> simulated units from last roll
        std::unordered_map<uint32, uint32> m_demand; // itemId -> recent purchase count
        std::unordered_map<uint32, uint32> m_weight; // itemId -> supply-derived weight (demand amplified)
        uint32 m_totalSupplyUnits;
    };
}

#define sLootSupply ahbot::LootSupply::instance()
