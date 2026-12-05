#include "playerbot/playerbot.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/ArenaBrain.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/actions/PullCcActions.h"
#include "Entities/Item.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Maps/Map.h"
#include "Groups/Group.h"
#include "Spells/Spell.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <cctype>
#include <iomanip>
#include <mutex>
#include <unordered_map>
#include <vector>

using namespace ai;

namespace
{
    std::atomic<uint64> traceSequence(0);
    std::unordered_map<uint32, uint32> lastSnapshotByBot;
    std::unordered_map<std::string, uint32> lastDecision;
    std::unordered_map<std::string, std::string> lastCcGateState;
    std::unordered_map<std::string, std::pair<std::string, uint32>> lastReason;

    // Runtime toggle for the damage-taken log (".botdamagelog on|off"). The
    // first use seeds it from AiPlayerbot.GroupBotDamageLog.Enabled so the
    // configuration can enable the log from startup as well.
    std::atomic<bool> damageLogEnabled(false);
    std::atomic<bool> damageLogInitialized(false);

    void SeedDamageLogEnabled()
    {
        // Do not latch before PlayerbotAIConfig::Initialize() loads settings: early world/script
        // ticks run before aiplayerbot.conf is read and would otherwise freeze it as false.
        if (!sPlayerbotAIConfig.enabled)
            return;
        if (!damageLogInitialized.exchange(true))
            damageLogEnabled.store(sPlayerbotAIConfig.groupBotDamageLogEnabled);
    }

    // 2026-12-04: damage_dealt sums, one per dealer (player low GUID) and target, written once a
    // second or when the target dies. Every map thread can deal damage, so the map is locked.
    struct DamageDealtSum
    {
        uint32 start = 0;
        std::string dealer;
        uint32 dealerGuid = 0, mapId = 0, zoneId = 0, instanceId = 0;
        std::string target;
        uint32 targetGuid = 0, targetEntry = 0;
        uint64 damage = 0, petDamage = 0;
        uint32 hits = 0, crits = 0;
        float healthPctAfter = 100.0f;
        bool killed = false;
        std::unordered_map<std::string, uint64> spells;
    };
    std::mutex damageDealtMutex;
    std::unordered_map<uint64, DamageDealtSum> damageDealt;
    constexpr uint32 DAMAGE_DEALT_WINDOW_MS = 1000;

    std::string DamageSafe(std::string value)
    {
        for (char& c : value) if (c == ';' || c == '=' || c == '|' || c == ':' || c == '\n' || c == '\r') c = '_';
        return value;
    }

    void WriteDamageDealt(DamageDealtSum const& sum)
    {
        std::vector<std::pair<std::string, uint64>> spells(sum.spells.begin(), sum.spells.end());
        std::sort(spells.begin(), spells.end(), [](auto const& a, auto const& b) { return a.second > b.second; });
        std::ostringstream out;
        out << sPlayerbotAIConfig.GetTimestampStr() << ";seq=" << ++traceSequence
            << ";category=damage;bot=" << DamageSafe(sum.dealer) << ";bot_guid=" << sum.dealerGuid
            << ";map=" << sum.mapId << ";zone=" << sum.zoneId << ";instance=" << sum.instanceId
            << ";tick_ms=" << WorldTimer::getMSTime() << ";state=combat"
            << ";event=damage_dealt;target=" << DamageSafe(sum.target) << ";target_guid=" << sum.targetGuid
            << ";target_entry=" << sum.targetEntry << ";damage=" << sum.damage << ";pet_damage=" << sum.petDamage
            << ";hits=" << sum.hits << ";crits=" << sum.crits
            << ";window_ms=" << WorldTimer::getMSTimeDiff(sum.start, WorldTimer::getMSTime())
            << ";target_health_pct_after=" << std::fixed << std::setprecision(1) << sum.healthPctAfter
            << ";target_killed=" << (sum.killed ? 1 : 0) << ";spells=";
        for (size_t i = 0; i < spells.size() && i < 5; ++i)
            out << (i ? "|" : "") << DamageSafe(spells[i].first) << ':' << spells[i].second;
        sPlayerbotAIConfig.log(sPlayerbotAIConfig.groupBotDamageLogFile, "%s", out.str().c_str());
    }

    char const* DamageTypeName(DamageEffectType type)
    {
        switch (type)
        {
            case DIRECT_DAMAGE:       return "direct";
            case SPELL_DIRECT_DAMAGE: return "spell";
            case DOT:                 return "dot";
            case HEAL:                return "heal";
            case SELF_DAMAGE:         return "self";
            case INSTAKILL:           return "instakill";
            case SPELL_DAMAGE_SHIELD: return "damage_shield";
            case SPLIT_DAMAGE:        return "split";
            default:                  return "unknown";
        }
    }

    struct TraceTickState
    {
        uint64 aiUpdates = 0;
        uint64 reportedAiUpdates = 0;
        std::array<uint64, static_cast<size_t>(BotState::BOT_STATE_ALL)> engineTicks = {};
        std::array<uint64, static_cast<size_t>(BotState::BOT_STATE_ALL)> reportedEngineTicks = {};
        BotState lastEngine = BotState::BOT_STATE_ALL;
        uint32 lastEngineTickMs = 0;
    };

    std::unordered_map<uint32, TraceTickState> tickStateByBot;

    // Selection is always the current real owner's entire group. No configured
    // bot-name list, stale GUID selection, or bot-count cap can narrow it.
    std::mutex selectionMutex;
    uint32 automaticOwnerGuid = 0;
    std::string cachedOwner;
    bool runtimeFullOverrideSet = false;
    bool runtimeFullOverride = false;
    bool runtimeReasonsOverrideSet = false;
    bool runtimeReasonsOverride = false;

    struct GroupDungeonTraceState
    {
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint32 lastCombatTimeMs = 0;
        bool hasEngagedCombat = false;
    };

    std::unordered_map<uint32, GroupDungeonTraceState> groupDungeonStates;
    uint32 const combatInactivityTimeoutMs = 5 * 60 * 1000; // 5 minutes (300,000 ms)

