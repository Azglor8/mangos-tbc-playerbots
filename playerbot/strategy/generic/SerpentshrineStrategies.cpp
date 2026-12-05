#include "playerbot/playerbot.h"
#include "SerpentshrineStrategies.h"
#include "SerpentshrineHelpers.h"
#include "KarathressSpitfirePolicy.h"
#include "MorogrimPolicy.h"
#include "LeotherasPolicy.h"
#include "RaidMisdirectionPolicy.h"
#include "KarazhanDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "BossCombatStay.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "playerbot/strategy/generic/CcAoeSafety.h"
#include "playerbot/strategy/paladin/PaladinActions.h"
#include "Spells/SpellMgr.h"
#include <string_view>

using namespace ai;
using namespace ai::Serpentshrine;
namespace HP = ai::HydrossPolicy;

namespace
{
    bool IsChargeSpell(std::string const& name)
    {
        return name == "charge" || name == "intercept" || name == "feral charge" || name == "feral charge - bear";
    }

    bool IsDamageTotem(std::string const& name)
    {
        return name == "searing totem" || name == "magma totem" || name == "fire nova totem" || name == "fire elemental totem";
    }

    char const* AnchorName(HP::Anchor a)
    {
        switch (a)
        {
            case HP::Anchor::CleanHome: return "frost_anchor";
            case HP::Anchor::CorruptHome: return "nature_anchor";
            case HP::Anchor::CleanMeet: return "frost_meet";
            case HP::Anchor::CorruptMeet: return "nature_meet";
            case HP::Anchor::CleanDrag: return "drag_into_field";
            case HP::Anchor::CorruptDrag: return "drag_out_of_field";
            case HP::Anchor::StandStill: return "stand_still_until_taunted_off";
            default: return "none";
        }
    }

    // Keeps generic play from undoing the encounter: the anchors own the elected
    // tanks' positions, the coordinate action owns targets, nothing hits the boss
    // during a drag or before the new tank holds him, the other-resistance tank
    // never takes him back, and heals during the pickup go to tanks / the dying.
    class HydrossControlMultiplier : public Multiplier
    {
    public:
        HydrossControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "hydross control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action) return 1.0f;
            std::string const name = action->getName();
            if (name.rfind("hydross ", 0) == 0 || name == "disable hydross fight strategy" || name == "cast") return 1.0f;
            if (!bot->IsAlive()) return 1.0f;
            HydrossEncounter const fight = GetHydrossEncounter(ai);
            if (!fight.active) return 1.0f;
            bool const frost = IsFrostTank(ai, fight), nature = IsNatureTank(ai, fight);
            bool const onForm = IsOnFormTank(ai, fight), offForm = IsOffFormTank(ai, fight);
            bool const victimIsMe = fight.boss->GetVictim() == bot;
            bool const transition = fight.step == HP::Step::Drag || fight.step == HP::Step::Pickup;
            bool const clean = fight.form == HP::Form::Clean;
            if (name == "melee") return HydrossAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "attack anything" || name == "select new target") return 0.0f;
            if (name == "follow") return 0.0f;
            // Oil of Immolation burns round the user for 15 s, through a form change.
            if (name.find("oil of immolation") != std::string::npos && !HydrossLastingDamageAllowed(ai, 15000)) return 0.0f;
            // Pull: only the frost tank moves up until it has him. Healers may still reach a heal.
            if (fight.opening && !onForm && dynamic_cast<MovementAction*>(action) &&
                !(PlayerbotAI::IsHeal(bot) && name == "reach party member to heal")) return 0.0f;
            if (frost || nature)
            {
                // Anchors own the tanks: generic back-offs and flees would walk him over the line.
                if (name == "move out of enemy contact" || name == "set behind" || name == "move behind") return 0.0f;
                if (name == "flee" && bot->GetHealthPercent() > 20.0f) return 0.0f;
                if (offForm && dynamic_cast<MovementAction*>(action)) return 0.0f;
                if (name == "return to pull position" || name == "reach pull") return 0.0f;
                // He walks to the tank he hits; a chase would undo the drag.
                // Previous: (name == "reach melee" || name == "move into melee" || IsChargeSpell(name))
                if (onForm && victimIsMe && (name == "reach melee" || name == "move into melee" || name == "reach spell" ||
                    IsChargeSpell(name))) return 0.0f;
                // 2026-12-02 (21:27:35): Intervene ("protect party member", relevance 90) threw the
                // warrior holding him 15 yd out to 30 yd; he followed it over the line and changed
                // back (8 more spawns). The anchors own both tanks' positions in every step.
                if (name == "intervene")
                {
                    GroupBotTrace::LogReason(ai, "hydross|" + name, "tank_position_owned_by_anchor", action->GetTarget());
                    return 0.0f;
                }
            }
            else
            {
                bool const support = HydrossSupport(ai, bot);
                if (clean && support && (name == "reach melee" || name == "move into melee" || name == "move behind")) return 0.0f;
                if (support && name == "flee" && bot->GetHealthPercent() > 35.0f) return 0.0f;
                if (clean && support && (name == "reach spell" || name == "reach party member to heal"))
                {
                    auto const state = context->GetValue<HydrossState>("hydross state")->Get();
                    bool const noSpot = state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0;
                    Unit* target = action->GetTarget();
                    bool const farMember = target && target != fight.boss && !IsHydrossSpawn(target) &&
                        sServerFacade.GetDistance2d(bot, target) > HP::HEAL_RANGE;
                    if (!noSpot && !farMember && sServerFacade.GetDistance2d(bot, fight.boss) <= HP::SUPPORT_OUTER_TRIGGER) return 0.0f;
                }
                if (IsDamageTotem(name) && !HydrossLastingDamageAllowed(ai, name.find("magma") != std::string::npos ? 20000 : 60000))
                {
                    GroupBotTrace::LogReason(ai, "hydross|" + name, "transition_no_damage_totem", fight.boss);
                    return 0.0f;
                }
            }
            // 2026-12-02 (21:04 change): a healer walking to its side of the line does not walk
            // back to reach a heal target; its spot is already in range of both tanks.
            if ((name == "reach party member to heal" || name == "reach spell") && HydrossHealerWalking(ai))
            {
                GroupBotTrace::LogReason(ai, "hydross|" + name, "healer_walk_to_side", action->GetTarget());
                return 0.0f;
            }
            if (dynamic_cast<CastHealingSpellAction*>(action))
            {
                if (!HydrossAllowsHeal(ai, action->GetTarget()))
                {
                    GroupBotTrace::LogReason(ai, "hydross|" + name, HydrossHealerWalking(ai) ? "healer_walk_to_side_emergency_only" :
                        "pickup_heal_tanks_or_dying_only", action->GetTarget());
                    return 0.0f;
                }
                // 2026-12-02 (second review): HoTs end before the change (HydrossAllowsSpell).
                std::string spellName = name;
                auto const suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (spell && !HydrossAllowsSpell(ai, spell, action->GetTarget()))
                {
                    GroupBotTrace::LogReason(ai, "hydross|" + name, "hot_ends_before_change", action->GetTarget());
                    return 0.0f;
                }
                return 1.0f;
            }
            if (dynamic_cast<CastSpellAction*>(action))
            {
                std::string spellName = name;
                auto const suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                // 2026-12-02: "seed of corruption on attacker" found no spell and skipped every rule.
                auto const attacker = spellName.find(" on attacker");
                if (attacker != std::string::npos) spellName.erase(attacker);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (!HydrossAllowsSpell(ai, spell, action->GetTarget()))
                {
                    GroupBotTrace::LogReason(ai, "hydross|" + name, "immune_school_taunt_or_threat_hold", action->GetTarget());
                    return 0.0f;
                }
            }
            return 1.0f;
        }
    };

    void Fight(std::list<TriggerNode*>& triggers, bool reaction)
    {
        // The new tank taunts the moment the threat reset happens.
        triggers.push_back(new TriggerNode("hydross pickup", NextAction::array(0, new NextAction("hydross pickup", 115.0f), nullptr)));
        triggers.push_back(new TriggerNode("hydross tank", NextAction::array(0, new NextAction("hydross tank", 112.0f), nullptr)));
        triggers.push_back(new TriggerNode("hydross coordinate", NextAction::array(0, new NextAction("hydross coordinate", 106.0f), nullptr)));
        if (reaction) return;
        // Water Tomb spacing between casts is not an emergency.
        triggers.push_back(new TriggerNode("hydross position", NextAction::array(0, new NextAction("hydross position", 80.0f), nullptr)));
    }
}

void HydrossFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end hydross fight", NextAction::array(0, new NextAction("disable hydross fight strategy", 110.0f), nullptr)));
    Fight(triggers, false);
}
void HydrossFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end hydross fight", NextAction::array(0, new NextAction("disable hydross fight strategy", 110.0f), nullptr)));
}
void HydrossFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers) { Fight(triggers, true); }
void HydrossFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void HydrossFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new HydrossControlMultiplier(ai)); }
void HydrossFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void HydrossFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

bool HydrossStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("hydross", BotState::BOT_STATE_COMBAT) && GetHydrossEncounter(ai).active;
}
bool HydrossPullTrigger::IsActive() { return HydrossPullTarget(ai) != nullptr || HydrossPullHolding(ai); }
bool HydrossPullAction::Execute(Event&)
{
    Unit* boss = HydrossPullTarget(ai);
    if (!boss)
    {
        if (!HydrossPullHolding(ai)) return false;
        // Outranks follow: the raid must not walk in behind the frost tank.
        if (sServerFacade.isMoving(bot)) ai->StopMoving();
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return true;
    }
    SetDuration(sPlayerbotAIConfig.reactDelay);
    // No rage at the pull means no threat; take it on the way in.
    if (bot->getClass() == CLASS_WARRIOR && ai->CanCastSpell("bloodrage", bot, 0)) ai->CastSpell("bloodrage", bot);
    // Warrior: Charge (8-25 yd, Battle Stance) lands in melee with rage for the first threat.
    if (bot->getClass() == CLASS_WARRIOR && !bot->IsInCombat())
    {
        float const d = bot->GetDistance(boss, true, DIST_CALC_COMBAT_REACH);
        constexpr uint32 BATTLE_STANCE = 2457;
        if (d >= 8.0f && d <= 24.0f)
        {
            if (!bot->HasAura(BATTLE_STANCE))
            {
                if (ai->CanCastSpell("battle stance", bot, 0)) ai->CastSpell("battle stance", bot);
            }
            else if (ai->CanCastSpell("charge", boss, 0) && ai->CastSpell("charge", boss))
            {
                GroupBotTrace::LogReason(ai, "hydross", "pull_charge", boss);
                return true;
            }
        }
    }
    if (bot->CanReachWithMeleeAttack(boss))
    {
        // Standing next to him without aggro: the first swing starts the fight.
        bot->SetSelectionGuid(boss->GetObjectGuid());
        context->GetValue<Unit*>("current target")->Set(boss);
        bot->Attack(boss, true);
        ai->OnCombatStarted();
        return true;
    }
    auto value = context->GetValue<HydrossState>("hydross state");
    HydrossState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (sServerFacade.isMoving(bot) && state.lastPullMove && WorldTimer::getMSTimeDiff(state.lastPullMove, now) < 3000) return true;
    if (bot->IsMounted()) ai->Unmount();
    if (!bot->IsStandState()) bot->SetStandState(UNIT_STAND_STATE_STAND);
    if (!(MoveTo(bot->GetMapId(), boss->GetPositionX(), boss->GetPositionY(), boss->GetPositionZ(), false, false, false, true) &&
        sServerFacade.isMoving(bot)))
    {
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), boss->GetPositionX(), boss->GetPositionY(), boss->GetPositionZ(),
            FORCED_MOVEMENT_RUN, true);
    }
    state.lastPullMove = now;
    value->Set(state);
    GroupBotTrace::LogReason(ai, "hydross", "pull_run_in", boss);
    return true;
}

bool HydrossEndFightTrigger::IsActive() { return !GetHydrossEncounter(ai).active; }
bool HydrossCoordinateTrigger::IsActive() { return GetHydrossEncounter(ai).active; }
bool HydrossTankTrigger::IsActive()
{
    HP::Anchor const goal = HydrossTankGoal(ai);
    return (goal == HP::Anchor::StandStill && sServerFacade.isMoving(bot)) || HydrossTankNeedsMove(ai);
}
bool HydrossPickupTrigger::IsActive()
{
    std::string spell;
    Unit* target = nullptr;
    return HydrossPickup(ai, spell, target) != PickupStep::None;
}
bool HydrossPositionTrigger::IsActive() { return HydrossNeedsPosition(ai); }

bool HydrossEnableFightStrategyAction::Execute(Event& event)
{
    bool const result = ChangeAllStrategyAction::Execute(event);
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    // 2026-11-28: a pre-pull `stay` would veto generic reach melee / reach spell all fight.
    BossCombatStay::Suspend(ai, "hydross", fight.boss);
    GroupBotTrace::LogReason(ai, "hydross", "strategy_enabled", fight.boss,
        std::string("role=") + (IsFrostTank(ai, fight) ? (IsNatureTank(ai, fight) ? "both_tank" : "frost_tank") :
            IsNatureTank(ai, fight) ? "nature_tank" : PlayerbotAI::IsHeal(bot) ? "healer" : "dps"));
    return result;
}
bool HydrossDisableFightStrategyAction::Execute(Event& event)
{
    UpdateHydrossRole(ai, true);
    context->GetValue<HydrossState>("hydross state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    GroupBotTrace::LogReason(ai, "hydross", "strategy_disabled");
    BossCombatStay::Restore(ai, "hydross");
    return ChangeAllStrategyAction::Execute(event);
}

bool HydrossCoordinateAction::isUseful()
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (!fight.active) return false;
    UpdateHydrossRole(ai, false);
    LogHydrossTankThreat(ai);
    HydrossDropProcHeals(ai);
    // 2026-12-02 (19:49 pull): a pet on him is called off (its threat took him over the line).
    if (bot->GetPet() && bot->GetPet()->GetVictim() == fight.boss && !HydrossPetAllowed(ai, fight.boss)) return true;
    Unit* target = GetHydrossTarget(ai);
    if (target && HydrossAllowsAttack(ai, target))
        return AI_VALUE(Unit*, "current target") != target || bot->GetVictim() != target ||
            (bot->GetPet() && bot->GetPet()->GetVictim() && bot->GetPet()->GetVictim() != target);
    // Hold: drop a running attack on the boss or a spawn this bot must not hit.
    auto hitting = [&](Unit* victim) { return victim && (victim == fight.boss || IsHydrossSpawn(victim)) && !HydrossAllowsAttack(ai, victim); };
    return hitting(bot->GetVictim()) || (bot->GetPet() && hitting(bot->GetPet()->GetVictim()));
}

bool HydrossCoordinateAction::Execute(Event& event)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    Unit* target = GetHydrossTarget(ai);
    if (Pet* pet = bot->GetPet(); pet && pet->GetVictim() == fight.boss && !HydrossPetAllowed(ai, fight.boss))
    {
        // Onto the bot's add, else back to the owner.
        bool const add = target && IsHydrossAdd(target);
        pet->AttackStop();
        WorldPacket order(CMSG_PET_ACTION);
        order << pet->GetObjectGuid() << uint32((ACT_COMMAND << 24) | (add ? COMMAND_ATTACK : COMMAND_FOLLOW))
              << (add ? target->GetObjectGuid() : ObjectGuid());
        bot->GetSession()->HandlePetAction(order);
        GroupBotTrace::LogReason(ai, "hydross", add ? "pet_to_add" : "pet_off_boss", add ? target : fight.boss);
        if (!target || target == fight.boss) return true;
    }
    if (!target || !HydrossAllowsAttack(ai, target))
    {
        // Shared stop/pet-follow handling keeps positive casts (heals) running.
        Karazhan::StopAttumenDamage(ai, true);
        char const* reason = PlayerbotAI::IsHeal(bot) ? "healer_no_damage" :
            IsOffFormTank(ai, fight) ? "other_resistance_tank_waits" :
            fight.step == HP::Step::Drag && !fight.dragOverdue ? "drag_hold_all_damage" :
            fight.step == HP::Step::Pickup ? "pickup_hold_until_new_tank_secure" : "threat_hold_below_tank";
        GroupBotTrace::LogReason(ai, "hydross", reason, fight.boss);
        return true;
    }
    if (AI_VALUE(Unit*, "current target") != target) Karazhan::StopAttumenDamage(ai, true);
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    GroupBotTrace::LogReason(ai, "hydross", target == fight.boss ? "boss_focus" : "spawn_focus", target);
    return attacked;
}

bool HydrossTankAction::isUseful()
{
    HP::Anchor const goal = HydrossTankGoal(ai);
    if (goal == HP::Anchor::StandStill) return sServerFacade.isMoving(bot);
    if (!HydrossTankNeedsMove(ai)) return false;
    float x, y, z;
    if (!GetHydrossTankSpot(ai, x, y, z)) return false;
    auto const state = context->GetValue<HydrossState>("hydross state")->Get();
    uint32 const since = state.lastTankMove ? WorldTimer::getMSTimeDiff(state.lastTankMove, WorldTimer::getMSTime()) : UINT32_MAX;
    // Keep a running walk to the same spot; re-issue a stalled one.
    if (sServerFacade.isMoving(bot) && std::hypot(state.tankX - x, state.tankY - y) < 1.0f && since < 3000) return false;
    return since >= 500;
}

bool HydrossTankAction::Execute(Event&)
{
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    HP::Anchor const goal = HydrossTankGoal(ai);
    if (goal == HP::Anchor::StandStill)
    {
        // Still his target after the change: walking now would pull him back over the line.
        ai->StopMoving();
        GroupBotTrace::LogReason(ai, "hydross_tank", AnchorName(goal), fight.boss);
        return true;
    }
    float x, y, z;
    if (!GetHydrossTankSpot(ai, x, y, z)) return false;
    // A drag or a waiting tank never stops for a cast.
    if (bot->IsNonMeleeSpellCasted(false, false, true)) ai->InterruptSpell();
    bool moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    bool native = false;
    if (!moved)
    {
        // Native fallback must force running (players walk by default).
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
        moved = native = true;
    }
    SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<HydrossState>("hydross state");
    HydrossState state = value->Get();
    state.lastTankMove = WorldTimer::getMSTime();
    state.tankX = x; state.tankY = y;
    value->Set(state);
    GroupBotTrace::LogReason(ai, "hydross_tank", AnchorName(goal), fight.boss,
        "x=" + std::to_string(x) + ";y=" + std::to_string(y) + ";tier=" + std::to_string(fight.tier) +
        ";boss_field_dist=" + std::to_string(int(HP::DistanceFromField(fight.boss->GetPositionX(), fight.boss->GetPositionY()))) +
        (native ? ";native=1" : ""));
    return moved;
}

bool HydrossPickupAction::isUseful()
{
    std::string spell;
    Unit* target = nullptr;
    PickupStep const step = HydrossPickup(ai, spell, target);
    if (step != PickupStep::Close && step != PickupStep::AddHold) return step == PickupStep::Taunt;
    auto const state = context->GetValue<HydrossState>("hydross state")->Get();
    return !state.lastPickupMove || WorldTimer::getMSTimeDiff(state.lastPickupMove, WorldTimer::getMSTime()) >= 1000;
}

