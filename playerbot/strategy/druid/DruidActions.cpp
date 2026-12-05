
#include "playerbot/playerbot.h"
#include "DruidActions.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/generic/PullStrategy.h"
#include "Groups/Group.h"
#include "Spells/SpellMgr.h"
#include "Spells/SpellAuras.h"

using namespace ai;

namespace
{
    bool HasFreshWildBuff(PlayerbotAI* ai, Unit* target)
    {
        return ai->HasFreshBuff("mark of the wild", target) || ai->HasFreshBuff("gift of the wild", target);
    }

    // Another druid's Mark/Gift that is at least as strong as the spell we
    // know cannot be replaced. Gift still "casts" (its explicit-target check
    // passes) and spends its mana, but bounces on that member, so a bot that
    // keeps targeting him loops cast -> drink forever (Ikpi with Gift II vs
    // Cassezo's Mark VIII, Karazhan 2026-11-26). Treat him as covered until
    // that aura runs out.
    bool HasStrongerForeignWildBuff(Player* bot, Unit* target, SpellEntry const* spell)
    {
        uint32 const markChain = sSpellMgr.GetFirstSpellInChain(1126);   // Mark of the Wild
        uint32 const giftChain = sSpellMgr.GetFirstSpellInChain(21849);  // Gift of the Wild
        int32 const ours = spell->EffectBasePoints[EFFECT_INDEX_0];
        for (auto const& entry : target->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* holder = entry.second;
            if (!holder || holder->GetCasterGuid() == bot->GetObjectGuid())
                continue;
            SpellEntry const* proto = holder->GetSpellProto();
            if (!proto)
                continue;
            uint32 const chain = sSpellMgr.GetFirstSpellInChain(proto->Id);
            if (chain != markChain && chain != giftChain)
                continue;
            if (proto->EffectBasePoints[EFFECT_INDEX_0] >= ours)
                return true;
        }
        return false;
    }

    NextAction** BearEngagementContinuers(PlayerbotAI* ai)
    {
        if (!ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT))
            return nullptr;

        // Queue through the normal engine so encounter/CC/stay multipliers
        // still control movement. Pulls approach spell range, not melee range.
        PullStrategy* pull = PullStrategy::Get(ai);
        if (pull && pull->HasPullStarted() && pull->HasTarget())
            return NextAction::array(0, new NextAction("reach pull", ACTION_MOVE + 2), nullptr);

        return NextAction::array(0, new NextAction("reach melee", ACTION_MOVE + 2), nullptr);
    }
}

Unit* ai::FindWildBuffGroupTarget(PlayerbotAI* ai, bool gift)
{
    Player* bot = ai->GetBot();
    Group* group = bot->GetGroup();
    if (!group || !bot->IsInWorld())
        return nullptr;

    char const* spellName = gift ? "gift of the wild" : "mark of the wild";
    uint32 const spellId = ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get();
    SpellEntry const* spell = sServerFacade.LookupSpellInfo(spellId);
    float range;
    if (!spell || !ai->GetSpellRange(spellName, &range))
        return nullptr;

    std::vector<Player*> missing;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (member && member->IsInWorld() && member->GetMap() == bot->GetMap() && member->IsAlive() &&
            bot->CanAssistSpell(member, spell) && !HasFreshWildBuff(ai, member) &&
            !HasStrongerForeignWildBuff(bot, member, spell))
            missing.push_back(member);
    }

    // Gift reaches the selected player's subgroup around that player.
    float const radius = spell->EffectRadiusIndex[EFFECT_INDEX_0]
        ? GetSpellRadius(sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[EFFECT_INDEX_0]))
        : GetSpellMaxRange(sSpellRangeStore.LookupEntry(spell->rangeIndex));
    Player* best = nullptr;
    unsigned bestCoverage = 0;
    for (Player* candidate : missing)
    {
        if (!bot->IsWithinDistInMap(candidate, range) || !bot->IsWithinLOSInMap(candidate))
            continue;

        unsigned subgroupMissing = 0, coverage = 0;
        for (Player* member : missing)
        {
            if (member->GetSubGroup() != candidate->GetSubGroup())
                continue;
            ++subgroupMissing;
            if (member == candidate || candidate->IsWithinDistInMap(member, radius))
                ++coverage;
        }
        if (!gift && subgroupMissing == 1)
            return candidate;
        if (gift && subgroupMissing > 1 && coverage > bestCoverage)
        {
            best = candidate;
            bestCoverage = coverage;
        }
    }
    return best;
}