    bool IsGroupOrBotInCombat(Player* bot, Group* group, Map* map)
    {
        if (bot && bot->IsInCombat())
            return true;
        if (group)
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (member && member->IsInWorld() && (!map || member->GetMap() == map) && member->IsInCombat())
                    return true;
            }
        }
        return false;
    }

    char const* const equipmentSlotLogFile = "PlayerBotEquipmentSlots.log";

    char const* EquipmentSlotName(uint8 slot)
    {
        static char const* const names[EQUIPMENT_SLOT_END] =
        {
            "head", "neck", "shoulders", "shirt", "chest", "waist", "legs",
            "feet", "wrists", "hands", "finger1", "finger2", "trinket1",
            "trinket2", "back", "mainhand", "offhand", "ranged", "tabard"
        };
        return slot < EQUIPMENT_SLOT_END ? names[slot] : "unknown";
    }

    char const* PlayerClassName(uint8 playerClass)
    {
        switch (playerClass)
        {
            case CLASS_WARRIOR: return "warrior";
            case CLASS_PALADIN: return "paladin";
            case CLASS_HUNTER: return "hunter";
            case CLASS_ROGUE: return "rogue";
            case CLASS_PRIEST: return "priest";
            case CLASS_SHAMAN: return "shaman";
            case CLASS_MAGE: return "mage";
            case CLASS_WARLOCK: return "warlock";
            case CLASS_DRUID: return "druid";
            default: return "unknown";
        }
    }

    std::string Trim(std::string text)
    {
        size_t const first = text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return "";
        size_t const last = text.find_last_not_of(" \t\r\n");
        return text.substr(first, last - first + 1);
    }

    std::string NormalizeName(std::string text)
    {
        text = Trim(text);
        std::transform(text.begin(), text.end(), text.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    bool IsTraceOwnerLocked(Player const* player)
    {
        // Player::isRealPlayer() is non-const in the core; it only reads the session.
        if (!player || !const_cast<Player*>(player)->isRealPlayer()) return false;
        std::string const owner = NormalizeName(sPlayerbotAIConfig.groupBotTraceOwner);
        uint32 const ownerAccount = sPlayerbotAIConfig.groupBotTraceOwnerAccount;
        if (cachedOwner != owner)
        {
            cachedOwner = owner;
            automaticOwnerGuid = 0;
        }
        // OwnerAccount matches every character of that account id.
        if (ownerAccount && player->GetSession() && player->GetSession()->GetAccountId() == ownerAccount)
            return true;
        if (!owner.empty()) return NormalizeName(player->GetName()) == owner;
        if (ownerAccount) return false;

        // With no configured owner, bind to the first observed real player for
        // this session instead of mixing unrelated players' groups in one log.
        if (!automaticOwnerGuid) automaticOwnerGuid = player->GetGUIDLow();
        return automaticOwnerGuid == player->GetGUIDLow();
    }

    bool HasTraceOwnerLocked(Group* group)
    {
        if (!group) return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (IsTraceOwnerLocked(ref->getSource())) return true;
        return false;
    }

    uint32 GroupBotCount(Group* group)
    {
        uint32 count = 0;
        if (group)
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (member && !member->isRealPlayer() && member->GetPlayerbotAI()) ++count;
            }
        return count;
    }

    std::string SelectionStatusLocked(Player* issuer)
    {
        Group* group = issuer ? issuer->GetGroup() : nullptr;
        bool const selected = HasTraceOwnerLocked(group);
        std::ostringstream out;
        out << "GroupBotTrace " << (sPlayerbotAIConfig.groupBotTraceEnabled ? "enabled" : "disabled")
            << "; owner=" << (cachedOwner.empty() ? "automatic" : sPlayerbotAIConfig.groupBotTraceOwner)
            << "; owner_account=" << sPlayerbotAIConfig.groupBotTraceOwnerAccount
            << "; owner_guid=" << automaticOwnerGuid
            << "; selection=automatic_current_group; effective=" << (selected ? GroupBotCount(group) : 0)
            << "; configured_bot_list=ignored; bot_limit=ignored"
            << "; mode=" << ((runtimeFullOverrideSet ? runtimeFullOverride : sPlayerbotAIConfig.groupBotTraceFullActionTrace)
                ? "full (only when group has one bot)" : "baseline");
        bool const reasonsConfigured = runtimeReasonsOverrideSet ? runtimeReasonsOverride : sPlayerbotAIConfig.groupBotTraceReasons;
        out << "; reasons=";
        if (!reasonsConfigured)
            out << "off";
        else
        {
            Map* map = issuer ? issuer->GetMap() : nullptr;
            bool const inDungeonOrRaid = map && (map->IsDungeon() || map->IsRaid());
            if (!inDungeonOrRaid)
                out << "on (inactive: open world)";
            else if (group)
            {
                auto const it = groupDungeonStates.find(group->GetId());
                uint32 const now = WorldTimer::getMSTime();
                if (it != groupDungeonStates.end() && it->second.hasEngagedCombat && it->second.lastCombatTimeMs &&
                    WorldTimer::getMSTimeDiff(it->second.lastCombatTimeMs, now) < combatInactivityTimeoutMs)
                {
                    bool const inCombat = IsGroupOrBotInCombat(issuer, group, map);
                    if (inCombat)
                        out << "on (active: combat)";
                    else
                    {
                        uint32 const remSec = (combatInactivityTimeoutMs - WorldTimer::getMSTimeDiff(it->second.lastCombatTimeMs, now)) / 1000;
                        out << "on (active: post-combat " << remSec << "s remaining)";
                    }
                }
                else
                    out << "on (inactive: awaiting combat)";
            }
            else
                out << "on (inactive: no group)";
        }
        out << "; bots=";
        bool first = true;
        if (selected)
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || member->isRealPlayer() || !member->GetPlayerbotAI()) continue;
                if (!first) out << ',';
                out << member->GetName();
                first = false;
            }
        if (first) out << "none";
        return out.str();
    }

    std::string Safe(std::string text)
    {
        for (char& c : text)
            if (c == '\r' || c == '\n' || c == ';') c = ' ';
        return text;
    }

    std::string UnitName(Unit const* unit) { return unit ? Safe(unit->GetName()) : "none"; }

    Unit* CurrentSpellTarget(Unit* unit, uint32& spellId)
    {
        spellId = 0;
        if (!unit) return nullptr;
        Spell* spell = unit->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (!spell) spell = unit->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
        if (!spell) spell = unit->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL);
        if (!spell) return nullptr;
        spellId = spell->m_spellInfo->Id;
        return spell->m_targets.getUnitTarget();
    }
}

bool GroupBotTrace::IsEnabledFor(PlayerbotAI* ai)
{
    if (!sPlayerbotAIConfig.groupBotTraceEnabled || !ai) return false;
    Player* bot = ai->GetBot();
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!bot || bot->isRealPlayer() || !bot->IsInWorld() || !group) return false;
    // 10 Nov 2026: only a real player can be the trace owner (IsTraceOwnerLocked), so a group of
    // bots only (battleground teams, arena opponent teams) is never selected. Answer that without
    // the global mutex: this runs several times per engine iteration for every grouped bot, from
    // every map thread.
    bool anyRealPlayer = false;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        if (Player* member = ref->getSource())
            if (member->isRealPlayer()) { anyRealPlayer = true; break; }
    if (!anyRealPlayer) return false;
    // Resolve live membership on every write, including after dungeon/raid
    // entry. Leaving/joining groups takes effect immediately without a refresh
    // timer or a stale configured/runtime bot list.
    std::lock_guard<std::mutex> guard(selectionMutex);
    return HasTraceOwnerLocked(group);
}

bool GroupBotTrace::IsFullActionTrace(PlayerbotAI* ai)
{
    if (!IsEnabledFor(ai)) return false;
    std::lock_guard<std::mutex> guard(selectionMutex);
    bool const requested = runtimeFullOverrideSet ? runtimeFullOverride : sPlayerbotAIConfig.groupBotTraceFullActionTrace;
    return requested && GroupBotCount(ai->GetBot()->GetGroup()) == 1;
}

bool GroupBotTrace::IsReasonTrace(PlayerbotAI* ai)
{
    if (!IsEnabledFor(ai)) return false;
    std::lock_guard<std::mutex> guard(selectionMutex);
    bool const reasonsConfigured = runtimeReasonsOverrideSet ? runtimeReasonsOverride : sPlayerbotAIConfig.groupBotTraceReasons;
    if (!reasonsConfigured) return false;

    Player* bot = ai->GetBot();
    Map* map = bot ? bot->GetMap() : nullptr;
    bool const inDungeonOrRaid = map && (map->IsDungeon() || map->IsRaid());
    if (!inDungeonOrRaid)
    {
        // Deactivates in open world
        return false;
    }

    Group* group = bot->GetGroup();
    uint32 const groupId = group ? group->GetId() : 0;
    GroupDungeonTraceState& state = groupDungeonStates[groupId];

    uint32 const mapId = map->GetId();
    uint32 const instanceId = map->GetInstanceId();
    if (state.mapId != mapId || state.instanceId != instanceId)
    {
        state.mapId = mapId;
        state.instanceId = instanceId;
        state.lastCombatTimeMs = 0;
        state.hasEngagedCombat = false;
        lastReason.clear();
    }

    uint32 const now = WorldTimer::getMSTime();
    bool const inCombat = IsGroupOrBotInCombat(bot, group, map);

    if (inCombat)
    {
        state.lastCombatTimeMs = now;
        state.hasEngagedCombat = true;
        return true;
    }

    // Out of combat: only active if combat was previously engaged in this dungeon/raid
    // and there has been no combat for less than 5 minutes (300,000 ms).
    if (!state.hasEngagedCombat || !state.lastCombatTimeMs)
        return false;

    uint32 const elapsedMs = WorldTimer::getMSTimeDiff(state.lastCombatTimeMs, now);
    if (elapsedMs < combatInactivityTimeoutMs)
        return true;

    // 5 minutes or more since last combat: deactivates until combat is initiated again
    return false;
}

