
#include "playerbot/playerbot.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/PullStrategy.h"
#include "playerbot/strategy/values/AttackersValue.h"
#include "PullActions.h"
#include "playerbot/strategy/values/PositionValue.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "playerbot/strategy/generic/MagtheridonDungeonHelpers.h"
#include "playerbot/strategy/generic/TempestKeepHelpers.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "playerbot/strategy/generic/OfftankStrategy.h"
#include "playerbot/strategy/generic/RaidMisdirectionPolicy.h"
#include "Groups/Group.h"
#include "Movement/MoveSpline.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <vector>

using namespace ai;

bool PullRequestAction::Execute(Event& event)
{
    if (GruulsLair::GruulRequestPull(ai,event.getOwner() ? event.getOwner() : GetMaster()))
        return true;
    // The council owns the whole raid's pull, including caster specialists.
    // This precedes the per-class PullStrategy/selection requirement.
    if (GruulsLair::MaulgarRequestPull(ai))
        return true;
    // 27 Oct 2026: Magtheridon's channelers need no target; every staged tank
    // attacks its assigned channelers at once.
    // Before (13 Nov 2026):
    // if (Magtheridon::MagRequestPull(ai, event.getOwner() ? event.getOwner() : GetMaster()))
    // 13 Nov 2026: refused while a Hellfire Warder lives; "pull force" overrides.
    if (Magtheridon::MagRequestPull(ai, event.getOwner() ? event.getOwner() : GetMaster(), event.getParam() == "force"))
        return true;
    // 2026-11-22: Al'ar needs no target: one elected bot pulls him (positions or not).
    if (TempestKeep::AlarRequestPull(ai, event.getOwner() ? event.getOwner() : GetMaster()))
        return true;
    // 2026-11-30: after Morogrim "positions", "pull" (no target) sends the elected puller.
    if (Serpentshrine::MorogrimRequestPull(ai, event.getOwner() ? event.getOwner() : GetMaster()))
        return true;
    // 2026-12-02: "pull" on Hydross sends the elected frost tank only.
    if (Serpentshrine::HydrossRequestPull(ai, event.getOwner() ? event.getOwner() : GetMaster()))
        return true;
    PullStrategy* strategy = PullStrategy::Get(ai);
    if (!strategy)
    {
        return false;
    }

    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();

    Unit* target = GetTarget(event);
    if (!target)
    {
        ai->TellPlayerNoFacing(requester, "You have no target");
        return false;
    }

    const float maxPullDistance = sPlayerbotAIConfig.reactDistance * 3;

    // AiPlayerbot.TankPullLogic: a real player's pull splits tank bots over the
    // commanded pack (maintank pulls skull, other tanks pull nearby free mobs).
    const bool tankPullLogic = event.getOwner() && event.getOwner()->isRealPlayer() && IsTankPullLogicActive(ai);
    if (tankPullLogic)
    {
        target = SelectTankPullLogicTarget(ai, target, [this, strategy, maxPullDistance](Unit* unit)
        {
            return unit->GetDistance(bot) <= maxPullDistance && !IsOfftankSkullTarget(ai, unit) &&
                AttackersValue::IsValid(unit, bot, nullptr, false) && strategy->CanDoPullAction(unit);
        }, "pull");
        if (!target)
        {
            ai->TellPlayerNoFacing(requester, "No free tank target to pull near that target");
            return false;
        }
    }

    const float distanceToPullTarget = target->GetDistance(ai->GetBot());
    if (distanceToPullTarget > maxPullDistance)
    {
        ai->TellPlayerNoFacing(requester, "The target is too far away");
        return false;
    }

    if (!AttackersValue::IsValid(target, bot, nullptr, false))
    {
        ai->TellPlayerNoFacing(requester, "The target can't be pulled");
        return false;
    }

    if (!strategy->CanDoPullAction(target))
    {
        std::ostringstream out; out << "Can't perform pull action '" << strategy->GetPullActionName() << "'";
        ai->TellPlayerNoFacing(requester, out.str());
        return false;
    }

    //Set position to return to after pulling.
    PositionMap& posMap = AI_VALUE(PositionMap&, "position");
    PositionEntry pullPosition = posMap["pull"];

    pullPosition.Set(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), bot->GetMapId());
    posMap["pull"] = pullPosition;

    const bool wakeFeralTank = ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT) &&
        ai->CanWakeForExplicitAttack();
    // After the pull spell lands, PullAction turns this into the commanded attack
    // target so tank target selection stays on the pulled pack mob (not skull).
    SET_AI_VALUE2(bool, "manual bool", "tank pull logic pull", tankPullLogic);
    strategy->RequestPull(target);

    // Force change combat state to have a faster reaction time
    ai->OnCombatStarted();

    // Cancel a superseded idle/follow wait, just as explicit attack does.
    if (wakeFeralTank && ai->CanWakeForExplicitAttack())
        ai->ForceImmediateInternalUpdate();

    return true;
}

Unit* PullMyTargetAction::GetTarget(Event& event)
{
    Unit* target = nullptr;

    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    if (event.getSource() == "attack anything")
    {
        ObjectGuid guid = event.getObject();
        target = ai->GetCreature(guid);
    }
    else if (requester)
    {
        target = ai->GetUnit(requester->GetSelectionGuid());
    }

    return target;
}

Unit* PullRTITargetAction::GetTarget(Event& event)
{
    return AI_VALUE(Unit*, "rti target");
}

