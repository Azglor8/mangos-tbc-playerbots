
#include "playerbot/playerbot.h"
#include <stdarg.h>
#include <iomanip>

#include "Engine.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/strategy/generic/ArenaBrain.h"
#include "playerbot/strategy/triggers/GenericTriggers.h"
#include "playerbot/PerformanceMonitor.h"

#ifdef BUILD_ELUNA
#include "LuaEngine/LuaEngine.h"
#endif

using namespace ai;

namespace
{
    void TraceActionLinks(PlayerbotAI* ai, int state, ActionNode* parent, NextAction** actions,
        char const* stage, float priority)
    {
        if (!actions) return;
        for (int i=0; actions[i]; ++i)
            ArenaBrain::RecordDecision(ai, state, parent->getName(), actions[i]->getName(), stage, "requested_link", priority);
    }
}

Engine::Engine(PlayerbotAI* ai, AiObjectContext *factory, BotState state) : PlayerbotAIAware(ai), aiObjectContext(factory), state(state)
{
    lastRelevance = 0.0f;
    testMode = false;
    lastExecutedAction = nullptr;
}

bool ActionExecutionListeners::Before(Action* action, const Event& event)
{
    bool result = true;
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        result &= (*i)->Before(action, event);
    }
    return result;
}

void ActionExecutionListeners::After(Action* action, bool executed, const Event& event)
{
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        (*i)->After(action, executed, event);
    }
}

bool ActionExecutionListeners::OverrideResult(Action* action, bool executed, const Event& event)
{
    bool result = executed;
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        result = (*i)->OverrideResult(action, result, event);
    }
    return result;
}

bool ActionExecutionListeners::AllowExecution(Action* action, const Event& event)
{
    bool result = true;
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        result &= (*i)->AllowExecution(action, event);
    }
    return result;
}

ActionExecutionListeners::~ActionExecutionListeners()
{
    for (std::list<ActionExecutionListener*>::iterator i = listeners.begin(); i!=listeners.end(); i++)
    {
        delete *i;
    }
    listeners.clear();
}


Engine::~Engine(void)
{
    Reset();

    strategies.clear();
}

void Engine::Reset()
{
    ActionNode* action = NULL;
    do
    {
        action = queue.Pop();
        if (!action) break;
        delete action;
    } while (true);

    for (std::list<TriggerNode*>::iterator i = triggers.begin(); i != triggers.end(); i++)
    {
        TriggerNode* trigger = *i;
        delete trigger;
    }
    triggers.clear();
    ++triggersVersion;

    for (std::list<Multiplier*>::iterator i = multipliers.begin(); i != multipliers.end(); i++)
    {
        Multiplier* multiplier = *i;
        delete multiplier;
    }
    multipliers.clear();
}

void Engine::Init()
{
    Reset();

    for (std::map<std::string, Strategy*>::iterator i = strategies.begin(); i != strategies.end(); i++)
    {
        Strategy* strategy = i->second;
        strategy->InitMultipliers(multipliers, state);
        strategy->InitTriggers(triggers, state);
        MultiplyAndPush(strategy->getDefaultActions(state), 0.0f, false, Event(), "default");
    }

	if (testMode)
	{
        FILE* file = fopen("test.log", "w");
        fprintf(file, "\n");
        fclose(file);
	}
}

