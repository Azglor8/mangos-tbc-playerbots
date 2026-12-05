#include "playerbot/strategy/generic/FleshbeastPolicy.h"

#include "playerbot/playerbot.h"
#include "KarazhanDungeonActions.h"
#include "playerbot/strategy/generic/KarazhanDungeonHelpers.h"
#include "playerbot/strategy/generic/AranPolicy.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/BossCombatStay.h"
#include "playerbot/strategy/Action.h"
#include "playerbot/strategy/generic/CcAoeSafety.h"
#include "playerbot/strategy/generic/ThreatStrategy.h"
#include "playerbot/strategy/generic/PullStrategy.h"
#include "PullActions.h"
#include "ReachTargetActions.h"

using namespace ai;

bool SpellfilcherPositionAction::isUseful()
{
    return !Karazhan::SpellfilcherMoving(ai) && Karazhan::SpellfilcherNeedsPosition(ai);
}

bool SpellfilcherPositionAction::Execute(Event&)
{
    float x, y, z;
    if (!isUseful() || !Karazhan::GetSpellfilcherPosition(ai, x, y, z)) return false;
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    auto value = context->GetValue<Karazhan::SpellfilcherMoveState>("spellfilcher movement");
    auto state = value->Get();
    state.moving = moved;
    // Give the ordinary tank rotation time between legs to refresh threat.
    state.retryAfter = WorldTimer::getMSTime() + (moved ? 1500 : 2500);
    value->Set(state);
    GroupBotTrace::LogReason(ai, "spellfilcher_position", moved ? "drag_away_preserving_healer_reach" : "path_submission_failed",
        Karazhan::GetTankedSpellfilcher(ai), "volley_radius=" + std::to_string(Karazhan::SpellfilcherVolleyRadius()));
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    return moved;
}

bool OperaSpotlightPositionAction::isUseful()
{
    return !Karazhan::OperaSpotlightMoving(ai) && Karazhan::OperaSpotlightNeedsPosition(ai);
}

bool OperaSpotlightPositionAction::Execute(Event&)
{
    float x, y, z;
    if (!isUseful() || !Karazhan::GetOperaSpotlightPosition(ai, x, y, z)) return false;
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    auto value = context->GetValue<Karazhan::SpellfilcherMoveState>("spellfilcher movement");
    auto state = value->Get();
    state.moving = moved;
    state.retryAfter = WorldTimer::getMSTime() + (moved ? 1500 : 2500);
    value->Set(state);
    GroupBotTrace::LogReason(ai, "opera_spotlight_position", moved ? "drag_mobs_out_of_spotlight" : "path_submission_failed",
        Karazhan::GetTankedOperaMob(ai), "spotlight_radius=" + std::to_string(Karazhan::OperaSpotlightRadius()));
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    return moved;
}

bool WatchmanMoveAction::isUseful()
{
    if (!Karazhan::WatchmanNeedsMove(ai, move)) return false;
    if (move == ArcaneWatchmanPolicy::Move::Escape) return true;
    auto const state = context->GetValue<Karazhan::WatchmanState>("watchman state")->Get();
    // Tanks need rotation time between legs to refresh threat on the mob that follows.
    uint32 const gap = move == ArcaneWatchmanPolicy::Move::Separate ? 1500 : 1000;
    return !bot->IsNonMeleeSpellCasted(false) && !sServerFacade.isMoving(bot) &&
        (!state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) >= gap);
}

bool WatchmanMoveAction::Execute(Event&)
{
    if (!isUseful()) return false;
    bool const escape = move == ArcaneWatchmanPolicy::Move::Escape;
    if (escape) ai->InterruptSpell();
    float x, y, z;
    bool const found = Karazhan::GetWatchmanPosition(ai, move, x, y, z);
    bool const moved = found && MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    // A short decision duration lets instants and healing run during travel.
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<Karazhan::WatchmanState>("watchman state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    state.lastMove = now; state.moveReserved = moved; state.escaping = moved && escape;
    if (moved) { state.moveX = x; state.moveY = y; state.moveZ = z; state.noSpotUntil = 0; state.legUntil = now + 3500; }
    // No valid spot: back off and let normal actions run, never freeze the bot.
    else state.noSpotUntil = now + (escape ? 1500 : 3000);
    value->Set(state);
    char const* job = escape ? "overload_escape" : move == ArcaneWatchmanPolicy::Move::Spread ? "support_spread" : "tank_separate";
    GroupBotTrace::LogReason(ai, std::string("watchman_position|") + job, moved ? "moved" : (found ? "path_failed" : "no_safe_spot"),
        Karazhan::GetWatchmanTankTarget(ai));
    return moved;
}

bool WatchmanTankAction::isUseful()
{
    return Karazhan::WatchmanNeedsTankAction(ai);
}

bool WatchmanTankAction::Execute(Event& event)
{
    Unit* target = Karazhan::GetWatchmanTankTarget(ai);
    if (!target) return false;
    bool acted = false;
    if (AI_VALUE(Unit*, "current target") != target || bot->GetVictim() != target)
    {
        if (AI_VALUE(Unit*, "current target") != target) Karazhan::StopAttumenDamage(ai, true);
        acted = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    }
    if (Karazhan::WatchmanNeedsTaunt(ai, target))
    {
        std::string const taunt = Karazhan::GetWatchmanTauntSpell(ai);
        // Righteous Defense is cast on the friendly victim, not on the mob.
        Unit* tauntTarget = taunt == "righteous defense" ? target->GetVictim() : target;
        if (tauntTarget && ai->CanCastSpell(taunt, tauntTarget, 0) && ai->CastSpell(taunt, tauntTarget))
        {
            GroupBotTrace::LogReason(ai, "watchman_tank", "taunt_assigned_watchman", target, "spell=" + taunt);
            return true;
        }
    }
    GroupBotTrace::LogReason(ai, "watchman_tank", acted ? "assigned_watchman" : "waiting_for_threat", target);
    return acted;
}

bool FleshbeastTankAction::isUseful()
{
    return Karazhan::FleshbeastNeedsTankAction(ai);
}

bool FleshbeastTankAction::Execute(Event& event)
{
    Unit* target = Karazhan::GetFleshbeastTankTarget(ai);
    if (!target) return false;
    bool acted = false;
    if (AI_VALUE(Unit*, "current target") != target || bot->GetVictim() != target)
    {
        if (AI_VALUE(Unit*, "current target") != target) Karazhan::StopAttumenDamage(ai, true);
        acted = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    }
    auto value = context->GetValue<Karazhan::FleshbeastState>("fleshbeast state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    bool const same = state.pickupTarget == target->GetObjectGuid();
    bool const verify = same && state.pickupCheckAt != 0;
    if (verify && ai::FleshbeastPolicy::PickupCheckPending(now, state.pickupCheckAt)) return acted;
    bool const held = target->GetVictim() == bot;
    bool const tauntMissed = verify && state.pickupWasTaunt && !held;
    if (verify)
        GroupBotTrace::LogReason(ai, "fleshbeast_tank", held ? "pickup_confirmed" : "pickup_not_confirmed", target);
    state.pickupTarget = target->GetObjectGuid();
    state.pickupCheckAt = 0;
    state.pickupWasTaunt = false;
    value->Set(state);

    auto castPickup = [&](char const* spell, Unit* recipient, bool taunt)
    {
        if (!recipient || !ai->CanCastSpell(spell, recipient, 0) || !ai->CastSpell(spell, recipient))
            return false;
        state.pickupWasTaunt = taunt;
        state.pickupCheckAt = now + ai::FleshbeastPolicy::PickupVerifyDelayMs;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "fleshbeast_tank", taunt ? "taunt_attempt" : "snap_threat_attempt",
            target, std::string("spell=") + spell);
        return true;
    };
    auto tryTaunt = [&]()
    {
        if (!Karazhan::WatchmanNeedsTaunt(ai, target)) return false;
        std::string const taunt = Karazhan::GetWatchmanTauntSpell(ai);
        return castPickup(taunt.c_str(), taunt == "righteous defense" ? target->GetVictim() : target, true);
    };
    auto tryThreat = [&]()
    {
        // Only the assigned mob. Do not bounce an Avenger's Shield into a
        // nearby crowd-control target or pull extra trash to recover this one.
        switch (bot->getClass())
        {
            case CLASS_PALADIN:
                return castPickup("exorcism", target, false) || castPickup("judgement", target, false);
            case CLASS_DRUID:
                return castPickup("mangle (bear)", target, false) || castPickup("faerie fire (feral)", target, false);
            case CLASS_WARRIOR:
                return castPickup("shield slam", target, false) || castPickup("revenge", target, false);
            default: return false;
        }
    };
    if (!held)
    {
        Unit* victim = target->GetVictim();
        Player* player = victim ? victim->GetBeneficiaryPlayer() : nullptr;
        // Rescue a healer immediately, unless the last taunt failed to
        // transfer this particular mob. Otherwise open with real threat.
        if (!tauntMissed && player && PlayerbotAI::IsHeal(player) && tryTaunt()) return true;
        if (tryThreat() || tryTaunt()) return true;
    }
    if (!held)
        GroupBotTrace::LogReason(ai, "fleshbeast_tank", acted ? "assigned_fleshbeast" : "waiting_for_threat", target);
    return acted;
}

bool FleshbeastMoveAction::isUseful()
{
    if (!Karazhan::FleshbeastNeedsMove(ai, urgentOnly)) return false;
    if (urgentOnly) return true;
    auto const state = context->GetValue<Karazhan::FleshbeastState>("fleshbeast state")->Get();
    uint32 const gap = PlayerbotAI::IsTank(bot) ? 2500 : 1200;
    return !bot->IsNonMeleeSpellCasted(false) && !sServerFacade.isMoving(bot) &&
        (!state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) >= gap);
}

