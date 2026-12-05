#include "playerbot/playerbot.h"
#include "ArenaTemplateMgr.h"
#include "ArenaBrain.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "playerbot/RandomPlayerbotFactory.h"
#include "playerbot/PlayerbotFactory.h"
#include "playerbot/AiFactory.h"
#include "playerbot/Talentspec.h"
#include "playerbot/ServerFacade.h"
#include "BattleGround/BattleGround.h"
#include "BattleGround/BattleGroundMgr.h"
#include "BattleGround/BattleGroundQueue.h"
#include "Groups/Group.h"
#include "World/World.h"
#include "Globals/ObjectAccessor.h"
#ifdef CMANGOS
#include "Arena/ArenaTeam.h"
#endif
#ifdef MANGOS
#include "ArenaTeam.h"
#endif
#include "Spells/SpellAuras.h"
#include "Entities/Pet.h"
#include <atomic>
#include <algorithm>
#include <sstream>

using namespace ai;
namespace AP = ai::ArenaPolicy;

namespace
{
    uint32 Now() { return WorldTimer::getMSTime(); }
    AP::TemplateConfig const& TCfg() { return sPlayerbotAIConfig.arenaTemplate; }
    Player* Online(uint32 guidLow) { return sObjectMgr.GetPlayer(ObjectGuid(HIGHGUID_PLAYER, guidLow)); }
    // 7 Nov 2026 (17940495014351317/6): a bot crossing maps into the arena is out of the world for a
    // moment, so Online() returned nullptr and the request finished as "bot_logged_out" one second after
    // queueing. Loaded players (in the world or mid-transfer) are found here.
    Player* Loaded(uint32 guidLow) { return sObjectMgr.GetPlayer(ObjectGuid(HIGHGUID_PLAYER, guidLow), false); }
    char const* TeamName(uint32 team) { return team == ALLIANCE ? "A" : "H"; }

    // Talent links compare in the canonical form TalentSpec writes back.
    std::string Canonical(uint8 cls, std::string const& link)
    {
        if (link.empty() || cls >= MAX_CLASSES) return link;
        TalentSpec spec(&sPlayerbotAIConfig.classSpecs[cls].baseSpec, link);
        return spec.GetTalentLink();
    }
    bool SpecMatches(Player* p, AP::SlotSpec const& slot)
    {
        if (!slot.talents.empty())
            return TalentSpec(p).GetTalentLink() == Canonical(slot.cls, slot.talents);
        return AiFactory::GetPlayerSpecTab(p) == slot.tab;
    }
    // A premade path (AiPlayerbot.PremadeSpecName.<class>.<n>) whose build lives in `tab`.
    int PremadePathForTab(uint8 cls, int tab)
    {
        if (cls >= MAX_CLASSES) return -1;
        for (TalentPath& path : sPlayerbotAIConfig.classSpecs[cls].talentPath)
            if (!path.talentSpec.empty() && path.talentSpec.back().highestTree() == tab)
                return path.id;
        return -1;
    }
    bool FreeBot(Player* p)
    {
        PlayerbotAI* ai = p ? p->GetPlayerbotAI() : nullptr;
        return ai && !ai->IsRealPlayer() && !ai->HasRealPlayerMaster() && !ai->IsInRealGuild() && p->IsInWorld() && !p->IsBeingTeleported() &&
            !p->GetGroup() && !p->InBattleGround() && !p->InBattleGroundQueue() && !p->IsTaxiFlying() &&
            sRandomPlayerbotMgr.IsRandomBot(p);
    }
    // Applies a template talent link directly, the way ArenaRoster::ApplySpec does. The factory's
    // auto-talents path does not reliably land a link, so PrepareStep verifies it afterwards.
    // `detail` receives the CheckTalents/ApplyTalents messages (newlines flattened for the log).
    bool ApplyTemplateLink(Player* p, std::string const& link, std::string& detail)
    {
        std::ostringstream out;
        bool ok = TalentSpec(p).CheckTalentLink(link, &out);
        if (ok)
        {
            p->resetTalents(true);
            TalentSpec spec(p, link);
            if (p->GetLevel() < DEFAULT_MAX_LEVEL) spec.CropTalents(p);
            ok = spec.CheckTalents(p, &out);
            if (ok) spec.ApplyTalents(p, &out);
        }
        detail = out.str();
        std::replace(detail.begin(), detail.end(), '\n', ' ');
        return ok;
    }
}

char const* ArenaTemplateMgr::StateName(State s)
{
    switch (s)
    {
        case State::Selecting: return "selecting";
        case State::LoggingIn: return "login";
        case State::Preparing: return "preparing";
        case State::Queued: return "queued";
        case State::InArena: return "in_arena";
        case State::Finished: return "finished";
        default: return "failed";
    }
}

void ArenaTemplateMgr::Report(Request const& r, std::string const& details) const
{
    std::ostringstream line;
    Player* human = sObjectMgr.GetPlayer(ObjectGuid(r.queue.human));
    line << "event=template | request=" << r.id << " | state=" << StateName(r.state) << " | player=" << (human ? human->GetName() : "?")
         << " | bracket=" << r.queue.arenaType << "v" << r.queue.arenaType << " | rated=" << (r.queue.rated ? 1 : 0)
         << " | rating=" << r.humanRating;
    if (r.templateIndex >= 0 && r.templateIndex < int(TCfg().templates.size()))
        line << " | template=" << TCfg().templates[r.templateIndex].name;
    if (!details.empty()) line << " | " << details;
    ArenaBrain::LogLine(line.str());
    if (sPlayerbotAIConfig.arenaPlayerQueueDebug)
        sLog.outString("[ArenaTemplate] %s", line.str().c_str());
}

void ArenaTemplateMgr::SetState(Request& r, State s, std::string const& note)
{
    r.state = s;
    r.stateSince = Now();
    Report(r, note);
}

bool ArenaTemplateMgr::HandlesQueue(uint32_t queueTypeId) const
{
    if (!TCfg().enabled) return false;
    std::lock_guard<std::mutex> lock(guard);
    auto it = handledQueues.find(queueTypeId);
    return it != handledQueues.end() && WorldTimer::getMSTimeDiff(it->second, Now()) < 15000;
}

bool ArenaTemplateMgr::IsReserved(uint32_t botGuidLow) const
{
    std::lock_guard<std::mutex> lock(guard);
    return reserved.count(botGuidLow) != 0;
}

