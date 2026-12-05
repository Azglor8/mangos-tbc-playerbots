#include "playerbot/playerbot.h"
#include "OfftankStrategy.h"
#include "playerbot/AiFactory.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "playerbot/strategy/values/RtiTargetValue.h"
#include "playerbot/strategy/actions/PullCcActions.h"
#include "RaidTrashCcHelpers.h"
#include "RaidTankPoolHelpers.h"
#include "TankPullLogicPolicy.h"
#include "SerpentshrineHelpers.h"
#include "Spells/SpellMgr.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include <iomanip>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <vector>

using namespace ai;

bool ai::IsOfftankEligible(PlayerbotAI* ai)
{
    if (!ai || !ai->ContainsStrategy(STRATEGY_TYPE_TANK, BotState::BOT_STATE_COMBAT)) return false;
    Player* bot = ai->GetBot();
    uint8 const spec = AiFactory::GetPlayerSpecTab(bot);
    return (bot->getClass() == CLASS_WARRIOR && spec == 2) ||
        (bot->getClass() == CLASS_PALADIN && spec == 1) ||
        (bot->getClass() == CLASS_DRUID && spec == 1 && ai->HasStrategy("tank feral", BotState::BOT_STATE_COMBAT));
}

bool ai::IsOfftank(PlayerbotAI* ai)
{
    return ai && (ai->HasStrategy("offtank", BotState::BOT_STATE_COMBAT) ||
        ai->HasStrategy("offtank2", BotState::BOT_STATE_COMBAT)) && IsOfftankEligible(ai);
}

bool ai::IsOfftank2(PlayerbotAI* ai)
{
    return ai && ai->HasStrategy("offtank2", BotState::BOT_STATE_COMBAT) && IsOfftankEligible(ai);
}

bool ai::IsMaintank(PlayerbotAI* ai)
{
    return ai && ai->HasStrategy("maintank", BotState::BOT_STATE_COMBAT) && IsOfftankEligible(ai);
}

bool ai::IsOfftankOverridden(PlayerbotAI* ai)
{
    // These existing encounters own tank assignments and/or CC independently of generic assist.
    // Before (Maiden added 2026-10-14, Nightbane 2026-10-15):
    // ... "attumen", "curator", "ilhoof", "aran", "netherspite", "prince malchezaar", "gruul" })
    for (char const* name : { "offtank override", "high king maulgar", "warp splinter", "kargath",
        "nethermancer sepethrea", "mekgineer steamrigger", "skarloc", "attumen", "curator", "ilhoof", "aran", "netherspite", "prince malchezaar", "gruul", "maiden",
        // Before (Doomwalker/Kazzak added 2026-10-26): "nightbane" })
        // Before (Magtheridon added 2026-10-27): "nightbane", "doomwalker", "kazzak" })
        // Magtheridon auto-skulls the kill-target channeler and assigns it to the kill-group tank.
        // Before (Hydross added 2026-11-14): "nightbane", "doomwalker", "kazzak", "magtheridon" })
        // Hydross elects its frost / nature resistance tanks itself.
        // Before (Lurker added 2026-11-14): "nightbane", "doomwalker", "kazzak", "magtheridon", "hydross" })
        // The Lurker assigns its submerge Guardians to the spare tanks.
        // Before Morogrim: "nightbane", "doomwalker", "kazzak", "magtheridon", "hydross", "lurker" })
        // Before Karathress: "nightbane", "doomwalker", "kazzak", "magtheridon", "hydross", "lurker", "morogrim" })
        // Before Lady Vashj: "nightbane", "doomwalker", "kazzak", "magtheridon", "hydross", "lurker", "morogrim", "karathress" })
        // Lady Vashj gives the Coilfang Elites to the off-tanks itself.
        // Before Leotheras the list ended with "vashj".
        // Before Tempest Keep (2026-11-15) the list ended with "leotheras"; Al'ar, Void Reaver and
        // Solarian assign platform / ember / priest tanks themselves.
        // Before Kael'thas (2026-11-15) the list ended with "solarian"; Kael assigns advisor / weapon / phoenix tanks.
        "nightbane", "doomwalker", "kazzak", "magtheridon", "hydross", "lurker", "morogrim", "karathress", "vashj", "leotheras",
        "alar", "void reaver", "solarian", "kaelthas" })
        if (ai->HasStrategy(name, BotState::BOT_STATE_COMBAT)) return true;
    return false;
}