bool FleshbeastMoveAction::Execute(Event&)
{
    if (!isUseful()) return false;
    if (urgentOnly) ai->InterruptSpell();
    float x, y, z;
    bool const found = Karazhan::GetFleshbeastPosition(ai, urgentOnly, x, y, z);
    bool const moved = found && MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<Karazhan::FleshbeastState>("fleshbeast state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    state.lastMove = now; state.moveReserved = moved; state.escaping = moved && urgentOnly;
    if (moved) { state.moveX = x; state.moveY = y; state.moveZ = z; state.noSpotUntil = 0; state.legUntil = now + 3000; }
    else state.noSpotUntil = now + (urgentOnly ? 1500 : 3000);
    value->Set(state);
    char const* job = PlayerbotAI::IsTank(bot) ? "tank_turn" : (urgentOnly ? "cone_escape" : "support_position");
    GroupBotTrace::LogReason(ai, std::string("fleshbeast_position|") + job, moved ? "moved" : (found ? "path_failed" : "no_safe_spot"),
        AI_VALUE(Unit*, "current target"));
    return moved;
}

bool FleshbeastHealAction::isUseful()
{
    return Karazhan::GetFleshbeastHealTarget(ai, bot->IsInCombat()) != nullptr;
}

bool FleshbeastHealAction::Execute(Event&)
{
    Player* target = Karazhan::GetFleshbeastHealTarget(ai, bot->IsInCombat());
    if (!target) return false;
    float const hp = target->GetHealthPercent();
    std::vector<std::string> spells;
    switch (bot->getClass())
    {
        case CLASS_PRIEST:
            if (hp < 60.0f) spells.push_back("power word: shield");
            if (hp < 75.0f) spells.push_back("flash heal");
            spells.push_back("greater heal");
            spells.push_back("flash heal");
            spells.push_back("renew");
            break;
        case CLASS_PALADIN:
            if (hp < 60.0f) spells.push_back("holy shock");
            spells.push_back("flash of light");
            spells.push_back("holy light");
            break;
        case CLASS_SHAMAN:
            if (hp < 70.0f) spells.push_back("lesser healing wave");
            spells.push_back("healing wave");
            spells.push_back("lesser healing wave");
            break;
        case CLASS_DRUID:
            if (hp < 65.0f) spells.push_back("swiftmend");
            spells.push_back("regrowth");
            spells.push_back("rejuvenation");
            spells.push_back("lifebloom");
            spells.push_back("healing touch");
            break;
        default:
            return false;
    }
    for (std::string const& spell : spells)
    {
        if (ai->CanCastSpell(spell, target, 0) && ai->CastSpell(spell, target))
        {
            GroupBotTrace::LogReason(ai, "fleshbeast_heal", bot->IsInCombat() ? "gaping_maw_combat" : "gaping_maw_noncombat", target, "spell=" + spell);
            return true;
        }
    }
    return false;
}

bool FleshbeastDefensiveAction::isUseful()
{
    return !Karazhan::GetFleshbeastDefensiveSpell(ai).empty();
}

bool FleshbeastDefensiveAction::Execute(Event&)
{
    std::string const spell = Karazhan::GetFleshbeastDefensiveSpell(ai);
    if (spell.empty()) return false;
    ai->InterruptSpell();
    if (ai->CastSpell(spell, bot))
    {
        GroupBotTrace::LogReason(ai, "fleshbeast_defensive", "survival_or_threat_drop", bot, "spell=" + spell);
        return true;
    }
    return false;
}

bool PrinceMalchezaarEnableFightStrategyAction::Execute(Event&) { return Karazhan::PrinceEnableGroup(ai); }
bool PrinceMalchezaarDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<Karazhan::PrinceState>("prince state")->Reset();
    context->GetValue<Karazhan::PrinceMovePlan>("prince movement")->Reset();
    bot->GetMotionMaster()->Clear(); bot->StopMoving();
    BossCombatStay::Restore(ai, "prince"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}
bool PrinceMoveAction::isUseful()
{
    return Karazhan::PrinceNeedsPosition(ai) && (!IsReaction() || Karazhan::PrinceEscaping(ai));
}
bool PrinceMoveAction::ShouldReactionInterruptCast() const { return Karazhan::PrinceEscaping(ai); }
bool PrinceMoveAction::Execute(Event&) { return Karazhan::PrinceMove(ai); }
bool PrinceCoordinateAction::ShouldReactionInterruptCast() const
{
    for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL, CURRENT_MELEE_SPELL})
        if (Spell* spell = bot->GetCurrentSpell(type))
            if (!Karazhan::PrinceAllowsSpell(ai, spell->m_spellInfo, spell->m_targets.getUnitTarget())) return true;
    return false;
}
bool PrinceCoordinateAction::isUseful()
{
    auto f = Karazhan::GetPrinceEncounter(ai); if (!f.active) return false;
    if (Karazhan::PrinceGroupNeedsStrategy(ai) || ShouldReactionInterruptCast()) return true;
    if (Karazhan::PrincePetNeedsRecall(ai) && bot->GetPet() && bot->GetPet()->GetVictim()) return true;
    if (bot->GetPet() && bot->GetPet()->IsAlive() && !bot->GetPet()->GetVictim() && !Karazhan::PrincePetNeedsRecall(ai)) return true;
    Unit* focus = Karazhan::GetPrinceTarget(ai);
    if (!focus) return bot->GetVictim() || AI_VALUE(Unit*, "current target");
    return focus != AI_VALUE(Unit*, "current target") || bot->GetVictim() != focus;
}
bool PrinceCoordinateAction::Execute(Event& event)
{
    if (!isUseful()) return false;
    Karazhan::PrinceEnableGroup(ai);
    Unit* focus = Karazhan::GetPrinceTarget(ai);
    if (!focus || ShouldReactionInterruptCast()) Karazhan::StopAttumenDamage(ai, true);
    if (Karazhan::PrincePetNeedsRecall(ai)) Karazhan::PrinceRecallPet(ai);
    if (!focus) return true;
    GroupBotTrace::LogReason(ai, "prince_focus", "boss_only_under_main_tank_threat", focus);
    bool result = Attack(event.getOwner() ? event.getOwner() : GetMaster(), focus);
    // AttackAction also commands pets: immediately recall an unsafe one.
    if (Karazhan::PrincePetNeedsRecall(ai)) Karazhan::PrinceRecallPet(ai);
    return result;
}
Unit* PrinceHealAction::GetTarget() { return Karazhan::GetPrinceHealTarget(ai); }
bool PrinceHealAction::isUseful()
{
    Unit* target = GetTarget(); if (!target || Karazhan::PrinceEscaping(ai)) return false;
    std::vector<std::string> spells;
    switch (bot->getClass())
    {
        case CLASS_PRIEST: spells = target->GetHealthPercent() < 35 ? std::vector<std::string>{"flash heal", "greater heal"} : std::vector<std::string>{"greater heal", "flash heal"}; break;
        case CLASS_PALADIN: spells = {"holy light", "flash of light"}; break;
        case CLASS_DRUID: spells = {"swiftmend", "regrowth", "healing touch", "rejuvenation"}; break;
        case CLASS_SHAMAN: spells = {"lesser healing wave", "healing wave"}; break;
        default: return false;
    }
    for (std::string const& spell : spells)
        if (ai->CanCastSpell(spell, target, 0))
        { SetSpellName(spell); return CastSpellAction::isUseful(); }
    return false;
}
Unit* PrinceDispelAction::GetTarget() { return Karazhan::GetPrinceDispelTarget(ai); }
bool PrinceDispelAction::isUseful()
{
    Unit* target = GetTarget(); if (!target || Karazhan::PrinceEscaping(ai)) return false;
    std::string spell = bot->getClass() == CLASS_PRIEST ? "dispel magic" : bot->getClass() == CLASS_PALADIN ? "cleanse" : "";
    if (spell.empty() || !ai->CanCastSpell(spell, target, 0)) return false;
    SetSpellName(spell); return CastSpellAction::isUseful();
}
bool PrinceDefensiveAction::isUseful()
{
    std::string spell = Karazhan::GetPrinceDefensiveSpell(ai);
    if (spell.empty()) return false;
    SetSpellName(spell); return CastSpellAction::isUseful();
}
bool PrinceBurstAction::isUseful()
{
    auto f = Karazhan::GetPrinceEncounter(ai);
    if (!f.active || f.phase != 3 || PlayerbotAI::IsHeal(bot) || PlayerbotAI::IsTank(bot) ||
        Karazhan::PrinceEscaping(ai) || !Karazhan::PrinceAllowsAttack(ai, f.boss)) return false;
    for (std::string const& spell : {"heroism", "bloodlust", "arcane power", "icy veins", "combustion", "adrenaline rush", "rapid fire", "avenging wrath"})
        if (!ai->HasAura(spell, bot) && ai->CanCastSpell(spell, bot, 0))
        { SetSpellName(spell); return CastSpellAction::isUseful(); }
    return false;
}

