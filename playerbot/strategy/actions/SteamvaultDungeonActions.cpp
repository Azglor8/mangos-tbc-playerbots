#include "playerbot/playerbot.h"
#include "SteamvaultDungeonActions.h"
#include "playerbot/strategy/generic/SteamvaultDungeonHelpers.h"
#include "Entities/DynamicObject.h"
#include "playerbot/GroupBotTrace.h"

using namespace ai;
using namespace ai::Steamvault;

bool SteamriggerFocusTargetAction::isUseful()
{
    Unit* target = GetSteamriggerFocusTarget(ai);
    return target && AI_VALUE(Unit*, "current target") != target;
}

bool SteamriggerFocusTargetAction::Execute(Event& event)
{
    Unit* target = GetSteamriggerFocusTarget(ai);
    if (!target || AI_VALUE(Unit*, "current target") == target)
        return false;
    if (IsSteamriggerRangedCaster(ai, bot))
        ai->InterruptSpell();
    if (!Attack(event.getOwner() ? event.getOwner() : GetMaster(), target))
        return false;
    std::ostringstream trace;
    trace << "target=" << target->GetName() << ";target_guid=" << target->GetObjectGuid().GetCounter()
        << ";role=" << (ai->IsTank(bot) ? "tank" : (IsSteamriggerRangedCaster(ai, bot) ? "caster" : "melee"));
    GroupBotTrace::LogCcGate(ai, "steamrigger_focus", trace.str());
    return true;
}

NextAction** SteamriggerFocusTargetAction::getContinuers()
{
    return NextAction::array(0, new NextAction(ai->IsRanged(bot) ? "reach spell" : "reach melee", ACTION_MOVE), nullptr);
}

bool ThespiaMoveOutOfLightningCloudAction::isUseful()
{
    DynamicObject* cloud = FindLightningCloud(ai);
    return cloud && bot->GetDistance(cloud) < LIGHTNING_CLOUD_DANGER_DISTANCE;
}

bool ThespiaMoveOutOfLightningCloudAction::Execute(Event&)
{
    DynamicObject* cloud = FindLightningCloud(ai);
    if (!cloud)
        return false;

    float const distance = bot->GetDistance(cloud);
    if (distance >= LIGHTNING_CLOUD_DANGER_DISTANCE)
        return false;

    ai->InterruptSpell(true);

    float dx = bot->GetPositionX() - cloud->GetPositionX();
    float dy = bot->GetPositionY() - cloud->GetPositionY();
    float length = std::sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        float const angle = frand(0.0f, M_PI_F * 2.0f);
        dx = std::cos(angle);
        dy = std::sin(angle);
        length = 1.0f;
    }

    float const x = cloud->GetPositionX() + dx / length * LIGHTNING_CLOUD_SAFE_DISTANCE;
    float const y = cloud->GetPositionY() + dy / length * LIGHTNING_CLOUD_SAFE_DISTANCE;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true);
    sLog.outString("[SteamvaultAI] bot=%s mechanic=thespia_lightning_cloud distance=%.2f destination=(%.2f,%.2f,%.2f) move=%u",
        bot->GetName(), distance, x, y, z, moved ? 1u : 0u);
    return moved;
}

bool SteamriggerMechanicPriorityAction::isUseful()
{
    return !PlayerbotAI::IsTank(bot) && !PlayerbotAI::IsHeal(bot) &&
           FindCreature(ai, NPC_STEAMRIGGER_MECHANIC);
}

bool SteamriggerMechanicPriorityAction::Execute(Event& event)
{
    if (!isUseful())
        return false;

    Unit* target = FindCreature(ai, NPC_STEAMRIGGER_MECHANIC);
    if (!target || AI_VALUE(Unit*, "current target") == target)
        return false;
    return Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
}

bool SteamriggerTankBossAction::Execute(Event& event)
{
    if (!PlayerbotAI::IsTank(bot))
        return false;

    Unit* target = FindCreature(ai, NPC_MEKGINEER_STEAMRIGGER);
    if (!target || AI_VALUE(Unit*, "current target") == target)
        return false;
    return Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
}

bool KalithreshAttackActiveDistillerAction::isUseful()
{
    return !PlayerbotAI::IsTank(bot) && !PlayerbotAI::IsHeal(bot) && FindActiveDistiller(ai);
}

bool KalithreshAttackActiveDistillerAction::Execute(Event& event)
{
    if (!isUseful())
        return false;

    Unit* target = FindActiveDistiller(ai);
    if (!target || AI_VALUE(Unit*, "current target") == target)
        return false;
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    if (attacked)
        sLog.outString("[SteamvaultAI] bot=%s mechanic=kalithresh_distiller target=%s guid=%u",
            bot->GetName(), target->GetName(), target->GetObjectGuid().GetCounter());
    return attacked;
}

bool KalithreshStopReflectedCastAction::Execute(Event&)
{
    if (!IsKalithreshReflecting(ai) || !bot->IsNonMeleeSpellCasted(true))
        return false;

    ai->InterruptSpell();
    sLog.outString("[SteamvaultAI] bot=%s mechanic=kalithresh_spell_reflection action=interrupt",
        bot->GetName());
    return true;
}

bool KalithreshTankBossAction::Execute(Event& event)
{
    if (!PlayerbotAI::IsTank(bot))
        return false;

    Unit* target = FindCreature(ai, NPC_WARLORD_KALITHRESH);
    if (!target || AI_VALUE(Unit*, "current target") == target)
        return false;
    return Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
}
