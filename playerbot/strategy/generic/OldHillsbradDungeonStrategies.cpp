#include "playerbot/playerbot.h"
#include "OldHillsbradDungeonStrategies.h"
#include "OldHillsbradDungeonHelpers.h"
#include "playerbot/strategy/actions/MovementActions.h"
#include "playerbot/strategy/actions/OldHillsbradDungeonActions.h"

using namespace ai;
using namespace ai::OldHillsbrad;

namespace
{
    class SkarlocConsecrationEvacuationMultiplier : public Multiplier
    {
    public:
        SkarlocConsecrationEvacuationMultiplier(PlayerbotAI* ai) : Multiplier(ai, "skarloc consecration evacuation") {}

        float GetValue(Action* action) override
        {
            if (!action)
                return 1.0f;

            std::string const& name = action->getName();

            // Deprioritize Health Funnel during the Skarloc fight:
            // channeling Health Funnel locks the warlock in place and drains health.
            if (name == "health funnel on pet")
                return 0.0f;

            auto* evacuation = dynamic_cast<SkarlocMoveOutOfConsecrationAction*>(
                ai->GetAiObjectContext()->GetAction("skarloc move out of consecration"));
            bool const inDanger = IsInConsecrationDanger(ai, FindSkarloc(ai));
            bool const retreating = evacuation && evacuation->IsRetreating();

            // When in Consecration danger or actively completing evacuation retreat:
            if (inDanger || retreating)
            {
                if (name == "skarloc move out of consecration" || name == "disable skarloc fight strategy")
                {
                    TraceMovementGate(ai, name, AI_VALUE(Unit*, "current target"), "multiplier", "evacuation_action_allowed");
                    return 1.0f;
                }
                // Rescuing allies under attack is always allowed for tank
                if (name == "skarloc rescue healer")
                {
                    TraceMovementGate(ai, name, AI_VALUE(Unit*, "current target"), "multiplier", "rescue_allowed");
                    return 1.0f;
                }
                // Dispelling Hammer of Justice stun on party member is always allowed
                if (name == "skarloc dispel hammer of justice")
                {
                    return 1.0f;
                }
                // Emergency survival: never block non-movement defensives, potions, healthstones, or self-heals
                if (action->getThreatType() == ActionThreatType::ACTION_THREAT_NONE &&
                    !dynamic_cast<MovementAction*>(action))
                {
                    return 1.0f;
                }
                TraceMovementGate(ai, name, AI_VALUE(Unit*, "current target"), "multiplier", "bot_in_consecration");
                return 0.0f;
            }

            // On safe ground:
            // Threat throttle: suppress damage to boss while adds are alive, or when holding DPS
            if (ShouldHoldDps(ai))
            {
                // Never throttle heals, defensive spells, potions, or movement
                if (name == "skarloc hold dps" || name == "skarloc move out of consecration" ||
                    name == "skarloc rescue healer" || name == "skarloc dispel hammer of justice" ||
                    name == "flee" || name == "runaway")
                    return 1.0f;

                // Stop offensive actions causing threat
                if (action->getThreatType() != ActionThreatType::ACTION_THREAT_NONE ||
                    dynamic_cast<AttackAction*>(action))
                {
                    TraceMovementGate(ai, name, AI_VALUE(Unit*, "current target"), "multiplier", "threat_throttle_hold");
                    return 0.0f;
                }
            }

            // Suppress incidental boss AoE / cleave during add phase
            Unit* boss = FindSkarloc(ai);
            Unit* focus = FindSkarlocFocusTarget(ai);
            if (boss && focus && focus != boss && action->getThreatType() == ActionThreatType::ACTION_THREAT_AOE)
            {
                TraceMovementGate(ai, name, boss, "multiplier", "suppress_aoe_during_adds");
                return 0.0f;
            }

            // Hazard guard: restrict MELEE movement from walking INTO Consecration.
            // Ranged bots at 25-30y cast from outside; flee and friendly heals are never blocked.
            if (!ai->IsRanged(bot) && !ai->IsHeal(bot))
            {
                Unit* target = name == "skarloc focus target" ? focus : AI_VALUE(Unit*, "current target");
                if (target && dynamic_cast<MovementAction*>(action) &&
                    name != "skarloc move out of consecration" &&
                    name != "skarloc rescue healer" &&
                    name != "flee" && name != "flee from adds" && name != "runaway" &&
                    name != "follow" && name != "follow master" &&
                    IsConsecrationPositionUnsafe(ai, target->GetPositionX(), target->GetPositionY()))
                {
                    TraceMovementGate(ai, name, target, "multiplier", "melee_target_in_consecration");
                    return 0.0f;
                }
            }

            return 1.0f;
        }
    };
}

void SkarlocFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("skarloc dispel hammer of justice",
        NextAction::array(0, new NextAction("skarloc dispel hammer of justice", 107.0f), NULL)));
    triggers.push_back(new TriggerNode("skarloc rescue healer",
        NextAction::array(0, new NextAction("skarloc rescue healer", 106.0f), NULL)));
    triggers.push_back(new TriggerNode("skarloc consecration",
        NextAction::array(0, new NextAction("skarloc move out of consecration", 105.0f), NULL)));
    triggers.push_back(new TriggerNode("skarloc focus target",
        NextAction::array(0, new NextAction("skarloc focus target", 104.0f), NULL)));
    triggers.push_back(new TriggerNode("skarloc hold dps",
        NextAction::array(0, new NextAction("skarloc hold dps", 103.0f), NULL)));
}

void SkarlocFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    InitCombatTriggers(triggers);
}

void SkarlocFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new SkarlocConsecrationEvacuationMultiplier(ai));
}

void SkarlocFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

void SkarlocFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitCombatTriggers(triggers);
    triggers.push_back(new TriggerNode("end skarloc fight",
        NextAction::array(0, new NextAction("disable skarloc fight strategy", 100.0f), NULL)));
}

void SkarlocFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end skarloc fight",
        NextAction::array(0, new NextAction("disable skarloc fight strategy", 100.0f), NULL)));
}

void SkarlocFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{ InitCombatMultipliers(multipliers); }
