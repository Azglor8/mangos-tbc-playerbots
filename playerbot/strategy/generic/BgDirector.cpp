#include "playerbot/playerbot.h"
#include "BgDirector.h"
#include "playerbot/ServerFacade.h"
#include "BattleGround/BattleGround.h"
#include "BattleGround/BattleGroundMgr.h"
#include "BattleGround/BattleGroundWS.h"
#include "BattleGround/BattleGroundAB.h"
#include "BattleGround/BattleGroundAV.h"
#ifndef MANGOSBOT_ZERO
#include "BattleGround/BattleGroundEY.h"
#endif

using namespace ai;
namespace BP = ai::BgPolicy;

namespace
{
    constexpr uint32 kCaptureBannerSpell = 21651;       // node / banner capture channel

    // Flag auras: Silverwing / Warsong (WSG) and Netherstorm (EotS) flags.
    inline bool CarriesFlag(Unit const* u)
    {
        return u && (u->HasAura(23333) || u->HasAura(23335) || u->HasAura(34976));
    }

    inline BP::DirectorConfig const& Cfg() { return sPlayerbotAIConfig.bgDirector; }

    inline BattleGround* ActiveBg(Player* bot, BP::Kind& kind)
    {
        kind = BP::Kind::None;
        if (!bot || !Cfg().enabled || !bot->InBattleGround()) return nullptr;
        BattleGround* bg = bot->GetBattleGround();
        if (!bg || bg->IsArena() || bg->GetStatus() != STATUS_IN_PROGRESS) return nullptr;
        switch (bg->GetTypeId())
        {
            case BATTLEGROUND_WS: kind = BP::Kind::Warsong; break;
            case BATTLEGROUND_AB: kind = BP::Kind::Arathi; break;
            case BATTLEGROUND_AV: kind = BP::Kind::Alterac; break;
#ifndef MANGOSBOT_ZERO
            case BATTLEGROUND_EY: kind = BP::Kind::Eye; break;
#endif
            default: return nullptr;
        }
        return bg;
    }

    inline int TeamIdx(Player const* p) { return p->GetTeam() == ALLIANCE ? 0 : 1; }
    inline uint64_t Raw(ObjectGuid const& g) { return g.GetRawValue(); }

    BP::Role RoleOf(Player* p)
    {
        if (PlayerbotAI::IsHeal(p, false)) return BP::Role::Heal;
        if (PlayerbotAI::IsTank(p, false)) return BP::Role::Tank;
        PlayerbotAI* ai = p->GetPlayerbotAI();
        if (ai && ai->IsRanged(p, false)) return BP::Role::Ranged;
        return BP::Role::Melee;
    }

    // Owner of core node `id` relative to team index `teamIdx` (0 = Alliance). dead = burned AV tower.
    void ReadNode(BattleGround* bg, BP::Kind kind, int id, int teamIdx, BP::Owner& owner, bool& dead)
    {
        owner = BP::Owner::Neutral;
        dead = false;
        bool ally = false, horde = false;
        switch (kind)
        {
            case BP::Kind::Arathi:
                ally = bg->IsActiveEvent(uint8(id), BG_AB_NODE_STATUS_ALLY_OCCUPIED) || bg->IsActiveEvent(uint8(id), BG_AB_NODE_STATUS_ALLY_CONTESTED);
                horde = bg->IsActiveEvent(uint8(id), BG_AB_NODE_STATUS_HORDE_OCCUPIED) || bg->IsActiveEvent(uint8(id), BG_AB_NODE_STATUS_HORDE_CONTESTED);
                break;
            case BP::Kind::Alterac:
            {
                bool const allyOcc = bg->IsActiveEvent(uint8(id), BG_AV_NODE_STATUS_ALLY_OCCUPIED);
                bool const allyCon = bg->IsActiveEvent(uint8(id), BG_AV_NODE_STATUS_ALLY_CONTESTED);
                bool const hordeOcc = bg->IsActiveEvent(uint8(id), BG_AV_NODE_STATUS_HORDE_OCCUPIED);
                bool const hordeCon = bg->IsActiveEvent(uint8(id), BG_AV_NODE_STATUS_HORDE_CONTESTED);
                ally = allyOcc || allyCon;
                horde = hordeOcc || hordeCon;
                // Assaulting a tower or bunker destroys it for good.
                if (BP::Objectives(kind)[size_t(id)].tower && (allyCon || hordeCon)) dead = true;
                break;
            }
#ifndef MANGOSBOT_ZERO
            case BP::Kind::Eye:
                if (id == 4)
                {
                    // Centre flag: a node-less objective, dead while it is not lying there to be picked up.
                    GameObject* go = bg->GetBgMap()->GetGameObject(bg->GetSingleGameObjectGuid(EY_EVENT_CAPTURE_FLAG, EY_EVENT2_FLAG_CENTER));
                    dead = !go || !go->IsSpawned();
                    return;
                }
                ally = bg->IsActiveEvent(uint8(id), TEAM_INDEX_ALLIANCE);
                horde = bg->IsActiveEvent(uint8(id), TEAM_INDEX_HORDE);
                break;
#endif
            default:
                return;
        }
        if (ally) owner = teamIdx == 0 ? BP::Owner::Us : BP::Owner::Enemy;
        else if (horde) owner = teamIdx == 1 ? BP::Owner::Us : BP::Owner::Enemy;
    }

