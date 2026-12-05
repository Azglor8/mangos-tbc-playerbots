
#include "playerbot/playerbot.h"
#include "UseTrinketAction.h"
#include "Entities/Item.h"
#include "Entities/ItemPrototype.h"
#include "Entities/Player.h"
#include "playerbot/strategy/generic/ArenaBrain.h"

using namespace ai;

bool UseTrinketAction::Execute(Event& event)
{
	Player* requester = event.getOwner();
	std::list<Item*> trinkets = AI_VALUE(std::list<Item*>, "trinkets on use");
	for (Item* item : trinkets)
	{
		const ItemPrototype* proto = item->GetProto();
		// The PvP trinket breaks crowd control; never spend it as a damage cooldown.
		if (ArenaBrain::IsPvpTrinket(proto))
			continue;
		if (proto->InventoryType == INVTYPE_TRINKET && item->IsEquipped())
		{
			if (bot->CanUseItem(item) == EQUIP_ERR_OK && !item->IsInTrade())
			{
				return UseItem(requester, item->GetEntry());
			}
		}
	}

    return false;
}

bool UseTrinketAction::isPossible()
{
	return !AI_VALUE(std::list<Item*>, "trinkets on use").empty();
}