bool PullStartAction::Execute(Event& event)
{
    bool result = false;
    PullStrategy* strategy = PullStrategy::Get(ai);
    if (strategy)
    {
        Unit* target = strategy->GetTarget();
        if (target)
        {
            if (strategy->GetPreActionName().empty())
                result = true;
            else
            {
                std::string const& preActionName = strategy->GetPreActionName();
                result = ai->DoSpecificAction(preActionName, event, true);

                // A tank that is already in the required pull form (for
                // example Bear Form) has no useful form action to execute.
                // That is a completed setup condition, not a failed pull.
                // Treat it as ready so the pull action is scheduled instead
                // of waiting until the pull timeout expires.
                if (!result)
                {
                    Action* preAction = ai->GetAiObjectContext()->GetAction(preActionName);
                    result = preAction && !preAction->isUseful();
                }

                if (result)
                {
                    // Do not replace the form action's short movement wakeup
                    // with the legacy three-second pre-pull setup wait.
                    const bool bearSetup = ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT) &&
                        (preActionName == "dire bear form" || preActionName == "bear form");
                    SetDuration(bearSetup ? sPlayerbotAIConfig.reactDelay : 3000);
                }
            }

            // Set the pet on passive mode during the pull
            Pet* pet = bot->GetPet();
            if (pet)
            {
                UnitAI* creatureAI = ((Creature*)pet)->AI();
                if (creatureAI)
                {
                    strategy->SetPetReactState(creatureAI->GetReactState());
                    creatureAI->SetReactState(REACT_PASSIVE);
                }
            }

            // Before:
            // strategy->OnPullStarted();
            // (intermediate attempt, 2026-09-01: gated on setup success)
            // if (result)
            //     strategy->OnPullStarted();
            // OnPullStarted() clears pendingToStart, which is the only
            // condition of PullStartTrigger::IsActive(). The trigger chain
            // [pull start, pull action] cannot retry the cast on later AI
            // ticks because Engine::ExecuteAction rejects "pull action" at
            // the isUseful/isPossible stage when the pull spell is
            // transiently not ready (global cooldown from a form shift),
            // so PullAction::Execute - and any re-arm inside it - is never
            // reached. Therefore: when the pre-pull setup succeeded but the
            // pull spell is currently SPELL_FAILED_NOT_READY, leave
            // pendingToStart armed so PullStartTrigger retries on the next
            // AI ticks until the global cooldown expires. Retries are
            // bounded by the pull timeout through the "pull end" trigger
            // (pullStartTime is set by RequestPull at request time). Any
            // other cast failure is permanent for this tick; only a
            // genuinely completed setup marks the pull as started.
            if (result)
            {
                bool spellReady = true;
                std::string pullSpell = strategy->GetSpellName();
                Unit* pullTarget = strategy->GetTarget();
                if (!pullSpell.empty() && pullTarget)
                {
                    SpellCastResult castResult = SPELL_CAST_OK;
                    if (!ai->CanCastSpell(pullSpell, pullTarget, 1, nullptr, true, false, false, &castResult) &&
                        castResult == SPELL_FAILED_NOT_READY)
                    {
                        spellReady = false;
                    }
                }

                if (spellReady)
                    strategy->OnPullStarted();
            }
        }
    }

    return result;
}


NextAction** PullStartAction::getContinuers()
{
    PullStrategy* pull = PullStrategy::Get(ai);
    if (ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT) &&
        ai->HasAnyAuraOf(bot, "bear form", "dire bear form", nullptr) &&
        pull && pull->IsPullPendingToStart() && pull->HasTarget())
    {
        // Direct pre-actions have their continuers demoted by ExecuteAction.
        // Queue here through DoNextAction at normal priority, so the tank can
        // approach pull range while its feral spell waits for the form GCD.
        return NextAction::array(0, new NextAction("reach pull", ACTION_MOVE + 2), nullptr);
    }
    return Action::getContinuers();
}

PullAction::PullAction(PlayerbotAI* ai, std::string name) : CastSpellAction(ai, name)
{
    InitPullAction();
}

bool PullAction::Execute(Event& event)
{
    InitPullAction();

    PullStrategy* strategy = PullStrategy::Get(ai);
    if (strategy)
    {
        Unit* target = strategy->GetTarget();
        if (target)
        {
            // Check if we are on pull range
            const float distanceToTarget = target->GetDistance(bot);
            if (distanceToTarget <= strategy->GetRange())
            {
                if (sServerFacade.isMoving(bot))
                {
                    // Force stop
                    ai->StopMoving();
                    strategy->RequestPull(target, false);
                    return false;
                }

                std::string actionName = strategy->GetPullActionName();

                // Execute the pull action
                SET_AI_VALUE(Unit*, "current target", GetTarget());
                if (ai->DoSpecificAction(actionName, event, true))
                {
                    if (AI_VALUE2(bool, "manual bool", "tank pull logic pull"))
                    {
                        SET_AI_VALUE(ObjectGuid, "commanded attack target", target->GetObjectGuid());
                        SET_AI_VALUE2(bool, "manual bool", "tank pull logic pull", false);
                    }
                    strategy->ExtendPullTime(); //extend pull timer to walk back without re-arming pull start.
                    return true;
                }
                else
                {
                    // Before:
                    // else
                    //     return false;
                    // A pull spell that failed while the target was already
                    // inside pull range returned false without re-arming the
                    // pull. "pull start" had already cleared pendingToStart,
                    // so no trigger ever retried and the pull died silently.
                    // This hit feral druids on pullcc: the pre-pull "dire bear
                    // form" shift consumed the global cooldown and the
                    // same-tick "faerie fire (feral)" cast was rejected as not
                    // ready (trace 2026-09-01, Ikpi, seq 223536-223541).
                    // Re-arm without resetting the pull time so the normal
                    // "pull start" trigger chain retries on later AI ticks,
                    // after the global cooldown has expired. The standard
                    // pull timeout (PullStrategy::GetMaxPullTime) bounds the
                    // retries. When the target is out of range this is
                    // redundant with the RequestPull call below, which is
                    // harmless.
                    strategy->RequestPull(target, false);
                    return false;
                }
            }
            else
            {
                // Retry the reach pull action
                strategy->RequestPull(target, false);

                // Before:
                // (comment only, no action - the pull was re-armed but the
                // tank never moved toward the target, so an out-of-range
                // pull stalled until the pull timeout)
                // After (2026-09-02): actively close the distance to the
                // pull target so the next attempt can cast the pull spell.
                ai->DoSpecificAction("reach pull", event, true);
            }
        }
    }

    return false;
}

