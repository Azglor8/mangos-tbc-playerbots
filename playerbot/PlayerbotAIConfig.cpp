
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/playerbot.h"
#include "RandomPlayerbotFactory.h"
#include "Accounts/AccountMgr.h"
#include "playerbot/PlayerbotFactory.h"
#include "RandomItemMgr.h"
#include "World/WorldState.h"
#include "playerbot/PlayerbotHelpMgr.h"
#include "playerbot/strategy/actions/CheatAction.h"

#include "playerbot/TravelMgr.h"

#include <iostream>
#include <numeric>
#include <iomanip>
#include <boost/algorithm/string.hpp>
#include <regex>
#include <fstream>
#include <sstream>
#include "PlayerbotLoginMgr.h"
#include "playerbot/strategy/generic/MorogrimPolicy.h"

std::vector<std::string> ConfigAccess::GetValues(const std::string& name) const
{
    std::vector<std::string> values;
    auto const nameLower = boost::algorithm::to_lower_copy(name);
    for (auto entry : m_entries)
        if (entry.first.find(nameLower) != std::string::npos)
            values.push_back(entry.first);

    return values;
};

INSTANTIATE_SINGLETON_1(PlayerbotAIConfig);

PlayerbotAIConfig::PlayerbotAIConfig()
: enabled(false)
{
}

template <class T>
void LoadList(std::string value, T &list)
{
    list.clear();
    std::vector<std::string> ids = split(value, ',');
    for (std::vector<std::string>::iterator i = ids.begin(); i != ids.end(); i++)
    {
        std::string string = *i;
        if (string.empty())
            continue;

        uint32 id = atoi(string.c_str());

        list.push_back(id);
    }
}

template <class T>
void LoadListString(std::string value, T& list)
{
    list.clear();
    std::vector<std::string> strings = split(value, ',');
    for (std::vector<std::string>::iterator i = strings.begin(); i != strings.end(); i++)
    {
        std::string string = *i;
        if (string.empty())
            continue;

        list.push_back(string);
    }
}

inline ParsedUrl parseUrl(const std::string& url) {
    std::regex urlRegex(R"((http|https)://([^:/]+)(:([0-9]+))?(/.*)?)");
    std::smatch match;
    if (!std::regex_match(url, match, urlRegex)) {
        throw std::invalid_argument("Invalid URL format");
    }

    ParsedUrl parsed;
    parsed.hostname = match[2];
    parsed.https = match[1] == "https";
    parsed.port = parsed.https ? 443 : (match[4].length() ? std::stoi(match[4]) : 80);
    parsed.path = match[5].length() ? match[5] : std::string("/");
    return parsed;
}

bool PlayerbotAIConfig::Initialize()
{
    sLog.outString("Initializing AI Playerbot by ike3, based on the original Playerbot by blueboy");

    if (!config.SetSource(_D_AIPLAYERBOT_CONFIG, "PlayerBots_"))
    {
        sLog.outString("AI Playerbot is Disabled. Unable to open configuration file aiplayerbot.conf");
        return false;
    }

    enabled = config.GetBoolDefault("AiPlayerbot.Enabled", false);
    if (!enabled)
    {
        sLog.outString("AI Playerbot is Disabled in aiplayerbot.conf");
        return false;
    }

    ConfigAccess* configA = reinterpret_cast<ConfigAccess*>(&config);

    BarGoLink::SetOutputState(config.GetBoolDefault("AiPlayerbot.ShowProgressBars", false));
    globalCoolDown = (uint32) config.GetIntDefault("AiPlayerbot.GlobalCooldown", 500);
    maxWaitForMove = config.GetIntDefault("AiPlayerbot.MaxWaitForMove", 3000);
    expireActionTime = config.GetIntDefault("AiPlayerbot.ExpireActionTime", 5000);
    dispelAuraDuration = config.GetIntDefault("AiPlayerbot.DispelAuraDuration", 2000);
    reactDelay = (uint32) config.GetIntDefault("AiPlayerbot.ReactDelay", 100);
    passiveDelay = (uint32) config.GetIntDefault("AiPlayerbot.PassiveDelay", 4000);
    repeatDelay = (uint32) config.GetIntDefault("AiPlayerbot.RepeatDelay", 5000);
    errorDelay = (uint32) config.GetIntDefault("AiPlayerbot.ErrorDelay", 5000);
    rpgDelay = (uint32) config.GetIntDefault("AiPlayerbot.RpgDelay", 3000);
    sitDelay = (uint32) config.GetIntDefault("AiPlayerbot.SitDelay", 30000);
    returnDelay = (uint32) config.GetIntDefault("AiPlayerbot.ReturnDelay", 7000);
    lootDelay = (uint32)config.GetIntDefault("AiPlayerbot.LootDelayDelay", 750);

    farDistance = config.GetFloatDefault("AiPlayerbot.FarDistance", 20.0f);
    sightDistance = config.GetFloatDefault("AiPlayerbot.SightDistance", 75.0f);
    // Explicit attack commands may target mobs further than sightDistance (long raid pulls).
    // Hard ceiling 180: instance grid visibility is 200 (mangosd.conf Visibility.Distance.Instances) and
    // targets beyond it are not loaded/visible to the bot; keep margin below it. Never below sightDistance.
    explicitAttackDistance = config.GetFloatDefault("AiPlayerbot.ExplicitAttackDistance", 150.0f);
    explicitAttackDistance = std::min(180.0f, std::max(sightDistance, explicitAttackDistance));
    // Tank pull logic: player attack/pull commands split tank bots over the commanded pack.
    tankPullLogic = config.GetBoolDefault("AiPlayerbot.TankPullLogic", true);
    tankPullLogicRadius = std::min(20.0f, std::max(3.0f, config.GetFloatDefault("AiPlayerbot.TankPullLogicRadius", 10.0f)));
    tankPullLogicCcMarkers.clear();
    {
        static char const* const iconNames[] = { "star", "circle", "diamond", "triangle", "moon", "square", "cross" };
        std::string markers = config.GetStringDefault("AiPlayerbot.TankPullLogicCcMarkers", "star,circle,diamond,triangle,moon,square");
        std::transform(markers.begin(), markers.end(), markers.begin(), ::tolower);
        std::istringstream in(markers);
        std::string token;
        while (std::getline(in, token, ','))
        {
            token.erase(0, token.find_first_not_of(" \t"));
            token.erase(token.find_last_not_of(" \t") + 1);
            for (uint32 index = 0; index < 7; ++index)
                if (token == iconNames[index])
                    tankPullLogicCcMarkers.insert(index);
        }
    }
    // Multi-healer cast awareness: skip a direct heal that other healers' casts already cover.
    arcaneCloak = std::max(0, config.GetIntDefault("AiPlayerbot.Arcane.Cloak", 30831));
    arcaneNeck = std::max(0, config.GetIntDefault("AiPlayerbot.Arcane.Neck", 24098));
    arcaneTrinket = std::max(0, config.GetIntDefault("AiPlayerbot.Arcane.Trinket", 31113));
    arcaneCloakEnchant = std::max(0, config.GetIntDefault("AiPlayerbot.Arcane.CloakEnchantSpell", 34005));
    arcaneFoodAura = std::max(0, config.GetIntDefault("AiPlayerbot.Arcane.FoodAura", 33257));
    arcaneFlaskAura = std::max(0, config.GetIntDefault("AiPlayerbot.Arcane.FlaskAura", 42735));
    arcaneTankFlaskAura = std::max(0, config.GetIntDefault("AiPlayerbot.Arcane.TankFlaskAura", 28518));
    arcaneAutoGrant = config.GetBoolDefault("AiPlayerbot.Arcane.AutoGrant", false);
    // Infernoweave Robe/Leggings/Boots/Gloves, Phoenix-fire Band, Pendant of Frozen Flame.
    fireGearItems.clear();
    LoadList<std::vector<uint32> >(config.GetStringDefault("AiPlayerbot.FireGear.Items",
        "30762,30761,30763,30764,31746,24092"), fireGearItems);
    fireGearAutoGrant = config.GetBoolDefault("AiPlayerbot.FireGear.AutoGrant", true);

    healCoordination = config.GetBoolDefault("AiPlayerbot.HealCoordination.Enabled", true);
    healCoordinationArena = config.GetBoolDefault("AiPlayerbot.HealCoordination.Arena", false);
    healCoordinationEmergencyPct = std::min(100.0f, std::max(0.0f, config.GetFloatDefault("AiPlayerbot.HealCoordination.EmergencyPct", 35.0f)));
    healCoordinationTankEmergencyPct = std::min(100.0f, std::max(0.0f, config.GetFloatDefault("AiPlayerbot.HealCoordination.TankEmergencyPct", 50.0f)));
    healCoordinationCoverRatio = std::min(3.0f, std::max(0.5f, config.GetFloatDefault("AiPlayerbot.HealCoordination.CoverRatio", 1.0f)));
    healCoordinationTopUpPct = std::min(101.0f, std::max(0.0f, config.GetFloatDefault("AiPlayerbot.HealCoordination.TopUpPct", 70.0f)));
    healCoordinationOffHealPct = std::min(101.0f, std::max(0.0f, config.GetFloatDefault("AiPlayerbot.HealCoordination.OffHealPct", 50.0f)));
    // Raid trash auto-CC pool (SSC map 548, Tempest Keep map 550 by default).
    raidTrashCcEnabled = config.GetBoolDefault("AiPlayerbot.RaidTrashCc.Enabled", true);
    raidTrashCcMaps.clear();
    {
        std::string const rawMaps = config.GetStringDefault("AiPlayerbot.RaidTrashCc.Maps", "548,550");
        std::istringstream ss(rawMaps);
        std::string token;
        while (std::getline(ss, token, ','))
        {
            token.erase(0, token.find_first_not_of(" \t"));
            if (!token.empty())
                token.erase(token.find_last_not_of(" \t") + 1);
            if (!token.empty())
            {
                uint32 const mapId = uint32(std::strtoul(token.c_str(), nullptr, 10));
                if (mapId > 0)
                    raidTrashCcMaps.insert(mapId);
            }
        }
    }
    raidTrashCcMinMobs = std::max(2, std::min(20, config.GetIntDefault("AiPlayerbot.RaidTrashCc.MinMobs", 3)));
    raidTrashCcMaxMobs = std::max(int(raidTrashCcMinMobs) + 1, std::min(40, config.GetIntDefault("AiPlayerbot.RaidTrashCc.MaxMobs", 8)));
    raidTrashCcLeaveUncontrolled = std::max(1, std::min(5, config.GetIntDefault("AiPlayerbot.RaidTrashCc.LeaveUncontrolled", 1)));
    raidTrashCcMaxTargets = std::max(0, std::min(25, config.GetIntDefault("AiPlayerbot.RaidTrashCc.MaxTargets", 0)));
    raidTrashCcMinDurationMs = std::max(0, std::min(60000, config.GetIntDefault("AiPlayerbot.RaidTrashCc.MinDurationMs", 10000)));
    raidTrashCcAllowFear = config.GetBoolDefault("AiPlayerbot.RaidTrashCc.AllowFear", true);
    raidTrashCcRefreshMs = std::max(0, std::min(10000, config.GetIntDefault("AiPlayerbot.RaidTrashCc.RefreshMs", 3000)));
    spellDistance = config.GetFloatDefault("AiPlayerbot.SpellDistance", 25.0f);
    shootDistance = config.GetFloatDefault("AiPlayerbot.ShootDistance", 25.0f);
    healDistance = config.GetFloatDefault("AiPlayerbot.HealDistance", 125.0f);
    reactDistance = config.GetFloatDefault("AiPlayerbot.ReactDistance", 150.0f);
    maxFreeMoveDistance = config.GetFloatDefault("AiPlayerbot.MaxFreeMoveDistance", 150.0f);
    freeMoveDelay = config.GetFloatDefault("AiPlayerbot.FreeMoveDelay", 30.0f);
    grindDistance = config.GetFloatDefault("AiPlayerbot.GrindDistance", 75.0f);
    aggroDistance = config.GetFloatDefault("AiPlayerbot.AggroDistance", 22.0f);
    lootDistance = config.GetFloatDefault("AiPlayerbot.LootDistance", 25.0f);
    groupMemberLootDistance = config.GetFloatDefault("AiPlayerbot.GroupMemberLootDistance", 15.0f);
    groupMemberLootDistanceWithActiveMaster = config.GetFloatDefault("AiPlayerbot.GroupMemberLootDistanceWithActiveMaster", 10.0f);
    gatheringDistance = config.GetFloatDefault("AiPlayerbot.GatheringDistance", 15.0f);
    groupMemberGatheringDistance = config.GetFloatDefault("AiPlayerbot.GroupMemberGatheringDistance", 10.0f);
    groupMemberGatheringDistanceWithActiveMaster = config.GetFloatDefault("AiPlayerbot.GroupMemberGatheringDistanceWithActiveMaster", 5.0f);
    fleeDistance = config.GetFloatDefault("AiPlayerbot.FleeDistance", 8.0f);
    tooCloseDistance = config.GetFloatDefault("AiPlayerbot.TooCloseDistance", 5.0f);
    meleeDistance = config.GetFloatDefault("AiPlayerbot.MeleeDistance", 1.5f);
    followDistance = config.GetFloatDefault("AiPlayerbot.FollowDistance", 1.5f);
    // 2026-09-14: separate formation-spacing radius. 0 = fall back to
    // FollowDistance (previous coupled behaviour). FollowDistance keeps its
    // non-combat free-move/auto-engage role (see 2026-09-10 conf change).
    followFormationDistance = config.GetFloatDefault("AiPlayerbot.FollowFormationDistance", 0.0f);
    raidFollowDistance = config.GetFloatDefault("AiPlayerbot.RaidFollowDistance", 5.0f);
    wanderMinDistance = config.GetFloatDefault("AiPlayerbot.WanderMinDistance", 5.0f);
    wanderMaxDistance = config.GetFloatDefault("AiPlayerbot.WanderMaxDistance", 50.0f);
    whisperDistance = config.GetFloatDefault("AiPlayerbot.WhisperDistance", 6000.0f);
    contactDistance = config.GetFloatDefault("AiPlayerbot.ContactDistance", 0.5f);
    aoeRadius = config.GetFloatDefault("AiPlayerbot.AoeRadius", 5.0f);
    aoeMinTargets = std::max(2, std::min(40, config.GetIntDefault("AiPlayerbot.AoeMinTargets", 3)));
    aoeThreatCap = std::max(1, std::min(100, config.GetIntDefault("AiPlayerbot.AoeThreatCap", 90)));
    aoeCcSafetyMargin = std::max(0.0f, std::min(30.0f, config.GetFloatDefault("AiPlayerbot.AoeCcSafetyMargin", 5.0f)));
    skullFocusEnabled = config.GetBoolDefault("AiPlayerbot.SkullFocus.Enabled", true);
    skullFocusTanks = config.GetBoolDefault("AiPlayerbot.SkullFocus.Tanks", false);
    // 2026-11-30: Morogrim Tidewalker add-tank spots ("x y z"; empty = automatic lane mouth / no hold).
    {
        // Before (11:20): 4 keys; north defaults were the 09:57 GPS spots ("313.08 -695.52 -13.16",
        // "328.84 -705.05 -13.16"). The 11:20 layout (tank2 / ranged2 / protpaladin2) is the default now.
        char const* const keys[7] = {"AiPlayerbot.Morogrim.NorthPickup", "AiPlayerbot.Morogrim.NorthHold",
            "AiPlayerbot.Morogrim.SouthPickup", "AiPlayerbot.Morogrim.SouthHold",
            "AiPlayerbot.Morogrim.BossTankSpot", "AiPlayerbot.Morogrim.RangedSpot", "AiPlayerbot.Morogrim.AddTankSpot"};
        char const* const defaults[7] = {"", "", "", "",
            "375.5000 -706.0000 -13.1582", "356.8000 -691.9770 -13.1582", "356.8000 -691.9770 -13.1582"};
        for (int i = 0; i < 7; ++i)
        {
            std::string const text = config.GetStringDefault(keys[i], defaults[i]);
            morogrimSpotSet[i] = ai::MorogrimPolicy::ParseSpot(text, morogrimSpot[i]);
            if (!morogrimSpotSet[i] && !text.empty())
                sLog.outError("%s = \"%s\" is not an \"x y z\" inside Morogrim's room; using the automatic spot", keys[i], text.c_str());
        }
    }
    morogrimDpsStartMs = std::min(20000, std::max(0, config.GetIntDefault("AiPlayerbot.Morogrim.DpsStartMs", 5000)));
    morogrimDpsStartThreat = std::max(0.0f, std::min(50000.0f, config.GetFloatDefault("AiPlayerbot.Morogrim.DpsStartThreat", 2500.0f)));
    morogrimGraveAvoid = config.GetBoolDefault("AiPlayerbot.Morogrim.GraveSplashAvoid", true);
    morogrimGraveMargin = std::max(0.0f, std::min(10.0f, config.GetFloatDefault("AiPlayerbot.Morogrim.GraveSplashMargin", 3.0f)));
    rpgDistance = config.GetFloatDefault("AiPlayerbot.RpgDistance", 80.0f);
    proximityDistance = config.GetFloatDefault("AiPlayerbot.ProximityDistance", 20.0f);
    walkDistance = config.GetFloatDefault("AiPlayerbot.WalkDistance", 5.0f);
    // 2026-10-01: landing ring radius used when a bot is summoned to a real
    // player (chat "summon", meeting stone / summoning ritual). Keeps the whole
    // group within 3yd of the summoner instead of the FollowDistance radius
    // (15.0 in the live conf), which used to scatter them far away.
    summonDistance = config.GetFloatDefault("AiPlayerbot.SummonDistance", 3.0f);

    criticalHealth = config.GetIntDefault("AiPlayerbot.CriticalHealth", 20);
    lowHealth = config.GetIntDefault("AiPlayerbot.LowHealth", 50);
    mediumHealth = config.GetIntDefault("AiPlayerbot.MediumHealth", 70);
    almostFullHealth = config.GetIntDefault("AiPlayerbot.AlmostFullHealth", 90);
    eatRestHealth = config.GetIntDefault("AiPlayerbot.EatRestHealth", 95);
    lowMana = config.GetIntDefault("AiPlayerbot.LowMana", 15);
    mediumMana = config.GetIntDefault("AiPlayerbot.MediumMana", 40);

    randomGearMaxLevel = config.GetIntDefault("AiPlayerbot.RandomGearMaxLevel", 500);
    randomGearMaxDiff = config.GetIntDefault("AiPlayerbot.RandomGearMaxDiff", 9);
    randomGearUpgradeEnabled = config.GetBoolDefault("AiPlayerbot.RandomGearUpgradeEnabled", false);
    randomGearTabards = config.GetBoolDefault("AiPlayerbot.RandomGearTabards", false);
    randomGearTabardsChance = config.GetFloatDefault("AiPlayerbot.RandomGearTabardsChance", 0.1f);
    randomGearTabardsReplaceGuild = config.GetBoolDefault("AiPlayerbot.RandomGearTabardsReplaceGuild", false);
    randomGearTabardsUnobtainable = config.GetBoolDefault("AiPlayerbot.RandomGearTabardsUnobtainable", false);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomGearBlacklist", ""), randomGearBlacklist);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomGearWhitelist", ""), randomGearWhitelist);
    randomGearProgression = config.GetBoolDefault("AiPlayerbot.RandomGearProgression", true);
    randomGearLoweringChance = config.GetFloatDefault("AiPlayerbot.RandomGearLoweringChance", 0.15f);
    randomBotMaxLevelChance = config.GetFloatDefault("AiPlayerbot.RandomBotMaxLevelChance", 0.15f);
    rollBadItemsWithPlayer = config.GetBoolDefault("AiPlayerbot.RollBadItemsWithPlayer", false);
    randomBotRpgChance = config.GetFloatDefault("AiPlayerbot.RandomBotRpgChance", 0.35f);
    usePotionChance = config.GetFloatDefault("AiPlayerbot.UsePotionChance", 1.0f);
    attackEmoteChance = config.GetFloatDefault("AiPlayerbot.AttackEmoteChance", 0.0f);

    jumpNoCombatChance = config.GetFloatDefault("AiPlayerbot.JumpNoCombatChance", 0.5f);
    jumpMeleeInCombatChance = config.GetFloatDefault("AiPlayerbot.JumpMeleeInCombatChance", 0.5f);
    jumpRandomChance = config.GetFloatDefault("AiPlayerbot.JumpRandomChance", 0.20f);
    jumpInPlaceChance = config.GetFloatDefault("AiPlayerbot.JumpInPlaceChance", 0.50f);
    jumpBackwardChance = config.GetFloatDefault("AiPlayerbot.JumpBackwardChance", 0.10f);
    jumpHeightLimit = config.GetFloatDefault("AiPlayerbot.JumpHeightLimit", 60.f);
    jumpVSpeed = config.GetFloatDefault("AiPlayerbot.JumpVSpeed", 7.96f);
    jumpHSpeed = config.GetFloatDefault("AiPlayerbot.JumpHSpeed", 7.0f);
    jumpInBg = config.GetBoolDefault("AiPlayerbot.JumpInBg", false);
    jumpWithPlayer = config.GetBoolDefault("AiPlayerbot.JumpWithPlayer", false);
    jumpFollow = config.GetBoolDefault("AiPlayerbot.JumpFollow", true);
    jumpChase = config.GetBoolDefault("AiPlayerbot.JumpChase", true);
    useKnockback = config.GetBoolDefault("AiPlayerbot.UseKnockback", true);

    iterationsPerTick = config.GetIntDefault("AiPlayerbot.IterationsPerTick", 100);

    allowGuildBots = config.GetBoolDefault("AiPlayerbot.AllowGuildBots", true);
    allowMultiAccountAltBots = config.GetBoolDefault("AiPlayerbot.AllowMultiAccountAltBots", true);

    randomBotMapsAsString = config.GetStringDefault("AiPlayerbot.RandomBotMaps", "0,1,530,571");
    LoadList<std::vector<uint32> >(randomBotMapsAsString, randomBotMaps);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomBotQuestItems", "6948,5175,5176,5177,5178,16309,12382,13704,11000,22754"), randomBotQuestItems);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomBotSpellIds", "54197"), randomBotSpellIds);
	LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.PvpProhibitedZoneIds", "2255,656,2361,2362,2363,976,35,2268,3425,392,541,1446,3828,3712,3738,3565,3539,3623,4152,3988,4658,4284,4418,4436,4275,4323"), pvpProhibitedZoneIds);

