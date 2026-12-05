#include "playerbot/playerbot.h"
#include "MagtheridonStrategy.h"
#include "MagtheridonDungeonHelpers.h"
#include "TempestKeepHelpers.h"
#include "SerpentshrineHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "BossCombatStay.h"

using namespace ai;
using namespace ai::Magtheridon;

namespace
{
    class MagtheridonPrepullMultiplier : public Multiplier
    {
    public:
        MagtheridonPrepullMultiplier(PlayerbotAI* ai) : Multiplier(ai, "magtheridon prepull") {}
        float GetValue(Action* action) override
        {
            if (!action || action->getName() == "magtheridon prepull position" || action->getName() == "magtheridon prepull attack" ||
                !MagPrepullHolding(ai)) return 1;
            auto const& name = action->getName();
            return dynamic_cast<MovementAction*>(action) || name == "follow" || name == "attack anything" ||
                name == "dps assist" || name == "tank assist" || name == "select new target" ? 0.f : 1.f;
        }
    };
    class MagtheridonControlMultiplier : public Multiplier
    {
    public:
        MagtheridonControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "magtheridon control") {}
        float GetValue(Action* action) override
        {
            if (!action) return 1;
            auto f = GetMagEncounter(ai);
            if (!f.active) return 1;
            auto const& name = action->getName();
            if (name != "magtheridon prepull attack" && dynamic_cast<MovementAction*>(action) && MagPrepullAttackTarget(ai))
                return 0;
            if (name.find("magtheridon") != std::string::npos) return 1;
            // Shadow Grasp breaks on any cast, movement or attack.
            if (MagClicking(bot)) return 0;
            if (!f.released)
            {
                // Channeler phase: Curse of Tongues replaces the warlock's own
                // curse rotation (one curse per warlock per target), and an
                // assigned tank does not wander off to other targets.
                if (f.channeling && bot->getClass() == CLASS_WARLOCK && name.rfind("curse of ", 0) == 0 &&
                    name.find("curse of tongues") == std::string::npos) return 0;
                if ((name == "attack anything" || name == "select new target" || name == "dps assist") && MagOwnsChanneler(ai))
                    return 0;
                // Everyone else stays on the kill target ("dps target" hook).
                if (name == "attack anything" && MagKillTarget(ai)) return 0;
                // Splash that the spell gate cannot see: self-buffs that make
                // melee cleave, and hunter traps (09:55: 7 Explosive Traps).
                if (f.channeling && MagKillTarget(ai) && !ai->IsHeal(bot) &&
                    (name == "blade flurry" || name == "sweeping strikes" || name.find(" trap") != std::string::npos))
                    return 0;
                return 1;
            }
            // Before (27 Oct 2026): if (name == "use bandage" && MagDanger(ai)) return 0;
            // 27 Oct (12:27): a cube owner bandaged (First Aid, 8 s channel)
            // through the Nova and never clicked its cube.
            if (name == "use bandage" && (MagDanger(ai) || (f.novaWindow && f.cube >= 0))) return 0;
            // MeleeAction derives from MovementAction but does not navigate.
            if (name == "melee")
            {
                Unit* target = AI_VALUE(Unit*, "current target");
                return MagAllowsAttack(ai, target) ? 1.f : 0.f;
            }
            if (MagOwnsMovement(ai) && (dynamic_cast<MovementAction*>(action) || name == "follow" || name == "flee"))
                return 0;
            return 1;
        }
    };
    void Active(std::list<TriggerNode*>& triggers, bool reaction = false)
    {
        if (reaction)
        {
            triggers.push_back(new TriggerNode("magtheridon active", NextAction::array(0,
                new NextAction("magtheridon cube", 116.f), new NextAction("magtheridon channeler position", 113.f),
                new NextAction("magtheridon position", 112.f), new NextAction("magtheridon infernal cc", 108.f), nullptr)));
            return;
        }
        // Channeler phase actions sit below the cube/position/coordinate trio,
        // which only act once Magtheridon is released. The channeler position
        // (station walk, zone escape, spot) only acts while he is caged.
        triggers.push_back(new TriggerNode("magtheridon active", NextAction::array(0,
            new NextAction("magtheridon cube", 116.f), new NextAction("magtheridon channeler position", 113.f),
            new NextAction("magtheridon position", 112.f),
            new NextAction("magtheridon coordinate", 111.f), new NextAction("magtheridon infernal cc", 108.f),
            new NextAction("magtheridon channeler tank", 106.f), new NextAction("magtheridon curse of tongues", 96.f),
            new NextAction("magtheridon cube heal", 85.f), new NextAction("magtheridon tank heal", 75.f), nullptr)));
    }
    void End(std::list<TriggerNode*>& triggers)
    {
        triggers.push_back(new TriggerNode("end magtheridon fight",
            NextAction::array(0, new NextAction("disable magtheridon fight strategy", 117.f), nullptr)));
    }
}