bool HydrossPickupAction::Execute(Event&)
{
    std::string spell;
    Unit* target = nullptr;
    PickupStep const step = HydrossPickup(ai, spell, target);
    HydrossEncounter const fight = GetHydrossEncounter(ai);
    if (step == PickupStep::Taunt)
    {
        bool const cast = ai->CastSpell(spell, target);
        GroupBotTrace::LogReason(ai, "hydross_pickup", cast ? "taunt" : "taunt_failed", target, "spell=" + spell +
            ";step=" + HP::StepName(fight.step));
        return cast;
    }
    if (step != PickupStep::Close && step != PickupStep::AddHold) return false;
    Unit* boss = fight.boss;
    float x, y, z;
    // 2026-12-02: Close walks to `target` (him, or a loose add); AddHold walks the adds next to him.
    Unit* goal = target ? target : boss;
    if (step == PickupStep::AddHold)
    {
        if (!HydrossAddHoldSpot(ai, x, y, z)) return false;
        goal = boss;
    }
    else
    {
        float const angle = goal->GetAngle(bot);
        float const reach = std::max(1.0f, bot->GetCombinedCombatReach(goal, true) - 1.0f);
        x = goal->GetPositionX() + std::cos(angle) * reach; y = goal->GetPositionY() + std::sin(angle) * reach;
        z = goal->GetPositionZ();
        bot->UpdateAllowedPositionZ(x, y, z);
    }
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    if (!moved)
    {
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
    }
    SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<HydrossState>("hydross state");
    HydrossState state = value->Get();
    state.lastPickupMove = WorldTimer::getMSTime();
    value->Set(state);
    GroupBotTrace::LogReason(ai, "hydross_pickup", step == PickupStep::AddHold ? "add_hold" : goal == boss ? "close" : "add_close", goal,
        "distance=" + std::to_string(int(sServerFacade.GetDistance2d(bot, goal))) + (moved ? "" : ";native=1"));
    return true;
}

bool HydrossPositionAction::isUseful()
{
    if (!HydrossNeedsPosition(ai) || bot->IsNonMeleeSpellCasted(false, false, true)) return false;
    auto const state = context->GetValue<HydrossState>("hydross state")->Get();
    uint32 const since = state.lastMove ? WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) : UINT32_MAX;
    if (sServerFacade.isMoving(bot)) return false;
    return since >= 1000;
}

bool HydrossPositionAction::Execute(Event&)
{
    if (!isUseful()) return false;
    float x, y, z;
    bool const found = GetHydrossPosition(ai, x, y, z);
    bool const moved = found && MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<HydrossState>("hydross state");
    HydrossState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    state.lastMove = now; state.moveReserved = moved;
    if (moved) { state.moveX = x; state.moveY = y; state.moveZ = z; state.noSpotUntil = 0; }
    // No valid spot: back off for 3 s and let generic reach/heal movement work.
    else state.noSpotUntil = now + 3000;
    value->Set(state);
    // Before 2026-12-02 a healer following the change also logged support_spread_water_tomb.
    GroupBotTrace::LogReason(ai, "hydross_position", moved ?
        (HydrossHealerWalking(ai) ? "healer_walk_to_side" : HydrossSupport(ai, bot) ? "support_spread_water_tomb" : "melee_spread_water_tomb") :
        (found ? "path_failed" : "no_safe_spot"), GetHydrossEncounter(ai).boss);
    return moved;
}

// ---------------------------------------------------------------------------
// The Lurker Below
// ---------------------------------------------------------------------------
namespace
{
    namespace LP = ai::LurkerPolicy;

    // Keeps generic play from walking a bot through the Spout beam or out of the
    // water while it is near, owns targets (adds first), keeps the boss tank in
    // melee (Water Bolt) and support on the platform for the Geyser spread.
    class LurkerControlMultiplier : public Multiplier
    {
    public:
        LurkerControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "lurker control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action) return 1.0f;
            std::string const name = action->getName();
            if (name.rfind("lurker ", 0) == 0 || name == "disable lurker fight strategy" || name == "cast") return 1.0f;
            if (!bot->IsAlive()) return 1.0f;
            LurkerEncounter const fight = GetLurkerEncounter(ai);
            if (!fight.active) return 1.0f;
            // Bandaging holds the whole AI 8 s (Rultu stood in the 10:28:04 Spout, 34% hp, no engine tick).
            if (name == "use bandage") return 0.0f;
            bool const dodge = ((fight.spout || fight.spoutPrep) && LurkerNeedsRingMove(ai)) ||
                (fight.spout && (LurkerNeedsWaterMove(ai) || LurkerHoldInWater(ai)));
            if (dodge && (dynamic_cast<MovementAction*>(action) || name == "follow" || name == "flee" || IsChargeSpell(name)))
                return 0.0f;
            // Whirl window (third pass): nobody but the boss tank walks back into his 25 yd
            // (reach melee, reach spell, follow ...) until it has landed.
            if (fight.whirlSoon && bot != fight.bossTank &&
                (dynamic_cast<MovementAction*>(action) || name == "follow" || IsChargeSpell(name)))
                return 0.0f;
            if (bot == fight.bossTank && (dynamic_cast<MovementAction*>(action) || IsChargeSpell(name)) && LurkerTankNeedsReturn(ai))
                return 0.0f;
            // Generic flee only from a Guardian hitting this bot: he and the Ambushers never move,
            // and each 3 s flee step holds the engine (Atrando 10:27:05-10:27:25, 6-9 yd from an Ambusher).
            if (name == "flee" || name == "flee with pet" || name == "move out of enemy contact")
            {
                bool hunted = false;
                for (Unit* guardian : fight.guardians) hunted = hunted || guardian->GetVictim() == bot;
                if (!hunted) return 0.0f;
            }
            // Fourth pass: nobody but a tank walks (or swims) at an Ambusher: the platform is
            // across deep water; "lurker add" puts ranged on the main platform in range.
            if (!PlayerbotAI::IsTank(bot) && (name == "reach spell" || name == "reach melee" || name == "move into melee"))
                if (Unit* target = action->GetTarget())
                    if (target->GetEntry() == LP::NPC_AMBUSHER) return 0.0f;
            // Add phase: the planned pickup / Ambusher / healer spot wins over generic movement.
            if (!fight.spout && dynamic_cast<MovementAction*>(action) && LurkerNeedsAddMove(ai))
                return 0.0f;
            if (name == "melee") return LurkerAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "attack anything" || name == "select new target") return 0.0f;
            if (name == "follow") return 0.0f;
            bool const bossTank = bot == fight.bossTank;
            // Out of melee he Water Bolts the raid; Whirl knock-backs are closed by reach melee.
            if (bossTank && (name == "move out of enemy contact" || (name == "flee" && bot->GetHealthPercent() > 20.0f))) return 0.0f;
            bool const support = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
            if (support && !fight.submerged)
            {
                if (name == "reach melee" || name == "move into melee" || name == "move behind") return 0.0f;
                if (name == "flee" && bot->GetHealthPercent() > 35.0f) return 0.0f;
                if (name == "reach spell" || name == "reach party member to heal")
                {
                    auto const state = context->GetValue<LurkerState>("lurker state")->Get();
                    bool const noSpot = state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0;
                    Unit* target = action->GetTarget();
                    bool const farTarget = target && target != fight.boss && sServerFacade.GetDistance2d(bot, target) > LP::HEAL_RANGE;
                    if (!noSpot && !farTarget &&sServerFacade.GetDistance2d(bot, fight.boss) <= LP::SUPPORT_REACH_BLOCK) return 0.0f;
                }
            }
            if (dynamic_cast<CastSpellAction*>(action) && !dynamic_cast<CastHealingSpellAction*>(action))
            {
                std::string spellName = name;
                auto const suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (!LurkerAllowsSpell(ai, spell, action->GetTarget()))
                {
                    GroupBotTrace::LogReason(ai, "lurker|" + name, "spout_cast_or_threat_hold", action->GetTarget());
                    return 0.0f;
                }
            }
            return 1.0f;
        }
    };

    void LurkerFight(std::list<TriggerNode*>& triggers, bool reaction)
    {
        // The beam turns 25 degrees a second: the ring run and water move run in the reaction engine too.
        triggers.push_back(new TriggerNode("lurker ring", NextAction::array(0, new NextAction("lurker ring", 121.0f), nullptr)));
        triggers.push_back(new TriggerNode("lurker water", NextAction::array(0, new NextAction("lurker water", 120.0f), nullptr)));
        triggers.push_back(new TriggerNode("lurker tank", NextAction::array(0, new NextAction("lurker tank", 112.0f), nullptr)));
        // Seventh pass (17:28 pull): "lurker coordinate" ran in the reaction engine too. Each re-attack
        // turned the bot with an in-place facing spline (AttackAction::Attack), cancelling the ring run
        // between its 0.4 s legs, and held the internal AI: 412 engine_watchdog records with
        // reaction=lurker coordinate, motion=0, up to 11 s with no cast and no add/position move.
        // Target switching is not urgent: combat engine only.
        if (reaction) return;
        triggers.push_back(new TriggerNode("lurker coordinate", NextAction::array(0, new NextAction("lurker coordinate", 106.0f), nullptr)));
        triggers.push_back(new TriggerNode("lurker add", NextAction::array(0, new NextAction("lurker add", 95.0f), nullptr)));
        triggers.push_back(new TriggerNode("lurker position", NextAction::array(0, new NextAction("lurker position", 80.0f), nullptr)));
    }
}

void LurkerFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end lurker fight", NextAction::array(0, new NextAction("disable lurker fight strategy", 110.0f), nullptr)));
    LurkerFight(triggers, false);
}
void LurkerFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end lurker fight", NextAction::array(0, new NextAction("disable lurker fight strategy", 110.0f), nullptr)));
}
void LurkerFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers) { LurkerFight(triggers, true); }
void LurkerFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void LurkerFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new LurkerControlMultiplier(ai)); }
void LurkerFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void LurkerFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

bool LurkerStartFightTrigger::IsActive() { return !ai->HasStrategy("lurker", BotState::BOT_STATE_COMBAT) && GetLurkerEncounter(ai).active; }
bool LurkerEndFightTrigger::IsActive() { return !GetLurkerEncounter(ai).active; }
bool LurkerCoordinateTrigger::IsActive() { return GetLurkerEncounter(ai).active; }
bool LurkerWaterTrigger::IsActive() { return LurkerNeedsWaterMove(ai); }
bool LurkerRingTrigger::IsActive() { return LurkerNeedsRingMove(ai); }
bool LurkerAddTrigger::IsActive() { return LurkerNeedsAddMove(ai); }
bool LurkerTankTrigger::IsActive() { return LurkerTankNeedsReturn(ai); }
bool LurkerPositionTrigger::IsActive() { return LurkerNeedsPosition(ai); }

bool LurkerEnableFightStrategyAction::Execute(Event& event)
{
    bool const result = ChangeAllStrategyAction::Execute(event);
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    // Sixth pass (16:22 pull): a pre-pull `stay` stayed on in combat. It vetoed every generic
    // reach melee / reach spell (2331 `reach spell reason=stay` gates; the main tank Ikpi
    // never walked to a Guardian) and pulled bots back to the stay spot. The encounter owns
    // positions: drop combat `stay` now, give it back when the fight ends (disable action).
    // 2026-11-28: shared with every raid boss strategy (BossCombatStay.h).
    BossCombatStay::Suspend(ai, "lurker", fight.boss);
    GroupBotTrace::LogReason(ai, "lurker", "strategy_enabled", fight.boss,
        std::string("role=") + (bot == fight.bossTank ? "boss_tank" : PlayerbotAI::IsTank(bot) ? "add_tank" :
            PlayerbotAI::IsHeal(bot) ? "healer" : ai->IsRanged(bot) ? "ranged" : "melee"));
    return result;
}
bool LurkerDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<LurkerState>("lurker state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    GroupBotTrace::LogReason(ai, "lurker", "strategy_disabled");
    // Give back the combat `stay` suspended at the start (the `stay` command sets both states).
    BossCombatStay::Restore(ai, "lurker");
    return ChangeAllStrategyAction::Execute(event);
}

namespace
{
    // Ms since this bot's last "lurker coordinate" attack on `target` (-1: none, or another target).
    int32 CoordinateAge(PlayerbotAI* ai, Unit* target)
    {
        auto const state = ai->GetAiObjectContext()->GetValue<LurkerState>("lurker state")->Get();
        if (!state.lastCoordinate || state.coordinateTarget != target->GetObjectGuid()) return -1;
        return int32(WorldTimer::getMSTimeDiff(state.lastCoordinate, WorldTimer::getMSTime()));
    }
}

bool LurkerCoordinateAction::isUseful()
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    if (!fight.active) return false;
    if (LurkerMoving(ai)) return false;
    Unit* target = GetLurkerTarget(ai);
    if (target && target->GetEntry() == LP::NPC_AMBUSHER &&
        !PlayerbotAI::IsTank(bot) && ai->IsRanged(bot) && LurkerNeedsAddMove(ai)) return false;
    if (target && LurkerAllowsAttack(ai, target))
    {
        // Seventh pass: the same target was re-attacked every tick (each run eats the tick and
        // turns the bot). Selected already: re-assert at most every LP::COORDINATE_REPEAT_MS.
        bool const selected = AI_VALUE(Unit*, "current target") == target;
        bool const swinging = bot->GetVictim() == target;
        bool const petOff = bot->GetPet() && bot->GetPet()->GetVictim() && bot->GetPet()->GetVictim() != target;
        if (!selected) return true;
        if (swinging && !petOff) return false;
        return LP::CoordinateRepeatDue(CoordinateAge(ai, target));
    }
    auto hitting = [&](Unit* victim) { return victim && (victim == fight.boss || IsLurkerAdd(victim)) && !LurkerAllowsAttack(ai, victim); };
    return hitting(bot->GetVictim()) || (bot->GetPet() && hitting(bot->GetPet()->GetVictim()));
}

bool LurkerCoordinateAction::Execute(Event& event)
{
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    Unit* target = GetLurkerTarget(ai);
    if (!target || !LurkerAllowsAttack(ai, target))
    {
        Karazhan::StopAttumenDamage(ai, true);
        GroupBotTrace::LogReason(ai, "lurker", PlayerbotAI::IsHeal(bot) ? "healer_no_damage" :
            fight.submerged ? "submerged_no_target" : "threat_hold_below_tank", fight.boss);
        return true;
    }
    if (AI_VALUE(Unit*, "current target") != target) Karazhan::StopAttumenDamage(ai, true);
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    {
        auto value = context->GetValue<LurkerState>("lurker state");
        LurkerState state = value->Get();
        state.coordinateTarget = target->GetObjectGuid();
        state.lastCoordinate = WorldTimer::getMSTime();
        value->Set(state);
    }
    GroupBotTrace::LogReason(ai, "lurker", target == fight.boss ? "boss_focus" :
        target->GetEntry() == LP::NPC_GUARDIAN ? "guardian_focus" : "ambusher_focus", target);
    // Unit::Attack is false when the bot already swings at it (2026-11-28: 399 of 400 "failed").
    if (attacked || AI_VALUE(Unit*, "current target") == target) return true;
    // Second pass: Attack refuses targets past the 60 yd sight distance, which left ranged
    // with no target (all 135 failures at 10:25-10:28 had target=none). Keep the shared
    // target so "lurker add" walks them into range and the next attempt lands.
    if (target->IsAlive() && !sServerFacade.IsFriendlyTo(bot, target))
    {
        bot->SetSelectionGuid(target->GetObjectGuid());
        SET_AI_VALUE(Unit*, "current target", target);
        return true;
    }
    return false;
}

bool LurkerWaterAction::isUseful()
{
    if (!LurkerNeedsWaterMove(ai)) return false;
    auto const state = context->GetValue<LurkerState>("lurker state")->Get();
    // Keep a running swim/run; re-issue a stalled one.
    if (sServerFacade.isMoving(bot) && state.lastWaterMove && WorldTimer::getMSTimeDiff(state.lastWaterMove, WorldTimer::getMSTime()) < 1500)
        return false;
    return true;
}

bool LurkerWaterAction::Execute(Event&)
{
    float x, y, z;
    char const* reason = "";
    if (!GetLurkerWaterMove(ai, x, y, z, reason)) return false;
    auto value = context->GetValue<LurkerState>("lurker state");
    LurkerState state = value->Get();
    bool const entering = std::string(reason) != "out_of_water";
    uint32 const now = WorldTimer::getMSTime();
    bool retry = false;
    if (!entering)
    {
        // Sixth pass: count exits that make no progress; after WATER_EXIT_TRIES pause them
        // (GetLurkerWaterMove) so the engine can cast from where the bot is.
        float const moved = std::hypot(bot->GetPositionX() - state.waterExitX, bot->GetPositionY() - state.waterExitY);
        bool const stalled = state.lastWaterMove && ai::LurkerPolicy::WaterExitNoProgress(moved, WorldTimer::getMSTimeDiff(state.lastWaterMove, now));
        state.waterExitStuck = stalled ? state.waterExitStuck + 1 : 0;
        state.waterExitX = bot->GetPositionX(); state.waterExitY = bot->GetPositionY();
        retry = state.waterExitStuck > 0;
        if (state.waterExitStuck >= ai::LurkerPolicy::WATER_EXIT_TRIES)
        {
            state.waterExitStuck = 0;
            state.waterExitPauseUntil = now + ai::LurkerPolicy::WATER_EXIT_PAUSE_MS;
            state.lastWaterMove = now;
            value->Set(state);
            GroupBotTrace::LogReason(ai, "lurker_water", "out_of_water_stuck", GetLurkerEncounter(ai).boss,
                "x=" + std::to_string(x) + ";y=" + std::to_string(y) + ";moved=" + std::to_string(moved));
            return false;
        }
    }
    if (bot->IsNonMeleeSpellCasted(false, false, true)) ai->InterruptSpell();
    if (entering) state.inDodge = true;
    // Pathing does not cover the water: walk straight there (forced run). A retried exit
    // asks for a path (the straight line did not get the bot out).
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, retry);
    SetDuration(sPlayerbotAIConfig.reactDelay);
    state.lastWaterMove = now;
    value->Set(state);
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    GroupBotTrace::LogReason(ai, "lurker_water", reason, fight.boss,
        "x=" + std::to_string(x) + ";y=" + std::to_string(y) + ";dir=" + std::to_string(fight.spoutDir) +
        ";facing=" + std::to_string(fight.boss->GetOrientation()) + ";bearing=" + std::to_string(fight.boss->GetAngle(bot)));
    return true;
}

bool LurkerTankAction::isUseful()
{
    if (!LurkerTankNeedsReturn(ai)) return false;
    auto const state = context->GetValue<LurkerState>("lurker state")->Get();
    // Ring legs are short: re-issue sooner while moving, at once when stopped.
    uint32 const wait = sServerFacade.isMoving(bot) ? 1000 : 300;
    return !state.lastTankMove || WorldTimer::getMSTimeDiff(state.lastTankMove, WorldTimer::getMSTime()) >= wait;
}

