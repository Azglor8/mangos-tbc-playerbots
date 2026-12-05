#include "playerbot/playerbot.h"
#include "ShatteredHallsDungeonHelpers.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "AI/BaseAI/UnitAI.h"
#include "Movement/MoveSpline.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "playerbot/strategy/values/ThreatValues.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/RtiTargetValue.h"
#include "Spells/Spell.h"
#include "Spells/SpellMgr.h"

using namespace ai;

namespace
{
    bool IsShadowFissureEntry(uint32 entry)
    {
        return entry == ShatteredHalls::NPC_LESSER_SHADOW_FISSURE ||
            entry == ShatteredHalls::NPC_LESSER_SHADOW_FISSURE_H ||
            entry == ShatteredHalls::NPC_WILD_SHADOW_FISSURE ||
            entry == ShatteredHalls::NPC_WILD_SHADOW_FISSURE_H;
    }
}

Unit* ShatteredHalls::FindBoss(PlayerbotAI* ai, uint32 entry, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_SHATTERED_HALLS)
        return nullptr;

    const std::list<ObjectGuid> attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    for (const ObjectGuid& guid : attackers)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && unit->GetEntry() == entry && bot->IsWithinDistInMap(unit, range))
            return unit;
    }

    const std::list<ObjectGuid> possibleTargets =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    for (const ObjectGuid& guid : possibleTargets)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && unit->GetEntry() == entry && bot->IsWithinDistInMap(unit, range))
            return unit;
    }

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
    Cell::VisitAllObjects(bot, searcher, range);

    for (Unit* unit : creatures)
    {
        if (unit && unit->IsAlive())
            return unit;
    }

    return nullptr;
}

Creature* ShatteredHalls::FindNearestShadowFissure(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_SHATTERED_HALLS)
        return nullptr;

    // Fissure trigger creatures are passive and never attackable; they must be
    // discovered with a plain entry search without target-validity filtering.
    Creature* nearest = nullptr;
    float nearestDistance = range;
    for (uint32 entry : { NPC_LESSER_SHADOW_FISSURE, NPC_LESSER_SHADOW_FISSURE_H,
                          NPC_WILD_SHADOW_FISSURE, NPC_WILD_SHADOW_FISSURE_H })
    {
        std::list<Unit*> creatures;
        MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, range);
        MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(creatures, check);
        Cell::VisitAllObjects(bot, searcher, range);

        for (Unit* unit : creatures)
        {
            if (!unit || !unit->IsAlive())
                continue;

            const float distance = bot->GetDistance(unit);
            if (!nearest || distance < nearestDistance)
            {
                nearest = dynamic_cast<Creature*>(unit);
                nearestDistance = distance;
            }
        }
    }

    return nearest;
}

bool ShatteredHalls::IsBotInShadowFissureDanger(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return false;

    Creature* fissure = FindNearestShadowFissure(ai);
    return fissure && bot->GetDistance(fissure) < FISSURE_DANGER_DISTANCE;
}

bool ShatteredHalls::IsDamagedByShadowFissure(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_SHATTERED_HALLS)
        return false;

    // Damage recognition: a fissure that already damaged the bot shows up in
    // the attackers list even though it can never be targeted back. This is
    // the second of the two accepted signals ("standing in it" is proximity).
    const std::list<ObjectGuid> attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
    for (const ObjectGuid& guid : attackers)
    {
        Unit* unit = ai->GetUnit(guid);
        if (unit && unit->IsAlive() && IsShadowFissureEntry(unit->GetEntry()))
            return true;
    }

    return false;
}

bool ShatteredHalls::IsCastingDarkSpin(Unit* nethekurse)
{
    if (!nethekurse)
        return false;

    auto isDarkSpin = [](Spell* spell)
    {
        if (!spell || !spell->m_spellInfo)
            return false;
        return spell->m_spellInfo->Id == SPELL_DARK_SPIN;
    };

    return isDarkSpin(nethekurse->GetCurrentSpell(CURRENT_GENERIC_SPELL)) ||
        isDarkSpin(nethekurse->GetCurrentSpell(CURRENT_CHANNELED_SPELL)) ||
        nethekurse->HasAura(SPELL_DARK_SPIN);
}