#ifndef MANGOSBOT_ZERO
    // disable pvp near dark portal if event is active
    if (sWorldState.GetExpansion() == EXPANSION_NONE)
        pvpProhibitedZoneIds.insert(pvpProhibitedZoneIds.begin(), 72);
#endif

    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.RandomBotQuestIds", "7848,3802,5505,6502,7761,9378"), randomBotQuestIds);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.ImmuneSpellIds", ""), immuneSpellIds);

    botAutologin = BotAutoLogin(config.GetIntDefault("AiPlayerbot.BotAutologin", 0));
    randomBotAutologin = config.GetBoolDefault("AiPlayerbot.RandomBotAutologin", true);
    randomBotAutoCreate = config.GetBoolDefault("AiPlayerbot.RandomBotAutoCreate", true);
    minRandomBots = config.GetIntDefault("AiPlayerbot.MinRandomBots", 50);
    maxRandomBots = config.GetIntDefault("AiPlayerbot.MaxRandomBots", 200);
    randomBotUpdateInterval = config.GetIntDefault("AiPlayerbot.RandomBotUpdateInterval", 1 * 1000);
    randomBotCountChangeMinInterval = config.GetIntDefault("AiPlayerbot.RandomBotCountChangeMinInterval", 1 * 1800);
    randomBotCountChangeMaxInterval = config.GetIntDefault("AiPlayerbot.RandomBotCountChangeMaxInterval", 2 * 3600);
    randomBotTimedLogout = config.GetBoolDefault("AiPlayerbot.RandomBotTimedLogout", true);
    randomBotTimedOffline = config.GetBoolDefault("AiPlayerbot.RandomBotTimedOffline", false);
    minRandomBotInWorldTime = config.GetIntDefault("AiPlayerbot.MinRandomBotInWorldTime", 1 * 1800);
    maxRandomBotInWorldTime = config.GetIntDefault("AiPlayerbot.MaxRandomBotInWorldTime", 6 * 3600);
    minRandomBotRandomizeTime = config.GetIntDefault("AiPlayerbot.MinRandomBotRandomizeTime", 6 * 3600);
    maxRandomBotRandomizeTime = config.GetIntDefault("AiPlayerbot.MaxRandomRandomizeTime", 24 * 3600);
    minRandomBotChangeStrategyTime = config.GetIntDefault("AiPlayerbot.MinRandomBotChangeStrategyTime", 1800);
    maxRandomBotChangeStrategyTime = config.GetIntDefault("AiPlayerbot.MaxRandomBotChangeStrategyTime", 2 * 3600);
    minRandomBotReviveTime = config.GetIntDefault("AiPlayerbot.MinRandomBotReviveTime", 60);
    maxRandomBotReviveTime = config.GetIntDefault("AiPlayerbot.MaxRandomReviveTime", 300);
    enableRandomTeleports = config.GetBoolDefault("AiPlayerbot.EnableRandomTeleports", true);
    enableMinimalMove = config.GetBoolDefault("AiPlayerbot.EnableMinimalMove", true);

    // Staged Outland travel (2026-09-07): far party bots stage in Shattrath and taxi to the player.
    outlandStagedTravelEnabled = config.GetBoolDefault("AiPlayerbot.OutlandStagedTravel.Enabled", true);
    outlandStagedTravelMinLevel = config.GetIntDefault("AiPlayerbot.OutlandStagedTravel.MinLevel", 70);
    outlandStagedTravelTriggerDistance = config.GetFloatDefault("AiPlayerbot.OutlandStagedTravel.TriggerDistance", 300.0f);
    outlandStagedTravelLearnTaxiNodes = config.GetBoolDefault("AiPlayerbot.OutlandStagedTravel.LearnTaxiNodes", true);
    outlandStagedTravelStageRadius = config.GetFloatDefault("AiPlayerbot.OutlandStagedTravel.StageRadius", 200.0f);

    randomBotTeleportDistance = config.GetIntDefault("AiPlayerbot.RandomBotTeleportDistance", 1000);
    transportTeleportType = config.GetIntDefault("AiPlayerbot.TransportTeleportType", 2);
    randomBotTeleportNearPlayer = config.GetBoolDefault("AiPlayerbot.RandomBotTeleportNearPlayer", false);
    randomBotTeleportNearPlayerMaxAmount = config.GetIntDefault("AiPlayerbot.RandomBotTeleportNearPlayerMaxAmount", 0);
    randomBotTeleportNearPlayerMaxAmountRadius = config.GetFloatDefault("AiPlayerbot.RandomBotTeleportNearPlayerMaxAmountRadius", 0.0f);
    randomBotTeleportMinInterval = config.GetIntDefault("AiPlayerbot.RandomBotTeleportTeleportMinInterval", 2 * 3600);
    randomBotTeleportMaxInterval = config.GetIntDefault("AiPlayerbot.RandomBotTeleportTeleportMaxInterval", 48 * 3600);
    randomBotsMaxLoginsPerInterval = config.GetIntDefault("AiPlayerbot.RandomBotsMaxLoginsPerInterval", 10);
    randomBotsPerInterval = config.GetIntDefault("AiPlayerbot.RandomBotsPerInterval", 0);
    minRandomBotsPriceChangeInterval = config.GetIntDefault("AiPlayerbot.MinRandomBotsPriceChangeInterval", 2 * 3600);
    maxRandomBotsPriceChangeInterval = config.GetIntDefault("AiPlayerbot.MaxRandomBotsPriceChangeInterval", 48 * 3600);
    //Auction house settings
    shouldQueryAHListingsOutsideOfAH = config.GetBoolDefault("AiPlayerbot.ShouldQueryAHListingsOutsideOfAH", true);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.AhOverVendorItemIds", ""), ahOverVendorItemIds);
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.VendorOverAHItemIds", ""), vendorOverAHItemIds);
    botCheckAllAuctionListings = config.GetBoolDefault("AiPlayerbot.BotCheckAllAuctionListings", false);
    botsSaveEpics = config.GetBoolDefault("AiPlayerbot.BotsSaveEpics", true);
    //
    randomBotJoinLfg = config.GetBoolDefault("AiPlayerbot.RandomBotJoinLfg", true);
    logRandomBotJoinLfg = config.GetBoolDefault("AiPlayerbot.LogRandomBotJoinLfg", false);
    randomBotJoinBG = config.GetBoolDefault("AiPlayerbot.RandomBotJoinBG", true);
    randomBotAutoJoinBG = config.GetBoolDefault("AiPlayerbot.RandomBotAutoJoinBG", false);
    arenaPlayerQueueFill = config.GetBoolDefault("AiPlayerbot.ArenaPlayerQueueFill", false);
    arenaPlayerQueueFillMinLevel = std::max<int32>(10, std::min<int32>(DEFAULT_MAX_LEVEL,
        config.GetIntDefault("AiPlayerbot.ArenaPlayerQueueFillMinLevel", DEFAULT_MAX_LEVEL)));
    arenaPlayerQueueFillMaxTeamSize = std::max<int32>(2, std::min<int32>(5,
        config.GetIntDefault("AiPlayerbot.ArenaPlayerQueueFillMaxTeamSize", 3)));
    arenaPlayerQueueDebug = config.GetBoolDefault("AiPlayerbot.ArenaPlayerQueueDebug", false);
    arenaCoordination = config.GetBoolDefault("AiPlayerbot.ArenaCoordination", false);
    int32 const configuredArenaRetention = config.GetIntDefault("AiPlayerbot.ArenaFocusTargetRetentionSeconds", 3);
    arenaFocusTargetRetentionSeconds = static_cast<uint32>(std::max<int32>(0, std::min<int32>(30, configuredArenaRetention)));
    arenaBurstSync = config.GetBoolDefault("AiPlayerbot.ArenaBurstSync", false);
    float const configuredArenaBurstHealth = config.GetFloatDefault("AiPlayerbot.ArenaBurstHealthPct", 50.0f);
    arenaBurstHealthPct = std::max(1.0f, std::min(100.0f, configuredArenaBurstHealth));
    randomBotBracketCount = config.GetIntDefault("AiPlayerbot.RandomBotBracketCount", 3);
    logInGroupOnly = config.GetBoolDefault("AiPlayerbot.LogInGroupOnly", true);
    logValuesPerTick = config.GetBoolDefault("AiPlayerbot.LogValuesPerTick", false);
    groupBotTraceEnabled = config.GetBoolDefault("AiPlayerbot.GroupBotTrace.Enabled", true);
    groupBotTraceOwner = config.GetStringDefault("AiPlayerbot.GroupBotTrace.Owner", "");
    groupBotTraceOwnerAccount = config.GetIntDefault("AiPlayerbot.GroupBotTrace.OwnerAccount", 0);
    groupBotTraceBots = config.GetStringDefault("AiPlayerbot.GroupBotTrace.Bots",
        config.GetStringDefault("AiPlayerbot.GroupBotTrace.Bot", ""));
    groupBotTraceMaxTrackedBots = static_cast<uint32>(std::max<int32>(1, std::min<int32>(25,
        config.GetIntDefault("AiPlayerbot.GroupBotTrace.MaxTrackedBots", 25))));
    groupBotTraceFullActionTrace = config.GetBoolDefault("AiPlayerbot.GroupBotTrace.FullActionTrace", false);
    groupBotTraceReasons = config.GetBoolDefault("AiPlayerbot.GroupBotTrace.Reasons", true);
    groupBotTraceFile = config.GetStringDefault("AiPlayerbot.GroupBotTrace.File", "PlayerBotGroupTrace.log");
    groupBotDamageLogEnabled = config.GetBoolDefault("AiPlayerbot.GroupBotDamageLog.Enabled", true);
    groupBotDamageLogFile = config.GetStringDefault("AiPlayerbot.GroupBotDamageLog.File", "PlayerBotDamageLog.log");
    groupBotTraceSurroundingRadius = std::max(1.0f, std::min(200.0f,
        config.GetFloatDefault("AiPlayerbot.GroupBotTrace.SurroundingRadius", 60.0f)));
    groupBotTraceSnapshotIntervalMs = static_cast<uint32>(std::max<int32>(250, std::min<int32>(60000,
        config.GetIntDefault("AiPlayerbot.GroupBotTrace.SnapshotIntervalMs", 1000))));
    groupBotTraceDeduplicateMs = static_cast<uint32>(std::max<int32>(0, std::min<int32>(60000,
        config.GetIntDefault("AiPlayerbot.GroupBotTrace.DeduplicateMs", 2000))));
    groupBotTraceMaxNearbyUnits = static_cast<uint32>(std::max<int32>(1, std::min<int32>(100,
        config.GetIntDefault("AiPlayerbot.GroupBotTrace.MaxNearbyUnits", 30))));
    fleeingEnabled = config.GetBoolDefault("AiPlayerbot.FleeingEnabled", true);
    summonAtInnkeepersEnabled = config.GetBoolDefault("AiPlayerbot.SummonAtInnkeepersEnabled", true);
    randomBotMinLevel = config.GetIntDefault("AiPlayerbot.RandomBotMinLevel", 1);
    randomBotMaxLevel = config.GetIntDefault("AiPlayerbot.RandomBotMaxLevel", 255);
    randomBotLoginAtStartup = config.GetBoolDefault("AiPlayerbot.RandomBotLoginAtStartup", true);
    randomBotTeleLevel = config.GetIntDefault("AiPlayerbot.RandomBotTeleLevel", 5);
    openGoSpell = config.GetIntDefault("AiPlayerbot.OpenGoSpell", 6477);

    randomChangeMultiplier = config.GetFloatDefault("AiPlayerbot.RandomChangeMultiplier", 1.0);

    randomBotCombatStrategies = config.GetStringDefault("AiPlayerbot.RandomBotCombatStrategies", "-threat,+custom::say");
    randomBotNonCombatStrategies = config.GetStringDefault("AiPlayerbot.RandomBotNonCombatStrategies", "+custom::say");
    randomBotReactStrategies = config.GetStringDefault("AiPlayerbot.RandomBotReactStrategies", "");
    randomBotDeadStrategies = config.GetStringDefault("AiPlayerbot.RandomBotDeadStrategies", "");
    combatStrategies = config.GetStringDefault("AiPlayerbot.CombatStrategies", "");
    nonCombatStrategies = config.GetStringDefault("AiPlayerbot.NonCombatStrategies", "+return,+delayed roll");
    reactStrategies = config.GetStringDefault("AiPlayerbot.ReactStrategies", "");
    deadStrategies = config.GetStringDefault("AiPlayerbot.DeadStrategies", "");

    commandPrefix = config.GetStringDefault("AiPlayerbot.CommandPrefix", "");
    raidInviteBots = config.GetStringDefault("AiPlayerbot.RaidInvite.Bots", "");
    raidInvitePresets.clear();
    for (std::string presetName : split(config.GetStringDefault("AiPlayerbot.RaidInvite.Presets", ""), ','))
    {
        size_t first = presetName.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
            continue;
        presetName = presetName.substr(first, presetName.find_last_not_of(" \t\r\n") - first + 1);
        std::string presetKey = presetName;
        for (char& c : presetKey)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (presetKey.empty())
            continue;
        std::string roster = config.GetStringDefault(("AiPlayerbot.RaidInvite.Preset." + presetName).c_str(), "");
        if (roster.empty() && presetKey != presetName)
            roster = config.GetStringDefault(("AiPlayerbot.RaidInvite.Preset." + presetKey).c_str(), "");
        if (!roster.empty())
            raidInvitePresets[presetKey] = roster;
    }
    commandSeparator = config.GetStringDefault("AiPlayerbot.CommandSeparator", "\\\\");

    commandServerPort = config.GetIntDefault("AiPlayerbot.CommandServerPort", 0);
    perfMonEnabled = config.GetBoolDefault("AiPlayerbot.PerfMonEnabled", false);
    bExplicitDbStoreSave = config.GetBoolDefault("AiPlayerbot.ExplicitDbStoreSave", false);

    randomBotLoginWithPlayer = config.GetBoolDefault("AiPlayerbot.RandomBotLoginWithPlayer", false);
    asyncBotLogin = config.GetBoolDefault("AiPlayerbot.AsyncBotLogin", false);
    preloadHolders = config.GetBoolDefault("AiPlayerbot.PreloadHolders", false);
    
    freeRoomForNonSpareBots = config.GetIntDefault("AiPlayerbot.FreeRoomForNonSpareBots", 1);

    loginBotsNearPlayerRange = config.GetIntDefault("AiPlayerbot.LoginBotsNearPlayerRange", 1000);
    
    LoadListString<std::vector<std::string> >(config.GetStringDefault("AiPlayerbot.DefaultLoginCriteria", "maxbots,spareroom,offline"), defaultLoginCriteria);

    std::vector<std::string> criteriaValues = configA->GetValues("AiPlayerbot.LoginCriteria");
    std::sort(criteriaValues.begin(), criteriaValues.end());
    loginCriteria.clear();
    for (auto& value : criteriaValues)
    {
        loginCriteria.push_back({});
        LoadListString<std::vector<std::string> >(config.GetStringDefault(value, ""), loginCriteria.back());
    }

    if (criteriaValues.empty())
    {
        loginCriteria.push_back({ "group" });
        loginCriteria.push_back({ "arena" });
        loginCriteria.push_back({ "bg" });
        loginCriteria.push_back({ "guild" });
        loginCriteria.push_back({ "logoff,classrace,level,online" });
        loginCriteria.push_back({ "logoff,classrace,level" });
        loginCriteria.push_back({ "logoff,classrace" });
    }

