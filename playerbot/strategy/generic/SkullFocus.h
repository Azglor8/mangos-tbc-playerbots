#pragma once
#include <string>

class Unit;
class PlayerbotAI; // global, never forward-declare it inside ai::
struct SpellEntry;

namespace ai
{

    // Skull focus (2026-11-29): while the group's Skull is alive and fighting, bots use
    // single-target spells only (no harmful AoE, no DoT spreading onto other attackers)
    // unless a boss / raid encounter strategy owns the fight. Rules: SkullFocusPolicy.h.
    // Config AiPlayerbot.SkullFocus.Enabled / .Tanks. Trace scope "skull_focus|<action>".
    namespace SkullFocus
    {
        // The group's Skull when it is alive, attackable, in combat and within sight range.
        Unit* EngagedSkull(PlayerbotAI* ai);
        // A boss / raid encounter strategy owns targeting and AoE (same encounters that
        // take precedence over the raid icon in DpsTargetValue).
        bool EncounterOwns(PlayerbotAI* ai);
        // False when the spell must not be cast under skull focus.
        bool AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target, std::string const& actionName);
    }
}
