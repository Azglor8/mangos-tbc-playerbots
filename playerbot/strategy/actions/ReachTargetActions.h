#pragma once
#include "playerbot/GroupBotTrace.h"

#include "playerbot/strategy/Action.h"
#include "MovementActions.h"
#include "playerbot/strategy/generic/OldHillsbradDungeonHelpers.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/generic/PullStrategy.h"
#include "playerbot/strategy/NamedObjectContext.h"
#include "playerbot/strategy/values/MoveStyleValue.h"
#include "GenericSpellActions.h"
#include "playerbot/PlayerbotFactory.h"
#include "Groups/Group.h"

namespace ai
{
    inline bool IsUnpulledHostileForApproach(Player* bot, Unit* unit, Unit* approachTarget)
    {
        if (!unit || !unit->IsCreature() || unit == approachTarget)
            return false;

        Creature* creature = static_cast<Creature*>(unit);
        if (creature->IsPet() || creature->IsTotem() || creature->HasCharmer() || !creature->CanAttackOnSight(bot))
            return false;

        Group* group = bot->GetGroup();
        if (!group)
            return !creature->IsInCombat() && !creature->GetVictim();

        for (GroupReference* reference = group->GetFirstMember(); reference; reference = reference->next())
        {
            Player* member = reference->getSource();
            if (!member || !member->IsAlive() || member->GetMapId() != bot->GetMapId())
                continue;

            if (creature->GetVictim() == member || creature->getThreatManager().getThreat(member) > 0.0f)
                return false;

            if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
            {
                Unit* memberTarget = memberAi->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
                if (memberTarget && memberTarget->GetObjectGuid() == creature->GetObjectGuid())
                    return false;
            }
        }

        return true;
    }

    // 2026-11-19: true when the target is already fighting a group member (its
    // victim is in the bot's group). The group stands there without having pulled
    // the neighbouring packs, so the spot itself is safe to walk to.
    inline bool IsGroupEngagedApproachTarget(Player* bot, Unit* target)
    {
        if (!target || !target->IsInCombat() || !target->GetVictim())
            return false;
        Player* victim = target->GetVictim()->GetBeneficiaryPlayer();
        if (!victim)
            return false;
        if (victim == bot)
            return true;
        Group* group = bot->GetGroup();
        return group && group->IsMember(victim->GetObjectGuid());
    }

    inline bool IsPriorityEngagedTankOrSkullTarget(Player* bot, Unit* target)
    {
        if (!bot || !target || !IsGroupEngagedApproachTarget(bot, target))
            return false;
        if (PlayerbotAI::IsTank(bot))
            return true;
        Group* group = bot->GetGroup();
        return group && group->GetTargetIcon(7) == target->GetObjectGuid();
    }