#ifdef GenerateBotTests
    startupRunTests.clear();
    startupRunTestsPending = false;

    std::vector<std::string> runTestValues = configA->GetValues("AiPlayerbot.RunTest");
    std::sort(runTestValues.begin(), runTestValues.end(), [](const std::string& left, const std::string& right)
    {
        auto readRunTestIndex = [](const std::string& key, uint32& index) -> bool
        {
            const size_t dotPos = key.find_last_of('.');
            const std::string suffix = dotPos == std::string::npos ? key : key.substr(dotPos + 1);

            if (suffix.find("runtest") != 0)
                return false;

            const std::string number = suffix.substr(7);
            if (number.empty())
                return false;

            if (!std::all_of(number.begin(), number.end(), ::isdigit))
                return false;

            index = static_cast<uint32>(std::stoul(number));
            return true;
        };

        uint32 leftIndex = 0;
        uint32 rightIndex = 0;
        const bool leftHasIndex = readRunTestIndex(left, leftIndex);
        const bool rightHasIndex = readRunTestIndex(right, rightIndex);

        if (leftHasIndex != rightHasIndex)
            return leftHasIndex;

        if (leftHasIndex && leftIndex != rightIndex)
            return leftIndex < rightIndex;

        return left < right;
    });

    for (const std::string& runTestKey : runTestValues)
    {
        std::string runTestParam = boost::algorithm::trim_copy(config.GetStringDefault(runTestKey, ""));
        if (!runTestParam.empty())
            startupRunTests.push_back(runTestParam);
    }

    startupRunTestsPending = !startupRunTests.empty();
    if (startupRunTestsPending)
        sLog.outString("Loaded %u startup runtest entries from config", static_cast<uint32>(startupRunTests.size()));
