#include "playerbot/playerbot.h"
#include "TidewalkerTrash.h"
#include "TidewalkerTrashPolicy.h"
#include "TempestKeepTrashPolicy.h"
#include "RaidTrashCcHelpers.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/values/TargetValue.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "Spells/Spell.h"
#include <map>
#include <mutex>

using namespace ai;
namespace P = ai::TidewalkerTrashPolicy;
using Kind = TidewalkerTrashTrigger::Kind;

namespace
{
    uint64 Raw(ObjectGuid guid) { return guid.GetRawValue(); }

    // Shared claim table: (kind, mob) -> holder bot until a time. One bot answers each event.
    struct Claim { uint64 holder = 0; uint32 until = 0; };
    std::mutex claimLock;
    std::map<std::pair<int, uint64>, Claim> claims;

    bool ClaimFree(Kind kind, Unit* mob, Player* bot)
    {
        std::lock_guard<std::mutex> guard(claimLock);
        auto it = claims.find({ int(kind), Raw(mob->GetObjectGuid()) });
        return it == claims.end() ||
            P::ClaimFree(it->second.holder, it->second.until, Raw(bot->GetObjectGuid()), WorldTimer::getMSTime());
    }

    bool TryClaim(Kind kind, Unit* mob, Player* bot, uint32 windowMs)
    {
        std::lock_guard<std::mutex> guard(claimLock);
        uint32 const now = WorldTimer::getMSTime();
        if (claims.size() > 512)
            for (auto it = claims.begin(); it != claims.end();)
                it = static_cast<int32>(it->second.until - now) <= 0 ? claims.erase(it) : std::next(it);
        Claim& c = claims[{ int(kind), Raw(mob->GetObjectGuid()) }];
        if (!P::ClaimFree(c.holder, c.until, Raw(bot->GetObjectGuid()), now))
            return false;
        c.holder = Raw(bot->GetObjectGuid());
        c.until = now + windowMs;
        return true;
    }

    bool Controlled(Unit* u, PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        return IsGroupCcTarget(ai, u) || RaidTrashCc::IsPoolCcTarget(ai, u) ||
            PossibleAttackTargetsValue::HasBreakableCC(u, bot) || PossibleAttackTargetsValue::HasUnBreakableCC(u, bot);
    }

    bool IsGroupPlayer(Player* bot, Unit* v)
    {
        Player* p = v ? v->GetBeneficiaryPlayer() : nullptr;
        Group* group = bot->GetGroup();
        return p && p->IsAlive() && (p == bot || (group && p->GetGroup() == group));
    }

    // Engaged Tidewalker pack mobs around this bot (empty outside a Tidewalker pull).
    std::vector<Unit*> PackUnits(PlayerbotAI* ai)
    {
        std::vector<Unit*> out;
        Player* bot = ai ? ai->GetBot() : nullptr;
        if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->IsInCombat() ||
            bot->GetMapId() != P::MAP_SERPENTSHRINE || !bot->GetGroup())
            return out;
        std::list<ObjectGuid> const attackers =
            ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
        for (ObjectGuid const& guid : attackers)
        {
            Unit* u = ai->GetUnit(guid);
            if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature() || !P::IsPackEntry(u->GetEntry()) ||
                u->GetMap() != bot->GetMap() || !bot->CanAttack(u) ||
                !bot->IsWithinDistInMap(u, sPlayerbotAIConfig.sightDistance, false))
                continue;
            out.push_back(u);
        }
        return out;
    }

    Unit* Skull(PlayerbotAI* ai)
    {
        Group* group = ai->GetBot()->GetGroup();
        return group ? ai->GetUnit(group->GetTargetIcon(7)) : nullptr;
    }

    // First known spell of the list the bot can cast on the target right now.
    std::string ReadySpell(PlayerbotAI* ai, std::vector<char const*> const& names, Unit* target)
    {
        Player* bot = ai->GetBot();
        for (char const* name : names)
        {
            uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
            if (id && bot->HasSpell(id) && ai->CanCastSpell(name, target, 0))
                return name;
        }
        return "";
    }

    std::vector<char const*> InterruptNames(Player* bot)
    {
        // Hydromancers are not immune to interrupt (26), silence (9) or stun (12).
        switch (bot->getClass())
        {
            case CLASS_WARRIOR: return { "pummel", "shield bash" };
            case CLASS_ROGUE:   return { "kick" };
            case CLASS_SHAMAN:  return { "earth shock" };
            case CLASS_MAGE:    return { "counterspell" };
            case CLASS_HUNTER:  return { "silencing shot" };
            case CLASS_PRIEST:  return { "silence" };
            case CLASS_PALADIN: return { "hammer of justice" };
            default:            return {};
        }
    }

    std::vector<char const*> PurgeNames(Player* bot)
    {
        switch (bot->getClass())
        {
            case CLASS_SHAMAN: return { "purge" };
            case CLASS_PRIEST: return { "dispel magic" };
            case CLASS_MAGE:   return { "spellsteal" };
            default:           return {};
        }
    }

    std::vector<char const*> TauntNames(Player* bot)
    {
        switch (bot->getClass())
        {
            case CLASS_WARRIOR: return { "taunt" };
            case CLASS_DRUID:   return { "growl" };
            case CLASS_PALADIN: return { "righteous defense" };
            default:            return {};
        }
    }

    char const* KindName(Kind kind)
    {
        switch (kind)
        {
            case Kind::Taunt:     return "tidewalker taunt";
            case Kind::Interrupt: return "tidewalker interrupt";
            case Kind::Purge:     return "tidewalker purge";
            default:              return "tidewalker tranq shot";
        }
    }
}

