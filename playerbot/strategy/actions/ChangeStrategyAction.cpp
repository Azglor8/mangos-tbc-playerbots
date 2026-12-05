
#include "playerbot/playerbot.h"
#include "ChangeStrategyAction.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/strategy/ItemVisitors.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "Server/DBCStores.h"

using namespace ai;

bool ChangeCombatStrategyAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();
    text = text.empty() ? getName() : text;

    ai->ChangeStrategy(text, BotState::BOT_STATE_COMBAT);

    if (!sPlayerbotAIConfig.bExplicitDbStoreSave)
    {
       if (event.getSource() == "co")
       {
          std::vector<std::string> splitted = split(text, ',');
          CharacterDatabase.BeginTransaction();
          for (std::vector<std::string>::iterator i = splitted.begin(); i != splitted.end(); i++)
          {
             const char* name = i->c_str();
             switch (name[0])
             {
             case '+':
             case '-':
             case '~':
                sPlayerbotDbStore.Save(ai);
                break;
             }
          }
          CharacterDatabase.CommitTransaction();
       }
    }

    if (text.find("?") != std::string::npos)
    {
        ai->PrintStrategies(requester, BotState::BOT_STATE_COMBAT);
    }
    
    return true;
}


namespace
{
    uint32 HydrossItemResistance(Item const* item, SpellSchools school)
    {
        if (!item || item->IsBroken()) return 0;
        ItemPrototype const* proto = item->GetProto();
        uint32 total = school == SPELL_SCHOOL_FROST ? proto->FrostRes : proto->NatureRes;
        auto const* suffix = item->GetItemRandomPropertyId() < 0 ?
            sItemRandomSuffixStore.LookupEntry(-item->GetItemRandomPropertyId()) : nullptr;
        for (uint32 slot = PERM_ENCHANTMENT_SLOT; slot < MAX_ENCHANTMENT_SLOT; ++slot)
        {
            if (slot == TEMP_ENCHANTMENT_SLOT) continue;
            uint32 const enchantId = item->GetEnchantmentId(EnchantmentSlot(slot));
            auto const* enchant = sSpellItemEnchantmentStore.LookupEntry(enchantId);
            if (!enchant || enchant->EnchantmentCondition) continue;
            for (uint8 i = 0; i < 3; ++i)
            {
                if (enchant->type[i] != ITEM_ENCHANTMENT_TYPE_RESISTANCE || enchant->spellid[i] != uint32(school))
                    continue;

                uint32 amount = enchant->amount[i];
                if (!amount && suffix)
                    for (uint8 j = 0; j < 3; ++j)
                        if (suffix->enchant_id[j] == enchantId)
                        {
                            amount = suffix->prefix[j] * item->GetItemSuffixFactor() / 10000;
                            break;
                        }
                total += amount;
            }
        }
        return total;
    }

    // The only items nc +hydross gear may put on; nothing else is swapped.
    struct HydrossPiece
    {
        uint32 entry;
        uint8 slot;
        uint8 alternate;
    };

    constexpr HydrossPiece HYDROSS_FROST_KIT[] =
    {
        {31371, EQUIPMENT_SLOT_HEAD, EQUIPMENT_SLOT_HEAD},          // Iceguard Helm
        {31369, EQUIPMENT_SLOT_CHEST, EQUIPMENT_SLOT_CHEST},        // Iceguard Breastplate
        {31370, EQUIPMENT_SLOT_LEGS, EQUIPMENT_SLOT_LEGS},          // Iceguard Leggings
        {24093, EQUIPMENT_SLOT_NECK, EQUIPMENT_SLOT_NECK},          // Pendant of Thawing
        {31398, EQUIPMENT_SLOT_FINGER1, EQUIPMENT_SLOT_FINGER2},    // The Frozen Eye
    };