    // Before (2026-11-19): inline bool IsSafeHostileApproach(PlayerbotAI* ai, Player* bot, Unit* target)
    // After: allowEngagedTarget (walking reach actions only; Charge/Intercept keep
    // the strict straight-line check) only vetoes an engaged target whose own
    // position lies inside an unpulled hostile's aggro radius. The straight-line
    // samples with a +4 yd margin blocked a melee shaman 20-30 yd from mobs the
    // tank was already fighting in Shattered Halls corridors.
    inline bool IsSafeHostileApproach(PlayerbotAI* ai, Player* bot, Unit* target, bool allowEngagedTarget = false)
    {
        if (!target)
            return true;

        std::list<ObjectGuid> const units =
            ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get();
        float const startX = bot->GetPositionX();
        float const startY = bot->GetPositionY();
        float const targetX = target->GetPositionX();
        float const targetY = target->GetPositionY();
        float const safetyMargin = 4.0f;
        uint8 const routeSamples = 6;
        bool const engaged = allowEngagedTarget && IsGroupEngagedApproachTarget(bot, target);

        for (ObjectGuid const& guid : units)
        {
            Unit* unit = ai->GetUnit(guid);
            if (!IsUnpulledHostileForApproach(bot, unit, target))
                continue;

            if (engaged)
            {
                if (sServerFacade.GetDistance2d(unit, targetX, targetY) <= unit->GetAttackDistance(bot))
                {
                    GroupBotTrace::LogReason(ai, "approach_route", "unpulled_hostile_at_engaged_target", unit,
                        "desired_guid=" + std::to_string(target->GetObjectGuid().GetCounter()));
                    return false;
                }
                continue;
            }

            float const dangerRadius = unit->GetAttackDistance(bot) + safetyMargin;
            float const startDistance = sServerFacade.GetDistance2d(unit, startX, startY);
            for (uint8 sample = 1; sample <= routeSamples; ++sample)
            {
                float const progress = float(sample) / float(routeSamples);
                float const sampleX = startX + (targetX - startX) * progress;
                float const sampleY = startY + (targetY - startY) * progress;
                if (startDistance > dangerRadius &&
                    sServerFacade.GetDistance2d(unit, sampleX, sampleY) <= dangerRadius)
                {
                    GroupBotTrace::LogReason(ai, "approach_route", "unpulled_hostile_blocks_route", unit,
                        "desired_guid=" + std::to_string(target->GetObjectGuid().GetCounter()));
                    return false;
                }
            }
        }

        return true;
    }

    class ReachTargetAction : public MovementAction, public Qualified
    {
    public:
        ReachTargetAction(PlayerbotAI* ai, std::string name, float range = 0.0f) : MovementAction(ai, name), Qualified(), range(range), spellName("") {}

        virtual void Qualify(const std::string& qualifier) override
        {
            Qualified::Qualify(qualifier);

            // Get the distance from the qualified spell given
            if (!qualifier.empty())
            {
                spellName = Qualified::getMultiQualifierStr(qualifier, 0, "::");

                float maxSpellRange;
                if (ai->GetSpellRange(spellName, &maxSpellRange))
                {
                    range = maxSpellRange;
                }
            }
        }

        virtual bool Execute(Event& event) override
		{
            Unit* target = GetTarget();
            if (target)
            {
                UpdateMovementState();

                // Ignore movement if too far
                const float distanceToTarget = bot->GetDistance(target, false, DIST_CALC_COMBAT_REACH);
                float chaseDist = range;
                const bool inLos = bot->IsWithinLOSInMap(target, true);
                const bool isFriend = sServerFacade.IsFriendlyTo(bot, target);

                if (range > 0.0f)
                {
                    chaseDist = inLos ? range : (isFriend ? std::min(distanceToTarget * 0.9f, range) : range);
                    chaseDist = (chaseDist - sPlayerbotAIConfig.contactDistance);
                }

                if (MoveStyleValue::WaitForEnemy(ai) && !AI_VALUE(Unit*, "rti cc target") && target->m_movementInfo.HasMovementFlag(movementFlagsMask) &&
                        sServerFacade.IsInFront(target, bot, sPlayerbotAIConfig.sightDistance, CAST_ANGLE_IN_FRONT) &&
                        sServerFacade.IsDistanceGreaterThan(distanceToTarget, sPlayerbotAIConfig.tooCloseDistance))
                {
                    GroupBotTrace::LogReason(ai, "movement|" + getName(), "wait_for_approaching_enemy", target);
                    return true;
                }                 

                if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                {
                    std::ostringstream out;
                    out << "Moving to reach " << ChatHelper::formatWorldobject(target);
                    ai->TellPlayerNoFacing(GetMaster(), out);
                }
                
                if (inLos && isFriend && (range <= ai->GetRange("follow")))
                {
                    bool const moved = MoveNear(target, chaseDist);
                    OldHillsbrad::TraceMovementGate(ai, getName(), target, "execute", moved ? "move_near_accepted" : "move_near_failed", range, chaseDist);
                    GroupBotTrace::LogReason(ai, "movement|" + getName(), moved ? "move_near_accepted" : "move_near_failed", target);
                    return moved;
                }
                else
                {
                    OldHillsbrad::TraceMovementGate(ai, getName(), target, "execute", inLos ? "chase_in_los" : "chase_no_los", range, chaseDist);
                    bool const moved = ChaseTo(target, chaseDist, bot->GetAngle(target));
                    OldHillsbrad::TraceMovementGate(ai, getName(), target, "execute", moved ? "chase_accepted" : "chase_failed", range, chaseDist);
                    GroupBotTrace::LogReason(ai, "movement|" + getName(), moved ? "chase_accepted" : "chase_failed", target,
                        "chase_distance=" + std::to_string(chaseDist));
                    return moved;
                }
            }

            return false;
        }