    int32 ReadVar(BattleGround* bg, uint32 id) { return bg->GetBgMap()->GetVariableManager().GetVariable(id); }
}

BgDirector& BgDirector::Get()
{
    static BgDirector instance;
    return instance;
}

BgDirector::Instance* BgDirector::Touch(BattleGround* bg, uint32_t nowMs)
{
    // Drop state of battlegrounds nobody has asked about for two minutes.
    for (auto it = instances.begin(); it != instances.end();)
        it = (nowMs - it->second.touchedMs > 120000 && it->first != bg) ? instances.erase(it) : std::next(it);

    uint32_t const elapsed = bg->GetStartTime();
    Instance& in = instances[bg];
    // A reused address or a restarted match shows up as a new instance id or a clock that went backwards.
    if (in.kind == BP::Kind::None || in.instanceId != bg->GetInstanceId() || elapsed < in.lastElapsed)
    {
        in = Instance();
        in.instanceId = bg->GetInstanceId();
    }
    in.lastElapsed = elapsed;
    in.touchedMs = nowMs;
    return &in;
}

void BgDirector::TickTeam(BattleGround* bg, Instance& in, int teamIdx, uint32_t elapsedMs)
{
    BP::DirectorConfig const& cfg = Cfg();
    BP::Params const& prm = cfg.params;
    BP::Kind const kind = in.kind;
    Team const team = teamIdx == 0 ? ALLIANCE : HORDE;

    float homeX = 0.f, homeY = 0.f, homeZ = 0.f, homeO = 0.f;
    bg->GetTeamStartLoc(team, homeX, homeY, homeZ, homeO);

    // ---- objectives
    auto const& defs = BP::Objectives(kind);
    std::vector<BP::ObjIn> objs;
    int ours = 0, theirs = 0;
    int enemyLiveTowers = 0;
    for (BP::ObjectiveDef const& d : defs)
    {
        BP::ObjIn o;
        o.id = d.id; o.x = d.x; o.y = d.y;
        if (kind == BP::Kind::Warsong)
            o.owner = (d.home == BP::Side::Alliance) == (teamIdx == 0) ? BP::Owner::Us : BP::Owner::Enemy;
        else
            ReadNode(bg, kind, d.id, teamIdx, o.owner, o.dead);
        BP::StagingPoint(o.x, o.y, homeX, homeY, prm.stageBackoff, o.stageX, o.stageY);
        if (kind != BP::Kind::Warsong && !d.flag && !o.dead)
        {
            if (o.owner == BP::Owner::Us) ++ours;
            else if (o.owner == BP::Owner::Enemy) ++theirs;
        }
        if (kind == BP::Kind::Alterac && d.tower && o.owner == BP::Owner::Enemy && !o.dead) ++enemyLiveTowers;
        objs.push_back(o);
    }

    // ---- census
    std::vector<BP::BotIn> bots;
    BP::FlagIn flags;
    Player* ourFcPlayer = nullptr;
    for (auto const& entry : bg->GetPlayers())
    {
        Player* p = sObjectMgr.GetPlayer(entry.first);
        if (!p || !p->IsInWorld() || p->GetMapId() != bg->GetMapId() || !p->IsAlive()) continue;
        bool const mine = entry.second.playerTeam == team;
        bool const fc = CarriesFlag(p);
        float const px = p->GetPositionX(), py = p->GetPositionY();
        for (BP::ObjIn& o : objs)
        {
            if (BP::Dist2(px, py, o.x, o.y) > prm.nearRadius) continue;
            if (mine) ++o.friendlyNear;
            else { ++o.enemyNear; o.enemySeen = true; o.lastEnemySeenMs = elapsedMs; }
        }
        if (fc)
        {
            if (mine) { flags.ourAlive = true; flags.ourX = px; flags.ourY = py; ourFcPlayer = p; }
            else { flags.enemyAlive = true; flags.enemyX = px; flags.enemyY = py; }
        }
        if (!mine) continue;
        BP::BotIn b;
        b.key = Raw(p->GetObjectGuid());
        b.human = p->GetPlayerbotAI() == nullptr;
        b.isFc = fc;
        b.inCombat = p->IsInCombat();
        b.role = b.human ? BP::Role::Melee : RoleOf(p);
        b.x = px; b.y = py;
        bots.push_back(b);
    }
    // Dead teammates keep their post until they respawn; add them back from the previous assignments.
    for (auto const& kv : in.team[teamIdx].assign)
    {
        bool present = false;
        for (BP::BotIn const& b : bots) if (b.key == kv.first) { present = true; break; }
        if (present) continue;
        Player* p = sObjectMgr.GetPlayer(ObjectGuid(kv.first));
        if (!p || p->IsAlive() || !p->GetBattleGround() || p->GetBattleGround() != bg) continue;
        BP::BotIn b;
        b.key = kv.first; b.alive = false; b.human = p->GetPlayerbotAI() == nullptr;
        b.role = b.human ? BP::Role::Melee : RoleOf(p);
        b.x = p->GetPositionX(); b.y = p->GetPositionY();
        bots.push_back(b);
    }

    // WSG: while we hold their flag the enemy flag room is not worth assaulting.
    if (kind == BP::Kind::Warsong && flags.ourAlive)
        for (BP::ObjIn& o : objs)
            if (o.owner == BP::Owner::Enemy) o.dead = true;

    // ---- score / posture
    float scoreDiff = 0.f;
    int32 ourScore = 0, theirScore = 0;
    switch (kind)
    {
        case BP::Kind::Warsong:
            ourScore = ReadVar(bg, teamIdx == 0 ? BG_WS_STATE_CAPTURES_ALLIANCE : BG_WS_STATE_CAPTURES_HORDE);
            theirScore = ReadVar(bg, teamIdx == 0 ? BG_WS_STATE_CAPTURES_HORDE : BG_WS_STATE_CAPTURES_ALLIANCE);
            break;
        case BP::Kind::Arathi:
            ourScore = ReadVar(bg, teamIdx == 0 ? BG_AB_OP_RESOURCES_ALLY : BG_AB_OP_RESOURCES_HORDE);
            theirScore = ReadVar(bg, teamIdx == 0 ? BG_AB_OP_RESOURCES_HORDE : BG_AB_OP_RESOURCES_ALLY);
            break;
#ifndef MANGOSBOT_ZERO
        case BP::Kind::Eye:
            ourScore = ReadVar(bg, teamIdx == 0 ? WORLD_STATE_EY_RESOURCES_ALLIANCE : WORLD_STATE_EY_RESOURCES_HORDE);
            theirScore = ReadVar(bg, teamIdx == 0 ? WORLD_STATE_EY_RESOURCES_HORDE : WORLD_STATE_EY_RESOURCES_ALLIANCE);
            break;
#endif
        default: break;                          // AV: objective margin only
    }
    scoreDiff = float(ourScore - theirScore);
    BP::TeamState& ts = in.team[teamIdx];
    BP::ComputePosture(ts, scoreDiff, BP::MarginFor(prm, kind), ours - theirs, elapsedMs, prm.openingMs);

    BP::Tick(ts, bots, objs, flags, prm, elapsedMs);

    // ---- publish
    bool const endgame = kind == BP::Kind::Alterac && BP::AvEndgameActive(enemyLiveTowers, prm.avEndgameTowers);
    auto& pub = in.published[teamIdx];
    pub.clear();
    in.anchors[teamIdx].clear();
    float const mapZ = homeZ;
    for (auto const& kv : ts.assign)
    {
        BP::Assignment const& a = kv.second;
        if (a.job == BP::Job::None || a.job == BP::Job::Roam) continue;
        if (endgame && a.job != BP::Job::Guard && a.job != BP::Job::Reinforce) continue;
        Directed d;
        d.a = a;
        d.x = a.x; d.y = a.y;
        d.z = mapZ;
        d.mapId = bg->GetMapId();
        if (a.objectiveId >= 0 && size_t(a.objectiveId) < defs.size()) d.z = defs[size_t(a.objectiveId)].z;
        else if (a.job == BP::Job::EscortFc && ourFcPlayer) d.z = ourFcPlayer->GetPositionZ();
        d.anchorGroup = a.squadId >= 0 ? a.squadId : -(a.objectiveId + 10);
        pub[kv.first] = d;
    }
    // Squad / post anchors: the lowest-key living melee or tank, else any living member.
    for (auto const& kv : pub)
    {
        int const group = kv.second.anchorGroup;
        BP::Role role = BP::Role::Melee;
        bool alive = false;
        for (BP::BotIn const& b : bots) if (b.key == kv.first) { role = b.role; alive = b.alive; break; }
        if (!alive) continue;
        bool const preferred = role == BP::Role::Melee || role == BP::Role::Tank;
        auto it = in.anchors[teamIdx].find(group);
        if (it == in.anchors[teamIdx].end()) { if (preferred) in.anchors[teamIdx][group] = kv.first; }
    }
    for (auto const& kv : pub)
        if (!in.anchors[teamIdx].count(kv.second.anchorGroup))
        {
            for (BP::BotIn const& b : bots) if (b.key == kv.first && b.alive) { in.anchors[teamIdx][kv.second.anchorGroup] = kv.first; break; }
        }

    if (cfg.log)
    {
        int guards = 0, assault = 0, flagJobs = 0;
        for (auto const& kv : pub)
        {
            if (kv.second.a.job == BP::Job::Guard || kv.second.a.job == BP::Job::Reinforce) ++guards;
            else if (kv.second.a.job == BP::Job::Assault) ++assault;
            else ++flagJobs;
        }
        sLog.outBasic("[BgDirector] bg=%u team=%s posture=%d score=%d:%d nodes=%d:%d directed=%u guards=%d assault=%d flag=%d squads=%u%s",
            bg->GetInstanceId(), teamIdx == 0 ? "A" : "H", int(ts.posture), ourScore, theirScore, ours, theirs,
            uint32(pub.size()), guards, assault, flagJobs, uint32(ts.squads.size()), endgame ? " endgame" : "");
    }
}

