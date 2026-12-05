
#include "playerbot/playerbot.h"
#include "playerbot/GroupBotTrace.h"
#include "CcTargetValue.h"
#include "TargetValue.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/Action.h"

using namespace ai;

class FindTargetForCcStrategy : public FindTargetStrategy
{
public:
    FindTargetForCcStrategy(PlayerbotAI* ai, std::string spell) : FindTargetStrategy(ai)
    {
        this->spell = spell;
        maxDistance = sPlayerbotAIConfig.sightDistance;
    }

public:
    virtual void CheckAttacker(Unit* creature, ThreatManager* threatManager)
    {
        Player* bot = ai->GetBot();

        AiObjectContext* context = ai->GetAiObjectContext();

        if (AI_VALUE(Unit*,"rti cc target") && AI_VALUE(Unit*,"rti cc target")->GetObjectGuid() == creature->GetObjectGuid())
        {
            if (!IsOnlyGroupEngagedHostile(ai, creature) && ai->IsSafe(creature) && bot->CanAttack(creature) &&
                CanBotControlTarget(ai, creature) && ai->CanCastSpell(spell, creature, 0, nullptr, true, true, true))
            {
                result = creature;
                return;
            }
        }

        if (AI_VALUE(Unit*,"current target") == creature)
            return;

        if (AI_VALUE(Unit*,"rti target") == creature)
            return;

        uint8 health = creature->GetHealthPercent();
        if (health < sPlayerbotAIConfig.mediumHealth)
            return;

        float minDistance = ai->GetRange("spell");
        Group* group = bot->GetGroup();
        if (!group)
            return;

        if (AI_VALUE(uint8,"aoe count") > 2)
        {
            WorldLocation aoe = AI_VALUE(WorldLocation,"aoe position");
            if (sServerFacade.IsDistanceLessOrEqualThan(sServerFacade.GetDistance2d(creature, aoe.coord_x, aoe.coord_y), sPlayerbotAIConfig.aoeRadius))
                return;
        }

        if (creature->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE) && !(spell == "fear" || spell == "banish"))
            return;

        if (!ai->CanCastSpell(spell, creature, true, nullptr, false, true))
            return;
        /*
        // Here we try to cc stuff that is not marked. This is not suggested because randomly cc'ing things with no
        // reason can lead to bad outcomes (cc'ing the mob that isn't marked for you, rebanishing the only mob left nonstop)
        if (!creature->IsPlayer())
        {
            int tankCount, dpsCount;
            GetPlayerCount(creature, &tankCount, &dpsCount);
            if (!tankCount || !dpsCount)
            {
                result = creature;
                return;
            }
        }

        // This only makese sense if we don't have a target of our own to cc. 
        // Since we use this function in a search of attackers, first result may not be our rti cc target
        if (!context->GetValue<Unit*>("rti cc target")->Get())
        {
            Group::MemberSlotList const& groupSlot = group->GetMemberSlots();
            for (Group::member_citerator itr = groupSlot.begin(); itr != groupSlot.end(); itr++)
            {
                Player *member = sObjectMgr.GetPlayer(itr->guid);
                if(!member || !sServerFacade.IsAlive(member) || member == bot || bot->GetMapId() != member->GetMapId())
                    continue;

                if (!ai->IsTank(member))
                    continue;

                float distance = sServerFacade.GetDistance2d(member, creature);
                if (distance < minDistance)
                    minDistance = distance;
            }

            if ((!result && !creature->IsPlayer()) || minDistance > maxDistance)
            {
                result = creature;
                maxDistance = minDistance;
            }
        */

    }

private:
    std::string spell;
    float maxDistance;
};