void ArenaTemplateMgr::CleanupTemporaryTeams()
{
    temporaryTeamsReady = false;
    // Additive, self-initializing schema; ordinary arena teams are never inferred
    // from their name or ID range. This table is exclusively a recovery journal.
    if (!CharacterDatabase.DirectExecute(
        "CREATE TABLE IF NOT EXISTS ai_playerbot_arena_team_temporary ("
        "arenateamid INT UNSIGNED NOT NULL PRIMARY KEY, name VARCHAR(255) NOT NULL, "
        "captainguid INT UNSIGNED NOT NULL, type TINYINT UNSIGNED NOT NULL) ENGINE=InnoDB DEFAULT CHARSET=utf8"))
    {
        sLog.outError("Arena template: recovery journal unavailable; template teams disabled");
        return;
    }

    // COUNT distinguishes an empty journal from a failed SELECT.
    auto count = CharacterDatabase.Query("SELECT COUNT(*) FROM ai_playerbot_arena_team_temporary");
    if (!count) return;
    if ((*count)[0].GetUInt32())
    {
        auto rows = CharacterDatabase.Query(
            "SELECT j.arenateamid, t.arenateamid, "
            "(BINARY t.name = BINARY j.name AND t.captainguid = j.captainguid AND t.type = j.type) "
            "FROM ai_playerbot_arena_team_temporary j LEFT JOIN arena_team t ON t.arenateamid = j.arenateamid");
        if (!rows) return;
        do
        {
            Field* f = rows->Fetch();
            uint32 const id = f[0].GetUInt32();
            bool const exists = f[1].GetUInt32() != 0;
            if (exists && !f[2].GetBool())
            {
                sLog.outError("Arena template: temporary team %u identity changed; preserved for manual review", id);
                continue;
            }
            // Before team loading and player logins there can be no live match to
            // preserve. Keep the journal until all deletes succeed; retry next boot
            // after any failure. Deleting the team last makes interruption safe.
            if (!CharacterDatabase.DirectPExecute("DELETE FROM arena_team_member WHERE arenateamid = %u", id) ||
                !CharacterDatabase.DirectPExecute("DELETE FROM arena_team_stats WHERE arenateamid = %u", id) ||
                !CharacterDatabase.DirectPExecute("DELETE FROM arena_team WHERE arenateamid = %u", id) ||
                !CharacterDatabase.DirectPExecute("DELETE FROM ai_playerbot_arena_team_temporary WHERE arenateamid = %u", id))
            {
                sLog.outError("Arena template: recovery failed for temporary team %u; template teams disabled", id);
                return;
            }
            sLog.outString("[ArenaTemplate] Recovered temporary arena team %u (%s)", id, exists ? "disbanded" : "absent");
        } while (rows->NextRow());
    }
    temporaryTeamsReady = true;
}

// --------------------------------------------------------------- update
// Dedicated server spell definitions: TBC_SQL_Insert_Edit_Spell/2026-11-08_Arena_Composition_Buffs.sql.
namespace
{
    uint32 const COMPOSITION_DAMAGE = 50151, COMPOSITION_HEALING = 50152, COMPOSITION_HEALTH = 50153;

    void SetCompositionAura(Unit* unit, uint32 spellId, int32 percent)
    {
        if (!unit) return;
        if (!unit->IsAlive()) percent = 0;
        SpellAuraHolder* old = unit->GetSpellAuraHolder(spellId);
        if (old && old->GetAuraByEffectIndex(EFFECT_INDEX_0) &&
            old->GetAuraByEffectIndex(EFFECT_INDEX_0)->GetModifier()->m_amount == percent && percent > 0)
            return; // Idempotent: never stack or compound on periodic refresh.
        if (!old && percent <= 0) return;
        SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(spellId);
        // Fail closed if SQL is missing or the reserved IDs belong to something else.
        uint32 const auraType = spellId == COMPOSITION_DAMAGE ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE :
            spellId == COMPOSITION_HEALTH ? SPELL_AURA_MOD_INCREASE_HEALTH_PERCENT : SPELL_AURA_MOD_HEALING_DONE_PERCENT;
        if (!spell || spell->Effect[0] != SPELL_EFFECT_APPLY_AURA || spell->EffectApplyAuraName[0] != auraType ||
            spell->Effect[1] || spell->Effect[2] || spell->EquippedItemClass != -1 ||
            spell->Dispel || spell->procFlags || spell->StackAmount ||
            !(spell->AuraInterruptFlags & AURA_INTERRUPT_FLAG_LEAVE_WORLD) ||
            (spellId == COMPOSITION_DAMAGE && spell->EffectMiscValue[0] != SPELL_SCHOOL_MASK_ALL))
        {
            static std::atomic_flag warned = ATOMIC_FLAG_INIT;
            if (!warned.test_and_set())
                sLog.outErrorDb("Arena composition buffs unavailable: install/verify composition buff SQL (50151/50152 and 50153 health)");
            return;
        }
        // Preserve health fraction on apply/remove; periodic refresh must never heal.
        uint32 const oldMax = unit->GetMaxHealth();
        uint32 const oldHealth = unit->GetHealth();
        auto restoreHealth = [&]()
        {
            if (spellId == COMPOSITION_HEALTH && oldMax && oldHealth)
                unit->SetHealth(std::max(uint32(1), uint32(double(oldHealth) * unit->GetMaxHealth() / oldMax)));
        };
        unit->RemoveAurasDueToSpell(spellId);
        if (percent <= 0) { restoreHealth(); return; }
        SpellAuraHolder* holder = CreateSpellAuraHolder(spell, unit, unit);
        // Supply both pointers: no base-points +1 error and no spell-power scaling.
        holder->AddAura(CreateAura(spell, EFFECT_INDEX_0, &percent, &percent, holder, unit), EFFECT_INDEX_0);
        if (!unit->AddSpellAuraHolder(holder)) delete holder;
        restoreHealth();
    }
}

void ArenaTemplateMgr::ClearCompositionBuffs(Unit* unit)
{
    if (!unit) return;
    SetCompositionAura(unit, COMPOSITION_DAMAGE, 0);
    SetCompositionAura(unit, COMPOSITION_HEALING, 0);
    SetCompositionAura(unit, COMPOSITION_HEALTH, 0);
    if (Pet* pet = unit->GetPet())
    {
        SetCompositionAura(pet, COMPOSITION_DAMAGE, 0);
        SetCompositionAura(pet, COMPOSITION_HEALING, 0);
    }
}

void ArenaTemplateMgr::SyncPetCompositionBuff(Unit* pet)
{
    Unit* owner = pet ? pet->GetOwner() : nullptr;
    int32 percent = 0;
    if (owner && owner->GetTypeId() == TYPEID_PLAYER && owner->IsAlive() &&
        pet->GetMap() == owner->GetMap())
    {
        BattleGround* bg = static_cast<Player*>(owner)->GetBattleGround();
        if (bg && bg->IsArena() && (bg->GetStatus() == STATUS_WAIT_JOIN || bg->GetStatus() == STATUS_IN_PROGRESS))
            if (SpellAuraHolder* holder = owner->GetSpellAuraHolder(COMPOSITION_DAMAGE))
                if (Aura* aura = holder->GetAuraByEffectIndex(EFFECT_INDEX_0)) percent = aura->GetModifier()->m_amount;
    }
    SetCompositionAura(pet, COMPOSITION_DAMAGE, percent);
}