bool Engine::DoNextAction(Unit* unit, int depth, bool minimal, bool isStunned)
{
    GroupBotTrace::RecordEngineTick(ai, state);
    LogAction("--- AI Tick ---");
    if (sPlayerbotAIConfig.logValuesPerTick)
        LogValues();

    bool actionExecuted = false;
    ActionBasket* basket = NULL;

    time_t currentTime = time(0);
    aiObjectContext->Update();
    ProcessTriggers(minimal);
    PushDefaultActions();

    int iterations = 0;
    int iterationsPerTick = queue.Size() * (minimal ? (uint32)(sPlayerbotAIConfig.iterationsPerTick / 2) : sPlayerbotAIConfig.iterationsPerTick);
    do 
    {
        basket = queue.Peek();
        if (basket) 
        {
            float relevance = basket->getRelevance(), oldRelevance = relevance; // just for reference
            bool skipPrerequisites = basket->isSkipPrerequisites();
            bool const multipliersApplied = basket->areMultipliersApplied();
            Event event = basket->getEvent();
            if (minimal && (relevance < 100))
            {
                ArenaBrain::RecordDecision(ai, int(state), "queue_head", "queue_head",
                    "deferred", "minimal_priority", relevance);
                continue;
            }
            // NOTE: queue.Pop() deletes basket
            ActionNode* actionNode = queue.Pop();
            Action* action = InitializeAction(actionNode);

            // Before: the label (two string copies and a concatenation) was built for every queue
            // entry of every bot, even with the perf monitor off.
            // std::string actionName = (action ? action->getName() : "unknown");
            // if (!event.getSource().empty())
            //     actionName += " <" + event.getSource() + ">";
            // auto pmo1 = sPerformanceMonitor.start(PERF_MON_ACTION, actionName, ai);
            std::unique_ptr<PerformanceMonitorOperation> pmo1;
            if (PerformanceMonitor::IsEnabled())
            {
                std::string actionName = (action ? action->getName() : "unknown");
                if (!event.getSource().empty())
                    actionName += " <" + event.getSource() + ">";
                pmo1 = sPerformanceMonitor.start(PERF_MON_ACTION, actionName, ai);
            }

            if(action)
                action->setRelevance(relevance);

            ArenaBrain::RecordDecision(ai, int(state), actionNode->getName(), action ? action->getName() : "",
                "evaluated", "queue_pop", relevance);

            if (!action)
            {
                ArenaBrain::RecordDecision(ai, int(state), actionNode->getName(), actionNode->getName(), "unknown", "unregistered_action", relevance);
                if (GroupBotTrace::IsFullActionTrace(ai))
                    GroupBotTrace::LogDecision(ai, actionNode->getName(), relevance, event.getSource(), "unknown");
                if (sPlayerbotAIConfig.CanLogAction(ai, actionNode->getName(), false, ""))
                {
                    std::ostringstream out;
                    out << "try: ";
                    out << actionNode->getName();
                    out << " unknown (";

                    out << std::fixed << std::setprecision(3);
                    out << relevance << ")";

                    if (!event.getSource().empty())
                        out << " [" << event.getSource() << "]";

                    ai->TellPlayerNoFacing(ai->GetMaster() ? ai->GetMaster() : ai->GetBot(), out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, false);

                }
                LogAction("A:%s - UNKNOWN", actionNode->getName().c_str());
            }
            else
            {
                bool isUseful = false;
                if (!isStunned || action->isUsefulWhenStunned())
                {
                    auto pmo2 = sPerformanceMonitor.start(PERF_MON_ACTION, "isUseful", ai);
                    isUseful = action->isUseful();
                    pmo2.reset();
                }

                if (isUseful)
                {
                    if (!multipliersApplied)
                    {
                        for (std::list<Multiplier*>::iterator i = multipliers.begin(); i != multipliers.end(); i++)
                        {
                            Multiplier* multiplier = *i;
                            float const factor = multiplier->GetValue(action);
                            relevance *= factor;
                            if (factor != 1.0f && GroupBotTrace::IsReasonTrace(ai))
                            {
                                std::ostringstream details;
                                details << "multiplier=" << multiplier->getName() << ";factor=" << factor
                                    << ";relevance=" << relevance;
                                GroupBotTrace::LogReason(ai, "action_multiplier|" + action->getName(),
                                    factor == 0.0f ? "suppressed" : "priority_changed", nullptr, details.str());
                            }

                            action->setRelevance(relevance);
                            if (!relevance)
                            {
                                ArenaBrain::RecordDecision(ai, int(state), actionNode->getName(), action->getName(),
                                    "suppressed", multiplier->getName(), relevance);
                                if (GroupBotTrace::IsFullActionTrace(ai))
                                    GroupBotTrace::LogDecision(ai, action->getName(), relevance, event.getSource(), "suppressed");
                                LogAction("Multiplier %s made action %s useless", multiplier->getName().c_str(), action->getName().c_str());
                                break;
                            }
                        }
                    }

                    ActionBasket* peekAction = queue.Peek();
                    if (relevance < oldRelevance && peekAction && peekAction->getRelevance() > relevance) //Relevance changed. Try again.
                    {
                        ArenaBrain::RecordDecision(ai, int(state), actionNode->getName(), action->getName(), "deferred", "priority_reordered", relevance);
                        PushAgain(actionNode, relevance, event);
                        continue;
                    }

                    // 2026-11-26 (Doomwalker BandExit / Al'ar): when a multiplier zeroes an action
                    // (relevance <= 0), never push its prerequisites and re-push the suppressed action
                    // at 0.0 + 0.01 with multipliersApplied=true — that resurrected cast-time spells
                    // (lightning bolt / frostbolt) at relevance 0.010 and stopped committed walks.
                    if (relevance > 0.0f && !skipPrerequisites)
                    {
                        LogAction("A:%s - PREREQ", action->getName().c_str());
                        NextAction** prerequisites = actionNode->getPrerequisites();
                        TraceActionLinks(ai, int(state), actionNode, prerequisites, "prerequisite", relevance + 0.02f);
                        if (MultiplyAndPush(prerequisites, relevance + 0.02, false, event, "prereq"))
                        {
                            PushAgain(actionNode, relevance + 0.01, event);
                            continue;
                        }
                    }

                    auto pmo3 = sPerformanceMonitor.start(PERF_MON_ACTION, "isPossible", ai);
                    bool isPossible = action->isPossible();
                    pmo3.reset();

                    if (isPossible && relevance)
                    {
                        ArenaBrain::RecordDecision(ai, int(state), actionNode->getName(), action->getName(), "selected", event.getSource(), relevance);
                        GroupBotTrace::LogDecision(ai, action->getName(), relevance, event.getSource(), "selected");
                        auto pmo4 = sPerformanceMonitor.start(PERF_MON_ACTION, "Execute", ai);
                        actionExecuted = ListenAndExecute(action, event);
                        pmo4.reset();

#ifdef PLAYERBOT_ELUNA
                        // used by eluna    
                        if (Eluna* e = ai->GetBot()->GetEluna())
                            e->OnActionExecute(ai, action->getName(), actionExecuted);
#endif

                        if (actionExecuted)
                        {
                            ArenaBrain::RecordDecision(ai, int(state), actionNode->getName(), action->getName(), "executed", event.getSource(), relevance);
                            GroupBotTrace::LogDecision(ai, action->getName(), relevance, event.getSource(), "executed");
                            LogAction("A:%s - OK", action->getName().c_str());
                            MultiplyAndPush(actionNode->getContinuers(), 0, false, event, "cont");
                            lastRelevance = relevance;
                            delete actionNode;
                            break;
                        }
                        else
                        {
                            ArenaBrain::RecordDecision(ai, int(state), actionNode->getName(), action->getName(), "failed", "execute_returned_false", relevance);
                            GroupBotTrace::LogDecision(ai, action->getName(), relevance, event.getSource(), "failed");
                            LogAction("A:%s - FAILED", action->getName().c_str());
                            NextAction** alternatives = actionNode->getAlternatives();
                            TraceActionLinks(ai, int(state), actionNode, alternatives, "alternative", relevance + 0.03f);
                            MultiplyAndPush(alternatives, relevance + 0.03, false, event, "alt");
                        }
                    }
                    else
                    {
                        ArenaBrain::RecordDecision(ai, int(state), actionNode->getName(), action->getName(), "blocked",
                            isPossible ? "zero_priority" : "not_possible", relevance);
                        // The scope string is only built for a traced bot (it was built for every bot).
                        if (GroupBotTrace::IsReasonTrace(ai))
                            GroupBotTrace::LogReason(ai, "action_gate|" + action->getName(), isPossible ? "zero_priority" : "not_possible");
                        if (GroupBotTrace::IsFullActionTrace(ai))
                            GroupBotTrace::LogDecision(ai, action->getName(), relevance, event.getSource(), "impossible");
                        if (sPlayerbotAIConfig.CanLogAction(ai, actionNode->getName(), false, ""))
                        {
                            std::ostringstream out;
                            out << "try: ";
                            out << action->getName();
                            out << " impossible (";

                            out << std::fixed << std::setprecision(3);
                            out << action->getRelevance() << ")";

                            if (!event.getSource().empty())
                                out << " [" << event.getSource() << "]";

                            ai->TellPlayerNoFacing(ai->GetMaster() ? ai->GetMaster() : ai->GetBot(), out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, false);
                        }
                        LogAction("A:%s - IMPOSSIBLE", action->getName().c_str());
                        // Do not spawn alternatives when a multiplier explicitly zeroed the action
                        // (relevance <= 0); alternatives are fallbacks for !isPossible, not suppressed actions.
                        if (relevance > 0.0f)
                        {
                            NextAction** alternatives = actionNode->getAlternatives();
                            TraceActionLinks(ai, int(state), actionNode, alternatives, "alternative", relevance + 0.03f);
                            MultiplyAndPush(alternatives, relevance + 0.03, false, event, "alt");
                        }
                    }
                }
                else
                {
                    ArenaBrain::RecordDecision(ai, int(state), actionNode->getName(), action->getName(), "not_useful",
                        isStunned ? "stunned_or_not_useful" : "isUseful_returned_false", relevance);
                    if (GroupBotTrace::IsReasonTrace(ai))
                        GroupBotTrace::LogReason(ai, "action_gate|" + action->getName(), isStunned ? "stunned_or_not_useful" : "not_useful");
                    if (GroupBotTrace::IsFullActionTrace(ai))
                        GroupBotTrace::LogDecision(ai, action->getName(), relevance, event.getSource(), "useless");
                    if (sPlayerbotAIConfig.CanLogAction(ai, actionNode->getName(), false, ""))
                    {
                        std::ostringstream out;
                        out << "try: ";
                        out << action->getName();
                        out << " useless (";

                        out << std::fixed << std::setprecision(3);
                        out << action->getRelevance() << ")";

                        if (!event.getSource().empty())
                            out << " [" << event.getSource() << "]";

                        ai->TellPlayerNoFacing(ai->GetMaster() ? ai->GetMaster() : ai->GetBot(), out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, false);
                    }
                    lastRelevance = relevance;
                    LogAction("A:%s - USELESS", action->getName().c_str());
                }
            }
            delete actionNode;
        }
    }
    while (basket && ++iterations <= iterationsPerTick);

    /*
    if (!basket)
    {
        lastRelevance = 0.0f;
        PushDefaultActions();
        if (queue.Peek() && depth < 2)
            return DoNextAction(unit, depth + 1, minimal, isStunned);
    }
    */

    // MEMORY FIX TEST
 /*   do {
        basket = queue.Peek();
        if (basket) {
            // NOTE: queue.Pop() deletes basket
            delete queue.Pop();
        }
    } while (basket);*/

    if (time(0) - currentTime > 1) {
        LogAction("too long execution");
    }

    if (!actionExecuted)
        LogAction("no actions executed");

    queue.RemoveExpired();
    ArenaBrain::RecordEngineResult(ai, int(state), iterations, iterationsPerTick, actionExecuted, uint32(queue.Size()));
    return actionExecuted;
}

