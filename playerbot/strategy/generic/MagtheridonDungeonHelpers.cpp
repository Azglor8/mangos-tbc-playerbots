#include "playerbot/playerbot.h"
#include "MagtheridonDungeonHelpers.h"
#include "OfftankStrategy.h"
#include "playerbot/GroupBotTrace.h"
#include "BossCombatStay.h"
#include "playerbot/AiFactory.h"
#include "Entities/DynamicObject.h"
#include "Entities/GameObject.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSplineInit.h"
#include "Spells/SpellMgr.h"
#include <iomanip>

using namespace ai;
using namespace ai::Magtheridon;
namespace MP = ai::MagtheridonPolicy;

namespace
{
    MP::Point At(WorldObject const* p) { return {p->GetPositionX(), p->GetPositionY()}; }
    bool IsHealer(Player* p)
    { return (AiFactory::GetPlayerRoles(p->getClass(),AiFactory::GetPlayerSpecTab(p))&BOT_ROLE_HEALER)!=0; }
    bool PhysicalTank(Player* p) { return PlayerbotAI::IsTank(p) && !IsHealer(p); }
    bool IsBot(Player* p) { return p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer(); }
    bool Controlled(Unit* p)
    {
        return p->HasAuraType(SPELL_AURA_MOD_STUN) || p->HasAuraType(SPELL_AURA_MOD_FEAR) ||
            p->HasAuraType(SPELL_AURA_MOD_CONFUSE) || p->HasAuraType(SPELL_AURA_MOD_ROOT);
    }
    bool Released(Unit* boss)
    {
        return boss && boss->IsAlive() && boss->IsInCombat() &&
            !boss->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE) && !boss->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_IMMUNE_TO_PLAYER);
    }
    std::vector<Player*> Members(PlayerbotAI* ai, bool living = true)
    {
        std::vector<Player*> out; Player* bot = ai->GetBot();
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* p = ref->getSource();
                // Quake knockbacks leave players airborne: never filter members on Z.
                if (p && p->IsInWorld() && (!living || p->IsAlive()) && p->GetMap() == bot->GetMap() &&
                    MP::Length(At(p)-MP::CENTER) < 90) out.push_back(p);
            }
        std::sort(out.begin(), out.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return out;
    }
    std::vector<Unit*> Creatures(PlayerbotAI* ai, uint32 entry, float range)
    {
        std::list<Unit*> units;
        MaNGOS::AllCreaturesOfEntryInRangeCheck check(ai->GetBot(), entry, range);
        MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(units, check);
        Cell::VisitAllObjects(ai->GetBot(), searcher, range);
        return std::vector<Unit*>(units.begin(), units.end());
    }
    void Share(PlayerbotAI* ai, MagState const& state)
    {
        for (Player* p : Members(ai, false)) if (auto pa = p->GetPlayerbotAI())
            pa->GetAiObjectContext()->GetValue<MagState>("magtheridon state")->Set(state);
    }
    Player* Find(std::vector<Player*> const& members, ObjectGuid guid)
    {
        for (Player* p : members) if (p->GetObjectGuid() == guid) return p;
        return nullptr;
    }
    // Stable main tank: assigned owner while alive, then native/.maintank, then max-HP tank.
    Player* ElectMain(PlayerbotAI* ai, std::vector<Player*> const& members, ObjectGuid current)
    {
        if (Player* p = Find(members, current)) if (PhysicalTank(p)) return p;
        Group* group = ai->GetBot()->GetGroup();
        for (Player* p : members)
            if (PhysicalTank(p) && (p->GetObjectGuid() == group->GetMainTankGuid() || (p->GetPlayerbotAI() && IsMaintank(p->GetPlayerbotAI()))))
                return p;
        Player* best = nullptr;
        for (Player* p : members) if (PhysicalTank(p) && (!best || p->GetMaxHealth() > best->GetMaxHealth())) best = p;
        return best;
    }
    MP::Role RoleOf(PlayerbotAI* ai, Player* p)
    {
        if (PhysicalTank(p)) return MP::ROLE_TANK;
        if (IsHealer(p)) return MP::ROLE_HEALER;
        return ai->IsRanged(p) ? MP::ROLE_RANGED : MP::ROLE_MELEE;
    }
    bool NovaCast(Unit* boss, uint32* created = nullptr)
    {
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* spell = boss->GetCurrentSpell(type))
                if (spell->m_spellInfo->Id == SPELL_BLAST_NOVA)
                { if (created) *created = spell->GetCreationTime(); return true; }
        return false;
    }
    // corridor: the channeler phase also stands in the entrance corridor.
    // The floor is flat: search down from just above it. Before 17 Oct the
    // search started above the bot, so a bot Quake threw onto a ledge (z 12-35)
    // found the ledge or nothing and had no spot at all (12:25 pull).
    bool Floor(Player* bot, MP::Point p, float& z, bool corridor = false)
    {
        if (!(corridor ? MP::RaidFloor(p) : MP::NavigationRoom(p))) return false;
        z = bot->GetMap()->GetHeight(p.x, p.y, MP::FLOOR_Z + 6.f);
        return std::isfinite(z) && z > INVALID_HEIGHT && std::abs(z - MP::FLOOR_Z) < 6.f;
    }
    // A bot knocked back sits at the top of its arc until PlayerbotAI lands it.
    bool Airborne(Player* bot) { return bot->GetPlayerbotAI() && bot->GetPlayerbotAI()->IsJumping(); }
    // Landed on a ledge above the floor after a Quake knockback.
    bool Stranded(Player* bot) { return bot->IsAlive() && MP::Stranded(bot->GetPositionZ()) && !Airborne(bot); }
    void Gate(PlayerbotAI* ai, char const* scope, char const* reason, Unit* target, std::string const& details = "")
    {
        GroupBotTrace::LogReason(ai, scope, reason, target, details);
        auto value = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement"); auto m = value->Get();
        std::string sc(scope);
        std::string* previous = sc == "mag_attack" ? &m.attackReason : sc == "mag_position" ? &m.positionReason : &m.spellReason;
        uint32* last = sc == "mag_attack" ? &m.attackLogged : sc == "mag_position" ? &m.positionLogged : &m.spellLogged;
        uint32 now = WorldTimer::getMSTime();
        if (*previous != reason || WorldTimer::getMSTimeDiff(*last, now) >= 2000)
        {
            *previous = reason; *last = now; value->Set(m);
            GroupBotTrace::LogCcGate(ai, scope, "reason=" + std::string(reason) + ";" + details);
        }
    }
    // ---- Channeler phase: tanks, Curse of Tongues, Burning Abyssal control ----
    // Able to cast at all (a channeler Fear or a stun takes a bot out).
    bool CanAct(Unit* u)
    {
        return !u->HasAuraType(SPELL_AURA_MOD_STUN) && !u->HasAuraType(SPELL_AURA_MOD_FEAR) &&
            !u->HasAuraType(SPELL_AURA_MOD_CONFUSE);
    }
    bool IsWarlockBot(Player* p) { return IsBot(p) && p->getClass() == CLASS_WARLOCK; }
    bool IsWarlockCurse(SpellEntry const* s) { return s && s->SpellFamilyName == SPELLFAMILY_WARLOCK && s->Dispel == DISPEL_CURSE; }
    // Curse of Tongues (1714/11719): the warlock curse that slows casting.
    bool IsCurseOfTongues(SpellEntry const* s)
    {
        if (!IsWarlockCurse(s)) return false;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i) if (s->EffectApplyAuraName[i] == SPELL_AURA_HASTE_SPELLS) return true;
        return false;
    }
    bool IsBanish(SpellEntry const* s) { return s && s->Mechanic == MECHANIC_BANISH; }
    bool IsFear(SpellEntry const* s)
    {
        if (!s) return false;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i) if (s->EffectApplyAuraName[i] == SPELL_AURA_MOD_FEAR) return true;
        return false;
    }
    // Longest remaining duration of matching auras (one caster's if given); -1: none.
    template <class Match> int32 Remaining(Unit const* u, Match match, ObjectGuid caster = ObjectGuid())
    {
        int32 best = -1;
        if (!u) return best;
        for (auto const& pair : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = pair.second;
            if (!h || h->IsDeleted() || !match(h->GetSpellProto()) || (caster && h->GetCasterGuid() != caster)) continue;
            int32 d = h->GetAuraDuration();
            best = std::max(best, d < 0 ? std::numeric_limits<int32>::max() : d);
        }
        return best;
    }
    uint32 KnownSpell(PlayerbotAI* ai, char const* name)
    {
        if (!ai) return 0;
        uint32 id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        return id && ai->GetBot()->HasSpell(id) ? id : 0;
    }
    std::string Short(ObjectGuid guid) { return std::to_string(guid.GetCounter()); }
    InfernalTrack* InfernalOf(MagState& state, ObjectGuid guid)
    {
        for (auto& t : state.infernals) if (t.guid == guid) return &t;
        return nullptr;
    }
    InfernalTrack const* InfernalOf(MagState const& state, ObjectGuid guid)
    {
        for (auto const& t : state.infernals) if (t.guid == guid) return &t;
        return nullptr;
    }
    // Live, engaged channelers get a health-ranked tank; the assignment is
    // sticky (MagtheridonPolicy::AssignChannelerTanks) and logged on change.
    void ScanChannelers(PlayerbotAI* ai, MagState& state, std::vector<Player*> const& members, uint32 now, bool released)
    {
        std::vector<ChannelerTrack> tracks;
        if (!released)
            for (Unit* u : Creatures(ai, NPC_CHANNELER, 150.f))
                if (u->IsAlive() && u->IsInCombat())
                {
                    ChannelerTrack t; t.guid = u->GetObjectGuid();
                    for (auto const& old : state.channelers) if (old.guid == t.guid) t = old;
                    tracks.push_back(t);
                }
        std::sort(tracks.begin(), tracks.end(), [](ChannelerTrack const& a, ChannelerTrack const& b) { return a.guid < b.guid; });
        // A positions command reserves all five owners before any add engages.
        // Seed only previously unowned tracks during this pull's opening; the
        // normal sticky allocator, target selection and stations run unchanged.
        auto prepValue = ai->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull");
        auto prep = prepValue->Get();
        if (!tracks.empty() && !released && prep.armed && ai->GetBot()->GetGroup() &&
            prep.leader == ai->GetBot()->GetGroup()->GetLeaderGuid() && prep.boss == state.boss &&
            WorldTimer::getMSTimeDiff(prep.issued, now) < 600000 &&
            (!prep.started || WorldTimer::getMSTimeDiff(prep.started, now) < 15000))
        {
            if (!prep.started)
            {
                prep.started = now;
                for (Player* p : members) if (auto pa = p->GetPlayerbotAI())
                {
                    if (!prep.pulled && pa->HasStrategy("magtheridon prepull", BotState::BOT_STATE_NON_COMBAT))
                        p->StopMoving();
                    pa->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull")->Set(prep);
                }
                GroupBotTrace::LogCcGate(ai, "mag_prepull", "result=combat_handoff");
            }
            for (auto& t : tracks) if (!t.tank)
                for (auto const& reserved : prep.channelers) if (reserved.guid == t.guid) t.tank = reserved.tank;
        }
        if (!tracks.empty() && !state.engaged) state.engaged = now;
        if (tracks.size() < state.peak) state.firstKill = true;
        state.peak = std::max(state.peak, tracks.size());
        std::vector<MP::TankSlot> tanks;
        for (Player* p : members)
            if (IsBot(p) && p->IsAlive() && PhysicalTank(p)) tanks.push_back({p->GetObjectGuid().GetRawValue(), float(p->GetMaxHealth()), At(p)});
        std::vector<MP::ChannelerSlot> slots;
        std::vector<uint64> owners;
        for (auto const& t : tracks)
        {
            Unit* u = ai->GetUnit(t.guid);
            slots.push_back({t.guid.GetRawValue(), u ? At(u) : MP::CENTER});
            owners.push_back(t.tank.GetRawValue());
        }
        auto assigned = MP::AssignChannelerTanks(owners, tanks, slots);
        bool changed = false;
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            changed = changed || assigned[i] != owners[i];
            tracks[i].tank = ObjectGuid(assigned[i]);
        }
        bool const settled = state.engaged && MP::Settled(WorldTimer::getMSTimeDiff(state.engaged, now), tracks.size());
        // DPS kill target (17 Oct): a skull on a live channeler (or on a loose
        // abyssal the raid leader marked), else the kill-order plan: the
        // single first, then Magtheridon's main tank's pair, then the rest;
        // a dead target's partner (same tank, same station) is next.
        Group* group = ai->GetBot()->GetGroup();
        ObjectGuid const skull = group ? group->GetTargetIcon(7) : ObjectGuid();
        Unit* marked = skull ? ai->GetUnit(skull) : nullptr;
        ObjectGuid kill;
        char const* why = "plan";
        if (marked && marked->IsAlive() && marked->GetEntry() == NPC_ABYSSAL && Remaining(marked, IsBanish) <= 0) { kill = skull; why = "skull"; }
        if (!kill)
        {
            std::vector<MP::KillOption> live;
            for (auto const& t : tracks)
                if (Unit* u = ai->GetUnit(t.guid))
                    if (u->IsAlive())
                    {
                        MP::KillOption o; o.id = t.guid.GetRawValue(); o.tank = t.tank.GetRawValue(); o.hp = u->GetHealthPercent();
                        o.skull = t.guid == skull; o.mainTank = t.tank && t.tank == state.main;
                        o.groupSize = t.tank ? size_t(std::count_if(tracks.begin(), tracks.end(), [&](ChannelerTrack const& x) { return x.tank == t.tank; })) : 1;
                        live.push_back(o);
                    }
            bool const alive = std::any_of(live.begin(), live.end(), [&](MP::KillOption const& o) { return o.id == state.killTarget.GetRawValue(); });
            kill = ObjectGuid(MP::PickKillTargetPlan(live, state.killTarget.GetRawValue(), state.killTank.GetRawValue(), settled));
            if (kill && kill == skull) why = "skull";
            else if (kill == state.killTarget) why = "kept";
            else if (state.killTarget && !alive) why = "next";
        }
        ObjectGuid killTank;
        for (auto const& t : tracks) if (t.guid == kill) killTank = t.tank;
        if (kill != state.killTarget)
        {
            Unit* u = kill ? ai->GetUnit(kill) : nullptr;
            std::ostringstream out; out << std::fixed << std::setprecision(1);
            out << "result=target;unit=" << kill.GetCounter() << ";hp=" << (u ? u->GetHealthPercent() : 0.f) << ";previous="
                << state.killTarget.GetCounter() << ";tank=" << killTank.GetCounter() << ";reason=" << why;
            GroupBotTrace::LogCcGate(ai, "mag_focus", out.str());
            state.killTarget = kill;
        }
        state.killTank = killTank;
        // The kill target always carries the skull: bots place it once the split
        // has settled, unless the skull is on another live unit (Magtheridon,
        // a player choice) that is not a channeler or abyssal.
        if (settled && kill && group && skull != kill &&
            (!marked || !marked->IsAlive() || marked->GetEntry() == NPC_CHANNELER || marked->GetEntry() == NPC_ABYSSAL))
        {
            group->SetTargetIcon(7, kill);
            GroupBotTrace::LogCcGate(ai, "mag_focus", "result=skull_marked;unit=" + std::to_string(kill.GetCounter()) +
                ";previous_skull=" + std::to_string(skull.GetCounter()));
        }
        // Stations (17 Oct): one per tank group, sticky. The kill group holds K
        // by the raid; the others hold N/S (E spare), far enough apart that no
        // group can Dark Mend another and their Volleys only reach their tank.
        if (settled)
        {
            std::vector<MP::ChannelerGroup> groups;
            std::vector<std::array<int, MP::STATIONS.size()>> votes;
            for (auto const& t : tracks)
            {
                if (!t.tank) continue;
                Player* tank = Find(members, t.tank);
                if (!tank) continue;
                size_t g = 0;
                while (g < groups.size() && groups[g].tank != t.tank.GetRawValue()) ++g;
                if (g == groups.size())
                {
                    MP::ChannelerGroup grp; grp.tank = t.tank.GetRawValue(); grp.at = At(tank); grp.kill = t.tank == killTank;
                    groups.push_back(grp); votes.push_back({});
                }
                ++groups[g].size;
                if (t.station < MP::STATIONS.size()) ++votes[g][t.station];
            }
            for (size_t g = 0; g < groups.size(); ++g)
            {
                int best = 0;
                for (uint8 s = 0; s < MP::STATIONS.size(); ++s)
                    if (votes[g][s] > best) { best = votes[g][s]; groups[g].station = s; }
            }
            auto stations = MP::AssignStations(groups, !state.firstKill);
            bool moved = false;
            std::ostringstream out;
            for (size_t g = 0; g < groups.size(); ++g)
            {
                for (auto& t : tracks)
                    if (t.tank.GetRawValue() == groups[g].tank && t.station != stations[g]) { t.station = stations[g]; moved = true; }
                out << (g ? "|" : "") << ObjectGuid(groups[g].tank).GetCounter() << ':' << int(stations[g]) << ':' << groups[g].size
                    << (groups[g].kill ? ":kill" : "");
            }
            if (moved) GroupBotTrace::LogCcGate(ai, "mag_station", "result=assigned;groups=" + out.str());
        }
        state.channelers = tracks;
        if (!changed) return;
        auto ranked = MP::RankTanks(tanks);
        std::ostringstream out;
        out << "result=assigned;tanks=";
        for (size_t r = 0; r < ranked.size(); ++r)
        {
            Player* p = Find(members, ObjectGuid(ranked[r].id));
            out << (r ? "|" : "") << ObjectGuid(ranked[r].id).GetCounter() << ':' << (p ? p->GetName() : "?") << ':'
                << uint32(ranked[r].maxHealth) << ":cap" << MP::TankCapacity(r, ranked.size(), tracks.size());
        }
        out << ";channelers=";
        for (size_t i = 0; i < tracks.size(); ++i)
            out << (i ? "|" : "") << Short(tracks[i].guid) << '>' << tracks[i].tank.GetCounter();
        GroupBotTrace::LogCcGate(ai, "mag_tank", out.str());
    }
    // Burning Abyssals: detect, roll an owner (banish slot, else fear slot),
    // release owners that died, failed or stay incapacitated while it is loose.
    void ScanInfernals(PlayerbotAI* ai, MagState& state, std::vector<Player*> const& members, uint32 now)
    {
        auto live = Creatures(ai, NPC_ABYSSAL, 150.f);
        std::vector<InfernalTrack> tracks;
        for (auto const& old : state.infernals)
            for (Unit* u : live) if (u->IsAlive() && u->GetObjectGuid() == old.guid) { tracks.push_back(old); break; }
        for (Unit* u : live)
        {
            if (!u->IsAlive() || std::any_of(tracks.begin(), tracks.end(), [&](InfernalTrack const& t) { return t.guid == u->GetObjectGuid(); }))
                continue;
            InfernalTrack t; t.guid = u->GetObjectGuid(); t.seen = now;
            tracks.push_back(t);
            std::ostringstream out; out << std::fixed << std::setprecision(1);
            out << "event=detected;abyssal=" << Short(t.guid) << ";x=" << u->GetPositionX() << ";y=" << u->GetPositionY()
                << ";victim=" << (u->GetVictim() ? u->GetVictim()->GetObjectGuid().GetCounter() : 0) << ";live=" << live.size();
            GroupBotTrace::LogCcGate(ai, "mag_infernal", out.str());
        }
        std::vector<MP::CcCaster> casters;
        for (Player* p : members)
        {
            if (!IsWarlockBot(p) || !p->IsAlive()) continue;
            MP::CcCaster c; c.id = p->GetObjectGuid().GetRawValue();
            c.banish = KnownSpell(p->GetPlayerbotAI(), "banish") != 0; c.fear = KnownSpell(p->GetPlayerbotAI(), "fear") != 0;
            c.available = CanAct(p) && MP::LairRange(At(p));
            casters.push_back(c);
        }
        auto slots = [&]()
        {
            for (auto& c : casters)
            {
                c.banishing = c.fearing = 0;
                for (auto const& t : tracks)
                    if (t.owner.GetRawValue() == c.id) (t.spell == MP::ABYSSAL_BANISH ? c.banishing : c.fearing) = t.guid.GetRawValue();
            }
        };
        uint64 seed = (uint64(state.engaged) << 16) ^ (ai->GetBot()->GetGroup() ? ai->GetBot()->GetGroup()->GetLeaderGuid().GetRawValue() : 0);
        for (auto& t : tracks)
        {
            Unit* u = ai->GetUnit(t.guid);
            Player* owner = t.owner ? Find(members, t.owner) : nullptr;
            int32 banished = Remaining(u, IsBanish);
            int32 feared = owner ? Remaining(u, IsFear, owner->GetObjectGuid()) : -1;
            bool controlled = banished > 0 || feared > 0;
            if (controlled) t.controlled = now;
            if (t.owner)
            {
                uint32 loose = WorldTimer::getMSTimeDiff(t.controlled && int32(t.controlled - t.assigned) > 0 ? t.controlled : t.assigned, now);
                char const* why = nullptr;
                if (!owner || !owner->IsAlive()) why = "owner_dead";
                else if (t.failures >= MP::ABYSSAL_MAX_FAILURES) why = "owner_failed";
                else if (!controlled && !CanAct(owner) && loose > 1500) why = "owner_incapacitated";
                else if (!controlled && loose > 8000) why = "owner_timeout";
                if (why)
                {
                    GroupBotTrace::LogCcGate(ai, "mag_infernal", "event=reassign;abyssal=" + Short(t.guid) + ";owner=" +
                        std::to_string(t.owner.GetCounter()) + ";reason=" + why);
                    t.excluded.push_back(t.owner.GetRawValue());
                    t.owner = ObjectGuid(); t.spell = MP::ABYSSAL_NONE; t.failures = 0;
                }
            }
            if (t.owner || banished > 0) continue;          // owned, or held by someone else's Banish
            slots();
            auto a = MP::AssignInfernal(t.guid.GetRawValue(), seed, casters, t.excluded);
            if (!a.owner && !t.excluded.empty()) { t.excluded.clear(); a = MP::AssignInfernal(t.guid.GetRawValue(), seed, casters); }
            if (!a.owner)
            {
                if (t.seen == now) GroupBotTrace::LogCcGate(ai, "mag_infernal", "event=queued;abyssal=" + Short(t.guid) + ";reason=no_free_warlock");
                continue;
            }
            t.owner = ObjectGuid(a.owner); t.spell = a.spell; t.assigned = now; t.failures = 0; t.attempted = 0; t.rolls = a.rolls;
            std::ostringstream out;
            out << "event=assigned;abyssal=" << Short(t.guid) << ";owner=" << t.owner.GetCounter() << ";spell="
                << (a.spell == MP::ABYSSAL_BANISH ? "banish" : "fear") << ";rolls=";
            for (size_t i = 0; i < a.rolls.size(); ++i) out << (i ? "|" : "") << ObjectGuid(a.rolls[i].first).GetCounter() << ':' << a.rolls[i].second;
            GroupBotTrace::LogCcGate(ai, "mag_infernal", out.str());
        }
        state.infernals = tracks;
    }
    // This warlock's owned abyssal that needs its Banish/Fear now (most
    // urgent first). Recasting Banish too early would cancel it.
    Unit* InfernalDuty(PlayerbotAI* ai, MagEncounter const& f, std::string* spell, bool* urgent)
    {
        Player* bot = ai->GetBot();
        if (!f.active || !IsWarlockBot(bot) || !bot->IsAlive() || !CanAct(bot)) return nullptr;
        uint32 now = WorldTimer::getMSTime();
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* cast = bot->GetCurrentSpell(type))
                if (IsBanish(cast->m_spellInfo) || IsFear(cast->m_spellInfo)) return nullptr;   // landing now
        Unit* best = nullptr; int32 bestRemaining = std::numeric_limits<int32>::max(); char const* bestName = nullptr;
        for (auto const& t : f.state.infernals)
        {
            if (t.owner != bot->GetObjectGuid() || !t.spell) continue;
            Unit* u = ai->GetUnit(t.guid);
            if (!u || !u->IsInWorld() || !u->IsAlive()) continue;
            char const* name = t.spell == MP::ABYSSAL_BANISH ? "banish" : "fear";
            uint32 id = KnownSpell(ai, name);
            SpellEntry const* info = id ? sSpellTemplate.LookupEntry<SpellEntry>(id) : nullptr;
            if (!info) continue;
            uint32 castMs = GetSpellCastTime(info, bot);
            if (t.attempted && WorldTimer::getMSTimeDiff(t.attempted, now) < castMs + 600) continue;
            int32 banished = Remaining(u, IsBanish);
            // Any Banish (ours or not) blocks both spells until it is about to end.
            MP::CcSpell rule = banished > 0 ? MP::ABYSSAL_BANISH : MP::CcSpell(t.spell);
            int32 remaining = banished > 0 ? banished : Remaining(u, IsFear, bot->GetObjectGuid());
            if (!MP::CcDue(rule, remaining, castMs) || remaining >= bestRemaining) continue;
            best = u; bestRemaining = remaining; bestName = name;
        }
        if (best && spell) *spell = bestName;
        if (best && urgent) *urgent = bestRemaining <= 0;
        return best;
    }
    bool InterruptEffect(SpellEntry const* s)
    {
        for (int i = 0; s && i < MAX_EFFECT_INDEX; ++i) if (s->Effect[i] == SPELL_EFFECT_INTERRUPT_CAST) return true;
        return false;
    }
    // Area, cone, chain and cleave spells (Blizzard, Seed, Multi-Shot, Chain
    // Lightning, Cleave, Whirlwind, Consecration...) and hunter traps
    // (SUMMON_OBJECT_SLOT1: 7 Explosive Traps on the 09:55 pull).
    bool MultiTarget(SpellEntry const* s)
    {
        if (!s) return false;
        if (IsAreaOfEffectSpell(s)) return true;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (s->Effect[i] && s->EffectChainTarget[i] > 1) return true;
            if (s->SpellFamilyName == SPELLFAMILY_HUNTER && s->Effect[i] == SPELL_EFFECT_SUMMON_OBJECT_SLOT1) return true;
        }
        return false;
    }
    // DPS focus (17 Oct): bots other than tanks and healers only damage the
    // kill target, and only with single-target spells. Interrupts, Curse of
    // Tongues and abyssal Banish/Fear stay free.
    char const* FocusReason(PlayerbotAI* ai, MagEncounter const& f, Unit* target, SpellEntry const* spell)
    {
        Player* bot = ai->GetBot();
        if (!f.channeling || !f.state.killTarget || PhysicalTank(bot) || IsHealer(bot)) return nullptr;
        if (spell && (InterruptEffect(spell) || IsWarlockCurse(spell) || IsBanish(spell) || IsFear(spell))) return nullptr;
        if (spell && MultiTarget(spell)) return "single_target_only";
        if (!target || target->IsPlayer() || target == bot) return nullptr;
        bool add = target->GetEntry() == NPC_CHANNELER || target->GetEntry() == NPC_ABYSSAL;
        return add && target->GetObjectGuid() != f.state.killTarget ? "not_kill_target" : nullptr;
    }
    // Hold reasons of the channeler phase and of abyssal control. `spell` is
    // null for a plain attack.
    // 27 Oct 2026 (12:27 pull): spells whose threat or taunt reaches more than
    // the chosen target. Area targets (Consecration, Challenging/Demoralizing
    // Roar, Thunder Clap), chained hits (Swipe, Cleave) and triggered area
    // taunts (Righteous Defense 31789 triggers the area dummy 31980, whose
    // script taunts up to three attackers of the friendly target).
    bool ThreatSplash(SpellEntry const* spell, uint32 depth = 0)
    {
        if (!spell) return false;
        bool const area = IsAreaOfEffectSpell(spell);
        bool taunt = false;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (spell->EffectChainTarget[i] > 1 && spell->Effect[i] != SPELL_EFFECT_HEAL) return true;
            taunt = taunt || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT;
            if (depth < 2 && spell->EffectTriggerSpell[i] && spell->EffectTriggerSpell[i] != spell->Id)
                if (SpellEntry const* child = sSpellTemplate.LookupEntry<SpellEntry>(spell->EffectTriggerSpell[i]))
                    if (IsAreaOfEffectSpell(child) || ThreatSplash(child, depth + 1)) return true;
        }
        return area && (taunt || !IsPositiveSpell(spell));
    }
    // A living channeler owned by another living tank within
    // SPLASH_FOREIGN_RADIUS of the bot or of the spell's (non-self) target.
    bool ForeignChannelerNear(PlayerbotAI* ai, MagEncounter const& f, Unit* target)
    {
        Player* bot = ai->GetBot();
        for (auto const& t : f.state.channelers)
        {
            if (!t.tank || t.tank == bot->GetObjectGuid() || !Find(f.members, t.tank)) continue;
            Unit* u = ai->GetUnit(t.guid);
            if (!u || !u->IsInWorld() || !u->IsAlive()) continue;
            if (MP::Length(At(u) - At(bot)) <= MP::SPLASH_FOREIGN_RADIUS) return true;
            if (target && target != bot && MP::Length(At(u) - At(target)) <= MP::SPLASH_FOREIGN_RADIUS) return true;
        }
        return false;
    }
    char const* ControlReason(PlayerbotAI* ai, MagEncounter const& f, Unit* target, SpellEntry const* spell)
    {
        Player* bot = ai->GetBot();
        if (char const* focus = FocusReason(ai, f, target, spell)) return focus;
        if (!target || target->IsPlayer()) return nullptr;
        if (target->GetEntry() == NPC_ABYSSAL)
        {
            InfernalTrack const* t = InfernalOf(f.state, target->GetObjectGuid());
            int32 banished = Remaining(target, IsBanish);
            if (spell && IsBanish(spell) && banished > 0)
            {
                // A Banish landing on a banished unit cancels it: only the
                // owner's timed refresh may start (see MagtheridonPolicy::CcDue).
                bool own = t && t->owner == bot->GetObjectGuid();
                return own && MP::CcDue(MP::ABYSSAL_BANISH, banished, GetSpellCastTime(spell, bot)) ? nullptr : "unbanish_blocked";
            }
            if (spell && (IsBanish(spell) || IsFear(spell)) && t && t->owner == bot->GetObjectGuid()) return nullptr;
            if (banished > 0) return "abyssal_banished";
            Player* owner = t && t->owner ? Find(f.members, t->owner) : nullptr;
            if (owner && Remaining(target, IsFear, owner->GetObjectGuid()) > 0) return "abyssal_feared";
            return nullptr;
        }
        if (target->GetEntry() != NPC_CHANNELER || !f.channeling) return nullptr;
        if (spell && IsWarlockCurse(spell))
        {
            if (!IsCurseOfTongues(spell)) return "cot_override";
            if (Remaining(target, IsCurseOfTongues) > int32(MP::COT_REFRESH_MS)) return "cot_present";
        }
        // A channeler belongs to its assigned tank while that tank lives.
        if (PhysicalTank(bot))
            for (auto const& t : f.state.channelers)
                if (t.guid == target->GetObjectGuid() && t.tank && t.tank != bot->GetObjectGuid() && Find(f.members, t.tank))
                {
                    bool taunt = false;
                    for (int i = 0; spell && i < MAX_EFFECT_INDEX; ++i)
                        taunt = taunt || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT;
                    if (!spell) return "channeler_owned_by_other_tank";
                    if (taunt) return "channeler_taunt_by_non_owner";
                }
        return nullptr;
    }

    // ---- Channeler separation (17 Oct 2026) ----
    Unit* Live(PlayerbotAI* ai, ObjectGuid guid)
    {
        Unit* u = guid ? ai->GetUnit(guid) : nullptr;
        return u && u->IsInWorld() && u->IsAlive() ? u : nullptr;
    }
    // The skull's group: its tank's channelers, and any channeler standing on it.
    bool InKillGroup(PlayerbotAI* ai, MagEncounter const& f, ChannelerTrack const& t, Unit* u)
    {
        if (!f.state.killTarget || t.guid == f.state.killTarget) return true;
        if (t.tank && t.tank == f.state.killTank) return true;
        Unit* kill = Live(ai, f.state.killTarget);
        return kill && u && MP::Length(At(kill) - At(u)) <= MP::KILL_GROUP_RADIUS;
    }
    // A keep-out zone: an off-group channeler at (or near) its station. One
    // still being dragged there, or loose from its tank, is not a zone yet:
    // at the pull every channeler stands on the raid.
    bool ZoneActive(PlayerbotAI* ai, MagEncounter const& f, ChannelerTrack const& t, Unit* u)
    {
        if (!f.channeling || !u || t.station >= MP::STATIONS.size() || InKillGroup(ai, f, t, u)) return false;
        return MP::Length(At(u) - MP::STATIONS[t.station]) <= MP::ZONE_ACTIVE;
    }
    std::vector<MP::Field> Zones(PlayerbotAI* ai, MagEncounter const& f)
    {
        std::vector<MP::Field> out;
        for (auto const& t : f.state.channelers)
            if (Unit* u = Live(ai, t.guid))
                if (ZoneActive(ai, f, t, u)) out.push_back({At(u), MP::ZONE_RADIUS});
        return out;
    }
    // A tank holding at least one live channeler (it never keeps out of zones).
    bool BusyTank(PlayerbotAI* ai, MagEncounter const& f, Player* p)
    {
        if (!f.channeling || !p || !p->IsAlive() || !PhysicalTank(p)) return false;
        for (auto const& t : f.state.channelers)
            if (t.tank == p->GetObjectGuid() && Live(ai, t.guid)) return true;
        return false;
    }
    bool ZoneBound(PlayerbotAI* ai, MagEncounter const& f)
    {
        return f.channeling && ai->GetBot()->IsAlive() && !BusyTank(ai, f, ai->GetBot());
    }
    uint8 StationOf(PlayerbotAI* ai, MagEncounter const& f, Player* tank)
    {
        for (auto const& t : f.state.channelers)
            if (t.tank == tank->GetObjectGuid() && t.station < MP::STATIONS.size() && Live(ai, t.guid)) return t.station;
        return MP::STATION_NONE;
    }
    // A held channeler hitting anyone but its tank: the pick-up comes first.
    bool PickupNeeded(PlayerbotAI* ai, MagEncounter const& f, Player* tank)
    {
        for (auto const& t : f.state.channelers)
        {
            if (t.tank != tank->GetObjectGuid()) continue;
            Unit* u = Live(ai, t.guid);
            Unit* victim = u ? u->GetVictim() : nullptr;
            if (victim && victim != tank && victim->GetBeneficiaryPlayer() != tank) return true;
        }
        return false;
    }
    // Another tank's channeler hitting this tank: leaving now drags it along
    // (11:02 pull: Ikpi left at +3 s holding 4-5 channelers, skull included).
    bool HoldsForeign(PlayerbotAI* ai, MagEncounter const& f, Player* tank)
    {
        for (auto const& t : f.state.channelers)
        {
            if (t.tank == tank->GetObjectGuid()) continue;
            Unit* u = Live(ai, t.guid);
            Unit* victim = u ? u->GetVictim() : nullptr;
            if (victim && (victim == tank || victim->GetBeneficiaryPlayer() == tank)) return true;
        }
        return false;
    }
    // Holds a foreign channeler and has not yet waited FOREIGN_WAIT_MS for its
    // owner to taunt it off (17 Oct, 12:25: Jedut waited 30 s).
    bool ForeignWait(PlayerbotAI* ai, MagEncounter const& f, Player* tank)
    {
        auto value = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement"); auto m = value->Get();
        if (!HoldsForeign(ai, f, tank))
        {
            if (m.foreignSince) { m.foreignSince = 0; value->Set(m); }
            return false;
        }
        uint32 now = WorldTimer::getMSTime();
        if (!m.foreignSince) { m.foreignSince = now; value->Set(m); }
        if (WorldTimer::getMSTimeDiff(m.foreignSince, now) < MP::FOREIGN_WAIT_MS) return true;
        GroupBotTrace::LogCcGate(ai, "mag_station", "result=wait_expired");
        return false;
    }
    // The free main tank waits beside the caged boss for the release.
    bool Prestaging(PlayerbotAI* ai, MagEncounter const& f)
    {
        Player* bot = ai->GetBot();
        return f.channeling && f.boss && bot == f.main && PhysicalTank(bot) && f.state.engaged &&
            MP::Prestage(true, BusyTank(ai, f, bot), WorldTimer::getMSTimeDiff(f.state.engaged, WorldTimer::getMSTime()));
    }
    // Pre-stage range: within PRESTAGE_LEASH beyond his 12 yd combat reach.
    float PrestageRange(MagEncounter const& f) { return f.boss->GetCombatReach() + MP::PRESTAGE_LEASH; }
    // Off-tanks: busy tanks outside the kill group whose channelers are zones.
    std::vector<Player*> OffTanks(PlayerbotAI* ai, MagEncounter const& f)
    {
        std::vector<Player*> out;
        for (Player* p : f.members)
        {
            if (!BusyTank(ai, f, p) || p->GetObjectGuid() == f.state.killTank) continue;
            for (auto const& t : f.state.channelers)
                if (t.tank == p->GetObjectGuid())
                    if (Unit* u = Live(ai, t.guid))
                        if (ZoneActive(ai, f, t, u)) { out.push_back(p); break; }
        }
        return out;
    }
    // The off-tank this healer keeps in heal reach from outside its zone.
    Player* CoveredOffTank(PlayerbotAI* ai, MagEncounter const& f)
    {
        Player* bot = ai->GetBot();
        if (!IsHealer(bot)) return nullptr;
        auto off = OffTanks(ai, f);
        if (off.empty()) return nullptr;
        std::vector<uint64> healers, tanks;
        for (Player* p : f.members) if (IsBot(p) && IsHealer(p)) healers.push_back(p->GetObjectGuid().GetRawValue());
        for (Player* p : off) tanks.push_back(p->GetObjectGuid().GetRawValue());
        for (auto const& c : MP::CoverOffTanks(healers, tanks))
            if (c.first == bot->GetObjectGuid().GetRawValue()) return Find(f.members, ObjectGuid(c.second));
        return nullptr;
    }
    Player* KillTank(MagEncounter const& f) { return f.state.killTank ? Find(f.members, f.state.killTank) : nullptr; }
    // Why this bot must move during the channeler phase (null: it may stay).
    char const* ChannelerReason(PlayerbotAI* ai, MagEncounter const& f)
    {
        Player* bot = ai->GetBot();
        if (!f.channeling || !bot->IsAlive() || Controlled(bot)) return nullptr;
        if (BusyTank(ai, f, bot))
        {
            uint8 station = StationOf(ai, f, bot);
            if (station == MP::STATION_NONE || PickupNeeded(ai, f, bot)) return nullptr;
            if (MP::Length(At(bot) - MP::STATIONS[station]) <= MP::STATION_HOLD) return nullptr;
            // Hold still until the other tanks have taunted their channelers off.
            if (ForeignWait(ai, f, bot))
            {
                GroupBotTrace::LogCcGate(ai, "mag_station", "result=wait_foreign_aggro;station=" + std::to_string(int(station)));
                return nullptr;
            }
            return "station";
        }
        if (!MP::Safe(Zones(ai, f), At(bot))) return "zone";
        if (Prestaging(ai, f) && MP::Length(At(bot) - At(f.boss)) > PrestageRange(f)) return "prestage";
        Unit* kill = Live(ai, f.state.killTarget);
        if (!kill) return nullptr;
        if (IsHealer(bot))
        {
            if (Player* off = CoveredOffTank(ai, f))
                if (MP::Length(At(bot) - At(off)) > MP::HEAL_REACH || !bot->IsWithinLOSInMap(off)) return "cover_offtank";
            if (Player* tank = KillTank(f))
                if (MP::Length(At(bot) - At(tank)) > MP::HEAL_REACH || !bot->IsWithinLOSInMap(tank)) return "heal_kill_group";
            return nullptr;
        }
        if (ai->IsRanged(bot) && (bot->GetDistance(kill) > ai->GetRange("spell") || !bot->IsWithinLOSInMap(kill))) return "ranged_spot";
        return nullptr;
    }
    struct Spot { MP::Point p; float score; };
    // Destinations for a channeler-phase move, best first.
    std::vector<Spot> ChannelerSpots(PlayerbotAI* ai, MagEncounter const& f, std::string const& reason, std::vector<MP::Field> const& zones)
    {
        Player* bot = ai->GetBot(); MP::Point here = At(bot);
        std::vector<Spot> out;
        if (reason == "station")
        {
            MP::Point st = MP::STATIONS[StationOf(ai, f, bot)];
            for (int i = -1; i < 8; ++i)
            {
                MP::Point p = i < 0 ? st : st + MP::Point{std::cos(i * MP::PI / 4), std::sin(i * MP::PI / 4)} * 2.5f;
                float z; if (Floor(bot, p, z, true)) out.push_back({p, MP::Length(p - here) + (i < 0 ? 0.f : 3.f)});
            }
        }
        else
        {
            // 1.5 yd padding keeps spots clear of a zone's edge; the healer
            // covering an off-tank needs the bare zone to stay in heal reach
            // when the channelers stand on its side of the tank.
            std::vector<MP::Field> padded = zones;
            if (reason != "cover_offtank") for (auto& z : padded) z.radius += 1.5f;
            std::vector<MP::Point> others;
            for (Player* p : f.members) if (p != bot && !PhysicalTank(p)) others.push_back(At(p));
            Unit* kill = Live(ai, f.state.killTarget);
            Player* tank = KillTank(f);
            Player* off = IsHealer(bot) ? CoveredOffTank(ai, f) : nullptr;
            auto add = [&](MP::Point p, float extra, Unit* sight)
            {
                float z;
                if (!MP::Safe(padded, p) || !Floor(bot, p, z, true)) return;
                if (sight && !sight->IsWithinLOS(p.x, p.y, z + 1.5f)) return;
                out.push_back({p, MP::Length(p - here) + extra + MP::CrowdPenalty(p, others, 3.f)});
            };
            auto ring = [&](MP::Point centre, std::vector<float> const& radii, int count, Unit* sight, std::function<float(MP::Point)> const& extra)
            {
                for (float r : radii) for (int i = 0; i < count; ++i)
                {
                    float a = i * 2 * MP::PI / count;
                    MP::Point p = centre + MP::Point{std::cos(a), std::sin(a)} * r;
                    add(p, extra(p), sight);
                }
            };
            float range = std::max(15.f, ai->GetRange("spell"));
            if (reason == "cover_offtank" && off)
                ring(At(off), {33.5f, 35.f, 36.5f}, 36, off, [&](MP::Point p) { return tank ? 2.f * std::max(0.f, MP::Length(p - At(tank)) - 34.f) : 0.f; });
            else if (reason == "heal_kill_group" && tank)
                ring(At(tank), {14.f, 22.f, 30.f}, 24, tank, [&](MP::Point p) { return off ? 4.f * std::max(0.f, MP::Length(p - At(off)) - MP::HEAL_REACH) : 0.f; });
            else if (reason == "ranged_spot" && kill)
                ring(At(kill), {range - 3.f, range - 8.f, 12.f}, 24, kill, [](MP::Point) { return 0.f; });
            else if (reason == "prestage")
            {
                // In melee reach of the caged boss outside every zone; further
                // out (still inside PrestageRange) when a parked pair's zone
                // covers his near side.
                float const reach = f.boss->GetCombatReach() + bot->GetCombatReach();
                MP::Point const boss = At(f.boss);
                ring(boss, {reach - 1.f, reach + .5f, reach + 3.f, reach + 6.f}, 32, f.boss,
                    [&](MP::Point p) { return 3.f * std::max(0.f, MP::Length(p - boss) - reach); });
            }
            else if (reason == "zone")
            {
                // Shortest way out, leaning toward the kill group.
                float needed = 0;
                for (auto const& h : padded) needed = std::max(needed, h.radius - MP::Length(here - h.at));
                MP::Point outward = MP::EscapeDirection(padded, here);
                float base = std::atan2(outward.y, outward.x);
                for (int i = 0; i < 16; ++i)
                {
                    float a = base + (i % 2 ? 1 : -1) * float((i + 1) / 2) * MP::PI / 8;
                    for (float extra : {2.f, 5.f, 9.f})
                    {
                        MP::Point p = here + MP::Point{std::cos(a), std::sin(a)} * (needed + extra);
                        add(p, kill ? .2f * MP::Length(p - At(kill)) : 0.f, nullptr);
                    }
                }
            }
        }
        std::sort(out.begin(), out.end(), [](Spot const& a, Spot const& b) { return a.score < b.score; });
        return out;
    }
    bool OnDuty(MagEncounter const& f) { return f.released && f.novaWindow && f.cube >= 0 && f.cubes[f.cube]; }
    // The Nova is (nearly) here: a clicker stands in fire rather than miss its cube.
    bool CubeFireAccepted(MagEncounter const& f)
    {
        return f.novaCasting || (f.state.nextNova && int32(f.state.nextNova - WorldTimer::getMSTime()) <= int32(MP::CUBE_FIRE_OK_MS));
    }
    // Hazards a bot plans around: clickers only the bare fire radius (or none at all).
    std::vector<MP::Field> PlanFields(MagEncounter const& f)
    {
        if (!OnDuty(f)) return f.state.fields;
        return CubeFireAccepted(f) ? std::vector<MP::Field>() : MP::DutyFields(f.state.fields);
    }
    // Another living member already channels this cube: one user per cube.
    bool CubeTaken(MagEncounter const& f, Player* bot, int cube)
    {
        if (cube < 0 || !f.cubes[cube]) return true;
        for (Player* p : f.members)
            if (p != bot && MagClicking(p) && p->GetDistance(f.cubes[cube]) < 8.f) return true;
        return false;
    }
    std::vector<MP::Point> Others(PlayerbotAI* ai, MagEncounter const& f)
    {
        std::vector<MP::Point> out;
        for (Player* p : f.members)
        {
            if (p == ai->GetBot()) continue;
            out.push_back(At(p));
            if (auto pa = p->GetPlayerbotAI())
            {
                auto move = pa->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement")->Get();
                if (move.valid && p->IsMoving() && WorldTimer::getMSTimeDiff(move.launched, WorldTimer::getMSTime()) < 8000)
                    out.back() = move.goal;
            }
        }
        return out;
    }
    MP::Band CastingBand(PlayerbotAI* ai, MagEncounter const& f)
    {
        Player* bot = ai->GetBot();
        float maximum = ai->GetRange("spell"), minimum = 0;
        // 17 Oct: "heal" is the 125 yd config search distance, not a spell range.
        if (IsHealer(bot)) maximum = std::min(ai->GetRange("heal"), MP::HEALER_BOSS_RANGE);
        else
        {
            char const* spell = bot->getClass()==CLASS_HUNTER ? "auto shot" : bot->getClass()==CLASS_MAGE ? "frostbolt" :
                bot->getClass()==CLASS_WARLOCK ? "shadow bolt" : bot->getClass()==CLASS_SHAMAN ? "lightning bolt" :
                bot->getClass()==CLASS_DRUID ? "wrath" : "mind blast";
            ai->GetSpellRange(spell, &maximum, &minimum);
        }
        return MP::RangedBand(bot->GetCombatReach() + f.boss->GetCombatReach(), minimum, maximum);
    }
    bool Targeting(PlayerbotAI* ai, MagEncounter const& f)
    {
        Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        return !target || !target->IsAlive() || target == f.boss;
    }
    char const* DamageReason(PlayerbotAI* ai, MagEncounter const& f, Unit* target)
    {
        Player* bot = ai->GetBot();
        if (!bot->IsAlive()) return "dead";
        if (MagClicking(bot)) return "cube_channel";
        if (target != f.boss) return nullptr;              // channelers/abyssals: ordinary rotation
        if (!f.released) return "caged";
        if (bot == f.main) return nullptr;
        if (IsHealer(bot)) return "healer_role";
        if (!f.main || !f.main->IsAlive()) return "no_main_tank";
        if (f.boss->GetVictim() && f.boss->GetVictim() != f.main) return "main_tank_recovery";
        bool melee = !ai->IsRanged(bot) || PlayerbotAI::IsTank(bot);
        float own = f.boss->getThreatManager().getThreat(bot);
        if (Pet* pet = bot->GetPet()) own = std::max(own, f.boss->getThreatManager().getThreat(pet));
        uint32 since = WorldTimer::getMSTimeDiff(f.state.threatReset ? f.state.threatReset : f.state.released, WorldTimer::getMSTime());
        float main = f.boss->getThreatManager().getThreat(f.main);
        if (MP::ThreatAllowed(own, main, false, since, melee)) return nullptr;
        return since < MP::OPENING_HOLD_MS ? "opening_threat_window" : main < MP::SNAP_THREAT ? "snap_threat" : "main_threat_budget";
    }
    bool Danger(PlayerbotAI* ai, MagEncounter const& f) { return f.active && !MP::Safe(f.state.fields, At(ai->GetBot())); }
    bool CubeOwner(MagEncounter const& f, Player* p)
    {
        for (auto const& guid : f.state.owners) if (guid && guid == p->GetObjectGuid()) return true;
        return false;
    }
    // 22 Nov (10:27 pull): every healer stood 47-70 yd from cubes 1 and 3 and
    // three clickers died unhealed. During the Nova window each owned cube gets
    // one cover healer (MagtheridonPolicy::CoverClickers): (healer, cube + 1).
    std::vector<std::pair<uint64_t,uint64_t>> CubeCover(MagEncounter const& f)
    {
        std::vector<std::pair<uint64_t,uint64_t>> none;
        if (!f.released || !f.novaWindow) return none;
        std::vector<MP::CoverTarget> targets;
        for (size_t i = 0; i < MP::CUBE_COUNT; ++i)
            if (f.cubes[i] && f.state.owners[i]) targets.push_back({uint64_t(i) + 1, MP::CubeSpot(At(f.cubes[i]))});
        std::vector<MP::HealerSlot> healers;
        for (Player* p : f.members)
            if (IsHealer(p) && IsBot(p) && !Controlled(p) && !MagClicking(p) && !CubeOwner(f, p))
                healers.push_back({p->GetObjectGuid().GetRawValue(), At(p)});
        if (targets.empty() || healers.empty()) return none;
        return MP::CoverClickers(healers, targets);
    }
    // The cube this healer covers now, -1 if none.
    int CoverCube(MagEncounter const& f, Player* bot)
    {
        if (!IsHealer(bot)) return -1;
        for (auto const& pair : CubeCover(f))
            if (pair.first == bot->GetObjectGuid().GetRawValue()) return int(pair.second) - 1;
        return -1;
    }
    char const* PositionReason(PlayerbotAI* ai, MagEncounter const& f)
    {
        Player* bot = ai->GetBot();
        if (!f.released || !bot->IsAlive() || Controlled(bot) || MagClicking(bot) || Airborne(bot)) return nullptr;
        MP::Point here = At(bot);
        if (Stranded(bot)) return "stranded";               // 17 Oct: Quake left it on a ledge
        if (OnDuty(f))
        {
            // A clicker only avoids the bare fire radius, and none at all once
            // the Nova is imminent and it can reach its cube (17 Oct, cube 2).
            MP::Point cube = At(f.cubes[f.cube]);
            bool reach = f.cubes[f.cube]->IsAtInteractDistance(bot) && MP::Length(here - cube) <= MP::CUBE_REACH + .5f;
            if (reach && (f.novaCasting || CubeFireAccepted(f))) return nullptr;
            if (!MP::Safe(MP::DutyFields(f.state.fields), here)) return "hazard";
            return reach ? nullptr : "cube_station";
        }
        if (!MP::Safe(f.state.fields, here)) return "hazard";
        if (!IsHealer(bot) && !Targeting(ai, f)) return nullptr;   // adds: ordinary AI, hazard-gated
        if (!bot->IsWithinLOSInMap(f.boss)) return "boss_los";
        // 22 Nov: a cover healer stands within reach of its cube's clicker spot.
        int const cover = CoverCube(f, bot);
        if (cover >= 0 && MP::CoverMoveNeeded(here, MP::CubeSpot(At(f.cubes[cover])))) return "cube_cover";
        // Healers keep the main tank in heal reach and sight (17 Oct).
        if (IsHealer(bot) && f.main && f.main != bot &&
            (MP::Length(here - At(f.main)) > MP::HEAL_KEEP || !bot->IsWithinLOSInMap(f.main))) return "heal_range";
        if (bot == f.main)
        {
            if (!bot->CanReachWithMeleeAttack(f.boss)) return "melee_recovery";
            if (f.boss->GetVictim() == bot && MP::Length(At(f.boss) - MP::CENTER) > 9.f) return "tank_recenter";
            return nullptr;
        }
        if (PhysicalTank(bot) || (!ai->IsRanged(bot) && !IsHealer(bot)))
        {
            if (!bot->CanReachWithMeleeAttack(f.boss)) return "melee_recovery";
            if (!MP::Behind(At(f.boss), f.boss->GetOrientation(), here)) return "melee_behind";
            return nullptr;
        }
        float d = MP::Length(here - At(f.boss)); auto band = CastingBand(ai, f);
        if (d < band.low || d > band.high) return "ranged_band";
        // Only other ranged/healers count: the melee pile is not a Debris risk to them.
        float spacing = MP::Spacing(f.collapse) - 1.f;
        for (Player* p : f.members)
            if (p != bot && (IsHealer(p) || (ai->IsRanged(p) && !PhysicalTank(p))) && MP::Length(here - At(p)) < spacing)
                return "spacing";
        return nullptr;
    }
    bool PlanValid(PlayerbotAI* ai, MagEncounter const& f, MagMove const& plan)
    {
        Player* bot = ai->GetBot(); MP::Point here = At(bot);
        auto const fields = PlanFields(f);
        if (!plan.valid || !MP::Safe(fields, plan.goal) ||
            WorldTimer::getMSTimeDiff(plan.launched, WorldTimer::getMSTime()) >= 10000) return false;
        if (plan.stage >= 2) return true;                  // native MovePoint owns its spline
        size_t closest = 0; float distance = 1e9f;
        for (size_t i = 0; i < plan.path.size(); ++i)
            if (MP::Length(plan.path[i] - here) < distance) { closest = i; distance = MP::Length(plan.path[i] - here); }
        MP::Point previous = here;
        for (size_t i = closest + 1; i < plan.path.size(); ++i)
        {
            if (!MP::Segment(fields, previous, plan.path[i], .75f)) return false;
            previous = plan.path[i];
        }
        return true;
    }
    // Native navmesh route around live hazard circles; only 2D hazard checks.
    // Lesson from Gruul (13 Oct): a strict spline Z sampler failed ~58% of
    // attempts and froze bots, so there is no strict stage here.
    bool BuildRoute(Player* bot, std::vector<MP::Field> const& fields, MP::Point here, MP::Point goal, Movement::PointsArray& points,
        bool corridor = false)
    {
        points.clear(); points.push_back(Movement::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()));
        auto route = corridor ? GruulPolicy::Route(fields, here, goal, [](MP::Point p) { return MP::RaidFloor(p); }) :
            GruulPolicy::Route(fields, here, goal, [](MP::Point p) { return MP::NavigationRoom(p); });
        if (route.size() < 2) return false;
        for (size_t leg = 1; leg < route.size(); ++leg)
        {
            float z; if (!Floor(bot, route[leg], z, corridor)) return false;
            PathFinder path(bot);
            if (!path.calculate(points.back(), Movement::Vector3(route[leg].x, route[leg].y, z)) ||
                (path.getPathType() & (PATHFIND_NOPATH|PATHFIND_SHORT|PATHFIND_NOT_USING_PATH|PATHFIND_SHORTCUT))) return false;
            auto native = path.getPath();
            if (native.size() < 2 || MP::Length(MP::Point{native.back().x, native.back().y} - route[leg]) > 2.5f) return false;
            points.insert(points.end(), native.begin() + 1, native.end());
        }
        MP::Point previous = here;
        for (size_t i = 1; i < points.size(); ++i)
        {
            MP::Point next{points[i].x, points[i].y};
            if (!MP::Segment(fields, previous, next, .75f)) return false;
            previous = next;
        }
        return points.size() >= 2;
    }
    // 17 Oct (12:25 pull): Quake threw four cube owners onto ledges 12-35 yd
    // up; the navmesh has no way down, every route and MovePoint failed and
    // the Nova went off with one click. A stranded bot drops straight to the
    // nearest safe floor spot toward the room centre (a direct spline, as a
    // player walks off the ledge).
    bool Drop(PlayerbotAI* ai, std::vector<MP::Field> const& fields, MagMove& plan)
    {
        Player* bot = ai->GetBot(); MP::Point here = At(bot);
        auto value = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement");
        uint32 now = WorldTimer::getMSTime();
        MP::Point in = MP::Normal(MP::CENTER - here);
        if (MP::Length(in) < .5f) in = {1, 0};
        float const base = std::atan2(in.y, in.x);
        for (float d : {3.f, 6.f, 9.f, 13.f, 18.f})
            for (int i = 0; i < 9; ++i)
            {
                float a = base + (i % 2 ? 1 : -1) * float((i + 1) / 2) * MP::PI / 8;
                MP::Point goal = here + MP::Point{std::cos(a), std::sin(a)} * d;
                float z;
                if (!MP::Safe(fields, goal) || !Floor(bot, goal, z)) continue;
                Movement::PointsArray points;
                points.push_back(Movement::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()));
                points.push_back(Movement::Vector3(goal.x, goal.y, z));
                ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
                Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false);
                if (!init.Launch()) continue;
                plan.valid = true; plan.stage = 2; plan.launched = now; plan.goal = goal; plan.failures = 0; plan.path = {here, goal};
                value->Set(plan);
                GroupBotTrace::LogCcGate(ai, "mag_move", "reason=stranded;result=drop;x=" + std::to_string(goal.x) + ";y=" +
                    std::to_string(goal.y) + ";from_z=" + std::to_string(bot->GetPositionZ()));
                return true;
            }
        ++plan.failures; value->Set(plan);
        if (plan.failures == 1 || plan.failures % 4 == 0)
            GroupBotTrace::LogCcGate(ai, "mag_move", "reason=stranded;result=no_drop;failures=" + std::to_string(plan.failures) +
                ";z=" + std::to_string(bot->GetPositionZ()));
        return false;
    }
    void Record(PlayerbotAI* ai, MagEncounter const& f)
    {
        PlayerbotAI* trace = nullptr;
        for (Player* p : Members(ai, false)) if (p->GetPlayerbotAI() && GroupBotTrace::IsEnabledFor(p->GetPlayerbotAI()))
        { trace = p->GetPlayerbotAI(); break; }
        if (!trace) return;
        uint32 now = WorldTimer::getMSTime();
        std::ostringstream out; out << std::fixed << std::setprecision(2);
        out << "event=frame;schema=3;boss=" << f.boss->GetObjectGuid().GetRawValue() << ";x=" << f.boss->GetPositionX()
            << ";y=" << f.boss->GetPositionY() << ";boss_hp=" << f.boss->GetHealthPercent() << ";released=" << f.released
            << ";collapse=" << f.collapse << ";victim=" << (f.boss->GetVictim() ? f.boss->GetVictim()->GetObjectGuid().GetRawValue() : 0)
            << ";main=" << f.state.main.GetRawValue() << ";nova_cast=" << f.novaCasting << ";nova_in="
            << (f.state.nextNova ? int32(f.state.nextNova - now) : 0) << ";nova_window=" << f.novaWindow
            << ";cage=" << f.boss->HasAura(SPELL_SHADOW_CAGE) << ";clicks=" << f.state.clicks << ";owners=";
        for (size_t i = 0; i < f.state.owners.size(); ++i) out << (i ? "|" : "") << f.state.owners[i].GetRawValue();
        out << ";players=";
        bool first = true;
        for (Player* p : Members(ai, false))
        {
            if (!first) out << '|'; first = false;
            Spell* cast = p->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            if (!cast) cast = p->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
            out << p->GetObjectGuid().GetRawValue() << ',' << p->GetPositionX() << ',' << p->GetPositionY() << ','
                << p->GetPositionZ() << ',' << p->GetHealthPercent() << ',' << p->IsAlive() << ',' << int(RoleOf(ai, p)) << ','
                << MagClicking(p) << ',' << p->HasAura(SPELL_MIND_EXHAUSTION) << ',' << p->HasAura(SPELL_CONFLAGRATION) << ','
                << p->IsMoving() << ',' << (cast ? cast->m_spellInfo->Id : 0) << ',' << f.boss->getThreatManager().getThreat(p);
        }
        out << ";fields=";
        first = true;
        for (auto const& h : f.state.fields) { if (!first) out << '|'; first = false; out << h.at.x << ',' << h.at.y << ',' << h.radius; }
        out << ";blocks=";
        first = true;
        for (Player* p : f.members) if (auto pa = p->GetPlayerbotAI())
        {
            if (!first) out << '|'; first = false;
            MagEncounter mine = f; mine.cube = -1;
            for (size_t i = 0; i < f.state.owners.size(); ++i) if (f.state.owners[i] == p->GetObjectGuid()) mine.cube = int(i);
            auto damage = DamageReason(pa, mine, f.boss); auto position = PositionReason(pa, mine);
            out << p->GetObjectGuid().GetRawValue() << ',' << (damage ? damage : "damage_ready") << ',' << (position ? position : "position_ready");
        }
        // schema 2: channeler phase. channelers=guid,hp,victim,tank,cot_ms,cast;
        // abyssals=guid,owner,spell(1 banish,2 fear),banish_ms,fear_ms,failures.
        // schema 3 (17 Oct): channelers also ,x,y,station,zone (1: keep-out zone).
        out << ";channelers=";
        first = true;
        for (auto const& t : f.state.channelers)
        {
            Unit* u = f.boss->GetMap()->GetUnit(t.guid);
            if (!u) continue;
            if (!first) out << '|'; first = false;
            Spell* cast = u->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            out << t.guid.GetCounter() << ',' << u->GetHealthPercent() << ',' << (u->GetVictim() ? u->GetVictim()->GetObjectGuid().GetCounter() : 0)
                << ',' << t.tank.GetCounter() << ',' << Remaining(u, IsCurseOfTongues) << ',' << (cast ? cast->m_spellInfo->Id : 0)
                << ',' << u->GetPositionX() << ',' << u->GetPositionY() << ',' << int(t.station) << ',' << ZoneActive(trace, f, t, u);
        }
        out << ";abyssals=";
        first = true;
        for (auto const& t : f.state.infernals)
        {
            Unit* u = f.boss->GetMap()->GetUnit(t.guid);
            if (!u) continue;
            if (!first) out << '|'; first = false;
            out << t.guid.GetCounter() << ',' << t.owner.GetCounter() << ',' << int(t.spell) << ',' << Remaining(u, IsBanish) << ','
                << Remaining(u, IsFear) << ',' << int(t.failures);
        }
        out << ";kill=" << f.state.killTarget.GetCounter();      // 17 Oct: DPS focus
        // schema 3: kill group's tank; players (not station tanks) inside a zone.
        out << ";kill_tank=" << f.state.killTank.GetCounter() << ";zone_hits=";
        {
            auto zones = Zones(trace, f);
            int hits = 0;
            for (Player* p : f.members) if (!BusyTank(trace, f, p) && !MP::Safe(zones, At(p))) ++hits;
            out << hits;
        }
        GroupBotTrace::LogEncounter(trace, out.str(), "magtheridon");
    }
}

