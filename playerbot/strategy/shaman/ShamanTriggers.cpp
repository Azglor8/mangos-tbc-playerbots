
#include "playerbot/playerbot.h"
#include "ShamanTriggers.h"
#include "ShamanActions.h"

using namespace ai;

bool ai::CanReplaceGroundingTotem(PlayerbotAI* ai)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    if (!context->GetValue<bool>("has totem", "grounding totem")->Get())
        return true;

    // Only a successful reactive placement owns permission to replace Grounding.
    if (!context->GetValue<bool>("manual bool", "grounding totem dropped")->Get())
        return false;

    uint64 casterGuid = 0;
    uint32 spellId = 0, creationTime = 0, slot = 0;
    std::istringstream record(context->GetValue<std::string>("manual string", "grounding protected cast")->Get());
    if (!(record >> casterGuid >> spellId >> creationTime >> slot) ||
        (slot != CURRENT_GENERIC_SPELL && slot != CURRENT_CHANNELED_SPELL))
        return false; // Manual/untracked Grounding retains its original protection.

    Unit* caster = ai->GetUnit(ObjectGuid(casterGuid));
    if (!caster || !sServerFacade.IsAlive(caster))
        return true;

    Spell* spell = caster->GetCurrentSpell(static_cast<CurrentSpellTypes>(slot));
    if (!spell || !spell->m_spellInfo || spell->m_spellInfo->Id != spellId ||
        spell->GetCreationTime() != creationTime)
        return true; // Interrupted, completed, or replaced by a different cast.

    return spell->getState() == SPELL_STATE_FINISHED ||
        spell->getState() == SPELL_STATE_TRAVELING;
}

std::list<std::string> ShamanWeaponTrigger::spells;

bool ShamanWeaponTrigger::IsActive()
{
    if (spells.empty())
    {
        spells.push_back("frostbrand weapon");
        spells.push_back("rockbiter weapon");
        spells.push_back("flametongue weapon");
        spells.push_back("earthliving weapon");
        spells.push_back("windfury weapon");
    }

    for (std::list<std::string>::iterator i = spells.begin(); i != spells.end(); ++i)
    {
        uint32 spellId = AI_VALUE2(uint32, "spell id", spell);
        if (!spellId)
            continue;

        if (AI_VALUE2(Item*, "item for spell", spellId))
            return true;
    }

    return false;
}

bool ShockTrigger::IsActive()
{
    return SpellTrigger::IsActive() && !ai->HasAnyAuraOf(GetTarget(), "frost shock", "earth shock", "flame shock", NULL) && !HasMaxDebuffs();
}