bool LurkerTankAction::Execute(Event&)
{
    float x, y, z;
    if (!LurkerTankNeedsReturn(ai) || !GetLurkerTankSpot(ai, x, y, z)) return false;
    float const anchorX = x, anchorY = y;
    if (!bot->IsInHighLiquid() && !LurkerRingWaypoint(bot, x, y, z)) return false;
    if (bot->IsNonMeleeSpellCasted(false, false, true)) ai->InterruptSpell();
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, false);
    SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<LurkerState>("lurker state");
    LurkerState state = value->Get();
    state.lastTankMove = WorldTimer::getMSTime();
    value->Set(state);
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    GroupBotTrace::LogReason(ai, "lurker_tank", fight.submerged ? "return_before_emerge" : "boss_tank_reanchor", fight.boss,
        "x=" + std::to_string(x) + ";y=" + std::to_string(y) + ";anchor_x=" + std::to_string(anchorX) +
        ";anchor_y=" + std::to_string(anchorY) + ";submerged_ms=" + std::to_string(fight.msSubmerged));
    return true;
}

bool LurkerPositionAction::isUseful()
{
    if (!LurkerNeedsPosition(ai) || bot->IsNonMeleeSpellCasted(false, false, true) || sServerFacade.isMoving(bot)) return false;
    auto const state = context->GetValue<LurkerState>("lurker state")->Get();
    return !state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) >= 1000;
}

bool LurkerPositionAction::Execute(Event&)
{
    if (!isUseful()) return false;
    float x = 0.f, y = 0.f, z = 0.f;
    bool const found = GetLurkerPosition(ai, x, y, z);
    bool moved = false;
    float wx = x, wy = y, wz = z;
    if (found && LurkerRingWaypoint(bot, wx, wy, wz))
    {
        // 2026-11-28: far spots are walked around the ring; near ones path normally,
        // then a native move so the bot is never left standing.
        bool const ringLeg = std::hypot(wx - x, wy - y) > 0.5f;
        moved = PlayerbotAI::IsTank(bot) && !ringLeg && MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
        if (!moved)
        {
            bot->GetMotionMaster()->Clear();
            bot->StopMoving();
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(), wx, wy, wz, FORCED_MOVEMENT_RUN, false);
            moved = true;
        }
    }
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<LurkerState>("lurker state");
    LurkerState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    state.lastMove = now; state.moveReserved = moved;
    if (moved) { state.moveX = x; state.moveY = y; state.moveZ = z; state.noSpotUntil = 0; }
    else state.noSpotUntil = now + 3000;
    value->Set(state);
    bool const support = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
    GroupBotTrace::LogReason(ai, "lurker_position", moved ? (support ? "support_spread_geyser" : "melee_inner_band") :
        (found ? "path_failed" : "no_safe_spot"), GetLurkerEncounter(ai).boss,
        moved ? "x=" + std::to_string(x) + ";y=" + std::to_string(y) : std::string());
    return moved;
}

// ---- Spout ring run (2026-11-28) ---------------------------------------------
bool LurkerRingAction::isUseful()
{
    if (!LurkerNeedsRingMove(ai)) return false;
    auto const state = context->GetValue<LurkerState>("lurker state")->Get();
    // Legs are ~1.2 s of running: re-issue every 0.4 s so the lane keeps ahead of the beam.
    if (sServerFacade.isMoving(bot) && state.lastRingMove && WorldTimer::getMSTimeDiff(state.lastRingMove, WorldTimer::getMSTime()) < 400)
        return false;
    return true;
}

bool LurkerRingAction::Execute(Event&)
{
    float x, y, z;
    char const* reason = "";
    if (!GetLurkerRingMove(ai, x, y, z, reason)) return false;
    if (bot->IsNonMeleeSpellCasted(false, false, true)) ai->InterruptSpell();
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    // Chords between ring points stay on the platform (LurkerPolicy RunRadius); no path needed.
    bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, false);
    SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<LurkerState>("lurker state");
    LurkerState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    bool const first = !state.ringRunning;
    bool const spreading = std::string(reason) == "spout_end_spread";
    state.ringRunning = true;
    state.lastRingMove = now;
    state.ringX = x; state.ringY = y;
    if (spreading)
    {
        state.lastMove = now;
        state.moveReserved = true;
        state.moveX = x; state.moveY = y; state.moveZ = z;
    }
    value->Set(state);
    LurkerEncounter const fight = GetLurkerEncounter(ai);
    // One record per run start, then about one a second (legs are re-issued every 0.4 s).
    static thread_local std::unordered_map<uint64, uint32> lastLog;
    uint32& logged = lastLog[bot->GetObjectGuid().GetRawValue()];
    if (first || spreading || WorldTimer::getMSTimeDiff(logged, now) >= 1000)
    {
        logged = now;
        GroupBotTrace::LogReason(ai, "lurker_ring", reason, fight.boss,
            "x=" + std::to_string(x) + ";y=" + std::to_string(y) + ";dir=" + std::to_string(fight.spoutDir) +
            ";facing=" + std::to_string(fight.boss->GetOrientation()) + ";bearing=" + std::to_string(fight.boss->GetAngle(bot)) +
            ";remaining=" + std::to_string(fight.spoutRemaining) + ";radius=" + std::to_string(LP::RingRadius(bot->GetPositionX(), bot->GetPositionY())) +
            (fight.spout ? std::string() : ";due_ms=" + std::to_string(fight.spoutDueIn) + ";whirl_due_ms=" + std::to_string(fight.whirlDueIn)));
    }
    return true;
}

// ---- Submerge add phase (2026-11-28) -----------------------------------------
bool LurkerAddAction::isUseful()
{
    // Healers finish the heal first (a move would cancel it).
    if (PlayerbotAI::IsHeal(bot) && bot->IsNonMeleeSpellCasted(false, false, true)) return false;
    if (!LurkerNeedsAddMove(ai)) return false;
    auto const state = context->GetValue<LurkerState>("lurker state")->Get();
    uint32 const wait = sServerFacade.isMoving(bot) ? 1200 : 400;
    return !state.lastAddMove || WorldTimer::getMSTimeDiff(state.lastAddMove, WorldTimer::getMSTime()) >= wait;
}

bool LurkerAddAction::Execute(Event&)
{
    float x, y, z;
    char const* reason = "";
    auto value = context->GetValue<LurkerState>("lurker state");
    LurkerState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (!GetLurkerAddMove(ai, x, y, z, reason))
    {
        state.addNoSpotUntil = now + 2000;
        value->Set(state);
        return false;
    }
    float const gx = x, gy = y;
    // Around the ring, never across the pool; native move so nobody stands still.
    if (!LurkerRingWaypoint(bot, x, y, z))
    {
        state.addNoSpotUntil = now + 1200;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "lurker_add", "no_platform_route", GetLurkerTarget(ai));
        return false;
    }
    if (bot->IsNonMeleeSpellCasted(false, false, true) && !PlayerbotAI::IsHeal(bot)) ai->InterruptSpell();
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, false);
    SetDuration(sPlayerbotAIConfig.reactDelay);
    bool const first = std::hypot(state.addX - gx, state.addY - gy) > 3.0f;
    state.lastAddMove = now;
    state.addX = gx; state.addY = gy;
    state.addNoSpotUntil = 0;
    value->Set(state);
    if (first)
        GroupBotTrace::LogReason(ai, "lurker_add", reason, GetLurkerEncounter(ai).boss,
            "x=" + std::to_string(gx) + ";y=" + std::to_string(gy) + ";leg_x=" + std::to_string(x) + ";leg_y=" + std::to_string(y));
    return true;
}

namespace
{
    bool MorogrimWaveRedirectDone(MorogrimState const& state)
    {
        uint32 const now = WorldTimer::getMSTime();
        return state.waveShotAt ? WorldTimer::getMSTimeDiff(state.waveShotAt, now) >= 2000 :
            state.waveRedirectAt && WorldTimer::getMSTimeDiff(state.waveRedirectAt, now) >= 3500;
    }

    uint32 MorogrimWisdomDue(PlayerbotAI* ai, MorogrimEncounter const& fight)
    {
        Player* bot = ai->GetBot();
        if (!MorogrimKeepWisdom(bot, fight)) return 0;
        uint32 const spell = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "seal of wisdom")->Get();
        return spell && !bot->HasAura(spell) && ai->CanCastSpell(spell, bot, 0) ? spell : 0;
    }

    class MorogrimControlMultiplier : public Multiplier
    {
    public:
        MorogrimControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "morogrim control") {}

        float GetValue(Action* action) override
        {
            if (!action) return 1.0f;
            std::string const name = action->getName();
            if (name.find("morogrim") != std::string::npos) return 1.0f;
            MorogrimEncounter const fight = GetMorogrimEncounter(ai);
            if (!fight.boss) return 1.0f;
            Player* bot = ai->GetBot();
            if (name.find("seal of ") == 0 && name != "seal of wisdom" && MorogrimKeepWisdom(bot, fight))
                return 0.0f;
            bool const escape = MorogrimNeedsEscape(ai, fight);
            bool const reposition = MorogrimNeedsPosition(ai, fight);
            auto const state = ai->GetAiObjectContext()->GetValue<MorogrimState>("morogrim state")->Get();
            bool const noRoute = state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, WorldTimer::getMSTime()) < 1600;
            bool const moving = state.lastMove && sServerFacade.isMoving(bot) &&
                WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 10000;
            if ((name == "bloodlust" || name == "heroism") && (!fight.retreat || fight.waveLoose || escape || moving))
                return 0.0f;
            if ((escape || moving) && !noRoute &&
                (dynamic_cast<MovementAction*>(action) || IsChargeSpell(name))) return 0.0f;
            if (fight.rounderReturning && !noRoute &&
                (dynamic_cast<MovementAction*>(action) || IsChargeSpell(name) ||
                 name == "challenging roar" || name == "challenging shout")) return 0.0f;
            if ((name == "reach melee" || name == "reach spell" || IsChargeSpell(name)) &&
                !MorogrimAddInRoom(action->GetTarget())) return 0.0f;
            if (name == "follow" || name == "select new target" || name == "tank assist" || name == "dps assist" ||
                name == "flee" || name == "flee with pet" || dynamic_cast<AttackAction*>(action)) return 0.0f;
            // 2026-12-03 (14:51:00 pull): the boss tank Rhenkaku's "protect party member" Intervene
            // (relevance 90) charged him behind Morogrim mid Tidal Wave; the boss turned 180 deg and the
            // wave killed two healers. The boss tank never leaves his front, and while he casts Tidal
            // Wave his victim makes no move at all (he turns to it during the cast).
            if ((bot == fight.mainTank || fight.boss->GetVictim() == bot) && MorogrimPolicy::BossTankBlockedSpell(name))
            {
                GroupBotTrace::LogReason(ai, "morogrim|" + name, "boss_tank_holds_front", action->GetTarget());
                return 0.0f;
            }
            if (MorogrimTidalWaveFreeze(bot, fight) &&
                (dynamic_cast<MovementAction*>(action) || name == "move out of enemy contact" || name == "set behind"))
            {
                GroupBotTrace::LogReason(ai, "morogrim|" + name, "tidal_wave_freeze", fight.boss);
                return 0.0f;
            }
            if (bot == fight.mainTank && fight.boss->GetVictim() == bot &&
                (name == "move out of enemy contact" || name == "flee" || name == "set behind" || IsChargeSpell(name) ||
                 ((reposition || moving) && !noRoute && (name == "reach melee" || name == "move into melee"))))
                return 0.0f;
            // Reserve opening rage for the learned Mangle until its first use (native cooldown),
            // for at most 12 s. Taunts, movement, defensives and ranged Faerie Fire remain available.
            if (bot == fight.mainTank && bot->getClass() == CLASS_DRUID &&
                (name == "lacerate" || name == "maul" || name == "swipe (bear)" || name == "demoralizing roar") &&
                ai->GetCombatStartTime() && time(nullptr) - ai->GetCombatStartTime() < 12)
            {
                uint32 const mangle = AI_VALUE2(uint32, "spell id", "mangle (bear)");
                if (mangle && bot->HasSpell(mangle) && bot->IsSpellReady(mangle)) return 0.0f;
            }
            if (name == "melee") return MorogrimAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            bool const encounterTank = bot == fight.mainTank || bot == fight.addTanks[0] || bot == fight.addTanks[1];
            // Before (2026-11-30 11:00 review): no AoE / damage totem anywhere while the wave was loose.
            // if (fight.waveLoose && !encounterTank && (IsDamageTotem(name) || IsCasterDamageAoeAction(action))) return 0.0f;
            if (fight.waveLoose && !encounterTank && (IsDamageTotem(name) || IsCasterDamageAoeAction(action)) &&
                !MorogrimPackAoeSafe(fight, action->GetTarget())) return 0.0f;
            if (bot->getClass() == CLASS_WARLOCK && (name == "rain of fire" || name == "hellfire"))
                return 0.0f;
            if (bot->getClass() == CLASS_DRUID && !PlayerbotAI::IsTank(bot) &&
                (name == "hurricane" || IsCasterDamageAoeAction(action)))
                return 0.0f;
            if (bot->getClass() == CLASS_WARLOCK)
            {
                bool const seedReady = MorogrimSeedTarget(ai, fight) != nullptr;
                Unit* const tgt = action->GetTarget();
                bool const murlocTarget = tgt && tgt->GetEntry() == 21920;
                if (seedReady && (name == "seed of corruption" || name == "seed of corruption on attacker"))
                    return 0.0f;
                if ((seedReady || murlocTarget) &&
                    (name == "corruption" || name == "corruption on attacker" ||
                     name == "immolate" || name == "siphon life" || name == "unstable affliction" ||
                     name.find("curse of ") == 0))
                    return 0.0f;
            }
            if (MorogrimPolicy::MurlocKillerClass(bot->getClass()) &&
                (name == "corruption on attacker" ||
                 (name.find("curse of ") == 0 && name.find(" on attacker") != std::string::npos)) &&
                MorogrimHasAddPack(ai, fight, false))
                return 0.0f;
            // 2026-11-30: Jedut (bear add tank) walked 40 yd to "reach party member to heal" Ikpi
            // between waves. Encounter tanks hold their spots and never heal others here.
            if (encounterTank && name == "reach party member to heal") return 0.0f;
            if (!encounterTank && !PlayerbotAI::IsHeal(bot, true) && fight.availableRaidHealers >= 2 &&
                name == "reach party member to heal" &&
                (!action->GetTarget() || (action->GetTarget() != bot && action->GetTarget()->GetHealthPercent() >= 30.0f)))
                return 0.0f;
            if (name == "reach party member to heal" && !MorogrimAllowsHealReach(ai, fight, action->GetTarget())) return 0.0f;
            // Generic reach spell also moved Kinarin away during Ikpi's last seven seconds.
            // The encounter route keeps cast range, line of sight and splash distance for these jobs.
            if (fight.HealStationTarget() && (name == "reach spell" || name == "reach melee" ||
                name == "move into melee" || name == "flee")) return 0.0f;
            // 2026-11-30 (11:20): the murloc tank holds AddTankSpot; Righteous Defense / Consecration
            // bring the murlocs, it never chases one more than 8 yd from the spot.
            if (fight.collector && bot == fight.collector &&
                (name == "reach melee" || name == "reach spell" || name == "move into melee" || name == "flee" ||
                 name == "move out of enemy contact" || IsChargeSpell(name)))
            {
                Unit* target = action->GetTarget();
                return 0.0f;
            }
            if (MorogrimRedirecting(bot, fight) && name == "arcane shot") return 0.0f;
            if (dynamic_cast<CastSpellAction*>(action))
            {
                std::string spellName = name;
                size_t const suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(
                    ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get());
                if (!MorogrimAllowsSpell(ai, spell, action->GetTarget())) return 0.0f;
                if (encounterTank && spell && PlayerbotAI::IsHealSpell(spell) && action->GetTarget() &&
                    action->GetTarget() != bot) return 0.0f;
                if (!encounterTank && !PlayerbotAI::IsHeal(bot, true) && fight.availableRaidHealers >= 2 &&
                    spell && PlayerbotAI::IsHealSpell(spell) && action->GetTarget() &&
                    action->GetTarget() != bot && action->GetTarget()->GetHealthPercent() >= 30.0f) return 0.0f;
            }
            return 1.0f;
        }
    };
}

void MorogrimFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
    InitReactionTriggers(triggers);
    triggers.push_back(new TriggerNode("timer", NextAction::array(0,
        new NextAction("morogrim coordinate", 106.0f), new NextAction("morogrim position", 94.0f), nullptr)));
    triggers.push_back(new TriggerNode("morogrim tank pack", NextAction::array(0, new NextAction("consecration", 102.0f), nullptr)));
    triggers.push_back(new TriggerNode("morogrim damage pack", NextAction::array(0,
        new NextAction("morogrim seed", 78.0f), new NextAction("blizzard", 75.0f), nullptr)));
    triggers.push_back(new TriggerNode("morogrim burn", NextAction::array(0,
        new NextAction("bloodlust", 75.0f), new NextAction("heroism", 75.0f), nullptr)));
    // 2026-11-30: below the coordinate (106), above the role position (94).
    triggers.push_back(new TriggerNode("morogrim pack drop", NextAction::array(0,
        new NextAction("morogrim pack drop", 100.0f), nullptr)));
}

void MorogrimFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end morogrim fight",
        NextAction::array(0, new NextAction("disable morogrim fight strategy", 110.0f), nullptr)));
}

void MorogrimFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("morogrim escape",
        NextAction::array(0, new NextAction("morogrim escape", 120.0f), nullptr)));
}

void MorogrimFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void MorogrimFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void MorogrimFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void MorogrimFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new MorogrimControlMultiplier(ai));
}

bool MorogrimFightTrigger::IsActive()
{
    bool const active = GetMorogrimEncounter(ai).boss != nullptr;
    return start ? active && !ai->HasStrategy("morogrim", BotState::BOT_STATE_COMBAT) : !active;
}

bool MorogrimEscapeTrigger::IsActive()
{
    return MorogrimNeedsEscape(ai, GetMorogrimEncounter(ai));
}

bool MorogrimPackTrigger::IsActive()
{
    auto const fight = GetMorogrimEncounter(ai);
    Player* bot = ai->GetBot();
    if (!tank || bot != MorogrimConsecrationTank(fight))
        return MorogrimHasAddPack(ai, fight, tank);

    char const* rejection = MorogrimConsecrationRejection(bot, fight);
    if (!rejection)
    {
        CastConsecrationAction action(ai);
        CrowdControlAoeSafetyMultiplier safety(ai);
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "consecration")->Get();
        auto const* spell = sServerFacade.LookupSpellInfo(id);
        SpellCastResult result = SPELL_CAST_OK;
        if (!spell || !bot->HasSpell(id)) rejection = "SPELL_FAILED_NOT_KNOWN";
        else if (safety.GetValue(&action) == 0.0f) rejection = "crowd_control_safety_barrier";
        else if (bot->HasGCD(spell)) rejection = "global_cooldown";
        else if (!bot->IsSpellReady(id)) rejection = "spell_cooldown";
        else if (!ai->CanCastSpell(id, bot, 0, true, nullptr, false, false, false, &result))
            rejection = GetSpellCastResultString(result);
    }
    if (rejection) RecordMorogrimConsecration(fight.boss, bot, rejection);
    return rejection == nullptr;
}