bool ai::IsOfftankGeneralCombat(PlayerbotAI* ai)
{
    return IsOfftank(ai) && !IsOfftankOverridden(ai);
}

bool ai::IsOfftankSkullTarget(PlayerbotAI* ai, Unit* target)
{
    if (RaidTankPool::AllowsSkullAssist(ai, target))
        return false;
    // 2026-12-03: only CC'd mobs remain, so every tank takes the cleanup Skull.
    if (RaidTrashCc::IsCleanupTarget(ai, target))
        return false;
    Group* group = ai->GetBot()->GetGroup();
    return target && group && IsOfftankGeneralCombat(ai) &&
        target->GetObjectGuid() == ObjectGuid(group->GetTargetIcon(7));
}

namespace
{
    bool HasIncapacitate(SpellEntry const* spell, uint32 depth = 0)
    {
        if (!spell) return false;
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            switch (spell->EffectApplyAuraName[i])
            {
                case SPELL_AURA_MOD_STUN:
                case SPELL_AURA_MOD_CONFUSE:
                case SPELL_AURA_MOD_FEAR:
                case SPELL_AURA_MOD_CHARM: return true;
                default: break;
            }
            // Charge/Intercept can apply their stun through a triggered child spell.
            if (depth < 2 && spell->EffectTriggerSpell[i] &&
                HasIncapacitate(sServerFacade.LookupSpellInfo(spell->EffectTriggerSpell[i]), depth + 1)) return true;
        }
        return false;
    }

    class OfftankMultiplier : public Multiplier
    {
    public:
        OfftankMultiplier(PlayerbotAI* ai) : Multiplier(ai, "offtank skull protection") {}
        float GetValue(Action* action) override
        {
            if (!action || !IsOfftankGeneralCombat(ai)) return 1.0f;
            if (action->getName() == "melee" && IsOfftankSkullTarget(ai, AI_VALUE(Unit*, "current target")))
            {
                bot->AttackStop();
                return 0.0f;
            }
            return 1.0f;
        }
    };
}

bool ai::IsOfftankSupportVictim(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai->GetBot();
    Unit* victim = target ? target->GetVictim() : nullptr;
    Player* member = victim ? victim->GetBeneficiaryPlayer() : nullptr;
    return bot->GetGroup() && member && member->GetGroup() == bot->GetGroup() &&
        member->IsInWorld() && member->IsAlive() && member->GetMap() == bot->GetMap() &&
        !PlayerbotAI::IsTank(member);
}

bool ai::OfftankAllowsControlSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!IsOfftankGeneralCombat(ai) || !spell) return true;
    // Ordinary snares, roots, taunts and non-incapacitating interrupts remain available.
    if (!HasIncapacitate(spell)) return true;
    bool allowed = IsOfftankSupportVictim(ai, target);
    if (IsAreaOfEffectSpell(spell))
    {
        allowed = false;
        float radius = 0.0f;
        for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (SpellRadiusEntry const* entry = sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[i]))
                radius = std::max(radius, GetSpellRadius(entry));
        Player* bot = ai->GetBot();
        // Tank area controls (War Stomp, Intimidating Shout) are centered on the caster.
        for (ObjectGuid const& guid : ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets no los")->Get())
        {
            Unit* enemy = ai->GetUnit(guid);
            if (IsGroupEngagedAoeTarget(ai, enemy) && IsOfftankSupportVictim(ai, enemy) &&
                bot->IsWithinDistInMap(enemy, radius) && bot->IsWithinLOSInMap(enemy))
            {
                allowed = true;
                break;
            }
        }
    }
    GroupBotTrace::LogReason(ai, "offtank_control|" + std::to_string(spell->Id),
        allowed ? "support_rescue" : "reserved_for_support_rescue", target);
    return allowed;
}