#endif
    

    for (uint32 level = 1; level <= DEFAULT_MAX_LEVEL; ++level)
    {
        levelProbability[level] = config.GetIntDefault("AiPlayerbot.LevelProbability." + std::to_string(level), 100);
    }

    sLog.outString("Loading Race/Class probabilities");

    classRaceProbabilityTotal = 0;

    useFixedClassRaceCounts = config.GetBoolDefault("AiPlayerbot.ClassRace.UseFixedClassRaceCounts", false);
    RandomPlayerbotFactory factory(0);

    for (uint32 race = 1; race < MAX_RACES; ++race)
    {
        //Set race defaults
        if (race > 0)
        {
            int rProb = config.GetIntDefault("AiPlayerbot.ClassRaceProb.0." + std::to_string(race), 100);

            for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
            {
                classRaceProbability[cls][race] = rProb;
            }
        }
    }

    //Class overrides
    for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
    {
        int cProb = config.GetIntDefault("AiPlayerbot.ClassRaceProb." + std::to_string(cls), -1);

        if (cProb >= 0)
        {
            for (uint32 race = 1; race < MAX_RACES; ++race)
            {
                classRaceProbability[cls][race] = cProb;
            }
        }
    }

    //Race Class overrides
    for (uint32 race = 1; race < MAX_RACES; ++race)
    {
        for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
        {
            int rcProb = config.GetIntDefault("AiPlayerbot.ClassRaceProb." + std::to_string(cls) + "." + std::to_string(race), -1);
            if (rcProb >= 0)
                classRaceProbability[cls][race] = rcProb;

            if (!factory.isAvailableRace(cls, race))
                classRaceProbability[cls][race] = 0;
            else
                classRaceProbabilityTotal += classRaceProbability[cls][race];
        }
    }

    if (useFixedClassRaceCounts)
    {

        // Warn about unsupported config keys
        for (uint32 race = 1; race < MAX_RACES; ++race)
        {
            std::string raceKey = "AiPlayerbot.ClassRaceProb.0." + std::to_string(race);
            int val = config.GetIntDefault(raceKey.c_str(), -1);
            if (val >= 0)
                sLog.outError("Fixed class/race counts does not yet support '%s' (race-only). This config entry will be ignored.", raceKey.c_str());
        }

        for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
        {
            std::string classKey = "AiPlayerbot.ClassRaceProb." + std::to_string(cls);
            int val = config.GetIntDefault(classKey.c_str(), -1);
            if (val >= 0)
                sLog.outError("Fixed class/race counts does not yet support '%s' (class-only). This config entry will be ignored.", classKey.c_str());
        }

        //Parse and build fixedClassRacesCounts
        {
            for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
	    {
	        for (uint32 race = 1; race < MAX_RACES; ++race)
	        {
		    std::string key = "AiPlayerbot.ClassRaceProb." + std::to_string(cls) + "." + std::to_string(race);
		    int count = config.GetIntDefault(key, -1);

		    if (count >= 0 && factory.isAvailableRace(cls, race))
		    {
		        fixedClassRaceCounts[{cls, race}] = count;
		    }
	        }
	    }
        }
    }

    botCheatMask = uint32(CheatAction::GetCheatMask(config.GetStringDefault("AiPlayerbot.BotCheats", "taxi,item,breath")));

    rndBotCheatMask = uint32(CheatAction::GetCheatMask(config.GetStringDefault("AiPlayerbot.RndBotCheats", "taxi,item,breath")));    

    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.AllowedLogFiles", ""), allowedLogFiles);
    if (groupBotTraceEnabled && std::find(allowedLogFiles.begin(), allowedLogFiles.end(), groupBotTraceFile) == allowedLogFiles.end())
        allowedLogFiles.push_back(groupBotTraceFile);
    // Always allow the damage log file: ".botdamagelog on" enables it at runtime
    // even when AiPlayerbot.GroupBotDamageLog.Enabled is set to 0 (the default is 1).
    if (std::find(allowedLogFiles.begin(), allowedLogFiles.end(), groupBotDamageLogFile) == allowedLogFiles.end())
        allowedLogFiles.push_back(groupBotDamageLogFile);
    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.DebugFilter", "add gathering loot,check values,emote,check mount state,jump"), debugFilter);

    worldBuffs.clear();

    //Get all config values starting with AiPlayerbot.WorldBuff
    std::vector<std::string> values = configA->GetValues("AiPlayerbot.WorldBuff");

    if (values.size())
    {
        sLog.outString("Loading WorldBuffs");
        BarGoLink wbuffBar(values.size());

        for (auto value : values)
        {
            std::vector<std::string> ids = split(value, '.');
            std::vector<uint32> params = { 0,0,0,0,0,0 };

            //Extract faction, class, spec, minlevel, maxlevel
            for (uint8 i = 0; i < 6; i++)
                if (ids.size() > i + 2)
                    params[i] = stoi(ids[i + 2]);

            //Get list of buffs for this combination.
            std::list<uint32> buffs;
            LoadList<std::list<uint32>>(config.GetStringDefault(value, ""), buffs);

            //Store buffs for later application.
            for (auto buff : buffs)
            {
                worldBuff wb = { buff, params[0], params[1], params[2], params[3], params[4], params[5] };
                worldBuffs.push_back(wb);
            }

            wbuffBar.step();
        }
    }

    randomBotAccountPrefix = config.GetStringDefault("AiPlayerbot.RandomBotAccountPrefix", "rndbot");
    randomBotAccountCount = config.GetIntDefault("AiPlayerbot.RandomBotAccountCount", 50);
    deleteRandomBotAccounts = config.GetBoolDefault("AiPlayerbot.DeleteRandomBotAccounts", false);
    randomBotGuildCount = config.GetIntDefault("AiPlayerbot.RandomBotGuildCount", 20);
    deleteRandomBotGuilds = config.GetBoolDefault("AiPlayerbot.DeleteRandomBotGuilds", false);

    //arena
    randomBotArenaTeamCount = config.GetIntDefault("AiPlayerbot.RandomBotArenaTeamCount", 20);
    deleteRandomBotArenaTeams = config.GetBoolDefault("AiPlayerbot.DeleteRandomBotArenaTeams", false);

    //cosmetics (by lidocain)
    randomBotShowCloak = config.GetBoolDefault("AiPlayerbot.RandomBotShowCloak", false);
    randomBotShowHelmet = config.GetBoolDefault("AiPlayerbot.RandomBotShowHelmet", false);

	//SPP switches
    enableGreet = config.GetBoolDefault("AiPlayerbot.EnableGreet", false);
	disableRandomLevels = config.GetBoolDefault("AiPlayerbot.DisableRandomLevels", false);
    instantRandomize = config.GetBoolDefault("AiPlayerbot.InstantRandomize", true);
    randomBotRandomPassword = config.GetBoolDefault("AiPlayerbot.RandomBotRandomPassword", true);
    playerbotsXPrate = config.GetFloatDefault("AiPlayerbot.XPRate", 1.0f);
    disableBotOptimizations = config.GetBoolDefault("AiPlayerbot.DisableBotOptimizations", false);
    disableActivityPriorities = config.GetBoolDefault("AiPlayerbot.DisableActivityPriorities", false);
    forceActiveWhenNearPlayer = config.GetBoolDefault("AiPlayerbot.ForceActiveWhenNearPlayer", false);
    limitCombatActivity = config.GetBoolDefault("AiPlayerbot.LimitCombatActivity", false);
    guildOrderAlwaysActive = config.GetBoolDefault("AiPlayerbot.GuildOrderAlwaysActive", true);
    botActiveAlone = config.GetIntDefault("AiPlayerbot.botActiveAlone", 10);
    botStandby = config.GetBoolDefault("AiPlayerbot.BotStandby", true);
    diffWithPlayer = config.GetIntDefault("AiPlayerbot.DiffWithPlayer", 100);
    diffEmpty = config.GetIntDefault("AiPlayerbot.DiffEmpty", 200);
    RandombotsWalkingRPG = config.GetBoolDefault("AiPlayerbot.RandombotsWalkingRPG", false);
    RandombotsWalkingRPGInDoors = config.GetBoolDefault("AiPlayerbot.RandombotsWalkingRPG.InDoors", false);
    minEnchantingBotLevel = config.GetIntDefault("AiPlayerbot.minEnchantingBotLevel", 60);
    randombotStartingLevel = config.GetIntDefault("AiPlayerbot.randombotStartingLevel", 5);
    gearscorecheck = config.GetBoolDefault("AiPlayerbot.GearScoreCheck", false);
    levelCheck = config.GetIntDefault("AiPlayerbot.LevelCheck", 30);
	randomBotPreQuests = config.GetBoolDefault("AiPlayerbot.PreQuests", true);
    randomBotSayWithoutMaster = config.GetBoolDefault("AiPlayerbot.RandomBotSayWithoutMaster", false);
    randomBotInvitePlayer = config.GetBoolDefault("AiPlayerbot.RandomBotInvitePlayer", true);
    randomBotGroupNearby = config.GetBoolDefault("AiPlayerbot.RandomBotGroupNearby", true);
    randomBotRaidNearby = config.GetBoolDefault("AiPlayerbot.RandomBotRaidNearby", true);
    randomBotGuildNearby = config.GetBoolDefault("AiPlayerbot.RandomBotGuildNearby", true);
    inviteChat = config.GetBoolDefault("AiPlayerbot.InviteChat", true);
    enableOffSpecStrategies = config.GetBoolDefault("AiPlayerbot.EnableOffSpecStrategies", true);
    useWanderAsDefaultFollowStrategy = config.GetBoolDefault("AiPlayerbot.UseWanderAsDefaultFollowStrategy", true);
    defaultFormation = config.GetStringDefault("AiPlayerbot.DefaultFormation", "near");

    guildMaxBotLimit = config.GetIntDefault("AiPlayerbot.GuildMaxBotLimit", 1000);

    ////////////////////////////
    enableBroadcasts = config.GetBoolDefault("AiPlayerbot.EnableBroadcasts", true);

    //broadcastChanceMaxValue is used in urand(1, broadcastChanceMaxValue) for broadcasts,
    //lowering it will increase the chance, setting it to 0 will disable broadcasts
    //for internal use, not intended to be change by the user
    broadcastChanceMaxValue = enableBroadcasts ? 30000 : 0;

    //all broadcast chances should be in range 1-broadcastChanceMaxValue, value of 0 will disable this particular broadcast
    //setting value to max does not guarantee the broadcast, as there are some internal randoms as well
    broadcastToGuildGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToGuildGlobalChance", 30000);
    broadcastToWorldGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToWorldGlobalChance", 30000);
    broadcastToGeneralGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToGeneralGlobalChance", 30000);
    broadcastToTradeGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToTradeGlobalChance", 30000);
    broadcastToLFGGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToLFGGlobalChance", 30000);
    broadcastToLocalDefenseGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToLocalDefenseGlobalChance", 30000);
    broadcastToWorldDefenseGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToWorldDefenseGlobalChance", 30000);
    broadcastToGuildRecruitmentGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToGuildRecruitmentGlobalChance", 30000);
    broadcastToSayGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToSayGlobalChance", 30000);
    broadcastToYellGlobalChance = config.GetIntDefault("AiPlayerbot.BroadcastToYellGlobalChance", 30000);

    broadcastChanceLootingItemPoor = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemPoor", 30);
    broadcastChanceLootingItemNormal = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemNormal", 300);
    broadcastChanceLootingItemUncommon = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemUncommon", 10000);
    broadcastChanceLootingItemRare = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemRare", 20000);
    broadcastChanceLootingItemEpic = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemEpic", 30000);
    broadcastChanceLootingItemLegendary = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemLegendary", 30000);
    broadcastChanceLootingItemArtifact = config.GetIntDefault("AiPlayerbot.BroadcastChanceLootingItemArtifact", 30000);

    broadcastChanceQuestAccepted = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestAccepted", 6000);
    broadcastChanceQuestUpdateObjectiveCompleted = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestUpdateObjectiveCompleted", 300);
    broadcastChanceQuestUpdateObjectiveProgress = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestUpdateObjectiveProgress", 300);
    broadcastChanceQuestUpdateFailedTimer = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestUpdateFailedTimer", 300);
    broadcastChanceQuestUpdateComplete = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestUpdateComplete", 1000);
    broadcastChanceQuestTurnedIn = config.GetIntDefault("AiPlayerbot.BroadcastChanceQuestTurnedIn", 10000);

    broadcastChanceKillNormal = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillNormal", 30);
    broadcastChanceKillElite = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillElite", 300);
    broadcastChanceKillRareelite = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillRareelite", 3000);
    broadcastChanceKillWorldboss = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillWorldboss", 20000);
    broadcastChanceKillRare = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillRare", 10000);
    broadcastChanceKillUnknown = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillUnknown", 100);
    broadcastChanceKillPet = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillPet", 10);
    broadcastChanceKillPlayer = config.GetIntDefault("AiPlayerbot.BroadcastChanceKillPlayer", 30);

    broadcastChanceLevelupGeneric = config.GetIntDefault("AiPlayerbot.BroadcastChanceLevelupGeneric", 20000);
    broadcastChanceLevelupTenX = config.GetIntDefault("AiPlayerbot.BroadcastChanceLevelupTenX", 30000);
    broadcastChanceLevelupMaxLevel = config.GetIntDefault("AiPlayerbot.BroadcastChanceLevelupMaxLevel", 30000);

    broadcastChanceSuggestInstance = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestInstance", 5000);
    broadcastChanceSuggestQuest = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestQuest", 10000);
    broadcastChanceSuggestGrindMaterials = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestGrindMaterials", 5000);
    broadcastChanceSuggestGrindReputation = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestGrindReputation", 5000);
    broadcastChanceSuggestSell = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestSell", 300);
    broadcastChanceSuggestSomething = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestSomething", 30000);

    broadcastChanceSuggestSomethingToxic = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestSomethingToxic", 0);

    broadcastChanceSuggestToxicLinks = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestToxicLinks", 0);
    toxicLinksPrefix = config.GetStringDefault("AiPlayerbot.ToxicLinksPrefix", "gnomes");

    broadcastChanceSuggestThunderfury = config.GetIntDefault("AiPlayerbot.BroadcastChanceSuggestThunderfury", 1);

    //does not depend on global chance
    broadcastChanceGuildManagement = config.GetIntDefault("AiPlayerbot.BroadcastChanceGuildManagement", 30000);
    ////////////////////////////

    toxicLinksRepliesChance = config.GetIntDefault("AiPlayerbot.ToxicLinksRepliesChance", 30); //0-100
    thunderfuryRepliesChance = config.GetIntDefault("AiPlayerbot.ThunderfuryRepliesChance", 40); //0-100
    guildRepliesRate = config.GetIntDefault("AiPlayerbot.GuildRepliesRate", 100); //0-100

    botAcceptDuelMinimumLevel = config.GetIntDefault("AiPlayerbot.BotAcceptDuelMinimumLevel", 10);

    randomBotFormGuild = config.GetBoolDefault("AiPlayerbot.RandomBotFormGuild", true);

    boostFollow = config.GetBoolDefault("AiPlayerbot.BoostFollow", false);
    turnInRpg = config.GetBoolDefault("AiPlayerbot.TurnInRpg", false);
    shareTargets = config.GetBoolDefault("AiPlayerbot.ShareTargets", true);
    globalSoundEffects = config.GetBoolDefault("AiPlayerbot.GlobalSoundEffects", false);
    nonGmFreeSummon = config.GetBoolDefault("AiPlayerbot.NonGmFreeSummon", false);

    //SPP automation
    autoPickReward = config.GetStringDefault("AiPlayerbot.AutoPickReward", "no");
    autoEquipUpgradeLoot = config.GetBoolDefault("AiPlayerbot.AutoEquipUpgradeLoot", false);
    autoGemNewEquipment = config.GetBoolDefault("AiPlayerbot.AutoGemNewEquipment", true);
    autoEnchantNewEquipment = config.GetBoolDefault("AiPlayerbot.AutoEnchantNewEquipment", true);
    autoEnchantUpgradeLoot = config.GetBoolDefault("AiPlayerbot.AutoEnchantUpgradeLoot", false);
    companionInitReputations = config.GetBoolDefault("AiPlayerbot.CompanionInitReputations", true);
    syncQuestWithPlayer = config.GetBoolDefault("AiPlayerbot.SyncQuestWithPlayer", false);
    syncQuestForPlayer = config.GetBoolDefault("AiPlayerbot.SyncQuestForPlayer", false);
    autoTrainSpells = config.GetStringDefault("AiPlayerbot.AutoTrainSpells", "no");
    autoPickTalents = config.GetStringDefault("AiPlayerbot.AutoPickTalents", "no");
    autoLearnTrainerSpells = config.GetBoolDefault("AiPlayerbot.AutoLearnTrainerSpells", false);
    autoLearnQuestSpells = config.GetBoolDefault("AiPlayerbot.AutoLearnQuestSpells", false);
    autoLearnDroppedSpells = config.GetBoolDefault("AiPlayerbot.AutoLearnDroppedSpells", false);
    autoDoQuests = config.GetBoolDefault("AiPlayerbot.AutoDoQuests", true);
    syncLevelWithPlayers = config.GetBoolDefault("AiPlayerbot.SyncLevelWithPlayers", false);
    syncLevelMaxAbove = config.GetIntDefault("AiPlayerbot.SyncLevelMaxAbove", 5);
    syncLevelNoPlayer = config.GetIntDefault("AiPlayerbot.SyncLevelNoPlayer", randombotStartingLevel);
    syncAltLevelToMaster = config.GetBoolDefault("AiPlayerbot.SyncAltLevelToMaster", false);
    tweakValue = config.GetIntDefault("AiPlayerbot.TweakValue", 0);
    talentsInPublicNote = config.GetBoolDefault("AiPlayerbot.TalentsInPublicNote", false);
    respawnModNeutral = config.GetFloatDefault("AiPlayerbot.RespawnModNeutral", 10.0f);
    respawnModHostile = config.GetFloatDefault("AiPlayerbot.RespawnModHostile", 5.0f);
    respawnModThreshold = config.GetIntDefault("AiPlayerbot.RespawnModThreshold", 10);
    respawnModMax = config.GetIntDefault("AiPlayerbot.RespawnModMax", 18);
    respawnModForPlayerBots = config.GetBoolDefault("AiPlayerbot.RespawnModForPlayerBots", false);
    respawnModForInstances = config.GetBoolDefault("AiPlayerbot.RespawnModForInstances", false);

    //LLM START
    llmEnabled = config.GetIntDefault("AiPlayerbot.LLMEnabled", 1);
    llmApiEndpoint = config.GetStringDefault("AiPlayerbot.LLMApiEndpoint", "http://127.0.0.1:5001/api/v1/generate");
    try {
        llmEndPointUrl = parseUrl(llmApiEndpoint);
    }
    catch (const std::invalid_argument& e) {
        sLog.outError("Unable to parse LLMApiEndpoint url: %s", e.what());
    }
    llmApiKey = config.GetStringDefault("AiPlayerbot.LLMApiKey", "");    
    llmApiJson = config.GetStringDefault("AiPlayerbot.LLMApiJson", "{ \"max_length\": 100, \"prompt\": \"[<pre prompt>]<context> <prompt> <post prompt>\"}");
    llmContextLength = config.GetIntDefault("AiPlayerbot.LLMContextLength", 4096);
    llmGenerationTimeout = config.GetIntDefault("AiPlayerbot.LLMGenerationTimeout", 600);
    llmMaxSimultaniousGenerations = config.GetIntDefault("AiPlayerbot.LLMMaxSimultaniousGenerations", 100);
        
    
    llmPrePrompt = config.GetStringDefault("AiPlayerbot.LLMPrePrompt", "You are a roleplaying character in World of Warcraft: <expansion name>. Your name is <bot name>. The <other type> <other name> is speaking to you <channel name> and is an <other gender> <other race> <other class> of level <other level>. You are level <bot level> and play as a <bot gender> <bot race> <bot class> that is currently in <bot subzone> <bot zone>. Answer as a roleplaying character. Limit responses to 100 characters.");

    llmPreRpgPrompt = config.GetStringDefault("AiPlayerbot.LLMRpgPrompt", "In World of Warcraft: <expansion name> in <bot zone> <bot subzone> stands <bot type> <bot name> a level <bot level> <bot gender> <bot race> <bot class>."
        " Standing nearby is <unit type> <unit name> <unit subname> a level <unit level> <unit gender> <unit race> <unit faction> <unit class>. Answer as a roleplaying character. Limit responses to 100 characters.");



    llmPrompt = config.GetStringDefault("AiPlayerbot.LLMPrompt", "<receiver name>:<initial message>");
    llmPostPrompt = config.GetStringDefault("AiPlayerbot.LLMPostPrompt", "<sender name>:");

    llmResponseStartPattern = config.GetStringDefault("AiPlayerbot.LLMResponseStartPattern", R"(("text":\s*"))");
    llmResponseEndPattern = config.GetStringDefault("AiPlayerbot.LLMResponseEndPattern", R"(("|\b(?!<sender name>\b)(\w+):))");
    llmResponseDeletePattern = config.GetStringDefault("AiPlayerbot.LLMResponseDeletePattern", R"((\\n|<sender name>:|\\[^ ]+))");
    llmResponseSplitPattern = config.GetStringDefault("AiPlayerbot.LLMResponseSplitPattern", R"((\*.*?\*)|(\[.*?\])|(\'.*\')|([^\*\[\] ][^\*\[\]]+?[.?!]))");

    if (false) //Disable for release
    {
        sLog.outError("# AiPlayerbot.LLMResponseStartPattern = %s", llmResponseStartPattern.c_str());
        sLog.outError("# AiPlayerbot.LLMResponseEndPattern = %s", llmResponseEndPattern.c_str());
        sLog.outError("# AiPlayerbot.LLMResponseDeletePattern = %s", llmResponseDeletePattern.c_str());
        sLog.outError("# AiPlayerbot.LLMResponseSplitPattern = %s", llmResponseSplitPattern.c_str());
    }

    try {
        std::regex pattern(llmResponseStartPattern);
    }
    catch (const std::regex_error& e) {        
        sLog.outError("Regex error in %s: %s", llmResponseStartPattern.c_str(), e.what());
    }

    try {
        std::regex pattern(llmResponseEndPattern);
    }
    catch (const std::regex_error& e) {
        sLog.outError("Regex error in %s: %s", llmResponseEndPattern.c_str(), e.what());
    }

    try {
        std::regex pattern(llmResponseDeletePattern);
    }
    catch (const std::regex_error& e) {
        sLog.outError("Regex error in %s: %s", llmResponseDeletePattern.c_str(), e.what());
    }

    try {
        std::regex pattern(llmResponseSplitPattern);
    }
    catch (const std::regex_error& e) {
        sLog.outError("Regex error in %s: %s", llmResponseSplitPattern.c_str(), e.what());
    }

    llmGlobalContext = config.GetBoolDefault("AiPlayerbot.LLMGlobalContext", false);
    llmBotToBotChatChance = config.GetIntDefault("AiPlayerbot.LLMBotToBotChatChance", 0);
    llmRpgAIChatChance = config.GetIntDefault("AiPlayerbot.LLMRpgAIChatChance", 100);

    std::list<std::string> blockedChannels;
    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.LLMBlockedReplyChannels", ""), blockedChannels);
    std::map<std::string, ChatChannelSource> sourceName;
    sourceName["guild"] = ChatChannelSource::SRC_GUILD;
    sourceName["world"] = ChatChannelSource::SRC_WORLD;
    sourceName["general"] = ChatChannelSource::SRC_GENERAL;
    sourceName["trade"] = ChatChannelSource::SRC_TRADE;
    sourceName["lfg"] = ChatChannelSource::SRC_LOOKING_FOR_GROUP;
    sourceName["ldefence"] = ChatChannelSource::SRC_LOCAL_DEFENSE;
    sourceName["wdefence"] = ChatChannelSource::SRC_WORLD_DEFENSE;
    sourceName["grecruitement"] = ChatChannelSource::SRC_GUILD_RECRUITMENT;
    sourceName["say"] = ChatChannelSource::SRC_SAY;
    sourceName["whisper"] = ChatChannelSource::SRC_WHISPER;
    sourceName["emote"] = ChatChannelSource::SRC_EMOTE;
    sourceName["temote"] = ChatChannelSource::SRC_TEXT_EMOTE;
    sourceName["yell"] = ChatChannelSource::SRC_YELL;
    sourceName["party"] = ChatChannelSource::SRC_PARTY;
    sourceName["raid"] = ChatChannelSource::SRC_RAID;

    for (auto& channelName : blockedChannels)
        llmBlockedReplyChannels.insert(sourceName[channelName]);

    {
        std::string promptsFile = config.GetStringDefault("AiPlayerbot.LLMDefaultPromptsFile", "llm_character_card");
        LoadLLMDefaultPrompts(promptsFile);
    }

    // Gear progression system
    gearProgressionSystemEnabled = config.GetBoolDefault("AiPlayerbot.GearProgressionSystem.Enable", false);

    // Gear progression phase
    for (uint8 phase = 0; phase < MAX_GEAR_PROGRESSION_LEVEL; phase++)
    {
        std::ostringstream os; os << "AiPlayerbot.GearProgressionSystem." << std::to_string(phase) << ".MinItemLevel";
        gearProgressionSystemItemLevels[phase][0] = config.GetIntDefault(os.str().c_str(), 9999999);
        os.str(""); os << "AiPlayerbot.GearProgressionSystem." << std::to_string(phase) << ".MaxItemLevel";
        gearProgressionSystemItemLevels[phase][1] = config.GetIntDefault(os.str().c_str(), 9999999);

        // Gear progression class
        for (uint8 cls = 1; cls < MAX_CLASSES; cls++)
        {
            // Gear progression spec
            for (uint8 spec = 0; spec < 4; spec++)
            {
                // Gear progression slot
                for (uint8 slot = 0; slot < SLOT_EMPTY; slot++)
                {
                    std::ostringstream os; os << "AiPlayerbot.GearProgressionSystem." << std::to_string(phase) << "." << std::to_string(cls) << "." << std::to_string(spec) << "." << std::to_string(slot);
                    gearProgressionSystemItems[phase][cls][spec][slot] = config.GetIntDefault(os.str().c_str(), -1);
                }
            }
        }
    }

    sLog.outString("Loading free bots.");
    selfBotLevel = BotSelfBotLevel(config.GetIntDefault("AiPlayerbot.SelfBotLevel", uint32(BotSelfBotLevel::GM_ONLY)));
    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.ToggleAlwaysOnlineAccounts", ""), toggleAlwaysOnlineAccounts);
    LoadListString<std::list<std::string>>(config.GetStringDefault("AiPlayerbot.ToggleAlwaysOnlineChars", ""), toggleAlwaysOnlineChars);

    for (std::string& nm : toggleAlwaysOnlineAccounts)
        std::transform(nm.begin(), nm.end(), nm.begin(), toupper);

    for (std::string& nm : toggleAlwaysOnlineChars)
    {
        std::transform(nm.begin(), nm.end(), nm.begin(), tolower);
        nm[0] = toupper(nm[0]);
    }

    loadFreeAltBotAccounts();

    targetPosRecalcDistance = config.GetFloatDefault("AiPlayerbot.TargetPosRecalcDistance", 0.1f),

    sLog.outString("Loading area levels.");
    sTravelMgr.LoadAreaLevels();
    sLog.outString("Loading spellIds.");
    ChatHelper::PopulateSpellNameList();
    ItemUsageValue::PopulateProfessionReagentIds();
    ItemUsageValue::PopulateSoldByVendorItemIds();
    ItemUsageValue::PopulateReagentItemIdsForCraftableItemIds();

    RandomPlayerbotFactory::CreateRandomBots();
    PlayerbotFactory::Init();
    sRandomItemMgr.Init();
    sPlayerbotTextMgr.LoadBotTexts();
    sPlayerbotTextMgr.LoadBotTextChance();
    sPlayerbotHelpMgr.LoadBotHelpTexts();

    LoadTalentSpecs();
    LoadArenaSettings();
    LoadBgDirectorSettings();

    if (sPlayerbotAIConfig.autoDoQuests)
    {
        sLog.outString("Loading Quest Detail Data...");
        sTravelMgr.LoadQuestTravelTable();
    }

    sLog.outString("Loading named locations...");
    sRandomPlayerbotMgr.LoadNamedLocations();

    if (sPlayerbotAIConfig.randomBotJoinBG)
        sRandomPlayerbotMgr.LoadBattleMastersCache();

    sLog.outString("---------------------------------------");
    sLog.outString("        AI Playerbot initialized       ");
    sLog.outString("---------------------------------------");
    sLog.outString();

    return true;
}