bool PullAction::isPossible()
{
    InitPullAction();

    PullStrategy* strategy = PullStrategy::Get(ai);
    if (strategy)
    {
        std::string spellName = strategy->GetSpellName();
        Unit* target = strategy->GetTarget();
        if (!spellName.empty() && target)
        {
            if (!ai->CanCastSpell(spellName, target, true, nullptr, true))
            {
                return false;
            }
        }
    }

    return true;
}

void PullAction::InitPullAction()
{
    // Get the pull action spell name from the strategy
    PullStrategy* strategy = PullStrategy::Get(ai);
    if (strategy)
    {
        std::string spellName = strategy->GetSpellName();
        if (!spellName.empty())
        {
            SetSpellName(spellName);

            float spellRange;
            if (ai->GetSpellRange(spellName, &spellRange))
            {
                range = spellRange;
            }
        }
    }
}

bool PullEndAction::Execute(Event& event)
{
    SET_AI_VALUE2(bool, "manual bool", "pullcc active", false);
    RESET_AI_VALUE2(time_t, "manual time", "pullcc deadline");
    PullStrategy* strategy = PullStrategy::Get(ai);
    if (strategy)
    {
        // Restore the pet react state
        Pet* pet = bot->GetPet();
        if (pet)
        {
            UnitAI* creatureAI = ((Creature*)pet)->AI();
            if (creatureAI)
            {
                creatureAI->SetReactState(strategy->GetPetReactState());
                Unit* target = AI_VALUE(Unit*, "current target");
                if (creatureAI->GetReactState() != REACT_PASSIVE && target)
                    creatureAI->AttackStart(target);
            }
        }

        // Remove the saved pull position
        AiObjectContext* context = ai->GetAiObjectContext();
        PositionMap& posMap = AI_VALUE(PositionMap&, "position");
        PositionEntry stayPosition = posMap["pull"];
        if (stayPosition.isSet())
        {
            posMap.erase("pull");
        }

        strategy->OnPullEnded();
        return true;
    }

    return false;
}

namespace
{
    constexpr float PULL_HUNTER_MAX_DISTANCE = 220.0f;
    constexpr time_t PULL_HUNTER_MIN_TIMEOUT_SECONDS = 35;
    constexpr time_t PULL_HUNTER_MD_GRACE_SECONDS = 2;
    constexpr uint32 SPELL_ASPECT_OF_THE_CHEETAH = 5118;

    char const* const PULL_HUNTER_SHOTS[] = {
        "arcane shot",
        "distracting shot",
        "concussive shot",
        "serpent sting",
        "auto shot"
    };

    float SnapPullHunterGroundZ(Map const* map, float x, float y, float baseZ)
    {
        if (!map)
            return baseZ;
        float const groundZ = map->GetHeight(x, y, baseZ + 2.0f);
        if (std::isfinite(groundZ) && groundZ > INVALID_HEIGHT && std::abs(groundZ - baseZ) <= 20.0f)
            return groundZ;
        return baseZ;
    }

    bool IsPullHunterSplineOnCourse(Player const* bot, float destX, float destY, float arriveTolerance = 3.0f)
    {
        if (!bot || !bot->movespline || bot->movespline->Finalized())
            return false;

        if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() != POINT_MOTION_TYPE)
            return false;

        G3D::Vector3 const splineDest = bot->movespline->FinalDestination();
        float const splineDistToGoal = std::hypot(destX - splineDest.x, destY - splineDest.y);
        if (splineDistToGoal <= arriveTolerance)
            return true;