    constexpr HydrossPiece HYDROSS_NATURE_KIT[] =
    {
        {31368, EQUIPMENT_SLOT_HEAD, EQUIPMENT_SLOT_HEAD},          // Wildguard Helm
        {31364, EQUIPMENT_SLOT_CHEST, EQUIPMENT_SLOT_CHEST},        // Wildguard Breastplate
        {31367, EQUIPMENT_SLOT_LEGS, EQUIPMENT_SLOT_LEGS},          // Wildguard Leggings
        {24095, EQUIPMENT_SLOT_NECK, EQUIPMENT_SLOT_NECK},          // Pendant of Withering
        {31399, EQUIPMENT_SLOT_FINGER1, EQUIPMENT_SLOT_FINGER2},    // The Natural Ward
    };

    constexpr uint32 HYDROSS_FLASK_AURA = 42735;    // Flask of Chromatic Wonder

    // Armor kit on a kit chest/legs, warding glyph on a kit helm. An existing enchant is kept.
    // The enchant stays on the kit piece, so it only counts while that piece is worn.
    void EnchantHydrossPiece(Player* bot, Item* item, uint8 slot, SpellSchools school)
    {
        bool const frost = school == SPELL_SCHOOL_FROST;
        uint32 enchant = 0;
        if (slot == EQUIPMENT_SLOT_HEAD)
            enchant = frost ? 3008 : 3005;      // Glyph of Frost / Nature Warding
        else if (slot == EQUIPMENT_SLOT_CHEST || slot == EQUIPMENT_SLOT_LEGS)
            enchant = frost ? 2987 : 2988;      // Frost / Nature Armor Kit

        if (!enchant || item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT) || !sSpellItemEnchantmentStore.LookupEntry(enchant))
            return;

