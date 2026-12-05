#pragma once

#include "AttackAction.h"
#include "ChangeStrategyAction.h"
#include "GenericSpellActions.h"
#include "MovementActions.h"

namespace ai
{
    class AuchenaiCryptsEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        AuchenaiCryptsEnableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable auchenai crypts fight strategy", "+auchenai crypts") {}
    };

    class AuchenaiCryptsDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        AuchenaiCryptsDisableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable auchenai crypts fight strategy", "-auchenai crypts") {}
    };

    // Shirrak the Dead Watcher, ranged damage and healers only.
    //
    // Inhibit Magic is a 55 yd aura (-50% casting speed per stack, up to 4,
    // pulsed every 3 s), so it can not be outranged. Attract Magic (32265)
    // also pulls a random non-tank into melee, and the 12 yd Carnivorous Bite
    // area bleed hits whoever is standing there. This action walks a caster or
    // healer back out after a pull.
    //
    // Melee damage is deliberately NOT covered: they stand in and burn the
    // boss (see the strategy file).
    class ShirrakRangedSpacingAction : public MovementAction
    {
    public:
        ShirrakRangedSpacingAction(PlayerbotAI* ai)
            : MovementAction(ai, "shirrak ranged spacing"), m_lastMoveTime(0) {}
        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        uint32 m_lastMoveTime;
        // Short enough to answer one pull promptly: the trace shows the bot
        // being reset to melee range within a couple of seconds.
        static constexpr uint32 REPOSITION_COOLDOWN_MS = 800;
        // Dead band so the action stops re-issuing once the bot is out.
        static constexpr float REPOSITION_TOLERANCE = 4.0f;
    };

    // Shirrak the Dead Watcher, tank only.
    //
    // The room is tight, so a healer pulled to the boss can not always get
    // 22 yd clear on its own - and the healer's own heal rotation outranks any
    // movement action it is given, so a healer-led retreat stalls at melee
    // range (that is what the 11:15:15 trace shows: spacing selected at
    // relevance 45, then renew at 88 and greater heal at 70 in the same
    // window, with the healer still inside 2 yd).
    //
    // The tank is the bot that controls where the boss stands, because the
    // boss follows its victim. While a group healer is inside 30 yd of
    // Shirrak, the tank leads to the far side of the boss (opposite the
    // healer) and drags the boss away, which is the only thing that actually
    // increases the healer's distance in this room.
    class ShirrakTankSpacingAction : public AttackAction
    {
    public:
        ShirrakTankSpacingAction(PlayerbotAI* ai)
            : AttackAction(ai, "shirrak tank spacing"), m_lastMoveTime(0) {}
        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        uint32 m_lastMoveTime;
        static constexpr uint32 REPOSITION_COOLDOWN_MS = 1200;
    };

    // Shirrak the Dead Watcher: Focus Fire detonation (Fiery Blast).
    //
    // Shirrak marks a non-tank, summons the Focus Fire NPC (18374) at that
    // player's feet, and the NPC detonates Fiery Blast: an INSTANT 12 yd
    // SCHOOL_DAMAGE hit centred on itself, 1585-1665 normal / 3705-3895
    // heroic. There is no cast to react to - the warning is the 2 s Focus Fire
    // aura and the visible NPC - so the escape is a proximity rule.
    //
    // Applies to every role, including the tank and melee, because the blast
    // does not care what you are. The tank variant is constrained: it will only
    // step in a direction that does not bring it closer to the healer, so
    // running out of the fire can never drag the boss onto the healer. If no
    // such direction is reachable the tank holds position.
    class ShirrakEscapeFieryBlastAction : public MovementAction
    {
    public:
        ShirrakEscapeFieryBlastAction(PlayerbotAI* ai)
            : MovementAction(ai, "shirrak escape fiery blast"), m_lastEscapeTime(0) {}
        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        uint32 m_lastEscapeTime;
        // Short, because the warning really is ~1-2 s and the blast is instant:
        // re-issuing the retreat promptly is what turns one late order into a
        // continuous run.
        static constexpr uint32 ESCAPE_COOLDOWN_MS = 300;
    };

    // Priest: keeps renew rolling on every party member for the whole fight,
    // Melee self-healers (enhancement shaman, retribution paladin): leave the
    // Carnivorous Bite radius at 3 stacks and then heal up from outside it.
    // Two actions rather than one because a movement action can not cast and a
    // cast action can not walk.
    class ShirrakBiteRetreatAction : public MovementAction
    {
    public:
        ShirrakBiteRetreatAction(PlayerbotAI* ai)
            : MovementAction(ai, "shirrak bite retreat"), m_lastMoveTime(0) {}
        bool Execute(Event& event) override;
        bool isUseful() override;

    private:
        uint32 m_lastMoveTime;
        static constexpr uint32 REPOSITION_COOLDOWN_MS = 800;
    };

    // Fast self-heal only: lesser healing wave / flash of light. Deliberately
    // NOT Healing Wave or Holy Light - a 3 s cast is what killed the shaman at
    // 13:17 while the bleed was still ticking.
    class ShirrakSelfHealAction : public CastSpellAction
    {
    public:
        ShirrakSelfHealAction(PlayerbotAI* ai);

    protected:
        virtual std::string GetTargetName() override { return "self target"; }
        // No reach prerequisite: the bot has already stepped out, and being
        // walked back towards the boss mid-heal is the failure mode this is
        // meant to avoid.
        virtual std::string GetReachActionName() override { return ""; }
    };

    // Priest: keeps renew rolling on every party member for the whole fight,
    // health not gated. Renew is instant, so the HoT can be refreshed while the
    // priest is walking back out after an Attract Magic pull - which is the
    // whole point on this encounter. Same shape as the Sethekk Ikiss renew.
    class ShirrakRenewPartyAction : public CastSpellAction
    {
    public:
        ShirrakRenewPartyAction(PlayerbotAI* ai)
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
}
