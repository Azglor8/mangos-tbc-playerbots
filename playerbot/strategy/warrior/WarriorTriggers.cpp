
#include "playerbot/playerbot.h"
#include "WarriorTriggers.h"
#include "WarriorActions.h"

using namespace ai;

#ifdef MANGOSBOT_ONE
bool ThunderClapTrigger::IsActive()
{
    if (!DebuffTrigger::IsActive())
        return false;
    // Thunder Clap hits everything within 8 yd of the warrior: count those enemies.
    uint32 inRadius = 0;
    std::list<ObjectGuid> units = AI_VALUE(std::list<ObjectGuid>, "possible attack targets");
    for (ObjectGuid const& guid : units)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && sServerFacade.IsDistanceLessOrEqualThan(sServerFacade.GetDistance2d(bot, unit), 8.0f))
            if (++inRadius >= 2)
                return true;
    }
    return false;
}
#endif

bool BloodrageBuffTrigger::IsActive()
{
    return AI_VALUE2(uint8, "health", "self target") >= sPlayerbotAIConfig.mediumHealth &&
        AI_VALUE2(uint8, "rage", "self target") < 20;
}

bool SunderArmorDebuffTrigger::IsActive()
{
    Unit* target = GetTarget();
    if (!target)
        return false;

    // 2026-12-02 (Hydross 21:49 pull): this returned true for every tank, so the "sunder armor"
    // Devastate node (ACTION_HIGH + 3) stayed active with 5 stacks up and Heroic Strike
    // (ACTION_NORMAL + 2) fired once in 478 s. A tank now stacks and refreshes Sunder only
    // until it has 5 stacks with TANK_SUNDER_REFRESH_MS left; past that Devastate is the
    // ACTION_NORMAL filler and Heroic Strike dumps the excess rage first.
    // Previous: if (ai->IsTank(bot) && !target->IsPlayer()) return true;
    if (ai->IsTank(bot) && !target->IsPlayer())
        return !ai->HasAura("sunder armor", target, true, false, -1, false, TANK_SUNDER_REFRESH_MS);

    // An existing Sunder can still gain stacks at the debuff cap: it does not
    // require another aura slot. Keep respecting the cap for a fresh debuff.
    // Previous: return !ai->HasAura("sunder armor", target, true) && !HasMaxDebuffs();
    return !ai->HasAura("sunder armor", target, true) &&
        (ai->HasAura("sunder armor", target) || !HasMaxDebuffs());
}

bool CommandingShoutTrigger::IsActive()
{
    uint32 comShout = AI_VALUE2(uint32, "spell id", "commanding shout");
    uint32 batShout = AI_VALUE2(uint32, "spell id", "battle shout");
    if (!(comShout || batShout))
        return false;

    // 2026-12-02: in combat a tank shouts only with spare rage (TankShoutAllowed).
    if (bot->IsInCombat() && !TankShoutAllowed(ai->IsTank(bot), AI_VALUE2(uint8, "rage", "self target")))
        return false;

    if (bot->HasSpell(comShout))
        return !ai->HasAura("commanding shout", bot);

    if (bot->HasSpell(batShout))
        return !ai->HasAura("battle shout", bot);

    return false;
}