bool Magtheridon::MagClicking(Player* bot) { return bot && bot->HasAura(SPELL_SHADOW_GRASP); }

void Magtheridon::MagCancelPrepull(PlayerbotAI* ai)
{
    for (Player* p : Members(ai, false)) if (auto pa = p->GetPlayerbotAI())
    {
        auto value = pa->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull");
        auto plan = value->Get();
        if (plan.armed && !p->IsInCombat() && PhysicalTank(p))
        {
            p->GetMotionMaster()->Clear(false, true);
            p->GetMotionMaster()->MoveIdle();
            p->StopMoving();
        }
        value->Reset();
    }
}

namespace
{
    // The tank staging plan (owners and goals) from the caged layout; "" on
    // success, else the refusal for the requester. Shared by positions and the
    // target-less pull (27 Oct), which skips the route check: it never walks.
    std::string BuildPrepull(PlayerbotAI* ai, MagPrepull& plan, bool routes)
    {
        Player* bot = ai->GetBot();
        auto members = Members(ai);
        if (std::any_of(members.begin(), members.end(), [](Player* p) { return p->IsInCombat(); }))
            return "Positions is only available before the pull.";
        Unit* boss = nullptr;
        for (Unit* u : Creatures(ai, NPC_MAGTHERIDON, 150.f)) if (u->IsAlive()) { boss = u; break; }
        if (!boss || Released(boss) || boss->IsInCombat()) return "Magtheridon must still be caged before positioning.";
        std::vector<Unit*> adds;
        for (Unit* u : Creatures(ai, NPC_CHANNELER, 150.f)) if (u->IsAlive())
        {
            if (u->IsInCombat()) return "Positions is only available before the pull.";
            adds.push_back(u);
        }
        if (adds.size() != 5) return "Positions needs all five living Hellfire Channelers.";
        std::sort(adds.begin(), adds.end(), [](Unit* a, Unit* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        std::vector<MP::TankSlot> tanks;
        for (Player* p : members) if (IsBot(p) && PhysicalTank(p))
        {
            auto pa = p->GetPlayerbotAI();
            if (p->getClass() == CLASS_DRUID && !p->HasAuraType(SPELL_AURA_MOD_SHAPESHIFT))
                if (!pa->CastSpell("dire bear form", p)) return "A druid could not prepare bear form. Let it finish casting, then repeat positions.";
            // Cat/travel form is not a tank-health baseline either.
            if (p->getClass() == CLASS_DRUID && p->GetShapeshiftForm() != FORM_BEAR && p->GetShapeshiftForm() != FORM_DIREBEAR)
                if (!pa->CastSpell("dire bear form", p)) return "A druid could not prepare bear form. Repeat positions when ready.";
            tanks.push_back({p->GetObjectGuid().GetRawValue(), float(p->GetMaxHealth()), At(p)});
        }
        if (tanks.size() < 3) return "Positions needs at least three living bot tanks in the lair.";
        std::vector<MP::ChannelerSlot> slots;
        for (Unit* u : adds) slots.push_back({u->GetObjectGuid().GetRawValue(), At(u)});
        auto owners = MP::PrepullOwners(tanks, slots);
        if (owners.size() != adds.size()) return "The five channelers are not in their starting layout.";
        plan = MagPrepull(); plan.armed = true; plan.issued = WorldTimer::getMSTime();
        plan.leader = bot->GetGroup()->GetLeaderGuid(); plan.boss = boss->GetObjectGuid();
        for (size_t i = 0; i < adds.size(); ++i)
        {
            ChannelerTrack t; t.guid = adds[i]->GetObjectGuid(); t.tank = ObjectGuid(owners[i]); plan.channelers.push_back(t);
        }
        // Before (27 Oct 2026): every pair tank waited at its pair's midpoint.
        // Now the two pair tanks take the fixed PREPULL_NORTH/SOUTH stations;
        // the entrance single still waits 8 yd toward the door. Use native
        // paths only: never teleport or start an attack.
        for (auto const& tank : tanks)
        {
            std::vector<size_t> owned;
            for (size_t i = 0; i < adds.size(); ++i) if (owners[i] == tank.id) owned.push_back(i);
            if (owned.empty()) continue;
            MP::PrepullStation const goal = MP::PrepullGoal(slots, owned);
            Player* p = Find(members, ObjectGuid(tank.id)); float z;
            Movement::PointsArray path;
            if (!p || (routes && (!Floor(p, goal.at, z, true) ||
                (MP::Length(At(p) - goal.at) > 2.f && !BuildRoute(p, {}, At(p), goal.at, path, true)))))
                return "A tank has no native path to its starting position. No positions were applied.";
            MagPrepullGoal g; g.tank = ObjectGuid(tank.id); g.at = goal.at; g.o = goal.o;
            plan.goals.push_back(g);
        }
        return "";
    }
}

bool Magtheridon::MagPreparePositions(PlayerbotAI* ai, Player* requester, bool cancel)
{
    Player* bot = ai->GetBot();
    if (!requester || !bot->GetGroup() || requester->GetGroup() != bot->GetGroup() ||
        bot->GetMapId() != MAP_MAGTHERIDONS_LAIR) return false;
    if (!PhysicalTank(bot)) return true; // group chat: only a tank plans/moves the tanks
    if (cancel) { MagCancelPrepull(ai); return true; }
    auto members = Members(ai);
    auto previous = ai->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull")->Get();
    uint32 now = WorldTimer::getMSTime();
    if (previous.armed && !previous.started && previous.leader == bot->GetGroup()->GetLeaderGuid() &&
        WorldTimer::getMSTimeDiff(previous.issued, now) < 3000) return true;
    MagPrepull plan;
    std::string const refusal = BuildPrepull(ai, plan, true);
    if (!refusal.empty()) { ai->TellPlayerNoFacing(requester, refusal); return false; }
    for (Player* p : members) if (auto pa = p->GetPlayerbotAI())
    {
        pa->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull")->Set(plan);
        if (!IsBot(p) || !PhysicalTank(p)) continue;
        // Follow is installed as the base movement generator. StopMoving (or
        // Clear with its default all=false) leaves it alive to replace our path.
        p->GetMotionMaster()->Clear(false, true);
        p->GetMotionMaster()->MoveIdle();
        p->StopMoving();
        pa->ChangeStrategy("+magtheridon prepull", BotState::BOT_STATE_NON_COMBAT);
        GroupBotTrace::LogCcGate(pa, "mag_prepull", "result=assigned;channelers=" + std::to_string(std::count_if(plan.channelers.begin(), plan.channelers.end(),
            [p](ChannelerTrack const& t) { return t.tank == p->GetObjectGuid(); })));
    }
    ai->TellPlayerNoFacing(requester, "Tanks are taking their Magtheridon starting positions. They will hold until combat; pull sends them in, positions cancel or follow cancels staging.");
    // 13 Nov 2026: staging is harmless, but warn now that pull will refuse.
    uint32 warders = 0;
    std::string const packs = MagLiveWarders(ai, &warders);
    if (warders)
    {
        GroupBotTrace::LogCcGate(ai, "mag_prepull", "result=warn;reason=live_warders;warders=" + std::to_string(warders));
        ai->TellPlayerNoFacing(requester, "Warning: " + std::to_string(warders) + " Hellfire Warder" + (warders == 1 ? " is" : "s are") +
            " still alive - " + packs + ". They all join the channeler pull; clear them before pull (or use 'pull force').");
    }
    return true;
}

// 13 Nov 2026: the channeler spawn group is linked to every Hellfire Warder
// group (tbcmangos.spawn_group_linked_group 5440005 -> 5440001..5440004), so
// the first channeler aggro pulls every living Warder in the lair. The 13 Nov
// 14:32 and 14:35 pulls each drew the uncleared west-ledge pack (3 Warders)
// into the channeler fight and wiped.
std::string Magtheridon::MagLiveWarders(PlayerbotAI* ai, uint32* count)
{
    std::vector<MP::WarderSpot> spots;
    // The lair is one room: every Warder spawn lies within ~130 yd of the
    // entrance, the farthest point a bot can stand.
    for (Unit* u : Creatures(ai, NPC_HELLFIRE_WARDER, 200.f))
        if (u->IsAlive()) spots.push_back({At(u), u->GetPositionZ()});
    if (count) *count = uint32(spots.size());
    if (spots.empty()) return "";
    std::ostringstream out;
    bool first = true;
    for (MP::WarderPack const& pack : MP::WarderPacks(spots))
    {
        out << (first ? "" : ", ") << pack.count << " on the " << MP::WarderSide(pack.at)
            << (MP::WarderOnLedge(pack) ? " ledge" : " floor") << " (" << int(std::lround(pack.at.x))
            << ", " << int(std::lround(pack.at.y)) << ")";
        first = false;
    }
    return out.str();
}

// Before (27 Oct 2026):
// bool Magtheridon::MagRequestPull(PlayerbotAI* ai, Player* requester)
bool Magtheridon::MagRequestPull(PlayerbotAI* ai, Player* requester, bool force)
{
    Player* bot = ai->GetBot();
    if (!requester || !bot->GetGroup() || requester->GetGroup() != bot->GetGroup() ||
        bot->GetMapId() != MAP_MAGTHERIDONS_LAIR || !bot->IsAlive()) return false;
    // Only the opening: Magtheridon caged and no channeler engaged yet.
    Unit* boss = nullptr;
    for (Unit* u : Creatures(ai, NPC_MAGTHERIDON, 150.f)) if (u->IsAlive()) { boss = u; break; }
    if (!boss || Released(boss) || boss->IsInCombat()) return false;
    for (Unit* u : Creatures(ai, NPC_CHANNELER, 150.f)) if (u->IsAlive() && u->IsInCombat()) return false;
    uint32 const now = WorldTimer::getMSTime();
    auto plan = ai->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull")->Get();
    bool const staged = plan.armed && !plan.started && plan.leader == bot->GetGroup()->GetLeaderGuid() &&
        plan.boss == boss->GetObjectGuid() && WorldTimer::getMSTimeDiff(plan.issued, now) < 600000;
    // One raid/say command reaches several bots: the first one sends the tanks.
    if (staged && plan.pulled && WorldTimer::getMSTimeDiff(plan.pulled, now) < 5000) return true;
    // 13 Nov 2026: never start the channelers while a Warder pack lives (they
    // all join). The first bot answers; the others stay quiet for 5 s.
    if (!force)
    {
        if (plan.warderRefused && WorldTimer::getMSTimeDiff(plan.warderRefused, now) < 5000) return true;
        uint32 warders = 0;
        std::string const packs = MagLiveWarders(ai, &warders);
        if (warders)
        {
            for (Player* p : Members(ai)) if (auto pa = p->GetPlayerbotAI())
            {
                auto value = pa->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull");
                auto mine = value->Get(); mine.warderRefused = now; value->Set(mine);
            }
            GroupBotTrace::LogCcGate(ai, "mag_pull", "result=refused;reason=live_warders;warders=" + std::to_string(warders));
            ai->TellPlayerNoFacing(requester, "Not pulling: " + std::to_string(warders) + " Hellfire Warder" + (warders == 1 ? " is" : "s are") +
                " still alive - " + packs + ". Every living Warder joins as soon as a channeler is pulled. Kill them first, or say 'pull force' to pull anyway.");
            return true;
        }
    }
    if (!staged)
    {
        // No positions first: plan the same owners and attack from where the
        // tanks stand. Without three bot tanks the ordinary targeted pull applies.
        std::string const refusal = BuildPrepull(ai, plan, false);
        if (!refusal.empty())
        {
            GroupBotTrace::LogCcGate(ai, "mag_pull", "result=fallback;reason=" + refusal);
            return false;
        }
    }
    plan.pulled = now;
    plan.attempted = 0;
    for (Player* p : Members(ai)) if (auto pa = p->GetPlayerbotAI())
    {
        pa->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull")->Set(plan);
        bool tank = false;
        for (auto const& goal : plan.goals) if (goal.tank == p->GetObjectGuid()) tank = true;
        if (!IsBot(p) || !tank) continue;
        if (!pa->HasStrategy("magtheridon prepull", BotState::BOT_STATE_NON_COMBAT))
            pa->ChangeStrategy("+magtheridon prepull", BotState::BOT_STATE_NON_COMBAT);
        p->GetMotionMaster()->Clear(false, true);
        p->GetMotionMaster()->MoveIdle();
        p->StopMoving();
        pa->ForceImmediateInternalUpdate();
        Unit* target = MagPrepullAttackTarget(pa);
        GroupBotTrace::LogCcGate(pa, "mag_pull", std::string("result=tank_sent;staged=") + (staged ? "1" : "0") +
            ";channeler=" + (target ? std::to_string(target->GetObjectGuid().GetCounter()) : std::string("0")));
    }
    ai->TellPlayerNoFacing(requester, "Pulling the Hellfire Channelers: every tank attacks its assigned channelers.");
    return true;
}

Unit* Magtheridon::MagPrepullAttackTarget(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->GetMapId() != MAP_MAGTHERIDONS_LAIR ||
        !bot->GetGroup() || !PhysicalTank(bot)) return nullptr;
    auto plan = ai->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull")->Get();
    if (!plan.armed || !plan.pulled || plan.leader != bot->GetGroup()->GetLeaderGuid() ||
        WorldTimer::getMSTimeDiff(plan.pulled, WorldTimer::getMSTime()) >= 15000) return nullptr;
    Unit* boss = ai->GetUnit(plan.boss);
    if (!boss || !boss->IsAlive() || Released(boss)) return nullptr;
    // The nearest reserved channeler: the one beside a staged pair tank.
    Unit* best = nullptr;
    for (auto const& t : plan.channelers) if (t.tank == bot->GetObjectGuid())
        if (Unit* u = ai->GetUnit(t.guid))
        {
            if (!u->IsAlive()) continue;
            // A melee victim pointer can be set before the first swing. Require real engagement.
            if (u->GetVictim() == bot || u->getThreatManager().getThreat(bot) > 0.f)
                return nullptr;
            if (!best || bot->GetDistance(u) < bot->GetDistance(best)) best = u;
        }
    return best;
}

bool Magtheridon::MagPrepullHolding(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot->IsAlive() || bot->GetMapId() != MAP_MAGTHERIDONS_LAIR || !bot->GetGroup() || !PhysicalTank(bot)) return false;
    auto plan = ai->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull")->Get();
    // Once sent, keep follow suppressed until the native fight takes over or the opener expires.
    if (plan.pulled) return MagPrepullAttackTarget(ai) != nullptr;
    if (!plan.armed || plan.started || plan.leader != bot->GetGroup()->GetLeaderGuid() ||
        WorldTimer::getMSTimeDiff(plan.issued, WorldTimer::getMSTime()) >= 600000) return false;
    bool assigned = false;
    for (auto const& goal : plan.goals) if (goal.tank == bot->GetObjectGuid()) assigned = true;
    if (!assigned) return false;
    for (Player* p : Members(ai)) if (p->IsInCombat()) return false;
    Unit* boss = ai->GetUnit(plan.boss);
    if (!boss || !boss->IsAlive() || boss->IsInCombat()) return false;
    for (auto const& t : plan.channelers)
    {
        Unit* u = ai->GetUnit(t.guid);
        if (!u || !u->IsAlive() || u->IsInCombat()) return false;
    }
    return true;
}
bool Magtheridon::MagNeedsPrepullPosition(PlayerbotAI* ai)
{
    if (!MagPrepullHolding(ai)) return false;
    auto plan = ai->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull")->Get();
    if (plan.pulled) return false;
    Player* bot = ai->GetBot();
    for (auto const& goal : plan.goals) if (goal.tank == bot->GetObjectGuid())
    {
        if (bot->IsMoving()) return false;
        // Arrived: only the station facing (27 Oct) may still be due.
        if (MP::Length(At(bot) - goal.at) <= 2.f)
        {
            if (goal.o < 0) return false;
            float turn = std::fabs(bot->GetOrientation() - goal.o);
            return std::min(turn, 2.f * M_PI_F - turn) > .1f;
        }
        return !plan.attempted || WorldTimer::getMSTimeDiff(plan.attempted, WorldTimer::getMSTime()) >= 2000;
    }
    return false;
}
bool Magtheridon::MagPrepullPosition(PlayerbotAI* ai)
{
    if (!MagNeedsPrepullPosition(ai)) return false;
    Player* bot = ai->GetBot();
    auto value = ai->GetAiObjectContext()->GetValue<MagPrepull>("magtheridon prepull"); auto plan = value->Get();
    plan.attempted = WorldTimer::getMSTime(); value->Set(plan);
    for (auto const& goal : plan.goals) if (goal.tank == bot->GetObjectGuid())
    {
        if (MP::Length(At(bot) - goal.at) <= 2.f)
        {
            bot->SetFacingTo(goal.o);
            GroupBotTrace::LogCcGate(ai, "mag_prepull", "result=facing;o=" + std::to_string(goal.o));
            return true;
        }
        Movement::PointsArray path;
        if (!BuildRoute(bot, {}, At(bot), goal.at, path, true))
        { GroupBotTrace::LogCcGate(ai, "mag_prepull", "result=no_route"); return false; }
        // Own the spline until arrival, including after a retry.
        bot->GetMotionMaster()->Clear(false, true);
        bot->GetMotionMaster()->MoveIdle();
        bot->StopMoving();
        Movement::MoveSplineInit init(*bot); init.MovebyPath(path); init.SetWalk(false); init.Launch();
        GroupBotTrace::LogCcGate(ai, "mag_prepull", "result=moving;x=" + std::to_string(goal.at.x) + ";y=" + std::to_string(goal.at.y));
        return true;
    }
    return false;
}

