#include "playerbot/playerbot.h"
#include "HellfireWarderDungeonHelpers.h"
#include "MagtheridonDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "Spells/SpellMgr.h"
#include "Entities/DynamicObject.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSplineInit.h"
#include <sstream>

using namespace ai;
using namespace ai::HellfireWarder;
namespace WP = ai::HellfireWarderPolicy;

namespace
{
    uint64 Raw(ObjectGuid guid) { return guid.GetRawValue(); }
    bool IsBot(Player* p) { return p && p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer(); }
    bool Controlled(Unit* u)
    {
        return u->HasAuraType(SPELL_AURA_MOD_STUN) || u->HasAuraType(SPELL_AURA_MOD_FEAR) ||
            u->HasAuraType(SPELL_AURA_MOD_CONFUSE);
    }
    bool InterruptEffect(SpellEntry const* spell)
    {
        if (spell)
            for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
                if (spell->Effect[i] == SPELL_EFFECT_INTERRUPT_CAST) return true;
        return false;
    }
    // Earth, Flame and Frost Shock share spell category 19 (6 s).
    bool ShamanShock(SpellEntry const* spell)
    {
        return spell && spell->SpellFamilyName == SPELLFAMILY_SHAMAN && spell->Category == 19;
    }
    std::vector<Player*> Members(PlayerbotAI* ai)
    {
        std::vector<Player*> out;
        Player* bot = ai->GetBot();
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* p = ref->getSource();
                if (p && p->IsInWorld() && p->IsAlive() && p->GetMap() == bot->GetMap()) out.push_back(p);
            }
        std::sort(out.begin(), out.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return out;
    }
    void Share(PlayerbotAI* ai, WarderState const& state)
    {
        if (Group* group = ai->GetBot()->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* p = ref->getSource();
                if (p && p->IsInWorld() && p->GetMap() == ai->GetBot()->GetMap() && p->GetPlayerbotAI())
                    p->GetPlayerbotAI()->GetAiObjectContext()->GetValue<WarderState>("hellfire warder state")->Set(state);
            }
    }
    // Warder Volley, Channeler Volley or Channeler Dark Mending being cast.
    Spell* VolleyCast(Unit* warder)
    {
        if (!warder) return nullptr;
        if (Spell* cast = warder->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            if ((cast->m_spellInfo->Id == SPELL_VOLLEY || cast->m_spellInfo->Id == SPELL_CHANNELER_VOLLEY ||
                 cast->m_spellInfo->Id == SPELL_DARK_MENDING) && cast->IsInterruptible())
                return cast;
        return nullptr;
    }
    WarderTrack* TrackOf(WarderState& state, uint64 guid)
    {
        for (WarderTrack& t : state.warders) if (t.guid == guid) return &t;
        return nullptr;
    }
    // Warlock interrupts are the Felhunter's: only an active, summoned pet counts.
    Pet* ActivePet(Player* p)
    {
        Pet* pet = p->GetPet();
        return pet && pet->IsInWorld() && pet->IsAlive() && pet->GetMap() == p->GetMap() ? pet : nullptr;
    }
    bool KnowsInterrupt(Player* p, uint32 id)
    {
        if (!id) return false;
        if (p->getClass() == CLASS_WARLOCK)
        {
            Pet* pet = ActivePet(p);
            return pet && pet->HasSpell(id);
        }
        return p->HasSpell(id);
    }
    // Melee interrupts only work within reach: those bots stay on their Warder.
    bool MeleeInterrupter(Player* p) { return p->getClass() == CLASS_WARRIOR || p->getClass() == CLASS_ROGUE; }
    bool Eligible(Player* p)
    {
        if (!IsBot(p) || !p->IsAlive() || PlayerbotAI::IsTank(p) || PlayerbotAI::IsHeal(p, true)) return false;
        PlayerbotAI* ai = p->GetPlayerbotAI();
        for (std::string const& name : WarderInterruptNames(p))
        {
            uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
            if (KnowsInterrupt(p, id)) return true;
        }
        return false;
    }
    // Only shaman healers own an interrupt (Earth Shock): a second tier that
    // covers a Warder when its DPS owners cannot and walks into range for it.
    bool BackupEligible(Player* p)
    {
        if (!IsBot(p) || !p->IsAlive() || p->getClass() != CLASS_SHAMAN || !PlayerbotAI::IsHeal(p, true)) return false;
        PlayerbotAI* ai = p->GetPlayerbotAI();
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "earth shock")->Get();
        return id && p->HasSpell(id);
    }
    // The Felhunter casts Spell Lock itself: its own cooldown, range and sight.
    bool PetReady(PlayerbotAI* ai, std::string const& name, Unit* target)
    {
        Player* bot = ai->GetBot();
        Pet* pet = ActivePet(bot);
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        if (!pet || !id || !pet->HasSpell(id) || !pet->IsSpellReady(id) || Controlled(pet) ||
            pet->IsNonMeleeSpellCasted(false) || pet->GetMap() != target->GetMap())
            return false;
        float range = 0;
        if (!ai->GetSpellRange(name, &range) || range <= 0) range = 30.f;
        return pet->GetDistance(target) < range - 1.f && pet->IsWithinLOSInMap(target);
    }
    bool Ready(PlayerbotAI* ai, std::string const& name, Unit* target)
    {
        if (ai->GetBot()->getClass() == CLASS_WARLOCK) return PetReady(ai, name, target);
        SpellCastResult result = SPELL_CAST_OK;
        if (ai->CanCastSpell(name, target, 0, nullptr, false, false, false, &result)) return true;
        // Inside the global cooldown or finishing a cast that the reaction
        // engine will cancel: the spell itself must still be ready and in reach.
        if (result != SPELL_FAILED_SPELL_IN_PROGRESS && result != SPELL_FAILED_NOT_READY) return false;
        Player* bot = ai->GetBot();
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        auto spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
        float range = 0;
        return spell && bot->HasSpell(id) && bot->IsSpellReady(id) && GetSpellCastTime(spell, bot) == 0 &&
            bot->IsWithinLOSInMap(target) && ai->GetSpellRange(name, &range) && bot->GetDistance(target) < range;
    }
    // Engaged Warders and Channelers (an idle channeler only channels the cage).
    std::vector<Unit*> LiveWarders(PlayerbotAI* ai)
    {
        std::vector<Unit*> out;
        Player* bot = ai->GetBot();
        for (uint32 entry : {NPC_WARDER, NPC_CHANNELER})
        {
            std::list<Unit*> units;
            MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, 120.f);
            MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(units, check);
            Cell::VisitAllObjects(bot, searcher, 120.f);
            for (Unit* u : units)
                if (u && u->IsInWorld() && u->IsAlive() && u->IsInCombat() && bot->CanAttack(u) &&
                    // 17 Oct: a channeler parked at a far station cannot heal
                    // the kill group and its Volley only reaches its tank.
                    Magtheridon::MagChannelerRelevant(ai, u))
                    out.push_back(u);
        }
        std::sort(out.begin(), out.end(), [](Unit* a, Unit* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return out;
    }
    // Channeler queue input: every bot whose interrupt can hit `caster` now,
    // with that interrupt's school lockout and cooldown.
    std::vector<WP::ReadyBot> ReadyBots(PlayerbotAI* ai, Unit* caster);
    std::string Describe(std::vector<WP::Pair> const& pairs)
    {
        std::ostringstream out;
        for (WP::Pair const& p : pairs)
            out << (out.tellp() ? "," : "") << ObjectGuid(p.owner).GetCounter() << ">" << ObjectGuid(p.warder).GetCounter();
        return out.str();
    }

    GruulPolicy::Point RainAt(WorldObject const* p) { return {p->GetPositionX(), p->GetPositionY()}; }
    WarderRainState RainState(PlayerbotAI* ai)
    {
        auto value = ai->GetAiObjectContext()->GetValue<WarderRainState>("hellfire warder rain");
        auto state = value->Get();
        Player* bot = ai->GetBot();
        if (!bot->IsInWorld() || !bot->IsAlive() || bot->GetMapId() != MAP_MAGTHERIDONS_LAIR)
        { value->Reset(); return {}; }
        uint32 now = WorldTimer::getMSTime();
        if (!state.scanned || uint32(now - state.scanned) >= 200)
        {
            state.scanned = now; state.fields.clear();
            struct RainCheck
            {
                bool operator()(DynamicObject* d) const
                {
                    if (!d || !d->IsInWorld() || !d->GetDuration() || d->GetSpellId() != SPELL_RAIN_OF_FIRE) return false;
                    // GUID identity still works after the caster dies; the field
                    // can outlive the last Warder and must remain dangerous.
                    return d->GetCasterGuid().GetEntry() == NPC_WARDER;
                }
            } check;
            DynamicObjectList objects;
            MaNGOS::DynamicObjectListSearcher<RainCheck> searcher(objects, check);
            Cell::VisitAllObjects(bot, searcher, 60.f);
            for (DynamicObject* d : objects)
                if (std::fabs(d->GetPositionZ() - bot->GetPositionZ()) < 12.f)
                    state.fields.push_back({RainAt(d), std::max(WP::RAIN_RADIUS, d->GetRadius()) + WP::RAIN_MARGIN});
        }
        if (state.moving && (!bot->IsMoving() || uint32(now - state.launched) > 6000 ||
            GruulPolicy::Length(RainAt(bot) - state.goal) < .8f || !GruulPolicy::Safe(state.fields, state.goal)))
            state.moving = false;
        // New/overlapping fire must invalidate an old route, including bends.
        if (state.moving && state.path.size() >= 2)
        {
            size_t nearest = 0;
            for (size_t i = 1; i < state.path.size(); ++i)
                if (GruulPolicy::Length(RainAt(bot) - state.path[i]) <
                    GruulPolicy::Length(RainAt(bot) - state.path[nearest])) nearest = i;
            auto previous = RainAt(bot);
            for (size_t i = std::min(nearest + 1, state.path.size() - 1); i < state.path.size(); ++i)
            {
                if (!GruulPolicy::Segment(state.fields, previous, state.path[i], .75f)) { state.moving = false; break; }
                previous = state.path[i];
            }
        }
        value->Set(state);
        return state;
    }
    bool RainFloor(Player* bot, GruulPolicy::Point goal, float& z)
    {
        z = bot->GetMap()->GetHeight(goal.x, goal.y, bot->GetPositionZ() + 4.f);
        return z > INVALID_HEIGHT && std::isfinite(z) && std::fabs(z - bot->GetPositionZ()) < 12.f;
    }
}

bool HellfireWarder::WarderRainDanger(PlayerbotAI* ai)
{
    if (ai->GetBot()->GetMapId() != MAP_MAGTHERIDONS_LAIR || !ai->GetBot()->IsAlive()) return false;
    return !GruulPolicy::Safe(RainState(ai).fields, RainAt(ai->GetBot()));
}
bool HellfireWarder::WarderRainMoving(PlayerbotAI* ai)
{
    return ai->GetBot()->GetMapId() == MAP_MAGTHERIDONS_LAIR && ai->GetBot()->IsAlive() && RainState(ai).moving;
}
bool HellfireWarder::WarderAllowsMovement(PlayerbotAI* ai, std::string const& name)
{
    return name == "hellfire warder rain escape" || (!WarderRainDanger(ai) && !WarderRainMoving(ai));
}
bool HellfireWarder::WarderAllowsDestination(PlayerbotAI* ai, float x, float y)
{
    if (ai->GetBot()->GetMapId() != MAP_MAGTHERIDONS_LAIR) return true;
    auto state = RainState(ai);
    return GruulPolicy::Safe(state.fields, {x, y}) && GruulPolicy::Segment(state.fields, RainAt(ai->GetBot()), {x, y});
}
bool HellfireWarder::WarderRainEscape(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (bot->GetMapId() != MAP_MAGTHERIDONS_LAIR || !bot->IsAlive() || !ai->CanMove()) return false;
    auto state = RainState(ai);
    if (state.moving) return true; // retain the existing spline, never restart it each tick
    auto here = RainAt(bot);
    if (GruulPolicy::Safe(state.fields, here)) return false;
    auto goals = WP::RainEscapeGoals(state.fields, here);
    auto launch = [&](GruulPolicy::Point goal, Movement::PointsArray const& points, bool fallback)
    {
        ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
        if (fallback)
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(), goal.x, goal.y, points.back().z, FORCED_MOVEMENT_RUN, true);
        else
        {
            Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false);
            if (!init.Launch()) return false;
        }
        state.moving = true; state.launched = WorldTimer::getMSTime(); state.goal = goal;
        state.path.clear(); for (auto const& p : points) state.path.push_back({p.x, p.y});
        ai->GetAiObjectContext()->GetValue<WarderRainState>("hellfire warder rain")->Set(state);
        GroupBotTrace::LogCcGate(ai, "warder_rain", "result=" + std::string(fallback ? "native_fallback" : "escape") +
            ";fields=" + std::to_string(state.fields.size()) + ";x=" + std::to_string(goal.x) + ";y=" + std::to_string(goal.y));
        return true;
    };
    for (auto goal : goals)
    {
        float z; if (!RainFloor(bot, goal, z)) continue;
        PathFinder path(bot);
        if (!path.calculate(goal.x, goal.y, z) ||
            (path.getPathType() & (PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT))) continue;
        auto points = path.getPath();
        if (points.size() < 2 || !GruulPolicy::Safe(state.fields, {points.back().x, points.back().y}) ||
            GruulPolicy::Length(GruulPolicy::Point{points.back().x, points.back().y} - goal) > 1.f) continue;
        bool safe = true; auto previous = here;
        for (size_t i = 1; i < points.size(); ++i)
        {
            GruulPolicy::Point next{points[i].x, points[i].y};
            if (!GruulPolicy::Segment(state.fields, previous, next, .75f)) { safe = false; break; }
            previous = next;
        }
        if (safe && launch(goal, points, false)) return true;
    }
    // Preserve the existing Gruul/Magtheridon native fallback for unavailable
    // complete routes. Validate the direct escape's floor, sight and circles.
    for (auto goal : goals)
    {
        float z;
        if (!RainFloor(bot, goal, z) || !bot->IsWithinLOS(goal.x, goal.y, z + 1.5f)) continue;
        Movement::PointsArray points{Movement::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()),
            Movement::Vector3(goal.x, goal.y, z)};
        if (launch(goal, points, true)) return true;
    }
    GroupBotTrace::LogCcGate(ai, "warder_rain", "result=no_route;fields=" + std::to_string(state.fields.size()));
    return false;
}

