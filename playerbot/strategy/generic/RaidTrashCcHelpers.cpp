#include "playerbot/playerbot.h"
#include "RaidTrashCcHelpers.h"
#include "TempestKeepTrashPolicy.h"
#include "TempestKeepTrashStrategy.h"
#include "SerpentshrineTrashPolicy.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "playerbot/strategy/values/RtiTargetValue.h"
#include "playerbot/strategy/values/TargetValue.h"
#include "Spells/Spell.h"
#include "Spells/SpellMgr.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include <algorithm>
#include <limits>
#include <set>
#include <sstream>

using namespace ai;
using namespace ai::RaidTrashCc;
namespace P = ai::RaidTrashCcPolicy;
namespace SP = ai::SerpentshrineTrashPolicy;

namespace
{
    constexpr uint32 SCAN_INTERVAL_MS = 250;
    constexpr float SCAN_RANGE = 100.0f;
    constexpr uint32 FAIL_TRANSIENT_MS = 4000;
    constexpr uint32 FAIL_PERMANENT_MS = 60000;
    constexpr char const* AOE_SUSPENDED_KEY = "raid trash cc aoe suspended";

    // Triggered effect spell for Freezing Trap (Rank 3) used to validate MECHANIC_FREEZE immunity.
    constexpr uint32 SPELL_FREEZING_TRAP_EFFECT = 14309;
    // Root spell IDs for AoE/cleave/splash spells that do not always report IsAreaOfEffectSpell().
    constexpr uint32 ROOT_FREEZING_TRAP = 1499;
    constexpr uint32 ROOT_CONSECRATION = 26573;
    constexpr uint32 ROOT_SEED_OF_CORRUPTION = 27243;
    constexpr uint32 ROOT_MAGMA_TOTEM = 8190;
    constexpr uint32 ROOT_FIRE_NOVA_TOTEM = 1535;
    constexpr uint32 ROOT_SWIPE = 779;
    constexpr uint32 ROOT_CLEAVE = 845;
    constexpr uint32 ROOT_WHIRLWIND = 1680;
    constexpr uint32 ROOT_THUNDER_CLAP = 6343;
    constexpr uint32 ROOT_MULTI_SHOT = 2643;
    constexpr uint32 ROOT_BLADE_FLURRY = 13877;
    constexpr uint32 ROOT_SWEEPING_STRIKES = 12328;
    constexpr uint32 ROOT_EXPLOSIVE_TRAP = 13813;
    constexpr uint32 ROOT_IMMOLATION_TRAP = 13795;
    constexpr uint32 ROOT_FROST_TRAP = 13809;

    uint64 Raw(ObjectGuid guid) { return guid.GetRawValue(); }
    bool IsBot(Player* p) { return p && p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer(); }

    bool IsConfiguredMap(uint32 mapId)
    {
        return sPlayerbotAIConfig.raidTrashCcEnabled &&
            sPlayerbotAIConfig.raidTrashCcMaps.count(mapId) > 0;
    }

    // Known SSC (548) and Tempest Keep (550) boss and boss-add entries so auto trash CC
    // never activates during a boss encounter even on the very first tick before a boss
    // fight strategy switches on.
    bool IsBossOrEncounterAdd(Unit const* unit)
    {
        if (!unit || !unit->IsCreature())
            return false;
        CreatureInfo const* info = static_cast<Creature const*>(unit)->GetCreatureInfo();
        if (info && info->Rank == CREATURE_ELITE_WORLDBOSS)
            return true;
        switch (unit->GetEntry())
        {
            // SSC bosses & encounter adds
            case 21212: // Lady Vashj
            case 21213: // Morogrim Tidewalker
            case 21214: // Fathom-Lord Karathress
            case 21215: // Leotheras the Blind
            case 21216: // Hydross the Unstable
            case 21217: // The Lurker Below
            case 21964: // Fathom-Guard Caribdis
            case 21965: // Fathom-Guard Tidalvess
            case 21966: // Fathom-Guard Sharkkis
            case 21806: // Greyheart Spellbinder (Leotheras pre-pull)
            case 21857: // Inner Demon
            case 21875: // Shadow of Leotheras
            case 22035: // Pure Spawn of Hydross
            case 22036: // Tainted Spawn of Hydross
            case 21865: // Coilfang Ambusher (Lurker)
            case 21873: // Coilfang Guardian (Lurker)
            case 21920: // Tidewalker Lurker (Morogrim murlocs)
            case 21958: // Enchanted Elemental (Vashj)
            case 22009: // Tainted Elemental (Vashj)
            case 22055: // Coilfang Elite (Vashj)
            case 22056: // Coilfang Strider (Vashj)
            case 22140: // Toxic Spore Bat (Vashj)
            // Tempest Keep bosses & encounter adds
            case 18805: // High Astromancer Solarian
            case 19514: // Al'ar
            case 19516: // Void Reaver
            case 19622: // Kael'thas Sunstrider
            case 20060: // Lord Sanguinar
            case 20062: // Grand Astromancer Capernian
            case 20063: // Master Engineer Telonicus
            case 20064: // Thaladred the Darkener
            case 19551: // Ember of Al'ar
            case 18925: // Solarium Agent
            case 18806: // Solarium Priest
            case 21268: // Netherstrand Longbow
            case 21269: // Devastation
            case 21270: // Cosmic Infuser
            case 21271: // Infinity Blades
            case 21272: // Warp Slicer
            case 21273: // Phaseshift Bulwark
            case 21274: // Staff of Disintegration
            case 21362: // Phoenix
            case 21364: // Phoenix Egg
                return true;
            default:
                return false;
        }
    }

