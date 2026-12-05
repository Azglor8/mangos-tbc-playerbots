
#include "playerbot/playerbot.h"
#include "playerbot/strategy/actions/PullCcActions.h"
#include "playerbot/strategy/PassiveMultiplier.h"
#include "playerbot/strategy/values/PossibleTargetsValue.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Spells/Spell.h"
#include "PullStrategy.h"
#include "KarazhanDungeonHelpers.h"

using namespace ai;

class PullStrategyActionNodeFactory : public NamedObjectFactory<ActionNode>
{
public:
    PullStrategyActionNodeFactory()
    {
        creators["pull start"] = &pull_start;
    }

private:
    static ActionNode* pull_start(PlayerbotAI* ai)
    {
        return new ActionNode("pull start",
            /*P*/ NULL,
            /*A*/ NULL,
            /*C*/ NextAction::array(0, new NextAction("pull action", ACTION_NORMAL), NULL));
    }
};

PullStrategy::PullStrategy(PlayerbotAI* ai, std::string pullAction, std::string prePullAction)
: Strategy(ai)
, pullActionName(pullAction)
, preActionName(prePullAction)
, pendingToStart(false)
, pullStartTime(0)
, petReactState(REACT_DEFENSIVE)
{
    actionNodeFactories.Add(std::make_unique<PullStrategyActionNodeFactory>());

    if (!ai->GetBot())
        return;
}

std::string PullStrategy::GetPullActionName() const
{
    std::string modPullActionName = pullActionName;

    // Select the faerie fire based on druid strategy
    if (ai->GetBot()->getClass() == CLASS_DRUID)
    {
        if (modPullActionName == "faerie fire")
        {
            if (ai->HasSpell("faerie fire (feral)") && (ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT) || ai->HasStrategy("dps feral", BotState::BOT_STATE_COMBAT)))
            {
                modPullActionName = "faerie fire (feral)";
            }
        }
    }

    return modPullActionName;
}

std::string PullStrategy::GetSpellName() const
{
    std::string spellName = GetPullActionName();
    if (spellName == "shoot")
    {
        const Item* equippedWeapon = ai->GetBot()->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED);
        if (equippedWeapon)
        {
            const ItemPrototype* itemPrototype = equippedWeapon->GetProto();
            if (itemPrototype)
            {
                switch (itemPrototype->SubClass)
                {
#ifdef MANGOSBOT_ZERO
                    case ITEM_SUBCLASS_WEAPON_GUN:
                    {
                        spellName += " gun";
                        break;
                    }

                    case ITEM_SUBCLASS_WEAPON_BOW:
                    {
                        spellName += " bow";
                        break;
                    }

                    case ITEM_SUBCLASS_WEAPON_CROSSBOW:
                    {
                        spellName += " crossbow";
                        break;
                    }
#endif
                    case ITEM_SUBCLASS_WEAPON_THROWN:
                    {
                        spellName = "throw";
                        break;
                    }

                    default: break;
                }
            }
        }
    }

    return spellName;
}

float PullStrategy::GetRange() const
{
    float range;

    // Try to get the pull action range
    if (ai->GetSpellRange(GetSpellName(), &range))
    {
        range -= CONTACT_DISTANCE;
    }
    else
    {
        // Set the default range if the range was not found
        range = (pullActionName == "shoot") ? ai->GetRange("shoot") : ai->GetRange("spell");
    }

    return range;
}

std::string PullStrategy::GetPreActionName() const
{
    std::string modPullActionName = preActionName;

    // Select the faerie fire based on druid strategy
    if (ai->GetBot()->getClass() == CLASS_DRUID)
    {
        // Before:
        // if (modPullActionName == "dire bear form")
        // {
        //     if (GetPullActionName() == "faerie fire")
        //     {
        //         modPullActionName.clear();
        //     }
        // }
        // After (2026-09-02): when the effective pull spell is
        // "faerie fire (feral)" the pre-action must not run at all.
        // "faerie fire (feral)" is castable in Bear/Dire Bear/Cat form, but
        // the druid pull strategy is registered with the pre-action
        // "caster form" (DruidAiObjectContext: creators["pull"] =
        // n(ai, "faerie fire", "caster form")). That pre-action stripped a
        // feral tank out of Dire Bear Form during the pull, consumed the
        // global cooldown, and the follow-up feral faerie fire cast was then
        // rejected as SPELL_FAILED_NOT_READY, stalling the whole pullcc pull
        // (trace 2026-09-02, Ikpi, seq 546-550). A feral tank now keeps its
        // form and casts immediately.
        if (modPullActionName == "dire bear form" || modPullActionName == "caster form")
        {
            if (GetPullActionName() == "faerie fire (feral)")
            {
                // Keep an existing bear form, but prepare a tank that is
                // starting in caster/travel/cat form before its feral pull.
                if (ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT) &&
                    !ai->HasAnyAuraOf(ai->GetBot(), "bear form", "dire bear form", nullptr))
                    modPullActionName = "dire bear form";
                else
                    modPullActionName.clear();
            }
        }
    }

    return modPullActionName;
}

void PullStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "pull start",
        NextAction::array(0, new NextAction("pull start", ACTION_MOVE), new NextAction("pull action", ACTION_MOVE), NULL)));

    triggers.push_back(new TriggerNode(
        "pull end",
        NextAction::array(0, new NextAction("pull end", ACTION_MOVE), NULL)));
}

void PullStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitCombatTriggers(triggers);
}

void PullStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new PullMultiplier(ai));
}

void PullStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

PullStrategy* PullStrategy::Get(PlayerbotAI* ai)
{
    return ai ? ai->GetStrategy<PullStrategy>("pull", BotState::BOT_STATE_COMBAT) : nullptr;
}