void GroupBotTrace::LogReason(PlayerbotAI* ai, std::string const& scope, char const* reason,
    Unit const* target, std::string const& details)
{
    if (!IsReasonTrace(ai)) return;
    std::string const key = std::to_string(ai->GetBot()->GetGUIDLow()) + "|" + scope;
    std::string const state = std::string(reason) + "|" +
        std::to_string(target ? target->GetObjectGuid().GetCounter() : 0);
    uint32 const now = WorldTimer::getMSTime();
    auto const previous = lastReason.find(key);
    if (std::string_view(reason) != "wave_summary" && previous != lastReason.end() && previous->second.first == state &&
        now - previous->second.second < sPlayerbotAIConfig.groupBotTraceDeduplicateMs)
        return;
    lastReason[key] = std::make_pair(state, now);
    std::ostringstream out;
    out << "scope=" << Safe(scope) << ";reason=" << Safe(reason)
        << ";target=" << UnitName(target) << ";target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
        << ";victim=" << UnitName(target ? target->GetVictim() : nullptr)
        << ";victim_guid=" << (target && target->GetVictim() ? target->GetVictim()->GetObjectGuid().GetCounter() : 0);
    if (!details.empty()) out << ';' << details;
    Log(ai, "reason", out.str());
}

uint32 GroupBotTrace::SaveEquipmentSlots(Player* owner, char const* reason)
{
    if (!owner || !owner->GetGroup()) return 0;

    // This log is an explicit player-requested snapshot, not a diagnostic
    // trace. Open it even when it is absent from AiPlayerbot.AllowedLogFiles.
    sPlayerbotAIConfig.openLog(equipmentSlotLogFile, "a", true);

    uint32 savedBots = 0;
    for (GroupReference* ref = owner->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* bot = ref->getSource();
        if (!bot || bot->isRealPlayer() || !bot->GetPlayerbotAI()) continue;

        for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        {
            Item const* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
            sPlayerbotAIConfig.log(equipmentSlotLogFile,
                "%s;reason=%s;owner=%s;bot=%s;class=%s;class_id=%u;slot=%s;slot_id=%u;item_id=%u",
                sPlayerbotAIConfig.GetTimestampStr().c_str(), reason ? reason : "manual",
                owner->GetName(), bot->GetName(), PlayerClassName(bot->getClass()), bot->getClass(),
                EquipmentSlotName(slot), slot, item ? item->GetEntry() : 0);
        }

        ++savedBots;
    }

    return savedBots;
}

bool GroupBotTrace::HandleCommand(ChatHandler* handler, Player* /*target*/, char* args)
{
    if (!handler || !handler->GetSession()) return false;
    Player* issuer = handler->GetSession()->GetPlayer();
    std::string const command = NormalizeName(args ? args : "");
    if (command.empty() || command == "help")
    {
        handler->SendSysMessage("Usage: .bottrace status|list|add|reset|full on|full off|reasons on|reasons off. All bots in the trace owner's current group are selected automatically.");
        return true;
    }

    std::lock_guard<std::mutex> guard(selectionMutex);
    if (command == "status" || command == "list")
    {
        handler->SendSysMessage(SelectionStatusLocked(issuer).c_str());
        return true;
    }
    if (!sPlayerbotAIConfig.groupBotTraceEnabled)
    {
        handler->SendSysMessage("GroupBotTrace is disabled. Set AiPlayerbot.GroupBotTrace.Enabled = 1 and reload the PlayerBots configuration.");
        return false;
    }
    if (!issuer || !IsTraceOwnerLocked(issuer))
    {
        handler->SendSysMessage("Only the configured or automatically selected trace owner can change tracing options.");
        return false;
    }
    if (command == "remove" || command == "clear")
    {
        handler->SendSysMessage("Trace selection is automatic: all bots in your current party/raid are tracked. Individual removal and clearing are unavailable.");
        return false;
    }
    if (command == "add" || command == "reset")
    {
        if (command == "reset")
        {
            runtimeFullOverrideSet = false;
            runtimeReasonsOverrideSet = false;
            groupDungeonStates.clear();
            lastReason.clear();
        }
        handler->SendSysMessage(SelectionStatusLocked(issuer).c_str());
        return true;
    }
    if (command == "reasons on" || command == "reasons off")
    {
        runtimeReasonsOverrideSet = true;
        runtimeReasonsOverride = command == "reasons on";
        lastReason.clear();
        if (runtimeReasonsOverride)
        {
            if (issuer && issuer->GetGroup())
            {
                Map* map = issuer->GetMap();
                if (map && (map->IsDungeon() || map->IsRaid()))
                {
                    GroupDungeonTraceState& state = groupDungeonStates[issuer->GetGroup()->GetId()];
                    state.mapId = map->GetId();
                    state.instanceId = map->GetInstanceId();
                    state.lastCombatTimeMs = WorldTimer::getMSTime();
                    state.hasEngagedCombat = true;
                }
            }
            handler->SendSysMessage("GroupBotTrace decision reasons enabled (active in raid/dungeons during/within 5m of combat).");
        }
        else
        {
            if (issuer && issuer->GetGroup())
                groupDungeonStates.erase(issuer->GetGroup()->GetId());
            handler->SendSysMessage("GroupBotTrace decision reasons disabled.");
        }
        return true;
    }
    if (command == "full on" || command == "full off")
    {
        bool const enable = command == "full on";
        if (enable && GroupBotCount(issuer->GetGroup()) != 1)
        {
            handler->SendSysMessage("Full action trace requires exactly one bot in your current party/raid.");
            return false;
        }
        runtimeFullOverrideSet = true;
        runtimeFullOverride = enable;
        handler->SendSysMessage(enable ? "GroupBotTrace full action mode enabled." : "GroupBotTrace baseline action mode enabled.");
        return true;
    }
    handler->SendSysMessage("Unknown bottrace command. Use .bottrace help.");
    return false;
}