        item->SetEnchantment(PERM_ENCHANTMENT_SLOT, enchant, 0, 0, bot->GetObjectGuid());
        bot->ApplyEnchantment(item, PERM_ENCHANTMENT_SLOT, true);
    }

    bool ChangeHydrossGear(PlayerbotAI* ai, Player* requester, std::string const& order)
    {
        Player* bot = ai->GetBot();
        if (!requester || !requester->isRealPlayer() ||
            (requester != ai->GetMaster() && (!bot->GetGroup() || bot->GetGroup() != requester->GetGroup())))
            return false;

        if (!bot->IsAlive() || bot->IsInCombat() || bot->InBattleGround() || bot->InArena() ||
            bot->IsBeingTeleported() || bot->GetTradeData())
        {
            ai->TellPlayer(requester, "Hydross gear can be changed while alive and out of combat, outside a battleground, arena or trade.");
            return true;
        }
        if (bot->m_arcaneLoadoutActive)
        {
            ai->TellPlayer(requester, "Use nc -arcane before changing the Hydross kit.");
            return true;
        }
        if (ai->GetAiObjectContext()->GetValue<time_t>("manual time", "firegear")->Get())
        {
            ai->TellPlayer(requester, "Use nc -firegear before changing the Hydross kit.");
            return true;
        }
        if (!bot->RestoreHydrossGear())
        {
            ai->TellPlayer(requester, "Could not restore all original Hydross items. Clear any cast or stun and retry, or relog to load the saved kit.");
            return true;
        }
        // Consumable buffs from this command share the unsaved-aura list with the Arcane kit
        // (never both active: this command is refused while nc +arcane is on).
        for (uint32 spell : bot->m_arcaneLoadoutAuras)
            bot->RemoveAurasDueToSpell(spell);
        bot->m_arcaneLoadoutAuras.clear();

        if (order == "-hydross gear")
        {
            ai->TellPlayer(requester, "Original equipment restored. Flask removed.");
            return true;
        }

        if (bot->getClass() != CLASS_WARRIOR && bot->getClass() != CLASS_PALADIN && bot->getClass() != CLASS_DRUID)
        {
            ai->TellPlayer(requester, "Hydross resistance gear is available for warrior, paladin and druid tanks.");
            return true;
        }

        SpellSchools const school = order == "+hydross gear frost" ? SPELL_SCHOOL_FROST : SPELL_SCHOOL_NATURE;
        std::string const schoolName = school == SPELL_SCHOOL_FROST ? "Frost" : "Nature";
        FindAllItemVisitor visitor;
        ai->InventoryIterateItems(&visitor, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);

        uint32 count = 0;
        std::string missing;
        for (HydrossPiece const& piece : school == SPELL_SCHOOL_FROST ? HYDROSS_FROST_KIT : HYDROSS_NATURE_KIT)
        {
            auto isWorn = [&](uint8 s) { Item* worn = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, s); return worn && worn->GetEntry() == piece.entry; };
            if (isWorn(piece.slot) || isWorn(piece.alternate))
            {
                if (isWorn(piece.slot))
                    EnchantHydrossPiece(bot, bot->GetItemByPos(INVENTORY_SLOT_BAG_0, piece.slot), piece.slot, school);
                continue;
            }

            auto equip = [&](Item* item)
            {
                return bot->EquipHydrossGear(piece.slot, item) ||
                    (piece.alternate != piece.slot && bot->EquipHydrossGear(piece.alternate, item));
            };

            ItemPrototype const* proto = sObjectMgr.GetItemPrototype(piece.entry);
            bool owned = false;
            bool equipped = false;
            for (Item* item : visitor.GetResult())
                if (item->GetEntry() == piece.entry && Player::IsInventoryPos(item->GetPos()))
                {
                    owned = true;
                    if (!item->IsBroken() && equip(item))
                    {
                        equipped = true;
                        break;
                    }
                }

            // No copy in the bags: create one there, unless the bot's class cannot wear it.
            if (!owned && proto && bot->CanUseItem(proto) == EQUIP_ERR_OK)
            {
                ItemPosCountVec dest;
                if (bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, piece.entry, 1) == EQUIP_ERR_OK)
                    if (Item* granted = bot->StoreNewItem(dest, piece.entry, true, Item::GenerateItemRandomPropertyId(piece.entry)))
                        equipped = equip(granted);
            }

            if (equipped)
            {
                ++count;
                Item* worn = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, piece.slot);
                if (worn && worn->GetEntry() == piece.entry)
                    EnchantHydrossPiece(bot, worn, piece.slot, school);
            }
            else if (proto)
                missing += (missing.empty() ? "" : ", ") + std::string(proto->Name1);
        }

        bool flasked = bot->HasAura(HYDROSS_FLASK_AURA);
        if (!flasked)
        {
            ai->AddAura(bot, HYDROSS_FLASK_AURA);
            flasked = bot->HasAura(HYDROSS_FLASK_AURA);
            if (flasked)
                bot->m_arcaneLoadoutAuras.push_back(HYDROSS_FLASK_AURA);
        }

        bot->SaveToDB(); // Save the pre-swap layout with any recent inventory changes.

        uint32 gearResistance = 0;
        for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
            gearResistance += HydrossItemResistance(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot), school);

        std::string message = schoolName + " resistance from gear: " + std::to_string(gearResistance) +
            ". Temporary pieces equipped: " + std::to_string(count) + ".";
        message += flasked ? " Flask of Chromatic Wonder active." : " Could not apply Flask of Chromatic Wonder.";
        if (!missing.empty())
            message += " Missing or cannot equip: " + missing + ".";
        ai->TellPlayer(requester, message);
        return true;
    }
}

bool ChangeNonCombatStrategyAction::IsHydrossGearCommand(std::string_view text)
{
    return text == "+hydross gear frost" || text == "+hydross gear nature" || text == "-hydross gear";
}

bool ChangeNonCombatStrategyAction::ApplyHydrossGear(PlayerbotAI* ai, Player* requester, std::string const& order)
{
    return ai && IsHydrossGearCommand(order) && ChangeHydrossGear(ai, requester, order);
}

namespace
{
    // nc +firegear state, per bot: "firegear" = time applied (0 = inactive),
    // "firegear combat" = first time the bot was seen in combat with the kit on.
    Value<time_t>* FireGearActiveValue(PlayerbotAI* ai)
    {
        return ai->GetAiObjectContext()->GetValue<time_t>("manual time", "firegear");
    }

