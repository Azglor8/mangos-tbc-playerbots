#include "playerbot/playerbot.h"
#include "ShatteredHallsDungeonTriggers.h"
#include "playerbot/strategy/generic/ShatteredHallsDungeonHelpers.h"
#include "Movement/MoveSpline.h"

using namespace ai;
using namespace ai::ShatteredHalls;

ShatteredHallsEnterDungeonTrigger::ShatteredHallsEnterDungeonTrigger(PlayerbotAI* ai)
    : EnterDungeonTrigger(ai, "enter shattered halls", "shattered halls", MAP_SHATTERED_HALLS) {}

ShatteredHallsLeaveDungeonTrigger::ShatteredHallsLeaveDungeonTrigger(PlayerbotAI* ai)
    : LeaveDungeonTrigger(ai, "leave shattered halls", "shattered halls", MAP_SHATTERED_HALLS) {}

NethekurseShadowFissureTrigger::NethekurseShadowFissureTrigger(PlayerbotAI* ai)
    : Trigger(ai, "nethekurse shadow fissure", 1) {}

bool NethekurseShadowFissureTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;

    // Signal 1 - standing in a fissure: proximity to the nearest live
    // fissure trigger creature. The Consumption aura ticks start ~2.5s after
    // the fissure spawns, so proximity is normally the earlier signal.
    Creature* fissure = FindNearestShadowFissure(ai);
    float const distance = fissure ? bot->GetDistance(fissure) : 0.0f;
    bool const standingInIt = IsBotInShadowFissureDanger(ai);

    // Signal 2 - damaged by one: the passive fissure can never be targeted
    // but appears in the attackers list once it damaged the bot.
    bool const damagedByIt = !standingInIt && IsDamagedByShadowFissure(ai);

    if (!standingInIt && !damagedByIt)
        return false;

    sLog.outString("[ShatteredHallsAI] bot=%s phase=fissure_trigger distance=%.2f threshold=%.2f result=%s",
        bot->GetName(), distance, FISSURE_DANGER_DISTANCE,
        standingInIt ? "queue_escape_proximity" : "queue_escape_damaged");
    return true;
}

NethekurseStartFightTrigger::NethekurseStartFightTrigger(PlayerbotAI* ai)
    : StartBossFightTrigger(ai, "start nethekurse fight", "nethekurse", NPC_GRAND_WARLOCK_NETHEKURSE) {}

NethekurseEndFightTrigger::NethekurseEndFightTrigger(PlayerbotAI* ai)
    : EndBossFightTrigger(ai, "end nethekurse fight", "nethekurse", NPC_GRAND_WARLOCK_NETHEKURSE) {}

NethekurseDarkSpinTrigger::NethekurseDarkSpinTrigger(PlayerbotAI* ai)
    : Trigger(ai, "nethekurse dark spin", 1) {}

bool NethekurseDarkSpinTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;

    Unit* nethekurse = FindBoss(ai, NPC_GRAND_WARLOCK_NETHEKURSE);
    if (!IsCastingDarkSpin(nethekurse))
        return false;

    float const distance = bot->GetDistance(nethekurse);
    bool const danger = distance < DARK_SPIN_DANGER_DISTANCE;
    if (danger)
        sLog.outString("[ShatteredHallsAI] bot=%s phase=dark_spin_trigger distance=%.2f threshold=%.2f result=queue_escape",
            bot->GetName(), distance, DARK_SPIN_DANGER_DISTANCE);
    return danger;
}

OmroggStartFightTrigger::OmroggStartFightTrigger(PlayerbotAI* ai)
    : StartBossFightTrigger(ai, "start omrogg fight", "omrogg", NPC_WARBRINGER_OMROGG) {}

OmroggEndFightTrigger::OmroggEndFightTrigger(PlayerbotAI* ai)
    : EndBossFightTrigger(ai, "end omrogg fight", "omrogg", NPC_WARBRINGER_OMROGG) {}

OmroggBurningMaulTrigger::OmroggBurningMaulTrigger(PlayerbotAI* ai)
    : Trigger(ai, "omrogg burning maul", 1) {}

bool OmroggBurningMaulTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;

    // The tank stays on the boss through the Blast Wave; moving him would
    // swing the boss around on the group for no benefit.
    if (PlayerbotAI::IsTank(bot))
        return false;

    Unit* omrogg = FindBoss(ai, NPC_WARBRINGER_OMROGG);
    if (!IsBurningMaulActive(omrogg))
        return false;

    float const distance = bot->GetDistance(omrogg);
    bool const danger = distance < BURNING_MAUL_DANGER_DISTANCE;
    if (danger)
        sLog.outString("[ShatteredHallsAI] bot=%s phase=burning_maul_trigger distance=%.2f threshold=%.2f result=queue_escape",
            bot->GetName(), distance, BURNING_MAUL_DANGER_DISTANCE);
    return danger;
}

KargathStartFightTrigger::KargathStartFightTrigger(PlayerbotAI* ai)
    : StartBossFightTrigger(ai, "start kargath fight", "kargath", NPC_WARCHIEF_KARGATH_BLADEFIST) {}

KargathEndFightTrigger::KargathEndFightTrigger(PlayerbotAI* ai)
    : EndBossFightTrigger(ai, "end kargath fight", "kargath", NPC_WARCHIEF_KARGATH_BLADEFIST) {}

KargathBladeDanceTrigger::KargathBladeDanceTrigger(PlayerbotAI* ai)
    : Trigger(ai, "kargath blade dance", 1) {}

bool KargathBladeDanceTrigger::IsActive()
{
    // Follow the live boss phase even if this member briefly uses its
    // noncombat engine while the party encounter is still active.
    Unit* kargath = FindActiveKargath(ai);
    if (!IsBladeDancing(kargath))
        return false;

    float const distance = bot->GetDistance(kargath);
    bool const danger = distance < BLADE_DANCE_DANGER_DISTANCE;
    if (danger)
        sLog.outString("[ShatteredHallsAI] bot=%s phase=blade_dance_trigger distance=%.2f threshold=%.2f result=queue_escape",
            bot->GetName(), distance, BLADE_DANCE_DANGER_DISTANCE);
    return danger;
}

bool KargathPositionTrigger::IsActive()
{
    return KargathNeedsPosition(ai);
}

bool KargathArenaViolationTrigger::IsActive()
{
    Unit* boss = FindActiveKargath(ai);
    if (!boss) return false;
    if (!IsKargathArenaPoint(bot->GetPositionX(), bot->GetPositionY())) return true;
    MovementGeneratorType motion = bot->GetMotionMaster()->GetCurrentMovementGeneratorType();
    if (motion == CHASE_MOTION_TYPE || motion == FOLLOW_MOTION_TYPE) return true;
    if (!bot->movespline->Finalized())
    {
        auto end = bot->movespline->FinalDestination();
        return !IsKargathArenaPoint(end.x, end.y);
    }
    return false;
}

bool KargathFocusTrigger::IsActive()
{
    Unit* target = SelectKargathTarget(ai);
    if (!target) return false;
    if (PlayerbotAI::IsTank(bot) && target != FindActiveKargath(ai) && target->GetVictim() != bot &&
        ai->CanCastSpell(bot->getClass() == CLASS_DRUID ? "growl" : "taunt", target, 0)) return true;
    return ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get() != target || bot->GetVictim() != target;
}

bool KargathDpsThreatTrigger::IsActive()
{
    Unit* boss = FindActiveKargath(ai);
    return boss && !PlayerbotAI::IsTank(bot) && !PlayerbotAI::IsHeal(bot) && !KargathBossThreatSafe(ai, boss);
}