bool NetherspiteEnableFightStrategyAction::Execute(Event&) { return Karazhan::NetherspiteEnableGroup(ai); }

bool NetherspiteDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<Karazhan::NetherspiteState>("netherspite state")->Reset();
    context->GetValue<Karazhan::NetherspiteMovePlan>("netherspite movement")->Reset();
    bot->GetMotionMaster()->Clear(); bot->StopMoving();
    BossCombatStay::Restore(ai, "netherspite"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}
bool NetherspiteMoveAction::Execute(Event&) { return Karazhan::NetherspiteMove(ai); }
bool NetherspiteMoveAction::isUseful() { return Karazhan::NetherspiteNeedsPosition(ai); }
bool NetherspiteMoveAction::ShouldReactionInterruptCast() const { return Karazhan::NetherspiteNeedsPosition(ai); }
bool NetherspiteCoordinateAction::ShouldReactionInterruptCast() const
{
    for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
        if (Spell* spell = bot->GetCurrentSpell(type))
            if (!Karazhan::NetherspiteAllowsSpell(ai, spell->m_spellInfo, spell->m_targets.getUnitTarget())) return true;
    return false;
}
bool NetherspiteCoordinateAction::isUseful()
{
    auto fight = Karazhan::GetNetherspiteEncounter(ai);
    if (!fight.active) return false;
    if (Karazhan::NetherspiteGroupNeedsStrategy(ai) || ShouldReactionInterruptCast()) return true;
    Unit* focus = Karazhan::GetNetherspiteTarget(ai);
    if (!Karazhan::NetherspiteAllowsAttack(ai, focus)) focus = nullptr;
    if (!focus) return bot->GetVictim() || AI_VALUE(Unit*, "current target") || (bot->GetPet() && bot->GetPet()->GetVictim());
    return focus != AI_VALUE(Unit*, "current target") || bot->GetVictim() != focus;
}
bool NetherspiteCoordinateAction::Execute(Event& event)
{
    if (!isUseful()) return false;
    Karazhan::NetherspiteEnableGroup(ai);
    Unit* focus = Karazhan::GetNetherspiteTarget(ai);
    if (!Karazhan::NetherspiteAllowsAttack(ai, focus)) focus = nullptr;
    if (!focus || ShouldReactionInterruptCast()) Karazhan::StopAttumenDamage(ai, true);
    if (!focus) return true;
    GroupBotTrace::LogReason(ai, "netherspite_focus", "live_red_owner_or_banish", focus);
    return Attack(event.getOwner() ? event.getOwner() : GetMaster(), focus);
}

bool AranDisableFightStrategyAction::Execute(Event& event)
{
    Karazhan::StopAttumenDamage(ai, true);
    context->GetValue<Karazhan::AranState>("aran state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    BossCombatStay::Restore(ai, "aran"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}

bool AranCoordinateAction::ShouldReactionInterruptCast() const
{
    for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL, CURRENT_MELEE_SPELL})
        if (Spell* spell = bot->GetCurrentSpell(type))
            if (!Karazhan::AranAllowsSpell(ai, spell->m_spellInfo, spell->m_targets.getUnitTarget())) return true;
    return false;
}
bool AranCoordinateAction::isUseful()
{
    if (!Karazhan::GetAranEncounter(ai).active) return false;
    if (ShouldReactionInterruptCast()) return true;
    Unit* focus = Karazhan::GetAranTarget(ai);
    if (Karazhan::AranEscaping(ai)) focus = nullptr;
    if (!focus) return bot->GetVictim() || AI_VALUE(Unit*, "current target") || (bot->GetPet() && bot->GetPet()->GetVictim());
    return focus != AI_VALUE(Unit*, "current target") || focus != bot->GetVictim() ||
        (bot->GetPet() && bot->GetPet()->GetVictim() && bot->GetPet()->GetVictim() != focus);
}
bool AranCoordinateAction::Execute(Event& event)
{
    if (!isUseful()) return false;
    Unit* focus = Karazhan::AranEscaping(ai) ? nullptr : Karazhan::GetAranTarget(ai);
    if (!focus || focus != AI_VALUE(Unit*, "current target") || ShouldReactionInterruptCast()) Karazhan::StopAttumenDamage(ai, true);
    if (!focus) return true;
    GroupBotTrace::LogReason(ai, "aran_focus", focus->GetEntry() == Karazhan::NPC_ARAN_ELEMENTAL ? "kill_uncontrolled_elemental" : "boss_burn", focus);
    return Attack(event.getOwner() ? event.getOwner() : GetMaster(), focus);
}