bool BgDirector::GetDirected(Player* bot, Directed& out)
{
    BP::Kind kind;
    BattleGround* bg = ActiveBg(bot, kind);
    if (!bg || CarriesFlag(bot)) return false;

    uint32_t const now = WorldTimer::getMSTime();
    std::lock_guard<std::mutex> lock(mutex);
    Instance* in = Touch(bg, now);
    in->kind = kind;
    int const idx = TeamIdx(bot);
    uint32_t const elapsed = bg->GetStartTime();
    if (in->lastTickMs[idx] == 0 || now - in->lastTickMs[idx] >= Cfg().tickMs)
    {
        in->lastTickMs[idx] = now;
        TickTeam(bg, *in, idx, elapsed);
    }
    auto it = in->published[idx].find(Raw(bot->GetObjectGuid()));
    if (it == in->published[idx].end()) return false;
    out = it->second;
    return true;
}

bool BgDirector::IsDirected(Player* bot)
{
    Directed d;
    return GetDirected(bot, d);
}

Player* BgDirector::AnchorOf(Player* bot)
{
    BP::Kind kind;
    BattleGround* bg = ActiveBg(bot, kind);
    if (!bg) return nullptr;
    std::lock_guard<std::mutex> lock(mutex);
    auto instIt = instances.find(bg);
    if (instIt == instances.end()) return nullptr;
    Instance& in = instIt->second;
    int const idx = TeamIdx(bot);
    auto pit = in.published[idx].find(Raw(bot->GetObjectGuid()));
    if (pit == in.published[idx].end()) return nullptr;
    auto ait = in.anchors[idx].find(pit->second.anchorGroup);
    if (ait == in.anchors[idx].end() || ait->second == Raw(bot->GetObjectGuid())) return nullptr;
    Player* anchor = sObjectMgr.GetPlayer(ObjectGuid(ait->second));
    return anchor && anchor->IsAlive() && anchor->GetMapId() == bot->GetMapId() ? anchor : nullptr;
}