std::vector<std::string> HellfireWarder::WarderInterruptNames(Player* player)
{
    // Only spells with SPELL_EFFECT_INTERRUPT_CAST. The Warder is immune to the
    // silence mechanic, so Silence and Silencing Shot (aura only) do nothing.
    switch (player->getClass())
    {
        case CLASS_WARRIOR: return {"pummel", "shield bash"};
        case CLASS_ROGUE: return {"kick"};
        case CLASS_SHAMAN: return {"earth shock"};
        case CLASS_MAGE: return {"counterspell"};
        case CLASS_WARLOCK: return {"spell lock"};   // Felhunter pet ability
        default: return {};
    }
}

WarderEncounter HellfireWarder::GetWarderEncounter(PlayerbotAI* ai)
{
    WarderEncounter f;
    if (!ai) return f;
    Player* bot = ai->GetBot();
    if (!bot || bot->GetMapId() != MAP_MAGTHERIDONS_LAIR || !bot->IsAlive() || !bot->IsInWorld() || !bot->GetGroup())
        return f;
    auto value = ai->GetAiObjectContext()->GetValue<WarderState>("hellfire warder state");
    f.state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    if (!f.state.scanned || WorldTimer::getMSTimeDiff(f.state.scanned, now) >= 250)
    {
        // The first bot to ask refreshes and shares for the whole group.
        WarderState state = f.state;
        std::vector<Unit*> live = LiveWarders(ai);
        if (live.empty())
        {
            bool const wasActive = !state.warders.empty();
            state = WarderState();
            state.scanned = now;
            if (wasActive) GroupBotTrace::LogCcGate(ai, "warder_split", "result=ended");
        }
        else
        {
            if (!state.engaged) state.engaged = now;
            std::vector<WarderTrack> tracks;
            std::vector<uint64> warderIds;
            std::vector<Unit*> fresh;           // casters that just started an interruptible cast
            for (Unit* u : live)
            {
                uint64 const guid = Raw(u->GetObjectGuid());
                WarderTrack* old = TrackOf(state, guid);
                WarderTrack t;
                if (old) t = *old; else { t.guid = guid; t.engaged = now; }
                t.entry = u->GetEntry();
                if (Spell* cast = VolleyCast(u))
                    if (cast->GetCreationTime() != t.castCreated)
                    {
                        t.castCreated = cast->GetCreationTime(); t.lastVolley = now; t.lastSpell = cast->m_spellInfo->Id;
                        fresh.push_back(u);
                    }
                tracks.push_back(t);
                warderIds.push_back(guid);
            }
            state.warders = tracks;
            std::vector<uint64> interrupters;
            for (Player* p : Members(ai)) if (Eligible(p)) interrupters.push_back(Raw(p->GetObjectGuid()));
            uint64 const seed = (uint64(state.engaged) << 16) ^ (uint64(state.generation) * 0x9E3779B1ull) ^
                Raw(bot->GetGroup()->GetLeaderGuid());
            std::vector<uint64> healers;
            for (Player* p : Members(ai)) if (BackupEligible(p)) healers.push_back(Raw(p->GetObjectGuid()));
            std::vector<WP::Pair> pairs = WP::Assign(state.pairs, interrupters, warderIds, seed);
            std::vector<WP::Pair> backups = WP::Assign(state.backups, healers, warderIds, seed ^ 0xA5A5A5A5ull);
            auto differs = [](std::vector<WP::Pair> const& a, std::vector<WP::Pair> const& b)
            {
                if (a.size() != b.size()) return true;
                for (size_t i = 0; i < a.size(); ++i)
                    if (a[i].warder != b[i].warder || a[i].owner != b[i].owner) return true;
                return false;
            };
            bool const changed = differs(pairs, state.pairs) || differs(backups, state.backups);
            if (changed)
            {
                ++state.generation;
                size_t const channelers = size_t(std::count_if(live.begin(), live.end(),
                    [](Unit* u) { return u->GetEntry() == NPC_CHANNELER; }));
                GroupBotTrace::LogCcGate(ai, "warder_split", "generation=" + std::to_string(state.generation) +
                    ";warders=" + std::to_string(warderIds.size() - channelers) + ";channelers=" + std::to_string(channelers) +
                    ";interrupters=" + std::to_string(interrupters.size()) +
                    ";healers=" + std::to_string(healers.size()) + ";pairs=" + Describe(pairs) +
                    ";backups=" + Describe(backups));
            }
            state.pairs = pairs;
            state.backups = backups;
            state.scanned = now;
            // One record per observed cast: who is queued to interrupt it.
            for (Unit* u : fresh)
            {
                WarderTrack const* t = nullptr;
                for (WarderTrack const& track : state.warders) if (track.guid == Raw(u->GetObjectGuid())) t = &track;
                auto bots = ReadyBots(ai, u);
                std::vector<uint64> ready;
                for (auto const& r : bots) ready.push_back(r.id);
                auto queue = u->GetEntry() == NPC_CHANNELER ?
                    WP::ChannelerQueue(pairs, backups, Raw(u->GetObjectGuid()), bots, t ? t->lastInterrupter : 0,
                        t && t->lastSpell == SPELL_DARK_MENDING) :
                    WP::Queue(pairs, backups, Raw(u->GetObjectGuid()), ready, t ? t->lastInterrupter : 0);
                std::ostringstream q;
                for (uint64 id : queue) q << (q.tellp() ? "," : "") << ObjectGuid(id).GetCounter();
                // created= keeps consecutive casts distinct (LogCcGate drops repeats).
                GroupBotTrace::LogCcGate(ai, "warder_cast", "caster=" + std::to_string(u->GetObjectGuid().GetCounter()) +
                    ";entry=" + std::to_string(u->GetEntry()) + ";spell=" + std::to_string(t ? t->lastSpell : 0) +
                    ";created=" + std::to_string(t ? t->castCreated : 0) +
                    ";owners=" + std::to_string(WP::Load(pairs, Raw(u->GetObjectGuid()))) + ";ready=" + std::to_string(ready.size()) +
                    ";queue=" + q.str());
            }
        }
        Share(ai, state);
        f.state = state;
    }
    for (WarderTrack const& t : f.state.warders)
    {
        Unit* u = ai->GetUnit(ObjectGuid(t.guid));
        if (u && u->IsInWorld() && u->IsAlive()) f.warders.push_back(u);
    }
    f.active = !f.warders.empty();
    return f;
}