    bool HasActiveBossStrategy(Player* member)
    {
        PlayerbotAI* mai = member ? member->GetPlayerbotAI() : nullptr;
        if (!mai) return false;
        static char const* const bossStrats[] = {
            "hydross", "lurker", "morogrim", "karathress", "vashj", "leotheras",
            "alar", "void reaver", "solarian", "kaelthas"
        };
        for (char const* s : bossStrats)
            if (mai->HasStrategy(s, BotState::BOT_STATE_COMBAT))
                return true;
        return false;
    }

    std::vector<Player*> GroupMembers(PlayerbotAI* ai, bool livingOnly)
    {
        std::vector<Player*> out;
        Player* bot = ai->GetBot();
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* p = ref->getSource();
                if (!p || !p->IsInWorld() || p->GetMap() != bot->GetMap()) continue;
                if (livingOnly && !p->IsAlive()) continue;
                out.push_back(p);
            }
        }
        else if (bot->IsInWorld() && (!livingOnly || bot->IsAlive()))
            out.push_back(bot);
        std::sort(out.begin(), out.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return out;
    }

    void Share(PlayerbotAI* ai, RaidTrashCcState const& state)
    {
        if (Group* group = ai->GetBot()->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* p = ref->getSource();
                if (p && p->IsInWorld() && p->GetMap() == ai->GetBot()->GetMap() && p->GetPlayerbotAI())
                    p->GetPlayerbotAI()->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Set(state);
            }
        }
        else if (ai)
        {
            ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Set(state);
        }
    }

    void SuspendAoeForGroup(PlayerbotAI* ai)
    {
        for (Player* member : GroupMembers(ai, true))
        {
            if (!IsBot(member) || !member->IsInCombat()) continue;
            PlayerbotAI* mai = member->GetPlayerbotAI();
            auto suspendedVal = mai->GetAiObjectContext()->GetValue<bool>("manual bool", AOE_SUSPENDED_KEY);
            if (mai->HasStrategy("aoe", BotState::BOT_STATE_COMBAT))
            {
                mai->ChangeStrategy("-aoe", BotState::BOT_STATE_COMBAT);
                suspendedVal->Set(true);
                GroupBotTrace::LogCcGate(mai, "raid_trash_cc_aoe", "action=suspend_aoe;result=removed_temporary");
            }
        }
    }

    void RestoreAoeForBot(PlayerbotAI* ai)
    {
        if (!ai || ai->IsRealPlayer()) return;
        auto suspendedVal = ai->GetAiObjectContext()->GetValue<bool>("manual bool", AOE_SUSPENDED_KEY);
        if (!suspendedVal->Get()) return;
        suspendedVal->Set(false);
        if (!ai->HasStrategy("aoe", BotState::BOT_STATE_COMBAT))
        {
            ai->ChangeStrategy("+aoe", BotState::BOT_STATE_COMBAT);
            GroupBotTrace::LogCcGate(ai, "raid_trash_cc_aoe", "action=restore_aoe;result=restored");
        }
    }

    void RestoreAoeForGroup(PlayerbotAI* ai)
    {
        for (Player* member : GroupMembers(ai, false))
            if (IsBot(member))
                RestoreAoeForBot(member->GetPlayerbotAI());
    }

    bool MatchesSpellKindAura(SpellEntry const* s, P::SpellKind kind)
    {
        if (!s) return false;
        switch (kind)
        {
            case P::SpellKind::Polymorph:
                return s->Mechanic == MECHANIC_POLYMORPH;
            case P::SpellKind::Banish:
                return s->Mechanic == MECHANIC_BANISH;
            case P::SpellKind::Fear:
            case P::SpellKind::ScareBeast:
                if (s->Mechanic == MECHANIC_FEAR) return true;
                for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
                    if (s->EffectApplyAuraName[i] == SPELL_AURA_MOD_FEAR) return true;
                return false;
            case P::SpellKind::ShackleUndead:
                return s->Mechanic == MECHANIC_SHACKLE;
            case P::SpellKind::Hibernate:
            case P::SpellKind::WyvernSting:
                return s->Mechanic == MECHANIC_SLEEP;
            case P::SpellKind::EntanglingRoots:
                return s->Mechanic == MECHANIC_ROOT;
            case P::SpellKind::FreezingTrap:
                return s->Mechanic == MECHANIC_FREEZE;
            case P::SpellKind::Blind:
                return s->Mechanic == MECHANIC_DISORIENTED;
            case P::SpellKind::Repentance:
                return s->Mechanic == MECHANIC_KNOCKOUT;
            default:
                return false;
        }
    }

    bool IsAnyCcAura(SpellEntry const* s)
    {
        if (!s) return false;
        switch (s->Mechanic)
        {
            case MECHANIC_POLYMORPH:
            case MECHANIC_BANISH:
            case MECHANIC_FEAR:
            case MECHANIC_SHACKLE:
            case MECHANIC_SLEEP:
            case MECHANIC_FREEZE:
            case MECHANIC_DISORIENTED:
            case MECHANIC_KNOCKOUT:
            case MECHANIC_SAPPED:
            case MECHANIC_ROOT:
                return true;
            default:
                return false;
        }
    }

    int32 RemainingCcMs(Unit const* u, P::SpellKind kind, ObjectGuid caster = ObjectGuid())
    {
        int32 best = -1;
        if (!u) return best;
        for (auto const& pair : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = pair.second;
            if (!h || h->IsDeleted() || !MatchesSpellKindAura(h->GetSpellProto(), kind)) continue;
            if (caster && h->GetCasterGuid() != caster) continue;
            int32 const d = h->GetAuraDuration();
            best = std::max(best, d < 0 ? std::numeric_limits<int32>::max() : d);
        }
        return best;
    }

    bool HasAnyActiveCc(Unit const* u)
    {
        if (!u) return false;
        for (auto const& pair : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = pair.second;
            if (h && !h->IsDeleted() && IsAnyCcAura(h->GetSpellProto()))
                return true;
        }
        return false;
    }

    // Long crowd control only: 8 s fear shouts, stuns and Frost Nova do not make a
    // mob "held". Roots count only for Entangling Roots.
    bool IsHeldInCc(Unit const* u, bool& banished)
    {
        banished = false;
        bool held = false;
        for (auto const& pair : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = pair.second;
            if (!h || h->IsDeleted()) continue;
            SpellEntry const* s = h->GetSpellProto();
            if (!IsAnyCcAura(s) && !MatchesSpellKindAura(s, P::SpellKind::Fear)) continue;
            if (s->Mechanic == MECHANIC_ROOT && sSpellMgr.GetFirstSpellInChain(s->Id) != 339) continue;
            int32 const maxDuration = h->GetAuraMaxDuration();
            if (maxDuration >= 0 && maxDuration <= P::CLEANUP_MIN_CC_MS) continue;
            held = true;
            if (s->Mechanic == MECHANIC_BANISH) banished = true;
        }
        return held;
    }

    // Resolve the bot's learned spell ID and name for a SpellKind (0 if not learned).
    uint32 ResolveKnownSpell(PlayerbotAI* ai, P::SpellKind kind, std::string* outName = nullptr)
    {
        if (!ai || !ai->GetBot()) return 0;
        Player* bot = ai->GetBot();
        auto lookup = [&](char const* name) -> uint32
        {
            uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
            if (id && bot->HasSpell(id))
            {
                if (outName) *outName = name;
                return id;
            }
            return 0;
        };
        if (kind == P::SpellKind::Polymorph)
        {
            if (uint32 id = lookup("polymorph")) return id;
            if (uint32 id = lookup("polymorph: turtle")) return id;
            if (uint32 id = lookup("polymorph: pig")) return id;
            return 0;
        }
        P::SpellInfo const info = P::InfoOf(kind);
        if (info.kind == P::SpellKind::None) return 0;
        return lookup(info.name);
    }

    // Candidate CC spells offered by each DPS class.
    std::vector<P::SpellKind> ClassCcKinds(Player* p)
    {
        if (!p) return {};
        switch (p->getClass())
        {
            case CLASS_MAGE:
                return { P::SpellKind::Polymorph };
            case CLASS_WARLOCK:
                if (sPlayerbotAIConfig.raidTrashCcAllowFear)
                    return { P::SpellKind::Banish, P::SpellKind::Fear };
                return { P::SpellKind::Banish };
            case CLASS_PRIEST:
                return { P::SpellKind::ShackleUndead };
            case CLASS_DRUID:
                return { P::SpellKind::Hibernate, P::SpellKind::EntanglingRoots };
            case CLASS_HUNTER:
                return { P::SpellKind::ScareBeast, P::SpellKind::FreezingTrap, P::SpellKind::WyvernSting };
            case CLASS_ROGUE:
                return { P::SpellKind::Blind };
            case CLASS_PALADIN:
                return { P::SpellKind::Repentance };
            default:
                return {};
        }
    }

    bool IsImmuneToCcKind(Player* bot, Unit* target, SpellEntry const* spellInfo, P::SpellKind kind)
    {
        if (!bot || !target || !spellInfo) return true;
        if (kind == P::SpellKind::FreezingTrap)
        {
            // Freezing Trap's cast spell has Mechanic=0; validate immunity on Freezing Trap Effect (14309).
            if (target->IsCreature())
            {
                CreatureInfo const* cinfo = static_cast<Creature const*>(target)->GetCreatureInfo();
                if (cinfo && (cinfo->MechanicImmuneMask & (1u << (MECHANIC_FREEZE - 1))))
                    return true;
            }
            if (SpellEntry const* eff = sSpellTemplate.LookupEntry<SpellEntry>(SPELL_FREEZING_TRAP_EFFECT))
            {
                if (target->IsImmuneToSpell(eff, false, (1 << MAX_EFFECT_INDEX) - 1, bot))
                    return true;
            }
            return false;
        }
        if (!Spell::CheckTargetCreatureType(target, spellInfo))
            return true;
        if (spellInfo->HasAttribute(SPELL_ATTR_ONLY_OUTDOORS))
        {
            if (!bot->GetTerrain() || !bot->GetTerrain()->IsOutdoors(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))
                return true;
        }
        uint8 effectMask = 0;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spellInfo->Effect[i]) effectMask |= uint8(1 << i);
        if (target->IsImmuneToSpell(spellInfo, false, effectMask, bot))
            return true;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spellInfo->Effect[i] && target->IsImmuneToSpellEffect(spellInfo, SpellEffectIndex(i), false))
                return true;
        return false;
    }

    bool IsFailedPair(RaidTrashCcState const& state, uint64 mobGuid, P::SpellKind kind, uint32 now)
    {
        for (FailedPair const& fp : state.failed)
            if (fp.mob == mobGuid && fp.spell == kind && int32(fp.until - now) > 0)
                return true;
        return false;
    }

    // Collect living, engaged trash creatures fighting this group (raw combat relationships
    // plus nearby in-combat hostile creatures attacking group members/pets). Never invokes
    // dps target / tank target / possible targets values to avoid re-entrancy.
    bool CollectEngagedTrash(PlayerbotAI* ai, std::vector<Player*> const& members,
                             std::vector<Unit*>& outMobs, bool& bossDetected)
    {
        bossDetected = false;
        outMobs.clear();
        Player* bot = ai->GetBot();
        Group* group = bot->GetGroup();
        std::set<uint64> seen;

        auto inOurGroup = [&](Unit const* u) -> bool
        {
            if (!u) return false;
            Unit const* owner = u->GetOwner();
            Player const* p = u->IsPlayer() ? static_cast<Player const*>(u) :
                (owner && owner->IsPlayer() ? static_cast<Player const*>(owner) : nullptr);
            if (!p) return false;
            if (p == bot) return true;
            return group && group->IsMember(p->GetObjectGuid());
        };

        auto consider = [&](Unit* u)
        {
            if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature()) return;
            if (u->GetMap() != bot->GetMap() || !bot->CanAttack(u)) return;
            if (u->IsControlledByPlayer()) return;
            if (u->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE)) return;
            if (IsBossOrEncounterAdd(u))
            {
                if (u->IsInCombat()) bossDetected = true;
                return;
            }
            CreatureInfo const* cinfo = static_cast<Creature const*>(u)->GetCreatureInfo();
            if (!cinfo || cinfo->CreatureType == CREATURE_TYPE_CRITTER ||
                cinfo->CreatureType == CREATURE_TYPE_NOT_SPECIFIED ||
                cinfo->CreatureType == CREATURE_TYPE_TOTEM)
                return;
            if (static_cast<Creature const*>(u)->IsTotem()) return;
            if (!u->IsInCombat()) return;

            uint64 const raw = Raw(u->GetObjectGuid());
            if (!seen.insert(raw).second) return;
            outMobs.push_back(u);
        };

        for (Player* m : members)
        {
            if (HasActiveBossStrategy(m)) bossDetected = true;
            for (Unit* a : m->getAttackers()) consider(a);
            consider(m->GetVictim());
            if (Pet* pet = m->GetPet())
            {
                if (pet->IsInWorld() && pet->IsAlive())
                {
                    for (Unit* a : pet->getAttackers()) consider(a);
                    consider(pet->GetVictim());
                }
            }
        }

        // Also scan nearby in-combat hostile creatures whose threat list contains any group member
        // (catches polymorphed/banished/feared mobs that temporarily dropped off getAttackers()).
        std::list<Unit*> nearby;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, SCAN_RANGE);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(nearby, check);
        Cell::VisitAllObjects(bot, searcher, SCAN_RANGE);
        for (Unit* u : nearby)
        {
            if (!u || !u->IsInWorld() || !u->IsAlive() || !u->IsCreature() || !u->IsInCombat()) continue;
            if (!bot->CanAttack(u)) continue;
            bool fightingUs = inOurGroup(u->GetVictim());
            if (!fightingUs)
            {
                ThreatList const& tl = u->getThreatManager().getThreatList();
                for (HostileReference* ref : tl)
                {
                    if (ref && inOurGroup(ref->getTarget()))
                    {
                        fightingUs = true;
                        break;
                    }
                }
            }
            if (fightingUs) consider(u);
        }

        std::sort(outMobs.begin(), outMobs.end(), [](Unit* a, Unit* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return !bossDetected;
    }

    // Gather raid icons that are explicitly bound to a manual bot "rti cc" setting (or moon default),
    // skipping uncontrollable marks so CC-immune mobs cannot hijack a controller or manual exclusion.
    std::set<uint64> ManualCcMarkedGuids(PlayerbotAI* ai, Group* group, std::vector<Player*> const& members,
                                         std::set<uint64>& manualControllerGuids)
    {
        std::set<uint64> marked;
        manualControllerGuids.clear();
        if (!group || !ai) return marked;
        for (Player* m : members)
        {
            if (!IsBot(m)) continue;
            PlayerbotAI* mai = m->GetPlayerbotAI();
            std::string const rti = mai->GetAiObjectContext()->GetValue<std::string>("rti cc")->Get();
            int const idx = RtiTargetValue::GetRtiIndex(rti);
            if (idx >= 0 && idx < 7)
            {
                ObjectGuid const guid = group->GetTargetIcon(idx);
                if (guid)
                {
                    Unit* u = ai->GetUnit(guid);
                    if (!u || CanBotControlTarget(mai, u))
                    {
                        marked.insert(Raw(guid));
                        manualControllerGuids.insert(Raw(m->GetObjectGuid()));
                    }
                }
            }
        }
        if (ObjectGuid const moon = group->GetTargetIcon(4))
        {
            Unit* u = ai->GetUnit(moon);
            if (!u || IsManualCcMarkControllable(ai, u, 4))
                marked.insert(Raw(moon));
        }
        return marked;
    }

    std::string DescribeAssignments(std::vector<P::Assignment> const& list)
    {
        std::ostringstream out;
        for (P::Assignment const& a : list)
        {
            if (out.tellp()) out << ",";
            out << ObjectGuid(a.controller).GetCounter() << ">" << ObjectGuid(a.mob).GetCounter()
                << "(" << P::InfoOf(a.spell).name << ")";
        }
        return out.str();
    }

    P::Assignment const* FindAssignmentForBot(RaidTrashCcState const& state, Player* bot)
    {
        if (!state.active || !bot) return nullptr;
        uint64 const raw = Raw(bot->GetObjectGuid());
        for (P::Assignment const& a : state.assignments)
            if (a.controller == raw) return &a;
        return nullptr;
    }

    P::Assignment const* FindAssignmentForMob(RaidTrashCcState const& state, Unit const* unit)
    {
        if (!state.active || !unit) return nullptr;
        uint64 const raw = Raw(unit->GetObjectGuid());
        for (P::Assignment const& a : state.assignments)
            if (a.mob == raw) return &a;
        return nullptr;
    }

    bool AssignmentsDiffer(std::vector<P::Assignment> const& a, std::vector<P::Assignment> const& b)
    {
        if (a.size() != b.size()) return true;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i] != b[i]) return true;
        return false;
    }
}