bool MorogrimBurnTrigger::IsActive()
{
    Player* bot = ai->GetBot();
    if (bot->getClass() != CLASS_SHAMAN) return false;
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    return fight.retreat && !fight.waveLoose && fight.mainTank && fight.mainTank->GetPositionX() > 415.0f &&
        !ai->HasAura("bloodlust", bot) && !ai->HasAura("heroism", bot);
}

bool MorogrimPackDropTrigger::IsActive()
{
    std::string spell;
    return MorogrimPackDrop(ai, GetMorogrimEncounter(ai), spell) != nullptr;
}

bool MorogrimPackDropAction::isUseful()
{
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    std::string spell;
    return fight.boss && !MorogrimNeedsEscape(ai, fight) && !MorogrimNeedsGraveSpace(ai, fight) &&
        MorogrimPackDrop(ai, fight, spell) != nullptr;
}

bool MorogrimPackDropAction::Execute(Event&)
{
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    std::string spell;
    Player* tank = MorogrimPackDrop(ai, fight, spell);
    if (!tank) return false;
    auto* value = context->GetValue<MorogrimState>("morogrim state");
    MorogrimState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (sServerFacade.GetDistance2d(bot, tank) > MorogrimPolicy::DROP_RANGE)
    {
        // Walk beside the tank; reach / position moves stay suppressed while lastMove is fresh.
        if (bot->IsNonMeleeSpellCasted(false)) ai->InterruptSpell(false);
        float x, y, z;
        tank->GetNearPoint(bot, x, y, z, bot->GetObjectBoundingRadius(), 2.0f, tank->GetAngle(bot));
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
        bool const moved = sServerFacade.isMoving(bot);
        if (moved)
        {
            state.lastMove = now;
            state.moveX = x;
            state.moveY = y;
            value->Set(state);
        }
        GroupBotTrace::LogReason(ai, "morogrim", moved ? "pack_drop_move" : "pack_drop_no_route", tank,
            "spell=" + spell + ";x=" + std::to_string(x) + ";y=" + std::to_string(y));
        return moved;
    }
    if (sServerFacade.isMoving(bot)) ai->StopMoving();
    bool const cast = ai->CastSpell(spell, bot);
    if (cast)
    {
        state.packDropAt = now;
        state.lastMove = 0; // free the bot to go back to the boss at once
        value->Set(state);
    }
    GroupBotTrace::LogReason(ai, "morogrim", cast ? "pack_drop" : "pack_drop_failed", tank, "spell=" + spell);
    return cast;
}

Unit* MorogrimSeedAction::GetTarget()
{
    return MorogrimSeedTarget(ai, GetMorogrimEncounter(ai));
}

bool MorogrimSeedAction::isUseful()
{
    return GetTarget() != nullptr;
}

bool MorogrimSeedAction::Execute(Event& event)
{
    Unit* target = GetTarget();
    if (!target) return false;
    bool const cast = CastSpellAction::Execute(event);
    if (cast)
        GroupBotTrace::LogReason(ai, "morogrim", "seed_pack", target);
    return cast;
}

// ---- Morogrim pre-pull staging (2026-11-30) -------------------------------------
namespace
{
    class MorogrimPrepullMultiplier : public Multiplier
    {
    public:
        MorogrimPrepullMultiplier(PlayerbotAI* ai) : Multiplier(ai, "morogrim prepull") {}
        float GetValue(Action* action) override
        {
            if (!action) return 1.0f;
            std::string const& name = action->getName();
            if ((name == "drink" || name == "food") && MorogrimPrepullAttackTarget(ai)) return 0.0f;
            // Before (12:07 fix): "pullhunter retry" (a MovementAction) was held too, so an armed
            // pullhunter hunter stood frozen on its staging spot.
            if (name == "morogrim prepull position" || name == "morogrim prepull attack" || name == "pullhunter retry" ||
                !MorogrimPrepullHolding(ai)) return 1.0f;
            if (ai->GetBot()->getClass() == CLASS_DRUID && PlayerbotAI::IsTank(ai->GetBot()) &&
                (name == "caster form" || name == "drink" || name == "food" || name.find("thorns") != std::string::npos ||
                 name.find("mark of the wild") != std::string::npos || name.find("gift of the wild") != std::string::npos))
                return 0.0f;
            // Holding: nothing walks the bot off its spot and nothing starts the fight early.
            return dynamic_cast<MovementAction*>(action) || name == "follow" || name == "attack anything" ||
                name == "dps assist" || name == "tank assist" || name == "select new target" || name == "pull my target" ? 0.0f : 1.0f;
        }
    };

    bool PullerAtSpot(PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        auto const plan = ai->GetAiObjectContext()->GetValue<MorogrimPrepull>("morogrim prepull")->Get();
        return plan.hasSpot && bot->GetDistance(plan.x, plan.y, plan.z) <= MorogrimPolicy::PREPULL_ARRIVED + 1.0f &&
            !sServerFacade.isMoving(bot);
    }

    MorogrimPolicy::PullStep MorogrimPullStep(PlayerbotAI* ai, Unit* boss, Player* bossTank)
    {
        Player* bot = ai->GetBot();
        bool const hunter = bot->getClass() == CLASS_HUNTER;
        bool const misdirectUsable = hunter && bossTank && bossTank->IsAlive() &&
            bot->HasSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION) && bot->IsSpellReady(RaidMisdirectionPolicy::SPELL_MISDIRECTION) &&
            !bossTank->HasAura(RaidMisdirectionPolicy::SPELL_ON_TANK) &&
            bot->IsWithinDistInMap(bossTank, RaidMisdirectionPolicy::RANGE) && bot->IsWithinLOSInMap(bossTank);
        bool const atSpot = PullerAtSpot(ai) && bot->IsWithinLOSInMap(boss);
        return MorogrimPolicy::NextPullStep(atSpot, hunter, misdirectUsable,
            bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION));
    }
}

NextAction** MorogrimPrepullStrategy::GetDefaultNonCombatActions()
{
    return NextAction::array(0, new NextAction("morogrim prepull attack", 115.0f),
        new NextAction("morogrim prepull position", 110.0f), nullptr);
}
void MorogrimPrepullStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new MorogrimPrepullMultiplier(ai));
}
bool MorogrimPrepullPositionAction::isUseful() { return MorogrimNeedsPrepullPosition(ai); }
bool MorogrimPrepullPositionAction::Execute(Event&) { return MorogrimPrepullPosition(ai); }
bool MorogrimPrepullAttackAction::isUseful()
{
    Player* bossTank = nullptr;
    Unit* target = MorogrimPrepullAttackTarget(ai, &bossTank);
    MorogrimPolicy::PullStep const step = target ? MorogrimPullStep(ai, target, bossTank) : MorogrimPolicy::PullStep::Wait;
    return target && !bot->IsInCombat() && step != MorogrimPolicy::PullStep::Wait && step != MorogrimPolicy::PullStep::Walk;
}
bool MorogrimPrepullAttackAction::Execute(Event&)
{
    Player* bossTank = nullptr;
    Unit* target = MorogrimPrepullAttackTarget(ai, &bossTank);
    if (!target) return false;
    MorogrimPolicy::PullStep const step = MorogrimPullStep(ai, target, bossTank);
    std::string const distance = "distance=" + std::to_string(bot->GetDistance(target));
    if (step == MorogrimPolicy::PullStep::Misdirect)
    {
        bool const cast = ai->CastSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION, bossTank);
        GroupBotTrace::LogCcGate(ai, "morogrim_prepull", std::string(cast ? "result=misdirection;" : "result=misdirection_failed;") + distance);
        if (cast) SetDuration(sPlayerbotAIConfig.reactDelay);
        return cast;
    }
    if (step != MorogrimPolicy::PullStep::Shoot) return false;
    if (!bot->HasInArc(target)) bot->SetFacingToObject(target);
    bool shot = false;
    if (bot->getClass() == CLASS_HUNTER)
    {
        shot = ai->CastSpell("arcane shot", target);
        if (!shot && !bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL)) shot = ai->CastSpell("auto shot", target);
    }
    else
    {
        shot = ai->CastSpell("faerie fire (feral)", target);
        if (!shot) shot = ai->CastSpell("faerie fire", target);
    }
    SetDuration(sPlayerbotAIConfig.reactDelay);
    GroupBotTrace::LogCcGate(ai, "morogrim_prepull", std::string(shot ? "result=pulled;" : "result=pull_failed;") + distance +
        ";misdirection=" + (bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) ? "1" : "0"));
    return shot;
}

bool MorogrimChangeStrategyAction::Execute(Event& event)
{
    // 2026-11-30: the fight has started; drop this bot's pre-pull staging.
    if (enable)
    {
        context->GetValue<MorogrimPrepull>("morogrim prepull")->Reset();
        if (ai->HasStrategy("morogrim prepull", BotState::BOT_STATE_NON_COMBAT))
            ai->ChangeStrategy("-morogrim prepull", BotState::BOT_STATE_NON_COMBAT);
    }
    if (!enable)
    {
        context->GetValue<MorogrimState>("morogrim state")->Reset();
        context->GetValue<Unit*>("tank target")->Reset();
        context->GetValue<Unit*>("dps target")->Reset();
        BossCombatStay::Restore(ai, "morogrim");
        return ChangeAllStrategyAction::Execute(event);
    }
    bool const changed = ChangeAllStrategyAction::Execute(event);
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    BossCombatStay::Suspend(ai, "morogrim", fight.boss); // 2026-11-28: pre-pull `stay`
    auto name = [](Player* tank) -> std::string { return tank ? tank->GetName() : "none"; };
    GroupBotTrace::LogReason(ai, "morogrim", "strategy_enabled", fight.boss,
        "main=" + name(fight.mainTank) + ";north=" + name(fight.addTanks[0]) + ";south=" + name(fight.addTanks[1]));
    return changed;
}

bool MorogrimCoordinateAction::isUseful()
{
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    if (!fight.boss) return false;
    auto const state = context->GetValue<MorogrimState>("morogrim state")->Get();
    bool const noRoute = state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, WorldTimer::getMSTime()) < 500;
    if (MorogrimNeedsEscape(ai, fight) && !noRoute) return false;
    if (fight.rounderReturning && !noRoute) return false;
    if (MorogrimInterceptSwipe(ai, fight)) return true;
    bool applyRedirect;
    if (MorogrimRedirecting(bot, fight))
        return MorogrimWaveRedirectDone(state) ||
            (!state.waveShotAt && MorogrimMisdirectionShot(ai, fight, applyRedirect));
    if (MorogrimMisdirectionShot(ai, fight, applyRedirect)) return true;
    std::string spell;
    if (GetMorogrimTaunt(ai, fight, spell)) return true;
    Player* blessTarget = nullptr;
    if (MorogrimBlessOpener(ai, fight, blessTarget)) return true;
    if (MorogrimWisdomDue(ai, fight)) return true;
    Unit* desired = GetMorogrimTarget(ai, fight);
    Unit* victim = bot->GetVictim();
    Unit* petVictim = bot->GetPet() ? bot->GetPet()->GetVictim() : nullptr;
    if (!desired)
    {
        if (victim || petVictim) return true;
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL, CURRENT_MELEE_SPELL})
            if (Spell* cast = bot->GetCurrentSpell(type))
                if (!IsPositiveSpell(cast->m_spellInfo, bot, cast->m_targets.getUnitTarget())) return true;
        return false;
    }
    return (victim != desired || AI_VALUE(Unit*, "current target") != desired || (petVictim && petVictim != desired));
}

bool MorogrimCoordinateAction::Execute(Event& event)
{
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    // 2026-12-03: a boss tank still walking (a drag spline) when Tidal Wave starts stops in place,
    // so Morogrim does not turn after it mid-cast. Not a "return true": the rotation keeps going.
    if (fight.boss && MorogrimTidalWaveFreeze(bot, fight) && sServerFacade.isMoving(bot) && !MorogrimNeedsEscape(ai, fight))
    {
        ai->StopMoving();
        GroupBotTrace::LogReason(ai, "morogrim", "tidal_wave_stop", fight.boss);
    }
    if (Unit* target = MorogrimInterceptSwipe(ai, fight))
        if (ai->CastSpell("swipe (bear)", target))
        {
            GroupBotTrace::LogReason(ai, "morogrim", "intercept_swipe", target);
            return true;
        }
    auto* value = context->GetValue<MorogrimState>("morogrim state");
    auto state = value->Get();
    bool const redirecting = MorogrimRedirecting(bot, fight);
    if (redirecting && (state.waveShotAt || MorogrimWaveRedirectDone(state)))
    {
        if (!MorogrimWaveRedirectDone(state)) return false;
        bot->RemoveAurasDueToSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION);
        state.waveRedirectAt = 0;
        state.waveShotAt = 0;
        value->Set(state);
        return true;
    }
    bool applyRedirect;
    if (Unit* target = MorogrimMisdirectionShot(ai, fight, applyRedirect))
    {
        if (applyRedirect)
        {
            Karazhan::StopAttumenDamage(ai, true);
            if (ai->CastSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION, fight.collector))
            {
                state.waveRedirectAt = WorldTimer::getMSTime();
                state.waveShotAt = 0;
                value->Set(state);
                GroupBotTrace::LogReason(ai, "morogrim", "south_misdirection", target);
                return true;
            }
        }
        else if (ai->CastSpell("arcane shot", target))
        {
            state.waveShotAt = WorldTimer::getMSTime();
            value->Set(state);
            GroupBotTrace::LogReason(ai, "morogrim", "south_redirect_shot", target);
            return true;
        }
    }
    if (redirecting) return false;
    std::string spell;
    if (Unit* target = GetMorogrimTaunt(ai, fight, spell))
    {
        bool const cast = ai->CastSpell(spell, target);
        GroupBotTrace::LogReason(ai, "morogrim", cast ? "rescue_taunt" : "rescue_taunt_failed", target, "spell=" + spell);
        if (cast) return true;
    }
    Player* blessTarget = nullptr;
    if (uint32 const bless = MorogrimBlessOpener(ai, fight, blessTarget); bless && blessTarget && ai->CastSpell(bless, blessTarget))
    {
        ++state.blessOpenerCasts;
        value->Set(state);
        RecordMorogrimBlessOpener(fight.boss, bot);
        GroupBotTrace::LogReason(ai, "morogrim", "bless_opener", blessTarget,
            "spell=" + std::to_string(bless) + ";cast=" + std::to_string(state.blessOpenerCasts));
        return true;
    }
    if (uint32 const wisdom = MorogrimWisdomDue(ai, fight); wisdom && ai->CastSpell(wisdom, bot))
        return true;
    Unit* desired = GetMorogrimTarget(ai, fight);
    if (!desired || bot->GetVictim() != desired || AI_VALUE(Unit*, "current target") != desired ||
        (bot->GetPet() && bot->GetPet()->GetVictim() && bot->GetPet()->GetVictim() != desired))
        Karazhan::StopAttumenDamage(ai, true);
    if (!desired)
    {
        GroupBotTrace::LogReason(ai, "morogrim", "hold_damage", fight.boss);
        return true;
    }
    bool const result = Attack(event.getOwner() ? event.getOwner() : GetMaster(), desired);
    if (result)
        GroupBotTrace::LogReason(ai, "morogrim", desired == fight.boss ? "boss_focus" : "murloc_focus", desired,
            std::string("wave_loose=") + (fight.waveLoose ? "1" : "0"));
    return result;
}

bool MorogrimPositionAction::isUseful()
{
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    if (!fight.boss || emergency != MorogrimNeedsEscape(ai, fight) || !MorogrimNeedsPosition(ai, fight)) return false;
    auto const state = context->GetValue<MorogrimState>("morogrim state")->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, now) < (emergency ? 500u : 1500u)) return false;
    if (!emergency && fight.rounderReturning && fight.collector &&
        std::hypot(state.moveX - fight.collector->GetPositionX(), state.moveY - fight.collector->GetPositionY()) >
            MorogrimPolicy::ROUNDER_BRING)
        return true;
    if (!emergency && state.lastMove && sServerFacade.isMoving(bot) &&
        WorldTimer::getMSTimeDiff(state.lastMove, now) < 10000 &&
        std::hypot(bot->GetPositionX() - state.moveX, bot->GetPositionY() - state.moveY) > 2.0f) return false;
    return !state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, now) >= (emergency ? 900u : 1500u);
}

bool MorogrimPositionAction::Execute(Event&)
{
    MorogrimEncounter const fight = GetMorogrimEncounter(ai);
    if (!fight.boss) return false;
    auto* value = context->GetValue<MorogrimState>("morogrim state");
    MorogrimState state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    std::vector<G3D::Vector3> route;
    Player* const kiteTank = emergency ? nullptr : MorogrimKiteTank(ai, fight); // 2026-11-30
    bool const graveSpace = !emergency && MorogrimNeedsGraveSpace(ai, fight); // 2026-11-30 (second pass)
    // 2026-11-30 (11:20): layout reason (boss_drag, murloc_tank_spot, round_up, rounder_idle, ranged_stack, healer_stack).
    float layoutX = 0.0f, layoutY = 0.0f, layoutRadius = 0.0f;
    char const* layoutWhy = nullptr;
    if (!emergency && !graveSpace && !kiteTank)
        MorogrimLayoutSpot(ai, fight, layoutX, layoutY, layoutRadius, layoutWhy);
    if (!FindMorogrimPath(ai, fight, route))
    {
        state.lastNoPath = now;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "morogrim", emergency ? "globule_no_route" : graveSpace ? "grave_no_route" :
            kiteTank ? "kite_no_route" : "position_no_route",
            fight.boss, layoutWhy ? std::string("plan=") + layoutWhy + ";x=" + std::to_string(layoutX) +
                ";y=" + std::to_string(layoutY) : std::string());
        return false;
    }
    if (emergency)
    {
        ai->InterruptSpell(false);
        Karazhan::StopAttumenDamage(ai, true);
    }
    auto const destination = route.back();
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    bot->GetMotionMaster()->MovePath(route, FORCED_MOVEMENT_RUN, false, false);
    bool const moved = sServerFacade.isMoving(bot);
    state.lastMove = moved ? now : state.lastMove;
    state.lastNoPath = moved ? 0 : now;
    state.moveX = destination.x;
    state.moveY = destination.y;
    value->Set(state);
    // Before (2026-11-14): moved ? (emergency ? "globule_escape" : fight.retreat ? "retreat_position" : "tidal_position")
    GroupBotTrace::LogReason(ai, "morogrim",
        moved ? (emergency ? "globule_escape" : graveSpace ? "grave_splash" : kiteTank ? "kite_to_tank" :
            (fight.tankHealer || fight.tankBackup) ? "tank_heal_range" : fight.gravePatient ? "grave_heal_range" :
            layoutWhy ? layoutWhy : fight.retreat ? "retreat_position" : "tidal_position") :
            "position_move_failed",
        fight.boss, "x=" + std::to_string(destination.x) + ";y=" + std::to_string(destination.y) +
            (kiteTank ? ";tank=" + std::string(kiteTank->GetName()) : std::string()));
    return moved;
}

