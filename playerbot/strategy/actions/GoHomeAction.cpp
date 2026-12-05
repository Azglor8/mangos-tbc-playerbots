#include "playerbot/playerbot.h"
#include "GoHomeAction.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/TravelMgr.h"

using namespace ai;

// Shattrath City (Terrace of Light), the neutral TBC hub on Outland map 530.
// The coordinates match the verified "n City" playerbot travel node so the
// destination is a known-good spawn point rather than an arbitrary guess.
static constexpr uint32 GH_SHATTRATH_MAP_ID = 530;
static constexpr float GH_SHATTRATH_X = -1859.87f;
static constexpr float GH_SHATTRATH_Y = 5420.07f;
static constexpr float GH_SHATTRATH_Z = -10.3805f;
static constexpr float GH_SHATTRATH_ORIENTATION = 0.0f;
static constexpr uint32 GH_SHATTRATH_MIN_LEVEL = 70;

bool GoHomeAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    if (!requester)
        return false;

    if (bot->GetLevel() < GH_SHATTRATH_MIN_LEVEL)
    {
        std::ostringstream out;
        out << "I need to be level " << GH_SHATTRATH_MIN_LEVEL << " before I can go home to Shattrath City.";
        ai->TellPlayerNoFacing(requester, out.str(), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        return false;
    }

    ai->TellPlayerNoFacing(requester, "Going home to Shattrath City.", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);

    // Drop any active travel goal before the jump so the travel engine does not
    // immediately try to walk the bot back out of Shattrath.
    TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");
    sTravelMgr.SetNullTravelTarget(travelTarget);
    travelTarget->SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
    travelTarget->SetExpireIn(1000);

    bot->TeleportTo(GH_SHATTRATH_MAP_ID, GH_SHATTRATH_X, GH_SHATTRATH_Y, GH_SHATTRATH_Z, GH_SHATTRATH_ORIENTATION);

    if (bot->isRealPlayer())
        bot->SendHeartBeat();

    bot->SaveToDB();

    sPlayerbotAIConfig.logEvent(ai, "GoHomeAction");
    return true;
}
