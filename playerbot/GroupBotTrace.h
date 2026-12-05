#pragma once

#include "playerbot/BotState.h"

class Player;
class PlayerbotAI;
class ChatHandler;
class Unit;
struct SpellEntry;

namespace ai
{
    class GroupBotTrace
    {
    public:
        static bool IsEnabledFor(PlayerbotAI* ai);
        static bool IsFullActionTrace(PlayerbotAI* ai);
        static bool IsReasonTrace(PlayerbotAI* ai);
        static void LogReason(PlayerbotAI* ai, std::string const& scope, char const* reason,
            Unit const* target = nullptr, std::string const& details = "");
        static bool HandleCommand(ChatHandler* handler, Player* target, char* args);
        // Runtime-toggleable damage-taken log for tracked bots. Toggled with the
        // ".botdamagelog on|off" command; AiPlayerbot.GroupBotDamageLog.Enabled
        // seeds the initial state. Bot selection follows GroupBotTrace; lines are
        // written to AiPlayerbot.GroupBotDamageLog.File with category=damage.
        static bool HandleDamageLogCommand(ChatHandler* handler, Player* target, char* args);
        // Called from Unit::DealDamage for every Player victim while the damage
        // log is active; the module decides whether the victim is a tracked bot.
        // Parameters are plain values so this header needs no core damage types.
        static void LogDamageTaken(Player* bot, Unit const* attacker, uint32 damage,
            bool crit, uint32 damageType, uint32 schoolMask, uint32 spellId,
            char const* spellName, uint32 healthBefore);
        // 2026-12-04 (Vashj 12:27 review): the damage log only had damage taken, so reviews counted
        // casts. Damage done by a traced bot or its real player (pets and totems count for their
        // owner) to a creature in a dungeon or raid, summed per dealer, target and second, is
        // written to the damage log as event=damage_dealt. Called from Unit::DealDamage.
        static void LogDamageDealt(Unit* dealer, Unit* victim, uint32 damage, bool crit, uint32 spellId,
            char const* spellName, uint32 healthBefore);
        // A creature died in a dungeon or raid that has a traced bot on the map: category=unit_death
        // with the killer and the spell (Vashj Surge 38044 kills the Enchanted Elemental itself).
        static void LogUnitDeath(Unit* dealer, Unit* victim, uint32 spellId, char const* spellName);
        // 2026-12-04: real effective healing, overhealing, spell mana cost, and healer mana %
        // in dungeons and raids (written to PlayerBotDamageLog.log as event=heal_done).
        static void LogHealDone(Unit* healer, Unit* victim, uint32 rawHeal, uint32 effectiveHeal,
            SpellEntry const* spellProto, bool crit, uint32 victimHealthBefore);
        // Writes damage_dealt sums older than a second (all = every pending sum).
        static void FlushDamageDealt(bool all = false);
        // The first traced bot on a map, for encounter-wide records (nullptr = none).
        static PlayerbotAI* TraceAIOnMap(Map* map);
        // Writes the current equipment of every PlayerBot in the owner's group.
        // This is intentionally independent of GroupBotTrace selection/configuration.
        static uint32 SaveEquipmentSlots(Player* owner, char const* reason);
        static void LogCommand(PlayerbotAI* ai, Player const& sender, uint32 chatType,
            std::string const& command, char const* result);
        static void LogPullCcDispatch(PlayerbotAI* ai, Player const* controller,
            Unit const* ccTarget, Player const* tank, char const* state);
        static void LogPullCcAttempt(PlayerbotAI* ai, Unit const* target,
            std::string const& spell, char const* result);
        // Records a CC decision gate only when its state changes. Callers supply
        // compact key/value details for target qualification, trigger, or priority.
        static void LogCcGate(PlayerbotAI* ai, std::string const& gate,
            std::string const& details);
        // One shared encounter snapshot per scan; no gate-state deduplication.
        static void LogEncounter(PlayerbotAI* ai, std::string const& details, std::string const& encounter = "netherspite");
        static void LogDecision(PlayerbotAI* ai, std::string const& action, float relevance,
            std::string const& eventSource, char const* result);
        static void LogStrategy(PlayerbotAI* ai, std::string const& strategy, char const* operation);
        static void LogPlayerSpellImpact(Player const* player, Unit const* target, uint32 spellId,
            uint32 missInfo, int32 damage);
        static void LogPlayerSlamOffhand(Player const* player, Unit const* target, uint32 spellId,
            char const* state);
        static void LogPlayerSlamOffhandHit(Player const* player, Unit const* target, uint32 spellId,
            uint32 crit, uint32 damage, uint32 absorb, uint32 blocked);
        static void LogPlayerMortalStrikeOffhand(Player const* player, Unit const* target, uint32 spellId,
            char const* state);
        static void LogPlayerMortalStrikeOffhandHit(Player const* player, Unit const* target, uint32 spellId,
            uint32 crit, uint32 damage, uint32 absorb, uint32 blocked);
        static void LogPlayerWhirlwindOffhand(Player const* player, Unit const* target, uint32 spellId,
            char const* state);
        static void LogPlayerWhirlwindOffhandHit(Player const* player, Unit const* target, uint32 spellId,
            uint32 crit, uint32 damage, uint32 absorb, uint32 blocked);
        static void RecordAiUpdate(PlayerbotAI* ai);
        static void RecordEngineTick(PlayerbotAI* ai, BotState state);
        static void UpdateSnapshot(PlayerbotAI* ai);

    private:
        static void Log(PlayerbotAI* ai, char const* category, std::string const& details);
        static void LogDamageFile(PlayerbotAI* ai, std::string const& details);
        static PlayerbotAI* GetTraceAIForRealPlayer(Player* player);
        static std::string StateName(BotState state);
    };
}