namespace
{
    class KarathressControlMultiplier : public Multiplier
    {
    public:
        KarathressControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "karathress control") {}
        float GetValue(Action* action) override
        {
            if (!action) return 1.0f;
            auto const& name = action->getName();
            if (name.find("karathress") != std::string::npos) return 1.0f;
            auto const fight = GetKarathressEncounter(ai);
            if (!fight.active) return 1.0f;
            Player* bot = ai->GetBot();
            auto const state = ai->GetAiObjectContext()->GetValue<KarathressState>("karathress state")->Get();
            bool const moving = KarathressMoving(bot, state);
            bool const noRoute = state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, WorldTimer::getMSTime()) < 1200;
            if (name == "follow" || name == "select new target" || name == "tank assist" || name == "dps assist" ||
                name == "use bandage" || dynamic_cast<AttackAction*>(action)) return 0.0f;
            if (KarathressDutyHoldsPosition(ai, fight) &&
                (name == "reach spell" || name == "reach melee" || name == "flee")) return 0.0f;
            if ((bot == fight.healer || bot == fight.bossHealer) && name == "flee") return 0.0f;
            if ((moving || (KarathressUrgent(bot, fight) && !noRoute)) &&
                (dynamic_cast<MovementAction*>(action) || IsChargeSpell(name))) return 0.0f;
            if (KarathressHoldingTank(bot, fight) &&
                (name == "flee" || name == "set behind" || name == "move out of enemy contact" ||
                    name == "divine shield" || name == "divine protection" ||
                    name == "cleanse" || name.find("cleanse ") == 0 || name == "blessing of freedom" ||
                    name == "battle rez blessing" || name == "raid greater blessing on party" ||
                    name == "flash of light on party" || name == "holy light on party" || name == "mana tap" ||
                    ((!noRoute && KarathressNeedsPosition(ai, fight)) && (name == "reach melee" || IsChargeSpell(name)))))
                return 0.0f;
            if (name == "melee") return KarathressAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (IsDamageTotem(name) || IsCasterDamageAoeAction(action) || name == "sweeping strikes" ||
                name == "blade flurry" || name == "cleave") return 0.0f;
            if (dynamic_cast<CastSpellAction*>(action))
            {
                std::string spellName = name;
                size_t const suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(
                    ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get());
                if (!KarathressAllowsSpell(ai, spell, action->GetTarget())) return 0.0f;
            }
            return 1.0f;
        }
    };
}

void KarathressFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
    InitReactionTriggers(triggers);
    triggers.push_back(new TriggerNode("karathress coordinate", NextAction::array(0,
        new NextAction("karathress coordinate", 108.0f), new NextAction("karathress position", 95.0f), nullptr)));
}
void KarathressFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end karathress fight",
        NextAction::array(0, new NextAction("disable karathress fight strategy", 110.0f), nullptr)));
}
void KarathressFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("karathress interrupt", NextAction::array(0, new NextAction("karathress interrupt", 125.0f), nullptr)));
    triggers.push_back(new TriggerNode("karathress escape", NextAction::array(0, new NextAction("karathress escape", 120.0f), nullptr)));
}
void KarathressFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void KarathressFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new KarathressControlMultiplier(ai));
}
void KarathressFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

bool KarathressTrigger::IsActive()
{
    auto const fight = GetKarathressEncounter(ai);
    switch (kind)
    {
        case Start: return fight.active && !ai->HasStrategy("karathress", BotState::BOT_STATE_COMBAT);
        case End: return !fight.active;
        case Coordinate: return fight.active;
        case Interrupt: return fight.active && !GetCaribdisInterrupt(ai, fight).empty();
        case Escape: return fight.active && KarathressUrgent(ai->GetBot(), fight);
    }
    return false;
}

bool KarathressChangeAction::Execute(Event& event)
{
    if (!enabled)
    {
        context->GetValue<KarathressState>("karathress state")->Reset();
        context->GetValue<Unit*>("tank target")->Reset();
        context->GetValue<Unit*>("dps target")->Reset();
        BossCombatStay::Restore(ai, "karathress");
        return ChangeAllStrategyAction::Execute(event);
    }
    auto const fight = GetKarathressEncounter(ai);
    BossCombatStay::Suspend(ai, "karathress", fight.council[KARATHRESS]); // 2026-11-28: pre-pull `stay`
    auto name = [](Player* player) -> std::string { return player ? player->GetName() : "none"; };
    GroupBotTrace::LogReason(ai, "karathress", "strategy_enabled", fight.council[KARATHRESS],
        "boss_tank=" + name(fight.tanks[KARATHRESS]) + ";tidalvess_tank=" + name(fight.tanks[TIDALVESS]) +
        ";sharkkis_tank=" + name(fight.tanks[SHARKKIS]) + ";caribdis_tank=" + name(fight.tanks[CARIBDIS]) +
        ";boss_healer=" + name(fight.bossHealer) + ";caribdis_healer=" + name(fight.healer) +
        ";caribdis_ranged_backup=" + name(fight.interruptBackup) +
        ";caribdis_ranged_backup2=" + name(fight.interruptBackup2) +
        ";caribdis_tongues=" + name(fight.tonguesWarlock));
    return ChangeAllStrategyAction::Execute(event);
}

bool KarathressCoordinateAction::isUseful()
{
    auto const fight = GetKarathressEncounter(ai);
    if (!fight.active) return false;
    auto const state = context->GetValue<KarathressState>("karathress state")->Get();
    bool const noRoute = state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, WorldTimer::getMSTime()) < 1200;
    if (KarathressMoving(bot, state) || (!noRoute && KarathressUrgent(bot, fight))) return false;
    if (GetCaribdisTonguesTarget(ai, fight)) return true;
    std::string taunt;
    if (GetKarathressTaunt(ai, fight, taunt)) return true;
    Unit* target = GetKarathressTarget(ai, fight);
    Unit* current = AI_VALUE(Unit*, "current target");
    Unit* petVictim = bot->GetPet() ? bot->GetPet()->GetVictim() : nullptr;
    if (!target) return bot->GetVictim() || petVictim || current;
    if (target != current) return true;
    // Ranged rotations can cast with a selected target and no melee victim.
    return !bot->IsNonMeleeSpellCasted(false, false, true) &&
        ((!ai->IsRanged(bot) && !bot->HasStealthAura() && bot->GetVictim() != target) ||
            (petVictim && petVictim != target));
}

bool KarathressCoordinateAction::Execute(Event& event)
{
    auto const fight = GetKarathressEncounter(ai);
    if (!fight.active) return false;
    if (Unit* target = GetCaribdisTonguesTarget(ai, fight))
    {
        bool const cast = ai->CastSpell("curse of tongues", target);
        GroupBotTrace::LogReason(ai, "karathress", cast ? "caribdis_tongues_cast" : "caribdis_tongues_failed", target);
        return cast;
    }
    std::string taunt;
    if (Unit* target = GetKarathressTaunt(ai, fight, taunt))
        if (ai->CastSpell(taunt, target))
        {
            GroupBotTrace::LogReason(ai, "karathress", "rescue_taunt", target, "spell=" + taunt);
            return true;
        }
    Unit* target = GetKarathressTarget(ai, fight);
    if (!target || target != AI_VALUE(Unit*, "current target")) Karazhan::StopAttumenDamage(ai, true);
    SetDuration(sPlayerbotAIConfig.reactDelay);
    if (!target) return true;
    bool const success = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    if (success)
    {
        RememberKarathressSpitfireTarget(ai, fight, target);
        GroupBotTrace::LogReason(ai, "karathress", target->GetEntry() == 22091 ? "spitfire_focus" : "council_focus", target);
    }
    return success;
}

bool KarathressMoveAction::isUseful()
{
    auto const fight = GetKarathressEncounter(ai);
    if (!fight.active || urgent != KarathressUrgent(bot, fight) || !KarathressNeedsPosition(ai, fight)) return false;
    auto const state = context->GetValue<KarathressState>("karathress state")->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, now) < 1200) return false;
    if (KarathressMoving(bot, state)) return urgent && !state.lastMoveUrgent;
    if (!urgent && bot->IsNonMeleeSpellCasted(false, false, true)) return false;
    bool const rejoin = !urgent && state.lastMoveUrgent && GetKarathressSpitfirePriority(ai, fight);
    return !state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, now) >=
        KarathressSpitfirePolicy::MoveRetryMs(urgent, rejoin);
}

bool KarathressMoveAction::Execute(Event&)
{
    auto const fight = GetKarathressEncounter(ai);
    if (!fight.active || !KarathressNeedsPosition(ai, fight)) return false;
    auto* value = context->GetValue<KarathressState>("karathress state");
    uint32 const now = WorldTimer::getMSTime();
    std::vector<G3D::Vector3> route;
    Unit* approachTarget = nullptr;
    if (!FindKarathressPath(ai, fight, route, approachTarget))
    {
        auto state = value->Get();
        state.lastNoPath = now;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "karathress", "position_no_route", approachTarget);
        return false;
    }
    if (urgent)
    {
        if (!ai->IsRanged(bot))
            RememberKarathressSpitfireTarget(ai, fight, GetKarathressTarget(ai, fight));
        ai->InterruptSpell(false);
        Karazhan::StopAttumenDamage(ai, true);
    }
    bool const rejoin = !urgent && approachTarget && approachTarget == GetKarathressSpitfirePriority(ai, fight);
    auto const destination = route.back();
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    bot->GetMotionMaster()->MovePath(route, FORCED_MOVEMENT_RUN, false, false);
    if (bot->IsStopped())
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), destination.x, destination.y, destination.z, FORCED_MOVEMENT_RUN, true);
    bool const moved = sServerFacade.isMoving(bot);
    auto state = value->Get();
    if (moved)
    {
        state.lastMove = now;
        state.lastMoveUrgent = urgent;
        SetDuration(sPlayerbotAIConfig.reactDelay);
    }
    state.lastNoPath = moved ? 0 : now;
    value->Set(state);
    if (moved)
        GroupBotTrace::LogReason(ai, "karathress", urgent ? "hazard_escape" :
            rejoin ? "spitfire_rejoin" : approachTarget ? "dps_approach" : "station_position", approachTarget,
            "x=" + std::to_string(destination.x) + ";y=" + std::to_string(destination.y));
    return moved;
}

bool CaribdisInterruptAction::Execute(Event&)
{
    auto const fight = GetKarathressEncounter(ai);
    if (!fight.active) return false;
    std::string const spell = GetCaribdisInterrupt(ai, fight);
    if (spell.empty()) return false;
    ai->InterruptSpell(false);
    if (bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL)) bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
    Unit* caribdis = fight.council[CARIBDIS];
    bool const cast = ai->CastSpell(spell, caribdis);
    Spell* remaining = caribdis->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    bool const interrupted = cast && (!remaining || remaining->m_spellInfo->Id != 38330 ||
        remaining->getState() > SPELL_STATE_DELAYED);
    char const* role = bot == fight.tanks[CARIBDIS] ? "tank" : spell == "kick" ? "melee_backup" :
        bot == fight.interruptBackup2 ? "ranged_backup2" : "ranged_backup";
    GroupBotTrace::LogReason(ai, "karathress", interrupted ? "healing_wave_interrupt" :
        cast ? "healing_wave_interrupt_cast" : "healing_wave_interrupt_failed", caribdis,
        "spell=" + spell + ";interrupt_role=" + role);
    return cast;
}

namespace VP = ai::VashjPolicy;

namespace
{
    // The relay owns its crew, a carrier and the 5 s generator cast; hazards own
    // movement while a bot is escaping; the coordinate action owns targets; nothing
    // walks into a Strider's Panic; Bloodlust / Heroism wait for phase 3.
    class VashjControlMultiplier : public Multiplier
    {
    public:
        VashjControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "vashj control") {}
        float GetValue(Action* action) override
        {
            if (!action) return 1.0f;
            auto const& name = action->getName();
            if (name.find("vashj") != std::string::npos) return 1.0f;
            auto const fight = GetVashjEncounter(ai);
            if (!fight.active) return 1.0f;
            Player* bot = ai->GetBot();
            if (VashjCoreBusy(ai)) return 0.0f;
            // Bandaging locks the whole AI for 8 s with no trace: Static Charge, spore
            // clouds, Striders and the core relay all need the bot free to act.
            if (name == "use bandage") return 0.0f;
            // 2026-12-04 (11:41 pull): Shothiwzo executed `jump` toward Coilfang Strider at 28.75 yd,
            // landing 12.87 yd away inside its melee reach and dying in 1 s.
            if (name == "jump" || name.rfind("jump::", 0) == 0) return 0.0f;
            VashjCoreDuty const duty = GetVashjCoreDuty(ai, fight);
            auto const state = ai->GetAiObjectContext()->GetValue<VashjState>("vashj state")->Get();
            uint32 const now = WorldTimer::getMSTime();
            // Loot, throw or start Opening before anything else takes the tick. After a
            // failed attempt the bot heals / fights from where it stands until the retry.
            bool const coreStep = duty.step == VashjCoreStep::Use || duty.step == VashjCoreStep::Throw || duty.step == VashjCoreStep::Loot;
            if (coreStep && !(state.lastCoreFail && WorldTimer::getMSTimeDiff(state.lastCoreFail, now) < VP::CORE_RETRY_MS)) return 0.0f;
            bool const mover = dynamic_cast<MovementAction*>(action) || IsChargeSpell(name);
            bool const carrier = coreStep || duty.step == VashjCoreStep::Hold || duty.step == VashjCoreStep::Drop;
            if (mover && (carrier || duty.index >= 0)) return 0.0f;
            bool const moving = state.lastMove && sServerFacade.isMoving(bot) && WorldTimer::getMSTimeDiff(state.lastMove, now) < 9000;
            bool const noRoute = state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, now) < 1200;
            if (name == "follow" || name == "select new target" || name == "tank assist" || name == "dps assist" ||
                dynamic_cast<AttackAction*>(action)) return 0.0f;
            bool const urgent = VashjUrgent(ai, fight);
            if ((moving || (urgent && !noRoute)) && mover) return 0.0f;
            // 2026-12-04 (08:26 pull): no generic move (reach spell / melee, follow, flee...) while
            // charged; "vashj escape" (exempt above) alone moves a carrier (VashjPolicy::ChargedHold).
            if (mover && VP::ChargedHold(bot->HasAura(VP::SPELL_STATIC_CHARGE), fight.boss->GetVictim() == bot)) return 0.0f;
            if (name == "bloodlust" || name == "heroism") return fight.phase == VP::Phase::Three ? 1.0f : 0.0f;
            if (VashjHoldingTank(bot, fight) &&
                (name == "flee" || name == "set behind" || name == "move out of enemy contact" ||
                    name == "divine shield" || name == "divine protection")) return 0.0f;
            // 2026-12-03: casters ran from Enchanted Elementals walking past them (they attack
            // nobody), off the rim and their spots. Flee only from something that hunts the
            // bot; Strider Panic, Static Charge and spores belong to "vashj escape".
            if ((name == "flee" || name == "flee with pet") && !VashjHunted(bot, fight)) return 0.0f;
            if (mover)
                if (Unit* target = action->GetTarget())
                    if (target->GetEntry() == VP::NPC_STRIDER && (name == "reach melee" || name == "move into melee" || IsChargeSpell(name) ||
                        (name == "reach spell" && bot->GetDistance(target) <= VP::STRIDER_REACH_SPELL_MIN)))
                        return 0.0f;
            if (name == "melee") return VashjAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            // 2026-12-04 (07:55 pull): the chased kiter stood for Multi-Shot / Steady Shot and the
            // Strider (melee reach 14.5 yd running) caught him. While a Strider chases the bot, a
            // spell starts only if the cast ends before it arrives (VashjPolicy::StriderChaseCastSafe);
            // while escaping, no spell with a cast or channel stops the run.
            Unit* chaser = nullptr;
            float chaserDistance = 1000.0f;
            for (Unit* strider : fight.striders)
            {
                if (strider->GetVictim() != bot) continue;
                float const d = std::hypot(std::hypot(strider->GetPositionX() - bot->GetPositionX(),
                    strider->GetPositionY() - bot->GetPositionY()), strider->GetPositionZ() - bot->GetPositionZ());
                if (d < chaserDistance) { chaser = strider; chaserDistance = d; }
            }
            if (chaser && (name == "auto shot" || name == "wait for auto shot" || name == "shoot") &&
                !VP::StriderChaseCastSafe(chaserDistance, name == "shoot" ? 1500u : 500u)) return 0.0f;
            if (CastSpellAction* castAction = dynamic_cast<CastSpellAction*>(action))
            {
                // Before 2026-12-04 the spell came from the "spell id" value only.
                // std::string spellName = name;
                // size_t const suffix = spellName.find(" on party");
                // if (suffix != std::string::npos) spellName.erase(suffix);
                // SpellEntry const* spell = sServerFacade.LookupSpellInfo(
                //     ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get());
                uint32 spellId = castAction->GetSpellID();
                if (!spellId)
                {
                    std::string spellName = name;
                    for (char const* suffix : { " on party", " on attacker", " on snare target", " on target" })
                    {
                        size_t const pos = spellName.find(suffix);
                        if (pos != std::string::npos) { spellName.erase(pos); break; }
                    }
                    spellId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get();
                }
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(spellId);
                if (!VashjAllowsSpell(ai, spell, action->GetTarget())) return 0.0f;
                if (spell)
                {
                    uint32 const castMs = IsChanneledSpell(spell) ? 3000u : GetSpellCastTime(spell, bot);
                    if (urgent && !noRoute && castMs > 0) return 0.0f;
                    if (chaser && !VP::StriderChaseCastSafe(chaserDistance, castMs)) return 0.0f;
                }
            }
            return 1.0f;
        }
    };

    bool VashjDispatch(Player* bot, std::vector<G3D::Vector3>& route)
    {
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        bot->GetMotionMaster()->MovePath(route, FORCED_MOVEMENT_RUN, false, false);
        return sServerFacade.isMoving(bot);
    }

    char const* VashjPhaseName(VP::Phase phase)
    {
        return phase == VP::Phase::One ? "1" : phase == VP::Phase::Two ? "2" : "3";
    }
}

void VashjFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
    InitReactionTriggers(triggers);
    triggers.push_back(new TriggerNode("vashj core", NextAction::array(0, new NextAction("vashj core", 112.0f), nullptr)));
    triggers.push_back(new TriggerNode("vashj coordinate", NextAction::array(0,
        new NextAction("vashj coordinate", 108.0f), new NextAction("vashj position", 95.0f), nullptr)));
    // Before: class actions could only slow their current target, after coordinate switched.
    // Run the explicit-target slow through coordinate, ahead of ordinary DPS.
    triggers.push_back(new TriggerNode("vashj strider slow", NextAction::array(0,
        new NextAction("vashj coordinate", 110.0f), nullptr)));
    triggers.push_back(new TriggerNode("vashj burn", NextAction::array(0,
        new NextAction("bloodlust", 75.0f), new NextAction("heroism", 75.0f), nullptr)));
}
void VashjFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end vashj fight",
        NextAction::array(0, new NextAction("disable vashj fight strategy", 110.0f), nullptr)));
}
void VashjFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("vashj escape", NextAction::array(0, new NextAction("vashj escape", 120.0f), nullptr)));
}
void VashjFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void VashjFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new VashjControlMultiplier(ai));
}
void VashjFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

