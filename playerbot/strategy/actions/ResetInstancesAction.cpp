
#include "playerbot/playerbot.h"
#include "ResetInstancesAction.h"

using namespace ai;

bool ResetInstancesAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    WorldPacket packet(CMSG_RESET_INSTANCES, 0);
    bot->GetSession()->HandleResetInstancesOpcode(packet);

    ai->TellPlayer(requester, "Resetting all instances", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    return true;
}

bool ResetRaidsAction::Execute(Event& event)
{
    // 2026-12-01: a non-random bot is one of the player's own characters (an
    // alt played as a bot). Accepting a group invite runs this action, and it
    // used to delete that character's permanent raid locks too, so switching
    // characters wiped the real raid leader's Tempest Keep lockout. Random bots
    // keep the upstream behaviour; for alts only non-permanent binds are removed.
    const bool keepPermanentBinds = !sRandomPlayerbotMgr.IsRandomBot(bot);

#ifndef MANGOSBOT_ZERO
    for (uint8 i = 0; i < MAX_DIFFICULTY; ++i)
#endif
    {
#ifndef MANGOSBOT_ZERO
        Player::BoundInstancesMap& binds = bot->GetBoundInstances(Difficulty(i));
#else
        Player::BoundInstancesMap& binds = bot->GetBoundInstances();
#endif
        for (Player::BoundInstancesMap::iterator itr = binds.begin(); itr != binds.end();)
        {
            // Before:
            // if (itr->first != bot->GetMapId())
            // After:
            if (itr->first != bot->GetMapId() && !(keepPermanentBinds && itr->second.perm))
            {
#ifndef MANGOSBOT_ZERO
                bot->UnbindInstance(itr, Difficulty(i));
#else
                bot->UnbindInstance(itr);
#endif
            }
            else
            {
                ++itr;
            }
        }
    }

    return true;
}