bool OfftankAssistTrigger::IsActive()
{
    if (!IsOfftankGeneralCombat(ai)) return false;
    Unit* desired = AI_VALUE(Unit*, "tank target");
    Unit* current = AI_VALUE(Unit*, "current target");
    return desired != current || (!desired && bot->GetVictim());
}

bool OfftankRescueControlTrigger::IsActive()
{
    return IsOfftankGeneralCombat(ai) && IsOfftankSupportVictim(ai, AI_VALUE(Unit*, "current target"));
}

void OfftankStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Reuse the action name so existing encounter evacuation/target locks still apply.
    triggers.push_back(new TriggerNode("offtank assist", NextAction::array(0, new NextAction("tank assist", 60.0f), nullptr)));
    char const* control = ai->GetBot()->getClass() == CLASS_PALADIN ? "hammer of justice" :
        (ai->GetBot()->getClass() == CLASS_DRUID ? "bash" : "concussion blow");
    triggers.push_back(new TriggerNode("offtank rescue control", NextAction::array(0, new NextAction(control, 59.0f), nullptr)));
}

void OfftankStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new OfftankMultiplier(ai));
}

// ---------------------------------------------------------------------------
// AiPlayerbot.TankPullLogic (2026-10-16)
// A real player's attack/pull command (selection or RTI) is treated as "engage
// this pack". The .maintank (or a human tank) owns the skull; every other tank
// specialisation bot takes a random free mob near the commanded one, skipping
// the reserved skull, CC-marked mobs and mobs that are already controlled.
// Policy ordering lives in TankPullLogicPolicy.h (unit tested); this part only
// gathers world state.
// ---------------------------------------------------------------------------
namespace
{
    struct TankPullClaim
    {
        uint32 groupId;
        ObjectGuid target;
        uint32 timeMs;
    };

    // Commands reach all tank bots in the same world tick, so a tank's choice is
    // not yet visible as a victim (pulls cast later). Remember recent choices so
    // later tanks spread across the pack. Bots of different maps can update on
    // different map threads, hence the lock.
    std::mutex tankPullClaimLock;
    std::unordered_map<uint64, TankPullClaim> tankPullClaims; // bot guid -> claim
    uint32 const TANK_PULL_CLAIM_MS = 8000;
    float const TANK_PULL_MAX_DZ = 6.0f; // reject mobs on another floor/ledge

    bool IsTankPullCcMarked(Group* group, Unit* unit)
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
            if (memberAi && RaidTrashCc::IsPoolCcTarget(memberAi, unit))
                return true;
        }
        ObjectGuid const guid = unit->GetObjectGuid();
        for (int index = 0; index < 7; ++index) // skull (7) is never a CC marker
        {
            if (group->GetTargetIcon(index) != guid)
                continue;
            if (sPlayerbotAIConfig.tankPullLogicCcMarkers.count(uint32(index)))
                return true;
            // Any group bot's own "rti cc" icon is also a CC marker (default moon).
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                PlayerbotAI* memberAi = member ? member->GetPlayerbotAI() : nullptr;
                if (memberAi && RtiTargetValue::GetRtiIndex(
                        memberAi->GetAiObjectContext()->GetValue<std::string>("rti cc")->Get()) == index)
                    return true;
            }
        }
        return false;
    }

    std::string TankPullUnitDesc(Unit* unit)
    {
        if (!unit) return "none";
        std::ostringstream out;
        out << unit->GetName() << "#" << unit->GetObjectGuid().GetCounter();
        return out.str();
    }
}

bool ai::IsTankPullLogicActive(PlayerbotAI* ai)
{
    // Encounter strategies that own tank assignments keep their own handling.
    return sPlayerbotAIConfig.tankPullLogic && ai && ai->GetBot()->GetGroup() &&
        ai->ContainsStrategy(STRATEGY_TYPE_TANK, BotState::BOT_STATE_COMBAT) && !IsOfftankOverridden(ai);
}