Unit* CastWildBuffOnPartyAction::GetTarget()
{
    if (bot->GetGroup() || gift)
        return FindWildBuffGroupTarget(ai, gift);
    return BuffOnPartyAction::GetTarget();
}

bool CastWildBuffOnPartyAction::isUseful()
{
    Unit* target = GetTarget();
    if (!target)
    {
        GroupBotTrace::LogReason(ai, "wild_buff|" + GetSpellName(), "no_eligible_recipient", nullptr);
        return false;
    }
    if (HasFreshWildBuff(ai, target))
    {
        GroupBotTrace::LogReason(ai, "wild_buff|" + GetSpellName(), "already_covered", target);
        return false;
    }
    return CastSpellAction::isUseful();
}

bool CastWildBuffOnPartyAction::isPossible()
{
    if (CastSpellAction::isPossible())
        return true;
    if (GroupBotTrace::IsReasonTrace(ai))
    {
        Unit* target = GetTarget();
        SpellCastResult native = SPELL_CAST_OK;
        if (target && GetSpellID())
            ai->CanCastSpell(GetSpellName(), target, 0, nullptr, false, false, false, &native);
        GroupBotTrace::LogReason(ai, "wild_buff|" + GetSpellName(), GetSpellID() ? "cast_not_possible" : "spell_not_known",
            target, "native_result=" + std::to_string(native));
    }
    return false;
}

bool CastWildBuffOnPartyAction::Execute(Event& event)
{
    Unit* target = GetTarget();
    if (!target || HasFreshWildBuff(ai, target))
    {
        GroupBotTrace::LogReason(ai, "wild_buff|" + GetSpellName(),
            target ? "already_covered" : "no_eligible_recipient", target);
        return false;
    }

    bool const trace = GroupBotTrace::IsReasonTrace(ai);
    bool const refresh = trace && (ai->HasAura("mark of the wild", target) || ai->HasAura("gift of the wild", target));
    bool const cast = CastSpellAction::Execute(event);
    if (trace)
        GroupBotTrace::LogReason(ai, "wild_buff|" + GetSpellName(), cast ? "cast_started" : "cast_failed", target,
            refresh ? "need=refresh_due" : "need=missing_buff");
    return cast;
}

bool CastBearFormAction::Execute(Event& event)
{
    if (!CastBuffSpellAction::Execute(event))
        return false;

    // The core owns spell GCD enforcement. An instant form must not block
    // movement decisions for the entire spell recovery time.
    if (ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT))
        SetDuration(sPlayerbotAIConfig.reactDelay);
    return true;
}

NextAction** CastBearFormAction::getContinuers()
{
    return NextAction::merge(BearEngagementContinuers(ai), CastBuffSpellAction::getContinuers());
}

bool CastDireBearFormAction::Execute(Event& event)
{
    if (!CastBuffSpellAction::Execute(event))
        return false;

    if (ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT))
        SetDuration(sPlayerbotAIConfig.reactDelay);
    return true;
}

NextAction** CastDireBearFormAction::getContinuers()
{
    return NextAction::merge(BearEngagementContinuers(ai), CastBuffSpellAction::getContinuers());
}

bool CastFeralChargeBearAction::CanChargeTarget()
{
    if (!ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT))
        return true;

    Unit* target = GetTarget();
    if (!target || !target->IsInWorld() || !target->IsAlive() ||
        target->GetMap() != bot->GetMap() || !target->IsInCombat())
        return false;

    Unit* victim = target->GetVictim();
    if (!victim || victim == bot || !victim->IsAlive() || victim->GetTypeId() != TYPEID_PLAYER ||
        !PlayerbotAI::IsGroupMember(bot, victim))
        return false;

    return !ai->IsTank(static_cast<Player*>(victim));
}

