#include "playerbot/playerbot.h"
#include "GruulsLairDungeonActions.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "playerbot/strategy/generic/GruulDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/BossCombatStay.h"

using namespace ai;
using namespace ai::GruulsLair;

bool GruulEnableFightStrategyAction::Execute(Event&) { return GruulEnableGroup(ai); }
bool GruulDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<GruulState>("gruul state")->Reset();
    auto move=context->GetValue<GruulMove>("gruul movement");
    if (move->Get().valid) { bot->GetMotionMaster()->Clear(); bot->StopMoving(); }
    move->Reset();
    BossCombatStay::Restore(ai,"gruul"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}
bool GruulPositionAction::isUseful() { return GruulNeedsPosition(ai) && (!IsReaction() || GruulDanger(ai)); }
bool GruulPositionAction::Execute(Event&) { return GruulPosition(ai); }
bool GruulPositionAction::ShouldReactionInterruptCast() const { return GruulDanger(ai); }
bool GruulCoordinateAction::ShouldReactionInterruptCast() const
{
    for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL,CURRENT_CHANNELED_SPELL,CURRENT_AUTOREPEAT_SPELL,CURRENT_MELEE_SPELL})
        if (Spell* cast=bot->GetCurrentSpell(type))
            if (!GruulAllowsSpell(ai,cast->m_spellInfo,cast->m_targets.getUnitTarget())) return true;
    return false;
}
bool GruulCoordinateAction::isUseful()
{
    if (!GetGruulEncounter(ai).active) return false;
    if (GruulGroupNeedsStrategy(ai) || ShouldReactionInterruptCast()) return true;
    if (GruulPetUnsafe(ai) && bot->GetPet() && bot->GetPet()->GetVictim()) return true;
    Unit* focus=GetGruulTarget(ai);
    if(AI_VALUE(Unit*,"current target")!=focus) return true;
    bool attack=GruulMayStartAttack(ai);
    return attack ? bot->GetVictim()!=focus : bot->GetVictim()!=nullptr;
}
Unit* GruulCoordinateAction::GetTarget() { return GetGruulTarget(ai); }
bool GruulCoordinateAction::Execute(Event&)
{
    // Reaction selection may already have cancelled the disallowed cast.
    // Execute the coordination work instead of re-running the old predicate.
    auto f=GetGruulEncounter(ai);if(!f.active) return false;
    GruulEnableGroup(ai);
    if (ShouldReactionInterruptCast()) ai->InterruptSpell();
    Unit* focus=f.boss;
    context->GetValue<Unit*>("current target")->Set(focus);
    bot->SetSelectionGuid(focus->GetObjectGuid());
    if (GruulPetUnsafe(ai)) GruulRecallPet(ai);
    if (!GruulMayStartAttack(ai))
    {
        bot->AttackStop();
        GruulAllowsDamage(ai); // Record the evaluated hold; retain the focus.
        return true;
    }
    bool result=bot->Attack(focus,!ai->IsRanged(bot) || bot->CanReachWithMeleeAttack(focus));
    if(result) ai->OnCombatStarted();
    if (GruulPetUnsafe(ai)) GruulRecallPet(ai);
    return result;
}
Unit* GruulHealAction::GetTarget() { return ai->GetUnit(recipient); }
bool GruulHealAction::isUseful()
{
    Unit* target=GetGruulHealTarget(ai); if (!target) return false;
    recipient=target->GetObjectGuid(); std::vector<std::string> spells;
    bool moving=bot->IsMoving() || GruulDanger(ai);
    switch (bot->getClass())
    {
    case CLASS_PRIEST: spells=moving ? std::vector<std::string>{"power word: shield","renew"} :
        target->GetHealthPercent()<40 ? std::vector<std::string>{"flash heal","power word: shield","greater heal"} :
        std::vector<std::string>{"greater heal","flash heal"}; break;
    case CLASS_PALADIN: spells=moving ? std::vector<std::string>{"holy shock"} :
        std::vector<std::string>{"holy light","flash of light","holy shock"}; break;
    case CLASS_DRUID: spells=moving ? std::vector<std::string>{"swiftmend","lifebloom","rejuvenation"} :
        std::vector<std::string>{"swiftmend","regrowth","healing touch","lifebloom"}; break;
    case CLASS_SHAMAN: spells=moving ? std::vector<std::string>{} :
        std::vector<std::string>{"lesser healing wave","healing wave"}; break;
    default: return false;
    }
    for (auto const& spell : spells)
        if (ai->CanCastSpell(spell,target,0))
        { SetSpellName(spell); return CastSpellAction::isUseful(); }
    return false;
}
Unit* GruulSupportAction::GetTarget() { return ai->GetUnit(recipient); }
bool GruulSupportAction::isUseful()
{
    auto s=GruulSupport(ai); if (s.name.empty() || (IsReaction() && !s.urgent)) return false;
    recipient=s.target ? s.target->GetObjectGuid() : ObjectGuid(); urgent=s.urgent; SetSpellName(s.name);
    return CastSpellAction::isUseful();
}
bool GruulSupportAction::isPossible() { return CastSpellAction::isPossible() || GruulSupportPossible(ai,GetSpellName(),GetTarget()); }
bool GruulSupportAction::ShouldReactionInterruptCast() const { return urgent; }
bool GruulSupportAction::Execute(Event& event)
{
    bool result=CastSpellAction::Execute(event);
    if (result) GroupBotTrace::LogReason(ai,"gruul_support",GetSpellName().c_str(),GetTarget());
    return result;
}