    Value<time_t>* FireGearCombatValue(PlayerbotAI* ai)
    {
        return ai->GetAiObjectContext()->GetValue<time_t>("manual time", "firegear combat");
    }

    bool FireGearActive(PlayerbotAI* ai)
    {
        return FireGearActiveValue(ai)->Get() != 0;
    }

    // 2026-12-03: a fire gear warlock (the Leotheras demon tank) also takes the health consumables: Flask of
    // Fortification (22851, aura 28518: +500 health, +10 defense) and Fisherman's Feast (33052, Well Fed 33257:
    // +30 Stamina, +20 Spirit). One item is used from the bags; with AiPlayerbot.FireGear.AutoGrant a missing
    // item is supplied. The buff is applied directly (no 10 s eating channel), like the nc +hydross gear flask.
    constexpr uint32 FIREGEAR_FLASK_ITEM = 22851;
    constexpr uint32 FIREGEAR_FOOD_ITEM = 33052;

    bool ConsumeFireGearBuff(PlayerbotAI* ai, uint32 item, uint32 aura)
    {
        Player* bot = ai->GetBot();
        if (bot->HasAura(aura))
            return true;
        if (bot->HasItemCount(item, 1))
            bot->DestroyItemCount(item, 1, true);
        else if (!sPlayerbotAIConfig.fireGearAutoGrant)
            return false;
        ai->AddAura(bot, aura);
        return bot->HasAura(aura);
    }

    // Imp (Blood Pact stamina for the party) plus the two health consumables. Returns the summary for the reply.
    std::string PrepareFireGearWarlock(PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        if (!ai->HasStrategy("pet imp", BotState::BOT_STATE_NON_COMBAT))
            ai->ChangeStrategy("+pet imp", BotState::BOT_STATE_NON_COMBAT); // pet strategies are exclusive
        bool const flask = ConsumeFireGearBuff(ai, FIREGEAR_FLASK_ITEM, Serpentshrine::FIREGEAR_FLASK_AURA);
        bool const food = ConsumeFireGearBuff(ai, FIREGEAR_FOOD_ITEM, Serpentshrine::FIREGEAR_FOOD_AURA);
        Pet* pet = bot->GetPet();
        bool const imp = pet && pet->GetEntry() == 416;
        return std::string(imp ? " Imp out." : " Summoning the Imp.") +
            (flask ? " Flask of Fortification active." : " No Flask of Fortification.") +
            (food ? " Well Fed (+30 Stamina) active." : " No Fisherman's Feast.");
    }

    // Primary and alternate equipment slot for a kit item, by inventory type.
    bool FireGearSlots(ItemPrototype const* proto, uint8& slot, uint8& alternate)
    {
        switch (proto->InventoryType)
        {
            case INVTYPE_HEAD: slot = alternate = EQUIPMENT_SLOT_HEAD; return true;
            case INVTYPE_NECK: slot = alternate = EQUIPMENT_SLOT_NECK; return true;
            case INVTYPE_SHOULDERS: slot = alternate = EQUIPMENT_SLOT_SHOULDERS; return true;
            case INVTYPE_CHEST:
            case INVTYPE_ROBE: slot = alternate = EQUIPMENT_SLOT_CHEST; return true;
            case INVTYPE_WAIST: slot = alternate = EQUIPMENT_SLOT_WAIST; return true;
            case INVTYPE_LEGS: slot = alternate = EQUIPMENT_SLOT_LEGS; return true;
            case INVTYPE_FEET: slot = alternate = EQUIPMENT_SLOT_FEET; return true;
            case INVTYPE_WRISTS: slot = alternate = EQUIPMENT_SLOT_WRISTS; return true;
            case INVTYPE_HANDS: slot = alternate = EQUIPMENT_SLOT_HANDS; return true;
            case INVTYPE_FINGER: slot = EQUIPMENT_SLOT_FINGER1; alternate = EQUIPMENT_SLOT_FINGER2; return true;
            case INVTYPE_TRINKET: slot = EQUIPMENT_SLOT_TRINKET1; alternate = EQUIPMENT_SLOT_TRINKET2; return true;
            case INVTYPE_CLOAK: slot = alternate = EQUIPMENT_SLOT_BACK; return true;
            default: return false; // weapons/off-hands are not swapped by the checked swap
        }
    }

