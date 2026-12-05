
#include "playerbot/playerbot.h"
#include "PaladinActions.h"
#include "playerbot/strategy/generic/CcAoeSafety.h"
#include "playerbot/strategy/generic/KarazhanDungeonHelpers.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "playerbot/strategy/actions/ChangeStrategyAction.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Groups/Group.h"

using namespace ai;

namespace
{
    std::string ExpiringBlessing(PlayerbotAI* ai, Unit* target, std::vector<std::string> const& blessings)
    {
        if (!ai->GetBot()->GetMap()->IsDungeon()) return {};
        for (std::string const& blessing : blessings)
        {
            if (ai->HasMyAura(blessing, target) && !ai->HasFreshBuff(blessing, target, true))
                return blessing;
            std::string const greater = "greater " + blessing;
            if (ai->HasMyAura(greater, target) && !ai->HasFreshBuff(greater, target, true))
                return greater;
        }
        return {};
    }
}

bool CastConsecrationAction::HasSafeTargets(uint32 minimum)
{
    // Keep the encounter's split-target and mounted threat hold authoritative.
    if (Karazhan::GetAttumenEncounter(ai).active)
        return false;

    CrowdControlAoeSafetyMultiplier safety(ai);
    if (safety.GetValue(this) == 0.0f)
        return false;

    // Fresh caster-footprint scan: selecting a distant rescue target must not
    // hide the pack already gathered at the paladin's feet. Arrival within
    // eight yards is the cue; waiting for every mob to stop can starve casts.
    std::list<Unit*> targets;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, 8.0f);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(targets, check);
    Cell::VisitAllObjects(bot, searcher, 8.0f);
    uint32 count = 0;
    for (Unit* unit : targets)
    {
        if (IsGroupEngagedAoeTarget(ai, unit) &&
            unit->GetDistance(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()) <= 8.0f &&
            bot->IsWithinLOSInMap(unit) && ++count >= minimum)
            return true;
    }
    return false;
}

bool CastConsecrationAction::isUseful()
{
    return HasSafeTargets(1) && CastSpellAction::isUseful();
}

bool CastConsecrationAction::isPossible()
{
    return HasSafeTargets(1) && CastSpellAction::isPossible();
}

bool CastConsecrationAction::Execute(Event& event)
{
    // Recheck CC and the footprint after selection, immediately before casting.
    return HasSafeTargets(1) && CastSpellAction::Execute(event);
}

bool CastHolyShieldAction::isUseful()
{
    if (!CastBuffSpellAction::isUseful())
        return false;

    Unit* target = AI_VALUE(Unit*, "current target");
    if (target && target->IsAlive() && bot->CanAttack(target) &&
        sServerFacade.GetDistance2d(bot, target) <= 15.0f)
        return true;

    for (ObjectGuid const& guid : AI_VALUE(std::list<ObjectGuid>, "attackers"))
    {
        Unit* attacker = ai->GetUnit(guid);
        if (!attacker || !attacker->IsAlive() || !bot->CanAttack(attacker))
            continue;
        float const dist = sServerFacade.GetDistance2d(bot, attacker);
        if (dist <= 15.0f || (attacker->GetVictim() == bot && dist <= 20.0f))
            return true;
    }

    return false;
}

bool CastPaladinAuraAction::Execute(Event& event)
{
    std::vector<std::string> altAuras;
    std::vector<std::string> haveAuras;
    altAuras.push_back("devotion aura");
    altAuras.push_back("retribution aura");
    altAuras.push_back("concentration aura");
    altAuras.push_back("sanctity aura");
    altAuras.push_back("shadow resistance aura");
    altAuras.push_back("fire resistance aura");
    altAuras.push_back("frost resistance aura");
    altAuras.push_back("crusader aura");

    for (auto aura : altAuras)
    {
        if (AI_VALUE2(uint32, "spell id", aura))
            haveAuras.push_back(aura);
    }

    if (haveAuras.empty())
    {
        return false;
    }

    for (auto aura : haveAuras)
    {
        if (!ai->HasAura(aura, bot))
        {
            uint32 spellDuration = sPlayerbotAIConfig.globalCoolDown;
            bool executed = ai->CastSpell(aura, bot, nullptr, false);
            if (executed)
            {
                SetDuration(1.0f);
            }

            return executed;
        }
    }

    return false;
}

