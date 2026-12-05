
#include "playerbot/playerbot.h"
#include "MechanarDungeonTriggers.h"
#include "playerbot/strategy/generic/MechanarDungeonHelpers.h"
#include "GenericTriggers.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"

using namespace ai;
using namespace ai::Mechanar;

RagingFlamesTooCloseTrigger::RagingFlamesTooCloseTrigger(PlayerbotAI* ai)
    : Trigger(ai, "raging flames too close", 1) {}

bool RagingFlamesTooCloseTrigger::IsActive()
{
    if (!bot || (!bot->IsInCombat() && !ai->IsStateActive(BotState::BOT_STATE_COMBAT)))
        return false;

    // Action usefulness distinguishes an unsafe route from a safe ongoing kite.
    return SepethreaNeedsEscape(ai);
}

bool SepethreaCombatTrigger::IsActive()
{
    Unit* boss = FindSepethrea(ai);
    return bot->IsAlive() && boss && boss->IsInCombat();
}

CapacitusNetherChargeTooCloseTrigger::CapacitusNetherChargeTooCloseTrigger(PlayerbotAI* ai)
    : Trigger(ai, "capacitus nether charge too close", 1) {}

bool CapacitusNetherChargeTooCloseTrigger::IsActive()
{
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && FindNearbyNetherCharge(ai);
}

CapacitusOppositePolarityTooCloseTrigger::CapacitusOppositePolarityTooCloseTrigger(PlayerbotAI* ai)
    : Trigger(ai, "capacitus opposite polarity too close", 1) {}

bool CapacitusOppositePolarityTooCloseTrigger::IsActive()
{
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && FindNearbyOppositePolarity(ai);
}

CapacitusReflectiveMagicShieldTrigger::CapacitusReflectiveMagicShieldTrigger(PlayerbotAI* ai)
    : Trigger(ai, "capacitus reflective magic shield", 1) {}

bool CapacitusReflectiveMagicShieldTrigger::IsActive()
{
    return ai->IsStateActive(BotState::BOT_STATE_COMBAT) && IsCapacitusReflectingMagic(ai) && bot->IsNonMeleeSpellCasted(true);
}

PathaleonExplosionTrigger::PathaleonExplosionTrigger(PlayerbotAI* ai)
    : Trigger(ai, "pathaleon arcane explosion", 1) {}

bool PathaleonExplosionTrigger::IsActive()
{
    if (!bot || !bot->IsAlive() || !bot->IsInWorld() || bot->GetMapId() != MAP_MECHANAR)
        return false;
    if (!bot->IsInCombat() && !ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;
    if (!ai->HasStrategy("pathaleon the calculator", BotState::BOT_STATE_COMBAT))
        return false;
    if (!IsPathaleonKiter(ai) || !PathaleonExplosionCasting(ai))
        return false;
    Unit* boss = FindPathaleon(ai);
    return boss && bot->GetDistance(boss) < PATHALEON_EXPLOSION_SAFE_DISTANCE - 1.0f;
}

PathaleonDistanceTrigger::PathaleonDistanceTrigger(PlayerbotAI* ai)
    : Trigger(ai, "pathaleon keep distance", 2) {}

bool PathaleonDistanceTrigger::IsActive()
{
    if (!bot || !bot->IsAlive() || !bot->IsInWorld() || bot->GetMapId() != MAP_MECHANAR)
        return false;
    if (!bot->IsInCombat() && !ai->IsStateActive(BotState::BOT_STATE_COMBAT))
        return false;
    if (!ai->HasStrategy("pathaleon the calculator", BotState::BOT_STATE_COMBAT))
        return false;
    if (!IsPathaleonKiter(ai) || PathaleonExplosionCasting(ai))
        return false;
    Unit* boss = FindPathaleon(ai);
    if (!boss)
        return false;
    float distance = bot->GetDistance(boss);
    return distance < PATHALEON_RING_INNER || distance > PATHALEON_RING_OUTER;
}
