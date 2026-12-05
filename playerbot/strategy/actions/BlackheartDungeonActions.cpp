#include "playerbot/playerbot.h"
#include "BlackheartDungeonActions.h"
#include "playerbot/strategy/generic/BlackheartDungeonHelpers.h"
#include "EquipAction.h"
#include "UnequipAction.h"

using namespace ai;
using namespace ai::Blackheart;

bool BlackheartUnequipWeaponsAction::Execute(Event&)
{
    Player* bot = ai->GetBot();

    uint8 const slots[] = { EQUIPMENT_SLOT_MAINHAND, EQUIPMENT_SLOT_OFFHAND };
    bool any = false;
    for (uint8 slot : slots)
    {
        if (Item* weapon = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
        {
            // Record before removal: the item moves into a bag and the charm
            // can take over the bot at any moment after this point.
            StoreRemovedWeapon(bot, slot, weapon->GetObjectGuid());
            UnequipAction::UnequipItem(ai, nullptr, weapon, true);
            any = true;
        }
    }

    sLog.outString("[BlackheartAI] bot=%s mechanic=incite_chaos result=%s",
        bot->GetName(), any ? "weapons_removed" : "nothing_to_remove");
    return any;
}

bool BlackheartReequipWeaponsAction::Execute(Event&)
{
    Player* bot = ai->GetBot();

    uint8 const slots[] = { EQUIPMENT_SLOT_MAINHAND, EQUIPMENT_SLOT_OFFHAND };
    bool any = false;
    for (uint8 slot : slots)
    {
        ObjectGuid guid;
        if (!PeekRemovedWeapon(bot, slot, guid))
            continue;

        // The item must still belong to this bot and sit in its inventory;
        // anything else (traded away, deleted, sold) is skipped and dropped
        // from the store.
        Item* weapon = bot->GetItemByGuid(guid);
        if (!weapon || !weapon->IsInBag())
        {
            EraseRemovedWeapon(bot, slot);
            sLog.outString("[BlackheartAI] bot=%s mechanic=incite_chaos_end slot=%u result=%s",
                bot->GetName(), slot, weapon ? "already_equipped" : "item_missing");
            continue;
        }

        EquipAction::EquipItem(ai, nullptr, weapon, true);
        if (weapon->IsEquipped())
        {
            EraseRemovedWeapon(bot, slot);
            any = true;
            sLog.outString("[BlackheartAI] bot=%s mechanic=incite_chaos_end slot=%u result=reequipped",
                bot->GetName(), slot);
        }
        else
        {
            // Keep in store so BlackheartInciteChaosOverTrigger retries once
            // any transient block (e.g. stun/cast) clears.
            sLog.outString("[BlackheartAI] bot=%s mechanic=incite_chaos_end slot=%u result=equip_failed_will_retry",
                bot->GetName(), slot);
        }
    }

    return any;
}
