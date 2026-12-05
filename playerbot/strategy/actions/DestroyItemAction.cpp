
#include "playerbot/playerbot.h"
#include "DestroyItemAction.h"
#include "playerbot/strategy/values/ItemCountValue.h"
#include "playerbot/strategy/values/ItemUsageValue.h"
#include "playerbot/GroupBotTrace.h"

using namespace ai;

bool DestroyItemAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();
    ItemIds ids = chat->parseItems(text);

    for (ItemIds::iterator i =ids.begin(); i != ids.end(); i++)
    {
        FindItemByIdVisitor visitor(*i);
        DestroyItem(&visitor, requester);
    }

    return true;
}

void DestroyItemAction::DestroyItem(FindItemVisitor* visitor, Player* requester)
{
    ai->InventoryIterateItems(visitor, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);
    std::list<Item*> items = visitor->GetResult();
	for (std::list<Item*>::iterator i = items.begin(); i != items.end(); ++i)
    {
		Item* item = *i;
        std::ostringstream out; out << chat->formatItem(item) << " destroyed";
        bot->DestroyItem(item->GetBagSlot(),item->GetSlot(), true);
        ai->TellPlayer(requester, out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }
}

bool SmartDestroyItemAction::isUseful()
{
    if (!ai->HasCheat(BotCheatMask::item))
        return !ai->HasActivePlayerMaster();

    return bot->IsAlive() && !bot->IsInCombat() && !bot->GetTradeData() &&
        !bot->IsNonMeleeSpellCasted(false) && time(nullptr) >= nextCleanupCheck &&
        AI_VALUE(uint8, "bag space") >= 90;
}

bool SmartDestroyItemAction::ExecuteCheatCleanup(Player* requester)
{
    // Re-check safety here: loot actions can invoke this directly.
    if (!bot->IsAlive() || bot->IsInCombat() || bot->GetTradeData() ||
        bot->IsNonMeleeSpellCasted(false) || time(nullptr) < nextCleanupCheck)
        return false;

    struct Candidate
    {
        uint8 bag;
        uint8 slot;
        ObjectGuid guid;
        uint32 priority;
        uint32 quality;
    };
    std::vector<Candidate> candidates;
    uint32 shards = 0;
    const uint32 shardReserve = 10;

    auto isOrdinaryBagSlot = [this](Item* item)
    {
        const uint8 bagSlot = item->GetBagSlot();
        if (bagSlot == INVENTORY_SLOT_BAG_0)
            return item->GetSlot() >= INVENTORY_SLOT_ITEM_START &&
                item->GetSlot() < INVENTORY_SLOT_ITEM_END;
        if (bagSlot < INVENTORY_SLOT_BAG_START || bagSlot >= INVENTORY_SLOT_BAG_END)
            return false;
        Item* bag = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, bagSlot);
        return bag && bag->GetProto()->Class == ITEM_CLASS_CONTAINER &&
            bag->GetProto()->SubClass == ITEM_SUBCLASS_CONTAINER;
    };

    auto neededForActiveQuest = [](Player* player, uint32 entry)
    {
        if (!player)
            return false;
        if (ItemUsageValue::IsNeededForQuest(player, entry, true))
            return true;
        // The generic helper ignores COMPLETE quests. Their collected items
        // must still survive until the player turns the quest in.
        for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
        {
            const Quest* quest = sObjectMgr.GetQuestTemplate(player->GetQuestSlotQuestId(slot));
            if (!quest)
                continue;
            for (uint8 index = 0; index < 4; ++index)
            {
                if (quest->ReqItemCount[index] && quest->ReqItemId[index] == entry)
                    return true;
            }
        }
        return false;
    };
    // Fresh carried inventory; never mutate a cached list of Item pointers.
    for (Item* item : ai->GetInventoryItems())
    {
        if (!isOrdinaryBagSlot(item))
            continue;
        const ItemPrototype* proto = item->GetProto();
        if (proto->ItemId == 6265)
            shards += item->GetCount();

        if (proto->Quality >= ITEM_QUALITY_EPIC || item->IsInTrade() ||
            item->IsUsedInSpell() || item->HasFlag(ITEM_FIELD_FLAGS, ITEM_DYNFLAG_WRAPPED) ||
            ai->IsEquipmentItemAuthorized(item) || proto->Class == ITEM_CLASS_CONTAINER ||
            proto->Class == ITEM_CLASS_KEY || proto->Class == ITEM_CLASS_QUEST ||
            proto->StartQuest || proto->ItemId == 6948 || proto->ItemId == 40582 ||
            proto->IsConjuredConsumable())
            continue;

#ifndef MANGOSBOT_ZERO
        if (proto->TotemCategory) // Profession tools/rods, including TBC equivalents.
            continue;
#endif
        switch (proto->ItemId)
        {
            case 2901: case 5956: case 6219: case 6218: case 6339:
            case 11130: case 11145: case 16207: case 7005: case 4471: case 6256:
                continue; // Legacy profession tools.
        }
        if (proto->Class == ITEM_CLASS_WEAPON && proto->SubClass == ITEM_SUBCLASS_WEAPON_FISHING_POLE)
            continue;

        if (AI_VALUE2_EXISTS(ForceItemUsage, "force item usage", proto->ItemId,
            ForceItemUsage::FORCE_USAGE_NONE) != ForceItemUsage::FORCE_USAGE_NONE)
            continue;
        if (neededForActiveQuest(bot, proto->ItemId) ||
            neededForActiveQuest(GetMaster(), proto->ItemId))
            continue;

        // Soul shards are expendable above the reserve even when generic usage
        // classifies the entire item entry as KEEP. Never delete by entry ID.
        uint32 priority = 0;
        if (proto->ItemId != 6265)
        {
            const std::string qualifier = ItemQualifier(item).GetQualifier();
            RESET_AI_VALUE2(ItemUsage, "item usage", qualifier);
            const ItemUsage usage = AI_VALUE2(ItemUsage, "item usage", qualifier);
            switch (usage)
            {
                case ItemUsage::ITEM_USAGE_NONE:
                case ItemUsage::ITEM_USAGE_VENDOR:
                case ItemUsage::ITEM_USAGE_AH:
                case ItemUsage::ITEM_USAGE_BROKEN_AH:
                case ItemUsage::ITEM_USAGE_DISENCHANT:
                    priority = 1;
                    break;
                case ItemUsage::ITEM_USAGE_SKILL:
                    // Preserve unlearned recipes; cheat-supplied crafting materials
                    // can yield to the bot's emergency bag reserve.
                    if (proto->Class == ITEM_CLASS_RECIPE)
                        continue;
                    priority = 2;
                    break;
                default:
                    continue; // KEEP, USE, equipment, quest, ammo and guild tasks.
            }
        }
        candidates.push_back({item->GetBagSlot(), item->GetSlot(),
            item->GetObjectGuid(), priority, proto->Quality});
    }

    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b)
    {
        return a.priority != b.priority ? a.priority < b.priority : a.quality < b.quality;
    });

    const uint8 before = AI_VALUE(uint8, "bag space");
    uint32 destroyed = 0;
    for (const Candidate& candidate : candidates)
    {
        // Free a useful reserve, rather than deleting every eligible item.
        if (AI_VALUE(uint8, "bag space") < 80)
            break;
        Item* item = bot->GetItemByPos(candidate.bag, candidate.slot);
        if (!item || item->GetObjectGuid() != candidate.guid)
            continue;
        const uint32 entry = item->GetEntry();
        const uint32 count = item->GetCount();
        if (entry == 6265)
        {
            if (shards < shardReserve + count)
                continue;
            shards -= count;
        }

        bot->DestroyItem(candidate.bag, candidate.slot, true);
        ++destroyed;

        // Reset every instantiated item cache, including qualified lists that
        // could otherwise retain a pointer to the deleted item. Keep manual
        // force-usage settings and encounter state intact.
        for (const std::string& name : context->GetValues())
        {
            if (name == "bag space" || name.find("item count::") == 0 ||
                name.find("item usage::") == 0 || name.find("inventory items::") == 0 ||
                name.find("inventory item ids::") == 0 || name == "inventory items" ||
                name == "inventory item ids" || name.find("item for spell::") == 0 ||
                name == "item for spell" || name == "item count")
            {
                if (UntypedValue* value = context->GetUntypedValue(name))
                    value->Reset();
            }
        }
        GroupBotTrace::LogReason(ai, "inventory_cleanup", "deleted", nullptr,
            "item=" + std::to_string(entry) + ";count=" + std::to_string(count) +
            ";bag_space=" + std::to_string(AI_VALUE(uint8, "bag space")));
    }

    // Back off when everything remaining is protected; do not monopolize idle
    // decisions with an action that cannot create space.
    nextCleanupCheck = time(nullptr) + 30;
    if (destroyed)
    {
        std::ostringstream out;
        out << "Freed " << destroyed << " bag slots (" << uint32(before) << "% to "
            << uint32(AI_VALUE(uint8, "bag space")) << "% full).";
        ai->TellPlayer(requester, out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        return true;
    }
    return false;
}