bool HighKingMaulgarEnableFightStrategyAction::Execute(Event&)
{
    return MaulgarEnableGroup(ai);
}
bool HighKingMaulgarDisableFightStrategyAction::Execute(Event& event)
{
    MaulgarControlDemon(ai);
    context->GetValue<MaulgarState>("maulgar state")->Reset();
    context->GetValue<MaulgarMove>("maulgar movement")->Reset();
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    BossCombatStay::Restore(ai, "maulgar"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}
bool MaulgarPreparationAction::isUseful() { return MaulgarPreparationNeeded(ai); }
bool MaulgarPreparationAction::Execute(Event&) { return MaulgarPrepare(ai); }
bool MaulgarPositionAction::isUseful()
{
    return MaulgarNeedsPosition(ai) && (!IsReaction() || MaulgarUrgentPosition(ai));
}
bool MaulgarPositionAction::Execute(Event&)
{
    return MaulgarPosition(ai);
}
bool MaulgarPositionAction::ShouldReactionInterruptCast() const
{
    return MaulgarUrgentPosition(ai);
}
bool MaulgarCoordinateAction::ShouldReactionInterruptCast() const
{
    for (CurrentSpellTypes type :
         {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL, CURRENT_MELEE_SPELL})
        if (Spell* cast = bot->GetCurrentSpell(type))
            if (!MaulgarAllowsSpell(ai, cast->m_spellInfo, cast->m_targets.getUnitTarget()))
                return true;
    return false;
}
bool MaulgarCoordinateAction::isUseful()
{
    if (!GetMaulgarEncounter(ai).active)
        return false;
    if (MaulgarGroupNeedsStrategy(ai) || ShouldReactionInterruptCast())
        return true;
    if (MaulgarControlCasting(ai))
        return false;
    Unit* focus = GetMaulgarTarget(ai);
    if (!MaulgarAllowsAttack(ai, focus))
        focus = nullptr;
    if (MaulgarPetUnsafe(ai) && bot->GetPet() && bot->GetPet()->GetVictim())
        return true;
    if (!focus)
        return bot->GetVictim() || AI_VALUE(Unit*, "current target");
    return focus != AI_VALUE(Unit*, "current target") || bot->GetVictim() != focus;
}
bool MaulgarCoordinateAction::Execute(Event& event)
{
    if (!isUseful())
        return false;
    MaulgarEnableGroup(ai);
    if (ShouldReactionInterruptCast())
        ai->InterruptSpell();
    Unit* focus = GetMaulgarTarget(ai);
    if (!MaulgarAllowsAttack(ai, focus))
        focus = nullptr;
    if (!focus)
    {
        bot->AttackStop();
        context->GetValue<Unit*>("current target")->Set(nullptr);
        MaulgarRecallPet(ai);
        return true;
    }
    bool result = Attack(event.getOwner() ? event.getOwner() : GetMaster(), focus);
    if (MaulgarPetUnsafe(ai))
        MaulgarRecallPet(ai);
    return result;
}
Unit* MaulgarSupportAction::GetTarget()
{
    return ai->GetUnit(supportTarget);
}
bool MaulgarSupportAction::isUseful()
{
    auto spell = MaulgarSupport(ai);
    if (spell.name.empty() || (IsReaction() && !spell.urgent))
        return false;
    Unit* heal = GetMaulgarHealTarget(ai);
    if (!spell.urgent && heal && heal->GetHealthPercent() < 35)
        return false;
    SetSpellName(spell.name);
    supportTarget = spell.target ? spell.target->GetObjectGuid() : ObjectGuid();
    return CastSpellAction::isUseful();
}
bool MaulgarSupportAction::Execute(Event& event)
{
    Unit* target = GetTarget();
    if (!target)
        return false;
    // The selection reservation may wait through a native global cooldown.
    // Do not repeatedly fail and resume damage while waiting for Spellsteal.
    bool accepted = CastSpellAction::Execute(event);
    bool waiting = !accepted && GetSpellName() == "spellsteal" && MaulgarWaitingShield(ai);
    if (waiting)
        SetDuration(100); // Do not inherit a prior spell's full GCD as the wait duration.
    if (accepted || waiting)
        GroupBotTrace::LogCcGate(ai, "maulgar_shield", "spell=" + GetSpellName() +
            ";result=" + (accepted ? "cast_accepted" : "native_wait"));
    if (accepted)
        GroupBotTrace::LogReason(ai, "maulgar_support", GetSpellName().c_str(), target);
    return accepted || waiting;
}
bool MaulgarSupportAction::isPossible()
{
    // Reaction selection tests possibility before it interrupts the old cast.
    // Recheck ordinary native execution after the reaction has cancelled it.
    return CastSpellAction::isPossible() || MaulgarSupportPossible(ai, GetSpellName(), GetTarget());
}
bool MaulgarSupportAction::ShouldReactionInterruptCast() const
{
    return MaulgarSupport(ai).urgent;
}
Unit* MaulgarHealAction::GetTarget()
{
    return ai->GetUnit(healTarget);
}
bool MaulgarHealAction::isUseful()
{
    Unit* target = IsReaction() ? MaulgarMageHealTarget(ai) : GetMaulgarHealTarget(ai);
    if (!target || MaulgarDanger(ai))
        return false;
    bool mage = target == MaulgarMageHealTarget(ai);
    if (IsReaction())
    {
        if (!mage || !MaulgarMageHealInRange(ai))
            return false;
        if (Spell* current = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            if (PlayerbotAI::IsHealSpell(current->m_spellInfo))
                if (Unit* recipient = current->m_targets.getUnitTarget())
                    if (recipient->IsPlayer() && recipient->IsAlive() &&
                        IsAssignedCouncilSpecialist(ai, static_cast<Player*>(recipient)) &&
                        static_cast<Player*>(recipient)->getClass() == CLASS_MAGE)
                        return false; // Never restart an already useful mage heal.
    }
    healTarget = target->GetObjectGuid();
    std::vector<std::string> spells;
    switch (bot->getClass())
    {
    case CLASS_PRIEST:
        spells = target->GetHealthPercent() < 35 || (mage && target->GetHealthPercent() >= 75)
                     ? std::vector<std::string>{"flash heal", "power word: shield", "greater heal"}
                     : std::vector<std::string>{"greater heal", "flash heal"};
        break;
    case CLASS_PALADIN:
        spells = mage && target->GetHealthPercent() >= 75 ?
            std::vector<std::string>{"flash of light", "holy light"} :
            mage && target->GetHealthPercent() < 40 ?
            std::vector<std::string>{"holy shock", "holy light", "flash of light"} :
            std::vector<std::string>{"holy light", "flash of light"};
        break;
    case CLASS_DRUID:
        spells = mage && target->GetHealthPercent() >= 80 ?
            std::vector<std::string>{"lifebloom", "rejuvenation", "regrowth", "healing touch"} :
            std::vector<std::string>{"swiftmend", "regrowth", "healing touch", "lifebloom", "rejuvenation"};
        break;
    case CLASS_SHAMAN:
        spells = {"lesser healing wave", "healing wave"};
        break;
    default:
        return false;
    }
    for (auto const& spell : spells)
        if (ai->CanCastSpell(spell, target, 0) || (IsReaction() && MaulgarMageHealPossible(ai, spell, target)))
        {
            SetSpellName(spell);
            return IsReaction() || CastSpellAction::isUseful();
        }
    return false;
}
bool MaulgarHealAction::isPossible()
{
    return CastSpellAction::isPossible() || (IsReaction() && MaulgarMageHealPossible(ai, GetSpellName(), GetTarget()));
}
bool MaulgarHealAction::ShouldReactionInterruptCast() const
{
    Unit* target = ai->GetUnit(healTarget);
    return IsReaction() && target && target == MaulgarMageHealTarget(ai);
}
bool MaulgarHealAction::Execute(Event& event)
{
    Unit* target = GetTarget();
    bool magePriority = target && target == MaulgarMageHealTarget(ai);
    float mageHealth = magePriority ? target->GetHealthPercent() : 100.f;
    if (magePriority && MaulgarMageHealInRange(ai) &&
        !MaulgarDanger(ai) && bot->IsMoving())
    {
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        ai->GetAiObjectContext()->GetValue<MaulgarMove>("maulgar movement")->Reset();
    }
    bool accepted = CastSpellAction::Execute(event);
    if (magePriority)
        GroupBotTrace::LogCcGate(ai, "maulgar_mage_heal", "spell=" + GetSpellName() +
            ";target_guid=" + std::to_string(target->GetObjectGuid().GetRawValue()) +
            ";health_pct=" + std::to_string(mageHealth) +
            ";result=" + (accepted ? "cast_accepted" : "native_rejected"));
    if (accepted)
        GroupBotTrace::LogReason(ai, "maulgar_healing", GetSpellName().c_str(), target,
                                 "health_pct=" + std::to_string(target->GetHealthPercent()));
    return accepted;
}
bool MaulgarDemonAction::isUseful()
{
    return MaulgarDemonNeeded(ai) && (!IsReaction() || MaulgarDemonUrgent(ai));
}
bool MaulgarDemonAction::ShouldReactionInterruptCast() const
{
    return MaulgarDemonUrgent(ai);
}
bool MaulgarDemonAction::ShouldReactionInterruptMovement() const
{
    return MaulgarDemonUrgent(ai);
}
bool MaulgarDemonAction::Execute(Event&)
{
    return MaulgarControlDemon(ai);
}

HighKingMaulgarAttackTargetAction::HighKingMaulgarAttackTargetAction(PlayerbotAI* ai, std::string name,
                                                                     uint32 targetEntry, float x, float y, float z)
    : AttackAction(ai, name), targetEntry(targetEntry), positionX(x), positionY(y), positionZ(z)
{
}

bool HighKingMaulgarAttackTargetAction::Execute(Event& event)
{
    Unit* target = FindCreature(ai, targetEntry);
    if (!target || target != GetMaulgarTarget(ai))
        return false;

    if (AI_VALUE(Unit*, "current target") != target)
        return Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);

    return MaulgarPosition(ai);
}

HighKingMaulgarMainTankAction::HighKingMaulgarMainTankAction(PlayerbotAI* ai)
    : HighKingMaulgarAttackTargetAction(ai, "high king maulgar main tank", NPC_HIGH_KING_MAULGAR, 90.686f, 167.047f,
                                        -13.234f)
{
}

HighKingMaulgarBlindeyeTankAction::HighKingMaulgarBlindeyeTankAction(PlayerbotAI* ai)
    : HighKingMaulgarAttackTargetAction(ai, "high king maulgar blindeye tank", NPC_BLINDEYE_THE_SEER, 99.681f, 213.989f,
                                        -10.345f)
{
}

HighKingMaulgarOlmTankAction::HighKingMaulgarOlmTankAction(PlayerbotAI* ai)
    : HighKingMaulgarAttackTargetAction(ai, "high king maulgar olm tank", NPC_OLM_THE_SUMMONER, 101.050f, 219.359f,
                                        -9.503f)
{
}

HighKingMaulgarKroshMageTankAction::HighKingMaulgarKroshMageTankAction(PlayerbotAI* ai)
    : HighKingMaulgarAttackTargetAction(ai, "high king maulgar krosh mage tank", NPC_KROSH_FIREHAND, 116.880f, 166.208f,
                                        -14.231f)
{
}

bool HighKingMaulgarKroshMageTankAction::Execute(Event& event)
{
    Unit* krosh = FindCreature(ai, NPC_KROSH_FIREHAND);
    if (!krosh)
        return false;

    if (krosh->HasAura(SPELL_KROSH_SPELL_SHIELD) && ai->CanCastSpell("spellsteal", krosh, 0))
        return ai->CastSpell("spellsteal", krosh);

    if (!bot->HasAura(SPELL_KROSH_SPELL_SHIELD) && ai->CanCastSpell("fire ward", bot, 0))
        return ai->CastSpell("fire ward", bot);

    const float distance = bot->GetDistance(krosh, true, DIST_CALC_COMBAT_REACH);
    if (distance < 15.0f)
    {
        ai->InterruptSpell();
        return MaulgarPosition(ai);
    }

    return HighKingMaulgarAttackTargetAction::Execute(event);
}

HighKingMaulgarKigglerMoonkinTankAction::HighKingMaulgarKigglerMoonkinTankAction(PlayerbotAI* ai)
    : HighKingMaulgarAttackTargetAction(ai, "high king maulgar kiggler moonkin tank", NPC_KIGGLER_THE_CRAZED)
{
}

bool HighKingMaulgarKigglerMoonkinTankAction::Execute(Event& event)
{
    if (!ai->HasAura("moonkin form", bot) && ai->CanCastSpell("moonkin form", bot, 0))
        return ai->CastSpell("moonkin form", bot);

    Unit* kiggler = FindCreature(ai, NPC_KIGGLER_THE_CRAZED);
    if (!kiggler)
        return false;

    if (bot->GetDistance(kiggler, true, DIST_CALC_COMBAT_REACH) < 27.0f)
    {
        ai->InterruptSpell();
        return MaulgarPosition(ai);
    }

    return HighKingMaulgarAttackTargetAction::Execute(event);
}

bool HighKingMaulgarDpsPriorityAction::Execute(Event& event)
{
    Unit* target = FindCreature(ai, NPC_BLINDEYE_THE_SEER);
    if (!target)
        target = FindCreature(ai, NPC_OLM_THE_SUMMONER);

    if (!target && ai->IsRanged(bot))
        target = FindCreature(ai, NPC_KROSH_FIREHAND);

    if (!target)
        target = FindCreature(ai, NPC_KIGGLER_THE_CRAZED);

    if (!target && !FindCreature(ai, NPC_KROSH_FIREHAND))
        target = FindCreature(ai, NPC_HIGH_KING_MAULGAR);

    if (!target || AI_VALUE(Unit*, "current target") == target)
        return false;

    return Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
}

bool HighKingMaulgarAvoidWhirlwindAction::Execute(Event& /*event*/)
{
    Unit* maulgar = FindCreature(ai, NPC_HIGH_KING_MAULGAR);
    if (!maulgar)
        return false;

    ai->InterruptSpell();
    return MaulgarPosition(ai);
}

bool HighKingMaulgarAvoidKroshAction::Execute(Event& /*event*/)
{
    Unit* krosh = FindCreature(ai, NPC_KROSH_FIREHAND);
    if (!krosh)
        return false;

    ai->InterruptSpell();
    return MaulgarPosition(ai);
}

bool HighKingMaulgarBanishFelStalkerAction::Execute(Event& /*event*/)
{
    return MaulgarControlDemon(ai);
}