bool ShatteredHalls::IsNethekurseDarkSpinThreatExempt(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    // Melee/tanks must keep evacuating. Ranged damage can finish this channel
    // instead of waiting for threat from a tank who cannot safely re-engage.
    return bot && bot->IsInWorld() && bot->GetMapId() == MAP_SHATTERED_HALLS &&
        target && target->IsInWorld() && target->IsAlive() && target->IsInCombat() &&
        target->GetMap() == bot->GetMap() && target->GetEntry() == NPC_GRAND_WARLOCK_NETHEKURSE &&
        ai->HasStrategy("nethekurse", BotState::BOT_STATE_COMBAT) &&
        ai->IsRanged(bot) && !ai->IsTank(bot) && IsCastingDarkSpin(target) &&
        bot->GetDistance(target) >= DARK_SPIN_DANGER_DISTANCE && !IsBotInShadowFissureDanger(ai);
}

bool ShatteredHalls::IsBurningMaulActive(Unit* omrogg)
{
    if (!omrogg)
        return false;

    auto isBurningMaul = [](Spell* spell)
    {
        if (!spell || !spell->m_spellInfo)
            return false;
        uint32 const id = spell->m_spellInfo->Id;
        return id == SPELL_BURNING_MAUL || id == SPELL_BURNING_MAUL_H;
    };

    return isBurningMaul(omrogg->GetCurrentSpell(CURRENT_GENERIC_SPELL)) ||
        omrogg->HasAura(SPELL_BURNING_MAUL) ||
        omrogg->HasAura(SPELL_BURNING_MAUL_H);
}

bool ShatteredHalls::IsBladeDancing(Unit* kargath)
{
    if (!kargath)
        return false;

    auto isBladeDanceSpell = [](Spell* spell)
    {
        if (!spell || !spell->m_spellInfo)
            return false;
        uint32 const id = spell->m_spellInfo->Id;
        return id == SPELL_BLADE_DANCE_TARGETING || id == SPELL_BLADE_DANCE;
    };

    // The server's dance is a scripted charge sequence. Its triggered whirls
    // need not leave a persistent aura/current cast between destinations.
    if (kargath->GetTypeId() == TYPEID_UNIT && kargath->GetEntry() == NPC_WARCHIEF_KARGATH_BLADEFIST &&
        static_cast<Creature*>(kargath)->AI() && static_cast<Creature*>(kargath)->AI()->GetCombatScriptStatus())
        return true;
    return isBladeDanceSpell(kargath->GetCurrentSpell(CURRENT_GENERIC_SPELL)) ||
        kargath->HasAura(SPELL_BLADE_DANCE);
}

bool ShatteredHalls::IsBotInDarkSpinDanger(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return false;

    Unit* nethekurse = FindBoss(ai, NPC_GRAND_WARLOCK_NETHEKURSE);
    return nethekurse && IsCastingDarkSpin(nethekurse) &&
        bot->GetDistance(nethekurse) < DARK_SPIN_DANGER_DISTANCE;
}

bool ShatteredHalls::IsBotInBladeDanceDanger(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return false;

    Unit* kargath = FindBoss(ai, NPC_WARCHIEF_KARGATH_BLADEFIST);
    return kargath && IsBladeDancing(kargath) &&
        bot->GetDistance(kargath) < BLADE_DANCE_DANGER_DISTANCE;
}

bool ShatteredHalls::IsKargathArenaPoint(float x, float y)
{
    return std::isfinite(x) && std::isfinite(y) && x >= KARGATH_MIN_X && x <= KARGATH_MAX_X &&
        std::abs(y - KARGATH_HOME_Y) <= 22.0f;
}

