
#include "playerbot/playerbot.h"
#include "SnareTargetValue.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "MotionGenerators/TargetedMovementGenerator.h"

using namespace ai;

static bool IsSnareImmune(Unit* unit, SpellEntry const* info, Player* caster)
{
    if (!unit || !info)
        return false;

    // 2026-12-02 (Hydross 20:23:13): Hammer of Justice on a walking, stun-immune boss
    // wasted the paladin's GCD during a tank swap. Its stun is a spell-level mechanic
    // (Mechanic 12, EffectMechanic 0) and a stun aura, neither of which was checked.
    if (info->Mechanic && unit->IsImmuneToSpell(info, false, (1 << MAX_EFFECT_INDEX) - 1, caster))
        return true;

    bool hasSnareEffect = false;
    for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
    {
        uint32 const aura = info->EffectApplyAuraName[i];
        // Previous: if (aura != SPELL_AURA_MOD_DECREASE_SPEED && aura != SPELL_AURA_MOD_ROOT)
        if (aura != SPELL_AURA_MOD_DECREASE_SPEED && aura != SPELL_AURA_MOD_ROOT && aura != SPELL_AURA_MOD_STUN)
            continue;
        hasSnareEffect = true;
        if (!unit->IsImmuneToSpellEffect(info, SpellEffectIndex(i), false))
            return false;
    }
    return hasSnareEffect;
}

Unit* SnareTargetValue::Calculate()
{
    std::string spell = qualifier;

    Unit* enemy = AI_VALUE(Unit*, "enemy player target");
    if (enemy)
    {
        Player* plr = dynamic_cast<Player*>(enemy);
        if (plr && !(plr->HasAuraType(SPELL_AURA_MOD_ROOT) || plr->HasAuraType(SPELL_AURA_MOD_STUN)) && (!plr->IsStopped() || plr->IsNonMeleeSpellCasted(false) || (plr->GetVictim() && plr->GetVictim()->GetObjectGuid() == bot->GetObjectGuid())))
            return enemy;
    }

    std::list<ObjectGuid> attackers = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    uint32 const spellId = spell.empty() ? 0 : AI_VALUE2(uint32, "spell id", spell);
    SpellEntry const* snareInfo = spellId ? sServerFacade.LookupSpellInfo(spellId) : nullptr;
    for (std::list<ObjectGuid>::iterator i = attackers.begin(); i != attackers.end(); ++i)
    {
        Unit* unit = ai->GetUnit(*i);
        if (!unit)
            continue;

        // An immune mob only takes the spell's damage and threat; the snare
        // itself can never land, so it is never a snare target.
        if (IsSnareImmune(unit, snareInfo, bot))
            continue;

        if (sServerFacade.GetDistance2d(bot, unit) > ai->GetRange("spell"))
            continue;

        // case real player or bot not moving
        if (unit->IsPlayer() && unit->GetMotionMaster()->GetCurrentMovementGeneratorType() == IDLE_MOTION_TYPE)
        {
            if (Unit* victim = unit->GetVictim())
            {
                // check if need to snare
                bool shouldSnare = true;

                // do not slow down if bot is melee and mob/bot attack each other
                if (victim == bot || victim->IsPlayer())
                    shouldSnare = true;

                if (unit->HasAuraType(SPELL_AURA_MOD_ROOT) || unit->HasAuraType(SPELL_AURA_MOD_STUN))
                    shouldSnare = false;

                if (victim && shouldSnare)
                    return unit;
            }
        }

        Unit* chaseTarget;
        switch (unit->GetMotionMaster()->GetCurrentMovementGeneratorType())
        {
        case FLEEING_MOTION_TYPE:
            return unit;
        case CHASE_MOTION_TYPE:
            chaseTarget = sServerFacade.GetChaseTarget(unit);
            if (!chaseTarget) continue;
            Player* chaseTargetPlayer = sObjectMgr.GetPlayer(chaseTarget->GetObjectGuid());
            
            // check if need to snare
            bool shouldSnare = true;

            // do not slow down if bot is melee and mob/bot attack each other
            if (chaseTargetPlayer && !ai->IsRanged(bot) && chaseTargetPlayer == bot)
                shouldSnare = false;

            if (!sServerFacade.isMoving(unit))
                shouldSnare = false;

            if (unit->HasAuraType(SPELL_AURA_MOD_ROOT) || unit->HasAuraType(SPELL_AURA_MOD_STUN))
                shouldSnare = false;

            if (chaseTargetPlayer && shouldSnare && !ai->IsTank(chaseTargetPlayer))
                return unit;
        }
    }

    return NULL;
}
