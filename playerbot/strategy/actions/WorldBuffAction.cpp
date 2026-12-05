#include "playerbot/strategy/Action.h"
#include "WorldBuffAction.h"
#include "playerbot/AiFactory.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "GameEvents/GameEventMgr.h"
#include "Spells/SpellStacking.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "ChangeStrategyAction.h"

using namespace ai;

bool WorldBuffAction::Execute(Event& event)
{
    bool applied = false;
    for (uint32 wb : NeedWorldBuffs(bot))
    {
        if (ai->AddAura(bot, wb) && bot->HasAura(wb))
            applied = true;
    }

    // Back off so unapplicable or mutually-exclusive world buffs do not re-trigger every 5s.
    context->GetValue<time_t>("last spell cast time", "world buff")->Set(time(0));
    return applied;
}

std::vector<uint32> WorldBuffAction::NeedWorldBuffs(Unit* unit)
{
    std::vector<uint32> retVec;

    if (sPlayerbotAIConfig.worldBuffs.empty())
        return retVec;

    Player* plr = static_cast<Player*>(unit);
    bool kroshTank = GruulsLair::MaulgarMageBuffOverride(plr);
   
    FactionTemplateEntry const* humanFaction = sFactionTemplateStore.LookupEntry(1);
    uint32 factionId = PlayerbotAI::GetFactionReaction(unit->GetFactionTemplateEntry(), humanFaction) >= REP_NEUTRAL ? 1 : 2;

    auto const& cfg = sPlayerbotAIConfig;
    uint32 const arcaneFlask = PlayerbotAI::IsTank(plr) ? cfg.arcaneTankFlaskAura : cfg.arcaneFlaskAura;
    bool const fireGear = plr && plr->GetPlayerbotAI() && ChangeNonCombatStrategyAction::IsFireGearActive(plr->GetPlayerbotAI());
    for (auto& wb : cfg.worldBuffs)
    {
        if (wb.factionId != 0 && wb.factionId != factionId)
            continue;

        if (wb.classId != 0 && wb.classId != unit->getClass())
            continue;

        if (plr && wb.specId != 0 && wb.specId != (AiFactory::GetPlayerSpecTab(plr) + 1))
            continue;

        if (wb.minLevel != 0 && wb.minLevel > unit->GetLevel())
            continue;

        if (wb.maxLevel != 0 && wb.maxLevel < unit->GetLevel())
            continue;

        if (wb.eventId != 0 && !sGameEventMgr.IsActiveEvent(wb.eventId))
            continue;

        if (unit->HasAura(wb.spellId))
            continue;
        if (kroshTank && GruulsLair::MaulgarMageBuffReplaced(wb.spellId))
            continue;

        // nc +hydross gear: no world-buff flask may replace its Flask of Chromatic Wonder.
        if (!plr->m_arcaneLoadoutActive && !plr->m_arcaneLoadoutAuras.empty())
        {
            auto const* group = sSpellStacker.GetSpellGroupDataForSpell(wb.spellId);
            auto const* flask = sSpellStacker.GetSpellGroupDataForSpell(plr->m_arcaneLoadoutAuras.front());
            if (group && flask && (group->mask & flask->mask))
                continue;
        }

        // 2026-12-03: an nc +firegear warlock keeps its Flask of Fortification and Fisherman's Feast buff.
        if (fireGear)
        {
            auto const* spell = sSpellTemplate.LookupEntry<SpellEntry>(wb.spellId);
            auto const* food = sSpellTemplate.LookupEntry<SpellEntry>(Serpentshrine::FIREGEAR_FOOD_AURA);
            if (spell && food && spell->SpellIconID == food->SpellIconID && wb.spellId != Serpentshrine::FIREGEAR_FOOD_AURA)
                continue;
            auto const* group = sSpellStacker.GetSpellGroupDataForSpell(wb.spellId);
            auto const* flask = sSpellStacker.GetSpellGroupDataForSpell(Serpentshrine::FIREGEAR_FLASK_AURA);
            if (group && flask && (group->mask & flask->mask) && wb.spellId != Serpentshrine::FIREGEAR_FLASK_AURA)
                continue;
        }

        if (plr->m_arcaneLoadoutActive)
        {
            auto const* spell = sSpellTemplate.LookupEntry<SpellEntry>(wb.spellId);
            auto const* food = sSpellTemplate.LookupEntry<SpellEntry>(cfg.arcaneFoodAura);
            if (spell && food && spell->SpellIconID == food->SpellIconID && wb.spellId != cfg.arcaneFoodAura)
                continue;
            auto const* group = sSpellStacker.GetSpellGroupDataForSpell(wb.spellId);
            auto const* flask = arcaneFlask ? sSpellStacker.GetSpellGroupDataForSpell(arcaneFlask) : nullptr;
            if (group && flask && (group->mask & flask->mask) && wb.spellId != arcaneFlask)
                continue;
        }

        retVec.push_back(wb.spellId);
    }

    if (kroshTank)
        for (uint32 id : {17626u, 33257u})
            if (!unit->HasAura(id))
                retVec.push_back(id);
    return retVec;
}