void RaidTrashCc::Refresh(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot()) return;
    Player* bot = ai->GetBot();
    if (!bot->IsInWorld()) return;

    auto stateVal = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state");
    RaidTrashCcState state = stateVal->Get();
    uint32 const now = WorldTimer::getMSTime();

    if (!IsConfiguredMap(bot->GetMapId()) || !bot->GetGroup())
    {
        if (state.active || state.suppressedForPull || !state.assignments.empty())
        {
            state = RaidTrashCcState();
            state.scanned = now;
            stateVal->Set(state);
        }
        RestoreAoeForBot(ai);
        return;
    }

    if (state.scanned && WorldTimer::getMSTimeDiff(state.scanned, now) < SCAN_INTERVAL_MS)
        return;

    std::vector<Player*> const members = GroupMembers(ai, true);
    std::vector<Unit*> liveTrash;
    bool bossDetected = false;
    CollectEngagedTrash(ai, members, liveTrash, bossDetected);

    // Prune expired failure records.
    state.failed.erase(std::remove_if(state.failed.begin(), state.failed.end(),
        [now](FailedPair const& fp) { return int32(fp.until - now) <= 0; }), state.failed.end());

    P::Limits lim;
    lim.minMobs = sPlayerbotAIConfig.raidTrashCcMinMobs;
    lim.maxMobs = sPlayerbotAIConfig.raidTrashCcMaxMobs;
    lim.leaveUncontrolled = sPlayerbotAIConfig.raidTrashCcLeaveUncontrolled;
    lim.maxTargets = sPlayerbotAIConfig.raidTrashCcMaxTargets;
    lim.minDurationMs = sPlayerbotAIConfig.raidTrashCcMinDurationMs;

    // 2026-11-27: Coilfang Shatterer packs (9 mobs) are above the default MaxMobs (8)
    // and were AoE'd; keep the CC rotation for them and leave one Priestess as the kill target.
    bool shattererPack = false;
    std::vector<SP::PackMob> sscPackMobs;
    if (bot->GetMapId() == SP::MAP_SERPENTSHRINE)
    {
        std::vector<uint32> entries;
        entries.reserve(liveTrash.size());
        for (Unit* u : liveTrash)
        {
            entries.push_back(u->GetEntry());
            if (SP::IsShattererPackEntry(u->GetEntry()))
            {
                SP::PackMob pm;
                pm.guid = Raw(u->GetObjectGuid());
                pm.entry = u->GetEntry();
                pm.controlled = HasAnyActiveCc(u);
                pm.hpPct = u->GetHealthPercent();
                sscPackMobs.push_back(pm);
            }
        }
        shattererPack = SP::IsShattererPack(entries);
        lim.maxMobs = SP::PackMaxMobs(shattererPack, lim.maxMobs);
    }
    uint64 const focusPriestess = shattererPack ? SP::FocusPriestess(sscPackMobs) : 0;

    bool const wasActive = state.active;
    bool const wasSuppressed = state.suppressedForPull;

    if (bossDetected || liveTrash.empty())
    {
        state.active = false;
        state.suppressedForPull = false;
        state.liveCount = 0;
        state.assignments.clear();
        state.failed.clear();
        state.scanned = now;
        if (wasActive)
        {
            GroupBotTrace::LogCcGate(ai, "raid_trash_cc_pool",
                std::string("result=ended;reason=") + (bossDetected ? "boss_engaged" : "combat_cleared"));
        }
        Share(ai, state);
        RestoreAoeForGroup(ai);
        return;
    }

    uint32 const liveCount = uint32(liveTrash.size());
    state.liveCount = liveCount;
    P::UpdatePullPhase(liveCount, lim, state.active, state.suppressedForPull);

    if (!wasSuppressed && state.suppressedForPull)
    {
        state.assignments.clear();
        GroupBotTrace::LogCcGate(ai, "raid_trash_cc_pool",
            "result=skipped_upper_limit;live=" + std::to_string(liveCount) +
            ";max_mobs=" + std::to_string(lim.maxMobs));
    }

    if (!state.active)
    {
        if (wasActive)
        {
            GroupBotTrace::LogCcGate(ai, "raid_trash_cc_pool",
                "result=released;live=" + std::to_string(liveCount) +
                ";leave_uncontrolled=" + std::to_string(lim.leaveUncontrolled));
        }
        state.assignments.clear();
        state.scanned = now;
        Share(ai, state);
        RestoreAoeForGroup(ai);
        return;
    }

    // Build mob metadata and candidate (controller, mob, spell) edges.
    Group* group = bot->GetGroup();
    ObjectGuid const skullGuid = group ? group->GetTargetIcon(7) : ObjectGuid();
    ObjectGuid const crossGuid = group ? group->GetTargetIcon(6) : ObjectGuid();
    std::set<uint64> manualControllers;
    std::set<uint64> const manualMarked = ManualCcMarkedGuids(ai, group, members, manualControllers);

    std::vector<P::MobInfo> mobInfos;
    mobInfos.reserve(liveTrash.size());
    for (Unit* u : liveTrash)
    {
        uint64 const raw = Raw(u->GetObjectGuid());
        P::MobInfo mi;
        mi.guid = raw;
        mi.skull = skullGuid && u->GetObjectGuid() == skullGuid;
        mi.cross = crossGuid && u->GetObjectGuid() == crossGuid;
        // Shatterer pack: the focus Priestess is the raid kill target, never a CC slot.
        if (focusPriestess && raw == focusPriestess)
            mi.skull = true;
        mi.manualCc = manualMarked.count(raw) > 0 || TempestKeepTrash::IsSmithClaimedForMindControl(ai, u);
        mi.activeCc = HasAnyActiveCc(u);
        mi.hasDots = u->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE);
        mi.hpPct = u->GetHealthPercent();
        // Before (2026-11-27):
        // mi.priority = (bot->GetMapId() == MAP_TEMPEST_KEEP) ? TempestKeepTrashPolicy::CcPriority(u->GetEntry()) : 0;
        mi.priority = (bot->GetMapId() == MAP_TEMPEST_KEEP) ? TempestKeepTrashPolicy::CcPriority(u->GetEntry()) :
            (shattererPack ? SP::CcPriority(u->GetEntry()) : 0);
        mobInfos.push_back(mi);
    }

    std::vector<P::Edge> edges;
    for (Player* m : members)
    {
        if (!IsBot(m) || !m->IsAlive()) continue;
        if (PlayerbotAI::IsTank(m) || PlayerbotAI::IsHeal(m, true)) continue;
        if (manualControllers.count(Raw(m->GetObjectGuid())) > 0) continue;

        PlayerbotAI* mai = m->GetPlayerbotAI();
        if (!mai || !mai->HasStrategy("dungeon", BotState::BOT_STATE_COMBAT)) continue;
        std::vector<P::SpellKind> const kinds = ClassCcKinds(m);
        if (kinds.empty()) continue;

        for (P::SpellKind kind : kinds)
        {
            P::SpellInfo const sinfo = P::InfoOf(kind);
            if (sinfo.tier > 0 && sinfo.durationMs < lim.minDurationMs) continue;
            uint32 const spellId = ResolveKnownSpell(mai, kind);
            if (!spellId) continue;
            SpellEntry const* spellProto = sServerFacade.LookupSpellInfo(spellId);
            if (!spellProto) continue;

            bool const spellReady = m->IsSpellReady(spellId);

            for (Unit* u : liveTrash)
            {
                uint64 const mobRaw = Raw(u->GetObjectGuid());
                if (IsFailedPair(state, mobRaw, kind, now)) continue;
                if (IsImmuneToCcKind(m, u, spellProto, kind)) continue;

                bool const holding = RemainingCcMs(u, kind, m->GetObjectGuid()) > 0;
                P::Edge edge;
                edge.controller = Raw(m->GetObjectGuid());
                edge.mob = mobRaw;
                edge.spell = kind;
                edge.ready = spellReady;
                edge.alreadyHolding = holding;
                edges.push_back(edge);
            }
        }
    }

    std::vector<P::Assignment> next = P::Assign(state.assignments, mobInfos, edges, lim);

    if (next.empty())
    {
        // Nothing CC-able in this pack (e.g. all immune Colossi/Serpentguards/Marshals).
        // Do not suppress AoE when there are zero CC targets to protect.
        if (wasActive && !state.assignments.empty())
        {
            GroupBotTrace::LogCcGate(ai, "raid_trash_cc_pool",
                "result=no_controllable_targets;live=" + std::to_string(liveCount));
        }
        state.assignments.clear();
        state.scanned = now;
        Share(ai, state);
        RestoreAoeForGroup(ai);
        return;
    }

    bool const changed = !wasActive || AssignmentsDiffer(next, state.assignments);
    state.assignments = std::move(next);
    state.scanned = now;
    if (changed)
    {
        ++state.generation;
        GroupBotTrace::LogCcGate(ai, "raid_trash_cc_pool",
            "generation=" + std::to_string(state.generation) +
            ";live=" + std::to_string(liveCount) +
            ";assigned=" + std::to_string(state.assignments.size()) +
            ";pairs=" + DescribeAssignments(state.assignments));
        if (shattererPack)
            GroupBotTrace::LogCcGate(ai, "raid_trash_cc_pool",
                "result=shatterer_pack;max_mobs=" + std::to_string(lim.maxMobs) +
                ";focus_priestess=" + std::to_string(ObjectGuid(focusPriestess).GetCounter()));
    }

    Share(ai, state);
    SuspendAoeForGroup(ai);
}