NextAction** MagtheridonPrepullStrategy::GetDefaultNonCombatActions()
{
    // Explicit staging must not wait for the random "often" trigger. The
    // action's usefulness gate retains arrival, movement and retry checks.
    // Before: the attack was a default action too, behind follow and incidental actions.
    return NextAction::array(0, new NextAction("magtheridon prepull position", 110.f), nullptr);
}
void MagtheridonPrepullStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("timer", NextAction::array(0,
        new NextAction("magtheridon prepull attack", 115.f), nullptr)));
}
void MagtheridonPrepullStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new MagtheridonPrepullMultiplier(ai));
}
bool MagtheridonPositionsAction::Execute(Event& event)
{
    if (!event.getParam().empty() && event.getParam() != "cancel") return false;
    // 2026-11-22: the same directive stages Al'ar's raid in The Eye.
    if (TempestKeep::AlarPreparePositions(ai, event.getOwner() ? event.getOwner() : ai->GetMaster(), event.getParam() == "cancel"))
        return true;
    // 2026-11-30: and Morogrim's raid on the south ramp in Serpentshrine Cavern.
    if (Serpentshrine::MorogrimPreparePositions(ai, event.getOwner() ? event.getOwner() : ai->GetMaster(), event.getParam() == "cancel"))
        return true;
    return MagPreparePositions(ai, event.getOwner() ? event.getOwner() : ai->GetMaster(), event.getParam() == "cancel");
}
bool MagtheridonPrepullPositionAction::isUseful() { return MagNeedsPrepullPosition(ai); }
bool MagtheridonPrepullPositionAction::Execute(Event&) { return MagPrepullPosition(ai); }
bool MagtheridonPrepullAttackAction::isUseful()
{
    auto const plan = ai->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull")->Get();
    return plan.pulled &&
        (!plan.attempted || WorldTimer::getMSTimeDiff(plan.attempted, WorldTimer::getMSTime()) >= 1500) &&
        MagPrepullAttackTarget(ai);
}
bool MagtheridonPrepullAttackAction::Execute(Event&)
{
    Unit* target = MagPrepullAttackTarget(ai);
    if (!target) return false;
    auto* value = ai->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull");
    auto plan = value->Get();
    plan.attempted = WorldTimer::getMSTime();
    value->Set(plan);
    if (!bot->CanAttack(target) || !ai->CanMove())
    {
        GroupBotTrace::LogReason(ai, "mag_pull", "approach_blocked", target);
        return false;
    }

    if (bot->IsMounted()) ai->Unmount();
    if (!bot->CanReachWithMeleeAttack(target) || !bot->IsWithinLOSInMap(target))
    {
        // Retry the native path if the previous approach stalled. Use the reserved channeler,
        // independent of the bot's generic stance, target and follow controller.
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), target->GetPositionX(), target->GetPositionY(),
            target->GetPositionZ(), FORCED_MOVEMENT_RUN, true);
        GroupBotTrace::LogReason(ai, "mag_pull", "approach", target);
        return true;
    }

    if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == POINT_MOTION_TYPE)
    {
        bot->GetMotionMaster()->Clear(false, true);
        bot->GetMotionMaster()->MoveIdle();
        bot->StopMoving();
    }
    if (!bot->HasInArc(target)) bot->SetFacingToObject(target);
    // The native swing establishes combat. The generic Attack() also switches the AI engine
    // to combat before a hit, which can interrupt this opener without engaging the channeler.
    bool const result = bot->Attack(target, true);
    GroupBotTrace::LogReason(ai, "mag_pull", result ? "swing_armed" : "attack_refused", target);
    return result;
}

void MagtheridonFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    Active(triggers);
    End(triggers);
    triggers.push_back(new TriggerNode("timer", NextAction::array(0,
        new NextAction("magtheridon prepull attack", 115.f), nullptr)));
}
void MagtheridonFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers) { Active(triggers); End(triggers); }
void MagtheridonFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers) { Active(triggers, true); End(triggers); }
void MagtheridonFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { End(triggers); }
void MagtheridonFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new MagtheridonControlMultiplier(ai)); }
void MagtheridonFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void MagtheridonFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