std::string HellfireWarder::WarderInterruptSpell(PlayerbotAI* ai, Unit* warder)
{
    Player* bot = ai->GetBot();
    // A warlock's pet does the casting, so the warlock's own sight/control do not matter.
    bool const pet = bot->getClass() == CLASS_WARLOCK;
    if (!warder || !bot->IsAlive() || warder->GetMap() != bot->GetMap() ||
        (!pet && (Controlled(bot) || !bot->IsWithinLOSInMap(warder))))
        return "";
    for (std::string const& name : WarderInterruptNames(bot))
    {
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        if (KnowsInterrupt(bot, id) && Ready(ai, name, warder)) return name;
    }
    return "";
}

namespace
{
    std::vector<WP::ReadyBot> ReadyBots(PlayerbotAI* ai, Unit* caster)
    {
        std::vector<WP::ReadyBot> out;
        for (Player* p : Members(ai))
        {
            if (!Eligible(p) && !BackupEligible(p)) continue;
            PlayerbotAI* pa = p->GetPlayerbotAI();
            std::string const name = WarderInterruptSpell(pa, caster);
            if (name.empty()) continue;
            uint32 const id = pa->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
            SpellEntry const* info = id ? sSpellTemplate.LookupEntry<SpellEntry>(id) : nullptr;
            WP::ReadyBot r; r.id = Raw(p->GetObjectGuid());
            if (info)
            {
                // The interrupt's duration is the school lockout it applies.
                r.lockout = uint32(std::max(0, GetSpellDuration(info)));
                r.cooldown = std::max(info->RecoveryTime, info->CategoryRecoveryTime);
            }
            out.push_back(r);
        }
        return out;
    }
    // Is this bot the one that interrupts `warder`'s current Volley right now?
    bool IsChosen(PlayerbotAI* ai, WarderEncounter const& f, Unit* warder, Spell* cast)
    {
        uint64 const guid = Raw(warder->GetObjectGuid());
        uint64 const self = Raw(ai->GetBot()->GetObjectGuid());
        uint32 const now = WorldTimer::getMSTime();
        uint64 last = 0;
        for (WarderTrack const& t : f.state.warders)
        {
            if (t.guid != guid) continue;
            if (t.claimOwner && t.claimCreated == cast->GetCreationTime() && int32(t.claimUntil - now) > 0)
                return t.claimOwner == self;
            last = t.lastInterrupter;
        }
        uint32 const elapsed = WorldTimer::getMSTimeDiff(cast->GetCreationTime(), now);
        auto bots = ReadyBots(ai, warder);
        // Channelers: Dark Mending first with the longest lockout, Volleys never
        // with a reserved 24 s interrupt (17 Oct).
        if (warder->GetEntry() == NPC_CHANNELER)
            return WP::IsChosenChanneler(f.state.pairs, f.state.backups, guid, bots, last, self, elapsed,
                cast->m_spellInfo->Id == SPELL_DARK_MENDING);
        std::vector<uint64> ready;
        for (auto const& r : bots) ready.push_back(r.id);
        // Each caster rotates through its own queue (16 Oct: per-channeler rotation).
        return WP::IsChosen(f.state.pairs, f.state.backups, guid, ready, last, self, elapsed);
    }
}