bool RaidTrashCc::NeedsAoeRestore(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot() || ai->IsRealPlayer()) return false;
    bool const suspended = ai->GetAiObjectContext()->GetValue<bool>("manual bool", AOE_SUSPENDED_KEY)->Get();
    if (!suspended) return false;
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || !bot->IsInCombat() || !IsConfiguredMap(bot->GetMapId()) || !bot->GetGroup())
        return true;
    RaidTrashCcState const state = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Get();
    return !state.active || state.assignments.empty();
}

bool RaidTrashCc::RestoreAoe(PlayerbotAI* ai)
{
    if (!NeedsAoeRestore(ai)) return false;
    RestoreAoeForBot(ai);
    return true;
}

bool RaidTrashCc::IsActive(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot() || !IsConfiguredMap(ai->GetBot()->GetMapId())) return false;
    RaidTrashCcState const state = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Get();
    return state.active && !state.assignments.empty();
}

bool RaidTrashCc::IsPoolCcTarget(PlayerbotAI* ai, Unit const* unit)
{
    if (!ai || !unit || !ai->GetBot() || !IsConfiguredMap(ai->GetBot()->GetMapId())) return false;
    RaidTrashCcState const state = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Get();
    return FindAssignmentForMob(state, unit) != nullptr;
}