bool GroupBotTrace::HandleDamageLogCommand(ChatHandler* handler, Player* /*target*/, char* args)
{
    if (!handler || !handler->GetSession()) return false;

    SeedDamageLogEnabled();

    std::string command = Trim(args ? args : "");
    std::transform(command.begin(), command.end(), command.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (command.empty() || command == "status")
    {
        handler->SendSysMessage(damageLogEnabled.load()
            ? "PlayerBot damage log is ON."
            : "PlayerBot damage log is OFF.");
        return true;
    }

    if (command == "on")
    {
        damageLogEnabled.store(true);
        handler->SendSysMessage("PlayerBot damage log enabled. Damage taken by tracked bots is written to the damage log file.");
        return true;
    }

    if (command == "off")
    {
        damageLogEnabled.store(false);
        handler->SendSysMessage("PlayerBot damage log disabled.");
        return true;
    }

    handler->SendSysMessage("Usage: .botdamagelog on|off|status");
    return false;
}

void GroupBotTrace::Log(PlayerbotAI* ai, char const* category, std::string const& details)
{
    if (!IsEnabledFor(ai)) return;
    Player* bot = ai->GetBot();
    std::ostringstream out;
    out << sPlayerbotAIConfig.GetTimestampStr() << ";seq=" << ++traceSequence
        << ";category=" << category << ";bot=" << Safe(bot->GetName())
        << ";bot_guid=" << bot->GetGUIDLow() << ";map=" << bot->GetMapId()
        << ";zone=" << bot->GetZoneId() << ";instance=" << bot->GetInstanceId()
        << ";tick_ms=" << WorldTimer::getMSTime() << ";state=" << StateName(ai->GetState())
        << ";" << details;
    sPlayerbotAIConfig.log(sPlayerbotAIConfig.groupBotTraceFile, "%s", out.str().c_str());
}

void GroupBotTrace::LogDamageFile(PlayerbotAI* ai, std::string const& details)
{
    if (!ai || !ai->GetBot()) return;
    Player* bot = ai->GetBot();
    std::ostringstream out;
    out << sPlayerbotAIConfig.GetTimestampStr() << ";seq=" << ++traceSequence
        << ";category=damage;bot=" << Safe(bot->GetName())
        << ";bot_guid=" << bot->GetGUIDLow() << ";map=" << bot->GetMapId()
        << ";zone=" << bot->GetZoneId() << ";instance=" << bot->GetInstanceId()
        << ";tick_ms=" << WorldTimer::getMSTime() << ";state=" << StateName(ai->GetState())
        << ";" << details;
    sPlayerbotAIConfig.log(sPlayerbotAIConfig.groupBotDamageLogFile, "%s", out.str().c_str());
}

void GroupBotTrace::LogCommand(PlayerbotAI* ai, Player const& sender, uint32 chatType,
    std::string const& command, char const* result)
{
    if (!IsEnabledFor(ai)) return;
    std::ostringstream out;
    out << "sender=" << Safe(sender.GetName()) << ";sender_guid=" << sender.GetGUIDLow()
        << ";chat_type=" << chatType << ";command=" << Safe(command) << ";result=" << result;
    Log(ai, "command", out.str());
}

void GroupBotTrace::LogPullCcDispatch(PlayerbotAI* ai, Player const* controller,
    Unit const* ccTarget, Player const* tank, char const* state)
{
    if (!IsEnabledFor(ai)) return;

    std::ostringstream out;
    out << "state=" << Safe(state)
        << ";controller=" << (controller ? Safe(controller->GetName()) : "none")
        << ";controller_guid=" << (controller ? controller->GetGUIDLow() : 0)
        << ";cc_target=" << UnitName(ccTarget)
        << ";cc_target_guid=" << (ccTarget ? ccTarget->GetObjectGuid().GetCounter() : 0)
        << ";tank=" << (tank ? Safe(tank->GetName()) : "none")
        << ";tank_guid=" << (tank ? tank->GetGUIDLow() : 0);
    Log(ai, "pullcc", out.str());
}

void GroupBotTrace::LogPullCcAttempt(PlayerbotAI* ai, Unit const* target,
    std::string const& spell, char const* result)
{
    if (!IsEnabledFor(ai) || !target)
        return;

    Player* bot = ai->GetBot();
    std::ostringstream out;
    out << "state=cc_attempt;target=" << UnitName(target)
        << ";spell=" << Safe(spell)
        << ";distance=" << std::fixed << std::setprecision(1) << bot->GetDistance(target)
        << ";los=" << (bot->IsWithinLOSInMap(target, true) ? 1 : 0)
        << ";result=" << result;
    Log(ai, "pullcc", out.str());
}

void GroupBotTrace::LogCcGate(PlayerbotAI* ai, std::string const& gate,
    std::string const& details)
{
    if (!IsEnabledFor(ai) || !ai || !ai->GetBot())
        return;

    std::ostringstream keyBuilder;
    keyBuilder << ai->GetBot()->GetGUIDLow() << '|' << gate;
    std::string const key = keyBuilder.str();

    // CC values and multipliers are evaluated many times per second. Record
    // only a changed gate state, otherwise the trace obscures the transition
    // that explains why a controller did or did not cast.
    auto const previous = lastCcGateState.find(key);
    if (previous != lastCcGateState.end() && previous->second == details)
        return;
    lastCcGateState[key] = details;

    Log(ai, "cc_gate", "gate=" + Safe(gate) + ";" + details);
}

void GroupBotTrace::LogEncounter(PlayerbotAI* ai, std::string const& details, std::string const& encounter)
{
    Log(ai, "encounter", "encounter=" + Safe(encounter) + ";" + details);
}

void GroupBotTrace::LogDecision(PlayerbotAI* ai, std::string const& action, float relevance,
    std::string const& eventSource, char const* result)
{
    ArenaBrain::RecordAction(ai, action, result);
    if (!IsEnabledFor(ai)) return;
    Player* bot = ai ? ai->GetBot() : nullptr;
    Unit* target = ai ? ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get() : nullptr;
    Unit* ccTarget = ai ? ai->GetAiObjectContext()->GetValue<Unit*>("rti cc target")->Get() : nullptr;
    std::string const ccMarker = ai ? ai->GetAiObjectContext()->GetValue<std::string>("rti cc")->Get() : "";
    if (!bot) return;

    std::ostringstream keyBuilder;
    keyBuilder << bot->GetGUIDLow() << '|' << action << '|' << result << '|'
        << (target ? target->GetObjectGuid().GetCounter() : 0);
    std::string const key = keyBuilder.str();
    uint32 const now = WorldTimer::getMSTime();
    uint32& previous = lastDecision[key];
    if (previous && WorldTimer::getMSTimeDiff(previous, now) < sPlayerbotAIConfig.groupBotTraceDeduplicateMs)
        return;
    previous = now;

    std::ostringstream out;
    out << "action=" << Safe(action) << ";relevance=" << std::fixed << std::setprecision(3) << relevance
        << ";event_source=" << Safe(eventSource) << ";result=" << result
        << ";target=" << UnitName(target)
        << ";target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
        << ";target_distance=" << (bot && target ? bot->GetDistance(target) : -1.0f)
        << ";target_los=" << (bot && target && bot->IsWithinLOSInMap(target) ? 1 : 0)
        << ";target_attackable=" << (bot && target && bot->CanAttack(target) ? 1 : 0)
        << ";target_melee_reachable=" << (bot && target && bot->CanReachWithMeleeAttack(target) ? 1 : 0)
        << ";cc_marker=" << Safe(ccMarker)
        << ";cc_target=" << UnitName(ccTarget)
        << ";cc_target_guid=" << (ccTarget ? ccTarget->GetObjectGuid().GetCounter() : 0)
        << ";cc_target_distance=" << (bot && ccTarget ? bot->GetDistance(ccTarget) : -1.0f)
        << ";cc_applied=" << (ai && ccTarget && IsPullCcApplied(ai, ccTarget) ? 1 : 0)
        << ";pullcc_active=" << (ai && ai->GetAiObjectContext()->GetValue<bool>("manual bool", "pullcc active")->Get() ? 1 : 0)
        << ";moving=" << (bot && bot->IsMoving() ? 1 : 0)
        << ";motion=" << (bot ? uint32(bot->GetMotionMaster()->GetCurrentMovementGeneratorType()) : 0);
    Log(ai, "decision", out.str());
}

void GroupBotTrace::LogStrategy(PlayerbotAI* ai, std::string const& strategy, char const* operation)
{
    if (!IsEnabledFor(ai)) return;
    Log(ai, "strategy", "operation=" + std::string(operation) + ";strategy=" + Safe(strategy));
}

PlayerbotAI* GroupBotTrace::GetTraceAIForRealPlayer(Player* player)
{
    if (!player || !player->isRealPlayer())
        return nullptr;

    Group* group = player->GetGroup();
    if (!group)
        return nullptr;

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || member->isRealPlayer() || !member->GetPlayerbotAI())
            continue;

        PlayerbotAI* ai = member->GetPlayerbotAI();
        if (IsEnabledFor(ai))
            return ai;
    }

    return nullptr;
}

