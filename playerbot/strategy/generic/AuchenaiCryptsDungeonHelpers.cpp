#include "playerbot/playerbot.h"
#include "AuchenaiCryptsDungeonHelpers.h"
#include "playerbot/ServerFacade.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include <cmath>

using namespace ai;

Unit* AuchenaiCrypts::FindShirrak(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_AUCHENAI_CRYPTS)
        return nullptr;

    // Heroic mode uses a separate creature entry (HeroicEntry 20318), so both
    // are searched. Only liveness is verified - a boss that is not yet in
    // combat must still be found, otherwise the fight strategy can never arm
    // from the always-active dungeon bootstrap.
    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck checkNormal(bot, NPC_SHIRRAK_THE_DEAD_WATCHER, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherNormal(creatures, checkNormal);
    Cell::VisitAllObjects(bot, searcherNormal, range);

    MaNGOS::AllCreaturesOfEntryInRangeCheck checkHeroic(bot, NPC_SHIRRAK_THE_DEAD_WATCHER_H, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherHeroic(creatures, checkHeroic);
    Cell::VisitAllObjects(bot, searcherHeroic, range);

    for (Unit* unit : creatures)
        if (unit && unit->IsAlive())
            return unit;

    return nullptr;
}

float AuchenaiCrypts::GetAuraRadius(uint32 spellId, float fallback)
{
    SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
    if (!spellInfo)
        return fallback;

    float radius = 0.0f;
    for (uint32 effect = 0; effect < MAX_EFFECT_INDEX; ++effect)
    {
        radius = std::max(radius, GetSpellRadius(sSpellRadiusStore.LookupEntry(
            spellInfo->EffectRadiusIndex[effect])));
    }

    return radius > 0.0f ? radius : fallback;
}

int AuchenaiCrypts::GetCarnivorousBiteStacks(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld())
        return 0;

    // GetAuraCount returns the stack amount of the aura, or 0 when it is not
    // present. Normal and heroic use different spell ids; the higher of the
    // two covers a difficulty swap without the caller having to know it.
    uint32 const normal = bot->GetAuraCount(SPELL_CARNIVOROUS_BITE);
    uint32 const heroic = bot->GetAuraCount(SPELL_CARNIVOROUS_BITE_H);
    return int(std::max(normal, heroic));
}

Unit* AuchenaiCrypts::FindGroupHealer(PlayerbotAI* ai, Unit* shirrak)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !shirrak)
        return nullptr;

    Group* group = bot->GetGroup();
    if (!group)
        return nullptr;

    // The healer that matters is the one standing closest to the boss: that is
    // the bot the tank spacing rule is trying to open room for.
    Unit* closest = nullptr;
    float closestDistance = 0.0f;

    for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
    {
        Player* player = gref->getSource();
        if (!player || player == bot || !ai->IsSafe(player) || !player->IsAlive() ||
            player->GetMapId() != bot->GetMapId())
        {
            continue;
        }

        if (!PlayerbotAI::IsHeal(player))
            continue;

        float const distance = sServerFacade.GetDistance2d(player, shirrak);
        if (!closest || distance < closestDistance)
        {
            closest = player;
            closestDistance = distance;
        }
    }

    return closest;
}

