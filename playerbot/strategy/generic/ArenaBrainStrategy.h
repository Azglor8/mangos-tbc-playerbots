#pragma once

#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/Multiplier.h"
#include "playerbot/strategy/actions/MovementActions.h"
#include "ArenaBrain.h"

// Arena brain triggers, actions and the generic-action gate. Wired into the
// `arena` strategy (BattlegroundStrategy.cpp, ArenaStrategy) so they exist
// only for bots inside an arena; every check also early-outs unless the
// arena is in progress and AiPlayerbot.ArenaBrain.Enabled = 1.
namespace ai
{
    typedef bool (*ArenaDecisionFinder)(PlayerbotAI*, ArenaBrain::Decision&);

    class ArenaDecisionTrigger : public Trigger
    {
    public:
        ArenaDecisionTrigger(PlayerbotAI* ai, std::string name, ArenaDecisionFinder finder)
            : Trigger(ai, name, 1), finder(finder) {}
        bool IsActive() override;
    private:
        ArenaDecisionFinder finder;
    };

    // Casts (or, for crowd control, walks toward) whatever the finder decides.
    class ArenaDecisionAction : public MovementAction
    {
    public:
        ArenaDecisionAction(PlayerbotAI* ai, std::string name, char const* event, ArenaDecisionFinder finder,
            bool whenStunned = false, bool hold = false)
            : MovementAction(ai, name), event(event), finder(finder), whenStunned(whenStunned), hold(hold) {}
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool isUsefulWhenStunned() override { return whenStunned; }
        bool Execute(Event& event) override;
    private:
        char const* event;
        ArenaDecisionFinder finder;
        bool whenStunned, hold;
    };

    class ArenaInterruptTrigger : public ArenaDecisionTrigger
    { public: ArenaInterruptTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena interrupt", &ArenaBrain::FindInterrupt) {} };
    class ArenaCrowdControlTrigger : public ArenaDecisionTrigger
    { public: ArenaCrowdControlTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena cc", &ArenaBrain::FindCrowdControl) {} };
    class ArenaPeelTrigger : public ArenaDecisionTrigger
    { public: ArenaPeelTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena peel", &ArenaBrain::FindPeel) {} };
    class ArenaRescueControlTrigger : public ArenaDecisionTrigger
    { public: ArenaRescueControlTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena rescue cc", &ArenaBrain::FindRescueControl) {} };
    class ArenaDefensiveTrigger : public ArenaDecisionTrigger
    { public: ArenaDefensiveTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena defensive", &ArenaBrain::FindDefensive) {} };
    class ArenaTrinketTrigger : public ArenaDecisionTrigger
    { public: ArenaTrinketTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena trinket", &ArenaBrain::FindTrinket) {} };
    class ArenaOffensiveCooldownTrigger : public ArenaDecisionTrigger
    { public: ArenaOffensiveCooldownTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena offensive cooldown", &ArenaBrain::FindOffensiveCooldown) {} };
    class ArenaLineOfSightTrigger : public ArenaDecisionTrigger
    { public: ArenaLineOfSightTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena los", &ArenaBrain::FindLineOfSight) {} };
    class ArenaLeashTrigger : public ArenaDecisionTrigger
    { public: ArenaLeashTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena leash", &ArenaBrain::FindLeash) {} };
    class ArenaHealerKiteTrigger : public ArenaDecisionTrigger
    { public: ArenaHealerKiteTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena healer kite", &ArenaBrain::FindHealerKite) {} };

    class ArenaInterruptAction : public ArenaDecisionAction
    { public: ArenaInterruptAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena interrupt", "interrupt", &ArenaBrain::FindInterrupt) {} };
    class ArenaCrowdControlAction : public ArenaDecisionAction
    { public: ArenaCrowdControlAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena cc", "cc", &ArenaBrain::FindCrowdControl, false, true) {} };
    class ArenaPeelAction : public ArenaDecisionAction
    { public: ArenaPeelAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena peel", "peel", &ArenaBrain::FindPeel) {} };
    class ArenaRescueControlAction : public ArenaDecisionAction
    { public: ArenaRescueControlAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena rescue cc", "rescue_cc", &ArenaBrain::FindRescueControl) {} };
    class ArenaDefensiveAction : public ArenaDecisionAction
    { public: ArenaDefensiveAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena defensive", "defensive", &ArenaBrain::FindDefensive, true) {} };
    class ArenaTrinketAction : public ArenaDecisionAction
    { public: ArenaTrinketAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena trinket", "trinket", &ArenaBrain::FindTrinket, true) {} };
    class ArenaOffensiveCooldownAction : public ArenaDecisionAction
    { public: ArenaOffensiveCooldownAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena offensive cooldown", "offensive_cooldown", &ArenaBrain::FindOffensiveCooldown) {} };
    class ArenaLineOfSightAction : public ArenaDecisionAction
    { public: ArenaLineOfSightAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena los", "los", &ArenaBrain::FindLineOfSight, false, true) {} };
    // AzerothCore patch 0005 anti-tunnel leash (walk back toward our healer/team).
    class ArenaLeashAction : public ArenaDecisionAction
    { public: ArenaLeashAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena leash", "leash", &ArenaBrain::FindLeash, false, true) {} };
    class ArenaHealerKiteAction : public ArenaDecisionAction
    { public: ArenaHealerKiteAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena healer kite", "kite", &ArenaBrain::FindHealerKite, false, true) {} };