ActionNode* Engine::CreateActionNode(const std::string& name)
{
    ActionNode* actionNode = nullptr;
    for (std::map<std::string, Strategy*>::iterator i = strategies.begin(); i != strategies.end(); i++)
    {
        Strategy* strategy = i->second;
        actionNode = strategy->GetAction(name);
        if (actionNode)
        {
            break;
        }
    }

    if (!actionNode)
    {
        actionNode = new ActionNode(name);
    }

    return actionNode;
}

bool Engine::MultiplyAndPush(NextAction** actions, float forceRelevance, bool skipPrerequisites, const Event& event, const char* pushType, bool multipliersApplied)
{
    bool pushed = false;
    if (actions)
    {
        for (int j=0; actions[j]; j++)
        {
            NextAction* nextAction = actions[j];
            if (nextAction)
            {
                ActionNode* actionNode = CreateActionNode(nextAction->getName());
                InitializeAction(actionNode);

                bool shouldPush = false;
                float k = nextAction->getRelevance();
                if (forceRelevance > 0.0f)
                {
                    k = forceRelevance;
                }
                else if (strcmp(pushType, "default") == 0)
                {
                    k -= 200.0f;
                    shouldPush = true;
                }
                else if (strcmp(pushType, "prereq") == 0 || strcmp(pushType, "alt") == 0 || strcmp(pushType, "again") == 0)
                {
                    k = forceRelevance;
                    shouldPush = true;
                }

                if (!shouldPush)
                {
                    shouldPush = k > 0.0f;
                }

                if (shouldPush)
                {
                    ArenaBrain::RecordDecision(ai, int(state), nextAction->getName(), actionNode->getName(), "queued", pushType, k);
                    LogAction("PUSH:%s - %f (%s)", actionNode->getName().c_str(), k, pushType);
                    queue.Push(new ActionBasket(actionNode, k, skipPrerequisites, event, multipliersApplied));
                    pushed = true;
                }
                else
                {
                    delete actionNode;
                }

                delete nextAction;
            }
            else
                break;
        }
        delete[] actions;
    }
    return pushed;
}