bool RaidTrashCc::HasActivePoolCcController(PlayerbotAI* ai, Unit const* unit)
{
    if (!ai || !unit || !ai->GetBot() || !IsConfiguredMap(ai->GetBot()->GetMapId())) return false;
    Player* bot = ai->GetBot();
    RaidTrashCcState const state = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Get();
    P::Assignment const* a = FindAssignmentForMob(state, unit);
    if (!a || !a->controller) return false;
    Unit* controllerUnit = ai->GetUnit(ObjectGuid(a->controller));
    Player* controller = controllerUnit ? dynamic_cast<Player*>(controllerUnit) : nullptr;
    return controller && controller->IsInWorld() && controller->IsAlive() &&
        controller->GetMap() == bot->GetMap() &&
        !controller->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) &&
        controller->IsWithinDistInMap(unit, 40.0f, false);
}

Unit* RaidTrashCc::GetAssignedTarget(PlayerbotAI* ai)
{
    if (!ai || !ai->GetBot() || !IsConfiguredMap(ai->GetBot()->GetMapId())) return nullptr;
    RaidTrashCcState const state = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Get();
    P::Assignment const* a = FindAssignmentForBot(state, ai->GetBot());
    if (!a) return nullptr;
    Unit* u = ai->GetUnit(ObjectGuid(a->mob));
    return (u && u->IsInWorld() && u->IsAlive() && u->GetMap() == ai->GetBot()->GetMap()) ? u : nullptr;
}