void GroupBotTrace::LogPlayerSpellImpact(Player const* player, Unit const* target, uint32 spellId,
    uint32 missInfo, int32 damage)
{
    PlayerbotAI* ai = GetTraceAIForRealPlayer(const_cast<Player*>(player));
    if (!ai) return;

    std::ostringstream out;
    out << "event=spell_impact;player=" << Safe(player->GetName())
        << ";player_guid=" << player->GetGUIDLow()
        << ";spell=" << spellId
        << ";miss_info=" << missInfo
        << ";damage=" << damage
        << ";target=" << UnitName(target)
        << ";target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
        << ";target_alive=" << (target && target->IsAlive() ? 1 : 0)
        << ";target_distance=" << (target ? player->GetDistance(target) : -1.0f)
        << ";target_los=" << (target && player->IsWithinLOSInMap(target) ? 1 : 0);
    Log(ai, "player_action", out.str());
}

void GroupBotTrace::LogPlayerSlamOffhand(Player const* player, Unit const* target, uint32 spellId,
    char const* state)
{
    PlayerbotAI* ai = GetTraceAIForRealPlayer(const_cast<Player*>(player));
    if (!ai) return;

    std::ostringstream out;
    out << "event=slam_offhand;player=" << Safe(player->GetName())
        << ";player_guid=" << player->GetGUIDLow()
        << ";spell=" << spellId
        << ";state=" << Safe(state ? state : "unknown")
        << ";target=" << UnitName(target)
        << ";target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
        << ";target_alive=" << (target && target->IsAlive() ? 1 : 0)
        << ";offhand_weapon=" << (player->hasOffhandWeaponForAttack() ? 1 : 0);
    Log(ai, "player_action", out.str());
}

namespace
{
    char const* SlamOffhandCritText(uint32 crit)
    {
        return crit ? "CRIT" : "HIT";
    }
}

void GroupBotTrace::LogPlayerSlamOffhandHit(Player const* player, Unit const* target, uint32 spellId,
    uint32 crit, uint32 damage, uint32 absorb, uint32 blocked)
{
    PlayerbotAI* ai = GetTraceAIForRealPlayer(const_cast<Player*>(player));
    if (!ai) return;

    std::ostringstream out;
    out << "event=slam_offhand_hit;player=" << Safe(player->GetName())
        << ";player_guid=" << player->GetGUIDLow()
        << ";spell=" << spellId
        << ";crit=" << crit
        << ";outcome=" << SlamOffhandCritText(crit)
        << ";damage=" << damage
        << ";absorb=" << absorb
        << ";blocked=" << blocked
        << ";target=" << UnitName(target)
        << ";target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
        << ";target_alive=" << (target && target->IsAlive() ? 1 : 0);
    Log(ai, "player_action", out.str());
}

void GroupBotTrace::LogPlayerMortalStrikeOffhand(Player const* player, Unit const* target, uint32 spellId,
    char const* state)
{
    PlayerbotAI* ai = GetTraceAIForRealPlayer(const_cast<Player*>(player));
    if (!ai) return;

    std::ostringstream out;
    out << "event=mortal_strike_offhand;player=" << Safe(player->GetName())
        << ";player_guid=" << player->GetGUIDLow()
        << ";spell=" << spellId
        << ";state=" << Safe(state ? state : "unknown")
        << ";target=" << UnitName(target)
        << ";target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
        << ";target_alive=" << (target && target->IsAlive() ? 1 : 0)
        << ";offhand_weapon=" << (player->hasOffhandWeaponForAttack() ? 1 : 0);
    Log(ai, "player_action", out.str());
}

void GroupBotTrace::LogPlayerMortalStrikeOffhandHit(Player const* player, Unit const* target, uint32 spellId,
    uint32 crit, uint32 damage, uint32 absorb, uint32 blocked)
{
    PlayerbotAI* ai = GetTraceAIForRealPlayer(const_cast<Player*>(player));
    if (!ai) return;

    std::ostringstream out;
    out << "event=mortal_strike_offhand_hit;player=" << Safe(player->GetName())
        << ";player_guid=" << player->GetGUIDLow()
        << ";spell=" << spellId
        << ";crit=" << crit
        << ";outcome=" << SlamOffhandCritText(crit)
        << ";damage=" << damage
        << ";absorb=" << absorb
        << ";blocked=" << blocked
        << ";target=" << UnitName(target)
        << ";target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
        << ";target_alive=" << (target && target->IsAlive() ? 1 : 0);
    Log(ai, "player_action", out.str());
}

void GroupBotTrace::LogPlayerWhirlwindOffhand(Player const* player, Unit const* target, uint32 spellId,
    char const* state)
{
    PlayerbotAI* ai = GetTraceAIForRealPlayer(const_cast<Player*>(player));
    if (!ai) return;

    std::ostringstream out;
    out << "event=whirlwind_offhand;player=" << Safe(player->GetName())
        << ";player_guid=" << player->GetGUIDLow()
        << ";spell=" << spellId
        << ";state=" << Safe(state ? state : "unknown")
        << ";target=" << UnitName(target)
        << ";target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
        << ";target_alive=" << (target && target->IsAlive() ? 1 : 0)
        << ";offhand_weapon=" << (player->hasOffhandWeaponForAttack() ? 1 : 0);
    Log(ai, "player_action", out.str());
}

void GroupBotTrace::LogPlayerWhirlwindOffhandHit(Player const* player, Unit const* target, uint32 spellId,
    uint32 crit, uint32 damage, uint32 absorb, uint32 blocked)
{
    PlayerbotAI* ai = GetTraceAIForRealPlayer(const_cast<Player*>(player));
    if (!ai) return;

    std::ostringstream out;
    out << "event=whirlwind_offhand_hit;player=" << Safe(player->GetName())
        << ";player_guid=" << player->GetGUIDLow()
        << ";spell=" << spellId
        << ";crit=" << crit
        << ";outcome=" << SlamOffhandCritText(crit)
        << ";damage=" << damage
        << ";absorb=" << absorb
        << ";blocked=" << blocked
        << ";target=" << UnitName(target)
        << ";target_guid=" << (target ? target->GetObjectGuid().GetCounter() : 0)
        << ";target_alive=" << (target && target->IsAlive() ? 1 : 0);
    Log(ai, "player_action", out.str());
}

void GroupBotTrace::LogDamageTaken(Player* bot, Unit const* attacker, uint32 damage,
    bool crit, uint32 damageType, uint32 schoolMask, uint32 spellId,
    char const* spellName, uint32 healthBefore)
{
    if (!bot || !damage) return;

    SeedDamageLogEnabled();
    if (!damageLogEnabled.load()) return;

    PlayerbotAI* ai = bot->GetPlayerbotAI();
    if (!ai || !IsEnabledFor(ai)) return;

    bool const killed = !bot->IsAlive();
    uint32 const healthAfter = killed ? 0 : bot->GetHealth();
    uint32 const maxHealth = bot->GetMaxHealth();

    std::ostringstream out;
    out << "event=damage_taken"
        << ";attacker=" << (attacker ? Safe(attacker->GetName()) : "none")
        << ";attacker_guid=" << (attacker ? attacker->GetObjectGuid().GetCounter() : 0)
        << ";attacker_type=" << (attacker
            ? (attacker->GetTypeId() == TYPEID_PLAYER ? "player"
                : attacker->GetTypeId() == TYPEID_UNIT ? "creature" : "other")
            : "none")
        << ";spell=" << spellId
        << ";spell_name=" << (spellName ? Safe(spellName) : "melee")
        << ";damage=" << damage
        << ";crit=" << (crit ? 1 : 0)
        << ";damage_type=" << DamageTypeName(DamageEffectType(damageType))
        << ";school=" << schoolMask
        << ";health_before=" << healthBefore
        << ";health_after=" << healthAfter
        << ";health_pct_before=" << std::fixed << std::setprecision(1)
        << (maxHealth ? 100.0f * healthBefore / maxHealth : 0.0f)
        << ";health_pct_after=" << std::fixed << std::setprecision(1)
        << (maxHealth ? 100.0f * healthAfter / maxHealth : 0.0f)
        << ";killed=" << (killed ? 1 : 0);

    LogDamageFile(ai, out.str());
}