bool AranMoveAction::ShouldReactionInterruptCast() const { return Karazhan::AranEscaping(ai); }
bool AranMoveAction::isPossible()
{
    return Karazhan::AranMovementLocked(ai) ? true : MovementAction::isPossible();
}
bool AranMoveAction::isUseful()
{
    auto const fight = Karazhan::GetAranEncounter(ai);
    if (!fight.active) return false;
    if (fight.wreath) return sServerFacade.isMoving(bot);
    if (!Karazhan::AranNeedsPosition(ai)) return false;
    bool const escape = Karazhan::AranEscaping(ai);
    if (routine == escape) return false;
    if (IsReaction() && !escape) return false;
    auto const state = context->GetValue<Karazhan::AranState>("aran state")->Get();
    bool safeDestination = !fight.explosion || fight.boss->GetDistance(state.moveX, state.moveY, state.moveZ) > 24.0f;
    for (Karazhan::AranHazard const& hazard : fight.blizzards)
        if (hazard.eta <= AranPolicy::ESCAPE_ETA &&
            std::hypot(state.moveX - hazard.x, state.moveY - hazard.y) < hazard.radius + AranPolicy::BLIZZARD_CLEAR) safeDestination = false;
    if (state.moveReserved && safeDestination && sServerFacade.isMoving(bot) &&
        WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 4000) return false;
    return escape || (!bot->IsNonMeleeSpellCasted(false) && !sServerFacade.isMoving(bot) &&
        (!state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) >= 1000));
}
bool AranMoveAction::Execute(Event&)
{
    if (!isUseful()) return false;
    auto value = context->GetValue<Karazhan::AranState>("aran state");
    if (Karazhan::AranMovementLocked(ai))
    {
        ai->StopMoving();
        auto state = value->Get(); state.moveReserved = false; value->Set(state);
        GroupBotTrace::LogReason(ai, "aran_move", "flame_wreath_hold");
        return true;
    }
    bool const escape = Karazhan::AranEscaping(ai);
    // Before 2026-10-14 a failing escape reaction owned every update: the bot
    // never healed, attacked or used an immunity while standing in the hazard.
    if (escape && Karazhan::AranEscapeStalled(ai))
    {
        GroupBotTrace::LogReason(ai, "aran_move", "escape_stalled_trapped", Karazhan::GetAranEncounter(ai).boss);
        return false;
    }
    float x, y, z;
    if (!Karazhan::GetAranPosition(ai, x, y, z))
    {
        auto const fight = Karazhan::GetAranEncounter(ai);
        // Never leave a bot at Aran's feet for an Explosion because every
        // collision-checked spot was rejected (2026-11-17: all of them, twice).
        if (escape && fight.explosion && AranPolicy::ExplosionFallback(Karazhan::ARAN_CENTER_X, Karazhan::ARAN_CENTER_Y,
            fight.boss->GetPositionX(), fight.boss->GetPositionY(), bot->GetPositionX(), bot->GetPositionY(), x, y))
        {
            z = Karazhan::ARAN_FLOOR_Z;
            float floor = z; bot->UpdateAllowedPositionZ(x, y, floor);
            if (std::isfinite(floor) && std::fabs(floor - Karazhan::ARAN_FLOOR_Z) <= 2.0f) z = floor;
            ai->InterruptSpell();
            bot->GetMotionMaster()->Clear(); bot->StopMoving();
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
            Karazhan::AranNoteEscape(ai);
            auto state = value->Get();
            state.lastMove = WorldTimer::getMSTime(); state.moveReserved = true; state.moveX = x; state.moveY = y; state.moveZ = z;
            value->Set(state);
            SetDuration(sPlayerbotAIConfig.reactDelay);
            GroupBotTrace::LogReason(ai, "aran_move", "explosion_fallback_escape", fight.boss);
            return true;
        }
        if (escape)
        {
            Karazhan::AranMarkTrapped(ai, AranPolicy::NO_DESTINATION_MS);
            GroupBotTrace::LogReason(ai, "aran_move", "no_escape_destination", Karazhan::GetAranEncounter(ai).boss, Karazhan::AranEscapeCause(ai));
        }
        return false;
    }
    if (escape) ai->InterruptSpell();
    bool const entering = AranPolicy::OutsideLibrary(std::hypot(bot->GetPositionX() - Karazhan::ARAN_CENTER_X, bot->GetPositionY() - Karazhan::ARAN_CENTER_Y));
    bool moved = MoveTo(bot->GetMapId(), x, y, z, false, escape, false, true) && sServerFacade.isMoving(bot);
    bool fallback = false;
    // Never leave the bot standing in a hazard after a path failure (Gruul
    // lesson): the spot passed floor, room, LoS and patch checks.
    if (!moved && escape && bot->GetDistance(x, y, z) > 1.0f)
    {
        bot->GetMotionMaster()->Clear(); bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
        moved = fallback = true;
    }
    if (moved && escape) Karazhan::AranNoteEscape(ai);
    auto state = value->Get(); state.lastMove = WorldTimer::getMSTime(); state.moveReserved = moved;
    if (moved) { state.moveX = x; state.moveY = y; state.moveZ = z; SetDuration(sPlayerbotAIConfig.reactDelay); }
    value->Set(state);
    GroupBotTrace::LogReason(ai, "aran_move", !moved ? "path_failed" : fallback ? "native_fallback_escape" : entering ? "enter_library" :
        escape ? "escape_explosion_or_blizzard" : "counterspell_safe_position", Karazhan::GetAranEncounter(ai).boss,
        escape ? Karazhan::AranEscapeCause(ai) : "");
    return moved;
}

Unit* AranInterruptAction::GetTarget() { return Karazhan::GetAranEncounter(ai).boss; }
bool AranInterruptAction::ShouldReactionInterruptCast() const
{
    // isUseful already refused a bot that is healing (AranInterruptBusy).
    return bot->IsNonMeleeSpellCasted(true) && !Karazhan::AranInterruptBusy(bot);
}
bool AranInterruptAction::isUseful()
{
    Unit* boss = GetTarget();
    if (!boss || Karazhan::GetAranInterrupter(ai) != bot) return false;
    std::string const spell = Karazhan::GetAranInterruptSpell(ai, boss);
    if (spell.empty()) return false;
    SetSpellName(spell);
    return CastSpellAction::isUseful() && ai->CanCastSpell(GetSpellName(), boss, 0);
}
Unit* AranBanishAction::GetTarget() { return Karazhan::GetAranBanishTarget(ai); }
bool AranBanishAction::isUseful()
{
    Unit* add = GetTarget();
    return bot->getClass() == CLASS_WARLOCK && add && !Karazhan::AranControlled(add) &&
        !Karazhan::AranEscaping(ai) && CastSpellAction::isUseful();
}
Unit* AranImmunityAction::GetTarget() { return bot; }
bool AranImmunityAction::isUseful()
{
    std::string const spell = Karazhan::GetAranImmunitySpell(ai);
    if (spell.empty()) return false;
    SetSpellName(spell);
    return CastSpellAction::isUseful() && ai->CanCastSpell(GetSpellName(), bot, 0);
}
bool AranImmunityAction::Execute(Event& event)
{
    bool const cast = CastSpellAction::Execute(event);
    GroupBotTrace::LogReason(ai, "aran_move", cast ? "explosion_immunity" : "explosion_immunity_failed", Karazhan::GetAranEncounter(ai).boss,
        "spell=" + GetSpellName());
    return cast;
}
Unit* AranBraceAction::GetTarget()
{
    std::string spell;
    return Karazhan::GetAranBraceTarget(ai, spell);
}
bool AranBraceAction::isUseful()
{
    std::string spell;
    if (!Karazhan::GetAranBraceTarget(ai, spell)) return false;
    SetSpellName(spell);
    return CastSpellAction::isUseful();
}
bool AranBraceAction::Execute(Event& event)
{
    bool const cast = CastSpellAction::Execute(event);
    if (cast) GroupBotTrace::LogReason(ai, "aran_brace", "pyroblast_brace", GetTarget(), "spell=" + GetSpellName());
    return cast;
}
Unit* AranDispelAction::GetTarget() { return Karazhan::GetAranDispelTarget(ai); }
bool AranDispelAction::isUseful()
{
    return (bot->getClass() == CLASS_PRIEST || bot->getClass() == CLASS_PALADIN) && GetTarget() && CastSpellAction::isUseful();
}

