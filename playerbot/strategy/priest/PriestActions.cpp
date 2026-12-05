
#include "playerbot/playerbot.h"
#include "PriestActions.h"
#include "PriestTriggers.h"
#include "PrayerOfHealingPolicy.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/HealCoordination.h"
#include "Spells/SpellMgr.h"

using namespace ai;

namespace
{
    PrayerOfHealingPolicy::Estimate EstimatePrayer(PlayerbotAI* ai, SpellEntry const* spell)
    {
        PrayerOfHealingPolicy::Estimate estimate;
        Player* priest = ai->GetBot();
        Group* group = priest->GetGroup();
        if (!group || !spell) return estimate;
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (spell->Effect[i] != SPELL_EFFECT_HEAL ||
                spell->EffectImplicitTargetA[i] != TARGET_ENUM_UNITS_PARTY_WITHIN_CASTER_RANGE)
                continue;
            auto const effect = SpellEffectIndex(i);
            float radius = spell->EffectRadiusIndex[i]
                ? GetSpellRadius(sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[i]))
                : GetSpellMaxRange(sSpellRangeStore.LookupEntry(spell->rangeIndex));
            priest->ApplySpellMod(spell->Id, SPELLMOD_RADIUS, radius, false);
            unsigned const castMs = unsigned(std::max<int32>(1, GetSpellCastTime(spell, priest)));
            bool const coordinated = HealCoordination::Enabled(ai);
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || !member->IsAlive() || !member->IsInWorld() ||
                    member->GetSubGroup() != priest->GetSubGroup() ||
                    !priest->CanAssistSpell(member, spell) ||
                    (member != priest && !priest->IsWithinDistInMap(member, radius)))
                    continue;
                // Match party target mode, but do not let incidental pet
                // healing justify spending a full mana/cast-time group heal.
                float const base = float(priest->CalculateSpellEffectValue(member, spell, effect, nullptr, true, false));
                float const missing = float(member->GetMaxHealth() - member->GetHealth());
                float const incoming = coordinated && missing > 0.0f
                    ? HealCoordination::IncomingHeals(ai, member, castMs).amount : 0.0f;
                estimate.Add(missing, incoming, base);
            }
            break;
        }
        return estimate;
    }
}

bool CastPrayerOfHealingAction::isPossible()
{
    // The strategy engine queues the direct-heal alternative for an impossible
    // cast, not an unneeded action. Keep the ordinary usefulness and safety gates.
    if (!EstimatePrayer(ai, sServerFacade.LookupSpellInfo(GetSpellID())).WorthCasting())
        return false;
    return CastSpellAction::isPossible();
}

bool CastPrayerOfHealingAction::Execute(Event& event)
{
    auto const estimate = EstimatePrayer(ai, sServerFacade.LookupSpellInfo(GetSpellID()));
    if (!estimate.WorthCasting()) return false;
    if (!CastSpellAction::Execute(event)) return false;
    GroupBotTrace::LogReason(ai, "prayer_of_healing", "subgroup_heal_worth_casting", bot,
        "wounded_players=" + std::to_string(estimate.wounded) +
        ";base_heal_equivalents=" + std::to_string(estimate.healEquivalents));
    return true;
}

// 2026-11-27: a lower heal is outranked once a stronger heal of the same school is known
// (Heal rank 4 by Greater Heal; Lesser Heal rank 3 by Heal, Greater Heal or Flash Heal).
// Priests below level 40 / 20 still use Heal / Lesser Heal as before.
bool ai::PriestHealOutranked(PlayerbotAI* ai, std::string const& spell)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    if (spell == "lesser heal")
        return AI_VALUE2(uint32, "spell id", "heal") || AI_VALUE2(uint32, "spell id", "greater heal") ||
            AI_VALUE2(uint32, "spell id", "flash heal");
    if (spell == "heal")
        return AI_VALUE2(uint32, "spell id", "greater heal") != 0;
    return false;
}

Unit* CastPrayerOfMendingOnTankAction::GetTarget()
{
    return FindPrayerOfMendingTank(ai);
}