        float const remToGoal = std::hypot(destX - bot->GetPositionX(), destY - bot->GetPositionY());
        float const splineRem = std::hypot(splineDest.x - bot->GetPositionX(), splineDest.y - bot->GetPositionY());
        return splineRem > 1.0f && splineDistToGoal < remToGoal - 1.0f;
    }

    bool IsPullHunterSplineLeavingTarget(Player const* bot, Unit const* target, float safeDist)
    {
        if (!bot || !target || !bot->movespline || bot->movespline->Finalized())
            return false;

        if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() != POINT_MOTION_TYPE)
            return false;

        G3D::Vector3 const splineDest = bot->movespline->FinalDestination();
        float const splineRem = std::hypot(splineDest.x - bot->GetPositionX(), splineDest.y - bot->GetPositionY());
        float const destDistFromTarget = std::hypot(splineDest.x - target->GetPositionX(), splineDest.y - target->GetPositionY());
        return splineRem > 0.5f && destDistFromTarget >= safeDist;
    }

    Unit* GetStoredPullHunterUnit(PlayerbotAI* ai, char const* key)
    {
        if (!ai)
            return nullptr;
        std::string const raw = ai->GetAiObjectContext()->GetValue<std::string>("manual string", key)->Get();
        if (raw.empty())
            return nullptr;
        uint64 const guidVal = std::strtoull(raw.c_str(), nullptr, 10);
        return guidVal ? ai->GetUnit(ObjectGuid(guidVal)) : nullptr;
    }

    void EnsurePullHunterDruidBearForm(Player* tank, bool enterCombat)
    {
        if (!tank || tank->isRealPlayer() || !tank->IsAlive() || tank->getClass() != CLASS_DRUID)
            return;

        PlayerbotAI* tankAi = tank->GetPlayerbotAI();
        if (!tankAi)
            return;

        if (tank->IsMounted())
            tankAi->Unmount();

        if (!tankAi->HasAnyAuraOf(tank, "bear form", "dire bear form", nullptr))
        {
            char const* formName = tankAi->HasSpell("dire bear form") ? "dire bear form" :
                (tankAi->HasSpell("bear form") ? "bear form" : nullptr);
            if (formName)
            {
                tankAi->CastSpell(formName, tank);
                GroupBotTrace::LogReason(tankAi, "pullhunter", "shift_bear_form", tank,
                    std::string("form=") + formName + ";combat=" + (enterCombat ? "1" : "0"));
            }
        }

        if (enterCombat)
        {
            tankAi->OnCombatStarted();
            tankAi->ForceImmediateInternalUpdate();
        }
    }

    Player* ResolvePullHunterTank(Player* requester, Group* group)
    {
        if (!requester || !group)
            return nullptr;

        auto isValidTankMember = [&](Player* member) -> bool
        {
            return member && member->IsAlive() && member->IsInWorld() && member->GetMapId() == requester->GetMapId();
        };

        ObjectGuid const nativeMain = group->GetMainTankGuid();
        if (!nativeMain.IsEmpty())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (member && member->GetObjectGuid() == nativeMain && isValidTankMember(member))
                    return member;
            }
        }

        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (isValidTankMember(member) && ai::IsMaintank(member->GetPlayerbotAI()))
                return member;
        }

        Player* bestTank = nullptr;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!isValidTankMember(member) || !PlayerbotAI::IsTank(member))
                continue;
            if (!bestTank || member->GetMaxHealth() > bestTank->GetMaxHealth() ||
                (member->GetMaxHealth() == bestTank->GetMaxHealth() &&
                 member->GetObjectGuid().GetCounter() < bestTank->GetObjectGuid().GetCounter()))
            {
                bestTank = member;
            }
        }

        return bestTank;
    }

    std::string SelectPullHunterShot(PlayerbotAI* ai, float& maxRange, float& minRange)
    {
        maxRange = 35.0f;
        minRange = 5.0f;
        if (!ai)
            return "auto shot";

        for (char const* shot : PULL_HUNTER_SHOTS)
        {
            if (!ai->HasSpell(shot))
                continue;
            float spellMax = 0.0f;
            float spellMin = 0.0f;
            if (ai->GetSpellRange(shot, &spellMax, &spellMin) && spellMax > 0.0f)
            {
                maxRange = spellMax;
                minRange = spellMin;
            }
            return shot;
        }

        return "auto shot";
    }

    bool IsEligiblePullHunterBot(Player* member, Player* requester)
    {
        if (!member || !requester || member->isRealPlayer() || !member->IsAlive() || !member->IsInWorld() ||
            member->GetMapId() != requester->GetMapId() || member->getClass() != CLASS_HUNTER)
            return false;

        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        if (!memberAi || !memberAi->GetSecurity()->CheckLevelFor(PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, requester))
            return false;

        if (!member->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED))
            return false;

        if (!member->HasSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION))
            return false;

        return member->IsSpellReady(RaidMisdirectionPolicy::SPELL_MISDIRECTION) ||
            member->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION);
    }

    Player* SelectPullHunterBot(Player* requester, Group* group, Unit* target, std::string& failureReason)
    {
        if (!requester || !group || !target)
        {
            failureReason = "No available hunter bot in the group.";
            return nullptr;
        }

        bool foundHunterWithWeapon = false;
        Player* bestHunter = nullptr;
        bool bestHasMd = false;
        float bestRange = -1.0f;
        float bestDist = 0.0f;

        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member->isRealPlayer() || !member->IsAlive() || !member->IsInWorld() ||
                member->GetMapId() != requester->GetMapId() || member->getClass() != CLASS_HUNTER)
                continue;

            PlayerbotAI* memberAi = member->GetPlayerbotAI();
            if (!memberAi || !memberAi->GetSecurity()->CheckLevelFor(PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, requester))
                continue;

            if (!member->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED))
                continue;

            foundHunterWithWeapon = true;
            if (!IsEligiblePullHunterBot(member, requester))
                continue;

            bool const hasMd = member->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION);
            float maxRange = 35.0f;
            float minRange = 5.0f;
            SelectPullHunterShot(memberAi, maxRange, minRange);
            float const dist = member->GetDistance(target);

            if (!bestHunter ||
                (hasMd && !bestHasMd) ||
                (hasMd == bestHasMd &&
                 (maxRange > bestRange + 0.1f ||
                  (std::abs(maxRange - bestRange) <= 0.1f &&
                   (dist < bestDist - 0.1f ||
                    (std::abs(dist - bestDist) <= 0.1f &&
                     member->GetObjectGuid().GetCounter() < bestHunter->GetObjectGuid().GetCounter()))))))
            {
                bestHunter = member;
                bestHasMd = hasMd;
                bestRange = maxRange;
                bestDist = dist;
            }
        }

        if (!bestHunter)
            failureReason = foundHunterWithWeapon
                ? "No hunter with Misdirection ready in the group."
                : "No available hunter bot in the group.";

        return bestHunter;
    }

    void ClearPullHunterInGroup(Group* group, uint32 mapId)
    {
        if (!group)
            return;

        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
            if (memberAi && member->GetMapId() == mapId)
                ai::ClearPullHunter(memberAi);
        }
    }

    bool ValidatePullHunterTarget(PlayerbotAI* ai, Player* requester, Unit* target, std::string& error)
    {
        if (!target)
        {
            error = "You have no target";
            return false;
        }

        Player* bot = ai->GetBot();
        if (!target->IsAlive() || !target->IsInWorld() || target->GetMapId() != bot->GetMapId() ||
            sServerFacade.UnitIsDead(target) || sServerFacade.IsFriendlyTo(target, bot) ||
            (PlayerbotAI::IsGroupMember(bot, target) && (!bot->duel || bot->duel->opponent != target)) ||
            target->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_NOT_ATTACKABLE_1 | UNIT_FLAG_UNTARGETABLE | UNIT_FLAG_UNINTERACTIBLE) ||
            target->HasAuraType(SPELL_AURA_SPIRIT_OF_REDEMPTION) || !bot->CanAttack(target) ||
            !AttackersValue::IsValid(target, bot, nullptr, false, false))
        {
            error = "The target can't be pulled";
            return false;
        }

        if (target->IsInCombat())
        {
            error = "The target is already in combat";
            return false;
        }

        float const maxPullDistance = std::max(PULL_HUNTER_MAX_DISTANCE, sPlayerbotAIConfig.reactDistance * 3.0f);
        if (requester->GetDistance(target) > maxPullDistance && bot->GetDistance(target) > maxPullDistance)
        {
            error = "The target is too far away";
            return false;
        }

        return true;
    }

    void ArmPullHunter(PlayerbotAI* hunterAi, Player* requester, Unit* target, Player* tank)
    {
        if (!hunterAi || !requester || !target || !tank)
            return;

        if (PullStrategy* pull = PullStrategy::Get(hunterAi))
            if (pull->HasTarget())
                pull->OnPullEnded();

        Player* hunter = hunterAi->GetBot();
        AiObjectContext* context = hunterAi->GetAiObjectContext();
        bool const hasMd = hunter->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION);
        float const distToTank = hunter->GetDistance(tank);
        float const distToTarget = hunter->GetDistance(target);
        time_t const timeoutSec = std::max<time_t>(
            PULL_HUNTER_MIN_TIMEOUT_SECONDS,
            static_cast<time_t>(std::ceil((distToTank + distToTarget) / 5.0f)) + 25);

        context->GetValue<bool>("manual bool", "pullhunter active")->Set(true);
        context->GetValue<time_t>("manual time", "pullhunter deadline")->Set(time(nullptr) + timeoutSec);
        context->GetValue<bool>("manual bool", "pullhunter md cast")->Set(hasMd);
        if (hasMd)
            context->GetValue<time_t>("manual time", "pullhunter md time")->Set(time(nullptr));
        else
            context->GetValue<time_t>("manual time", "pullhunter md time")->Reset();
        context->GetValue<std::string>("manual string", "pullhunter target guid")->Set(
            std::to_string(target->GetObjectGuid().GetRawValue()));
        context->GetValue<std::string>("manual string", "pullhunter tank guid")->Set(
            std::to_string(tank->GetObjectGuid().GetRawValue()));

        float maxRange = 35.0f;
        float minRange = 5.0f;
        SelectPullHunterShot(hunterAi, maxRange, minRange);

        std::ostringstream msg;
        msg << "Pulling " << target->GetName() << " (~" << static_cast<int>(std::floor(distToTarget + 0.5f))
            << " yd away) with Misdirection on " << tank->GetName()
            << " (max range " << static_cast<int>(std::floor(maxRange + 0.5f)) << " yd).";
        hunterAi->TellPlayerNoFacing(requester, msg.str(),
            PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false, true);

        GroupBotTrace::LogReason(hunterAi, "pullhunter", "armed", target,
            "tank=" + std::string(tank->GetName()) + ";dist=" + std::to_string(distToTarget) +
            ";max_range=" + std::to_string(maxRange) + ";timeout=" + std::to_string(timeoutSec));

        hunterAi->InterruptRest();
        hunterAi->ForceImmediateInternalUpdate();
    }
}