Unit* PullStrategy::GetTarget() const
{
    AiObjectContext* context = ai->GetAiObjectContext();
    return AI_VALUE(Unit*, "pull target");
}

void PullStrategy::SetTarget(Unit* target)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    SET_AI_VALUE(Unit*, "pull target", target);
}

bool PullStrategy::CanDoPullAction(Unit* target)
{
    // Check if the bot can perform the pull action

    // check if has ranged weapon
    if (ai->GetBot()->getClass() != CLASS_DRUID && ai->GetBot()->getClass() != CLASS_PALADIN && !ai->GetBot()->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED))
        return false;

    bool canPull = false;
    const std::string& pullAction = GetPullActionName();
    if (!pullAction.empty())
    {
        // Temporarily set the pull target to be used by the can do specific action method
        AiObjectContext* context = ai->GetAiObjectContext();
        Unit* previousTarget = GetTarget();
        SetTarget(target);

        canPull = ai->CanDoSpecificAction("pull action", true, false);

        // Restore the previous pull target
        SetTarget(previousTarget);
    }

    return canPull;
}

Unit* PullStrategy::ResolveLiveFallbackTarget(float maxSearchRange)
{
    if (!ai || !ai->GetBot() || maxSearchRange <= 0.0f)
        return nullptr;

    Player* bot = ai->GetBot();

    // A dead or vanished pull request must not freeze the tank until the pull
    // timeout. Re-acquire the closest living hostile that a normal attack
    // would accept. The marked crowd-control target is never taken over, and
    // units that are already controlled are skipped for the same reason.
    Unit* const excludedCcTarget = GetPullCcMarkedTarget(ai);

    std::list<Unit*> candidates;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, maxSearchRange);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(candidates, check);
    Cell::VisitAllObjects(bot, searcher, maxSearchRange);

    Unit* best = nullptr;
    float bestDistance = maxSearchRange;
    for (std::list<Unit*>::iterator i = candidates.begin(); i != candidates.end(); ++i)
    {
        Unit* unit = *i;
        if (!unit || !unit->IsAlive() || !unit->IsInWorld() || unit->GetMapId() != bot->GetMapId())
            continue;

        // Never auto-pull players or the marked CC target.
        if (unit == bot || dynamic_cast<Player*>(unit))
            continue;
        if (excludedCcTarget && unit->GetObjectGuid() == excludedCcTarget->GetObjectGuid())
            continue;

        if (unit->HasAuraType(SPELL_AURA_MOD_CONFUSE) ||
            unit->HasAuraType(SPELL_AURA_MOD_FEAR) ||
            unit->HasAuraType(SPELL_AURA_MOD_STUN) ||
            unit->HasAuraType(SPELL_AURA_MOD_PACIFY) ||
            unit->HasAuraType(SPELL_AURA_TRANSFORM))
            continue;

        // Full standard validation: alive, hostile, attackable flags,
        // visibility, free-attack state.
        if (!PossibleTargetsValue::IsValid(unit, bot))
            continue;

        float const distance = bot->GetDistance(unit);
        if (!best || distance < bestDistance)
        {
            best = unit;
            bestDistance = distance;
        }
    }

    return best;
}


void PullStrategy::OnPullStarted()
{
    pendingToStart = false;
}

void PullStrategy::OnPullEnded()
{
    pullStartTime = 0;
    SetTarget(nullptr);
}

void PullStrategy::RequestPull(Unit* target, bool resetTime)
{
    SetTarget(target);
    pendingToStart = true;
    if(resetTime)
    {
        pullStartTime = time(0);
    }
}

void PullStrategy::ExtendPullTime()
{
    pullStartTime = time(0);
}

float PullMultiplier::GetValue(Action* action)
{
    const PullStrategy* strategy = PullStrategy::Get(ai);
    if (strategy && strategy->HasTarget())
    {
        // Curator is already engaged: encounter tanking owns the approach and
        // threat rotation now, rather than the generic ranged-pull/return loop.
        // Detect the encounter before +curator is enabled so pull cannot
        // suppress the bootstrap action itself.
        if (Karazhan::GetCuratorEncounter(ai).active)
        {
            std::string const name = action->getName();
            if (name == "pull my target" || name == "pull rti target" || name == "reach pull" ||
                name == "pull start" || name == "pull action" || name == "return to pull position") return 0.0f;
            return 1.0f;
        }

        // A confirmed CC target beside the tank remains urgent during the
        // pull: let the tank create separation before any AoE resumes.
        if (action->getName() == "separate tank from cc")
            return 1.0f;

        // Before: pullcc blocked every tank pull action except setup until the
        // elected controller applied CC or the ten-second deadline expired.
        // if (HasPendingPullCc(ai) && action->getName() != "pull start")
        //     return 0.0f;

        // The tank is deliberately not gated by pending CC now. The normal
        // pull actions below remain enabled as soon as pullcc requests a target.

        if ((action->getName() == "pull my target") ||
            (action->getName() == "pull rti target") ||
            (action->getName() == "reach pull") ||
            (action->getName() == "pull start") ||
            (action->getName() == "pull action") ||
            (action->getName() == "return to pull position") ||
            (action->getName() == "pull end"))
        {
            return 1.0f;
        }

        if (action->getRelevance() >= 100)
        {
            return 0.01f;
        }

        return 0.0f;
    }

    return 1.0f;
}

void PossibleAdsStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
}

void PullBackStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "return to pull position",
        NextAction::array(0, new NextAction("return to pull position", static_cast<float>(ACTION_MOVE) + 5.0f), NULL)));
}

void PullBackStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitCombatTriggers(triggers);
}