bool PlayerbotAIConfig::IsInRandomAccountList(uint32 id)
{
    return find(randomBotAccounts.begin(), randomBotAccounts.end(), id) != randomBotAccounts.end();
}

bool PlayerbotAIConfig::IsFreeAltBot(uint32 guid)
{
    for (auto bot : freeAltBots)
        if (bot.second == guid)
            return true;

    return false;
}

bool PlayerbotAIConfig::IsInRandomQuestItemList(uint32 id)
{
    return find(randomBotQuestItems.begin(), randomBotQuestItems.end(), id) != randomBotQuestItems.end();
}

bool PlayerbotAIConfig::IsInPvpProhibitedZone(uint32 id)
{
	return find(pvpProhibitedZoneIds.begin(), pvpProhibitedZoneIds.end(), id) != pvpProhibitedZoneIds.end();
}

std::string PlayerbotAIConfig::GetValue(std::string name)
{
    std::ostringstream out;

    if (name == "GlobalCooldown")
        out << globalCoolDown;
    else if (name == "ReactDelay")
        out << reactDelay;

    else if (name == "SightDistance")
        out << sightDistance;
    else if (name == "SpellDistance")
        out << spellDistance;
    else if (name == "ReactDistance")
        out << reactDistance;
    else if (name == "GrindDistance")
        out << grindDistance;
    else if (name == "LootDistance")
        out << lootDistance;
    else if (name == "FleeDistance")
        out << fleeDistance;

    else if (name == "CriticalHealth")
        out << criticalHealth;
    else if (name == "LowHealth")
        out << lowHealth;
    else if (name == "MediumHealth")
        out << mediumHealth;
    else if (name == "AlmostFullHealth")
        out << almostFullHealth;
    else if (name == "EatRestHealth")
        out << eatRestHealth;
    else if (name == "LowMana")
        out << lowMana;

    else if (name == "IterationsPerTick")
        out << iterationsPerTick;

    return out.str();
}