Unit* TidewalkerTrash::SelectKillTarget(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || PlayerbotAI::IsTank(bot))
        return nullptr;
    Group* group = bot->GetGroup();
    std::vector<Unit*> const pack = PackUnits(ai);
    if (pack.empty())
        return nullptr;

    auto hasTankThreat = [&](Unit* u) -> bool
    {
        ThreatManager& tm = sServerFacade.GetThreatManager(u);
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* m = ref->getSource();
            if (m && m->IsAlive() && PlayerbotAI::IsTank(m) && tm.getThreat(m) > 0.0f)
                return true;
        }
        return false;
    };

    std::vector<P::PackMob> mobs;
    std::vector<Unit*> units;
    for (Unit* u : pack)
    {
        // Never wake a sheep; only hit mobs a tank holds or that already fight the group.
        if (Controlled(u, ai))
            continue;
        Unit* victim = u->GetVictim();
        bool const onGroup = IsGroupPlayer(bot, victim);
        if (!hasTankThreat(u) && !onGroup)
            continue;
        P::PackMob m;
        m.guid = Raw(u->GetObjectGuid());
        m.entry = u->GetEntry();
        m.hpPct = u->GetHealthPercent();
        Player* vp = victim ? victim->GetBeneficiaryPlayer() : nullptr;
        m.looseOnNonTank = onGroup && vp && !PlayerbotAI::IsTank(vp);
        mobs.push_back(m);
        units.push_back(u);
    }
    P::PackMob const* best = P::BestKill(mobs);
    if (!best)
        return nullptr;
    return units[best - mobs.data()];
}

Unit* TidewalkerTrash::EngagedHealer(PlayerbotAI* ai)
{
    for (Unit* u : PackUnits(ai))
        if (u->GetEntry() == P::NPC_DEPTH_SEER && !Controlled(u, ai))
            return u;
    return nullptr;
}