        virtual bool isUseful() override
        {
            Unit* target = nullptr;
            char const* reason = "stay";
            bool useful = false;
            if (!ai->HasStrategy("stay", ai->GetState()))
            {
                target = GetTarget();
                reason = "no_target";
                if (target)
                {
                    reason = "casting";
                    if (!bot->IsNonMeleeSpellCasted(true, false, true))
                    {
                        reason = "qualified_spell_unavailable";
                        if (spellName.empty() || ai->CanCastSpell(spellName, target, true, nullptr, true, true, true))
                        {
                            if (bot->IsWithinLOSInMap(target, true))
                            {
                                bool const outOfRange = bot->GetDistance(target, true, DIST_CALC_COMBAT_REACH) > range;
                                // A player-commanded attack ("@tank attack") is an explicit pull:
                                // the unpulled-pack route guard must not veto it (25 Oct Ethereal
                                // Thief pack: both tanks stood 35 yd away, route "blocked" by a
                                // neighbouring unpulled mob).
                                bool const commanded = AI_VALUE(ObjectGuid, "commanded attack target") == target->GetObjectGuid();
                                bool const engagedTankOrSkull = IsPriorityEngagedTankOrSkullTarget(bot, target);
                                // Before (2026-11-19): IsSafeHostileApproach(ai, bot, target);
                                bool const safe = !outOfRange || commanded || engagedTankOrSkull || !RequiresSafeHostileApproach() ||
                                    IsSafeHostileApproach(ai, bot, target, true);
                                useful = outOfRange && safe;
                                reason = !outOfRange ? "already_in_range" : (safe ? "approach_allowed" : "unpulled_pack_blocks_melee");
                            }
                            else
                            {
                                useful = true;
                                reason = "los_recovery_required";
                            }
                        }
                    }
                }
            }
            OldHillsbrad::TraceMovementGate(ai, getName(), target, "useful", reason, range);
            GroupBotTrace::LogReason(ai, "movement_useful|" + getName(), reason, target,
                "range=" + std::to_string(range));
            return useful;
        }
        virtual std::string GetTargetName() override { return "current target"; }
        std::string GetSpellName() const { return spellName; }

        virtual Unit* GetTarget() override
        {
            // Get the target from the qualifiers
            if (!qualifier.empty())
            {
                std::string targetQualifier;
                const std::string targetName = Qualified::getMultiQualifierStr(qualifier, 1, "::");
                if (targetName != "current target")
                {
                    targetQualifier = Qualified::getMultiQualifierStr(qualifier, 2, "::");
                }

                return targetQualifier.empty() ? AI_VALUE(Unit*, targetName) : AI_VALUE2(Unit*, targetName, targetQualifier);
            }
            else
            {
                return AI_VALUE(Unit*, GetTargetName());
            }
        }

    protected:
        virtual bool RequiresSafeHostileApproach() const { return false; }
        float range;
        std::string spellName;
    };

    class CastReachTargetSpellAction : public CastSpellAction
    {
    public:
        CastReachTargetSpellAction(PlayerbotAI* ai, std::string spell, float distance) : CastSpellAction(ai, spell), distance(distance) {}