bool ShatteredHalls::IsKargathPickupPoint(float x, float y)
{
    float dx = x - KARGATH_HOME_X, dy = y - KARGATH_HOME_Y;
    return IsKargathArenaPoint(x, y) && dx * dx + dy * dy <= KARGATH_PICKUP_RADIUS * KARGATH_PICKUP_RADIUS;
}

// 2026-11-19: reinforcements run in from the doors 40-60 yd away. Picking them
// there made the tank drop Kargath and wait at the room edge (x=258) for ~20 s,
// out of healer range. An add only counts once it is inside the room or already
// next to the tank.
bool ShatteredHalls::KargathAddInReach(float addX, float addY, float tankX, float tankY)
{
    if (!std::isfinite(addX) || !std::isfinite(addY)) return false;
    return IsKargathArenaPoint(addX, addY) ||
        (std::isfinite(tankX) && std::isfinite(tankY) && std::hypot(addX - tankX, addY - tankY) <= KARGATH_ADD_REACH);
}

// 2026-11-19: pull a support point toward its anchor so it never sits beyond
// `limit`. Both ends are inside the (convex) room, so the result is too.
void ShatteredHalls::KargathSupportRangePoint(float anchorX, float anchorY, float limit, float& x, float& y)
{
    if (!std::isfinite(anchorX) || !std::isfinite(anchorY) || !(limit > 0.0f)) return;
    float const dx = x - anchorX, dy = y - anchorY;
    float const distance = std::sqrt(dx * dx + dy * dy);
    if (distance <= limit) return;
    x = anchorX + dx / distance * limit;
    y = anchorY + dy / distance * limit;
}

// 2026-11-19: healers anchor on the living tank (heal range), ranged DPS on
// Kargath (spell range). Before this the far-side guide slots ignored where the
// fight actually was: the tank died 39.8 yd from the paladin, the warlock idled
// 42 yd from the boss.
bool ShatteredHalls::KargathSupportAnchor(PlayerbotAI* ai, float& anchorX, float& anchorY, float& limit)
{
    Unit* boss = FindActiveKargath(ai);
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!boss || !bot || PlayerbotAI::IsTank(bot)) return false;
    if (PlayerbotAI::IsHeal(bot))
    {
        Unit* anchor = nullptr;
        Player* victim = boss->GetVictim() ? boss->GetVictim()->GetBeneficiaryPlayer() : nullptr;
        if (victim && victim->IsAlive() && PlayerbotAI::IsTank(victim)) anchor = victim;
        if (!anchor && bot->GetGroup())
            for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (member && member != bot && member->IsAlive() && member->IsInWorld() &&
                    member->GetMapId() == bot->GetMapId() && PlayerbotAI::IsTank(member)) { anchor = member; break; }
            }
        if (!anchor) anchor = boss;
        anchorX = anchor->GetPositionX(); anchorY = anchor->GetPositionY();
        limit = KARGATH_HEAL_RANGE;
        return true;
    }
    if (!ai->IsRanged(bot)) return false;
    anchorX = boss->GetPositionX(); anchorY = boss->GetPositionY();
    limit = std::max(BLADE_DANCE_DANGER_DISTANCE + 3.0f, ai->GetRange("spell") - 2.0f);
    return true;
}

Unit* ShatteredHalls::FindActiveKargath(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsAlive() || !bot->IsInWorld() || bot->IsBeingTeleported() ||
        bot->GetMapId() != MAP_SHATTERED_HALLS)
        return nullptr;
    Unit* boss = FindBoss(ai, NPC_WARCHIEF_KARGATH_BLADEFIST);
    return boss && boss->IsInCombat() ? boss : nullptr;
}