ActionResult Engine::ExecuteAction(const std::string& name, Event& event)
{
    ActionResult actionResult = ACTION_RESULT_UNKNOWN;
    ActionNode* actionNode = CreateActionNode(name);
    if (actionNode)
    {
        auto pmo1 = sPerformanceMonitor.start(PERF_MON_ACTION, name, ai);
        Action* action = InitializeAction(actionNode);
        if (action)
        {
            auto pmo2 = sPerformanceMonitor.start(PERF_MON_ACTION, "isUseful", ai);
            bool isUseful = action->isUseful();
            pmo2.reset();
            
            if (isUseful)
            {
                auto pmo3 = sPerformanceMonitor.start(PERF_MON_ACTION, "isPossible", ai);
                bool isPossible = action->isPossible();
                pmo3.reset();

                if (isPossible)
                {
                    action->MakeVerbose(event.getOwner() != nullptr);
                    auto pmo4 = sPerformanceMonitor.start(PERF_MON_ACTION, "Execute", ai);
                    bool executionResult = ListenAndExecute(action, event);
                    pmo4.reset();

                    MultiplyAndPush(action->getContinuers(), 0.0f, false, event, "default");
                    actionResult = executionResult ? ACTION_RESULT_OK : ACTION_RESULT_FAILED;
                }
                else
                {
                    actionResult = ACTION_RESULT_IMPOSSIBLE;
                }
            }
            else
            {
                actionResult = ACTION_RESULT_USELESS;
            }
        }
        ArenaBrain::RecordDecision(ai, int(state), name, actionNode->getName(), "direct_action", std::to_string(int(actionResult)));
        delete actionNode;
    }

    return actionResult;
}