bool GroundingTotemTrigger::IsActive()
{
    // Grounding totem reactive defense only applies to shaman bots in dungeons or raids
    if (!bot->GetMap() || (!bot->GetMap()->IsDungeon() && !bot->GetMap()->IsRaid()))
        return false;

    // Must know Grounding Totem (level >= 30)
    uint32 spellId = AI_VALUE2(uint32, "spell id", "grounding totem");
    if (!spellId || !bot->HasSpell(spellId))
        return false;

    // Must be off cooldown
    if (!bot->IsSpellReady(spellId))
        return false;

    // Do not recast if Grounding Totem is already active
    if (AI_VALUE2(bool, "has totem", "grounding totem"))
        return false;

    // Must have enough mana
    SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
    if (!spellInfo || bot->GetPower(POWER_MANA) < (uint32)spellInfo->manaCost)
        return false;

    auto canMemberInterrupt = [this](Player* member, Unit* enemy) -> bool
    {
        if (!member || !sServerFacade.IsAlive(member))
            return false;

        // Incapacitated, stunned, charmed, or sleeping members cannot interrupt
        if (member->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL))
            return false;

        // The spell must be interruptible (not immune to silence / interrupts)
        if (!ai->IsInterruptableSpellCasting(enemy, "earth shock", true))
            return false;

        float dist = sServerFacade.GetDistance2d(member, enemy);

        // If member is a bot, query their own CanCastSpell directly
        if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
        {
            switch (member->getClass())
            {
                case CLASS_ROGUE:
                    return memberAi->CanCastSpell("kick", enemy, 0) || memberAi->CanCastSpell("gouge", enemy, 0);
                case CLASS_WARRIOR:
                    return memberAi->CanCastSpell("pummel", enemy, 0) || memberAi->CanCastSpell("shield bash", enemy, 0);
                case CLASS_MAGE:
                    return memberAi->CanCastSpell("counterspell", enemy, 0);
                case CLASS_PRIEST:
                    return memberAi->CanCastSpell("silence", enemy, 0);
                case CLASS_HUNTER:
                    return memberAi->CanCastSpell("silencing shot", enemy, 0) || memberAi->CanCastSpell("scatter shot", enemy, 0);
                case CLASS_SHAMAN:
                    return memberAi->CanCastSpell("earth shock", enemy, 0);
                case CLASS_PALADIN:
                    return memberAi->CanCastSpell("hammer of justice", enemy, 0);
                case CLASS_DRUID:
                    return memberAi->CanCastSpell("bash", enemy, 0) || memberAi->CanCastSpell("feral charge - bear", enemy, 0);
                case CLASS_WARLOCK:
                {
                    Pet* pet = member->GetPet();
                    if (pet && sServerFacade.IsAlive(pet) && pet->HasSpell(19647) && pet->IsSpellReady(19647) && sServerFacade.GetDistance2d(pet, enemy) <= 30.0f)
                        return true;
                    return false;
                }
                default:
                    return false;
            }
        }

        // For human player (memberAi == nullptr)
        auto hasReadySpell = [](Player* p, const std::vector<uint32>& spellIds) -> bool
        {
            for (uint32 id : spellIds)
            {
                if (p->HasSpell(id) && p->IsSpellReady(id))
                    return true;
            }
            return false;
        };

        switch (member->getClass())
        {
            case CLASS_ROGUE:
            {
                if (dist <= 5.0f && member->GetPower(POWER_ENERGY) >= 25 &&
                    (hasReadySpell(member, {1766, 1767, 1768, 1769, 38768}) || // Kick
                     (member->GetPower(POWER_ENERGY) >= 45 && hasReadySpell(member, {1776, 1777, 8629, 11285, 11286, 38764})))) // Gouge
                    return true;
                break;
            }
            case CLASS_WARRIOR:
            {
                if (dist <= 5.0f && member->GetPower(POWER_RAGE) >= 100 &&
                    (hasReadySpell(member, {6552, 6554}) || // Pummel
                     hasReadySpell(member, {72, 1671, 1672}))) // Shield Bash
                    return true;
                break;
            }
            case CLASS_MAGE:
            {
                if (dist <= 30.0f && hasReadySpell(member, {2139})) // Counterspell
                    return true;
                break;
            }
            case CLASS_PRIEST:
            {
                if (dist <= 30.0f && hasReadySpell(member, {15487})) // Silence
                    return true;
                break;
            }
            case CLASS_HUNTER:
            {
                if (dist <= 35.0f && (hasReadySpell(member, {34490}) || hasReadySpell(member, {19503}))) // Silencing Shot / Scatter Shot
                    return true;
                break;
            }
            case CLASS_SHAMAN:
            {
                if (dist <= 20.0f && hasReadySpell(member, {8042, 8044, 8045, 8046, 10412, 10413, 10414, 25454})) // Earth Shock
                    return true;
                break;
            }
            case CLASS_PALADIN:
            {
                if (dist <= 10.0f && hasReadySpell(member, {853, 5588, 5589, 10308})) // Hammer of Justice
                    return true;
                break;
            }
            case CLASS_DRUID:
            {
                if (dist <= 5.0f && hasReadySpell(member, {5211, 6798, 8983})) // Bash
                    return true;
                if (dist >= 8.0f && dist <= 25.0f && hasReadySpell(member, {16979})) // Feral Charge - Bear
                    return true;
                break;
            }
            case CLASS_WARLOCK:
            {
                Pet* pet = member->GetPet();
                if (pet && sServerFacade.IsAlive(pet) && pet->HasSpell(19647) && pet->IsSpellReady(19647) && sServerFacade.GetDistance2d(pet, enemy) <= 30.0f)
                    return true;
                break;
            }
            default:
                break;
        }

        return false;
    };

    auto checkHostileCasting = [this, &canMemberInterrupt](Unit* enemy) -> bool
    {
        if (!enemy || !sServerFacade.IsAlive(enemy))
            return false;

        if (!enemy->IsNonMeleeSpellCasted(true))
            return false;

        CurrentSpellTypes slot = CURRENT_GENERIC_SPELL;
        Spell* spell = enemy->GetCurrentSpell(slot);
        if (!spell)
        {
            slot = CURRENT_CHANNELED_SPELL;
            spell = enemy->GetCurrentSpell(slot);
        }

        if (!spell || !spell->m_spellInfo)
            return false;

        // Physical spells/abilities are not redirected to Grounding Totem
        if (GetSpellSchoolMask(spell->m_spellInfo) == SPELL_SCHOOL_MASK_NORMAL)
            return false;

        // Must be a harmful spell
        if (IsPositiveSpell(spell->m_spellInfo->Id) || IsPositiveAuraEffect(spell->m_spellInfo, EFFECT_INDEX_0))
            return false;

        // Find victim of the spell
        Unit* victim = spell->m_targets.getUnitTarget();
        if (!victim)
            victim = enemy->GetVictim();

        if (!victim)
            return false;

        // Victim must be bot or a party member
        if (victim != bot && !bot->IsInGroup(victim))
            return false;

        // Victim must be within Grounding Totem protection range (30 yards from bot)
        if (sServerFacade.GetDistance2d(bot, victim) > 30.0f)
            return false;

        // Evaluate if any other bot or player in the group is targeting this enemy
        bool isTargetedByGroupMember = false;
        bool memberHasInterrupt = false;

        Group* group = bot->GetGroup();
        if (group)
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || member == bot || !sServerFacade.IsAlive(member))
                    continue;

                bool isTargeting = (member->GetSelectionGuid() == enemy->GetObjectGuid());
                if (!isTargeting && member->GetPlayerbotAI())
                {
                    if (Value<Unit*>* targetVal = member->GetPlayerbotAI()->GetAiObjectContext()->GetValue<Unit*>("current target"))
                    {
                        if (targetVal->Get() == enemy)
                            isTargeting = true;
                    }
                }

                if (isTargeting)
                {
                    isTargetedByGroupMember = true;
                    if (canMemberInterrupt(member, enemy))
                    {
                        memberHasInterrupt = true;
                        break;
                    }
                }
            }
        }

        // If nobody in the group is targeting this casting mob, use Grounding Totem even if interrupts are ready in group!
        if (!isTargetedByGroupMember || !memberHasInterrupt)
        {
            // Creation time distinguishes consecutive casts of the same spell.
            std::ostringstream record;
            record << enemy->GetObjectGuid().GetRawValue() << ' ' << spell->m_spellInfo->Id
                << ' ' << spell->GetCreationTime() << ' ' << static_cast<uint32>(slot);
            SET_AI_VALUE2(std::string, "manual string", "grounding candidate cast", record.str());
            return true;
        }

        // Someone targeting this mob has an interrupt available -> do not drop Grounding Totem!
        return false;
    };

    Unit* currentTarget = AI_VALUE(Unit*, "current target");
    if (checkHostileCasting(currentTarget))
        return true;

    std::list<ObjectGuid> attackers = AI_VALUE(std::list<ObjectGuid>, "attackers");
    for (ObjectGuid guid : attackers)
    {
        if (currentTarget && guid == currentTarget->GetObjectGuid())
            continue;

        Unit* enemy = ai->GetUnit(guid);
        if (checkHostileCasting(enemy))
            return true;
    }

    return false;
}