bool IllhoofDisableFightStrategyAction::Execute(Event& event)
{
    Karazhan::StopAttumenDamage(ai, true);
    context->GetValue<Karazhan::IllhoofState>("ilhoof state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    BossCombatStay::Restore(ai, "ilhoof"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}

bool IllhoofCoordinateAction::ShouldReactionInterruptCast() const
{
    for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL, CURRENT_MELEE_SPELL})
        if (Spell* spell = bot->GetCurrentSpell(type))
        {
            if (type == CURRENT_CHANNELED_SPELL && spell->m_spellInfo->SpellFamilyName == SPELLFAMILY_MAGE &&
                (spell->m_spellInfo->SpellFamilyFlags & uint64(0x80)))
            {
                if (!Karazhan::IllhoofBlizzardChannelValid(ai)) return true;
                continue;
            }
            if (!Karazhan::IllhoofAllowsSpell(ai, spell->m_spellInfo, spell->m_targets.getUnitTarget())) return true;
        }
    return false;
}

bool IllhoofCoordinateAction::isUseful()
{
    if (!Karazhan::GetIllhoofEncounter(ai).active) return false;
    if (ShouldReactionInterruptCast()) return true;
    if (Karazhan::IllhoofBlizzardChannelValid(ai) || Karazhan::IllhoofSeedCastValid(ai)) return false;
    Unit* target = Karazhan::GetIllhoofTarget(ai);
    if (!target) return bot->GetVictim() || (bot->GetPet() && bot->GetPet()->GetVictim()) || AI_VALUE(Unit*, "current target");
    return AI_VALUE(Unit*, "current target") != target || bot->GetVictim() != target ||
        (bot->GetPet() && bot->GetPet()->GetVictim() && bot->GetPet()->GetVictim() != target);
}

bool IllhoofCoordinateAction::Execute(Event& event)
{
    // Recheck at execution as well: a queued focus repair must not clip a valid channel or Seed cast.
    if (!ShouldReactionInterruptCast() && (Karazhan::IllhoofBlizzardChannelValid(ai) || Karazhan::IllhoofSeedCastValid(ai))) return false;
    Unit* target = Karazhan::GetIllhoofTarget(ai);
    if (!target || AI_VALUE(Unit*, "current target") != target || ShouldReactionInterruptCast())
        Karazhan::StopAttumenDamage(ai, true);
    if (!target) return true;
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    GroupBotTrace::LogReason(ai, "ilhoof", target->GetEntry() == Karazhan::NPC_DEMON_CHAINS ? "sacrifice_chain_rescue" :
        target->GetEntry() == Karazhan::NPC_KILREK ? "assigned_kilrek" :
        target->GetEntry() == Karazhan::NPC_FIENDISH_IMP ? "imp_control" : "skull_or_boss_burn", target);
    return attacked;
}

bool IllhoofPositionAction::isUseful()
{
    auto const state = context->GetValue<Karazhan::IllhoofState>("ilhoof state")->Get();
    return Karazhan::IllhoofNeedsPosition(ai) && !bot->IsNonMeleeSpellCasted(false) && !sServerFacade.isMoving(bot) &&
        (!state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) >= 1000);
}
bool IllhoofPositionAction::Execute(Event&)
{
    float x, y, z;
    if (!isUseful() || !Karazhan::GetIllhoofPosition(ai, x, y, z)) return false;
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    auto value = context->GetValue<Karazhan::IllhoofState>("ilhoof state");
    auto state = value->Get(); state.lastMove = WorldTimer::getMSTime(); value->Set(state);
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    GroupBotTrace::LogReason(ai, "ilhoof_position", moved ? "tank_anchor_or_ranged_stack" : "path_failed", Karazhan::GetIllhoofTarget(ai));
    return moved;
}

Unit* IllhoofDotAction::GetTarget() { return Karazhan::GetIllhoofEncounter(ai).boss; }
bool IllhoofDotAction::isUseful()
{
    Unit* target = GetTarget();
    return bot->getClass() == CLASS_WARLOCK && Karazhan::GetIllhoofEncounter(ai).active && target &&
        !ai->HasMyAura(GetSpellName(), target) && CastSpellAction::isUseful();
}

Unit* IllhoofImpAoeAction::GetTarget()
{
    return bot->getClass() == CLASS_WARLOCK ? Karazhan::GetIllhoofSeedTarget(ai) : Karazhan::GetIllhoofBlizzardTarget(ai);
}
bool IllhoofImpAoeAction::isUseful()
{
    return Karazhan::IllhoofImpAoe(ai, GetSpellName(), GetTarget()) && CastSpellAction::isUseful();
}
bool IllhoofImpAoeAction::isPossible()
{
    Unit* target = GetTarget();
    if (!isUseful() || !target) return false;
    if (bot->getClass() == CLASS_MAGE)
        return ai->CanCastSpell(GetSpellID(), target->GetPositionX(), target->GetPositionY(), target->GetPositionZ(), 0);
    return CastSpellAction::isPossible();
}
bool IllhoofImpAoeAction::Execute(Event& event)
{
    Unit* target = GetTarget();
    if (!isUseful() || !target) return false;
    // These gates use the same explicit imp center as the coordinate cast.
    CrowdControlAoeSafetyMultiplier safety(ai);
    ThreatMultiplier threat(ai);
    if (safety.GetValue(this) == 0.0f || (ThreatStrategy::CombatThreatCap(ai) && threat.GetValue(this) == 0.0f)) return false;
    bool cast = false;
    if (bot->getClass() == CLASS_MAGE)
    {
        uint32 duration = sPlayerbotAIConfig.globalCoolDown;
        cast = ai->CastSpell(GetSpellID(), target->GetPositionX(), target->GetPositionY(), target->GetPositionZ(), nullptr, false, &duration);
        if (cast) SetDuration(duration);
    }
    else cast = CastSpellAction::Execute(event);
    if (cast)
    {
        std::string footprint;
        if (bot->getClass() == CLASS_MAGE)
        {
            float const radius = Karazhan::IllhoofBlizzardRadius(sServerFacade.LookupSpellInfo(GetSpellID()));
            footprint = "x=" + std::to_string(target->GetPositionX()) + ";y=" + std::to_string(target->GetPositionY()) +
                ";z=" + std::to_string(target->GetPositionZ()) + ";radius=" + std::to_string(radius) +
                ";cluster_imps=" + std::to_string(Karazhan::CountIllhoofImps(Karazhan::GetIllhoofEncounter(ai),
                    target->GetPositionX(), target->GetPositionY(), target->GetPositionZ(), radius));
        }
        else
        {
            auto value = context->GetValue<Karazhan::IllhoofState>("ilhoof state");
            auto state = value->Get(); state.seedTarget = target->GetObjectGuid(); state.seedCast = WorldTimer::getMSTime(); value->Set(state);
        }
        GroupBotTrace::LogReason(ai, "ilhoof_imp_aoe", GetSpellName().c_str(), target, footprint);
    }
    return cast;
}

