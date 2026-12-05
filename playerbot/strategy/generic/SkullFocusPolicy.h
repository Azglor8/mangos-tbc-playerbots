#pragma once
#include <string>

// Pure skull-focus rules (2026-11-29), no server types, so
// contrib/tests/SkullFocusPolicyChecks.cpp can compile and verify them directly.
//
// When the group has a living, in-combat Skull (raid icon 7) the raid kills that one
// mob: bots use single-target spells only. Harmful multi-target spells (AoE, cleave,
// chain, Multi-Shot, totems such as Magma, Seed, ...) are refused, and so are damage
// DoTs spread onto another attacker ("corruption on attacker" etc.). Exceptions:
//   * a boss / raid encounter strategy owns the fight (it decides AoE itself),
//   * tanks, unless AiPlayerbot.SkullFocus.Tanks = 1 (their AoE holds loose mobs),
//   * defensive escape AoE with no real damage role (Frost Nova, Psychic Scream...),
//   * positive spells (AoE heals, buffs) are never touched.
namespace ai { namespace SkullFocusPolicy
{
    enum class Verdict
    {
        Allow,
        BlockAoe,      // harmful multi-target spell while Skull is up
        BlockSpread    // damage DoT sent to a non-Skull attacker while Skull is up
    };

    struct Input
    {
        bool enabled = true;          // AiPlayerbot.SkullFocus.Enabled
        bool skullEngaged = false;    // group Skull alive, hostile, in combat, near the bot
        bool encounterOwns = false;   // a boss / raid encounter strategy owns targeting and AoE
        bool tank = false;
        bool tanksIncluded = false;   // AiPlayerbot.SkullFocus.Tanks
        bool positive = false;        // heal / buff / friendly spell
        bool multiTarget = false;     // harmful AoE / cleave / chain / splash
        bool escapeAoe = false;       // defensive AoE (Frost Nova, Psychic Scream, ...)
        bool spreadAction = false;    // an "... on attacker" action (picks another attacker)
        bool damaging = false;        // the spell deals direct or periodic damage
        bool targetIsSkull = false;   // the spell's target is the Skull itself
    };

    inline Verdict Evaluate(Input const& in)
    {
        if (!in.enabled || !in.skullEngaged || in.encounterOwns || in.positive)
            return Verdict::Allow;
        if (in.tank && !in.tanksIncluded)
            return Verdict::Allow;
        if (in.multiTarget && !in.escapeAoe)
            return Verdict::BlockAoe;
        if (in.spreadAction && in.damaging && !in.targetIsSkull)
            return Verdict::BlockSpread;
        return Verdict::Allow;
    }

    // Defensive AoE kept under skull focus: control/escape tools whose damage is
    // incidental. Lower-case spell names (rank independent).
    inline bool IsEscapeAoeName(std::string const& lowerName)
    {
        return lowerName == "frost nova" || lowerName == "psychic scream" ||
            lowerName == "howl of terror" || lowerName == "intimidating shout" ||
            lowerName == "war stomp" || lowerName == "arcane torrent";
    }

    // Action names that select another attacker than the current target.
    inline bool IsSpreadActionName(std::string const& actionName)
    {
        static std::string const suffix = " on attacker";
        return actionName.size() > suffix.size() &&
            actionName.compare(actionName.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    inline char const* ReasonOf(Verdict v)
    {
        switch (v)
        {
            case Verdict::BlockAoe:    return "aoe_blocked";
            case Verdict::BlockSpread: return "dot_spread_blocked";
            default:                   return "allow";
        }
    }
} }