bool WindfuryTotemAfterGroundingTrigger::IsActive()
{
    // A pending restoration survives combat ending while Grounding is still
    // active. The noncombat strategy runs only this recovery, not fresh setup.
    if (ai->HasStrategy("totem air grace", BotState::BOT_STATE_COMBAT))
    {
        if (AI_VALUE2(bool, "manual bool", "grounding totem dropped"))
            SET_AI_VALUE2(bool, "manual bool", "grounding totem dropped", false);
        return false;
    }

    // Must know Windfury Totem (or Grace of Air Totem)
    uint32 spellId = AI_VALUE2(uint32, "spell id", "windfury totem");
    if (!spellId || !bot->HasSpell(spellId))
    {
        spellId = AI_VALUE2(uint32, "spell id", "grace of air totem");
        if (!spellId || !bot->HasSpell(spellId))
        {
            if (AI_VALUE2(bool, "manual bool", "grounding totem dropped"))
                SET_AI_VALUE2(bool, "manual bool", "grounding totem dropped", false);
            return false;
        }
    }

    // If Windfury Totem (or Grace of Air) is already active, clear flag and return false
    const uint32 windfury = AI_VALUE2(uint32, "spell id", "windfury totem");
    if (AI_VALUE2(bool, "has totem", "windfury totem") ||
        ((!windfury || !bot->HasSpell(windfury)) && AI_VALUE2(bool, "has totem", "grace of air totem")))
    {
        if (AI_VALUE2(bool, "manual bool", "grounding totem dropped"))
            SET_AI_VALUE2(bool, "manual bool", "grounding totem dropped", false);
        return false;
    }

    // Restore after the intended cast ends, even if Grounding survives.
    if (!CanReplaceGroundingTotem(ai))
        return false;

    // A pending reactive placement can now restore its baseline air totem.
    if (AI_VALUE2(bool, "manual bool", "grounding totem dropped"))
    {
        // Must have enough mana to cast
        SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
        if (spellInfo && bot->GetPower(POWER_MANA) < (uint32)spellInfo->manaCost)
            return false;

        // The protected cast ended (or Grounding was consumed).
        return true;
    }

    return false;
}