void PlayerbotAIConfig::SetValue(std::string name, std::string value)
{
    std::istringstream out(value, std::istringstream::in);

    if (name == "GlobalCooldown")
        out >> globalCoolDown;
    else if (name == "ReactDelay")
        out >> reactDelay;

    else if (name == "SightDistance")
        out >> sightDistance;
    else if (name == "SpellDistance")
        out >> spellDistance;
    else if (name == "ReactDistance")
        out >> reactDistance;
    else if (name == "GrindDistance")
        out >> grindDistance;
    else if (name == "LootDistance")
        out >> lootDistance;
    else if (name == "FleeDistance")
        out >> fleeDistance;

    else if (name == "CriticalHealth")
        out >> criticalHealth;
    else if (name == "LowHealth")
        out >> lowHealth;
    else if (name == "MediumHealth")
        out >> mediumHealth;
    else if (name == "AlmostFullHealth")
        out >> almostFullHealth;
    else if (name == "EatRestHealth")
        out >> eatRestHealth;
    else if (name == "LowMana")
        out >> lowMana;

    else if (name == "IterationsPerTick")
        out >> iterationsPerTick;
}

void PlayerbotAIConfig::loadFreeAltBotAccounts()
{
    bool allCharsOnline = (selfBotLevel == BotSelfBotLevel::ALWAYS_ACTIVE);

    freeAltBots.clear();

    auto results = LoginDatabase.PQuery("SELECT username, id FROM account where username not like '%s%%'", randomBotAccountPrefix.c_str());
    if (results)
    {
        do
        {
            bool accountToggle = false;

            Field* fields = results->Fetch();
            std::string accountName = fields[0].GetString();
            uint32 accountId = fields[1].GetUInt32();

            if (std::find(toggleAlwaysOnlineAccounts.begin(), toggleAlwaysOnlineAccounts.end(), accountName) != toggleAlwaysOnlineAccounts.end())
                accountToggle = true;

            auto result = CharacterDatabase.PQuery("SELECT name, guid FROM characters WHERE account = '%u'", accountId);
            if (!result)
                continue;

            do
            {
                bool charToggle = false;

                Field* fields = result->Fetch();
                std::string charName = fields[0].GetString();
                uint32 guid = fields[1].GetUInt32();

                BotAlwaysOnline always = BotAlwaysOnline(sRandomPlayerbotMgr.GetValue(guid, "always"));

                if (always == BotAlwaysOnline::DISABLED_BY_COMMAND)
                    continue;

                if (std::find(toggleAlwaysOnlineChars.begin(), toggleAlwaysOnlineChars.end(), charName) != toggleAlwaysOnlineChars.end())
                    charToggle = true;

                bool thisCharAlwaysOnline = allCharsOnline;

                if (accountToggle || charToggle)
                    thisCharAlwaysOnline = !thisCharAlwaysOnline;

                if ((thisCharAlwaysOnline && always != BotAlwaysOnline::DISABLED_BY_COMMAND) || always == BotAlwaysOnline::ACTIVE)
                {
                    sLog.outString("Enabling always online for %s", charName.c_str());
                    freeAltBots.push_back(std::make_pair(accountId, guid));
                }

            } while (result->NextRow());


        } while (results->NextRow());
    }
}

std::string PlayerbotAIConfig::GetTimestampStr()
{
    time_t t = time(nullptr);
    tm* aTm = localtime(&t);
    //       YYYY   year
    //       MM     month (2 digits 01-12)
    //       DD     day (2 digits 01-31)
    //       HH     hour (2 digits 00-23)
    //       MM     minutes (2 digits 00-59)
    //       SS     seconds (2 digits 00-59)
    char buf[20];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", aTm);

    return std::string(buf);
}

bool PlayerbotAIConfig::openLog(std::string fileName, char const* mode, bool haslog)
{
    if (!haslog && !hasLog(fileName))
        return false;

    auto logFileIt = logFiles.find(fileName);
    if (logFileIt == logFiles.end())
    {
        logFiles.insert(make_pair(fileName, std::make_pair(nullptr, false)));
        logFileIt = logFiles.find(fileName);
    }

    FILE* file = logFileIt->second.first;
    bool fileOpen = logFileIt->second.second;

    if (fileOpen) //close log file
        fclose(file);

    std::string m_logsDir = sConfig.GetStringDefault("LogsDir");
    if (!m_logsDir.empty())
    {
        if ((m_logsDir.at(m_logsDir.length() - 1) != '/') && (m_logsDir.at(m_logsDir.length() - 1) != '\\'))
            m_logsDir.append("/");
    }


    file = fopen((m_logsDir + fileName).c_str(), mode);
    fileOpen = true;

    logFileIt->second.first = file;
    logFileIt->second.second = fileOpen;

    return true;
}

void PlayerbotAIConfig::log(std::string fileName, const char* str, ...)
{
    if (!str)
        return;

    std::lock_guard<std::mutex> guard(m_logMtx);

    if (!isLogOpen(fileName))
        if (!openLog(fileName, "a"))
            return;

    FILE* file = logFiles.find(fileName)->second.first;

    va_list ap;
    va_start(ap, str);
    vfprintf(file, str, ap);
    fprintf(file, "\n");
    va_end(ap);
    fflush(file);

    fflush(stdout);
}

void PlayerbotAIConfig::logEvent(PlayerbotAI* ai, std::string eventName, std::string info1, std::string info2)
{
    if (hasLog("bot_events.csv"))
    {
        Player* bot = ai->GetBot();

        std::ostringstream out;
        out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
        out << bot->GetName() << ",";
        out << eventName << ",";
        out << std::fixed << std::setprecision(2);
        WorldPosition(bot).printWKT(out);

        out << std::to_string(bot->getRace()) << ",";
        out << std::to_string(bot->getClass()) << ",";
        float subLevel = ai->GetLevelFloat();

        out << subLevel << ",";

        out << "\"" << info1 << "\",";
        out << "\"" << info2 << "\"";

        log("bot_events.csv", out.str().c_str());
    }
};

void PlayerbotAIConfig::logEvent(PlayerbotAI* ai, std::string eventName, ObjectGuid guid, std::string info2)
{
    std::string info1 = "";

    Unit* victim;
    if (guid)
    {
        victim = ai->GetUnit(guid);
        if (victim)
            info1 = victim->GetName();
    }

    logEvent(ai, eventName, info1, info2);
};

bool PlayerbotAIConfig::CanLogAction(PlayerbotAI* ai, std::string actionName, bool isExecute, std::string lastActionName)
{
    bool forRpg = (actionName.find("rpg") == 0) && ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT);

    if (!forRpg)
    {
        if (isExecute && !ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT))
            return false;

        if (!isExecute && !ai->HasStrategy("debug action", BotState::BOT_STATE_NON_COMBAT))
            return false;

        if ((lastActionName == actionName) && (actionName == "melee"))
        {
            return false;
        }
    }

    return std::find(debugFilter.begin(), debugFilter.end(), actionName) == debugFilter.end();
}

void PlayerbotAIConfig::LoadTalentSpecs()
{
    sLog.outString("Loading TalentSpecs");

    uint32 maxSpecLevel = 0;

    for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
    {
        classSpecs[cls] = ClassSpecs(1 << (cls - 1));
        for (uint32 spec = 0; spec < MAX_LEVEL; ++spec)
        {
            std::ostringstream os; os << "AiPlayerbot.PremadeSpecName." << cls << "." << spec;
            std::string specName = config.GetStringDefault(os.str().c_str(), "");
            if (!specName.empty())
            {
                std::ostringstream os; os << "AiPlayerbot.PremadeSpecProb." << cls << "." << spec;
                int probability = config.GetIntDefault(os.str().c_str(), 100);

                TalentPath talentPath(spec, specName, probability);

                for (uint32 level = 10; level <= 100; level++)
                {
                    std::ostringstream os; os << "AiPlayerbot.PremadeSpecLink." << cls << "." << spec << "." << level;
                    std::string specLink = config.GetStringDefault(os.str().c_str(), "");
                    specLink = specLink.substr(0, specLink.find("#", 0));
                    specLink = specLink.substr(0, specLink.find(" ", 0));

                    if (!specLink.empty())
                    {
                        if (maxSpecLevel < level)
                            maxSpecLevel = level;

                        std::ostringstream out;

                        //Ignore bad specs.
                        if (!classSpecs[cls].baseSpec.CheckTalentLink(specLink, &out))
                        {
                            sLog.outErrorDb("Error with premade spec link: %s", specLink.c_str());
                            sLog.outErrorDb("%s", out.str().c_str());
                            continue;
                        }

                        TalentSpec linkSpec(&classSpecs[cls].baseSpec, specLink);

                        if (!linkSpec.CheckTalents(TalentSpec::LeveltoPoints(level), &out))
                        {
                            sLog.outErrorDb("Error with premade spec: %s", specLink.c_str());
                            sLog.outErrorDb("%s", out.str().c_str());
                            continue;
                        }


                        talentPath.talentSpec.push_back(linkSpec);
                    }

                    {
                        //Glyphs

                        using GlyphPriority = std::pair<std::string, uint32>;
                        using GlyphPriorityList = std::vector<GlyphPriority>;
                        using GlyphPriorityLevelMap = std::unordered_map<uint32, GlyphPriorityList>;
                        using GlyphPrioritySpecMap = std::unordered_map<uint32, GlyphPriorityLevelMap>;

                        std::ostringstream os; os << "AiPlayerbot.PremadeSpecGlyp." << cls << "." << spec << "." << level;

                        std::string glyphList = config.GetStringDefault(os.str().c_str(), "");
                        glyphList = glyphList.substr(0, glyphList.find("#", 0));
                        boost::trim_right(glyphList);

                        if (!glyphList.empty())
                        {
                            Tokens premadeSpecGlyphs = Qualified::getMultiQualifiers(glyphList, ",");

                            for (auto& glyph : premadeSpecGlyphs)
                            {
                                Tokens tokens = Qualified::getMultiQualifiers(glyph, "|");
                                std::string glyphName = "Glyph of " + tokens[0];
                                uint32 talentId = tokens.size() > 1 ? stoi(tokens[1]) : 0;

                                bool glyphFound = false;
                                for (auto& itemId : sRandomItemMgr.GetGlyphs(1 << (cls - 1)))
                                {
                                    ItemPrototype const* proto = sObjectMgr.GetItemPrototype(itemId);

                                    if (!proto)
                                        continue;

                                    if (proto->Name1 == glyphName)
                                    {
                                        glyphPriorityMap[cls][spec][level].push_back(std::make_pair(itemId, talentId));
                                        glyphFound = true;
                                        break;
                                    }
                                }

                                if (!glyphFound)
                                {
                                    sLog.outError("%s is not found for class %d (spec %d level %d)", glyphName.c_str(), cls, spec, level);
                                }

                            }
                        }
                    }
                }

                //Only add paths that have atleast 1 spec.
                if (talentPath.talentSpec.size() > 0)
                    classSpecs[cls].talentPath.push_back(talentPath);
            }
        }
    }

    if (classSpecs[1].talentPath.empty())
        sLog.outErrorDb("No premade specs found!!");
    else
    {
        if (maxSpecLevel < DEFAULT_MAX_LEVEL && randomBotMaxLevel < DEFAULT_MAX_LEVEL)
            sLog.outErrorDb("!!!!!!!!!!! randomBotMaxLevel and the talentspec levels are below this expansions max level. Please check if you have the correct config file!!!!!!");

    }
}