PlayerbotAI* GroupBotTrace::TraceAIOnMap(Map* map)
{
    if (!map || !sPlayerbotAIConfig.groupBotTraceEnabled) return nullptr;
    for (auto& ref : map->GetPlayers())
    {
        Player* player = ref.getSource();
        if (!player) continue;
        PlayerbotAI* ai = player->isRealPlayer() ? GetTraceAIForRealPlayer(player) : player->GetPlayerbotAI();
        if (ai && IsEnabledFor(ai) && ai->GetBot()->GetMap() == map) return ai;
    }
    return nullptr;
}

void GroupBotTrace::LogDamageDealt(Unit* dealer, Unit* victim, uint32 damage, bool crit, uint32 spellId,
    char const* spellName, uint32 healthBefore)
{
    if (!dealer || !victim || !damage || victim->GetTypeId() != TYPEID_UNIT) return;
    Player* owner = dealer->GetBeneficiaryPlayer();
    if (!owner) return;
    SeedDamageLogEnabled();
    if (!damageLogEnabled.load() || !victim->GetMap() || !victim->GetMap()->IsDungeon()) return;
    PlayerbotAI* ai = owner->isRealPlayer() ? GetTraceAIForRealPlayer(owner) : owner->GetPlayerbotAI();
    if (!ai || !IsEnabledFor(ai)) return;

    bool const killed = healthBefore <= damage;
    uint32 const maxHealth = victim->GetMaxHealth();
    float const pctAfter = killed || !maxHealth ? 0.0f : 100.0f * (healthBefore - damage) / maxHealth;
    uint32 const now = WorldTimer::getMSTime();
    uint64 const key = (uint64(owner->GetGUIDLow()) << 32) | victim->GetObjectGuid().GetCounter();
    std::lock_guard<std::mutex> lock(damageDealtMutex);
    auto found = damageDealt.find(key);
    if (found != damageDealt.end() && WorldTimer::getMSTimeDiff(found->second.start, now) >= DAMAGE_DEALT_WINDOW_MS)
    {
        WriteDamageDealt(found->second);
        damageDealt.erase(found);
        found = damageDealt.end();
    }
    if (found == damageDealt.end())
    {
        DamageDealtSum sum;
        sum.start = now;
        sum.dealer = owner->GetName();
        sum.dealerGuid = owner->GetGUIDLow();
        sum.mapId = owner->GetMapId();
        sum.zoneId = owner->GetZoneId();
        sum.instanceId = owner->GetInstanceId();
        sum.target = victim->GetName();
        sum.targetGuid = victim->GetObjectGuid().GetCounter();
        sum.targetEntry = victim->GetEntry();
        found = damageDealt.emplace(key, std::move(sum)).first;
    }
    DamageDealtSum& sum = found->second;
    sum.damage += damage;
    if (dealer != owner) sum.petDamage += damage;
    ++sum.hits;
    if (crit) ++sum.crits;
    sum.healthPctAfter = pctAfter;
    sum.spells[dealer != owner ? std::string("pet ") + (spellName ? spellName : "melee") : (spellName ? spellName : "melee")] += damage;
    if (killed)
    {
        // Close every pending sum on this target so its death is in the same second.
        sum.killed = true;
        uint32 const targetGuid = sum.targetGuid;
        for (auto it = damageDealt.begin(); it != damageDealt.end();)
        {
            if (it->second.targetGuid == targetGuid)
            {
                it->second.healthPctAfter = 0.0f;
                WriteDamageDealt(it->second);
                it = damageDealt.erase(it);
            }
            else
                ++it;
        }
    }
}

void GroupBotTrace::FlushDamageDealt(bool all)
{
    uint32 const now = WorldTimer::getMSTime();
    std::lock_guard<std::mutex> lock(damageDealtMutex);
    for (auto it = damageDealt.begin(); it != damageDealt.end();)
    {
        if (all || WorldTimer::getMSTimeDiff(it->second.start, now) >= DAMAGE_DEALT_WINDOW_MS)
        {
            WriteDamageDealt(it->second);
            it = damageDealt.erase(it);
        }
        else
            ++it;
    }
}

void GroupBotTrace::LogUnitDeath(Unit* dealer, Unit* victim, uint32 spellId, char const* spellName)
{
    if (!victim || victim->GetTypeId() != TYPEID_UNIT || !victim->GetMap() || !victim->GetMap()->IsDungeon()) return;
    PlayerbotAI* ai = TraceAIOnMap(victim->GetMap());
    if (!ai) return;
    Player* owner = dealer ? dealer->GetBeneficiaryPlayer() : nullptr;
    std::ostringstream out;
    out << "event=unit_death;unit=" << UnitName(victim) << ";unit_guid=" << victim->GetObjectGuid().GetCounter()
        << ";unit_entry=" << victim->GetEntry()
        << ";x=" << std::fixed << std::setprecision(1) << victim->GetPositionX() << ";y=" << victim->GetPositionY()
        << ";z=" << victim->GetPositionZ()
        << ";killer=" << UnitName(dealer) << ";killer_guid=" << (dealer ? dealer->GetObjectGuid().GetCounter() : 0)
        << ";killer_type=" << (!dealer ? "none" : dealer == victim ? "self" : dealer->GetTypeId() == TYPEID_PLAYER ? "player" :
            owner ? "pet" : "creature")
        << ";killer_owner=" << UnitName(owner)
        << ";spell=" << spellId << ";spell_name=" << Safe(spellName ? spellName : "melee");
    Log(ai, "unit_death", out.str());
}