Unit* ShatteredHalls::SelectKargathTarget(PlayerbotAI* ai)
{
    Unit* boss = FindActiveKargath(ai);
    if (!boss) return nullptr;
    Player* bot = ai->GetBot();
    if (PlayerbotAI::IsHeal(bot)) return nullptr;
    bool tank = PlayerbotAI::IsTank(bot);
    if (!tank) return boss;
    Unit* best = nullptr;
    float bestScore = -1.0f;
    // Search from the boss: all members see the same local candidate set.
    for (uint32 entry : {NPC_SHATTERED_HAND_ASSASSIN, NPC_KARGATH_HEATHEN_GUARD,
                        NPC_KARGATH_REAVER_GUARD, NPC_KARGATH_SHARPSHOOTER_GUARD})
    {
        std::list<Unit*> units;
        MaNGOS::AllCreaturesOfEntryInRangeCheck check(boss, entry, 100.0f);
        MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(units, check);
        Cell::VisitAllObjects(boss, searcher, 100.0f);
        for (Unit* add : units)
        {
            if (!add || !add->IsAlive() || !add->IsInCombat() || !add->GetVictim() ||
                !bot->CanAttack(add) || !PossibleAttackTargetsValue::IsValid(add, bot, 100.0f, false, false) ||
                std::abs(add->GetPositionY() - KARGATH_HOME_Y) > 35.0f)
                continue;
            // 2026-11-19: stay on Kargath until the add has actually entered
            // the room (or reached the tank); see KargathAddInReach.
            if (!KargathAddInReach(add->GetPositionX(), add->GetPositionY(), bot->GetPositionX(), bot->GetPositionY()))
                continue;
            // Group-victim validation below establishes encounter engagement.
            // Do not require personal tank threat before rescuing a teammate.
            // Reserve configured CC markers, even before their CC lands.
            // Fear and unmarked player-cast CC are protected as well.
            if (IsKargathCcProtected(ai, add)) continue;
            Player* victim = add->GetVictim()->GetBeneficiaryPlayer();
            if (!victim || (victim != bot && (!bot->GetGroup() || !bot->GetGroup()->IsMember(victim->GetObjectGuid()))))
                continue;
            bool const rescue = victim != bot && !PlayerbotAI::IsTank(victim);
            // Collect loose adds across the safe room, then finish adds already
            // on the tank with single-target damage. Boss threat never vetoes pickup.
            Unit* current = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
            float score = (rescue ? 2000.0f : 0.0f) + (current == add ? 150.0f : 0.0f) +
                (PlayerbotAI::IsHeal(victim) ? 400.0f : (!PlayerbotAI::IsTank(victim) ? 200.0f : 0.0f)) +
                (100.0f - add->GetHealthPercent());
            if (!best || score > bestScore || (score == bestScore && add->GetObjectGuid() < best->GetObjectGuid()))
            {
                best = add;
                bestScore = score;
            }
        }
    }
    // Rescue always wins. Once adds are secured, replenish the boss lead so
    // the DPS threat stop cannot stall the fight while we finish tanked adds.
    if (best && best->GetVictim()->GetBeneficiaryPlayer() != bot &&
        !PlayerbotAI::IsTank(best->GetVictim()->GetBeneficiaryPlayer())) return best;
    if (KargathBossNeedsThreat(ai)) return boss;
    return best ? best : boss;
}

bool ShatteredHalls::KargathBossNeedsThreat(PlayerbotAI* ai)
{
    Unit* boss = FindActiveKargath(ai);
    if (!boss || IsBladeDancing(boss)) return false;
    Player* bot = ai->GetBot();
    Player* victim = boss->GetVictim() ? boss->GetVictim()->GetBeneficiaryPlayer() : nullptr;
    if (!victim || !PlayerbotAI::IsTank(victim)) return true;
    // GetTankThreat excludes the evaluating bot; use this tank's own threat.
    float const tankThreat = ThreatValue::GetThreat(bot, boss);
    bool const rebuilding = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get() == boss;
    float const limit = rebuilding ? 0.85f : 0.90f;
    if (!std::isfinite(tankThreat) || tankThreat <= 0.0f) return true;
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || !member->IsAlive() || !member->IsInWorld() ||
                member->GetMapId() != bot->GetMapId()) continue;
            if (member != bot && !PlayerbotAI::IsTank(member) &&
                !KargathThreatBelow(ThreatValue::GetThreat(member, boss), tankThreat, limit)) return true;
            if (member->GetPet() &&
                !KargathThreatBelow(sServerFacade.GetThreatManager(boss).getThreat(member->GetPet()), tankThreat, limit)) return true;
        }
    return false;
}