Unit* HellfireWarder::GetWarderInterruptTarget(PlayerbotAI* ai, std::string* spell)
{
    auto f = GetWarderEncounter(ai);
    if (!f.active) return nullptr;
    Player* bot = ai->GetBot();
    for (Unit* warder : f.warders)
    {
        Spell* cast = VolleyCast(warder);
        if (!cast || !IsChosen(ai, f, warder, cast)) continue;
        std::string name = WarderInterruptSpell(ai, warder);
        if (name.empty()) continue;
        if (spell) *spell = name;
        return warder;
    }
    return nullptr;
}

Unit* HellfireWarder::GetWarderStageTarget(PlayerbotAI* ai, float* distance)
{
    Player* bot = ai->GetBot();
    // Melee owners are brought into reach by the focus action.
    if (bot->GetMapId() != MAP_MAGTHERIDONS_LAIR || MeleeInterrupter(bot) || bot->getClass() == CLASS_WARLOCK || Controlled(bot) ||
        bot->IsNonMeleeSpellCasted(false, false, true))
        return nullptr;
    auto f = GetWarderEncounter(ai);
    if (!f.active) return nullptr;
    uint64 const self = Raw(bot->GetObjectGuid());
    uint64 owned = WP::WarderOf(f.state.pairs, self);
    bool const healer = !owned;
    if (healer) owned = WP::WarderOf(f.state.backups, self);
    if (!owned) return nullptr;
    if (healer)
    {
        // A healer only walks in while nobody is in trouble.
        for (Player* p : Members(ai))
            if (p->GetHealthPercent() < 50.f) return nullptr;
    }
    Unit* warder = nullptr;
    for (Unit* u : f.warders) if (Raw(u->GetObjectGuid()) == owned) warder = u;
    if (!warder) return nullptr;
    float range = 0;
    for (std::string const& name : WarderInterruptNames(bot))
        if (ai->GetSpellRange(name, &range) && range > 0) break;
    if (range <= 0) return nullptr;
    if (!WP::NeedsStage(bot->GetDistance(warder), bot->IsWithinLOSInMap(warder), range)) return nullptr;
    if (distance) *distance = WP::StageDistance(range);
    return warder;
}