Unit* CastBlessingAction::GetTarget()
{
    return bot;
}

bool CastBlessingAction::isPossible()
{
    Unit* target = GetTarget();
    if (target)
    {
        std::string blessing = GetBlessingForTarget(target);
        if (!blessing.empty())
        {
            SetSpellName(blessing);
            return CastSpellAction::isPossible();
        }
    }

    return false;
}

std::string CastBlessingAction::GetBlessingForTarget(Unit* target)
{
    std::string chosenBlessing = "";
    if (target)
    {
        std::vector<std::string> possibleBlessings = GetPossibleBlessingsForTarget(target);
        std::string const refresh = ExpiringBlessing(ai, target, possibleBlessings);
        for (const std::string& blessing : possibleBlessings)
        {
            // 6 Nov 2026: no threat in PvP; Salvation only costs the player a real blessing (arena/BG).
            if (blessing == "blessing of salvation" && bot->InBattleGround())
                continue;
            const std::string greaterBlessing = "greater " + blessing;
            std::string const& requested = greater ? greaterBlessing : blessing;
            // Refresh the blessing this paladin already assigned to the target.
            if (!refresh.empty() ? refresh == requested :
                !ai->HasAura(blessing, target) && !ai->HasAura(greaterBlessing, target))
            {
                if ((greater && ai->CanCastSpell(greaterBlessing, target, 0, nullptr, true)) ||
                    (!greater && ai->CanCastSpell(blessing, target, 0, nullptr, true)))
                {
                    chosenBlessing = greater ? greaterBlessing : blessing;
                    break;
                }
            }
        }
    }

    return chosenBlessing;
}

namespace
{
    // 2026-11-29 (Leotheras seventh pass): no Salvation on warlocks while a Fire Resistance warlock tanks
    // Demon form (Greater Blessings cover the whole class).
    // 2026-12-03: a warlock with the nc +firegear kit on never receives Salvation (any fight), because the kit
    // command removes it and the paladin would otherwise re-cast it on the next buff tick.
    void DropLeotherasSalvation(Player* caster, Unit* target, std::vector<std::string>& blessings)
    {
        if (!target || !target->IsPlayer()) return;
        Player* player = static_cast<Player*>(target);
        bool const fireGear = player->getClass() == CLASS_WARLOCK && player->GetPlayerbotAI() &&
            ChangeNonCombatStrategyAction::IsFireGearActive(player->GetPlayerbotAI());
        if (!fireGear && !ai::Serpentshrine::LeotherasNoSalvation(caster, player)) return;
        blessings.erase(std::remove(blessings.begin(), blessings.end(), std::string("blessing of salvation")), blessings.end());
    }
}

std::vector<std::string> CastPveBlessingAction::GetPossibleBlessingsForTarget(Unit* target) const
{
    std::vector<std::string> blessings;
    if (target && target->IsPlayer())
    {
        Player* player = (Player*)target;
        if (GruulsLair::MaulgarMageBuffOverride(player))
            return { "blessing of kings", "blessing of wisdom", "blessing of light", "blessing of sanctuary" };
        if (ai->IsTank(player))
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of sanctuary", "blessing of kings", "blessing of wisdom", "blessing of light", "blessing of might"  };
            }
            else
            {
                blessings = { "blessing of kings", "blessing of might", "blessing of sanctuary", "blessing of light", "blessing of wisdom" };
            }
        }
        else if (ai->IsHeal(player))
        {
            blessings = { "blessing of wisdom", "blessing of kings", "blessing of light", "blessing of sanctuary", "blessing of might" };
        }
        else
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of wisdom", "blessing of might", "blessing of kings", "blessing of light", "blessing of sanctuary" };
            }
            else
            {
                blessings = { "blessing of salvation", "blessing of might", "blessing of kings", "blessing of light", "blessing of wisdom", "blessing of sanctuary" };
            }
        }
    }

    DropLeotherasSalvation(bot, target, blessings);
    return blessings;
}