bool WrathOfAirTotemAfterGroundingTrigger::IsActive()
{
    if (!bot->IsInCombat())
    {
        if (AI_VALUE2(bool, "manual bool", "grounding totem dropped"))
            SET_AI_VALUE2(bool, "manual bool", "grounding totem dropped", false);
        return false;
    }

    // Must know Wrath of Air Totem
    uint32 spellId = AI_VALUE2(uint32, "spell id", "wrath of air totem");
    if (!spellId || !bot->HasSpell(spellId))
    {
        if (AI_VALUE2(bool, "manual bool", "grounding totem dropped"))
            SET_AI_VALUE2(bool, "manual bool", "grounding totem dropped", false);
        return false;
    }

    // If Wrath of Air Totem is already active, clear flag and return false
    if (AI_VALUE2(bool, "has totem", "wrath of air totem"))
    {
        if (AI_VALUE2(bool, "manual bool", "grounding totem dropped"))
            SET_AI_VALUE2(bool, "manual bool", "grounding totem dropped", false);
        return false;
    }

    if (!CanReplaceGroundingTotem(ai))
        return false;

    // A pending reactive placement can now restore its baseline air totem.
    if (AI_VALUE2(bool, "manual bool", "grounding totem dropped"))
    {
        // Must have enough mana to cast
        SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
        if (spellInfo && bot->GetPower(POWER_MANA) < (uint32)spellInfo->manaCost)
            return false;

        // The protected cast ended (or Grounding was consumed).
        return true;
    }

    return false;
}
