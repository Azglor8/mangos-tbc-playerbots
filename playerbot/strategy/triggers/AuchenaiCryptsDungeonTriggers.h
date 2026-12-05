#pragma once

#include "playerbot/strategy/triggers/DungeonTriggers.h"

namespace ai
{
    class AuchenaiCryptsStartFightTrigger : public Trigger
    {
    public:
        AuchenaiCryptsStartFightTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class AuchenaiCryptsEndFightTrigger : public Trigger
    {
    public:
        AuchenaiCryptsEndFightTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Healers and ranged damage: true while the bot has been pulled into the
    // melee bands around Shirrak, where Inhibit Magic applies 3-4 stacks
    // instead of 2 and the 12 yd Carnivorous Bite reaches it.
    //
    // Melee damage deliberately has no escape: they stand in and burn the boss.
    class ShirrakRangedSpacingTrigger : public Trigger
    {
    public:
        ShirrakRangedSpacingTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Tank: true while a group healer is inside the tight-room danger band
    // around Shirrak, so the tank repositions to the far side of the boss and
    // drags it away from the healer. This is the only lever that increases the
    // healer's distance, because the healer's own heal rotation outranks any
    // movement action it is given.
    class ShirrakTankSpacingTrigger : public Trigger
    {
    public:
        ShirrakTankSpacingTrigger(PlayerbotAI* ai);
        bool IsActive() override;

    private:
        // Edge detection only, so the "armed" diagnostic is printed once per
        // entry into the band instead of once per engine tick.
        bool m_wasArmed = false;
    };

    // Any role: a live Focus Fire NPC is close enough that its Fiery Blast
    // detonation will hit this bot. Instant 12 yd damage, so the only warning
    // is the 2 s Focus Fire aura and the visible NPC.
    class ShirrakFieryBlastTrigger : public Trigger
    {
    public:
        ShirrakFieryBlastTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Priest healers: true for the whole fight while some party member lacks
    // the renew HoT. Health is deliberately ignored - renew is instant, so it
    // should already be rolling before the pull and the bites land, not only
    // after someone drops.
    class ShirrakRenewPartyTrigger : public Trigger
    {
    public:
        ShirrakRenewPartyTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Melee self-healers (enhancement shaman / retribution paladin): true once
    // the Carnivorous Bite bleed has reached 3 stacks while the bot is still
    // inside the aura, so it leaves. Suppressed while a Focus Fire is close, so
    // it never runs out of the bleed and into the fire.
    class ShirrakBiteRetreatTrigger : public Trigger
    {
    public:
        ShirrakBiteRetreatTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // ...and true again once the same bot is OUT of the aura and still hurt,
    // so it tops itself up from safety before going back in.
    class ShirrakSelfHealTrigger : public Trigger
    {
    public:
        ShirrakSelfHealTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };
}
