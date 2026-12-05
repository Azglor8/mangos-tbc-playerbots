#pragma once
#include <cstdint>

namespace ai
{
    namespace HunterShotTiming
    {
        // Let a due auto fire first. Otherwise fit the haste-adjusted cast with
        // a small server-tick margin. At extreme haste a completely clean slot
        // may not exist: use the first half of the cycle instead of starving.
        constexpr bool WaitForAuto(std::uint32_t remaining, std::uint32_t castTime,
                                   std::uint32_t interval)
        {
            return remaining == 0 ||
                (remaining < castTime + 100 &&
                 (interval > castTime + 100 || remaining <= interval / 2));
        }

        // 2026-11-26 TBC instant-shot weave (Beast Mastery). An instant shot
        // never delays Auto Shot (they carry DO_NOT_RESET_COMBAT_TIMERS); its
        // 1.5 s GCD only delays the next Steady Shot. So instants go where the
        // bot would otherwise stand holding for the auto.
        constexpr std::uint32_t HoldInstantMinMs = 250;  // shorter holds: just wait, then Steady
        constexpr std::uint32_t SlowWeaponMs = 1850;     // eWS above this leaves a dead GCD per cycle
        constexpr std::uint8_t MultiShotMinMana = 35;
        constexpr std::uint8_t AimedShotMinMana = 35;
        constexpr std::uint8_t ArcaneShotMinMana = 50;
        constexpr std::uint8_t MovingInstantMinMana = 30;

        // Multi-Shot has a 0.5 s cast on this core (SpellMgr adds 500 ms to
        // ranged-slot shots), so it is stationary only and is fitted against the
        // next auto exactly like Steady Shot. It never hits beside a target
        // under damage-breakable crowd control.
        constexpr bool MultiShotAllowed(bool moving, std::uint8_t manaPct, bool cleaveSafe,
                                        std::uint32_t remaining, std::uint32_t castTime,
                                        std::uint32_t interval)
        {
            return !moving && cleaveSafe && manaPct >= MultiShotMinMana &&
                !WaitForAuto(remaining, castTime, interval);
        }

        // Aimed Shot is instant on this server (2026-11-20 spell_template edit)
        // and out-hits Steady Shot, so it goes on cooldown whenever there is
        // mana. A stock 3 s Aimed Shot (castTime > 0) would clip autos: never.
        constexpr bool AimedShotAllowed(bool moving, std::uint8_t manaPct, std::uint32_t castTime)
        {
            return castTime == 0 &&
                manaPct >= (moving ? MovingInstantMinMana : AimedShotMinMana);
        }

        // Arcane Shot: always while moving (Steady cannot be cast); standing,
        // only to fill a Steady hold that is not about to end, or the dead GCD
        // of a slow weapon. Mana-gated so Steady never runs dry.
        constexpr bool ArcaneShotAllowed(bool moving, std::uint8_t manaPct, bool steadyHold,
                                         std::uint32_t remaining, std::uint32_t interval)
        {
            if (moving)
                return manaPct >= MovingInstantMinMana;
            if (manaPct < ArcaneShotMinMana)
                return false;
            return (steadyHold && remaining > HoldInstantMinMs) || interval > SlowWeaponMs;
        }
    }
}