        virtual bool isUseful() override
        {
            // Do not move if stay strategy is set
            if (ai->HasStrategy("stay", ai->GetState()))
                return false;

            // Before:
            // return sServerFacade.IsDistanceGreaterThan(AI_VALUE2(float, "distance", "current target"), (distance + sPlayerbotAIConfig.contactDistance));

            // After: do not use Charge, Intercept, or Feral Charge when their
            // route/landing point would enter an unengaged hostile's aggro radius.
            Unit* target = AI_VALUE(Unit*, "current target");
            bool const commanded = target && AI_VALUE(ObjectGuid, "commanded attack target") == target->GetObjectGuid();
            bool const engagedTankOrSkull = target && IsPriorityEngagedTankOrSkullTarget(bot, target);
            return target && (commanded || engagedTankOrSkull || IsSafeHostileApproach(ai, bot, target)) &&
                sServerFacade.IsDistanceGreaterThan(AI_VALUE2(float, "distance", "current target"), (distance + sPlayerbotAIConfig.contactDistance));
        }

    protected:
        float distance;
    };

    class ReachMeleeAction : public ReachTargetAction
    {
    public:
        ReachMeleeAction(PlayerbotAI* ai) : ReachTargetAction(ai, "reach melee") {}

    protected:
        bool RequiresSafeHostileApproach() const override { return true; }
    };

    class ReachSpellAction : public ReachTargetAction
	{
    public:
        ReachSpellAction(PlayerbotAI* ai) : ReachTargetAction(ai, "reach spell", ai->GetRange("spell")) {}
    };

    class ReachPullAction : public ReachTargetAction
    {
    public:
        ReachPullAction(PlayerbotAI* ai) : ReachTargetAction(ai, "reach pull")
        {
            PullStrategy* strategy = PullStrategy::Get(ai);
            if (strategy)
            {
                range = strategy->GetRange();
            }
        }

        void Qualify(const std::string& qualifier) override
        {
            ReachTargetAction::Qualify(qualifier);

            // Reduce the range slightly for a more accurate pull (moving targets can get out of reach)
            const float threshold = 5.0f;
            range = range > threshold ? range - threshold : range;
        }

        std::string GetTargetName() override { return "pull target"; }
    };

    class ReachPartyMemberToHealAction : public ReachTargetAction
    {
    public:
        ReachPartyMemberToHealAction(PlayerbotAI* ai) : ReachTargetAction(ai, "reach party member to heal", ai->GetRange("heal")) {}
        virtual std::string GetTargetName() override { return "party member to heal"; }

    protected:
        bool RequiresSafeHostileApproach() const override { return true; }
    };

    class ReachPartyMemberForTotemAction : public ReachTargetAction
    {
    public:
        ReachPartyMemberForTotemAction(PlayerbotAI* ai)
            : ReachTargetAction(ai, "reach party member for totem", 20.0f) {}

        void Qualify(const std::string& qualifier) override
        {
            ReachTargetAction::Qualify(qualifier);
            range = 20.0f;
        }

    protected:
        bool RequiresSafeHostileApproach() const override { return true; }

        Unit* GetTarget() override
        {
            std::string totemSpell = spellName;
            if (totemSpell.empty() && !qualifier.empty())
                totemSpell = Qualified::getMultiQualifierStr(qualifier, 0, "::");

            Group* group = bot->GetGroup();
            if (!group || totemSpell.empty())
                return AI_VALUE(Unit*, "master target");

            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || !sServerFacade.IsAlive(member))
                    continue;

                if (member == bot)
                    continue;

                if (!member->IsInWorld() || member->GetMapId() != bot->GetMapId())
                    continue;

                if (!bot->IsWithinDistInMap(member, 100.0f, false))
                    continue;

                if (!bot->IsWithinDistInMap(member, range, false) || !AI_VALUE2(bool, "has totem", name))
                    return member; 
            }

            return nullptr;
        }
    };
}