bool AuchenaiCrypts::FindRetreatStep(Player* bot, Unit* shirrak, float desired, float maxStep,
    float& outX, float& outY, float& outZ, Unit* mustNotClose)
{
    if (!bot || !shirrak || bot->GetMapId() != shirrak->GetMapId())
        return false;

    float const current = sServerFacade.GetDistance2d(bot, shirrak);
    if (current >= desired)
        return false;

    float const retreatDistance = std::min(maxStep, desired - current);
    if (retreatDistance <= 0.5f)
        return false;

    // Heading straight away from the boss keeps the retreat short and never
    // runs the bot through the boss's body. Degenerate case (bot standing on
    // top of the boss, which is exactly what Attract Magic produces) is seeded
    // from the object counter so two bots do not pick the same heading.
    float dx = bot->GetPositionX() - shirrak->GetPositionX();
    float dy = bot->GetPositionY() - shirrak->GetPositionY();
    float const length = std::sqrt(dx * dx + dy * dy);
    if (length < 0.01f)
    {
        float const angle = (bot->GetObjectGuid().GetCounter() % 628u) / 100.0f;
        dx = std::cos(angle);
        dy = std::sin(angle);
    }
    else
    {
        dx /= length;
        dy /= length;
    }

    WorldPosition botPosition(bot);
    for (int heading = 0; heading < 8; ++heading)
    {
        float const angle = (M_PI_F / 4.0f) * heading;
        float const rx = dx * std::cos(angle) - dy * std::sin(angle);
        float const ry = dx * std::sin(angle) + dy * std::cos(angle);

        float const x = bot->GetPositionX() + rx * retreatDistance;
        float const y = bot->GetPositionY() + ry * retreatDistance;
        float z = bot->GetPositionZ();
        bot->UpdateAllowedPositionZ(x, y, z);

        if (std::fabs(z - bot->GetPositionZ()) > SHIRRAK_RETREAT_MAX_Z_DELTA)
            continue;

        // Keep line of sight to the boss so he stays castable / healable.
        if (!shirrak->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true))
            continue;

        // Optional constraint: the candidate must not end up closer to
        // `mustNotClose` than the bot already is. The tank's Fiery Blast escape
        // uses this so running out of the fire never drags the boss towards the
        // healer.
        if (mustNotClose)
        {
            float const cdx = x - mustNotClose->GetPositionX();
            float const cdy = y - mustNotClose->GetPositionY();
            float const candidateDistance = std::sqrt(cdx * cdx + cdy * cdy);
            if (candidateDistance < sServerFacade.GetDistance2d(bot, mustNotClose) - 0.5f)
                continue;
        }

        WorldPosition candidate(bot->GetMapId(), x, y, z);
        if (!botPosition.canPathTo(candidate, bot))
            continue;

        outX = x;
        outY = y;
        outZ = z;
        return true;
    }

    // No unchecked fallback here any more. A bot handed a destination it can
    // not stand on simply walks into the geometry and stands still, which is
    // exactly the "did not move out after being pulled in" behaviour the
    // 2026-09-15 traces show; refusing to move is the honest failure.
    return false;
}

Unit* AuchenaiCrypts::FindFocusFire(PlayerbotAI* ai, float range)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld())
        return nullptr;

    // Deliberately no attackable/target filter: the Focus Fire is flagged
    // UNIT_FLAG_NON_ATTACKABLE | UNIT_FLAG_NOT_SELECTABLE, so a target-based
    // search never sees it. Only liveness is verified.
    std::list<Unit*> creatures;
    MaNGOS::AllCreaturesOfEntryInRangeCheck checkNormal(bot, NPC_FOCUS_FIRE, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherNormal(creatures, checkNormal);
    Cell::VisitAllObjects(bot, searcherNormal, range);

    MaNGOS::AllCreaturesOfEntryInRangeCheck checkHeroic(bot, NPC_FOCUS_FIRE_H, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcherHeroic(creatures, checkHeroic);
    Cell::VisitAllObjects(bot, searcherHeroic, range);

    Unit* nearest = nullptr;
    float nearestDistance = range;
    for (Unit* unit : creatures)
    {
        if (!unit || !unit->IsAlive() || unit->GetMapId() != bot->GetMapId())
            continue;

        float const distance = sServerFacade.GetDistance2d(bot, unit);
        if (!nearest || distance < nearestDistance)
        {
            nearest = unit;
            nearestDistance = distance;
        }
    }

    return nearest;
}

bool AuchenaiCrypts::IsFocusFireMarked(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld())
        return false;

    return bot->GetAuraCount(SPELL_FOCUS_FIRE_MARK) != 0;
}