Player* BgDirector::SquadAnchor(Player* bot) { return AnchorOf(bot); }

uint64_t BgDirector::TeamHint(Player* bot)
{
    BP::Kind kind;
    BattleGround* bg = ActiveBg(bot, kind);
    if (!bg) return 0;
    uint32_t const now = WorldTimer::getMSTime();
    std::lock_guard<std::mutex> lock(mutex);
    auto instIt = instances.find(bg);
    if (instIt == instances.end()) return 0;
    auto& hints = instIt->second.hints[TeamIdx(bot)];
    uint64_t best = 0; uint32_t bestCount = 0;
    for (auto it = hints.begin(); it != hints.end();)
    {
        if (now - it->second.lastMs > 5000) { it = hints.erase(it); continue; }
        if (it->second.count > bestCount) { bestCount = it->second.count; best = it->first; }
        ++it;
    }
    return best;
}

void BgDirector::ReportKillPick(Player* bot, Unit* target)
{
    BP::Kind kind;
    BattleGround* bg = ActiveBg(bot, kind);
    if (!bg || !target) return;
    uint32_t const now = WorldTimer::getMSTime();
    std::lock_guard<std::mutex> lock(mutex);
    auto instIt = instances.find(bg);
    if (instIt == instances.end()) return;
    Hint& h = instIt->second.hints[TeamIdx(bot)][Raw(target->GetObjectGuid())];
    h.count = now - h.lastMs > 5000 ? 1 : h.count + 1;
    h.lastMs = now;
}