bool IllhoofConsecrationAction::isUseful()
{
    return Karazhan::IllhoofShouldConsecrate(ai) && CastSpellAction::isUseful();
}
bool IllhoofConsecrationAction::Execute(Event& event)
{
    CrowdControlAoeSafetyMultiplier safety(ai);
    if (!isUseful() || safety.GetValue(this) == 0.0f) return false;
    bool const cast = CastSpellAction::Execute(event);
    if (cast) GroupBotTrace::LogReason(ai, "ilhoof_consecration", "portal_anchor", bot,
        "imps=" + std::to_string(Karazhan::GetIllhoofEncounter(ai).imps.size()));
    return cast;
}

Unit* IllhoofChainSpellAction::GetTarget() { return Karazhan::GetIllhoofEncounter(ai).chains; }
bool IllhoofChainSpellAction::isUseful()
{
    return PlayerbotAI::IsHeal(bot) && GetTarget() && Karazhan::GetIllhoofTarget(ai) == GetTarget() && CastSpellAction::isUseful();
}
Unit* IllhoofSacrificeHealAction::GetTarget() { return Karazhan::GetIllhoofSacrificeTarget(ai); }
bool IllhoofSacrificeHealAction::isUseful()
{
    Unit* target = GetTarget();
    return PlayerbotAI::IsHeal(bot) && target && target->GetHealthPercent() < 90.0f && CastHealingSpellAction::isUseful();
}

bool CuratorEnableFightStrategyAction::Execute(Event& event)
{
    if (!Karazhan::GetCuratorEncounter(ai).active) return false;
    // Use the normal cleanup, including pet state and the saved pull position.
    if (PullStrategy* pull = PullStrategy::Get(ai))
        if (pull->HasTarget())
        {
            PullEndAction endPull(ai);
            endPull.Execute(event);
            GroupBotTrace::LogReason(ai, "curator", "engaged_pull_handoff", Karazhan::GetCuratorTarget(ai));
        }
    bool const enabled = ChangeAllStrategyAction::Execute(event);
    BossCombatStay::Suspend(ai, "curator", Karazhan::GetCuratorTarget(ai)); // 2026-11-28: pre-pull `stay`
    // Acquire both tank targets in the activation update, even if the Bolt
    // tank must wait for the main tank's threat before it may swing.
    if (bot == Karazhan::GetAttumenMainTank(ai) || bot == Karazhan::GetAttumenOffTank(ai))
    {
        CuratorCoordinateAction coordinate(ai);
        coordinate.Execute(event);
    }
    return enabled;
}

bool CuratorDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<Karazhan::CuratorState>("curator state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    BossCombatStay::Restore(ai, "curator"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}

bool CuratorCoordinateAction::isUseful()
{
    if (!Karazhan::GetCuratorEncounter(ai).active) return false;
    Unit* target = Karazhan::GetCuratorTarget(ai);
    Unit* current = AI_VALUE(Unit*, "current target");
    bool const boltTank = bot == Karazhan::GetAttumenOffTank(ai);
    if (boltTank && current != target) return true;
    if (Karazhan::CuratorAllowsAttack(ai, target))
    {
        bool const tank = boltTank || bot == Karazhan::GetAttumenMainTank(ai);
        return current != target || (bot->GetVictim() != target &&
            (!tank || !sServerFacade.isMoving(bot) || bot->CanReachWithMeleeAttack(target))) ||
            (bot->GetPet() && bot->GetPet()->GetVictim() && bot->GetPet()->GetVictim() != target);
    }
    if (bot->GetVictim() || (bot->GetPet() && bot->GetPet()->GetVictim())) return true;
    for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL, CURRENT_MELEE_SPELL})
        if (Spell* spell = bot->GetCurrentSpell(type))
            if (!Karazhan::CuratorAllowsSpell(ai, spell->m_spellInfo, spell->m_targets.getUnitTarget())) return true;
    return false;
}

bool CuratorCoordinateAction::ShouldReactionInterruptCast() const
{
    Spell* spell = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    return spell && !Karazhan::CuratorAllowsSpell(ai, spell->m_spellInfo, spell->m_targets.getUnitTarget());
}

bool CuratorCoordinateAction::Execute(Event& event)
{
    Unit* target = Karazhan::GetCuratorTarget(ai);
    bool const boltTank = bot == Karazhan::GetAttumenOffTank(ai);
    bool const tank = boltTank || bot == Karazhan::GetAttumenMainTank(ai);
    auto approach = [&]()
    {
        if (!bot->CanReachWithMeleeAttack(target) && !sServerFacade.isMoving(bot))
        {
            ReachMeleeAction reach(ai);
            if (reach.isUseful()) reach.Execute(event);
        }
    };
    if (!Karazhan::CuratorAllowsAttack(ai, target))
    {
        // Shared normal stop/pet-follow handling preserves positive healing.
        Karazhan::StopAttumenDamage(ai, !boltTank);
        if (boltTank && target)
        {
            SET_AI_VALUE(Unit*, "current target", target);
            bot->SetSelectionGuid(target->GetObjectGuid());
            ai->OnCombatStarted();
            approach();
        }
        GroupBotTrace::LogReason(ai, "curator", "bolt_soak_threat_wait_or_healer", target);
        return true;
    }
    if (AI_VALUE(Unit*, "current target") != target) Karazhan::StopAttumenDamage(ai, true);
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    if (tank && target)
    {
        // An engaged Curator can be outside the generic AttackAction sight limit.
        // Retain the assignment so the tank can close and then start swinging.
        if (!attacked)
        {
            SET_AI_VALUE(Unit*, "current target", target);
            bot->SetSelectionGuid(target->GetObjectGuid());
            ai->OnCombatStarted();
        }
        approach();
    }
    GroupBotTrace::LogReason(ai, "curator", Karazhan::IsCuratorFlare(target) ? "focus_astral_flare" : "boss_focus", target);
    return attacked || (tank && target);
}

bool CuratorSpreadAction::isUseful()
{
    if (!Karazhan::CuratorNeedsPosition(ai) || bot->IsNonMeleeSpellCasted(false) || sServerFacade.isMoving(bot)) return false;
    auto const state = context->GetValue<Karazhan::CuratorState>("curator state")->Get();
    return !state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) >= 1000;
}

bool CuratorSpreadAction::Execute(Event&)
{
    float x, y, z;
    if (!isUseful() || !Karazhan::GetCuratorPosition(ai, x, y, z)) return false;
    bool moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    bool fallback = false;
    // Never leave a bot standing in the pack after a path failure (Gruul
    // lesson): the spot already passed floor and bot->spot LoS checks.
    if (!moved && bot->GetDistance(x, y, z) > 1.0f)
    {
        bot->GetMotionMaster()->Clear(); bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
        moved = fallback = true;
    }
    // A short decision duration lets instants and healing run during travel.
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<Karazhan::CuratorState>("curator state");
    auto state = value->Get(); state.lastMove = WorldTimer::getMSTime(); state.moveReserved = moved;
    if (moved)
    {
        state.moveX = x; state.moveY = y; state.moveZ = z;
        if (PlayerbotAI::IsTank(bot)) state.tankTravel += 2.0f;
    }
    value->Set(state);
    GroupBotTrace::LogReason(ai, "curator_spread", !moved ? "path_failed" :
        PlayerbotAI::IsTank(bot) ? "tank_separate_two_yard_step" :
        fallback ? "native_fallback_to_support_slot" : "reserved_spread_in_healing_and_attack_range",
        Karazhan::GetCuratorTarget(ai));
    return moved;
}