void GroupBotTrace::LogHealDone(Unit* healer, Unit* victim, uint32 rawHeal, uint32 effectiveHeal,
    SpellEntry const* spellProto, bool crit, uint32 victimHealthBefore)
{
    if (!healer || !victim || !rawHeal || !spellProto || !victim->GetMap() || !victim->GetMap()->IsDungeon())
        return;
    Player* owner = healer->GetBeneficiaryPlayer();
    if (!owner)
        return;
    SeedDamageLogEnabled();
    if (!damageLogEnabled.load())
        return;
    PlayerbotAI* ai = owner->isRealPlayer() ? GetTraceAIForRealPlayer(owner) : owner->GetPlayerbotAI();
    if (!ai || !IsEnabledFor(ai))
        return;

    uint32 const overheal = rawHeal > effectiveHeal ? rawHeal - effectiveHeal : 0u;
    uint32 const victimMaxHp = victim->GetMaxHealth();
    float const pctBefore = victimMaxHp ? (100.0f * float(victimHealthBefore) / float(victimMaxHp)) : 0.0f;
    float const pctAfter = victimMaxHp ? (100.0f * float(victim->GetHealth()) / float(victimMaxHp)) : 0.0f;
    uint32 const curMana = owner->GetPower(POWER_MANA);
    uint32 const maxMana = owner->GetMaxPower(POWER_MANA);
    float const manaPct = maxMana ? (100.0f * float(curMana) / float(maxMana)) : 0.0f;
    uint32 const manaCost = spellProto->powerType == POWER_MANA ? Spell::CalculatePowerCost(spellProto, owner) : 0u;

    bool hasDirect = false, hasPeriodic = false;
    uint32 directMinBase = 0;
    for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
    {
        if (spellProto->Effect[i] == SPELL_EFFECT_HEAL)
        {
            hasDirect = true;
            if (spellProto->EffectBasePoints[i] > 0)
                directMinBase += uint32(spellProto->EffectBasePoints[i]);
        }
        else if (spellProto->Effect[i] == SPELL_EFFECT_APPLY_AURA &&
                 spellProto->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_HEAL)
            hasPeriodic = true;
    }
    bool const isHot = !hasDirect || (hasPeriodic && directMinBase > 0 && rawHeal < directMinBase);

    char const* healerRole = PlayerbotAI::IsHeal(owner) ? "heal" : PlayerbotAI::IsTank(owner, true) ? "tank" : "dps";
    char const* targetRole = "other";
    if (victim->IsPlayer())
    {
        Player* targetPlayer = static_cast<Player*>(victim);
        targetRole = PlayerbotAI::IsTank(targetPlayer, true) ? "tank" : PlayerbotAI::IsHeal(targetPlayer) ? "heal" : "dps";
    }
    else if (victim->GetTypeId() == TYPEID_UNIT && static_cast<Creature const*>(victim)->IsPet())
        targetRole = "pet";

    char const* spellName = spellProto->SpellName[0] && spellProto->SpellName[0][0] ? spellProto->SpellName[0] : "unknown";
    std::ostringstream out;
    out << "event=heal_done"
        << ";healer=" << Safe(owner->GetName())
        << ";healer_guid=" << owner->GetGUIDLow()
        << ";healer_role=" << healerRole
        << ";healer_mana=" << curMana
        << ";healer_max_mana=" << maxMana
        << ";healer_mana_pct=" << std::fixed << std::setprecision(1) << manaPct
        << ";target=" << Safe(victim->GetName())
        << ";target_guid=" << victim->GetObjectGuid().GetCounter()
        << ";target_role=" << targetRole
        << ";spell=" << spellProto->Id
        << ";spell_name=" << Safe(spellName)
        << ";is_hot=" << (isHot ? 1 : 0)
        << ";mana_cost=" << manaCost
        << ";raw=" << rawHeal
        << ";effective=" << effectiveHeal
        << ";overheal=" << overheal
        << ";crit=" << (crit ? 1 : 0)
        << ";target_hp_before=" << victimHealthBefore
        << ";target_hp_max=" << victimMaxHp
        << ";target_hp_pct_before=" << std::setprecision(1) << pctBefore
        << ";target_hp_pct_after=" << std::setprecision(1) << pctAfter;
    sPlayerbotAIConfig.log(sPlayerbotAIConfig.groupBotDamageLogFile,
        "%s;seq=%llu;category=heal;bot=%s;bot_guid=%u;map=%u;zone=%u;instance=%u;tick_ms=%u;state=%s;%s",
        sPlayerbotAIConfig.GetTimestampStr().c_str(),
        static_cast<unsigned long long>(++traceSequence),
        Safe(owner->GetName()).c_str(), owner->GetGUIDLow(), owner->GetMapId(), owner->GetZoneId(),
        owner->GetInstanceId(), WorldTimer::getMSTime(), StateName(ai->GetState()).c_str(), out.str().c_str());
}

void GroupBotTrace::RecordAiUpdate(PlayerbotAI* ai)
{
    if (!IsEnabledFor(ai)) return;
    ++tickStateByBot[ai->GetBot()->GetGUIDLow()].aiUpdates;
}

void GroupBotTrace::RecordEngineTick(PlayerbotAI* ai, BotState state)
{
    ArenaBrain::RecordEngineTick(ai);
    if (!IsEnabledFor(ai)) return;

    size_t const index = static_cast<size_t>(state);
    if (index >= static_cast<size_t>(BotState::BOT_STATE_ALL)) return;

    TraceTickState& tickState = tickStateByBot[ai->GetBot()->GetGUIDLow()];
    ++tickState.engineTicks[index];
    tickState.lastEngine = state;
    tickState.lastEngineTickMs = WorldTimer::getMSTime();
}