bool CastFeralChargeBearAction::isPossible()
{
    // Impossible (rather than useless) retains the existing reach-melee
    // alternative for an ordinary opener or a target held by another tank.
    return CanChargeTarget() && CastReachTargetSpellAction::isPossible();
}

bool CastFeralChargeBearAction::Execute(Event& event)
{
    // Recheck the victim at execution, including explicit action commands.
    return CanChargeTarget() && CastReachTargetSpellAction::Execute(event);
}

bool CastCasterFormAction::isUseful()
{
    if (ai->IsTank(bot) && bot->IsInCombat())
    {
        std::list<ObjectGuid> const attackers = AI_VALUE(std::list<ObjectGuid>, "attackers");
        for (ObjectGuid const& guid : attackers)
        {
            Unit* attacker = ai->GetUnit(guid);
            if (attacker && attacker->IsAlive() && attacker->GetVictim() == bot)
                return false;
        }
    }

    return ai->HasAnyAuraOf(GetTarget(), "dire bear form", "bear form", "cat form", "travel form", "aquatic form", "flight form", "swift flight form", "moonkin form", "tree of life", NULL);
}

bool CastCasterFormAction::Execute(Event& event)
{
    ai->RemoveShapeshift();
    return true;
}

#ifdef MANGOSBOT_ONE
namespace
{
    bool NeedsEmergencyRegrowth(Unit* target)
    {
        return target && target->IsAlive() && target->GetHealthPercent() < sPlayerbotAIConfig.criticalHealth;
    }
}

bool CastRegrowthAction::isUseful()
{
    return (!bot->InBattleGround() && NeedsEmergencyRegrowth(GetTarget())) ?
        CastSpellAction::isUseful() : CastHealingSpellAction::isUseful();
}

bool CastRegrowthOnPartyAction::isUseful()
{
    return (!bot->InBattleGround() && NeedsEmergencyRegrowth(GetTarget())) ?
        CastSpellAction::isUseful() : HealPartyMemberAction::isUseful();
}

bool CastHealingTouchAction::isUseful()
{
    return (bot->InBattleGround() || bot->GetShapeshiftForm() != FORM_TREE) && CastHealingSpellAction::isUseful();
}

bool CastHealingTouchOnPartyAction::isUseful()
{
    return (bot->InBattleGround() || bot->GetShapeshiftForm() != FORM_TREE) && HealPartyMemberAction::isUseful();
}

bool CastSwiftmendAction::isUseful()
{
    return (ai->HasAura("rejuvenation", bot) || ai->HasAura("regrowth", bot)) && CastHealingSpellAction::isUseful();
}

bool CastTranquilityAction::isUseful()
{
    if (!CastAoeHealSpellAction::isUseful())
        return false;
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !bot->IsInGroup(member, true) || !bot->IsWithinDistInMap(member, 30.0f))
                continue;
            Spell const* channel = member->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
            if (channel && channel->getState() == SPELL_STATE_CHANNELING &&
                sSpellMgr.GetFirstSpellInChain(channel->m_spellInfo->Id) == 740)
                return false;
        }
    return true;
}

bool CastTreeFormAction::isUseful()
{
    if (bot->IsMounted() || bot->IsTaxiFlying())
        return false;
    ShapeshiftForm const form = bot->GetShapeshiftForm();
    if (!bot->IsInCombat() && (form == FORM_TRAVEL || form == FORM_AQUA || form == FORM_FLIGHT || form == FORM_FLIGHT_EPIC))
        return false;
    return CastBuffSpellAction::isUseful();
}

bool CastCasterFormUnlessTreeAction::isUseful()
{
    return bot->GetShapeshiftForm() != FORM_TREE && CastCasterFormAction::isUseful();
}
#endif