bool ShatteredHalls::KargathBossThreatSafe(PlayerbotAI* ai, Unit* target)
{
    if (!target || target != FindActiveKargath(ai) || PlayerbotAI::IsTank(ai->GetBot())) return true;
    float const tankThreat = ThreatValue::GetTankThreat(ai, target);
    Player* bot = ai->GetBot();
    if (!IsBladeDancing(target))
    {
        Player* victim = target->GetVictim() ? target->GetVictim()->GetBeneficiaryPlayer() : nullptr;
        if (!victim || !PlayerbotAI::IsTank(victim)) return false;
    }
    return KargathThreatBelow(ThreatValue::GetThreat(bot, target), tankThreat, 0.95f) &&
        (!bot->GetPet() || KargathThreatBelow(sServerFacade.GetThreatManager(target).getThreat(bot->GetPet()), tankThreat, 0.95f));
}

bool ShatteredHalls::KargathThreatBelow(float threat, float tankThreat, float limit)
{
    return std::isfinite(threat) && std::isfinite(tankThreat) && tankThreat > 0.0f && threat < tankThreat * limit;
}

bool ShatteredHalls::KargathHasBossDamage(PlayerbotAI* ai)
{
    Unit* boss = FindActiveKargath(ai);
    if (!boss) return false;
    Player* bot = ai->GetBot();
    for (Unit* actor : {static_cast<Unit*>(bot), static_cast<Unit*>(bot->GetPet())})
    {
        if (!actor) continue;
        if (actor->GetVictim() == boss) return true;
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL})
        {
            Spell* spell = actor->GetCurrentSpell(type);
            if (spell && spell->m_targets.getUnitTargetGuid() == boss->GetObjectGuid() &&
                !IsPositiveSpell(spell->m_spellInfo, actor, boss)) return true;
        }
    }
    return false;
}

void ShatteredHalls::KargathStopBossDamage(PlayerbotAI* ai)
{
    Unit* boss = FindActiveKargath(ai);
    if (!boss) return;
    Player* bot = ai->GetBot();
    for (Unit* actor : {static_cast<Unit*>(bot), static_cast<Unit*>(bot->GetPet())})
    {
        if (!actor) continue;
        if (actor->GetVictim() == boss) actor->AttackStop();
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL, CURRENT_AUTOREPEAT_SPELL})
        {
            Spell* spell = actor->GetCurrentSpell(type);
            if (spell && spell->m_targets.getUnitTargetGuid() == boss->GetObjectGuid() &&
                !IsPositiveSpell(spell->m_spellInfo, actor, boss)) actor->InterruptSpell(type, false);
        }
    }
}

void ShatteredHalls::KargathTankApproachPoint(float targetX, float targetY, float& x, float& y)
{
    if (!std::isfinite(targetX) || !std::isfinite(targetY)) { x = KARGATH_HOME_X; y = KARGATH_HOME_Y; return; }
    float dx = KARGATH_HOME_X - targetX, dy = KARGATH_HOME_Y - targetY;
    float length = std::sqrt(dx * dx + dy * dy);
    x = std::clamp(targetX + (length > 0.01f ? dx / length * 1.5f : 1.5f), KARGATH_MIN_X + 2.0f, KARGATH_MAX_X - 2.0f);
    y = std::clamp(targetY + (length > 0.01f ? dy / length * 1.5f : 0.0f), KARGATH_HOME_Y - 20.0f, KARGATH_HOME_Y + 20.0f);
}