ControlDuty RaidTrashCc::GetControlDuty(PlayerbotAI* ai)
{
    ControlDuty duty;
    if (!ai || !ai->GetBot() || !ai->GetBot()->IsAlive() || !IsConfiguredMap(ai->GetBot()->GetMapId()))
        return duty;

    Player* bot = ai->GetBot();
    RaidTrashCcState const state = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Get();
    P::Assignment const* a = FindAssignmentForBot(state, bot);
    if (!a) return duty;

    Unit* target = ai->GetUnit(ObjectGuid(a->mob));
    if (!target || !target->IsInWorld() || !target->IsAlive() ||
        target->GetMap() != bot->GetMap() || !bot->CanAttack(target))
        return duty;

    std::string spellName;
    uint32 const spellId = ResolveKnownSpell(ai, a->spell, &spellName);
    if (!spellId) return duty;
    SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
    if (!spellInfo) return duty;

    // Never stall if the spell is on cooldown, the bot lacks mana, or the bot is
    // rooted/unable to move while the target is out of cast range / line of sight.
    if (!bot->IsSpellReady(spellId)) return duty;
    if (spellInfo->manaCost > 0 && bot->GetPower(POWER_MANA) < spellInfo->manaCost) return duty;
    if (bot->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL)) return duty;

    P::SpellInfo const meta = P::InfoOf(a->spell);
    if (!ai->CanMove())
    {
        if (meta.melee)
        {
            if (bot->GetDistance(target) > 4.0f) return duty;
        }
        else
        {
            float range = 30.0f;
            if (!ai->GetSpellRange(spellName, &range) || range <= 0.0f)
                range = a->spell == P::SpellKind::Fear ? 20.0f : (a->spell == P::SpellKind::Blind ? 10.0f : 30.0f);
            if (!bot->IsWithinLOSInMap(target, true) || bot->GetDistance(target) > range - 1.5f)
                return duty;
        }
    }
    int32 const myRemaining = RemainingCcMs(target, a->spell, bot->GetObjectGuid());
    int32 const anyRemaining = RemainingCcMs(target, a->spell);

    // Never pre-refresh Banish: TBC 2.1+ cancels an existing Banish aura when recast.
    if (a->spell == P::SpellKind::Banish && (myRemaining >= 0 || anyRemaining >= 0))
        return duty;

    // If another CC of this kind is still comfortably active, nothing to cast right now.
    int32 const refreshWindow = meta.castTime ? int32(sPlayerbotAIConfig.raidTrashCcRefreshMs) : 0;
    if (myRemaining > refreshWindow) return duty;
    if (myRemaining < 0 && anyRemaining > refreshWindow) return duty;

    // If the target has some OTHER active CC aura (e.g. manual sheep/trap), wait until it drops.
    if (myRemaining < 0 && HasAnyActiveCc(target)) return duty;

    // If the bot is already casting this CC spell on this target, let the cast finish.
    if (Spell* cur = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL))
    {
        if (cur->m_spellInfo && MatchesSpellKindAura(cur->m_spellInfo, a->spell) &&
            cur->m_targets.getUnitTarget() == target)
            return duty;
    }

    duty.target = target;
    duty.spell = a->spell;
    duty.spellName = spellName;
    duty.spellId = spellId;
    duty.melee = meta.melee;
    duty.refresh = myRemaining >= 0;
    return duty;
}