bool Engine::CanExecuteAction(const std::string& name, bool isUseful, bool isPossible)
{
    bool result = true;
    ActionNode* actionNode = CreateActionNode(name);
    if (actionNode)
    {
        Action* action = InitializeAction(actionNode);
        if (action)
        {
            if (isUseful)
            {
                result &= action->isUseful();
            }

            if (isPossible)
            {
                result &= action->isPossible();
            }
        }

        delete actionNode;
    }

    return result;
}

void Engine::addStrategy(const std::string& name)
{
    removeStrategy(name, initMode);

    Strategy* strategy = aiObjectContext->GetStrategy(name);
    if (strategy)
    {
        std::set<std::string> siblings = aiObjectContext->GetSiblingStrategy(name);
        for (std::set<std::string>::iterator i = siblings.begin(); i != siblings.end(); i++)
        {
            removeStrategy(*i, initMode);
        }

        LogAction("S:+%s", strategy->getName().c_str());
        strategies[strategy->getName()] = strategy;
        strategy->OnStrategyAdded(state);
    }

    if(!initMode)
    {
        Init();
    }
}

void Engine::addStrategies(std::string first, ...)
{
	addStrategy(first);

	va_list vl;
	va_start(vl, first);

	const char* cur;
	do
	{
		cur = va_arg(vl, const char*);
		if (cur)
			addStrategy(cur);
	}
	while (cur);

	va_end(vl);
}