bool ShatteredHalls::IsKargathCcProtected(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai->GetBot();
    if (!target) return false;
    if (sServerFacade.IsFeared(target) || PossibleAttackTargetsValue::HasBreakableCC(target, bot) ||
        PossibleAttackTargetsValue::HasUnBreakableCC(target, bot)) return true;
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
            if (!memberAi) continue;
            int index = RtiTargetValue::GetRtiIndex(memberAi->GetAiObjectContext()->GetValue<std::string>("rti cc")->Get());
            if (index >= 0 && group->GetTargetIcon(index) == target->GetObjectGuid()) return true;
        }
    return false;
}

void ShatteredHalls::KargathSupportPoint(uint32 slot, uint32 count, float radius, float& x, float& y)
{
    float const angle = M_PI_F + float(slot) * 2.0f * M_PI_F / float(std::max(1u, count));
    x = KARGATH_HOME_X + radius * std::cos(angle);
    y = KARGATH_HOME_Y + radius * std::sin(angle);
}

void ShatteredHalls::KargathSupportGuide(uint32 slot, uint32 count, float& x, float& y)
{
    // Interpolate the supplied far-side guide positions for the actual number
    // of supports. Route/spacing/range checks may choose nearby positions.
    float const t = count <= 1 ? 1.0f : 2.0f * float(slot) / float(count - 1);
    float const xs[] = {208.1974f, 207.3486f, 217.9254f};
    float const ys[] = {-101.7807f, -83.0754f, -64.8304f};
    uint32 const segment = t < 1.0f ? 0 : 1;
    float const blend = std::min(1.0f, std::max(0.0f, t - float(segment)));
    x = xs[segment] + (xs[segment + 1] - xs[segment]) * blend;
    y = ys[segment] + (ys[segment + 1] - ys[segment]) * blend;
}

bool ShatteredHalls::KargathPosition(PlayerbotAI* ai, float& x, float& y)
{
    Unit* boss = FindActiveKargath(ai);
    if (!boss) return false;
    Player* bot = ai->GetBot();
    bool support = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
    x = KARGATH_HOME_X + 2.0f;
    // Stable slots by group order avoid bunching every caster onto one point.
    uint32 slot = 0, count = 0;
    if (bot->GetGroup())
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member && !PlayerbotAI::IsTank(member) && (PlayerbotAI::IsHeal(member) || ai->IsRanged(member)))
            {
                if (member == bot) slot = count;
                ++count;
            }
        }
    y = KARGATH_HOME_Y;
    if (support) KargathSupportGuide(slot, count, x, y);
    if (IsBladeDancing(boss))
    {
        // Hold an already safe position during dance; bounded escape owns
        // movement when in danger instead of chasing the dancing boss.
        x = bot->GetPositionX(); y = bot->GetPositionY();
        if (IsKargathArenaPoint(x, y)) return true;
        x = 214.0f; y = KARGATH_HOME_Y;
        return true;
    }
    if (support)
    {
        // Rear assassins can reach the support slots without crossing the tank.
        // Carry an active pursuer into the pickup disk instead of fleeing back
        // to the rear spawn or requiring the tank to abandon the boss.
        for (uint32 entry : {NPC_SHATTERED_HAND_ASSASSIN, NPC_KARGATH_HEATHEN_GUARD,
                            NPC_KARGATH_REAVER_GUARD, NPC_KARGATH_SHARPSHOOTER_GUARD})
        {
            std::list<Unit*> units;
            MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, 60.0f);
            MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(units, check);
            Cell::VisitAllObjects(bot, searcher, 60.0f);
            for (Unit* add : units)
                if (add && add->IsAlive() && add->IsInCombat() && add->GetVictim() &&
                    add->GetVictim()->GetBeneficiaryPlayer() == bot &&
                    PossibleAttackTargetsValue::IsValid(add, bot, 100.0f))
                {
                    if (IsKargathCcProtected(ai, add)) continue;
                    KargathSupportPoint(slot, count, 9.0f, x, y);
                    return true;
                }
        }
        // 2026-11-19: keep the guide slot within heal/spell range of where the
        // fight actually is.
        float ax, ay, limit;
        if (KargathSupportAnchor(ai, ax, ay, limit)) KargathSupportRangePoint(ax, ay, limit, x, y);
    }
    if (!support)
    {
        Unit* target = SelectKargathTarget(ai);
        // Before (2026-11-19): melee DPS only followed a boss inside the 10 yd
        // pickup disk and otherwise parked at home, 20 yd from a boss the tank
        // had moved (generic "reach melee" is zeroed in this fight).
        // if (target && (PlayerbotAI::IsTank(bot) || IsKargathPickupPoint(target->GetPositionX(), target->GetPositionY())))
        // After: melee follow their target anywhere; the point is clamped inside the room below.
        if (target)
        {
            // Stand on the home-facing side of the target, within melee range.
            float dx = KARGATH_HOME_X - target->GetPositionX();
            float dy = KARGATH_HOME_Y - target->GetPositionY();
            float length = std::sqrt(dx * dx + dy * dy);
            x = target->GetPositionX() + (length > 0.01f ? dx / length * 1.5f : 1.5f);
            y = target->GetPositionY() + (length > 0.01f ? dy / length * 1.5f : 0.0f);
            // Before (2026-11-19): only the tank's point was clamped into the room.
            // if (PlayerbotAI::IsTank(bot)) KargathTankApproachPoint(target->GetPositionX(), target->GetPositionY(), x, y);
            KargathTankApproachPoint(target->GetPositionX(), target->GetPositionY(), x, y);
        }
    }
    return true;
}