// ------------------------------------------------------------------ combat seams

bool BgDirector::Active(PlayerbotAI* ai)
{
    BP::Kind kind;
    return ai && ActiveBg(ai->GetBot(), kind) != nullptr;
}

bool BgDirector::RetargetReady(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    Unit* victim = bot->GetVictim();
    if (!victim || !victim->IsAlive()) return true;
    uint32_t const now = WorldTimer::getMSTime();
    auto& inst = Get();
    std::lock_guard<std::mutex> lock(inst.mutex);
    auto it = inst.lastRetargetMs.find(Raw(bot->GetObjectGuid()));
    return BP::RetargetAllowed(now, it == inst.lastRetargetMs.end() ? 0 : it->second, Cfg().retargetCooldownMs);
}

void BgDirector::NoteRetarget(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai->GetBot();
    auto& inst = Get();
    {
        std::lock_guard<std::mutex> lock(inst.mutex);
        inst.lastRetargetMs[Raw(bot->GetObjectGuid())] = WorldTimer::getMSTime();
    }
    inst.ReportKillPick(bot, target);
}

Unit* BgDirector::PickKillTarget(PlayerbotAI* ai)
{
    if (!Cfg().killRank || !Active(ai)) return nullptr;
    Player* bot = ai->GetBot();
    // Healers heal; they never join the kill focus.
    if (ai->ContainsStrategy(STRATEGY_TYPE_HEAL)) return nullptr;

    AiObjectContext* context = ai->GetAiObjectContext();
    std::list<ObjectGuid> enemies = AI_VALUE(std::list<ObjectGuid>, "enemy player targets");
    if (enemies.empty()) return nullptr;

    BP::RankParams rank = Cfg().rank;
    bool const meleeBot = !ai->IsRanged(bot, false);
    rank.healerMaxDist = BP::HealerReach(rank, meleeBot);

    Unit* teamFc = AI_VALUE(Unit*, "team flag carrier");
    uint64_t const hint = sBgDirector.TeamHint(bot);

    struct Entry { Unit* unit; BP::Cand cand; };
    std::vector<Entry> entries;
    int attackersOnMe = 0;
    for (ObjectGuid const& guid : enemies)
    {
        Unit* u = ai->GetUnit(guid);
        if (!u || !u->IsAlive() || !u->IsPlayer() || u->GetMapId() != bot->GetMapId()) continue;
        if (u->GetVictim() == bot) ++attackersOnMe;
        BP::Cand c;
        c.isFc = CarriesFlag(u);
        Spell* channel = u->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
        c.capturing = channel && channel->m_spellInfo && channel->m_spellInfo->Id == kCaptureBannerSpell;
        c.attackingMe = u->GetVictim() == bot;
        Player* pl = static_cast<Player*>(u);
        c.healer = PlayerbotAI::IsHeal(pl, false);
        float const dz = std::fabs(u->GetPositionZ() - bot->GetPositionZ());
        c.unreachable = dz > 15.f || !bot->IsWithinLOSInMap(u);
        c.hpPct = u->GetHealthPercent();
        c.dist = sServerFacade.GetDistance2d(bot, u);
        Unit* victim = u->GetVictim();
        if (victim)
        {
            if (teamFc && victim == teamFc) c.attacksProtectee = true;
            else if (victim->IsPlayer() && victim != bot && static_cast<Player*>(victim)->GetTeam() == bot->GetTeam() &&
                PlayerbotAI::IsHeal(static_cast<Player*>(victim), false)) c.attacksProtectee = true;
        }
        c.isHint = hint && Raw(u->GetObjectGuid()) == hint;
        c.isVictim = bot->GetVictim() == u;
        bool const tierOne = c.isFc || c.capturing;
        if (!tierOne && c.dist > Cfg().engageRange) continue;
        entries.push_back({u, c});
    }
    if (entries.empty()) return nullptr;
    rank.underPressure = BP::UnderPressure(rank, attackersOnMe, bot->GetHealthPercent());

    std::vector<BP::Cand> cands;
    for (Entry const& e : entries) cands.push_back(e.cand);
    int const best = BP::Best(cands, rank);
    return best < 0 ? nullptr : entries[size_t(best)].unit;
}