bool VashjTrigger::IsActive()
{
    auto const fight = GetVashjEncounter(ai);
    Player* bot = ai->GetBot();
    switch (kind)
    {
        case Start: return fight.active && !ai->HasStrategy("vashj", BotState::BOT_STATE_COMBAT);
        case End: return !fight.active;
        case Coordinate:
        {
            if (!fight.active) return false;
            auto* value = ai->GetAiObjectContext()->GetValue<VashjState>("vashj state");
            VashjState state = value->Get();
            if (state.loggedPhase != int(fight.phase) + 1)
            {
                state.loggedPhase = int(fight.phase) + 1;
                value->Set(state);
                GroupBotTrace::LogReason(ai, "vashj", "phase", fight.boss, std::string("phase=") + VashjPhaseName(fight.phase) +
                    ";generators=" + std::to_string(fight.generators.size()));
            }
            return true;
        }
        case Core: return fight.active && GetVashjCoreDuty(ai, fight).step != VashjCoreStep::None;
        case Escape: return fight.active && VashjUrgent(ai, fight);
        case Slow: return fight.active && (GetVashjSlowTarget(ai, fight) != nullptr || GetVashjStriderGrab(ai, fight) != nullptr ||
            GetVashjStriderCc(ai, fight) != nullptr);
        case Burn:
            return fight.active && fight.phase == VP::Phase::Three && bot->getClass() == CLASS_SHAMAN &&
                !ai->HasAura("bloodlust", bot) && !ai->HasAura("heroism", bot);
    }
    return false;
}

bool VashjChangeAction::Execute(Event& event)
{
    if (!enabled)
    {
        context->GetValue<VashjState>("vashj state")->Reset();
        context->GetValue<Unit*>("tank target")->Reset();
        context->GetValue<Unit*>("dps target")->Reset();
        BossCombatStay::Restore(ai, "vashj");
        return ChangeAllStrategyAction::Execute(event);
    }
    auto const fight = GetVashjEncounter(ai);
    BossCombatStay::Suspend(ai, "vashj", fight.boss); // 2026-11-28: pre-pull `stay`
    if (fight.active)
    {
        std::string elites;
        for (Player* tank : fight.eliteTanks) elites += (elites.empty() ? "" : ",") + std::string(tank->GetName());
        char const* role = "melee";
        switch (VashjRole(ai, fight, bot))
        {
            case VP::Role::MainTank: role = "main_tank"; break;
            case VP::Role::EliteTank: role = "elite_tank"; break;
            case VP::Role::Ranged: role = "ranged"; break;
            case VP::Role::Healer: role = "healer"; break;
            default: break;
        }
        GroupBotTrace::LogReason(ai, "vashj", "strategy_enabled", fight.boss,
            std::string("main_tank=") + (fight.mainTank ? fight.mainTank->GetName() : "none") +
            ";elite_tanks=" + (elites.empty() ? "none" : elites) + ";role=" + role + ";phase=" + VashjPhaseName(fight.phase));
    }
    return ChangeAllStrategyAction::Execute(event);
}

bool VashjCoordinateAction::isUseful()
{
    auto const fight = GetVashjEncounter(ai);
    if (!fight.active || VashjCoreBusy(ai)) return false;
    std::string taunt;
    // 2026-12-04: Grounding Totem for Shock Blast (VashjGroundingDue).
    if (VashjGroundingDue(ai, fight) || GetVashjTaunt(ai, fight, taunt) || GetVashjStriderGrab(ai, fight) || GetVashjSlowTarget(ai, fight) ||
        GetVashjStriderCc(ai, fight) || GetVashjEliteTag(ai, fight)) return true;
    auto const state = context->GetValue<VashjState>("vashj state")->Get();
    bool const flying = VashjMoving(ai) && (state.moveFlight || VashjUrgent(ai, fight));
    Unit* target = GetVashjTarget(ai, fight);
    if (flying)
        return target && target != AI_VALUE(Unit*, "current target");
    if (target && target == AI_VALUE(Unit*, "current target") &&
        VashjRole(ai, fight, bot) == VP::Role::Ranged && VashjMoving(ai))
        return false;
    Unit* petVictim = bot->GetPet() ? bot->GetPet()->GetVictim() : nullptr;
    VP::Role const role = VashjRole(ai, fight, bot);
    if (target && (role == VP::Role::MainTank || role == VP::Role::EliteTank) &&
        std::hypot(bot->GetPositionX() - target->GetPositionX(), bot->GetPositionY() - target->GetPositionY()) > VP::ATTACK_SIGHT)
        return false;
    // A pet kept off a Strider (VashjPetAllowed) must not re-trigger the switch every tick.
    if (target) return target != AI_VALUE(Unit*, "current target") || target != bot->GetVictim() ||
        (petVictim && petVictim != target && VashjPetAllowed(ai, target));
    return bot->GetVictim() || petVictim || AI_VALUE(Unit*, "current target");
}

bool VashjCoordinateAction::Execute(Event& event)
{
    auto const fight = GetVashjEncounter(ai);
    if (!fight.active) return false;
    // 2026-12-04: Ikpi took seven Shock Blasts in the 08:26 phase 1 (the last to 24%). A shaman in
    // her victim's party keeps Grounding Totem down beside him; it is instant, so it goes first.
    if (VashjGroundingDue(ai, fight) && ai->CastSpell(VP::SPELL_GROUNDING_TOTEM, bot))
    {
        Unit* tank = fight.boss->GetVictim();
        GroupBotTrace::LogReason(ai, "vashj", "grounding_totem", tank,
            "distance=" + std::to_string(tank ? bot->GetDistance(tank) : -1.0f));
        return true;
    }
    std::string taunt;
    if (Unit* target = GetVashjTaunt(ai, fight, taunt))
        if (ai->CastSpell(taunt, target))
        {
            GroupBotTrace::LogReason(ai, "vashj", "rescue_taunt", target, "spell=" + taunt);
            return true;
        }
    // 2026-12-03: the hunter kiter takes a Strider back from whoever it chases (healers, by heal threat).
    if (Unit* strider = GetVashjStriderGrab(ai, fight))
    {
        std::string const victim = strider->GetVictim() ? strider->GetVictim()->GetName() : "none";
        if (ai->CastSpell("distracting shot", strider))
        {
            GroupBotTrace::LogReason(ai, "vashj", "strider_grab", strider,
                "spell=distracting shot;from=" + victim + ";distance=" + std::to_string(bot->GetDistance(strider)));
            return true;
        }
    }
    char const* slow = nullptr;
    uint32 exactSlow = 0;
    if (Unit* strider = GetVashjSlowTarget(ai, fight, &slow, &exactSlow))
        if (exactSlow ? ai->CastSpell(exactSlow, strider) : ai->CastSpell(slow, strider))
        {
            GroupBotTrace::LogReason(ai, "vashj", "strider_slow_cast", strider,
                "spell=" + std::string(slow) + ";distance=" + std::to_string(bot->GetDistance(strider)));
            return true;
        }
    char const* ccSpell = nullptr;
    uint32 ccExactId = 0;
    if (Unit* strider = GetVashjStriderCc(ai, fight, &ccSpell, &ccExactId))
    {
        bool cast = false;
        char const* reason = ccExactId == 33395u ? "strider_root_cast" : "strider_stun_cast";
        if (ccExactId == 33395u)
        {
            Pet* pet = bot->GetPet();
            cast = pet && pet->IsAlive() &&
                pet->CastSpell(strider->GetPositionX(), strider->GetPositionY(), strider->GetPositionZ(), 33395u, TRIGGERED_PET_CAST) == SPELL_CAST_OK;
        }
        else if (ccExactId == 31687u)
        {
            cast = ai->CastSpell(31687u, bot);
            reason = "strider_pet_summon";
        }
        else if (ccExactId)
            cast = ai->CastSpell(ccExactId, strider->GetPositionX(), strider->GetPositionY(), strider->GetPositionZ());
        if (cast)
        {
            GroupBotTrace::LogReason(ai, "vashj", reason, strider,
                "spell=" + std::string(ccSpell) + ";distance=" + std::to_string(bot->GetDistance(strider)));
            return true;
        }
    }
    char const* tag = nullptr;
    if (Unit* elite = GetVashjEliteTag(ai, fight, &tag))
        if (ai->CastSpell(tag, elite))
        {
            GroupBotTrace::LogReason(ai, "vashj", "elite_ranged_tag", elite,
                "spell=" + std::string(tag) + ";distance=" + std::to_string(bot->GetDistance(elite)));
            return true;
        }
    auto const state = context->GetValue<VashjState>("vashj state")->Get();
    bool const flying = VashjMoving(ai) && (state.moveFlight || VashjUrgent(ai, fight));
    Unit* target = GetVashjTarget(ai, fight);
    if (flying)
    {
        if (!target) return false;
        bot->SetSelectionGuid(target->GetObjectGuid());
        SET_AI_VALUE(Unit*, "current target", target);
        return true;
    }
    Karazhan::StopAttumenDamage(ai, true);
    if (!target)
    {
        if (!PlayerbotAI::IsHeal(bot))
            GroupBotTrace::LogReason(ai, "vashj", fight.phase == VP::Phase::Two ? "no_target" : "hold_boss_damage", fight.boss);
        return true;
    }
    bool const success = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    if (success)
    {
        char const* reason = "boss_focus";
        switch (target->GetEntry())
        {
            case VP::NPC_TAINTED: reason = "tainted_focus"; break;
            case VP::NPC_ENCHANTED: reason = "enchanted_focus"; break;
            case VP::NPC_ELITE: reason = "elite_focus"; break;
            case VP::NPC_STRIDER: reason = "strider_focus"; break;
            case VP::NPC_SPOREBAT: reason = "sporebat_focus"; break;
            default: break;
        }
        GroupBotTrace::LogReason(ai, "vashj", reason, target, std::string("phase=") + VashjPhaseName(fight.phase));
    }
    return success;
}

bool VashjMoveAction::isUseful()
{
    auto const fight = GetVashjEncounter(ai);
    if (!fight.active || urgent != VashjUrgent(ai, fight) || !VashjNeedsPosition(ai, fight)) return false;
    auto const state = context->GetValue<VashjState>("vashj state")->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, now) < 1200) return false;
    bool const kiting = !urgent && std::any_of(fight.striderDuties.begin(), fight.striderDuties.end(), [&](auto const& duty)
        { return (duty.primary == bot || duty.backup == bot) && duty.add->GetVictim() == bot && bot->GetDistance(duty.add) < 24.0f; });
    if (!urgent && !kiting && bot->IsNonMeleeSpellCasted(false, false, true)) return false;
    // 2026-12-04 (07:55 pull): an escape re-planned every 0.8 s stopped the bot each time
    // (VashjDispatch clears the motion first); the chased kiter crawled at 4 yd/s. A bot still
    // running to a leg end that is clear of every hazard keeps running.
    if ((urgent || kiting) && state.moveFlight && state.lastMove && WorldTimer::getMSTimeDiff(state.lastMove, now) < 9000 &&
        VP::KeepFlight(sServerFacade.isMoving(bot),
            std::hypot(bot->GetPositionX() - state.moveX, bot->GetPositionY() - state.moveY),
            VashjHazardClearance(ai, fight, state.moveX, state.moveY, bot->GetPositionZ()))) return false;
    return !state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, now) >= (urgent || kiting ? 800u : 2300u);
}

bool VashjMoveAction::Execute(Event&)
{
    auto const fight = GetVashjEncounter(ai);
    if (!fight.active || !VashjNeedsPosition(ai, fight)) return false;
    auto* value = context->GetValue<VashjState>("vashj state");
    uint32 const now = WorldTimer::getMSTime();
    std::vector<G3D::Vector3> route;
    char const* reason = "position";
    if (!FindVashjPath(ai, fight, route, reason) || route.size() < 2)
    {
        VashjState state = value->Get();
        state.lastNoPath = now;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "vashj", urgent ? "escape_no_route" : "position_no_route");
        return false;
    }
    if (urgent)
    {
        ai->InterruptSpell(false);
        Karazhan::StopAttumenDamage(ai, true);
    }
    if (!urgent && std::string_view(reason) == "strider_kite") ai->InterruptSpell(false);
    auto const destination = route.back();
    bool const moved = VashjDispatch(bot, route);
    VashjState state = value->Get();
    if (moved)
    {
        state.lastMove = now;
        state.moveX = destination.x;
        state.moveY = destination.y;
        state.moveFlight = urgent || std::string_view(reason).find("strider_") == 0;
    }
    state.lastNoPath = moved ? 0 : now;
    value->Set(state);
    if (moved)
        GroupBotTrace::LogReason(ai, "vashj", reason, nullptr,
            "x=" + std::to_string(destination.x) + ";y=" + std::to_string(destination.y) +
            (bot->HasAura(VP::SPELL_STATIC_CHARGE) ? ";static_charge=1" : ""));
    return moved;
}

bool VashjCoreAction::isUseful()
{
    auto const fight = GetVashjEncounter(ai);
    if (!fight.active || VashjCoreBusy(ai)) return false;
    VashjCoreDuty const duty = GetVashjCoreDuty(ai, fight);
    auto const state = context->GetValue<VashjState>("vashj state")->Get();
    uint32 const now = WorldTimer::getMSTime();
    switch (duty.step)
    {
        case VashjCoreStep::None: return false;
        case VashjCoreStep::Hold:
        {
            Player* next = duty.index >= 0 && size_t(duty.index) + 1 < fight.coreCrew.size() ? fight.coreCrew[duty.index + 1] : nullptr;
            uint32 const holdWaitMs = (!next || !next->IsAlive()) ? 800u : 4000u;
            return !state.lastCoreLog || WorldTimer::getMSTimeDiff(state.lastCoreLog, now) >= holdWaitMs;
        }
        case VashjCoreStep::Move:
            // Shoot a living Tainted Elemental in range/sight before walking off to relay spots.
            if (duty.index > 0 && VashjCrewShootsLiveTainted(ai, fight) &&
                fight.tainted && fight.tainted->GetHealthPercent() > 30.0f) return false;
            // A hazard on the spot comes first; the escape action runs instead.
            if (!ai->CanMove() || VashjUrgent(ai, fight)) return false;
            if (state.lastMove && sServerFacade.isMoving(bot) && WorldTimer::getMSTimeDiff(state.lastMove, now) < 9000 &&
                std::hypot(state.moveX - duty.spot.x, state.moveY - duty.spot.y) < 1.5f) return false;
            return !state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, now) >= 1200;
        case VashjCoreStep::Drop: return true;
        default:
            return !state.lastCoreFail || WorldTimer::getMSTimeDiff(state.lastCoreFail, now) >= VP::CORE_RETRY_MS;
    }
}

bool VashjCoreAction::Execute(Event&)
{
    auto const fight = GetVashjEncounter(ai);
    if (!fight.active) return false;
    VashjCoreDuty const duty = GetVashjCoreDuty(ai, fight);
    auto* value = context->GetValue<VashjState>("vashj state");
    uint32 const now = WorldTimer::getMSTime();
    Item* core = bot->GetItemByEntry(VP::ITEM_TAINTED_CORE);
    std::string const place = "index=" + std::to_string(duty.index) + ";generators=" + std::to_string(fight.generators.size());
    auto attempt = [&](bool ok)
    {
        VashjState state = value->Get();
        state.lastCoreFail = ok ? 0 : now;
        value->Set(state);
        return ok;
    };
    switch (duty.step)
    {
        case VashjCoreStep::Drop:
            bot->DestroyItemCount(VP::ITEM_TAINTED_CORE, 1, true);
            GroupBotTrace::LogReason(ai, "vashj", "core_destroyed_no_generator", fight.boss);
            return true;
        case VashjCoreStep::Use:
        {
            if (!core) return false;
            ai->InterruptSpell(false);
            bot->StopMoving();
            bot->SetFacingToObject(duty.generator);
            SpellCastTargets targets;
            targets.setGOTarget(duty.generator);
            bot->CastItemUseSpell(core, targets, 1, VP::CORE_USE_INDEX);
            bool const started = VashjCoreBusy(ai) || !bot->HasItemCount(VP::ITEM_TAINTED_CORE, 1);
            GroupBotTrace::LogReason(ai, "vashj", started ? "generator_opening" : "generator_open_failed", fight.boss,
                "generator=" + std::to_string(duty.generator->GetEntry()) + ";" + place);
            return attempt(started);
        }
        case VashjCoreStep::Throw:
        {
            if (!core) return false;
            ai->InterruptSpell(false);
            bot->SetFacingToObject(duty.receiver);
            std::string const details = std::string("to=") + duty.receiver->GetName() + ";distance=" +
                std::to_string(int(bot->GetDistance(duty.receiver))) + ";" + place;
            SpellCastTargets targets;
            targets.setUnitTarget(duty.receiver);
            bot->CastItemUseSpell(core, targets, 1, VP::CORE_THROW_INDEX);
            bool const thrown = !bot->HasItemCount(VP::ITEM_TAINTED_CORE, 1);
            if (thrown) VashjCoreThrown(ai);
            GroupBotTrace::LogReason(ai, "vashj", thrown ? "core_thrown" : "core_throw_failed", duty.receiver, details);
            return attempt(thrown);
        }
        case VashjCoreStep::Loot:
        {
            ai->InterruptSpell(false);
            bool const looted = VashjLootCore(ai, duty.corpse);
            GroupBotTrace::LogReason(ai, "vashj", looted ? "core_looted" : "core_loot_failed", duty.corpse, place);
            return attempt(looted);
        }
        case VashjCoreStep::Move:
        {
            std::vector<G3D::Vector3> route;
            VashjRouteTo(ai, duty.spot, route);
            bool const moved = VashjDispatch(bot, route);
            VashjState state = value->Get();
            if (moved)
            {
                state.lastMove = now;
                state.moveX = duty.spot.x;
                state.moveY = duty.spot.y;
                state.moveFlight = false;
            }
            value->Set(state);
            if (moved)
                GroupBotTrace::LogReason(ai, "vashj", "core_spot", nullptr,
                    "x=" + std::to_string(duty.spot.x) + ";y=" + std::to_string(duty.spot.y) + ";" + place);
            return moved;
        }
        case VashjCoreStep::Hold:
        {
            VashjState state = value->Get();
            state.lastCoreLog = now;
            value->Set(state);
            Player* next = duty.index >= 0 && size_t(duty.index) + 1 < fight.coreCrew.size() ? fight.coreCrew[duty.index + 1] : nullptr;
            if (!next || !next->IsAlive() || bot->GetDistance(next) > VP::THROW_CHECK)
                VashjCoreForceReplan(ai);
            GroupBotTrace::LogReason(ai, "vashj", "core_wait_receiver", next, place);
            return false;
        }
        default: return false;
    }
}

