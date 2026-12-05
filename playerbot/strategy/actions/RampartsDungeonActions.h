#pragma once
#include "ChangeStrategyAction.h"
#include "MovementActions.h"

namespace ai
{
    class RampartsEnableFightStrategyAction : public ChangeAllStrategyAction
    { public: RampartsEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable ramparts fight strategy", "+ramparts") {} };
    class RampartsDisableFightStrategyAction : public ChangeAllStrategyAction
    { public: RampartsDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable ramparts fight strategy", "-ramparts") {} };
    // Carrier escape: the bot holding Bane of Treachery moves away from the
    // nearest other group member until everyone is beyond BANE_SAFE_DISTANCE
    // (25yd), well outside the 15-yard pulse radius.
    class RampartsFleeFromBaneAction : public MovementAction
    { public: RampartsFleeFromBaneAction(PlayerbotAI* ai) : MovementAction(ai, "ramparts flee from bane") {} bool Execute(Event&) override; };
    // Non-carrier escape: a bot that does NOT carry the debuff but is within
    // BANE_CLUSTER_DISTANCE (10yd) of a carrier moves away from the carrier
    // until it clears the 15-yard pulse radius. This is the companion to
    // RampartsFleeFromBaneAction — both sides move so the gap widens twice as
    // fast and neither bot is left standing in the AoE pulse.
    class RampartsFleeFromCarrierAction : public MovementAction
    { public: RampartsFleeFromCarrierAction(PlayerbotAI* ai) : MovementAction(ai, "ramparts flee from carrier") {} bool Execute(Event&) override; };
}