void ArenaTemplateMgr::ApplyCompositionBuffs(BattleGround* bg)
{
    if (!bg || !bg->IsArena()) return;
    for (Team team : {ALLIANCE, HORDE})
    {
        std::vector<Player*> members;
        std::vector<AP::SlotSpec> actual;
        for (auto const& entry : bg->GetPlayers())
        {
            if (entry.second.playerTeam != team) continue;
            Player* player = sObjectMgr.GetPlayer(entry.first, false);
            if (!player) continue;
            members.push_back(player);
            AP::SlotSpec slot;
            slot.cls = player->getClass(); slot.tab = AiFactory::GetPlayerSpecTab(player);
            actual.push_back(slot);
        }
        int32 damage = 0, healing = 0, health = 0;
        if ((bg->GetStatus() == STATUS_WAIT_JOIN || bg->GetStatus() == STATUS_IN_PROGRESS) &&
            actual.size() == size_t(bg->GetArenaType()))
            for (AP::TemplateSpec const& spec : TCfg().templates)
                if (spec.bracket == uint32(bg->GetArenaType()) && AP::SameComposition(spec.slots, actual))
                {
                    damage = AP::CompositionBuffPercent(spec.damageBuff);
                    healing = AP::CompositionBuffPercent(spec.healingBuff);
                    health = AP::CompositionBuffPercent(spec.healthBuff);
                    break; // One composition, one multiplier, even with duplicate config entries.
                }
        for (Player* player : members)
        {
            if (!player->IsInWorld() || player->GetMap() != bg->GetBgMap()) continue;
            SetCompositionAura(player, COMPOSITION_DAMAGE, damage);
            SetCompositionAura(player, COMPOSITION_HEALTH, health);
            SetCompositionAura(player, COMPOSITION_HEALING, AP::CompositionHealer(player->getClass(), AiFactory::GetPlayerSpecTab(player)) ? healing : 0);
            if (Pet* pet = player->GetPet()) SyncPetCompositionBuff(pet);
        }
    }
}

void ArenaTemplateMgr::Update()
{
    if (!temporaryTeamsReady) return;
    AP::TemplateConfig const& cfg = TCfg();
    if (!cfg.enabled && requests.empty() && pendingDeletes.empty()) return;
    uint32 const now = Now();
    if (lastUpdate && WorldTimer::getMSTimeDiff(lastUpdate, now) < 1000) return;
    lastUpdate = now;
    DeleteTemporaryBots();

    if (cfg.enabled && (!lastCensus || WorldTimer::getMSTimeDiff(lastCensus, now) >= 3000))
    {
        lastCensus = now;
        Census();
    }

    for (Request& r : requests)
    {
        Step(r);
        if (r.state != State::Finished && (r.state != State::Failed ||
            (!AP::AllowLegacyFallback(cfg, r.queue.arenaType) && HumanStillQueued(r))))
        {
            std::lock_guard<std::mutex> lock(guard);
            handledQueues[r.queue.queueTypeId] = now;
        }
    }

    requests.erase(std::remove_if(requests.begin(), requests.end(), [now](Request const& r)
    {
        return (r.state == State::Finished || r.state == State::Failed) && WorldTimer::getMSTimeDiff(r.stateSince, now) > 60000;
    }), requests.end());
    for (auto it = firstSeen.begin(); it != firstSeen.end();)
        it = WorldTimer::getMSTimeDiff(it->second, now) > 120000 ? firstSeen.erase(it) : std::next(it);
    std::lock_guard<std::mutex> lock(guard);
    for (auto it = handledQueues.begin(); it != handledQueues.end();)
        it = WorldTimer::getMSTimeDiff(it->second, now) > 60000 ? handledQueues.erase(it) : std::next(it);
}

void ArenaTemplateMgr::Census()
{
    AP::TemplateConfig const& cfg = TCfg();
    struct Found { ObjectGuid guid; BattleGroundQueueTypeId queue; ArenaType type; };
    std::vector<Found> found;
    {
        HashMapHolder<Player>::ReadGuard playerGuard(HashMapHolder<Player>::GetLock());
        for (auto const& i : sObjectAccessor.GetPlayers())
        {
            Player* p = i.second;
            if (!p || !p->IsInWorld() || !p->InBattleGroundQueue() || p->InBattleGround()) continue;
            if (p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer()) continue;
            if (p->GetLevel() < cfg.minLevel) continue;
            for (uint32 slot = 0; slot < PLAYER_MAX_BATTLEGROUND_QUEUES; ++slot)
            {
                BattleGroundQueueTypeId const queue = p->GetBattleGroundQueueTypeId(slot);
                if (queue == BATTLEGROUND_QUEUE_NONE || p->IsInvitedForBattleGroundQueueType(queue)) continue;
                ArenaType const type = sServerFacade.BgArenaType(queue);
                if (type == ARENA_TYPE_NONE || !AP::BracketAllowed(cfg, uint32(type))) continue;
                found.push_back({p->GetObjectGuid(), queue, type});
            }
        }
    }
    for (Found const& f : found)
    {
        // The queue record (rated, team rating, group size) lives on the BG queue thread.
        sWorld.GetBGQueue().GetMessager().AddMessage([guid = f.guid, queue = f.queue, type = f.type](BattleGroundQueue* bgQueue)
        {
            BattleGroundQueueItem& item = bgQueue->GetBattleGroundQueue(queue);
            GroupQueueInfo info;
            if (!item.GetPlayerGroupInfoData(guid, &info)) return;
            ArenaTemplateMgr::QueueSnapshot s;
            s.human = guid.GetRawValue();
            s.queueTypeId = uint32(queue);
            s.arenaType = uint32(type);
            s.bracketId = uint32(info.bgBracketId);
            s.rated = info.isRated;
            s.invited = info.isInvitedToBgInstanceGuid != 0;
            s.arenaTeamId = info.arenaTeamId;
            s.rating = info.arenaTeamRating;
            s.groupSize = uint32(info.players.size());
            s.team = uint32(info.groupTeam);
            sWorld.GetMessager().AddMessage([s](World* /*world*/) { sArenaTemplateMgr.OnQueueSnapshot(s); });
        });
    }
}