bool HellfireWarder::WarderIsInterrupter(PlayerbotAI* ai)
{
    auto f = GetWarderEncounter(ai);
    return f.active && WP::WarderOf(f.state.pairs, Raw(ai->GetBot()->GetObjectGuid())) != 0;
}

Unit* HellfireWarder::GetWarderFocus(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!MeleeInterrupter(bot) || bot->GetMapId() != MAP_MAGTHERIDONS_LAIR) return nullptr;
    auto f = GetWarderEncounter(ai);
    if (!f.active || Controlled(bot)) return nullptr;
    uint64 const owned = WP::WarderOf(f.state.pairs, Raw(bot->GetObjectGuid()));
    // Channelers do not pin melee: they follow the Magtheridon kill target
    // and interrupt whatever channeler is in reach (17 Oct).
    for (Unit* u : f.warders)
        if (owned && Raw(u->GetObjectGuid()) == owned) return u->GetEntry() == NPC_CHANNELER ? nullptr : u;
    return nullptr;
}

bool HellfireWarder::IsCoordinatedCaster(Unit const* unit)
{
    return unit && (unit->GetEntry() == NPC_WARDER || unit->GetEntry() == NPC_CHANNELER);
}

bool HellfireWarder::WarderAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    if (WarderRainDanger(ai) || WarderRainMoving(ai)) return false;
    if (!IsCoordinatedCaster(target) || ai->GetBot()->GetMapId() != MAP_MAGTHERIDONS_LAIR) return true;
    Unit* focus = GetWarderFocus(ai);
    return !focus || focus == target;
}

