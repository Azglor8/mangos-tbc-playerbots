
#include "playerbot/playerbot.h"
#include "DruidValues.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;

class TankWithoutLifebloomPredicate : public FindPlayerPredicate, public PlayerbotAIAware
{
public:
	explicit TankWithoutLifebloomPredicate(PlayerbotAI* ai) :
		FindPlayerPredicate(), PlayerbotAIAware(ai)  {}

	bool Check(Unit* unit) override
	{
		if (unit && unit->IsPlayer() && sServerFacade.IsAlive(unit) && ai->IsTank((Player*)unit))
		{
			return !ai->HasAura("lifebloom", unit, true, true, -1, false, 2000, 8);
		}

		return false;
	}

private:
	std::vector<std::string> auras;
};

Unit* PartyTankWithoutLifebloomValue::Calculate()
{
    // 2026-11-23 (Al'ar 07:42 pull: Lifebloom 10/min in phase 1, 2-4/min in phase 2 while tanks died):
    // the first tank in group order without a full stack was returned even when it was out of range
    // or not being hit, and the "lifebloom" trigger then rejected it, so no tank got Lifebloom.
    // Now: the tank under attack, in range and sight, with the lowest health; else the old pick.
    if (bot->GetMapId() == Serpentshrine::MAP_SERPENTSHRINE && ai->HasStrategy("morogrim", BotState::BOT_STATE_COMBAT))
    {
        auto const fight = Serpentshrine::GetMorogrimEncounter(ai);
        if (fight.tankHealer && fight.mainTank)
            return !ai->HasAura("lifebloom", fight.mainTank, true, true, -1, false, 2000, 8) ? fight.mainTank : nullptr;
    }
    Player* best = nullptr;
    bool bestExpiringStack = false;
    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* player = ref->getSource();
            if (!player || player == bot || !player->IsInWorld() || player->GetMap() != bot->GetMap() ||
                !sServerFacade.IsAlive(player) || !ai->IsTank(player) || player->getAttackers().empty())
                continue;
            if (!bot->IsWithinDistInMap(player, ai->GetRange("heal")) || !bot->IsWithinLOSInMap(player))
                continue;
            if (ai->HasAura("lifebloom", player, true, true, -1, false, 2000, 8))
                continue;
            // Keep a full stack from blooming while building a second tank's stack.
            bool const expiringStack = ai->HasAura("lifebloom", player, true, true, -1, false, 0, 8);
            if (!best || (expiringStack && !bestExpiringStack) ||
                (expiringStack == bestExpiringStack && player->GetHealthPercent() < best->GetHealthPercent()))
            {
                best = player;
                bestExpiringStack = expiringStack;
            }
        }
    }
    if (best)
        return best;
    TankWithoutLifebloomPredicate predicate(ai);
    return FindPartyMember(predicate);
}