void RaidTrashCc::RecordFailure(PlayerbotAI* ai, Unit* target, P::SpellKind spell, bool permanent)
{
    if (!ai || !target) return;
    auto stateVal = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state");
    RaidTrashCcState state = stateVal->Get();
    uint32 const now = WorldTimer::getMSTime();
    uint32 const until = now + (permanent ? FAIL_PERMANENT_MS : FAIL_TRANSIENT_MS);
    uint64 const raw = Raw(target->GetObjectGuid());
    bool found = false;
    for (FailedPair& fp : state.failed)
    {
        if (fp.mob == raw && fp.spell == spell)
        {
            fp.until = until;
            found = true;
            break;
        }
    }
    if (!found)
        state.failed.push_back({ raw, spell, until });
    // Force an immediate re-plan on the next tick if permanent.
    if (permanent) state.scanned = 0;
    Share(ai, state);
}

bool RaidTrashCc::IsCcBreakingAoeActionName(std::string const& actionName)
{
    return actionName == "blizzard" || actionName == "flamestrike" || actionName == "arcane explosion" ||
        actionName == "cone of cold" || actionName == "blast wave" || actionName == "dragon's breath" ||
        actionName == "rain of fire" || actionName == "hellfire" || actionName == "shadowfury" ||
        actionName == "seed of corruption" || actionName == "seed of corruption on attacker" ||
        actionName == "consecration" || actionName == "swipe" || actionName == "swipe (bear)" ||
        actionName == "cleave" || actionName == "whirlwind" || actionName == "thunder clap" ||
        actionName == "sweeping strikes" || actionName == "blade flurry" ||
        actionName == "multi-shot" || actionName == "volley" ||
        actionName == "explosive trap" || actionName == "immolation trap" || actionName == "frost trap" ||
        actionName == "chain lightning" || actionName == "magma totem" || actionName == "fire nova totem" ||
        actionName == "hurricane" || actionName == "holy nova" ||
        actionName == "howl of terror" || actionName == "psychic scream" || actionName == "intimidating shout";
}