void ArenaTemplateMgr::OnQueueSnapshot(QueueSnapshot const& s)
{
    AP::TemplateConfig const& cfg = TCfg();
    if (!cfg.enabled || s.invited || (s.rated && !cfg.rated)) return;
    Player* human = sObjectMgr.GetPlayer(ObjectGuid(s.human));
    if (!human || !human->InBattleGroundQueueForBattleGroundQueueType(BattleGroundQueueTypeId(s.queueTypeId))) return;
    Group* group = human->GetGroup();
    uint64 const key = AP::Mix(s.queueTypeId, group ? (uint64(group->GetId()) | (1ull << 40)) : s.human);
    uint32 const now = Now();

    for (Request& r : requests)
    {
        if (r.key != key) continue;
        // Before: a failed request blocked this queue until it was purged (60 s), and the
        // legacy fill often did not answer either. Now: retry with a new request after 10 s.
        // if (r.state == State::Failed && AP::AllowLegacyFallback(cfg, s.arenaType)) return;
        if (r.state == State::Failed)
        {
            if (WorldTimer::getMSTimeDiff(r.stateSince, now) < 10000) return;
            continue;
        }
        if (r.state != State::Finished) { r.lastSeen = now; return; }
    }
    // A partial team (solo skirmish) needs teammates, not opponents: leave it to the core.
    if (s.groupSize < s.arenaType)
    {
        if (!firstSeen.count(key))
        {
            firstSeen[key] = now;
            std::ostringstream line;
            line << "event=template | state=skipped | player=" << human->GetName() << " | reason=partial_team | members="
                 << s.groupSize << "/" << s.arenaType;
            ArenaBrain::LogLine(line.str());
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lock(guard);
        handledQueues[s.queueTypeId] = now;  // hold the legacy fill while we prepare
    }
    uint32& seen = firstSeen[key];
    if (!seen) seen = now;
    uint32 const delay = cfg.queueDelaySec * 1000 + uint32(key % 8000);
    if (WorldTimer::getMSTimeDiff(seen, now) < delay) return;

    size_t active = 0;
    for (Request const& r : requests) if (r.state != State::Finished && r.state != State::Failed) ++active;
    if (active >= cfg.maxActive) return;

    Request r;
    r.id = nextId++;
    r.key = key;
    r.queue = s;
    r.created = r.stateSince = r.lastSeen = now;
    if (s.rated)
        r.humanRating = s.rating ? s.rating : 1500;
    else if (sPlayerbotAIConfig.arenaBrain.skirmishRating)
        r.humanRating = sPlayerbotAIConfig.arenaBrain.skirmishRating;
    else if (ArenaTeam* at = sObjectMgr.GetArenaTeamById(human->GetArenaTeamId(ArenaTeam::GetSlotByType(ArenaType(s.arenaType)))))
        r.humanRating = at->GetRating();
    r.teamRating = AP::TemplateTeamRating(r.humanRating, cfg.ratingSpread, AP::Mix(r.id, now));
    firstSeen.erase(key);
    requests.push_back(r);
    Report(requests.back(), "opened");
}

void ArenaTemplateMgr::Step(Request& r)
{
    uint32 const now = Now();
    switch (r.state)
    {
        case State::Selecting:
            if (Select(r)) SetState(r, State::LoggingIn);
            else Finish(r, State::Failed, "no_template_or_bots");
            break;
        case State::LoggingIn:
            if (!HumanStillQueued(r)) { Finish(r, State::Finished, "player_left"); break; }
            if (LoginStep(r)) SetState(r, State::Preparing);
            else if (WorldTimer::getMSTimeDiff(r.stateSince, now) > TCfg().loginTimeoutSec * 1000) Finish(r, State::Failed, "login_timeout");
            break;
        case State::Preparing:
            if (!HumanStillQueued(r)) { Finish(r, State::Finished, "player_left"); break; }
            if (PrepareStep(r))
            {
                if (QueueTeam(r)) SetState(r, State::Queued);
                else Finish(r, State::Failed, "queue_failed");
            }
            else if (r.state == State::Preparing && WorldTimer::getMSTimeDiff(r.stateSince, now) > 30000)
                Finish(r, State::Failed, "prepare_timeout");
            break;
        case State::Queued:
            TrackQueued(r);
            break;
        case State::InArena:
            TrackArena(r);
            break;
        default:
            break;
    }
}

// ------------------------------------------------------------ selection
void ArenaTemplateMgr::RefreshCache(bool force)
{
    uint32 const now = Now();
    if (!force && !cache.empty() && WorldTimer::getMSTimeDiff(cacheTime, now) < 300000) return;
    cacheTime = now;
    cache.clear();
    arenaMembership.clear();
    std::ostringstream accounts;
    for (uint32 account : sPlayerbotAIConfig.randomBotAccounts)
        accounts << (accounts.tellp() > 0 ? "," : "") << account;
    if (accounts.tellp() <= 0) return;
    std::string const sql =
        "SELECT c.guid, c.race, c.class, c.level FROM characters c "
        "LEFT JOIN guild_member gm ON c.guid = gm.guid "
        "LEFT JOIN guild g ON gm.guildid = g.guildid "
        "LEFT JOIN characters leader ON g.leaderguid = leader.guid "
        "WHERE c.account IN (" + accounts.str() + ") "
        "AND (gm.guildid IS NULL OR leader.account IN (" + accounts.str() + "))";
    if (auto result = CharacterDatabase.Query(sql.c_str()))
    {
        do
        {
            Field* f = result->Fetch();
            BotRecord rec;
            rec.guid = f[0].GetUInt32();
            rec.race = f[1].GetUInt32();
            rec.cls = f[2].GetUInt32();
            rec.level = f[3].GetUInt32();
            cache.push_back(rec);
        } while (result->NextRow());
    }
    if (auto result = CharacterDatabase.Query("SELECT m.guid, t.type FROM arena_team_member m JOIN arena_team t ON t.arenateamid = m.arenateamid"))
    {
        do
        {
            Field* f = result->Fetch();
            arenaMembership[f[0].GetUInt32()].insert(f[1].GetUInt32());
        } while (result->NextRow());
    }
}

bool ArenaTemplateMgr::Select(Request& r)
{
    AP::TemplateConfig const& cfg = TCfg();
    RefreshCache(false);
    ArenaType const type = ArenaType(r.queue.arenaType);
    uint8 const arenaSlot = ArenaTeam::GetSlotByType(type);
    uint32 const humanTeam = r.queue.team ? r.queue.team : uint32(ALLIANCE);
    uint32 const otherTeam = humanTeam == uint32(ALLIANCE) ? uint32(HORDE) : uint32(ALLIANCE);

    for (int attempt = 0; attempt < 3; ++attempt)
    {
        uint64 const seed = AP::Mix(r.id, AP::Mix(Now(), urand(0, 0x7FFFFFFF)));
        int const index = AP::PickTemplate(cfg.templates, r.queue.arenaType, r.humanRating, seed, r.triedTemplates);
        if (index < 0) break;
        AP::TemplateSpec const& tpl = cfg.templates[index];
        r.triedTemplates.push_back(tpl.id);

        std::vector<uint32> factions;
        if (cfg.faction == AP::Faction::Opposite) factions = {otherTeam};
        else if (cfg.faction == AP::Faction::Same) factions = {humanTeam};
        else factions = urand(0, 1) ? std::vector<uint32>{otherTeam, humanTeam} : std::vector<uint32>{humanTeam, otherTeam};

        for (uint32 faction : factions)
        {
            std::vector<Slot> slots;
            std::set<uint32> used;
            bool ok = true;
            for (AP::SlotSpec const& spec : tpl.slots)
            {
                // TemporaryBots: a fresh level-70 character per slot; the existing pool is only
                // the fallback when the character cannot be created (names/accounts exhausted).
                uint32 tempGuid = 0;
                if (cfg.temporaryBots && CreateTemporaryBot(spec, faction, tempGuid))
                {
                    Slot slot;
                    slot.spec = spec;
                    slot.guid = tempGuid;
                    slot.temporary = true;
                    used.insert(tempGuid);
                    slots.push_back(slot);
                    continue;
                }
                std::vector<uint32> best;
                int bestRank = 1000;
                for (BotRecord const& rec : cache)
                {
                    if (rec.cls != spec.cls || uint32(Player::TeamForRace(uint8(rec.race))) != faction || used.count(rec.guid) || IsReserved(rec.guid))
                        continue;
                    Player* p = Online(rec.guid);
                    if (p && !FreeBot(p)) continue;
                    uint32 const level = p ? p->GetLevel() : rec.level;
                    bool const max = level >= DEFAULT_MAX_LEVEL;
                    if (!max && (!cfg.allowLevelUp || level < 10)) continue;
                    if (r.queue.rated)
                    {
                        auto member = arenaMembership.find(rec.guid);
                        if (p ? p->GetArenaTeamId(arenaSlot) != 0 : (member != arenaMembership.end() && member->second.count(uint32(type))))
                            continue;
                    }
                    bool const specOk = p ? SpecMatches(p, spec) :
                        (!spec.talents.empty() && sRandomPlayerbotMgr.GetData(rec.guid, "specLink") == Canonical(spec.cls, spec.talents));
                    if (!specOk && max && !cfg.allowRespec && spec.talents.empty() && p) continue;
                    int rank = max ? (p ? (specOk ? 0 : 2) : (specOk ? 1 : 3)) : int(4 + (DEFAULT_MAX_LEVEL - level) / 5);
                    if (!cfg.allowRespec && !specOk) rank += 20;
                    if (rank < bestRank) { bestRank = rank; best.clear(); }
                    if (rank == bestRank) best.push_back(rec.guid);
                }
                if (best.empty()) { ok = false; break; }
                Slot slot;
                slot.spec = spec;
                slot.guid = best[urand(0, uint32(best.size() - 1))];
                used.insert(slot.guid);
                slots.push_back(slot);
            }
            if (!ok)
            {
                for (Slot const& s : slots)
                    if (s.temporary) pendingDeletes.emplace(s.guid, Now());
                continue;
            }

            r.templateIndex = index;
            r.botTeam = faction;
            r.slots = slots;
            std::ostringstream bots;
            {
                std::lock_guard<std::mutex> lock(guard);
                for (Slot const& s : r.slots) reserved.insert(s.guid);
            }
            for (Slot const& s : r.slots)
            {
                Player* p = Online(s.guid);
                bots << (bots.tellp() > 0 ? "," : "") << s.guid << (p ? std::string(":") + p->GetName() : std::string(":offline"))
                     << (s.temporary ? ":temporary" : "");
            }
            Report(r, std::string("selected team=") + TeamName(faction) + " | bots=" + bots.str());
            return true;
        }
    }
    return false;
}

bool ArenaTemplateMgr::LoginStep(Request& r)
{
    bool all = true;
    uint32 const waited = WorldTimer::getMSTimeDiff(r.stateSince, Now());
    for (Slot& s : r.slots)
    {
        Player* p = Online(s.guid);
        if (p && p->IsInWorld() && !p->IsBeingTeleported() && p->GetPlayerbotAI()) continue;
        all = false;
        if (!s.loginRequested)
        {
            sRandomPlayerbotMgr.AddRandomBot(s.guid);
            s.loginRequested = true;
        }
        else if (!p && waited > 8000 && waited < 9500)
            sRandomPlayerbotMgr.AddPlayerBot(s.guid, 0);   // a stale "login" event skipped the first request
    }
    return all;
}

bool ArenaTemplateMgr::PrepareStep(Request& r)
{
    AP::TemplateConfig const& cfg = TCfg();
    bool all = true, rerolled = false;
    uint32 const targetRating = r.teamRating ? r.teamRating : r.humanRating;
    for (Slot& s : r.slots)
    {
        if (s.prepared) continue;
        Player* p = Online(s.guid);
        PlayerbotAI* ai = p ? p->GetPlayerbotAI() : nullptr;
        if (!p || !ai || !p->IsInWorld() || p->IsBeingTeleported()) { all = false; continue; }
        if (ai->HasRealPlayerMaster() || ai->IsInRealGuild() || p->InBattleGround() || p->InBattleGroundQueue())
        {
            Finish(r, State::Failed, std::string(ai->IsInRealGuild() ? "bot_in_real_guild:" : "bot_busy:") + p->GetName());
            return false;
        }
        if (p->IsInCombat()) p->CombatStop(true);
        if (p->GetGroup()) p->RemoveFromGroup();
        if (p->IsDead()) { p->ResurrectPlayer(1.0f); p->SpawnCorpseBones(); }

        bool const needLevel = p->GetLevel() < DEFAULT_MAX_LEVEL;
        bool const needSpec = !SpecMatches(p, s.spec);
        std::string applyDetail;
        uint32 const oldLevel = p->GetLevel();
        // A temporary bot is a bare new character: always run the full factory (spells,
        // consumables, template talents) before the arena gear goes on.
        if ((needLevel && cfg.allowLevelUp) || (needSpec && cfg.allowRespec) || s.temporary)
        {
            std::string const link = Canonical(s.spec.cls, s.spec.talents);
            int const path = link.empty() ? PremadePathForTab(s.spec.cls, s.spec.tab) : -1;
            sRandomPlayerbotMgr.SetValue(s.guid, "specNo", path >= 0 ? uint32(path + 1) : 0);
            sRandomPlayerbotMgr.SetValue(s.guid, "specLink", link.empty() ? 0 : 1, link);
            PlayerbotFactory factory(p, DEFAULT_MAX_LEVEL);
            factory.Randomize(false, false);
            // Guard against partial talent links leaving unspent points that AutoSelectTalents would overwrite.
            if (p->CalculateTalentsPoints() > 0 && s.spec.tab >= 0)
            {
                int const fallbackPath = PremadePathForTab(s.spec.cls, s.spec.tab);
                if (fallbackPath >= 0)
                {
                    sRandomPlayerbotMgr.SetValue(s.guid, "specNo", uint32(fallbackPath + 1));
                    sRandomPlayerbotMgr.SetValue(s.guid, "specLink", 0, "");
                    factory.Randomize(false, false);
                }
            }
            sRandomPlayerbotMgr.SetValue(p, "level", DEFAULT_MAX_LEVEL);
            rerolled = true;
            // Talent link slots: apply the exact template build now, at level 70, instead of
            // trusting the auto-talents result. Verified by SpecMatches below.
            // Before (the auto-talents result was only checked, never forced):
            // (no explicit apply; SpecMatches failed as spec_unavailable)
            if (!s.spec.talents.empty() && !SpecMatches(p, s.spec))
            {
                if (ApplyTemplateLink(p, s.spec.talents, applyDetail))
                {
                    sRandomPlayerbotMgr.SetValue(s.guid, "specNo", 0);
                    sRandomPlayerbotMgr.SetValue(s.guid, "specLink", 1, TalentSpec(p).GetTalentLink());
                }
            }
        }
        if (p->GetLevel() < cfg.minLevel)
        {
            Finish(r, State::Failed, std::string("level:") + p->GetName());
            return false;
        }
        if (!SpecMatches(p, s.spec))
        {
            // Before: Finish(r, State::Failed, std::string("spec_unavailable:") + p->GetName());
            std::ostringstream why;
            why << "spec_unavailable:" << p->GetName()
                << " | wanted=" << (s.spec.talents.empty() ? "tab:" + std::to_string(s.spec.tab) : Canonical(s.spec.cls, s.spec.talents))
                << " | actual=" << TalentSpec(p).GetTalentLink();
            if (!applyDetail.empty()) why << " | apply=" << applyDetail;
            Finish(r, State::Failed, why.str());
            return false;
        }
        // Before (2026-11-02): enemy test teams used full Season 1 gear independently of their rating.
        // Now the rating ladder (AiPlayerbot.ArenaTemplate.GearRating*) picks the gear; Season1Gear = 1
        // still forces full Season 1 at every rating.
        PlayerbotFactory(p, DEFAULT_MAX_LEVEL).InitArenaEquipment(targetRating, cfg.season1Gear);
        ai->Reset(true);
        ai->ResetStrategies();
        p->SetHealthPercent(100);
        if (p->GetMaxPower(POWER_MANA) > 0) p->SetPower(POWER_MANA, p->GetMaxPower(POWER_MANA));
        std::ostringstream note;
        note << "prepared bot=" << p->GetName() << " | level=" << oldLevel << "->" << p->GetLevel()
             << " | team_rating=" << targetRating << " | spec_tab=" << AiFactory::GetPlayerSpecTab(p)
             << " (want " << s.spec.tab << ") | talents=" << TalentSpec(p).GetTalentLink();
        Report(r, note.str());
        s.prepared = true;
        if (rerolled)
        {
            // A full re-roll is heavy: at most one per world tick.
            all = false;
            break;
        }
    }
    return all && std::all_of(r.slots.begin(), r.slots.end(), [](Slot const& s) { return s.prepared; });
}

bool ArenaTemplateMgr::QueueTeam(Request& r)
{
    AP::TemplateConfig const& cfg = TCfg();
    Player* captain = r.slots.empty() ? nullptr : Online(r.slots[0].guid);
    if (!captain) return false;
    ArenaType const type = ArenaType(r.queue.arenaType);
    uint8 const arenaSlot = ArenaTeam::GetSlotByType(type);

    Group* group = new Group();
    if (!group->Create(captain->GetObjectGuid(), captain->GetName()))
    {
        delete group;
        return false;
    }
    sObjectMgr.AddGroup(group);
    r.groupId = group->GetId();
    std::vector<ObjectGuid> members{captain->GetObjectGuid()};
    for (size_t i = 1; i < r.slots.size(); ++i)
    {
        Player* p = Online(r.slots[i].guid);
        if (!p || !group->AddMember(p->GetObjectGuid(), p->GetName())) return false;
        members.push_back(p->GetObjectGuid());
    }
    for (ObjectGuid guid : members)
        if (Player* p = sObjectMgr.GetPlayer(guid)) p->GetPlayerbotAI()->Reset(true);

    uint32 rating = 0, teamId = 0;
    if (r.queue.rated)
    {
        for (ObjectGuid guid : members)
        {
            Player* p = sObjectMgr.GetPlayer(guid);
            if (!p || !p->GetArenaTeamId(arenaSlot)) continue;
            ArenaTeam* old = sObjectMgr.GetArenaTeamById(p->GetArenaTeamId(arenaSlot));
            if (!old) continue;
            if (old->GetCaptainGuid() == guid) return false;   // never break up another bot captain's team
            old->DelMember(guid);
        }
        AP::TemplateSpec const& tpl = cfg.templates[r.templateIndex];
        std::string name;
        for (int attempt = 0; attempt < 5 && name.empty(); ++attempt)
        {
            std::string candidate = tpl.name.substr(0, 16) + " " + std::to_string(urand(100, 9999));
            for (char& ch : candidate) if (ch == '/') ch = ' ';
            if (!sObjectMgr.GetArenaTeamByName(candidate)) name = candidate;
        }
        ArenaTeam* at = new ArenaTeam();
        if (name.empty() || !at->Create(captain->GetObjectGuid(), type, name, true))
        {
            delete at;
            return false;
        }
        sObjectMgr.AddArenaTeam(at);
        for (size_t i = 1; i < members.size(); ++i) at->AddMember(members[i]);
        rating = r.teamRating ? r.teamRating : AP::TemplateTeamRating(r.humanRating, cfg.ratingSpread, AP::Mix(r.id, Now()));
        at->SetRatingForAll(rating);
        at->SaveToDB();
        teamId = at->GetId();
        r.arenaTeamId = teamId;
    }

    BattleGround* bgTemplate = sBattleGroundMgr.GetBattleGroundTemplate(BATTLEGROUND_AA);
    if (!bgTemplate) return false;
    BattleGroundTypeId const bgTypeId = bgTemplate->GetTypeId();
    BattleGroundQueueTypeId const bgQueueTypeId = BattleGroundMgr::BgQueueTypeId(bgTypeId, type);
    BattleGroundBracketId const bracketId = sBattleGroundMgr.GetBattleGroundBracketIdFromLevel(bgTypeId, captain->GetLevel());
    AddGroupToQueueInfo info;
    info.team = captain->GetTeam();
    info.clientInstanceId = 0;
    info.mapId = bgTemplate->GetMapId();
    info.members = members;
    bool const isRated = r.queue.rated;
    ObjectGuid const leader = captain->GetObjectGuid();

    // Same queue record HandleBattlemasterJoinArena creates, minus the battlemaster.
    sWorld.GetBGQueue().GetMessager().AddMessage([leader, info, bgQueueTypeId, bgTypeId, bracketId, type, isRated, rating, teamId](BattleGroundQueue* queue)
    {
        BattleGroundQueueItem& bgQueue = queue->GetBattleGroundQueue(bgQueueTypeId);
        GroupQueueInfo* groupInfo = bgQueue.AddGroup(leader, info, bgTypeId, bracketId, type, isRated, false, 0, rating, teamId);
        uint32 const avgTime = bgQueue.GetAverageQueueWaitTime(groupInfo, groupInfo->bgBracketId);
        sWorld.GetMessager().AddMessage([members = info.members, bgQueueTypeId, bgTypeId, clientInstanceId = groupInfo->clientInstanceId,
            mapId = groupInfo->mapId, avgTime, arenaType = groupInfo->arenaType, rated = groupInfo->isRated](World* /*world*/)
        {
            for (ObjectGuid guid : members)
            {
                Player* member = sObjectMgr.GetPlayer(guid);
                if (!member) continue;
                uint32 const queueSlot = member->AddBattleGroundQueueId(bgQueueTypeId);
                member->SetBattleGroundEntryPoint();
                WorldPacket data;
                sBattleGroundMgr.BuildBattleGroundStatusPacket(data, true, bgTypeId, clientInstanceId, rated, mapId, queueSlot, STATUS_WAIT_QUEUE, avgTime, 0, arenaType, TEAM_NONE);
                member->GetSession()->SendPacket(data);
            }
        });
        queue->ScheduleQueueUpdate(rating, type, bgQueueTypeId, bgTypeId, bracketId);
    });

    std::ostringstream note;
    note << "team=" << TeamName(r.botTeam) << " | group=" << r.groupId;
    if (isRated) note << " | arena_team=" << teamId << " | team_rating=" << rating;
    note << " | bots=";
    for (size_t i = 0; i < members.size(); ++i)
        if (Player* p = sObjectMgr.GetPlayer(members[i]))
            note << (i ? "," : "") << p->GetName() << "(" << AiFactory::GetPlayerSpecTab(p) << ")";
    Report(r, note.str());
    return true;
}

// ------------------------------------------------------------- tracking
bool ArenaTemplateMgr::HumanStillQueued(Request const& r) const
{
    Player* human = sObjectMgr.GetPlayer(ObjectGuid(r.queue.human));
    return human && !human->InBattleGround() &&
        human->InBattleGroundQueueForBattleGroundQueueType(BattleGroundQueueTypeId(r.queue.queueTypeId));
}

void ArenaTemplateMgr::LeaveQueue(Request& r)
{
    BattleGroundQueueTypeId const queue = BattleGroundQueueTypeId(r.queue.queueTypeId);
    for (Slot const& s : r.slots)
    {
        Player* p = Online(s.guid);
        if (!p || p->InBattleGround() || !p->InBattleGroundQueueForBattleGroundQueueType(queue)) continue;
        WorldPacket packet(CMSG_BATTLEFIELD_PORT, 20);
        packet << uint8(r.queue.arenaType) << uint8(0) << uint32(BATTLEGROUND_AA) << uint16(0x1F90) << uint8(0);
        p->GetSession()->HandleBattlefieldPortOpcode(packet);
    }
}

void ArenaTemplateMgr::TrackQueued(Request& r)
{
    BattleGroundQueueTypeId const queue = BattleGroundQueueTypeId(r.queue.queueTypeId);
    bool inArena = false, invited = false, queued = false, online = true, transit = false;
    for (Slot const& s : r.slots)
    {
        Player* p = Online(s.guid);
        // Before: if (!p) { online = false; continue; }
        if (!p)
        {
            Player* loaded = Loaded(s.guid);
            if (!loaded) { online = false; continue; }
            // Teleporting into the arena: the battleground id is set before the map transfer.
            if (loaded->InBattleGround()) { inArena = true; r.arenaInstance = loaded->GetBattleGroundId(); }
            else transit = true;
            continue;
        }
        if (p->InArena())
        {
            inArena = true;
            if (BattleGround* bg = p->GetBattleGround()) r.arenaInstance = bg->GetInstanceId();
        }
        if (p->IsInvitedForBattleGroundQueueType(queue)) invited = true;
        if (p->InBattleGroundQueueForBattleGroundQueueType(queue)) queued = true;
    }
    uint32 const waited = WorldTimer::getMSTimeDiff(r.stateSince, Now());
    if (inArena) { SetState(r, State::InArena, "arena=" + std::to_string(r.arenaInstance)); return; }
    // Before: if (invited) return;
    // The bot AI accepts through "bg status"/"bg status check"; a bot whose AI
    // misses both (stealthed rogue, 19 Oct 2026 Yesaem) is ported here.
    if (invited) { PortInvited(r); return; }
    if (transit) return;
    if (!online) { LeaveQueue(r); Finish(r, State::Finished, "bot_logged_out"); return; }
    if (!queued && waited > 5000) { Finish(r, State::Failed, "not_queued"); return; }
    if (!HumanStillQueued(r)) { LeaveQueue(r); Finish(r, State::Finished, "player_left"); return; }
    if (waited > TCfg().queueTimeoutSec * 1000) { LeaveQueue(r); Finish(r, State::Finished, "queue_timeout"); }
}

// Accepts a pending invitation for every slot still outside the arena, once the
// invite has been pending for a few seconds (the bot's own AI normally answers
// it within one tick). Same packet layout as LeaveQueue, with action = 1.
void ArenaTemplateMgr::PortInvited(Request& r)
{
    uint32 const now = Now();
    if (!r.inviteSeenAt) r.inviteSeenAt = now;
    if (WorldTimer::getMSTimeDiff(r.inviteSeenAt, now) < 4000) return;
    if (r.lastPortAttempt && WorldTimer::getMSTimeDiff(r.lastPortAttempt, now) < 3000) return;
    r.lastPortAttempt = now;
    BattleGroundQueueTypeId const queue = BattleGroundQueueTypeId(r.queue.queueTypeId);
    for (Slot const& s : r.slots)
    {
        Player* p = Online(s.guid);
        if (!p || !p->IsInWorld() || p->IsBeingTeleported() || p->InBattleGround() ||
            !p->IsInvitedForBattleGroundQueueType(queue)) continue;
        if (PlayerbotAI* ai = p->GetPlayerbotAI()) ai->Unmount();
        WorldPacket packet(CMSG_BATTLEFIELD_PORT, 20);
        packet << uint8(r.queue.arenaType) << uint8(0) << uint32(BATTLEGROUND_AA) << uint16(0x1F90) << uint8(1);
        p->GetSession()->HandleBattlefieldPortOpcode(packet);
        Report(r, std::string("forced_port bot=") + p->GetName());
    }
}

void ArenaTemplateMgr::TrackArena(Request& r)
{
    // A teammate who missed the invitation is still invited while the match runs.
    PortInvited(r);
    // Before: Online() only; a bot mid-transfer looked as if it had left the arena.
    for (Slot const& s : r.slots)
        if (Player* p = Loaded(s.guid))
            if (p->InBattleGround() || p->IsBeingTeleported()) { r.leftArenaAt = 0; return; }
    uint32 const now = Now();
    if (!r.leftArenaAt) r.leftArenaAt = now;
    // Give the battleground time to settle ratings before the bot team goes away.
    if (WorldTimer::getMSTimeDiff(r.leftArenaAt, now) >= 15000)
        Finish(r, State::Finished, "match_over");
}

void ArenaTemplateMgr::Finish(Request& r, State state, std::string const& result)
{
    if (r.state == State::Finished || r.state == State::Failed) return;
    if (r.groupId)
    {
        if (Group* group = sObjectMgr.GetGroupById(r.groupId))
        {
            bool ours = false;
            for (Slot const& s : r.slots)
                if (group->GetLeaderGuid() == ObjectGuid(HIGHGUID_PLAYER, s.guid)) ours = true;
            if (ours || !group->GetMembersCount())
            {
                group->Disband(true);
                sObjectMgr.RemoveGroup(group);
                delete group;
            }
        }
        r.groupId = 0;
    }
    if (r.arenaTeamId)
    {
        if (ArenaTeam* at = sObjectMgr.GetArenaTeamById(r.arenaTeamId))
        {
            at->Disband(nullptr);
            delete at;
        }
        r.arenaTeamId = 0;
    }
    {
        std::lock_guard<std::mutex> lock(guard);
        // Temporary bots stay reserved until DeleteTemporaryBots has removed them.
        for (Slot const& s : r.slots)
            if (!s.temporary) reserved.erase(s.guid);
        if (state == State::Failed && AP::AllowLegacyFallback(TCfg(), r.queue.arenaType)) handledQueues.erase(r.queue.queueTypeId);
    }
    for (Slot const& s : r.slots)
        if (s.temporary) pendingDeletes.emplace(s.guid, Now());
    r.result = result;
    SetState(r, state, "result=" + result);
}

// ------------------------------------------------------- temporary bots
bool ArenaTemplateMgr::CreateTemporaryBot(AP::SlotSpec const& spec, uint32_t team, uint32_t& guid)
{
    guid = 0;
    std::vector<uint8> races;
    for (uint8 race = 1; race < MAX_RACES; ++race)
        if (uint32(Player::TeamForRace(race)) == team && RandomPlayerbotFactory::isAvailableRace(spec.cls, race))
            races.push_back(race);
    if (races.empty()) return false;

    // Same path as `.bot create ... temporary=1`: a random-bot account (an overflow account is
    // created when needed and removed again once empty) and a 'temporary' event row, which
    // RandomPlayerbotFactory::CreateRandomBots deletes on the next boot if we never get to it.
    std::ostringstream params;
    params << "class=" << uint32(spec.cls) << " race=" << uint32(races[urand(0, uint32(races.size() - 1))])
           << " level=" << DEFAULT_MAX_LEVEL << " login=0 temporary=1";
    std::list<std::string> messages;
    ObjectGuid created;
    sRandomPlayerbotMgr.CreateBot(nullptr, params.str(), messages, created);
    // Before: also required sObjectMgr.GetPlayerAccountIdByGUID(created), but SaveToDB is
    // asynchronous, so the row was never there yet and every created bot counted as failed.
    if (created.IsEmpty())
    {
        std::ostringstream line;
        line << "event=template | state=temporary_create_failed | class=" << uint32(spec.cls) << " | reason=";
        for (std::string const& m : messages) line << m << ";";
        ArenaBrain::LogLine(line.str());
        sLog.outError("[ArenaTemplate] %s", line.str().c_str());
        return false;
    }
    guid = created.GetCounter();
    // Mark it as already randomized so the random-bot manager's periodic update never
    // re-rolls (gear/teleport) it between PrepareStep and the queue; PrepareStep does that.
    sRandomPlayerbotMgr.SetValue(guid, "randomize", 1);
    {
        std::lock_guard<std::mutex> lock(guard);
        reserved.insert(guid);
    }
    return true;
}

void ArenaTemplateMgr::DeleteTemporaryBots()
{
    uint32 const now = Now();
    for (auto it = pendingDeletes.begin(); it != pendingDeletes.end();)
    {
        uint32 const guidLow = it->first;
        ObjectGuid const guid(HIGHGUID_PLAYER, guidLow);
        uint32 const waited = WorldTimer::getMSTimeDiff(it->second, now);
        // Before: Player* p = Online(guidLow);
        Player* p = Loaded(guidLow);
        if (p)
        {
            // Before: if (p->IsBeingTeleported() || (p->InBattleGround() && waited < 120000)) { ++it; continue; }
            // 7 Nov 2026 (17940495014351317/6): a request closed early ("bot_logged_out" during the arena
            // teleport) deleted both template bots 2 minutes later, mid-match, while they were alive and
            // fighting. Never remove a temporary bot from an arena that is still running; after the match
            // (or 30 minutes as a safety cap) it is logged out and deleted as before.
            BattleGround* bg = p->GetBattleGround();
            bool const matchRunning = bg && bg->GetStatus() != STATUS_WAIT_LEAVE;
            if (!p->IsInWorld() || p->IsBeingTeleported() ||
                (p->InBattleGround() && (matchRunning ? waited < 30u * 60000u : waited < 120000u))) { ++it; continue; }
            if (!sRandomPlayerbotMgr.GetPlayerBot(guidLow))
            {
                // Not ours to log out (another holder took it): leave the character to the boot cleanup.
                sLog.outError("[ArenaTemplate] temporary bot %u is online under another holder; left for boot cleanup", guidLow);
                it = pendingDeletes.erase(it);
                continue;
            }
            if (p->GetGroup()) p->RemoveFromGroup();
            sRandomPlayerbotMgr.LogoutPlayerBot(guidLow);
            if (Online(guidLow)) { ++it; continue; }   // logout still pending; retry next tick
        }
        // Stop the random-bot manager from trying to log the deleted character back in.
        sRandomPlayerbotMgr.SetValue(guidLow, "add", 0);
        sRandomPlayerbotMgr.SetValue(guidLow, "login", 0);
        sRandomPlayerbotMgr.DeleteBot(guid, true);
        CharacterDatabase.PExecute("DELETE FROM ai_playerbot_random_bots WHERE bot = %u", guidLow);
        {
            std::lock_guard<std::mutex> lock(guard);
            reserved.erase(guidLow);
        }
        std::ostringstream line;
        line << "event=template | state=temporary_deleted | guid=" << guidLow;
        ArenaBrain::LogLine(line.str());
        if (sPlayerbotAIConfig.arenaPlayerQueueDebug)
            sLog.outString("[ArenaTemplate] %s", line.str().c_str());
        it = pendingDeletes.erase(it);
    }
}