std::vector<std::string> CastPvpBlessingAction::GetPossibleBlessingsForTarget(Unit* target) const
{
    std::vector<std::string> blessings;
    if (target && target->IsPlayer())
    {
        Player* player = (Player*)target;
        if (ai->IsTank(player))
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of wisdom", "blessing of kings", "blessing of might", "blessing of sanctuary", "blessing of light" };
            }
            else
            {
                blessings = { "blessing of kings", "blessing of might", "blessing of sanctuary", "blessing of light", "blessing of wisdom" };
            }
        }
        else if (ai->IsHeal(player))
        {
            blessings = { "blessing of wisdom", "blessing of kings", "blessing of light", "blessing of sanctuary", "blessing of might" };
        }
        else
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of wisdom", "blessing of might", "blessing of kings", "blessing of light", "blessing of sanctuary" };
            }
            else
            {
                blessings = { "blessing of might", "blessing of kings", "blessing of light", "blessing of wisdom", "blessing of sanctuary" };
            }
        }
    }

    DropLeotherasSalvation(bot, target, blessings);
    return blessings;
}

std::vector<std::string> CastRaidBlessingAction::GetPossibleBlessingsForTarget(Unit* target) const
{
    std::vector<std::string> blessings;
    if (target && target->IsPlayer())
    {
        Player* player = (Player*)target;
        if (ai->IsTank(player))
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of sanctuary", "blessing of kings", "blessing of wisdom", "blessing of light", "blessing of might"  };
            }
            else
            {
                blessings = { "blessing of kings", "blessing of might", "blessing of sanctuary", "blessing of light", "blessing of wisdom" };
            }
        }
        else if (ai->IsHeal(player))
        {
            blessings = { "blessing of wisdom", "blessing of kings", "blessing of light", "blessing of sanctuary", "blessing of might" };
        }
        else
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of wisdom", "blessing of might", "blessing of kings", "blessing of light", "blessing of sanctuary" };
            }
            else
            {
                blessings = { "blessing of salvation", "blessing of might", "blessing of kings", "blessing of light", "blessing of wisdom", "blessing of sanctuary" };
            }
        }
    }

    DropLeotherasSalvation(bot, target, blessings);
    return blessings;
}

Unit* CastBlessingOnPartyAction::GetTarget()
{
    std::vector<std::string> altBlessings;
    std::vector<std::string> haveBlessings;
    altBlessings.push_back("blessing of might");
    altBlessings.push_back("blessing of wisdom");
    altBlessings.push_back("blessing of kings");
    altBlessings.push_back("blessing of sanctuary");
    altBlessings.push_back("blessing of salvation");
    altBlessings.push_back("blessing of light");

    for (auto blessing : altBlessings)
    {
        if (AI_VALUE2(uint32, "spell id", blessing))
        {
            haveBlessings.push_back(blessing);
            haveBlessings.push_back("greater " + blessing);
        }
    }

    if (haveBlessings.empty())
    {
        return nullptr;
    }

    std::string blessList = "";
    for (auto blessing : haveBlessings)
    {
        blessList += blessing;
        if (blessing != haveBlessings[haveBlessings.size() - 1])
        {
            blessList += ",";
        }
    }

    return AI_VALUE2(Unit*, "party member without my aura", blessList);
}

Unit* CastBattleRezBlessingAction::GetTarget()
{
    Group* group = bot->GetGroup();
    if (!group || !bot->IsInCombat() || !ai->IsInDungeonOrRaid())
        return nullptr;

    static char const* const blessings[] = {
        "blessing of might", "blessing of wisdom", "blessing of kings",
        "blessing of sanctuary", "blessing of salvation", "blessing of light"
    };
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || !member->IsAlive() || !member->IsInWorld() || member->GetMap() != bot->GetMap() ||
            !member->WasRecentlyResurrectedInEncounter() || !bot->IsWithinDistInMap(member, 30.0f) ||
            !bot->IsWithinLOSInMap(member))
            continue;

        bool const alreadyBlessed = std::any_of(std::begin(blessings), std::end(blessings), [&](char const* blessing)
        {
            return ai->HasMyAura(blessing, member) || ai->HasMyAura(std::string("greater ") + blessing, member);
        });
        if (alreadyBlessed)
            continue;

        std::string const blessing = GetBlessingForTarget(member);
        if (!blessing.empty() && ai->CanCastSpell(blessing, member, 0, nullptr, false) && ai->IsInBossFight())
            return member;
    }
    return nullptr;
}