MagEncounter Magtheridon::GetMagEncounter(PlayerbotAI* ai)
{
    MagEncounter f;
    if (!ai || ai->GetBot()->GetMapId() != MAP_MAGTHERIDONS_LAIR || !ai->GetBot()->GetGroup()) return f;
    Player* bot = ai->GetBot();
    auto value = ai->GetAiObjectContext()->GetValue<MagState>("magtheridon state"); f.state = value->Get();
    uint32 now = WorldTimer::getMSTime();
    auto members = Members(ai);
    // One leader bot scans for everyone; any other bot rescans if the shared
    // copy is stale. Only living bots within the lair may scan: a corpse run
    // or a bot outside search range must never reset the raid's state.
    // Before 16 Oct only bots inside the 45 yd room scanned; the raid pulls
    // the channelers from the entrance (55-75 yd), so the strategy started
    // ~8 s late and no frame was written while the leader stood outside.
    // bool refresh = bot->IsAlive() && MP::NavigationRoom(At(bot)) && ...
    Player* first = nullptr;
    for (Player* p : members) if (IsBot(p)) { first = p; break; }
    bool leader = first == bot;
    bool record = false;
    bool refresh = bot->IsAlive() && MP::LairRange(At(bot)) &&
        (!f.state.scanned || WorldTimer::getMSTimeDiff(f.state.scanned, now) >= (leader ? 250u : 750u));
    if (refresh)
    {
        Unit* boss = f.state.boss ? ai->GetUnit(f.state.boss) : nullptr;
        if (!boss || !boss->IsInWorld())
        {
            boss = nullptr;
            for (Unit* u : Creatures(ai, NPC_MAGTHERIDON, 150.f)) if (u->IsAlive()) { boss = u; break; }
        }
        bool channelers = false;
        if (boss && !Released(boss))
            for (Unit* u : Creatures(ai, NPC_CHANNELER, 150.f))
                if (u->IsAlive() && u->IsInCombat()) { channelers = true; break; }
        bool released = Released(boss);
        if (!boss || !boss->IsAlive() || (!released && !channelers))
        {
            if (f.state.boss) Share(ai, MagState());
            value->Reset(); return f;
        }
        if (f.state.boss != boss->GetObjectGuid()) f.state = MagState();
        f.state.boss = boss->GetObjectGuid(); f.state.scanned = now;
        if (released && !f.state.released)
        {
            f.state.released = now; f.state.nextNova = now + MP::NOVA_INTERVAL;
            f.state.threatReset = now; f.state.nextQuake = now + MP::QUAKE_INITIAL;
        }
        // Cubes: resolve once, ordered as MagtheridonPolicy::CUBES.
        if (!f.state.cubes[0])
        {
            GameObjectList cubes;
            MaNGOS::GameObjectEntryInPosRangeCheck check(*bot, GO_CUBE, MP::CENTER.x, MP::CENTER.y, MP::FLOOR_Z, 60.f);
            MaNGOS::GameObjectListSearcher<MaNGOS::GameObjectEntryInPosRangeCheck> searcher(cubes, check);
            Cell::VisitGridObjects(bot, searcher, 140.f);
            for (GameObject* go : cubes)
                for (size_t i = 0; i < MP::CUBE_COUNT; ++i)
                    if (MP::Length(At(go) - MP::CUBES[i]) < 3.f) f.state.cubes[i] = go->GetObjectGuid();
        }
        // Hazards: Blaze traps and phase-three Debris zones, all live instances.
        f.state.fields.clear();
        GameObjectList blazes;
        MaNGOS::GameObjectEntryInPosRangeCheck blazeCheck(*bot, GO_BLAZE, MP::CENTER.x, MP::CENTER.y, MP::FLOOR_Z, 70.f);
        MaNGOS::GameObjectListSearcher<MaNGOS::GameObjectEntryInPosRangeCheck> blazeSearcher(blazes, blazeCheck);
        Cell::VisitGridObjects(bot, blazeSearcher, 140.f);
        for (GameObject* go : blazes) if (go->IsSpawned()) f.state.fields.push_back({At(go), MP::BLAZE_RADIUS + MP::MARGIN});
        struct DebrisCheck
        {
            bool operator()(DynamicObject* p) const { return p && p->IsInWorld() && p->GetSpellId() == SPELL_DEBRIS_ZONE; }
        } debrisCheck;
        DynamicObjectList debris;
        MaNGOS::DynamicObjectListSearcher<DebrisCheck> debrisSearcher(debris, debrisCheck);
        Cell::VisitAllObjects(boss, debrisSearcher, 140.f);
        for (DynamicObject* d : debris)
        { f.state.fields.push_back({At(d), std::max(MP::DEBRIS_RADIUS, d->GetRadius()) + MP::MARGIN}); f.state.collapse = true; }
        if (boss->GetHealthPercent() < 31.f) f.state.collapse = true;
        // Blast Nova: an observed cast fixes the next prediction.
        uint32 created = 0;
        if (released && NovaCast(boss, &created) && created != f.state.novaCreated)
        {
            f.state.novaCreated = created; f.state.lastNova = now; f.state.nextNova = now + MP::NOVA_INTERVAL;
            GroupBotTrace::LogCcGate(ai, "mag_nova", "result=cast_observed;owners_ready=" + std::to_string(f.state.clicks));
        }
        f.state.nextNova = MP::RollNova(now, f.state.nextNova);
        // Quake: an observed cast (his self-stun aura) fixes the next one.
        if (released && boss->HasAura(SPELL_QUAKE) && (!f.state.lastQuake || WorldTimer::getMSTimeDiff(f.state.lastQuake, now) > 10000))
        {
            f.state.lastQuake = now; f.state.nextQuake = now + MP::QUAKE_INTERVAL;
            GroupBotTrace::LogCcGate(ai, "mag_quake", "result=observed");
        }
        f.state.nextQuake = MP::RollQuake(now, f.state.nextQuake);
        Player* main = ElectMain(ai, members, f.state.main);
        f.state.main = main ? main->GetObjectGuid() : ObjectGuid();
        // A threat wipe (16-17 Oct: the instance re-sent the release event when
        // the last channeler died after release) restarts the opening hold.
        if (released && main)
        {
            float threat = boss->getThreatManager().getThreat(main);
            if (f.state.mainThreatOf == main->GetObjectGuid() && MP::ThreatWiped(f.state.mainThreat, threat))
            {
                f.state.threatReset = now;
                GroupBotTrace::LogCcGate(ai, "mag_threat", "result=wipe_detected;before=" + std::to_string(int(f.state.mainThreat)) +
                    ";now=" + std::to_string(int(threat)));
            }
            f.state.mainThreat = threat; f.state.mainThreatOf = main->GetObjectGuid();
        }
        // Cube owners: during the nova window only bots able to click now qualify.
        bool window = released && (NovaCast(boss) || MP::NovaWindow(now, f.state.nextNova));
        std::vector<MP::Candidate> candidates;
        std::array<uint64, MP::CUBE_COUNT> owners{};
        for (size_t i = 0; i < MP::CUBE_COUNT; ++i) owners[i] = f.state.owners[i].GetRawValue();
        for (Player* p : members)
        {
            MP::Candidate c; c.id = p->GetObjectGuid().GetRawValue(); c.at = At(p); c.bot = IsBot(p);
            c.role = p == main ? MP::ROLE_TANK : RoleOf(ai, p);
            // 17 Oct (12:25): Quake throws owners onto ledges up to ~46 yd out;
            // they drop back (Stranded) at a cost instead of losing the cube.
            // Before (27 Oct 2026):
            // c.available = MP::Length(c.at - MP::CENTER) < 50.f && (!window || MagClicking(p) ||
            //     (!p->HasAura(SPELL_MIND_EXHAUSTION) && !p->HasAuraType(SPELL_AURA_MOD_FEAR) && !p->HasAuraType(SPELL_AURA_MOD_STUN)));
            // 27 Oct (12:27): Debris Knockdown stunned the whole raid on the Nova
            // tick and cleared every owner. A short stun/fear keeps the cube.
            int32 control = -1;
            for (AuraType type : {SPELL_AURA_MOD_FEAR, SPELL_AURA_MOD_STUN})
                for (Aura const* aura : p->GetAurasByType(type))
                    if (aura) control = std::max(control, aura->GetAuraDuration() < 0 ? std::numeric_limits<int32>::max() : aura->GetAuraDuration());
            c.available = MP::Length(c.at - MP::CENTER) < 50.f && MP::CubeAvailable(window, MagClicking(p),
                p->HasAura(SPELL_MIND_EXHAUSTION), control < 0 ? 0u : uint32(control));
            c.penalty = MP::Stranded(p->GetPositionZ()) ? MP::STRANDED_PENALTY : 0.f;
            c.locked = MagClicking(p);
            candidates.push_back(c);
        }
        owners = MP::AssignCubes(owners, candidates);
        f.state.clicks = 0;
        for (size_t i = 0; i < MP::CUBE_COUNT; ++i)
        {
            f.state.owners[i] = ObjectGuid(owners[i]);
            if (Player* p = Find(members, f.state.owners[i])) f.state.clicks += MagClicking(p);
        }
        // Channeler phase: channeler tanks, then abyssal crowd control (also
        // after release: an abyssal summoned late lives on for up to a minute).
        ScanChannelers(ai, f.state, members, now, released);
        ScanInfernals(ai, f.state, members, now);
        // One diagnostic frame per second, written by the scanning leader.
        record = leader && WorldTimer::getMSTimeDiff(f.state.frame, now) >= 1000;
        if (record) f.state.frame = now;
        Share(ai, f.state); value->Set(f.state);
    }
    f.boss = ai->GetUnit(f.state.boss);
    if (!f.boss || !f.boss->IsInWorld() || !f.boss->IsAlive()) return f;
    f.active = true;
    f.released = f.state.released && Released(f.boss);
    f.channeling = !f.released && !f.state.channelers.empty();
    f.members = members;
    f.main = Find(members, f.state.main);
    f.collapse = f.state.collapse;
    f.novaCasting = f.released && NovaCast(f.boss);
    f.novaWindow = f.released && (f.novaCasting || MP::NovaWindow(now, f.state.nextNova));
    f.tankDanger = f.released && (f.novaWindow || f.boss->HasAura(SPELL_QUAKE) || MP::QuakeSoon(now, f.state.nextQuake));
    for (size_t i = 0; i < MP::CUBE_COUNT; ++i)
    {
        f.cubes[i] = f.state.cubes[i] ? bot->GetMap()->GetGameObject(f.state.cubes[i]) : nullptr;
        if (f.state.owners[i] == bot->GetObjectGuid()) f.cube = int(i);
    }
    if (record) Record(ai, f);
    return f;
}

