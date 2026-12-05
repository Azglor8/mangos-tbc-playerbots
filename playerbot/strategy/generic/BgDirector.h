#pragma once

#include "BgPolicy.h"
#include <map>
#include <mutex>

class BattleGround;
class Player;
class Unit;
class PlayerbotAI;

namespace ai
{
    // Game-side battleground director (WSG / AB / AV / EotS). Pure rules live in
    // BgPolicy.h; this class gathers the live battleground state, runs one team
    // tick per AiPlayerbot.BgDirector.TickMs (lazily, from the first bot that asks),
    // and serves the published assignments to the bots' tactics and combat
    // triggers. Everything is a no-op unless AiPlayerbot.BgDirector.Enabled = 1,
    // the bot is in a battleground that is in progress, and it is not an arena.
    // Documentation: Server_Commands/BG_Director_Strategy.md.
    class BgDirector
    {
    public:
        static BgDirector& Get();

        struct Directed
        {
            BgPolicy::Assignment a;
            float x = 0.f, y = 0.f, z = 0.f;
            uint32_t mapId = 0;
            int anchorGroup = 0;
        };

        // The director owns this bot's objective (not FC, not roaming, not in the stock endgame).
        bool GetDirected(Player* bot, Directed& out);
        bool IsDirected(Player* bot);
        // First living melee/tank of the bot's squad or post (healers stay near it).
        Player* SquadAnchor(Player* bot);

        // Combat seams (all return null / false when the director is not active for this bot).
        static bool Active(PlayerbotAI* ai);
        static Unit* PickKillTarget(PlayerbotAI* ai);
        static Unit* PickPeelTarget(PlayerbotAI* ai);
        static Player* HealerFollowAnchor(PlayerbotAI* ai);
        // True while the director's kill pick is the bot's current victim (stock assist stands down).
        static bool OwnsVictim(PlayerbotAI* ai);
        static bool RetargetReady(PlayerbotAI* ai);
        static void NoteRetarget(PlayerbotAI* ai, Unit* target);

    private:
        struct Hint { uint32_t count = 0; uint32_t lastMs = 0; };
        struct Instance
        {
            BgPolicy::Kind kind = BgPolicy::Kind::None;
            uint32_t instanceId = 0;
            uint32_t lastElapsed = 0;
            uint32_t touchedMs = 0;
            BgPolicy::TeamState team[2];
            uint32_t lastTickMs[2] = {0, 0};
            std::map<uint64_t, Directed> published[2];
            std::map<int, uint64_t> anchors[2];                  // anchor group -> player guid (raw)
            std::map<uint64_t, Hint> hints[2];
        };

        Instance* Touch(BattleGround* bg, uint32_t nowMs);
        void TickTeam(BattleGround* bg, Instance& in, int teamIdx, uint32_t elapsedMs);
        void ReportKillPick(Player* bot, Unit* target);
        uint64_t TeamHint(Player* bot);
        Player* AnchorOf(Player* bot);

        std::mutex mutex;
        std::map<BattleGround*, Instance> instances;
        std::map<uint64_t, uint32_t> lastRetargetMs;              // bot guid -> last priority switch
    };
}

#define sBgDirector ai::BgDirector::Get()