    class ArenaManaPressureTrigger : public ArenaDecisionTrigger
    { public: ArenaManaPressureTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena mana pressure", &ArenaBrain::FindManaPressure) {} };
    class ArenaManaPressureAction : public ArenaDecisionAction
    { public: ArenaManaPressureAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena mana pressure", "mana_pressure", &ArenaBrain::FindManaPressure) {} };
    class ArenaDruidHealTrigger : public ArenaDecisionTrigger
    { public: ArenaDruidHealTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena druid heal", &ArenaBrain::FindDruidHeal) {} };
    class ArenaDruidHealAction : public ArenaDecisionAction
    { public: ArenaDruidHealAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena druid heal", "hot", &ArenaBrain::FindDruidHeal) {} };
    class ArenaOpeningTrigger : public ArenaDecisionTrigger
    { public: ArenaOpeningTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena opening", &ArenaBrain::FindOpening) {} };
    class ArenaOpeningAction : public ArenaDecisionAction
    { public: ArenaOpeningAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena opening", "opening", &ArenaBrain::FindOpening, false, true) {} };
    class ArenaMountTrigger : public Trigger
    { public: ArenaMountTrigger(PlayerbotAI* ai) : Trigger(ai, "arena mount", 1) {}
      bool IsActive() override { return !ai->GetBot()->IsMounted() && ArenaBrain::MountOpener(ai); } };
    class ArenaRogueOpenerTrigger : public ArenaDecisionTrigger
    { public: ArenaRogueOpenerTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena rogue opener", &ArenaBrain::FindRogueOpener) {} };
    class ArenaRogueOpenerAction : public ArenaDecisionAction
    { public: ArenaRogueOpenerAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena rogue opener", "opener", &ArenaBrain::FindRogueOpener) {} };

    class ArenaRangedPressureTrigger : public ArenaDecisionTrigger
    { public: ArenaRangedPressureTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena ranged pressure", &ArenaBrain::FindRangedPressure) {} };
    class ArenaRangedPressureAction : public ArenaDecisionAction
    { public: ArenaRangedPressureAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena ranged pressure", "pressure", &ArenaBrain::FindRangedPressure, false, true) {} };
    class ArenaMeleePressureTrigger : public ArenaDecisionTrigger
    { public: ArenaMeleePressureTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena melee pressure", &ArenaBrain::FindMeleePressure) {} };
    class ArenaMeleePressureAction : public ArenaDecisionAction
    { public: ArenaMeleePressureAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena melee pressure", "pressure", &ArenaBrain::FindMeleePressure) {} };

    class ArenaRetreatTrigger : public ArenaDecisionTrigger
    { public: ArenaRetreatTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena retreat", &ArenaBrain::FindRetreat) {} };
    class ArenaRetreatAction : public ArenaDecisionAction
    { public: ArenaRetreatAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena retreat", "retreat", &ArenaBrain::FindRetreat, false, true) {} };

    class ArenaTotemKillTrigger : public ArenaDecisionTrigger
    { public: ArenaTotemKillTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena totem kill", &ArenaBrain::FindTotemKill) {} };
    class ArenaTotemKillAction : public ArenaDecisionAction
    { public: ArenaTotemKillAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena totem kill", "totem", &ArenaBrain::FindTotemKill) {} };

    // 17 Nov 2026 (P19): interrupt / control / attack an enemy resurrecting a dead teammate.
    class ArenaRezDenialTrigger : public ArenaDecisionTrigger
    { public: ArenaRezDenialTrigger(PlayerbotAI* ai) : ArenaDecisionTrigger(ai, "arena rez denial", &ArenaBrain::FindRezDenial) {} };
    class ArenaRezDenialAction : public ArenaDecisionAction
    { public: ArenaRezDenialAction(PlayerbotAI* ai) : ArenaDecisionAction(ai, "arena rez denial", "rez_denial", &ArenaBrain::FindRezDenial, false, true) {} };

    // Mutes the generic class interrupts the brain replaces, and reach/chase
    // movement while a line-of-sight reposition is being held.
    class ArenaBrainGateMultiplier : public Multiplier
    {
    public:
        ArenaBrainGateMultiplier(PlayerbotAI* ai) : Multiplier(ai, "arena brain gate") {}
        float GetValue(Action* action) override;
    };
}
