#include "playerbot/playerbot.h"
#include "BgDirectorStrategy.h"
#include "BgDirector.h"
#include "playerbot/ServerFacade.h"

using namespace ai;

bool BgPriorityTargetTrigger::IsActive()
{
    if (!BgDirector::Active(ai)) return false;
    // A bot with a peel job is already handled by the (higher) peel trigger.
    if (BgDirector::PickPeelTarget(ai)) return false;
    Unit* pick = BgDirector::PickKillTarget(ai);
    return pick && bot->GetVictim() != pick && BgDirector::RetargetReady(ai);
}

bool BgPeelTrigger::IsActive()
{
    if (!BgDirector::Active(ai)) return false;
    Unit* target = BgDirector::PickPeelTarget(ai);
    return target && bot->GetVictim() != target;
}

bool BgHealerFollowTrigger::IsActive()
{
    return BgDirector::HealerFollowAnchor(ai) != nullptr;
}

bool AttackBgPriorityTargetAction::isUseful()
{
    Unit* pick = BgDirector::PickKillTarget(ai);
    return pick && bot->GetVictim() != pick && BgDirector::RetargetReady(ai);
}

bool AttackBgPriorityTargetAction::Execute(Event& event)
{
    Unit* pick = BgDirector::PickKillTarget(ai);
    if (!pick || !pick->IsInWorld() || pick->GetMapId() != bot->GetMapId())
        return false;
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    if (!Attack(requester, pick))
        return false;
    BgDirector::NoteRetarget(ai, pick);
    return true;
}

namespace
{
    bool TryCast(PlayerbotAI* ai, Unit* target, std::initializer_list<char const*> spells)
    {
        for (char const* spell : spells)
            if (ai->CanCastSpell(spell, target, 0) && ai->CastSpell(spell, target))
                return true;
        return false;
    }
}

bool BgPeelForAllyAction::isUseful()
{
    return BgDirector::PickPeelTarget(ai) != nullptr;
}

bool BgPeelForAllyAction::Execute(Event& event)
{
    Unit* target = BgDirector::PickPeelTarget(ai);
    if (!target) return false;

    if (!target->IsCrowdControlled())
    {
        if (target->IsNonMeleeSpellCasted(false) && TryCast(ai, target, {"kick", "pummel", "shield bash", "earth shock"}))
            return true;
        if (TryCast(ai, target, {"hammer of justice", "kidney shot", "cheap shot", "bash", "concussion blow"}))
            return true;
        if (!target->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED) &&
            TryCast(ai, target, {"hamstring", "wing clip", "concussive shot"}))
            return true;
    }
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    if (bot->GetVictim() == target) return true;
    if (!Attack(requester, target)) return false;
    BgDirector::NoteRetarget(ai, target);
    return true;
}

bool BgHealerFollowSquadAction::isUseful()
{
    return BgDirector::HealerFollowAnchor(ai) != nullptr && ai->CanMove();
}

bool BgHealerFollowSquadAction::Execute(Event& /*event*/)
{
    Player* anchor = BgDirector::HealerFollowAnchor(ai);
    if (!anchor) return false;
    return MoveNear(anchor->GetMapId(), anchor->GetPositionX(), anchor->GetPositionY(), anchor->GetPositionZ(), BgPolicy::kHealerFollowStop * 0.6f);
}