Unit* TidewalkerTrash::PurgeTarget(PlayerbotAI* ai, std::string* spell)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    // Healers keep healing: 15-mob pulls need every heal.
    if (!bot || PlayerbotAI::IsHeal(bot) || PlayerbotAI::IsTank(bot) || PurgeNames(bot).empty())
        return nullptr;
    // 2026-12-01: Tempest Keep Crimson Hand packs (map 550) share this purge trigger/action and
    // claim table: Blood Knight Renew 37260 first, then Inquisitor Power Infusion 37274. Both
    // mobs are immune to interrupt and silence, so the purge is the only answer to the buff.
    if (bot->GetMapId() == ai::TempestKeepTrashPolicy::MAP_THE_EYE)
    {
        namespace T = ai::TempestKeepTrashPolicy;
        if (!bot->IsInCombat() || !bot->GetGroup())
            return nullptr;
        Unit* const skull = Skull(ai);
        Unit* best = nullptr;
        std::string bestSpell;
        int bestScore = -1;
        std::list<ObjectGuid> const attackers =
            ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers")->Get();
        for (ObjectGuid const& guid : attackers)
        {
            Unit* u = ai->GetUnit(guid);
            if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature() || u->GetMap() != bot->GetMap() ||
                !bot->CanAttack(u) || !bot->IsWithinDistInMap(u, sPlayerbotAIConfig.sightDistance, false))
                continue;
            uint8 rank = 0;
            for (uint32 aura : { T::SPELL_BLOOD_KNIGHT_RENEW, T::SPELL_INQUISITOR_POWER_INFUSION })
                if (u->HasAura(aura))
                    rank = std::max(rank, T::PurgeRank(u->GetEntry(), aura));
            if (!rank || Controlled(u, ai) || !ClaimFree(Kind::Purge, u, bot) || !bot->IsWithinLOSInMap(u, true))
                continue;
            int const score = rank * 1000 + (u == skull ? 500 : 0) + int(100.0f - u->GetHealthPercent());
            if (score <= bestScore)
                continue;
            std::string const name = ReadySpell(ai, PurgeNames(bot), u);
            if (name.empty())
                continue;
            best = u;
            bestSpell = name;
            bestScore = score;
        }
        if (best && spell)
            *spell = bestSpell;
        return best;
    }
    std::vector<Unit*> const pack = PackUnits(ai);
    if (pack.empty())
        return nullptr;
    Unit* const skull = Skull(ai);

    Unit* best = nullptr;
    std::string bestSpell;
    int bestScore = -1;
    for (Unit* u : pack)
    {
        uint8 rank = 0;
        for (uint32 aura : { P::SPELL_REJUVENATION, P::SPELL_LIGHTNING_SHIELD })
            if (u->HasAura(aura))
                rank = std::max(rank, P::PurgeRank(aura));
        if (!rank || Controlled(u, ai) || !ClaimFree(Kind::Purge, u, bot) || !bot->IsWithinLOSInMap(u, true))
            continue;
        // Rejuvenation first, then the Skull, then the most hurt mob (the one being killed).
        int const score = rank * 1000 + (u == skull ? 500 : 0) + int(100.0f - u->GetHealthPercent());
        if (score <= bestScore)
            continue;
        std::string const name = ReadySpell(ai, PurgeNames(bot), u);
        if (name.empty())
            continue;
        best = u;
        bestSpell = name;
        bestScore = score;
    }
    if (best && spell)
        *spell = bestSpell;
    return best;
}

Unit* TidewalkerTrash::InterruptTarget(PlayerbotAI* ai, std::string* spell)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || InterruptNames(bot).empty())
        return nullptr;
    for (Unit* u : PackUnits(ai))
    {
        Spell* cast = u->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (!cast || !cast->m_spellInfo || !P::IsInterruptCast(u->GetEntry(), cast->m_spellInfo->Id) ||
            Controlled(u, ai) || !ClaimFree(Kind::Interrupt, u, bot) || !bot->IsWithinLOSInMap(u, true))
            continue;
        // Before (2026-11-30): the first ready interrupt of any class took the cast (claimed above).
        std::string const name = ReadySpell(ai, InterruptNames(bot), u);
        if (name.empty())
            continue;
        // 2026-11-30: Counterspell / Silence first; melee and damaging interrupts are the fallback.
        int32 const castTime = cast->GetCastTime();
        unsigned const elapsed = castTime > int32(cast->GetCastedTime()) ? unsigned(castTime - int32(cast->GetCastedTime())) : 0u;
        if (!P::InterruptAllowedNow(P::IsSoftInterrupt(name), elapsed))
            continue;
        if (spell)
            *spell = name;
        return u;
    }
    return nullptr;
}

Unit* TidewalkerTrash::TranqShotTarget(PlayerbotAI* ai)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || bot->getClass() != CLASS_HUNTER)
        return nullptr;
    for (Unit* u : PackUnits(ai))
    {
        if (u->GetEntry() != P::NPC_WARRIOR || !u->HasAura(P::SPELL_FRENZY) || Controlled(u, ai) ||
            !ClaimFree(Kind::TranqShot, u, bot) || !bot->IsWithinLOSInMap(u, true))
            continue;
        if (!ReadySpell(ai, { "tranquilizing shot" }, u).empty())
            return u;
    }
    return nullptr;
}