bool MagtheridonStartFightTrigger::IsActive() { return GetMagEncounter(ai).active && MagGroupNeedsStrategy(ai); }
bool MagtheridonEndFightTrigger::IsActive() { return !bot->IsAlive() || !GetMagEncounter(ai).active; }
bool MagtheridonActiveTrigger::IsActive() { return bot->IsAlive() && GetMagEncounter(ai).active; }

bool MagtheridonEnableFightStrategyAction::Execute(Event&) { return MagEnableGroup(ai); }
bool MagtheridonDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<MagState>("magtheridon state")->Reset();
    auto move = context->GetValue<MagMove>("magtheridon movement");
    if (move->Get().valid && !MagClicking(bot)) { bot->GetMotionMaster()->Clear(); bot->StopMoving(); }
    move->Reset();
    BossCombatStay::Restore(ai, "magtheridon"); // 2026-11-28: give back the pre-pull `stay`
    return ChangeAllStrategyAction::Execute(event);
}
bool MagtheridonCubeAction::isUseful() { return MagNeedsCube(ai); }
bool MagtheridonCubeAction::Execute(Event&) { return MagUseCube(ai); }
bool MagtheridonPositionAction::isUseful()
{
    if (!MagNeedsPosition(ai)) return false;
    // Reactions only for urgent work: hazard escape or reaching a cube during the cast.
    return !IsReaction() || MagDanger(ai) || GetMagEncounter(ai).novaCasting;
}
bool MagtheridonPositionAction::Execute(Event&) { return MagPosition(ai); }
bool MagtheridonPositionAction::ShouldReactionInterruptCast() const { return MagDanger(ai) || GetMagEncounter(ai).novaCasting; }
bool MagtheridonCoordinateAction::isUseful() { return MagNeedsCoordinate(ai); }
bool MagtheridonCoordinateAction::Execute(Event&) { return MagCoordinate(ai); }

// Before (27 Oct 2026):
// bool MagtheridonChannelerTankAction::isUseful()
// {
//     Unit* pick = MagChannelerTankTarget(ai);
//     return pick && (pick != AI_VALUE(Unit*, "current target") || bot->GetVictim() != pick);
// }
// bool MagtheridonChannelerTankAction::Execute(Event& event)
// {
//     Unit* pick = MagChannelerTankTarget(ai);
//     if (!pick) return false;
//     bool const result = Attack(event.getOwner() ? event.getOwner() : GetMaster(), pick);
//     GroupBotTrace::LogReason(ai, "mag_channeler_tank", result ? "attack_assigned" : "attack_refused", pick);
//     return result;
// }
bool MagtheridonChannelerTankAction::isUseful()
{
    Unit* pick = MagChannelerTankTarget(ai);
    return pick && (pick != AI_VALUE(Unit*, "current target") || bot->GetVictim() != pick ||
        !MagChannelerPickupSpell(ai, pick).empty());
}
bool MagtheridonChannelerTankAction::Execute(Event& event)
{
    Unit* pick = MagChannelerTankTarget(ai);
    if (!pick) return false;
    bool result = true;
    if (pick != AI_VALUE(Unit*, "current target") || bot->GetVictim() != pick)
    {
        result = Attack(event.getOwner() ? event.getOwner() : GetMaster(), pick);
        GroupBotTrace::LogReason(ai, "mag_channeler_tank", result ? "attack_assigned" : "attack_refused", pick);
        if (!result) return false;
    }
    // 27 Oct: turn an own channeler held by someone else from range.
    std::string const spell = MagChannelerPickupSpell(ai, pick);
    if (spell.empty()) return result;
    bool const cast = ai->CastSpell(spell, pick);
    GroupBotTrace::LogReason(ai, "mag_channeler_tank", cast ? "ranged_pickup" : "ranged_pickup_failed", pick, "spell=" + spell);
    return cast || result;
}