Unit* ai::SelectTankPullLogicTarget(PlayerbotAI* ai, Unit* anchor, std::function<bool(Unit*)> const& usable,
    char const* command)
{
    Player* bot = ai->GetBot();
    Group* group = bot->GetGroup();
    if (!anchor || !group || !anchor->IsInWorld() || anchor->GetMap() != bot->GetMap())
        return anchor;

    uint32 const now = WorldTimer::getMSTime();
    if (bot->GetMapId() == 548)
        if (Unit* council = Serpentshrine::GetKarathressPullTarget(ai, anchor))
            if (usable(council))
                return council;
    // Greyheart Spellbinders around Leotheras sit ~17 yd apart; expand pack search so `/raid @tank attack` splits them.
    float const radius = (bot->GetMapId() == 548 && anchor->GetEntry() == 21806)
        ? std::max(sPlayerbotAIConfig.tankPullLogicRadius, 25.0f)
        : sPlayerbotAIConfig.tankPullLogicRadius;
    ObjectGuid const skullGuid = group->GetTargetIcon(7);
    bool const selfMaintank = IsMaintank(ai);

    // Who owns the skull, and which mobs other tanks already hold.
    bool skullOwnerPresent = selfMaintank;
    std::map<ObjectGuid, std::set<ObjectGuid>> holders; // target -> tanks holding it
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || member == bot || !member->IsInWorld() || !member->IsAlive() || member->GetMap() != bot->GetMap())
            continue;
        PlayerbotAI* memberAi = member->GetPlayerbotAI();
        bool const human = member->isRealPlayer();
        if ((memberAi && !human && IsMaintank(memberAi)) || (human && PlayerbotAI::IsTank(member)))
            skullOwnerPresent = true;
        if (PlayerbotAI::IsTank(member) && member->GetVictim())
            holders[member->GetVictim()->GetObjectGuid()].insert(member->GetObjectGuid());
    }
    {
        std::lock_guard<std::mutex> guard(tankPullClaimLock);
        for (auto it = tankPullClaims.begin(); it != tankPullClaims.end();)
        {
            if (now - it->second.timeMs > TANK_PULL_CLAIM_MS)
            {
                it = tankPullClaims.erase(it);
                continue;
            }
            if (it->second.groupId == group->GetId() && it->first != bot->GetObjectGuid().GetRawValue())
                holders[it->second.target].insert(ObjectGuid(it->first));
            ++it;
        }
    }
    // Offtank roles never take skull (IsOfftankSkullTarget); others only when nobody owns it.
    bool const skullReserved = !skullGuid.IsEmpty() && (skullOwnerPresent || IsOfftank(ai));

    // The commanded mob plus its pack: creatures within radius, on the same floor and
    // in line of sight of the commanded mob.
    // Before (2026-10-16 first version): centre-to-centre distance.
    //     if (anchor->GetDistance(unit, true, DIST_CALC_NONE) > radius || ...
    // Large mobs (Gruul's Lair Lair Brute + Gronn-Priest spawn groups, bounding radius
    // ~2.75 at scale 1.25) stand 10-12 yd apart centre to centre while visually touching,
    // so the whole pack was rejected (trace pack=1). Use the edge gap (bounding radius),
    // which matches what the player sees as "right next to".
    // The grid search is padded so large mobs whose centres lie beyond `radius` are visited.
    float const searchRadius = radius + 10.0f;
    std::list<Unit*> nearby;
    MaNGOS::AnyUnitInObjectRangeCheck check(anchor, searchRadius);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
    Cell::VisitAllObjects(anchor, searcher, searchRadius);

    bool const reasonTrace = GroupBotTrace::IsReasonTrace(ai);
    std::ostringstream rejected;
    auto reject = [&](Unit* unit, char const* why)
    {
        if (reasonTrace)
            rejected << TankPullUnitDesc(unit) << ":" << why << ":edge="
                << std::fixed << std::setprecision(1) << anchor->GetDistance(unit, true, DIST_CALC_BOUNDING_RADIUS)
                << ":centre=" << anchor->GetDistance(unit, true, DIST_CALC_NONE) << ",";
    };

    std::vector<Unit*> units{ anchor };
    for (Unit* unit : nearby)
    {
        if (!unit || unit == anchor || unit == bot || !unit->IsInWorld() || !unit->IsAlive() ||
            unit->GetTypeId() != TYPEID_UNIT)
            continue;
        Creature* creature = static_cast<Creature*>(unit);
        if (creature->IsPet() || creature->IsTotem() || creature->IsCritter())
            continue;
        // Skip banished Leotheras while pulling the Greyheart Spellbinders.
        if (anchor->GetEntry() == 21806 && creature->GetEntry() == 21215)
            continue;
        if (anchor->GetDistance(unit, true, DIST_CALC_BOUNDING_RADIUS) > radius)
            continue; // ordinary out-of-pack mob; not worth tracing
        if (!creature->GetOwnerGuid().IsEmpty()) { reject(unit, "owned"); continue; }
        if (std::abs(unit->GetPositionZ() - anchor->GetPositionZ()) > TANK_PULL_MAX_DZ) { reject(unit, "other_floor"); continue; }
        if (!anchor->IsWithinLOSInMap(unit)) { reject(unit, "no_los"); continue; }
        if (!bot->CanAttack(unit) || !sServerFacade.IsHostileTo(bot, unit)) { reject(unit, "not_hostile"); continue; }
        if (PlayerbotAI::IsGroupMember(bot, unit)) { reject(unit, "group_member"); continue; }
        if (!unit->IsVisibleForOrDetect(bot, bot->GetCamera().GetBody(), true)) { reject(unit, "not_visible"); continue; }
        units.push_back(unit);
    }

    std::vector<TankPullLogicPolicy::Candidate> candidates;
    candidates.reserve(units.size());
    for (Unit* unit : units)
    {
        TankPullLogicPolicy::Candidate c;
        c.isAnchor = unit == anchor;
        c.isSkull = !skullGuid.IsEmpty() && unit->GetObjectGuid() == skullGuid;
        c.ccMarked = IsTankPullCcMarked(group, unit);
        c.activeCc = PossibleAttackTargetsValue::HasBreakableCC(unit, bot) ||
            PossibleAttackTargetsValue::HasUnBreakableCC(unit, bot) || IsPullCcApplied(ai, unit);
        auto held = holders.find(unit->GetObjectGuid());
        c.claims = held == holders.end() ? 0 : uint32(held->second.size());
        c.tieBreak = urand(0, 0xFFFF);
        candidates.push_back(c);
    }

    Unit* chosen = nullptr;
    for (std::size_t index : TankPullLogicPolicy::Order(candidates, selfMaintank, skullReserved))
    {
        if (usable(units[index]))
        {
            chosen = units[index];
            break;
        }
        reject(units[index], "unusable");
    }

    if (chosen)
    {
        std::lock_guard<std::mutex> guard(tankPullClaimLock);
        tankPullClaims[bot->GetObjectGuid().GetRawValue()] = { group->GetId(), chosen->GetObjectGuid(), now };
    }

    if (reasonTrace)
    {
        std::ostringstream details;
        details << "command=" << command << ";anchor=" << TankPullUnitDesc(anchor)
            << ";skull_guid=" << skullGuid.GetCounter() << ";maintank=" << selfMaintank
            << ";skull_reserved=" << skullReserved << ";pack=" << units.size() << ";radius=" << radius;
        // Every pack member with its policy flags (s=skull c=cc-marked a=active-cc h=claims).
        details << ";members=";
        for (std::size_t i = 0; i < units.size(); ++i)
            details << TankPullUnitDesc(units[i]) << ":s" << candidates[i].isSkull << "c" << candidates[i].ccMarked
                << "a" << candidates[i].activeCc << "h" << candidates[i].claims << ",";
        details << ";rejected=" << rejected.str();
        GroupBotTrace::LogReason(ai, "tank_pull_logic",
            !chosen ? "no_free_target" : (chosen == anchor ? "commanded_target" :
                (chosen->GetObjectGuid() == skullGuid ? "maintank_skull" : "pack_target")), chosen, details.str());
    }

    return chosen;
}
