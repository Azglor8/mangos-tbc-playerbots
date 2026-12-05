#include "playerbot/playerbot.h"
#include "SethekkDungeonHelpers.h"
#include "playerbot/ServerFacade.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include <limits>
#include <cmath>

using namespace ai;

Unit* Sethekk::FindCharmingTotem(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_SETHEKK_HALLS)
        return nullptr;

    // Entry 20343 is the primary totem; 20687 is an alternate database state of
    // the same creature. Deliberately no PossibleTargetsValue filter here: the
    // totem can be reported as unattackable by the target caches in some
    // database states while still being a live, interactive hostile unit.
    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck checkTotem(bot, NPC_CHARMING_TOTEM, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherTotem(creatures, checkTotem);
    Cell::VisitAllObjects(bot, searcherTotem, range);

    MaNGOS::AllCreaturesOfEntryInRangeCheck checkTotemAlt(bot, NPC_CHARMING_TOTEM_ALT, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherTotemAlt(creatures, checkTotemAlt);
    Cell::VisitAllObjects(bot, searcherTotemAlt, range);

    Unit* nearest = nullptr;
    float nearestDistance = range;
    for (Unit* unit : creatures)
    {
        if (!unit || !unit->IsAlive() ||
            unit->GetMapId() != bot->GetMapId() ||
            unit->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE))
        {
            continue;
        }

        float const distance = bot->GetDistance(unit);
        if (!nearest || distance < nearestDistance)
        {
            nearest = unit;
            nearestDistance = distance;
        }
    }

    return nearest;
}

Unit* Sethekk::FindIkiss(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_SETHEKK_HALLS)
        return nullptr;

    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck checkIkiss(bot, NPC_TALON_KING_IKISS, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherIkiss(creatures, checkIkiss);
    Cell::VisitAllObjects(bot, searcherIkiss, range);

    MaNGOS::AllCreaturesOfEntryInRangeCheck checkIkissAlt(bot, NPC_TALON_KING_IKISS_ALT, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherIkissAlt(creatures, checkIkissAlt);
    Cell::VisitAllObjects(bot, searcherIkissAlt, range);

    for (Unit* unit : creatures)
        if (unit && unit->IsAlive())
            return unit;

    return nullptr;
}

uint32 Sethekk::GetCastingArcaneExplosionSpell(Unit* ikiss)
{
    if (!ikiss)
        return 0;

    // The escape window is the 5 second cast. Blink (38194) and Arcane Bubble
    // (9438) are also cast on the same creature, so the exact spell id matters.
    for (uint32 slot = 0; slot < CURRENT_MAX_SPELL; ++slot)
    {
        Spell* spell = ikiss->GetCurrentSpell(CurrentSpellTypes(slot));
        if (!spell || !spell->m_spellInfo)
            continue;

        if (spell->m_spellInfo->Id == SPELL_ARCANE_EXPLOSION ||
            spell->m_spellInfo->Id == SPELL_ARCANE_EXPLOSION_H)
            return spell->m_spellInfo->Id;
    }

    return 0;
}

bool Sethekk::IsCastingArcaneExplosion(Unit* ikiss)
{
    return GetCastingArcaneExplosionSpell(ikiss) != 0;
}

float Sethekk::GetArcaneExplosionRadius(uint32 spellId)
{
    SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
    if (!spellInfo)
        return IKISS_EXPLOSION_FALLBACK_RADIUS;

    float radius = 0.0f;
    for (uint32 effect = 0; effect < MAX_EFFECT_INDEX; ++effect)
    {
        radius = std::max(radius, GetSpellRadius(sSpellRadiusStore.LookupEntry(
            spellInfo->EffectRadiusIndex[effect])));
    }

    return radius > 0.0f ? radius : IKISS_EXPLOSION_FALLBACK_RADIUS;
}

bool Sethekk::FindNearestCoverFromIkiss(Player* bot, Unit* ikiss, float& outX, float& outY, float& outZ,
    float maxSearchDistance, float minSearchDistance)
{
    if (!bot || !ikiss || bot->GetMapId() != ikiss->GetMapId())
        return false;

    WorldPosition botPosition(bot);
    float bestDistance = std::numeric_limits<float>::max();
    bool found = false;

    // Scan several rings and pick the SMALLEST displacement that still breaks
    // line of sight. The previous implementation returned the first hit, which
    // is why the priest ended up at the far pillar: whichever direction the
    // fixed scan happened to hit first won, regardless of how far it was.
    for (float distance = minSearchDistance; distance <= maxSearchDistance; distance += 4.0f)
    {
        // Directions are seeded per bot so two bots starting from the same
        // spot do not always pick the identical pillar.
        float const baseAngle = (bot->GetObjectGuid().GetCounter() % 628u) / 100.0f;
        for (int step = 0; step < 16; ++step)
        {
            float const angle = baseAngle + (M_PI_F * 2.0f / 16.0f) * step;
            float const x = bot->GetPositionX() + std::cos(angle) * distance;
            float const y = bot->GetPositionY() + std::sin(angle) * distance;
            float z = bot->GetPositionZ();
            bot->UpdateAllowedPositionZ(x, y, z);

            // Must actually break line of sight to the boss.
            if (ikiss->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true))
                continue;

            // Must be reachable.
            WorldPosition candidate(bot->GetMapId(), x, y, z);
            if (!botPosition.canPathTo(candidate, bot))
                continue;

            // Track the cheapest cover found so far instead of accepting the
            // first one.
            if (distance < bestDistance)
            {
                bestDistance = distance;
                outX = x;
                outY = y;
                outZ = z;
                found = true;
            }

            break; // nearest hit on this ring is enough to evaluate the ring
        }

        // An earlier (shorter) ring already produced cover, so no need to test
        // wider rings - they cannot beat the best distance.
        if (found)
            break;
    }

    return found;
}

