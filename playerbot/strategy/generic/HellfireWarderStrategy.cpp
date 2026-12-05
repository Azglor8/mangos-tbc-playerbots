#include "playerbot/playerbot.h"
#include "HellfireWarderStrategy.h"
#include "HellfireWarderDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "Spells/SpellMgr.h"

using namespace ai;
using namespace ai::HellfireWarder;

bool HellfireWarderRainTrigger::IsActive() { return WarderRainDanger(ai) || WarderRainMoving(ai); }
bool HellfireWarderRainAction::isUseful() { return WarderRainDanger(ai) || WarderRainMoving(ai); }
bool HellfireWarderRainAction::isPossible() { return ai->CanMove(); }
bool HellfireWarderRainAction::Execute(Event&) { return WarderRainEscape(ai); }
bool HellfireWarderRainAction::ShouldReactionInterruptMovement() const { return !WarderRainMoving(ai); }

bool HellfireWarderInterruptTrigger::IsActive() { return GetWarderInterruptTarget(ai) != nullptr; }
bool HellfireWarderFocusTrigger::IsActive()
{
    Unit* focus = GetWarderFocus(ai);
    return focus && (focus != AI_VALUE(Unit*, "current target") || bot->GetVictim() != focus);
}

HellfireWarderInterruptAction::HellfireWarderInterruptAction(PlayerbotAI* ai) : CastSpellAction(ai,
    ai->GetBot()->getClass() == CLASS_WARRIOR ? "pummel" :
    ai->GetBot()->getClass() == CLASS_ROGUE ? "kick" :
    ai->GetBot()->getClass() == CLASS_MAGE ? "counterspell" :
    ai->GetBot()->getClass() == CLASS_WARLOCK ? "spell lock" : "earth shock")
{
    name = "hellfire warder interrupt";
}
Unit* HellfireWarderInterruptAction::GetTarget() { return GetWarderInterruptTarget(ai); }
bool HellfireWarderInterruptAction::ShouldReactionInterruptCast() const { return bot->getClass() != CLASS_WARLOCK; }
bool HellfireWarderInterruptAction::isUseful()
{
    std::string spell;
    Unit* warder = GetWarderInterruptTarget(ai, &spell);
    if (!warder || spell.empty()) return false;
    SetSpellName(spell);
    // Spell Lock is cast by the Felhunter: readiness was already proven against the pet.
    if (bot->getClass() == CLASS_WARLOCK) return true;
    return CastSpellAction::isUseful() && ai->CanCastSpell(GetSpellName(), warder, 0);
}
bool HellfireWarderInterruptAction::isPossible()
{
    if (bot->getClass() == CLASS_WARLOCK) return GetWarderInterruptTarget(ai) != nullptr;
    return CastSpellAction::isPossible();
}
bool HellfireWarderInterruptAction::Execute(Event& event)
{
    if (bot->getClass() != CLASS_WARLOCK) return CastSpellAction::Execute(event);
    std::string spell;
    Unit* warder = GetWarderInterruptTarget(ai, &spell);
    if (!warder || spell.empty()) return false;
    uint32 const id = context->GetValue<uint32>("spell id", spell)->Get();
    SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
    if (!info || !WarderClaimInterrupt(ai, info, warder)) return false;
    // PlayerbotAI::CastSpell hands pet spells to the Felhunter (CMSG_PET_ACTION).
    bool const accepted = ai->CastSpell(id, warder);
    WarderCompleteInterrupt(ai, info, warder, accepted);
    GroupBotTrace::LogReason(ai, "warder_pet_interrupt", accepted ? "spell_lock_sent" : "spell_lock_failed", warder,
        "spell=" + std::to_string(id));
    return accepted;
}

bool HellfireWarderFocusAction::isUseful()
{
    Unit* focus = GetWarderFocus(ai);
    return focus && (focus != AI_VALUE(Unit*, "current target") || bot->GetVictim() != focus);
}
bool HellfireWarderFocusAction::Execute(Event& event)
{
    Unit* focus = GetWarderFocus(ai);
    if (!focus) return false;
    bool const result = Attack(event.getOwner() ? event.getOwner() : GetMaster(), focus);
    GroupBotTrace::LogReason(ai, "warder_focus", result ? "attack_assigned" : "attack_refused", focus);
    return result;
}

bool HellfireWarderStageTrigger::IsActive() { return GetWarderStageTarget(ai) != nullptr; }

bool HellfireWarderStageAction::isUseful() { return GetWarderStageTarget(ai) != nullptr; }
bool HellfireWarderStageAction::Execute(Event&)
{
    float distance = 0;
    Unit* warder = GetWarderStageTarget(ai, &distance);
    if (!warder) return false;
    bool const moved = MoveTo(warder, distance);
    GroupBotTrace::LogReason(ai, "warder_stage", moved ? "walk_into_range" : "path_failed", warder,
        "stand=" + std::to_string(distance) + ";dist=" + std::to_string(bot->GetDistance(warder)));
    return moved;
}