    bool ChangeFireGear(PlayerbotAI* ai, Player* requester, bool enable, bool allowInternal = false)
    {
        Player* bot = ai->GetBot();
        if (!allowInternal && (!requester || !requester->isRealPlayer() ||
            (requester != ai->GetMaster() && (!bot->GetGroup() || bot->GetGroup() != requester->GetGroup()))))
            return false;
        if (bot->getClass() != CLASS_WARLOCK)
        {
            if (enable && requester)
                ai->TellPlayer(requester, "Fire resistance gear (nc +firegear) is for warlocks.");
            return !allowInternal;
        }
        if (!bot->IsAlive() || bot->IsInCombat() || bot->InBattleGround() || bot->InArena() ||
            bot->IsBeingTeleported() || bot->GetTradeData())
        {
            if (requester)
                ai->TellPlayer(requester, "Change the fire gear while alive and out of combat, outside PvP and trade.");
            return !allowInternal;
        }
        if (bot->m_arcaneLoadoutActive)
        {
            if (requester)
                ai->TellPlayer(requester, "Use nc -arcane before nc +firegear.");
            return !allowInternal;
        }
        if (!enable && !FireGearActive(ai))
            return true;
        if (enable && allowInternal && FireGearActive(ai))
            return true;
        if (!bot->RestoreHydrossGear())
        {
            if (requester)
                ai->TellPlayer(requester, "Could not restore the original kit. Clear any cast or stun and retry.");
            return !allowInternal;
        }
        FireGearActiveValue(ai)->Reset();
        FireGearCombatValue(ai)->Reset();
        if (!enable)
        {
            bot->SaveToDB();
            if (requester)
                ai->TellPlayer(requester, "Fire gear removed. Original equipment restored.");
            return true;
        }

        auto const& cfg = sPlayerbotAIConfig;
        FindAllItemVisitor visitor;
        ai->InventoryIterateItems(&visitor, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);
        uint32 count = 0;
        for (uint32 entry : cfg.fireGearItems)
        {
            ItemPrototype const* proto = entry ? sObjectMgr.GetItemPrototype(entry) : nullptr;
            uint8 slot, alternate;
            if (!proto || !FireGearSlots(proto, slot, alternate))
            {
                if (entry)
                    ai->TellPlayer(requester, "Fire gear: item " + std::to_string(entry) + " is not an armor piece.");
                continue;
            }

            auto isWorn = [&](uint8 s) { Item* worn = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, s); return worn && worn->GetEntry() == entry; };
            if (isWorn(slot) || isWorn(alternate))
                continue;

            auto equip = [&](Item* item)
            {
                return bot->EquipHydrossGear(slot, item) ||
                    (alternate != slot && bot->EquipHydrossGear(alternate, item));
            };

            bool equipped = false;
            for (Item* item : visitor.GetResult())
                if (item->GetEntry() == entry && !item->IsBroken() && equip(item))
                {
                    equipped = true;
                    break;
                }

            if (!equipped && cfg.fireGearAutoGrant)
            {
                ItemPosCountVec dest;
                if (bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, entry, 1) == EQUIP_ERR_OK)
                    if (Item* granted = bot->StoreNewItem(dest, entry, true, Item::GenerateItemRandomPropertyId(entry)))
                        equipped = equip(granted);
            }