Unit* TidewalkerTrash::TauntTarget(PlayerbotAI* ai, std::string* spell, Unit** spellTarget)
{
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !PlayerbotAI::IsTank(bot) || TauntNames(bot).empty())
        return nullptr;
    Unit* best = nullptr;
    Unit* bestCastOn = nullptr;
    std::string bestSpell;
    float bestDist = P::TAUNT_RANGE;
    for (Unit* u : PackUnits(ai))
    {
        if (u->GetEntry() != P::NPC_WARRIOR || Controlled(u, ai))
            continue;
        Unit* victim = u->GetVictim();
        Player* vp = victim ? victim->GetBeneficiaryPlayer() : nullptr;
        if (!IsGroupPlayer(bot, victim) || !vp || PlayerbotAI::IsTank(vp))
            continue;
        float const dist = bot->GetDistance(u);
        if (dist > bestDist || !ClaimFree(Kind::Taunt, u, bot))
            continue;
        // Righteous Defense is cast on the attacked friend, the others on the Warrior.
        Unit* castOn = bot->getClass() == CLASS_PALADIN ? victim : u;
        std::string const name = ReadySpell(ai, TauntNames(bot), castOn);
        if (name.empty())
            continue;
        best = u;
        bestCastOn = castOn;
        bestSpell = name;
        bestDist = dist;
    }
    if (best)
    {
        if (spell) *spell = bestSpell;
        if (spellTarget) *spellTarget = bestCastOn;
    }
    return best;
}

bool TidewalkerTrashTrigger::IsActive()
{
    switch (kind)
    {
        case Kind::Taunt:     return TidewalkerTrash::TauntTarget(ai) != nullptr;
        case Kind::Interrupt: return TidewalkerTrash::InterruptTarget(ai) != nullptr;
        case Kind::Purge:     return TidewalkerTrash::PurgeTarget(ai) != nullptr;
        default:              return TidewalkerTrash::TranqShotTarget(ai) != nullptr;
    }
}

TidewalkerTrashAction::TidewalkerTrashAction(PlayerbotAI* ai, Kind kind, std::string const& name)
    : CastSpellAction(ai,
        kind == Kind::Taunt ? (ai->GetBot()->getClass() == CLASS_PALADIN ? "righteous defense" :
                               ai->GetBot()->getClass() == CLASS_DRUID ? "growl" : "taunt") :
        kind == Kind::Purge ? (ai->GetBot()->getClass() == CLASS_PRIEST ? "dispel magic" :
                               ai->GetBot()->getClass() == CLASS_MAGE ? "spellsteal" : "purge") :
        kind == Kind::TranqShot ? "tranquilizing shot" :
        (ai->GetBot()->getClass() == CLASS_ROGUE ? "kick" : ai->GetBot()->getClass() == CLASS_MAGE ? "counterspell" :
         ai->GetBot()->getClass() == CLASS_WARRIOR ? "pummel" : "earth shock")),
      kind(kind)
{
    this->name = name;
}

// Returns the unit the spell is cast on (the Warrior's victim for Righteous Defense).
Unit* TidewalkerTrashAction::Resolve(std::string* spell)
{
    switch (kind)
    {
        case Kind::Taunt:
        {
            Unit* castOn = nullptr;
            Unit* mob = TidewalkerTrash::TauntTarget(ai, spell, &castOn);
            return mob ? castOn : nullptr;
        }
        case Kind::Interrupt: return TidewalkerTrash::InterruptTarget(ai, spell);
        case Kind::Purge:     return TidewalkerTrash::PurgeTarget(ai, spell);
        default:
        {
            Unit* u = TidewalkerTrash::TranqShotTarget(ai);
            if (u && spell) *spell = "tranquilizing shot";
            return u;
        }
    }
}

Unit* TidewalkerTrashAction::GetTarget() { return Resolve(nullptr); }

bool TidewalkerTrashAction::isUseful()
{
    std::string spell;
    Unit* target = Resolve(&spell);
    if (!target || spell.empty())
        return false;
    SetSpellName(spell);
    return CastSpellAction::isUseful();
}

bool TidewalkerTrashAction::isPossible()
{
    return CastSpellAction::isPossible();
}

bool TidewalkerTrashAction::Execute(Event& event)
{
    std::string spell;
    Unit* target = Resolve(&spell);
    if (!target || spell.empty())
        return false;
    // The claim is on the murloc (for a paladin taunt: the Warrior attacking `target`).
    Unit* mob = target;
    if (kind == Kind::Taunt)
        mob = TidewalkerTrash::TauntTarget(ai);
    if (!mob)
        return false;
    uint32 const window = kind == Kind::Taunt ? P::TAUNT_CLAIM_MS : kind == Kind::Interrupt ? P::INTERRUPT_CLAIM_MS :
        kind == Kind::Purge ? P::PURGE_CLAIM_MS : P::TRANQ_CLAIM_MS;
    if (!TryClaim(kind, mob, bot, window))
        return false;
    SetSpellName(spell);
    bool const cast = CastSpellAction::Execute(event);
    GroupBotTrace::LogReason(ai, KindName(kind), cast ? "cast" : "cast_failed", mob,
        "spell=" + spell + ";on=" + std::string(target->GetName()));
    return cast;
}
