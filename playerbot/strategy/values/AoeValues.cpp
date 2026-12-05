
#include "playerbot/playerbot.h"
#include "AoeValues.h"
#include "HazardsValue.h"

#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "PossibleAttackTargetsValue.h"
using namespace ai;

bool ai::IsGroupEngagedAoeTarget(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !target || !target->IsInWorld() || !target->IsAlive() ||
        target->GetMap() != bot->GetMap() || !target->IsInCombat() || !bot->CanAttack(target) ||
        PossibleAttackTargetsValue::HasBreakableCC(target, bot) || sServerFacade.IsFeared(target))
        return false;

    auto engagedWith = [&](Player* member)
    {
        if (!member || !member->IsInWorld() || !member->IsAlive() || member->GetMap() != bot->GetMap())
            return false;
        if (target->GetVictim() == member || member->GetVictim() == target ||
            target->getThreatManager().getThreat(member) > 0.0f || member->getAttackers().count(target))
            return true;
        Pet* pet = member->GetPet();
        return pet && pet->IsInWorld() && pet->GetMap() == bot->GetMap() &&
            (target->GetVictim() == pet || pet->GetVictim() == target ||
                target->getThreatManager().getThreat(pet) > 0.0f || pet->getAttackers().count(target));
    };
    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (engagedWith(ref->getSource()))
                return true;
        return false;
    }
    return engagedWith(bot);
}

std::list<ObjectGuid> AoeCountValue::FindMaxDensity(Player* bot, float range)
{
    int maxCount = 0;
    ObjectGuid maxGroup;
    std::map<ObjectGuid, std::list<ObjectGuid> > groups;
    if (bot)
    {
        std::list<ObjectGuid> units = *bot->GetPlayerbotAI()->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets");
#ifdef MANGOSBOT_ONE
        bool const caster = bot->getClass() == CLASS_MAGE || bot->getClass() == CLASS_WARLOCK;
        if (caster)
        {
            units = bot->GetPlayerbotAI()->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get();
            units.remove_if([&](ObjectGuid const& guid)
            {
                return !IsGroupEngagedAoeTarget(bot->GetPlayerbotAI(), bot->GetPlayerbotAI()->GetUnit(guid));
            });
        }
#endif
        
        for (std::list<ObjectGuid>::iterator i = units.begin(); i != units.end(); ++i)
        {
            Unit* unit = bot->GetPlayerbotAI()->GetUnit(*i);
            if (unit)
            {
#ifdef MANGOSBOT_ONE
                if (caster && !bot->IsWithinLOSInMap(unit, true))
                    continue;
#endif
                float distanceToPlayer = sServerFacade.GetDistance2d(unit, bot);
                if (sServerFacade.IsDistanceLessOrEqualThan(distanceToPlayer, range))
                {
                    for (std::list<ObjectGuid>::iterator j = units.begin(); j != units.end(); ++j)
                    {
                        Unit* other = bot->GetPlayerbotAI()->GetUnit(*j);
                        if (other)
                        {
                            float d = sServerFacade.GetDistance2d(unit, other);
                            if (sServerFacade.IsDistanceLessOrEqualThan(d, sPlayerbotAIConfig.aoeRadius * 2.0f))
                            {
                                groups[*i].push_back(*j);
                            }
                        }
                    }

                    if (maxCount < groups[*i].size())
                    {
                        maxCount = groups[*i].size();
                        maxGroup = *i;
                    }
                }
            }
        }
    }

    if (!maxCount)
    {
        return std::list<ObjectGuid>();
    }

    return groups[maxGroup];
}