bool MagtheridonCurseAction::isUseful() { return MagCurseTarget(ai) != nullptr; }
bool MagtheridonCurseAction::Execute(Event&)
{
    Unit* target = MagCurseTarget(ai);
    if (!target) return false;
    float range = 0;
    if (!ai->GetSpellRange("curse of tongues", &range) || range <= 0) range = 30.f;
    if (bot->GetDistance(target) > range - 1.5f || !bot->IsWithinLOSInMap(target))
    {
        bool const moved = MoveTo(target, std::max(5.f, range - 6.f));
        GroupBotTrace::LogReason(ai, "mag_cot", moved ? "walk_into_range" : "path_failed", target,
            "dist=" + std::to_string(bot->GetDistance(target)));
        return moved;
    }
    MagClaimCurse(ai, target);
    bool const cast = ai->CastSpell("curse of tongues", target);
    GroupBotTrace::LogCcGate(ai, "mag_cot", std::string("result=") + (cast ? "cast" : "cast_failed") + ";channeler=" +
        std::to_string(target->GetObjectGuid().GetCounter()));
    return cast;
}

bool MagtheridonInfernalAction::isUseful()
{
    std::string spell;
    Unit* target = MagInfernalTarget(ai, &spell);
    if (!target) return false;
    if (!IsReaction()) return true;
    // A reaction only casts from where the bot stands; walking is combat work.
    float range = 0;
    if (!ai->GetSpellRange(spell, &range) || range <= 0) range = 20.f;
    return bot->GetDistance(target) <= range - 1.5f && bot->IsWithinLOSInMap(target);
}
bool MagtheridonInfernalAction::Execute(Event&)
{
    std::string spell;
    bool urgent = false;
    Unit* target = MagInfernalTarget(ai, &spell, &urgent);
    if (!target) return false;
    float range = 0;
    if (!ai->GetSpellRange(spell, &range) || range <= 0) range = 20.f;
    if (bot->GetDistance(target) > range - 1.5f || !bot->IsWithinLOSInMap(target))
    {
        if (IsReaction()) return false;
        bool const moved = MoveTo(target, std::max(5.f, range - 5.f));
        GroupBotTrace::LogReason(ai, "mag_infernal", moved ? "walk_into_range" : "path_failed", target,
            "spell=" + spell + ";dist=" + std::to_string(bot->GetDistance(target)));
        return moved;
    }
    // A refusal inside the global cooldown is not the owner failing the job.
    if (bot->HasGCD(nullptr)) return false;
    if (bot->IsMoving()) ai->StopMoving();
    bool const cast = ai->CastSpell(spell, target);
    MagInfernalResult(ai, target, cast);
    return cast;
}

bool MagtheridonChannelerPositionAction::isUseful()
{
    if (!MagNeedsChannelerPosition(ai)) return false;
    // Reactions only for a bot standing in an off-group zone.
    return !IsReaction() || MagChannelerUrgent(ai);
}
bool MagtheridonChannelerPositionAction::Execute(Event&) { return MagChannelerPosition(ai); }
bool MagtheridonChannelerPositionAction::ShouldReactionInterruptCast() const { return MagChannelerUrgent(ai); }

bool MagtheridonCubeHealAction::isUseful()
{
    Unit* target = MagCubeHealTarget(ai);
    return target && !MagCubeHealSpell(ai, target).empty();
}
bool MagtheridonCubeHealAction::Execute(Event&)
{
    Unit* target = MagCubeHealTarget(ai);
    std::string const spell = target ? MagCubeHealSpell(ai, target) : "";
    if (spell.empty()) return false;
    if (bot->IsMoving()) ai->StopMoving();
    bool const cast = ai->CastSpell(spell, target);
    GroupBotTrace::LogReason(ai, "mag_cube_heal", cast ? "cast" : "cast_failed", target,
        "spell=" + spell + ";hp=" + std::to_string(int(target->GetHealthPercent())) +
        ";clicking=" + std::to_string(int(target->IsPlayer() && MagClicking((Player*)target))));
    return cast;
}
bool MagtheridonTankHealAction::isUseful() { return !MagTankHealSpell(ai).empty(); }
bool MagtheridonTankHealAction::Execute(Event&)
{
    std::string const spell = MagTankHealSpell(ai);
    Unit* tank = MagMainTank(ai);
    if (spell.empty() || !tank) return false;
    if (bot->IsMoving()) ai->StopMoving();
    bool const cast = ai->CastSpell(spell, tank);
    GroupBotTrace::LogReason(ai, "mag_tank_heal", cast ? "cast" : "cast_failed", tank,
        "spell=" + spell + ";hp=" + std::to_string(int(tank->GetHealthPercent())));
    return cast;
}
