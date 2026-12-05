#pragma once

#include "playerbot/strategy/triggers/DungeonTriggers.h"

namespace ai
{
    class SethekkStartFightTrigger : public Trigger
    {
    public:
        SethekkStartFightTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class SethekkEndFightTrigger : public Trigger
    {
    public:
        SethekkEndFightTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Fires for every non-healer role while a Charming Totem is alive, so both
    // tanks and damage bots receive the same instant-switch instruction.
    class SethekkCharmingTotemPriorityTrigger : public Trigger
    {
    public:
        SethekkCharmingTotemPriorityTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Fires for every living role while Talon King Ikiss channels the big
    // arcane explosion: anyone inside the safe distance must create distance
    // for the rest of the ~5s cast window.
    class SethekkIkissExplosionTrigger : public Trigger
    {
    public:
        SethekkIkissExplosionTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Healers and ranged damage: true while they are fighting Ikiss but are not
    // already standing at a pillar watch point, so they reposition between
    // explosion casts instead of sprinting mid-cast.
    //
    // The trigger deliberately does NO pathfinding: computing the watch point is
    // expensive and triggers are evaluated every tick. It only applies the cheap
    // role/combat/casting gate, and the action performs the search under its own
    // cooldown.
    class SethekkIkissWatchPointTrigger : public Trigger
    {
    public:
        SethekkIkissWatchPointTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Tanks: true once the explosion is over and the boss is loose or out of
    // melee reach, so the tank goes straight back in.
    class SethekkIkissReengageTrigger : public Trigger
    {
    public:
        SethekkIkissReengageTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Priests: true while the fight is on and some party member lacks the
    // renew HoT (health is deliberately ignored - the HoT must be rolling
    // before the explosion lands, even at full health). Since 2026-09-14 also
    // active during the explosion cast when the priest is already outside the
    // blast (safe healers keep casting; the escape owns bots inside it).
    class SethekkIkissRenewPartyTrigger : public Trigger
    {
    public:
        SethekkIkissRenewPartyTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Priests (2026-09-14): true during the explosion cast when the priest is
    // already outside the blast and some party member has no power word:
    // shield (Weakened Soul gate). Pre-casting an absorb before the impact
    // mitigates the blast entirely for that member - the post-impact generic
    // "party member low health" shields were always too late.
    class SethekkIkissShieldPartyTrigger : public Trigger
    {
    public:
        SethekkIkissShieldPartyTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Non-tanks: true after the explosion threat reset (or anytime in combat)
    // if Ikiss targets this non-tank bot and is not casting Arcane Explosion.
    class SethekkIkissAggroDropTrigger : public Trigger
    {
    public:
        SethekkIkissAggroDropTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };
}
