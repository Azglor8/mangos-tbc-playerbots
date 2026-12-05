#include "playerbot/playerbot.h"
#include "MurmurDungeonActions.h"
#include "playerbot/strategy/generic/MurmurDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;
using namespace ai::Murmur;

static bool GetRadialDestination(Player* bot, Unit* danger, float safeDistance, float& x, float& y)
{
    if (!danger || bot->GetMapId() != danger->GetMapId())
        return false;
    float dx = bot->GetPositionX() - danger->GetPositionX();
    float dy = bot->GetPositionY() - danger->GetPositionY();
    float length = sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
        return false;
    x = danger->GetPositionX() + dx / length * safeDistance;
    y = danger->GetPositionY() + dy / length * safeDistance;
    return true;
}

bool MurmurEscapeSonicBoomAction::Execute(Event&)
{
    Unit* murmur = FindBoss(ai);
    if (!IsCastingSonicBoom(murmur) || sServerFacade.GetDistance2d(bot, murmur) >= SONIC_BOOM_DANGER_DISTANCE)
        return false;
    float x, y;
    if (!GetRadialDestination(bot, murmur, SONIC_BOOM_SAFE_DISTANCE, x, y))
    {
        sLog.outString("[MurmurAI] bot=%s mechanic=sonic_boom result=no_escape_vector", bot->GetName());
        return false;
    }
    ai->InterruptSpell(true);
    bool moved = MoveTo(bot->GetMapId(), x, y, bot->GetPositionZ(), false, false, false, true);
    sLog.outString("[MurmurAI] bot=%s mechanic=sonic_boom distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), sServerFacade.GetDistance2d(bot, murmur), x, y, bot->GetPositionZ(), moved ? 1u : 0u);
    return moved;
}

bool MurmurSpreadFromTouchAction::Execute(Event&)
{
    Player* carrier = FindTouchCarrier(bot);
    if (!carrier || carrier == bot ||
        sServerFacade.GetDistance2d(bot, carrier) >= TOUCH_SPREAD_DISTANCE)
        return false;
    float x, y;
    // A destination beyond TOUCH_SPREAD_DISTANCE (21.0f) provides the required
    // 25-yard local spread (clearing the 20-yard Shockwave explosion). Once there,
    // the trigger becomes inactive, so the bot does not drift indefinitely.
    if (!GetRadialDestination(bot, carrier, TOUCH_SPREAD_DISTANCE + 4.0f, x, y))
        return false;
    ai->InterruptSpell(true);
    bool moved = MoveTo(bot->GetMapId(), x, y, bot->GetPositionZ(), false, false, false, true);
    sLog.outString("[MurmurAI] bot=%s mechanic=murmurs_touch carrier=%s distance=%.2f move=%u",
        bot->GetName(), carrier->GetName(), sServerFacade.GetDistance2d(bot, carrier), moved ? 1u : 0u);
    return moved;
}