void ai::ClearPullHunter(PlayerbotAI* ai)
{
    if (!ai)
        return;

    AiObjectContext* context = ai->GetAiObjectContext();
    context->GetValue<bool>("manual bool", "pullhunter active")->Set(false);
    context->GetValue<bool>("manual bool", "pullhunter md cast")->Set(false);
    context->GetValue<time_t>("manual time", "pullhunter deadline")->Reset();
    context->GetValue<time_t>("manual time", "pullhunter md time")->Reset();
    context->GetValue<std::string>("manual string", "pullhunter target guid")->Set("");
    context->GetValue<std::string>("manual string", "pullhunter tank guid")->Set("");
}

bool ai::DispatchPullHunter(PlayerbotAI* receiverAi, Player& fromPlayer)
{
    if (!receiverAi)
        return false;

    Player* receiver = receiverAi->GetBot();
    Group* group = fromPlayer.GetGroup();
    if (!group || group != receiver->GetGroup())
        return false;

    if (!receiverAi->GetSecurity()->CheckLevelFor(PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, &fromPlayer))
        return false;

    time_t const dispatchTime = time(nullptr);
    if (receiverAi->GetAiObjectContext()->GetValue<time_t>("manual time", "pullhunter dispatch")->Get() == dispatchTime)
        return true;

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
        if (!memberAi || !member->IsAlive() || member->GetMapId() != receiver->GetMapId())
            continue;
        memberAi->GetAiObjectContext()->GetValue<time_t>("manual time", "pullhunter dispatch")->Set(dispatchTime);
    }

    ClearPullHunterInGroup(group, receiver->GetMapId());

    Unit* target = receiverAi->GetUnit(fromPlayer.GetSelectionGuid());
    std::string error;
    if (!ValidatePullHunterTarget(receiverAi, &fromPlayer, target, error))
    {
        receiverAi->TellPlayerNoFacing(&fromPlayer, error,
            PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false, true);
        return true;
    }

    Player* tank = ResolvePullHunterTank(&fromPlayer, group);
    if (!tank)
    {
        receiverAi->TellPlayerNoFacing(&fromPlayer, "No living tank in the group for Misdirection.",
            PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false, true);
        return true;
    }

    std::string failureReason;
    Player* hunter = SelectPullHunterBot(&fromPlayer, group, target, failureReason);
    if (!hunter)
    {
        receiverAi->TellPlayerNoFacing(&fromPlayer, failureReason,
            PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false, true);
        return true;
    }

    ArmPullHunter(hunter->GetPlayerbotAI(), &fromPlayer, target, tank);
    return true;
}