bool Magtheridon::MagGroupNeedsStrategy(PlayerbotAI* ai)
{
    for (Player* p : Members(ai)) if (auto pa = p->GetPlayerbotAI())
        for (BotState state : {BotState::BOT_STATE_COMBAT, BotState::BOT_STATE_NON_COMBAT, BotState::BOT_STATE_REACTION})
            if (!pa->HasStrategy("magtheridon", state)) return true;
    return false;
}
bool Magtheridon::MagEnableGroup(PlayerbotAI* ai)
{
    if (!GetMagEncounter(ai).active) return false;
    for (Player* p : Members(ai)) if (auto pa = p->GetPlayerbotAI())
    {
        if (!pa->HasStrategy("magtheridon", BotState::BOT_STATE_COMBAT) || !pa->HasStrategy("magtheridon", BotState::BOT_STATE_REACTION) ||
            !pa->HasStrategy("magtheridon", BotState::BOT_STATE_NON_COMBAT))
        {
            pa->ChangeStrategy("+magtheridon", BotState::BOT_STATE_ALL);
            GroupBotTrace::LogCcGate(pa, "mag_bootstrap", "reason=group_strategy_enabled");
            // 2026-11-28: a pre-pull `stay` stays on in combat and vetoes generic reach
            // melee / reach spell for the whole fight; restored by the disable action.
            BossCombatStay::Suspend(pa, "magtheridon");
        }
    }
    return true;
}
bool Magtheridon::MagDanger(PlayerbotAI* ai) { auto f = GetMagEncounter(ai); return f.released && Danger(ai, f); }

