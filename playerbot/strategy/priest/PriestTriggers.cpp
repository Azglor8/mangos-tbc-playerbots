
#include "playerbot/playerbot.h"
#include "PriestTriggers.h"
#include "PriestActions.h"

using namespace ai;

bool InnerFireTrigger::IsActive()
{
    Unit* target = GetTarget();
    return SpellTrigger::IsActive() && !ai->HasAura(spell, target);
}

bool ShadowformTrigger::IsActive()
{
    return !ai->HasAura("shadowform", bot);
}

bool ShadowfiendTrigger::IsActive()
{
    return BoostTrigger::IsActive() && bot->IsSpellReady(34433);
}

Unit* ai::FindPrayerOfMendingTank(PlayerbotAI* ai)
{
    // 41635 is the charge-carrying buff that Prayer of Mending (33076) applies and moves.
    static uint32 const PRAYER_OF_MENDING_AURA = 41635;
    Player* bot = ai->GetBot();
    Group* group = bot->GetGroup();
    if (!group || !bot->IsInCombat())
        return nullptr;
    float const range = ai->GetRange("heal");
    Player* best = nullptr;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || member == bot || !member->IsInWorld() || member->GetMap() != bot->GetMap() ||
            !sServerFacade.IsAlive(member) || !ai->IsTank(member) || member->getAttackers().empty())
            continue;
        if (member->HasAura(PRAYER_OF_MENDING_AURA))
            continue;
        if (!bot->IsWithinDistInMap(member, range) || !bot->IsWithinLOSInMap(member))
            continue;
        if (!best || member->GetHealthPercent() < best->GetHealthPercent())
            best = member;
    }
    return best;
}

bool PrayerOfMendingTankTrigger::IsActive()
{
    Unit* tank = FindPrayerOfMendingTank(ai);
    return tank && ai->CanCastSpell("prayer of mending", tank, 0);
}