bool SmartDestroyItemAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    RESET_AI_VALUE(uint8, "bag space");
    uint8 bagSpace = AI_VALUE(uint8, "bag space");

    if (bagSpace < 90)
        return false;

    if (ai->HasCheat(BotCheatMask::item))
        return ExecuteCheatCleanup(requester);

    bool onlyDestroyGray = false;

    if (ai->HasRealPlayerMaster() || ai->IsInRealGuild())
        onlyDestroyGray = true;

    if(sPlayerbotAIConfig.IsFreeAltBot(bot) && !ai->HasActivePlayerMaster())
        onlyDestroyGray = false;

    // only destroy grey items if with real player/guild
    if (onlyDestroyGray)
    {
        std::set<Item*> items;
        FindItemsToTradeByQualityVisitor visitor(ITEM_QUALITY_POOR, 5);
        ai->InventoryIterateItems(&visitor, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);
        items.insert(visitor.GetResult().begin(), visitor.GetResult().end());

        for (auto& item : items)
        {
            if (HAS_AI_VALUE2("force item usage", item->GetProto()->ItemId))
                continue;

            FindItemByIdVisitor visitor(item->GetProto()->ItemId);
            DestroyItem(&visitor, requester);

            bagSpace = AI_VALUE(uint8, "bag space");

            if (bagSpace < 90)
                return true;
        }

        return true;
    }

    std::vector<ItemUsage> bestToDestroy = { ItemUsage::ITEM_USAGE_NONE }; //First destroy anything useless.

    if (!AI_VALUE(bool, "can sell") && AI_VALUE(bool, "should get money")) //We need money so quest items are less important since they can't directly be sold.
    {
        bestToDestroy.push_back(ItemUsage::ITEM_USAGE_QUEST);
    }
    else //We don't need money so destroy the cheapest stuff.
    {
        bestToDestroy.push_back(ItemUsage::ITEM_USAGE_VENDOR);
        bestToDestroy.push_back(ItemUsage::ITEM_USAGE_BROKEN_AH);
        bestToDestroy.push_back(ItemUsage::ITEM_USAGE_AH);
    }

    //If we still need room 
    bestToDestroy.push_back(ItemUsage::ITEM_USAGE_SKILL); //Items that might help tradeskill are more important than above but still expendable.
    bestToDestroy.push_back(ItemUsage::ITEM_USAGE_USE); //These are more likely to be useful 'soon' but still expendable.

    for (auto& usage : bestToDestroy)
    {
        std::list<uint32> items = AI_VALUE2(std::list<uint32>, "inventory item ids", "usage " + std::to_string((uint8)usage));

        items.reverse();

        for (auto& item : items)
        {
            if (HAS_AI_VALUE2("force item usage", item))
                continue;

            FindItemByIdVisitor visitor(item);
            DestroyItem(&visitor, requester);

            bagSpace = AI_VALUE(uint8, "bag space");

            if(bagSpace < 90)
                return true;
        }
    }

    return false;
}

bool DestroyAllGrayItemsAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();

    bool hasDestroyedAnyItems = false;

    for (int i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
    {
        if (Bag* pBag = (Bag*)bot->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
        {
            for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
            {
                if (Item* pItem = pBag->GetItemByPos(j))
                {
                    if (const ItemPrototype* proto = pItem->GetProto())
                    {
                        if (proto->Quality == ITEM_QUALITY_POOR)
                        {
                            std::ostringstream out; out << ai->GetChatHelper()->formatItem(pItem->GetProto()) << " destroyed";
                            sLog.outDetail("%s via DestroyAllGrayItemsAction", out.str().c_str());
                            bot->DestroyItem(pItem->GetBagSlot(), pItem->GetSlot(), true);
                            ai->TellPlayer(requester, out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);

                            hasDestroyedAnyItems = true;
                        }
                    }
                }
            }
        }
    }

    for (int i = INVENTORY_SLOT_ITEM_START; i < INVENTORY_SLOT_ITEM_END; ++i)
    {
        if (Item* pItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
        {
            if (const ItemPrototype* proto = pItem->GetProto())
            {
                if (proto->Quality == ITEM_QUALITY_POOR)
                {
                    std::ostringstream out; out << ai->GetChatHelper()->formatItem(pItem->GetProto()) << " destroyed";
                    sLog.outDetail("%s via DestroyAllGrayItemsAction", out.str().c_str());
                    bot->DestroyItem(pItem->GetBagSlot(), pItem->GetSlot(), true);
                    ai->TellPlayer(requester, out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);

                    hasDestroyedAnyItems = true;
                }
            }
        }
    }

    return hasDestroyedAnyItems;
}