bool Magtheridon::MagNeedsCube(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.novaCasting || !OnDuty(f) || MagClicking(bot) || !bot->IsAlive() || Controlled(bot) ||
        bot->HasAura(SPELL_MIND_EXHAUSTION) || CubeTaken(f, bot, f.cube)) return false;
    auto move = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement")->Get();
    return f.cubes[f.cube]->IsAtInteractDistance(bot) && WorldTimer::getMSTimeDiff(move.clicked, WorldTimer::getMSTime()) >= 1000;
}
bool Magtheridon::MagUseCube(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!OnDuty(f)) return false;
    GameObject* cube = f.cubes[f.cube];
    auto value = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement"); auto move = value->Get();
    move.clicked = WorldTimer::getMSTime(); move.valid = false; value->Set(move);
    // Shadow Grasp breaks on casting, moving and attacking: start from rest.
    ai->InterruptSpell(); bot->AttackStop(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
    bot->SetFacingToObject(f.boss);
    WorldPacket use(CMSG_GAMEOBJ_USE, 8); use << cube->GetObjectGuid();
    bot->GetSession()->HandleGameObjectUseOpcode(use);
    bool channeling = MagClicking(bot);
    GroupBotTrace::LogCcGate(ai, "mag_cube", "result=" + std::string(channeling ? "channeling" : "use_sent") + ";cube=" +
        std::to_string(f.cube) + ";distance=" + std::to_string(bot->GetDistance(cube)) + ";nova_cast=" + std::to_string(f.novaCasting));
    return true;
}