Unit* BgDirector::PickPeelTarget(PlayerbotAI* ai)
{
    if (!Cfg().peel || !Active(ai)) return nullptr;
    Player* bot = ai->GetBot();
    if (ai->ContainsStrategy(STRATEGY_TYPE_HEAL) || ai->IsRanged(bot, false)) return nullptr;

    AiObjectContext* context = ai->GetAiObjectContext();
    std::list<ObjectGuid> enemies = AI_VALUE(std::list<ObjectGuid>, "enemy player targets");
    Unit* teamFc = AI_VALUE(Unit*, "team flag carrier");
    Unit* best = nullptr;
    float bestDist = 1e9f;
    for (ObjectGuid const& guid : enemies)
    {
        Unit* u = ai->GetUnit(guid);
        if (!u || !u->IsAlive() || !u->IsPlayer()) continue;
        Unit* victim = u->GetVictim();
        if (!victim || victim == bot) continue;
        bool attacksProtectee = (teamFc && victim == teamFc) ||
            (victim->IsPlayer() && static_cast<Player*>(victim)->GetTeam() == bot->GetTeam() &&
             PlayerbotAI::IsHeal(static_cast<Player*>(victim), false));
        float const dist = sServerFacade.GetDistance2d(bot, u);
        bool const attackerMelee = !ai->IsRanged(static_cast<Player*>(u), false);
        if (!BP::PeelEligible(dist, attackerMelee, attacksProtectee)) continue;
        if (dist < bestDist) { bestDist = dist; best = u; }
    }
    return best;
}

Player* BgDirector::HealerFollowAnchor(PlayerbotAI* ai)
{
    if (!Cfg().healerFollow || !Active(ai)) return nullptr;
    Player* bot = ai->GetBot();
    if (!ai->ContainsStrategy(STRATEGY_TYPE_HEAL)) return nullptr;
    Player* anchor = sBgDirector.SquadAnchor(bot);
    if (!anchor) return nullptr;
    return BP::HealerNeedsFollow(sServerFacade.GetDistance2d(bot, anchor)) ? anchor : nullptr;
}

bool BgDirector::OwnsVictim(PlayerbotAI* ai)
{
    if (!Cfg().killRank || !Active(ai)) return false;
    Unit* victim = ai->GetBot()->GetVictim();
    if (!victim) return false;
    Unit* pick = PickKillTarget(ai);
    return pick && pick == victim;
}