bool RaidTrashCc::IsCcBreakingAoeSpell(Player* bot, SpellEntry const* spell, Unit* target)
{
    if (!spell) return false;
    uint32 const root = sSpellMgr.GetFirstSpellInChain(spell->Id);

    // Freezing Trap is a CC tool itself, never an AoE breaker.
    if (root == ROOT_FREEZING_TRAP)
        return false;

    // Explicit AoE / cleave / splash roots whose base spell record is self/single-target.
    switch (root)
    {
        case ROOT_CONSECRATION:
        case ROOT_SEED_OF_CORRUPTION:
        case ROOT_MAGMA_TOTEM:
        case ROOT_FIRE_NOVA_TOTEM:
        case ROOT_SWIPE:
        case ROOT_CLEAVE:
        case ROOT_WHIRLWIND:
        case ROOT_THUNDER_CLAP:
        case ROOT_MULTI_SHOT:
        case ROOT_BLADE_FLURRY:
        case ROOT_SWEEPING_STRIKES:
        case ROOT_EXPLOSIVE_TRAP:
        case ROOT_IMMOLATION_TRAP:
        case ROOT_FROST_TRAP:
            return true;
        default:
            break;
    }

    // Never block positive heals, buffs, shouts, or positive area auras.
    if (IsPositiveSpell(spell, bot, target))
        return false;

    if (IsAreaOfEffectSpell(spell))
        return true;

    for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        if (spell->EffectChainTarget[i] > 1)
            return true;

    return false;
}

Unit* RaidTrashCc::GetCleanupTarget(PlayerbotAI* ai)
{
    if (!ai || ai->IsRealPlayer() || !ai->GetBot()) return nullptr;
    Player* bot = ai->GetBot();
    if (!bot->IsInWorld() || !bot->IsAlive() || !bot->GetGroup() || !bot->GetMap()->IsDungeon() ||
        !PlayerbotAI::IsTank(bot))
        return nullptr;

    auto value = ai->GetAiObjectContext()->GetValue<RaidTrashCcCleanup>("raid trash cc cleanup state");
    RaidTrashCcCleanup memory = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (!memory.scanned || WorldTimer::getMSTimeDiff(memory.scanned, now) >= 500)
    {
        std::vector<Unit*> engaged;
        bool bossDetected = false;
        CollectEngagedTrash(ai, GroupMembers(ai, true), engaged, bossDetected);
        if (bossDetected || engaged.empty())
        {
            memory = RaidTrashCcCleanup();
        }
        else
        {
            std::vector<P::CleanupMob> mobs;
            for (Unit* u : engaged)
            {
                P::CleanupMob mob;
                mob.guid = Raw(u->GetObjectGuid());
                mob.health = u->GetHealth();
                mob.heldInCc = IsHeldInCc(u, mob.immune);
                if (!mob.heldInCc)
                    memory.freeSeen.insert(mob.guid);
                mobs.push_back(mob);
            }
            bool freeMobDied = false;
            for (uint64 guid : memory.freeSeen)
            {
                Unit* u = ai->GetUnit(ObjectGuid(guid));
                if (u && !u->IsAlive())
                {
                    freeMobDied = true;
                    break;
                }
            }
            uint64 const skull = Raw(bot->GetGroup()->GetTargetIcon(7));
            memory.target = P::PickCleanupTarget(mobs, skull, freeMobDied, urand(0, 1000));
        }
        memory.scanned = now;
        value->Set(memory);
    }

    if (!memory.target) return nullptr;
    Unit* target = ai->GetUnit(ObjectGuid(memory.target));
    return target && target->IsInWorld() && target->IsAlive() && target->GetMap() == bot->GetMap() &&
        bot->CanAttack(target) ? target : nullptr;
}

bool RaidTrashCc::IsBanished(Unit const* unit)
{
    bool banished = false;
    if (unit) IsHeldInCc(unit, banished);
    return banished;
}

bool RaidTrashCc::IsCleanupTarget(PlayerbotAI* ai, Unit const* unit)
{
    if (!ai || !unit) return false;
    RaidTrashCcCleanup const memory =
        ai->GetAiObjectContext()->GetValue<RaidTrashCcCleanup>("raid trash cc cleanup state")->Get();
    return memory.target && memory.target == Raw(unit->GetObjectGuid());
}

bool RaidTrashCc::AllowsAttack(PlayerbotAI* ai, Unit* target)
{
    if (!ai || !target || !IsActive(ai)) return true;
    // 2026-11-29: a Skull-marked mob is a kill order for tanks even while it is
    // pool CC'd (the pool drops Skull mobs on its next 250 ms rescan).
    if (IsTankSkullCcOverride(ai, target)) return true;
    return !IsPoolCcTarget(ai, target);
}

bool RaidTrashCc::AllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!ai || !spell || !IsActive(ai)) return true;
    Player* bot = ai->GetBot();

    if (IsCcBreakingAoeSpell(bot, spell, target))
        return false;

    // 2026-11-29: tanks may cast single-target spells (taunt, Sunder, Shield Slam...)
    // on a CC'd Skull; CC-breaking AoE above is still refused.
    if (target && target != bot && !IsTankSkullCcOverride(ai, target) && IsPoolCcTarget(ai, target))
    {
        if (target->GetEntry() == TempestKeepTrashPolicy::NPC_CRIMSON_HAND_CENTURION && IsAnyCcAura(spell))
        {
            for (CurrentSpellTypes type : { CURRENT_CHANNELED_SPELL, CURRENT_GENERIC_SPELL })
                if (Spell const* cur = target->GetCurrentSpell(type))
                    if (cur->m_spellInfo && cur->m_spellInfo->Id == TempestKeepTrashPolicy::SPELL_CENTURION_ARCANE_FLURRY)
                        return true;
        }
        // Only the assigned controller casting its assigned CC spell may target a pool CC mob.
        RaidTrashCcState const state = ai->GetAiObjectContext()->GetValue<RaidTrashCcState>("raid trash cc state")->Get();
        P::Assignment const* a = FindAssignmentForMob(state, target);
        if (a && a->controller == Raw(bot->GetObjectGuid()) && MatchesSpellKindAura(spell, a->spell))
            return true;
        // Allow positive spells if ever targeted at self/ally, otherwise block all harmful casts on CC mob.
        if (!IsPositiveSpell(spell, bot, target))
            return false;
    }

    return true;
}