namespace
{
    // Built-in arena compositions, used when aiplayerbot.conf defines no
    // AiPlayerbot.ArenaTemplate.<n>.Slots at all. Talent links are the PvP
    // builds shipped (commented out) in the premade-spec section of the conf.
    struct DefaultArenaTemplate
    {
        char const* name; uint32 bracket; uint32 weight; uint32 minRating; char const* slots;
        char const* talents[5];
    };
    char const* const ARENA_ARMS = "05005021352015023021211-55000131002-03";
    char const* const ARENA_RESTO_DRUID = "5103-0502301-25003350031500311351";
    char const* const ARENA_SUB = "0053201045--5002431002321210501351";
    char const* const ARENA_DISC = "5050320103025000531551-20305-05";
    char const* const ARENA_SLSL = "150022221223111-20520101332501014213";
    char const* const ARENA_FROST = "23004500102--0505322313205010241401";
    char const* const ARENA_HOLY_PALADIN = "05503102501130531051-050241300203";
    char const* const ARENA_BM = "052032015050120531051-5500101-0230201";
    char const* const ARENA_RESTO_SHAMAN = "-55202-54030051054013514321";
    DefaultArenaTemplate const DEFAULT_ARENA_TEMPLATES[] =
    {
        {"Warrior / Druid", 2, 10, 0, "warrior:arms, druid:resto", {ARENA_ARMS, ARENA_RESTO_DRUID}},
        {"Rogue / Priest", 2, 10, 0, "rogue:sub, priest:disc", {ARENA_SUB, ARENA_DISC}},
        {"SL/SL Warlock / Druid", 2, 8, 0, "warlock:demo, druid:resto", {ARENA_SLSL, ARENA_RESTO_DRUID}},
        {"Mage / Priest", 2, 8, 0, "mage:frost, priest:disc", {ARENA_FROST, ARENA_DISC}},
        {"Warrior / Paladin", 2, 6, 0, "warrior:arms, paladin:holy", {ARENA_ARMS, ARENA_HOLY_PALADIN}},
        {"Hunter / Shaman", 2, 5, 0, "hunter:bm, shaman:resto", {ARENA_BM, ARENA_RESTO_SHAMAN}},
        {"Rogue / Mage", 2, 4, 1600, "rogue:sub, mage:frost", {ARENA_SUB, ARENA_FROST}},
        {"RMP", 3, 10, 0, "rogue:sub, mage:frost, priest:disc", {ARENA_SUB, ARENA_FROST, ARENA_DISC}},
        {"WLD", 3, 9, 0, "warrior:arms, warlock:demo, druid:resto", {ARENA_ARMS, ARENA_SLSL, ARENA_RESTO_DRUID}},
        {"Warrior / Rogue / Priest", 3, 7, 0, "warrior:arms, rogue:sub, priest:disc", {ARENA_ARMS, ARENA_SUB, ARENA_DISC}},
        {"Warrior / Hunter / Shaman", 3, 5, 0, "warrior:arms, hunter:bm, shaman:resto", {ARENA_ARMS, ARENA_BM, ARENA_RESTO_SHAMAN}},
        {"Caster Cleave", 3, 6, 1700, "mage:frost, warlock:demo, priest:disc", {ARENA_FROST, ARENA_SLSL, ARENA_DISC}},
        {"Warrior / Rogue / Mage / Priest / Paladin", 5, 8, 0, "warrior:arms, rogue:sub, mage:frost, priest:disc, paladin:holy",
            {ARENA_ARMS, ARENA_SUB, ARENA_FROST, ARENA_DISC, ARENA_HOLY_PALADIN}},
        {"Warrior / Warlock / Hunter / Shaman / Druid", 5, 7, 0, "warrior:arms, warlock:demo, hunter:bm, shaman:resto, druid:resto",
            {ARENA_ARMS, ARENA_SLSL, ARENA_BM, ARENA_RESTO_SHAMAN, ARENA_RESTO_DRUID}},
        {"Rogue / Mage / Warlock / Priest / Druid", 5, 6, 0, "rogue:sub, mage:frost, warlock:demo, priest:disc, druid:resto",
            {ARENA_SUB, ARENA_FROST, ARENA_SLSL, ARENA_DISC, ARENA_RESTO_DRUID}},
    };
}

void PlayerbotAIConfig::LoadBgDirectorSettings()
{
    using namespace ai::BgPolicy;

    DirectorConfig& d = bgDirector;
    d = DirectorConfig();
    d.enabled = config.GetBoolDefault("AiPlayerbot.BgDirector.Enabled", false);
    d.log = config.GetBoolDefault("AiPlayerbot.BgDirector.Log", false);
    d.tickMs = std::max<uint32>(500, std::min<uint32>(30000, config.GetIntDefault("AiPlayerbot.BgDirector.TickMs", d.tickMs)));
    d.retargetCooldownMs = std::min<uint32>(30000, config.GetIntDefault("AiPlayerbot.BgDirector.RetargetCooldownMs", d.retargetCooldownMs));
    d.killRank = config.GetBoolDefault("AiPlayerbot.BgDirector.KillRank", true);
    d.peel = config.GetBoolDefault("AiPlayerbot.BgDirector.Peel", true);
    d.healerFollow = config.GetBoolDefault("AiPlayerbot.BgDirector.HealerFollow", true);
    d.engageRange = std::max(5.f, config.GetFloatDefault("AiPlayerbot.BgDirector.EngageRange", d.engageRange));

    Params& p = d.params;
    p.openingMs = config.GetIntDefault("AiPlayerbot.BgDirector.OpeningSeconds", 60) * 1000;
    p.guardMin = std::max(1, int(config.GetIntDefault("AiPlayerbot.BgDirector.GuardMin", p.guardMin)));
    p.guardMaxPct = std::max(0, std::min(100, int(config.GetIntDefault("AiPlayerbot.BgDirector.GuardMaxPercent", p.guardMaxPct))));
    p.contestMs = config.GetIntDefault("AiPlayerbot.BgDirector.ContestSeconds", 30) * 1000;
    p.contestDist = config.GetFloatDefault("AiPlayerbot.BgDirector.ContestDistance", p.contestDist);
    p.escortN = std::max(0, int(config.GetIntDefault("AiPlayerbot.BgDirector.EscortCount", p.escortN)));
    p.chaseN = std::max(0, int(config.GetIntDefault("AiPlayerbot.BgDirector.ChaseCount", p.chaseN)));
    p.reinforceMax = std::max(0, int(config.GetIntDefault("AiPlayerbot.BgDirector.ReinforceMax", p.reinforceMax)));
    p.squadSize = std::max(1, int(config.GetIntDefault("AiPlayerbot.BgDirector.SquadSize", p.squadSize)));
    p.squadMinPresent = std::max(1, int(config.GetIntDefault("AiPlayerbot.BgDirector.SquadMinPresent", p.squadMinPresent)));
    p.stageTimeoutMs = config.GetIntDefault("AiPlayerbot.BgDirector.StageTimeoutSeconds", 20) * 1000;
    p.refocusCdMs = config.GetIntDefault("AiPlayerbot.BgDirector.RefocusCooldownSeconds", 45) * 1000;
    p.roamPct = std::max(0, std::min(100, int(config.GetIntDefault("AiPlayerbot.BgDirector.RoamPercent", p.roamPct))));
    p.marginWs = config.GetFloatDefault("AiPlayerbot.BgDirector.PostureMargin.WS", p.marginWs);
    p.marginAb = config.GetFloatDefault("AiPlayerbot.BgDirector.PostureMargin.AB", p.marginAb);
    p.marginAv = config.GetFloatDefault("AiPlayerbot.BgDirector.PostureMargin.AV", p.marginAv);
    p.marginEy = config.GetFloatDefault("AiPlayerbot.BgDirector.PostureMargin.EY", p.marginEy);
    p.avEndgameTowers = std::max(0, int(config.GetIntDefault("AiPlayerbot.BgDirector.AV.EndgameTowers", p.avEndgameTowers)));

    RankParams& r = d.rank;
    r.healerPriority = config.GetBoolDefault("AiPlayerbot.BgDirector.HealerPriority", true);
    r.healerRangeMelee = config.GetFloatDefault("AiPlayerbot.BgDirector.HealerRangeMelee", r.healerRangeMelee);
    r.healerRangeRanged = config.GetFloatDefault("AiPlayerbot.BgDirector.HealerRangeRanged", r.healerRangeRanged);
    r.pressureAttackers = std::max(1, int(config.GetIntDefault("AiPlayerbot.BgDirector.PressureAttackers", r.pressureAttackers)));
    r.pressureHpPct = config.GetFloatDefault("AiPlayerbot.BgDirector.PressureHpPct", r.pressureHpPct);
}