bool Magtheridon::MagNeedsPosition(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); if (!f.released) return false;
    Player* bot = ai->GetBot();
    char const* why = PositionReason(ai, f);
    Gate(ai, "mag_position", why ? why : "position_ready", f.boss);
    if (!why || Controlled(bot) || !ai->CanMove()) return false;
    // 17 Oct: a clicker also walks through casts once the Nova is CUBE_FIRE_OK_MS away.
    bool urgent = !MP::Safe(f.state.fields, At(bot)) || (OnDuty(f) && CubeFireAccepted(f)) || std::string(why) == "stranded";
    if (!urgent)
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* cast = bot->GetCurrentSpell(type))
                if (GetSpellCastTime(cast->m_spellInfo, bot) > 0 || IsChanneledSpell(cast->m_spellInfo)) return false;
    auto plan = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement")->Get();
    if (bot->IsMoving() && plan.valid) return !PlanValid(ai, f, plan);
    return !plan.attempted || WorldTimer::getMSTimeDiff(plan.attempted, WorldTimer::getMSTime()) >= (urgent ? 250u : 700u);
}

bool Magtheridon::MagPosition(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.released || Controlled(bot) || !ai->CanMove() || MagClicking(bot)) return false;
    auto value = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement"); auto old = value->Get();
    uint32 now = WorldTimer::getMSTime(); MP::Point here = At(bot);
    char const* reason = PositionReason(ai, f);
    bool valid = PlanValid(ai, f, old);
    if (valid && bot->IsMoving()) return true;
    if (old.valid && bot->IsMoving()) { bot->GetMotionMaster()->Clear(); bot->StopMoving(); }
    old.valid = false; if (!reason) old.failures = 0; value->Set(old);
    if (!reason) return true;
    bool duty = OnDuty(f);
    std::vector<MP::Field> fields = PlanFields(f);           // 17 Oct: clickers use the bare fire radius
    bool urgent = !MP::Safe(fields, here);
    if (old.attempted && WorldTimer::getMSTimeDiff(old.attempted, now) < (urgent || (duty && CubeFireAccepted(f)) ? 250u : 700u)) return false;
    old.attempted = now; value->Set(old);
    if (std::string(reason) == "stranded") return Drop(ai, fields, old);

    bool main = bot == f.main;
    bool melee = !main && (PhysicalTank(bot) || (!ai->IsRanged(bot) && !IsHealer(bot)));
    bool ranged = !main && !melee;
    float reach = std::max(2.f, f.boss->GetCombatReach() + bot->GetCombatReach() - 1.5f);
    auto band = CastingBand(ai, f);
    auto others = Others(ai, f);
    std::vector<MP::Point> rangedOthers;
    for (size_t i = 0, j = 0; i < f.members.size(); ++i)
    {
        Player* p = f.members[i]; if (p == bot) continue;
        if (IsHealer(p) || (ai->IsRanged(p) && !PhysicalTank(p))) rangedOthers.push_back(others[j]);
        ++j;
    }
    // Bosses stand a combat reach in front of their tank: keep him out of fire too.
    std::vector<MP::Field> bossFields = f.state.fields;
    for (auto& h : bossFields) h.radius += 2.f;
    MP::Point toCenter = MP::Normal(MP::CENTER - At(f.boss));
    if (MP::Length(toCenter) < .5f) toCenter = {1, 0};
    // 22 Nov: a cover healer keeps its cube's clicker spot in heal reach too.
    int const cover = !duty && ranged ? CoverCube(f, bot) : -1;
    MP::Point const coverSpot = cover >= 0 ? MP::CubeSpot(At(f.cubes[cover])) : MP::Point{0, 0};
    struct Candidate { MP::Point p; float score; };
    std::vector<Candidate> candidates;
    auto add = [&](MP::Point p, bool station = false)
    {
        float z;
        if (!MP::Safe(fields, p) || !(station ? MP::NavigationRoom(p) : MP::CombatRoom(p)) || !Floor(bot, p, z)) return;
        if (!urgent && !station && !f.boss->IsWithinLOS(p.x, p.y, z + 1.5f)) return;
        // Cube spots ignore melee/healer preferences (17 Oct, 12:25: a rogue
        // owned the cube in front of the boss and had no spot for 8 s).
        if (!urgent && !station && melee && !MP::Behind(At(f.boss), f.boss->GetOrientation(), p)) return;
        float score = MP::Length(p - here);
        if (main && !urgent && f.boss->GetVictim() == bot)
        {
            MP::Point bossAt = p - MP::Normal(p - At(f.boss)) * reach;
            score = MP::Length(p - here) * .25f + MP::Length(bossAt - MP::CENTER) * 6.f + (MP::Safe(bossFields, bossAt) ? 0.f : 80.f);
        }
        else if (ranged) score += MP::CrowdPenalty(p, rangedOthers, MP::Spacing(f.collapse));
        else score += MP::CrowdPenalty(p, others, 2.5f);
        // Healers: the main tank in reach and sight (17 Oct).
        if (ranged && !station && IsHealer(bot) && f.main && f.main != bot)
        {
            if (!f.main->IsWithinLOS(p.x, p.y, z + 1.5f)) return;
            score += 20.f * std::max(0.f, MP::Length(p - At(f.main)) - (MP::HEAL_KEEP - 2.f));
        }
        if (cover >= 0 && !station) score += MP::CoverPenalty(p, coverSpot);
        candidates.push_back({p, score});
    };
    if (duty)
    {
        // Anywhere within reach of the cube (17 Oct: 13 fixed spots 2.5 yd out
        // were all inside one Blaze margin and cube 2 had no clicker for 8 s).
        MP::Point cube = At(f.cubes[f.cube]);
        add(MP::CubeSpot(cube), true);
        for (float r : {2.5f, 3.5f, MP::CUBE_REACH})
            for (int i = 0; i < 16; ++i) { float a = i * MP::PI / 8; add(cube + MP::Point{std::cos(a), std::sin(a)} * r, true); }
        if (candidates.empty())
        {
            // Every spot in reach burns: wait just outside the fire, as close as
            // possible; once the Nova is CUBE_FIRE_OK_MS away PlanFields drops
            // the fire and the clicker steps in (16 Oct cube 2: 8 s no route).
            for (float r : {5.5f, 7.f, 9.f})
                for (int i = 0; i < 16; ++i) { float a = i * MP::PI / 8; add(cube + MP::Point{std::cos(a), std::sin(a)} * r, true); }
            GroupBotTrace::LogCcGate(ai, "mag_cube", "result=station_in_fire;cube=" + std::to_string(f.cube) +
                ";waiting=" + std::to_string(candidates.size()) + ";burn=" + std::to_string(int(MP::Burn(f.state.fields, MP::CubeSpot(cube)))));
        }
    }
    else if (main && f.boss->GetVictim() != bot)
    {
        // Not holding aggro: go to the boss first, recentering comes later.
        for (float r : {reach * .65f, reach * .85f}) for (int i = 0; i < 32; ++i)
        { float a = i * MP::PI / 16; add(At(f.boss) + MP::Point{std::cos(a), std::sin(a)} * r); }
    }
    else if (main)
    {
        for (float r : {reach, reach * .65f}) for (int i = 0; i < 32; ++i)
        { float a = i * MP::PI / 16; add(MP::CENTER + MP::Point{std::cos(a), std::sin(a)} * r); }
        for (int i = 0; i < 32; ++i) { float a = i * MP::PI / 16; add(At(f.boss) + MP::Point{std::cos(a), std::sin(a)} * reach * .8f); }
    }
    else
        for (float r : ranged ? std::vector<float>{band.preferred, band.low + 1, band.high - 1} : std::vector<float>{reach * .65f, reach * .85f, reach})
            for (int i = 0; i < 48; ++i) { float a = i * MP::PI / 24; add(At(f.boss) + MP::Point{std::cos(a), std::sin(a)} * r); }
    if (urgent)
        for (float r : {4.f, 8.f, 12.f, 16.f}) for (int i = 0; i < 32; ++i)
        { float a = i * MP::PI / 16; add(here + MP::Point{std::cos(a), std::sin(a)} * r); }
    std::sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b) { return a.score < b.score; });
    size_t considered = std::min(size_t(12), candidates.size());
    for (size_t c = 0; c < considered; ++c)
    {
        auto goal = candidates[c].p;
        if (MP::Length(goal - here) < .8f) continue;
        Movement::PointsArray points;
        if (!BuildRoute(bot, fields, here, goal, points)) continue;
        ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
        Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false); if (!init.Launch()) continue;
        old.valid = true; old.stage = 1; old.launched = now; old.goal = {points.back().x, points.back().y}; old.failures = 0;
        old.path.clear(); for (auto const& p : points) old.path.push_back({p.x, p.y}); value->Set(old);
        GroupBotTrace::LogCcGate(ai, "mag_move", "reason=" + std::string(reason) + ";result=validated_move;stage=1;x=" +
            std::to_string(old.goal.x) + ";y=" + std::to_string(old.goal.y));
        return true;
    }
    // Never stand still in fire/Debris or away from a cube while Blast Nova is coming.
    if (urgent || duty || old.failures >= 3)
    {
        std::vector<MP::Point> goals;
        if (urgent)
        {
            float needed = 0;
            for (auto const& h : fields) needed = std::max(needed, h.radius - MP::Length(here - h.at));
            MP::Point out = MP::EscapeDirection(fields, here);
            float base = std::atan2(out.y, out.x);
            for (int i = 0; i < 16; ++i)
            {
                float a = base + (i % 2 ? 1 : -1) * float((i + 1) / 2) * MP::PI / 8;
                for (float extra : {2.f, 5.f}) goals.push_back(here + MP::Point{std::cos(a), std::sin(a)} * (needed + extra));
            }
        }
        for (size_t c = 0; c < considered; ++c) goals.push_back(candidates[c].p);
        for (auto goal : goals)
        {
            float z;
            // A clicker leaves the way around walls to the native path.
            if (MP::Length(goal - here) < .8f || !MP::Safe(fields, goal) || !MP::Segment(fields, here, goal, .75f) ||
                !Floor(bot, goal, z) || (!duty && !bot->IsWithinLOS(goal.x, goal.y, z + 1.5f))) continue;
            ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(), goal.x, goal.y, z, FORCED_MOVEMENT_RUN, true);
            old.valid = true; old.stage = 2; old.launched = now; old.goal = goal; old.failures = 0; old.path = {here, goal}; value->Set(old);
            GroupBotTrace::LogCcGate(ai, "mag_move", "reason=" + std::string(reason) + ";result=native_fallback;stage=2;x=" +
                std::to_string(goal.x) + ";y=" + std::to_string(goal.y) + ";urgent=" + std::to_string(urgent));
            return true;
        }
    }
    ++old.failures; value->Set(old);
    if (old.failures == 1 || old.failures % 4 == 0)
        GroupBotTrace::LogCcGate(ai, "mag_move", "reason=" + std::string(reason) + ";result=no_route;failures=" +
            std::to_string(old.failures) + ";urgent=" + std::to_string(urgent) + ";candidates=" + std::to_string(candidates.size()));
    return false;
}