bool CastBlessingOnPartyAction::isPossible()
{
    Unit* target = GetTarget();
    if (target)
    {
        std::string blessing = GetBlessingForTarget(target);
        if (!blessing.empty())
        {
            SetSpellName(blessing);
            return CastSpellAction::isPossible();
        }
    }

    return false;
}

std::string CastBlessingOnPartyAction::GetBlessingForTarget(Unit* target)
{
    std::string chosenBlessing = "";
    if (target)
    {
        std::vector<std::string> possibleBlessings = GetPossibleBlessingsForTarget(target);
        std::string const refresh = ExpiringBlessing(ai, target, possibleBlessings);
        for (const std::string& blessing : possibleBlessings)
        {
            // 6 Nov 2026: no threat in PvP; Salvation only costs the player a real blessing (arena/BG).
            if (blessing == "blessing of salvation" && bot->InBattleGround())
                continue;
            // Don't cast greater salvation on possible tank classes
            if (greater && blessing == "blessing of salvation" && target->IsPlayer())
            {
                const uint8 playerClass = ((Player*)target)->getClass();
#ifdef MANGOSBOT_TWO
                if (playerClass == CLASS_PALADIN || playerClass == CLASS_WARRIOR || playerClass == CLASS_DRUID || playerClass == CLASS_DEATH_KNIGHT)
#else
                if (playerClass == CLASS_PALADIN || playerClass == CLASS_WARRIOR || playerClass == CLASS_DRUID)
#endif
                {
                    break;
                }
            }

            const std::string greaterBlessing = "greater " + blessing;
            std::string const& requested = greater ? greaterBlessing : blessing;
            // Refresh the blessing this paladin already assigned to the target.
            if (!refresh.empty() ? refresh == requested :
                !ai->HasAura(blessing, target) && !ai->HasAura(greaterBlessing, target))
            {
                if ((greater && ai->CanCastSpell(greaterBlessing, target, 0, nullptr, true)) ||
                    (!greater && ai->CanCastSpell(blessing, target, 0, nullptr, true)))
                {
                    chosenBlessing = greater ? greaterBlessing : blessing;
                    break;
                }
            }
        }
    }

    return chosenBlessing;
}

std::vector<std::string> CastPveBlessingOnPartyAction::GetPossibleBlessingsForTarget(Unit* target) const
{
    std::vector<std::string> blessings;
    if (target && target->IsPlayer())
    {
        Player* player = (Player*)target;
        if (GruulsLair::MaulgarMageBuffOverride(player))
            return { "blessing of kings", "blessing of wisdom", "blessing of light", "blessing of sanctuary" };
        if (ai->IsTank(player))
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of sanctuary", "blessing of kings", "blessing of wisdom", "blessing of light", "blessing of might"  };
            }
            else
            {
                blessings = { "blessing of kings", "blessing of might", "blessing of sanctuary", "blessing of light", "blessing of wisdom" };
            }
        }
        else if (ai->IsHeal(player))
        {
            blessings = { "blessing of wisdom", "blessing of kings", "blessing of light", "blessing of sanctuary", "blessing of might" };
        }
        else if (ai->IsRanged(player))
        {
            if (player->getClass() == CLASS_HUNTER)
            {
                blessings = { "blessing of salvation", "blessing of wisdom", "blessing of kings", "blessing of might", "blessing of light", "blessing of sanctuary" };
            }
            else
            {
                blessings = { "blessing of salvation", "blessing of kings", "blessing of wisdom", "blessing of light", "blessing of sanctuary", "blessing of might" };
            }
        }
        else
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of wisdom", "blessing of might", "blessing of kings", "blessing of light", "blessing of sanctuary" };
            }
            else
            {
                blessings = { "blessing of salvation", "blessing of might", "blessing of kings", "blessing of light", "blessing of wisdom", "blessing of sanctuary" };
            }
        }
    }
    else
    {
        // Blessings for pets
        blessings = { "blessing of might", "blessing of kings", "blessing of light", "blessing of sanctuary" };
    }

    DropLeotherasSalvation(bot, target, blessings);
    return blessings;
}

