#pragma once

#include <string>

namespace ai
{
    // Pure rules for which reactions hold the internal (combat/non-combat) AI.
    // A reaction in progress normally suspends PlayerbotAI::UpdateAIInternal.
    // Every chat command is processed as a reaction, one per two AI updates,
    // so the Mangosbot AddOn's 8-command "<cmd> ?" burst (QuerySelectedBot on
    // PLAYER_TARGET_CHANGED) suspended the targeted bot's rotation for ~3 s
    // (Illhoof 2026-10-14: Bemvaen 3.2 s, Ikpi 2.9 s per target click).
    namespace ReactionPolicy
    {
        // "<command> ?" sent by a player only reports state back.
        inline bool IsStatusQuery(std::string const& param, bool fromPlayer)
        {
            return fromPlayer && param == "?";
        }

        // Status queries run alongside the internal AI unless the action
        // explicitly interrupts casting or movement.
        inline bool HoldsInternalAI(bool statusQuery, bool interruptsCast, bool interruptsMovement)
        {
            return !statusQuery || interruptsCast || interruptsMovement;
        }

        // A `cast bloodlust` order runs once as a reaction. A shaman mid-cast or on the global
        // cooldown failed it and the order was gone, so resto shamans ignored most of them
        // (Kazzak 2026-11-01). The order now overrides anything but a critical heal and keeps
        // retrying for LUST_ORDER_SECONDS.
        constexpr unsigned LUST_ORDER_SECONDS = 8;
        constexpr float LUST_TANK_CRITICAL_HP = 35.0f;  // Kazzak's swings take 35-45% of a bear
        enum class LustStep { Cast, WaitGcd, WaitHeal, Stop };

        inline bool IsLustSpell(unsigned spellId) { return spellId == 2825 || spellId == 32182; }

        inline bool LustHealCritical(float hp, bool isTank, float criticalHp)
        {
            return hp < (isTank ? LUST_TANK_CRITICAL_HP : criticalHp);
        }

        inline LustStep NextLustStep(bool ready, bool expired, bool healCritical, bool onGcd)
        {
            if (!ready || expired) return LustStep::Stop;
            if (healCritical) return LustStep::WaitHeal;
            return onGcd ? LustStep::WaitGcd : LustStep::Cast;
        }
    }
}