WorldLocation AoePositionValue::Calculate()
{
    float const maxCastRange = (bot && bot->GetPlayerbotAI())
        ? std::min(30.0f, bot->GetPlayerbotAI()->GetRange("spell")) : 30.0f;
    std::list<ObjectGuid> group = AoeCountValue::FindMaxDensity(bot, maxCastRange);
    if (group.empty())
        return WorldLocation();

    float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f;
    float sumZ = 0.0f;
    uint32 count = 0;
    Unit* fallback = nullptr;
    for (std::list<ObjectGuid>::iterator i = group.begin(); i != group.end(); ++i)
    {
        Unit* unit = bot->GetPlayerbotAI()->GetUnit(*i);
        if (!unit)
            continue;

        if (!fallback &&
            sServerFacade.IsDistanceLessOrEqualThan(bot->GetDistance(unit), maxCastRange) &&
            bot->IsWithinLOSInMap(unit, true))
            fallback = unit;

        if (count == 0 || x1 > unit->GetPositionX())
            x1 = unit->GetPositionX();
        if (count == 0 || x2 < unit->GetPositionX())
            x2 = unit->GetPositionX();
        if (count == 0 || y1 > unit->GetPositionY())
            y1 = unit->GetPositionY();
        if (count == 0 || y2 < unit->GetPositionY())
            y2 = unit->GetPositionY();
        sumZ += unit->GetPositionZ();
        ++count;
    }
    if (count == 0)
        return WorldLocation();

    float x = (x1 + x2) / 2.0f;
    float y = (y1 + y2) / 2.0f;
    float const avgZ = sumZ / float(count);
    float const groundZ = bot->GetMap()->GetHeight(x, y, avgZ + 2.0f);
    float z = (std::isfinite(groundZ) && groundZ > INVALID_HEIGHT && std::fabs(groundZ - avgZ) <= 4.0f)
        ? groundZ : avgZ;

    if (fallback && (!sServerFacade.IsDistanceLessOrEqualThan(sServerFacade.GetDistance2d(bot, x, y), maxCastRange) ||
                     !bot->IsWithinLOS(x, y, z + 1.5f, true)))
    {
        x = fallback->GetPositionX();
        y = fallback->GetPositionY();
        z = fallback->GetPositionZ();
    }
    return WorldLocation(bot->GetMapId(), x, y, z, 0);
}

uint8 AoeCountValue::Calculate()
{
    return FindMaxDensity(bot).size();
}