float AuchenaiCrypts::GetPreferredStandOffDistance(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return SHIRRAK_RANGED_MIN_SEPARATION;

    // Probing the spellbook is ~20 name resolutions, so the result is cached
    // per bot. A bot's known ranks (and therefore its range) change rarely.
    static std::map<uint32, std::pair<uint32, float>> cache;

    uint32 const guid = bot->GetObjectGuid().GetCounter();
    uint32 const now = WorldTimer::getMSTime();

    std::map<uint32, std::pair<uint32, float>>::iterator it = cache.find(guid);
    if (it != cache.end() && WorldTimer::getMSTimeDiff(it->second.first, now) < 60000)
        return it->second.second;

    // Spells the bot has to keep casting while spaced. Direct damage AND the
    // DoT/curse layer, because the DoTs are routinely the shorter of the two and
    // spell-school range talents only extend the school they name: Destructive
    // Reach takes Shadow Bolt to 36 yd but leaves Corruption and Curse of Agony
    // at 30. GetSpellRange resolves the highest rank the bot actually knows and
    // applies SPELLMOD_RANGE, so per-bot range talents are included.
    static const char* const spacedSpells[] =
    {
        // direct damage
        "shadow bolt", "incinerate", "immolate", "searing pain", "soul fire",
        "fireball", "frostbolt", "scorch", "arcane blast", "arcane missiles",
        "lightning bolt", "chain lightning", "wrath", "starfire",
        "smite", "mind blast", "mind flay",
        "auto shot", "steady shot", "arcane shot", "multi-shot",
        // damage over time / curses / shocks
        "corruption", "curse of agony", "curse of doom", "curse of elements",
        "curse of shadow", "curse of recklessness", "unstable affliction",
        "seed of corruption", "siphon life", "drain life", "drain soul",
        "shadow word: pain", "vampiric touch", "serpent sting", "flame shock",
        "moonfire", "insect swarm"
    };

    // MINIMUM, not maximum: the stand-off must stay inside the shortest spell
    // the bot needs, otherwise a range talent on one school silently disables
    // the other schools' spells.
    float shortestRange = 0.0f;
    for (const char* spell : spacedSpells)
    {
        float range = 0.0f;
        if (!ai->GetSpellRange(spell, &range) || range <= 0.0f)
            continue;

        if (shortestRange == 0.0f || range < shortestRange)
            shortestRange = range;
    }

    float distance = SHIRRAK_RANGED_MIN_SEPARATION;
    if (shortestRange > 0.0f)
    {
        distance = std::max(SHIRRAK_RANGED_MIN_SEPARATION,
            shortestRange - SHIRRAK_STANDOFF_RANGE_SLACK);
    }

    cache[guid] = std::make_pair(now, distance);
    return distance;
}

float AuchenaiCrypts::GetFieryBlastRadius()
{
    // Normal and heroic share the same 12 yd radius (both use
    // EffectRadiusIndex 32), so either id resolves it.
    return GetAuraRadius(SPELL_FIERY_BLAST, SHIRRAK_FIERY_BLAST_FALLBACK_RADIUS);
}

bool AuchenaiCrypts::IsMeleeSelfHealer(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return false;

    // Only the two named melee specs. A tank or healer of the same class is
    // excluded: the tank can not leave the boss and a healer never stands in
    // the bite radius in the first place.
    if (PlayerbotAI::IsTank(bot) || PlayerbotAI::IsHeal(bot))
        return false;

    return bot->getClass() == CLASS_SHAMAN || bot->getClass() == CLASS_PALADIN;
}

bool AuchenaiCrypts::IsClearOfFieryBlast(PlayerbotAI* ai)
{
    Unit* focusFire = FindFocusFire(ai);
    if (!focusFire)
        return true;

    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot)
        return true;

    return sServerFacade.GetDistance2d(bot, focusFire) >=
        GetFieryBlastRadius() + SHIRRAK_FIERY_BLAST_MARGIN;
}

Player* AuchenaiCrypts::FindPartyMemberToRenew(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld())
        return nullptr;

    // Renew is a fixed 40 yd in TBC. Filter honestly so the trigger never
    // queues a cast that cannot land.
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

        // Health is NOT a gate - the HoT is wanted on everyone, including
        // near-full members the generic priest triggers never renew. Prefer
        // the lowest health so the renews are spread in a sensible order.
        float const health = player->GetHealthPercent();
        if (health < bestHealth)
        {
            best = player;
            bestHealth = health;
        }
    }

    return best;
}