bool Engine::removeStrategy(const std::string& name, bool init)
{
    std::map<std::string, Strategy*>::iterator i = strategies.find(name);
    if (i == strategies.end())
        return false;

    LogAction("S:-%s", name.c_str());
    i->second->OnStrategyRemoved(state);
    strategies.erase(i);

    if (init)
    {
        Init();
    }
    
    return true;
}

void Engine::removeAllStrategies()
{
    strategies.clear();
    Init();
}

void Engine::toggleStrategy(const std::string& name)
{
    if (!removeStrategy(name))
        addStrategy(name);
}

bool Engine::HasStrategy(const std::string& name)
{
    return strategies.find(name) != strategies.end();
}

Strategy* Engine::GetStrategy(const std::string& name) const
{
    auto i = strategies.find(name);
    if (i != strategies.end())
    {
        return i->second;
    }

    return nullptr;
}

bool Engine::AllowsTrashCooldown(SpellEntry const& spell) const
{
    return std::any_of(strategies.begin(), strategies.end(), [&](auto const& entry)
    {
        return entry.second->AllowsTrashCooldown(spell);
    });
}

void Engine::ProcessTriggers(bool minimal)
{
    bool const preparingToRest = state == BotState::BOT_STATE_NON_COMBAT && !minimal &&
        aiObjectContext->GetValue<bool>("should drink")->Get();
    // Triggers such as RaidTrashCcTrigger can call ChangeStrategy() during Check(),
    // which triggers Engine::Init() -> Engine::Reset() and deletes/clears `triggers`
    // mid-iteration. Re-run once from the rebuilt list if `triggersVersion` changes.
    for (int pass = 0; pass < 2; ++pass)
    {
        uint64 const version = triggersVersion;
        bool rebuilt = false;
        for (std::list<TriggerNode*>::iterator i = triggers.begin(); i != triggers.end(); i++)
        {
            TriggerNode* node = *i;
            if (!node)
                continue;

            Trigger* trigger = node->getTrigger();
            if (!trigger)
            {
                trigger = aiObjectContext->GetTrigger(node->getName());
                node->setTrigger(trigger);
            }
            if (!trigger)
                continue;

            // Recheck buffs before resting, even between their normal trigger intervals.
            // The queued action still passes its ordinary usefulness and native cast checks.
            bool const checkRestBuff = preparingToRest && dynamic_cast<BuffTrigger*>(trigger);
            if (testMode || trigger->IsAlreadyTriggered() || checkRestBuff || trigger->needCheck())
            {
                if (minimal && node->getFirstRelevance() < 100)
                    continue;
                // getName() returns a copy; only pay for it while the perf monitor is collecting.
                auto pmo = PerformanceMonitor::IsEnabled() ? sPerformanceMonitor.start(PERF_MON_TRIGGER, trigger->getName(), ai) : nullptr;
                Event event = trigger->Check();
                if (triggersVersion != version)
                {
                    rebuilt = true;
                    break;
                }

#ifdef PLAYERBOT_ELUNA
                // used by eluna    
                if (Eluna* e = ai->GetBot()->GetEluna())
                    e->OnTriggerCheck(ai, trigger->getName(), !event ? false : true);
                if (triggersVersion != version)
                {
                    rebuilt = true;
                    break;
                }
#endif

                if (!event)
                    continue;

                MultiplyAndPush(node->getHandlers(), 0.0f, false, event, "trigger");
                if (triggersVersion != version)
                {
                    rebuilt = true;
                    break;
                }
                LogAction("T:%s", trigger->getName().c_str());
            }
        }
        if (!rebuilt)
            break;
    }

    for (std::list<TriggerNode*>::iterator i = triggers.begin(); i != triggers.end(); i++)
    {
        Trigger* trigger = (*i)->getTrigger();
        if (trigger) trigger->Reset();
    }
}

