#pragma once
#include "ArenaPolicy.h"
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

// Arena template teams: when a real player queues for 2v2/3v3/5v5 (rated or
// skirmish), assemble an opponent team from a configured TBC composition
// (AiPlayerbot.ArenaTemplate.*), out of the whole random-bot pool, and add it
// straight to the core arena queue. Ticked from the world thread
// (RandomPlayerbotMgr::UpdateAIInternal). Design:
// Server_Commands/Arena_PvP_Strategy.md section 4.
class BattleGround;
class Unit;

namespace ai
{
    class ArenaTemplateMgr
    {
    public:
        static ArenaTemplateMgr& instance()
        {
            static ArenaTemplateMgr mgr;
            return mgr;
        }

        struct QueueSnapshot
        {
            uint64_t human = 0;
            uint32_t queueTypeId = 0;
            uint32_t arenaType = 0;
            uint32_t bracketId = 0;
            bool rated = false;
            bool invited = false;
            uint32_t arenaTeamId = 0;
            uint32_t rating = 0;
            uint32_t groupSize = 0;
            uint32_t team = 0;
        };

        // Called once before ObjectMgr loads arena teams, even when bots are disabled.
        void CleanupTemporaryTeams();
        // Called on the map thread: native outgoing-only auras, no request state access.
        static void ApplyCompositionBuffs(BattleGround* bg);
        static void ClearCompositionBuffs(Unit* unit);
        static void SyncPetCompositionBuff(Unit* pet);
        void Update();                                       // world thread
        void OnQueueSnapshot(QueueSnapshot const& s);        // world thread (posted from the BG queue thread)
        // Thread-safe queries for the legacy captain fill (map threads).
        bool HandlesQueue(uint32_t queueTypeId) const;
        bool IsReserved(uint32_t botGuidLow) const;

    private:
        enum class State : uint8_t { Selecting, LoggingIn, Preparing, Queued, InArena, Finished, Failed };
        struct Slot
        {
            ArenaPolicy::SlotSpec spec;
            uint32_t guid = 0;
            bool loginRequested = false;
            bool prepared = false;
            bool temporary = false;                           // created for this request, deleted in Finish
        };
        struct Request
        {
            uint32_t id = 0;
            uint64_t key = 0;
            QueueSnapshot queue;
            uint32_t humanRating = 1500;
            uint32_t teamRating = 1500;
            State state = State::Selecting;
            uint32_t stateSince = 0, lastSeen = 0, created = 0;
            int templateIndex = -1;
            std::vector<int> triedTemplates;
            uint32_t botTeam = 0;
            std::vector<Slot> slots;
            uint32_t groupId = 0, arenaTeamId = 0, arenaInstance = 0;
            uint32_t leftArenaAt = 0;
            uint32_t inviteSeenAt = 0, lastPortAttempt = 0;   // forced invite acceptance (2026-10-19)
            std::string result;
        };
        struct BotRecord { uint32_t guid = 0, race = 0, cls = 0, level = 0; };

        void Census();
        void Step(Request& r);
        bool Select(Request& r);
        bool LoginStep(Request& r);
        bool PrepareStep(Request& r);
        bool QueueTeam(Request& r);
        void TrackQueued(Request& r);
        void TrackArena(Request& r);
        void Finish(Request& r, State state, std::string const& result);
        void LeaveQueue(Request& r);
        void PortInvited(Request& r);
        void RefreshCache(bool force);
        bool HumanStillQueued(Request const& r) const;
        void SetState(Request& r, State s, std::string const& note = "");
        void Report(Request const& r, std::string const& details) const;
        static char const* StateName(State s);

        // Temporary opponent bots (AiPlayerbot.ArenaTemplate.TemporaryBots): create a throwaway
        // level-70 character per slot when the team is selected, delete it after the match.
        // Created through PlayerbotHolder::CreateBot(... temporary=1), so a crash before the
        // delete is cleaned up by RandomPlayerbotFactory::CreateRandomBots on the next boot.
        bool CreateTemporaryBot(ArenaPolicy::SlotSpec const& spec, uint32_t team, uint32_t& guid);
        void DeleteTemporaryBots();                              // world thread, from Update

        std::vector<Request> requests;
        std::map<uint32_t, uint32_t> pendingDeletes;             // temporary bot guid -> time queued
        bool temporaryTeamsReady = false;
        std::map<uint64_t, uint32_t> firstSeen;                  // queue key -> first time a human was seen
        std::map<uint32_t, uint32_t> failedQueues;               // queueTypeId -> time a request failed
        std::vector<BotRecord> cache;
        std::map<uint32_t, std::set<uint32_t>> arenaMembership;  // guid -> arena team types
        uint32_t cacheTime = 0, lastUpdate = 0, lastCensus = 0, nextId = 1;

        mutable std::mutex guard;                                // protects the two sets below
        std::set<uint32_t> reserved;                             // bot guid lows
        std::map<uint32_t, uint32_t> handledQueues;              // queueTypeId -> last touch
    };
}

#define sArenaTemplateMgr ai::ArenaTemplateMgr::instance()