// ---- Leotheras the Blind ---------------------------------------------------
namespace
{
    using LeoPhase = Serpentshrine::LeotherasPhase;

    float LeoDist(Unit const* a, Unit const* b)
    {
        return std::hypot(a->GetPositionX() - b->GetPositionX(), a->GetPositionY() - b->GetPositionY());
    }

    bool LeoIsHealSpell(SpellEntry const* spell)
    {
        if (!spell) return false;
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_HEAL || spell->Effect[i] == SPELL_EFFECT_HEAL_MAX_HEALTH ||
                spell->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_HEAL)
                return true;
        return false;
    }

    bool LeoRepositioning(PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        auto const state = ai->GetAiObjectContext()->GetValue<LeotherasState>("leotheras state")->Get();
        return state.lastMove && sServerFacade.isMoving(bot) &&
            WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 4000;
    }

    bool LeoGoalStillSafe(PlayerbotAI* ai, LeotherasEncounter const& fight, LeotherasState const& state)
    {
        Player* bot = ai->GetBot();
        // Before 2026-11-28 (fourth pass): goal >= 22 yd (17.5 yd main tank) from him and from a point
        // 10.5 yd/s x 1.8 s ahead. Now the goal must clear his circle and next 2 s of path (15 yd/s).
        if (fight.whirlwind && fight.boss && !LeotherasWhirlwindGoalSafe(ai, fight, state.goalX, state.goalY))
            return false;
        if (fight.phase == LeoPhase::Banish)
        {
            for (Unit* b : fight.binders)
                if (std::hypot(state.goalX - b->GetPositionX(), state.goalY - b->GetPositionY()) < 20.5f)
                    return false;
            if (fight.binders.empty() && fight.binder &&
                std::hypot(state.goalX - fight.binder->GetPositionX(), state.goalY - fight.binder->GetPositionY()) < 20.5f)
                return false;
        }
        if (Unit* demon = LeotherasDemonTarget(fight))
        {
            if (fight.demonTank && fight.demonTank != bot &&
                std::hypot(state.goalX - fight.demonTank->GetPositionX(), state.goalY - fight.demonTank->GetPositionY()) < 13.0f)
                return false;
            // 2026-12-03 (tenth pass): the second warlock of the demon pair can be hit as well.
            if (fight.demonPartner && fight.demonPartner != bot &&
                std::hypot(state.goalX - fight.demonPartner->GetPositionX(), state.goalY - fight.demonPartner->GetPositionY()) < 13.0f)
                return false;
            if (Unit* victim = demon->GetVictim(); victim && victim != bot &&
                std::hypot(state.goalX - victim->GetPositionX(), state.goalY - victim->GetPositionY()) < 13.0f)
                return false;
        }
        if (fight.phase == LeoPhase::Humanoid && !fight.whirlwind && fight.boss &&
            fight.boss->GetVictim() == bot && !PlayerbotAI::IsTank(bot))
        {
            // 2026-11-29 (fifth pass): kite to whichever tank is taking him, not only `.maintank`.
            Player* tank = LeotherasHumanoidTank(ai, fight);
            if (tank && tank != bot &&
                std::hypot(state.goalX - tank->GetPositionX(), state.goalY - tank->GetPositionY()) > 8.0f)
                return false;
        }
        return true;
    }

    // Recall only the pet (passive + follow), without stopping the owner's cast.
    void LeoRecallPet(Player* bot)
    {
        Pet* pet = bot->GetPet();
        if (!pet) return;
        if (pet->GetVictim()) pet->AttackStop();
        WorldPacket passive(CMSG_PET_ACTION);
        passive << pet->GetObjectGuid() << uint32((ACT_REACTION << 24) | REACT_PASSIVE) << uint64(0);
        bot->GetSession()->HandlePetAction(passive);
        WorldPacket follow(CMSG_PET_ACTION);
        follow << pet->GetObjectGuid() << uint32((ACT_COMMAND << 24) | COMMAND_FOLLOW) << uint64(0);
        bot->GetSession()->HandlePetAction(follow);
    }

    char const* LeoPhaseName(LeoPhase phase)
    {
        switch (phase)
        {
            case LeoPhase::Banish: return "spellbinders";
            case LeoPhase::Humanoid: return "humanoid";
            case LeoPhase::Demon: return "demon";
            case LeoPhase::Transition: return "split_pending";
            case LeoPhase::Split: return "split";
            default: return "inactive";
        }
    }

    class LeotherasControlMultiplier : public Multiplier
    {
    public:
        explicit LeotherasControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "leotheras control") {}

        float GetValue(Action* action) override
        {
            auto const& name = action->getName();
            if (name.find("leotheras") == 0) return 1.0f;
            auto const fight = GetLeotherasEncounter(ai);
            if (fight.phase == LeoPhase::None) return 1.0f;

            if (name == "follow" || name == "tank assist" || name == "dps assist" ||
                name == "select new target" || name == "flee" || name == "flee with pet" ||
                name == "use bandage" || name == "move away from specific creatures" ||
                dynamic_cast<AttackAction*>(action)) return 0.0f;
            if (IsDamageTotem(name) || IsCasterDamageAoeAction(action) || name == "sweeping strikes" ||
                name == "blade flurry" || name == "cleave") return 0.0f;

            Player* bot = ai->GetBot();
            // Before 2026-12-03 (twelfth pass): a marked hunter was kept in ranged mode.
            // if (name == "-ranged,+close" && fight.innerDemon && bot->getClass() == CLASS_HUNTER)
            //     return 0.0f;
            // Twelfth pass: LeotherasCoordinateAction owns the hunter's close/ranged switch for its Inner Demon.
            if ((name == "-ranged,+close" || name == "-close,+ranged") && bot->getClass() == CLASS_HUNTER &&
                (fight.innerDemon || ai->GetAiObjectContext()->GetValue<LeotherasState>("leotheras state")->Get().hunterMelee))
                return 0.0f;
            // 2026-12-03 (eleventh pass): with its own Inner Demon (about 10,400 health, 30 s) a bot spends every
            // cast on real damage. The warlock raid rule `has aggro` -> `shoot` (ACTION_HIGH + 9) always fires
            // because the demon only attacks its owner: Atrando wanded every other global cooldown and cut his
            // Shadow Bolts short in the 11:43 pull. Feign Death only throws away the hunter's shooting time.
            if (fight.innerDemon && (name == "shoot" || name == "feign death"))
                return 0.0f;
            // 2026-12-03 (tenth pass): `hunter pet attack` re-sent pets into Whirlwind 23 times in the 10:24 pull
            // (9 `revive pet`). Pet orders follow LeotherasPetAllowed.
            if ((name == "hunter pet attack" || name == "pet attack") && bot->GetPet() &&
                !LeotherasPetAllowed(ai, AI_VALUE(Unit*, "current target")))
                return 0.0f;
            if (name == "rebirth" && action->GetTarget() && action->GetTarget()->HasAura(37749))
                return 0.0f;
            // 2026-11-28 (fourth pass): a tank never leaves its form to buff mid-encounter (the bear main tank
            // shifted out for Thorns / Mark of the Wild right at two Whirlwind threat wipes).
            if (PlayerbotAI::IsTank(bot) && (name == "caster form" || name == "caster form unless tree"))
                return 0.0f;
            // 2026-12-03 (thirteenth pass): tanks do not step out of the boss's model in Humanoid/Split. In the
            // 12:14 pull Ikpi / Jedut / Bemvaen took `move out of enemy contact` 19 / 15 / 40 times between threat
            // abilities while picking him up after Whirlwinds.
            if (PlayerbotAI::IsTank(bot) && name == "move out of enemy contact" &&
                (fight.phase == LeoPhase::Humanoid || fight.phase == LeoPhase::Split))
                return 0.0f;
            bool const urgent = LeotherasNeedsPosition(ai, fight, true);
            bool const escaping = urgent || LeotherasEscaping(ai);
            // Before 2026-12-03 (tenth pass): `bot == fight.demonTank` (one warlock) in both lines.
            bool const caster = LeotherasDemonCaster(fight, bot) && bot->getClass() == CLASS_WARLOCK && LeotherasDemonTarget(fight);
            bool const hold = (fight.whirlwind || fight.phase == LeoPhase::Transition) && !fight.innerDemon &&
                !(fight.phase == LeoPhase::Split && LeotherasDemonCaster(fight, bot));
            if (fight.innerDemon && (name == "tree form" || name == "tree of life" ||
                name == "remove shadowform" || name == "caster form unless tree")) return 0.0f;
            if (!PlayerbotAI::IsHeal(bot) && LeotherasHasLivingHealers(ai, 2) &&
                (name == "remove shadowform" || name == "caster form unless tree")) return 0.0f;
            if (caster && name == "life tap" && bot->GetHealthPercent() < 75.0f) return 0.0f;
            // 2026-11-29 (fifth pass): an offtank holding the humanoid boss keeps tanking him.
            bool const preWwHold = bot != LeotherasHumanoidTank(ai, fight) && !LeotherasDemonCaster(fight, bot) && !PlayerbotAI::IsHeal(bot) &&
                !ai->IsRanged(bot) && LeotherasWhirlwindSoon(ai, fight);
            if (name == "melee") return !urgent && !caster && !preWwHold &&
                LeotherasAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if ((escaping || LeoRepositioning(ai) || hold || caster || preWwHold) &&
                (dynamic_cast<MovementAction*>(action) || IsChargeSpell(name))) return 0.0f;
            if (name == "raid misdirection") return escaping ? 0.0f : 1.0f;

            if (CastSpellAction* castAction = dynamic_cast<CastSpellAction*>(action))
            {
                uint32 spellId = castAction->GetSpellID();
                if (!spellId)
                {
                    std::string spellName = name.substr(0, name.find(" on party"));
                    spellId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get();
                }
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(spellId);
                if (spell && escaping && (GetSpellCastTime(spell, bot) > 0 || IsChanneledSpell(spell)))
                    return 0.0f;
                if (dynamic_cast<CastHealingSpellAction*>(action) || LeoIsHealSpell(spell))
                {
                    if (fight.innerDemon && (action->GetTarget() != bot || bot->GetHealthPercent() >= 45.0f))
                        return 0.0f;
                    if (!PlayerbotAI::IsHeal(bot) && LeotherasHasLivingHealers(ai, 2) &&
                        (action->GetTarget() != bot || bot->GetHealthPercent() >= 35.0f))
                        return 0.0f;
                    // 2026-11-28 (fourth pass): every Demon phase of the 22:57 pull opened on a healer that healed
                    // first after the threat wipe. Non-emergency heals wait 2-2.5 s unless the tank holds him.
                    if (PlayerbotAI::IsHeal(bot) && LeotherasHealHold(ai, fight, action->GetTarget()))
                        return 0.0f;
                }
                if (!LeotherasAllowsSpell(ai, spell, action->GetTarget())) return 0.0f;
            }
            return 1.0f;
        }
    };

    char const* LeoCast(PlayerbotAI* ai, LeotherasEncounter const& fight, Unit*& target)
    {
        Player* bot = ai->GetBot();
        target = nullptr;
        if (fight.phase == LeoPhase::None || LeotherasCastingBlocked(ai, fight) || LeoRepositioning(ai) ||
            bot->IsNonMeleeSpellCasted(false, false, true))
            return nullptr;

        auto ready = [&](char const* spell)
        {
            return ai->CanCastSpell(spell, target, 0) ? spell : nullptr;
        };
        // 2026-11-28 (fourth pass): the main tank taunts the humanoid boss off whoever he attacks after a
        // threat wipe (before, taunts were blocked and he stayed on healers for 10-15 s).
        // 2026-11-29 (fifth pass): any raid tank may be the one picking him up (was `bot == fight.mainTank`).
        if (!fight.innerDemon && PlayerbotAI::IsTank(bot) && bot != fight.demonTank)
        {
            std::string taunt;
            if (Unit* tauntTarget = LeotherasTaunt(ai, fight, taunt))
                for (char const* name : {"growl", "taunt", "righteous defense"})
                    if (taunt == name)
                    {
                        target = tauntTarget;
                        return name;
                    }
        }
        // 2026-12-03 (thirteenth pass): a bear tank in melee reach of the humanoid boss opens with Mangle and
        // queues Maul (LeotherasPolicy::BearPickupSpell) instead of Faerie Fire (Feral) / Lacerate first.
        if (!fight.innerDemon && PlayerbotAI::IsTank(bot) && bot->getClass() == CLASS_DRUID && fight.boss &&
            !fight.whirlwind && (fight.phase == LeoPhase::Humanoid || fight.phase == LeoPhase::Split) &&
            (bot->HasAura(9634) || bot->HasAura(5487)) /* Dire Bear / Bear Form */ &&
            ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get() == fight.boss &&
            LeotherasAllowsAttack(ai, fight.boss))
        {
            target = fight.boss;
            namespace LeoPol = ai::LeotherasPolicy;
            // 2026-12-03 (fourteenth pass): out of melee, 8-25 yd from him while he runs at a non-tank, the bear
            // charges first (LeotherasPolicy::FeralChargePickup), ahead of the generic `reach spell` walk.
            Unit* const bossVictim = fight.boss->GetVictim();
            bool const victimIsTank = bossVictim && bossVictim->IsPlayer() &&
                PlayerbotAI::IsTank(static_cast<Player*>(bossVictim));
            if (LeoPol::FeralChargePickup(fight.whirlwind, bot->CanReachWithMeleeAttack(fight.boss), victimIsTank,
                    bot->GetDistance(fight.boss)) && ai->CanCastSpell("feral charge - bear", fight.boss, 0))
                return "feral charge - bear";
            LeoPol::BearPickup const pick = LeoPol::BearPickupSpell(bot->CanReachWithMeleeAttack(fight.boss),
                ai->CanCastSpell("mangle (bear)", fight.boss, 0), bot->GetPower(POWER_RAGE) / 10,
                bot->GetCurrentSpell(CURRENT_MELEE_SPELL) != nullptr);
            if (pick == LeoPol::BearPickup::Mangle) return "mangle (bear)";
            if (pick == LeoPol::BearPickup::Maul && ai->CanCastSpell("maul", fight.boss, 0)) return "maul";
            target = nullptr;
        }
        // 2026-12-03 (twelfth pass): at the Demon form hand-over the warlock still holding him casts Soulshatter
        // (-50 % threat, 5 min cooldown, one Soul Shard) once the turn warlock is alive, unwhispered and casting
        // on him, so the turn warlock takes him at once instead of after 15-20 s of Searing Pain.
        if (!fight.innerDemon && fight.phase == LeoPhase::Demon && bot->getClass() == CLASS_WARLOCK &&
            bot == fight.demonPartner && fight.demonTank && fight.demonTank->IsAlive() &&
            !fight.demonTank->HasAura(37676 /* Insidious Whisper */))
        {
            Unit* demon = LeotherasDemonTarget(fight);
            if (demon && demon->GetVictim() == bot && LeoDist(fight.demonTank, demon) <= 30.5f &&
                fight.demonTank->IsWithinLOSInMap(demon) && ai->CanCastSpell("soulshatter", bot, 0))
            {
                target = bot;
                return "soulshatter";
            }
        }
        // 2026-12-03 (tenth pass): both warlocks of the demon pair (turn rule in LeotherasAllowsAttack).
        if (!fight.innerDemon && LeotherasDemonCaster(fight, bot) && bot->getClass() == CLASS_WARLOCK)
        {
            target = LeotherasDemonTarget(fight);
            if (target && (LeoDist(bot, target) > 30.5f || !bot->IsWithinLOSInMap(target)))
            {
                target = nullptr;
                return nullptr;
            }
            if (target && LeotherasAllowsAttack(ai, target)) return ready("searing pain");
        }
        // Before 2026-12-03 (twelfth pass): the marked hunter slowed its demon to kite it.
        // if (fight.innerDemon && bot->getClass() == CLASS_HUNTER)
        // {
        //     target = fight.innerDemon;
        //     if (LeotherasAllowsAttack(ai, target))
        //     {
        //         float const dist = LeoDist(bot, target);
        //         if (dist <= 6.0f && !ai->HasAura("wing clip", target) && ready("wing clip"))
        //             return "wing clip";
        //         if (dist >= 5.5f && !ai->HasAura("concussive shot", target) && ready("concussive shot"))
        //             return "concussive shot";
        //     }
        //     target = nullptr;
        //     return nullptr;
        // }
        // Twelfth pass: the marked hunter melees its demon; Raptor Strike on every swing it is ready (the
        // `close` rotation adds Mongoose Bite and melee swings).
        if (fight.innerDemon && bot->getClass() == CLASS_HUNTER)
        {
            target = fight.innerDemon;
            if (LeotherasAllowsAttack(ai, target) && bot->CanReachWithMeleeAttack(target) && ready("raptor strike"))
                return "raptor strike";
            target = nullptr;
            return nullptr;
        }
        // 2026-12-03 (eleventh pass): a warlock opens on its meleeing demon with Death Coil (instant damage plus
        // a 3 s horror that stops its melee and Shadow Bolt; the demon is immune only to charm), then its normal
        // rotation finishes it.
        if (fight.innerDemon && bot->getClass() == CLASS_WARLOCK)
        {
            target = fight.innerDemon;
            if (LeotherasAllowsAttack(ai, target) && LeoDist(bot, target) <= 8.0f && ready("death coil"))
                return "death coil";
            target = nullptr;
            return nullptr;
        }

        if (!fight.innerDemon || !PlayerbotAI::IsHeal(bot)) return nullptr;
        if (bot->GetHealthPercent() < 40.0f) return nullptr;
        target = fight.innerDemon;
        if (!LeotherasAllowsAttack(ai, target)) return nullptr;

        if (bot->getClass() == CLASS_PRIEST && !bot->HasAura(17) && !bot->HasAura(6788) &&
            ai->CanCastSpell("power word: shield", bot, 0))
        {
            target = bot;
            return "power word: shield";
        }
        if (bot->getClass() == CLASS_DRUID && !bot->HasAura(22812) && ai->CanCastSpell("barkskin", bot, 0))
        {
            target = bot;
            return "barkskin";
        }
        if (bot->getClass() == CLASS_SHAMAN && target->IsNonMeleeSpellCasted(false) && ready("earth shock"))
            return "earth shock";

        // 2026-11-28 (fourth pass): a holy paladin (Kinarin) left its demon at 40 % after 30 s with Seal of
        // Light up (Judgement did no damage) and was Mind Controlled. Avenging Wrath and a damage seal first.
        if (bot->getClass() == CLASS_PALADIN)
        {
            if (!ai->HasAura("avenging wrath", bot) && ai->CanCastSpell("avenging wrath", bot, 0))
            {
                target = bot;
                return "avenging wrath";
            }
            bool const damageSeal = ai->HasAura("seal of righteousness", bot) || ai->HasAura("seal of command", bot) ||
                ai->HasAura("seal of blood", bot) || ai->HasAura("seal of vengeance", bot);
            if (!damageSeal && ai->CanCastSpell("seal of righteousness", bot, 0))
            {
                target = bot;
                return "seal of righteousness";
            }
            if (damageSeal && ready("judgement")) return "judgement";
            // Consecration only well away from the boss (no threat on him).
            if (fight.boss && LeoDist(bot, fight.boss) > 15.0f && !ai->HasAura("consecration", bot) &&
                ai->CanCastSpell("consecration", bot, 0))
            {
                target = bot;
                return "consecration";
            }
        }
        std::initializer_list<char const*> priest = {"shadow word: death", "mind blast", "shadow word: pain", "holy fire", "smite"};
        std::initializer_list<char const*> druid = {"moonfire", "insect swarm", "wrath", "starfire"};
        std::initializer_list<char const*> shaman = {"flame shock", "earth shock", "lightning bolt"};
        // Before 2026-11-28 (fourth pass): {"hammer of justice", "exorcism", "holy shock", "hammer of wrath", "judgement"}.
        std::initializer_list<char const*> paladin = {"exorcism", "holy shock", "hammer of wrath", "hammer of justice"};
        std::initializer_list<char const*> spells;
        switch (bot->getClass())
        {
            case CLASS_PRIEST: spells = priest; break;
            case CLASS_DRUID: spells = druid; break;
            case CLASS_SHAMAN: spells = shaman; break;
            case CLASS_PALADIN: spells = paladin; break;
            default: return nullptr;
        }

        for (char const* spell : spells)
        {
            std::string_view sv(spell);
            if (sv == "shadow word: death" && bot->GetHealthPercent() <= 45.0f) continue;
            // Use instant DoTs once, then direct casts until the demon dies.
            if ((sv == "moonfire" || sv == "insect swarm" || sv == "flame shock" ||
                sv == "shadow word: pain" || sv == "holy fire") &&
                ai->HasAura(spell, target)) continue;
            if (ready(spell)) return spell;
        }
        return nullptr;
    }
}

void LeotherasFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
    InitReactionTriggers(triggers);
    triggers.push_back(new TriggerNode("leotheras coordinate", NextAction::array(0,
        new NextAction("leotheras coordinate", 108.0f), new NextAction("leotheras cast", 104.0f),
        new NextAction("leotheras position", 92.0f), nullptr)));
}

void LeotherasFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end leotheras fight",
        NextAction::array(0, new NextAction("disable leotheras fight strategy", 110.0f), nullptr)));
}

void LeotherasFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("leotheras escape",
        NextAction::array(0, new NextAction("leotheras escape", 124.0f), nullptr)));
}

void LeotherasFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void LeotherasFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new LeotherasControlMultiplier(ai));
}
void LeotherasFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

bool LeotherasTrigger::IsActive()
{
    auto const fight = GetLeotherasEncounter(ai);
    bool const active = fight.phase != LeoPhase::None;
    switch (kind)
    {
        case Start: return active && !ai->HasStrategy("leotheras", BotState::BOT_STATE_COMBAT);
        case End: return !active;
        case Coordinate: return active;
        case Escape: return active && LeotherasNeedsPosition(ai, fight, true);
    }
    return false;
}

bool LeotherasChangeAction::Execute(Event& event)
{
    if (!enable)
    {
        // 2026-12-03 (twelfth pass): a hunter still in `close` for its Inner Demon goes back to `ranged`.
        if (context->GetValue<LeotherasState>("leotheras state")->Get().hunterMelee)
            ai->ChangeStrategy("-close,+ranged", BotState::BOT_STATE_COMBAT);
        context->GetValue<LeotherasState>("leotheras state")->Reset();
        context->GetValue<Unit*>("tank target")->Reset();
        context->GetValue<Unit*>("dps target")->Reset();
        BossCombatStay::Restore(ai, "leotheras");
    }
    else
    {
        auto const fight = GetLeotherasEncounter(ai);
        BossCombatStay::Suspend(ai, "leotheras", fight.boss); // 2026-11-28: pre-pull `stay`
        GroupBotTrace::LogReason(ai, "leotheras", "strategy_enabled", fight.boss);
    }
    return ChangeAllStrategyAction::Execute(event);
}

bool LeotherasCoordinateAction::isUseful()
{
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.phase == LeoPhase::None) return false;
    auto const state = context->GetValue<LeotherasState>("leotheras state")->Get();
    if (state.loggedPhase != fight.phase || state.loggedWhirlwind != fight.whirlwind) return true;
    // Before 2026-12-03 (twelfth pass): a marked hunter in `close` was put back into `ranged`.
    // if (bot->getClass() == CLASS_HUNTER && fight.innerDemon && ai->HasStrategy("close", BotState::BOT_STATE_COMBAT))
    //     return true;
    if (ai::LeotherasPolicy::HunterDemonMelee(bot->getClass() == CLASS_HUNTER, fight.innerDemon != nullptr) != state.hunterMelee)
        return true;
    // 2026-12-03 (tenth pass): a pet on a forbidden target is recalled even while its owner escapes or moves
    // (before, this check came after the casting-blocked return, so an escaping hunter's pet stayed in Whirlwind).
    if (Pet* pet = bot->GetPet(); pet && pet->GetVictim() && !LeotherasPetAllowed(ai, pet->GetVictim()))
        return true;
    if (LeotherasCastingBlocked(ai, fight) || LeoRepositioning(ai)) return false;
    Unit* target = GetLeotherasTarget(ai, fight);
    Unit* current = AI_VALUE(Unit*, "current target");
    Unit* petTarget = bot->GetPet() ? bot->GetPet()->GetVictim() : nullptr;
    return target != current || target != bot->GetVictim() ||
        (petTarget && (petTarget != target || !LeotherasPetAllowed(ai, petTarget)));
}

bool LeotherasCoordinateAction::Execute(Event& event)
{
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.phase == LeoPhase::None) return false;
    auto* value = context->GetValue<LeotherasState>("leotheras state");
    auto state = value->Get();
    if (state.loggedPhase != fight.phase || state.loggedWhirlwind != fight.whirlwind)
    {
        state.loggedPhase = fight.phase;
        state.loggedWhirlwind = fight.whirlwind;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "leotheras", fight.whirlwind ? "whirlwind_hold" : LeoPhaseName(fight.phase), fight.boss,
            std::string("main_tank=") + (fight.mainTank ? fight.mainTank->GetName() : "none") +
            ";demon_tank=" + (fight.demonTank ? fight.demonTank->GetName() : "none") +
            ";demon_partner=" + (fight.demonPartner ? fight.demonPartner->GetName() : "none"));
    }
    // Before 2026-12-03 (twelfth pass):
    // if (bot->getClass() == CLASS_HUNTER && fight.innerDemon && ai->HasStrategy("close", BotState::BOT_STATE_COMBAT))
    //     ai->ChangeStrategy("-close,+ranged", BotState::BOT_STATE_COMBAT);
    // Twelfth pass: the marked hunter switches to melee at once and back to ranged when its demon is dead.
    bool const hunterMelee = ai::LeotherasPolicy::HunterDemonMelee(bot->getClass() == CLASS_HUNTER, fight.innerDemon != nullptr);
    if (hunterMelee != state.hunterMelee)
    {
        ai->ChangeStrategy(hunterMelee ? "-ranged,+close" : "-close,+ranged", BotState::BOT_STATE_COMBAT);
        state.hunterMelee = hunterMelee;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "leotheras", hunterMelee ? "inner_demon_melee" : "inner_demon_ranged",
            fight.innerDemon);
    }
    if (Pet* pet = bot->GetPet(); pet && pet->GetVictim() && !LeotherasPetAllowed(ai, pet->GetVictim()))
    {
        GroupBotTrace::LogReason(ai, "leotheras", "pet_recall", pet->GetVictim(),
            std::string("pet_hp=") + std::to_string(int(pet->GetHealthPercent())));
        LeoRecallPet(bot);
    }
    Unit* target = GetLeotherasTarget(ai, fight);
    bool const escaping = LeotherasCastingBlocked(ai, fight) || LeoRepositioning(ai);
    if (target && !escaping && target == AI_VALUE(Unit*, "current target") && target == bot->GetVictim() &&
        (!bot->GetPet() || !bot->GetPet()->GetVictim() || (bot->GetPet()->GetVictim() == target && LeotherasPetAllowed(ai, target))))
        return true;
    // 2026-11-28 (fourth pass): ranged bots keep shooting during Whirlwind; when only the pet is wrong,
    // recall it without stopping the owner's cast.
    if (target && !escaping && target == AI_VALUE(Unit*, "current target") && target == bot->GetVictim() &&
        bot->GetPet() && bot->GetPet()->GetVictim() && !LeotherasPetAllowed(ai, bot->GetPet()->GetVictim()))
    {
        LeoRecallPet(bot);
        return true;
    }
    if (!escaping || AI_VALUE(Unit*, "current target") || bot->GetVictim())
        Karazhan::StopAttumenDamage(ai, true);
    if (!target || escaping) return true;
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    if (attacked)
        GroupBotTrace::LogReason(ai, "leotheras", target == fight.innerDemon ? "inner_demon" :
            target == fight.shadow ? "shadow_pickup" : target == fight.binder ? "spellbinder_focus" : "attack", target);
    return attacked;
}

bool LeotherasMoveAction::isUseful()
{
    auto const fight = GetLeotherasEncounter(ai);
    auto* value = context->GetValue<LeotherasState>("leotheras state");
    auto state = value->Get();
    bool const needs = ai->CanMove() && LeotherasNeedsPosition(ai, fight, urgent);
    if (!needs)
    {
        if (urgent && state.escaping && !sServerFacade.isMoving(bot))
        {
            state.escaping = false;
            value->Set(state);
        }
        return false;
    }
    if (!urgent && (LeoRepositioning(ai) || bot->IsNonMeleeSpellCasted(false, false, true))) return false;
    uint32 const now = WorldTimer::getMSTime();
    if (urgent && state.escaping && state.lastMove && sServerFacade.isMoving(bot) &&
        WorldTimer::getMSTimeDiff(state.lastMove, now) < 3000u && LeoGoalStillSafe(ai, fight, state))
        return false;
    // 2026-11-29 (sixth pass): healers keep healing instead of a spacing move while a bleeding player is in reach.
    if (!urgent && PlayerbotAI::IsHeal(bot) && fight.phase != LeoPhase::Banish && LeotherasHealUrgent(ai, fight))
    {
        Player* tank = LeotherasHumanoidTank(ai, fight);
        Player* healTank = fight.phase == LeoPhase::Demon ? LeotherasDemonHolder(fight) : tank;
        if (!healTank || (LeoDist(bot, healTank) <= 34.0f && bot->IsWithinLOSInMap(healTank)))
            return false;
    }
    bool const fastNonUrgent = !urgent && ((fight.phase == LeoPhase::Banish && PlayerbotAI::IsTank(bot)) ||
        (fight.phase == LeoPhase::Demon && LeotherasDemonCaster(fight, bot)) ||
        (fight.phase == LeoPhase::Humanoid && !fight.whirlwind && LeotherasWhirlwindSoon(ai, fight)));
    uint32 const moveCooldown = urgent ? 650u : (fastNonUrgent ? 1200u : 4000u);
    return (!state.lastNoPath || WorldTimer::getMSTimeDiff(state.lastNoPath, now) >= (urgent ? 500u : 1400u)) &&
        (!state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, now) >= moveCooldown);
}

bool LeotherasMoveAction::Execute(Event&)
{
    auto const fight = GetLeotherasEncounter(ai);
    if (!LeotherasNeedsPosition(ai, fight, urgent)) return false;
    auto* value = context->GetValue<LeotherasState>("leotheras state");
    auto state = value->Get();
    std::vector<G3D::Vector3> route;
    bool const found = FindLeotherasPath(ai, fight, route, urgent);
    uint32 const now = WorldTimer::getMSTime();
    if (urgent)
    {
        if (found) ai->InterruptSpell(false);
        Karazhan::StopAttumenDamage(ai, true);
    }
    if (!found)
    {
        state.lastNoPath = now;
        value->Set(state);
        GroupBotTrace::LogReason(ai, "leotheras", "position_no_route", fight.boss, urgent ? "urgent=1" : "urgent=0");
        return false;
    }
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    bot->GetMotionMaster()->MovePath(route, FORCED_MOVEMENT_RUN, false, false);
    bool const moved = sServerFacade.isMoving(bot);
    if (moved)
    {
        state.lastMove = now;
        if (!urgent)
            state.lastSpread = now;
        state.goalX = route.back().x;
        state.goalY = route.back().y;
        state.escaping = urgent;
        SetDuration(urgent ? 100 : 250);
    }
    state.lastNoPath = moved ? 0 : now;
    value->Set(state);
    if (moved)
    {
        char const* tag = "spread";
        if (fight.phase == LeoPhase::Banish)
            tag = PlayerbotAI::IsTank(bot) ? "tank_separate" : "banish_spread";
        else if (urgent)
            tag = fight.whirlwind ? (fight.boss && fight.boss->GetVictim() == bot ? "whirlwind_chased" :
                LeotherasWhirlwindShadow(ai, fight) ? "whirlwind_shadow" : "whirlwind_escape") :
                (!fight.whirlwind && bot->getClass() == CLASS_HUNTER && fight.innerDemon &&
                 LeoDist(bot, fight.innerDemon) < 9.5f) ? "inner_demon_kite" :
                (fight.phase == LeoPhase::Humanoid && fight.boss && fight.boss->GetVictim() == bot &&
                 bot != fight.mainTank && !PlayerbotAI::IsTank(bot)) ? "kite_to_tank" : "chaos_escape";
        else if (fight.phase == LeoPhase::Humanoid && !fight.whirlwind &&
                 bot != fight.mainTank && !LeotherasDemonCaster(fight, bot) && !PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot) &&
                 LeotherasWhirlwindSoon(ai, fight))
            tag = "pre_ww_out";
        else if (fight.phase == LeoPhase::Humanoid && LeotherasDemonCaster(fight, bot) && bot->getClass() == CLASS_WARLOCK)
            tag = "warlock_prestage";
        else if (fight.phase == LeoPhase::Demon && bot == fight.demonTank && bot->getClass() == CLASS_WARLOCK &&
                 fight.boss && fight.boss->GetVictim() != bot)
            tag = "warlock_melee_pickup";
        GroupBotTrace::LogReason(ai, "leotheras", tag, fight.boss,
            "x=" + std::to_string(route.back().x) + ";y=" + std::to_string(route.back().y));
    }
    return moved;
}

bool LeotherasCastAction::isUseful()
{
    // 2026-11-29 (seventh pass): the Fire Resistance warlock drops Blessing of Salvation for the encounter.
    if (LeotherasSalvationToRemove(ai)) return true;
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.innerDemon && bot->HasAura(33891)) return true;
    Unit* target = nullptr;
    return LeoCast(ai, fight, target) != nullptr;
}

bool LeotherasCastAction::Execute(Event&)
{
    if (LeotherasSalvationToRemove(ai))
    {
        bot->RemoveAurasDueToSpell(1038);   // Blessing of Salvation
        bot->RemoveAurasDueToSpell(25895);  // Greater Blessing of Salvation
        GroupBotTrace::LogReason(ai, "leotheras", "salvation_removed", nullptr);
        return true;
    }
    auto const fight = GetLeotherasEncounter(ai);
    if (fight.innerDemon && bot->HasAura(33891))
    {
        bot->RemoveAurasDueToSpell(33891); // Tree of Life prevents offensive casting in TBC.
        return true;
    }
    Unit* target = nullptr;
    char const* spell = LeoCast(ai, fight, target);
    // Before 2026-11-28 (fourth pass): `ai->CastSpell(spell, target)` (waitForSpell = true) and no wait for a
    // cast bar: the engine woke 100 ms in and then slept "remaining cast + react delay + world lag", so the
    // warlock's 1.5 s Searing Pain went out every 2.85-3.3 s (generic Incinerate / Shadow Bolt: ~90 %).
    // Like CastSpellAction, sleep exactly the cast (the global cooldown after an instant).
    uint32 castMs = 0;
    bool const cast = spell && ai->CastSpell(spell, target, nullptr, false, &castMs);
    if (cast)
    {
        // 2026-11-29 (fifth pass, 08:36 pull): waking exactly at the cast end found the spell still casting
        // (it completes on the next world tick) and UpdateAI re-slept ~2 s: Searing Pain stayed at ~3.2 s.
        // Wake a little after the cast ends instead.
        // 2026-11-29 (sixth pass): the "+ 250" was reverted - the ~3.2 s Searing Pain gaps were trace
        // decision deduplication (AiPlayerbot.GroupBotTrace.DeduplicateMs = 2000), not an engine stall.
        // Before 2026-12-03 (thirteenth pass): every spell slept the cast or a whole global cooldown.
        // SetDuration(castMs > 0 ? castMs : sPlayerbotAIConfig.globalCoolDown);
        std::string_view const sv(spell);
        // Maul is queued on the next swing and has no global cooldown: wake at once for Mangle / Lacerate.
        // Before 2026-12-03 (fourteenth pass):
        // SetDuration(sv == "maul" ? sPlayerbotAIConfig.reactDelay :
        //     (castMs > 0 ? castMs : sPlayerbotAIConfig.globalCoolDown));
        // Feral Charge (16979, StartRecoveryTime 0) has no global cooldown either: wake for Growl / Mangle on landing.
        SetDuration((sv == "maul" || sv == "feral charge - bear") ? sPlayerbotAIConfig.reactDelay :
            (castMs > 0 ? castMs : sPlayerbotAIConfig.globalCoolDown));
        if (sv == "growl" || sv == "taunt" || sv == "righteous defense")
            GroupBotTrace::LogReason(ai, "leotheras", "rescue_taunt", target, std::string("spell=") + spell);
        if (sv == "mangle (bear)" || sv == "maul")
            GroupBotTrace::LogReason(ai, "leotheras", "bear_pickup", target, std::string("spell=") + spell +
                ";rage=" + std::to_string(bot->GetPower(POWER_RAGE) / 10));
        if (sv == "feral charge - bear")
            GroupBotTrace::LogReason(ai, "leotheras", "ww_feral_charge", target,
                "dist=" + std::to_string(int(bot->GetDistance(target))));
    }
    return cast;
}

// ---------------------------------------------------------------------------
// Underbog Colossus (21251, Serpentshrine Cavern trash) AoE avoidance
// ---------------------------------------------------------------------------
bool UnderbogColossusAoeTrigger::IsActive()
{
    return (ColossusAoeDanger(ai) && !ColossusAoeInNoRouteBackoff(ai)) || ColossusAoeMoving(ai);
}

bool UnderbogColossusAoeAction::isUseful()
{
    return (ColossusAoeDanger(ai) && !ColossusAoeInNoRouteBackoff(ai)) || ColossusAoeMoving(ai);
}

bool UnderbogColossusAoeAction::isPossible()
{
    return ai->CanMove();
}

bool UnderbogColossusAoeAction::Execute(Event&)
{
    return ColossusAoeEscape(ai);
}

bool UnderbogColossusAoeAction::ShouldReactionInterruptMovement() const
{
    return !ColossusAoeMoving(ai);
}