bool HellfireWarder::WarderAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!spell || ai->GetBot()->GetMapId() != MAP_MAGTHERIDONS_LAIR) return true;
    if (WarderRainDanger(ai) || WarderRainMoving(ai)) return false;
    bool const interrupt = InterruptEffect(spell);
    bool const shock = ShamanShock(spell);
    if (!interrupt && !shock) return true;
    auto f = GetWarderEncounter(ai);
    if (!f.active) return true;
    Player* bot = ai->GetBot();
    if (interrupt)
    {
        if (IsCoordinatedCaster(target))
        {
            // Only the chosen interrupter, only against a Volley/Dark Mending being cast.
            Spell* cast = VolleyCast(target);
            return cast && IsChosen(ai, f, target, cast);
        }
        // Earth Shock is reserved for the Warders/Channelers; every other interrupt is untouched.
        return !shock;
    }
    // Flame/Frost Shock lock out Earth Shock for 6 s: only between Volleys.
    // A Channeler has two independent interruptible timers (Volley 11-22 s,
    // Dark Mending 11-21 s), so its owners keep Earth Shock reserved throughout.
    uint64 const self = Raw(bot->GetObjectGuid());
    uint32 const now = WorldTimer::getMSTime();
    for (WP::Pair const& p : f.state.pairs)
    {
        if (p.owner != self) continue;
        for (WarderTrack const& t : f.state.warders)
            if (t.guid == p.warder && (t.entry == NPC_CHANNELER || !WP::ShockSafe(WP::NextVolley(now, t.engaged, t.lastVolley))))
                return false;
    }
    return true;
}