void PlayerbotAIConfig::LoadArenaSettings()
{
    using namespace ai::ArenaPolicy;

    BrainConfig& b = arenaBrain;
    b = BrainConfig();
    b.enabled = config.GetBoolDefault("AiPlayerbot.ArenaBrain.Enabled", false);
    b.log = config.GetBoolDefault("AiPlayerbot.ArenaBrain.Log", false);
    b.skill.base2 = config.GetFloatDefault("AiPlayerbot.ArenaBrain.SkillBase2v2", b.skill.base2);
    b.skill.base3 = config.GetFloatDefault("AiPlayerbot.ArenaBrain.SkillBase3v3", b.skill.base3);
    b.skill.base5 = config.GetFloatDefault("AiPlayerbot.ArenaBrain.SkillBase5v5", b.skill.base5);
    b.skill.ratingFloor = config.GetFloatDefault("AiPlayerbot.ArenaBrain.RatingFloor", b.skill.ratingFloor);
    b.skill.ratingCeiling = std::max(b.skill.ratingFloor + 1.f,
        config.GetFloatDefault("AiPlayerbot.ArenaBrain.RatingCeiling", b.skill.ratingCeiling));
    b.skill.ratingGain = config.GetFloatDefault("AiPlayerbot.ArenaBrain.RatingGain", b.skill.ratingGain);
    b.skill.skillMin = Clamp01(config.GetFloatDefault("AiPlayerbot.ArenaBrain.SkillMin", b.skill.skillMin));
    b.skill.skillMax = std::max(b.skill.skillMin, Clamp01(config.GetFloatDefault("AiPlayerbot.ArenaBrain.SkillMax", b.skill.skillMax)));
    b.skill.reactionSlowMs = std::min<uint32>(5000, config.GetIntDefault("AiPlayerbot.ArenaBrain.ReactionSlowMs", b.skill.reactionSlowMs));
    b.skill.reactionFastMs = std::min<uint32>(b.skill.reactionSlowMs,
        config.GetIntDefault("AiPlayerbot.ArenaBrain.ReactionFastMs", b.skill.reactionFastMs));
    b.skirmishRating = config.GetIntDefault("AiPlayerbot.ArenaBrain.SkirmishRating", 0);
    float const allySkill = config.GetFloatDefault("AiPlayerbot.ArenaBrain.AllySkill", -1.f);
    b.allySkill = allySkill < 0.f ? -1.f : Clamp01(allySkill);
    float const enemySkill = config.GetFloatDefault("AiPlayerbot.ArenaBrain.EnemySkill", 1.f);
    b.enemySkill = enemySkill < 0.f ? -1.f : Clamp01(enemySkill);
    b.interrupts = config.GetBoolDefault("AiPlayerbot.ArenaBrain.Interrupts", true);
    b.healerCc = config.GetBoolDefault("AiPlayerbot.ArenaBrain.HealerCc", true);
    b.peels = config.GetBoolDefault("AiPlayerbot.ArenaBrain.Peels", true);
    b.defensives = config.GetBoolDefault("AiPlayerbot.ArenaBrain.Defensives", true);
    b.trinket = config.GetBoolDefault("AiPlayerbot.ArenaBrain.Trinket", true);
    b.burstWindows = config.GetBoolDefault("AiPlayerbot.ArenaBrain.BurstWindows", true);
    b.smartTargeting = config.GetBoolDefault("AiPlayerbot.ArenaBrain.SmartTargeting", true);
    b.lineOfSight = config.GetBoolDefault("AiPlayerbot.ArenaBrain.LineOfSight", true);
    b.pillarDance = config.GetBoolDefault("AiPlayerbot.ArenaBrain.PillarDance", true);
    b.highGround = config.GetBoolDefault("AiPlayerbot.ArenaBrain.HighGround", true);
    // 10 Nov 2026: engine sleep after an arena move (0 = the old 1.2 s cap) and after a class instant
    // (0 = the whole global cooldown, as before).
    b.moveWaitMs = std::min<uint32>(MOVE_WAIT_LEGACY_MS, config.GetIntDefault("AiPlayerbot.ArenaBrain.MoveWaitMs", b.moveWaitMs));
    b.instantWaitMs = std::min<uint32>(1500, config.GetIntDefault("AiPlayerbot.ArenaBrain.InstantWaitMs", b.instantWaitMs));
    b.plans = config.GetBoolDefault("AiPlayerbot.ArenaBrain.Plans", true);
    if (b.log)
        openLog("PlayerBotArena.log", "a", true);

    TemplateConfig& t = arenaTemplate;
    t = TemplateConfig();
    t.enabled = config.GetBoolDefault("AiPlayerbot.ArenaTemplate.Enabled", false);
    std::list<uint32> brackets;
    LoadList<std::list<uint32> >(config.GetStringDefault("AiPlayerbot.ArenaTemplate.Brackets", "2,3,5"), brackets);
    t.brackets.clear();
    for (uint32 bracket : brackets)
        if (bracket == 2 || bracket == 3 || bracket == 5)
            t.brackets.push_back(bracket);
    t.minLevel = std::max<uint32>(10, std::min<uint32>(DEFAULT_MAX_LEVEL,
        config.GetIntDefault("AiPlayerbot.ArenaTemplate.MinLevel", DEFAULT_MAX_LEVEL)));
    std::string const faction = Lower(config.GetStringDefault("AiPlayerbot.ArenaTemplate.Faction", "random"));
    t.faction = faction == "opposite" ? Faction::Opposite : (faction == "same" ? Faction::Same : Faction::Random);
    t.rated = config.GetBoolDefault("AiPlayerbot.ArenaTemplate.Rated", true);
    t.allowLevelUp = config.GetBoolDefault("AiPlayerbot.ArenaTemplate.AllowLevelUp", true);
    t.allowRespec = config.GetBoolDefault("AiPlayerbot.ArenaTemplate.AllowRespec", true);
    t.legacyFallback = config.GetBoolDefault("AiPlayerbot.ArenaTemplate.LegacyFallback", true);
    t.season1Gear = config.GetBoolDefault("AiPlayerbot.ArenaTemplate.Season1Gear", true);
    t.temporaryBots = config.GetBoolDefault("AiPlayerbot.ArenaTemplate.TemporaryBots", false);
    // Opponent gear ladder (2026-11-02). Clamped so the bands stay ordered and disjoint.
    ai::ArenaPolicy::GearTiers& g = t.gearTiers;
    g = ai::ArenaPolicy::DefaultGearTiers();
    g.honorRating = std::max<uint32>(0, std::min<uint32>(3500, config.GetIntDefault("AiPlayerbot.ArenaTemplate.GearRatingHonor", 1600)));
    g.season1Rating = std::max<uint32>(g.honorRating, std::min<uint32>(3500, config.GetIntDefault("AiPlayerbot.ArenaTemplate.GearRatingSeason1", 1800)));
    g.fullSeason1Rating = std::max<uint32>(g.season1Rating, std::min<uint32>(3500, config.GetIntDefault("AiPlayerbot.ArenaTemplate.GearRatingFullSeason1", 2000)));
    g.midSeason1ShareMin = std::max(0.f, std::min(1.f, config.GetFloatDefault("AiPlayerbot.ArenaTemplate.GearMidSeason1ShareMin", 0.40f)));
    g.midSeason1ShareMax = std::max(g.midSeason1ShareMin, std::min(1.f, config.GetFloatDefault("AiPlayerbot.ArenaTemplate.GearMidSeason1ShareMax", 0.80f)));
    t.ratingSpread = std::min<uint32>(500, config.GetIntDefault("AiPlayerbot.ArenaTemplate.RatingSpread", 50));
    t.queueDelaySec = std::min<uint32>(300, config.GetIntDefault("AiPlayerbot.ArenaTemplate.QueueDelaySeconds", 5));
    t.loginTimeoutSec = std::max<uint32>(10, std::min<uint32>(600, config.GetIntDefault("AiPlayerbot.ArenaTemplate.LoginTimeoutSeconds", 60)));
    t.maxActive = std::max<uint32>(1, std::min<uint32>(20, config.GetIntDefault("AiPlayerbot.ArenaTemplate.MaxActive", 4)));
    t.queueTimeoutSec = std::max<uint32>(60, config.GetIntDefault("AiPlayerbot.ArenaTemplate.QueueTimeoutSeconds", 900));

    auto validLink = [this](uint8 cls, std::string const& link, std::string const& where) -> bool
    {
        if (link.empty())
            return true;
        if (cls >= MAX_CLASSES)
            return false;
        std::ostringstream out;
        if (!classSpecs[cls].baseSpec.CheckTalentLink(link, &out))
        {
            sLog.outErrorDb("Arena template %s: bad talent link '%s': %s", where.c_str(), link.c_str(), out.str().c_str());
            return false;
        }
        TalentSpec spec(&classSpecs[cls].baseSpec, link);
        if (!spec.CheckTalents(TalentSpec::LeveltoPoints(DEFAULT_MAX_LEVEL), &out))
        {
            sLog.outErrorDb("Arena template %s: talent link '%s' rejected: %s", where.c_str(), link.c_str(), out.str().c_str());
            return false;
        }
        return true;
    };

    for (int id = 1; id <= 100; ++id)
    {
        std::string const prefix = "AiPlayerbot.ArenaTemplate." + std::to_string(id) + ".";
        std::string const slots = config.GetStringDefault((prefix + "Slots").c_str(), "");
        if (slots.empty())
            continue;
        TemplateSpec spec;
        spec.id = id;
        spec.name = config.GetStringDefault((prefix + "Name").c_str(), "Template " + std::to_string(id));
        spec.bracket = config.GetIntDefault((prefix + "Bracket").c_str(), 2);
        spec.weight = config.GetIntDefault((prefix + "Weight").c_str(), 1);
        spec.minRating = config.GetIntDefault((prefix + "MinRating").c_str(), 0);
        spec.maxRating = config.GetIntDefault((prefix + "MaxRating").c_str(), 0);
        std::string error;
        if (!ParseSlots(slots, spec.slots, &error))
        {
            sLog.outErrorDb("Arena template %d (%s): %s, skipped", id, spec.name.c_str(), error.c_str());
            continue;
        }
        if (spec.slots.size() != spec.bracket)
        {
            sLog.outErrorDb("Arena template %d (%s): %u slots for a %uv%u bracket, skipped", id, spec.name.c_str(),
                uint32(spec.slots.size()), spec.bracket, spec.bracket);
            continue;
        }
        for (size_t i = 0; i < spec.slots.size(); ++i)
        {
            std::string link = Trim(config.GetStringDefault((prefix + "Slot" + std::to_string(i + 1) + ".Talents").c_str(), ""));
            if (!validLink(spec.slots[i].cls, link, std::to_string(id) + " slot " + std::to_string(i + 1)))
                link.clear();
            spec.slots[i].talents = link;
        }
        t.templates.push_back(spec);
    }

    if (t.templates.empty())
    {
        int id = 0;
        for (DefaultArenaTemplate const& d : DEFAULT_ARENA_TEMPLATES)
        {
            TemplateSpec spec;
            spec.id = ++id;
            spec.name = d.name;
            spec.bracket = d.bracket;
            spec.weight = d.weight;
            spec.minRating = d.minRating;
            if (!ParseSlots(d.slots, spec.slots, nullptr) || spec.slots.size() != spec.bracket)
                continue;
            for (size_t i = 0; i < spec.slots.size(); ++i)
            {
                std::string const link = d.talents[i] ? d.talents[i] : "";
                spec.slots[i].talents = validLink(spec.slots[i].cls, link, "default " + spec.name) ? link : "";
            }
            t.templates.push_back(spec);
        }
    }

    // Simple compositions take precedence for their bracket, at every rating.
    // Mark even invalid entries as configured: never silently substitute a team.
    for (uint32 bracket : {2u, 3u, 5u})
    {
        bool custom = false;
        for (int id = 1; id <= 100; ++id)
        {
            std::string const key = "AiPlayerbot.Arena_TeamComposition_" + std::to_string(bracket) + "v" +
                std::to_string(bracket) + "_" + std::to_string(id);
            std::string const value = Trim(config.GetStringDefault(key.c_str(), ""));
            if (value.empty()) continue;
            if (!custom)
            {
                custom = true;
                t.customBrackets.push_back(bracket);
                t.templates.erase(std::remove_if(t.templates.begin(), t.templates.end(),
                    [bracket](TemplateSpec const& spec) { return spec.bracket == bracket; }), t.templates.end());
            }
            TemplateSpec spec;
            spec.id = int(bracket * 1000) + id; spec.bracket = bracket;
            spec.name = value;
            std::string error;
            if (!ParseComposition(value, bracket, spec.slots, &error))
            {
                // Before: sLog.outErrorDb("%s rejected: %s; no legacy team substitution for this bracket", key.c_str(), error.c_str());
                sLog.outErrorDb("%s rejected: %s; entry skipped (legacy fill still answers failed templates)", key.c_str(), error.c_str());
                continue;
            }
            std::string const buffPrefix = "AiPlayerbot.Arena_TeamComposition_" + std::to_string(bracket) +
                "v" + std::to_string(bracket) + "_" + value;
            auto readBuff = [&](char const* suffix)
            {
                std::string const buffKey = buffPrefix + suffix;
                std::string const text = Trim(config.GetStringDefault(buffKey.c_str(), "1.0"));
                try
                {
                    size_t consumed = 0;
                    float const buff = std::stof(text, &consumed);
                    if (consumed == text.size() && ValidCompositionBuff(buff)) return buff;
                }
                catch (std::exception const&) { } // Bad text/overflow must not abort startup.
                sLog.outErrorDb("%s must be finite and between 1.0 and 10.0; using 1.0", buffKey.c_str());
                return 1.f;
            };
            spec.damageBuff = readBuff("_DamageBuff");
            spec.healingBuff = readBuff("_HealingBuff");
            spec.healthBuff = readBuff("_HealthBuff");
            for (SlotSpec& slot : spec.slots)
            {
                // Reuse validated arena builds by their actual dominant tree.
                // In particular SL/SL is Demonology, despite old template labels.
                for (DefaultArenaTemplate const& d : DEFAULT_ARENA_TEMPLATES)
                {
                    std::vector<SlotSpec> defaults;
                    if (!ParseSlots(d.slots, defaults, nullptr)) continue;
                    for (size_t i = 0; i < defaults.size(); ++i)
                    {
                        if (defaults[i].cls != slot.cls || !d.talents[i]) continue;
                        TalentSpec talents(&classSpecs[slot.cls].baseSpec, d.talents[i]);
                        if (talents.highestTree() == slot.tab && validLink(slot.cls, d.talents[i], key))
                        { slot.talents = d.talents[i]; break; }
                    }
                    if (!slot.talents.empty()) break;
                }
            }
            t.templates.push_back(spec);
        }
    }

    sLog.outString("Arena brain %s (log %s); arena templates %s with %u compositions",
        b.enabled ? "enabled" : "disabled", b.log ? "on" : "off", t.enabled ? "enabled" : "disabled", uint32(t.templates.size()));
}

void PlayerbotAIConfig::LoadLLMDefaultPrompts(const std::string& fileName)
{
    std::ifstream file(fileName);
    if (!file.is_open())
    {
        sLog.outString("LLM default prompts file '%s' not found or unreadable.", fileName.c_str());
        return;
    }

    std::string line;
    uint32 loaded = 0;

    std::string likePattern = std::string("manual saved string::llmdefaultprompt>%");
    CharacterDatabase.escape_string(likePattern);

    while (std::getline(file, line))
    {
        boost::trim(line);
        if (line.empty() || line.front() == '#')
            continue;

        size_t delim = line.find("::");
        if (delim == std::string::npos)
        {
            sLog.outError("LLM prompts file '%s' contains invalid line (missing '::'): %s", fileName.c_str(), line.c_str());
            continue;
        }

        std::string name = line.substr(0, delim);
        std::string text = line.substr(delim + 2);
        boost::trim(name);
        boost::trim(text);

        if (name.empty())
        {
            sLog.outError("LLM prompts file '%s' contains empty name: %s", fileName.c_str(), line.c_str());
            continue;
        }

        auto result = CharacterDatabase.PQuery("SELECT guid FROM characters WHERE name = '%s' LIMIT 1", name.c_str());
        if (!result)
        {
            sLog.outError("Character '%s' not found in characters DB while loading '%s'.", name.c_str(), fileName.c_str());
            continue;
        }

        Field* fields = result->Fetch();
        uint32 guid = fields[0].GetUInt32();

        CharacterDatabase.PExecute(
            "DELETE FROM `ai_playerbot_db_store` WHERE `guid` = '%u' AND `key` = '%s' AND `value` LIKE '%s'",
            guid, "value", likePattern.c_str());

        std::string dbValue = std::string("manual saved string::llmdefaultprompt>") + text;
        CharacterDatabase.escape_string(dbValue);

        CharacterDatabase.PExecute(
            "INSERT INTO `ai_playerbot_db_store` (`guid`, `preset`, `key`, `value`) VALUES ('%u', '%s', '%s', '%s')",
            guid, "", "value", dbValue.c_str());

        ++loaded;
    }

    sLog.outString("Loaded %u LLM character personalities from %s", loaded, fileName.c_str());
}