            if (equipped)
                ++count;
            else if (requester)
                ai->TellPlayer(requester, std::string("Fire gear: missing or cannot equip ") + proto->Name1 +" (" + std::to_string(entry) + ").");
        }

        std::string extras;
        if (count)
        {
            FireGearActiveValue(ai)->Set(time(nullptr));
            // Fire resistance warlocks drop Blessing of Salvation / Greater Blessing of Salvation (1038 / 25895).
            // Paladins are kept from re-casting it while the kit is on (PaladinActions DropLeotherasSalvation).
            bot->RemoveAurasDueToSpell(1038);
            bot->RemoveAurasDueToSpell(25895);
            extras = PrepareFireGearWarlock(ai); // 2026-12-03: Imp, Flask of Fortification, Fisherman's Feast
            bot->SaveToDB();
        }
        // Before 2026-12-03: the reply had no consumable / Imp summary.
        // if (requester)
        //     ai->TellPlayer(requester, "Fire gear on (" + std::to_string(count) + " pieces). Fire resistance: " +
        //         std::to_string(bot->GetResistance(SPELL_SCHOOL_FIRE)) + ". It comes off when combat ends, or with nc -firegear.");
        if (requester)
            ai->TellPlayer(requester, "Fire gear on (" + std::to_string(count) + " pieces). Fire resistance: " +
                std::to_string(bot->GetResistance(SPELL_SCHOOL_FIRE)) + "." + extras +
                " The gear comes off when combat ends, or with nc -firegear.");
        return allowInternal ? count > 0 : true;
    }
}

bool ChangeNonCombatStrategyAction::IsFireGearActive(PlayerbotAI* ai)
{
    return ai && FireGearActive(ai);
}

bool ChangeNonCombatStrategyAction::EnableFireGear(PlayerbotAI* ai, Player* requester)
{
    return ai && ChangeFireGear(ai, requester, true, true);
}

void ChangeNonCombatStrategyAction::UpdateFireGear(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (bot->getClass() != CLASS_WARLOCK)
        return;

    if (!FireGearActive(ai))
    {
        // Auto-equip fire gear on one warlock when the Leotheras Spellbinders are pulled
        // before this warlock enters combat.
        if (bot->IsAlive() && !bot->IsInCombat() &&
            Serpentshrine::LeotherasAddsPulling(ai))
        {
            Serpentshrine::EnsureLeotherasFireGear(bot, ai->GetMaster());
        }
        return;
    }

    Value<time_t>* fought = FireGearCombatValue(ai);
    if (bot->IsInCombat())
    {
        if (!fought->Get())
            fought->Set(time(nullptr));
        return;
    }

    // Revert only after the bot has actually fought with the kit on; wait for a
    // resurrection and for any cast to finish (a swap is refused during either).
    // Keep the kit on while the Leotheras encounter or group combat is still active
    // so brief phase-transition combat drops do not strip FR gear mid-fight.
    if (!fought->Get() || !bot->IsAlive() || bot->IsBeingTeleported() || bot->IsNonMeleeSpellCasted(false))
        return;
    if (ai->HasStrategy("leotheras", BotState::BOT_STATE_COMBAT) ||
        Serpentshrine::LeotherasFireGearHold(ai))
        return;
    if (bot->m_arcaneLoadoutActive || !bot->RestoreHydrossGear())
        return; // retried on the next update

    FireGearActiveValue(ai)->Reset();
    fought->Reset();
    bot->SaveToDB();
    if (Player* master = ai->GetMaster())
        ai->TellPlayer(master, "Combat over: fire gear removed, original equipment restored.");
}

namespace
{
    void PrepareArcaneCloak(Player* bot, PlayerbotAI* ai, Player* requester, Item* cloak, uint32 spellId)
    {
        if (!spellId) return;
        auto const* spell = sSpellTemplate.LookupEntry<SpellEntry>(spellId);
        if (!spell || !cloak->IsFitToSpellRequirements(spell))
        {
            ai->TellPlayer(requester, "Arcane kit: invalid cloak enchant spell.");
            return;
        }
        for (uint8 effect = 0; effect < MAX_EFFECT_INDEX; ++effect)
        {
            if (spell->Effect[effect] != SPELL_EFFECT_ENCHANT_ITEM) continue;
            uint32 const enchant = spell->EffectMiscValue[effect];
            if (!sSpellItemEnchantmentStore.LookupEntry(enchant)) break;
            uint32 const current = cloak->GetEnchantmentId(PERM_ENCHANTMENT_SLOT);
            if (current && current != enchant)
                ai->TellPlayer(requester, "Arcane kit: kept the existing cloak enchant.");
            else if (!current)
            {
                cloak->SetEnchantment(PERM_ENCHANTMENT_SLOT, enchant, 0, 0, bot->GetObjectGuid());
                bot->ApplyEnchantment(cloak, PERM_ENCHANTMENT_SLOT, true);
            }
            return;
        }
        ai->TellPlayer(requester, "Arcane kit: cloak enchant spell has no valid permanent enchant.");
    }

