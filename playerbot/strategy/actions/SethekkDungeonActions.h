#pragma once

#include "AttackAction.h"
#include "ChangeStrategyAction.h"
#include "GenericSpellActions.h"
#include "MovementActions.h"

namespace ai
{
    class SethekkEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        SethekkEnableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable sethekk fight strategy", "+sethekk") {}
    };

    class SethekkDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        SethekkDisableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable sethekk fight strategy", "-sethekk") {}
    };

    // Instant target switch to the Charming Totem for tanks and damage bots.
    class SethekkAttackCharmingTotemAction : public AttackAction
    {
    public:
        SethekkAttackCharmingTotemAction(PlayerbotAI* ai)
            : AttackAction(ai, "attack charming totem") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };

    // Talon King Ikiss: the big arcane explosion resolves as a line-of-sight
    // checked area effect. All bots run to a FIXED safe spot (behind the
    // pillar at the boss spawn point) instead of dynamically scanning for
    // cover. The safe spot was user-verified 2026-09-23.
    class SethekkIkissEscapeExplosionAction : public MovementAction
    {
    public:
        SethekkIkissEscapeExplosionAction(PlayerbotAI* ai)
            : MovementAction(ai, "ikiss escape arcane explosion"), m_lastEscapeTime(0) {}
        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        // 2026-09-14 survival-override move dispatcher: resets stale path
        // state and falls back to driving MotionMaster directly when the
        // pipeline refuses. Shared by both the escape and the new aggro
        // drop actions.
        bool DispatchEscapeMove(float x, float y, float z);

        uint32 m_lastEscapeTime;
        static constexpr uint32 ESCAPE_COOLDOWN_MS = 1000;
    };

    // Healers and ranged damage bots move to a fixed ranged position during
    // the Ikiss fight (2026-09-23): the user-provided coordinates override
    // the previous dynamic pillar watch point scanning. The bot stays at
    // this position for the whole fight, only leaving to escape explosions.
    class SethekkIkissTakeCoverAction : public MovementAction
    {
    public:
        SethekkIkissTakeCoverAction(PlayerbotAI* ai)
            : MovementAction(ai, "ikiss take cover"), m_lastMoveTime(0) {}
        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        uint32 m_lastMoveTime;
        static constexpr uint32 REPOSITION_COOLDOWN_MS = 2500;
        static constexpr float REPOSITION_TOLERANCE = 4.0f;
    };

    // After the explosion the tank must get back onto the boss immediately.
    // Without this the tank kept standing at its escape position and the boss
    // was left free - the trace shows the tank 28 yd from a loose boss for
    // tens of seconds after a cast. The Execute both re-targets the boss and
    // chases it into melee; MoveTo(Unit*) is not used because for hostile
    // targets it routes through the bot's stance location, which can be stale
    // after fleeing.
    class SethekkIkissReengageAction : public AttackAction
    {
    public:
        SethekkIkissReengageAction(PlayerbotAI* ai)
            : AttackAction(ai, "ikiss reengage boss") {}
        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        // Fixed tank position (2026-09-23): tank engages Ikiss for 5 seconds
        // to build initial threat, then pulls the boss to IKISS_TANK_POS_X/Y/Z.
        bool m_combatArmed = false;
        uint32 m_combatStartTime = 0;
        static constexpr float ANCHOR_TOLERANCE = 3.0f;
        static constexpr uint32 REENGAGE_MOVE_COOLDOWN_MS = 1000;
        uint32 m_lastReengageMoveTime = 0;
    };

    // If a bot other than the tank has aggro (especially after the threat reset
    // from Arcane Explosion), stop DPS and run to the tank so the tank can re-taunt.
    class SethekkIkissAggroDropAction : public MovementAction
    {
    public:
        SethekkIkissAggroDropAction(PlayerbotAI* ai)
            : MovementAction(ai, "ikiss aggro drop run to tank"), m_lastMoveTime(0) {}
        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        uint32 m_lastMoveTime;
        static constexpr uint32 MOVE_COOLDOWN_MS = 1000;
    };

    // Talon King Ikiss: the priest keeps renew rolling on every party member
    // for the whole fight, even at full health, so the HoT is already ticking
    // when the arcane explosion lands and heals some of the blast back during
    // the escape. The generic priest triggers are health-gated ("party member
    // almost full health" covers only the 70-90% band), hence the dedicated
    // action. The target is chosen by FindPartyMemberToRenew - any alive party
    // member without the renew aura, regardless of health - so the base
    // CastSpellAction machinery (range check, cast) works unchanged. The
    // trigger refuses to run during the explosion cast, and the evacuation
    // multiplier suppresses everything but the escape anyway, so this never
    // delays the running-away.
    class SethekkIkissRenewPartyAction : public CastSpellAction
    {
    public:
        SethekkIkissRenewPartyAction(PlayerbotAI* ai)
            : CastSpellAction(ai, "renew") {}

    protected:
        virtual Unit* GetTarget() override;
        // The helper already filters by range, so no reach prerequisite is
        // needed (and "self target" disables the generic one).
        virtual std::string GetTargetName() override { return "self target"; }
        virtual std::string GetReachActionName() override { return ""; }
        // Heals generate area threat, like every other heal action.
        virtual ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_AOE; }
    };

    // 2026-09-14: explosion pre-cast absorb - the priest shields the lowest-
    // health in-range party member without Weakened Soul DURING the explosion
    // cast, so the absorb mitigates the blast for that member. The generic
    // "party member low health" shield only fires after the damage. Target
    // chosen by FindPartyMemberToShield; base CastSpellAction machinery works
    // unchanged (same pattern as the renew action above). Registered at 89
    // relevance in the fight strategy - above the during-cast renew (88) so
    // the strongest mitigation lands first, below escape (106).
    class SethekkIkissShieldPartyAction : public CastSpellAction
    {
    public:
        SethekkIkissShieldPartyAction(PlayerbotAI* ai)
            : CastSpellAction(ai, "power word: shield") {}

    protected:
        virtual Unit* GetTarget() override;
        virtual std::string GetTargetName() override { return "self target"; }
        virtual std::string GetReachActionName() override { return ""; }
    };
}