bool HellfireWarder::WarderClaimInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    if (!InterruptEffect(spell) || !IsCoordinatedCaster(target)) return true;
    auto f = GetWarderEncounter(ai);
    if (!f.active) return true;
    Spell* cast = VolleyCast(target);
    if (!cast) return false;
    Player* bot = ai->GetBot();
    uint64 const self = Raw(bot->GetObjectGuid());
    uint32 const now = WorldTimer::getMSTime();
    WarderState state = f.state;
    WarderTrack* t = TrackOf(state, Raw(target->GetObjectGuid()));
    if (!t) return true;
    if (t->claimOwner && t->claimOwner != self && t->claimCreated == cast->GetCreationTime() && int32(t->claimUntil - now) > 0)
        return false;
    t->claimOwner = self;
    t->claimCreated = cast->GetCreationTime();
    t->claimUntil = now + WP::CLAIM_MS;
    Share(ai, state);
    GroupBotTrace::LogReason(ai, "warder_interrupt", "claim_cast", target,
        "spell=" + std::to_string(spell->Id) + ";cast_created=" + std::to_string(t->claimCreated));
    return true;
}

void HellfireWarder::WarderCompleteInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target, bool accepted)
{
    if (!InterruptEffect(spell) || !IsCoordinatedCaster(target)) return;
    auto value = ai->GetAiObjectContext()->GetValue<WarderState>("hellfire warder state");
    WarderState state = value->Get();
    uint64 const self = Raw(ai->GetBot()->GetObjectGuid());
    WarderTrack* t = TrackOf(state, Raw(target->GetObjectGuid()));
    if (!t || t->claimOwner != self) return;
    if (accepted)
    {
        state.lastInterrupter = self; t->lastInterrupter = self;
        // A resisted interrupt leaves the cast running: hand it on quickly
        // instead of holding the full claim (the Felhunter needs a moment).
        bool const pet = ai->GetBot()->getClass() == CLASS_WARLOCK;
        t->claimUntil = WorldTimer::getMSTime() + (pet ? WP::PET_MISS_RELEASE_MS : WP::MISS_RELEASE_MS);
    }
    else { t->claimOwner = 0; t->claimUntil = 0; }
    Share(ai, state);
    GroupBotTrace::LogReason(ai, "warder_interrupt", accepted ? "cast_accepted" : "claim_released", target,
        "spell=" + std::to_string(spell->Id));
}