Unit* CuratorBoltSupportAction::GetTarget() { return Karazhan::GetAttumenOffTank(ai); }
bool CuratorBoltSupportAction::isUseful()
{
    Unit* tank = GetTarget();
    return Karazhan::GetCuratorEncounter(ai).active && PlayerbotAI::IsHeal(bot) && tank &&
        tank->GetHealthPercent() < 80.0f && CastHealingSpellAction::isUseful();
}

bool MaidenDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<Karazhan::MaidenState>("maiden state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    BossCombatStay::Restore(ai, "maiden"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}

bool MaidenCoordinateAction::isUseful()
{
    auto const fight = Karazhan::GetMaidenEncounter(ai);
    if (!fight.active) return false;
    Unit* target = Karazhan::GetMaidenTarget(ai);
    if (target && Karazhan::MaidenAllowsAttack(ai, target))
        return AI_VALUE(Unit*, "current target") != target || bot->GetVictim() != target ||
            (bot->GetPet() && bot->GetPet()->GetVictim() && bot->GetPet()->GetVictim() != target);
    // Healer or threat hold: drop any running melee/pet attack on the boss.
    return bot->GetVictim() || (bot->GetPet() && bot->GetPet()->GetVictim());
}

bool MaidenCoordinateAction::Execute(Event& event)
{
    Unit* target = Karazhan::GetMaidenTarget(ai);
    if (!target || !Karazhan::MaidenAllowsAttack(ai, target))
    {
        // Shared normal stop/pet-follow handling preserves positive healing.
        Karazhan::StopAttumenDamage(ai, true);
        GroupBotTrace::LogReason(ai, "maiden", target ? "threat_hold_below_main_tank" : "healer_no_damage", target);
        return true;
    }
    if (AI_VALUE(Unit*, "current target") != target) Karazhan::StopAttumenDamage(ai, true);
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    GroupBotTrace::LogReason(ai, "maiden", "boss_focus", target);
    return attacked;
}

bool MaidenPositionAction::isUseful()
{
    if (!Karazhan::MaidenNeedsPosition(ai) || bot->IsNonMeleeSpellCasted(false) || sServerFacade.isMoving(bot)) return false;
    auto const state = context->GetValue<Karazhan::MaidenState>("maiden state")->Get();
    return !state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) >= 1000;
}

bool MaidenPositionAction::Execute(Event&)
{
    if (!isUseful()) return false;
    float x, y, z;
    bool const found = Karazhan::GetMaidenPosition(ai, x, y, z);
    bool const moved = found && MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    // A short decision duration lets instants and healing run during travel.
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<Karazhan::MaidenState>("maiden state");
    auto state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    state.lastMove = now; state.moveReserved = moved;
    if (moved) { state.moveX = x; state.moveY = y; state.moveZ = z; state.noSpotUntil = 0; }
    // No valid spot: back off for 3 s and let generic reach/heal movement work.
    else state.noSpotUntil = now + 3000;
    value->Set(state);
    GroupBotTrace::LogReason(ai, "maiden_position", moved ?
        (Karazhan::MaidenSupport(ai, bot) ? "support_spread_outside_holy_ground" : "melee_spread_break_holy_wrath_chain") :
        (found ? "path_failed" : "no_safe_spot"), Karazhan::GetMaidenEncounter(ai).boss);
    return moved;
}

Unit* MaidenDispelAction::GetTarget() { return Karazhan::GetMaidenDispelTarget(ai); }
bool MaidenDispelAction::isUseful()
{
    return (bot->getClass() == CLASS_PRIEST || bot->getClass() == CLASS_PALADIN) && GetTarget() && CastSpellAction::isUseful();
}

bool NightbaneDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<Karazhan::NightbaneState>("nightbane state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    BossCombatStay::Restore(ai, "nightbane"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}

bool NightbaneCoordinateAction::isUseful()
{
    auto const fight = Karazhan::GetNightbaneEncounter(ai);
    if (!fight.active) return false;
    Unit* target = Karazhan::GetNightbaneTarget(ai);
    if (target && Karazhan::NightbaneAllowsAttack(ai, target))
        return AI_VALUE(Unit*, "current target") != target || bot->GetVictim() != target ||
            (bot->GetPet() && bot->GetPet()->GetVictim() && bot->GetPet()->GetVictim() != target);
    // Healer, threat hold or nothing reachable: drop any running attack.
    return bot->GetVictim() || (bot->GetPet() && bot->GetPet()->GetVictim());
}

bool NightbaneCoordinateAction::Execute(Event& event)
{
    auto const fight = Karazhan::GetNightbaneEncounter(ai);
    Unit* target = Karazhan::GetNightbaneTarget(ai);
    if (!target || !Karazhan::NightbaneAllowsAttack(ai, target))
    {
        Karazhan::StopAttumenDamage(ai, true);
        GroupBotTrace::LogReason(ai, "nightbane", !target ? (PlayerbotAI::IsHeal(bot) ? "healer_no_damage" : "air_no_melee_target") :
            "threat_hold_below_main_tank", target ? target : fight.boss);
        return true;
    }
    if (AI_VALUE(Unit*, "current target") != target) Karazhan::StopAttumenDamage(ai, true);
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    GroupBotTrace::LogReason(ai, "nightbane", target->GetEntry() == Karazhan::NPC_RESTLESS_SKELETON ? "skeleton_focus" :
        fight.air ? "air_ranged_boss" : "boss_focus", target);
    return attacked;
}

bool NightbaneMoveAction::ShouldReactionInterruptCast() const { return !routine && Karazhan::NightbaneEscaping(ai); }
bool NightbaneMoveAction::isUseful()
{
    auto const fight = Karazhan::GetNightbaneEncounter(ai);
    // Routine staging also runs during the intro flight (no encounter yet).
    if (!fight.active && (!routine || !Karazhan::GetNightbaneIntroBoss(ai))) return false;
    uint32 const now = WorldTimer::getMSTime();
    if (routine)
    {
        if (IsReaction() || !Karazhan::NightbaneNeedsPosition(ai) || bot->IsNonMeleeSpellCasted(false)) return false;
        auto const state = context->GetValue<Karazhan::NightbaneState>("nightbane state")->Get();
        bool const retryDrag = state.tankPlanPatch && state.tankDragRejected;
        if (sServerFacade.isMoving(bot) && !retryDrag) return false;
        return !state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, now) >= 1000;
    }
    if (!Karazhan::NightbaneEscaping(ai)) return false;
    auto const state = context->GetValue<Karazhan::NightbaneState>("nightbane state")->Get();
    // Already running to a destination that is still clean (patches and, while
    // Smoldering Breath is cast, the cone): let it finish.
    bool const safe = Karazhan::NightbaneSpotSafe(ai, state.moveX, state.moveY);
    uint32 const moveWindow = state.tankDragPending ? NightbanePolicy::DRAG_MAX_FOLLOW_MS : NightbanePolicy::TANK_DRAG_MS;
    return !(state.moveReserved && safe && sServerFacade.isMoving(bot) && WorldTimer::getMSTimeDiff(state.lastMove, now) < moveWindow);
}
bool NightbaneMoveAction::Execute(Event&)
{
    if (!isUseful()) return false;
    auto const fight = Karazhan::GetNightbaneEncounter(ai);
    bool const escape = !routine;
    // Aran 2026-10-14: an escape reaction that cannot finish freezes the bot.
    if (escape && Karazhan::NightbaneEscapeStalled(ai))
    {
        GroupBotTrace::LogReason(ai, "nightbane_move", "escape_stalled_trapped", fight.boss);
        return false;
    }
    float x, y, z;
    bool charredDrag;
    auto value = context->GetValue<Karazhan::NightbaneState>("nightbane state");
    uint32 const now = WorldTimer::getMSTime();
    if (!Karazhan::GetNightbanePosition(ai, escape, x, y, z, charredDrag))
    {
        if (escape) Karazhan::NightbaneMarkTrapped(ai, NightbanePolicy::NO_DESTINATION_MS);
        else
        {
            // No valid spot: back off and let generic reach/heal movement work.
            auto state = value->Get(); state.lastMove = now; state.moveReserved = false;
            state.noSpotUntil = now + NightbanePolicy::NO_SPOT_BACKOFF_MS; value->Set(state);
        }
        GroupBotTrace::LogReason(ai, routine ? "nightbane_position" : "nightbane_move", "no_safe_spot", fight.boss);
        return false;
    }
    if (escape) ai->InterruptSpell();
    bool moved = MoveTo(bot->GetMapId(), x, y, z, false, escape, false, true) && sServerFacade.isMoving(bot);
    bool fallback = false;
    // Never leave a bot standing in a patch after a path failure (Gruul lesson):
    // the spot already passed floor, LoS and hazard checks.
    if (!moved && escape && bot->GetDistance(x, y, z) > 1.0f)
    {
        bot->GetMotionMaster()->Clear(); bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
        moved = fallback = true;
    }
    if (moved && escape) Karazhan::NightbaneNoteEscape(ai);
    auto state = value->Get();
    state.lastMove = now; state.moveReserved = moved;
    if (moved) { state.moveX = x; state.moveY = y; state.moveZ = z; state.noSpotUntil = 0; SetDuration(sPlayerbotAIConfig.reactDelay); }
    else if (routine) state.noSpotUntil = now + NightbanePolicy::NO_SPOT_BACKOFF_MS;
    bool const mainGround = fight.active && !fight.air && bot == Karazhan::GetAttumenMainTank(ai);
    if (mainGround && (moved || charredDrag))
    {
        state.tankMoveAt = moved ? now : 0;
        state.tankPlanValid = false;
        state.tankPlanAt = 0;
        // Submission starts the follow check. Completion uses the boss's live placement.
        state.tankDragPending = moved && charredDrag;
        if (state.tankDragPending)
        {
            state.tankDragBossX = fight.boss->GetPositionX();
            state.tankDragBossY = fight.boss->GetPositionY();
        }
        if (charredDrag && !moved)
        {
            state.tankDragRejected = true;
            state.tankRejectedX = x;
            state.tankRejectedY = y;
        }
    }
    value->Set(state);
    char const* reason = !moved ? "path_failed" : !fight.active ?
        (bot == Karazhan::GetAttumenMainTank(ai) ? "intro_main_tank_landing_spot" : "intro_raid_flank") :
        charredDrag ? "charred_drag_started" : mainGround && !escape ? "main_tank_turns_or_drags_boss" :
        fallback ? "native_fallback_escape" : mainGround ? "tank_emergency_escape" : escape ?
        (fight.breathing ? "dodge_smoldering_breath" : fight.raining ? "escape_rain_of_bones_or_charred_earth" : "escape_charred_earth") :
        fight.air ? (bot == Karazhan::GetAttumenMainTank(ai) ? "main_tank_landing_spot" : "air_camp_clear_of_landing") :
        Karazhan::NightbaneSupport(ai, bot) ? "support_flank_outside_breath_and_tail" : "melee_flank_outside_breath_and_tail";
    GroupBotTrace::LogReason(ai, routine ? "nightbane_position" : "nightbane_move", reason, fight.boss);
    return moved;
}