void Engine::PushDefaultActions()
{
    for (std::map<std::string, Strategy*>::iterator i = strategies.begin(); i != strategies.end(); i++)
    {
        Strategy* strategy = i->second;
        MultiplyAndPush(strategy->getDefaultActions(state), 0.0f, false, Event(), "default");
    }
}

std::string Engine::ListStrategies()
{   
    std::string s;
    if (strategies.empty())
        return s;

    for (std::map<std::string, Strategy*>::iterator i = strategies.begin(); i != strategies.end(); i++)
    {
        s.append(i->first);
        s.append(", ");
    }
    return s.substr(0, s.length() - 2);
}

std::list<std::string_view> Engine::GetStrategies()
{
    std::list<std::string_view> result;
    for (const auto& strategy : strategies)
    {
        result.push_back(strategy.first);
    }
    return result;
}

void Engine::PushAgain(ActionNode* actionNode, float relevance, const Event& event)
{
    NextAction** nextAction = new NextAction*[2];
    nextAction[0] = new NextAction(actionNode->getName(), relevance);
    nextAction[1] = NULL;
    MultiplyAndPush(nextAction, relevance, true, event, "again", true);
    delete actionNode;
}

bool Engine::ContainsStrategy(StrategyType type)
{
	for (std::map<std::string, Strategy*>::iterator i = strategies.begin(); i != strategies.end(); i++)
	{
		Strategy* strategy = i->second;
		if (strategy->GetType() & type)
			return true;
	}
	return false;
}

Action* Engine::InitializeAction(ActionNode* actionNode)
{
    Action* action = actionNode->getAction();
    if (!action)
    {
        action = aiObjectContext->GetAction(actionNode->getName());
        actionNode->setAction(action);
    }

    if (action)
    {
        action->SetReaction(false);
    }

    return action;
}

bool Engine::ListenAndExecute(Action* action, Event& event)
{
    bool actionExecuted = false;
    Action* prevExecutedAction = lastExecutedAction;
    if (actionExecutionListeners.Before(action, event))
    {
        ai->SetLastEvent(event);
        actionExecuted = actionExecutionListeners.AllowExecution(action, event) ? action->Execute(event) : true;
        if (actionExecuted)
        {
            ai->SetActionDuration(action);
            lastExecutedAction = action;
        }
    }

    std::string lastActionName = prevExecutedAction ? prevExecutedAction->getName() : "";
    if (sPlayerbotAIConfig.CanLogAction(ai, action->getName(), true, lastActionName))
    {
        std::ostringstream out;
        out << "do: ";
        out << action->getName();
        if (actionExecuted)
            out << " 1 (";
        else
            out << " 0 (";

        out << std::fixed << std::setprecision(2);
        out << action->getRelevance() << ")";

        if(!event.getSource().empty())
            out << " [" << event.getSource() << "]";

        if (actionExecuted)
        {
            const uint32 actionDuration = action->GetDuration();
            if (actionDuration > 0)
            {
                out << " (duration: " << ((float)actionDuration / static_cast<float>(IN_MILLISECONDS)) << "s)";
            }
        }

        ai->TellPlayerNoFacing(ai->GetMaster() ? ai->GetMaster() : ai->GetBot(), out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, false);
    }

    if (ai->HasStrategy("debug threat", BotState::BOT_STATE_NON_COMBAT))
    {
        std::ostringstream out;
        AiObjectContext* context = ai->GetAiObjectContext();

        float deltaThreat = LOG_AI_VALUE(float, "my threat::current target")->GetDelta(5.0f);

        float currentThreat = AI_VALUE2(float, "my threat", "current target");
        float tankThreat = AI_VALUE2(float, "tank threat", "current target");
        float relThreat = AI_VALUE2(uint8, "threat", "current target");

        out << "threat: " << int32(currentThreat)<< "+" << int32(deltaThreat) << " / " << int32(tankThreat) << " ||| " << relThreat;

        ai->TellPlayerNoFacing(ai->GetMaster() ? ai->GetMaster() : ai->GetBot(), out);
    }

    actionExecuted = actionExecutionListeners.OverrideResult(action, actionExecuted, event);
    actionExecutionListeners.After(action, actionExecuted, event);
    return actionExecuted;
}