bool PullHunterAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    if (!requester)
        return false;

    Group* group = bot->GetGroup();
    if (!group || group != requester->GetGroup())
    {
        ai->TellPlayerNoFacing(requester, "pullhunter requires a party or raid with a tank.");
        return false;
    }

    if (bot->getClass() == CLASS_HUNTER && !bot->isRealPlayer() && bot->IsAlive())
    {
        if (!bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED))
        {
            ai->TellPlayerNoFacing(requester, "No ranged weapon equipped.");
            return false;
        }
        if (!bot->HasSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION) ||
            (!bot->IsSpellReady(RaidMisdirectionPolicy::SPELL_MISDIRECTION) &&
             !bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION)))
        {
            ai->TellPlayerNoFacing(requester, "Misdirection is not ready.");
            return false;
        }

        Unit* target = ai->GetUnit(requester->GetSelectionGuid());
        std::string error;
        if (!ValidatePullHunterTarget(ai, requester, target, error))
        {
            ai->TellPlayerNoFacing(requester, error);
            return false;
        }

        Player* tank = ResolvePullHunterTank(requester, group);
        if (!tank)
        {
            ai->TellPlayerNoFacing(requester, "No living tank in the group for Misdirection.");
            return false;
        }

        ClearPullHunterInGroup(group, bot->GetMapId());
        ArmPullHunter(ai, requester, target, tank);
        return true;
    }

    return DispatchPullHunter(ai, *requester);
}

bool PullHunterRetryTrigger::IsActive()
{
    return ai && ai->GetAiObjectContext()->GetValue<bool>("manual bool", "pullhunter active")->Get();
}

bool PullHunterRetryAction::isUseful()
{
    return ai && AI_VALUE2(bool, "manual bool", "pullhunter active");
}

bool PullHunterRetryAction::isPossible()
{
    return bot && bot->IsAlive();
}