void GroupBotTrace::UpdateSnapshot(PlayerbotAI* ai)
{
    if (!IsEnabledFor(ai)) return;
    // 2026-12-04: damage_dealt sums that stopped growing (target out of reach, fight over).
    FlushDamageDealt();
    Player* bot = ai->GetBot();
    uint32 const now = WorldTimer::getMSTime();
    uint32& last = lastSnapshotByBot[bot->GetGUIDLow()];
    if (last && WorldTimer::getMSTimeDiff(last, now) < sPlayerbotAIConfig.groupBotTraceSnapshotIntervalMs) return;
    last = now;

    std::ostringstream strategies;
    bool first = true;
    for (std::string_view name : ai->GetStrategies(ai->GetState()))
    {
        if (!first) strategies << ',';
        strategies << name;
        first = false;
    }

    Unit* currentTarget = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    Unit* followTarget = ai->GetAiObjectContext()->GetValue<Unit*>("follow target")->Get();
    Unit* ccTarget = ai->GetAiObjectContext()->GetValue<Unit*>("rti cc target")->Get();
    std::string const ccMarker = ai->GetAiObjectContext()->GetValue<std::string>("rti cc")->Get();
    uint32 botSpellId = 0;
    Unit* botSpellTarget = CurrentSpellTarget(bot, botSpellId);
    TraceTickState& tickState = tickStateByBot[bot->GetGUIDLow()];
    uint64 const aiUpdatesSinceSnapshot = tickState.aiUpdates - tickState.reportedAiUpdates;
    std::array<uint64, static_cast<size_t>(BotState::BOT_STATE_ALL)> engineTicksSinceSnapshot = {};
    for (size_t index = 0; index < engineTicksSinceSnapshot.size(); ++index)
        engineTicksSinceSnapshot[index] = tickState.engineTicks[index] - tickState.reportedEngineTicks[index];

    bool const stunned = bot->IsStunned() || bot->HasAuraType(SPELL_AURA_MOD_STUN);
    bool const feared = bot->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_FLEEING) || bot->HasAuraType(SPELL_AURA_MOD_FEAR);
    bool const confused = bot->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_CONFUSED) || bot->HasAuraType(SPELL_AURA_MOD_CONFUSE);
    bool const silenced = bot->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SILENCED) || bot->HasAuraType(SPELL_AURA_MOD_SILENCE);
    std::ostringstream summary;
    summary << "health_pct=" << std::fixed << std::setprecision(1) << bot->GetHealthPercent()
        << ";combat=" << (bot->IsInCombat() ? 1 : 0) << ";moving=" << (bot->IsMoving() ? 1 : 0)
        << ";stunned=" << (stunned ? 1 : 0)
        << ";feared=" << (feared ? 1 : 0)
        << ";confused=" << (confused ? 1 : 0)
        << ";silenced=" << (silenced ? 1 : 0)
        << ";ai_updates_since_snapshot=" << aiUpdatesSinceSnapshot
        << ";engine_ticks_combat=" << engineTicksSinceSnapshot[static_cast<size_t>(BotState::BOT_STATE_COMBAT)]
        << ";engine_ticks_noncombat=" << engineTicksSinceSnapshot[static_cast<size_t>(BotState::BOT_STATE_NON_COMBAT)]
        << ";engine_ticks_dead=" << engineTicksSinceSnapshot[static_cast<size_t>(BotState::BOT_STATE_DEAD)]
        << ";engine_ticks_reaction=" << engineTicksSinceSnapshot[static_cast<size_t>(BotState::BOT_STATE_REACTION)]
        << ";last_engine=" << StateName(tickState.lastEngine)
        << ";last_engine_age_ms=" << (tickState.lastEngineTickMs ? WorldTimer::getMSTimeDiff(tickState.lastEngineTickMs, now) : 0)
        << ";motion=" << uint32(bot->GetMotionMaster()->GetCurrentMovementGeneratorType())
        << ";x=" << bot->GetPositionX() << ";y=" << bot->GetPositionY() << ";z=" << bot->GetPositionZ()
        << ";o=" << bot->GetOrientation()
        << ";target_x=" << (currentTarget ? currentTarget->GetPositionX() : 0.0f)
        << ";target_y=" << (currentTarget ? currentTarget->GetPositionY() : 0.0f)
        << ";current_target=" << UnitName(currentTarget)
        << ";current_target_guid=" << (currentTarget ? currentTarget->GetObjectGuid().GetCounter() : 0)
        << ";current_target_victim=" << UnitName(currentTarget ? currentTarget->GetVictim() : nullptr)
        << ";skull_guid=" << (bot->GetGroup() ? ObjectGuid(bot->GetGroup()->GetTargetIcon(7)).GetCounter() : 0)
        << ";commanded_attack_guid=" << ai->GetAiObjectContext()->GetValue<ObjectGuid>("commanded attack target")->Get().GetCounter()
        << ";target_distance=" << (currentTarget ? bot->GetDistance(currentTarget) : -1.0f)
        << ";follow_target=" << UnitName(followTarget)
        << ";follow_distance=" << (followTarget ? bot->GetDistance(followTarget) : -1.0f)
        << ";current_spell=" << botSpellId << ";spell_target=" << UnitName(botSpellTarget)
        << ";cc_marker=" << Safe(ccMarker) << ";cc_target=" << UnitName(ccTarget)
        << ";cc_target_distance=" << (ccTarget ? bot->GetDistance(ccTarget) : -1.0f)
        << ";cc_applied=" << (ccTarget && IsPullCcApplied(ai, ccTarget) ? 1 : 0)
        << ";pullcc_active=" << (ai->GetAiObjectContext()->GetValue<bool>("manual bool", "pullcc active")->Get() ? 1 : 0)
        << ";strategies=" << Safe(strategies.str());
    Log(ai, "snapshot", summary.str());

    tickState.reportedAiUpdates = tickState.aiUpdates;
    tickState.reportedEngineTicks = tickState.engineTicks;

    // A real player could previously appear only as a generic nearby unit. That
    // made the player context disappear when they were outside the configured
    // nearby radius or after MaxNearbyUnits had been reached. Emit a dedicated
    // snapshot for every real group member whenever this bot is traced.
    Group* group = bot->GetGroup();
    if (group)
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* player = ref->getSource();
            if (!player || !player->isRealPlayer() || !player->IsInWorld())
                continue;

            Unit* selection = ObjectAccessor::GetUnit(*player, player->GetSelectionGuid());
            uint32 playerSpellId = 0;
            Unit* playerSpellTarget = CurrentSpellTarget(player, playerSpellId);
            Unit* victim = player->GetVictim();

            std::ostringstream playerSummary;
            playerSummary << "observer=" << Safe(bot->GetName())
                << ";observer_guid=" << bot->GetGUIDLow()
                << ";player=" << Safe(player->GetName())
                << ";player_guid=" << player->GetGUIDLow()
                << ";map=" << player->GetMapId()
                << ";zone=" << player->GetZoneId()
                << ";x=" << std::fixed << std::setprecision(2) << player->GetPositionX()
                << ";y=" << player->GetPositionY()
                << ";z=" << player->GetPositionZ()
                << ";health_pct=" << std::setprecision(1) << player->GetHealthPercent()
                << ";combat=" << (player->IsInCombat() ? 1 : 0)
                << ";moving=" << (player->IsMoving() ? 1 : 0)
                << ";motion=" << uint32(player->GetMotionMaster()->GetCurrentMovementGeneratorType())
                << ";selection=" << UnitName(selection)
                << ";selection_guid=" << (selection ? selection->GetObjectGuid().GetCounter() : 0)
                << ";selection_distance=" << (selection ? player->GetDistance(selection) : -1.0f)
                << ";selection_los=" << (selection && player->IsWithinLOSInMap(selection) ? 1 : 0)
                << ";victim=" << UnitName(victim)
                << ";current_spell=" << playerSpellId
                << ";spell_target=" << UnitName(playerSpellTarget)
                << ";observation=explicit_group_player";
            Log(ai, "player_snapshot", playerSummary.str());
        }
    }

    std::list<Unit*> units;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, sPlayerbotAIConfig.groupBotTraceSurroundingRadius);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(units, check);
    Cell::VisitAllObjects(bot, searcher, sPlayerbotAIConfig.groupBotTraceSurroundingRadius);
    units.sort([bot](Unit const* left, Unit const* right) { return bot->GetDistance(left) < bot->GetDistance(right); });

    uint32 count = 0;
    for (Unit* unit : units)
    {
        if (!unit || unit == bot) continue;
        if (count++ >= sPlayerbotAIConfig.groupBotTraceMaxNearbyUnits) break;
        uint32 spellId = 0;
        Unit* spellTarget = CurrentSpellTarget(unit, spellId);
        Unit* victim = unit->GetVictim();
        Player* player = unit->GetTypeId() == TYPEID_PLAYER ? static_cast<Player*>(unit) : nullptr;
        std::ostringstream nearby;
        nearby << "observer=" << Safe(bot->GetName()) << ";unit=" << UnitName(unit)
            << ";unit_guid=" << unit->GetObjectGuid().GetCounter()
            << ";unit_type=" << (player ? (player->GetPlayerbotAI() ? "playerbot" : "player") : "creature")
            << ";entry=" << unit->GetEntry() << ";distance=" << std::fixed << std::setprecision(2) << bot->GetDistance(unit)
            << ";health_pct=" << std::setprecision(1) << unit->GetHealthPercent()
            << ";alive=" << (unit->IsAlive() ? 1 : 0) << ";combat=" << (unit->IsInCombat() ? 1 : 0)
            << ";hostile=" << (sServerFacade.IsHostileTo(bot, unit) ? 1 : 0) << ";moving=" << (unit->IsMoving() ? 1 : 0)
            << ";los=" << (bot->IsWithinLOSInMap(unit) ? 1 : 0)
            << ";attackable=" << (bot->CanAttack(unit) ? 1 : 0)
            << ";melee_reachable=" << (bot->CanReachWithMeleeAttack(unit) ? 1 : 0)
            << ";motion=" << uint32(unit->GetMotionMaster()->GetCurrentMovementGeneratorType())
            << ";victim=" << UnitName(victim) << ";current_spell=" << spellId
            << ";spell_target=" << UnitName(spellTarget)
            // Server position and facing of the unit (boss direction for cone/tail reviews, 2026-10-23).
            << ";x=" << std::setprecision(1) << unit->GetPositionX() << ";y=" << unit->GetPositionY()
            << ";z=" << unit->GetPositionZ() << ";o=" << std::setprecision(2) << unit->GetOrientation()
            << ";observation=server_state";
        Log(ai, "nearby", nearby.str());
    }
}

std::string GroupBotTrace::StateName(BotState state)
{
    switch (state)
    {
        case BotState::BOT_STATE_COMBAT: return "combat";
        case BotState::BOT_STATE_NON_COMBAT: return "noncombat";
        case BotState::BOT_STATE_DEAD: return "dead";
        case BotState::BOT_STATE_REACTION: return "reaction";
        default: return "unknown";
    }
}
