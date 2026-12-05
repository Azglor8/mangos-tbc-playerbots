#include "playerbot/playerbot.h"
#include "SkullFocus.h"
#include "SkullFocusPolicy.h"
#include "TidewalkerTrash.h"
#include "RaidTrashCcHelpers.h"
#include "KarazhanDungeonHelpers.h"
#include "NetherspiteDungeonHelpers.h"
#include "NightbaneDungeonHelpers.h"
#include "PrinceDungeonHelpers.h"
#include "GruulsLairDungeonHelpers.h"
#include "MagtheridonDungeonHelpers.h"
#include "OutlandWorldBossHelpers.h"
#include "SerpentshrineHelpers.h"
#include "TempestKeepHelpers.h"
#include "OldHillsbradDungeonHelpers.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/GroupBotTrace.h"
#include "Spells/SpellMgr.h"

using namespace ai;
namespace P = ai::SkullFocusPolicy;

namespace
{
    // Map ids of the encounters checked in EncounterOwns (cheap early-out per map).
    constexpr uint32 MAP_OUTLAND = 530;
    constexpr uint32 MAP_KARAZHAN_ID = 532;
    constexpr uint32 MAP_MAGTHERIDON_ID = 544;
    constexpr uint32 MAP_SERPENTSHRINE_ID = 548;
    constexpr uint32 MAP_THE_EYE_ID = 550;
    constexpr uint32 MAP_OLD_HILLSBRAD = 560;
    constexpr uint32 MAP_GRUULS_LAIR_ID = 565;

    bool DealsDamage(SpellEntry const* spell)
    {
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            switch (spell->Effect[i])
            {
                case SPELL_EFFECT_SCHOOL_DAMAGE:
                case SPELL_EFFECT_HEALTH_LEECH:
                case SPELL_EFFECT_WEAPON_DAMAGE_NOSCHOOL:
                case SPELL_EFFECT_WEAPON_DAMAGE:
                case SPELL_EFFECT_NORMALIZED_WEAPON_DMG:
                case SPELL_EFFECT_WEAPON_PERCENT_DAMAGE:
                    return true;
                case SPELL_EFFECT_APPLY_AURA:
                    switch (spell->EffectApplyAuraName[i])
                    {
                        case SPELL_AURA_PERIODIC_DAMAGE:
                        case SPELL_AURA_PERIODIC_DAMAGE_PERCENT:
                        case SPELL_AURA_PERIODIC_LEECH:
                            return true;
                        default:
                            break;
                    }
                    break;
                default:
                    break;
            }
        }
        return false;
    }
}

Unit* SkullFocus::EngagedSkull(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!group)
        return nullptr;
    ObjectGuid const guid = group->GetTargetIcon(7);
    if (guid.IsEmpty())
        return nullptr;
    Unit* skull = ai->GetUnit(guid);
    if (!skull || !skull->IsInWorld() || !skull->IsAlive() || skull->GetMap() != bot->GetMap() ||
        !skull->IsInCombat() || !bot->CanAttack(skull) ||
        !bot->IsWithinDistInMap(skull, sPlayerbotAIConfig.sightDistance, false))
        return nullptr;
    return skull;
}

bool SkullFocus::EncounterOwns(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    switch (bot->GetMapId())
    {
        case MAP_KARAZHAN_ID:
            return Karazhan::GetNetherspiteEncounter(ai).active || Karazhan::GetAttumenEncounter(ai).active ||
                Karazhan::GetAranEncounter(ai).active || Karazhan::GetIllhoofEncounter(ai).active ||
                Karazhan::GetCuratorEncounter(ai).active || Karazhan::GetMaidenEncounter(ai).active ||
                Karazhan::GetNightbaneEncounter(ai).active || Karazhan::GetPrinceEncounter(ai).active;
        case MAP_GRUULS_LAIR_ID:
            return GruulsLair::GetGruulEncounter(ai).active || GruulsLair::GetMaulgarEncounter(ai).active;
        case MAP_MAGTHERIDON_ID:
            return Magtheridon::GetMagEncounter(ai).active;
        case MAP_OUTLAND:
            return OutlandWorldBoss::GetWorldBossEncounter(ai).active;
        case MAP_SERPENTSHRINE_ID:
        {
            Unit* target = nullptr;
            return Serpentshrine::EncounterTarget(ai, target);
        }
        case MAP_THE_EYE_ID:
        {
            Unit* target = nullptr;
            return TempestKeep::EncounterTarget(ai, target);
        }
        case MAP_OLD_HILLSBRAD:
            return OldHillsbrad::FindSkarlocFocusTarget(ai) != nullptr;
        default:
            return false;
    }
}

bool SkullFocus::AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target, std::string const& actionName)
{
    if (!ai || !spell || !sPlayerbotAIConfig.skullFocusEnabled)
        return true;
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInCombat() || bot->InArena() || bot->InBattleGround())
        return true;

    P::Input in;
    in.tank = PlayerbotAI::IsTank(bot);
    in.tanksIncluded = sPlayerbotAIConfig.skullFocusTanks;
    if (in.tank && !in.tanksIncluded)
        return true;

    // Explicit AoE roots (Consecration, Magma Totem, Multi-Shot, Seed...) are checked
    // before positivity inside IsCcBreakingAoeSpell; a few read as "positive".
    in.multiTarget = RaidTrashCc::IsCcBreakingAoeSpell(bot, spell, target);
    in.spreadAction = P::IsSpreadActionName(actionName);
    if (!in.multiTarget && !in.spreadAction)
        return true; // cheap exit: plain single-target spell

    in.positive = !in.multiTarget && IsPositiveSpell(spell, bot, target);
    std::string name = spell->SpellName[0];
    strToLower(name);
    in.escapeAoe = P::IsEscapeAoeName(name);
    in.damaging = DealsDamage(spell);

    // Before 2026-12-03: Unit* skull = EngagedSkull(ai);
    // Without a Skull a live Tidewalker Depth-Seer gets the same single-target rule.
    Unit* skull = EngagedSkull(ai);
    if (!skull && !in.tank)
        skull = TidewalkerTrash::EngagedHealer(ai);
    in.skullEngaged = skull != nullptr;
    in.targetIsSkull = skull && target == skull;
    if (P::Evaluate(in) == P::Verdict::Allow)
        return true;

    // Only now pay for the encounter scan: a boss / raid strategy may want this AoE.
    in.encounterOwns = EncounterOwns(ai);
    P::Verdict const verdict = P::Evaluate(in);
    if (verdict == P::Verdict::Allow)
        return true;

    GroupBotTrace::LogReason(ai, "skull_focus|" + actionName, P::ReasonOf(verdict), target,
        "skull=" + std::string(skull->GetName()) + ";spell=" + std::to_string(spell->Id));
    return false;
}