bool ShatteredHalls::KargathNeedsPosition(PlayerbotAI* ai)
{
    float x, y;
    if (!KargathPosition(ai, x, y)) return false;
    Player* bot = ai->GetBot();
    MovementGeneratorType motion = bot->GetMotionMaster()->GetCurrentMovementGeneratorType();
    if (motion == CHASE_MOTION_TYPE || motion == FOLLOW_MOTION_TYPE) return true;
    if (!IsKargathArenaPoint(bot->GetPositionX(), bot->GetPositionY())) return true;
    float dx = bot->GetPositionX() - x, dy = bot->GetPositionY() - y;
    // Before (2026-11-19):
    // bool const guide = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot)) && x < KARGATH_HOME_X - 10.0f;
    // After: range-adjusted support slots may lie on the near side; only the
    // 9 yd pursuer-delivery slots (inside the pickup disk) keep the strict tolerance.
    bool const support = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
    bool const guide = support && !IsKargathPickupPoint(x, y);
    // A support that has drifted out of range of its anchor must move even when
    // it is still within the loose 9 yd slot tolerance.
    float ax, ay, limit;
    if (guide && !IsBladeDancing(FindActiveKargath(ai)) && KargathSupportAnchor(ai, ax, ay, limit) &&
        std::hypot(bot->GetPositionX() - ax, bot->GetPositionY() - ay) > limit + 4.0f)
    {
        if (bot->movespline->Finalized()) return true;
        auto end = bot->movespline->FinalDestination();
        if (std::hypot(end.x - ax, end.y - ay) > limit + 4.0f) return true;
    }
    if (!bot->movespline->Finalized())
    {
        auto end = bot->movespline->FinalDestination();
        if (!IsKargathArenaPoint(end.x, end.y)) return true;
        // Owned routes may collect adds across the room but never leave it.
        Unit* cc = ai->GetAiObjectContext()->GetValue<Unit*>("rti cc target")->Get();
        if (cc && cc->IsAlive() && cc->GetMap() == bot->GetMap() &&
            std::hypot(end.x - cc->GetPositionX(), end.y - cc->GetPositionY()) + 1.0f <
                std::hypot(bot->GetPositionX() - cc->GetPositionX(), bot->GetPositionY() - cc->GetPositionY())) return false;
        if (IsBladeDancing(FindActiveKargath(ai))) return false;
        float ex = end.x - x, ey = end.y - y;
        if (ex * ex + ey * ey > (guide ? 81.0f : 16.0f)) return true;
        return false;
    }
    return dx * dx + dy * dy > (guide ? 81.0f : 9.0f);
}