bool Sethekk::FindIkissWatchPoint(Player* bot, Unit* ikiss, float& outX, float& outY, float& outZ)
{
    float coverX, coverY, coverZ;
    if (!FindNearestCoverFromIkiss(bot, ikiss, coverX, coverY, coverZ))
        return false;

    return FindPillarWatchPoint(bot, ikiss, coverX, coverY, coverZ, outX, outY, outZ);
}

Player* Sethekk::FindPartyMemberToRenew(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld())
        return nullptr;

    // Renew range is a fixed 40 yd in TBC; the healer at the pillar watch
    // point can always reach the party inside this room, but filter anyway so
    // the trigger never queues a cast that cannot land.
    float const renewRange = 40.0f;

    Player* best = nullptr;
    float bestHealth = 101.0f;

    Group* group = bot->GetGroup();
    if (!group)
        return nullptr;

    for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
    {
        Player* player = gref->getSource();
        if (!player || !ai->IsSafe(player) || !player->IsAlive() ||
            player->GetMapId() != bot->GetMapId())
        {
            continue;
        }

        // Already rolling: skip. HasAura resolves any known renew rank.
        if (ai->HasAura("renew", player))
            continue;

        if (sServerFacade.GetDistance2d(bot, player) > renewRange)
            continue;

        // Health is NOT a gate here - near-full members are exactly the ones
        // the generic priest triggers never renew. Prefer the lowest health so
        // the HoTs are spread in a sensible order.
        float const health = player->GetHealthPercent();
        if (health < bestHealth)
        {
            best = player;
            bestHealth = health;
        }
    }

    return best;
}

bool Sethekk::FindPillarWatchPoint(Player* bot, Unit* ikiss, float coverX, float coverY, float coverZ,
    float& outX, float& outY, float& outZ)
{
    if (!bot || !ikiss)
        return false;

    // Walk from the cover position back toward the boss and locate the first
    // point where line of sight returns. Standing there keeps the bot able to
    // see (and therefore heal) the tank and boss, while leaving only a very
    // short step into cover once the explosion cast begins.
    float const toBossX = ikiss->GetPositionX() - coverX;
    float const toBossY = ikiss->GetPositionY() - coverY;
    float const length = std::sqrt(toBossX * toBossX + toBossY * toBossY);
    if (length < 0.01f)
        return false;

    float const dirX = toBossX / length;
    float const dirY = toBossY / length;

    // Stop well before reaching the boss: the watch point must stay outside the
    // explosion radius so only the final step is needed to be safe.
    float const maxWalk = std::min(length - 1.0f, 25.0f);
    for (float walked = 1.0f; walked <= maxWalk; walked += 1.0f)
    {
        float const x = coverX + dirX * walked;
        float const y = coverY + dirY * walked;
        float z = bot->GetPositionZ();
        bot->UpdateAllowedPositionZ(x, y, z);

        if (ikiss->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true))
        {
            outX = x;
            outY = y;
            outZ = z;
            return true;
        }
    }

    return false;
}

Player* Sethekk::FindPartyMemberToShield(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld())
        return nullptr;

    // Power Word: Shield range is a fixed 30 yd in TBC (shorter than renew's
    // 40 yd), so the watch-point priest may be out of range for far members.
    float const shieldRange = 30.0f;

    // Weakened Soul (6788) is the PW:S recast gate: members carrying it cannot
    // receive another shield until it expires.
    static constexpr uint32 SPELL_AURA_WEAKENED_SOUL = 6788;

    Player* best = nullptr;
    float bestHealth = 101.0f;

    Group* group = bot->GetGroup();
    if (!group)
        return nullptr;

    for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
    {
        Player* player = gref->getSource();
        if (!player || !ai->IsSafe(player) || !player->IsAlive() ||
            player->GetMapId() != bot->GetMapId())
        {
            continue;
        }

        // Weakened Soul rolling: cannot recast on this member.
        if (ai->HasAura(SPELL_AURA_WEAKENED_SOUL, player))
            continue;

        if (sServerFacade.GetDistance2d(bot, player) > shieldRange)
            continue;

        // Health is NOT a gate - the shield must be on someone BEFORE the
        // blast. Prefer the lowest health so the strongest absorb goes to the
        // most endangered member.
        float const health = player->GetHealthPercent();
        if (health < bestHealth)
        {
            best = player;
            bestHealth = health;
        }
    }

    return best;
}

Player* Sethekk::FindGroupTank(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld())
        return nullptr;

    Group* group = bot->GetGroup();
    if (!group)
        return nullptr;

    for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
    {
        Player* player = gref->getSource();
        if (!player || !player->IsAlive() || player->GetMapId() != bot->GetMapId())
            continue;

        if (PlayerbotAI::IsTank(player))
            return player;
    }

    return nullptr;
}