bool HasAreaDebuffValue::Calculate()
{
    if (!GetTarget())
        return false;

    Unit* checkTarget = GetTarget();
    if (!checkTarget)
        return false;

    // 1. Ground Dynamic Objects (Blizzard, Flamestrike, Rain of Fire, Void Zone, etc.)
    std::list<ObjectGuid> nearestDynObjects = *context->GetValue<std::list<ObjectGuid> >("nearest dynamic objects no los");
    for (std::list<ObjectGuid>::iterator i = nearestDynObjects.begin(); i != nearestDynObjects.end(); ++i)
    {
        DynamicObject* go = checkTarget->GetMap()->GetDynamicObject(*i);
        if (!go)
            continue;

        SpellEntry const* spellProto = sSpellTemplate.LookupEntry<SpellEntry>(go->GetSpellId());
        if (!spellProto)
            continue;

        if (IsPositiveEffect(spellProto, go->GetEffIndex()))
            continue;

        if (go->IsAffecting(checkTarget))
            return true;
    }

    // 2. Active Hazards registered in the bot's hazard system
    std::list<HazardPosition> const& hazards = AI_VALUE(std::list<HazardPosition>, "hazards");
    for (const HazardPosition& hazard : hazards)
    {
        if (sServerFacade.GetDistance2d(checkTarget, hazard.first.getX(), hazard.first.getY()) <= hazard.second)
            return true;
    }

    // 3. Hostile creatures with damaging periodic pulse / PBAoE auras (e.g. Bog Overlord's Disease Cloud)
    std::list<ObjectGuid> targets = *context->GetValue<std::list<ObjectGuid> >("possible targets no los");
    for (std::list<ObjectGuid>::iterator i = targets.begin(); i != targets.end(); ++i)
    {
        Unit* hostile = ai->GetUnit(*i);
        if (!hostile || !sServerFacade.IsHostileTo(hostile, checkTarget) || !sServerFacade.IsAlive(hostile))
            continue;

        float const dist = sServerFacade.GetDistance2d(checkTarget, hostile);
        if (dist > 30.0f)
            continue;

        Unit::AuraList const& auras = hostile->GetAurasByType(SPELL_AURA_PERIODIC_TRIGGER_SPELL);
        for (Unit::AuraList::const_iterator it = auras.begin(); it != auras.end(); ++it)
        {
            Aura* aura = *it;
            if (!aura)
                continue;

            SpellEntry const* spellProto = aura->GetSpellProto();
            if (!spellProto)
                continue;

            uint32 const triggeredSpellId = spellProto->EffectTriggerSpell[aura->GetEffIndex()];
            // Netherburn is unavoidable raid damage, not an area to flee from.
            // Skip only this boss aura; still check real voids, hazards and other pulses.
            if (hostile->GetMapId() == 532 && hostile->GetEntry() == 15689 &&
                spellProto->Id == 30522 && triggeredSpellId == 30523)
                continue;
            // Doomwalker's Earthquake (32686), Aura of Death (37131, 15-min raid pulse after any player death),
            // and Overrun (32636) are handled by DoomwalkerFightStrategy, not generic `flee`.
            if (hostile->GetMapId() == 530 && hostile->GetEntry() == 17711 &&
                (spellProto->Id == 32686 || spellProto->Id == 37131 || spellProto->Id == 32636))
                continue;
            // Tempest Keep Novice Astromancer (20044, Fire Shield 37282->37283) and Astromancer
            // Lord (20046, Fire Shield 38732->38733) pulse minor 5 yd fire thorns; real ground
            // Rain of Fire (37279) / Starfall (37124) DynamicObjects still trigger step 1.
            if (hostile->GetMapId() == 550 &&
                ((hostile->GetEntry() == 20044 && spellProto->Id == 37282 && triggeredSpellId == 37283) ||
                 (hostile->GetEntry() == 20046 && spellProto->Id == 38732 && triggeredSpellId == 38733)))
                continue;

            SpellEntry const* triggeredProto = sSpellTemplate.LookupEntry<SpellEntry>(triggeredSpellId);
            if (!triggeredProto || IsPositiveSpell(triggeredProto, hostile, checkTarget))
                continue;

            for (uint8 eff = 0; eff < MAX_EFFECT_INDEX; ++eff)
            {
                if (triggeredProto->EffectRadiusIndex[eff] > 0)
                {
                    float const radius = GetSpellRadius(sSpellRadiusStore.LookupEntry(triggeredProto->EffectRadiusIndex[eff]));
                    if (radius > 0.0f && dist <= radius + 1.5f)
                        return true;
                }
            }
        }

        // Also check direct periodic damage auras with radius (e.g. Immolation Aura, Hellfire)
        Unit::AuraList const& dmgAuras = hostile->GetAurasByType(SPELL_AURA_PERIODIC_DAMAGE);
        for (Unit::AuraList::const_iterator it = dmgAuras.begin(); it != dmgAuras.end(); ++it)
        {
            Aura* aura = *it;
            if (!aura)
                continue;

            SpellEntry const* spellProto = aura->GetSpellProto();
            if (!spellProto || IsPositiveSpell(spellProto, hostile, checkTarget))
                continue;

            for (uint8 eff = 0; eff < MAX_EFFECT_INDEX; ++eff)
            {
                if (spellProto->EffectRadiusIndex[eff] > 0)
                {
                    float const radius = GetSpellRadius(sSpellRadiusStore.LookupEntry(spellProto->EffectRadiusIndex[eff]));
                    if (radius > 0.0f && dist <= radius + 1.5f)
                        return true;
                }
            }
        }
    }

    // 4. Friendly group members carrying harmful pulse debuffs (e.g. Omor's Bane of Treachery, Living Bomb)
    Group* group = bot->GetGroup();
    if (group)
    {
        for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
        {
            Player* member = gref->getSource();
            if (!member || member == checkTarget || !sServerFacade.IsAlive(member) || member->GetMapId() != checkTarget->GetMapId())
                continue;

            float const dist = sServerFacade.GetDistance2d(checkTarget, member);
            if (dist > 30.0f)
                continue;

            Unit::AuraList const& auras = member->GetAurasByType(SPELL_AURA_PERIODIC_TRIGGER_SPELL);
            for (Unit::AuraList::const_iterator it = auras.begin(); it != auras.end(); ++it)
            {
                Aura* aura = *it;
                if (!aura)
                    continue;

                SpellEntry const* spellProto = aura->GetSpellProto();
                if (!spellProto || IsPositiveSpell(spellProto, member, member))
                    continue;

                uint32 const triggeredSpellId = spellProto->EffectTriggerSpell[aura->GetEffIndex()];
                SpellEntry const* triggeredProto = sSpellTemplate.LookupEntry<SpellEntry>(triggeredSpellId);
                if (!triggeredProto || IsPositiveSpell(triggeredProto, member, checkTarget))
                    continue;

                for (uint8 eff = 0; eff < MAX_EFFECT_INDEX; ++eff)
                {
                    if (triggeredProto->EffectRadiusIndex[eff] > 0)
                    {
                        float const radius = GetSpellRadius(sSpellRadiusStore.LookupEntry(triggeredProto->EffectRadiusIndex[eff]));
                        if (radius > 0.0f && dist <= radius + 1.5f)
                            return true;
                    }
                }
            }
        }
    }

    return false;
}
