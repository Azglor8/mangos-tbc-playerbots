#pragma once
#include "playerbot/strategy/Value.h"
#include "ChessPolicy.h"
#include <map>

namespace ai { namespace Karazhan
{
    struct ChessMoveClaim
    {
        ObjectGuid piece, square;
        uint32 until = 0;
    };
    struct ChessHealClaim
    {
        ObjectGuid piece, target;
        uint32 healthBefore = 0, until = 0;
    };
    struct ChessState
    {
        uint32 phase = 0, scanned = 0, reported = 0;
        bool entered = false;
        ChessPolicy::Board board;
        std::map<ObjectGuid, ObjectGuid> assignments;
        std::map<ObjectGuid, uint32> debugTimes;
        std::vector<ObjectGuid> parked;
        std::vector<ChessMoveClaim> moves;
        std::vector<ChessHealClaim> heals;
    };
    class ChessStateValue : public ManualSetValue<ChessState>
    {
    public:
        ChessStateValue(PlayerbotAI* ai) : ManualSetValue<ChessState>(ai, ChessState(), "chess state") {}
    };
    bool ChessOwnsUpdate(PlayerbotAI* ai);
    bool UpdateChess(PlayerbotAI* ai);
} }