Unit* CcTargetValue::Calculate()
{
    std::list<ObjectGuid> possible = AI_VALUE(std::list<ObjectGuid>,"possible targets no los");

    // A raid-icon CC assignment protects an add while a pack is being
    // controlled.  Once that marked unit is the final living hostile in an
    // active fight, it becomes the party's kill target.  Do not feed it back
    // into a class CC action merely because its raid icon remains in place.
    // Before: finalCombatHostile was calculated from this bot's local
    // "attackers" value, so a CC caster could see one hostile while the rest
    // of the group was fighting several others.
    // bool finalCombatHostile = bot->IsInCombat() && localLivingHostiles == 1;
    Unit* rtiCcTarget = AI_VALUE(Unit*, "rti cc target");

    // Before: a count of one did not identify which hostile was counted. The
    // boss could be the sole cached attacker while a feared marked add was
    // transitioning back into normal combat, suppressing every Fear refresh.
    // bool const finalCombatHostile = GetGroupEngagedHostileCount(ai) == 1;
    bool const finalCombatHostile = IsOnlyGroupEngagedHostile(ai, rtiCcTarget);

    // An explicitly assigned raid-icon CC target must be usable before the
    // pull starts. The general FindTarget path below iterates the combat
    // attackers list, which is intentionally empty for an unpulled pack and
    // caused pullcc actions to have no target at command time.
    // Before: target validity, safety, spell eligibility, and final-hostile
    // suppression were combined in one condition. A failed qualification left
    // no traceable reason for an assigned CC controller to wait.
    // if (!finalCombatHostile && rtiCcTarget && rtiCcTarget->IsInWorld() && rtiCcTarget->IsAlive() &&
    //     rtiCcTarget->GetMapId() == bot->GetMapId() && ai->IsSafe(rtiCcTarget) &&
    //     ai->CanCastSpell(qualifier, rtiCcTarget, 0, nullptr, true, true, true) &&
    //     bot->CanAttack(rtiCcTarget))
    bool const rtiTargetValid = rtiCcTarget && rtiCcTarget->IsInWorld() && rtiCcTarget->IsAlive() &&
        rtiCcTarget->GetMapId() == bot->GetMapId();
    bool const targetSafe = rtiTargetValid && ai->IsSafe(rtiCcTarget);
    bool const canCast = targetSafe &&
        ai->CanCastSpell(qualifier, rtiCcTarget, 0, nullptr, true, true, true);
    bool const targetAttackable = rtiTargetValid && bot->CanAttack(rtiCcTarget);
    bool const canQualify = !finalCombatHostile && rtiTargetValid && targetSafe && canCast && targetAttackable;

    std::ostringstream ccGate;
    ccGate << "stage=qualified_target;spell=" << qualifier
        << ";rti_target=" << (rtiCcTarget ? rtiCcTarget->GetName() : "none")
        << ";rti_target_guid=" << (rtiCcTarget ? rtiCcTarget->GetObjectGuid().GetCounter() : 0)
        << ";rti_target_valid=" << (rtiTargetValid ? 1 : 0)
        << ";target_safe=" << (targetSafe ? 1 : 0)
        << ";can_cast=" << (canCast ? 1 : 0)
        << ";target_attackable=" << (targetAttackable ? 1 : 0)
        << ";final_hostile=" << (finalCombatHostile ? 1 : 0)
        << ";result=" << (canQualify ? "qualified" :
            (finalCombatHostile ? "suppressed_final_hostile" :
            (!rtiTargetValid ? "invalid_target" : (!targetSafe ? "unsafe_target" :
            (!canCast ? "cannot_cast" : "not_attackable")))));
    GroupBotTrace::LogCcGate(ai, "qualified_target|" + qualifier, ccGate.str());

    if (canQualify)
    {
        if (ai->HasMyAura(qualifier, rtiCcTarget))
            return NULL;

        if (qualifier == "polymorph" &&
            (ai->HasMyAura("polymorph: pig", rtiCcTarget) ||
             ai->HasMyAura("polymorph: turtle", rtiCcTarget)))
            return NULL;

        return rtiCcTarget;
    }

    for (std::list<ObjectGuid>::iterator i = possible.begin(); i != possible.end(); ++i)
    {
        ObjectGuid guid = *i;
        Unit* add = ai->GetUnit(guid);
        if (!add)
            continue;

        if (!ai->IsSafe(add))
            continue;

        if (ai->HasMyAura(qualifier, add))
            return NULL;

        if (qualifier == "polymorph")
        {
            if (ai->HasMyAura("polymorph: pig", add))
                return NULL;
            if (ai->HasMyAura("polymorph: turtle", add))
                return NULL;
        }
    }

    FindTargetForCcStrategy strategy(ai, qualifier);
    return FindTarget(&strategy);
}
