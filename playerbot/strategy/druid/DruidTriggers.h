#pragma once
#include "playerbot/strategy/triggers/GenericTriggers.h"
#include "playerbot/strategy/generic/HealCoordinationPolicy.h"

namespace ai
{
    inline bool TargetNeedsInnervate(PlayerbotAI* ai, Unit* target)
    {
        if (!ai || !target || !target->IsAlive() || !target->HasMana())
            return false;
        uint32 const maxMana = target->GetMaxPower(POWER_MANA);
        if (!maxMana)
            return false;
        float const regenPerSec = target->GetTypeId() == TYPEID_PLAYER
            ? static_cast<Player*>(target)->GetFloatValue(PLAYER_FIELD_MOD_MANA_REGEN)
            : 0.f;
        return HealCoordinationPolicy::NeedsInnervate(
            float(target->GetPower(POWER_MANA)), float(maxMana), regenPerSec, float(sPlayerbotAIConfig.lowMana));
    }

    inline Unit* FindAutoInnervateTarget(PlayerbotAI* ai)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || !bot->IsAlive())
            return nullptr;
        if (Group* group = bot->GetGroup())
        {
            Player* best = nullptr;
            float bestPct = 101.f;
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || !member->IsAlive() || !member->IsInWorld() || member->GetMap() != bot->GetMap())
                    continue;
                if (!PlayerbotAI::IsHeal(member) || !bot->IsWithinDistInMap(member, 30.0f) || !bot->IsWithinLOSInMap(member))
                    continue;
                if (ai->HasAura("innervate", member) || !TargetNeedsInnervate(ai, member))
                    continue;
                float const pct = 100.f * float(member->GetPower(POWER_MANA)) / float(member->GetMaxPower(POWER_MANA));
                if (!best || pct < bestPct)
                {
                    best = member;
                    bestPct = pct;
                }
            }
            if (best)
                return best;
        }
        if (!ai->IsTank(bot) && bot->HasMana() && !ai->HasAura("innervate", bot) && TargetNeedsInnervate(ai, bot))
            return bot;
        return nullptr;
    }
    class MarkOfTheWildOnPartyTrigger : public BuffOnPartyTrigger 
    {
    public:
        MarkOfTheWildOnPartyTrigger(PlayerbotAI* ai) : BuffOnPartyTrigger(ai, "mark of the wild", 4) {}
        bool IsActive() override;
        Value<Unit*>* GetTargetValue() override
        {
            return context->GetValue<Unit*>("friendly unit without aura", "mark of the wild,gift of the wild-0");
        }
    };

    class MarkOfTheWildTrigger : public BuffTrigger 
    {
    public:
        MarkOfTheWildTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "mark of the wild", 4) {}
        bool IsActive() override { return !bot->GetGroup() && BuffTrigger::IsActive() && !ai->HasFreshBuff("gift of the wild", GetTarget()); }
    };

    class GiftOfTheWildOnPartyTrigger : public GreaterBuffOnPartyTrigger
    {
    public:
        GiftOfTheWildOnPartyTrigger(PlayerbotAI* ai) : GreaterBuffOnPartyTrigger(ai, "gift of the wild", "mark of the wild", 4) {}
        bool IsActive() override;
    };

    class ThornsOnPartyTrigger : public BuffOnTankTrigger
    {
    public:
        ThornsOnPartyTrigger(PlayerbotAI* ai) : BuffOnTankTrigger(ai, "thorns", 4) {}

        virtual bool IsActive() override
        {
            Unit* target = GetTarget();
            if (target && BuffOnTankTrigger::IsActive() && (!target->IsPlayer() || !ai->IsRanged((Player*)target)))
            {
                // Don't apply thorns if fire shield (conflict) is on the target
                return !ai->HasAura("fire shield", target);
            }

            return false;
        }
    };

    class ThornsTrigger : public BuffTrigger
    {
    public:
        ThornsTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "thorns", 4) {}

        bool IsActive() override
        {
            if (BuffTrigger::IsActive())
            {
                // Don't apply thorns if fire shield (conflict) is on the target
                return !ai->HasAura("fire shield", GetTarget());
            }

            return false;
        }
    };

    class OmenOfClarityTrigger : public BuffTrigger
    {
    public:
        OmenOfClarityTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "omen of clarity") {}
    };

    class RakeTrigger : public DebuffTrigger
    {
    public:
        RakeTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "rake") {}
    };

    class RipTrigger : public NoDebuffAndComboPointsAvailableTrigger
    {
    public:
        RipTrigger(PlayerbotAI* ai, uint8 comboPoints = 3) : NoDebuffAndComboPointsAvailableTrigger(ai, "rip", comboPoints) {}
    };

    class InsectSwarmTrigger : public DebuffTrigger
    {
    public:
        InsectSwarmTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "insect swarm") {}
    };

    class MoonfireTrigger : public DebuffTrigger
    {
    public:
        MoonfireTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "moonfire") {}
        virtual bool IsActive() override { return DebuffTrigger::IsActive() && !GetTarget()->IsRooted(); }
    };

    class FaerieFireTrigger : public DebuffTrigger
    {
    public:
        FaerieFireTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "faerie fire") {}
    };

    class FaerieFireFeralTrigger : public DebuffTrigger
    {
    public:
        FaerieFireFeralTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "faerie fire (feral)") {}
    };

    class BashInterruptSpellTrigger : public InterruptSpellTrigger
    {
    public:
        BashInterruptSpellTrigger(PlayerbotAI* ai) : InterruptSpellTrigger(ai, "bash") {}
    };

    class TigersFuryTrigger : public BoostTrigger
    {
    public:
        TigersFuryTrigger(PlayerbotAI* ai) : BoostTrigger(ai, "tiger's fury") {}
    };

    class NaturesGraspTrigger : public BoostTrigger
    {
    public:
        NaturesGraspTrigger(PlayerbotAI* ai) : BoostTrigger(ai, "nature's grasp") {}
    };

    class EntanglingRootsTrigger : public HasCcTargetTrigger
    {
    public:
        EntanglingRootsTrigger(PlayerbotAI* ai) : HasCcTargetTrigger(ai, "entangling roots") {}
    };

    class EntanglingRootsKiteTrigger : public DebuffTrigger
    {
    public:
        EntanglingRootsKiteTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "entangling roots") {}
        virtual bool IsActive() override;
    };

    class EntanglingRootsSnareTrigger : public SnareTargetTrigger
    {
    public:
        EntanglingRootsSnareTrigger(PlayerbotAI* ai) : SnareTargetTrigger(ai, "entangling roots", 5) {}
    };

    class HibernateTrigger : public HasCcTargetTrigger
    {
    public:
        HibernateTrigger(PlayerbotAI* ai) : HasCcTargetTrigger(ai, "hibernate") {}
    };

    class CurePoisonTrigger : public NeedCureTrigger
    {
    public:
        CurePoisonTrigger(PlayerbotAI* ai) : NeedCureTrigger(ai, "cure poison", DISPEL_POISON) {}
    };

    class PartyMemberCurePoisonTrigger : public PartyMemberNeedCureTrigger
    {
    public:
        PartyMemberCurePoisonTrigger(PlayerbotAI* ai) : PartyMemberNeedCureTrigger(ai, "cure poison", DISPEL_POISON) {}
    };

    CURE_TRIGGER(RemoveCurseTrigger, "remove curse", DISPEL_CURSE);
    CURE_PARTY_TRIGGER(RemoveCurseOnPartyTrigger, "remove curse", DISPEL_CURSE);

    class BearFormTrigger : public BuffTrigger
    {
    public:
        BearFormTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "bear form") {}
        virtual bool IsActive() override { return !ai->HasAnyAuraOf(bot, "bear form", "dire bear form", NULL); }
    };

    class TreeFormTrigger : public BuffTrigger
    {
    public:
        explicit TreeFormTrigger(PlayerbotAI* ai, bool pveOnly = false) : BuffTrigger(ai, "tree of life"), pveOnly(pveOnly) {}
        bool IsActive() override { return (!pveOnly || !bot->InBattleGround()) && !ai->HasAura("tree of life", bot); }

    private:
        bool pveOnly;
    };

    class MoonkinFormTrigger : public BuffTrigger
    {
    public:
        MoonkinFormTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "moonkin form") {}
        virtual bool IsActive() override { return !ai->HasAura("moonkin form", bot); }
    };

    class CatFormTrigger : public BuffTrigger
    {
    public:
        CatFormTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "cat form") {}
        virtual bool IsActive() override { return !ai->HasAura("cat form", bot); }
    };

    class EclipseSolarTrigger : public HasAuraTrigger
    {
    public:
        EclipseSolarTrigger(PlayerbotAI* ai) : HasAuraTrigger(ai, "eclipse (solar)") {}
    };

    class EclipseLunarTrigger : public HasAuraTrigger
    {
    public:
        EclipseLunarTrigger(PlayerbotAI* ai) : HasAuraTrigger(ai, "eclipse (lunar)") {}
    };

    class BashInterruptEnemyHealerSpellTrigger : public InterruptEnemyHealerTrigger
    {
    public:
        BashInterruptEnemyHealerSpellTrigger(PlayerbotAI* ai) : InterruptEnemyHealerTrigger(ai, "bash") {}
    };

    class NaturesSwiftnessTrigger : public BuffTrigger
    {
    public:
        NaturesSwiftnessTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "nature's swiftness") {}
    };

    class EnrageTrigger : public BuffTrigger
    {
    public:
        EnrageTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "enrage") {}

    private:
        bool IsActive() override
        {
            return AI_VALUE2(uint8, "health", "self target") >= sPlayerbotAIConfig.mediumHealth &&
                   AI_VALUE2(uint8, "rage", "self target") < 20;
        }
    };

    class LacerateTrigger : public DebuffTrigger
    {
    public:
        LacerateTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "lacerate") {}

    private:
        bool IsActive() override
        {
            Unit* target = GetTarget();
            return target && !ai->HasAura("lacerate", target, true) && !HasMaxDebuffs();
        }
    };

    class DemoralizingRoarDebuffTrigger : public DebuffTrigger
    {
    public:
        DemoralizingRoarDebuffTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "demoralizing roar") {}

    private:
        bool IsActive() override
        {
            return DebuffTrigger::IsActive() && AI_VALUE2(bool, "has aggro", "current target");
        }
    };

    class InStealthTrigger : public HasAuraTrigger
    {
    public:
        InStealthTrigger(PlayerbotAI* ai) : HasAuraTrigger(ai, "prowl") {}
    };

    class NoStealthTrigger : public HasNoAuraTrigger
    {
    public:
        NoStealthTrigger(PlayerbotAI* ai) : HasNoAuraTrigger(ai, "prowl")
        {
            checkInterval = 2;
        }
    };

    class DruidUnstealthTrigger : public BuffTrigger
    {
    public:
        DruidUnstealthTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "prowl", 2) {}

        bool IsActive() override
        {
            if (ai->HasAura("prowl", bot) && !bot->InBattleGround())
            {
                if (!AI_VALUE(bool, "has attackers") && !AI_VALUE(bool, "has enemy player targets"))
                {
                    if (AI_VALUE2(bool, "moving", "self target"))
                    {
                        if (ai->GetMaster())
                        {
                            return sServerFacade.IsDistanceGreaterThan(AI_VALUE2(float, "distance", "master target"), 10.0f);
                        }
                        else
                        {
                            return true;
                        }
                    }
                }
            }

            return false;
        }
    };

    class StealthTrigger : public Trigger
    {
    public:
        StealthTrigger(PlayerbotAI* ai) : Trigger(ai, "prowl") {}

        bool IsActive() override
        {
            if (ai->HasAura("prowl", bot) || sServerFacade.IsInCombat(bot) || !sServerFacade.IsSpellReady(bot, 5215))
            {
                return false;
            }

            Unit* target = AI_VALUE(Unit*, "enemy player target");
            if (!target)
            {
                target = AI_VALUE(Unit*, "grind target");
            }
            if (!target)
            {
                target = AI_VALUE(Unit*, "dps target");
            }
            if (!target)
            {
                return false;
            }

            float distance = 30.0f;
            if (target && target->GetVictim())
            {
                distance -= 10;
            }

            if (sServerFacade.isMoving(target) && target->GetVictim())
            {
                distance -= 10;
            }

            if (bot->InBattleGround())
            {
                distance += 20;
            }

#ifndef MANGOSBOT_ZERO
            if (bot->InArena())
            {
                distance += 20;
            }
#endif

            return (target && sServerFacade.GetDistance2d(bot, target) < distance);
        }
    };

    class PowershiftTrigger : public Trigger
    {
    public:
        PowershiftTrigger(PlayerbotAI* ai) : Trigger(ai, "powershift") {}

        bool IsActive() override
        {
            if (ai->HasAura("cat form", bot) &&
                AI_VALUE2(uint8, "energy", "self target") < 20 &&
                AI_VALUE2(uint8, "mana", "self target") > sPlayerbotAIConfig.lowMana)
            {
                return true;
            }

            return false;
        }
    };

    class FerociousBiteTrigger : public ComboPointsAvailableTrigger
    {
    public:
        FerociousBiteTrigger(PlayerbotAI* ai) : ComboPointsAvailableTrigger(ai, 5) {}
    };

    class RebirthTrigger : public SpellTargetTrigger
    {
    public:
        RebirthTrigger(PlayerbotAI* ai) : SpellTargetTrigger(ai, "rebirth", "revive targets") {}
        std::string GetTargetName() override { return "party member to resurrect"; }

        bool IsTargetValid(Unit* target) override;
    };

    class InnervateTrigger : public SpellTargetTrigger
    {
    public:
        InnervateTrigger(PlayerbotAI* ai) : SpellTargetTrigger(ai, "innervate", "boost targets", true, true) {}
        std::string GetTargetName() override { return "self target"; }

        bool IsActive() override
        {
            if (!IsSpellReady())
                return false;

            const std::list<ObjectGuid>& possibleTargets = AI_VALUE(std::list<ObjectGuid>, "boost targets");
            if (!possibleTargets.empty())
            {
                for (const ObjectGuid& possibleTargetGuid : possibleTargets)
                {
                    if (IsTargetValid(ai->GetUnit(possibleTargetGuid)))
                        return true;
                }
                return false;
            }

            if (IsTargetValid(GetTarget()))
                return true;

            return FindAutoInnervateTarget(ai) != nullptr;
        }

        bool IsTargetValid(Unit* target) override
        {
            return SpellTargetTrigger::IsTargetValid(target) &&
                bot->IsWithinDistInMap(target, 30.0f) &&
                bot->IsWithinLOSInMap(target) &&
                TargetNeedsInnervate(ai, target);
        }
    };

    class LifebloomTankTrigger : public Trigger
    {
    public:
        explicit LifebloomTankTrigger(PlayerbotAI* ai) : Trigger(ai, "lifebloom", 1) {}

        Value<Unit*>* GetTargetValue() override;
        bool IsActive() override
        {
            Unit* target = GetTarget();
            return target
                && ai->IsTank((Player*)target)                                          //target is tank 
                && target->IsAlive()                                                    //target is alive
                && !ai->HasAura("lifebloom", target, true, true, -1, false, 2000, 8)    //target dont have max stacked aura or aura will expire soon
                && ai->CanCastSpell("lifebloom", target, 0)                             //bot can cast spell
                && !target->getAttackers().empty();                                     //target have attackers
        }
    };

    class ClearcastingTrigger : public HasAuraTrigger
    {
    public:
        ClearcastingTrigger(PlayerbotAI* ai) : HasAuraTrigger(ai, "clearcasting") {}
    };
}