Unit* NightbaneDispelAction::GetTarget() { return Karazhan::GetNightbaneDispelTarget(ai); }
bool NightbaneDispelAction::isUseful()
{
    return (bot->getClass() == CLASS_PRIEST || bot->getClass() == CLASS_PALADIN) && GetTarget() && CastSpellAction::isUseful();
}

Unit* NightbaneFearCounterAction::GetTarget() { return Karazhan::GetNightbaneFearCounterTarget(ai); }
bool NightbaneFearCounterAction::isUseful()
{
    return (bot->getClass() == CLASS_PRIEST || bot->getClass() == CLASS_SHAMAN) && GetTarget() && CastSpellAction::isUseful();
}

bool AttumenDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<Karazhan::AttumenState>("attumen state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    BossCombatStay::Restore(ai, "attumen"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}

bool AttumenCoordinateAction::isUseful()
{
    auto fight = Karazhan::GetAttumenEncounter(ai);
    if (!fight.active) return false;
    Unit* target = Karazhan::GetAttumenTarget(ai);
    if (!Karazhan::AttumenAllowsAttack(ai, target))
    {
        if (bot->GetVictim()) return true;
        if (Pet* pet = bot->GetPet()) if (pet->GetVictim()) return true;
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL, CURRENT_MELEE_SPELL})
            if (Spell* spell = bot->GetCurrentSpell(type))
                if (!IsPositiveSpell(spell->m_spellInfo, bot, spell->m_targets.getUnitTarget())) return true;
        return false;
    }
    return AI_VALUE(Unit*, "current target") != target || bot->GetVictim() != target;
}

bool AttumenCoordinateAction::ShouldReactionInterruptCast() const
{
    Spell* spell = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    return spell && !IsPositiveSpell(spell->m_spellInfo, bot, spell->m_targets.getUnitTarget()) &&
        !Karazhan::AttumenDamageSafe(ai, Karazhan::GetAttumenTarget(ai));
}

bool AttumenCoordinateAction::Execute(Event& event)
{
    Unit* target = Karazhan::GetAttumenTarget(ai);
    if (!Karazhan::AttumenAllowsAttack(ai, target))
    {
        Karazhan::StopAttumenDamage(ai, true);
        GroupBotTrace::LogReason(ai, "attumen", "transition_or_tank_threat_wait", target);
        return true;
    }
    if (AI_VALUE(Unit*, "current target") != target) ai->InterruptSpell();
    bool const result = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    GroupBotTrace::LogReason(ai, "attumen", "assigned_focus", target);
    return result;
}

bool AttumenPositionAction::isUseful() { return Karazhan::AttumenNeedsPosition(ai); }
bool AttumenPositionAction::Execute(Event&)
{
    float x, y, z;
    if (!isUseful() || !Karazhan::GetAttumenPosition(ai, x, y, z)) return false;
    // Leave healer cast interruption to normal movement handling; explicitly
    // cancel damage casts when escaping the frontal cone.
    if (!PlayerbotAI::IsHeal(bot)) ai->InterruptSpell();
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    GroupBotTrace::LogReason(ai, "attumen_position", moved ? "rear_stack_or_tank_facing" : "path_failed", Karazhan::GetAttumenTarget(ai));
    return moved;
}

Unit* AttumenDecurseAction::GetTarget() { return Karazhan::GetAttumenCurseTarget(ai); }
bool AttumenDecurseAction::isUseful() { return GetTarget() != nullptr; }

bool ManaWarpStunAction::isUseful()
{
    Unit* warp = Karazhan::FindExplodingManaWarp(ai);
    return warp != nullptr;
}

bool ManaWarpStunAction::Execute(Event& event)
{
    Unit* warp = Karazhan::FindExplodingManaWarp(ai);
    if (!warp)
        return false;

    uint32 duration = 0;
    bool const accepted = Karazhan::CastManaWarpStun(ai, warp, &duration);
    if (accepted) SetDuration(duration);
    return accepted;
}