bool PullHunterRetryAction::Execute(Event& event)
{
    if (!AI_VALUE2(bool, "manual bool", "pullhunter active"))
        return false;

    time_t const now = time(nullptr);
    time_t const deadline = AI_VALUE2(time_t, "manual time", "pullhunter deadline");
    Unit* target = GetStoredPullHunterUnit(ai, "pullhunter target guid");
    Player* tank = dynamic_cast<Player*>(GetStoredPullHunterUnit(ai, "pullhunter tank guid"));

    auto abortPull = [&](char const* reason) -> bool
    {
        GroupBotTrace::LogReason(ai, "pullhunter", reason, target);
        ai::ClearPullHunter(ai);
        ai->StopMoving();
        return false;
    };

    if (!bot->IsAlive() || !bot->IsInWorld())
        return abortPull("hunter_dead");
    if (deadline && now > deadline)
        return abortPull("timeout");
    if (!target || !target->IsAlive() || !target->IsInWorld() || target->GetMapId() != bot->GetMapId())
        return abortPull("target_invalid");
    if (target->IsInCombat())
    {
        if (tank && tank->IsAlive() && tank->IsInWorld() && tank->GetMapId() == bot->GetMapId())
            EnsurePullHunterDruidBearForm(tank, true);
        return abortPull("target_already_in_combat");
    }
    if (!tank || tank == bot || !tank->IsAlive() || !tank->IsInWorld() || tank->GetMapId() != bot->GetMapId())
        return abortPull("tank_invalid");

    if (bot->IsMounted())
        ai->Unmount();

    // Phase 1: cast Misdirection on the elected tank before moving to pull range/firing.
    if (!bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION))
    {
        bool const mdCast = AI_VALUE2(bool, "manual bool", "pullhunter md cast");
        if (mdCast && !bot->IsSpellReady(RaidMisdirectionPolicy::SPELL_MISDIRECTION))
        {
            time_t const mdTime = AI_VALUE2(time_t, "manual time", "pullhunter md time");
            if (mdTime && now <= mdTime + PULL_HUNTER_MD_GRACE_SECONDS)
            {
                SetDuration(sPlayerbotAIConfig.reactDelay);
                return true;
            }
            return abortPull("misdirection_expired_before_pull");
        }

        if (tank->IsMounted())
        {
            if (PlayerbotAI* tankAi = tank->GetPlayerbotAI())
                tankAi->Unmount();
            else
            {
                SetDuration(sPlayerbotAIConfig.reactDelay);
                return true;
            }
        }

        if (sServerFacade.GetDistance2d(bot, tank) > RaidMisdirectionPolicy::RANGE - 2.0f || !bot->IsWithinLOSInMap(tank))
        {
            if (!IsPullHunterSplineOnCourse(bot, tank->GetPositionX(), tank->GetPositionY(), 3.0f))
            {
                GroupBotTrace::LogReason(ai, "pullhunter", "moving_for_misdirection", tank);
                MoveTo(tank->GetMapId(), tank->GetPositionX(), tank->GetPositionY(), tank->GetPositionZ(), false, false, false, true);
            }
            SetDuration(sPlayerbotAIConfig.reactDelay);
            return true;
        }

        if (tank->HasAura(RaidMisdirectionPolicy::SPELL_ON_TANK))
        {
            if (Group* group = bot->GetGroup())
            {
                for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* member = ref->getSource();
                    if (!member || member == bot || member->isRealPlayer() || !member->IsAlive() ||
                        !member->IsInWorld() || member->GetMapId() != bot->GetMapId() ||
                        member->getClass() != CLASS_HUNTER ||
                        !member->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED) ||
                        !member->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION))
                        continue;

                    PlayerbotAI* otherAi = member->GetPlayerbotAI();
                    if (!otherAi)
                        continue;

                    Player* handoffRequester = (GetMaster() && GetMaster()->GetGroup() == group) ? GetMaster() : bot;
                    GroupBotTrace::LogReason(ai, "pullhunter", "handoff_active_md_hunter", member);
                    ai::ClearPullHunter(ai);
                    ArmPullHunter(otherAi, handoffRequester, target, tank);
                    return true;
                }
            }
            GroupBotTrace::LogReason(ai, "pullhunter", "waiting_tank_misdirection", tank);
            SetDuration(sPlayerbotAIConfig.reactDelay);
            return true;
        }

        SpellEntry const* mdSpell = sServerFacade.LookupSpellInfo(RaidMisdirectionPolicy::SPELL_MISDIRECTION);
        if (!mdSpell || bot->HasGCD(mdSpell) || bot->IsNonMeleeSpellCasted(false, false, true))
        {
            SetDuration(sPlayerbotAIConfig.reactDelay);
            return true;
        }

        if (sServerFacade.isMoving(bot))
            ai->StopMoving();

        bool const cast = ai->CastSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION, tank);
        if (!cast)
        {
            GroupBotTrace::LogReason(ai, "pullhunter", "misdirection_cast_retry", tank);
            SetDuration(sPlayerbotAIConfig.reactDelay);
            return true;
        }

        SET_AI_VALUE2(bool, "manual bool", "pullhunter md cast", true);
        SET_AI_VALUE2(time_t, "manual time", "pullhunter md time", now);
        GroupBotTrace::LogReason(ai, "pullhunter", "misdirection_cast", tank);
        EnsurePullHunterDruidBearForm(tank, false);

        // If the instant Misdirection aura has not attached yet, wait one short tick before advancing.
        if (!bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION))
        {
            SetDuration(sPlayerbotAIConfig.reactDelay);
            return true;
        }
    }

    // Phase 2: move to max ranged distance & LoS, then pull the target.
    float maxRange = 35.0f;
    float minRange = 5.0f;
    SelectPullHunterShot(ai, maxRange, minRange);

    float const dist = bot->GetDistance(target, true, DIST_CALC_COMBAT_REACH);
    bool const inLos = bot->IsWithinLOSInMap(target, true);

    if (!bot->IsInCombat() && dist > maxRange + 25.0f &&
        bot->HasSpell(SPELL_ASPECT_OF_THE_CHEETAH) && !bot->HasAura(SPELL_ASPECT_OF_THE_CHEETAH))
    {
        SpellEntry const* cheetahSpell = sServerFacade.LookupSpellInfo(SPELL_ASPECT_OF_THE_CHEETAH);
        if (cheetahSpell && !bot->HasGCD(cheetahSpell) && !bot->IsNonMeleeSpellCasted(false, false, true))
            ai->CastSpell(SPELL_ASPECT_OF_THE_CHEETAH, bot);
    }

    auto moveToTargetCoord = [&](float destX, float destY, float baseZ) -> bool
    {
        float const destZ = SnapPullHunterGroundZ(bot->GetMap(), destX, destY, baseZ);
        return MoveTo(target->GetMapId(), destX, destY, destZ, false, false, false, true);
    };

    auto stepTowardTarget = [&](float destX, float destY, float baseZ) -> bool
    {
        if (moveToTargetCoord(destX, destY, baseZ))
            return true;

        float const dx = destX - bot->GetPositionX();
        float const dy = destY - bot->GetPositionY();
        float const horizDist = std::hypot(dx, dy);
        if (horizDist <= 0.5f)
            return false;

        float const hop = std::min(40.0f, horizDist);
        float const scale = hop / horizDist;
        float const stepX = bot->GetPositionX() + dx * scale;
        float const stepY = bot->GetPositionY() + dy * scale;
        float const stepZ = SnapPullHunterGroundZ(bot->GetMap(), stepX, stepY,
            bot->GetPositionZ() + (baseZ - bot->GetPositionZ()) * scale);
        bot->GetMotionMaster()->MovePoint(target->GetMapId(), stepX, stepY, stepZ, FORCED_MOVEMENT_RUN, true);
        return true;
    };

    if (!inLos)
    {
        if (!IsPullHunterSplineOnCourse(bot, target->GetPositionX(), target->GetPositionY(), 3.0f))
        {
            GroupBotTrace::LogReason(ai, "pullhunter", "moving_for_los", target, "dist=" + std::to_string(dist));
            stepTowardTarget(target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());
        }
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    if (dist > maxRange - 0.5f)
    {
        float const desiredDist = std::max(minRange + 1.0f, maxRange - 1.5f);
        float const dx = target->GetPositionX() - bot->GetPositionX();
        float const dy = target->GetPositionY() - bot->GetPositionY();
        float const horizDist = std::sqrt(dx * dx + dy * dy);
        float destX = target->GetPositionX();
        float destY = target->GetPositionY();
        float baseZ = target->GetPositionZ();

        if (horizDist > 0.1f)
        {
            float const step = std::max(1.0f, dist - desiredDist);
            float const progress = std::min(1.0f, step / horizDist);
            destX = bot->GetPositionX() + dx * progress;
            destY = bot->GetPositionY() + dy * progress;
            baseZ = bot->GetPositionZ() + (target->GetPositionZ() - bot->GetPositionZ()) * progress;
        }

        if (!IsPullHunterSplineOnCourse(bot, destX, destY, 3.0f))
        {
            bool moved = false;
            if (horizDist > 0.1f)
                moved = moveToTargetCoord(destX, destY, baseZ);

            if (!moved)
                stepTowardTarget(target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());

            GroupBotTrace::LogReason(ai, "pullhunter", "approaching_max_range", target,
                "dist=" + std::to_string(dist) + ";max_range=" + std::to_string(maxRange));
        }

        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    // Resolve the actual ready shot and verify exact server Spell::CheckCast range (handles deadzone/bounding radius).
    std::string chosenShot;
    bool outOfRange = false;
    bool tooClose = false;
    bool needLos = false;
    bool waitingForGcdShot = false;
    for (char const* shot : PULL_HUNTER_SHOTS)
    {
        if (!ai->HasSpell(shot))
            continue;
        bool const isAutoShot = (std::string(shot) == "auto shot");
        if (isAutoShot && waitingForGcdShot)
            continue;
        SpellCastResult checkResult = SPELL_CAST_OK;
        if (ai->CanCastSpell(shot, target, 0, nullptr, false, true, true, &checkResult))
        {
            chosenShot = shot;
            break;
        }
        if (checkResult == SPELL_FAILED_OUT_OF_RANGE)
            outOfRange = true;
        else if (checkResult == SPELL_FAILED_TOO_CLOSE)
            tooClose = true;
        else if (checkResult == SPELL_FAILED_LINE_OF_SIGHT)
            needLos = true;
        else if (!isAutoShot)
        {
            uint32 const shotId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", shot)->Get();
            SpellEntry const* shotInfo = shotId ? sServerFacade.LookupSpellInfo(shotId) : nullptr;
            if (shotInfo && bot->IsSpellReady(shotId) && bot->HasGCD(shotInfo))
                waitingForGcdShot = true;
        }
    }

    if (chosenShot.empty() && (outOfRange || needLos))
    {
        if (!IsPullHunterSplineOnCourse(bot, target->GetPositionX(), target->GetPositionY(), 3.0f))
        {
            GroupBotTrace::LogReason(ai, "pullhunter", outOfRange ? "closing_exact_range" : "moving_for_exact_los",
                target, "dist=" + std::to_string(dist));
            stepTowardTarget(target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());
        }
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    if (chosenShot.empty() && tooClose)
    {
        if (IsPullHunterSplineLeavingTarget(bot, target, minRange + 2.0f))
        {
            SetDuration(sPlayerbotAIConfig.reactDelay);
            return true;
        }

        float const baseAngle = target->GetAngle(bot);
        float const stepDist = 12.0f;
        bool steppedBack = false;
        for (float offset : { 0.0f, 0.7f, -0.7f, 1.4f, -1.4f })
        {
            float const angle = baseAngle + offset;
            float const destX = target->GetPositionX() + std::cos(angle) * stepDist;
            float const destY = target->GetPositionY() + std::sin(angle) * stepDist;
            if (moveToTargetCoord(destX, destY, bot->GetPositionZ()))
            {
                steppedBack = true;
                break;
            }
        }
        GroupBotTrace::LogReason(ai, "pullhunter", steppedBack ? "leaving_deadzone" : "deadzone_blocked", target);
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    if (chosenShot.empty())
    {
        // Wait briefly for GCD from Misdirection or active cast.
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    SpellEntry const* shotSpell = sServerFacade.LookupSpellInfo(
        ai->GetAiObjectContext()->GetValue<uint32>("spell id", chosenShot)->Get());
    if (shotSpell && (bot->HasGCD(shotSpell) || bot->IsNonMeleeSpellCasted(false, false, true)))
    {
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    if (sServerFacade.isMoving(bot))
        ai->StopMoving();

    bot->SetFacingToObject(target);
    SET_AI_VALUE(Unit*, "current target", target);

    bool const isAutoShot = (chosenShot == "auto shot");
    if (isAutoShot && bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
    {
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }

    if (ai->CastSpell(chosenShot, target))
    {
        GroupBotTrace::LogReason(ai, "pullhunter", "pull_shot_cast", target,
            "spell=" + chosenShot + ";dist=" + std::to_string(dist) + ";max_range=" + std::to_string(maxRange));
        if (isAutoShot && !bot->IsInCombat() && !target->IsInCombat())
        {
            SetDuration(sPlayerbotAIConfig.reactDelay);
            return true;
        }
        ai::ClearPullHunter(ai);
        EnsurePullHunterDruidBearForm(tank, true);
        ai->OnCombatStarted();
        ai->ForceImmediateInternalUpdate();
        return true;
    }

    GroupBotTrace::LogReason(ai, "pullhunter", "pull_shot_retry", target, "spell=" + chosenShot);
    SetDuration(sPlayerbotAIConfig.reactDelay);
    return true;
}