void Engine::LogAction(const char* format, ...)
{
    char buf[1024];

    va_list ap;
    va_start(ap, format);
    vsprintf(buf, format, ap);
    va_end(ap);
    lastAction += "|";
    lastAction += buf;
    if (lastAction.size() > 512)
    {
        lastAction = lastAction.substr(512);
        size_t pos = lastAction.find("|");
        lastAction = (pos == std::string::npos ? "" : lastAction.substr(pos));
    }

    if (testMode)
    {
        FILE* file = fopen("test.log", "a");
        fprintf(file, "%s",buf);
        fprintf(file, "\n");
        fclose(file);
    }
    else
    {
        Player* bot = ai->GetBot();
        if (sPlayerbotAIConfig.logInGroupOnly && !bot->GetGroup())
            return;

        sLog.outDetail( "%s %s", bot->GetName(), buf);
    }
}

void Engine::ChangeStrategy(const std::string& names)
{
    std::vector<std::string> splitted = split(names, ',');
    for (std::vector<std::string>::iterator i = splitted.begin(); i != splitted.end(); i++)
    {
        const char* name = i->c_str();
        switch (name[0])
        {
            case '+':
            {
                addStrategy(name+1);
                break;
            }
            case '-':
            {
                removeStrategy(name+1);
                break;
            }
            case '~':
            {
                toggleStrategy(name+1);
                break;
            }
        }
    }
}

void Engine::PrintStrategies(Player* requester, const std::string& engineType)
{
    // Previous implementation (kept for reference; replaced by part-wise sending below):
    // std::string engineStrategies = engineType;
    // engineStrategies.append(" Strategies: ");
    // engineStrategies.append(ListStrategies());
    // ai->TellPlayer(requester, engineStrategies, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, true);

    // A long list used to be cut by TellPlayerNoFacing at an arbitrary ", ", so the add-on only
    // kept the first whisper and lost late-sorted names such as the totem strategies. Send the
    // list in parts we control: the first starts "<Engine> Strategies: ", the others start
    // "<Engine> Strategies+: " (the add-on appends them). Each part stays under the chat limit.
    static const size_t maxPartLength = 200;
    const std::string names = ListStrategies();
    const std::string head = engineType + " Strategies: ";
    const std::string cont = engineType + " Strategies+: ";

    size_t pos = 0;
    bool first = true;
    do
    {
        const std::string& prefix = first ? head : cont;
        const size_t room = maxPartLength - prefix.size();
        size_t end = names.size();
        if (names.size() - pos > room)
        {
            size_t cut = names.rfind(", ", pos + room);
            if (cut == std::string::npos || cut <= pos)
                cut = pos + room;
            end = cut;
        }

        ai->TellPlayer(requester, prefix + names.substr(pos, end - pos), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, true);

        pos = end;
        if (pos < names.size() && names.compare(pos, 2, ", ") == 0)
            pos += 2;
        first = false;
    } while (pos < names.size());
}

void Engine::LogValues()
{
    if (testMode)
        return;

    Player* bot = ai->GetBot();
    if (sPlayerbotAIConfig.logInGroupOnly && !bot->GetGroup())
        return;

    std::string text = ai->GetAiObjectContext()->FormatValues();
    sLog.outDebug( "Values for %s: %s", bot->GetName(), text.c_str());
}
