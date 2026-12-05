#pragma once

class ChatHandler;

// `.arenaroster` — rated arena with your own party bots. TBC port of the partner half of
// AzerothCore's mod-arena-roster (lathcf/azerothcore-playerbots-docker-automated). The
// party is the roster here (CMaNGOS PlayerBots has no addclass pool), so:
//   .arenaroster go <2v2|3v3|5v5>   create/fill your arena team with the bots in your party
//                                   (no charter, works across the cross-faction display issue)
//   .arenaroster sync [rating]      level 70 + arena talents (+ rating-scaled PvP gear for
//                                   random bots) for every bot in your party
//   .arenaroster spec <bot> <spec>  choose a party bot's PvP talent tree and apply it
//   .arenaroster status             your teams and your party bots' specs
// Design: Server_Commands/Arena_PvP_Strategy.md, "Your own arena team".
namespace ai { namespace ArenaRoster
{
    bool HandleCommand(ChatHandler* handler, char* args);
}}