std::vector<std::string> CastPvpBlessingOnPartyAction::GetPossibleBlessingsForTarget(Unit* target) const
{
    std::vector<std::string> blessings;
    if (target && target->IsPlayer())
    {
        Player* player = (Player*)target;
        if (ai->IsTank(player))
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of wisdom", "blessing of kings", "blessing of might", "blessing of sanctuary", "blessing of light" };
            }
            else
            {
                blessings = { "blessing of kings", "blessing of might", "blessing of sanctuary", "blessing of light", "blessing of wisdom" };
            }
        }
        else if (ai->IsHeal(player))
        {
            blessings = { "blessing of wisdom", "blessing of kings", "blessing of light", "blessing of sanctuary", "blessing of might" };
        }
        else if (ai->IsRanged(player))
        {
            if (player->getClass() == CLASS_HUNTER)
            {
                blessings = { "blessing of wisdom", "blessing of kings", "blessing of might", "blessing of light", "blessing of sanctuary" };
            }
            else
            {
                blessings = { "blessing of kings", "blessing of wisdom", "blessing of light", "blessing of sanctuary", "blessing of might" };
            }
        }
        else
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of wisdom", "blessing of might", "blessing of kings", "blessing of light", "blessing of sanctuary" };
            }
            else
            {
                blessings = { "blessing of might", "blessing of kings", "blessing of light", "blessing of wisdom", "blessing of sanctuary" };
            }
        }
    }
    else
    {
        // Blessings for pets
        blessings = { "blessing of might", "blessing of kings", "blessing of light", "blessing of sanctuary" };
    }

    DropLeotherasSalvation(bot, target, blessings);
    return blessings;
}

std::vector<std::string> CastRaidBlessingOnPartyAction::GetPossibleBlessingsForTarget(Unit* target) const
{
    std::vector<std::string> blessings;
    if (target && target->IsPlayer())
    {
        Player* player = (Player*)target;
        if (ai->IsTank(player))
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of sanctuary", "blessing of kings", "blessing of wisdom", "blessing of light", "blessing of might"  };
            }
            else
            {
                blessings = { "blessing of kings", "blessing of might", "blessing of sanctuary", "blessing of light", "blessing of wisdom" };
            }
        }
        else if (ai->IsHeal(player))
        {
            blessings = { "blessing of wisdom", "blessing of kings", "blessing of light", "blessing of sanctuary", "blessing of might" };
        }
        else if (ai->IsRanged(player))
        {
            if (player->getClass() == CLASS_HUNTER)
            {
                blessings = { "blessing of salvation", "blessing of wisdom", "blessing of kings", "blessing of might", "blessing of light", "blessing of sanctuary" };
            }
            else
            {
                blessings = { "blessing of salvation", "blessing of kings", "blessing of wisdom", "blessing of light", "blessing of sanctuary", "blessing of might" };
            }
        }
        else
        {
            if (player->getClass() == CLASS_PALADIN)
            {
                blessings = { "blessing of wisdom", "blessing of might", "blessing of kings", "blessing of light", "blessing of sanctuary" };
            }
            else
            {
                blessings = { "blessing of salvation", "blessing of might", "blessing of kings", "blessing of light", "blessing of wisdom", "blessing of sanctuary" };
            }
        }
    }
    else
    {
        // Blessings for pets
        blessings = { "blessing of might", "blessing of kings", "blessing of sanctuary", "blessing of light" };
    }

    DropLeotherasSalvation(bot, target, blessings);
    return blessings;
}

bool CastBlessingOfProtectionOnPartyAction::isUseful()
{
    Unit* target = GetTarget();
    if (!target || !target->IsPlayer() || ai->IsTank((Player*)target))
        return false;
    // 2026-11-29 (Leotheras seventh pass): no BoP on whoever the boss turns to after a Whirlwind.
    if (ai::Serpentshrine::LeotherasBlockProtection(ai, target))
        return false;

    // In dungeons and raids, Blessing of Protection cannot be used outside of boss encounters.
    if (ai->IsInDungeonOrRaid() && !ai->IsInBossFight() && !ai->HasStrategy("bop", BotState::BOT_STATE_COMBAT))
        return false;

    return CastProtectSpellAction::isUseful();
}