bool Magtheridon::MagNeedsCoordinate(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.released || MagClicking(bot) || IsHealer(bot)) return false;
    Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
    if (!target || !target->IsAlive()) return true;            // pick up the boss
    if (target != f.boss) return false;
    bool allowed = !DamageReason(ai, f, f.boss);
    if (!allowed) return bot->GetVictim() == f.boss;           // stop a swing that breaks the budget
    return bot->GetVictim() != f.boss && bot->CanReachWithMeleeAttack(f.boss) && !ai->IsRanged(bot);
}
bool Magtheridon::MagCoordinate(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.released) return false;
    auto current = ai->GetAiObjectContext()->GetValue<Unit*>("current target");
    if (!current->Get() || !current->Get()->IsAlive()) current->Set(f.boss);
    if (current->Get() != f.boss) return false;
    bot->SetSelectionGuid(f.boss->GetObjectGuid());
    if (char const* why = DamageReason(ai, f, f.boss))
    {
        bot->AttackStop();
        Gate(ai, "mag_attack", why, f.boss, "own=" + std::to_string(f.boss->getThreatManager().getThreat(bot)) + ";main_threat=" +
            std::to_string(f.main ? f.boss->getThreatManager().getThreat(f.main) : 0));
        return true;
    }
    if (!ai->IsRanged(bot) && bot->CanReachWithMeleeAttack(f.boss) && bot->Attack(f.boss, true)) { ai->OnCombatStarted(); return true; }
    return false;
}

bool Magtheridon::MagOwnsMovement(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.active) return false;
    if (MagClicking(bot)) return true;
    if (!f.released)
    {
        // Channeler phase (17 Oct): a zone escape and a station walk own the
        // bot; so does a spot move until it arrives.
        if (!f.channeling) return false;
        char const* why = ChannelerReason(ai, f);
        if (why && (std::string(why) == "zone" || std::string(why) == "station" || std::string(why) == "prestage")) return true;
        auto plan = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement")->Get();
        return plan.valid && bot->IsMoving() && WorldTimer::getMSTimeDiff(plan.launched, WorldTimer::getMSTime()) < 10000;
    }
    return Danger(ai, f) || OnDuty(f) || IsHealer(bot) || Targeting(ai, f);
}
bool Magtheridon::MagAllowsMovement(PlayerbotAI* ai, std::string const& name)
{
    if (!MagOwnsMovement(ai)) return true;
    if (MagClicking(ai->GetBot())) return false;           // any movement breaks Shadow Grasp
    return name == "magtheridon position" || name == "magtheridon coordinate" || name == "magtheridon cube" || name == "melee" ||
        name == "magtheridon channeler position";
}
bool Magtheridon::MagAllowsDestination(PlayerbotAI* ai, float x, float y)
{
    auto f = GetMagEncounter(ai); if (!f.active) return true;
    MP::Point goal{x, y}, here = At(ai->GetBot());
    if (f.channeling)
    {
        Player* bot = ai->GetBot();
        if (BusyTank(ai, f, bot))
        {
            // A station tank holds its station; its channelers come to it.
            uint8 station = StationOf(ai, f, bot);
            return station == MP::STATION_NONE || PickupNeeded(ai, f, bot) ||
                MP::Length(goal - MP::STATIONS[station]) <= MP::STATION_LEASH;
        }
        // The pre-staged main tank stays by the boss (12:25: he chased
        // abyssals into the corridor and was 52 yd away at release).
        if (Prestaging(ai, f) && MP::Length(goal - At(f.boss)) > PrestageRange(f)) return false;
        // Everyone else keeps out of off-group channeler zones (abyssal
        // control may still walk in: an uncontrolled abyssal costs more).
        return MP::Safe(Zones(ai, f), goal) || MagInfernalTarget(ai);
    }
    if (f.state.fields.empty()) return true;
    return MP::Safe(f.state.fields, goal) && MP::Segment(f.state.fields, here, goal, .75f);
}
bool Magtheridon::MagAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    auto f = GetMagEncounter(ai); if (!f.active) return true;
    char const* why = DamageReason(ai, f, target);
    if (!why) why = ControlReason(ai, f, target, nullptr);
    if (why) Gate(ai, "mag_attack", why, target);
    return !why;
}
bool Magtheridon::MagAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    auto f = GetMagEncounter(ai); if (!f.active || !spell) return true;
    Player* bot = ai->GetBot();
    char const* denied = nullptr;
    if (MagClicking(bot)) denied = "cube_channel";                 // casting ends Shadow Grasp
    else if (f.released)
    {
        bool positive = IsPositiveSpell(spell, bot, target);
        if (!positive && target == bot && (IsAutoRepeatRangedSpell(spell) || IsNextMeleeSwingSpell(spell))) target = f.boss;
        bool cast = GetSpellCastTime(spell, bot) > 0 || IsChanneledSpell(spell);
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (spell->Effect[i] == SPELL_EFFECT_CHARGE || spell->Effect[i] == SPELL_EFFECT_LEAP ||
                spell->Effect[i] == SPELL_EFFECT_TELEPORT_UNITS) denied = "encounter_mobility";
            if (target == f.boss && bot != f.main &&
                (spell->Effect[i] == SPELL_EFFECT_ATTACK_ME || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT)) denied = "taunt_by_non_main";
        }
        // 17 Oct (12:25): heal threat pulled him onto two healers right after
        // release; heals wait for the main tank's opening (below 50% excepted).
        if (positive && IsHealer(bot) && target && target != f.boss && f.main && f.main->IsAlive())
        {
            bool heal = false;
            for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
                heal = heal || spell->Effect[i] == SPELL_EFFECT_HEAL || spell->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_HEAL;
            uint32 since = WorldTimer::getMSTimeDiff(f.state.threatReset ? f.state.threatReset : f.state.released, WorldTimer::getMSTime());
            if (heal && MP::OpeningHealHold(since, f.boss->getThreatManager().getThreat(f.main), target->GetHealthPercent()))
                denied = "opening_heal_hold";
        }
        if (cast && (bot->IsMoving() || Danger(ai, f))) denied = "movement_or_hazard";
        if (cast && f.novaCasting && f.cube >= 0 && !bot->HasAura(SPELL_MIND_EXHAUSTION)) denied = "cube_duty";
        if (!denied && !positive)
        {
            bool area = target == bot && IsAreaOfEffectSpell(spell) && bot->CanReachWithMeleeAttack(f.boss);
            denied = DamageReason(ai, f, area ? f.boss : target);
        }
    }
    // 27 Oct (12:27): Consecration, Righteous Defense, Swipe and Challenging
    // Roar in the opening pile kept pulling the other tanks' channelers.
    if (!denied && f.channeling && PhysicalTank(bot) && ThreatSplash(spell) && ForeignChannelerNear(ai, f, target))
        denied = "splash_near_foreign_channeler";
    // Channeler phase and abyssal control (curse override, CC protection).
    if (!denied && !IsPositiveSpell(spell, bot, target)) denied = ControlReason(ai, f, target, spell);
    if (denied) Gate(ai, "mag_spell", denied, target, "spell=" + std::to_string(spell->Id));
    return !denied;
}
int Magtheridon::MagHealPriority(PlayerbotAI* ai, Unit const* target)
{
    auto f = GetMagEncounter(ai); if (!f.released || !target) return 0;
    bool clicking = target->IsPlayer() && MagClicking((Player*)target);
    return MP::HealPriority(target->GetHealthPercent(), target == f.main, clicking, f.boss->GetHealthPercent() < 34.f, f.tankDanger);
}

bool Magtheridon::MagOwnsChanneler(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.channeling || !bot->IsAlive()) return false;
    for (auto const& t : f.state.channelers)
        if (t.tank == bot->GetObjectGuid())
            if (Unit* u = ai->GetUnit(t.guid)) if (u->IsAlive()) return true;
    return false;
}

Unit* Magtheridon::MagKillTarget(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.channeling || !f.state.killTarget || !bot->IsAlive() || PhysicalTank(bot)) return nullptr;
    Unit* u = ai->GetUnit(f.state.killTarget);
    return u && u->IsInWorld() && u->IsAlive() ? u : nullptr;
}

Unit* Magtheridon::MagChannelerTankTarget(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.channeling || !bot->IsAlive() || !PhysicalTank(bot)) return nullptr;
    std::vector<MP::HeldChanneler> held;
    for (auto const& t : f.state.channelers)
    {
        if (t.tank != bot->GetObjectGuid()) continue;
        Unit* u = ai->GetUnit(t.guid);
        if (!u || !u->IsInWorld() || !u->IsAlive()) continue;
        MP::HeldChanneler h; h.id = t.guid.GetRawValue();
        Unit* victim = u->GetVictim();
        Player* holder = victim ? victim->GetBeneficiaryPlayer() : nullptr;
        h.mine = victim == bot;
        h.onTank = holder && holder != bot && PlayerbotAI::IsTank(holder);
        h.onHealer = holder && holder != bot && IsHealer(holder);
        h.distance = bot->GetDistance(u);
        ThreatManager& threat = u->getThreatManager();
        h.own = threat.getThreat(bot);
        for (Player* p : f.members) if (p != bot) h.other = std::max(h.other, threat.getThreat(p));
        held.push_back(h);
    }
    if (held.empty()) return nullptr;
    auto value = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement"); auto m = value->Get();
    uint32 now = WorldTimer::getMSTime();
    uint32 since = m.tankTarget ? WorldTimer::getMSTimeDiff(m.tankSwitched, now) : std::numeric_limits<uint32>::max();
    uint64 pick = MP::PickTankTarget(held, m.tankTarget, since);
    if (pick != m.tankTarget)
    {
        auto it = std::find_if(held.begin(), held.end(), [&](MP::HeldChanneler const& h) { return h.id == pick; });
        std::ostringstream out; out << std::fixed << std::setprecision(0);
        out << "result=target;channeler=" << ObjectGuid(pick).GetCounter() << ";previous=" << ObjectGuid(m.tankTarget).GetCounter()
            << ";held=" << held.size() << ";reason=" << (it == held.end() ? "none" : !it->mine ? (it->onHealer ? "pickup_healer" :
            it->onTank ? "pickup_from_tank" : "pickup") : "thinnest_lead") << ";own=" << (it == held.end() ? 0 : it->own)
            << ";other=" << (it == held.end() ? 0 : it->other);
        GroupBotTrace::LogCcGate(ai, "mag_tank", out.str());
        m.tankTarget = pick; m.tankSwitched = now; value->Set(m);
    }
    return ai->GetUnit(ObjectGuid(pick));
}

// 27 Oct (12:27 pull): every channeler ran to the raid at the entrance, past
// Ikpi and Jedut at their pre-pull spots (17-32 yd away). Growl is melee range
// (range index 2), so both bears chased them into the pile instead of turning
// them. A ranged threat spell turns a channeler before it reaches the raid.
std::string Magtheridon::MagChannelerPickupSpell(PlayerbotAI* ai, Unit* pick)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.channeling || !pick || !pick->IsAlive() || !PhysicalTank(bot) || !CanAct(bot)) return "";
    Unit* victim = pick->GetVictim();
    if (!victim || victim == bot || victim->GetBeneficiaryPlayer() == bot) return "";
    float const distance = bot->GetDistance(pick);
    if (bot->CanReachWithMeleeAttack(pick) || distance > MP::PICKUP_RANGE || !bot->IsWithinLOSInMap(pick)) return "";
    std::vector<char const*> spells;
    switch (bot->getClass())
    {
        // Feral Charge (8-25 yd) also roots it for 4 s where it stands.
        case CLASS_DRUID:   spells = {"faerie fire (feral)", "feral charge"}; break;
        case CLASS_PALADIN: spells = {"avenger's shield", "judgement"}; break;
        case CLASS_WARRIOR: spells = {"throw", "shoot"}; break;
        default: return "";
    }
    for (char const* name : spells)
        if (KnownSpell(ai, name) && ai->CanCastSpell(name, pick, 0, nullptr, false, false, false)) return name;
    return "";
}

Unit* Magtheridon::MagCurseTarget(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.channeling || !IsWarlockBot(bot) || !bot->IsAlive() || !CanAct(bot) || !KnownSpell(ai, "curse of tongues")) return nullptr;
    uint32 now = WorldTimer::getMSTime();
    // Warlocks with a Banish/Fear due serve the abyssal first and are left
    // out, so the curse goes to a warlock that can cast it now.
    std::vector<MP::CurseCaster> casters;
    for (Player* p : f.members)
        if (IsWarlockBot(p) && CanAct(p) && KnownSpell(p->GetPlayerbotAI(), "curse of tongues") &&
            !InfernalDuty(p->GetPlayerbotAI(), f, nullptr, nullptr))
            casters.push_back({p->GetObjectGuid().GetRawValue(), At(p)});
    std::vector<MP::CurseSlot> slots;
    for (auto const& t : f.state.channelers)
    {
        Unit* u = ai->GetUnit(t.guid);
        if (!u || !u->IsInWorld() || !u->IsAlive()) continue;
        if (ZoneActive(ai, f, t, u)) continue;       // parked off-group: its curse would cost a walk into its Volley
        MP::CurseSlot s; s.id = t.guid.GetRawValue(); s.at = At(u);
        s.covered = Remaining(u, IsCurseOfTongues) > int32(MP::COT_REFRESH_MS);
        s.claim = t.curseClaim && int32(t.curseClaimUntil - now) > 0 ? t.curseClaim : 0;
        slots.push_back(s);
    }
    for (auto const& pair : MP::AssignCurses(casters, slots))
        if (pair.first == bot->GetObjectGuid().GetRawValue()) return ai->GetUnit(ObjectGuid(pair.second));
    return nullptr;
}