    bool ChangeArcaneGear(PlayerbotAI* ai, Player* requester, bool enable)
    {
        Player* bot = ai->GetBot();
        if (!requester || !requester->isRealPlayer() ||
            (requester != ai->GetMaster() && (!bot->GetGroup() || bot->GetGroup() != requester->GetGroup())))
            return false;
        if (!bot->IsAlive() || bot->IsInCombat() || bot->InBattleGround() || bot->InArena() ||
            bot->IsBeingTeleported() || bot->GetTradeData())
        {
            ai->TellPlayer(requester, "Change the Arcane kit while alive and out of combat, outside PvP and trade.");
            return true;
        }
        if (!enable && !bot->m_arcaneLoadoutActive) return true;
        if (ai->GetAiObjectContext()->GetValue<time_t>("manual time", "firegear")->Get())
        {
            ai->TellPlayer(requester, "Use nc -firegear before nc +arcane.");
            return true;
        }
        if (!bot->RestoreHydrossGear())
        {
            ai->TellPlayer(requester, "Could not restore the original kit. Clear any cast or stun and retry.");
            return true;
        }
        for (uint32 spell : bot->m_arcaneLoadoutAuras)
            bot->RemoveAurasDueToSpell(spell);
        bot->m_arcaneLoadoutAuras.clear();
        bot->m_arcaneLoadoutActive = enable;
        if (!enable)
        {
            ai->TellPlayer(requester, "Original equipment restored. Arcane kit buffs removed.");
            return true;
        }

        auto const& cfg = sPlayerbotAIConfig;
        struct Piece { uint32 entry; uint8 slot; uint8 alternate; };
        Piece const pieces[] = {
            {cfg.arcaneCloak, EQUIPMENT_SLOT_BACK, EQUIPMENT_SLOT_BACK},
            {cfg.arcaneNeck, EQUIPMENT_SLOT_NECK, EQUIPMENT_SLOT_NECK},
            {cfg.arcaneTrinket, EQUIPMENT_SLOT_TRINKET2, EQUIPMENT_SLOT_TRINKET1}
        };
        FindAllItemVisitor visitor;
        ai->InventoryIterateItems(&visitor, IterateItemsMask::ITERATE_ITEMS_IN_BAGS);
        for (Piece const& piece : pieces)
        {
            if (!piece.entry) continue;
            Item* equipped = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, piece.slot);
            if (!equipped || equipped->GetEntry() != piece.entry)
                equipped = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, piece.alternate);
            if (!equipped || equipped->GetEntry() != piece.entry)
            {
                equipped = nullptr;
                for (Item* item : visitor.GetResult())
                    if (item->GetEntry() == piece.entry && !item->IsBroken() &&
                        (bot->EquipHydrossGear(piece.slot, item) ||
                            (piece.alternate != piece.slot && bot->EquipHydrossGear(piece.alternate, item))))
                    {
                        equipped = item;
                        break;
                    }
            }
            if (!equipped && cfg.arcaneAutoGrant)
            {
                ItemPosCountVec vDest;
                if (bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, vDest, piece.entry, 1) == EQUIP_ERR_OK)
                {
                    if (Item* granted = bot->StoreNewItem(vDest, piece.entry, true, Item::GenerateItemRandomPropertyId(piece.entry)))
                    {
                        if (bot->EquipHydrossGear(piece.slot, granted) ||
                            (piece.alternate != piece.slot && bot->EquipHydrossGear(piece.alternate, granted)))
                            equipped = granted;
                    }
                }
            }
            if (!equipped)
                ai->TellPlayer(requester, "Arcane kit: missing or cannot equip item " + std::to_string(piece.entry) + ".");
            else if (piece.slot == EQUIPMENT_SLOT_BACK)
                PrepareArcaneCloak(bot, ai, requester, equipped, cfg.arcaneCloakEnchant);
        }

        uint32 const flask = PlayerbotAI::IsTank(bot) ? cfg.arcaneTankFlaskAura : cfg.arcaneFlaskAura;
        for (uint32 spell : {cfg.arcaneFoodAura, flask})
            if (spell && !bot->HasAura(spell))
            {
                ai->AddAura(bot, spell);
                if (bot->HasAura(spell))
                    bot->m_arcaneLoadoutAuras.push_back(spell);
                else
                    ai->TellPlayer(requester, "Arcane kit: could not apply aura " + std::to_string(spell) + ".");
            }
        bot->SaveToDB();
        ai->TellPlayer(requester, "Arcane kit applied. Arcane resistance: " +
            std::to_string(bot->GetResistance(SPELL_SCHOOL_ARCANE)) + ".");
        return true;
    }
}

bool ChangeNonCombatStrategyAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();
    if (text == "+arcane" || text == "-arcane")
        return ChangeArcaneGear(ai, requester, text == "+arcane");
    if (IsFireGearCommand(text))
        return ChangeFireGear(ai, requester, text == "+firegear");
    if (IsHydrossGearCommand(text))
        return ChangeHydrossGear(ai, requester, text);
    text = text.empty() ? getName() : text;

    ai->ChangeStrategy(text, BotState::BOT_STATE_NON_COMBAT);

    if (!sPlayerbotAIConfig.bExplicitDbStoreSave)
    {
       if (event.getSource() == "nc")
       {
          std::vector<std::string> splitted = split(text, ',');
          CharacterDatabase.BeginTransaction();
          for (std::vector<std::string>::iterator i = splitted.begin(); i != splitted.end(); i++)
          {
             const char* name = i->c_str();
             switch (name[0])
             {
             case '+':
             case '-':
             case '~':
                sPlayerbotDbStore.Save(ai);
                break;
             }
          }
          CharacterDatabase.CommitTransaction();
       }
    }

    if (text.find("?") != std::string::npos)
    {
        ai->PrintStrategies(requester, BotState::BOT_STATE_NON_COMBAT);
    }

    return true;
}

bool ChangeDeadStrategyAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();
    text = text.empty() ? getName() : text;

    ai->ChangeStrategy(text, BotState::BOT_STATE_DEAD);

    if (text.find("?") != std::string::npos)
    {
        ai->PrintStrategies(requester, BotState::BOT_STATE_DEAD);
    }

    return true;
}

bool ChangeReactionStrategyAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();
    text = text.empty() ? getName() : text;

    ai->ChangeStrategy(text, BotState::BOT_STATE_REACTION);

    if (text.find("?") != std::string::npos)
    {
        ai->PrintStrategies(requester, BotState::BOT_STATE_REACTION);
    }

    return true;
}

bool ChangeAllStrategyAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();
    std::string strategyName = text.empty() ? strategy : text;

    ai->ChangeStrategy(strategyName, BotState::BOT_STATE_ALL);

    if (!sPlayerbotAIConfig.bExplicitDbStoreSave)
    {
       if (event.getSource() == "nc" || event.getSource() == "co")
       {
          std::vector<std::string> splitted = split(text, ',');
          CharacterDatabase.BeginTransaction();
          for (std::vector<std::string>::iterator i = splitted.begin(); i != splitted.end(); i++)
          {
             const char* name = i->c_str();
             switch (name[0])
             {
             case '+':
             case '-':
             case '~':
             {
                sPlayerbotDbStore.Save(ai);
                break;
             }
             }
          }
          CharacterDatabase.CommitTransaction();
       }
    }

    if (text.find("?") != std::string::npos)
    {
        ai->PrintStrategies(requester, BotState::BOT_STATE_ALL);
    }

    return true;
}