void Magtheridon::MagClaimCurse(PlayerbotAI* ai, Unit* target)
{
    auto f = GetMagEncounter(ai);
    if (!f.active || !target) return;
    MagState state = f.state;
    for (auto& t : state.channelers)
        if (t.guid == target->GetObjectGuid())
        {
            t.curseClaim = ai->GetBot()->GetObjectGuid().GetRawValue();
            t.curseClaimUntil = WorldTimer::getMSTime() + MP::COT_CLAIM_MS;
            Share(ai, state);
            GroupBotTrace::LogCcGate(ai, "mag_cot", "result=claim;channeler=" + Short(t.guid) + ";cot_ms=" +
                std::to_string(Remaining(target, IsCurseOfTongues)));
            return;
        }
}

Unit* Magtheridon::MagInfernalTarget(PlayerbotAI* ai, std::string* spell, bool* urgent)
{
    return InfernalDuty(ai, GetMagEncounter(ai), spell, urgent);
}

void Magtheridon::MagInfernalResult(PlayerbotAI* ai, Unit* target, bool cast)
{
    auto f = GetMagEncounter(ai);
    if (!f.active || !target) return;
    MagState state = f.state;
    InfernalTrack* t = InfernalOf(state, target->GetObjectGuid());
    if (!t || t->owner != ai->GetBot()->GetObjectGuid()) return;
    if (cast) { t->attempted = WorldTimer::getMSTime(); t->failures = 0; }
    else ++t->failures;
    Share(ai, state);
    GroupBotTrace::LogCcGate(ai, "mag_infernal", "event=" + std::string(cast ? "cast" : "cast_failed") + ";abyssal=" + Short(t->guid) +
        ";spell=" + (t->spell == MP::ABYSSAL_BANISH ? "banish" : "fear") + ";banish_ms=" + std::to_string(Remaining(target, IsBanish)) +
        ";fear_ms=" + std::to_string(Remaining(target, IsFear)) + ";failures=" + std::to_string(t->failures));
}

bool Magtheridon::MagChannelerRelevant(PlayerbotAI* ai, Unit* channeler)
{
    if (!channeler || channeler->GetEntry() != NPC_CHANNELER) return true;
    auto f = GetMagEncounter(ai);
    if (!f.channeling) return true;
    for (auto const& t : f.state.channelers)
        if (t.guid == channeler->GetObjectGuid()) return !ZoneActive(ai, f, t, channeler);
    return true;
}

bool Magtheridon::MagHealReachable(PlayerbotAI* ai, Unit* target)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.channeling || !target || target == bot || !ZoneBound(ai, f)) return true;
    if (MP::Length(At(bot) - At(target)) <= MP::HEAL_REACH + 2.f || MP::Safe(Zones(ai, f), At(target))) return true;
    // Out of reach and inside a zone: only the healer covering that off-tank goes.
    return CoveredOffTank(ai, f) == target;
}

bool Magtheridon::MagChannelerUrgent(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai);
    char const* why = ChannelerReason(ai, f);
    return why && std::string(why) == "zone";
}

bool Magtheridon::MagNeedsChannelerPosition(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.channeling) return false;
    // A station walk stops while another tank's channeler is on this tank
    // (for at most FOREIGN_WAIT_MS).
    if (BusyTank(ai, f, bot) && ForeignWait(ai, f, bot))
    {
        auto value = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement"); auto plan = value->Get();
        if (plan.valid && bot->IsMoving())
        {
            bot->GetMotionMaster()->Clear(); bot->StopMoving(); plan.valid = false; value->Set(plan);
            GroupBotTrace::LogCcGate(ai, "mag_station", "result=stopped_foreign_aggro");
        }
        return false;
    }
    // 27 Oct (12:27): Ikpi set off for S while Bemvaen held both his channelers
    // and walked 31 yd away from them. PickupNeeded only blocked a new walk;
    // a running walk now stops so the owner picks its channeler up first.
    if (BusyTank(ai, f, bot) && PickupNeeded(ai, f, bot))
    {
        auto value = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement"); auto plan = value->Get();
        if (plan.valid && bot->IsMoving())
        {
            bot->GetMotionMaster()->Clear(); bot->StopMoving(); plan.valid = false; value->Set(plan);
            GroupBotTrace::LogCcGate(ai, "mag_station", "result=stopped_pickup");
        }
        return false;
    }
    char const* why = ChannelerReason(ai, f);
    if (!why || !ai->CanMove()) return false;
    std::string const reason(why);
    bool const urgent = reason == "zone" || reason == "station";
    if (!urgent)
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* cast = bot->GetCurrentSpell(type))
                if (GetSpellCastTime(cast->m_spellInfo, bot) > 0 || IsChanneledSpell(cast->m_spellInfo)) return false;
    auto plan = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement")->Get();
    uint32 now = WorldTimer::getMSTime();
    // Keep a running move to a still-legal goal instead of re-planning it.
    if (plan.valid && bot->IsMoving() && WorldTimer::getMSTimeDiff(plan.launched, now) < 10000 &&
        (BusyTank(ai, f, bot) || MP::Safe(Zones(ai, f), plan.goal))) return false;
    return !plan.attempted || WorldTimer::getMSTimeDiff(plan.attempted, now) >= (urgent ? 250u : 700u);
}

bool Magtheridon::MagChannelerPosition(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.channeling || Controlled(bot) || !ai->CanMove()) return false;
    auto value = ai->GetAiObjectContext()->GetValue<MagMove>("magtheridon movement"); auto plan = value->Get();
    uint32 now = WorldTimer::getMSTime(); MP::Point here = At(bot);
    char const* why = ChannelerReason(ai, f);
    if (!why) { if (plan.valid) { plan.valid = false; value->Set(plan); } return false; }
    std::string const reason(why);
    bool const tank = BusyTank(ai, f, bot);
    std::vector<MP::Field> const zones = tank ? std::vector<MP::Field>() : Zones(ai, f);
    bool const urgent = reason == "zone";
    if (plan.attempted && WorldTimer::getMSTimeDiff(plan.attempted, now) < (urgent ? 250u : 700u)) return false;
    plan.attempted = now; plan.valid = false; value->Set(plan);
    char const* gate = tank ? "mag_station" : urgent ? "mag_zone" : "mag_spot";
    auto spots = ChannelerSpots(ai, f, reason, zones);
    size_t const considered = std::min(size_t(12), spots.size());
    for (size_t c = 0; c < considered; ++c)
    {
        MP::Point goal = spots[c].p;
        if (MP::Length(goal - here) < .8f) continue;
        Movement::PointsArray points;
        if (!BuildRoute(bot, zones, here, goal, points, true)) continue;
        ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
        Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false); if (!init.Launch()) continue;
        plan.valid = true; plan.stage = 1; plan.launched = now; plan.goal = {points.back().x, points.back().y}; plan.failures = urgent ? plan.failures : 0;
        plan.path.clear(); for (auto const& p : points) plan.path.push_back({p.x, p.y}); value->Set(plan);
        GroupBotTrace::LogCcGate(ai, gate, "reason=" + reason + ";result=validated_move;x=" + std::to_string(plan.goal.x) +
            ";y=" + std::to_string(plan.goal.y) + ";zones=" + std::to_string(zones.size()));
        return true;
    }
    // Never stand in a zone or away from the station: native MovePoint fallback.
    // After ZONE_CROSS_FAILURES the move may cross a zone and leaves the
    // way around walls to the native path (12:25: healers trapped in the
    // corridor behind K's zone, 70 yd from the kill tank for 30 s).
    bool const cross = !urgent && !tank && plan.failures >= MP::ZONE_CROSS_FAILURES;
    if (urgent || tank || plan.failures >= 3)
        for (size_t c = 0; c < considered; ++c)
        {
            MP::Point goal = spots[c].p; float z;
            if (MP::Length(goal - here) < .8f || (!cross && !MP::Segment(zones, here, goal, .75f)) || !Floor(bot, goal, z, true) ||
                (!cross && !bot->IsWithinLOS(goal.x, goal.y, z + 1.5f))) continue;
            ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(), goal.x, goal.y, z, FORCED_MOVEMENT_RUN, true);
            plan.valid = true; plan.stage = 2; plan.launched = now; plan.goal = goal; plan.failures = urgent ? plan.failures : 0; plan.path = {here, goal}; value->Set(plan);
            GroupBotTrace::LogCcGate(ai, gate, "reason=" + reason + ";result=" + (cross ? "zone_crossing" : "native_fallback") +
                ";x=" + std::to_string(goal.x) + ";y=" + std::to_string(goal.y) + ";zones=" + std::to_string(zones.size()));
            return true;
        }
    ++plan.failures; value->Set(plan);
    if (plan.failures == 1 || plan.failures % 4 == 0)
        GroupBotTrace::LogCcGate(ai, gate, "reason=" + reason + ";result=no_route;failures=" + std::to_string(plan.failures) +
            ";spots=" + std::to_string(spots.size()) + ";zones=" + std::to_string(zones.size()));
    return false;
}

Unit* Magtheridon::MagMainTank(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai);
    return f.released && f.main && f.main->IsAlive() ? f.main : nullptr;
}

// Main-tank top-off (17 Oct, 10:41 pull): the paladin main tank sat at 34% for
// 9 s and went into Blast Nova at 9% while the raid was healthy. Urgent below
// 60% (fast heal); before Quake/Nova (or during Quake) up to 95% with at most
// two healers on him at once (big heal). "" when this healer is not needed.
std::string Magtheridon::MagTankHealSpell(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.released || !IsHealer(bot) || !bot->IsAlive() || Controlled(bot) || MagClicking(bot)) return "";
    Player* tank = f.main;
    if (!tank || tank == bot || !tank->IsAlive() || bot->IsNonMeleeSpellCasted(false)) return "";
    if (MP::Length(At(bot) - At(tank)) > 38.f || !bot->IsWithinLOSInMap(tank)) return "";
    int busy = 0;
    for (Player* p : f.members)
        if (p != bot && IsHealer(p))
            if (Spell* cast = p->GetCurrentSpell(CURRENT_GENERIC_SPELL))
                if (cast->m_targets.getUnitTarget() == tank && IsPositiveSpell(cast->m_spellInfo, p, tank)) ++busy;
    float const hp = tank->GetHealthPercent();
    if (!MP::TankHealNeeded(hp, f.tankDanger, busy)) return "";
    bool const urgent = hp < MP::TANK_URGENT_HP;
    std::vector<char const*> spells;
    switch (bot->getClass())
    {
        case CLASS_PRIEST:  spells = urgent ? std::vector<char const*>{"flash heal", "greater heal", "heal"} : std::vector<char const*>{"greater heal", "heal", "flash heal"}; break;
        case CLASS_PALADIN: spells = urgent ? std::vector<char const*>{"flash of light", "holy light"} : std::vector<char const*>{"holy light", "flash of light"}; break;
        case CLASS_DRUID:   spells = urgent ? std::vector<char const*>{"regrowth", "healing touch"} : std::vector<char const*>{"healing touch", "regrowth"}; break;
        case CLASS_SHAMAN:  spells = urgent ? std::vector<char const*>{"lesser healing wave", "healing wave"} : std::vector<char const*>{"healing wave", "lesser healing wave"}; break;
        default: return "";
    }
    for (char const* name : spells)
        if (KnownSpell(ai, name) && ai->CanCastSpell(name, tank, 0, nullptr, false, false, false)) return name;
    return "";
}

// 27 Oct (20:13 pull): clickers died to Shadow Grasp (800/s, 10 s) while the
// healers in range topped the main tank. Each cube owner is topped up during
// the Nova window and each channeling clicker gets its own nearest healer
// (MagtheridonPolicy::ClickerHealTarget).
Unit* Magtheridon::MagCubeHealTarget(PlayerbotAI* ai)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.released || !IsHealer(bot) || !IsBot(bot) || !bot->IsAlive() || Controlled(bot) || MagClicking(bot)) return nullptr;
    // The healer's own life and an uncaged main tank in danger come first.
    if (bot->GetHealthPercent() < 35.f) return nullptr;
    if (f.main && f.main->IsAlive() && f.main->GetHealthPercent() < 40.f && !f.boss->HasAura(SPELL_SHADOW_CAGE)) return nullptr;
    std::vector<MP::ClickerSlot> clickers;
    std::vector<MP::HealerSlot> healers;
    for (Player* p : f.members)
    {
        bool const clicking = MagClicking(p);
        bool owner = false;
        if (f.novaWindow && !p->HasAura(SPELL_MIND_EXHAUSTION))
            for (auto const& guid : f.state.owners) if (guid == p->GetObjectGuid()) owner = true;
        if (clicking || owner) clickers.push_back({p->GetObjectGuid().GetRawValue(), At(p), p->GetHealthPercent(), clicking});
        else if (IsHealer(p) && IsBot(p) && !Controlled(p)) healers.push_back({p->GetObjectGuid().GetRawValue(), At(p)});
    }
    if (clickers.empty()) return nullptr;
    // 22 Nov: each owner's cover healer comes first (CubeCover).
    std::vector<std::pair<uint64_t,uint64_t>> cover;
    for (auto const& pair : CubeCover(f))
        if (ObjectGuid const owner = f.state.owners[pair.second - 1]) cover.push_back({pair.first, owner.GetRawValue()});
    uint64 const pick = MP::ClickerHealTarget(bot->GetObjectGuid().GetRawValue(), healers, clickers, cover);
    Player* target = pick ? Find(f.members, ObjectGuid(pick)) : nullptr;
    return target && target->IsAlive() && bot->IsWithinLOSInMap(target) ? target : nullptr;
}

std::string Magtheridon::MagCubeHealSpell(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai->GetBot();
    if (!target || bot->IsNonMeleeSpellCasted(false)) return "";
    bool const clicking = target->IsPlayer() && MagClicking((Player*)target);
    bool const low = target->GetHealthPercent() < 50.f;
    // Shields and HoTs land without a cast time; while the clicker drains the
    // faster heal comes first, before the channel the big heal is cheaper.
    std::vector<char const*> spells;
    switch (bot->getClass())
    {
        case CLASS_PRIEST:
            if (!target->HasAura(6788) && !ai->HasAura("power word: shield", target)) spells.push_back("power word: shield");
            if (clicking && !ai->HasMyAura("renew", target)) spells.push_back("renew");
            for (char const* s : clicking ? std::vector<char const*>{"flash heal", "greater heal", "heal"} : std::vector<char const*>{"greater heal", "heal", "flash heal"})
                spells.push_back(s);
            break;
        case CLASS_PALADIN:
            // Flash of Light (1.5 s) heals less than the 1,200 a clicker loses meanwhile.
            if (low) spells.push_back("holy shock");
            for (char const* s : {"holy light", "flash of light"}) spells.push_back(s);
            break;
        case CLASS_DRUID:
            if (low && (ai->HasMyAura("rejuvenation", target) || ai->HasMyAura("regrowth", target))) spells.push_back("swiftmend");
            if (!ai->HasMyAura("rejuvenation", target)) spells.push_back("rejuvenation");
            for (char const* s : {"regrowth", "healing touch"}) spells.push_back(s);
            break;
        case CLASS_SHAMAN:
            for (char const* s : clicking ? std::vector<char const*>{"lesser healing wave", "healing wave"} : std::vector<char const*>{"healing wave", "lesser healing wave"})
                spells.push_back(s);
            break;
        default: return "";
    }
    for (char const* name : spells)
        if (KnownSpell(ai, name) && ai->CanCastSpell(name, target, 0, nullptr, false, false, false)) return name;
    return "";
}

// 22 Nov (10:27 pull): three clickers channeled Shadow Grasp to death after
// the Nova was already interrupted. Called from PlayerbotAI::UpdateAI while
// the bot channels (the engine does not act during a channel).
bool Magtheridon::MagCubeRelease(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsAlive() || !MagClicking(bot)) return false;
    auto f = GetMagEncounter(ai);
    if (!f.active || !f.boss) return false;
    float const health = float(bot->GetHealth());
    if (!MP::ClickerRelease(health, f.boss->HasAura(SPELL_SHADOW_CAGE), NovaCast(f.boss))) return false;
    bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
    if (bot->HasAura(SPELL_SHADOW_GRASP)) bot->RemoveAurasDueToSpell(SPELL_SHADOW_GRASP);
    GroupBotTrace::LogCcGate(ai, "mag_cube", "result=emergency_release;cube=" + std::to_string(f.cube) +
        ";health=" + std::to_string(int(health)) + ";hp=" + std::to_string(int(bot->GetHealthPercent())));
    return true;
}

bool Magtheridon::MagTauntOwnChanneler(PlayerbotAI* ai, Unit* target)
{
    auto f = GetMagEncounter(ai); Player* bot = ai->GetBot();
    if (!f.channeling || !target || target->GetEntry() != NPC_CHANNELER || !BusyTank(ai, f, bot)) return false;
    for (auto const& t : f.state.channelers)
        if (t.guid == target->GetObjectGuid()) return t.tank == bot->GetObjectGuid();
    return false;
}
