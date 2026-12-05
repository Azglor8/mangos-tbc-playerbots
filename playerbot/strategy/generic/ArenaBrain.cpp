#include "playerbot/playerbot.h"
#include "ArenaBrain.h"
#include "ArenaDecisionTrace.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/ChatHelper.h"
#include "playerbot/AiFactory.h"
#include "BattleGround/BattleGround.h"
#include "Spells/SpellMgr.h"
#include "Entities/Pet.h"
#include "Entities/Totem.h"
#include "AI/BaseAI/UnitAI.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSpline.h"
#include "playerbot/strategy/values/LastMovementValue.h"
#ifdef CMANGOS
#include "Arena/ArenaTeam.h"
#endif
#ifdef MANGOS
#include "ArenaTeam.h"
#endif
#include <cstring>
#include <chrono>
#include <array>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <iomanip>
#include <unordered_map>
#include <unordered_set>

using namespace ai;
namespace AP = ai::ArenaPolicy;

namespace
{
    // ------------------------------------------------------------ basics
    uint32 Now() { return WorldTimer::getMSTime(); }
    uint64 Raw(ObjectGuid g) { return g.GetRawValue(); }
    AP::BrainConfig const& Cfg() { return sPlayerbotAIConfig.arenaBrain; }
    bool IsHuman(Player* p) { return p && (!p->GetPlayerbotAI() || p->GetPlayerbotAI()->IsRealPlayer()); }
    bool IsHealer(Player* p) { return p && PlayerbotAI::IsHeal(p, true); }
    bool IsMeleeClass(Player* p)
    {
        if (!p) return false;
        switch (p->getClass())
        {
            case CLASS_WARRIOR: case CLASS_ROGUE: return true;
            case CLASS_PALADIN: return !IsHealer(p);
            case CLASS_SHAMAN: return !IsHealer(p) && AiFactory::GetPlayerSpecTab(p) == 1;
            case CLASS_DRUID: return !IsHealer(p) && AiFactory::GetPlayerSpecTab(p) == 1;
            default: return false;
        }
    }
    bool IsWeaponUser(Player* p)
    {
        if (!p) return false;
        switch (p->getClass())
        {
            case CLASS_WARRIOR: case CLASS_ROGUE: case CLASS_HUNTER: return true;
            case CLASS_PALADIN: return !IsHealer(p);
            case CLASS_SHAMAN: return !IsHealer(p) && AiFactory::GetPlayerSpecTab(p) == 1;
            default: return false;
        }
    }
    int ArmorClass(Player* p)
    {
        switch (p->getClass())
        {
            case CLASS_MAGE: case CLASS_PRIEST: case CLASS_WARLOCK: return 0;
            case CLASS_ROGUE: case CLASS_DRUID: return 1;
            case CLASS_HUNTER: case CLASS_SHAMAN: return 2;
            default: return 3;
        }
    }
    std::string Fmt(float v) { std::ostringstream o; o << std::fixed << std::setprecision(2) << v; return o.str(); }
    std::string Name(Unit const* u) { return u ? u->GetName() : "-"; }

    // ------------------------------------------------------ aura groups
    // Resolved by name (every rank / variant) through ChatHelper's spell index.
    struct AuraGroup
    {
        std::unordered_set<uint32> ids;
        explicit AuraGroup(std::initializer_list<char const*> names)
        {
            for (char const* n : names)
                for (uint32 id : ChatHelper::SpellIds(n)) ids.insert(id);
        }
        bool On(Unit const* u) const
        {
            if (!u) return false;
            for (auto const& kv : u->GetSpellAuraHolderMap())
                if (kv.second && !kv.second->IsDeleted() && ids.count(kv.second->GetSpellProto()->Id)) return true;
            return false;
        }
    };
    AuraGroup const& ImmuneAll() { static AuraGroup g{"divine shield", "ice block", "cyclone", "banish"}; return g; }
    AuraGroup const& ImmunePhysical() { static AuraGroup g{"blessing of protection"}; return g; }
    AuraGroup const& ImmuneMagic() { static AuraGroup g{"cloak of shadows", "spell reflection", "grounding totem effect"}; return g; }
    AuraGroup const& Defensive()
    {
        static AuraGroup g{"evasion", "pain suppression", "shield wall", "barkskin", "divine protection", "deterrence",
            "blessing of sacrifice", "retaliation"};
        return g;
    }
    AuraGroup const& BurstAura()
    {
        static AuraGroup g{"recklessness", "death wish", "avenging wrath", "icy veins", "arcane power", "combustion",
            "power infusion", "adrenaline rush", "blade flurry", "cold blood", "bestial wrath", "the beast within",
            "rapid fire", "bloodlust", "heroism", "elemental mastery", "berserking", "blood fury"};
        return g;
    }
    AuraGroup const& CycloneBanish() { static AuraGroup g{"cyclone", "banish"}; return g; }
    AuraGroup const& WarlockCurses()
    {
        static AuraGroup g{"curse of agony", "curse of exhaustion", "curse of tongues", "curse of the elements",
            "curse of recklessness", "curse of weakness", "curse of doom"};
        return g;
    }
    // Control a caster can hold on one target at a time (19 Oct 2026, third review).
    bool LimitedCc(char const* name)
    {
        return !strcmp(name, "polymorph") || !strcmp(name, "fear") || !strcmp(name, "hibernate") || !strcmp(name, "banish");
    }
    AuraGroup const& LimitedCcGroup(char const* name)
    {
        static AuraGroup const poly{"polymorph"}, fear{"fear"}, hibernate{"hibernate"}, banish{"banish"};
        if (!strcmp(name, "polymorph")) return poly;
        if (!strcmp(name, "fear")) return fear;
        if (!strcmp(name, "hibernate")) return hibernate;
        return banish;
    }
    // An aura from this group applied by `caster` (our own DoT/curse, not a teammate's).
    bool OwnAuraOn(Unit const* u, AuraGroup const& g, ObjectGuid caster)
    {
        if (!u) return false;
        for (auto const& kv : u->GetSpellAuraHolderMap())
            if (kv.second && !kv.second->IsDeleted() && kv.second->GetCasterGuid() == caster &&
                g.ids.count(kv.second->GetSpellProto()->Id)) return true;
        return false;
    }
    AuraGroup const& PurgeablePriorityBuff()
    {
        static AuraGroup g{"blessing of protection", "blessing of freedom", "blessing of sacrifice",
            "power word: shield", "ice barrier", "mana shield", "innervate", "nature's swiftness",
            "presence of mind", "arcane power", "icy veins", "combustion", "bloodlust", "heroism",
            "power infusion", "divine favor", "earth shield", "fel domination", "prayer of mending", "fear ward"};
        return g;
    }
    AuraGroup const& PurgeableSecondaryBuff()
    {
        static AuraGroup g{"regrowth", "rejuvenation", "lifebloom", "renew", "blessing of kings",
            "blessing of might", "blessing of wisdom", "mark of the wild", "gift of the wild",
            "arcane intellect", "arcane brilliance", "power word: fortitude", "prayer of fortitude",
            "divine spirit", "shadow protection", "thorns"};
        return g;
    }
    bool HasDispelableMagicBuff(Unit const* u, bool priorityOnly, std::string* buffName = nullptr)
    {
        if (!u) return false;
        for (auto const& kv : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = kv.second;
            if (!h || h->IsDeleted() || !h->IsPositive() || h->IsPassive()) continue;
            SpellEntry const* info = h->GetSpellProto();
            if (!info || info->Dispel != DISPEL_MAGIC) continue;
            if (PurgeablePriorityBuff().ids.count(info->Id))
            {
                if (buffName) *buffName = info->SpellName[0];
                return true;
            }
        }
        if (priorityOnly) return false;
        for (auto const& kv : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = kv.second;
            if (!h || h->IsDeleted() || !h->IsPositive() || h->IsPassive()) continue;
            SpellEntry const* info = h->GetSpellProto();
            if (!info || info->Dispel != DISPEL_MAGIC) continue;
            if (PurgeableSecondaryBuff().ids.count(info->Id))
            {
                if (buffName) *buffName = info->SpellName[0];
                return true;
            }
        }
        return false;
    }

    bool HardCcAura(SpellEntry const* info)
    {
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (info->Effect[i] != SPELL_EFFECT_APPLY_AURA) continue;
            switch (info->EffectApplyAuraName[i])
            {
                case SPELL_AURA_MOD_STUN: case SPELL_AURA_MOD_FEAR: case SPELL_AURA_MOD_CONFUSE:
                case SPELL_AURA_MOD_CHARM: case SPELL_AURA_MOD_POSSESS:
                    return true;
                default: break;
            }
        }
        return false;
    }
    bool SilenceAura(SpellEntry const* info)
    {
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (info->Effect[i] == SPELL_EFFECT_APPLY_AURA &&
                (info->EffectApplyAuraName[i] == SPELL_AURA_MOD_SILENCE || info->EffectApplyAuraName[i] == SPELL_AURA_MOD_PACIFY_SILENCE))
                return true;
        return false;
    }
    // Longest loss-of-control left on a unit; silences count for casters/healers.
    uint32 ControlRemainingMs(Unit const* u, bool includeSilence)
    {
        uint32 best = 0;
        if (!u) return 0;
        for (auto const& kv : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = kv.second;
            if (!h || h->IsDeleted() || h->IsPositive()) continue;
            SpellEntry const* info = h->GetSpellProto();
            bool const cc = HardCcAura(info) || CycloneBanish().ids.count(info->Id) || (includeSilence && SilenceAura(info));
            if (cc && h->GetAuraDuration() > 0) best = std::max(best, uint32(h->GetAuraDuration()));
        }
        return best;
    }

    // ------------------------------------------------------------ roster
    struct Roster
    {
        BattleGround* bg = nullptr;
        std::vector<Player*> allies;     // alive, includes self
        std::vector<Player*> enemies;    // alive
        bool allyHuman = false, enemyHuman = false;
        bool Ally(Unit const* u) const { return std::find(allies.begin(), allies.end(), u) != allies.end(); }
        bool Enemy(Unit const* u) const { return std::find(enemies.begin(), enemies.end(), u) != enemies.end(); }
    };
    Roster GetRoster(Player* bot)
    {
        Roster r;
        r.bg = bot->GetBattleGround();
        if (!r.bg) return r;
        for (auto const& itr : r.bg->GetPlayers())
        {
            Player* p = sObjectMgr.GetPlayer(itr.first);
            if (!p || !p->IsInWorld() || p->GetMapId() != bot->GetMapId() || p->GetBattleGround() != r.bg) continue;
            bool const ally = p->GetBGTeam() == bot->GetBGTeam();
            if (ally && IsHuman(p)) r.allyHuman = true;
            if (!ally && IsHuman(p)) r.enemyHuman = true;
            if (!p->IsAlive()) continue;
            (ally ? r.allies : r.enemies).push_back(p);
        }
        return r;
    }
    bool ValidEnemy(Player* bot, Player* e, BattleGround* bg)
    {
        return e && e != bot && e->IsInWorld() && e->IsAlive() && e->GetMapId() == bot->GetMapId() &&
            e->GetBattleGround() == bg && e->GetBGTeam() != bot->GetBGTeam() && bot->CanAttack(e) &&
            e->IsVisibleForOrDetect(bot, bot->GetCamera().GetBody(), true);
    }
    Player* LowestAlly(Roster const& r, Player* exclude = nullptr)
    {
        Player* low = nullptr;
        for (Player* a : r.allies)
            if (a != exclude && (!low || a->GetHealthPercent() < low->GetHealthPercent())) low = a;
        return low;
    }
    bool OwnedByAlly(Player* bot, Roster const& r, ObjectGuid caster)
    {
        if (!caster) return false;
        if (caster.IsPlayer())
            for (Player* a : r.allies) if (a->GetObjectGuid() == caster) return true;
        if (caster.IsPet())
            if (Unit* pet = bot->GetMap()->GetUnit(caster))
                for (Player* a : r.allies) if (a->GetObjectGuid() == pet->GetOwnerGuid()) return true;
        // 25 Oct 2026 (/6): Freezing Trap is cast by the trap object (originalCaster = GO guid), so the
        // hunter's own trap never counted as "our CC" and its pet was sent onto the trapped rogue.
        if (caster.IsGameObject())
            if (GameObject* go = bot->GetMap()->GetGameObject(caster))
                for (Player* a : r.allies) if (a->GetObjectGuid() == go->GetOwnerGuid()) return true;
        return false;
    }
    // Damage-breakable CC our own team put on `u`: never attack through it.
    bool CcByUs(Player* bot, Roster const& r, Unit const* u)
    {
        for (auto const& kv : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = kv.second;
            if (!h || h->IsDeleted() || h->IsPositive()) continue;
            SpellEntry const* info = h->GetSpellProto();
            if ((info->AuraInterruptFlags & AURA_INTERRUPT_FLAG_DAMAGE) && (HardCcAura(info) || CycloneBanish().ids.count(info->Id)) &&
                OwnedByAlly(bot, r, h->GetCasterGuid()))
                return true;
        }
        return false;
    }
    bool TeamIsMelee(Roster const& r)
    {
        int melee = 0, dps = 0;
        for (Player* a : r.allies) if (!IsHealer(a)) { ++dps; if (IsMeleeClass(a)) ++melee; }
        return dps && melee * 2 > dps;
    }

    // ------------------------------------------------------- match state
    // Before (3 Nov 2026 cast mind games added the Spell identity, so a cancel + same-spell recast re-rolls):
    // struct CastMemory { uint32 firstSeen = 0, lastRemaining = 0, reaction = 0, touched = 0; float juke = 0.f; bool overlooked = false; };
    struct CastMemory { uint32 firstSeen = 0, lastRemaining = 0, reaction = 0, touched = 0; uintptr_t identity = 0; float juke = 0.f; bool overlooked = false; };
    struct BotMemory
    {
        uint32 engineTicks = 0, executedActions = 0, failedActions = 0, contexts = 0;
        std::string lastAction;
        std::unordered_map<std::string, std::array<uint32, 3>> actionCounts;
        ArenaDecisionTrace decisions;
        std::string traceName;
        uint64 noActionTicks = 0, budgetExhaustedTicks = 0;
        int lastIterations = 0, lastBudget = 0;
        uint32 lastQueued = 0;
        bool profileReady = false;
        AP::Profile profile;
        std::unordered_map<uint64, CastMemory> casts;
        uint32 castPoll = 0, ownCastId = 0, ownCastStarted = 0, fakeStop = 0;
        uint32 fakeUntil = 0, fakeSettleUntil = 0;
        bool fakePlanned = false;
        // 6 Nov 2026 (P11, /15): unbitten fake streak and the committed cast that follows it.
        uint32 unbittenFakes = 0, lastFakeStop = 0, commitUntil = 0, commitCastId = 0;
        ArenaBrain::Decision committedKick;
        uint32 kickDue = 0, kickExpires = 0, kickFinish = 0;
        uintptr_t kickCast = 0;
        bool kickMayBite = false;
        // Enemy-interrupt probe cache: CanCastSpell asks per candidate spell, so probe at most every 100 ms.
        uint32 threatAt = 0;
        bool threatCached = false, threatAny = false, threatMelee = false;
        bool movementPending = false, movementRecovery = false, healingLaneRecovery = false;
        uint32 movementSince = 0;
        float movementX = 0.f, movementY = 0.f, movementZ = 0.f;
        float movementGoalX = 0.f, movementGoalY = 0.f, movementGoalZ = 0.f;
        std::string movementAction;
        uint32 holdUntil = 0, lastLosEval = 0, losSpotAt = 0;
        float losX = 0, losY = 0, losZ = 0;
        bool losFound = false;
        bool losControlDodge = false; // cached spot was chosen against an incoming control cast
        uint32 ccSince = 0, ccReaction = 0, lastDefensive = 0;
        uint64 managedPet = 0;
        uint32 petHiddenSince = 0, petRecallSince = 0;
        bool petRecalling = false;
        uint32 lastLeash = 0, swapLagSince = 0, lastCcMove = 0, lastKite = 0, escapeFormSince = 0;
        uint32 stealthSince = 0, openerEngagedSince = 0;
        uint32 nsPreparedAt = 0;      // Nature's Swiftness cast for an instant Cyclone
        uint64 nsTarget = 0;          // ...on this enemy (rescue attacker or enemy healer)
        uint32 lastMortalStrike = 0;  // Heroic Strike rage gate (HeroicStrikeAllowed)
        uint32 lastRetreat = 0, lastCover = 0, lastDamageSightMove = 0;
        uint32 lastStance = 0, lastKiteMiss = 0; // P16 ranged stance move; throttled kite no-spot telemetry
        float kiteX = 0.f, kiteY = 0.f; // accepted heading: discourage reversing around a pillar
        uint32 escapeHealUntil = 0; // bounded chance to heal after voluntarily leaving an escape form
        uint32 chargeUntil = 0;        // Charge/Intercept spline must not be overridden (fourth review)
        uint32 lastEmbedCheck = 0, embeddedSince = 0, lastEmbedEscape = 0; // 6 Nov 2026: inside pillar collision
        uint64 peelFocus = 0;          // enemy a melee charged to peel: keep hitting it briefly
        uint32 peelFocusUntil = 0;
        float escapeX = 0.f, escapeY = 0.f;
        uint32 lastPeelMove = 0;
        uint32 rogueRecoveryUntil = 0; // accepted defensive Vanish: return to healer before reopening
        uint32 treeHoldUntil = 0;      // fifth review: Tree of Life left for Cyclone / CC relay pending
        uint32 drinkHideUntil = 0, lastDrinkMove = 0; // 25 Oct 2026: healer hidden at a pillar to drop combat and drink
        // 9 Nov 2026 (P17/P18): peek moves, high-ground evaluation and the route being climbed, drop-offs.
        uint32 lastPeek = 0, lastPeekEval = 0, lastPerchEval = 0, perchGoalUntil = 0, lastPerchMiss = 0, lastMeleeDrop = 0;
        uint32 lastLaneAt = 0, lastLaneCheck = 0, perchArrivedAt = 0; // firing lane seen / high ground reached
        float perchX = 0.f, perchY = 0.f, perchZ = 0.f;
        // A finder runs three times per accepted action (trigger, isUseful, Execute). A throttle stamped at
        // evaluation made the second call see "just evaluated" and return nothing: the P16 stance move was
        // found 0 times in 8,415 kite events (archive up to 9 Nov). A found move is kept for 800 ms instead.
        struct CachedMove { ArenaBrain::Decision d; uint32 at = 0; bool found = false; };
        // Before: CachedMove stanceMove, perchMove, peekMove;
        CachedMove stanceMove, perchMove, peekMove, openingMove;
        // 17 Nov 2026 (P2/P16 opening pillar): last time the bot stood at a hidden pillar spot in the opening;
        // last fruitless search (only a miss is throttled, Lessons L16).
        uint32 openingPillarAt = 0, lastOpeningMiss = 0;
        uint64 opportunitySeed = 0;
    };
    struct TeamMemory
    {
        bool planned = false;
        AP::Plan plan = AP::Plan::KillHealer;
        uint32 planSince = 0, planRolls = 0, holdMs = 0;
        bool patient = false;
        bool sapDone = false;
        uint64 killTarget = 0;
        uint32 killComputed = 0;
        // Accepted party buffs can take an update to apply their aura. Reserve that short gap.
        uint32 hastePendingUntil = 0;
        std::unordered_map<uint64, uint32> infusionPendingUntil;
        size_t enemiesAlive = 0;
        uint32 lastEnemyDeath = 0;
        bool skillReady = false;
        float skill = 0.f;
        uint32 rating = 0;
    };
    struct Claim { uint64 owner = 0; uint32 until = 0; };
    struct MatchState
    {
        uint32 observedAt = 0, observedStarted = 0;
        int observedStatus = -1;
        bool telemetryEnded = false;
        uint32 instanceId = 0, touched = 0, gatesOpen = 0;
        TeamMemory team[PVP_TEAM_COUNT];
        std::unordered_map<uint64, Claim> interruptClaims, ccClaims;
        std::unordered_map<uint64, BotMemory> bots;
    };
    std::mutex g_matchMutex;
    std::unordered_map<uint32, std::shared_ptr<MatchState>> g_matches;

    std::shared_ptr<MatchState> Match(BattleGround* bg, bool observeOnly = false)
    {
        uint32 const now = Now();
        std::lock_guard<std::mutex> guard(g_matchMutex);
        // Arena maps never live 10 minutes untouched; drop finished matches.
        for (auto it = g_matches.begin(); it != g_matches.end();)
            it = WorldTimer::getMSTimeDiff(it->second->touched, now) > 600000 ? g_matches.erase(it) : std::next(it);
        auto& slot = g_matches[bg->GetInstanceId()];
        if (!slot)
        {
            slot = std::make_shared<MatchState>();
            slot->instanceId = bg->GetInstanceId();
        }
        slot->touched = now;
        if (!observeOnly && !slot->gatesOpen && bg->GetStatus() == STATUS_IN_PROGRESS) slot->gatesOpen = now;
        return slot;
    }
    bool ClaimedByOther(std::unordered_map<uint64, Claim> const& claims, uint64 key, uint64 self, uint32 now)
    {
        auto it = claims.find(key);
        return it != claims.end() && it->second.owner != self && now < it->second.until;
    }

    struct Ctx
    {
        PlayerbotAI* ai = nullptr;
        Player* bot = nullptr;
        BattleGround* bg = nullptr;
        std::shared_ptr<MatchState> match;
        BotMemory* mem = nullptr;
        TeamMemory* team = nullptr;
        AP::Profile prof;
        Roster roster;
        uint32 now = 0;
        bool healer = false;
    };

    uint32 HumanTeamRating(BattleGround* bg, Roster const& r, Team humanTeam, Player* bot)
    {
        if (bg->IsRated())
        {
            if (ArenaTeam* at = sObjectMgr.GetArenaTeamById(bg->GetArenaTeamIdForTeam(humanTeam)))
                return at->GetRating();
            return 1500;
        }
        if (Cfg().skirmishRating) return Cfg().skirmishRating;
        ArenaType const type = bg->GetArenaType();
        auto teamRatingOf = [&](Player* p) -> uint32
        {
            if (!IsHuman(p) || p->GetBGTeam() != humanTeam) return 0;
            if (ArenaTeam* at = sObjectMgr.GetArenaTeamById(p->GetArenaTeamId(ArenaTeam::GetSlotByType(type))))
                return at->GetRating();
            return 0;
        };
        for (Player* p : r.allies) if (uint32 rating = teamRatingOf(p)) return rating;
        for (Player* p : r.enemies) if (uint32 rating = teamRatingOf(p)) return rating;
        (void)bot;
        return 1500;
    }

    // Skill of one arena team: opponents of a real player play at the player
    // team's rating; bots on a real player's side use AllySkill (or the same).
    void ComputeTeamSkill(Ctx& c)
    {
        TeamMemory& t = *c.team;
        if (t.skillReady) return;
        Team const myTeam = c.bot->GetBGTeam();
        Team const otherTeam = myTeam == ALLIANCE ? HORDE : ALLIANCE;
        Team humanTeam = TEAM_NONE;
        if (c.roster.allyHuman) humanTeam = myTeam;
        else if (c.roster.enemyHuman) humanTeam = otherTeam;
        uint32 rating = 1500;
        if (humanTeam != TEAM_NONE)
            rating = HumanTeamRating(c.bg, c.roster, humanTeam, c.bot);
        else if (c.bg->IsRated())
        {
            // Before (2026-10-18): both bot teams used the higher of the two team ratings.
            // AzerothCore 0005 SharpnessFor: a solo-bot team plays at its OWN team rating.
            if (ArenaTeam* at = sObjectMgr.GetArenaTeamById(c.bg->GetArenaTeamIdForTeam(myTeam))) rating = at->GetRating();
            if (!rating) rating = 1500;
        }
        float const skill = AP::TeamSkill(AP::ComputeSkill(Cfg().skill, uint32(c.bg->GetArenaType()), rating),
            humanTeam == myTeam, Cfg().enemySkill, Cfg().allySkill);
        t.skill = skill;
        t.rating = rating;
        t.skillReady = true;
    }

    bool MakeCtx(PlayerbotAI* ai, Ctx& c)
    {
        if (!ArenaBrain::Active(ai)) return false;
        c.ai = ai;
        c.bot = ai->GetBot();
        c.bg = c.bot->GetBattleGround();
        c.now = Now();
        c.roster = GetRoster(c.bot);
        c.match = Match(c.bg);
        c.team = &c.match->team[GetTeamIndexByTeamId(c.bot->GetBGTeam())];
        c.mem = &c.match->bots[Raw(c.bot->GetObjectGuid())];
        ++c.mem->contexts;
        c.healer = IsHealer(c.bot);
        ComputeTeamSkill(c);
        if (!c.mem->profileReady)
        {
            c.mem->profile = AP::MakeProfile(c.team->skill, Cfg().skill);
            c.mem->profileReady = true;
            c.mem->opportunitySeed = AP::Mix(Raw(c.bot->GetObjectGuid()), c.match->instanceId);
            std::ostringstream d;
            d << "rating=" << c.team->rating << ";bracket=" << uint32(c.bg->GetArenaType()) << ";rated=" << (c.bg->IsRated() ? 1 : 0)
              << ";reaction_ms=" << c.mem->profile.reactionMs << ";interrupt_min=" << c.mem->profile.interruptMinScore
              << ";healer=" << (c.healer ? 1 : 0);
            ArenaBrain::Log(ai, "profile", d.str());
        }
        c.prof = c.mem->profile;
        return true;
    }

    // ------------------------------------------------------- spell table
    enum Use : uint32
    {
        U_INTERRUPT = 1 << 0, U_INTERRUPT_HARD = 1 << 1, U_CC = 1 << 2, U_PEEL = 1 << 3,
        U_DEF_LOW = 1 << 4, U_DEF_MELEE = 1 << 5, U_DEF_MAGIC = 1 << 6,
        U_EXTERNAL = 1 << 7, U_EXTERNAL_MELEE = 1 << 8,
        U_BREAK_FEAR = 1 << 9, U_BREAK_ROOT = 1 << 10, U_BREAK_STUN = 1 << 11, U_SNARE = 1 << 12,
        U_PURGE = 1 << 13, U_DISARM = 1 << 14, U_STUN = 1 << 15
    };
    struct ArenaSpell
    {
        char const* name;
        uint8 cls;          // 0 = any class (racials)
        uint32 use;
        float selfRadius;   // > 0: cast on self, reaches enemies within this radius
        bool pet;           // cast by the pet (Spell Lock, Seduction, Devour Magic)
    };
    // TBC 2.4.3 arena toolkit, best option first inside each class.
    ArenaSpell const SPELLS[] =
    {
        // interrupts
        {"kick", CLASS_ROGUE, U_INTERRUPT, 0, false},
        {"pummel", CLASS_WARRIOR, U_INTERRUPT, 0, false},
        {"shield bash", CLASS_WARRIOR, U_INTERRUPT, 0, false},
        {"counterspell", CLASS_MAGE, U_INTERRUPT, 0, false},
        {"earth shock", CLASS_SHAMAN, U_INTERRUPT, 0, false},
        {"silence", CLASS_PRIEST, U_INTERRUPT, 0, false},
        {"spell lock", CLASS_WARLOCK, U_INTERRUPT, 0, true},
        {"silencing shot", CLASS_HUNTER, U_INTERRUPT, 0, false},
        {"arcane torrent", 0, U_INTERRUPT, 8.f, false},
        // offensive purges & dispels
        {"purge", CLASS_SHAMAN, U_PURGE, 0, false},
        {"dispel magic", CLASS_PRIEST, U_PURGE, 0, false},
        {"devour magic", CLASS_WARLOCK, U_PURGE, 0, true},
        {"spellsteal", CLASS_MAGE, U_PURGE, 0, false},
        {"shield slam", CLASS_WARRIOR, U_PURGE, 0, false},
        // crowd control & stuns (healer CC first)
        {"cyclone", CLASS_DRUID, U_CC, 0, false},
        {"polymorph", CLASS_MAGE, U_CC, 0, false},
        {"fear", CLASS_WARLOCK, U_CC | U_PEEL, 0, false},
        {"seduction", CLASS_WARLOCK, U_CC, 0, true},
        {"shadowfury", CLASS_WARLOCK, U_CC | U_PEEL | U_INTERRUPT_HARD | U_STUN, 0, false},
        {"death coil", CLASS_WARLOCK, U_CC | U_PEEL | U_INTERRUPT_HARD | U_STUN, 0, false},
        {"howl of terror", CLASS_WARLOCK, U_CC | U_PEEL, 10.f, false},
        {"blind", CLASS_ROGUE, U_CC | U_PEEL, 0, false},
        {"gouge", CLASS_ROGUE, U_CC | U_PEEL | U_INTERRUPT_HARD, 0, false},
        {"cheap shot", CLASS_ROGUE, U_PEEL | U_INTERRUPT_HARD | U_STUN, 0, false},
        {"kidney shot", CLASS_ROGUE, U_PEEL | U_INTERRUPT_HARD | U_STUN, 0, false},
        {"scatter shot", CLASS_HUNTER, U_CC | U_PEEL | U_INTERRUPT_HARD, 0, false},
        {"wyvern sting", CLASS_HUNTER, U_CC, 0, false},
        {"hammer of justice", CLASS_PALADIN, U_CC | U_PEEL | U_INTERRUPT_HARD | U_STUN, 0, false},
        {"repentance", CLASS_PALADIN, U_CC | U_PEEL | U_INTERRUPT_HARD, 0, false},
        {"psychic scream", CLASS_PRIEST, U_CC | U_PEEL | U_INTERRUPT_HARD, 8.f, false},
        {"concussion blow", CLASS_WARRIOR, U_CC | U_PEEL | U_INTERRUPT_HARD | U_STUN, 0, false},
        {"intercept", CLASS_WARRIOR, U_PEEL | U_INTERRUPT_HARD | U_STUN, 0, false},
        {"intimidating shout", CLASS_WARRIOR, U_CC | U_PEEL | U_INTERRUPT_HARD, 0, false},
        {"bash", CLASS_DRUID, U_CC | U_PEEL | U_INTERRUPT_HARD | U_STUN, 0, false},
        {"maim", CLASS_DRUID, U_CC | U_PEEL | U_INTERRUPT_HARD | U_STUN, 0, false},
        {"war stomp", 0, U_CC | U_PEEL | U_INTERRUPT_HARD | U_STUN, 8.f, false},
        // disarms, peels and snares
        {"disarm", CLASS_WARRIOR, U_PEEL | U_DISARM, 0, false},
        {"riposte", CLASS_ROGUE, U_PEEL | U_DISARM, 0, false},
        {"frost nova", CLASS_MAGE, U_PEEL | U_DEF_MELEE, 10.f, false},
        {"dragon's breath", CLASS_MAGE, U_PEEL, 0, false},
        {"cone of cold", CLASS_MAGE, U_PEEL | U_SNARE, 0, false},
        {"hamstring", CLASS_WARRIOR, U_PEEL | U_SNARE, 0, false},
        {"piercing howl", CLASS_WARRIOR, U_PEEL | U_SNARE, 10.f, false},
        {"concussive shot", CLASS_HUNTER, U_PEEL | U_SNARE, 0, false},
        {"wing clip", CLASS_HUNTER, U_PEEL | U_SNARE, 0, false},
        {"frost shock", CLASS_SHAMAN, U_PEEL | U_SNARE, 0, false},
        {"earthbind totem", CLASS_SHAMAN, U_PEEL | U_SNARE, 10.f, false},
        {"curse of exhaustion", CLASS_WARLOCK, U_PEEL | U_SNARE, 0, false},
        {"entangling roots", CLASS_DRUID, U_PEEL, 0, false},
        // self defensives
        {"ice block", CLASS_MAGE, U_DEF_LOW | U_BREAK_STUN, 0, false},
        {"divine shield", CLASS_PALADIN, U_DEF_LOW | U_BREAK_STUN, 0, false},
        {"divine protection", CLASS_PALADIN, U_DEF_LOW, 0, false},
        {"evasion", CLASS_ROGUE, U_DEF_MELEE, 0, false},
        {"cloak of shadows", CLASS_ROGUE, U_DEF_MAGIC, 0, false},
        {"vanish", CLASS_ROGUE, U_DEF_LOW, 0, false},
        {"shield wall", CLASS_WARRIOR, U_DEF_LOW, 0, false},
        {"retaliation", CLASS_WARRIOR, U_DEF_MELEE, 0, false},
        {"spell reflection", CLASS_WARRIOR, U_DEF_MAGIC, 0, false},
        {"berserker rage", CLASS_WARRIOR, U_BREAK_FEAR, 0, false},
        {"barkskin", CLASS_DRUID, U_DEF_LOW, 0, false},
        {"deterrence", CLASS_HUNTER, U_DEF_MELEE | U_DEF_LOW, 0, false},
        {"feign death", CLASS_HUNTER, U_DEF_LOW, 0, false},
        {"desperate prayer", CLASS_PRIEST, U_DEF_LOW, 0, false},
        {"grounding totem", CLASS_SHAMAN, U_DEF_MAGIC, 0, false},
        {"blink", CLASS_MAGE, U_DEF_MELEE | U_BREAK_ROOT | U_BREAK_STUN, 0, false},
        {"stoneform", 0, U_DEF_LOW, 0, false},
        {"will of the forsaken", 0, U_BREAK_FEAR, 0, false},
        {"escape artist", 0, U_BREAK_ROOT, 0, false},
        // externals
        {"pain suppression", CLASS_PRIEST, U_EXTERNAL | U_DEF_LOW, 0, false},
        {"blessing of protection", CLASS_PALADIN, U_EXTERNAL_MELEE, 0, false},
        {"blessing of sacrifice", CLASS_PALADIN, U_EXTERNAL, 0, false},
        {"blessing of freedom", CLASS_PALADIN, U_BREAK_ROOT, 0, false},
        {"lay on hands", CLASS_PALADIN, U_EXTERNAL | U_DEF_LOW, 0, false},
    };

    uint32 SpellIdFor(PlayerbotAI* ai, char const* name)
    {
        return ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
    }
    Pet* ActivePet(Player* p)
    {
        Pet* pet = p->GetPet();
        return pet && pet->IsAlive() && pet->IsInWorld() ? pet : nullptr;
    }
    bool PetReady(PlayerbotAI* ai, char const* name, uint32 id, Unit* target)
    {
        Player* bot = ai->GetBot();
        Pet* pet = ActivePet(bot);
        if (!pet || !id || !pet->HasSpell(id) || !pet->IsSpellReady(id) || pet->IsNonMeleeSpellCasted(false) ||
            pet->HasAuraType(SPELL_AURA_MOD_STUN) || pet->HasAuraType(SPELL_AURA_MOD_FEAR) || pet->HasAuraType(SPELL_AURA_MOD_CONFUSE) ||
            pet->GetMap() != target->GetMap())
            return false;
        float range = 0;
        if (!ai->GetSpellRange(name, &range) || range <= 0) range = 30.f;
        return pet->GetDistance(target) < range - 1.f && pet->IsWithinLOSInMap(target);
    }
    // Known and off cooldown (range/sight not checked).
    bool Known(PlayerbotAI* ai, ArenaSpell const& s, uint32& id)
    {
        Player* bot = ai->GetBot();
        if (s.cls && s.cls != bot->getClass()) return false;
        id = SpellIdFor(ai, s.name);
        if (!id) return false;
        if (s.pet)
        {
            Pet* pet = ActivePet(bot);
            return pet && pet->HasSpell(id) && pet->IsSpellReady(id);
        }
        return bot->HasSpell(id) && bot->IsSpellReady(id);
    }
    // Range and sight the core checks only after facing (see Ready). Melee-range
    // spells use the dynamic melee reach; others the DBC max range.
    bool InSpellRange(Player* bot, Unit* target, uint32 id)
    {
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
        if (!info || !target || target == bot) return true;
        SpellRangeEntry const* range = sSpellRangeStore.LookupEntry(info->rangeIndex);
        if (!range) return true;
        if (range->Flags & SPELL_RANGE_FLAG_MELEE)
            return bot->CanReachWithMeleeAttack(target) && bot->IsWithinLOSInMap(target);
        float const maxRange = GetSpellMaxRange(range);
        if (maxRange <= 0.f) return true;
        return bot->IsWithinCombatDistInMap(target, maxRange) && bot->IsWithinLOSInMap(target);
    }
    bool RepentanceTarget(PlayerbotAI* ai, Unit* target);
    // Castable on `target` right now. Self-radius spells are cast on the bot.
    bool Ready(PlayerbotAI* ai, ArenaSpell const& s, Unit* target, uint32& id, SpellCastResult* result = nullptr)
    {
        if (!Known(ai, s, id)) return false;
        Player* bot = ai->GetBot();
        if (s.pet) return PetReady(ai, s.name, id, target);
        if (!strcmp(s.name, "repentance") && !RepentanceTarget(ai, target)) return false;
        if (!strcmp(s.name, "kidney shot"))
        {
            SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
            int const dr = info && target ? int(target->GetDiminishing(GetDiminishingReturnsGroupForSpell(info, false))) : 3;
            bool emergency = false;
            Ctx c;
            if (target && MakeCtx(ai, c))
                for (Player* ally : c.roster.allies)
                    if (ally->GetHealthPercent() <= 30.f && target->GetVictim() == ally) emergency = true;
            int const points = target && (bot->HasPortableComboPoints() || bot->GetComboTargetGuid() == target->GetObjectGuid()) ? bot->GetComboPoints() : 0;
            if (!AP::KidneyWorthSpending(points, dr, emergency)) return false;
        }
        Unit* castTarget = target;
        if (s.selfRadius > 0.f)
        {
            if (target && target != bot && (bot->GetDistance(target) > s.selfRadius || !bot->IsWithinLOSInMap(target))) return false;
            castTarget = bot;
        }
        SpellCastResult check = SPELL_CAST_OK;
        // Before:
        // if (ai->CanCastSpell(id, castTarget, 0, true, nullptr, false, false, false, &check))
        // {
        //     if (result) *result = check;
        //     return true;
        // }
        // Spell::CheckCast returns facing errors before CheckRange, and CanCastSpell treats
        // them as castable: Gouge was "ready" at 39 yards (19 Oct 2026). A target that must
        // face us (Gouge) or a must-be-behind opener cannot be fixed by turning; anything
        // else is range/sight-checked here before it is offered.
        if (ai->CanCastSpell(id, castTarget, 0, true, nullptr, false, false, false, &check))
        {
            if (result) *result = check;
            if (check == SPELL_FAILED_NOT_INFRONT || check == SPELL_FAILED_NOT_BEHIND) return false;
            if (castTarget && castTarget != bot && !InSpellRange(bot, castTarget, id))
            {
                if (result) *result = SPELL_FAILED_OUT_OF_RANGE;
                return false;
            }
            return true;
        }
        if (result) *result = check;
        // Warrior stance-dance support for Intercept / Pummel (Berserker Stance) and Disarm (Defensive Stance).
        if (check == SPELL_FAILED_ONLY_SHAPESHIFT && bot->getClass() == CLASS_WARRIOR && castTarget &&
            !bot->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) && bot->IsWithinLOSInMap(castTarget))
        {
            float const dist = bot->GetDistance(castTarget);
            if ((!strcmp(s.name, "pummel") || !strcmp(s.name, "intercept")) && bot->HasSpell(2458) && bot->GetPower(POWER_RAGE) >= 100)
            {
                if (!strcmp(s.name, "pummel") && dist <= 5.f) return true;
                if (!strcmp(s.name, "intercept") && dist >= 8.f && dist <= 25.f) return true;
            }
            if (!strcmp(s.name, "hamstring") && bot->HasSpell(2457) && bot->GetPower(POWER_RAGE) >= 100 &&
                bot->CanReachWithMeleeAttack(castTarget)) return true;
            if (!strcmp(s.name, "disarm") && bot->HasSpell(71) && bot->GetPower(POWER_RAGE) >= 150 && dist <= 5.f)
                return true;
        }
        return false;
    }
    // Nature's Swiftness (druid 17116 / shaman 16188) makes the next nature spell
    // instant. GetSpellCastTime without a Spell object applies no spell mods, so a
    // prepared Cyclone still looked like a 1.5 s cast and was never thrown.
    bool SwiftnessReady(Player* bot) { return bot->HasAura(17116) || bot->HasAura(16188); }
    // Before (19 Oct 2026 morning): base cast time plus the NS check only.
    // Talent cast-time mods (Improved Corruption, Bane, Improved Frostbolt ...) are applied
    // without consuming charges (finalUse = false), then cast speed (haste) as the core does.
    uint32 EffectiveCastMs(Player* bot, SpellEntry const* info)
    {
        int32 castMs = int32(GetSpellCastTime(info, bot));
        if (castMs > 0)
        {
            bot->ApplySpellMod(info->Id, SPELLMOD_CASTING_TIME, castMs, false);
            if (!info->HasAttribute(SPELL_ATTR_IS_ABILITY) && !info->HasAttribute(SPELL_ATTR_IS_TRADESKILL))
                castMs = int32(castMs * bot->GetFloatValue(UNIT_MOD_CAST_SPEED));
        }
        if (castMs > 0 && SwiftnessReady(bot) && (GetSpellSchoolMask(info) & SPELL_SCHOOL_MASK_NATURE)) return 0;
        return castMs > 0 ? uint32(castMs) : 0;
    }
    // Before: return info && GetSpellCastTime(info, bot) == 0;
    bool InstantSpell(Player* bot, uint32 id)
    {
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
        return info && EffectiveCastMs(bot, info) == 0;
    }
    uint32 Cooldown(uint32 id)
    {
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
        return info ? std::max(info->RecoveryTime, info->CategoryRecoveryTime) : 0;
    }
    int DrLevel(Unit* target, uint32 id)
    {
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
        if (!info || !target) return 0;
        DiminishingGroup const group = GetDiminishingReturnsGroupForSpell(info, false);
        if (group == DIMINISHING_NONE) return 0;
        return int(target->GetDiminishing(group));
    }
    bool ImmuneTo(Player* bot, Unit* target, uint32 id)
    {
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
        if (!info || ImmuneAll().On(target)) return true;
        bool const physical = GetSpellSchoolMask(info) == SPELL_SCHOOL_MASK_NORMAL;
        if (!physical && ImmuneMagic().On(target)) return true;
        if (physical && ImmunePhysical().On(target)) return true;
        return target->IsImmuneToSpell(info, false, (1 << MAX_EFFECT_INDEX) - 1, bot);
    }

    // A real, learned interrupt in range/LoS with native resources, form and cooldowns.
    // Never inspect another bot's fake-cast plan. Human opponents use the same checks.
    void CastInterruptThreat(Ctx const& c, bool& any, bool& melee)
    {
        any = melee = false;
        for (Player* enemy : c.roster.enemies)
        {
            if (!ValidEnemy(c.bot, enemy, c.bg)) continue;
            for (ArenaSpell const& s : SPELLS)
            {
                if (!(s.use & U_INTERRUPT) || (s.cls && s.cls != enemy->getClass())) continue;
                Unit* source = s.pet ? static_cast<Unit*>(ActivePet(enemy)) : static_cast<Unit*>(enemy);
                if (!source || source->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) ||
                    ControlRemainingMs(source, true) || source->IsNonMeleeSpellCasted(false, false, true) ||
                    !source->IsWithinLOSInMap(c.bot)) continue;
                for (uint32 id : ChatHelper::SpellIds(s.name))
                {
                    if (!source->HasSpell(id) || !source->IsSpellReady(id)) continue;
                    SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
                    if (!info || c.bot->IsImmuneToSpell(info, false, (1 << MAX_EFFECT_INDEX) - 1, source)) continue;
                    if (s.selfRadius > 0.f && source->GetDistance(c.bot) > s.selfRadius) continue;
                    // CheckCast is a probe only: no SpellStart, facing change or resource consumption.
                    Spell probe(source, info, TRIGGERED_NONE);
                    probe.m_targets.setUnitTarget(s.selfRadius > 0.f ? source : c.bot);
                    SpellCastResult const result = probe.CheckCast(true);
                    // Match Ready's existing warrior stance dance: Battle Stance does not
                    // make a nearby, funded Pummel harmless while Berserker Stance is learned.
                    bool const meleeReach = !s.pet && IsMeleeClass(enemy) &&
                        (enemy->CanReachWithMeleeAttack(c.bot) || enemy->GetDistance(c.bot) <= 6.f);
                    bool const pummelDance = !s.pet && !strcmp(s.name, "pummel") && enemy->HasSpell(2458) &&
                        meleeReach && (enemy->GetPower(POWER_RAGE) >= 100 || enemy->IsInCombat());
                    bool const meleeReady = meleeReach &&
                        (result == SPELL_FAILED_UNIT_NOT_INFRONT || result == SPELL_FAILED_NOT_INFRONT ||
                         result == SPELL_FAILED_NOT_READY);
                    if (result != SPELL_CAST_OK && !pummelDance && !meleeReady) continue;
                    any = true;
                    if (!s.pet && IsMeleeClass(enemy) &&
                        (enemy->GetVictim() == c.bot || enemy->GetSelectionGuid() == c.bot->GetObjectGuid() ||
                         meleeReach)) melee = true;
                    break;
                }
            }
        }
    }

    AP::CastRisk ReadCastRisk(Ctx const& c, SpellEntry const* info, Unit* target, uint32 castMs)
    {
        AP::CastRisk f;
        f.casterDps = !c.healer && !IsMeleeClass(c.bot) && c.bot->getClass() != CLASS_HUNTER;
        f.control = HardCcAura(info) || CycloneBanish().ids.count(info->Id);
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            if (info->Effect[i] == SPELL_EFFECT_HEAL || info->Effect[i] == SPELL_EFFECT_HEAL_MAX_HEALTH ||
                (info->Effect[i] == SPELL_EFFECT_APPLY_AURA && info->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_HEAL)) f.heal = true;
            if (info->Effect[i] == SPELL_EFFECT_APPLY_AURA && info->EffectApplyAuraName[i] == SPELL_AURA_MOD_ROOT) f.control = true;
        }
        f.channel = IsChanneledSpell(info);
        f.fakeEligible = (f.heal || (f.casterDps && !IsPositiveSpell(info))) &&
            (info->InterruptFlags & SPELL_INTERRUPT_FLAG_COMBAT) && info->PreventionType == SPELL_PREVENTION_TYPE_SILENCE;
        f.castMs = castMs;
        f.selfHp = c.bot->GetHealthPercent();
        Player* low = LowestAlly(c.roster);
        f.allyHp = low ? low->GetHealthPercent() : 100.f;
        f.mana = 100.f * c.bot->GetPower(POWER_MANA) / std::max(1u, c.bot->GetMaxPower(POWER_MANA));
        f.urgent = f.heal ? (f.selfHp < 35.f || f.allyHp < 45.f) :
            (target && !c.roster.Ally(target) && target->GetHealthPercent() <= 25.f);
        // Don't throw away a short, established kill window to fish for an interrupt.
        if (!f.heal && target && target->GetHealthPercent() <= 45.f)
            for (Player* e : c.roster.enemies)
                if (IsHealer(e) && ControlRemainingMs(e, true) >= 1500) f.urgent = true;
        // Before: if (!f.control && (f.casterDps || f.heal)) CastInterruptThreat(c, f.interruptThreat, f.meleeInterrupt);
        if (!f.control && (f.casterDps || f.heal))
        {
            if (!c.mem->threatCached || WorldTimer::getMSTimeDiff(c.mem->threatAt, c.now) >= 100)
            {
                CastInterruptThreat(c, c.mem->threatAny, c.mem->threatMelee);
                c.mem->threatAt = c.now;
                c.mem->threatCached = true;
            }
            f.interruptThreat = c.mem->threatAny;
            f.meleeInterrupt = c.mem->threatMelee;
        }
        return f;
    }
    bool WantsFake(Ctx const& c, AP::CastRisk const& f)
    {
        // Stable across isPossible/isUseful/Execute probes and alternative spells. Failed probes
        // cannot fish for a favorable random roll. Only an actual cast consumes the cooldown.
        uint64 const seed = AP::Mix(c.mem->opportunitySeed, c.now / 6000);
        // 6 Nov 2026 (P11, /15): after unbitten fakes the next cast is a real one, not another fake.
        if (c.mem->commitUntil && int32(c.mem->commitUntil - c.now) > 0) return false;
        return !c.bot->IsMoving() && AP::ChooseFake(c.prof, f, seed,
            c.mem->fakeUntil && int32(c.mem->fakeUntil - c.now) > 0);
    }

    // ------------------------------------------------------ cast reading
    struct EnemyCast
    {
        Spell* spell = nullptr;
        bool channel = false;
        uint32 remaining = 0, total = 0;
        float progress = 0.f;
        Unit* target = nullptr;
        AP::CastFacts facts;
    };
    bool ReadCast(Player* bot, Roster const& r, Player* enemy, EnemyCast& out)
    {
        Spell* cur = enemy->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        bool channel = false;
        if (!cur || cur->getState() != SPELL_STATE_CASTING)
        {
            cur = enemy->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
            channel = true;
        }
        if (!cur || !cur->m_spellInfo || !cur->IsInterruptible()) return false;
        SpellEntry const* info = cur->m_spellInfo;
        out.spell = cur;
        out.channel = channel;
        out.remaining = cur->GetCastedTime();
        out.total = channel ? 0 : uint32(std::max(0, cur->GetCastTime()));
        out.progress = out.total ? 1.f - float(out.remaining) / float(out.total) : 0.f;
        out.target = cur->m_targets.getUnitTarget();

        AP::CastFacts& f = out.facts;
        bool heal = false, control = false, damage = false, resurrect = false;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            uint32 const eff = info->Effect[i];
            uint32 const aura = info->EffectApplyAuraName[i];
            // 17 Nov 2026 (P19): Redemption / Resurrection / Ancestral Spirit / Rebirth on a dead teammate.
            if (eff == SPELL_EFFECT_RESURRECT || eff == SPELL_EFFECT_RESURRECT_NEW) resurrect = true;
            if (eff == SPELL_EFFECT_HEAL || eff == SPELL_EFFECT_HEAL_MAX_HEALTH || (eff == SPELL_EFFECT_APPLY_AURA && aura == SPELL_AURA_PERIODIC_HEAL))
                heal = true;
            if (eff == SPELL_EFFECT_APPLY_AURA && (aura == SPELL_AURA_MOD_FEAR || aura == SPELL_AURA_MOD_CONFUSE || aura == SPELL_AURA_MOD_STUN ||
                aura == SPELL_AURA_MOD_CHARM || aura == SPELL_AURA_MOD_POSSESS || aura == SPELL_AURA_MOD_SILENCE || aura == SPELL_AURA_MOD_PACIFY_SILENCE))
                control = true;
            if (eff == SPELL_EFFECT_SCHOOL_DAMAGE || eff == SPELL_EFFECT_HEALTH_LEECH || eff == SPELL_EFFECT_POWER_BURN || eff == SPELL_EFFECT_POWER_DRAIN ||
                (eff == SPELL_EFFECT_APPLY_AURA && (aura == SPELL_AURA_PERIODIC_DAMAGE || aura == SPELL_AURA_PERIODIC_LEECH || aura == SPELL_AURA_PERIODIC_MANA_LEECH)))
                damage = true;
        }
        // Before: if (control || CycloneBanish().ids.count(info->Id)) f.kind = AP::CastKind::Control;
        if (resurrect) f.kind = AP::CastKind::Resurrect;
        else if (control || CycloneBanish().ids.count(info->Id)) f.kind = AP::CastKind::Control;
        else if (heal) f.kind = AP::CastKind::Heal;
        else if (damage) f.kind = AP::CastKind::Damage;
        else f.kind = AP::CastKind::Other;

        if (f.kind == AP::CastKind::Heal && (!out.target || r.Ally(out.target)))
        {
            // Group heals have no unit target: judge them by their lowest member.
            Player* low = nullptr;
            for (Player* e : r.enemies) if (!low || e->GetHealthPercent() < low->GetHealthPercent()) low = e;
            out.target = low ? low : enemy;
        }
        f.bigCast = channel || out.total >= 2000;
        f.targetHpPct = out.target ? out.target->GetHealthPercent() : 100.f;
        Player* targetPlayer = out.target && out.target->IsPlayer() ? static_cast<Player*>(out.target) : nullptr;
        f.targetIsOurHealer = targetPlayer && r.Ally(targetPlayer) && IsHealer(targetPlayer);
        f.casterIsHealer = IsHealer(enemy);
        (void)bot;
        return true;
    }

    // 25 Oct 2026: Mana Burn / Drain Mana (power burn, power drain or mana-leech channel) on mana.
    bool ManaBurnSpell(SpellEntry const* info)
    {
        if (!info) return false;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        {
            bool const effect = info->Effect[i] == SPELL_EFFECT_POWER_BURN || info->Effect[i] == SPELL_EFFECT_POWER_DRAIN ||
                (info->Effect[i] == SPELL_EFFECT_APPLY_AURA && info->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_MANA_LEECH);
            if (effect && info->EffectMiscValue[i] == POWER_MANA) return true;
        }
        return false;
    }
    bool ManaBurnAtMe(Ctx const& c)
    {
        if (!c.bot->IsAlive()) return false;
        for (Player* enemy : c.roster.enemies)
        {
            EnemyCast cast;
            if (enemy->IsWithinLOSInMap(c.bot) && ReadCast(c.bot, c.roster, enemy, cast) &&
                cast.target == c.bot && ManaBurnSpell(cast.spell->m_spellInfo)) return true;
        }
        return false;
    }
    bool HoldManaBurnForm(Ctx const& c)
    {
        if (c.bot->getClass() != CLASS_DRUID || c.bot->GetPowerType() == POWER_MANA) return false;
        Player* lowest = LowestAlly(c.roster);
        return (!lowest || lowest->GetHealthPercent() >= 35.f) && ManaBurnAtMe(c);
    }
    void ArenaPetCommand(Player* owner, Pet* pet, uint8 flag, uint32 command, Unit* target = nullptr)
    {
        WorldPacket packet(CMSG_PET_ACTION);
        packet << pet->GetObjectGuid() << uint32((uint32(flag) << 24) | command)
            << (target ? target->GetObjectGuid() : ObjectGuid());
        owner->GetSession()->HandlePetAction(packet);
    }
    struct ArenaPetReaction
    {
        uint64 pet;
        ReactStates reaction;
    };
    std::unordered_map<uint64, ArenaPetReaction> arenaPetReactions;
    void RestoreArenaPetReaction(PlayerbotAI* ai)
    {
        Player* owner = ai->GetBot();
        if (!owner) return;
        auto saved = arenaPetReactions.find(Raw(owner->GetObjectGuid()));
        if (saved == arenaPetReactions.end()) return;
        // The pet can be temporarily unsummoned during the return teleport. Keep its saved mode until it returns.
        Pet* pet = owner->GetPet();
        if (!pet || !pet->IsInWorld() || !pet->AI()) return;
        if (saved->second.pet == Raw(pet->GetObjectGuid())) pet->AI()->SetReactState(saved->second.reaction);
        arenaPetReactions.erase(saved);
    }
    Unit* TeamKillTarget(Ctx& c);
    void UpdateArenaPet(Ctx& c)
    {
        if (c.bot->getClass() != CLASS_WARLOCK) return;
        Pet* pet = ActivePet(c.bot);
        if (!pet || !pet->AI() || pet->GetMap() != c.bot->GetMap()) return;
        BotMemory& mem = *c.mem;
        if (mem.managedPet != Raw(pet->GetObjectGuid()))
        {
            mem.managedPet = Raw(pet->GetObjectGuid());
            mem.petRecalling = false; mem.petHiddenSince = 0; mem.petRecallSince = 0;
        }
        uint64 const ownerGuid = Raw(c.bot->GetObjectGuid());
        auto saved = arenaPetReactions.find(ownerGuid);
        if (saved == arenaPetReactions.end() || saved->second.pet != mem.managedPet)
            arenaPetReactions[ownerGuid] = {mem.managedPet, pet->AI()->GetReactState()};
        // Explicit attacks only: defensive retaliation must not override a recall or break our CC.
        if (pet->AI()->GetReactState() != REACT_PASSIVE)
            ArenaPetCommand(c.bot, pet, ACT_REACTION, REACT_PASSIVE);
        bool const visible = c.bot->IsWithinLOSInMap(pet);
        float const distance = c.bot->GetDistance(pet);
        bool const attacked = !pet->getAttackers().empty();
        if (visible) mem.petHiddenSince = 0;
        else if (!mem.petHiddenSince) mem.petHiddenSince = c.now;
        uint32 const hiddenMs = mem.petHiddenSince ? WorldTimer::getMSTimeDiff(mem.petHiddenSince, c.now) : 0;
        bool const unsafe = AP::ArenaPetRecall(distance, visible, hiddenMs, pet->GetHealthPercent(), attacked);
        if (!mem.petRecalling && unsafe)
        {
            mem.petRecalling = true; mem.petRecallSince = c.now;
            // Follow clears the old attack command and uses native pet pathing around the pillar.
            pet->InterruptNonMeleeSpells(false);
            ArenaPetCommand(c.bot, pet, ACT_COMMAND, COMMAND_FOLLOW);
            ArenaBrain::Log(c.ai, "pet_recall", "pet_guid=" + std::to_string(mem.managedPet) +
                ";distance=" + Fmt(distance) + ";los=" + (visible ? "1" : "0") +
                ";hp=" + Fmt(pet->GetHealthPercent()) + ";attacked=" + (attacked ? "1" : "0"));
        }
        if (mem.petRecalling)
        {
            if (!AP::ArenaPetRecovered(distance, visible, pet->GetHealthPercent(), attacked,
                WorldTimer::getMSTimeDiff(mem.petRecallSince, c.now))) return;
            mem.petRecalling = false;
            ArenaBrain::Log(c.ai, "pet_recovered", "pet_guid=" + std::to_string(mem.managedPet) + ";hp=" + Fmt(pet->GetHealthPercent()));
        }
        Unit* target = TeamKillTarget(c);
        if (ArenaBrain::PetAttackAllowed(c.ai, target) && pet->GetVictim() != target)
        {
            ArenaPetCommand(c.bot, pet, ACT_COMMAND, COMMAND_ATTACK, target);
            ArenaBrain::Log(c.ai, "pet_attack", "target=" + std::string(target->GetName()) + ";pet_guid=" + std::to_string(mem.managedPet));
        }
        else if (pet->GetVictim() && !ArenaBrain::AttackableEnemy(c.ai, pet->GetVictim()))
            ArenaPetCommand(c.bot, pet, ACT_COMMAND, COMMAND_FOLLOW);
    }
    // Viper Sting (poison, periodic mana leech) on `u`.
    bool ViperStingOn(Unit const* u)
    {
        for (auto const& kv : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = kv.second;
            if (!h || h->IsDeleted() || h->IsPositive()) continue;
            SpellEntry const* info = h->GetSpellProto();
            if (info->Dispel != DISPEL_POISON) continue;
            for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
                if (info->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_MANA_LEECH) return true;
        }
        return false;
    }
    // A free teammate of `enemy` can dispel a magic debuff from it: priest, paladin, or a warlock's felhunter.
    bool EnemyCanDispelMagic(Roster const& r, Player* enemy)
    {
        for (Player* e : r.enemies)
        {
            if (!e->IsAlive() || ControlRemainingMs(e, true) > 1500 || e->GetDistance(enemy) > 40.f) continue;
            if (e->getClass() == CLASS_PRIEST || e->getClass() == CLASS_PALADIN) return true;
            if (e->getClass() == CLASS_WARLOCK)
                if (Pet* pet = e->GetPet())
                    if (pet->IsAlive() && pet->GetEntry() == 417) return true; // felhunter: Devour Magic
        }
        return false;
    }

    // Kill target the team is currently on (fresh for 350 ms unless defensive/immune), else recomputed.
    Unit* TeamKillTarget(Ctx& c)
    {
        // Before:
        // if (c.team->killTarget && WorldTimer::getMSTimeDiff(c.team->killComputed, c.now) < 2000)
        //     if (Player* p = sObjectMgr.GetPlayer(ObjectGuid(c.team->killTarget)))
        //         if (ValidEnemy(c.bot, p, c.bg)) return p;
        if (c.team->killTarget && WorldTimer::getMSTimeDiff(c.team->killComputed, c.now) < 350)
            if (Player* p = sObjectMgr.GetPlayer(ObjectGuid(c.team->killTarget)))
                if (ValidEnemy(c.bot, p, c.bg) && !ImmuneAll().On(p) && !Defensive().On(p) && !CcByUs(c.bot, c.roster, p))
                    return p;
        return ArenaBrain::SmartKillTarget(c.ai);
    }
    bool TeamBursting(Ctx& c)
    {
        for (Player* a : c.roster.allies)
        {
            if (BurstAura().On(a)) return true;
            if (PlayerbotAI* aai = a->GetPlayerbotAI())
                if (!aai->IsRealPlayer() && aai->HasStrategy("boost", BotState::BOT_STATE_COMBAT)) return true;
        }
        return false;
    }
    // A teammate DPS is on the kill target: melee in reach, or a caster in range and sight.
    bool KillTargetEngaged(Ctx const& c, Unit* kill)
    {
        if (!kill) return false;
        for (Player* a : c.roster.allies)
        {
            if (IsHealer(a) || !a->IsInCombat()) continue;
            float const reach = IsMeleeClass(a) ? 8.f : 36.f;
            if (a->GetDistance(kill) <= reach && a->IsWithinLOSInMap(kill)) return true;
        }
        return false;
    }
    std::vector<Player*> EnemyHealers(Roster const& r)
    {
        std::vector<Player*> out;
        for (Player* e : r.enemies) if (IsHealer(e)) out.push_back(e);
        return out;
    }
    uint32 HealersLockedMs(Roster const& r)
    {
        std::vector<Player*> healers = EnemyHealers(r);
        if (healers.empty()) return 0;
        uint32 locked = std::numeric_limits<uint32>::max();
        for (Player* h : healers) locked = std::min(locked, ControlRemainingMs(h, true));
        return locked;
    }

    void FillCast(ArenaBrain::Decision& d, char const* name, uint32 id, Unit* target, Player* bot)
    {
        d.spell = name;
        d.spellId = id;
        d.target = target && target != bot ? Raw(target->GetObjectGuid()) : 0;
    }

    bool AnyReady(Player* p, std::initializer_list<uint32> ids)
    {
        for (uint32 id : ids) if (p->HasSpell(id) && p->IsSpellReady(id)) return true;
        return false;
    }
    bool GapReady(Player* enemy, Player* healer, bool approaching = false)
    {
        float const dist = approaching ? std::min(25.f, enemy->GetDistance(healer)) : enemy->GetDistance(healer);
        bool const sight = enemy->IsWithinLOSInMap(healer);
        // Arrival estimates include remaining root time separately. A rooted
        // warrior may Intercept as soon as that root expires during our cast.
        bool const rooted = !approaching && enemy->hasUnitState(UNIT_STAT_ROOT);
        // Actual learned ranks and cooldowns, not an assumed class capability.
        if (enemy->getClass() == CLASS_WARRIOR)
            return AP::WarriorGapReady(enemy->IsInCombat(), AnyReady(enemy, {100, 6178, 11578}),
                AnyReady(enemy, {20252, 20616, 20617}), enemy->GetPower(POWER_RAGE), dist, sight, rooted);
        if (!sight || rooted || dist > 25.f) return false;
        if (enemy->getClass() == CLASS_DRUID)
            return dist >= 8.f && enemy->GetPower(POWER_RAGE) >= 50 && AnyReady(enemy, {16979}) &&
                (enemy->GetShapeshiftForm() == FORM_BEAR || enemy->GetShapeshiftForm() == FORM_DIREBEAR);
        return enemy->getClass() == CLASS_ROGUE && enemy->GetPower(POWER_ENERGY) >= 10 && AnyReady(enemy, {36554});
    }
    uint32 MeleeStoppedMs(Player* enemy)
    {
        uint32 stopped = ControlRemainingMs(enemy, false);
        for (auto const& kv : enemy->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = kv.second;
            if (!h || h->IsDeleted() || h->IsPositive() || h->GetAuraDuration() <= 0) continue;
            SpellEntry const* info = h->GetSpellProto();
            for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
                if (info->EffectApplyAuraName[i] == SPELL_AURA_MOD_ROOT)
                    stopped = std::max(stopped, uint32(h->GetAuraDuration()));
        }
        return stopped;
    }
    // 10 Nov 2026: human opponents often have GetVictim() == nullptr between swings or target via selection.
    // A melee enemy within 22 y of a healer that is not in melee contact with another ally is pursuing that healer.
    bool TargetedByEnemy(Ctx const& c, Player* enemy, Player const* target)
    {
        if (!enemy || !target) return false;
        if (enemy->GetVictim() == target || enemy->GetSelectionGuid() == target->GetObjectGuid()) return true;
        if (!IsMeleeClass(enemy) || !IsHealer(const_cast<Player*>(target)) || enemy->GetDistance(target) > 22.f) return false;
        for (Player* ally : c.roster.allies)
            if (ally != target && enemy->GetDistance(ally) <= 6.f) return false;
        return true;
    }
    bool MeleePressure(Ctx const& c, Player* enemy)
    {
        return IsMeleeClass(enemy) && enemy->GetDistance(c.bot) <= 35.f &&
            (TargetedByEnemy(c, enemy, c.bot) || enemy->GetDistance(c.bot) <= (c.healer && c.bot->getClass() == CLASS_DRUID ? 20.f : 12.f));
    }
    bool SafeHealerCast(Ctx const& c, uint32 id)
    {
        if (!c.healer) return true;
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
        if (!info) return false;
        // Before: uint32 const castMs = GetSpellCastTime(info, c.bot);
        uint32 const castMs = EffectiveCastMs(c.bot, info);
        for (Player* e : c.roster.enemies)
            if (MeleePressure(c, e) && !AP::SafeControlCast(castMs,
                AP::MeleeArrivalMs(c.bot->GetDistance(e), e->GetSpeed(MOVE_RUN), MeleeStoppedMs(e), GapReady(e, c.bot, true))))
                return false;
        return true;
    }

    Player* ThreatenedAlly(Ctx const& c, Player* enemy)
    {
        // 23 Oct 2026 (P8, /7 19:37:00): Blind on the human resto "to save" a 49% rogue it was merely hitting.
        if (!AP::RescueThreat(IsHealer(enemy))) return nullptr;
        Unit* victim = enemy->GetVictim();
        if (!victim && enemy->GetSelectionGuid().IsPlayer())
            victim = enemy->GetMap()->GetPlayer(enemy->GetSelectionGuid());
        EnemyCast cast;
        if (ReadCast(c.bot, c.roster, enemy, cast) && cast.facts.kind == AP::CastKind::Damage && cast.target)
            victim = cast.target;
        if (!victim || !victim->IsPlayer() || !c.roster.Ally(victim)) return nullptr;
        Player* ally = static_cast<Player*>(victim);
        if (!AP::RescueNeeded(ally->GetHealthPercent(), true)) return nullptr;
        if (IsMeleeClass(enemy) && enemy->GetDistance(ally) > 12.f) return nullptr;
        return ally;
    }

    bool RepentanceTarget(PlayerbotAI* ai, Unit* target)
    {
        Ctx c;
        if (!target || !target->IsPlayer() || !MakeCtx(ai, c)) return false;
        Player* enemy = static_cast<Player*>(target);
        Player* threatened = ThreatenedAlly(c, enemy);
        EnemyCast cast;
        bool const ccOnHealer = ReadCast(c.bot, c.roster, enemy, cast) && cast.facts.kind == AP::CastKind::Control &&
            cast.target && cast.target->IsPlayer() && c.roster.Ally(cast.target) && IsHealer(static_cast<Player*>(cast.target));
        Player* other = ccOnHealer ? LowestAlly(c.roster, static_cast<Player*>(cast.target)) : nullptr;
        return AP::RepentanceTargetAllowed(IsHealer(enemy), threatened ? threatened->GetHealthPercent() : 101.f,
            ccOnHealer, other ? other->GetHealthPercent() : 101.f);
    }

    // Keep one useful cooldown per bot, rather than exhausting the team's entire
    // toolkit on the opener. Re-evaluated from learned spells and live cooldowns.
    uint32 ReservedControl(Ctx const& c)
    {
        if (!Cfg().peels) return 0;
        uint32 best = 0, bestScore = 0;
        for (ArenaSpell const& s : SPELLS)
        {
            if (!(s.use & (U_CC | U_PEEL)) || (s.use & U_SNARE)) continue;
            uint32 id = 0;
            if (!Known(c.ai, s, id) || Cooldown(id) < 1000) continue;
            bool useful = false;
            for (Player* enemy : c.roster.enemies)
                if (!(s.use & U_DISARM) || IsWeaponUser(enemy))
                    if (!ImmuneTo(c.bot, enemy, id) && DrLevel(enemy, id) < 2) { useful = true; break; }
            if (!useful) continue;
            uint32 score = Cooldown(id);
            // A warrior's first reserve is Disarm, then Intercept, then fear.
            if (s.use & U_DISARM) score += 1000000;
            else if (!strcmp(s.name, "intercept")) score += 500000;
            if (score > bestScore) { best = id; bestScore = score; }
        }
        return best;
    }

    bool SaveControl(Ctx const& c, uint32 id)
    {
        return !AP::SpendReservedControl(id && id == ReservedControl(c), false);
    }
    bool HealerDestination(Ctx const& c, float x, float y, float z)
    {
        // Preserve every injured teammate's healing lane, plus a DPS anchor when
        // everyone is healthy. Nearest-any-ally alone abandons the injured DPS in 3v3.
        Player* anchor = LowestAlly(c.roster, c.bot);
        if (!anchor) return true;
        bool kitingMelee = false;
        for (Player* e : c.roster.enemies)
            if (MeleePressure(c, e) && MeleeStoppedMs(e) < 1500) { kitingMelee = true; break; }
        for (Player* a : c.roster.allies)
        {
            if (a == c.bot || (a != anchor && a->GetHealthPercent() >= 85.f)) continue;
            // Before: sight was required to the anchor at any health.
            // 23 Oct 2026 (P2, /8): a healthy anchor only needs range; the healer may stand behind the pillar.
            // 10 Nov 2026: when a healer is actively kiting a melee around a pillar and the teammate (>= 45% HP)
            // is already out of sight on the other side, allow tangential orbit steps that stay within range.
            bool const currentSight = c.bot->IsWithinLOSInMap(a);
            bool const sight = !AP::HealerLaneSightNeeded(a->GetHealthPercent()) ||
                (kitingMelee && a->GetHealthPercent() >= 45.f && (!currentSight || c.bot->getClass() == CLASS_DRUID)) ||
                c.bot->GetMap()->IsInLineOfSight(x, y, z + 2.f,
                a->GetPositionX(), a->GetPositionY(), a->GetPositionZ() + 2.f, false);
            if (!AP::SafeHealerDestination(a->GetDistance(x, y, z), sight, a->GetHealthPercent(), c.bot->GetDistance(a)))
                return false;
        }
        return true;
    }
    Player* OwnHealer(Ctx const& c)
    {
        Player* healer = nullptr;
        for (Player* ally : c.roster.allies)
            if (ally != c.bot && IsHealer(ally) && (!healer || c.bot->GetDistance(ally) < c.bot->GetDistance(healer))) healer = ally;
        return healer;
    }
    bool HealerCastingOnAlly(Player* healer, Player const* ally)
    {
        if (!healer || !ally || !healer->IsAlive()) return false;
        for (CurrentSpellTypes slot : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
        {
            Spell* cur = healer->GetCurrentSpell(slot);
            if (!cur || !cur->m_spellInfo || (cur->getState() != SPELL_STATE_CASTING && cur->getState() != SPELL_STATE_CHANNELING))
                continue;
            if (!IsPositiveSpell(cur->m_spellInfo)) continue;
            Unit* t = cur->m_targets.getUnitTarget();
            if (!t || t == ally) return true;
        }
        return false;
    }
    bool NeedsHealingLane(Ctx const& c)
    {
        Player* healer = c.healer ? nullptr : OwnHealer(c);
        return healer && AP::DpsHealingLaneNeeded(c.bot->GetHealthPercent(), c.bot->GetDistance(healer),
            c.bot->IsWithinLOSInMap(healer), HealerCastingOnAlly(healer, c.bot));
    }
    // P4: every cover endpoint preserves the DPS's health-dependent healing lane.
    bool DpsDestination(Ctx const& c, float x, float y, float z)
    {
        Player* healer = OwnHealer(c);
        if (!healer) return true;
        bool const sight = c.bot->GetMap()->IsInLineOfSight(x, y, z + 2.f,
            healer->GetPositionX(), healer->GetPositionY(), healer->GetPositionZ() + 2.f, false);
        return AP::SafeHealerDestination(healer->GetDistance(x, y, z), sight, c.bot->GetHealthPercent(), c.bot->GetDistance(healer));
    }
    // Control our own team holds on `u` (hard CC, Cyclone/Banish), longest remaining ms.
    uint32 OurControlRemainingMs(Player* bot, Roster const& r, Unit const* u)
    {
        uint32 best = 0;
        for (auto const& kv : u->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = kv.second;
            if (!h || h->IsDeleted() || h->IsPositive() || h->GetAuraDuration() <= 0) continue;
            SpellEntry const* info = h->GetSpellProto();
            if ((HardCcAura(info) || CycloneBanish().ids.count(info->Id)) && OwnedByAlly(bot, r, h->GetCasterGuid()))
                best = std::max(best, uint32(h->GetAuraDuration()));
        }
        return best;
    }
    // Our own single-target-limited control of this kind on another enemy (and whether it holds a healer).
    bool OwnLimitedCcElsewhere(Ctx const& c, char const* name, Player* newTarget, bool& otherIsHealer)
    {
        otherIsHealer = false;
        if (!LimitedCc(name)) return false;
        bool found = false;
        for (Player* e : c.roster.enemies)
            if (e != newTarget && OwnAuraOn(e, LimitedCcGroup(name), c.bot->GetObjectGuid()))
            {
                found = true;
                if (IsHealer(e)) otherIsHealer = true;
            }
        return found;
    }
    bool EscapeForm(Player* bot)
    {
        ShapeshiftForm const f = bot->GetShapeshiftForm();
        return f == FORM_BEAR || f == FORM_DIREBEAR || f == FORM_TRAVEL || f == FORM_GHOSTWOLF;
    }
    bool PartnerSlowReady(Ctx const& c, Player* enemy)
    {
        for (Player* ally : c.roster.allies)
        {
            if (ally == c.bot || IsHealer(ally) || ally->getClass() == CLASS_SHAMAN ||
                ally->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) || ally->IsNonMeleeSpellCasted(true)) continue;
            Unit* victim = enemy->GetVictim();
            bool const healerPursuer = victim && victim->IsPlayer() && c.roster.Ally(victim) && IsHealer(static_cast<Player*>(victim));
            if (!healerPursuer && ally->GetVictim() != enemy) continue;
            PlayerbotAI* partner = ally->GetPlayerbotAI();
            if (!partner)
            {
                // Human warriors/rogues have no bot decision context. Require usable resources and contact.
                if (!ally->CanReachWithMeleeAttack(enemy) || !ally->IsWithinLOSInMap(enemy)) continue;
                if (ally->getClass() == CLASS_WARRIOR && ally->HasSpell(1715) && ally->IsSpellReady(1715) &&
                    ally->GetPower(POWER_RAGE) >= 100) return true;
                Item* offhand = ally->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
                uint32 const enchant = offhand ? offhand->GetEnchantmentId(TEMP_ENCHANTMENT_SLOT) : 0;
                if (ally->getClass() == CLASS_ROGUE && ally->HasSpell(5938) && ally->IsSpellReady(5938) &&
                    ally->GetPower(POWER_ENERGY) >= 40 && (enchant == 22 || enchant == 603)) return true;
                continue;
            }
            for (ArenaSpell const& spell : SPELLS)
            {
                if (!(spell.use & U_SNARE) || spell.cls != ally->getClass()) continue;
                uint32 id = 0;
                if (Ready(partner, spell, enemy, id) && !ImmuneTo(ally, enemy, id)) return true;
            }
            Item* offhand = ally->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
            uint32 const enchant = offhand ? offhand->GetEnchantmentId(TEMP_ENCHANTMENT_SLOT) : 0;
            ArenaSpell const shiv{"shiv", CLASS_ROGUE, 0, 0, false}; uint32 id = 0;
            if ((enchant == 22 || enchant == 603) && Ready(partner, shiv, enemy, id) && !ImmuneTo(ally, enemy, id)) return true;
        }
        return false;
    }
    bool WantFrostShock(Ctx const& c, Player* enemy)
    {
        Unit* victim = enemy->GetVictim();
        bool const urgent = victim && c.roster.Ally(victim) && victim->GetHealthPercent() <= 40.f;
        bool const slowed = enemy->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED) || enemy->hasUnitState(UNIT_STAT_ROOT) ||
            MeleeStoppedMs(enemy) >= 1500;
        return AP::FrostShockNeeded(slowed, PartnerSlowReady(c, enemy), urgent);
    }
    // 17 Nov 2026 (P2/P16/P20): position inside the arena as a fraction of the centre-to-start distance. The
    // centre and size come from the map's two team start locations (AP::ArenaRingFraction); 0 when unknown.
    float RingFraction(BattleGround* bg, float x, float y)
    {
        if (!bg) return 0.f;
        float ax = 0.f, ay = 0.f, az = 0.f, ao = 0.f, hx = 0.f, hy = 0.f, hz = 0.f, ho = 0.f;
        bg->GetTeamStartLoc(ALLIANCE, ax, ay, az, ao);
        bg->GetTeamStartLoc(HORDE, hx, hy, hz, ho);
        float const cx = (ax + hx) * 0.5f, cy = (ay + hy) * 0.5f;
        float const half = 0.5f * std::sqrt((ax - hx) * (ax - hx) + (ay - hy) * (ay - hy));
        return AP::ArenaRingFraction(std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)), half);
    }
    float RingFraction(Ctx const& c, float x, float y) { return RingFraction(c.bg, x, y); }
    bool OuterSpot(Ctx const& c, float x, float y) { return AP::OuterRing(RingFraction(c, x, y)); }
    bool NearArenaCover(Ctx const& c, float x, float y, float z)
    {
        // Real map collision, including round pillars; no guessed pillar centers or map-specific coordinates.
        for (int i = 0; i < 8; ++i)
        {
            float const angle = float(i) * M_PI_F / 4.f;
            if (!c.bot->GetMap()->IsInLineOfSight(x, y, z + 2.f,
                x + std::cos(angle) * 5.f, y + std::sin(angle) * 5.f, z + 2.f, false)) return true;
        }
        return false;
    }
    // 25 Oct 2026 (P14, Nagrand 17929283304905103/7): both resto druids kited into the boundary rocks
    // (navmesh polygons on the wall; floor 12.66 -> 18.6, outside the arena in the client). Every <= 2 y
    // step of a route must rise like a ramp and stay clear of collision at knee height.
    template<class Path>
    bool WalkableRoute(Map* map, Path const& points)
    {
        for (size_t i = 1; i < points.size(); ++i)
        {
            auto const& from = points[i - 1];
            auto const& to = points[i];
            int const steps = std::max(1, int(std::ceil((to - from).length() / 2.f)));
            auto prev = from;
            for (int step = 1; step <= steps; ++step)
            {
                auto const p = from + (to - from) * (float(step) / float(steps));
                float const run = std::sqrt((p.x - prev.x) * (p.x - prev.x) + (p.y - prev.y) * (p.y - prev.y));
                if (!AP::WalkableStep(std::fabs(p.z - prev.z), run) ||
                    !map->IsInLineOfSight(prev.x, prev.y, prev.z + 1.2f, p.x, p.y, p.z + 1.2f, false)) return false;
                prev = p;
            }
        }
        return true;
    }
    // Nearest collision within `reach` yards of (x, y) at waist height (16 rays); (dirX, dirY) points at it.
    float ObstacleYards(Map* map, float x, float y, float z, float reach, float& dirX, float& dirY)
    {
        float best = reach + 1.f;
        for (int i = 0; i < 16; ++i)
        {
            float const a = float(i) * M_PI_F / 8.f, ux = std::cos(a), uy = std::sin(a);
            float hx = x + ux * reach, hy = y + uy * reach, hz = z + 1.5f;
            if (!map->GetHitPosition(x, y, z + 1.5f, hx, hy, hz, 0.f)) continue;
            float const d = std::sqrt((hx - x) * (hx - x) + (hy - y) * (hy - y));
            if (d < best) { best = d; dirX = ux; dirY = uy; }
        }
        return best;
    }
    // Open floor at (x, y): ground near z and no collision within 3 y at waist height (not inside rock).
    bool OpenFloor(Map* map, float x, float y, float z)
    {
        float const floor = map->GetHeight(x, y, z + 3.f);
        if (floor <= INVALID_HEIGHT || std::fabs(floor - z) > 2.5f) return false;
        for (int i = 0; i < 4; ++i)
        {
            float const a = float(i) * M_PI_F / 2.f;
            if (!map->IsInLineOfSight(x, y, z + 1.5f, x + std::cos(a) * 3.f, y + std::sin(a) * 3.f, z + 1.5f, false)) return false;
        }
        return true;
    }
    // An obstacle that can be circled (pillar, tomb), not the arena's outer wall: seen from a spot beside
    // it, it blocks at most 6 of 16 rays out to 12 y (a wall or corner blocks 7+), and there is open floor
    // on its far side (a wall has rock). Checked against the Nagrand/Ruins vmaps on 25 Oct 2026.
    bool PillarBeside(Map* map, float x, float y, float z)
    {
        float ux = 0.f, uy = 0.f;
        float const d = ObstacleYards(map, x, y, z, 12.f, ux, uy);
        if (d > 12.f) return false;
        int blocked = 0;
        for (int i = 0; i < 16; ++i)
        {
            float const a = float(i) * M_PI_F / 8.f;
            if (!map->IsInLineOfSight(x, y, z + 1.5f, x + std::cos(a) * 12.f, y + std::sin(a) * 12.f, z + 1.5f, false) &&
                ++blocked > 6) return false;
        }
        for (float beyond : {16.f, 24.f, 32.f, 42.f})
            if (OpenFloor(map, x + ux * (d + beyond), y + uy * (d + beyond), z)) return true;
        return false;
    }
    // 25 Oct 2026 (P3, Nagrand 17929283304905103/7): chased by Vernard the human rogue stayed a median
    // 1.5 y from the pillar surface and circled it (the bot resto: 8.7 y). Hug points 1.5 y off the
    // nearest pillar within 14 y, rotated around its centre (radius from the arc it blocks).
    // Centre and radius of the nearest pillar within `reach` yards (estimated from the arc it blocks at a
    // hug point 1.5 y off its surface). False when the nearest obstacle is a wall, not a pillar.
    bool PillarCentre(Map* map, float x, float y, float z, float reach, float& cx, float& cy, float& radius)
    {
        float ux = 0.f, uy = 0.f;
        float const d = ObstacleYards(map, x, y, z, reach, ux, uy);
        if (d > reach) return false;
        float const sx = x + ux * d, sy = y + uy * d, hx = sx - ux * 1.5f, hy = sy - uy * 1.5f;
        if (!PillarBeside(map, hx, hy, z)) return false;
        float const toward = std::atan2(uy, ux);
        float half = 0.f;
        for (int k = 1; k <= 9; ++k)
        {
            float const a = toward + float(k) * M_PI_F / 18.f;
            if (map->IsInLineOfSight(hx, hy, z + 1.5f, hx + std::cos(a) * 12.f, hy + std::sin(a) * 12.f, z + 1.5f, false)) break;
            half = float(k) * M_PI_F / 18.f;
        }
        float const s = std::sin(std::min(1.4f, half + M_PI_F / 36.f));
        radius = std::max(2.f, std::min(15.f, 1.5f * s / std::max(0.05f, 1.f - s)));
        cx = sx + ux * radius; cy = sy + uy * radius;
        return true;
    }
    void PillarOrbitPoints(Map* map, float x, float y, float z, std::vector<AP::Point>& out)
    {
        float cx = 0.f, cy = 0.f, radius = 0.f;
        if (!PillarCentre(map, x, y, z, 14.f, cx, cy, radius)) return;
        // 6 Nov 2026 (P3, Blade's Edge /8): the human rogue circled the pillar ~3 y off its surface (8.2 y from
        // a ~5 y pillar's centre). Before: one ring at radius + 1.5 only.
        // 10 Nov 2026: omit 0 and +-25 degree angles so orbit candidates always advance around the pillar (>= 45 deg)
        // instead of selecting a 0.1-0.7 y step at the bot's own feet.
        float const base = std::atan2(y - cy, x - cx);
        for (float ring : {radius + 1.5f, radius + 3.f})
            for (float deg : {-135.f, -100.f, -70.f, -45.f, 45.f, 70.f, 100.f, 135.f})
            {
                float const a = base + deg * M_PI_F / 180.f;
                out.push_back({cx + std::cos(a) * ring, cy + std::sin(a) * ring});
            }
    }
    // Waist-height rays (16) blocked within `reach` yards: a bot inside pillar/bridge collision is closed in.
    int EnclosedRays(Map* map, float x, float y, float z, float reach)
    {
        int blocked = 0;
        for (int i = 0; i < 16; ++i)
        {
            float const a = float(i) * M_PI_F / 8.f;
            if (!map->IsInLineOfSight(x, y, z + 1.5f, x + std::cos(a) * reach, y + std::sin(a) * reach, z + 1.5f, false)) ++blocked;
        }
        return blocked;
    }
    // Surface distance used by the orbit bonus (only pillars, never the outer wall).
    float PillarSurfaceYards(Map* map, float x, float y, float z)
    {
        float ux = 0.f, uy = 0.f;
        float const d = ObstacleYards(map, x, y, z, 3.f, ux, uy);
        return d <= 3.f && PillarBeside(map, x, y, z) ? d : 99.f;
    }
    // 23 Oct 2026 (P2/P16): free enemy players (not controlled > 1 s) within 40 y that can see the spot;
    // `casters` counts those of them with ranged hard CC in reach (AP::CasterCcReach).
    int SeenByEnemies(Ctx const& c, float x, float y, float z, Player* except = nullptr, int* casters = nullptr)
    {
        int seen = 0;
        if (casters) *casters = 0;
        for (Player* e : c.roster.enemies)
        {
            if (e == except || !e->IsAlive() || ControlRemainingMs(e, false) > 1000 || e->GetDistance(x, y, z) > 40.f) continue;
            if (!c.bot->GetMap()->IsInLineOfSight(e->GetPositionX(), e->GetPositionY(), e->GetPositionZ() + 2.f, x, y, z + 2.f, false))
                continue;
            ++seen;
            float const reach = AP::CasterCcReach(e->getClass(), IsMeleeClass(e));
            if (casters && reach > 0.f && e->GetDistance(x, y, z) <= reach + 3.f) ++*casters;
        }
        return seen;
    }
    // An uncontrolled enemy player with ranged hard CC (AP::CasterCcReach) in reach and sight of the spot.
    bool CasterCcExposed(Ctx const& c, float x, float y, float z)
    {
        for (Player* e : c.roster.enemies)
        {
            float const reach = AP::CasterCcReach(e->getClass(), IsMeleeClass(e));
            if (reach <= 0.f || !e->IsAlive() || ControlRemainingMs(e, false) > 1000 || e->GetDistance(x, y, z) > reach + 3.f) continue;
            if (c.bot->GetMap()->IsInLineOfSight(e->GetPositionX(), e->GetPositionY(), e->GetPositionZ() + 2.f, x, y, z + 2.f, false))
                return true;
        }
        return false;
    }
    template<class Path>
    bool SafeKiteRoute(Ctx const& c, Path const& points, bool coverHome)
    {
        // Path vertices alone miss a melee/healing blind spot in the middle of a long segment.
        for (size_t i = 0; i < points.size(); ++i)
        {
            auto const& from = points[i ? i - 1 : 0];
            auto const& to = points[i];
            int const steps = std::max(1, int(std::ceil((to - from).length() / 2.f)));
            for (int step = i ? 1 : 0; step <= steps; ++step)
            {
                auto const p = from + (to - from) * (float(step) / float(steps));
                bool const endpoint = (i == points.size() - 1 && step == steps);
                if (endpoint)
                {
                    if (c.healer ? !HealerDestination(c, p.x, p.y, p.z) : !DpsDestination(c, p.x, p.y, p.z)) return false;
                }
                else if (Player* anchor = c.healer ? LowestAlly(c.roster, c.bot) : OwnHealer(c))
                {
                    if (anchor->GetDistance(p.x, p.y, p.z) > std::max(38.f, c.bot->GetDistance(anchor)) + 4.f) return false;
                }
                for (Player* enemy : c.roster.enemies)
                {
                    if (!IsMeleeClass(enemy) || (coverHome && MeleeStoppedMs(enemy) >= 1500)) continue;
                    float const clearance = coverHome ? 12.f : std::min(6.f, c.bot->GetDistance(enemy));
                    if (enemy->GetDistance(p.x, p.y, p.z) + (coverHome ? 0.f : 1.f) < clearance) return false;
                }
            }
        }
        return !points.empty() && WalkableRoute(c.bot->GetMap(), points);
    }
    bool MageControlsHealer(Ctx const& c, Player* healer)
    {
        if (!Cfg().healerCc || !c.prof.ccEnabled) return false;
        if (!IsHealer(healer) || !((healer->getClass() == CLASS_PALADIN && healer->HasSpell(4987)) ||
            (healer->getClass() == CLASS_PRIEST && (healer->HasSpell(527) || healer->HasSpell(988))))) return false;
        for (Player* a : c.roster.allies)
            if (a->getClass() == CLASS_MAGE)
                for (uint32 id : {118u, 12824u, 12825u, 12826u, 28271u, 28272u})
                    if (a->HasSpell(id)) return true;
        return false;
    }
    bool UnderMeleePressure(Ctx const& c)
    {
        for (Player* e : c.roster.enemies) if (MeleePressure(c, e)) return true;
        return false;
    }
    // ---- 9 Nov 2026 (P17/P18): free melee, raised ground and drop-offs ----
    bool FreeMelee(Player* e) { return e && e->IsAlive() && IsMeleeClass(e) && MeleeStoppedMs(e) < 1500; }
    template<class Path>
    float RouteYards(Path const& points)
    {
        float length = 0.f;
        for (size_t i = 1; i < points.size(); ++i) length += (points[i] - points[i - 1]).length();
        return length;
    }
    // P18: standing at least 5 y above every living enemy melee (Blade's Edge bridge over the floor). The
    // user's warlock held the bridge at z 11-12.5 with melee at z 1-3 beneath it (/17, /18, /19).
    bool Perched(Ctx const& c)
    {
        bool any = false;
        for (Player* e : c.roster.enemies)
        {
            if (!e->IsAlive() || !IsMeleeClass(e)) continue;
            any = true;
            if (!AP::AboveReach(c.bot->GetPositionZ(), e->GetPositionZ())) return false;
        }
        return any;
    }
    // P4 for casters: a healthy DPS (>= 90%) needs its healer in range only; otherwise the full lane rule.
    bool CasterDestination(Ctx const& c, float x, float y, float z)
    {
        if (AP::DpsLaneSightNeeded(c.bot->GetHealthPercent())) return DpsDestination(c, x, y, z);
        Player* healer = OwnHealer(c);
        return !healer || AP::DpsLaneRangeOk(healer->GetDistance(x, y, z));
    }
    // P18 drop: a straight move off the edge of the surface the bot stands on, along (ux, uy). `edge` is the
    // last 1 y sample still on that surface, `air` a point 2 y beyond it at the same height (clear of the edge),
    // `landing` open floor 5-13 y below, 4 y beyond the edge. Every leg is ray-checked: no jump spline, no
    // route through collision (Lessons L3). False when there is no edge that way or the landing is unsafe.
    bool FindDropLeg(Ctx const& c, float ux, float uy, G3D::Vector3& edge, G3D::Vector3& air, G3D::Vector3& landing, float& dropYards,
        bool avoidMelee = true)
    {
        Player* bot = c.bot;
        Map* map = bot->GetMap();
        float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
        float lastZ = bz;
        int edgeStep = 0;
        for (int s = 1; s <= 9; ++s)
        {
            float const h = map->GetHeight(bx + ux * float(s), by + uy * float(s), bz + 2.f);
            if (h <= INVALID_HEIGHT) return false;
            if (bz - h >= AP::HIGH_GROUND_MIN_RISE) { edgeStep = s; break; }
            if (std::fabs(h - lastZ) > 1.5f) return false; // a step or a wall, not an edge
            lastZ = h;
        }
        if (!edgeStep) return false;
        edge = G3D::Vector3(bx + ux * float(edgeStep - 1), by + uy * float(edgeStep - 1), lastZ);
        float const ax = bx + ux * float(edgeStep + 1), ay = by + uy * float(edgeStep + 1);
        float const lx = bx + ux * float(edgeStep + 3), ly = by + uy * float(edgeStep + 3);
        float const underAir = map->GetHeight(ax, ay, bz + 2.f);
        float const lz = map->GetHeight(lx, ly, bz + 2.f);
        if (underAir <= INVALID_HEIGHT || lz <= INVALID_HEIGHT || bz - underAir < AP::HIGH_GROUND_MIN_RISE) return false;
        air = G3D::Vector3(ax, ay, lastZ);
        landing = G3D::Vector3(lx, ly, lz);
        dropYards = bz - lz;
        bool const landingOpen = OpenFloor(map, lx, ly, lz) && EnclosedRays(map, lx, ly, lz, 2.5f) <= 6;
        bool const legsClear =
            (edgeStep == 1 || map->IsInLineOfSight(bx, by, bz + 1.5f, edge.x, edge.y, edge.z + 1.5f, false)) &&
            map->IsInLineOfSight(edge.x, edge.y, edge.z + 1.5f, air.x, air.y, air.z + 1.5f, false) &&
            map->IsInLineOfSight(air.x, air.y, air.z + 1.5f, lx, ly, lz + 1.5f, false) &&
            map->IsInLineOfSight(air.x, air.y, air.z + 0.3f, lx, ly, lz + 0.8f, false);
        // A caster does not land beside a free melee; a melee dropping onto its target does not care.
        float melee = 999.f;
        if (avoidMelee)
            for (Player* e : c.roster.enemies)
                if (FreeMelee(e)) melee = std::min(melee, e->GetDistance(lx, ly, lz));
        return AP::DropAllowed(dropYards, landingOpen, legsClear, melee);
    }
    void FillDrop(ArenaBrain::Decision& out, G3D::Vector3 const& edge, G3D::Vector3 const& air, G3D::Vector3 const& landing)
    {
        out = ArenaBrain::Decision();
        out.move = true; out.direct = true; out.viaCount = 2;
        out.via[0][0] = edge.x; out.via[0][1] = edge.y; out.via[0][2] = edge.z;
        out.via[1][0] = air.x; out.via[1][1] = air.y; out.via[1][2] = air.z;
        out.x = landing.x; out.y = landing.y; out.z = landing.z;
        out.holdMs = 1500;
    }
    // 23 Oct 2026 (P6, /8 19:42:34-38): an enemy whose control by our team ends soon and that this druid
    // (Cyclone) or mage (Polymorph) can follow; cover moves wait so the relay stays in range.
    Player* RelayPendingTarget(Ctx const& c)
    {
        char const* name = c.bot->getClass() == CLASS_DRUID ? "cyclone" : (c.bot->getClass() == CLASS_MAGE ? "polymorph" : nullptr);
        if (!name) return nullptr;
        uint32 const id = SpellIdFor(c.ai, name);
        SpellEntry const* info = id ? sSpellTemplate.LookupEntry<SpellEntry>(id) : nullptr;
        if (!info || !c.bot->HasSpell(id) || !c.bot->IsSpellReady(id)) return nullptr;
        Player* low = LowestAlly(c.roster);
        if ((low && low->GetHealthPercent() < 60.f) || UnderMeleePressure(c)) return nullptr;
        uint32 const castMs = EffectiveCastMs(c.bot, info);
        for (Player* e : c.roster.enemies)
            if (AP::RelayHoldsPosition(OurControlRemainingMs(c.bot, c.roster, e), castMs) && DrLevel(e, id) < 2) return e;
        return nullptr;
    }
    bool RogueRecovery(Ctx const& c)
    {
        if (c.bot->getClass() != CLASS_ROGUE ||
            // Before: !AP::RogueRecovering(hp, c.now < c.mem->rogueRecoveryUntil)
            !AP::RogueResetNeeded(c.bot->GetHealthPercent(), c.now < c.mem->rogueRecoveryUntil, true)) return false;
        for (Player* ally : c.roster.allies)
            if (ally != c.bot && IsHealer(ally)) return true;
        return false;
    }
    bool EscapeNeedsMovement(Ctx const& c)
    {
        float const dx = c.bot->GetPositionX() - c.mem->escapeX, dy = c.bot->GetPositionY() - c.mem->escapeY;
        Player* other = LowestAlly(c.roster, c.bot);
        return EscapeForm(c.bot) && c.mem->escapeFormSince &&
            AP::EscapeMovementFirst(WorldTimer::getMSTimeDiff(c.mem->escapeFormSince, c.now), std::sqrt(dx*dx + dy*dy),
                c.bot->GetHealthPercent(), other ? other->GetHealthPercent() : 100.f);
    }
    Player* PursuedHealer(Ctx const& c, Player* enemy)
    {
        if (!IsMeleeClass(enemy)) return nullptr;
        for (Player* ally : c.roster.allies)
            if (IsHealer(ally) && enemy->GetDistance(ally) <= 30.f && TargetedByEnemy(c, enemy, ally))
                return ally;
        return nullptr;
    }
    // 21 Oct 2026 (Blade's Edge /9, human resto Malfurionn): Cyclone, else Entangling Roots, on the melee
    // coming for a resto druid before it connects, then run/heal while it is held. Only casts that
    // finish before the melee arrives (SafeHealerCast); never cancels a form for it.
    bool HealerSelfPeel(PlayerbotAI* ai, Ctx& c, Player* pursuer, ArenaBrain::Decision& out)
    {
        if (!Cfg().peels || !c.prof.peelEnabled || !c.healer || c.bot->getClass() != CLASS_DRUID || !pursuer ||
            !IsMeleeClass(pursuer) || !TargetedByEnemy(c, pursuer, c.bot)) return false;
        if (ControlRemainingMs(pursuer, false) > 500 || pursuer->hasUnitState(UNIT_STAT_ROOT) || CycloneBanish().On(pursuer) ||
            CcByUs(c.bot, c.roster, pursuer) ||
            ClaimedByOther(c.match->ccClaims, Raw(pursuer->GetObjectGuid()), Raw(c.bot->GetObjectGuid()), c.now)) return false;
        Player* other = LowestAlly(c.roster, c.bot);
        float const distance = c.bot->GetDistance(pursuer);
        // Cyclone makes the target immune: never on our team's kill target once it is low.
        bool const lowKill = TeamKillTarget(c) == pursuer && pursuer->GetHealthPercent() <= 50.f;
        for (ArenaSpell const& s : {ArenaSpell{"cyclone", CLASS_DRUID, U_CC, 0, false}, ArenaSpell{"entangling roots", CLASS_DRUID, U_PEEL, 0, false}})
        {
            bool const roots = !strcmp(s.name, "entangling roots");
            if (roots && !AP::SelfPeelRootsUseful(distance)) continue;
            if (!roots && lowKill) continue;
            uint32 id = 0;
            if (!Known(ai, s, id) || ImmuneTo(c.bot, pursuer, id) || DrLevel(pursuer, id) >= 2) continue;
            if (!AP::HealerSelfPeel(true, distance, other ? other->GetHealthPercent() : 100.f, SafeHealerCast(c, id))) continue;
            if (!Ready(ai, s, pursuer, id)) continue;
            out = ArenaBrain::Decision(); FillCast(out, s.name, id, pursuer, c.bot);
            out.claimKey = Raw(pursuer->GetObjectGuid()); out.claimMs = 2000; out.ccClaim = true;
            out.reason = "self_peel=1;spell=" + std::string(s.name) + ";enemy=" + pursuer->GetName() + ";dist=" + Fmt(distance) +
                ";dr=" + std::to_string(DrLevel(pursuer, id)) + ";ally_hp=" + Fmt(other ? other->GetHealthPercent() : 100.f);
            return true;
        }
        return false;
    }
    bool SapSetupPending(Ctx const& c)
    {
        bool engaged = false, rogueReady = false, eligible = false;
        static AuraGroup const sapAura{"sap"};
        for (Player* enemy : c.roster.enemies)
            if (sapAura.On(enemy) && CcByUs(c.bot, c.roster, enemy)) c.team->sapDone = true;
        for (Player* ally : c.roster.allies)
        {
            engaged = engaged || ally->IsInCombat();
            if (ally->getClass() != CLASS_ROGUE || ally->GetHealthPercent() < 55.f) continue;
            // Human rogues have no PlayerbotAI. All three TBC Sap ranks verified in the local spell DB.
            uint32 id = 0;
            for (uint32 rank : {11297u, 2070u, 6770u}) if (ally->HasSpell(rank)) { id = rank; break; }
            if (!id) continue;
            rogueReady = true;
            for (Player* enemy : c.roster.enemies)
                if (!enemy->IsInCombat() && enemy->GetCreatureType() == CREATURE_TYPE_HUMANOID &&
                    !enemy->HasStealthAura() && !enemy->HasInvisibilityAura() &&
                    !CcByUs(c.bot, c.roster, enemy) && ControlRemainingMs(enemy, true) <= 500 &&
                    DrLevel(enemy, id) < 2 && !ImmuneTo(ally, enemy, id)) eligible = true;
        }
        return AP::WaitForSap(rogueReady, c.team->sapDone, engaged, eligible,
            WorldTimer::getMSTimeDiff(c.match->gatesOpen, c.now));
    }
    // 20 Oct 2026: a druid healer is not frozen by the Sap opening; it prowls near the team instead.
    bool DruidHealerAmbulatory(Ctx const& c)
    {
        return c.bot->getClass() == CLASS_DRUID && IsHealer(c.bot);
    }
    // Gates open, nobody of ours in combat: resto druid sits in cat form + Prowl (45 s at most).
    bool DruidStealthHold(Ctx const& c)
    {
        if (!DruidHealerAmbulatory(c) || c.bot->IsInCombat() || !c.match->gatesOpen ||
            WorldTimer::getMSTimeDiff(c.match->gatesOpen, c.now) > 45000) return false;
        for (Player* ally : c.roster.allies) if (ally->IsInCombat()) return false;
        return true;
    }
    bool AttackedByMelee(Ctx const& c, Player* ally)
    {
        for (Player* e : c.roster.enemies)
            if (IsMeleeClass(e) && TargetedByEnemy(c, e, ally) && e->GetDistance(ally) <= 25.f) return true;
        return false;
    }
    void OwnHot(Player* caster, Unit* target, uint32 id, uint32& stacks, uint32& remaining)
    {
        stacks = remaining = 0;
        for (auto const& kv : target->GetSpellAuraHolderMap())
        {
            SpellAuraHolder const* h = kv.second;
            if (!h || h->IsDeleted() || h->GetSpellProto()->Id != id || h->GetCasterGuid() != caster->GetObjectGuid()) continue;
            stacks = h->GetStackAmount(); remaining = uint32(std::max(0, h->GetAuraDuration()));
            return;
        }
    }
    bool PurposefulShout(Ctx& c, float killHp)
    {
        float peelHp = 100.f;
        for (Player* e : c.roster.enemies)
        {
            Unit* victim = e->GetVictim();
            if (victim && c.roster.Ally(victim) && IsMeleeClass(e) && c.bot->GetDistance(e) <= 8.f)
                peelHp = std::min(peelHp, victim->GetHealthPercent());
        }
        return AP::PurposefulFear(killHp, peelHp);
    }
}

using ArenaBrain::Decision;

// ================================================================ public API
bool ArenaBrain::Enabled() { return Cfg().enabled; }

bool ArenaBrain::Active(PlayerbotAI* ai)
{
    if (!Cfg().enabled || !ai) return false;
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->InArena() || bot->IsBeingTeleported()) return false;
    BattleGround* bg = bot->GetBattleGround();
    return bg && bg->GetStatus() == STATUS_IN_PROGRESS;
}

float ArenaBrain::Skill(PlayerbotAI* ai)
{
    Ctx c;
    return MakeCtx(ai, c) ? c.team->skill : 0.f;
}

AP::Profile ArenaBrain::GetProfile(PlayerbotAI* ai)
{
    Ctx c;
    return MakeCtx(ai, c) ? c.prof : AP::Profile();
}

bool ArenaBrain::FocusEnabled()
{
    return sPlayerbotAIConfig.arenaCoordination || (Cfg().enabled && Cfg().smartTargeting);
}

// ------------------------------------------------------- casting mind games
bool ArenaBrain::AllowsCast(PlayerbotAI* ai, uint32_t spellId, Unit* target)
{
    if (!Active(ai) || ai->IsRealPlayer()) return true;
    SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(spellId);
    if (!info) return true; // native missing-spell handling remains authoritative
    uint32 const castMs = EffectiveCastMs(ai->GetBot(), info);
    if (!castMs && !IsChanneledSpell(info)) return true;
    Ctx c;
    if (!MakeCtx(ai, c)) return true;
    AP::CastRisk const risk = ReadCastRisk(c, info, target, castMs);
    bool const committed = c.mem->commitUntil && int32(c.mem->commitUntil - c.now) > 0 && AP::CommitAllowed(risk);
    bool const allowed = AP::AllowRiskyCast(risk, WantsFake(c, risk),
        c.mem->fakeSettleUntil && int32(c.mem->fakeSettleUntil - c.now) > 0, committed);
    if (!allowed) RecordDecision(ai, -1, "arena cast safety", "arena cast safety", "spell_gate",
        risk.meleeInterrupt ? "melee_interrupt_pressure" : "fake_cast_settle", 0, spellId, -1, target);
    return allowed;
}

void ArenaBrain::OnCastStarted(PlayerbotAI* ai, uint32_t spellId)
{
    if (!Active(ai) || ai->IsRealPlayer()) return;
    Player* bot = ai->GetBot();
    Spell* cast = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    if (!cast || cast->m_spellInfo->Id != spellId || !cast->GetCastTime()) return;
    Ctx c;
    if (!MakeCtx(ai, c)) return;
    c.mem->ownCastId = spellId;
    c.mem->ownCastStarted = c.now;
    AP::CastRisk const risk = ReadCastRisk(c, cast->m_spellInfo, cast->m_targets.getUnitTarget(),
        uint32(std::max(0, cast->GetCastTime())));
    // 6 Nov 2026 (P11, /15): the cast after unbitten fakes is committed; the monitor lets it finish.
    if (c.mem->commitUntil && int32(c.mem->commitUntil - c.now) > 0 && AP::CommitAllowed(risk) && risk.meleeInterrupt)
    {
        c.mem->commitCastId = spellId;
        c.mem->commitUntil = 0;
        c.mem->fakePlanned = false;
        Log(ai, "fake_cast", "state=commit;spell_id=" + std::to_string(spellId) + ";after_fakes=" +
            std::to_string(c.mem->unbittenFakes) + ";hp=" + Fmt(risk.selfHp) + ";ally_hp=" + Fmt(risk.allyHp));
        c.mem->unbittenFakes = 0;
        return;
    }
    c.mem->fakePlanned = cast->IsInterruptible() && WantsFake(c, risk);
    if (!c.mem->fakePlanned) return;
    c.mem->fakeStop = AP::FakeStopMs(c.prof, risk.castMs, AP::Mix(c.mem->opportunitySeed, c.now));
    c.mem->fakeUntil = c.now + AP::FakeCooldownMs(c.prof);
    Log(ai, "fake_cast", "state=planned;spell_id=" + std::to_string(spellId) +
        ";stop_ms=" + std::to_string(c.mem->fakeStop) + ";hp=" + Fmt(risk.selfHp) + ";ally_hp=" + Fmt(risk.allyHp));
}

void ArenaBrain::UpdateCastMindGames(PlayerbotAI* ai)
{
    if (!ai) return;
    if (!Active(ai) || ai->IsRealPlayer()) { RestoreArenaPetReaction(ai); return; }
    auto match = Match(ai->GetBot()->GetBattleGround());
    BotMemory& mem = match->bots[Raw(ai->GetBot()->GetObjectGuid())];
    uint32 const now = Now();
    if (mem.castPoll && WorldTimer::getMSTimeDiff(mem.castPoll, now) < 100) return;
    mem.castPoll = now;
    Ctx c;
    if (!MakeCtx(ai, c)) return;
    UpdateArenaPet(c);
    // P3/L21: an engine wait must not swallow the burn's cast window. Native readiness/GCD still apply.
    Decision burnDefense;
    if (FindManaBurnDefense(ai, burnDefense) && ExecuteCast(ai, burnDefense, "defensive"))
    {
        ai->ForceImmediateInternalUpdate();
        return;
    }
    Spell* cast = c.bot->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    CurrentSpellTypes slot = CURRENT_GENERIC_SPELL;
    if (!cast || cast->getState() != SPELL_STATE_CASTING)
    {
        cast = c.bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
        slot = CURRENT_CHANNELED_SPELL;
    }
    // Before: if (cast && cast->getState() == SPELL_STATE_CASTING && cast->m_spellInfo && cast->GetCastedTime())
    // Channels leave CASTING for SPELL_STATE_CHANNELING (Spell.cpp), so a running channel was never re-checked
    // when a melee with a ready interrupt arrived mid-channel.
    bool const running = cast && (cast->getState() == SPELL_STATE_CASTING ||
        (slot == CURRENT_CHANNELED_SPELL && cast->getState() == SPELL_STATE_CHANNELING));
    if (running && cast->m_spellInfo && cast->GetCastedTime())
    {
        uint32 const id = cast->m_spellInfo->Id;
        AP::CastRisk const risk = ReadCastRisk(c, cast->m_spellInfo, cast->m_targets.getUnitTarget(),
            uint32(std::max(0, cast->GetCastTime())));
        bool const planned = mem.fakePlanned && mem.ownCastId == id;
        bool const afford = AP::CanAffordFake(risk);
        // Before: !AP::AllowRiskyCast(risk, planned && afford, false). A committed cast is not cancelled
        // for melee pressure unless the caster drops below the commit health floor.
        bool const committed = mem.commitCastId == id && AP::CommitAllowed(risk);
        bool const unsafe = !AP::AllowRiskyCast(risk, planned && afford, false, committed);
        bool const due = planned && afford && cast->GetCastedTime() >= 200 &&
            WorldTimer::getMSTimeDiff(mem.ownCastStarted, now) >= mem.fakeStop;
        // If the interrupt was spent, the enemy was controlled, or an urgent heal is needed,
        // finish instead. A damaged DPS under melee pressure abandons the bait to escape.
        if (planned && !afford && !unsafe) mem.fakePlanned = false;
        if ((unsafe || due) && cast->CanBeInterrupted() && !c.bot->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL))
        {
            uint32 const remaining = cast->GetCastedTime();
            uint32 const elapsed = mem.ownCastId == id ? WorldTimer::getMSTimeDiff(mem.ownCastStarted, now) : 0;
            // Save every value before cancellation: the core owns the Spell lifetime.
            c.bot->InterruptSpell(slot);
            ai->SpellInterrupted(id);
            mem.fakePlanned = false;
            mem.ownCastId = 0;
            mem.commitCastId = 0;
            mem.fakeSettleUntil = now + (due ? 250u + uint32(200.f * (1.f - c.prof.skill)) : 0u);
            mem.lastKite = 0;
            // 6 Nov 2026 (P11, /15): count fakes the interrupter let pass; open a commit window after them.
            bool commit = false;
            if (due)
            {
                if (mem.lastFakeStop && WorldTimer::getMSTimeDiff(mem.lastFakeStop, now) > AP::FAKE_STREAK_RESET_MS)
                    mem.unbittenFakes = 0;
                mem.lastFakeStop = now;
                if (risk.interruptThreat) ++mem.unbittenFakes; // the kick is still ready: not bitten
                commit = risk.interruptThreat &&
                    AP::CommitAfterFake(c.prof, mem.unbittenFakes, AP::Mix(c.mem->opportunitySeed, now));
                if (commit) mem.commitUntil = now + AP::FAKE_COMMIT_WINDOW_MS;
            }
            ai->ForceImmediateInternalUpdate(); // native GCD/school lockouts still apply
            Log(ai, due ? "fake_cast" : "cast_safety", "state=stopped;spell_id=" + std::to_string(id) +
                ";elapsed_ms=" + std::to_string(elapsed) + ";remaining_ms=" + std::to_string(remaining) +
                ";hp=" + Fmt(risk.selfHp) + ";ally_hp=" + Fmt(risk.allyHp) +
                ";reason=" + (due ? "bait_interrupt" : "melee_interrupt_pressure") +
                (due ? ";unbitten=" + std::to_string(mem.unbittenFakes) + ";commit_next=" + (commit ? "1" : "0") : std::string()));
        }
    }
    else
    {
        mem.ownCastId = 0;
        mem.fakePlanned = false;
        mem.commitCastId = 0;
        // The kick was spent (or no interrupter is near): the fake streak is over.
        if (mem.threatCached && !mem.threatAny) { mem.unbittenFakes = 0; mem.commitUntil = 0; }
    }
    // Poll while the ordinary engine is waiting on a GCD/movement delay. Wake that engine
    // only for a usable interrupt, keeping its defensive/critical-heal priorities intact.
    if (!c.bot->IsNonMeleeSpellCasted(false, false, true))
    {
        Decision interrupt;
        if (FindInterrupt(ai, interrupt)) ai->ForceImmediateInternalUpdate();
    }
}

// ------------------------------------------------------------- interrupts
bool ArenaBrain::FindInterrupt(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!Cfg().interrupts || !MakeCtx(ai, c)) return false;
    uint64 const self = Raw(c.bot->GetObjectGuid());
    bool const enemyHealerAlive = !EnemyHealers(c.roster).empty();
    if (c.mem->kickDue)
    {
        Decision const& pending = c.mem->committedKick;
        Unit* unit = ai->GetUnit(ObjectGuid(pending.target));
        Player* enemy = unit && unit->IsPlayer() ? static_cast<Player*>(unit) : nullptr;
        EnemyCast observed;
        bool const valid = enemy && ValidEnemy(c.bot, enemy, c.bg) && c.bot->IsWithinLOSInMap(enemy) &&
            !ControlRemainingMs(enemy, false) && !ImmuneAll().On(enemy) && !CcByUs(c.bot, c.roster, enemy);
        bool const sameCast = valid && ReadCast(c.bot, c.roster, enemy, observed) &&
            reinterpret_cast<uintptr_t>(observed.spell) == c.mem->kickCast;
        // A small motor-commit window makes a late cancel capable of baiting a real kick.
        // Better players usually notice the cancel; nobody reads the opponent's intention.
        bool const earlyCancel = !sameCast && int32(c.mem->kickFinish - c.now) > 150;
        bool const live = valid && int32(c.mem->kickExpires - c.now) >= 0 &&
            (sameCast || (earlyCancel && c.mem->kickMayBite));
        if (live && !ClaimedByOther(c.match->interruptClaims, pending.claimKey, self, c.now))
        {
            if (int32(c.mem->kickDue - c.now) > 0) return false;
            for (ArenaSpell const& s : SPELLS)
                if (pending.spell == s.name)
                {
                    uint32 id = 0;
                    if (Ready(ai, s, enemy, id) && id == pending.spellId)
                    {
                        out = pending;
                        out.reason += std::string(";committed=1;bite=") + (sameCast ? "0" : "1");
                        return true;
                    }
                    break;
                }
        }
        c.mem->kickDue = 0;
    }
    int bestScore = -1;
    for (Player* enemy : c.roster.enemies)
    {
        EnemyCast cast;
        uint64 const casterKey = Raw(enemy->GetObjectGuid());
        // Before:
        // if (!ReadCast(c.bot, c.roster, enemy, cast))
        // {
        //     // Forget casts that ended so the next one starts a fresh reaction.
        //     for (auto it = c.mem->casts.begin(); it != c.mem->casts.end();)
        //         it = (WorldTimer::getMSTimeDiff(it->second.touched, c.now) > 3000) ? c.mem->casts.erase(it) : std::next(it);
        //     continue;
        // }
        if (!ValidEnemy(c.bot, enemy, c.bg) || !c.bot->IsWithinLOSInMap(enemy) || !ReadCast(c.bot, c.roster, enemy, cast))
        {
            // A cancelled cast must not donate its reaction time to a same-spell recast.
            c.mem->casts.erase(casterKey);
            continue;
        }
        uint64 const key = AP::Mix(casterKey, cast.spell->m_spellInfo->Id);
        // Before: CastMemory& m = c.mem->casts[key];
        //         if (!m.firstSeen || cast.remaining > m.lastRemaining + 200 || WorldTimer::getMSTimeDiff(m.touched, c.now) > 1500)
        CastMemory& m = c.mem->casts[casterKey];
        uintptr_t const identity = reinterpret_cast<uintptr_t>(cast.spell);
        if (!m.firstSeen || m.identity != identity || cast.remaining > m.lastRemaining + 200 || WorldTimer::getMSTimeDiff(m.touched, c.now) > 1500)
        {
            uint64 const seed = AP::Mix(c.mem->opportunitySeed, AP::Mix(key, c.now));
            m.firstSeen = c.now;
            m.reaction = AP::ReactionMs(c.prof, seed);
            m.juke = AP::JukeWait(c.prof, seed);
            m.overlooked = AP::Overlooked(c.prof, seed);
            m.identity = identity;
        }
        m.lastRemaining = cast.remaining;
        m.touched = c.now;
        bool const resurrect = cast.facts.kind == AP::CastKind::Resurrect;
        // Before: if (m.overlooked) continue;
        // 17 Nov 2026 (P19): a 10 s resurrection is never "overlooked".
        if (m.overlooked && !resurrect) continue;
        // 19 Oct 2026 (third review): a shaman grounds Polymorph/Fear/Cyclone aimed at an ally
        // (the healer first) once it has noticed the cast, instead of waiting into it for a kick.
        if (c.bot->getClass() == CLASS_SHAMAN && cast.facts.kind == AP::CastKind::Control && cast.target &&
            cast.target->IsPlayer() && c.roster.Ally(cast.target) && WorldTimer::getMSTimeDiff(m.firstSeen, c.now) >= m.reaction &&
            !ClaimedByOther(c.match->interruptClaims, key, self, c.now))
        {
            ArenaSpell const ground{"grounding totem", CLASS_SHAMAN, 0, 0, false}; uint32 gid = 0;
            int const groundScore = AP::InterruptScore(cast.facts) + 5;
            if (groundScore > bestScore && AP::GroundingForControl(true, c.bot->GetDistance(cast.target), false, cast.remaining) &&
                Ready(ai, ground, c.bot, gid))
            {
                Decision d; FillCast(d, "grounding totem", gid, c.bot, c.bot); d.target = 0;
                d.score = groundScore; d.claimKey = key; d.claimMs = AP::INTERRUPT_CLAIM_MS;
                d.reason = "grounding=1;caster=" + std::string(enemy->GetName()) + ";cast=" + cast.spell->m_spellInfo->SpellName[0] +
                    ";protect=" + Name(cast.target);
                out = d; bestScore = groundScore;
                continue;
            }
        }

        // Before: int const score = AP::InterruptScore(cast.facts);
        bool const pressureLockout = IsMeleeClass(c.bot) && c.bot->GetVictim() == enemy &&
            c.bot->CanReachWithMeleeAttack(enemy) && cast.facts.kind == AP::CastKind::Damage;
        int const score = std::max(AP::InterruptScore(cast.facts), pressureLockout ? 65 : 0);
        AP::InterruptTiming timing;
        timing.seenMs = WorldTimer::getMSTimeDiff(m.firstSeen, c.now);
        timing.reactionMs = m.reaction;
        timing.progress = cast.progress;
        timing.remainingMs = cast.remaining;
        timing.jukeWait = m.juke;
        timing.channel = cast.channel;
        timing.control = cast.facts.kind == AP::CastKind::Control;
        // Before: urgent = control on our healer || heal < 35% || damage < 40%.
        timing.urgent = (timing.control && cast.facts.targetIsOurHealer) ||
            (cast.facts.kind == AP::CastKind::Heal && cast.facts.targetHpPct < 35.f) ||
            (cast.facts.kind == AP::CastKind::Damage && cast.facts.targetHpPct < 40.f) || resurrect;
        // 23 Oct 2026 (P8, Ruins 17927804402387465/8): a rogue Shadowsteps onto a caster hard-casting control on
        // its healer as soon as it reacts (no anti-juke wait), so the Kick can follow before the cast lands.
        if (score > bestScore && c.bot->getClass() == CLASS_ROGUE && cast.facts.kind == AP::CastKind::Control &&
            cast.facts.targetIsOurHealer && timing.seenMs >= timing.reactionMs &&
            !ClaimedByOther(c.match->interruptClaims, key, self, c.now))
        {
            ArenaSpell const kick{"kick", CLASS_ROGUE, U_INTERRUPT, 0, false}, step{"shadowstep", CLASS_ROGUE, 0, 0, false};
            uint32 kickId = 0, stepId = 0;
            bool const kickReady = Known(ai, kick, kickId) && c.bot->IsSpellReady(kickId) && c.bot->GetPower(POWER_ENERGY) >= 25;
            if (AP::GuardHealerGapClose(true, c.bot->GetDistance(enemy), cast.remaining, kickReady) && Ready(ai, step, enemy, stepId))
            {
                Decision d; FillCast(d, "shadowstep", stepId, enemy, c.bot);
                d.score = score;
                d.reason = "guard_healer=1;caster=" + std::string(enemy->GetName()) + ";cast=" + cast.spell->m_spellInfo->SpellName[0] +
                    ";protect=" + Name(cast.target) + ";dist=" + Fmt(c.bot->GetDistance(enemy)) + ";remaining_ms=" + std::to_string(cast.remaining);
                out = d; bestScore = score;
                continue;
            }
        }
        // 25 Oct 2026 (P6/P8, user): a resto druid near an enemy healer healing a low target Feral Charges it
        // (interrupt + root) while our team is healthy, then the kite's pillar home takes it back to cover.
        // Feral Charge is off the GCD; from caster form the bear shift (GCD) goes first, with Furor 5/5 rage.
        if (score > bestScore && c.healer && c.bot->getClass() == CLASS_DRUID && cast.facts.kind == AP::CastKind::Heal &&
            cast.facts.casterIsHealer && timing.seenMs >= timing.reactionMs && c.bot->IsWithinLOSInMap(enemy) &&
            !ClaimedByOther(c.match->interruptClaims, key, self, c.now))
        {
            ShapeshiftForm const form = c.bot->GetShapeshiftForm();
            bool const inBear = form == FORM_BEAR || form == FORM_DIREBEAR;
            ArenaSpell const charge{"feral charge", CLASS_DRUID, U_INTERRUPT, 0, false};
            uint32 chargeId = 0;
            Player* lowAlly = LowestAlly(c.roster);
            if (Known(ai, charge, chargeId) && !ImmuneTo(c.bot, enemy, chargeId) && (inBear || c.bot->HasSpell(17061)) &&
                AP::DruidChargeInterrupt(cast.facts.targetHpPct, lowAlly ? lowAlly->GetHealthPercent() : 100.f,
                    c.bot->GetDistance(enemy), cast.remaining, inBear, 1500))
            {
                std::string const why = "caster=" + std::string(enemy->GetName()) + ";cast=" + cast.spell->m_spellInfo->SpellName[0] +
                    ";cast_target=" + Name(cast.target) + ";target_hp=" + Fmt(cast.facts.targetHpPct) +
                    ";dist=" + Fmt(c.bot->GetDistance(enemy)) + ";remaining_ms=" + std::to_string(cast.remaining);
                if (inBear && Ready(ai, charge, enemy, chargeId))
                {
                    Decision d; FillCast(d, "feral charge", chargeId, enemy, c.bot);
                    d.score = score; d.claimKey = key; d.claimMs = AP::INTERRUPT_CLAIM_MS;
                    d.reason = "feral_charge=1;" + why;
                    c.mem->lastCover = 0; // re-evaluate the pillar home right after the charge
                    out = d; bestScore = score;
                    continue;
                }
                if (!inBear)
                    for (char const* bear : {"dire bear form", "bear form"})
                    {
                        ArenaSpell const s{bear, CLASS_DRUID, 0, 0, false}; uint32 id = 0;
                        if (!Ready(ai, s, c.bot, id)) continue;
                        Decision d; FillCast(d, bear, id, c.bot, c.bot); d.target = 0;
                        d.score = score; d.reason = "feral_charge_prep=1;" + why;
                        out = d; bestScore = score;
                        break;
                    }
                if (bestScore == score) continue;
            }
        }
        if (score <= bestScore || !AP::ShouldInterrupt(c.prof, score, timing, c.healer)) continue;
        if (ClaimedByOther(c.match->interruptClaims, key, self, c.now)) continue;

        for (ArenaSpell const& s : SPELLS)
        {
            if (!(s.use & U_INTERRUPT) && !((s.use & U_INTERRUPT_HARD) && score >= 85)) continue;
            uint32 id = 0;
            if (!Ready(ai, s, enemy, id)) continue;
            Player* exposedAlly = cast.target && cast.target->IsPlayer() && c.roster.Ally(cast.target) &&
                IsHealer(static_cast<Player*>(cast.target)) ? LowestAlly(c.roster, static_cast<Player*>(cast.target)) : nullptr;
            bool const repentanceRescue = !strcmp(s.name, "repentance") && cast.facts.kind == AP::CastKind::Control &&
                exposedAlly && exposedAlly->GetHealthPercent() <= 55.f;
            // 23 Oct 2026 (P8): a control cast on our healer is a rescue; the reserved Intercept may answer it.
            if ((s.use & U_INTERRUPT_HARD) && !(s.use & U_INTERRUPT) && SaveControl(c, id) &&
                !(cast.facts.kind == AP::CastKind::Damage && cast.facts.targetHpPct <= 55.f) && !repentanceRescue &&
                !(cast.facts.kind == AP::CastKind::Control && cast.facts.targetIsOurHealer)) continue;
            // A long-cooldown kick is worth more on their healer than on a filler cast.
            // Before: ... score < AP::SAVE_FOR_HEALER_BELOW && Cooldown(id) >= 10000)
            if (c.prof.saveInterruptForHealer && !cast.facts.casterIsHealer && enemyHealerAlive &&
                score < AP::SAVE_FOR_HEALER_BELOW && Cooldown(id) >= 10000 &&
                !(pressureLockout && Cooldown(id) <= 15000 && (s.use & U_INTERRUPT)))
                continue;
            if ((s.use & U_INTERRUPT_HARD) && !(s.use & U_INTERRUPT) && (ImmuneTo(c.bot, enemy, id) || DrLevel(enemy, id) >= 2))
                continue;
            Decision d;
            FillCast(d, s.name, id, s.selfRadius > 0.f ? c.bot : static_cast<Unit*>(enemy), c.bot);
            if (s.selfRadius > 0.f) d.target = 0;
            d.score = score;
            d.claimKey = key;
            d.claimMs = AP::INTERRUPT_CLAIM_MS;
            std::ostringstream why;
            why << "caster=" << enemy->GetName() << ";cast=" << cast.spell->m_spellInfo->SpellName[0]
                << ";cast_target=" << Name(cast.target) << ";target_hp=" << Fmt(cast.facts.targetHpPct)
                << ";progress=" << Fmt(cast.progress) << ";seen_ms=" << timing.seenMs << ";reaction_ms=" << m.reaction
                << ";wait_fraction=" << Fmt(m.juke) << ";urgent=" << timing.urgent << ";remaining_ms=" << cast.remaining
                << ";pressure_lockout=" << pressureLockout;
            d.reason = why.str();
            out = d;
            bestScore = score;
            break;
        }
    }
    if (bestScore >= 0 && out.target)
    {
        Unit* unit = ai->GetUnit(ObjectGuid(out.target));
        Player* enemy = unit && unit->IsPlayer() ? static_cast<Player*>(unit) : nullptr;
        EnemyCast observed;
        // 17 Nov 2026 (P19): no motor-commit delay on a resurrection (kicked at once).
        if (enemy && ReadCast(c.bot, c.roster, enemy, observed) && !observed.channel && observed.remaining > 500 &&
            observed.facts.kind != AP::CastKind::Resurrect &&
            !((observed.facts.kind == AP::CastKind::Control && observed.facts.targetIsOurHealer) ||
              (observed.facts.kind == AP::CastKind::Heal && observed.facts.targetHpPct < 35.f) ||
              (observed.facts.kind == AP::CastKind::Damage && observed.facts.targetHpPct < 40.f)))
            for (ArenaSpell const& s : SPELLS)
                if (out.spell == s.name && (s.use & U_INTERRUPT) && !s.selfRadius)
                {
                    c.mem->committedKick = out;
                    c.mem->kickDue = c.now + AP::InterruptCommitMs(c.prof);
                    c.mem->kickExpires = c.mem->kickDue + 200;
                    c.mem->kickFinish = c.now + observed.remaining;
                    c.mem->kickCast = reinterpret_cast<uintptr_t>(observed.spell);
                    c.mem->kickMayBite = AP::BitesOnFake(c.prof, AP::Mix(c.mem->opportunitySeed, c.now));
                    return false;
                }
    }
    return bestScore >= 0;
}

namespace
{
    float EarliestMeleeArrival(Ctx const& c);
    bool CcApproach(Ctx const& c, Player* target, float want, float& x, float& y, float& z, bool damageSight = false)
    {
        struct Spot { float x, y, z, length; };
        std::vector<Spot> spots;
        bool const finish = damageSight && c.roster.enemies.size() == 1 && IsHealer(target) && c.bot->GetHealthPercent() >= 70.f;
        auto candidates = AP::RingCandidates({target->GetPositionX(), target->GetPositionY()},
            finish ? std::vector<float>{want, 16.f, 8.f} : std::vector<float>{want}, 16);
        if (damageSight)
        {
            auto local = AP::RingCandidates({c.bot->GetPositionX(), c.bot->GetPositionY()}, {4.f, 8.f, 12.f}, 16);
            candidates.insert(candidates.end(), local.begin(), local.end());
        }
        for (AP::Point p : candidates)
        {
            float const height = c.bot->GetMap()->GetHeight(p.x, p.y, target->GetPositionZ() + 4.f);
            if (height <= INVALID_HEIGHT || std::fabs(height - c.bot->GetPositionZ()) > 6.f) continue;
            if (damageSight && (target->GetDistance(p.x, p.y, height) > want || c.bot->GetDistance(p.x, p.y, height) > (finish ? 80.f : 12.f))) continue;
            if (!c.bot->GetMap()->IsInLineOfSight(p.x, p.y, height + 2.f,
                target->GetPositionX(), target->GetPositionY(), target->GetPositionZ() + 2.f, false)) continue;
            if (c.healer ? !HealerDestination(c, p.x, p.y, height) : !DpsDestination(c, p.x, p.y, height)) continue;
            spots.push_back({p.x, p.y, height, c.bot->GetDistance(p.x, p.y, height)});
        }
        std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.length < b.length; });
        int tried = 0;
        for (Spot const& spot : spots)
        {
            if (++tried > 4) break;
            PathFinder path(c.bot); path.calculate(spot.x, spot.y, spot.z);
            if (!(path.getPathType() & PATHFIND_NORMAL) || !WalkableRoute(c.bot->GetMap(), path.getPath())) continue;
            float length = 0.f; bool safe = true;
            auto const& points = path.getPath();
            for (size_t i = 1; i < points.size(); ++i)
            {
                auto const& point = points[i];
                length += (point - points[i - 1]).length();
                if (c.healer)
                {
                    if (!HealerDestination(c, point.x, point.y, point.z)) { safe = false; break; }
                    for (Player* enemy : c.roster.enemies)
                        if (IsMeleeClass(enemy) && enemy->GetDistance(point.x, point.y, point.z) < 14.f &&
                            MeleeStoppedMs(enemy) < 1500) { safe = false; break; }
                    if (safe)
                        for (Player* enemy : c.roster.enemies)
                            if (MeleePressure(c, enemy) && GapReady(enemy, c.bot, true) && MeleeStoppedMs(enemy) < 1500)
                            { safe = false; break; }
                }
                else if (!DpsDestination(c, point.x, point.y, point.z))
                {
                    // A healthy finisher can briefly cross a pillar's healing blind spot, within healing range.
                    for (Player* ally : c.roster.allies)
                        if (IsHealer(ally) && (!finish || ally->GetDistance(point.x,point.y,point.z) > 35.f)) safe = false;
                }
                if (damageSight)
                    for (Player* enemy : c.roster.enemies)
                        if (IsMeleeClass(enemy) && enemy->GetDistance(point.x, point.y, point.z) < 12.f && MeleeStoppedMs(enemy) < 1500)
                        { safe = false; break; }
                if (!safe) break;
            }
            if (!safe || length > spot.length * 1.8f + 2.f) continue;
            if (damageSight && (length > (finish ? 80.f : 12.f) || !AP::SafeControlCast(uint32(length * 1000.f / std::max(0.1f, c.bot->GetSpeed(MOVE_RUN))),
                EarliestMeleeArrival(c)))) continue;
            x = spot.x; y = spot.y; z = spot.z;
            return true;
        }
        return false;
    }
}

// ---------------------------------------------------------- deny resurrection
// 17 Nov 2026 (P19, Blade's Edge 17949058018939065/12 t=47.7-57.2, Nagrand /8 t=85.9-96.4): the holy paladin
// Kinarin cast Redemption (20773, 10 s) out of combat behind a pillar and the dead shaman came back both
// times. The enemy bots were 15-30 y away on the human warrior, none had sight of the paladin, and
// Redemption read as an "Other" cast (interrupt score 20). Every DPS that is not finishing a kill now answers
// an enemy resurrection: interrupt, hard control, damage (pushback), and walks into sight/reach first.
bool ArenaBrain::FindRezDenial(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!MakeCtx(ai, c) || c.bot->IsNonMeleeSpellCasted(true, false, true)) return false;
    Player* bot = c.bot;
    Player* rezzer = nullptr;
    EnemyCast rez;
    for (Player* e : c.roster.enemies)
    {
        EnemyCast ec;
        if (!ValidEnemy(bot, e, c.bg) || !ReadCast(bot, c.roster, e, ec) || ec.facts.kind != AP::CastKind::Resurrect) continue;
        if (!rezzer || bot->GetDistance(e) < bot->GetDistance(rezzer)) { rezzer = e; rez = ec; }
    }
    if (!rezzer) return false;
    bool dpsAlive = false;
    for (Player* a : c.roster.allies) if (a != bot && !IsHealer(a)) dpsAlive = true;
    bool const melee = IsMeleeClass(bot);
    Unit* kill = TeamKillTarget(c);
    bool const killWindow = kill && kill != rezzer && kill->GetHealthPercent() <= 35.f &&
        bot->GetDistance(kill) <= (melee ? 6.f : 30.f) && bot->IsWithinLOSInMap(kill);
    if (!AP::RezDenialResponder(c.healer, dpsAlive, killWindow)) return false;
    bool const sight = bot->IsWithinLOSInMap(rezzer);
    std::string const why = "rez_denial=1;caster=" + std::string(rezzer->GetName()) + ";cast=" + rez.spell->m_spellInfo->SpellName[0] +
        ";rez_target=" + Name(rez.target) + ";remaining_ms=" + std::to_string(rez.remaining) + ";dist=" + Fmt(bot->GetDistance(rezzer)) +
        ";sight=" + (sight ? "1" : "0");
    if (sight && !ImmuneAll().On(rezzer))
    {
        uint64 const self = Raw(bot->GetObjectGuid());
        uint64 const key = AP::Mix(Raw(rezzer->GetObjectGuid()), rez.spell->m_spellInfo->Id);
        // 1. One interrupt per cast (team claim), stuns and hard interrupts included.
        if (!ClaimedByOther(c.match->interruptClaims, key, self, c.now))
            for (ArenaSpell const& s : SPELLS)
            {
                if (!(s.use & (U_INTERRUPT | U_INTERRUPT_HARD))) continue;
                uint32 id = 0;
                if (!Ready(ai, s, rezzer, id)) continue;
                if ((s.use & U_INTERRUPT_HARD) && !(s.use & U_INTERRUPT) && (ImmuneTo(bot, rezzer, id) || DrLevel(rezzer, id) >= 2)) continue;
                out = Decision(); FillCast(out, s.name, id, s.selfRadius > 0.f ? bot : static_cast<Unit*>(rezzer), bot);
                if (s.selfRadius > 0.f) out.target = 0;
                out.score = 100; out.claimKey = key; out.claimMs = AP::INTERRUPT_CLAIM_MS;
                out.reason = why + ";step=interrupt";
                return true;
            }
        // 2. Hard control that lands before the resurrection does.
        for (ArenaSpell const& s : SPELLS)
        {
            if (!(s.use & U_CC)) continue;
            uint32 id = 0;
            if (!Ready(ai, s, rezzer, id) || ImmuneTo(bot, rezzer, id) || DrLevel(rezzer, id) >= 2) continue;
            SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
            if (!info || EffectiveCastMs(bot, info) + 300 >= rez.remaining) continue;
            out = Decision(); FillCast(out, s.name, id, s.selfRadius > 0.f ? bot : static_cast<Unit*>(rezzer), bot);
            if (s.selfRadius > 0.f) out.target = 0;
            out.score = 95;
            out.reason = why + ";step=control";
            return true;
        }
    }
    // 3. Damage: put the rezzer under attack (pushback); the class rotation follows the target.
    bool const inReach = sight && (melee ? bot->CanReachWithMeleeAttack(rezzer) : bot->GetDistance(rezzer) <= 30.f);
    if (inReach)
    {
        if (bot->GetVictim() == rezzer || CcByUs(bot, c.roster, rezzer)) return false;
        out = Decision(); out.attackUnit = true; out.spell = "rez focus"; out.target = Raw(rezzer->GetObjectGuid());
        out.reason = why + ";step=attack";
        return true;
    }
    // 4. Walk into sight and reach.
    if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT) || HoldingPosition(ai)) return false;
    float x = rezzer->GetPositionX(), y = rezzer->GetPositionY(), z = rezzer->GetPositionZ();
    bool const approach = !melee && CcApproach(c, rezzer, AP::RezDenialReach(false), x, y, z);
    out = Decision(); out.move = true; out.x = x; out.y = y; out.z = z; out.holdMs = 800;
    out.reason = why + ";step=approach;spot=" + (approach ? "sight" : "caster");
    return true;
}

// ---------------------------------------------------------- crowd control
bool ArenaBrain::FindCrowdControl(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!Cfg().healerCc || !MakeCtx(ai, c) || !c.prof.ccEnabled) return false;
    Unit* killTarget = TeamKillTarget(c);
    float const killHp = killTarget ? killTarget->GetHealthPercent() : 100.f;
    bool const window = AP::KillWindow(c.prof, killHp, TeamBursting(c));
    Player* low = LowestAlly(c.roster);
    bool const teamSafe = !low || low->GetHealthPercent() >= c.prof.healerCcTeamSafePct;
    float const lowHp = low ? low->GetHealthPercent() : 100.f;
    bool const engaged = KillTargetEngaged(c, killTarget);
    uint64 const self = Raw(c.bot->GetObjectGuid());

    // Before:
    // std::vector<Player*> targets = EnemyHealers(c.roster);
    // if (targets.empty() && c.prof.skill >= 0.5f)
    //     for (Player* e : c.roster.enemies) if (e != killTarget) targets.push_back(e);
    // std::sort(targets.begin(), targets.end(), [&](Player* a, Player* b) { return c.bot->GetDistance(a) < c.bot->GetDistance(b); });
    // Prioritize enemy healers that are not our current kill target, then off-target DPS so
    // bots also CC DPS when the team plan is KillHealer or when facing double-DPS.
    std::vector<Player*> targets;
    for (Player* h : EnemyHealers(c.roster))
        if (h != killTarget) targets.push_back(h);
    if (c.prof.skill >= 0.25f || targets.empty())
    {
        for (Player* e : c.roster.enemies)
            if (e != killTarget && std::find(targets.begin(), targets.end(), e) == targets.end())
                targets.push_back(e);
    }
    std::sort(targets.begin(), targets.end(), [&](Player* a, Player* b)
    {
        bool const ah = IsHealer(a), bh = IsHealer(b);
        if (ah != bh) return ah;
        return c.bot->GetDistance(a) < c.bot->GetDistance(b);
    });

    // A move toward a target out of sight/range (or a relay pre-position) waits while the
    // remaining targets are checked for a control castable now (AP::CcMoveYields).
    Decision pendingMove;
    bool pending = false;
    std::string pendingName;
    auto deferMove = [&](Decision const& d, Player* target)
    {
        if (!pending) { pendingMove = d; pending = true; pendingName = target->GetName(); }
    };
    for (Player* target : targets)
    {
        if (target == killTarget) continue;
        if (ClaimedByOther(c.match->ccClaims, Raw(target->GetObjectGuid()), self, c.now)) continue;
        bool castingOnLow = false;
        EnemyCast cast;
        if (ReadCast(c.bot, c.roster, target, cast) && cast.facts.kind == AP::CastKind::Heal && cast.facts.targetHpPct < 55.f)
            castingOnLow = true;
        // Also allow CC on off-target DPS actively pressuring our healer or a low ally.
        bool pressuringAlly = false;
        if (!IsHealer(target) && target->GetVictim())
        {
            Player* vic = target->GetVictim()->IsPlayer() ? static_cast<Player*>(target->GetVictim()) : nullptr;
            if (vic && c.roster.Ally(vic) && (IsHealer(vic) || vic->GetHealthPercent() <= 75.f))
                pressuringAlly = true;
        }
        for (ArenaSpell const& s : SPELLS)
        {
            if (!(s.use & U_CC)) continue;
            if (c.healer && c.bot->getClass() == CLASS_DRUID && strcmp(s.name, "cyclone")) continue;
            uint32 id = 0;
            if (!Known(ai, s, id)) continue;
            if (!strcmp(s.name, "repentance") && !RepentanceTarget(ai, target)) continue;
            AP::CcFacts f;
            // Before: if (SaveControl(c, id)) continue;
            // 19 Oct 2026 (fifth review): a rogue spends the Blind it keeps for rescues on the enemy
            // healer when the kill target is low and the healer is a short step away.
            bool const blindFinish = c.bot->getClass() == CLASS_ROGUE && !strcmp(s.name, "blind") && IsHealer(target) &&
                AP::RogueBlindHealerFinish(killHp, lowHp, c.bot->GetDistance(target));
            if (SaveControl(c, id) && !blindFinish) continue;
            f.targetImmune = ImmuneTo(c.bot, target, id);
            f.targetCcRemainingMs = ControlRemainingMs(target, false);
            f.drLevel = DrLevel(target, id);
            f.killWindow = window || pressuringAlly ||
                (c.bot->getClass() == CLASS_MAGE && MageControlsHealer(c, target) && !strcmp(s.name, "polymorph"));
            f.healerCastingOnLow = castingOnLow;
            f.teamSafe = teamSafe;
            f.selfIsHealer = c.healer;
            // Before: f.setupWindow = AP::HealerCcSetup(c.healer, IsHealer(target), lowHp, killHp, engaged);
            f.setupWindow = AP::HealerCcSetup(c.healer, IsHealer(target), lowHp, killHp, engaged) ||
                (killTarget && engaged && AP::OffTargetCcDuringKill(killHp, lowHp));
            // 19 Oct 2026 (fourth review): CC chain finish. A low enemy held by our control is
            // about to come back; control its healer so it lands as that control ends.
            bool chain = false;
            if (IsHealer(target))
            {
                SpellEntry const* ccInfo = sSpellTemplate.LookupEntry<SpellEntry>(id);
                uint32 const ccCastMs = ccInfo ? EffectiveCastMs(c.bot, ccInfo) : 0;
                for (Player* held : c.roster.enemies)
                    if (held != target && !IsHealer(held) &&
                        AP::HealerCcChain(held->GetHealthPercent(), OurControlRemainingMs(c.bot, c.roster, held), ccCastMs))
                    { chain = true; break; }
            }
            if (chain) f.setupWindow = true;
            if (blindFinish) f.setupWindow = true;
            // Relay/recast our team's control on healer or off-target DPS. Include our own
            // Polymorph/Fear so re-casts use the cast deadline rather than the 1-second overlap gate.
            AP::RelayStep relay = AP::RelayStep::None;
            uint32 relayHeldMs = 0;
            if (!s.pet)
            {
                relayHeldMs = OurControlRemainingMs(c.bot, c.roster, target);
                SpellEntry const* relayInfo = sSpellTemplate.LookupEntry<SpellEntry>(id);
                relay = AP::HealerCcRelay(relayHeldMs, relayInfo ? EffectiveCastMs(c.bot, relayInfo) : 0, lowHp, UnderMeleePressure(c));
            }
            if (relay != AP::RelayStep::None)
            {
                f.targetCcRemainingMs = 0;
                f.setupWindow = true;
                f.teamSafe = lowHp >= 60.f;
                // Cyclone is temporarily immune: pre-position during it, but retain the
                // immunity gate for actual casts until it expires. Never cast through immunity.
                if (relay == AP::RelayStep::Prepare && CycloneBanish().On(target)) f.targetImmune = false;
            }
            if (!AP::ShouldCrowdControl(c.prof, f)) continue;
            if (relay == AP::RelayStep::Prepare)
            {
                // Pre-position only: no cast on a target our teammate already holds.
                if (IsMeleeClass(c.bot) || HoldingPosition(ai) || !ai->CanMove() || c.bot->hasUnitState(UNIT_STAT_ROOT)) continue;
                float range = 0.f;
                if (!ai->GetSpellRange(s.name, &range) || range <= 0.f) continue;
                float const want = std::max(1.5f, range - AP::CHASE_MARGIN - 1.f);
                float const dist = c.bot->GetDistance(target);
                bool const sight = c.bot->IsWithinLOSInMap(target);
                if (!AP::CcApproachSpell(c.healer, !strcmp(s.name, "cyclone"), range)) continue;
                if (dist <= range && sight && c.healer && !strcmp(s.name, "cyclone") &&
                    c.bot->GetShapeshiftForm() != FORM_NONE && SafeHealerCast(c, id))
                {
                    out = Decision(); out.cancelForm = true;
                    out.reason = "relay=prepare;cyclone_form=1;target=" + std::string(target->GetName());
                    return true;
                }
                if ((dist <= want && sight) || dist > (c.healer ? 45.f : 40.f)) continue;
                if (c.mem->lastCcMove && WorldTimer::getMSTimeDiff(c.mem->lastCcMove, c.now) < 1000) continue;
                float x = 0.f, y = 0.f, z = 0.f;
                if (!CcApproach(c, target, want, x, y, z)) continue;
                Decision d;
                d.move = true;
                d.holdMs = 1000;
                d.spell = s.name;
                d.target = Raw(target->GetObjectGuid());
                d.x = x; d.y = y; d.z = z;
                d.reason = "relay=prepare;target=" + std::string(target->GetName()) + ";held_ms=" + std::to_string(relayHeldMs) +
                    ";dist=" + Fmt(dist) + ";range=" + Fmt(range);
                // Before: out = d; return true;
                deferMove(d, target);
                continue;
            }
            bool otherHealer = false;
            if (AP::LimitedCcBlocks(OwnLimitedCcElsewhere(c, s.name, target, otherHealer), otherHealer, IsHealer(target), false)) continue;
            if (!strcmp(s.name, "intimidating shout") &&
                !PurposefulShout(c, killHp)) continue;
            // A resto druid with melee on it cannot finish a 1.5 s Cyclone; with the kill
            // target nearly dead, Nature's Swiftness makes it instant (follow-through in
            // FindRescueControl throws it on the next evaluation).
            if (c.healer && !strcmp(s.name, "cyclone") && IsHealer(target) &&
                AP::SwiftCycloneForKill(killHp, lowHp, SafeHealerCast(c, id)) &&
                c.bot->GetDistance(target) <= 19.f && c.bot->IsWithinLOSInMap(target))
            {
                ArenaSpell ns{"nature's swiftness", CLASS_DRUID, 0, 0, false}; uint32 nsId = 0;
                if (Ready(ai, ns, c.bot, nsId))
                {
                    out = Decision(); FillCast(out, ns.name, nsId, c.bot, c.bot);
                    out.claimKey = Raw(target->GetObjectGuid()); out.claimMs = 4000; out.ccClaim = true;
                    out.reason = "prepare_cyclone=1;healer=" + std::string(target->GetName()) + ";kill_hp=" + Fmt(killHp);
                    return true;
                }
            }
            if (!SafeHealerCast(c, id)) continue;

            SpellCastResult result = SPELL_CAST_OK;
            std::ostringstream why;
            why << "target=" << target->GetName() << ";healer=" << (IsHealer(target) ? 1 : 0) << ";dr=" << f.drLevel
                << ";kill_target=" << Name(killTarget) << ";kill_hp=" << Fmt(killHp) << ";window=" << (window ? 1 : 0)
                << ";stop_heal=" << (castingOnLow ? 1 : 0) << ";setup=" << (f.setupWindow ? 1 : 0) << ";chain=" << (chain ? 1 : 0);
            if (relay == AP::RelayStep::Cast) why << ";relay=cast;held_ms=" << relayHeldMs;
            if (blindFinish) why << ";blind_finish=1";
            if (pending) why << ";rotated_from=" << pendingName;
            if (Ready(ai, s, target, id, &result))
            {
                Decision d;
                FillCast(d, s.name, id, target, c.bot);
                if (s.selfRadius > 0.f) d.target = 0;
                d.claimKey = Raw(target->GetObjectGuid());
                d.claimMs = AP::CC_CLAIM_MS;
                d.ccClaim = true;
                d.reason = why.str();
                out = d;
                return true;
            }
            // 19 Oct 2026 (fifth review): Tree of Life blocks Cyclone (StancesNot) and the druid spent
            // most of every match in it. Leave the form when the Cyclone is otherwise good to go: in
            // range and sight, decision valid, cast safe. Tree is muted for a few seconds after.
            if (result == SPELL_FAILED_NOT_SHAPESHIFT && c.healer && !strcmp(s.name, "cyclone") &&
                c.bot->GetShapeshiftForm() != FORM_NONE && InSpellRange(c.bot, target, id))
            {
                out = Decision(); out.cancelForm = true;
                out.reason = why.str() + ";cyclone_form=1";
                return true;
            }
            // Walk into range / sight of the target when the team can spare us.
            if (s.pet || c.prof.skill < 0.30f || !ai->CanMove() || c.bot->hasUnitState(UNIT_STAT_ROOT)) continue;
            // A failed cooldown/resource/form check is not a reason to chase. Melee
            // keep pressure on the kill target and use off-target CC only in range.
            if (result == SPELL_FAILED_NOT_SHAPESHIFT && c.healer && !strcmp(s.name, "cyclone"))
                result = c.bot->IsWithinLOSInMap(target) ? SPELL_FAILED_OUT_OF_RANGE : SPELL_FAILED_LINE_OF_SIGHT;
            if (result != SPELL_FAILED_OUT_OF_RANGE && result != SPELL_FAILED_LINE_OF_SIGHT) continue;
            // Before: if (IsMeleeClass(c.bot) || HoldingPosition(ai)) continue;
            if ((IsMeleeClass(c.bot) && !blindFinish) || HoldingPosition(ai)) continue;
            if (c.mem->lastCcMove && WorldTimer::getMSTimeDiff(c.mem->lastCcMove, c.now) < 1500) continue;
            if (c.healer && !teamSafe) continue;
            // A healer walked 65 yards across the arena toward Bytzel for a Cyclone (19 Oct
            // 2026). Only close a short gap; farther targets are not worth leaving the team.
            if (c.healer && c.bot->GetDistance(target) > 40.f) continue;
            // A ranged DPS walked 30-43 y toward the enemy healer five times for Fear while its
            // damage stopped. Only short approaches, and never while a free melee is on it.
            if (!c.healer && c.bot->GetDistance(target) > 36.f) continue;
            if (!c.healer && UnderMeleePressure(c)) continue;
            float range = s.selfRadius;
            if (range <= 0.f && (!ai->GetSpellRange(s.name, &range) || range <= 0.f)) range = 5.f;
            if (!AP::CcApproachSpell(c.healer, !strcmp(s.name, "cyclone"), range)) continue;
            float const want = std::max(1.5f, range - AP::CHASE_MARGIN);
            float const dist = c.bot->GetDistance(target);
            bool const sight = c.bot->IsWithinLOSInMap(target);
            if (dist <= want && sight) continue;
            float x = 0.f, y = 0.f, z = 0.f;
            if (!CcApproach(c, target, want, x, y, z)) continue;
            Decision d;
            d.move = true;
            d.holdMs = 1200;
            d.spell = s.name;
            d.target = Raw(target->GetObjectGuid());
            d.x = x; d.y = y; d.z = z;
            d.reason = why.str() + ";chase=1;dist=" + Fmt(dist) + ";range=" + Fmt(range);
            // Before: out = d; return true;
            if (!AP::CcMoveYields(chain, castingOnLow, blindFinish)) { out = d; return true; }
            deferMove(d, target);
        }
    }
    if (pending) { out = pendingMove; return true; }
    return false;
}

// ------------------------------------------------------------------ peels, purges, disarms, stuns & snares
namespace
{
    // 25 Oct 2026 (P8, Ruins 17929283304905103/6, user): a hunter walks in and drops Freezing Trap at the
    // feet of the melee on its low healer (the trap only catches within 2.5 y), earlier when the other
    // team cannot dispel magic (resto druid + rogue: the trap then holds its full duration).
    bool HunterTrapRescue(PlayerbotAI* ai, Ctx& c, ArenaBrain::Decision& out)
    {
        ArenaSpell const trap{"freezing trap", CLASS_HUNTER, U_CC, 0, false};
        uint32 id = 0;
        if (c.bot->getClass() != CLASS_HUNTER || !Known(ai, trap, id) || c.bot->IsNonMeleeSpellCasted(false, false, true)) return false;
        Player* healer = OwnHealer(c);
        Player* protect = healer ? healer : LowestAlly(c.roster);
        if (!protect) return false;
        uint64 const self = Raw(c.bot->GetObjectGuid());
        Player* best = nullptr;
        for (Player* enemy : c.roster.enemies)
        {
            if (!IsMeleeClass(enemy) || enemy->GetVictim() != protect || enemy->GetDistance(protect) > 6.f ||
                !ValidEnemy(c.bot, enemy, c.bg) || ImmuneAll().On(enemy) ||
                ClaimedByOther(c.match->ccClaims, Raw(enemy->GetObjectGuid()), self, c.now)) continue;
            // Our own Scatter Shot is the classic setup: drop the trap under the disoriented target.
            if (ControlRemainingMs(enemy, false) > 500 && !CcByUs(c.bot, c.roster, enemy)) continue;
            if (!AP::HunterTrapRescue(protect->GetHealthPercent(), EnemyCanDispelMagic(c.roster, enemy), c.bot->GetHealthPercent(),
                    c.bot->GetDistance(enemy), DrLevel(enemy, 14309))) continue;
            if (!best || c.bot->GetDistance(enemy) < c.bot->GetDistance(best)) best = enemy;
        }
        if (!best) return false;
        float const dist = c.bot->GetDistance(best);
        std::string const why = "trap_rescue=1;enemy=" + std::string(best->GetName()) + ";save=" + protect->GetName() +
            ";ally_hp=" + Fmt(protect->GetHealthPercent()) + ";dist=" + Fmt(dist) +
            ";enemy_dispel=" + (EnemyCanDispelMagic(c.roster, best) ? "1" : "0");
        if (dist <= AP::TRAP_DROP_YARDS)
        {
            if (!Ready(ai, trap, c.bot, id)) return false;
            out = ArenaBrain::Decision(); FillCast(out, "freezing trap", id, c.bot, c.bot); out.target = 0;
            out.claimKey = Raw(best->GetObjectGuid()); out.claimMs = 4000; out.ccClaim = true;
            out.reason = why;
            return true;
        }
        if (!c.ai->CanMove() || c.bot->hasUnitState(UNIT_STAT_ROOT)) return false;
        // Walk onto the enemy's spot (1 y short of its centre, on our side).
        float const dx = c.bot->GetPositionX() - best->GetPositionX(), dy = c.bot->GetPositionY() - best->GetPositionY();
        float const len = std::max(0.1f, std::sqrt(dx * dx + dy * dy));
        out = ArenaBrain::Decision(); out.move = true; out.holdMs = 600;
        out.x = best->GetPositionX() + dx / len; out.y = best->GetPositionY() + dy / len; out.z = best->GetPositionZ();
        out.reason = why + ";walk=1";
        return true;
    }
}

bool ArenaBrain::FindRescueControl(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!Cfg().peels || !MakeCtx(ai, c)) return false;
    if (HunterTrapRescue(ai, c, out)) return true;
    // Follow-through: Nature's Swiftness was spent to make Cyclone instant. Throw it
    // at the chosen enemy now, even if the ally's health recovered since, instead of
    // letting a generic heal consume the swiftness.
    if (c.mem->nsTarget && SwiftnessReady(c.bot) && WorldTimer::getMSTimeDiff(c.mem->nsPreparedAt, c.now) < 8000)
    {
        Player* enemy = sObjectMgr.GetPlayer(ObjectGuid(c.mem->nsTarget));
        ArenaSpell const cyclone{"cyclone", CLASS_DRUID, U_CC, 0, false}; uint32 id = 0;
        SpellCastResult result = SPELL_CAST_OK;
        if (enemy && ValidEnemy(c.bot, enemy, c.bg) && Known(ai, cyclone, id) && !ImmuneTo(c.bot, enemy, id) &&
            DrLevel(enemy, id) < 2 && ControlRemainingMs(enemy, false) <= 500)
        {
            if (Ready(ai, cyclone, enemy, id, &result))
            {
                out = Decision(); FillCast(out, cyclone.name, id, enemy, c.bot);
                out.claimKey = Raw(enemy->GetObjectGuid()); out.claimMs = AP::CC_CLAIM_MS; out.ccClaim = true;
                out.reason = "ns_cyclone=1;enemy=" + std::string(enemy->GetName());
                return true;
            }
            if (result == SPELL_FAILED_NOT_SHAPESHIFT && c.bot->GetShapeshiftForm() != FORM_NONE)
            {
                out = Decision(); out.cancelForm = true; out.reason = "ns_cyclone_form;enemy=" + std::string(enemy->GetName());
                return true;
            }
        }
    }
    std::vector<Player*> attackers = c.roster.enemies;
    std::sort(attackers.begin(), attackers.end(), [&](Player* a, Player* b)
    {
        Player* av = ThreatenedAlly(c, a); Player* bv = ThreatenedAlly(c, b);
        return (av ? av->GetHealthPercent() : 101.f) < (bv ? bv->GetHealthPercent() : 101.f);
    });
    uint64 const self = Raw(c.bot->GetObjectGuid());
    Unit* const killTarget = TeamKillTarget(c);
    for (Player* enemy : attackers)
    {
        Player* ally = ThreatenedAlly(c, enemy);
        if (!ally || ControlRemainingMs(enemy, false) > 500 ||
            ClaimedByOther(c.match->ccClaims, Raw(enemy->GetObjectGuid()), self, c.now)) continue;
        // Disarm first; then ranged stuns; finally other control. Root alone does
        // not stop a warrior already in contact with the injured teammate.
        for (int pass = 0; pass < 3; ++pass)
            for (ArenaSpell const& s : SPELLS)
            {
                if (!(s.use & (U_CC | U_PEEL)) || (s.use & U_SNARE) || !strcmp(s.name, "sap") ||
                    !strcmp(s.name, "entangling roots")) continue;
                int const order = (s.use & U_DISARM) ? 0 : ((s.use & U_STUN) ? 1 : 2);
                if (order != pass || ((s.use & U_DISARM) && (!IsWeaponUser(enemy) || enemy->HasAuraType(SPELL_AURA_MOD_DISARM)))) continue;
                if (order == 2 && enemy == killTarget &&
                    !AP::BreakableCcOnKillTarget(enemy->GetHealthPercent(), ally->GetHealthPercent())) continue;
                uint32 id = 0;
                if (!Known(ai, s, id) || ImmuneTo(c.bot, enemy, id) || DrLevel(enemy, id) >= 2) continue;
                float range = s.selfRadius;
                if (range <= 0 && (!ai->GetSpellRange(s.name, &range) || range <= 0)) range = 5.f;
                if (c.bot->GetDistance(enemy) > range || !c.bot->IsWithinLOSInMap(enemy)) continue;
                // 19 Oct 2026 (fourth review): ranged teammates snare/peel; a melee leaves its
                // target to charge back only when the ally is very low (MeleePeelAllowed).
                if (!AP::MeleePeelAllowed(IsMeleeClass(c.bot), enemy == c.bot->GetVictim(), c.bot->GetDistance(enemy),
                        ally->GetHealthPercent())) continue;
                bool otherHealer = false;
                if (AP::LimitedCcBlocks(OwnLimitedCcElsewhere(c, s.name, enemy, otherHealer), otherHealer, IsHealer(enemy),
                        ally->GetHealthPercent() <= 30.f)) continue;
                bool const safe = SafeHealerCast(c, id);
                // NS is prepared only for a real rescue whose normal Cyclone
                // cannot finish safely. The next evaluation rechecks the victim.
                if (!safe && !strcmp(s.name, "cyclone"))
                {
                    ArenaSpell ns{"nature's swiftness", CLASS_DRUID, 0, 0, false}; uint32 nsId = 0;
                    SpellCastResult nsResult = SPELL_CAST_OK;
                    if (Ready(ai, ns, c.bot, nsId, &nsResult))
                    {
                        out = Decision(); FillCast(out, ns.name, nsId, c.bot, c.bot);
                        // The claim keeps teammates off this attacker; ExecuteCast records it
                        // as the NS follow-through target (see the head of this finder).
                        out.claimKey = Raw(enemy->GetObjectGuid()); out.claimMs = 4000; out.ccClaim = true;
                        out.reason = "prepare_cyclone=1;attacker=" + std::string(enemy->GetName()) + ";save=" + ally->GetName();
                        return true;
                    }
                    // Before: if (nsResult == SPELL_FAILED_ONLY_SHAPESHIFT)
                    // NS/Cyclone report NOT_SHAPESHIFT inside Tree/Bear; ONLY_SHAPESHIFT
                    // never applies to them, so the branch never fired.
                    if (nsResult == SPELL_FAILED_NOT_SHAPESHIFT && c.bot->GetShapeshiftForm() != FORM_NONE)
                    {
                        out = Decision(); out.cancelForm = true;
                        out.reason = "prepare_ns_cyclone_form;save=" + std::string(ally->GetName()); return true;
                    }
                }
                if (!safe) continue;
                SpellCastResult result = SPELL_CAST_OK;
                if (!Ready(ai, s, enemy, id, &result))
                {
                    // Before: if (result == SPELL_FAILED_ONLY_SHAPESHIFT && c.bot->getClass() == CLASS_DRUID)
                    // ONLY_SHAPESHIFT is Bash/Maim asking a caster-form resto druid for bear/cat.
                    // "Cancel form" was then a no-op at emergency relevance, repeated ~10x/s,
                    // and starved every heal (19 Oct 2026, Juahtida/Liladan).
                    if (result == SPELL_FAILED_NOT_SHAPESHIFT && c.bot->getClass() == CLASS_DRUID &&
                        c.bot->GetShapeshiftForm() != FORM_NONE)
                    {
                        out = Decision(); out.cancelForm = true; out.reason = "rescue_caster_form;save=" + std::string(ally->GetName()); return true;
                    }
                    continue;
                }
                out = Decision(); FillCast(out, s.name, id, s.selfRadius > 0 ? c.bot : enemy, c.bot);
                out.claimKey = Raw(enemy->GetObjectGuid()); out.claimMs = 1500; out.ccClaim = true;
                out.reason = "save=" + std::string(ally->GetName()) + ";ally_hp=" + Fmt(ally->GetHealthPercent()) + ";attacker=" + enemy->GetName();
                return true;
            }
    }
    return false;
}

bool ArenaBrain::FindPeel(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    // 7 Nov 2026: low-skill profiles (skill < 0.25) never peeled, so a warlock stood by while a teammate at
    // ~30% was beaten. Saving a dying ally (<= 40%) is basic play at any rating: Fear/Death Coil stay available.
    if (!Cfg().peels || !MakeCtx(ai, c)) return false;
    if (!c.prof.peelEnabled)
    {
        Player* dying = LowestAlly(c.roster);
        if (!dying || dying->GetHealthPercent() > 40.f) return false;
    }
    uint64 const self = Raw(c.bot->GetObjectGuid());
    bool const selfSquishy = c.healer || !IsMeleeClass(c.bot);
    Unit* killUnit = TeamKillTarget(c);
    Player* killTarget = killUnit && killUnit->IsPlayer() ? static_cast<Player*>(killUnit) : nullptr;
    Player* lowAlly = LowestAlly(c.roster);
    bool const healerBusy = c.healer && lowAlly && lowAlly->GetHealthPercent() < 70.f;

    // A snare on the healer's pursuer takes priority over offensive utility, even
    // when that pursuer is not the kill target. Never chase away to apply it.
    Decision peelApproach;
    std::vector<Player*> pursuers;
    for (Player* enemy : c.roster.enemies) if (PursuedHealer(c, enemy)) pursuers.push_back(enemy);
    std::sort(pursuers.begin(), pursuers.end(), [&](Player* a, Player* b) {
        return a->GetDistance(PursuedHealer(c, a)) < b->GetDistance(PursuedHealer(c, b));
    });
    // 21 Oct 2026 (Blade's Edge /9): the human resto Cycloned or Rooted the warrior coming for it
    // (7-25 y, before contact), then ran and healed while it was held. Peel relevance outranks the
    // kite's Travel Form and routine HoTs, so the control lands before the druid starts running.
    if (c.healer)
        for (Player* enemy : c.roster.enemies)
            if (HealerSelfPeel(ai, c, enemy, out)) return true;
    // 25 Oct 2026 (P9, Nagrand 17929283304905103/7, user): Vernard trained the human rogue and Weezhe for
    // 13 minutes; his resto druid partner cannot dispel magic. A druid keeps Entangling Roots on an enemy
    // melee that nobody on its team can free, near our team and not being hit by our damage (it breaks).
    if (c.healer && c.bot->getClass() == CLASS_DRUID && c.bot->GetPowerType() == POWER_MANA &&
        !c.bot->IsNonMeleeSpellCasted(true))
    {
        ArenaSpell const roots{"entangling roots", CLASS_DRUID, U_PEEL, 0, false};
        uint32 id = 0;
        if (Known(ai, roots, id))
            for (Player* enemy : c.roster.enemies)
            {
                if (!IsMeleeClass(enemy) || !ValidEnemy(c.bot, enemy, c.bg) || ImmuneAll().On(enemy) || ImmuneTo(c.bot, enemy, id) ||
                    DrLevel(enemy, id) >= 2 || ControlRemainingMs(enemy, false) > 500 ||
                    ClaimedByOther(c.match->ccClaims, Raw(enemy->GetObjectGuid()), self, c.now)) continue;
                Player* closest = nullptr;
                for (Player* a : c.roster.allies)
                    if (a->IsAlive() && enemy->GetDistance(a) <= 25.f && (!closest || enemy->GetDistance(a) < enemy->GetDistance(closest))) closest = a;
                // A root does not stop swings already landing: with a hurt ally only on a melee still chasing.
                if (!closest || (healerBusy && enemy->GetDistance(closest) < 5.f)) continue;
                uint32 rootLeft = 0;
                for (auto const& kv : enemy->GetSpellAuraHolderMap())
                    if (kv.second && !kv.second->IsDeleted() && kv.second->GetSpellProto()->Id == id)
                        rootLeft = std::max(rootLeft, uint32(std::max(0, kv.second->GetAuraDuration())));
                bool hit = false;
                for (Player* a : c.roster.allies)
                    if (a != c.bot && a->IsAlive() && a->GetVictim() == enemy && (!IsMeleeClass(a) || a->CanReachWithMeleeAttack(enemy)))
                        hit = true;
                uint8 const cls = enemy->getClass();
                bool const selfFree = cls == CLASS_DRUID || cls == CLASS_PALADIN || cls == CLASS_MAGE;
                if (!AP::RootMeleeWanted(EnemyCanDispelMagic(c.roster, enemy), selfFree, hit, c.bot->GetDistance(enemy), rootLeft,
                        SafeHealerCast(c, id), lowAlly ? lowAlly->GetHealthPercent() : 100.f)) continue;
                if (!Ready(ai, roots, enemy, id)) continue;
                out = Decision(); FillCast(out, "entangling roots", id, enemy, c.bot);
                out.claimKey = Raw(enemy->GetObjectGuid()); out.claimMs = 2000; out.ccClaim = true;
                out.reason = "root_melee=1;enemy=" + std::string(enemy->GetName()) + ";near=" + closest->GetName() +
                    ";dist=" + Fmt(c.bot->GetDistance(enemy)) + ";dispel=0;dr=" + std::to_string(DrLevel(enemy, id));
                return true;
            }
    }
    // 23 Oct 2026 (P8/P9, Blade's Edge /7): the friendly melee nearest the enemy melee in contact with our
    // healer switches onto it, chases it and keeps it (KeepVictimOnSwap); the snares, Disarm and stuns
    // below then see it as their own victim. Thudio left Xewun after 8 s and Malfurionn died 20 s later.
    if (!c.healer && IsMeleeClass(c.bot))
        for (Player* enemy : pursuers)
        {
            Player* healer = PursuedHealer(c, enemy);
            if (!healer || enemy == c.bot->GetVictim() || !ValidEnemy(c.bot, enemy, c.bg) || ImmuneAll().On(enemy) ||
                ImmunePhysical().On(enemy) || ControlRemainingMs(enemy, false) > 500 || CcByUs(c.bot, c.roster, enemy)) continue;
            float const self = c.bot->GetDistance(enemy);
            if (!AP::PeelCommitNeeded(healer->GetHealthPercent(), enemy->GetDistance(healer), self,
                    killTarget ? killTarget->GetHealthPercent() : 100.f)) continue;
            bool otherPeeler = false;
            for (Player* a : c.roster.allies)
                if (a != c.bot && a->IsAlive() && IsMeleeClass(a) && !IsHealer(a) &&
                    (a->GetVictim() == enemy || a->GetDistance(enemy) + 2.f < self)) otherPeeler = true;
            if (otherPeeler || (self > 8.f && !c.bot->IsWithinLOSInMap(enemy))) continue;
            out = Decision(); out.attackUnit = true; out.target = Raw(enemy->GetObjectGuid()); out.spell = "peel commit";
            out.reason = "peel_commit=1;enemy=" + std::string(enemy->GetName()) + ";protect=" + healer->GetName() +
                ";healer_hp=" + Fmt(healer->GetHealthPercent()) + ";dist=" + Fmt(self) + ";from=" + Name(c.bot->GetVictim()) +
                ";kill_target=" + Name(killTarget);
            return true;
        }
    if (!c.healer)
        for (Player* enemy : pursuers)
        {
            Unit* victim = PursuedHealer(c, enemy);
            if (!victim || !victim->IsPlayer() || !c.roster.Ally(victim) || !IsHealer(static_cast<Player*>(victim)) ||
                // Before: !IsMeleeClass(enemy) || enemy->GetDistance(victim) > 18.f ||
                // Snare the melee coming for our healer earlier (30 y): Curse of Exhaustion landed late.
                !IsMeleeClass(enemy) || enemy->GetDistance(victim) > 30.f ||
                enemy->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED) || enemy->hasUnitState(UNIT_STAT_ROOT) ||
                ControlRemainingMs(enemy, false) > 500 || CcByUs(c.bot, c.roster, enemy)) continue;
            for (ArenaSpell const& s : SPELLS)
            {
                if (!(s.use & U_SNARE)) continue;
                if (!strcmp(s.name, "frost shock") && !WantFrostShock(c, enemy)) continue;
                uint32 id = 0;
                if (!Ready(ai, s, enemy, id) || ImmuneTo(c.bot, enemy, id)) continue;
                if (SaveControl(c, id) && !ThreatenedAlly(c, enemy)) continue;
                out = Decision(); FillCast(out, s.name, id, enemy, c.bot);
                if (s.selfRadius > 0.f) out.target = 0;
                out.reason = "peel_snare=1;enemy=" + std::string(enemy->GetName()) + ";protect=" + victim->GetName();
                return true;
            }
            // A short, validated peel step is worthwhile against double melee; do not chase across the arena.
            // Before:
            // if (!peelApproach.move && c.bot->getClass() == CLASS_WARRIOR && (!c.mem->lastPeelMove ||
            //     WorldTimer::getMSTimeDiff(c.mem->lastPeelMove, c.now) >= 1800) && ai->CanMove() &&
            //     !c.bot->hasUnitState(UNIT_STAT_ROOT) && c.bot->IsWithinLOSInMap(enemy) &&
            //     AP::PeelApproachAllowed(c.bot->GetDistance(enemy), c.bot->GetDistance(victim), victim->GetHealthPercent(), pursuers.size() >= 2))
            // 21 Oct 2026 (Blade's Edge /9): also a single melee in contact with our hurt healer (25 y walk).
            bool const healerInContact = enemy->GetVictim() == victim && enemy->GetDistance(victim) <= 8.f;
            if (!peelApproach.move && c.bot->getClass() == CLASS_WARRIOR && (!c.mem->lastPeelMove ||
                WorldTimer::getMSTimeDiff(c.mem->lastPeelMove, c.now) >= 1800) && ai->CanMove() &&
                !c.bot->hasUnitState(UNIT_STAT_ROOT) && c.bot->IsWithinLOSInMap(enemy) &&
                AP::PeelApproachAllowed(c.bot->GetDistance(enemy), c.bot->GetDistance(victim), victim->GetHealthPercent(),
                    pursuers.size() >= 2, healerInContact))
            {
                ArenaSpell const slow{"hamstring", CLASS_WARRIOR, U_SNARE, 0, false}; uint32 id = 0;
                if (Known(ai, slow, id) && c.bot->GetPower(POWER_RAGE) >= 100 && !ImmuneTo(c.bot, enemy, id))
                {
                    float const dx = c.bot->GetPositionX()-enemy->GetPositionX(), dy = c.bot->GetPositionY()-enemy->GetPositionY();
                    float const len = std::max(0.1f, std::sqrt(dx*dx+dy*dy));
                    float const x = enemy->GetPositionX()+dx/len*3.f, y = enemy->GetPositionY()+dy/len*3.f;
                    float const z = c.bot->GetMap()->GetHeight(x,y,enemy->GetPositionZ()+4.f);
                    if (z > INVALID_HEIGHT && std::fabs(z-c.bot->GetPositionZ()) <= 4.f && DpsDestination(c,x,y,z))
                    {
                        PathFinder path(c.bot); path.calculate(x,y,z); float length=0.f;
                        auto const& points=path.getPath();
                        bool safe = !points.empty() && WalkableRoute(c.bot->GetMap(), points);
                        for (size_t i=1; i<points.size(); ++i)
                        {
                            length += (points[i]-points[i-1]).length();
                            if (!DpsDestination(c,points[i].x,points[i].y,points[i].z)) safe=false;
                        }
                        // Before: if (safe && (path.getPathType() & PATHFIND_NORMAL) && length <= 12.f)
                        if (safe && (path.getPathType() & PATHFIND_NORMAL) && length <= AP::PeelApproachPathYards(c.bot->GetDistance(enemy)))
                        {
                            peelApproach.move=true; peelApproach.x=x; peelApproach.y=y; peelApproach.z=z; peelApproach.holdMs=1800;
                            // Before: peelApproach.reason="peel_approach=1;enemy="+std::string(enemy->GetName())+";protect="+victim->GetName();
                            peelApproach.reason="peel_approach=1;enemy="+std::string(enemy->GetName())+";protect="+victim->GetName()+
                                ";dist="+Fmt(c.bot->GetDistance(enemy))+";healer_hp="+Fmt(victim->GetHealthPercent())+
                                ";contact="+(healerInContact ? "1" : "0");
                        }
                    }
                }
            }
            // TBC PvP rogue preparation already uses Crippling off hand. Shiv
            // applies that poison on demand; don't label another poison a snare.
            Item* offhand = c.bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
            uint32 const enchant = offhand ? offhand->GetEnchantmentId(TEMP_ENCHANTMENT_SLOT) : 0;
            ArenaSpell const shiv{"shiv", CLASS_ROGUE, 0, 0, false};
            uint32 id = 0;
            if ((enchant == 22 || enchant == 603) && Ready(ai, shiv, enemy, id) && !ImmuneTo(c.bot, enemy, id))
            {
                out = Decision(); FillCast(out, "shiv", id, enemy, c.bot);
                out.reason = "peel_snare=1;poison=crippling;protect=" + std::string(victim->GetName());
                return true;
            }
        }

    // Try every in-range slow before moving toward a different pursuer.
    if (peelApproach.move) { out=peelApproach; return true; }

    // Freedom on our pursued healer is team support, including from a Retribution partner.
    if (c.bot->getClass() == CLASS_PALADIN)
        for (Player* ally : c.roster.allies)
        {
            if (!IsHealer(ally) || (!ally->hasUnitState(UNIT_STAT_ROOT) && !ally->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED))) continue;
            bool pursued = false;
            for (Player* enemy : c.roster.enemies)
                if (IsMeleeClass(enemy) && enemy->GetVictim() == ally && enemy->GetDistance(ally) <= 25.f) pursued = true;
            static AuraGroup const activeFreedom{"blessing of freedom"};
            if (!pursued || activeFreedom.On(ally)) continue;
            ArenaSpell const freedom{"blessing of freedom", CLASS_PALADIN, 0, 0, false}; uint32 id = 0;
            if (!Ready(ai, freedom, ally, id)) continue;
            out = Decision(); FillCast(out, freedom.name, id, ally, c.bot);
            out.reason = "freedom_healer=1;protect=" + std::string(ally->GetName()); return true;
        }

    // 1. Offensive Purge / Dispel / Spellsteal / Devour Magic / Shield Slam on enemy buffs.
    if (!healerBusy)
    {
        std::vector<Player*> purgeTargets;
        if (killTarget) purgeTargets.push_back(killTarget);
        for (Player* e : c.roster.enemies)
            if (e != killTarget) purgeTargets.push_back(e);

        for (Player* enemy : purgeTargets)
        {
            if (CcByUs(c.bot, c.roster, enemy)) continue;
            std::string buffName;
            bool const priorityBuff = HasDispelableMagicBuff(enemy, true, &buffName);
            bool const secondaryBuff = !priorityBuff && enemy == killTarget &&
                (!c.healer || (!lowAlly || lowAlly->GetHealthPercent() >= 80.f)) &&
                HasDispelableMagicBuff(enemy, false, &buffName);
            if (!priorityBuff && !secondaryBuff) continue;

            uint64 const purgeKey = AP::Mix(Raw(enemy->GetObjectGuid()), 0x5055524745ull);
            if (!priorityBuff && ClaimedByOther(c.match->interruptClaims, purgeKey, self, c.now)) continue;
            // Respect per-bot cooldown on secondary buff purges so DPS/healers keep pressure up.
            if (!priorityBuff)
            {
                auto it = c.match->interruptClaims.find(purgeKey);
                if (it != c.match->interruptClaims.end() && c.now < it->second.until) continue;
            }

            for (ArenaSpell const& s : SPELLS)
            {
                if (!(s.use & U_PURGE)) continue;
                // Spellsteal costs heavy mana: reserve it for priority buffs (BoP, Freedom, Innervate, PW:S, NS, Heroism).
                if (!strcmp(s.name, "spellsteal") && !priorityBuff) continue;
                uint32 id = 0;
                if (!Ready(ai, s, enemy, id) || ImmuneTo(c.bot, enemy, id)) continue;
                if (SaveControl(c, id) && !ThreatenedAlly(c, enemy)) continue;
                Decision d;
                FillCast(d, s.name, id, enemy, c.bot);
                d.claimKey = purgeKey;
                d.claimMs = priorityBuff ? 1200 : 3500;
                d.ccClaim = false;
                d.reason = "purge=1;enemy=" + std::string(enemy->GetName()) + ";buff=" + buffName + ";priority=" + (priorityBuff ? "1" : "0");
                out = d;
                return true;
            }
        }
    }

    // 2. Disarm enemy weapon users (Warrior, Rogue, Hunter, Ret Paladin, Enh Shaman).
    for (Player* enemy : c.roster.enemies)
    {
        if (!IsWeaponUser(enemy) || enemy->HasAuraType(SPELL_AURA_MOD_DISARM)) continue;
        if (ControlRemainingMs(enemy, false) > 500) continue;
        for (ArenaSpell const& s : SPELLS)
        {
            if (!(s.use & U_DISARM)) continue;
            uint32 id = 0;
            if (!Ready(ai, s, enemy, id) || ImmuneTo(c.bot, enemy, id)) continue;
                if (SaveControl(c, id) && !ThreatenedAlly(c, enemy)) continue;
            Decision d;
            FillCast(d, s.name, id, enemy, c.bot);
            d.claimKey = Raw(enemy->GetObjectGuid());
            d.claimMs = 3000;
            d.ccClaim = true;
            d.reason = "disarm=1;enemy=" + std::string(enemy->GetName()) + ";burst=" + (BurstAura().On(enemy) ? "1" : "0");
            out = d;
            return true;
        }
    }

    // 3. Offensive Stuns & Gap-Closers (Intercept, HoJ, Kidney Shot, Cheap Shot, Concussion Blow, Shadowfury, Bash, Maim, Death Coil) on killTarget.
    if (!c.healer && killTarget && !CcByUs(c.bot, c.roster, killTarget) && ControlRemainingMs(killTarget, false) < 500)
    {
        // A healthy target at gap-closer range is not by itself a reason to
        // spend Intercept. Retain stuns for rescue or a concrete finishing window.
        bool const wantStun = killTarget->GetHealthPercent() <= 45.f ||
            (killTarget->GetHealthPercent() <= 60.f && HealersLockedMs(c.roster) >= 1500);
        if (wantStun && !ClaimedByOther(c.match->ccClaims, Raw(killTarget->GetObjectGuid()), self, c.now))
        {
            for (ArenaSpell const& s : SPELLS)
            {
                if (!(s.use & U_STUN)) continue;
                uint32 id = 0;
                if (!Ready(ai, s, killTarget, id) || ImmuneTo(c.bot, killTarget, id)) continue;
                if (SaveControl(c, id)) continue;
                if (DrLevel(killTarget, id) > std::min(1, c.prof.ccMaxDr)) continue;
                Decision d;
                FillCast(d, s.name, id, killTarget, c.bot);
                if (s.selfRadius > 0.f) d.target = 0;
                d.claimKey = Raw(killTarget->GetObjectGuid());
                d.claimMs = 2500;
                d.ccClaim = true;
                d.reason = "stun_kill=1;enemy=" + std::string(killTarget->GetName()) + ";hp=" + Fmt(killTarget->GetHealthPercent());
                out = d;
                return true;
            }
        }
    }

    // 4. Offensive Snares (Hamstring, Piercing Howl, Wing Clip, Concussive Shot, Frost Shock, Curse of Exhaustion, Earthbind Totem) on un-snared killTarget.
    if (!c.healer && killTarget && !CcByUs(c.bot, c.roster, killTarget) &&
        !killTarget->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED) && !killTarget->hasUnitState(UNIT_STAT_ROOT) &&
        !ImmunePhysical().On(killTarget))
    {
        for (ArenaSpell const& s : SPELLS)
        {
            if (!(s.use & U_SNARE)) continue;
            if (!strcmp(s.name, "frost shock") && !WantFrostShock(c, killTarget)) continue;
            uint32 id = 0;
            if (!Ready(ai, s, killTarget, id) || ImmuneTo(c.bot, killTarget, id)) continue;
                if (SaveControl(c, id)) continue;
            Decision d;
            FillCast(d, s.name, id, killTarget, c.bot);
            if (s.selfRadius > 0.f) d.target = 0;
            d.reason = "snare_kill=1;enemy=" + std::string(killTarget->GetName()) + ";hp=" + Fmt(killTarget->GetHealthPercent());
            out = d;
            return true;
        }
    }

    // 5. Defensive Peel against enemies pressuring our healer or a vulnerable teammate.
    for (Player* enemy : c.roster.enemies)
    {
        Unit* victim = enemy->GetVictim();
        if (!victim && enemy->GetSelectionGuid().IsPlayer())
            victim = enemy->GetMap()->GetPlayer(enemy->GetSelectionGuid());
        Player* protectee = victim && victim->IsPlayer() ? static_cast<Player*>(victim) : PursuedHealer(c, enemy);
        if (!protectee || !c.roster.Ally(protectee) || !AP::RescueThreat(IsHealer(enemy))) continue;
        bool const protecteeLow = protectee->GetHealthPercent() <= 65.f;
        if (!(IsHealer(protectee) || (protectee == c.bot && selfSquishy) || protecteeLow)) continue;
        if (IsMeleeClass(enemy) && enemy->GetDistance(protectee) > 10.f) continue;
        if (!IsMeleeClass(enemy) && !protecteeLow) continue;
        if (!AP::MeleePeelAllowed(IsMeleeClass(c.bot), enemy == c.bot->GetVictim(), c.bot->GetDistance(enemy), protectee->GetHealthPercent()))
            continue;
        if (ControlRemainingMs(enemy, false) > 500 || enemy->hasUnitState(UNIT_STAT_ROOT)) continue;
        if (ClaimedByOther(c.match->ccClaims, Raw(enemy->GetObjectGuid()), self, c.now)) continue;
        for (ArenaSpell const& s : SPELLS)
        {
            if (!(s.use & U_PEEL)) continue;
            if (!strcmp(s.name, "frost shock") && !WantFrostShock(c, enemy)) continue;
            if ((s.use & U_SNARE) && enemy->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED)) continue;
            if ((s.use & U_DISARM) && (!IsWeaponUser(enemy) || enemy->HasAuraType(SPELL_AURA_MOD_DISARM))) continue;
            // Avoid breaking our own focus damage on killTarget with breakable fears unless protectee is
            // much lower than it. Before: if (enemy == killTarget && !protecteeLow && (
            if (enemy == killTarget && !AP::BreakableCcOnKillTarget(enemy->GetHealthPercent(), protectee->GetHealthPercent()) && (!strcmp(s.name, "fear") || !strcmp(s.name, "howl of terror") ||
                !strcmp(s.name, "psychic scream") || !strcmp(s.name, "intimidating shout") || !strcmp(s.name, "blind") ||
                !strcmp(s.name, "gouge") || !strcmp(s.name, "scatter shot")))
                continue;
            uint32 id = 0;
            if (!Ready(ai, s, enemy, id) || ImmuneTo(c.bot, enemy, id)) continue;
                if (SaveControl(c, id) && !ThreatenedAlly(c, enemy)) continue;
            if (!(s.use & U_SNARE) && !(s.use & U_DISARM) && DrLevel(enemy, id) > std::min(2, c.prof.ccMaxDr)) continue;
            bool otherHealer = false;
            if (AP::LimitedCcBlocks(OwnLimitedCcElsewhere(c, s.name, enemy, otherHealer), otherHealer, IsHealer(enemy), false)) continue;
            if (!SafeHealerCast(c, id)) continue;
            Decision d;
            FillCast(d, s.name, id, enemy, c.bot);
            if (s.selfRadius > 0.f) d.target = 0;
            d.claimKey = Raw(enemy->GetObjectGuid());
            d.claimMs = 2000;
            d.ccClaim = true;
            d.reason = "enemy=" + std::string(enemy->GetName()) + ";on=" + protectee->GetName() + ";on_hp=" + Fmt(protectee->GetHealthPercent());
            out = d;
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------- safe healer mana pressure
bool ArenaBrain::FindManaPressure(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!MakeCtx(ai, c) || !c.healer || c.bot->getClass() != CLASS_PRIEST || c.bot->IsNonMeleeSpellCasted(true)) return false;
    Player* low = LowestAlly(c.roster);
    ArenaSpell const burn{"mana burn", CLASS_PRIEST, 0, 0, false};
    for (Player* enemy : EnemyHealers(c.roster))
    {
        if (!enemy->GetMaxPower(POWER_MANA) || enemy->GetHealthPercent() < 25.f) continue;
        uint32 id = 0;
        if (!Known(ai, burn, id)) continue;
        float const ownMana = 100.f * c.bot->GetPower(POWER_MANA) / std::max(1u, c.bot->GetMaxPower(POWER_MANA));
        float const enemyMana = 100.f * enemy->GetPower(POWER_MANA) / enemy->GetMaxPower(POWER_MANA);
        if (!AP::ManaPressureSafe(low ? low->GetHealthPercent() : 100.f, ownMana, enemyMana,
            SafeHealerCast(c, id), ControlRemainingMs(enemy, false) > 500 || CcByUs(c.bot, c.roster, enemy))) continue;
        if (!Ready(ai, burn, enemy, id) || ImmuneTo(c.bot, enemy, id)) continue;
        out = Decision(); FillCast(out, "mana burn", id, enemy, c.bot);
        out.reason = "safe_mana_pressure=1;enemy_mana=" + Fmt(enemyMana) + ";team_hp=" + Fmt(low ? low->GetHealthPercent() : 100.f);
        return true;
    }
    return false;
}

// Arena Lifebloom targets any pressured/injured ally, including self. The
// generic party-tank value intentionally cannot supply this arena selection.
bool ArenaBrain::FindDruidHeal(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!MakeCtx(ai, c) || !c.healer || c.bot->getClass() != CLASS_DRUID || c.bot->IsNonMeleeSpellCasted(true)) return false;
    if (HoldManaBurnForm(c)) return false;
    bool const pressure = UnderMeleePressure(c);
    if (pressure && c.bot->HasAura(33891))
    {
        out = Decision(); out.cancelForm = true; out.reason = "tree_under_melee"; return true;
    }
    if (EscapeNeedsMovement(c)) return false;
    Player* critical = LowestAlly(c.roster);
    // 25 Oct 2026 (P3, /6): a cat form taken against Mana Burn stays until the burn is over, then gives
    // way to healing like an escape form. Prowl before the first fight is the opener's (DruidStealthHold).
    bool const catGuard = c.bot->GetShapeshiftForm() == FORM_CAT && !DruidStealthHold(c);
    if (catGuard && (!critical || critical->GetHealthPercent() >= 50.f))
        for (Player* e : c.roster.enemies)
        {
            EnemyCast ec;
            if (ReadCast(c.bot, c.roster, e, ec) && ec.target == c.bot && ManaBurnSpell(ec.spell->m_spellInfo)) return false;
        }
    // 25 Oct 2026 (P3, /6): Viper Sting drains the healer's mana for 8 s (three stings in 50 s); cure it
    // on ourselves at once, Cure Poison first (instant removal), else Abolish Poison.
    if (AP::CureViperSting(ViperStingOn(c.bot), critical ? critical->GetHealthPercent() : 100.f, c.bot->GetPowerType() == POWER_MANA))
        for (char const* cure : {"cure poison", "abolish poison"})
        {
            ArenaSpell const s{cure, CLASS_DRUID, 0, 0, false}; uint32 id = 0;
            if (!Ready(ai, s, c.bot, id)) continue;
            out = Decision(); FillCast(out, cure, id, c.bot, c.bot); out.target = 0; out.reason = "viper_cure=1";
            return true;
        }
    uint32 const bloomId = SpellIdFor(ai, "lifebloom");
    if (critical && critical->GetHealthPercent() < 45.f)
    {
        // Before: any escape form was dropped below 45% even with nothing instant to cast,
        // and the kite re-entered bear right after (form flicker, 19 Oct 2026).
        uint32 const swiftId = SpellIdFor(ai, "swiftmend");
        uint32 critStacks = 0, critRemaining = 0;
        if (bloomId) OwnHot(c.bot, critical, bloomId, critStacks, critRemaining);
        bool const instantAvailable = (swiftId && c.bot->HasSpell(swiftId) && c.bot->IsSpellReady(swiftId)) ||
            critStacks == 0 || critRemaining <= 2200;
        if ((EscapeForm(c.bot) || catGuard) && instantAvailable)
        {
            out = Decision(); out.cancelForm = true; out.reason = "instant_rescue"; return true;
        }
        ArenaSpell const swift{"swiftmend", CLASS_DRUID, 0, 0, false}; uint32 id = 0;
        if (Ready(ai, swift, critical, id))
        {
            out = Decision(); FillCast(out, "swiftmend", id, critical, c.bot); out.reason = "instant_rescue"; return true;
        }
    }
    if (!bloomId || !c.bot->HasSpell(bloomId)) return false;
    Player* best = nullptr;
    float bestScore = -1.f;
    float const manaPct = 100.f * c.bot->GetPower(POWER_MANA) / std::max(1u, c.bot->GetMaxPower(POWER_MANA));
    bool meleeContact = false;
    Player* druidPursuer = nullptr;
    for (Player* e : c.roster.enemies)
    {
        if (IsMeleeClass(e) && TargetedByEnemy(c, e, c.bot) && MeleeStoppedMs(e) < 1500)
        {
            if (c.bot->GetDistance(e) <= 8.f) meleeContact = true;
            if (!druidPursuer || c.bot->GetDistance(e) < c.bot->GetDistance(druidPursuer)) druidPursuer = e;
        }
    }
    float const lowestHp = critical ? critical->GetHealthPercent() : 100.f;
    for (Player* a : c.roster.allies)
    {
        if (c.bot->GetDistance(a) > 38.f || !c.bot->IsWithinLOSInMap(a)) continue;
        uint32 stacks = 0, remaining = 0; OwnHot(c.bot, a, bloomId, stacks, remaining);
        if (AP::DruidContactYield(meleeContact, lowestHp, stacks, remaining)) continue;
        bool const attacked = AttackedByMelee(c, a);
        // Before: if (!AP::RefreshArenaBloom(attacked, a->GetHealthPercent(), stacks, remaining)) continue;
        if (!AP::RefreshArenaBloom(attacked, a->GetHealthPercent(), stacks, remaining, manaPct)) continue;
        float const score = 100.f - a->GetHealthPercent() + (attacked ? 25.f : 0.f) +
            (stacks && remaining <= 2200 ? 30.f : 0.f);
        if (score > bestScore) { best = a; bestScore = score; }
    }
    if (best)
    {
        if (catGuard)
        {
            out = Decision(); out.cancelForm = true; out.reason = "leave_cat_heal;ally=" + std::string(best->GetName()); return true;
        }
        if (EscapeForm(c.bot))
        {
            // Stay in bear/travel for a mere stack top-up on a healthy ally; while in Travel Form kiting a melee,
            // wait until around the pillar out of the pursuer's sight or >= 8 y away before dropping form.
            uint32 stacks = 0, remaining = 0; OwnHot(c.bot, best, bloomId, stacks, remaining);
            float const dx = c.bot->GetPositionX() - c.mem->escapeX, dy = c.bot->GetPositionY() - c.mem->escapeY;
            uint32 const formAge = c.mem->escapeFormSince ? WorldTimer::getMSTimeDiff(c.mem->escapeFormSince, c.now) : 600000u;
            if (!AP::DruidTravelYieldsToBloom(c.bot->GetShapeshiftForm() == FORM_TRAVEL, druidPursuer != nullptr,
                    druidPursuer ? c.bot->GetDistance(druidPursuer) : 999.f,
                    druidPursuer ? c.bot->IsWithinLOSInMap(druidPursuer) : false,
                    formAge, std::sqrt(dx * dx + dy * dy), best->GetHealthPercent(), stacks, remaining))
                return false;
            if (best->GetHealthPercent() >= 80.f && stacks > 0 && !(remaining <= 2200 && best->GetHealthPercent() < 92.f))
                return false;
            out = Decision(); out.cancelForm = true; out.reason = "refresh_lifebloom;ally=" + std::string(best->GetName()); return true;
        }
        ArenaSpell const bloom{"lifebloom", CLASS_DRUID, 0, 0, false}; uint32 id = 0;
        if (Ready(ai, bloom, best, id))
        {
            out = Decision(); FillCast(out, "lifebloom", id, best, c.bot);
            out.reason = "arena_hot=1;hp=" + Fmt(best->GetHealthPercent()) + ";pressured=" + (AttackedByMelee(c, best) ? "1" : "0");
            return true;
        }
    }
    Player* low = LowestAlly(c.roster);
    if (low && low->GetHealthPercent() < 90.f)
    {
        uint32 const id = SpellIdFor(ai, "rejuvenation"); uint32 stacks = 0, remaining = 0;
        OwnHot(c.bot, low, id, stacks, remaining);
        ArenaSpell const rejuv{"rejuvenation", CLASS_DRUID, 0, 0, false}; uint32 readyId = 0;
        if (remaining <= 2000 && catGuard)
        {
            out = Decision(); out.cancelForm = true; out.reason = "leave_cat_heal;ally=" + std::string(low->GetName()); return true;
        }
        if (remaining <= 2000 && Ready(ai, rejuv, low, readyId))
        {
            out = Decision(); FillCast(out, "rejuvenation", readyId, low, c.bot); out.reason = "arena_hot=1"; return true;
        }
    }
    // 23 Oct 2026 (user, Blade's Edge /8): our pets get a Rejuvenation when no player is in danger.
    bool playerAttacked = false;
    for (Player* a : c.roster.allies) if (AttackedByMelee(c, a)) playerAttacked = true;
    for (Player* a : c.roster.allies)
    {
        Pet* pet = ActivePet(a);
        if (!pet || !AP::PetHealAllowed(lowestHp, playerAttacked, pet->GetHealthPercent()) ||
            c.bot->GetDistance(pet) > 38.f || !c.bot->IsWithinLOSInMap(pet)) continue;
        uint32 const id = SpellIdFor(ai, "rejuvenation"); uint32 stacks = 0, remaining = 0;
        if (!id) break;
        OwnHot(c.bot, pet, id, stacks, remaining);
        if (remaining > 2000) continue;
        ArenaSpell const rejuv{"rejuvenation", CLASS_DRUID, 0, 0, false}; uint32 readyId = 0;
        if (EscapeForm(c.bot) || !Ready(ai, rejuv, pet, readyId)) continue;
        out = Decision(); FillCast(out, "rejuvenation", readyId, pet, c.bot);
        out.reason = "pet_hot=1;owner=" + std::string(a->GetName()) + ";pet_hp=" + Fmt(pet->GetHealthPercent()) + ";lowest_hp=" + Fmt(lowestHp);
        return true;
    }
    return false;
}

bool ArenaBrain::FindRogueOpener(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!MakeCtx(ai, c) || c.bot->getClass() != CLASS_ROGUE) return false;
    if (RogueRecovery(c)) return false;
    // 19 Oct 2026 (third review). Out of combat in the arena: Crippling Poison on the off-hand
    // (the PvP poison strategy needs the item and a 3 s cast and often never landed), then
    // Stealth at once - the rogue of match /10 only stealthed six seconds after the gates.
    if (!c.bot->IsInCombat())
    {
        Item* offhand = c.bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
        uint32 const enchant = offhand ? offhand->GetEnchantmentId(TEMP_ENCHANTMENT_SLOT) : 0;
        if (offhand && offhand->GetProto()->Class == ITEM_CLASS_WEAPON && enchant != 22 && enchant != 603)
        {
            out = Decision(); out.applyOffhandPoison = true; out.spell = "crippling poison";
            out.reason = "crippling_offhand=1;previous_enchant=" + std::to_string(enchant); return true;
        }
        ArenaSpell const stealth{"stealth", CLASS_ROGUE, 0, 0, false}; uint32 stealthId = 0;
        if (!c.bot->HasStealthAura() && Ready(ai, stealth, c.bot, stealthId))
        {
            out = Decision(); FillCast(out, "stealth", stealthId, c.bot, c.bot); out.reason = "arena_stealth=1"; return true;
        }
    }
    if (!c.bot->HasStealthAura()) { c.mem->stealthSince = 0; c.mem->openerEngagedSince = 0; return false; }
    if (!c.mem->stealthSince) c.mem->stealthSince = c.now;
    uint32 const age = WorldTimer::getMSTimeDiff(c.mem->stealthSince, c.now);
    if (c.bot->GetHealthPercent() < 35.f && age < 5000) return false; // brief defensive Vanish escape
    bool engaged = c.bot->IsInCombat();
    for (Player* ally : c.roster.allies) engaged = engaged || ally->IsInCombat();
    if (engaged && !c.mem->openerEngagedSince) c.mem->openerEngagedSince = c.now;
    if (!engaged) c.mem->openerEngagedSince = 0;
    // Sap first while the opposing healer is still out of combat. A bounded
    // approach keeps a pillar chase from trapping the rogue indefinitely.
    // Before (19 Oct 2026 morning): healer only, within 35 y and in sight, first 12 s of stealth.
    // Match /10: the healer stayed out of combat ~70 y away behind the start; the rogue never tried.
    // Now: the healer anywhere within 80 y for 18 s (no sight needed to approach), then any other
    // out-of-combat enemy that is not the kill target within 30 y.
    if (c.bot->GetHealthPercent() >= 55.f)
    {
        bool const setup = SapSetupPending(c);
        Unit* kill = TeamKillTarget(c);
        std::vector<Player*> candidates = EnemyHealers(c.roster);
        size_t const healerCount = candidates.size();
        for (Player* e : c.roster.enemies)
            if (!IsHealer(e) && e != kill) candidates.push_back(e);
        // If a beast-form healer cannot be sapped, control the humanoid DPS even when it was the initial kill target.
        if (setup && kill && kill->IsPlayer() && !IsHealer(static_cast<Player*>(kill)))
            candidates.push_back(static_cast<Player*>(kill));
        // 20 Oct 2026: nearest non-healer first, so a blocked healer walk falls back to the closest enemy.
        std::sort(candidates.begin() + healerCount, candidates.end(),
            [&](Player* a, Player* b) { return c.bot->GetDistance(a) < c.bot->GetDistance(b); });
        // 20 Oct 2026 (match /10): the straight walk to the healer passed two enemy DPS (spotted at 20 y).
        // Before: no check; the rogue was attacked on the way and never reached Sap range.
        auto routeBlocked = [&](Player* target)
        {
            float const ax = c.bot->GetPositionX(), ay = c.bot->GetPositionY();
            float const bx = target->GetPositionX() - ax, by = target->GetPositionY() - ay;
            float const len2 = std::max(0.01f, bx * bx + by * by);
            for (Player* e : c.roster.enemies)
            {
                if (e == target || IsHealer(e) || !e->IsAlive()) continue;
                float const t = std::max(0.f, std::min(1.f, ((e->GetPositionX() - ax) * bx + (e->GetPositionY() - ay) * by) / len2));
                float const dx = e->GetPositionX() - (ax + bx * t), dy = e->GetPositionY() - (ay + by * t);
                if (dx * dx + dy * dy < 25.f * 25.f) return true;
            }
            return false;
        };
        for (Player* healer : candidates)
        {
            // Before: AP::SapApproachRange(IsHealer(healer), age)
            float const reach = setup ? 120.f : AP::SapApproachRange(IsHealer(healer), age);
            ArenaSpell sap{"sap", CLASS_ROGUE, U_CC, 0, false}; uint32 id = 0;
            if (reach <= 0.f || healer->IsInCombat() || healer->GetCreatureType() != CREATURE_TYPE_HUMANOID ||
                healer->HasStealthAura() || healer->HasInvisibilityAura() || ControlRemainingMs(healer, false) > 500 ||
                CcByUs(c.bot, c.roster, healer) || !Known(ai, sap, id) || DrLevel(healer, id) >= 2 ||
                ImmuneTo(c.bot, healer, id) || c.bot->GetDistance(healer) > reach ||
                ClaimedByOther(c.match->ccClaims, Raw(healer->GetObjectGuid()), Raw(c.bot->GetObjectGuid()), c.now)) continue;
            SpellCastResult result = SPELL_CAST_OK;
            if (Ready(ai, sap, healer, id, &result))
            {
                out = Decision(); FillCast(out, sap.name, id, healer, c.bot);
                out.claimKey = Raw(healer->GetObjectGuid()); out.claimMs = AP::CC_CLAIM_MS; out.ccClaim = true;
                out.reason = IsHealer(healer) ? "sap_healer=1" : "sap_target=1"; return true;
            }
            // Before: if (result != SPELL_FAILED_OUT_OF_RANGE || ...) continue;
            if ((result != SPELL_FAILED_OUT_OF_RANGE && result != SPELL_FAILED_LINE_OF_SIGHT) ||
                !ai->CanMove() || c.bot->hasUnitState(UNIT_STAT_ROOT)) continue;
            if (IsHealer(healer) && routeBlocked(healer)) continue;
            float dx = c.bot->GetPositionX() - healer->GetPositionX(), dy = c.bot->GetPositionY() - healer->GetPositionY();
            float len = std::max(0.1f, std::sqrt(dx * dx + dy * dy));
            out = Decision(); out.move = true; out.target = Raw(healer->GetObjectGuid());
            out.x = healer->GetPositionX() + dx / len * 3.f; out.y = healer->GetPositionY() + dy / len * 3.f;
            out.z = healer->GetPositionZ();
            out.reason = "sap_approach=1;healer=" + std::string(healer->GetName()) + ";is_healer=" + (IsHealer(healer) ? "1" : "0") +
                ";dist=" + Fmt(c.bot->GetDistance(healer));
            return true;
        }
    }
    Unit* target = TeamKillTarget(c);
    if (!target || !target->IsAlive() || !target->IsPlayer() || !ValidEnemy(c.bot, static_cast<Player*>(target), c.bg) ||
        CcByUs(c.bot, c.roster, target) || ImmuneAll().On(target)) return false;
    uint32 cheapId = 0;
    ArenaSpell const cheap{"cheap shot", CLASS_ROGUE, 0, 0, false};
    bool const cheapUsable = Known(ai, cheap, cheapId) && DrLevel(target, cheapId) <= 1 && ControlRemainingMs(target, false) <= 500;
    bool const behind = !target->HasInArc(c.bot);
    bool const canReposition = ai->CanMove() && !c.bot->hasUnitState(UNIT_STAT_ROOT);
    for (char const* name : {"cheap shot", "ambush", "garrote", "sinister strike"})
    {
        ArenaSpell const s{name, CLASS_ROGUE, 0, 0, false}; uint32 id = 0;
        // Sinister Strike wastes the opener while the rogue can still step behind for Ambush/Garrote.
        if (!strcmp(name, "sinister strike") && !cheapUsable && !behind && canReposition) continue;
        if (!Ready(ai, s, target, id) || ImmuneTo(c.bot, target, id)) continue;
        if (!strcmp(name, "cheap shot") && (DrLevel(target, id) > 1 || ControlRemainingMs(target, false) > 500)) continue;
        out = Decision(); FillCast(out, name, id, target, c.bot); out.reason = "stealth_opener=1"; return true;
    }
    if (AP::ReleaseStalledOpener(c.mem->openerEngagedSince ? WorldTimer::getMSTimeDiff(c.mem->openerEngagedSince, c.now) : 0,
        c.bot->GetDistance(target), c.bot->IsWithinLOSInMap(target), engaged))
    {
        out = Decision(); out.cancelStealth = true; out.target = Raw(target->GetObjectGuid()); out.reason = "opener_timeout"; return true;
    }
    // Before:
    // if (!ai->CanMove() || c.bot->hasUnitState(UNIT_STAT_ROOT) || c.bot->CanReachWithMeleeAttack(target)) return false;
    // float const dx = ..., dy = ...;  (approach point on the near side of the target)
    // Ambush/Garrote need the target's back. When Cheap Shot is not an option (stun DR,
    // already controlled, cooldown) the approach ends behind the target instead.
    if (!canReposition || (c.bot->CanReachWithMeleeAttack(target) && (cheapUsable || behind))) return false;
    out = Decision(); out.move = true; out.z = target->GetPositionZ();
    if (cheapUsable)
    {
        float const dx = c.bot->GetPositionX() - target->GetPositionX(), dy = c.bot->GetPositionY() - target->GetPositionY();
        float const len = std::max(0.1f, std::sqrt(dx * dx + dy * dy));
        out.x = target->GetPositionX() + dx / len * 1.5f;
        out.y = target->GetPositionY() + dy / len * 1.5f;
    }
    else
    {
        float const o = target->GetOrientation();
        out.x = target->GetPositionX() - std::cos(o) * 1.5f;
        out.y = target->GetPositionY() - std::sin(o) * 1.5f;
    }
    out.target = Raw(target->GetObjectGuid());
    out.reason = "stealth_approach=1;target=" + std::string(target->GetName()) + ";behind=" + (cheapUsable ? "0" : "1"); return true;
}

// ------------------------------------------------- ranged / melee pressure
// 19 Oct 2026 (second review): a Demonology warlock dealt 3.7k damage in 164 s. Its
// rotation needs a valid current target, and Fearing every enemy (kill target included)
// kept clearing it. This decision picks its own target (kill target, else the nearest
// valid enemy not under our breakable CC) and keeps DoTs/curse up, using only instants
// while moving or under melee threat, and hard casts when they can finish.
namespace
{
    Player* PressureTarget(Ctx& c, float range)
    {
        Unit* kill = TeamKillTarget(c);
        auto usable = [&](Player* e)
        {
            return e && ValidEnemy(c.bot, e, c.bg) && !ImmuneAll().On(e) && !CcByUs(c.bot, c.roster, e) &&
                c.bot->GetDistance(e) <= range && c.bot->IsWithinLOSInMap(e);
        };
        if (kill && kill->IsPlayer() && usable(static_cast<Player*>(kill))) return static_cast<Player*>(kill);
        Player* best = nullptr;
        for (Player* e : c.roster.enemies)
            if (usable(e) && (!best || c.bot->GetDistance(e) < c.bot->GetDistance(best))) best = e;
        return best;
    }
    // Earliest arrival of an uncontrolled enemy melee (ms); 60 s when none can reach us.
    float EarliestMeleeArrival(Ctx const& c)
    {
        float best = 60000.f;
        for (Player* e : c.roster.enemies)
            if (IsMeleeClass(e))
                best = std::min(best, AP::MeleeArrivalMs(c.bot->GetDistance(e), e->GetSpeed(MOVE_RUN),
                    MeleeStoppedMs(e), GapReady(e, c.bot, true)));
        return best;
    }

    bool CachedMoveFresh(BotMemory::CachedMove const& m, uint32 now)
    {
        return m.found && WorldTimer::getMSTimeDiff(m.at, now) < 800;
    }
    void StoreMove(BotMemory::CachedMove& m, ArenaBrain::Decision const& d, uint32 now) { m.d = d; m.at = now; m.found = true; }

    // 9 Nov 2026 (P18, Blade's Edge 17942561643281854/17, /18, /19): the user's warlock ran up the ramp in the
    // first 5 s and held the bridge (z 11-12.5 over a floor at z 1-3) for 26-43% of each match; enemy melee
    // stood under him 4.5-9 y away in 2D without reaching him and enemies below rarely had sight. Bot casters
    // spent 1.5% of all recorded Blade's Edge samples up there, because every spot finder discards candidates
    // more than 4 y above or below the bot. Raised ground is found from real collision (a second walkable
    // surface 5-15 y above the floor the bot is on) and the navmesh route to it (P14: no coordinates in code).
    bool FindHighGround(Ctx& c, PlayerbotAI* ai, ArenaBrain::Decision& out)
    {
        if (!Cfg().highGround) return false;
        Player* bot = c.bot;
        Map* map = bot->GetMap();
        if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT) || ArenaBrain::HoldingPosition(ai) || RelayPendingTarget(c)) return false;
        if (CachedMoveFresh(c.mem->perchMove, c.now)) { out = c.mem->perchMove.d; return true; }
        float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
        int freeMelee = 0;
        float nearestMelee = 999.f, botEnemy2d = 999.f;
        Player* meleeNear = nullptr;
        for (Player* e : c.roster.enemies)
        {
            if (!e->IsAlive()) continue;
            botEnemy2d = std::min(botEnemy2d, e->GetDistance2d(bx, by));
            if (!FreeMelee(e)) continue;
            ++freeMelee;
            // A melee we already stand 5 y above is a ramp away: it does not count as near.
            if (AP::AboveReach(bz, e->GetPositionZ())) continue;
            if (bot->GetDistance(e) < nearestMelee) { nearestMelee = bot->GetDistance(e); meleeNear = e; }
        }
        // Complete, walkable navmesh route that really ends on the raised surface and passes no free melee
        // within 12 y (a sample already 5 y above a melee is out of its reach).
        auto routeTo = [&](Unit* from, float x, float y, float z, float& length, bool clearance) -> bool
        {
            PathFinder path(from); path.calculate(x, y, z);
            auto const& points = path.getPath();
            bool const complete = (path.getPathType() & PATHFIND_NORMAL) &&
                !(path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT));
            if (!complete || points.empty() || (points.back() - G3D::Vector3(x, y, z)).length() > 2.f) return false;
            length = RouteYards(points);
            if (!clearance) return true;
            if (!WalkableRoute(map, points)) return false;
            for (size_t i = 1; i < points.size(); ++i)
            {
                int const steps = std::max(1, int(std::ceil((points[i] - points[i - 1]).length() / 2.f)));
                for (int step = 1; step <= steps; ++step)
                {
                    auto const p = points[i - 1] + (points[i] - points[i - 1]) * (float(step) / float(steps));
                    for (Player* e : c.roster.enemies)
                        if (FreeMelee(e) && !AP::AboveReach(p.z, e->GetPositionZ()) && e->GetDistance(p.x, p.y, p.z) < 12.f) return false;
                }
            }
            return true;
        };
        auto climbDecision = [&](float x, float y, float z, float route, std::string const& why)
        {
            uint32 const travel = uint32(route * 1000.f / std::max(0.1f, bot->GetSpeed(MOVE_RUN)));
            out = ArenaBrain::Decision(); out.move = true; out.x = x; out.y = y; out.z = z;
            out.holdMs = std::min(2500u, travel + 300u);
            out.reason = why;
            c.mem->perchX = x; c.mem->perchY = y; c.mem->perchZ = z;
            StoreMove(c.mem->perchMove, out, c.now);
        };
        // A climb in progress continues (one path check) until it arrives or stops being safe.
        // Checked before Perched(): halfway up a ramp the bot is already 5 y above the floor, but not yet where
        // the melee needs the whole ramp.
        if (c.mem->perchGoalUntil && c.now < c.mem->perchGoalUntil)
        {
            float route = 0.f;
            bool const safe = nearestMelee > 12.f && bot->GetHealthPercent() >= 60.f &&
                routeTo(bot, c.mem->perchX, c.mem->perchY, c.mem->perchZ, route, true);
            if (safe && route > 2.f)
            {
                climbDecision(c.mem->perchX, c.mem->perchY, c.mem->perchZ, route,
                    "high_ground=1;continue=1;route_yards=" + Fmt(route) + ";melee_yards=" + Fmt(nearestMelee) + ";role=dps");
                return true;
            }
            if (safe) c.mem->perchArrivedAt = c.now; // arrived
            c.mem->perchGoalUntil = 0;
        }
        else if (c.mem->perchGoalUntil) c.mem->perchGoalUntil = 0; // timed out
        if (Perched(c)) return false;
        uint32 const since = c.mem->lastPerchEval ? WorldTimer::getMSTimeDiff(c.mem->lastPerchEval, c.now) : 600000u;
        if (!AP::HighGroundWanted(true, bot->GetHealthPercent(), false, freeMelee, nearestMelee, since)) return false;
        c.mem->lastPerchEval = c.now; // throttles the raycasts; a found move is cached above
        Player* healer = OwnHealer(c);
        struct High { float x, y, z, low, score, enemy2d; };
        std::vector<High> highs;
        int surfaces = 0, missEdge = 0, missUse = 0, missRoute = 0, missClimb = 0, missWorth = 0;
        for (AP::Point p : AP::RingCandidates({bx, by}, {10.f, 16.f, 22.f, 28.f, 34.f, 40.f, 46.f}, 16))
        {
            float const low = map->GetHeight(p.x, p.y, bz + 4.f);
            float const top = map->GetHeight(p.x, p.y, bz + AP::HIGH_GROUND_MAX_RISE + 1.f);
            if (low <= INVALID_HEIGHT || top <= INVALID_HEIGHT || std::fabs(low - bz) > 4.f || !AP::HighGroundSurface(top - low)) continue;
            ++surfaces;
            // Standable with a margin: open at waist height and the surface continues 2 y every way.
            bool interior = OpenFloor(map, p.x, p.y, top);
            for (int i = 0; interior && i < 4; ++i)
            {
                float const a = float(i) * M_PI_F / 2.f;
                float const h = map->GetHeight(p.x + std::cos(a) * 2.f, p.y + std::sin(a) * 2.f, top + 2.f);
                if (h <= INVALID_HEIGHT || std::fabs(h - top) > 1.5f) interior = false;
            }
            if (!interior) { ++missEdge; continue; }
            bool above = true;
            float enemy2d = 999.f;
            for (Player* e : c.roster.enemies)
            {
                if (!e->IsAlive()) continue;
                enemy2d = std::min(enemy2d, e->GetDistance2d(p.x, p.y));
                if (IsMeleeClass(e) && !AP::AboveReach(top, e->GetPositionZ())) above = false;
            }
            float const healerYards = healer ? healer->GetDistance(p.x, p.y, top) : 0.f;
            if (!above || !AP::HighGroundUseful(enemy2d, botEnemy2d, healer != nullptr, healerYards)) { ++missUse; continue; }
            highs.push_back({p.x, p.y, top, low, AP::HighGroundSpotScore(enemy2d, bot->GetDistance(p.x, p.y, top), healerYards), enemy2d});
        }
        std::sort(highs.begin(), highs.end(), [](High const& a, High const& b) { return a.score > b.score; });
        int tried = 0;
        for (High const& h : highs)
        {
            if (++tried > 6) break;
            float route = 0.f, climb = 0.f, meleeRoute = 999.f;
            if (!routeTo(bot, h.x, h.y, h.z, route, true)) { ++missRoute; continue; }
            // The way up from the floor right under the spot: a ramp away, or just a step?
            {
                PathFinder under(bot);
                under.calculate(G3D::Vector3(h.x, h.y, h.low), G3D::Vector3(h.x, h.y, h.z));
                auto const& points = under.getPath();
                bool const complete = (under.getPathType() & PATHFIND_NORMAL) &&
                    !(under.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT));
                if (!complete || points.empty() || (points.back() - G3D::Vector3(h.x, h.y, h.z)).length() > 2.f) { ++missClimb; continue; }
                climb = RouteYards(points);
            }
            if (meleeNear && !routeTo(meleeNear, h.x, h.y, h.z, meleeRoute, false)) meleeRoute = 999.f;
            if (!AP::HighGroundRouteAllowed(route, climb, meleeRoute)) { ++missWorth; continue; }
            uint32 const travel = uint32(route * 1000.f / std::max(0.1f, bot->GetSpeed(MOVE_RUN)));
            c.mem->perchGoalUntil = c.now + travel + 3000;
            climbDecision(h.x, h.y, h.z, route, "high_ground=1;rise=" + Fmt(h.z - h.low) + ";route_yards=" + Fmt(route) +
                ";climb_yards=" + Fmt(climb) + ";melee=" + Name(meleeNear) + ";melee_route=" + Fmt(meleeRoute) +
                ";enemy_2d=" + Fmt(h.enemy2d) + ";score=" + Fmt(h.score) + ";role=dps");
            return true;
        }
        // Lessons L13: say why raised ground that exists was not taken, at most every 10 s.
        if (surfaces > 0 && (!c.mem->lastPerchMiss || WorldTimer::getMSTimeDiff(c.mem->lastPerchMiss, c.now) >= 10000))
        {
            c.mem->lastPerchMiss = c.now;
            ArenaBrain::Log(ai, "high_ground_miss", "surfaces=" + std::to_string(surfaces) + ";spots=" + std::to_string(highs.size()) +
                ";miss_edge=" + std::to_string(missEdge) + ";miss_use=" + std::to_string(missUse) + ";miss_route=" + std::to_string(missRoute) +
                ";miss_climb=" + std::to_string(missClimb) + ";miss_worth=" + std::to_string(missWorth) + ";melee_yards=" + Fmt(nearestMelee));
        }
        return false;
    }

    // Spell whose range bounds a ranged DPS's firing lane.
    float RangedLaneYards(PlayerbotAI* ai, Player* bot)
    {
        char const* name = nullptr;
        switch (bot->getClass())
        {
            case CLASS_MAGE: name = "frostbolt"; break;
            case CLASS_WARLOCK: name = "corruption"; break;
            case CLASS_PRIEST: name = "shadow word: pain"; break;
            case CLASS_HUNTER: name = "arcane shot"; break;
            case CLASS_DRUID: name = "moonfire"; break;
            case CLASS_SHAMAN: name = "lightning bolt"; break;
            default: break;
        }
        float range = 0.f;
        if (!name || !ai->GetSpellRange(name, &range) || range <= 0.f) range = 30.f;
        return std::min(range, 36.f);
    }

    // 9 Nov 2026 (P17 flow, session 17942561643281854): after giving ground the user's warlock stepped back to
    // a spot beside the pillar with sight of his target and cast from there (/8 t=82-94 after hiding t=72-81).
    // A bot caster with no firing lane fell through to the generic "reach spell", which walks at the target:
    // into the middle. The peek picks, from real sight lines, a spot on the bot's own level that sees the
    // target within range, beside cover, away from and unseen by the free enemy melee.
    bool FindPeek(Ctx& c, PlayerbotAI* ai, ArenaBrain::Decision& out)
    {
        if (!Cfg().pillarDance) return false;
        Player* bot = c.bot;
        Map* map = bot->GetMap();
        if (IsMeleeClass(bot) || ArenaBrain::HoldingPosition(ai)) return false;
        if (CachedMoveFresh(c.mem->peekMove, c.now)) { out = c.mem->peekMove.d; return true; }
        if (c.mem->lastPeek && WorldTimer::getMSTimeDiff(c.mem->lastPeek, c.now) < 1500) return false;
        if (c.mem->lastPeekEval && WorldTimer::getMSTimeDiff(c.mem->lastPeekEval, c.now) < 1000) return false;
        auto usable = [&](Player* e)
        {
            return e && ValidEnemy(bot, e, c.bg) && !ImmuneAll().On(e) && !CcByUs(bot, c.roster, e);
        };
        Unit* kill = TeamKillTarget(c);
        Player* target = kill && kill->IsPlayer() && usable(static_cast<Player*>(kill)) ? static_cast<Player*>(kill) : nullptr;
        if (!target)
            for (Player* e : c.roster.enemies)
                if (usable(e) && (!target || bot->GetDistance(e) < bot->GetDistance(target))) target = e;
        if (!target) return false;
        float const range = RangedLaneYards(ai, bot), want = range - 2.f;
        // A hunter's dead zone: never peek to within 10 y of the target.
        float const minRange = bot->getClass() == CLASS_HUNTER ? 10.f : 0.f;
        bool const lane = bot->GetDistance(target) <= want && bot->GetDistance(target) >= minRange && bot->IsWithinLOSInMap(target);
        bool const canMove = ai->CanMove() && !bot->hasUnitState(UNIT_STAT_ROOT);
        if (lane) c.mem->lastLaneAt = c.now;
        if (!AP::PeekWanted(true, lane, bot->GetHealthPercent(), canMove, EarliestMeleeArrival(c), bot->GetDistance(target))) return false;
        c.mem->lastPeekEval = c.now;
        float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
        Player* melee = nullptr;
        for (Player* e : c.roster.enemies)
            if (FreeMelee(e) && (!melee || bot->GetDistance(e) < bot->GetDistance(melee))) melee = e;
        std::vector<AP::Point> candidates = AP::RingCandidates({bx, by}, {4.f, 8.f, 12.f, 16.f}, 16);
        PillarOrbitPoints(map, bx, by, bz, candidates);
        if (bot->GetDistance(target) > want)
        {
            auto ring = AP::RingCandidates({target->GetPositionX(), target->GetPositionY()}, {std::max(12.f, want - 2.f)}, 16);
            candidates.insert(candidates.end(), ring.begin(), ring.end());
        }
        struct Peek { float x, y, z, score, length; bool cover, hidden; };
        std::vector<Peek> peeks;
        for (AP::Point p : candidates)
        {
            float const z = map->GetHeight(p.x, p.y, bz + 4.f);
            if (z <= INVALID_HEIGHT || std::fabs(z - bz) > 4.f) continue; // stay on this level (a perched caster stays up)
            float const length = bot->GetDistance(p.x, p.y, z), targetYards = target->GetDistance(p.x, p.y, z);
            if (length > 30.f || targetYards > want || targetYards < minRange) continue;
            if (!map->IsInLineOfSight(p.x, p.y, z + 2.f, target->GetPositionX(), target->GetPositionY(), target->GetPositionZ() + 2.f, false)) continue;
            if (!CasterDestination(c, p.x, p.y, z)) continue;
            float meleeYards = 999.f;
            for (Player* e : c.roster.enemies)
                if (FreeMelee(e) && !AP::AboveReach(z, e->GetPositionZ())) meleeYards = std::min(meleeYards, e->GetDistance(p.x, p.y, z));
            if (meleeYards < 12.f) continue;
            bool const hidden = melee && !map->IsInLineOfSight(melee->GetPositionX(), melee->GetPositionY(), melee->GetPositionZ() + 2.f,
                p.x, p.y, z + 2.f, false);
            bool const cover = NearArenaCover(c, p.x, p.y, z);
            peeks.push_back({p.x, p.y, z, AP::PeekSpotScore(cover, hidden, meleeYards, SeenByEnemies(c, p.x, p.y, z, target), length, targetYards),
                length, cover, hidden});
        }
        std::sort(peeks.begin(), peeks.end(), [](Peek const& a, Peek const& b) { return a.score > b.score; });
        int tried = 0;
        for (Peek const& s : peeks)
        {
            if (++tried > 4) break;
            PathFinder path(bot); path.calculate(s.x, s.y, s.z);
            if (!(path.getPathType() & PATHFIND_NORMAL) || !WalkableRoute(map, path.getPath())) continue;
            auto const& points = path.getPath();
            float const length = RouteYards(points);
            bool safe = length <= s.length * 1.8f + 2.f;
            for (size_t i = 1; safe && i < points.size(); ++i)
                for (Player* e : c.roster.enemies)
                    if (FreeMelee(e) && !AP::AboveReach(points[i].z, e->GetPositionZ()) &&
                        e->GetDistance(points[i].x, points[i].y, points[i].z) < 10.f) { safe = false; break; }
            if (!safe) continue;
            uint32 const travel = uint32(length * 1000.f / std::max(0.1f, bot->GetSpeed(MOVE_RUN)));
            out = ArenaBrain::Decision(); out.move = true; out.x = s.x; out.y = s.y; out.z = s.z;
            out.target = Raw(target->GetObjectGuid()); out.spell = "peek";
            out.holdMs = std::min(3000u, travel + 200u);
            out.reason = "peek=1;target=" + std::string(target->GetName()) + ";cover=" + (s.cover ? "1" : "0") +
                ";hidden_from_melee=" + (s.hidden ? "1" : "0") + ";melee=" + Name(melee) + ";score=" + Fmt(s.score) +
                ";path_yards=" + Fmt(length) + ";spots=" + std::to_string(peeks.size());
            StoreMove(c.mem->peekMove, out, c.now);
            return true;
        }
        return false;
    }
}

bool ArenaBrain::FindRangedPressure(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!MakeCtx(ai, c) || c.healer || c.bot->IsNonMeleeSpellCasted(true, false, true)) return false;
    if (NeedsHealingLane(c)) return false;
    // 9 Nov 2026 (P17 flow): no firing lane -> step to a peek spot before the generic "reach spell" (30)
    // walks at the target. A mage finishing the last healer keeps its long damage_sight chase below.
    // A warlock first puts its instants on whatever it can see (below), then peeks before hard-casting.
    {
        Unit* kill = TeamKillTarget(c);
        bool const finish = c.bot->getClass() == CLASS_MAGE && c.roster.enemies.size() == 1 && kill && kill->IsPlayer() &&
            IsHealer(static_cast<Player*>(kill));
        if (!finish && c.bot->getClass() != CLASS_WARLOCK && FindPeek(c, ai, out)) return true;
    }
    if (c.bot->getClass() == CLASS_MAGE)
    {
        Unit* kill = TeamKillTarget(c);
        Player* target = kill && kill->IsPlayer() ? static_cast<Player*>(kill) : nullptr;
        bool const valid = target && ValidEnemy(c.bot, target, c.bg) && !ImmuneAll().On(target) && !CcByUs(c.bot, c.roster, target);
        if (!valid) return false;
        bool const sight = c.bot->IsWithinLOSInMap(target);
        float range = 0.f;
        if (!ai->GetSpellRange("frostbolt", &range) || range <= 0.f) return false;
        bool const finish = c.roster.enemies.size() == 1 && IsHealer(target);
        if (sight && c.bot->GetDistance(target) <= 36.f && c.bot->GetVictim() != target)
        {
            out = Decision(); out.attackUnit = true; out.target = Raw(target->GetObjectGuid()); out.spell = "ranged focus";
            out.reason = "restore_focus=1;target=" + std::string(target->GetName()); return true;
        }
        bool const move = ai->CanMove() && !c.bot->hasUnitState(UNIT_STAT_ROOT) && !HoldingPosition(ai);
        // Before: SeekDamageSight(valid, sight, ...) rejected targets over 45 yards and sighted out-of-range targets.
        if (!AP::SeekDamageRoute(valid, sight && c.bot->GetDistance(target) <= range-2.f,
            c.bot->GetHealthPercent(), move, EarliestMeleeArrival(c), c.bot->GetDistance(target), finish)) return false;
        if (c.mem->lastDamageSightMove && WorldTimer::getMSTimeDiff(c.mem->lastDamageSightMove, c.now) < 1000) return false;
        float x = 0.f, y = 0.f, z = 0.f;
        if (!CcApproach(c, target, std::min(28.f, range - 2.f), x, y, z, true)) return false;
        out = Decision(); out.move = true; out.target = Raw(target->GetObjectGuid()); out.spell = "frostbolt";
        out.x = x; out.y = y; out.z = z;
        out.holdMs = finish ? std::min(6000u, uint32(c.bot->GetDistance(x,y,z)*1000.f/std::max(0.1f,c.bot->GetSpeed(MOVE_RUN)))+500u) : 1200u;
        out.reason = "damage_sight=1;finish_healer=" + std::string(finish ? "1" : "0") + ";target=" + std::string(target->GetName()) + ";healer_locked_ms=" +
            std::to_string(HealersLockedMs(c.roster)); return true;
    }
    if (!c.healer && c.bot->getClass() == CLASS_SHAMAN)
    {
        Unit* target = TeamKillTarget(c);
        if (!target || !target->IsPlayer() || ImmuneAll().On(target) || CcByUs(c.bot, c.roster, target)) return false;
        ArenaSpell const shock{"earth shock", CLASS_SHAMAN, 0, 0, false}; uint32 id = 0;
        if (!Ready(ai, shock, target, id) || ImmuneTo(c.bot, target, id)) return false;
        out = Decision(); FillCast(out, shock.name, id, target, c.bot);
        out.reason = "damage_shock=1;target=" + std::string(target->GetName()); return true;
    }
    if (c.bot->getClass() != CLASS_WARLOCK) return false;
    Player* target = PressureTarget(c, 36.f);
    // Before: if (!target) return false;  (the generic "reach spell" then walked at the target)
    if (!target) return FindPeek(c, ai, out);
    c.mem->lastLaneAt = c.now; // something to cast at from here (keeps a perched warlock up, P18)
    bool peekTried = false;
    bool const moving = !c.bot->IsStopped() || HoldingPosition(ai);
    float const arrival = EarliestMeleeArrival(c);
    ObjectGuid const self = c.bot->GetObjectGuid();
    static AuraGroup const corruption{"corruption"}, immolate{"immolate"};
    struct Option { char const* name; bool want; };
    Option const options[] =
    {
        {"curse of agony", !OwnAuraOn(target, WarlockCurses(), self)},
        {"corruption", !OwnAuraOn(target, corruption, self)},
        {"immolate", !OwnAuraOn(target, immolate, self)},
        {"shadow bolt", true},
    };
    for (Option const& o : options)
    {
        if (!o.want) continue;
        ArenaSpell const s{o.name, CLASS_WARLOCK, 0, 0, false}; uint32 id = 0;
        if (!Ready(ai, s, target, id) || ImmuneTo(c.bot, target, id)) continue;
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
        uint32 const castMs = info ? EffectiveCastMs(c.bot, info) : 0;
        // 9 Nov 2026 (P17 flow): instants are on the visible target; before a hard cast at an off-target,
        // step to where the kill target can be seen (FindPeek is a no-op while that lane exists).
        if (castMs && !peekTried)
        {
            peekTried = true;
            if (FindPeek(c, ai, out)) return true;
        }
        // Before: if (!AP::RangedCastAllowed(castMs, moving, arrival)) continue;
        if (!AP::RangedCastAllowed(castMs, moving, arrival) &&
            !WantsFake(c, ReadCastRisk(c, info, target, castMs))) continue;
        out = Decision(); FillCast(out, o.name, id, target, c.bot);
        out.reason = "pressure=1;target=" + std::string(target->GetName()) + ";hp=" + Fmt(target->GetHealthPercent()) +
            ";cast_ms=" + std::to_string(castMs) + ";moving=" + (moving ? "1" : "0") + ";melee_arrival_ms=" + Fmt(arrival);
        return true;
    }
    return false;
}

// Arms PvP: the TBC rotation ranked Heroic Strike (NORMAL+2) above a Mortal Strike that only
// fired when its debuff was missing; the warrior used Mortal Strike once in a whole match.
bool ArenaBrain::FindMeleePressure(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    // Before: if (!MakeCtx(ai, c) || c.bot->getClass() != CLASS_WARRIOR) return false;
    if (!MakeCtx(ai, c) || !IsMeleeClass(c.bot)) return false;
    Unit* victim = c.bot->GetVictim();
    Player* target = victim && victim->IsPlayer() ? static_cast<Player*>(victim) : nullptr;
    if (!target || !ValidEnemy(c.bot, target, c.bg) || ImmuneAll().On(target) || ImmunePhysical().On(target) ||
        CcByUs(c.bot, c.roster, target))
    {
        Unit* kill = TeamKillTarget(c);
        target = kill && kill->IsPlayer() ? static_cast<Player*>(kill) : nullptr;
    }
    if (!target || !c.bot->CanReachWithMeleeAttack(target) || ImmunePhysical().On(target) || CcByUs(c.bot, c.roster, target))
        return false;
    // Step out of a rooted enemy melee's reach while still reaching our target (every melee class).
    if (ai->CanMove() && !c.bot->hasUnitState(UNIT_STAT_ROOT) && !HoldingPosition(ai) &&
        (!c.mem->lastDamageSightMove || WorldTimer::getMSTimeDiff(c.mem->lastDamageSightMove, c.now) >= 800))
        for (Player* rooted : c.roster.enemies)
        {
            float const rootedReach = rooted->GetCombinedCombatReach(c.bot, true);
            if (!IsMeleeClass(rooted) || !rooted->hasUnitState(UNIT_STAT_ROOT) || ControlRemainingMs(rooted, false) > 500 ||
                !AP::StepClearOfRooted(c.bot->GetDistance(rooted, true, DIST_CALC_NONE), rootedReach, MeleeStoppedMs(rooted), rooted == target)) continue;
            float const reach = c.bot->GetCombinedCombatReach(target, true);
            float bestX = 0.f, bestY = 0.f, bestZ = 0.f, best = 999.f;
            for (AP::Point const& p : AP::RingCandidates({target->GetPositionX(), target->GetPositionY()}, {reach - 1.f, reach * 0.6f}, 16))
            {
                float const z = c.bot->GetMap()->GetHeight(p.x, p.y, target->GetPositionZ() + 4.f);
                float const dx = p.x - rooted->GetPositionX(), dy = p.y - rooted->GetPositionY();
                if (z <= INVALID_HEIGHT || std::fabs(z - target->GetPositionZ()) > 2.f ||
                    std::sqrt(dx * dx + dy * dy) < rootedReach + 1.5f || c.bot->GetDistance(p.x, p.y, z) >= best ||
                    !c.bot->GetMap()->IsInLineOfSight(p.x, p.y, z + 2.f, target->GetPositionX(), target->GetPositionY(),
                        target->GetPositionZ() + 2.f, false)) continue;
                bestX = p.x; bestY = p.y; bestZ = z; best = c.bot->GetDistance(p.x, p.y, z);
            }
            if (best >= 999.f) continue;
            out = Decision(); out.move = true; out.x = bestX; out.y = bestY; out.z = bestZ; out.target = Raw(target->GetObjectGuid());
            out.reason = "clear_rooted=1;rooted=" + std::string(rooted->GetName()) + ";dist=" + Fmt(c.bot->GetDistance(rooted, true, DIST_CALC_NONE)) +
                ";root_ms=" + std::to_string(MeleeStoppedMs(rooted)) + ";target=" + target->GetName();
            return true;
        }
    if (c.bot->getClass() != CLASS_WARRIOR) return false;
    for (char const* name : {"execute", "mortal strike"})
    {
        if (!strcmp(name, "execute") && target->GetHealthPercent() > 20.f) continue;
        ArenaSpell const s{name, CLASS_WARRIOR, 0, 0, false}; uint32 id = 0;
        if (!Ready(ai, s, target, id) || ImmuneTo(c.bot, target, id)) continue;
        out = Decision(); FillCast(out, name, id, target, c.bot);
        out.reason = "pressure=1;target=" + std::string(target->GetName()) + ";hp=" + Fmt(target->GetHealthPercent()) +
            ";rage=" + std::to_string(c.bot->GetPower(POWER_RAGE) / 10);
        return true;
    }
    // 23 Oct 2026 (user review): Sunder Armor on cloth/leather targets while Mortal Strike cools down.
    ArenaSpell const sunder{"sunder armor", CLASS_WARRIOR, 0, 0, false}; uint32 sunderId = 0;
    if (Known(ai, sunder, sunderId))
    {
        uint32 stacks = 0, remaining = 0;
        OwnHot(c.bot, target, sunderId, stacks, remaining);
        uint32 const sinceMs = c.mem->lastMortalStrike ? WorldTimer::getMSTimeDiff(c.mem->lastMortalStrike, c.now) : 600000u;
        uint32 const msReadyIn = sinceMs >= 6000 ? 0u : 6000u - sinceMs;
        if (AP::SunderWanted(ArmorClass(target), stacks, remaining, c.bot->GetPower(POWER_RAGE) / 10, msReadyIn) &&
            Ready(ai, sunder, target, sunderId) && !ImmuneTo(c.bot, target, sunderId))
        {
            out = Decision(); FillCast(out, "sunder armor", sunderId, target, c.bot);
            out.reason = "sunder=1;target=" + std::string(target->GetName()) + ";stacks=" + std::to_string(stacks) +
                ";armor_class=" + std::to_string(ArmorClass(target)) + ";rage=" + std::to_string(c.bot->GetPower(POWER_RAGE) / 10);
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------- enemy Grounding Totem
// 19 Oct 2026 (fourth review): the enemy Grounding Totem (npc 5925, air slot) eats the next
// harmful spell - often a Polymorph/Fear/Cyclone. Any damage dealer in reach kills it with a
// cheap instant (or a swing in melee reach) before spending control.
bool ArenaBrain::FindTotemKill(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!MakeCtx(ai, c) || c.healer || c.bot->IsNonMeleeSpellCasted(true)) return false;
    Player* bot = c.bot;
    Unit* totem = nullptr;
    // Before (fourth review): Grounding Totem (5925, air slot) only.
    // for (Player* e : c.roster.enemies)
    //     if (e->getClass() == CLASS_SHAMAN)
    //         if (Totem* t = e->GetTotem(TOTEM_SLOT_AIR))
    //             if (t->IsAlive() && t->GetEntry() == 5925 && bot->CanAttack(t) && bot->GetDistance(t) <= 30.f &&
    //                 bot->IsWithinLOSInMap(t) && (!totem || bot->GetDistance(t) < bot->GetDistance(totem)))
    //                 totem = t;
    // 19 Oct 2026 (fifth review): also Earthbind (2630, earth slot) while it slows one of us (the
    // rogue chased Phokion through it at ~1 y/s on Blade's Edge), and Tremor (5913) when our team
    // relies on Fear. Grounding first.
    bool teamFear = false;
    for (Player* a : c.roster.allies)
        if (a->getClass() == CLASS_WARLOCK || a->getClass() == CLASS_PRIEST) teamFear = true;
    int totemRank = 99;
    for (Player* e : c.roster.enemies)
    {
        if (e->getClass() != CLASS_SHAMAN) continue;
        for (TotemSlot slot : {TOTEM_SLOT_AIR, TOTEM_SLOT_EARTH})
        {
            Totem* t = e->GetTotem(slot);
            if (!t || !t->IsAlive() || !bot->CanAttack(t) || bot->GetDistance(t) > 30.f || !bot->IsWithinLOSInMap(t)) continue;
            float nearestAlly = 999.f;
            for (Player* a : c.roster.allies) nearestAlly = std::min(nearestAlly, a->GetDistance(t));
            if (!AP::TotemWorthKilling(t->GetEntry(), nearestAlly, teamFear)) continue;
            int const rank = t->GetEntry() == 5925 ? 0 : 1;
            if (!totem || rank < totemRank || (rank == totemRank && bot->GetDistance(t) < bot->GetDistance(totem)))
            { totem = t; totemRank = rank; }
        }
    }
    if (!totem) return false;
    std::string const kind = totem->GetEntry() == 5925 ? "grounding_totem=1" : (totem->GetEntry() == 2630 ? "earthbind_totem=1" : "tremor_totem=1");
    static std::vector<char const*> const instants =
    {
        "corruption", "curse of agony", "fire blast", "ice lance", "arcane shot", "shadow word: pain",
        "earth shock", "flame shock", "moonfire", "shoot", "throw"
    };
    for (char const* name : instants)
    {
        ArenaSpell const s{name, 0, 0, 0, false}; uint32 id = 0;
        if (!Ready(ai, s, totem, id) || !InstantSpell(bot, id)) continue;
        out = Decision(); FillCast(out, name, id, totem, bot);
        // Before: out.reason = "grounding_totem=1;dist=" + Fmt(bot->GetDistance(totem)); return true;
        out.reason = kind + ";dist=" + Fmt(bot->GetDistance(totem)); return true;
    }
    if (IsMeleeClass(bot) && bot->CanReachWithMeleeAttack(totem) && bot->GetVictim() != totem)
    {
        out = Decision(); out.attackUnit = true; out.target = Raw(totem->GetObjectGuid()); out.spell = "melee";
        // Before: out.reason = "grounding_totem=1;melee=1"; return true;
        out.reason = kind + ";melee=1"; return true;
    }
    // A melee standing in Earthbind steps to the totem (a few yards) instead of crawling after its target.
    if (IsMeleeClass(bot) && totem->GetEntry() == 2630 && bot->GetDistance(totem) <= 8.f && bot->GetVictim() != totem &&
        ai->CanMove() && !bot->hasUnitState(UNIT_STAT_ROOT))
    {
        out = Decision(); out.move = true; out.target = Raw(totem->GetObjectGuid());
        out.x = totem->GetPositionX(); out.y = totem->GetPositionY(); out.z = totem->GetPositionZ();
        out.reason = kind + ";approach=1"; return true;
    }
    return false;
}

// ---------------------------------------------------- retreat / lure (pillar dance)
// 19 Oct 2026 (third review), from the user's Ruins of Lordaeron play (match /12): a focused
// damage dealer gives ground around a pillar so that its pursuer follows it out of the enemy
// healer's sight while it stays in sight of its own healer, and so that enemy casters lose
// sight of it. RetreatSpotScore ranks spots; the route is path-checked like the healer kite.
bool ArenaBrain::FindRetreat(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!MakeCtx(ai, c) || c.healer || c.bot->IsNonMeleeSpellCasted(true, false, true)) return false;
    Player* bot = c.bot;
    bool const recovery = RogueRecovery(c);
    if (!recovery && NeedsHealingLane(c)) return false;
    if (recovery && !bot->HasStealthAura())
    {
        bool const dots = bot->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE) || bot->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE_PERCENT) ||
            bot->HasAuraType(SPELL_AURA_PERIODIC_LEECH);
        char const* name = bot->IsInCombat() ? "vanish" : "stealth";
        ArenaSpell const escape{name, CLASS_ROGUE, 0, 0, false}; uint32 id=0;
        if ((!dots || bot->IsInCombat()) && Ready(ai,escape,bot,id))
        {
            out=Decision(); FillCast(out,name,id,bot,bot); out.reason="rogue_reset=1"; return true;
        }
    }
    if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT)) return false;
    if (c.mem->lastRetreat && WorldTimer::getMSTimeDiff(c.mem->lastRetreat, c.now) < 2000) return false;
    if (c.now < c.mem->chargeUntil) return false;
    int attackers = 0;
    bool exposedRecovery = false;
    bool const hurt = bot->GetHealthPercent() <= (IsMeleeClass(bot) ? 45.f : 70.f);
    Player* melee = nullptr;
    std::vector<Player*> casters;
    int castersOnMe = 0, castersCastingAtMe = 0; // 17 Nov 2026 (P20): free enemy casters attacking us with sight
    for (Player* e : c.roster.enemies)
    {
        EnemyCast cast;
        bool const castingAtMe = ReadCast(bot, c.roster, e, cast) && cast.target == bot;
        bool const attacking = e->GetVictim() == bot || castingAtMe;
        bool const exposed = hurt && bot->GetDistance(e) <= 45.f && bot->IsWithinLOSInMap(e);
        if (!attacking && !exposed) continue;
        if (ControlRemainingMs(e, true) > 1500) continue;
        if (attacking) ++attackers;
        else exposedRecovery = true;
        if (IsMeleeClass(e)) { if (!melee || bot->GetDistance(e) < bot->GetDistance(melee)) melee = e; }
        else
        {
            casters.push_back(e);
            if (attacking && !IsHealer(e) && bot->GetDistance(e) <= 40.f && bot->IsWithinLOSInMap(e))
            {
                ++castersOnMe;
                if (castingAtMe) ++castersCastingAtMe;
            }
        }
    }
    // 17 Nov 2026 (P20, Blade's Edge 17949058018939065/12 t=13-23): with the human warrior Polymorphed the
    // Enhancement shaman stood in the open in sight of the Frost Mage and Elemental Shaman (kill target 92-100%),
    // with no Grounding Totem, and died 81% -> 0 in 7 s; the retreat only fired at 8% (melee: 45%).
    Player* partner = nullptr; uint32 partnerControlMs = 0;
    for (Player* a : c.roster.allies)
    {
        if (a == bot || IsHealer(a) || !a->IsAlive()) continue;
        uint32 const ms = ControlRemainingMs(a, false);
        if (ms > partnerControlMs) { partnerControlMs = ms; partner = a; }
    }
    Unit* kill = TeamKillTarget(c);
    if (!kill) kill = bot->GetVictim();
    float const killHp = kill ? kill->GetHealthPercent() : 100.f;
    bool const casterLos = !recovery && AP::CasterLosRetreatWanted(castersOnMe, partnerControlMs > 1500, killHp, bot->GetHealthPercent());
    // Before: if (!recovery && !AP::ShouldRetreat(...)) return false;
    if (!recovery && !casterLos && !AP::ShouldRetreat(false, attackers + (exposedRecovery ? 1 : 0), bot->GetHealthPercent(), IsMeleeClass(bot))) return false;
    std::string const losWhy = casterLos ? ";caster_los=1;casters_on_me=" + std::to_string(castersOnMe) + ";partner=" + Name(partner) +
        ";partner_cc_ms=" + std::to_string(partnerControlMs) + ";kill_hp=" + Fmt(killHp) : std::string();
    // A shaman drops Grounding Totem before it walks: it eats the next Frostbolt / Lightning Bolt / Polymorph.
    if (casterLos || !casters.empty())
    {
        ArenaSpell const ground{"grounding totem", CLASS_SHAMAN, 0, 0, false}; uint32 gid = 0;
        if (AP::GroundingVsCasters(bot->getClass() == CLASS_SHAMAN, castersCastingAtMe, false) && Ready(ai, ground, bot, gid))
        {
            out = Decision(); FillCast(out, "grounding totem", gid, bot, bot); out.target = 0;
            out.reason = "grounding=1;self=1;casters_casting=" + std::to_string(castersCastingAtMe) + losWhy;
            return true;
        }
    }
    Player* ownHealer = nullptr;
    for (Player* a : c.roster.allies)
        if (a != bot && IsHealer(a) && (!ownHealer || bot->GetDistance(a) < bot->GetDistance(ownHealer))) ownHealer = a;
    // Before: if (!ownHealer || (!recovery && AP::PressNumbersAdvantage(...))) return false;
    if (!ownHealer || (!recovery && !casterLos && AP::PressNumbersAdvantage(c.roster.allies.size(), c.roster.enemies.size(), bot->GetHealthPercent()))) return false;
    if (!recovery && HealerCastingOnAlly(ownHealer, bot) && bot->IsWithinLOSInMap(ownHealer) &&
        bot->GetDistance(ownHealer) <= 35.f && casters.empty()) return false;
    if (recovery && bot->HasStealthAura() && bot->GetDistance(ownHealer) <= 12.f && bot->IsWithinLOSInMap(ownHealer))
    {
        bool exposed=false;
        for (Player* enemy : c.roster.enemies) if (bot->IsWithinLOSInMap(enemy)) exposed=true;
        if (!exposed) return false;
    }
    Player* enemyHealer = nullptr;
    for (Player* h : EnemyHealers(c.roster))
        if (!enemyHealer || bot->GetDistance(h) < bot->GetDistance(enemyHealer)) enemyHealer = h;
    Map* map = bot->GetMap();
    auto sight = [&](Player* from, float x, float y, float z)
    {
        return from && map->IsInLineOfSight(from->GetPositionX(), from->GetPositionY(), from->GetPositionZ() + 2.f, x, y, z + 2.f, false);
    };
    struct Spot { float x, y, z, score, length; };
    std::vector<Spot> spots;
    float const bz = bot->GetPositionZ();
    std::vector<AP::Point> candidates = AP::RingCandidates({bot->GetPositionX(), bot->GetPositionY()}, {6.f, 10.f, 14.f, 18.f}, 16);
    if (recovery && ownHealer)
    {
        auto nearHealer = AP::RingCandidates({ownHealer->GetPositionX(), ownHealer->GetPositionY()}, {6.f, 10.f}, 16);
        candidates.insert(candidates.end(), nearHealer.begin(), nearHealer.end());
    }
    for (AP::Point p : candidates)
    {
        float const z = map->GetHeight(p.x, p.y, bz + 4.f);
        if (z <= INVALID_HEIGHT || std::fabs(z - bz) > 2.5f || !OpenFloor(map, p.x, p.y, z) ||
            (!recovery && !DpsDestination(c, p.x, p.y, z))) continue;
        if (melee && melee->GetDistance(p.x, p.y, z) + 2.f < bot->GetDistance(melee)) continue; // not through the pursuer
        bool const own = !ownHealer || (ownHealer->GetDistance(p.x, p.y, z) <= 35.f && sight(ownHealer, p.x, p.y, z));
        bool const theirs = enemyHealer ? sight(enemyHealer, p.x, p.y, z) : true;
        bool casterSight = false;
        for (Player* e : casters) if (sight(e, p.x, p.y, z)) { casterSight = true; break; }
        if (!recovery && theirs && (casterSight || casters.empty())) continue; // nothing gained
        if (casterLos && casterSight) continue; // P20: the point is to break the casters' sight
        if (recovery && ownHealer && ownHealer->GetDistance(p.x, p.y, z) > 12.f &&
            ownHealer->GetDistance(p.x, p.y, z) >= bot->GetDistance(ownHealer) - 2.f) continue;
        float const length = bot->GetDistance(p.x, p.y, z);
        // Before: float score = AP::RetreatSpotScore(own, theirs, casterSight, length);
        // 17 Nov 2026 (P20): a pillar, not the outer wall.
        float score = AP::RetreatSpotScore(own, theirs, casterSight, length) - AP::OuterRingPenalty(RingFraction(c, p.x, p.y));
        if (recovery && ownHealer && own) score += 30.f - ownHealer->GetDistance(p.x, p.y, z) * 2.f;
        if (score <= -1000.f) continue;
        spots.push_back({p.x, p.y, z, score, length});
    }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    int tried = 0;
    for (Spot const& s : spots)
    {
        if (++tried > 4) break;
        PathFinder path(bot); path.calculate(s.x, s.y, s.z);
        if (!(path.getPathType() & PATHFIND_NORMAL) || !WalkableRoute(bot->GetMap(), path.getPath())) continue;
        float length = 0.f;
        auto const& points = path.getPath();
        bool safe=true;
        for (size_t i = 1; i < points.size(); ++i)
        {
            length += (points[i] - points[i - 1]).length();
            if (!recovery) continue;
            int const steps=std::max(1,int(std::ceil((points[i]-points[i-1]).length()/2.f)));
            for (int step=1; step<=steps; ++step)
            {
                auto const point=points[i-1]+(points[i]-points[i-1])*(float(step)/float(steps));
                if (ownHealer->GetDistance(point.x,point.y,point.z)>std::max(35.f,bot->GetDistance(ownHealer))) safe=false;
                for (Player* enemy : c.roster.enemies)
                    if (IsMeleeClass(enemy) && MeleeStoppedMs(enemy)<1500 &&
                        enemy->GetDistance(point.x,point.y,point.z)+1.f<std::min(6.f,bot->GetDistance(enemy))) safe=false;
            }
        }
        if (!safe || length > s.length * 1.8f + 2.f) continue;
        // Before: out.holdMs = 1500. P20: behind the pillar until the partner's control ends (1.5-5 s).
        out = Decision(); out.move = true; out.x = s.x; out.y = s.y; out.z = s.z;
        out.holdMs = casterLos ? AP::CasterLosHoldMs(partnerControlMs) : 1500;
        out.reason = std::string("recover_healer=") + (recovery ? "1" : "0") + ";retreat=1;hp=" + Fmt(bot->GetHealthPercent()) + losWhy + ";attackers=" + std::to_string(attackers) +
            ";exposed_recovery=" + (exposedRecovery ? std::string("1") : std::string("0")) + ";pursuer=" + Name(melee) + ";enemy_healer=" + Name(enemyHealer) + ";enemy_healer_los=" + (sight(enemyHealer, s.x, s.y, s.z) ? "1" : "0") +
            ";own_healer=" + Name(ownHealer) + ";score=" + Fmt(s.score);
        return true;
    }
    return false;
}

namespace
{
    Player* HealReachTarget(Ctx const& c)
    {
        Player* target = nullptr;
        for (Player* ally : c.roster.allies)
            if (ally != c.bot && !CycloneBanish().On(ally) &&
                AP::HealReachNeeded(ally->GetHealthPercent(), c.bot->GetDistance(ally), c.bot->IsWithinLOSInMap(ally)) &&
                (!target || ally->GetHealthPercent() < target->GetHealthPercent())) target = ally;
        return target;
    }

    bool FindHealingLaneRoute(Ctx const& c, Player* target, float injuredHp, bool healerMoving, ArenaBrain::Decision& out)
    {
        if (!target || !c.ai->CanMove() || c.bot->hasUnitState(UNIT_STAT_ROOT)) return false;
        Player* bot = c.bot;
        Map* map = bot->GetMap();
        float const currentDistance = bot->GetDistance(target);
        bool const exposedHere = CasterCcExposed(c, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        auto sight = [&](Player* ally, float x, float y, float z)
        {
            return map->IsInLineOfSight(x, y, z + 2.f,
                ally->GetPositionX(), ally->GetPositionY(), ally->GetPositionZ() + 2.f, false);
        };
        auto supported = [&](float x, float y, float z, bool endpoint)
        {
            if (!AP::HealReachRoute(target->GetDistance(x, y, z), currentDistance,
                endpoint && sight(target, x, y, z), injuredHp, endpoint)) return false;
            for (Player* ally : c.roster.allies)
            {
                if (!healerMoving || ally == bot || ally == target || ally->GetHealthPercent() >= 85.f) continue;
                float const before = bot->GetDistance(ally), after = ally->GetDistance(x, y, z);
                if (before <= 35.f && bot->IsWithinLOSInMap(ally))
                {
                    // Preserve a lane already outside the urgent 28-yard preference without
                    // requiring the very first path sample to repair both teammates at once.
                    float const limit = ally->GetHealthPercent() < 55.f ? 28.f : 35.f;
                    if (after > std::max(limit, before) || !sight(ally, x, y, z)) return false;
                }
                else if (after > std::max(35.f, before) + 6.f) return false;
            }
            for (Player* enemy : c.roster.enemies)
                if (IsMeleeClass(enemy) && MeleeStoppedMs(enemy) < 1500 &&
                    enemy->GetDistance(x, y, z) < (healerMoving ? 14.f : std::min(8.f, bot->GetDistance(enemy)) - 0.5f)) return false;
            return !healerMoving || !endpoint || AP::CasterExposureAllowed(CasterCcExposed(c, x, y, z), exposedHere, injuredHp);
        };
        struct Spot { float x, y, z, distance; };
        std::vector<Spot> spots;
        auto candidates = AP::RingCandidates({bot->GetPositionX(), bot->GetPositionY()}, {4.f, 8.f, 12.f, 18.f, 24.f}, 16);
        auto nearTarget = AP::RingCandidates({target->GetPositionX(), target->GetPositionY()}, {18.f, 24.f, 28.f}, 16);
        candidates.insert(candidates.end(), nearTarget.begin(), nearTarget.end());
        for (AP::Point const& p : candidates)
        {
            float const z = map->GetHeight(p.x, p.y, bot->GetPositionZ() + 4.f);
            float const distance = bot->GetDistance(p.x, p.y, z);
            if (z <= INVALID_HEIGHT || std::fabs(z - bot->GetPositionZ()) > 6.f || distance < 1.f || distance > 60.f ||
                !supported(p.x, p.y, z, true)) continue;
            spots.push_back({p.x, p.y, z, distance});
        }
        std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.distance < b.distance; });
        int tried = 0;
        for (Spot const& spot : spots)
        {
            if (++tried > 8) break;
            PathFinder path(bot); path.calculate(spot.x, spot.y, spot.z);
            if (!(path.getPathType() & PATHFIND_NORMAL)) continue;
            auto const& points = path.getPath();
            if (points.size() < 2 || !WalkableRoute(map, points)) continue;
            auto const& end = points.back();
            if ((end - G3D::Vector3(spot.x, spot.y, spot.z)).length() > 1.f || !supported(end.x, end.y, end.z, true)) continue;
            float length = 0.f; bool safe = true;
            for (size_t i = 1; i < points.size() && safe; ++i)
            {
                float const segment = (points[i] - points[i - 1]).length();
                length += segment;
                int const steps = std::max(1, int(std::ceil(segment / 2.f)));
                for (int step = 1; step <= steps; ++step)
                {
                    auto const p = points[i - 1] + (points[i] - points[i - 1]) * (float(step) / float(steps));
                    float const floor = map->GetHeight(p.x, p.y, p.z + 4.f);
                    if (floor <= INVALID_HEIGHT || std::fabs(floor - p.z) > 3.f || !supported(p.x, p.y, p.z, false))
                    { safe = false; break; }
                }
            }
            if (!safe || length > 60.f || length > spot.distance * 1.8f + 2.f) continue;
            out = ArenaBrain::Decision(); out.move = true; out.x = end.x; out.y = end.y; out.z = end.z; out.holdMs = 1500;
            out.reason = std::string(healerMoving ? "heal_reach=1;ally=" : "healing_lane=1;healer=") + Name(target) + ";ally_hp=" + Fmt(injuredHp) +
                ";dist=" + Fmt(currentDistance) + ";ally_los=" + (bot->IsWithinLOSInMap(target) ? "1" : "0") + ";path=" + Fmt(length);
            return true;
        }
        return false;
    }
    bool FindHealReach(Ctx const& c, ArenaBrain::Decision& out)
    {
        Player* target = HealReachTarget(c);
        return target && !ArenaBrain::HoldingPosition(c.ai) &&
            FindHealingLaneRoute(c, target, target->GetHealthPercent(), true, out);
    }

}

// ---------------------------------------------------- healer spacing
bool ArenaBrain::HealerEscapeUrgent(PlayerbotAI* ai)
{
    Ctx c;
    if (!MakeCtx(ai, c) || !c.healer) return false;
    if (c.bot->GetHealthPercent() >= 30.f && !UnderMeleePressure(c) && HealReachTarget(c)) return true;
    if (c.now < c.mem->escapeHealUntil) return false;
    Player* other = LowestAlly(c.roster, c.bot);
    // Before: if (c.bot->GetHealthPercent() < 30.f || (other && other->GetHealthPercent() < 40.f)) return false;
    // 23 Oct 2026 (P3, /8): a resto druid HoTs on the run; standing still to heal a 35% mage cost it 60%.
    if (!AP::HealerKeepsMoving(c.bot->getClass() == CLASS_DRUID, other ? other->GetHealthPercent() : 100.f,
            c.bot->GetHealthPercent())) return false;
    for (Player* enemy : c.roster.enemies)
        if (MeleePressure(c, enemy) || (IsMeleeClass(enemy) && enemy->GetVictim() == c.bot &&
            AP::RunDuringControl(c.bot->GetDistance(enemy), MeleeStoppedMs(enemy)))) return true;
    return false;
}
bool ArenaBrain::FindHealerKite(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    // Before: if (!MakeCtx(ai, c) || !c.healer || c.bot->IsNonMeleeSpellCasted(true)) return false;
    // 19 Oct 2026 (second review): ranged DPS (warlock/mage/hunter/caster shaman/priest) use the
    // same spacing, and every caster runs while the melee on it is controlled (CC window).
    // Auto Shot/wanding must not prevent movement; preserve generic casts and channels.
    if (!MakeCtx(ai, c) || c.bot->IsNonMeleeSpellCasted(true, false, true)) return false;
    bool const rangedDps = !c.healer && !IsMeleeClass(c.bot);
    if (!c.healer && !rangedDps) return false;
    if (rangedDps && NeedsHealingLane(c)) return false;
    Player* bot = c.bot;
    Player* low = LowestAlly(c.roster);
    Player* other = LowestAlly(c.roster, bot);
    Player* threat = nullptr;
    for (Player* e : c.roster.enemies)
        if (MeleePressure(c, e) && MeleeStoppedMs(e) < 1500 &&
            (!threat || bot->GetDistance(e) < bot->GetDistance(threat))) threat = e;
    // CC window: no free melee pressure, but a controlled melee (Cyclone, Fear, stun, root,
    // Polymorph) is close. Use the control to build distance instead of standing next to it.
    Player* held = nullptr;
    uint32 heldMs = 0;
    if (!threat)
        for (Player* e : c.roster.enemies)
        {
            uint32 const stopped = MeleeStoppedMs(e);
            if (!IsMeleeClass(e) || stopped < 1500 || bot->GetDistance(e) > 24.f) continue;
            if (!held || bot->GetDistance(e) < bot->GetDistance(held)) { held = e; heldMs = stopped; }
        }
    bool const ccRun = !threat && held && AP::RunDuringControl(bot->GetDistance(held), heldMs);
    Player* const pursuer = threat ? threat : (ccRun ? held : nullptr);
    float const distance = threat ? bot->GetDistance(threat) : 999.f;
    bool const gap = threat && GapReady(threat, bot, true);
    bool const urgent = other && other->GetHealthPercent() < 55.f;
    bool const form = EscapeForm(bot);
    uint32 const formAge = c.mem->escapeFormSince ? WorldTimer::getMSTimeDiff(c.mem->escapeFormSince, c.now) : 600000u;
    bool const keepTravel = c.healer && bot->getClass() == CLASS_DRUID &&
        AP::DruidHoldTravelForm(bot->GetShapeshiftForm() == FORM_TRAVEL, pursuer != nullptr,
            pursuer ? bot->GetDistance(pursuer) : 999.f, pursuer ? bot->IsWithinLOSInMap(pursuer) : false,
            gap, bot->GetHealthPercent(), other ? other->GetHealthPercent() : 100.f, formAge);
    bool const keepEscape = keepTravel || (c.healer && AP::HoldHealerEscape(pursuer != nullptr,
        pursuer ? bot->GetDistance(pursuer) : 999.f, gap, other ? other->GetHealthPercent() : 100.f,
        bot->GetHealthPercent(), formAge));
    if (form && !keepEscape && ((low && low->GetHealthPercent() < 85.f) || !pursuer || distance > 18.f))
    {
        out = Decision(); out.cancelForm = true; out.reason = "resume_healing";
        return true;
    }
    // Team anchor: centroid of our damage dealers (fourth review: healer orbit / regroup).
    float teamX = 0.f, teamY = 0.f; int teamCount = 0;
    Player* nearestDps = nullptr;
    for (Player* a : c.roster.allies)
        if (a != bot && !IsHealer(a))
        {
            teamX += a->GetPositionX(); teamY += a->GetPositionY(); ++teamCount;
            if (!nearestDps || bot->GetDistance(a) < bot->GetDistance(nearestDps)) nearestDps = a;
        }
    if (teamCount) { teamX /= float(teamCount); teamY /= float(teamCount); }
    auto TeamDist = [&](float x, float y) { return std::sqrt((x - teamX) * (x - teamX) + (y - teamY) * (y - teamY)); };
    // Recover an injured teammate's lane before cover/regroup can settle beside a healthy partner.
    if (c.healer && !pursuer && FindHealReach(c, out)) return true;
    // 25 Oct 2026 (P2/P4, user): a healer low on mana while every teammate is healthy goes to a pillar spot
    // no enemy sees or stands near, lets combat drop there and drinks (the generic drink runs out of combat).
    if (c.healer && !pursuer && bot->GetPowerType() == POWER_MANA)
    {
        float const mana = 100.f * bot->GetPower(POWER_MANA) / std::max(1u, bot->GetMaxPower(POWER_MANA));
        bool targeted = false;
        for (Player* e : c.roster.enemies)
        {
            EnemyCast ec;
            if (e->GetVictim() == bot || (ReadCast(bot, c.roster, e, ec) && ec.target == bot)) targeted = true;
        }
        if (AP::PillarDrinkWanted(mana, low ? low->GetHealthPercent() : 100.f, targeted || UnderMeleePressure(c)))
        {
            auto quiet = [&](float x, float y, float z)
            {
                if (SeenByEnemies(c, x, y, z) > 0) return false;
                for (Player* e : c.roster.enemies) if (e->IsAlive() && e->GetDistance(x, y, z) < 25.f) return false;
                return true;
            };
            c.mem->drinkHideUntil = c.now + 2000;
            if (quiet(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ())) return false; // hold; drink once combat drops
            if (!HoldingPosition(ai) && ai->CanMove() && !bot->hasUnitState(UNIT_STAT_ROOT) &&
                (!c.mem->lastDrinkMove || WorldTimer::getMSTimeDiff(c.mem->lastDrinkMove, c.now) >= 1500))
            {
                c.mem->lastDrinkMove = c.now;
                struct DrinkSpot { float x, y, z, length; };
                std::vector<DrinkSpot> hides;
                std::vector<AP::Point> points = AP::RingCandidates({bot->GetPositionX(), bot->GetPositionY()}, {5.f, 9.f, 14.f, 20.f}, 16);
                PillarOrbitPoints(bot->GetMap(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), points);
                for (AP::Point const& p : points)
                {
                    float const z = bot->GetMap()->GetHeight(p.x, p.y, bot->GetPositionZ() + 4.f);
                    if (z <= INVALID_HEIGHT || std::fabs(z - bot->GetPositionZ()) > 4.f || !NearArenaCover(c, p.x, p.y, z) ||
                        (teamCount && !AP::HealerTeamSpot(TeamDist(p.x, p.y), TeamDist(bot->GetPositionX(), bot->GetPositionY()))) ||
                        !quiet(p.x, p.y, z)) continue;
                    hides.push_back({p.x, p.y, z, bot->GetDistance(p.x, p.y, z)});
                }
                std::sort(hides.begin(), hides.end(), [](DrinkSpot const& a, DrinkSpot const& b) { return a.length < b.length; });
                int tried = 0;
                for (DrinkSpot const& h : hides)
                {
                    if (++tried > 6) break;
                    PathFinder path(bot); path.calculate(h.x, h.y, h.z);
                    if (!(path.getPathType() & PATHFIND_NORMAL)) continue;
                    float length = 0.f; auto const& route = path.getPath();
                    for (size_t i = 1; i < route.size(); ++i) length += (route[i] - route[i - 1]).length();
                    if (length > h.length * 1.6f + 1.f || !SafeKiteRoute(c, route, true)) continue;
                    out = Decision(); out.move = true; out.x = h.x; out.y = h.y; out.z = h.z; out.holdMs = 1500;
                    out.reason = "pillar_drink=1;role=healer;mana=" + Fmt(mana) + ";lowest_hp=" + Fmt(low ? low->GetHealthPercent() : 100.f) +
                        ";path_yards=" + Fmt(length);
                    return true;
                }
            }
        }
    }
    // Regroup: a healer stranded far from its team (start room) walks back toward the nearest DPS.
    if (c.healer && !pursuer && nearestDps && ai->CanMove() && !bot->hasUnitState(UNIT_STAT_ROOT) &&
        AP::HealerRegroup(bot->GetDistance(nearestDps), UnderMeleePressure(c)) &&
        (!c.mem->lastKite || WorldTimer::getMSTimeDiff(c.mem->lastKite, c.now) >= 2000))
    {
        float const dx = bot->GetPositionX() - nearestDps->GetPositionX(), dy = bot->GetPositionY() - nearestDps->GetPositionY();
        float const len = std::max(0.1f, std::sqrt(dx * dx + dy * dy));
        float const x = nearestDps->GetPositionX() + dx / len * 22.f, y = nearestDps->GetPositionY() + dy / len * 22.f;
        float z = bot->GetMap()->GetHeight(x, y, nearestDps->GetPositionZ() + 4.f);
        if (z <= INVALID_HEIGHT) z = nearestDps->GetPositionZ();
        out = Decision(); out.move = true; out.x = x; out.y = y; out.z = z; out.holdMs = 1500;
        out.reason = "regroup=1;dps=" + std::string(nearestDps->GetName()) + ";dist=" + Fmt(bot->GetDistance(nearestDps)) + ";role=healer";
        return true;
    }
    // Before: if (!threat || distance > (gap ? 26.f : 18.f)) return false;
    // Ranged DPS only step away from actual contact; healers keep the earlier spacing.
    // Before: ... && !NearArenaCover(c, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))
    // and the nearest cover spot won. 23 Oct 2026 (P2, Blade's Edge /8): "near cover" says nothing about
    // who sees the spot; the bot resto stood in the open at 6213,250 seen by Thudio and Kimberley while the
    // human stayed behind one pillar, seen by nobody. Leave a seen spot for the cover spot fewest enemies see.
    int seenHere = 0, castersHere = 0;
    bool nearCoverHere = true, outerHere = false;
    bool const homeCheck = (!pursuer || (!gap && distance > 18.f)) && c.healer && nearestDps && (!low || low->GetHealthPercent() >= 60.f) &&
        !HoldingPosition(ai) && ai->CanMove() && !bot->hasUnitState(UNIT_STAT_ROOT) &&
        (!c.mem->lastCover || WorldTimer::getMSTimeDiff(c.mem->lastCover, c.now) >= 3000) && !RelayPendingTarget(c);
    if (homeCheck)
    {
        nearCoverHere = NearArenaCover(c, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        seenHere = SeenByEnemies(c, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), nullptr, &castersHere);
        // 17 Nov 2026 (P2/P20): the outer wall / start ramp is not a pillar home (Saleriana /12: 100% of the match).
        outerHere = OuterSpot(c, bot->GetPositionX(), bot->GetPositionY());
    }
    // Before: if (homeCheck && (!nearCoverHere || AP::PillarHomeWanted(seenHere, nearCoverHere)))
    if (homeCheck && (!nearCoverHere || AP::PillarHomeWanted(seenHere, nearCoverHere, outerHere)))
    {
        struct CoverSpot { float x, y, z, length, score; int seen; }; std::vector<CoverSpot> cover;
        bool const exposedHere = CasterCcExposed(c, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        std::vector<AP::Point> homes = AP::RingCandidates({bot->GetPositionX(), bot->GetPositionY()}, {4.f, 8.f, 12.f, 18.f}, 16);
        PillarOrbitPoints(bot->GetMap(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), homes);
        // 17 Nov 2026 (P2/P20): from the outer ring the nearest pillar can be 20-30 y away: look farther, and
        // around the nearest DPS (the healer's home is by its team) and that DPS's pillar.
        if (outerHere)
        {
            auto farHomes = AP::RingCandidates({bot->GetPositionX(), bot->GetPositionY()}, {24.f, 30.f}, 16);
            homes.insert(homes.end(), farHomes.begin(), farHomes.end());
            auto team = AP::RingCandidates({nearestDps->GetPositionX(), nearestDps->GetPositionY()}, {6.f, 10.f, 15.f}, 12);
            homes.insert(homes.end(), team.begin(), team.end());
            PillarOrbitPoints(bot->GetMap(), nearestDps->GetPositionX(), nearestDps->GetPositionY(), nearestDps->GetPositionZ(), homes);
        }
        for (AP::Point p : homes)
        {
            float const z = bot->GetMap()->GetHeight(p.x, p.y, bot->GetPositionZ() + 4.f);
            if (z <= INVALID_HEIGHT || std::fabs(z - bot->GetPositionZ()) > 4.f || !HealerDestination(c, p.x, p.y, z) ||
                !AP::HealerTeamSpot(TeamDist(p.x, p.y), TeamDist(bot->GetPositionX(), bot->GetPositionY())) ||
                !NearArenaCover(c, p.x, p.y, z) ||
                !AP::CasterExposureAllowed(CasterCcExposed(c, p.x, p.y, z), exposedHere, low ? low->GetHealthPercent() : 100.f)) continue;
            bool safe = true;
            for (Player* enemy : c.roster.enemies)
                if (IsMeleeClass(enemy) && MeleeStoppedMs(enemy) < 1500 && enemy->GetDistance(p.x, p.y, z) < 12.f) { safe = false; break; }
            if (!safe) continue;
            int casters = 0;
            int const seen = SeenByEnemies(c, p.x, p.y, z, nullptr, &casters);
            float const ring = RingFraction(c, p.x, p.y);
            // Before: if (seenHere > 0 ? seen >= seenHere : seen > 0) continue;
            if (!AP::PillarHomeCandidateAllowed(seen, seenHere, outerHere, AP::OuterRing(ring))) continue;
            float const length = bot->GetDistance(p.x, p.y, z);
            // Before: AP::PillarHomeScore(seen, casters, true, length)
            cover.push_back({p.x, p.y, z, length, AP::PillarHomeScore(seen, casters, true, length, ring), seen});
        }
        std::sort(cover.begin(), cover.end(), [](CoverSpot const& a, CoverSpot const& b) { return a.score > b.score; });
        int tried = 0;
        for (CoverSpot const& spot : cover)
        {
            if (++tried > 4) break;
            PathFinder path(bot); path.calculate(spot.x, spot.y, spot.z);
            if (!(path.getPathType() & PATHFIND_NORMAL)) continue;
            float length = 0.f; auto const& points = path.getPath();
            for (size_t i = 1; i < points.size(); ++i) length += (points[i] - points[i - 1]).length();
            if (length > spot.length * 1.6f + 1.f || !SafeKiteRoute(c, points, true)) continue;
            out = Decision(); out.move = true; out.x = spot.x; out.y = spot.y; out.z = spot.z; out.holdMs = 1200;
            out.reason = "cover_home=1;role=healer;seen=" + std::to_string(seenHere) + "->" + std::to_string(spot.seen) +
                ";casters_here=" + std::to_string(castersHere) + ";near_cover_here=" + (nearCoverHere ? "1" : "0") +
                ";outer_here=" + (outerHere ? "1" : "0") + ";ring=" + Fmt(RingFraction(c, spot.x, spot.y));
            return true;
        }
    }
    // 23 Oct 2026 (P16, Blade's Edge /8): a ranged DPS hugs a pillar or plays deep (out of the enemy healer's
    // sight or > 40 y from it), never the halfway house in the open inside that healer's lane: the enemy rogue
    // and mage stood there, got neither cover nor distance, and the human resto healed them down from its pillar.
    // 9 Nov 2026 (P18, Blade's Edge /17, /18, /19): raised ground the melee needs a ramp to reach comes before
    // the hug/deep choice on the floor; a caster already up there keeps the height (no stance move down).
    if (rangedDps && !ccRun && FindHighGround(c, ai, out)) return true;
    bool const perched = rangedDps && Cfg().highGround && Perched(c);
    // Before: the block below stamped lastStance at evaluation, so the second finder call of the same action
    // (isUseful / Execute) saw "evaluated 0 ms ago" and found nothing: `stance=` never appeared in the log.
    if (rangedDps && !perched && !HoldingPosition(ai) && CachedMoveFresh(c.mem->stanceMove, c.now))
    {
        out = c.mem->stanceMove.d;
        return true;
    }
    // Before: if (rangedDps && (!pursuer || (!ccRun && distance > 10.f)) && !HoldingPosition(ai) && ai->CanMove() &&
    if (rangedDps && !perched && (!pursuer || (!ccRun && distance > 10.f)) && !HoldingPosition(ai) && ai->CanMove() &&
        !bot->hasUnitState(UNIT_STAT_ROOT) && !RelayPendingTarget(c))
    {
        Map* map = bot->GetMap();
        Player* enemyHealer = nullptr;
        for (Player* h : EnemyHealers(c.roster))
            if (!enemyHealer || bot->GetDistance(h) < bot->GetDistance(enemyHealer)) enemyHealer = h;
        auto stanceAt = [&](float x, float y, float z)
        {
            bool const sight = enemyHealer && map->IsInLineOfSight(enemyHealer->GetPositionX(), enemyHealer->GetPositionY(),
                enemyHealer->GetPositionZ() + 2.f, x, y, z + 2.f, false);
            // Before: AP::ClassifyRangedStance(NearArenaCover(c, x, y, z), enemyHealer != nullptr, sight, ...)
            // 17 Nov 2026 (P16/P20): the outer wall is no hug and no deep spot; a caster there moves to a pillar.
            return AP::ClassifyRangedStance(NearArenaCover(c, x, y, z), OuterSpot(c, x, y), enemyHealer != nullptr, sight,
                enemyHealer ? enemyHealer->GetDistance(x, y, z) : 0.f);
        };
        uint32 const since = c.mem->lastStance ? WorldTimer::getMSTimeDiff(c.mem->lastStance, c.now) : 600000u;
        AP::RangedStance const here = since >= 4000 ? stanceAt(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()) :
            AP::RangedStance::Hug;
        if (AP::RangedStanceMoveWanted(here, bot->GetHealthPercent(), since))
        {
            // Throttle the evaluation itself (raycasts), not only accepted moves.
            c.mem->lastStance = c.now;
            Unit* kill = TeamKillTarget(c);
            struct StanceSpot { float x, y, z, score, length; AP::RangedStance stance; };
            std::vector<StanceSpot> spots;
            // Before: {6.f, 11.f, 17.f}. 17 Nov 2026 (P20): from the outer wall the pillar can be ~24 y away.
            for (AP::Point p : AP::RingCandidates({bot->GetPositionX(), bot->GetPositionY()}, {6.f, 11.f, 17.f, 24.f}, 12))
            {
                float const z = map->GetHeight(p.x, p.y, bot->GetPositionZ() + 4.f);
                if (z <= INVALID_HEIGHT || std::fabs(z - bot->GetPositionZ()) > 4.f || !DpsDestination(c, p.x, p.y, z)) continue;
                bool safe = true;
                for (Player* enemy : c.roster.enemies)
                    if (IsMeleeClass(enemy) && MeleeStoppedMs(enemy) < 1500 && enemy->GetDistance(p.x, p.y, z) < 10.f) { safe = false; break; }
                if (!safe) continue;
                AP::RangedStance const stance = stanceAt(p.x, p.y, z);
                if (stance == AP::RangedStance::Halfway) continue;
                bool const castable = kill && kill->GetDistance(p.x, p.y, z) <= 36.f &&
                    map->IsInLineOfSight(p.x, p.y, z + 2.f, kill->GetPositionX(), kill->GetPositionY(), kill->GetPositionZ() + 2.f, false);
                float const length = bot->GetDistance(p.x, p.y, z);
                // Before: AP::RangedStanceSpotScore(stance, castable, SeenByEnemies(c, p.x, p.y, z), length)
                spots.push_back({p.x, p.y, z, AP::RangedStanceSpotScore(stance, castable, SeenByEnemies(c, p.x, p.y, z), length) -
                    AP::OuterRingPenalty(RingFraction(c, p.x, p.y)), length, stance});
            }
            std::sort(spots.begin(), spots.end(), [](StanceSpot const& a, StanceSpot const& b) { return a.score > b.score; });
            int tried = 0;
            for (StanceSpot const& s : spots)
            {
                if (++tried > 4) break;
                PathFinder path(bot); path.calculate(s.x, s.y, s.z);
                if (!(path.getPathType() & PATHFIND_NORMAL)) continue;
                float length = 0.f; auto const& points = path.getPath();
                for (size_t i = 1; i < points.size(); ++i) length += (points[i] - points[i - 1]).length();
                if (length > s.length * 1.6f + 1.f || !SafeKiteRoute(c, points, false)) continue;
                out = Decision(); out.move = true; out.x = s.x; out.y = s.y; out.z = s.z; out.holdMs = 1200;
                // Before: ";from=halfway;enemy_healer=". 17 Nov 2026: "from=outer" when leaving the outer ring.
                out.reason = std::string("stance=") + AP::RangedStanceName(s.stance) +
                    (OuterSpot(c, bot->GetPositionX(), bot->GetPositionY()) ? ";from=outer" : ";from=halfway") + ";enemy_healer=" + Name(enemyHealer) +
                    ";kill_target=" + Name(kill) + ";score=" + Fmt(s.score) + ";path_yards=" + Fmt(length) + ";role=dps";
                StoreMove(c.mem->stanceMove, out, c.now);
                return true;
            }
        }
    }
    if (!pursuer) return false;
    // A controlled off-target melee is an offensive window once a healthy mage has space.
    // Repeated cc_run movement at relevance 64 otherwise starves sight recovery / damage at 32.
    if (rangedDps && bot->getClass() == CLASS_MAGE && ccRun && bot->GetHealthPercent() >= 70.f && bot->GetDistance(held) >= 12.f)
    {
        Unit* kill = TeamKillTarget(c);
        uint32 const frostbolt = SpellIdFor(ai, "frostbolt");
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(frostbolt);
        uint32 const castMs = info ? EffectiveCastMs(bot, info) : 0;
        if (info && kill && kill != held && !ImmuneAll().On(kill) && !CcByUs(c.bot, c.roster, kill) &&
            HealersLockedMs(c.roster) > castMs + 400 && AP::SafeControlCast(castMs, EarliestMeleeArrival(c))) return false;
    }
    // Before: if (!ccRun && distance > (rangedDps ? 10.f : (gap ? 26.f : 18.f))) return false;
    // 9 Nov 2026 (P17 ebb, session 17942561643281854): the bot warlocks only stepped away at 10 y, straight
    // back across open floor, and were in the melee's sight 100% of the time it was within 15 y (0 sight
    // breaks in four matches); the user's warlock gave ground from ~15 y and put the pillar between them.
    bool const dance = rangedDps && Cfg().pillarDance;
    bool const targeted = threat && threat->GetVictim() == bot;
    float const ebbStart = !rangedDps ? (gap ? 26.f : 18.f) :
        (dance ? AP::RangedEbbStart(targeted, gap, threat && threat->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED)) : 10.f);
    if (!ccRun && distance > ebbStart) return false;
    // The pillar is already between us and the pursuer is still coming round: stand and cast (flow).
    if (dance && !ccRun && threat && AP::RangedEbbHold(!bot->IsWithinLOSInMap(threat), distance)) return false;
    // Before: if (c.mem->lastKite && WorldTimer::getMSTimeDiff(c.mem->lastKite, c.now) < 1200) return false;
    // Every healer in melee contact keeps moving: re-plan every 0.7 s instead of 1.2 s.
    bool const druidRun = c.healer && distance <= 8.f;
    uint32 const replanMs = druidRun ? 700u : (ccRun ? 900u : 1200u);
    if (c.mem->lastKite && WorldTimer::getMSTimeDiff(c.mem->lastKite, c.now) < replanMs) return false;
    float const pursuerDistance = bot->GetDistance(pursuer);
    std::string const why = "enemy=" + std::string(pursuer->GetName()) + ";dist=" + Fmt(pursuerDistance) +
        ";gap_ready=" + (GapReady(pursuer, bot) ? "1" : "0") + ";gap_approach=" + (gap ? "1" : "0") +
        ";enemy_combat=" + (pursuer->IsInCombat() ? "1" : "0") +
        ";ally=" + Name(other) + ";ally_hp=" + Fmt(other ? other->GetHealthPercent() : 100.f) +
        ";role=" + (c.healer ? "healer" : "dps") + ";cc_run=" + (ccRun ? "1;cc_ms=" + std::to_string(heldMs) : std::string("0"));
    auto tool = [&](char const* name, bool onlyInstant = false) -> bool
    {
        if (c.now < c.mem->escapeHealUntil && (!strcmp(name, "ghost wolf") || !strcmp(name, "travel form") ||
            !strcmp(name, "dire bear form") || !strcmp(name, "bear form"))) return false;
        ShapeshiftForm const current=bot->GetShapeshiftForm();
        if ((!strcmp(name,"dire bear form") && current==FORM_DIREBEAR) || (!strcmp(name,"bear form") && current==FORM_BEAR) ||
            (!strcmp(name,"travel form") && current==FORM_TRAVEL) || (!strcmp(name,"ghost wolf") && current==FORM_GHOSTWOLF)) return false;
        uint32 const id = SpellIdFor(ai, name);
        if (!id || !bot->HasSpell(id) || !bot->IsSpellReady(id) ||
            (onlyInstant && !InstantSpell(bot, id)) || !SafeHealerCast(c, id) ||
            !ai->CanCastSpell(id, bot, 0, true)) return false;
        out = Decision(); FillCast(out, name, id, bot, bot); out.reason = why;
        return true;
    };
    bool const slowed = bot->hasUnitState(UNIT_STAT_ROOT) || bot->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED);
    static AuraGroup const freedom{"blessing of freedom"};
    if (c.healer && !ccRun && bot->getClass() == CLASS_PALADIN && slowed && !freedom.On(bot) && tool("blessing of freedom")) return true;
    // Bear absorbs contact damage while HoTs tick; travel/wolf provide speed only
    // when castable on this map and the teammate can spare a healing GCD.
    bool const canShift = !urgent && bot->GetHealthPercent() >= 55.f && (!other || other->GetHealthPercent() >= 70.f) &&
        (!c.mem->escapeFormSince || WorldTimer::getMSTimeDiff(c.mem->escapeFormSince, c.now) >= 6000);
    // Before:
    // if (!form && canShift && bot->getClass() == CLASS_DRUID)
    // {
    //     if (distance <= 8.f || gap)
    //     {
    //         if (tool("dire bear form") || tool("bear form")) return true;
    //     }
    //     else if (tool("travel form")) return true;
    // }
    // 19 Oct 2026: the druid stayed in caster form with a warrior at 2-5 yards because the
    // shared gate required the other teammate >= 70% and six seconds between forms.
    // Bear is the druid's contact answer whenever its teammate can spare it (>= 50%).
    // 19 Oct 2026 (third review): snared/rooted resto druid with the melee on it shifts to clear
    // the snare and runs for cover; the team snares/peels. Bear is preferred in contact.
    // Before: ... && bot->GetShapeshiftForm() != FORM_TRAVEL) ... tool("travel form") || tool("dire bear form") || tool("bear form")
    // Fourth review: a snared Travel Form shifts into bear (also clears the snare), any other
    // state into Travel Form first.
    bool const threatTargetsMe = threat && TargetedByEnemy(c, threat, bot);
    bool const canMoveEscape = ai->CanMove() && !bot->IsStunned();
    if (c.healer && !ccRun && threat && slowed && bot->getClass() == CLASS_DRUID)
    {
        uint32 const sinceForm = c.mem->escapeFormSince ? WorldTimer::getMSTimeDiff(c.mem->escapeFormSince, c.now) : 600000u;
        bool const inTravel = bot->GetShapeshiftForm() == FORM_TRAVEL;
        bool const inBear = bot->GetShapeshiftForm() == FORM_BEAR || bot->GetShapeshiftForm() == FORM_DIREBEAR;
        // 10 Nov 2026: prefer Travel Form (+40% speed) to break snares/roots and orbit the pillar;
        // if already snared in Travel Form, cancel form so the next tick immediately re-enters Travel Form.
        if (AP::DruidSnareBreak(true, distance, threatTargetsMe, other ? other->GetHealthPercent() : 100.f, sinceForm))
        {
            if (inTravel)
            {
                out = Decision(); out.cancelForm = true; out.reason = "snare_reshift=1"; return true;
            }
            if (!inBear && (tool("travel form") || tool("dire bear form") || tool("bear form")))
            {
                out.reason += ";snare_break=1";
                return true;
            }
            if (inBear && AP::DruidSnareReshift(inBear, distance))
            {
                if (tool("travel form")) { out.reason += ";snare_break=1"; return true; }
                out = Decision(); out.cancelForm = true; out.reason = "snare_reshift=1"; return true;
            }
        }
    }
    // 10 Nov 2026: shift to Travel Form (+40% speed) whenever a melee pursues the resto druid within 25 y
    // (including contact <= 8 y) so the druid runs away and orbits the pillar instead of sitting in melee.
    if (c.healer && !ccRun && !form && threat && bot->getClass() == CLASS_DRUID)
    {
        uint32 const sinceForm = c.mem->escapeFormSince ? WorldTimer::getMSTimeDiff(c.mem->escapeFormSince, c.now) : 600000u;
        if ((AP::DruidTravelWanted(distance, threatTargetsMe, canMoveEscape, bot->GetHealthPercent(),
                other ? other->GetHealthPercent() : 100.f, sinceForm, false) ||
             AP::DruidTravelEarly(distance, threatTargetsMe, other ? other->GetHealthPercent() : 100.f, sinceForm)) &&
            tool("travel form"))
        {
            out.reason += ";travel_early=1";
            return true;
        }
    }
    if ((!form || bot->GetShapeshiftForm() == FORM_TRAVEL) && !ccRun && c.healer && bot->getClass() == CLASS_DRUID)
    {
        uint32 const sinceForm = c.mem->escapeFormSince ? WorldTimer::getMSTimeDiff(c.mem->escapeFormSince, c.now) : 600000u;
        bool const wantTravel = AP::DruidTravelWanted(distance, threatTargetsMe, canMoveEscape, bot->GetHealthPercent(),
            other ? other->GetHealthPercent() : 100.f, sinceForm, bot->GetShapeshiftForm() == FORM_TRAVEL);
        if (!wantTravel && AP::DruidBearForContact(distance, threatTargetsMe, gap,
                other ? other->GetHealthPercent() : 100.f, sinceForm))
        {
            if (tool("dire bear form") || tool("bear form")) return true;
        }
        else if (!form && (wantTravel || (canShift && distance > 8.f && !gap)) && tool("travel form")) return true;
    }
    if (!form && c.healer && bot->getClass() == CLASS_SHAMAN &&
        AP::EnterHealerWolf(other ? other->GetHealthPercent() : 100.f, formAge) && tool("ghost wolf"))
    { out.reason += ";wolf_escape=1"; return true; }
    // Before: if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT) || (urgent && bot->getClass() != CLASS_DRUID)) return false;
    // Before: if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT) || (c.healer && other && other->GetHealthPercent() < 40.f)) return false;
    // 23 Oct 2026 (P3, /8): the druid's escape spots keep the low ally's lane (HealerDestination) and its HoTs are instant.
    if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT) ||
        (c.healer && other && !AP::HealerKeepsMoving(bot->getClass() == CLASS_DRUID, other->GetHealthPercent(), 100.f))) return false;
    Unit* const killTarget = rangedDps ? TeamKillTarget(c) : nullptr;
    bool const healerLockWindow = rangedDps && HealersLockedMs(c.roster) >= 1500;
    auto destOk = [&](float x, float y, float z) -> bool
    {
        return c.healer ? HealerDestination(c, x, y, z) : DpsDestination(c, x, y, z);
    };

    float const bz = bot->GetPositionZ();
    // 9 Nov 2026 (P18 drop, Blade's Edge /18 t=33 and /19 t=47): the user left the bridge by stepping off its
    // edge (z 11.2 -> 3.0 between two samples), not by running the ramp with the melee behind him. A caster
    // with a free melee on its own level within 14 y takes the best checked drop: the pursuer has to follow
    // down or go round. Every leg is ray-checked and walked as a native path (no jump spline, Lessons L3).
    if (rangedDps && Cfg().highGround && threat && !ccRun &&
        AP::CasterDropWanted(true, std::fabs(threat->GetPositionZ() - bz) < AP::HIGH_GROUND_MIN_RISE, distance))
    {
        float bestScore = -1000.f, bestDrop = 0.f;
        G3D::Vector3 bestEdge, bestAir, bestLanding;
        for (int i = 0; i < 16; ++i)
        {
            float const a = float(i) * M_PI_F / 8.f;
            G3D::Vector3 edge, air, landing; float drop = 0.f;
            if (!FindDropLeg(c, std::cos(a), std::sin(a), edge, air, landing, drop)) continue;
            // With a melee on the caster up here, healer range at the landing is enough (sight is recovered by P4).
            if (Player* healer = OwnHealer(c))
                if (!AP::DpsLaneRangeOk(healer->GetDistance(landing.x, landing.y, landing.z))) continue;
            // Not toward the pursuer: the edge must be no nearer to it than we are.
            if (threat->GetDistance(edge.x, edge.y, edge.z) + 1.f < distance) continue;
            float const score = std::min(threat->GetDistance(landing.x, landing.y, landing.z), 30.f) -
                0.5f * bot->GetDistance(edge.x, edge.y, edge.z);
            if (score > bestScore) { bestScore = score; bestEdge = edge; bestAir = air; bestLanding = landing; bestDrop = drop; }
        }
        if (bestScore > -1000.f)
        {
            FillDrop(out, bestEdge, bestAir, bestLanding);
            out.reason = why + ";drop=1;drop_yards=" + Fmt(bestDrop) + ";edge=" + Fmt(bestEdge.x) + "," + Fmt(bestEdge.y) + "," + Fmt(bestEdge.z) +
                ";score=" + Fmt(bestScore);
            return true;
        }
    }
    struct Spot { float x, y, z, score, length; bool hidden, nearCover; float allyBonus, orbit; };
    std::vector<Spot> spots;
    int missFloor = 0, missLane = 0, missTeam = 0, missStep = 0, missPath = 0;
    // Before: RingCandidates(..., {4.f, 7.f}, 16). A druid in contact runs longer legs (to
    // 13 y) so a 4-yard step does not end back inside the warrior's swing range.
    // CC window: long legs (6/10/14 y) while the pursuer cannot follow.
    // Travel Form (+40% speed) runs the longest legs, for cover behind a pillar.
    std::vector<float> const radii = (bot->GetShapeshiftForm() == FORM_TRAVEL || bot->GetShapeshiftForm() == FORM_GHOSTWOLF) ? std::vector<float>{8.f, 13.f, 18.f} :
        ccRun ? std::vector<float>{6.f, 10.f, 14.f} :
        (druidRun || rangedDps) ? std::vector<float>{5.f, 9.f, 13.f} : std::vector<float>{4.f, 7.f};
    std::vector<AP::Point> candidates = AP::RingCandidates({bot->GetPositionX(), bot->GetPositionY()}, radii, 16);
    // 25 Oct 2026 (P3, Nagrand /7): hug points around the nearest pillar, as the human rogue circled it.
    // Before: if (c.healer) PillarOrbitPoints(...). 6 Nov 2026: ranged DPS being chased orbit too.
    if (c.healer || rangedDps) PillarOrbitPoints(bot->GetMap(), bot->GetPositionX(), bot->GetPositionY(), bz, candidates);
    // 6 Nov 2026 (P3, Blade's Edge /8): the human rogue kept the pillar between himself and the Arms warrior
    // (no sight 46% of the time) and reversed whenever the warrior cut round ahead of him.
    float pillarX = 0.f, pillarY = 0.f, pillarR = 0.f;
    bool const orbiting = (c.healer || rangedDps) &&
        PillarCentre(bot->GetMap(), bot->GetPositionX(), bot->GetPositionY(), bz, 14.f, pillarX, pillarY, pillarR) &&
        pursuer->GetDistance2d(pillarX, pillarY) <= pillarR + 14.f;
    float const botOrbitAngle = std::atan2(bot->GetPositionY() - pillarY, bot->GetPositionX() - pillarX);
    float const pursuerOrbitAngle = std::atan2(pursuer->GetPositionY() - pillarY, pursuer->GetPositionX() - pillarX);
    float const minStepYards = AP::KiteStepMinYards(
        bot->GetShapeshiftForm() == FORM_TRAVEL || bot->GetShapeshiftForm() == FORM_GHOSTWOLF, distance <= 8.f);
    for (AP::Point p : candidates)
    {
        float const z = bot->GetMap()->GetHeight(p.x, p.y, bz + 4.f);
        // Before: ... || !HealerDestination(c, p.x, p.y, z)) continue;
        // 10 Nov 2026: reject pillar bases/ledges (|z - bz| > 2.5 or closed in) and tiny < minStepYards steps.
        if (z <= INVALID_HEIGHT || std::fabs(z - bz) > 2.5f || !OpenFloor(bot->GetMap(), p.x, p.y, z) ||
            EnclosedRays(bot->GetMap(), p.x, p.y, z, 2.0f) > 6) { ++missFloor; continue; }
        float const length = bot->GetDistance(p.x, p.y, z);
        if (length < minStepYards) { ++missStep; continue; }
        if (!destOk(p.x, p.y, z)) { ++missLane; continue; }
        float separation = 999.f;
        // Before: if (IsMeleeClass(e) && MeleeStoppedMs(e) < 1500) separation = ...
        // A controlled pursuer still counts: the point of a CC window is to get away from it.
        for (Player* e : c.roster.enemies)
            if (IsMeleeClass(e) && (MeleeStoppedMs(e) < 1500 || e == pursuer)) separation = std::min(separation, e->GetDistance(p.x, p.y, z));
        // Fourth review: healers orbit the pillar near their team instead of fleeing to the start.
        if (c.healer && teamCount && !AP::HealerTeamSpot(TeamDist(p.x, p.y), TeamDist(bot->GetPositionX(), bot->GetPositionY()))) { ++missTeam; continue; }
        bool const hidden = !bot->GetMap()->IsInLineOfSight(pursuer->GetPositionX(), pursuer->GetPositionY(),
            pursuer->GetPositionZ() + 2.f, p.x, p.y, z + 2.f, false);
        bool const nearCover = c.healer && NearArenaCover(c, p.x, p.y, z);
        // 23 Oct 2026 (P2/P3, Nagrand /7): a gap-ready warrior 21-25 y away is answered at the pillar, not in the open.
        if (c.healer && !AP::FarPursuerSpotAllowed(pursuerDistance, hidden, nearCover)) { ++missStep; continue; }
        float allyBonus = 0.f;
        if (c.healer && IsMeleeClass(pursuer))
            for (Player* a : c.roster.allies)
                if (a != bot && IsMeleeClass(a) && a->IsAlive() && ControlRemainingMs(a, false) <= 500)
                {
                    allyBonus = std::max(allyBonus, AP::FriendlyMeleeKiteBonus(a->GetDistance(p.x, p.y, z), a->hasUnitState(UNIT_STAT_ROOT)));
                    // 23 Oct 2026 (P3/P9, /7): also run toward a free melee up to 20 y away so it can peel.
                    allyBonus = std::max(allyBonus, AP::FriendlyMeleeKiteBonusFar(a->GetDistance(p.x, p.y, z), bot->GetDistance(a),
                        a->hasUnitState(UNIT_STAT_ROOT)));
                }
        // Before: !AP::HealerEscapeStep(pursuerDistance, separation, hidden, nearCover)
        // Before (ranged DPS): ... : separation < pursuerDistance + 1.f) { ++missStep; continue; }
        // 9 Nov 2026 (P17): a step that puts the pillar between the caster and its pursuer need not open distance.
        if (c.healer ? !AP::HealerEscapeStep(pursuerDistance, separation, hidden, nearCover || allyBonus > 0.f) :
            (dance ? !AP::RangedEbbStep(pursuerDistance, separation, hidden) : separation < pursuerDistance + 1.f)) { ++missStep; continue; }
        // Between 10 y and the earlier ebb start only a step that hides the caster is taken; in the open it casts on.
        if (dance && !ccRun && !AP::EarlyEbbStepAllowed(pursuerDistance, hidden)) { ++missStep; continue; }
        // Tangential cover legs must compete with running straight into open space.
        // Before: ... + (hidden ? ((gap || ccRun || c.healer) ? 16.f : 6.f) : 0.f) - length * 0.3f;
        float score = std::min(separation, 30.f) +
            (hidden ? (dance ? AP::KiteHiddenBonus(c.healer, gap || ccRun) : ((gap || ccRun || c.healer) ? 16.f : 6.f)) : 0.f) - length * 0.3f;
        float orbit = 0.f;
        // 17 Nov 2026 (P2/P20): kite toward the pillars, not into the outer wall (half weight: escape comes first).
        float const ring = RingFraction(c, p.x, p.y);
        score -= 0.5f * AP::OuterRingPenalty(ring);
        if (c.healer)
        {
            if (nearCover) orbit = AP::PillarOrbitBonus(PillarSurfaceYards(bot->GetMap(), p.x, p.y, z), hidden);
            // Before: score += (nearCover ? 18.f : 0.f) + allyBonus + orbit;
            score += AP::KiteCoverBonus(nearCover, AP::OuterRing(ring)) + allyBonus + orbit;
            // 23 Oct 2026 (P2, /8): every other free enemy that can see the spot can CC or train it there.
            score -= 4.f * float(SeenByEnemies(c, p.x, p.y, z, pursuer));
            if (teamCount) score -= std::max(0.f, TeamDist(p.x, p.y) - 20.f) * 0.5f;
        }
        bool intoPursuer = false;
        if (orbiting)
        {
            float const spotAngle = std::atan2(p.y - pillarY, p.x - pillarX);
            float const apart = std::fabs(AP::AngleDiff(spotAngle, pursuerOrbitAngle)) * 57.2957795f;
            orbit += AP::PillarShadowBonus(apart);
            score += AP::PillarShadowBonus(apart);
            intoPursuer = AP::OrbitHeadsIntoPursuer(botOrbitAngle, spotAngle, pursuerOrbitAngle);
            if (intoPursuer) score -= 6.f;
        }
        // Before: if (c.healer). 9 Nov 2026 (P17): a dancing caster keeps its heading round the pillar too.
        if (c.healer || dance)
        {
            float const hx = c.mem->kiteX - bot->GetPositionX(), hy = c.mem->kiteY - bot->GetPositionY();
            float const heading = std::sqrt(hx * hx + hy * hy);
            // Keep the accepted heading, unless the pursuer has cut round the pillar ahead (reverse instead).
            if (!intoPursuer && c.mem->lastKite && WorldTimer::getMSTimeDiff(c.mem->lastKite, c.now) < 2500 && heading > 1.f)
                score += 3.f * (hx * (p.x - bot->GetPositionX()) + hy * (p.y - bot->GetPositionY())) / (heading * std::max(1.f, length));
        }
        // A controlled healer is a damage opportunity: keep a firing lane while spacing.
        bool const targetCastable = killTarget && killTarget->GetDistance(p.x, p.y, z) <= 36.f &&
            bot->GetMap()->IsInLineOfSight(p.x, p.y, z + 2.f, killTarget->GetPositionX(), killTarget->GetPositionY(),
                killTarget->GetPositionZ() + 2.f, false);
        score += AP::RangedKiteSightBonus(targetCastable, healerLockWindow, bot->GetHealthPercent());
        spots.push_back({p.x, p.y, z, score, length, hidden, nearCover, allyBonus, orbit});
    }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
    int tried = 0, noPathStarts = 0;
    for (Spot const& s : spots)
    {
        // Before: if (++tried > 4) break;  23 Oct 2026 (Nagrand /7 kite_miss): the four best spots all failed the path check.
        // 10 Nov 2026: try up to 16 spots and allow curved pillar paths up to 2.2x straight distance.
        if (++tried > 16) break;
        PathFinder path(bot); path.calculate(s.x, s.y, s.z);
        // Before: if (!(path.getPathType() & PATHFIND_NORMAL)) { ++missPath; continue; }
        if (!(path.getPathType() & PATHFIND_NORMAL)) { ++missPath; if (path.getPathType() & PATHFIND_NOPATH) ++noPathStarts; continue; }
        float length = 0.f;
        auto const& points = path.getPath();
        for (size_t i = 1; i < points.size(); ++i) length += (points[i] - points[i - 1]).length();
        if (length > s.length * 2.2f + 3.f || !SafeKiteRoute(c, points, false)) { ++missPath; continue; }
        out = Decision(); out.move = true; out.x = s.x; out.y = s.y; out.z = s.z; out.holdMs = 1200;
        out.reason = why + ";pillar_cover=" + (s.hidden ? "1" : "0") + ";near_cover=" + (s.nearCover ? "1" : "0") +
            ";ally_melee=" + Fmt(s.allyBonus) + ";orbit=" + Fmt(s.orbit) +
            ";escape_form=" + std::to_string(uint32(bot->GetShapeshiftForm())) + ";path_yards=" + Fmt(length);
        return true;
    }
    // 7 Nov 2026 (P3, Blade's Edge 17940495014351317/7, Lessons L4) & 10 Nov 2026 (Joannie /8, Keelestra /9):
    // when every tried navmesh path failed (either PATHFIND_NOPATH or blocked around a pillar base), take the
    // best straight, walkable, safe tangential leg with a native MovePoint instead of standing still.
    if (missPath > 0)
    {
        Map* const map = bot->GetMap();
        float const floorHere = map->GetHeight(bot->GetPositionX(), bot->GetPositionY(), bz + 3.f);
        float const startZ = (floorHere > INVALID_HEIGHT && AP::BelowFloor(bz, floorHere)) ? floorHere : bz;
        int straightTried = 0;
        for (Spot const& s : spots)
        {
            if (++straightTried > 24) break;
            Movement::PointsArray leg;
            leg.push_back(Vector3(bot->GetPositionX(), bot->GetPositionY(), startZ));
            leg.push_back(Vector3(s.x, s.y, s.z));
            bool const legSafe = SafeKiteRoute(c, leg, false);
            if (!AP::KiteDirectFallback(missPath, noPathStarts, legSafe) &&
                !AP::KitePillarDirectFallback(missPath, legSafe)) continue;
            out = Decision(); out.move = true; out.direct = true; out.x = s.x; out.y = s.y; out.z = s.z; out.holdMs = 1200;
            out.reason = why + ";direct=1;no_path_starts=" + std::to_string(noPathStarts) + ";pillar_cover=" +
                (s.hidden ? "1" : "0") + ";near_cover=" + (s.nearCover ? "1" : "0") + ";path_yards=" + Fmt(s.length);
            return true;
        }
    }
    // 23 Oct 2026 (P15, /8 t=12-21): the bot resto stood still under Thudio with no kite record. Say why, every 3 s.
    if (c.healer && (!c.mem->lastKiteMiss || WorldTimer::getMSTimeDiff(c.mem->lastKiteMiss, c.now) >= 3000))
    {
        c.mem->lastKiteMiss = c.now;
        Log(ai, "kite_miss", why + ";spots=" + std::to_string(spots.size()) + ";miss_floor=" + std::to_string(missFloor) +
            ";miss_lane=" + std::to_string(missLane) + ";miss_team=" + std::to_string(missTeam) +
            ";miss_step=" + std::to_string(missStep) + ";miss_path=" + std::to_string(missPath));
    }
    return false;
}

// ---------------------------------------------------- defensives & breaks
bool ArenaBrain::FindDefensive(PlayerbotAI* ai, Decision& out)
{
    if (FindManaBurnDefense(ai, out)) return true;
    Ctx c;
    if (!Cfg().defensives || !MakeCtx(ai, c)) return false;
    if (WorldTimer::getMSTimeDiff(c.mem->lastDefensive, c.now) < 1500 && c.mem->lastDefensive) return false;
    Player* bot = c.bot;
    float const hp = bot->GetHealthPercent();
    float const low = c.prof.defensiveHpPct;
    int meleeOnMe = 0, castersOnMe = 0;
    for (Player* e : c.roster.enemies)
    {
        bool onMe = TargetedByEnemy(c, e, bot);
        EnemyCast cast;
        if (ReadCast(bot, c.roster, e, cast) && cast.target == bot) onMe = true;
        if (!onMe) continue;
        if (IsMeleeClass(e) && e->GetDistance(bot) <= 6.f) ++meleeOnMe;
        else if (!IsMeleeClass(e)) ++castersOnMe;
    }
    bool const attacked = meleeOnMe + castersOnMe > 0;
    bool const covered = ImmuneAll().On(bot) || Defensive().On(bot);

    auto pick = [&](uint32 mask, Unit* target, char const* why) -> bool
    {
        for (ArenaSpell const& s : SPELLS)
        {
            if (!(s.use & mask)) continue;
            uint32 id = 0;
            if (!Ready(ai, s, target, id)) continue;
            // Vanish/Feign Death only as a last resort; Lay on Hands is a 15% button.
            if ((!strcmp(s.name, "vanish") || !strcmp(s.name, "feign death") || !strcmp(s.name, "lay on hands")) &&
                target->GetHealthPercent() > std::min(low, 18.f))
                continue;
            if (!strcmp(s.name, "blink") && !(mask & (U_BREAK_ROOT | U_BREAK_STUN)) && meleeOnMe == 0) continue;
            Decision d;
            FillCast(d, s.name, id, target, bot);
            if (target == bot) d.target = 0;
            d.reason = std::string(why) + ";hp=" + Fmt(target->GetHealthPercent()) + ";melee_on_me=" + std::to_string(meleeOnMe) +
                ";casters_on_me=" + std::to_string(castersOnMe);
            out = d;
            return true;
        }
        return false;
    };

    // Breaks first: a feared/rooted bot is doing nothing for its team.
    if (bot->isFeared() && pick(U_BREAK_FEAR, bot, "break_fear")) return true;
    if (bot->hasUnitState(UNIT_STAT_ROOT) && !bot->IsStunned() && (meleeOnMe || IsMeleeClass(bot)) && pick(U_BREAK_ROOT, bot, "break_root")) return true;
    if (bot->IsStunned() && hp <= low + 15.f && attacked && pick(U_BREAK_STUN, bot, "break_stun")) return true;

    /* Before 10 Nov 2026: this response was inside the ordinary defensive throttle and excluded own casts.
    // 25 Oct 2026 (P3, Ruins 17929283304905103/6): Kari burned Weezhe 100% -> 14% mana in 40 s. A druid
    // answers a Mana Burn / Drain Mana on it with a form: power burn and mana leech need power type mana.
    if (bot->getClass() == CLASS_DRUID && bot->GetPowerType() == POWER_MANA && !bot->IsNonMeleeSpellCasted(false))
    {
        Player* burner = nullptr;
        uint32 burnMs = 0;
        for (Player* e : c.roster.enemies)
        {
            EnemyCast ec;
            if (ReadCast(bot, c.roster, e, ec) && ec.target == bot && ManaBurnSpell(ec.spell->m_spellInfo))
            { burner = e; burnMs = ec.channel ? 2000u : ec.remaining; }
        }
        Player* lowAlly = LowestAlly(c.roster);
        if (burner && AP::DruidManaBurnShift(true, burnMs, lowAlly ? lowAlly->GetHealthPercent() : 100.f, true))
        {
            bool contact = false;
            for (Player* e : c.roster.enemies)
                if (IsMeleeClass(e) && e->GetDistance(bot) <= 8.f && MeleeStoppedMs(e) < 1500) contact = true;
            // Cat is not an escape form, so the kite does not cancel it before the burn lands.
            char const* const order[3] = {contact ? "dire bear form" : "cat form", contact ? "bear form" : "dire bear form",
                contact ? "cat form" : "bear form"};
            for (char const* form : order)
            {
                ArenaSpell const s{form, CLASS_DRUID, 0, 0, false}; uint32 id = 0;
                if (!Ready(ai, s, bot, id)) continue;
                out = Decision(); FillCast(out, form, id, bot, bot); out.target = 0;
                out.reason = "mana_burn_shift=1;caster=" + std::string(burner->GetName()) + ";remaining_ms=" + std::to_string(burnMs) +
                    ";mana=" + Fmt(100.f * bot->GetPower(POWER_MANA) / std::max(1u, bot->GetMaxPower(POWER_MANA)));
                return true;
            }
        }
    }

    */
    if (!covered && attacked)
    {
        if (hp <= low && pick(U_DEF_LOW, bot, "self_low")) return true;
        if (meleeOnMe && hp <= low + 15.f && pick(U_DEF_MELEE, bot, "vs_melee")) return true;
        if (castersOnMe && hp <= low + 15.f && pick(U_DEF_MAGIC, bot, "vs_magic")) return true;
    }

    // Externals on teammates.
    for (Player* a : c.roster.allies)
    {
        if (a == bot || a->GetHealthPercent() > c.prof.externalHpPct + 10.f) continue;
        if (ImmuneAll().On(a) || Defensive().On(a) || ImmunePhysical().On(a)) continue;
        bool meleeOnAlly = false, attackedAlly = false;
        for (Player* e : c.roster.enemies)
            if (e->GetVictim() == a) { attackedAlly = true; if (IsMeleeClass(e)) meleeOnAlly = true; }
        if (!attackedAlly) continue;
        if (meleeOnAlly && a->GetHealthPercent() <= c.prof.externalHpPct + 10.f && pick(U_EXTERNAL_MELEE, a, "external_vs_melee")) return true;
        if (a->GetHealthPercent() <= c.prof.externalHpPct && pick(U_EXTERNAL, a, "external")) return true;
    }
    return false;
}

bool ArenaBrain::FindManaBurnDefense(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!Cfg().defensives || !MakeCtx(ai, c) || c.bot->getClass() != CLASS_DRUID ||
        c.bot->GetPowerType() != POWER_MANA) return false;
    Player* lowest = LowestAlly(c.roster);
    for (Player* enemy : c.roster.enemies)
    {
        EnemyCast burn;
        if (!enemy->IsWithinLOSInMap(c.bot) || !ReadCast(c.bot, c.roster, enemy, burn) ||
            burn.target != c.bot || !ManaBurnSpell(burn.spell->m_spellInfo) ||
            !AP::DruidManaBurnShift(true, burn.channel ? 2000u : burn.remaining,
                lowest ? lowest->GetHealthPercent() : 100.f, true)) continue;
        // Prefer armor and rage for Bash/Feral Charge; Cat remains a low-cost fallback.
        for (char const* form : {"dire bear form", "bear form", "cat form"})
        {
            ArenaSpell const spell{form, CLASS_DRUID, 0, 0, false}; uint32 id = 0;
            if (!Ready(ai, spell, c.bot, id)) continue;
            out = Decision(); FillCast(out, form, id, c.bot, c.bot); out.target = 0;
            out.reason = "mana_burn_shift=1;caster=" + std::string(enemy->GetName()) +
                ";remaining_ms=" + std::to_string(burn.remaining);
            return true;
        }
    }
    return false;
}

bool ArenaBrain::PetAttackAllowed(PlayerbotAI* ai, Unit* target)
{
    if (!Active(ai) || ai->IsRealPlayer() || ai->GetBot()->getClass() != CLASS_WARLOCK) return true;
    Ctx c;
    if (!MakeCtx(ai, c) || !target || c.mem->petRecalling || !AttackableEnemy(ai, target)) return false;
    return c.bot->GetDistance(target) <= 30.f && c.bot->IsWithinLOSInMap(target);
}

// ------------------------------------------------------------- trinket
bool ArenaBrain::IsPvpTrinket(ItemPrototype const* proto)
{
    if (!proto) return false;
    for (int i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
    {
        uint32 const id = proto->Spells[i].SpellId;
        if (!id) continue;
        if (id == 42292) return true;
        if (SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id))
        {
            std::string name = info->SpellName[0];
            strToLower(name);
            if (name == "pvp trinket") return true;
        }
    }
    return false;
}

bool ArenaBrain::FindTrinket(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!Cfg().trinket || !MakeCtx(ai, c) || !c.prof.trinketEnabled) return false;
    Player* bot = c.bot;
    uint32 const cc = ControlRemainingMs(bot, false);
    // Cyclone and Banish can't be trinketed: keep it for the next stun/fear.
    if (cc < 1500 || CycloneBanish().On(bot))
    {
        c.mem->ccSince = 0;
        return false;
    }
    if (!c.mem->ccSince)
    {
        c.mem->ccSince = c.now;
        c.mem->ccReaction = AP::ReactionMs(c.prof, AP::Mix(c.mem->opportunitySeed, c.now));
    }
    if (WorldTimer::getMSTimeDiff(c.mem->ccSince, c.now) < c.mem->ccReaction) return false;

    Item* trinket = nullptr;
    uint32 spellId = 0;
    for (uint8 slot : {uint8(EQUIPMENT_SLOT_TRINKET1), uint8(EQUIPMENT_SLOT_TRINKET2)})
    {
        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!item || !IsPvpTrinket(item->GetProto())) continue;
        for (int i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            uint32 const id = item->GetProto()->Spells[i].SpellId;
            if (id && item->GetProto()->Spells[i].SpellTrigger == ITEM_SPELLTRIGGER_ON_USE && bot->IsSpellReady(id, item->GetProto()))
            {
                trinket = item;
                spellId = id;
                break;
            }
        }
        if (trinket) break;
    }
    if (!trinket) return false;

    AP::TrinketFacts tf;
    tf.ccMs = cc;
    tf.hpPct = bot->GetHealthPercent();
    for (Player* e : c.roster.enemies) if (e->GetVictim() == bot) { tf.attacked = true; break; }
    tf.selfIsHealer = c.healer;
    if (Player* low = LowestAlly(c.roster, bot)) tf.lowestAllyHpPct = low->GetHealthPercent();
    // AzerothCore 0005: our healer locked down together with us = cross-CC kill window.
    for (Player* a : c.roster.allies)
        if (a != bot && IsHealer(a) && ControlRemainingMs(a, true) >= 2000) { tf.ourHealerControlled = true; break; }
    if (Unit* killTarget = TeamKillTarget(c)) tf.killTargetHpPct = killTarget->GetHealthPercent();
    char const* why = AP::TrinketReason(c.prof, tf);
    if (!*why) return false;
    Decision d;
    d.spell = "pvp trinket";
    d.spellId = spellId;
    d.itemId = trinket->GetEntry();
    d.reason = std::string(why) + ";cc_ms=" + std::to_string(cc) + ";hp=" + Fmt(bot->GetHealthPercent());
    out = d;
    return true;
}

// -------------------------------------------------------- line of sight
bool ArenaBrain::FindLineOfSight(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!Cfg().lineOfSight || !MakeCtx(ai, c) || !c.prof.losEnabled) return false;
    Player* bot = c.bot;
    // Before: if (IsMeleeClass(bot) || bot->GetHealthPercent() > c.prof.losHpPct || ...) return false;
    // Healers break sight to casters earlier (HealerBreakSight, checked below once the
    // casting threats are known); DPS keep the skill-scaled health gate.
    // Before (third review):
    // if (IsMeleeClass(bot) || (!c.healer && bot->GetHealthPercent() > c.prof.losHpPct) ||
    //     !ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT)) return false;
    if (IsMeleeClass(bot) || !ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT)) return false;
    // 19 Oct 2026 (fifth review): a ranged DPS uses an enemy hard cast at it (Frostbolt, Polymorph,
    // Fear) to step out of sight during the cast time (Phokion pillar-danced on Ruins but stayed in
    // the mage's sight). Bypasses the health gate and the evaluation throttle.
    bool dodge = false;
    uint32 dodgeRemaining = 0;
    if (!c.healer)
    {
        int threatsOnMe = 0;
        for (Player* e : c.roster.enemies)
            if (e->GetVictim() == bot) ++threatsOnMe;
        for (Player* e : c.roster.enemies)
        {
            if (IsMeleeClass(e) || e->GetDistance(bot) > 45.f || !e->IsWithinLOSInMap(bot)) continue;
            EnemyCast ec;
            if (ReadCast(bot, c.roster, e, ec) && ec.target == bot && !ec.channel &&
                (ec.facts.kind == AP::CastKind::Control || ec.facts.kind == AP::CastKind::Damage) &&
                AP::DpsDodgeCast(ec.facts.kind == AP::CastKind::Control, ec.total, ec.remaining, bot->GetHealthPercent(), threatsOnMe))
            {
                dodge = true;
                dodgeRemaining = std::max(dodgeRemaining, ec.remaining);
            }
        }
        if (!dodge && bot->GetHealthPercent() > c.prof.losHpPct) return false;
    }
    // Before (moved below the incoming-control scan, 21 Oct 2026):
    // if (c.now < c.mem->holdUntil) return false;
    // // Reuse a fresh spot (trigger and action run in the same tick).
    // if (c.mem->losFound && WorldTimer::getMSTimeDiff(c.mem->losSpotAt, c.now) < 600)
    // {
    //     out = Decision();
    //     out.move = true;
    //     out.x = c.mem->losX; out.y = c.mem->losY; out.z = c.mem->losZ;
    //     out.reason = "cached";
    //     return true;
    // }
    // 19 Oct 2026 (third review): a Polymorph/Fear/Cyclone already being cast at a healer must not
    // wait out the 1.5 s evaluation throttle; that is the whole window to step behind cover.
    bool incomingControl = false;
    // 21 Oct 2026 (Blade's Edge /9): remember who is casting the control and its range, so a spot out of
    // that cast's completion range counts like a pillar (Spell::CheckRange re-checks range at the end).
    uint32 controlRemaining = 0;
    std::vector<std::pair<Player*, float>> controlCasters;
    if (c.healer)
        for (Player* e : c.roster.enemies)
        {
            EnemyCast ec;
            // Before:
            // if (!IsMeleeClass(e) && ReadCast(bot, c.roster, e, ec) && ec.target == bot &&
            //     ec.facts.kind == AP::CastKind::Control && ec.remaining >= 700) incomingControl = true;
            // 25 Oct 2026 (P3, /6): a Mana Burn on a healer that cannot shift out of mana is dodged like control.
            if (!IsMeleeClass(e) && ReadCast(bot, c.roster, e, ec) && ec.target == bot &&
                (ec.facts.kind == AP::CastKind::Control ||
                    (bot->GetPowerType() == POWER_MANA && ManaBurnSpell(ec.spell->m_spellInfo))) &&
                ec.remaining >= 700)
            {
                incomingControl = true;
                controlRemaining = std::max(controlRemaining, ec.remaining);
                SpellRangeEntry const* range = ec.spell && ec.spell->m_spellInfo ?
                    sSpellRangeStore.LookupEntry(ec.spell->m_spellInfo->rangeIndex) : nullptr;
                controlCasters.push_back({e, range ? GetSpellMaxRange(range) : 0.f});
            }
        }
    // P4: recover healer access before choosing another pillar position.
    if (!c.healer && NeedsHealingLane(c)) return false;
    // An incoming control outranks a movement hold (a 1.2 s kite hold could swallow the whole cast).
    if (!incomingControl && c.now < c.mem->holdUntil) return false;
    // Reuse a fresh spot (trigger and action run in the same tick); a control dodge reuses only a dodge spot.
    if (c.mem->losFound && WorldTimer::getMSTimeDiff(c.mem->losSpotAt, c.now) < 600 &&
        (!incomingControl || c.mem->losControlDodge) &&
        (c.healer || DpsDestination(c, c.mem->losX, c.mem->losY, c.mem->losZ)))
    {
        out = Decision();
        out.move = true;
        out.x = c.mem->losX; out.y = c.mem->losY; out.z = c.mem->losZ;
        out.reason = "cached";
        return true;
    }
    // Before: if (c.mem->lastLosEval && WorldTimer::getMSTimeDiff(c.mem->lastLosEval, c.now) < AP::LOS_EVAL_MS) return false;
    // Before: if (!incomingControl && c.mem->lastLosEval && WorldTimer::getMSTimeDiff(c.mem->lastLosEval, c.now) < AP::LOS_EVAL_MS) return false;
    if (!incomingControl && !dodge && c.mem->lastLosEval && WorldTimer::getMSTimeDiff(c.mem->lastLosEval, c.now) < AP::LOS_EVAL_MS) return false;
    c.mem->lastLosEval = c.now;
    c.mem->losFound = false;

    Map* map = bot->GetMap();
    std::vector<Player*> threats;
    bool hardCastAtMe = false;
    uint32 castRemaining = 0;
    for (Player* e : c.roster.enemies)
    {
        if (IsMeleeClass(e) || e->GetDistance(bot) > 45.f || !e->IsWithinLOSInMap(bot)) continue;
        EnemyCast cast;
        bool const casting = ReadCast(bot, c.roster, e, cast) && cast.target == bot;
        if (casting && !cast.channel && cast.total >= 1000 &&
            (cast.facts.kind == AP::CastKind::Control || cast.facts.kind == AP::CastKind::Damage))
        {
            hardCastAtMe = true;
            castRemaining = std::max(castRemaining, cast.remaining);
        }
        if (e->GetVictim() == bot || casting) threats.push_back(e);
    }
    // Proactive cover (pillar dance): a healer with a healthy team and no melee on it keeps out of
    // the sight of enemy control casters (mage, warlock, priest, druid) so it does not soak
    // Polymorph/Fear/Cyclone, while still seeing every teammate. At most every 4 s.
    bool proactive = false;
    // 23 Oct 2026 (P6): not while a Cyclone relay is about to be due (RelayPendingTarget).
    if (threats.empty() && c.healer && !UnderMeleePressure(c) &&
        (!c.mem->lastCover || WorldTimer::getMSTimeDiff(c.mem->lastCover, c.now) >= 4000) && !RelayPendingTarget(c))
    {
        Player* lowest = LowestAlly(c.roster);
        if (!lowest || lowest->GetHealthPercent() >= 80.f)
            for (Player* e : c.roster.enemies)
            {
                uint8 const cls = e->getClass();
                if ((cls == CLASS_MAGE || cls == CLASS_WARLOCK || cls == CLASS_PRIEST || cls == CLASS_DRUID) &&
                    !IsMeleeClass(e) && e->GetDistance(bot) <= 36.f && e->IsWithinLOSInMap(bot) && MeleeStoppedMs(e) < 1500)
                    threats.push_back(e);
            }
        proactive = !threats.empty();
    }
    if (threats.empty()) return false;
    if (c.healer && !proactive && !AP::HealerBreakSight(bot->GetHealthPercent(), hardCastAtMe, castRemaining, c.prof.losHpPct)) return false;
    Player* keep = c.healer ? LowestAlly(c.roster, bot) : nullptr;
    // A dodging DPS that is hurt keeps its own healer's sight; the spot must be reached before the cast lands.
    float dodgeReach = 999.f;
    if (dodge)
    {
        if (bot->GetHealthPercent() <= 70.f)
            for (Player* a : c.roster.allies)
                if (a != bot && IsHealer(a) && (!keep || bot->GetDistance(a) < bot->GetDistance(keep))) keep = a;
        // Before: dodgeReach = bot->GetSpeed(MOVE_RUN) * float(dodgeRemaining) / 1000.f + 1.5f;
        dodgeReach = AP::ControlDodgeReach(bot->GetSpeed(MOVE_RUN), dodgeRemaining);
    }
    // 21 Oct 2026 (Blade's Edge /9): the human resto weaved out of the enemy druid's sight or range
    // while Cyclone was cast and dodged it; the bot druid stood still and took it, because its caster
    // stood next to the bot's teammate. Dodge spots must be reached before the cast lands, and a
    // healthy teammate's sight is given up for the rest of the cast.
    bool const controlDodge = c.healer && incomingControl;
    if (controlDodge)
    {
        dodgeReach = AP::ControlDodgeReach(bot->GetSpeed(MOVE_RUN), controlRemaining);
        if (keep && !AP::ControlDodgeKeepsAllySight(keep->GetHealthPercent())) keep = nullptr;
    }

    struct Spot { float x, y, z, dist; };
    std::vector<Spot> spots;
    float const bz = bot->GetPositionZ();
    // Before: AP::RingCandidates({...}, {6.f, 10.f, 14.f}, 12)
    // A control dodge has at most ~10 y before the cast lands: try short legs first.
    std::vector<float> const radii = controlDodge ? std::vector<float>{4.f, 7.f, 10.f, 13.f} : std::vector<float>{6.f, 10.f, 14.f};
    for (AP::Point p : AP::RingCandidates({bot->GetPositionX(), bot->GetPositionY()}, radii, 12))
    {
        float const z = map->GetHeight(p.x, p.y, bz + 5.f);
        if (z <= INVALID_HEIGHT || std::fabs(z - bz) > 6.f || (!c.healer && !DpsDestination(c, p.x, p.y, z))) continue;
        bool hidden = true;
        // Before:
        // for (Player* t : threats)
        //     if (map->IsInLineOfSight(t->GetPositionX(), t->GetPositionY(), t->GetPositionZ() + 2.f, p.x, p.y, z + 2.f, false))
        //     { hidden = false; break; }
        for (Player* t : threats)
        {
            bool outOfRange = false;
            for (auto const& caster : controlCasters)
                if (caster.first == t && AP::OutsideCastRange(t->GetDistance(p.x, p.y, z), caster.second)) outOfRange = true;
            if (!outOfRange && map->IsInLineOfSight(t->GetPositionX(), t->GetPositionY(), t->GetPositionZ() + 2.f, p.x, p.y, z + 2.f, false))
            { hidden = false; break; }
        }
        if (!hidden) continue;
        if (keep && (keep->GetDistance(p.x, p.y, z) > 38.f ||
            !map->IsInLineOfSight(p.x, p.y, z + 2.f, keep->GetPositionX(), keep->GetPositionY(), keep->GetPositionZ() + 2.f, false)))
            continue;
        // Proactive cover must keep every teammate healable, not only the lowest one.
        if (proactive)
        {
            bool allSeen = true;
            for (Player* a : c.roster.allies)
                if (a != bot && (a->GetDistance(p.x, p.y, z) > 36.f || !map->IsInLineOfSight(p.x, p.y, z + 2.f,
                    a->GetPositionX(), a->GetPositionY(), a->GetPositionZ() + 2.f, false))) { allSeen = false; break; }
            if (!allSeen) continue;
        }
        if (bot->GetDistance(p.x, p.y, z) > dodgeReach) continue;
        spots.push_back({p.x, p.y, z, bot->GetDistance(p.x, p.y, z)});
    }
    std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.dist < b.dist; });
    int tried = 0;
    for (Spot const& s : spots)
    {
        if (++tried > 3) break;
        PathFinder path(bot);
        path.calculate(s.x, s.y, s.z);
        if (!(path.getPathType() & PATHFIND_NORMAL)) continue;
        float length = 0.f;
        auto const& points = path.getPath();
        if (points.size() < 2 || !WalkableRoute(bot->GetMap(), points)) continue;
        auto const& endpoint = points.back();
        if ((endpoint - G3D::Vector3(s.x, s.y, s.z)).length() > 1.f ||
            (!c.healer && !DpsDestination(c, endpoint.x, endpoint.y, endpoint.z))) continue;
        for (size_t i = 1; i < points.size(); ++i)
            length += (points[i] - points[i - 1]).length();
        // Before: if (length > s.dist * 1.8f + 2.f) continue;
        // The walked path, not the straight line, must fit inside a dodge's remaining cast time.
        if (length > s.dist * 1.8f + 2.f || length > dodgeReach) continue;
        c.mem->losFound = true;
        c.mem->losControlDodge = controlDodge;
        c.mem->losSpotAt = c.now;
        c.mem->losX = s.x; c.mem->losY = s.y; c.mem->losZ = s.z;
        out = Decision();
        out.move = true;
        out.x = s.x; out.y = s.y; out.z = s.z;
        std::ostringstream why;
        why << "threats=" << threats.size() << ";hp=" << Fmt(bot->GetHealthPercent()) << ";dist=" << Fmt(s.dist)
            << ";keep=" << Name(keep) << ";incoming_cc=" << (incomingControl ? 1 : 0) << ";cover=" << (proactive ? 1 : 0)
            << ";dodge=" << (dodge ? 1 : 0);
        if (controlDodge)
            why << ";control_dodge=1;cast_ms=" << controlRemaining << ";reach=" << Fmt(dodgeReach) << ";path=" << Fmt(length);
        if (proactive) c.mem->lastCover = c.now;
        out.reason = why.str();
        return true;
    }
    return false;
}

// ----------------------------------------- AzerothCore 0005: leash, swap lag
bool ArenaBrain::FindLeash(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!MakeCtx(ai, c) || c.healer) return false;
    Player* bot = c.bot;
    if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT) || c.now < c.mem->chargeUntil) return false;
    if (NeedsHealingLane(c))
    {
        if (c.mem->healingLaneRecovery && c.mem->movementPending) return false;
        return FindHealingLaneRoute(c, OwnHealer(c), bot->GetHealthPercent(), false, out);
    }
    if (Player* healer = OwnHealer(c))
    {
        Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        if (!target || !target->IsPlayer() || !c.roster.Enemy(target)) target = bot->GetVictim();
        if (!target || !target->IsPlayer() || !c.roster.Enemy(target)) target = TeamKillTarget(c);
        bool const holdLane = AP::DpsHoldHealingLane(bot->GetHealthPercent(), healer->IsAlive(),
            bot->IsWithinLOSInMap(healer), bot->GetDistance(healer), HealerCastingOnAlly(healer, bot),
            target ? healer->IsWithinLOSInMap(target) : true, target ? healer->GetDistance(target) : 0.f,
            target ? target->GetHealthPercent() : 100.f);
        if (holdLane && bot->IsMoving())
        {
            ai->StopMoving();
            c.mem->holdUntil = c.now + 1200;
            RecordDecision(ai, -1, "arena leash", "arena leash", "movement", "hold_healer_lane");
            return false;
        }
    }
    if (c.prof.leashYards <= 0.f) return false;
    // Nagrand /9: the leash pulled the stealthed rogue back every time its Sap approach passed 30 y,
    // so it paced forward and back. A stealthed rogue out of combat is not pressured; let it go.
    if (bot->getClass() == CLASS_ROGUE && bot->HasStealthAura() && !bot->IsInCombat()) return false;
    if (c.mem->lastLeash && WorldTimer::getMSTimeDiff(c.mem->lastLeash, c.now) < 1000) return false;
    if (c.now < c.mem->chargeUntil) return false;
    // Anchor: our nearest living healer (the reason not to over-chase), else the centroid of
    // the other teammates (AzerothCore 0005 uses the plain team centroid).
    Player* anchor = nullptr;
    for (Player* a : c.roster.allies)
        if (a != bot && IsHealer(a) && (!anchor || bot->GetDistance(a) < bot->GetDistance(anchor))) anchor = a;
    float ax = 0.f, ay = 0.f, az = 0.f;
    if (anchor) { ax = anchor->GetPositionX(); ay = anchor->GetPositionY(); az = anchor->GetPositionZ(); }
    else
    {
        int n = 0;
        for (Player* a : c.roster.allies)
            if (a != bot) { ax += a->GetPositionX(); ay += a->GetPositionY(); az += a->GetPositionZ(); ++n; }
        if (!n) return false;
        ax /= float(n); ay /= float(n); az /= float(n);
    }
    float const dx = bot->GetPositionX() - ax, dy = bot->GetPositionY() - ay;
    float const dist = std::sqrt(dx * dx + dy * dy);
    Unit* killTarget = TeamKillTarget(c);
    // Before:
    // bool const inMelee = killTarget && bot->CanReachWithMeleeAttack(killTarget);
    // if (!AP::ShouldLeash(c.prof, dist, inMelee)) return false;
    float const toKill = killTarget ? bot->GetDistance(killTarget) : 999.f;
    float const killToAnchor = killTarget ? killTarget->GetDistance(ax, ay, az) : 999.f;
    if (!AP::ShouldLeashToward(c.prof.leashYards, dist, toKill, killToAnchor)) return false;
    // 19 Oct 2026 (fifth review): only a damage dealer that needs its healer is leashed. Being
    // targeted by the enemy it is chasing does not count (it is about to hit that enemy).
    bool targetedByOther = false;
    for (Player* e : c.roster.enemies)
    {
        if (e == killTarget || e->GetDistance(bot) > 40.f) continue;
        EnemyCast cast;
        if (e->GetVictim() == bot || (ReadCast(bot, c.roster, e, cast) && cast.target == bot)) { targetedByOther = true; break; }
    }
    if (AP::PressNumbersAdvantage(c.roster.allies.size(), c.roster.enemies.size(), bot->GetHealthPercent()) &&
        bot->GetHealthPercent() >= 55.f) return false;
    bool const anchorPressured = anchor && (anchor->GetHealthPercent() < 60.f || AttackedByMelee(c, anchor));
    if (!AP::LeashNeeded(bot->GetHealthPercent(), targetedByOther, anchorPressured)) return false;
    // Walk back to well inside the leash, on our side of the anchor (no stacking on it).
    float const back = std::min(dist, c.prof.leashYards * 0.5f);
    out = Decision();
    out.move = true;
    out.x = ax + dx / dist * back;
    out.y = ay + dy / dist * back;
    out.z = bot->GetMap()->GetHeight(out.x, out.y, az + 4.f);
    if (out.z <= INVALID_HEIGHT) out.z = az;
    out.holdMs = 1500;
    out.reason = "anchor=" + std::string(anchor ? anchor->GetName() : "team") + ";dist=" + Fmt(dist) +
        ";leash=" + Fmt(c.prof.leashYards) + ";kill_target=" + Name(killTarget);
    return true;
}

bool ArenaBrain::AttackableEnemy(PlayerbotAI* ai, Unit* target)
{
    Ctx c;
    if (!target || !target->IsPlayer() || !MakeCtx(ai, c)) return false;
    Player* enemy = static_cast<Player*>(target);
    return ValidEnemy(c.bot, enemy, c.bg) && !ImmuneAll().On(enemy) && !CcByUs(c.bot, c.roster, enemy);
}

bool ArenaBrain::KeepVictimOnSwap(PlayerbotAI* ai, Unit* killTarget)
{
    Ctx c;
    if (!killTarget || !MakeCtx(ai, c)) return false;
    Unit* victim = c.bot->GetVictim();
    Player* current = victim && victim->IsPlayer() ? static_cast<Player*>(victim) : nullptr;
    if (!current || current == killTarget || !ValidEnemy(c.bot, current, c.bg))
    {
        c.mem->swapLagSince = 0;
        return false;
    }
    // A melee that charged an enemy to peel stays on it for a few seconds instead of running back.
    if (c.mem->peelFocus == Raw(current->GetObjectGuid()) && c.now < c.mem->peelFocusUntil && !CcByUs(c.bot, c.roster, current))
        return true;
    // 17 Nov 2026 (P19): stay on an enemy while it is resurrecting a teammate.
    {
        EnemyCast cast;
        if (ReadCast(c.bot, c.roster, current, cast) && cast.facts.kind == AP::CastKind::Resurrect && !CcByUs(c.bot, c.roster, current))
            return true;
    }
    // 23 Oct 2026 (P8/P9, /7): a committed peel lasts while that enemy is still on our healer and the healer is hurt.
    if (c.mem->peelFocus == Raw(current->GetObjectGuid()) && !CcByUs(c.bot, c.roster, current))
        if (Player* healer = PursuedHealer(c, current))
            if (AP::PeelCommitHold(healer->GetHealthPercent(), current->GetDistance(healer)))
            {
                c.mem->peelFocusUntil = c.now + 1000;
                return true;
            }
    if (!AP::KeepCurrentVictim(c.prof, AP::Mix(c.mem->opportunitySeed, c.now)))
    {
        if (c.mem->swapLagSince)
            Log(ai, "swap_lag", "followed=" + std::string(killTarget->GetName()) + ";lag_ms=" +
                std::to_string(WorldTimer::getMSTimeDiff(c.mem->swapLagSince, c.now)) + ";tunnel_pct=" + std::to_string(c.prof.tunnelPct));
        c.mem->swapLagSince = 0;
        return false;
    }
    if (!c.mem->swapLagSince) c.mem->swapLagSince = c.now;
    return true;
}

// ------------------------------------------------------------ execution
bool ArenaBrain::ExecuteCast(PlayerbotAI* ai, Decision const& d, char const* event)
{
    Ctx c;
    if (!MakeCtx(ai, c)) return false;
    Player* bot = c.bot;
    if (d.cancelStealth)
    {
        ai->RemoveAura("stealth");
        ai->ChangeStrategy("-stealthed", BotState::BOT_STATE_COMBAT);
        ai->ChangeStrategy("-stealthed", BotState::BOT_STATE_NON_COMBAT);
        Log(ai, event, "stealth=0;reason=" + d.reason);
        ai->DoSpecificAction("attack arena kill target", Event("arena opener"), true);
        return true;
    }
    if (d.attackUnit)
    {
        Unit* unit = d.target ? bot->GetMap()->GetUnit(ObjectGuid(d.target)) : nullptr;
        if (!unit || !unit->IsAlive()) return false;
        bool const rangedFocus = d.spell == "ranged focus";
        bool const peelCommit = d.spell == "peel commit";
        bool const rezFocus = d.spell == "rez focus"; // 17 Nov 2026 (P19): attack an enemy resurrecting a teammate
        bot->SetSelectionGuid(unit->GetObjectGuid());
        // Before: if (rangedFocus || peelCommit) ...
        if (rangedFocus || peelCommit || rezFocus) ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(unit);
        // Before: bool const beganAttack = bot->Attack(unit, !rangedFocus);
        bool const beganAttack = bot->Attack(unit, rezFocus ? IsMeleeClass(bot) : !rangedFocus);
        if (rangedFocus && !beganAttack) return false;
        if (rezFocus && !beganAttack && bot->GetVictim() != unit) return false;
        if (peelCommit || rezFocus)
        {
            // Kept while the healer is in danger (KeepVictimOnSwap, AP::PeelCommitHold), at least 4 s.
            // A resurrection target is kept while it casts (KeepVictimOnSwap) and at least 3 s.
            c.mem->peelFocus = Raw(unit->GetObjectGuid());
            c.mem->peelFocusUntil = c.now + (rezFocus ? 3000 : 4000);
        }
        Log(ai, event, "spell=" + std::string(rangedFocus ? "ranged focus" : (rezFocus ? "rez focus" : "melee")) + ";target=" + Name(unit) + ";" + d.reason);
        return true;
    }
    if (d.applyOffhandPoison)
    {
        // Same steps as Spell::EffectEnchantItemTmp for Crippling Poison II (item 3776,
        // spell 11202, enchant 603, 3600 s); rank I (enchant 22) below level 50.
        Item* offhand = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
        if (!offhand) return false;
        uint32 const enchantId = bot->GetLevel() >= 50 ? 603 : 22;
        bot->ApplyEnchantment(offhand, TEMP_ENCHANTMENT_SLOT, false);
        offhand->SetEnchantment(TEMP_ENCHANTMENT_SLOT, enchantId, 3600 * IN_MILLISECONDS, 0, bot->GetObjectGuid());
        bot->ApplyEnchantment(offhand, TEMP_ENCHANTMENT_SLOT, true);
        Log(ai, event, "spell=crippling poison;enchant=" + std::to_string(enchantId) + ";" + d.reason);
        return true;
    }
    if (d.cancelForm)
    {
        if (HoldManaBurnForm(c)) return false;
        // Nothing to cancel is not work done: report failure so a stale form decision
        // can never loop at its relevance and starve the rotation (19 Oct 2026).
        if (bot->GetShapeshiftForm() == FORM_NONE)
        {
            Log(ai, "attempt", std::string("kind=") + event + ";result=no_form;reason=" + d.reason);
            return false;
        }
        ai->RemoveShapeshift();
        // Before: only resume_healing reserved a healing opportunity.
        if (d.reason == "resume_healing" || d.reason == "instant_rescue" || d.reason.find("refresh_lifebloom") == 0 ||
            d.reason.find("leave_cat_heal") == 0)
            c.mem->escapeHealUntil = c.now + 1500;
        if (d.reason.find("snare_reshift=1") != std::string::npos)
        {
            c.mem->escapeFormSince = 0; // next probe may select a different real form, never a same-form no-op
            c.mem->lastKite = 0;
        }
        if (d.reason.find("cyclone_form=1") != std::string::npos) c.mem->treeHoldUntil = c.now + 10000;
        Log(ai, event, "form=0;reason=" + d.reason);
        return true;
    }
    Unit* target = d.target ? ai->GetUnit(ObjectGuid(d.target)) : bot;
    if (!target)
    {
        Log(ai, "attempt", std::string("kind=") + event + ";result=missing_target;spell_id=" + std::to_string(d.spellId));
        return false;
    }
    int const kidneyPoints = d.spell == "kidney shot" ? bot->GetComboPoints() : 0;
    int const kidneyDr = d.spell == "kidney shot" ? DrLevel(target, d.spellId) : 0;
    bool ok = false;
    if (d.itemId)
        ok = ai->DoSpecificAction("use id::" + std::to_string(d.itemId), Event("arena brain"), true);
    else
    {
        if (bot->IsNonMeleeSpellCasted(true) && InstantSpell(bot, d.spellId))
            ai->InterruptSpell(false);
        // Warrior stance-dance before Pummel / Intercept (Berserker Stance) or Disarm (Defensive Stance).
        if (bot->getClass() == CLASS_WARRIOR)
        {
            if ((d.spell == "pummel" || d.spell == "intercept") && !bot->HasAura(2458) && bot->HasSpell(2458))
                ai->CastSpell(2458, bot, nullptr, false);
            else if (d.spell == "hamstring" && !bot->HasAura(2457) && !bot->HasAura(2458) && bot->HasSpell(2457))
                ai->CastSpell(2457, bot, nullptr, false);
            else if (d.spell == "disarm" && !bot->HasAura(71) && bot->HasSpell(71))
                ai->CastSpell(71, bot, nullptr, false);
        }
        // Blink goes forward: turn away from the closest melee first.
        if (d.spell == "blink")
        {
            Player* closest = nullptr;
            for (Player* e : c.roster.enemies)
                if (IsMeleeClass(e) && (!closest || bot->GetDistance(e) < bot->GetDistance(closest))) closest = e;
            if (closest)
                bot->SetFacingTo(std::atan2(bot->GetPositionY() - closest->GetPositionY(), bot->GetPositionX() - closest->GetPositionX()));
        }
        else if (target != bot)
        {
            bot->SetInFront(target);
        }
        ok = ai->CastSpell(d.spellId, target);
    }
    {
        std::ostringstream attempt;
        attempt << "kind=" << event << ";result=" << (ok ? "accepted" : "rejected")
                << ";spell_id=" << d.spellId << ";item_id=" << d.itemId << ";target_guid=" << Raw(target->GetObjectGuid())
                << ";distance=" << Fmt(bot->GetDistance(target));
        Log(ai, "attempt", attempt.str());
    }
    if (!strcmp(event, "interrupt")) c.mem->kickDue = 0;
    if (!ok) return false;
    if (!strcmp(event, "offensive_cooldown"))
    {
        if (d.spell == "bloodlust" || d.spell == "heroism") c.team->hastePendingUntil = c.now + 1500;
        if (d.spell == "power infusion") c.team->infusionPendingUntil[Raw(target->GetObjectGuid())] = c.now + 1500;
    }
    // A stealth opener broke stealth: drop the stealthed strategy now and start the
    // swing on the opened target, instead of waiting for "check stealth"/target pickup.
    if (!strcmp(event, "opener") && d.spell != "sap" && target != bot && !bot->HasStealthAura())
    {
        ai->ChangeStrategy("-stealthed", BotState::BOT_STATE_COMBAT);
        ai->ChangeStrategy("-stealthed", BotState::BOT_STATE_NON_COMBAT);
        bot->SetSelectionGuid(target->GetObjectGuid());
        ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(target);
        bot->Attack(target, true);
    }
    if (!strcmp(event, "kite"))
    {
        c.mem->lastKite = c.now;
        if (EscapeForm(bot))
        {
            c.mem->escapeFormSince = c.now;
            c.mem->escapeX=bot->GetPositionX(); c.mem->escapeY=bot->GetPositionY();
            c.mem->lastKite=0; // the next action must be able to move after the form GCD
        }
    }
    if (d.spell == "nature's swiftness" && d.claimKey)
    {
        c.mem->nsPreparedAt = c.now;
        c.mem->nsTarget = d.claimKey;
    }
    if (d.spell == "sap") c.team->sapDone=true;
    // Before: only an arena defensive Vanish below 45% started recovery.
    if (bot->getClass() == CLASS_ROGUE && RogueRecovery(c) &&
        (d.spell == "vanish" || d.spell == "stealth" || d.spell == "blind" || d.spell == "gouge"))
    {
        c.mem->rogueRecoveryUntil = c.now + 12000;
        bot->AttackStop();
    }
    if (d.spell == "cyclone") c.mem->nsTarget = 0;
    if (d.spell == "mortal strike") c.mem->lastMortalStrike = c.now;
    // 19 Oct 2026 (fourth review): Intercept stunned Azeroth but the warrior stayed put - the
    // next "reach melee" toward its old target replaced the charge spline. Hold movement for the
    // charge, make the charged enemy the target and keep it briefly (KeepVictimOnSwap).
    if (target != bot)
        if (SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(d.spellId))
            for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
                if (info->Effect[i] == SPELL_EFFECT_CHARGE)
                {
                    c.mem->chargeUntil = c.now + 1200;
                    c.mem->holdUntil = std::max(c.mem->holdUntil, c.now + 1200);
                    c.mem->peelFocus = Raw(target->GetObjectGuid());
                    c.mem->peelFocusUntil = c.now + 6000;
                    bot->SetSelectionGuid(target->GetObjectGuid());
                    ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(target);
                    bot->Attack(target, true);
                    break;
                }
    // Ranged pressure also hands its target to the class rotation and the pet when the bot
    // has none (the generic rotation needs a current target to cast at all).
    if (!strcmp(event, "pressure") && target != bot && !bot->GetVictim())
    {
        bot->SetSelectionGuid(target->GetObjectGuid());
        ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(target);
        bot->Attack(target, false);
    }
    if (d.claimKey)
    {
        Claim& claim = (d.ccClaim ? c.match->ccClaims : c.match->interruptClaims)[d.claimKey];
        claim.owner = Raw(bot->GetObjectGuid());
        claim.until = c.now + d.claimMs;
    }
    if (!strcmp(event, "defensive")) c.mem->lastDefensive = c.now;
    if (!strcmp(event, "trinket")) c.mem->ccSince = 0;
    std::ostringstream line;
    line << "spell=" << d.spell << ";target=" << Name(target);
    if (d.spell == "kidney shot") line << ";combo_points=" << kidneyPoints << ";dr=" << kidneyDr;
    if (d.score) line << ";score=" << d.score;
    if (!d.reason.empty()) line << ";" << d.reason;
    Log(ai, event, line.str());
    return true;
}

void ArenaBrain::OnMoved(PlayerbotAI* ai, Decision const& d, char const* event, bool hold)
{
    Ctx c;
    if (!MakeCtx(ai, c)) return;
    c.mem->healingLaneRecovery = d.reason.find("healing_lane=1;") == 0;
    if (hold)
    {
        c.mem->holdUntil = c.now + (d.holdMs ? d.holdMs : AP::LOS_HOLD_MS);
        c.mem->losFound = false;
    }
    if (!strcmp(event, "cc_chase"))
    {
        c.mem->lastCcMove = c.now;
        if (c.healer && d.spell == "cyclone") c.mem->treeHoldUntil = c.now + 6000;
    }
    if (!strcmp(event, "kite"))
    {
        c.mem->lastKite = c.now; c.mem->kiteX = d.x; c.mem->kiteY = d.y;
        if (d.reason.find("cover_home=1") != std::string::npos) c.mem->lastCover = c.now;
    }
    if (!strcmp(event, "pressure")) c.mem->lastDamageSightMove = c.now;
    // 9 Nov 2026 (P17/P18): throttles are stamped when the move is accepted, never at evaluation.
    if (d.reason.find("peek=1;") == 0) { c.mem->lastPeek = c.now; c.mem->peekMove.found = false; }
    if (d.reason.find("high_ground=1;") == 0) c.mem->perchMove.found = false;
    if (d.reason.find("stance=") == 0) c.mem->stanceMove.found = false;
    if (c.bot->getClass() == CLASS_MAGE && (!strcmp(event, "pressure") || !strcmp(event, "kite")))
        if (Unit* kill = TeamKillTarget(c))
            if (!ImmuneAll().On(kill) && !CcByUs(c.bot, c.roster, kill))
            {
                c.bot->SetSelectionGuid(kill->GetObjectGuid());
                ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(kill);
                c.bot->Attack(kill, false);
            }
    if (!strcmp(event, "peel")) { c.mem->lastPeelMove=c.now; c.mem->holdUntil=c.now+1800; }
    if (!strcmp(event, "leash")) c.mem->lastLeash = c.now;
    if (!strcmp(event, "retreat"))
    {
        c.mem->lastRetreat = c.now;
        if (RogueRecovery(c))
        {
            c.bot->AttackStop();
            if (c.now >= c.mem->rogueRecoveryUntil) c.mem->rogueRecoveryUntil=c.now+12000;
        }
    }
    std::ostringstream line;
    line << "to=" << Fmt(d.x) << "," << Fmt(d.y) << "," << Fmt(d.z);
    if (!d.spell.empty()) line << ";for=" << d.spell;
    if (!d.reason.empty()) line << ";" << d.reason;
    Log(ai, event, line.str());
}

namespace
{
    void ReleaseMovementHold(BotMemory& mem)
    {
        mem.holdUntil = 0;
        mem.healingLaneRecovery = false;
        mem.losFound = false;
        mem.lastLosEval = 0;
        mem.lastLeash = 0;
        mem.lastKite = 0;
        mem.lastCover = 0;
        mem.lastDamageSightMove = 0;
    }
}

bool ArenaBrain::HealingLaneRecoveryNeeded(PlayerbotAI* ai)
{
    Ctx c;
    return MakeCtx(ai, c) && NeedsHealingLane(c);
}

bool ArenaBrain::MovementRecovery(PlayerbotAI* ai)
{
    if (!Active(ai)) return false;
    return Match(ai->GetBot()->GetBattleGround())->bots[Raw(ai->GetBot()->GetObjectGuid())].movementRecovery;
}

void ArenaBrain::OnMovementDispatched(PlayerbotAI* ai, float x, float y, float z, std::string const& action, bool launched)
{
    if (!Active(ai)) return;
    Player* bot = ai->GetBot();
    BotMemory& mem = Match(bot->GetBattleGround())->bots[Raw(bot->GetObjectGuid())];
    mem.healingLaneRecovery = false; // OnMoved marks a newly accepted lane-recovery route
    if (!launched)
    {
        ReleaseMovementHold(mem);
        mem.movementPending = false;
        mem.movementRecovery = true;
        // Clear stale generator/movement flags only when there is no real immobilization.
        if (ai->CanMove() && !ai->IsJumping() && !bot->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL | UNIT_STAT_ROOT) &&
            !bot->IsNonMeleeSpellCasted(true, false, true)) ai->StopMoving();
        ai->ForceImmediateInternalUpdate();
        return;
    }
    // Repeated accepted dispatches must not restart the no-progress clock.
    if (!mem.movementPending)
    {
        mem.movementSince = Now();
        mem.movementX = bot->GetPositionX(); mem.movementY = bot->GetPositionY(); mem.movementZ = bot->GetPositionZ();
    }
    mem.movementPending = true;
    mem.movementGoalX = x; mem.movementGoalY = y; mem.movementGoalZ = z;
    mem.movementAction = action;
}

namespace
{
    // 6 Nov 2026 (P14, Blade's Edge 17940061533075591/6): Kinarin's `jump::chase` landed inside pillar
    // collision at 6251.9,247.8; for 80 s every heal on the human rogue 5 y away failed on sight and no
    // route could start. A bot closed in by collision (AP::EmbeddedInGeometry, two checks 1 s apart)
    // walks straight out to the nearest open floor: no navmesh path exists from inside a model.
    void EscapeGeometry(PlayerbotAI* ai, BotMemory& mem)
    {
        Player* bot = ai->GetBot();
        uint32 const now = Now();
        if (mem.lastEmbedCheck && WorldTimer::getMSTimeDiff(mem.lastEmbedCheck, now) < 1000) return;
        mem.lastEmbedCheck = now;
        if (!bot->IsAlive() || bot->IsBeingTeleported() || ai->IsJumping() || bot->IsTaxiFlying() ||
            !Match(bot->GetBattleGround())->gatesOpen)
        { mem.embeddedSince = 0; return; }
        Map* map = bot->GetMap();
        float const x = bot->GetPositionX(), y = bot->GetPositionY(), z = bot->GetPositionZ();
        int const blocked = EnclosedRays(map, x, y, z, 2.5f);
        // 7 Nov 2026 (P14, Blade's Edge 17940495014351317/7, Lessons L3): Pakie stood 68 s at z 2.43 under a
        // floor at z 4.47; its waist rays ran below the surface (0 blocked). Floor 0.6-2.6 y above the feet.
        float const floorAbove = map->GetHeight(x, y, z + 3.f);
        // Stationary only: a spline over a convex ramp can interpolate a moving bot slightly under the floor.
        bool const belowFloor = !bot->IsMoving() && floorAbove > INVALID_HEIGHT && AP::BelowFloor(z, floorAbove);
        // Before: if (!AP::EmbeddedInGeometry(blocked, 16)) { mem.embeddedSince = 0; return; }
        if (!AP::EmbeddedInGeometry(blocked, 16) && !belowFloor) { mem.embeddedSince = 0; return; }
        if (!mem.embeddedSince) { mem.embeddedSince = now; return; }
        if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT | UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) ||
            (mem.lastEmbedEscape && WorldTimer::getMSTimeDiff(mem.lastEmbedEscape, now) < 2500)) return;
        struct Exit { float x, y, z, d; };
        std::vector<Exit> exits;
        // Under a floor: the surface straight above, when it is open floor, is the shortest way out.
        if (belowFloor && EnclosedRays(map, x, y, floorAbove, 2.5f) <= 6 && OpenFloor(map, x, y, floorAbove))
            exits.push_back({x, y, floorAbove, 0.f});
        for (AP::Point p : AP::RingCandidates({x, y}, {3.f, 5.f, 7.f, 9.f, 12.f}, 16))
        {
            float const fz = map->GetHeight(p.x, p.y, z + 3.f);
            if (fz <= INVALID_HEIGHT || std::fabs(fz - z) > 3.f) continue;
            if (EnclosedRays(map, p.x, p.y, fz, 2.5f) > 6 || !OpenFloor(map, p.x, p.y, fz)) continue;
            exits.push_back({p.x, p.y, fz, std::sqrt((p.x - x) * (p.x - x) + (p.y - y) * (p.y - y))});
        }
        std::sort(exits.begin(), exits.end(), [](Exit const& a, Exit const& b) { return a.d < b.d; });
        std::ostringstream why;
        why << "blocked_rays=" << blocked << ";below_floor=" << (belowFloor ? Fmt(floorAbove - z) : std::string("0"))
            << ";at=" << Fmt(x) << "," << Fmt(y) << "," << Fmt(z)
            << ";embedded_ms=" << WorldTimer::getMSTimeDiff(mem.embeddedSince, now) << ";exits=" << exits.size();
        mem.lastEmbedEscape = now;
        if (exits.empty()) { ArenaBrain::Log(ai, "embedded", why.str() + ";result=no_exit"); return; }
        Exit const& e = exits.front();
        if (bot->IsNonMeleeSpellCasted(true, false, true)) bot->InterruptNonMeleeSpells(false);
        ai->StopMoving();
        bot->GetMotionMaster()->MovePoint(0, e.x, e.y, e.z, FORCED_MOVEMENT_RUN, false);
        ReleaseMovementHold(mem);
        mem.movementPending = false;
        mem.holdUntil = now + 1200;
        ArenaBrain::Log(ai, "embedded", why.str() + ";result=escape;to=" + Fmt(e.x) + "," + Fmt(e.y) + "," + Fmt(e.z) +
            ";dist=" + Fmt(e.d));
        ArenaBrain::RecordDecision(ai, -1, "embedded escape", "embedded escape", "movement_recovery", "inside_collision");
    }
}

void ArenaBrain::UpdateMovementProgress(PlayerbotAI* ai)
{
    if (!Active(ai) || ai->IsRealPlayer()) return;
    Player* bot = ai->GetBot();
    BotMemory& mem = Match(bot->GetBattleGround())->bots[Raw(bot->GetObjectGuid())];
    EscapeGeometry(ai, mem);
    if (!mem.movementPending) return;
    uint32 const now = Now();
    // Never treat a root, hard cast, knockback or Charge spline as failed walking.
    bool const prevented = !bot->IsAlive() || bot->IsBeingTeleported() || !ai->CanMove() || ai->IsJumping() ||
        bot->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL | UNIT_STAT_ROOT) ||
        bot->IsNonMeleeSpellCasted(true, false, true) || now < mem.chargeUntil;
    float const dx = bot->GetPositionX() - mem.movementX, dy = bot->GetPositionY() - mem.movementY,
        dz = bot->GetPositionZ() - mem.movementZ;
    float const moved = std::sqrt(dx*dx + dy*dy + dz*dz);
    float const gx = bot->GetPositionX() - mem.movementGoalX, gy = bot->GetPositionY() - mem.movementGoalY,
        gz = bot->GetPositionZ() - mem.movementGoalZ;
    float const remaining = std::sqrt(gx*gx + gy*gy + gz*gz);
    if (remaining <= 1.5f)
    {
        mem.movementPending = false;
        mem.movementRecovery = false;
        return;
    }
    if (prevented || moved >= 0.75f)
    {
        mem.movementSince = now;
        mem.movementX = bot->GetPositionX(); mem.movementY = bot->GetPositionY(); mem.movementZ = bot->GetPositionZ();
        if (!prevented) mem.movementRecovery = false;
        return;
    }
    if (!AP::ArenaMovementStalled(WorldTimer::getMSTimeDiff(mem.movementSince, now), moved, remaining, prevented)) return;
    std::ostringstream why;
    why << "reason=no_progress;action=" << mem.movementAction << ";remaining=" << Fmt(remaining)
        << ";moved=" << Fmt(moved) << ";motion=" << uint32(bot->GetMotionMaster()->GetCurrentMovementGeneratorType())
        << ";spline=" << bot->movespline->GetId() << ";finalized=" << bot->movespline->Finalized()
        << ";moveflags=" << bot->m_movementInfo.GetMovementFlags();
    Log(ai, "movement_recovery", why.str());
    RecordDecision(ai, -1, mem.movementAction, mem.movementAction, "movement_blocked", "no_progress");
    // Clear a cancelled/stale generator and hold, then let the normal finder rebuild
    // a legal route. The next dispatch uses a short validated leg, without teleporting.
    mem.movementPending = false;
    mem.movementRecovery = true;
    ReleaseMovementHold(mem);
    ai->StopMoving();
    ai->GetAiObjectContext()->GetValue<LastMovement&>("last movement")->Get().lastPath.clear();
    ai->ForceImmediateInternalUpdate();
}

bool ArenaBrain::HoldingPosition(PlayerbotAI* ai)
{
    if (!Active(ai)) return false;
    Player* bot = ai->GetBot();
    std::shared_ptr<MatchState> match = Match(bot->GetBattleGround());
    auto it = match->bots.find(Raw(bot->GetObjectGuid()));
    return it != match->bots.end() && (Now() < it->second.holdUntil ||
        (it->second.healingLaneRecovery && it->second.movementPending));
}

// 9 Nov 2026 (P18 drop, melee side): a chase target at least 5 y below and within 16 y in 2D, whose navmesh
// route is 12 y or more longer than the straight line (the whole bridge and ramp), is reached by stepping off
// the edge, as a player does. Without it a caster that drops off the bridge is never caught by a bot melee.
// Called from the arena melee chase (MovementAction::ChaseTo); performs the move itself.
bool ArenaBrain::MeleeDrop(PlayerbotAI* ai, Unit* target)
{
    Ctx c;
    if (!Cfg().highGround || !target || !target->IsAlive() || !MakeCtx(ai, c) || !IsMeleeClass(c.bot)) return false;
    Player* bot = c.bot;
    float const below = bot->GetPositionZ() - target->GetPositionZ();
    float const flat = bot->GetDistance2d(target->GetPositionX(), target->GetPositionY());
    if (below < AP::HIGH_GROUND_MIN_RISE || flat > 16.f) return false;
    if (!ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT | UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) || c.now < c.mem->chargeUntil ||
        (c.mem->lastMeleeDrop && WorldTimer::getMSTimeDiff(c.mem->lastMeleeDrop, c.now) < 2000)) return false;
    PathFinder path(bot); path.calculate(target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());
    bool const complete = (path.getPathType() & PATHFIND_NORMAL) &&
        !(path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT));
    float const route = complete ? RouteYards(path.getPath()) : 999.f;
    if (!AP::MeleeDropWanted(below, flat, route, bot->GetDistance(target))) return false;
    float best = 999.f, bestDrop = 0.f;
    G3D::Vector3 bestEdge, bestAir, bestLanding;
    for (int i = 0; i < 16; ++i)
    {
        float const a = float(i) * M_PI_F / 8.f;
        G3D::Vector3 edge, air, landing; float drop = 0.f;
        if (!FindDropLeg(c, std::cos(a), std::sin(a), edge, air, landing, drop, false)) continue;
        float const reach = target->GetDistance(landing.x, landing.y, landing.z) + 0.5f * bot->GetDistance(edge.x, edge.y, edge.z);
        if (reach < best) { best = reach; bestEdge = edge; bestAir = air; bestLanding = landing; bestDrop = drop; }
    }
    c.mem->lastMeleeDrop = c.now; // also throttles the ray search when no edge is usable
    if (best >= 999.f)
    {
        Log(ai, "drop", "role=melee;result=no_edge;target=" + Name(target) + ";below=" + Fmt(below) + ";route_yards=" + Fmt(route));
        return false;
    }
    if (bot->IsNonMeleeSpellCasted(false, false, true)) bot->InterruptNonMeleeSpells(false);
    ai->StopMoving();
    std::vector<G3D::Vector3> points;
    points.push_back(G3D::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()));
    points.push_back(bestEdge); points.push_back(bestAir); points.push_back(bestLanding);
    bot->GetMotionMaster()->MovePath(points, FORCED_MOVEMENT_RUN, false, false);
    c.mem->holdUntil = c.now + 1500;
    Log(ai, "drop", "role=melee;result=drop;target=" + Name(target) + ";drop_yards=" + Fmt(bestDrop) + ";route_yards=" + Fmt(route) +
        ";flat_yards=" + Fmt(flat) + ";to=" + Fmt(bestLanding.x) + "," + Fmt(bestLanding.y) + "," + Fmt(bestLanding.z));
    RecordDecision(ai, -1, "melee drop", "melee drop", "movement", "target_below");
    return true;
}

// ----------------------------------------------------------------- burst
namespace
{
    ArenaSpell const OFFENSIVE_COOLDOWNS[] =
    {
        {"icy veins", CLASS_MAGE, 0, 0, false},
        {"arcane power", CLASS_MAGE, 0, 0, false},
        {"combustion", CLASS_MAGE, 0, 0, false},
        {"presence of mind", CLASS_MAGE, 0, 0, false},
        {"death wish", CLASS_WARRIOR, 0, 0, false},
        {"recklessness", CLASS_WARRIOR, 0, 0, false},
        {"avenging wrath", CLASS_PALADIN, 0, 0, false},
        {"adrenaline rush", CLASS_ROGUE, 0, 0, false},
        {"blade flurry", CLASS_ROGUE, 0, 0, false},
        {"cold blood", CLASS_ROGUE, 0, 0, false},
        {"bestial wrath", CLASS_HUNTER, 0, 0, false},
        {"rapid fire", CLASS_HUNTER, 0, 0, false},
        {"elemental mastery", CLASS_SHAMAN, 0, 0, false},
        {"berserking", 0, 0, 0, false},
        {"blood fury", 0, 0, 0, false}
    };

    bool ManagedOffensiveCooldown(std::string const& name)
    {
        if (name == "bloodlust" || name == "heroism" || name == "power infusion") return true;
        for (ArenaSpell const& spell : OFFENSIVE_COOLDOWNS)
            if (name == spell.name) return true;
        return false;
    }

    // Contact is checked for the actual recipient, not just the bot requesting a team buff.
    // In particular, a melee 15 yards away or a caster behind a pillar cannot spend a go.
    bool BurstActorReady(Ctx const& c, Player* player, Unit* target)
    {
        if (!target || !target->IsPlayer() || !ValidEnemy(player, static_cast<Player*>(target), c.bg) ||
            CcByUs(c.bot, c.roster, target) || player->HasStealthAura() || player->IsMounted()) return false;
        bool const melee = IsMeleeClass(player);
        bool const weapon = melee || player->getClass() == CLASS_HUNTER;
        bool const controlled = player->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL) ||
            ControlRemainingMs(player, !weapon) > 0 ||
            (weapon && (player->HasAuraType(SPELL_AURA_MOD_PACIFY) || player->HasAuraType(SPELL_AURA_MOD_DISARM) ||
                ImmunePhysical().On(player)));
        bool engaged = player->IsInCombat() && player->GetVictim() == target;
        if (PlayerbotAI* memberAI = player->GetPlayerbotAI())
        {
            if (!memberAI->IsRealPlayer())
            {
                Ctx member;
                if (!MakeCtx(memberAI, member) || RogueRecovery(member) || SapSetupPending(member)) return false;
                engaged = player->IsInCombat() && memberAI->GetAiObjectContext()->GetValue<Unit*>("current target")->Get() == target;
            }
        }
        bool damageCast = false;
        for (CurrentSpellTypes slot : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* cast = player->GetCurrentSpell(slot))
                if (cast->m_targets.getUnitTargetGuid() == target->GetObjectGuid() && cast->m_spellInfo &&
                    !IsPositiveSpell(cast->m_spellInfo)) { engaged = true; damageCast = true; }
        bool immune = ImmuneAll().On(target) || (weapon ? ImmunePhysical().On(target) : ImmuneMagic().On(target));
        bool inRange = melee && player->CanReachWithMeleeAttack(target);
        bool resources = true;
        if (!melee)
        {
            char const* probe = nullptr;
            switch (player->getClass())
            {
                case CLASS_MAGE: probe = AiFactory::GetPlayerSpecTab(player) == 1 ? "fireball" : "frostbolt"; break;
                case CLASS_WARLOCK: probe = "shadow bolt"; break;
                case CLASS_PRIEST: probe = AiFactory::GetPlayerSpecTab(player) == 2 ? "mind flay" : "smite"; break;
                case CLASS_SHAMAN: probe = "lightning bolt"; break;
                case CLASS_DRUID: probe = "wrath"; break;
                case CLASS_HUNTER: probe = "auto shot"; break;
                default: break;
            }
            uint32 id = 0;
            if (probe)
                for (uint32 candidate : ChatHelper::SpellIds(probe))
                    if (player->HasSpell(candidate)) id = std::max(id, candidate);
            inRange = id && InSpellRange(player, target, id);
            if (id) immune = immune || ImmuneTo(player, target, id);
            if (player->getClass() == CLASS_HUNTER) inRange = inRange && player->GetDistance(target) >= 8.f;
            SpellEntry const* info = id ? sSpellTemplate.LookupEntry<SpellEntry>(id) : nullptr;
            // Native school-lock/cooldown and resource checks. An ongoing damage cast is contact too.
            resources = info && player->GetPower(POWER_MANA) >= Spell::CalculatePowerCost(info, player) &&
                (player->IsSpellReady(id) || damageCast);
        }
        return AP::BurstContact(engaged, controlled, immune, inRange, player->IsWithinLOSInMap(target), resources);
    }

    bool CoordinatedPressure(Ctx const& c, Unit* target)
    {
        size_t damageDealers = 0, ready = 0;
        bool free = true;
        for (Player* ally : c.roster.allies)
        {
            if (ControlRemainingMs(ally, IsHealer(ally) || !IsWeaponUser(ally)) > 0 ||
                ally->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL)) free = false;
            if (IsHealer(ally))
            {
                // The healer may be healing rather than attacking, but must be able to join the go.
                if (!target || ally->GetDistance(target) > 40.f || !ally->IsWithinLOSInMap(target)) free = false;
                continue;
            }
            ++damageDealers;
            if (BurstActorReady(c, ally, target)) ++ready;
        }
        Player* low = LowestAlly(c.roster);
        return AP::CoordinatedBurstReady(damageDealers, ready, free, low ? low->GetHealthPercent() : 0.f);
    }

    bool OffensiveWindow(Ctx& c, Unit* target)
    {
        AP::BurstFacts f;
        f.hasKillTarget = target && target->IsPlayer() && ValidEnemy(c.bot, static_cast<Player*>(target), c.bg) &&
            !CcByUs(c.bot, c.roster, target);
        f.targetImmune = target && ImmuneAll().On(target);
        if (target) f.killTargetHp = target->GetHealthPercent();
        f.coordinatedPressure = CoordinatedPressure(c, target);
        for (Player* ally : c.roster.allies)
            if (ally != c.bot && BurstActorReady(c, ally, target) && BurstAura().On(ally)) { f.teammateBurstAura = true; break; }
        f.enemyHasHealer = !EnemyHealers(c.roster).empty();
        f.enemyHealerCcMs = HealersLockedMs(c.roster);
        return AP::BurstWindow(c.prof, f);
    }
}

bool ArenaBrain::BurstControlActive(PlayerbotAI* ai)
{
    return Cfg().enabled && Cfg().burstWindows && ai && ai->GetBot()->InArena();
}

bool ArenaBrain::BurstDesired(PlayerbotAI* ai)
{
    Ctx c;
    if (!MakeCtx(ai, c)) return false;
    if (c.healer)
    {
        Player* low = LowestAlly(c.roster);
        return low && low->GetHealthPercent() < AP::HEALER_BOOST_ALLY_HP;
    }
    if (RogueRecovery(c) || SapSetupPending(c)) return false;
    Unit* killTarget = TeamKillTarget(c);
    return BurstActorReady(c, c.bot, killTarget) && OffensiveWindow(c, killTarget);
}

bool ArenaBrain::FindOffensiveCooldown(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!BurstControlActive(ai) || !MakeCtx(ai, c) || SapSetupPending(c) || RogueRecovery(c) ||
        c.bot->IsNonMeleeSpellCasted(true) || c.bot->HasStealthAura() || c.bot->IsMounted()) return false;
    Player* low = LowestAlly(c.roster);
    if (!low || low->GetHealthPercent() < AP::HEALER_BOOST_ALLY_HP) return false;
    Unit* target = TeamKillTarget(c);
    if (!OffensiveWindow(c, target)) return false;
    auto offer = [&](ArenaSpell const& spell, Unit* recipient) -> bool
    {
        uint32 id = 0;
        if (!recipient || !Ready(ai, spell, recipient, id) || recipient->HasAura(id)) return false;
        out = Decision();
        FillCast(out, spell.name, id, recipient, c.bot);
        out.reason = "kill_target=" + Name(target) + ";kill_hp=" + Fmt(target->GetHealthPercent()) +
            ";coordinated=" + (CoordinatedPressure(c, target) ? "1" : "0") + ";recipient=" + Name(recipient);
        return true;
    };
    if (c.bot->getClass() == CLASS_SHAMAN && CoordinatedPressure(c, target))
    {
        bool covered = c.team->hastePendingUntil && int32(c.team->hastePendingUntil - c.now) > 0;
        for (Player* ally : c.roster.allies)
            if (ally->HasAura(2825) || ally->HasAura(32182)) covered = true;
        if (!covered)
        {
            for (char const* name : {"bloodlust", "heroism"})
            {
                ArenaSpell const haste = {name, CLASS_SHAMAN, 0, 0, false};
                uint32 id = 0;
                if (!Known(ai, haste, id)) continue;
                SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
                float const radius = info ? GetSpellRadius(sSpellRadiusStore.LookupEntry(info->EffectRadiusIndex[EFFECT_INDEX_0])) : 0.f;
                bool recipientsInRange = radius > 0.f;
                // Party haste uses its native area radius, not the shaman's offensive spell range.
                for (Player* ally : c.roster.allies)
                    if (!IsHealer(ally) && (!c.bot->GetGroup() || c.bot->GetGroup() != ally->GetGroup() ||
                        c.bot->GetSubGroup() != ally->GetSubGroup() || c.bot->GetDistance(ally) > radius ||
                        !c.bot->IsWithinLOSInMap(ally))) recipientsInRange = false;
                if (recipientsInRange && offer(haste, c.bot)) return true;
            }
        }
    }
    if (c.bot->getClass() == CLASS_PRIEST)
    {
        Player* best = nullptr;
        int bestScore = -1;
        ArenaSpell const infusion = {"power infusion", CLASS_PRIEST, 0, 0, false};
        for (Player* ally : c.roster.allies)
        {
            if (!AP::InfusionCaster(ally->getClass(), IsHealer(ally), IsMeleeClass(ally)) ||
                !BurstActorReady(c, ally, target) || ally->HasAura(10060) || ally->HasAura(12042)) continue;
            auto const pending = c.team->infusionPendingUntil.find(Raw(ally->GetObjectGuid()));
            if (pending != c.team->infusionPendingUntil.end() && int32(pending->second - c.now) > 0) continue;
            uint32 id = 0;
            if (!Ready(ai, infusion, ally, id)) continue;
            // Prefer a teammate already committing damage cooldowns, then a mage/warlock.
            int const score = (BurstAura().On(ally) ? 10 : 0) + (ally != c.bot ? 2 : 0) +
                ((ally->getClass() == CLASS_MAGE || ally->getClass() == CLASS_WARLOCK) ? 1 : 0);
            if (score > bestScore) { best = ally; bestScore = score; }
        }
        if (best && offer(infusion, best)) return true;
    }
    if (c.healer || !BurstActorReady(c, c.bot, target)) return false;
    for (ArenaSpell const& spell : OFFENSIVE_COOLDOWNS)
    {
        if (!strcmp(spell.name, "arcane power") && c.bot->HasAura(10060)) continue;
        Unit* recipient = !strcmp(spell.name, "bestial wrath") ? static_cast<Unit*>(ActivePet(c.bot)) : c.bot;
        if (offer(spell, recipient)) return true;
    }
    return false;
}

void ArenaBrain::OnBurstChanged(PlayerbotAI* ai, bool on)
{
    Ctx c;
    if (!MakeCtx(ai, c)) return;
    Unit* killTarget = c.healer ? nullptr : TeamKillTarget(c);
    std::ostringstream d;
    d << "state=" << (on ? "on" : "off") << ";kill_target=" << Name(killTarget)
      << ";kill_hp=" << Fmt(killTarget ? killTarget->GetHealthPercent() : 100.f)
      << ";healer_locked_ms=" << HealersLockedMs(c.roster) << ";greedy=" << (c.prof.burstGreedy ? 1 : 0);
    Log(ai, "burst", d.str());
}

// ----------------------------------------------------------- kill target
bool ArenaBrain::SmartTargetingActive(PlayerbotAI* ai)
{
    if (!Cfg().smartTargeting) return false;
    Ctx c;
    return MakeCtx(ai, c) && c.prof.smartTargeting;
}

namespace
{
    void EnsurePlan(Ctx& c)
    {
        TeamMemory& t = *c.team;
        bool const enemyHealer = !EnemyHealers(c.roster).empty();
        size_t const alive = c.roster.enemies.size();
        if (t.planned && alive < t.enemiesAlive) t.lastEnemyDeath = c.now;
        t.enemiesAlive = alive;
        bool replan = !t.planned;
        if (t.planned && Cfg().plans && WorldTimer::getMSTimeDiff(t.planSince, c.now) > AP::REPLAN_AFTER_MS &&
            (!t.lastEnemyDeath || WorldTimer::getMSTimeDiff(t.lastEnemyDeath, c.now) > AP::REPLAN_AFTER_MS))
            replan = true;
        if (!replan) return;
        uint64 const seed = AP::Mix(c.match->instanceId, AP::Mix(uint64(GetTeamIndexByTeamId(c.bot->GetBGTeam())) + 1, t.planRolls));
        AP::Plan previous = t.plan;
        if (Cfg().plans) t.plan = AP::RollPlan(seed, t.skill, enemyHealer);
        else t.plan = enemyHealer ? AP::Plan::KillHealer : AP::Plan::Opportunist;
        if (!t.planned)
        {
            // Before:
            // t.patient = Cfg().plans && !c.roster.allyHuman && AP::RollPatientOpener(seed, t.skill, t.plan);
            // t.holdMs = t.patient ? AP::PatientHoldMs(seed) : 0;
            // Always advance out of starting rooms immediately once gates open so DPS apply pressure.
            t.patient = false;
            t.holdMs = 0;
        }
        bool const first = !t.planned;
        t.planned = true;
        t.planSince = c.now;
        ++t.planRolls;
        std::ostringstream d;
        d << "plan=" << AP::PlanName(t.plan) << ";roll=" << t.planRolls << ";opener=" << (t.patient ? "patient" : "rush")
          << ";hold_ms=" << t.holdMs << ";enemy_healer=" << (enemyHealer ? 1 : 0);
        if (!first) d << ";previous=" << AP::PlanName(previous);
        ArenaBrain::Log(c.ai, "plan", d.str());
    }

    AP::TargetFacts Facts(Ctx& c, Player* e, bool meleeTeam)
    {
        AP::TargetFacts f;
        f.hpPct = e->GetHealthPercent();
        f.isHealer = IsHealer(e);
        f.reserveForPolymorph = MageControlsHealer(c, e) && c.roster.enemies.size() > 1;
        f.immune = ImmuneAll().On(e);
        f.immuneToTeam = (meleeTeam && ImmunePhysical().On(e)) || (!meleeTeam && ImmuneMagic().On(e));
        f.defensive = Defensive().On(e);
        f.ccByUs = CcByUs(c.bot, c.roster, e);
        for (Player* h : EnemyHealers(c.roster))
            if (h != e && ControlRemainingMs(h, true) >= 2000) { f.theirHealerLocked = true; break; }
        float dist = 0.f;
        float minDpsDist = std::numeric_limits<float>::max();
        int sight = 0;
        for (Player* a : c.roster.allies)
        {
            float const d = a->GetDistance(e);
            bool const los = a->IsWithinLOSInMap(e);
            dist += d;
            // Before: if (!IsHealer(a)) minDpsDist = std::min(minDpsDist, d);
            // Reach, not raw distance: a melee with a ready Charge/Intercept/Shadowstep is there
            // already; a caster with sight inside 36 y is already in range.
            if (!IsHealer(a))
            {
                float const reach = IsMeleeClass(a) ? AP::EffectiveReach(d, GapReady(a, e)) :
                    (los && d <= 36.f ? std::min(d, 10.f) : d);
                minDpsDist = std::min(minDpsDist, reach);
            }
            if (los) ++sight;
        }
        size_t const n = std::max<size_t>(1, c.roster.allies.size());
        f.avgTeamDistance = dist / float(n);
        f.minDpsDistance = minDpsDist < std::numeric_limits<float>::max() ? minDpsDist : f.avgTeamDistance;
        f.losShare = float(sight) / float(n);
        f.armor = ArmorClass(e);
        if (Player* ownHealer = OwnHealer(c))
        {
            bool const enemyOutOfLane = !ownHealer->IsWithinLOSInMap(e) || ownHealer->GetDistance(e) > 34.f;
            if (enemyOutOfLane && e->GetHealthPercent() > 25.f)
                for (Player* a : c.roster.allies)
                    if (a != ownHealer && !IsHealer(a) && (a->GetHealthPercent() < 75.f || HealerCastingOnAlly(ownHealer, a)))
                    {
                        f.breaksOurHealerLane = true;
                        break;
                    }
        }
        return f;
    }
}

Unit* ArenaBrain::SmartKillTarget(PlayerbotAI* ai)
{
    Ctx c;
    if (!MakeCtx(ai, c)) return nullptr;
    EnsurePlan(c);
    TeamMemory& t = *c.team;
    bool const meleeTeam = TeamIsMelee(c.roster);
    // Before:
    // if (t.killTarget && WorldTimer::getMSTimeDiff(t.killComputed, c.now) < 500)
    //     if (Player* p = sObjectMgr.GetPlayer(ObjectGuid(t.killTarget)))
    //         if (ValidEnemy(c.bot, p, c.bg)) return p;
    // Re-evaluate immediately if current target gains immunity, defensive cooldown, breakable CC, or breaks our healer lane.
    if (t.killTarget && WorldTimer::getMSTimeDiff(t.killComputed, c.now) < 350)
        if (Player* p = sObjectMgr.GetPlayer(ObjectGuid(t.killTarget)))
            if (ValidEnemy(c.bot, p, c.bg) && !ImmuneAll().On(p) && !Defensive().On(p) &&
                !CcByUs(c.bot, c.roster, p) && !Facts(c, p, meleeTeam).breaksOurHealerLane &&
                !((meleeTeam && ImmunePhysical().On(p)) || (!meleeTeam && ImmuneMagic().On(p))))
                return p;

    Player* best = nullptr;
    float bestScore = std::numeric_limits<float>::max();
    Player* current = nullptr;
    float currentScore = AP::UNTARGETABLE_SCORE;
    for (Player* e : c.roster.enemies)
    {
        if (!ValidEnemy(c.bot, e, c.bg)) continue;
        float const score = AP::TargetScore(t.plan, Facts(c, e, meleeTeam));
        if (Raw(e->GetObjectGuid()) == t.killTarget) { current = e; currentScore = score; }
        if (score < bestScore) { best = e; bestScore = score; }
    }
    Player* chosen = current;
    if (!current || AP::ShouldSwitch(t.plan, currentScore, bestScore)) chosen = best;
    if (chosen && bestScore >= AP::UNTARGETABLE_SCORE && current && currentScore >= AP::UNTARGETABLE_SCORE) chosen = best;
    if (chosen && Raw(chosen->GetObjectGuid()) != t.killTarget)
    {
        std::ostringstream d;
        d << "target=" << chosen->GetName() << ";score=" << Fmt(chosen == best ? bestScore : currentScore)
          << ";previous=" << Name(current) << ";previous_score=" << Fmt(currentScore) << ";plan=" << AP::PlanName(t.plan)
          << ";hp=" << Fmt(chosen->GetHealthPercent())
          << ";defensive=" << (current && Defensive().On(current) ? 1 : 0);
        Log(ai, "target", d.str());
    }
    t.killTarget = chosen ? Raw(chosen->GetObjectGuid()) : 0;
    t.killComputed = c.now;
    return chosen;
}

bool ArenaBrain::MountOpener(PlayerbotAI* ai)
{
    Player* bot=ai ? ai->GetBot() : nullptr;
    // Before: ... || bot->HasStealthAura() || bot->HasInvisibilityAura()) return false;
    // 7 Nov 2026 (P10, Lessons L6): Arena Preparation (32727) applies SPELL_AURA_MOD_INVISIBILITY, so every bot
    // failed this check for the whole preparation phase and mounted only after the gates opened (no mount was
    // ever cast with status=2 in PlayerBotArena.log). Only a real stealth/invisibility counts.
    bool const prepInvisibility = bot && bot->HasAura(32727);
    if (!Enabled() || !bot || !bot->IsInWorld() || !bot->IsAlive() || !bot->InArena() || bot->IsInCombat() ||
        IsHealer(bot) || bot->getClass()==CLASS_ROGUE || (bot->getClass()==CLASS_DRUID && IsMeleeClass(bot)) ||
        bot->HasStealthAura() || (bot->HasInvisibilityAura() && !prepInvisibility)) return false;
    BattleGround* bg=bot->GetBattleGround();
    if (!bg) return false;
    // Before: also allowed mounting for 20 s of STATUS_IN_PROGRESS when no enemy was within 30 y and in sight,
    // which caused Nikanon (17943327861265030/8) to remount 3 times after the gates opened whenever enemies
    // stepped behind a pillar. Mounting is strictly for the preparation countdown (STATUS_WAIT_JOIN).
    return AP::ArenaMountOpenerAllowed(bg->GetStatus() == STATUS_WAIT_JOIN, bg->GetStartDelayTime());
}

// 7 Nov 2026 (P5/P7, Nagrand 3v3 17940495014351317/9, Lessons L7): Cish (Enhancement, party bot) ran its
// non-combat engine (follow, food, drink, mount checks) for most of the fight because "has attackers"
// flickered, and never swung at the Ret paladin standing at 35% four yards away.
bool ArenaBrain::HoldCombatState(PlayerbotAI* ai)
{
    if (!Active(ai) || ai->IsRealPlayer()) return false;
    Player* bot = ai->GetBot();
    if (IsHealer(bot) || bot->HasStealthAura()) return false;
    auto match = Match(bot->GetBattleGround());
    float nearest = -1.f;
    for (Player* e : GetRoster(bot).enemies)
    {
        if (!ValidEnemy(bot, e, bot->GetBattleGround())) continue;
        float const d = bot->GetDistance(e);
        if (nearest < 0.f || d < nearest) nearest = d;
    }
    return AP::ArenaHoldCombatState(false, match && match->gatesOpen, nearest);
}

// A mount cast in progress during the opening window. Any movement order cancels it (Nagrand /9: shaman
// and warrior recast their mount every second and were moved by tactics/engage actions in between).
bool ArenaBrain::MountCasting(PlayerbotAI* ai)
{
    return ai && !ai->GetBot()->IsMounted() && ai->GetBot()->IsNonMeleeSpellCasted(false) && MountOpener(ai);
}

namespace
{
    // 17 Nov 2026 (P2/P16 opening, session 17949058018939065): healers and casters stood in the start room for
    // up to 25 s (RangedOpenerHold) or walked into the middle behind their team; the enemy disc priest of /12
    // stood at the start ramp 6284-6293,282-289 for 30 s, then at the outer wall. The user: the opening pillar
    // should hide them, not the starting area. Walk to the nearest spot beside cover, inside the ring, that no
    // enemy sees, near the team's melee, and wait there (OpenerHold).
    bool FindOpeningPillar(Ctx& c, PlayerbotAI* ai, ArenaBrain::Decision& out)
    {
        Player* bot = c.bot;
        if (!c.match->gatesOpen || (!c.healer && IsMeleeClass(bot)) || bot->getClass() == CLASS_ROGUE ||
            DruidHealerAmbulatory(c) || DruidStealthHold(c) || SapSetupPending(c)) return false;
        float nearest = -1.f;
        for (Player* e : c.roster.enemies)
        {
            if (!ValidEnemy(bot, e, c.bg)) continue;
            float const d = bot->GetDistance(e);
            if (nearest < 0.f || d < nearest) nearest = d;
        }
        bool allyInCombat = false;
        for (Player* a : c.roster.allies) if (a != bot && a->IsInCombat()) allyInCombat = true;
        uint32 const since = WorldTimer::getMSTimeDiff(c.match->gatesOpen, c.now);
        if (!AP::OpeningPillarWanted(true, bot->HasStealthAura(), bot->IsInCombat(), allyInCombat, since, nearest)) return false;
        if (bot->IsNonMeleeSpellCasted(true) || !ai->CanMove() || bot->hasUnitState(UNIT_STAT_ROOT) || ArenaBrain::HoldingPosition(ai))
            return false;
        Map* map = bot->GetMap();
        auto seenBy = [&](float x, float y, float z)
        {
            int n = 0;
            for (Player* e : c.roster.enemies)
                if (map->IsInLineOfSight(e->GetPositionX(), e->GetPositionY(), e->GetPositionZ() + 2.f, x, y, z + 2.f, false)) ++n;
            return n;
        };
        float const bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
        // Arrived: beside cover, inside the ring, unseen. OpenerHold keeps "arena tactics" from walking on.
        if (!OuterSpot(c, bx, by) && NearArenaCover(c, bx, by, bz) && seenBy(bx, by, bz) == 0)
        {
            c.mem->openingPillarAt = c.now;
            return false;
        }
        if (CachedMoveFresh(c.mem->openingMove, c.now)) { out = c.mem->openingMove.d; return true; }
        if (c.mem->lastOpeningMiss && WorldTimer::getMSTimeDiff(c.mem->lastOpeningMiss, c.now) < 1500) return false;
        // The team's melee is the anchor (the healer heals it, the caster follows its engage); else any DPS.
        Player* anchor = nullptr;
        for (Player* a : c.roster.allies)
        {
            if (a == bot || IsHealer(a)) continue;
            bool const better = !anchor || (IsMeleeClass(a) && !IsMeleeClass(anchor)) ||
                (IsMeleeClass(a) == IsMeleeClass(anchor) && bot->GetDistance(a) < bot->GetDistance(anchor));
            if (better) anchor = a;
        }
        float forwardX = 0.f, forwardY = 0.f;
        for (Player* e : c.roster.enemies) { forwardX += e->GetPositionX() - bx; forwardY += e->GetPositionY() - by; }
        float const forwardLen = std::max(0.1f, std::sqrt(forwardX * forwardX + forwardY * forwardY));
        std::vector<AP::Point> points = AP::RingCandidates({bx, by}, {8.f, 14.f, 20.f, 26.f, 32.f}, 16);
        PillarOrbitPoints(map, bx, by, bz, points);
        if (anchor)
        {
            auto nearAnchor = AP::RingCandidates({anchor->GetPositionX(), anchor->GetPositionY()}, {8.f, 14.f}, 12);
            points.insert(points.end(), nearAnchor.begin(), nearAnchor.end());
        }
        struct Spot { float x, y, z, length, score, ring; };
        std::vector<Spot> spots;
        for (AP::Point const& p : points)
        {
            float const z = map->GetHeight(p.x, p.y, bz + 4.f);
            if (z <= INVALID_HEIGHT || std::fabs(z - bz) > 5.f) continue;
            float const ring = RingFraction(c, p.x, p.y);
            if (AP::OuterRing(ring)) continue;
            // Never behind the start (the gate side) and never past the middle toward the enemy.
            float const forward = ((p.x - bx) * forwardX + (p.y - by) * forwardY) / forwardLen;
            if (forward < -5.f) continue;
            bool clear = true;
            for (Player* e : c.roster.enemies) if (e->GetDistance(p.x, p.y, z) < 30.f) { clear = false; break; }
            if (!clear || !NearArenaCover(c, p.x, p.y, z) || seenBy(p.x, p.y, z) > 0) continue;
            float const toAnchor = anchor ? anchor->GetDistance(p.x, p.y, z) : 0.f;
            if (anchor && toAnchor > 35.f) continue;
            float const length = bot->GetDistance(p.x, p.y, z);
            spots.push_back({p.x, p.y, z, length, AP::OpeningPillarScore(length, toAnchor, ring), ring});
        }
        std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b) { return a.score > b.score; });
        int tried = 0, missPath = 0;
        for (Spot const& s : spots)
        {
            if (++tried > 6) break;
            PathFinder path(bot); path.calculate(s.x, s.y, s.z);
            auto const& route = path.getPath();
            if (!(path.getPathType() & PATHFIND_NORMAL) || route.empty() || !WalkableRoute(map, route)) { ++missPath; continue; }
            float length = 0.f; bool safe = true;
            for (size_t i = 1; i < route.size() && safe; ++i)
            {
                length += (route[i] - route[i - 1]).length();
                for (Player* e : c.roster.enemies)
                    if (e->GetDistance(route[i].x, route[i].y, route[i].z) < 25.f) { safe = false; break; }
            }
            if (!safe || length > s.length * 1.6f + 2.f) { ++missPath; continue; }
            out = ArenaBrain::Decision(); out.move = true; out.x = s.x; out.y = s.y; out.z = s.z; out.holdMs = 1500;
            out.reason = "opening_pillar=1;ring=" + Fmt(s.ring) + ";path_yards=" + Fmt(length) + ";anchor=" + Name(anchor) +
                ";nearest_enemy=" + Fmt(nearest) + ";since_gates_ms=" + std::to_string(since) + ";role=" + (c.healer ? "healer" : "dps");
            StoreMove(c.mem->openingMove, out, c.now);
            return true;
        }
        c.mem->lastOpeningMiss = c.now;
        ArenaBrain::Log(ai, "opening_pillar_miss", "spots=" + std::to_string(spots.size()) + ";tried=" + std::to_string(tried) +
            ";miss_path=" + std::to_string(missPath) + ";ring_here=" + Fmt(RingFraction(c, bx, by)) + ";nearest_enemy=" + Fmt(nearest));
        return false;
    }
}

bool ArenaBrain::FindOpening(PlayerbotAI* ai, Decision& out)
{
    Ctx c;
    if (!MakeCtx(ai,c)) return false;
    // 17 Nov 2026 (P2/P16 opening): healers and casters wait at a hidden pillar, not in the start room.
    if (FindOpeningPillar(c, ai, out)) return true;
    if (DruidStealthHold(c))
    {
        // 20 Oct 2026 (match /10): the resto druid stood in tree form at the gates. Cat form + Prowl
        // until an ally is in combat, staying within 25 y of the team.
        ArenaSpell const cat{"cat form", CLASS_DRUID, 0, 0, false}; uint32 id = 0;
        if (c.bot->GetShapeshiftForm() != FORM_CAT)
        {
            if (!c.bot->IsNonMeleeSpellCasted(true) && Ready(ai, cat, c.bot, id))
            { out = Decision(); FillCast(out, "cat form", id, c.bot, c.bot); out.reason = "druid_stealth=cat"; return true; }
        }
        else
        {
            ArenaSpell const prowl{"prowl", CLASS_DRUID, 0, 0, false};
            if (!c.bot->HasStealthAura() && Ready(ai, prowl, c.bot, id))
            { out = Decision(); FillCast(out, "prowl", id, c.bot, c.bot); out.reason = "druid_stealth=prowl"; return true; }
        }
        Player* buddy = nullptr; float buddyD = 1e9f; int buddyRank = -1;
        for (Player* a : c.roster.allies)
        {
            if (a == c.bot || IsHealer(a) || !a->IsAlive()) continue;
            int const rank = AP::OpeningAnchorRank(false, a->IsInCombat(), a->IsMoving());
            float const distance = c.bot->GetDistance(a);
            if (rank > buddyRank || (rank == buddyRank && distance < buddyD))
            { buddy = a; buddyD = distance; buddyRank = rank; }
        }
        if (buddy && buddyD > 25.f && ai->CanMove() && !c.bot->hasUnitState(UNIT_STAT_ROOT))
        {
            // 25 Oct 2026 (P2, Ruins /6): the follow point was straight behind the rogue in the open, where the
            // priest Mana Burned Weezhe as soon as it Cycloned. Prefer a spot by cover that no enemy sees.
            struct FollowSpot { float x, y, z, length; bool cover; };
            std::vector<FollowSpot> follow;
            for (AP::Point p : AP::RingCandidates({buddy->GetPositionX(), buddy->GetPositionY()}, {6.f, 10.f, 14.f}, 12))
            {
                float const z = c.bot->GetMap()->GetHeight(p.x, p.y, buddy->GetPositionZ() + 4.f);
                if (z <= INVALID_HEIGHT || std::fabs(z - buddy->GetPositionZ()) > 4.f || SeenByEnemies(c, p.x, p.y, z) > 0) continue;
                follow.push_back({p.x, p.y, z, c.bot->GetDistance(p.x, p.y, z), NearArenaCover(c, p.x, p.y, z)});
            }
            std::sort(follow.begin(), follow.end(), [](FollowSpot const& a, FollowSpot const& b)
                { return a.cover != b.cover ? a.cover : a.length < b.length; });
            int tried = 0;
            for (FollowSpot const& f : follow)
            {
                if (++tried > 4) break;
                PathFinder path(c.bot); path.calculate(f.x, f.y, f.z);
                if (!(path.getPathType() & PATHFIND_NORMAL) || !WalkableRoute(c.bot->GetMap(), path.getPath())) continue;
                out = Decision(); out.move = true; out.x = f.x; out.y = f.y; out.z = f.z;
                out.reason = "druid_stealth=follow;hidden=1;cover=" + std::string(f.cover ? "1" : "0") + ";dist=" + Fmt(buddyD);
                return true;
            }
            float const dx = c.bot->GetPositionX() - buddy->GetPositionX(), dy = c.bot->GetPositionY() - buddy->GetPositionY();
            float const len = std::max(0.1f, std::sqrt(dx * dx + dy * dy));
            out = Decision(); out.move = true; out.z = buddy->GetPositionZ();
            out.x = buddy->GetPositionX() + dx / len * 10.f; out.y = buddy->GetPositionY() + dy / len * 10.f;
            out.reason = "druid_stealth=follow;dist=" + Fmt(buddyD); return true;
        }
        return false;
    }
    if (c.bot->getClass()==CLASS_ROGUE || DruidHealerAmbulatory(c) || !SapSetupPending(c) ||
        c.bot->IsNonMeleeSpellCasted(true) || !ai->CanMove() || c.bot->hasUnitState(UNIT_STAT_ROOT) || HoldingPosition(ai)) return false;
    auto visible=[&](float x,float y,float z) {
        int count=0;
        for (Player* enemy : c.roster.enemies)
            if (c.bot->GetMap()->IsInLineOfSight(x,y,z+2.f,enemy->GetPositionX(),enemy->GetPositionY(),enemy->GetPositionZ()+2.f,false)) ++count;
        return count;
    };
    // 6 Nov 2026 (P2, Blade's Edge /6): with the rogue still in stealth, the healer stays back and hidden.
    float const keepAway = AP::StealthOpenerClearance(c.healer, false);
    float const routeAway = AP::StealthOpenerClearance(c.healer, true);
    // Before: hidden AND near cover held; a hidden healer away from cover kept leap-frogging forward
    // toward new cover until enemies were 20 y away. Now any hidden healer holds where it is.
    if (!visible(c.bot->GetPositionX(),c.bot->GetPositionY(),c.bot->GetPositionZ()) &&
        (c.healer || NearArenaCover(c,c.bot->GetPositionX(),c.bot->GetPositionY(),c.bot->GetPositionZ()))) return false;
    float forwardX = 0.f, forwardY = 0.f;
    for (Player* enemy : c.roster.enemies)
    { forwardX += enemy->GetPositionX() - c.bot->GetPositionX(); forwardY += enemy->GetPositionY() - c.bot->GetPositionY(); }
    struct Spot {float x,y,z,length;}; std::vector<Spot> spots;
    for (AP::Point p : AP::RingCandidates({c.bot->GetPositionX(),c.bot->GetPositionY()},{4.f,8.f,12.f,18.f,26.f},24))
    {
        float const z=c.bot->GetMap()->GetHeight(p.x,p.y,c.bot->GetPositionZ()+4.f);
        // Do not seek "cover" behind the spawn gate/outside the fighting area.
        float const forward = (p.x-c.bot->GetPositionX())*forwardX + (p.y-c.bot->GetPositionY())*forwardY;
        if (forward < 0.f || z<=INVALID_HEIGHT || std::fabs(z-c.bot->GetPositionZ())>5.f || visible(p.x,p.y,z) || !NearArenaCover(c,p.x,p.y,z)) continue;
        bool safe=true;
        // Before: enemy->GetDistance(p) < 20.f for every role.
        for (Player* enemy : c.roster.enemies) if (enemy->GetDistance(p.x,p.y,z)<keepAway) safe=false;
        if (safe) spots.push_back({p.x,p.y,z,c.bot->GetDistance(p.x,p.y,z)});
    }
    std::sort(spots.begin(),spots.end(),[](Spot const& a,Spot const& b){return a.length<b.length;});
    int tried=0;
    for (auto const& spot : spots)
    {
        if (++tried>8) break;
        PathFinder path(c.bot); path.calculate(spot.x,spot.y,spot.z);
        auto const& points=path.getPath();
        bool const complete = (path.getPathType() & PATHFIND_NORMAL) &&
            !(path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT));
        float const error = points.empty() ? 1e9f : (points.back()-G3D::Vector3(spot.x,spot.y,spot.z)).length();
        float const forward = (spot.x-c.bot->GetPositionX())*forwardX + (spot.y-c.bot->GetPositionY())*forwardY;
        if (!AP::OpeningCoverAllowed(forward, complete, error)) continue;
        float length=0.f; bool safe=!points.empty() && WalkableRoute(c.bot->GetMap(), points);
        for (size_t i=1;i<points.size();++i)
        {
            length+=(points[i]-points[i-1]).length();
            for (Player* enemy : c.roster.enemies) if (enemy->GetDistance(points[i].x,points[i].y,points[i].z)<routeAway) safe=false;
        }
        if (!safe || length>spot.length*1.8f+2.f) continue;
        out=Decision(); out.move=true; out.x=spot.x; out.y=spot.y; out.z=spot.z; out.holdMs=1800;
        out.reason="sap_setup=1;cover=1"; return true;
    }
    return false;
}

bool ArenaBrain::OpenerHold(PlayerbotAI* ai)
{
    Ctx c;
    if (!MakeCtx(ai, c)) return false;
    EnsurePlan(c);
    if (c.bot->getClass()!=CLASS_ROGUE && !DruidHealerAmbulatory(c) && SapSetupPending(c)) return true;
    // 7 Nov 2026: ranged DPS and non-stealth healers wait for their melee to engage (AP::RangedOpenerHold).
    if (c.match->gatesOpen && !c.bot->HasStealthAura() && c.bot->getClass() != CLASS_ROGUE &&
        (c.healer || !IsMeleeClass(c.bot)))
    {
        bool meleeAlive = false, meleeEngaged = false;
        for (Player* a : c.roster.allies)
        {
            if (a == c.bot || !a->IsAlive() || IsHealer(a) || !IsMeleeClass(a)) continue;
            meleeAlive = true;
            Unit* v = a->GetVictim();
            if (v && v->IsPlayer() && a->GetDistance(v) <= 10.f) meleeEngaged = true;
        }
        float nearest = -1.f;
        for (Player* e : c.roster.enemies)
        {
            if (!ValidEnemy(c.bot, e, c.bg)) continue;
            float const d = c.bot->GetDistance(e);
            if (nearest < 0.f || d < nearest) nearest = d;
        }
        uint32 const since = WorldTimer::getMSTimeDiff(c.match->gatesOpen, c.now);
        if (AP::RangedOpenerHold(true, false, meleeAlive, meleeEngaged, since, nearest))
        {
            RecordDecision(ai, -1, "opener hold", "opener hold", "opening_hold", "ranged_wait_for_melee");
            return true;
        }
        // 17 Nov 2026 (P2/P16 opening): FindOpeningPillar confirmed the bot at a hidden pillar spot within the
        // last 1.5 s (it stops confirming once anyone of ours is in combat, an enemy is within 30 y, or 25 s pass).
        if (c.mem->openingPillarAt && WorldTimer::getMSTimeDiff(c.mem->openingPillarAt, c.now) <= 1500)
        {
            RecordDecision(ai, -1, "opener hold", "opener hold", "opening_hold", "opening_pillar");
            return true;
        }
    }
    return c.team->patient && c.match->gatesOpen && WorldTimer::getMSTimeDiff(c.match->gatesOpen, c.now) < c.team->holdMs;
}

// ------------------------------------------------------- generic action gate
bool ArenaBrain::MutesGenericAction(PlayerbotAI* ai, std::string const& name)
{
    auto traceMute = [&](bool muted, int line)
    {
        if (muted) RecordDecision(ai, -1, name, name, "policy_gate", "MutesGenericAction:"+std::to_string(line));
        return muted;
    };
    // Before: if (!Active(ai)) return false; -- Active excludes the waiting room.
    // Preparation needs its own gate: rest actions were cancelling successful mount/summon casts.
    Player* prepBot = ai ? ai->GetBot() : nullptr;
    BattleGround* prepBg = prepBot && prepBot->InArena() ? prepBot->GetBattleGround() : nullptr;
    if (Enabled() && prepBg && prepBg->GetStatus() == STATUS_WAIT_JOIN && prepBot->IsAlive())
    {
        bool const rest = name == "food" || name == "drink";
        bool const mountWindow = MountOpener(ai);
        if (rest && AP::PrepRestBlocked(mountWindow, prepBot->IsMounted(),
            prepBot->IsNonMeleeSpellCasted(false), name == "drink" ?
                prepBot->GetPowerPercent() : prepBot->GetHealthPercent()))
            return traceMute(true, __LINE__);

        // Finish preparation casts and keep the completed mount until the gates open.
        // Status/strategy bookkeeping must still run; combat policy below requires Active().
        bool const bookkeeping = name.find("bg ") == 0 || name.find("update ") == 0 || name == "check values";
        if (!bookkeeping && (prepBot->IsNonMeleeSpellCasted(false) ||
            (mountWindow && prepBot->IsMounted())))
            return traceMute(true, __LINE__);
        return false;
    }
    if (!Active(ai)) return false;
    // This arena action owns these casts, including while dependent boost strategies catch up.
    if (BurstControlActive(ai) && ManagedOffensiveCooldown(name) &&
        (name != "berserking" || !IsHealer(ai->GetBot()))) return traceMute(true, __LINE__);
    // 10 Nov 2026: once the gates are open (Active), "check mount state" may only dismount an already-mounted bot,
    // never initiate a new mount cast in combat/non-combat state transitions.
    if (name == "check mount state" && AP::ArenaUnmountedCheckMuted(true, ai->GetBot()->IsMounted()))
        return traceMute(true, __LINE__);
    // 6 Nov 2026 (P14, Blade's Edge /6, /7, /8): jump splines (`jump::chase`, "very often") ignore the arena's
    // pillar/M2 collision; Kinarin landed inside geometry and stood 80 s unable to heal his partner 5 y away.
    // Arena movement is routed (WalkableRoute) or not taken at all.
    if (name == "jump" || name.find("jump::") == 0 || name == "chase jump") return traceMute(true, __LINE__);
    // 7 Nov 2026 (Lessons L7, waiting room): the warlock's 10 s pet summon was cancelled by food/drink (sitting
    // interrupts the cast), then "no voidwalker" re-fired because the pet had not appeared yet: summon, drink,
    // summon... Drinking never outranks the pet in arenas, and a summon is not re-queued while one is casting.
    if (ai->GetBot()->getClass() == CLASS_WARLOCK && ai->GetBot()->InArena())
    {
        Player* wl = ai->GetBot();
        bool const summoning = wl->IsNonMeleeSpellCasted(false) && wl->GetCurrentSpell(CURRENT_GENERIC_SPELL) &&
            wl->GetCurrentSpell(CURRENT_GENERIC_SPELL)->m_spellInfo &&
            (wl->GetCurrentSpell(CURRENT_GENERIC_SPELL)->m_spellInfo->SpellFamilyName == SPELLFAMILY_WARLOCK) &&
            (wl->GetCurrentSpell(CURRENT_GENERIC_SPELL)->m_spellInfo->Effect[EFFECT_INDEX_0] == SPELL_EFFECT_SUMMON_PET ||
             wl->GetCurrentSpell(CURRENT_GENERIC_SPELL)->m_spellInfo->Effect[EFFECT_INDEX_0] == SPELL_EFFECT_SUMMON);
        bool const summonName = name.find("summon ") == 0;
        if (summoning && (summonName || name == "food" || name == "drink"))
            return traceMute(true, __LINE__);
        if ((name == "food" || name == "drink") && !wl->GetPet() && !wl->IsInCombat() &&
            (wl->GetHealthPercent() > 40.f || name == "drink"))
        {
            // Pet missing (it is dismissed on entering the arena): summon first while the prep timer allows.
            uint32 const mana = wl->GetPower(POWER_MANA), maxMana = std::max(1u, wl->GetMaxPower(POWER_MANA));
            if (100.f * mana / maxMana >= 20.f) return traceMute(true, __LINE__);
        }
    }
    // 7 Nov 2026 (P5/P7, Nagrand 3v3 17940495014351317/9, Lessons L8): Cish (Enhancement) hard-cast Healing Wave
    // on the warrior at 44% and 29% while the holy paladin was free and healing, with the Ret paladin at 35-44%
    // in melee reach. A DPS's cast-time heal waits for a real emergency (AP::DpsHardHealAllowed).
    if (!IsHealer(ai->GetBot()) && name.find("arena ") != 0)
    {
        std::string base = name;
        std::string::size_type const party = base.find(" on party");
        if (party != std::string::npos) base.erase(party);
        uint32 const id = (base.find("heal") != std::string::npos || base.find("light") != std::string::npos ||
            base.find("regrowth") != std::string::npos || base.find("touch") != std::string::npos) ? SpellIdFor(ai, base.c_str()) : 0;
        SpellEntry const* spell = id ? sSpellTemplate.LookupEntry<SpellEntry>(id) : nullptr;
        Ctx hc;
        if (spell && IsSpellHaveEffect(spell, SPELL_EFFECT_HEAL) && GetSpellCastTime(spell, ai->GetBot()) > 0 && MakeCtx(ai, hc))
        {
            Player* low = LowestAlly(hc.roster);
            bool freeHealer = false, killWindow = false;
            for (Player* a : hc.roster.allies)
                if (a != hc.bot && IsHealer(a) && ControlRemainingMs(a, true) <= 500) freeHealer = true;
            for (Player* e : hc.roster.enemies)
                if (ValidEnemy(hc.bot, e, hc.bg) && AP::DpsKillWindow(e->GetHealthPercent(), hc.bot->GetDistance(e),
                        IsMeleeClass(hc.bot), hc.bot->IsWithinLOSInMap(e))) killWindow = true;
            if (low && !AP::DpsHardHealAllowed(low->GetHealthPercent(), freeHealer, killWindow)) return traceMute(true, __LINE__);
        }
    }
    // 6 Nov 2026 (P10, /8): Uljei (Arms) spent Death Wish at 18.8 y and Recklessness at 12.4 y without sight
    // while kited round a pillar. Personal melee cooldowns wait for contact with the target in sight.
    if (name == "recklessness" || name == "death wish" || name == "adrenaline rush" || name == "blade flurry" ||
        name == "sweeping strikes")
    {
        Player* bot = ai->GetBot();
        Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        if (!target) target = bot->GetVictim();
        bool const reach = target && target->IsAlive() &&
            AP::MeleeCooldownInReach(bot->GetDistance(target), 5.f, bot->IsWithinLOSInMap(target));
        if (!reach) return traceMute(true, __LINE__);
    }
    BotMemory const& laneMemory = Match(ai->GetBot()->GetBattleGround())->bots[Raw(ai->GetBot()->GetObjectGuid())];
    if (laneMemory.healingLaneRecovery && laneMemory.movementPending && HealingLaneRecoveryNeeded(ai))
    {
        static std::unordered_set<std::string> const replacesRecovery =
        {
            "melee", "shoot", "charge", "intercept", "attack enemy player", "attack arena kill target",
            "arena tactics", "arena opening", "arena ranged pressure", "arena melee pressure", "arena cc", "arena retreat"
        };
        if (replacesRecovery.count(name)) return traceMute(true, __LINE__);
    }
    // Do not let a new hard damage cast cancel an accepted healing-lane return.
    if (name.find("arena ") != 0 && HoldingPosition(ai) && HealingLaneRecoveryNeeded(ai))
    {
        uint32 const id = SpellIdFor(ai, name.c_str());
        SpellEntry const* spell = id ? sSpellTemplate.LookupEntry<SpellEntry>(id) : nullptr;
        if (spell && GetSpellCastTime(spell, ai->GetBot()) > 0 && !IsPositiveSpell(spell)) return traceMute(true, __LINE__);
    }
    if (MountCasting(ai) && name != "check mount state" && name.find("bg ") != 0 && name.find("update ") != 0 &&
        (name.find("arena ") == 0 || name == "attack enemy player" || name == "dps assist" || name == "tank assist" ||
         name == "reach melee" || name == "reach spell" || name == "follow" || name == "move random" || name == "charge" || name == "intercept"))
        return traceMute((name != "arena rescue cc" && name != "arena defensive" && name != "arena trinket" && name != "arena interrupt"), __LINE__);
    // 25 Oct 2026 (P2/P4): a healer hidden at its pillar to drink is not pulled back into the fight
    // (arena tactics/attack at ACTION_HIGH outrank the generic drink at 2.5-3, and any hostile cast keeps combat).
    if (laneMemory.drinkHideUntil && WorldTimer::getMSTime() < laneMemory.drinkHideUntil)
    {
        static std::unordered_set<std::string> const drinkHold =
        {
            "arena tactics", "attack enemy player", "attack arena kill target", "dps assist", "arena cc", "arena opening",
            "reach spell", "reach melee", "follow", "move random", "arena ranged pressure"
        };
        if (drinkHold.count(name)) return traceMute(true, __LINE__);
    }
    Ctx opening;
    if (MakeCtx(ai,opening) && DruidStealthHold(opening) && (name == "tree of life" || name == "caster form")) return traceMute((true), __LINE__);
    if (MakeCtx(ai,opening) && opening.bot->getClass()!=CLASS_ROGUE && !DruidHealerAmbulatory(opening) && SapSetupPending(opening))
    {
        static std::unordered_set<std::string> const engage={"attack arena kill target","attack enemy player","dps assist","tank assist",
            "arena ranged pressure","arena melee pressure","arena cc","arena peel","arena leash","arena healer kite",
            "reach melee","reach spell","follow","move random","pet attack","shoot","melee","charge","intercept"};
        if (engage.count(name)) return traceMute((true), __LINE__);
        // Class rotations may still have a stale target from selection; delay hostile casts until Sap or contact.
        Unit* target=ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        if (target && !opening.roster.Ally(target) && name!="arena opening" && name!="arena tactics" &&
            name!="check mount state" && name.find("bg ")!=0 && name.find("update ")!=0 &&
            name.find("heal")==std::string::npos && name.find(" on party")==std::string::npos &&
            name!="arena druid heal" && name!="arena defensive" && name!="arena trinket" && name!="arena rescue cc") return traceMute((true), __LINE__);
    }
    if (ai->GetBot()->getClass() == CLASS_SHAMAN && IsHealer(ai->GetBot()) &&
        (name == "windfury totem" || name == "wrath of air totem"))
    {
        Ctx c;
        if (MakeCtx(ai, c))
        {
            bool meleePartner = false;
            for (Player* ally : c.roster.allies)
                if (ally != c.bot && !IsHealer(ally) && IsMeleeClass(ally)) meleePartner = true;
            uint32 const windfury = SpellIdFor(ai, "windfury totem");
            bool const preferWindfury = AP::ArenaWindfuryPreferred(meleePartner, windfury && c.bot->HasSpell(windfury),
                ai->HasStrategy("totem air windfury", BotState::BOT_STATE_COMBAT), ai->HasStrategy("totem air wrath", BotState::BOT_STATE_COMBAT));
            if ((name == "windfury totem") != preferWindfury) return traceMute((true), __LINE__);
        }
    }
    if (Cfg().peels && ai->GetBot()->getClass() == CLASS_SHAMAN && name.find("frost shock") == 0) return traceMute((true), __LINE__);
    // Arena retreat owns melee flight too; generic flee has no healer/advantage context.
    if (!IsHealer(ai->GetBot()) && (name == "flee" || name == "runaway" || name == "move out of enemy contact")) return traceMute((true), __LINE__);
    // Nagrand /11: Cannibalize after a kill stopped engine ticks while opponents were alive.
    if (name == "cannibalize") return traceMute((true), __LINE__);
    if (name == "use bandage" || name == "first aid" || name == "bandage")
    {
        Ctx c;
        if (!MakeCtx(ai, c) || c.bot->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE) ||
            c.bot->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE_PERCENT) || c.bot->HasAuraType(SPELL_AURA_PERIODIC_LEECH)) return traceMute((true), __LINE__);
        for (Player* enemy : c.roster.enemies)
        {
            // A missing attack victim does not mean the bot is safely behind cover.
            if (c.bot->IsWithinLOSInMap(enemy)) return traceMute((true), __LINE__);
            if (IsMeleeClass(enemy) && !AP::SafeControlCast(8000,
                AP::MeleeArrivalMs(c.bot->GetDistance(enemy), enemy->GetSpeed(MOVE_RUN), MeleeStoppedMs(enemy),
                    GapReady(enemy, c.bot, true)))) return traceMute((true), __LINE__);
        }
    }
    if (ai->GetBot()->getClass() == CLASS_ROGUE)
    {
        Ctx c;
        if (MakeCtx(ai, c) && RogueRecovery(c))
        {
            static std::unordered_set<std::string> const survival = {
                "arena retreat", "arena leash", "arena defensive", "arena trinket", "arena rescue cc", "arena interrupt",
                "evasion", "cloak of shadows", "sprint", "preparation", "vanish", "use trinket", "healthstone", "healing potion", "use bandage", "try emergency"
            };
            bool const maintenance = name.find("set ") == 0 && name != "set behind";
            if (!survival.count(name) && !maintenance && name.find("bg ") != 0 && name.find("update ") != 0 &&
                name.find("use id::") != 0 && name != "food" && name != "drink" && name != "bandage") return traceMute((true), __LINE__);
        }
    }
    if (ai->GetBot()->HasStealthAura() && (name == "unstealth" || name == "remove stealth")) return traceMute((true), __LINE__);
    // The brain owns control cooldowns so generic class actions cannot spend a
    // reserved rescue ability behind its back. Its direct casts bypass this gate.
    if (Cfg().peels)
        for (ArenaSpell const& s : SPELLS)
            if ((s.use & (U_CC | U_PEEL)) && !(s.use & U_SNARE) &&
                (name == s.name || name.find(std::string(s.name) + " on ") == 0)) return traceMute((true), __LINE__);
    if (Cfg().healerCc && ai->GetBot()->getClass() == CLASS_MAGE && name.find("polymorph") == 0) return traceMute((true), __LINE__);
    if (name.find("intimidating shout") == 0)
    {
        Ctx c;
        if (MakeCtx(ai, c))
        {
            Unit* kill = TeamKillTarget(c);
            if (!PurposefulShout(c, kill ? kill->GetHealthPercent() : 100.f)) return traceMute((true), __LINE__);
        }
    }
    if (!IsHealer(ai->GetBot()) && Cfg().smartTargeting &&
        (name == "dps assist" || name == "tank assist" || name == "attack least hp target"))
        return traceMute((true), __LINE__);
    // 19 Oct 2026 (second review). Ranged DPS spacing is owned by the arena kite (it keeps the
    // healer lane and runs during CC windows); generic flee ran the warlock in place.
    if (!IsHealer(ai->GetBot()) && !IsMeleeClass(ai->GetBot()) &&
        (name == "flee" || name == "runaway" || name == "move out of enemy contact")) return traceMute((true), __LINE__);
    // Players turn; walking behind them costs a warrior its swings. Rogues keep it (Ambush/Backstab).
    if (name == "set behind" && ai->GetBot()->getClass() != CLASS_ROGUE) return traceMute((true), __LINE__);
    if (ai->GetBot()->getClass() == CLASS_WARRIOR && (name == "heroic strike" || name == "cleave"))
    {
        Ctx c;
        if (MakeCtx(ai, c))
        {
            uint32 const ms = SpellIdFor(ai, "mortal strike");
            if (ms && c.bot->HasSpell(ms))
            {
                uint32 readyIn = 0;
                if (!c.bot->IsSpellReady(ms))
                {
                    uint32 const since = c.mem->lastMortalStrike ? WorldTimer::getMSTimeDiff(c.mem->lastMortalStrike, c.now) : 6000u;
                    readyIn = since < 6000u ? 6000u - since : 1000u;
                }
                if (!AP::HeroicStrikeAllowed(c.bot->GetPower(POWER_RAGE) / 10, readyIn)) return traceMute((true), __LINE__);
            }
        }
    }
    static std::unordered_set<std::string> const interrupts =
    {
        "kick", "pummel", "shield bash", "counterspell", "silence", "spell lock", "silencing shot",
        "feral charge - bear", "arcane torrent", "wind shear"
    };
    static std::string const healerSuffix = " on enemy healer";
    if (Cfg().interrupts &&
        (interrupts.count(name) || (name.size() > healerSuffix.size() &&
         name.compare(name.size() - healerSuffix.size(), healerSuffix.size(), healerSuffix) == 0)))
        return traceMute((true), __LINE__);
    if (IsHealer(ai->GetBot()))
    {
        Ctx c;
        if (MakeCtx(ai, c))
        {
            bool const pressure = UnderMeleePressure(c);
            if (c.bot->getClass() == CLASS_DRUID)
            {
                if ((name == "caster form" || name == "tree of life") && HoldManaBurnForm(c))
                    return traceMute(true, __LINE__);
                if (name == "tree of life" && pressure) return traceMute((true), __LINE__);
                // Fifth review: Tree was left for a Cyclone or a CC relay is pending; do not re-enter.
                if (name == "tree of life" && c.now < c.mem->treeHoldUntil) return traceMute((true), __LINE__);
                // 10 Nov 2026: while in Travel/Bear/Cat form, generic druid heals cannot be cast directly and
                // otherwise loop as failed actions (Knumocke /9: 15 failed rejuvenation on party in Travel Form).
                if ((EscapeForm(c.bot) || c.bot->GetShapeshiftForm() == FORM_CAT) &&
                    (name.find("rejuvenation") == 0 || name.find("lifebloom") == 0 || name.find("regrowth") == 0 ||
                     name.find("healing touch") == 0 || name.find("swiftmend") == 0 || name.find("tranquility") == 0))
                    return traceMute((true), __LINE__);
                // A mid-fight Rebirth took the druid from 22% to 1.5% mana (19 Oct 2026):
                // only with mana to spare and no melee able to reach the 2 s cast.
                if (name.find("rebirth") == 0)
                {
                    float const mana = 100.f * c.bot->GetPower(POWER_MANA) / std::max(1u, c.bot->GetMaxPower(POWER_MANA));
                    if (mana < 40.f || pressure || !SafeHealerCast(c, SpellIdFor(ai, "rebirth"))) return traceMute((true), __LINE__);
                }
                if (name.find("regrowth") == 0 || name.find("healing touch") == 0 || name.find("tranquility") == 0)
                {
                    std::string const spell = name.substr(0, name.find(" on "));
                    uint32 const id = SpellIdFor(ai, spell.c_str());
                    SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(id);
                    float distance = 999.f;
                    for (Player* e : c.roster.enemies) if (IsMeleeClass(e)) distance = std::min(distance, c.bot->GetDistance(e));
                    if (!info || (name.find("tranquility") == 0 && distance < 30.f) ||
                        !AP::DruidHardHealSafe(info ? GetSpellCastTime(info, c.bot) : 1, distance, SafeHealerCast(c, id))) return traceMute((true), __LINE__);
                }
            }
            if (name.find("cyclone") == 0 || name.find("entangling roots") == 0 || name.find("hibernate") == 0)
            {
                std::string const spell = name.substr(0, name.find(" on "));
                if (!SafeHealerCast(c, SpellIdFor(ai, spell.c_str()))) return traceMute((true), __LINE__);
            }
            Player* criticalAlly = LowestAlly(c.roster);
            Player* criticalOther = LowestAlly(c.roster, c.bot);
            bool const emergencyHeal = (criticalAlly && criticalAlly->GetHealthPercent() < 30.f) ||
                (criticalOther && criticalOther->GetHealthPercent() < 40.f);
            bool const cannotEscape = !ai->CanMove() || c.bot->hasUnitState(UNIT_STAT_ROOT);
            if (name.find("holy light") == 0 || name.find("flash of light") == 0 ||
                name.find("greater heal") == 0 || name == "heal" || name.find("heal on ") == 0 ||
                name.find("lesser heal") == 0 || name.find("flash heal") == 0 || name.find("binding heal") == 0 ||
                name.find("prayer of healing") == 0)
            {
                std::string const spell = name.substr(0, name.find(" on "));
                uint32 const hid = SpellIdFor(ai, spell.c_str());
                SpellEntry const* hinfo = hid ? sSpellTemplate.LookupEntry<SpellEntry>(hid) : nullptr;
                bool meleeOnHealer = false;
                for (Player* e : c.roster.enemies)
                    if (MeleePressure(c, e) && (TargetedByEnemy(c, e, c.bot) || c.bot->GetDistance(e) <= 10.f))
                        meleeOnHealer = true;
                // 10 Nov 2026 (Keelestra /9): Greater Heal (25213), Heal (6064), Lesser Heal (2053), Holy Light,
                // and Prayer of Healing (> 1.7 s) are always muted when a melee is on the healer, even during an
                // emergency or root, so the healer uses instants (PW:S, PoM, Renew, Pain Suppression) or Flash Heal.
                if (hinfo && AP::HealerLongCastMuted(meleeOnHealer, EffectiveCastMs(c.bot, hinfo), SafeHealerCast(c, hid)))
                    return traceMute((true), __LINE__);
                if (!emergencyHeal && !cannotEscape && !SafeHealerCast(c, hid)) return traceMute((true), __LINE__);
            }
            if (c.bot->getClass() == CLASS_SHAMAN &&
                (name.find("healing wave") == 0 || name.find("lesser healing wave") == 0 || name.find("chain heal") == 0))
            {
                std::string const spell = name.substr(0, name.find(" on "));
                if (!emergencyHeal && !cannotEscape && !SafeHealerCast(c, SpellIdFor(ai, spell.c_str()))) return traceMute((true), __LINE__);
                Player* other = LowestAlly(c.roster, c.bot);
                if (!emergencyHeal && !cannotEscape && EscapeForm(c.bot) && HoldingPosition(ai) && pressure &&
                    (!other || other->GetHealthPercent() >= 40.f) && !SwiftnessReady(c.bot)) return traceMute((true), __LINE__);
            }
            // Generic form preparation must not immediately undo a short escape.
            Player* low = LowestAlly(c.roster);
            bool const recovering = low && low->GetHealthPercent() < 85.f && c.mem->escapeFormSince &&
                WorldTimer::getMSTimeDiff(c.mem->escapeFormSince, c.now) >= 2500;
            bool const holdBear = c.bot->getClass() == CLASS_DRUID && pressure;
            bool holdWolf = false;
            if (c.bot->getClass() == CLASS_SHAMAN && EscapeForm(c.bot))
            {
                Player* other = LowestAlly(c.roster, c.bot);
                for (Player* enemy : c.roster.enemies)
                    if (MeleePressure(c, enemy) && AP::HoldHealerEscape(true, c.bot->GetDistance(enemy), GapReady(enemy, c.bot, true),
                        other ? other->GetHealthPercent() : 100.f, c.bot->GetHealthPercent(),
                        c.mem->escapeFormSince ? WorldTimer::getMSTimeDiff(c.mem->escapeFormSince, c.now) : 600000u)) holdWolf = true;
            }
            if (EscapeForm(c.bot) && (holdBear || holdWolf || (!recovering && (!low || low->GetHealthPercent() >= 55.f))) &&
                (name == "caster form" || name == "tree of life"))
                for (Player* e : c.roster.enemies)
                    if (MeleePressure(c, e) && (c.bot->GetDistance(e) <= 14.f || GapReady(e, c.bot))) return traceMute((true), __LINE__);
            // Kite movement owns fleeing; generic flee uses the attack target and
            // does not preserve the injured teammate's healing lane.
            if (name == "flee" || name == "runaway" || name == "move out of enemy contact") return traceMute((true), __LINE__);
        }
    }
    // 9 Nov 2026 (P18): a caster on raised ground does not walk down after its target while the height pays
    // (a firing lane in the last 6 s, or just arrived); the peek finds a lane on its own level instead.
    if (name == "reach spell" && Cfg().highGround && !IsHealer(ai->GetBot()) && !IsMeleeClass(ai->GetBot()))
    {
        Ctx c;
        if (MakeCtx(ai, c) && Perched(c) && AP::PerchHoldsReach(
                c.mem->lastLaneAt ? WorldTimer::getMSTimeDiff(c.mem->lastLaneAt, c.now) : 600000u,
                c.mem->perchArrivedAt ? WorldTimer::getMSTimeDiff(c.mem->perchArrivedAt, c.now) : 600000u))
            return traceMute(true, __LINE__);
    }
    // 10 Nov 2026 (Donso /9, Haalen /8): a DPS does not chase its target behind a pillar ("reach melee",
    // "reach spell", "charge", "intercept", "follow") while its own healer is casting a heal on it or while
    // it is hurt (< 75% HP) and chasing would break the healer's sight/range.
    if (!IsHealer(ai->GetBot()) &&
        (name == "reach melee" || name == "reach spell" || name == "charge" || name == "intercept" ||
         name == "feral charge - bear" || name == "shadowstep" || name == "follow"))
    {
        Ctx c;
        if (MakeCtx(ai, c))
            if (Player* healer = OwnHealer(c))
            {
                Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
                if (!target || !target->IsPlayer() || !c.roster.Enemy(target)) target = c.bot->GetVictim();
                if (!target || !target->IsPlayer() || !c.roster.Enemy(target)) target = TeamKillTarget(c);
                if (AP::DpsHoldHealingLane(c.bot->GetHealthPercent(), healer->IsAlive(),
                        c.bot->IsWithinLOSInMap(healer), c.bot->GetDistance(healer), HealerCastingOnAlly(healer, c.bot),
                        target ? healer->IsWithinLOSInMap(target) : true, target ? healer->GetDistance(target) : 0.f,
                        target ? target->GetHealthPercent() : 100.f))
                    return traceMute(true, __LINE__);
            }
    }
    static std::unordered_set<std::string> const movement =
    {
        "reach spell", "reach melee", "reach party member to heal", "reach party member for totem", "move random",
        "follow", "flee", "runaway", "move out of enemy contact", "flee with pet"
    };
    return traceMute((movement.count(name) && HoldingPosition(ai)), __LINE__);
}

// ------------------------------------------------------- match observation
namespace
{
    std::string TelemetryField(std::string value)
    {
        for (char& ch : value) if (ch == '|' || ch == ';' || ch == '=' || ch == '\n' || ch == '\r') ch = ' ';
        return value;
    }
    Player* TracedBot(PlayerbotAI* ai)
    {
        Player* p = ai ? ai->GetBot() : nullptr;
        return Cfg().log && p && !IsHuman(p) && p->IsInWorld() && !p->IsBeingTeleported() && p->InArena() ? p : nullptr;
    }
}

void ArenaBrain::RecordEngineTick(PlayerbotAI* ai)
{
    if (!Cfg().log) return;
    if (Player* p = TracedBot(ai)) ++Match(p->GetBattleGround(), true)->bots[Raw(p->GetObjectGuid())].engineTicks;
}

void ArenaBrain::RecordDecision(PlayerbotAI* ai, int state, std::string const& requested,
    std::string const& resolved, char const* stage, std::string const& reason, float priority,
    uint32 spell, int nativeResult, Unit* target)
{
    if (!Cfg().log) return;
    Player* p = TracedBot(ai);
    if (!p) return;
    BotMemory& mem = Match(p->GetBattleGround(), true)->bots[Raw(p->GetObjectGuid())];
    if (mem.traceName.empty()) mem.traceName = p->GetName();
    bool const validTarget = target && target->IsInWorld() && target->GetMap() == p->GetMap();
    mem.decisions.Record(state, requested, resolved, stage, reason, priority, Now(), mem.engineTicks,
        spell, nativeResult, validTarget ? Raw(target->GetObjectGuid()) : 0, validTarget ? p->GetDistance(target) : -1.f);
}

void ArenaBrain::RecordEngineResult(PlayerbotAI* ai, int state, int iterations, int budget, bool executed, uint32 queued)
{
    if (!Cfg().log) return;
    Player* p = TracedBot(ai);
    if (!p) return;
    BotMemory& mem = Match(p->GetBattleGround(), true)->bots[Raw(p->GetObjectGuid())];
    mem.lastIterations=iterations; mem.lastBudget=budget; mem.lastQueued=queued;
    if (!executed) ++mem.noActionTicks;
    if (!executed && iterations > budget && queued)
    {
        ++mem.budgetExhaustedTicks;
        RecordDecision(ai, state, "engine", "engine", "engine_budget", "no_action_budget_exhausted", float(iterations));
    }
}

bool ArenaBrain::RecordMovement(PlayerbotAI* ai, std::string const& action, uint32 map, float x, float y, float z, int line, bool result)
{
    if (!Cfg().log) return result;
    Player* p = TracedBot(ai);
    if (!p) return result;
    BotMemory& mem = Match(p->GetBattleGround(), true)->bots[Raw(p->GetObjectGuid())];
    if (mem.traceName.empty()) mem.traceName=p->GetName();
    auto e = mem.decisions.Record(-1, action, action, result ? "movement_return_true" : "movement_return_false",
        "MovementActions.cpp:"+std::to_string(line), 0, Now(), mem.engineTicks);
    if (e)
    {
        if (!e->movement) { e->firstX=x; e->firstY=y; e->firstZ=z; }
        e->movement=true; e->moveMap=map; e->lastX=x; e->lastY=y; e->lastZ=z;
    }
    return result;
}

void ArenaBrain::RecordAction(PlayerbotAI* ai, std::string const& action, char const* result)
{
    if (!Cfg().log) return;
    Player* p = TracedBot(ai);
    if (!p) return;
    int const index = !strcmp(result, "selected") ? 0 : !strcmp(result, "executed") ? 1 : !strcmp(result, "failed") ? 2 : -1;
    if (index < 0) return;
    BotMemory& mem = Match(p->GetBattleGround(), true)->bots[Raw(p->GetObjectGuid())];
    ++mem.actionCounts[action][index];
    if (index == 1)
    {
        ++mem.executedActions; mem.lastAction = action;
        if (p->getClass()==CLASS_ROGUE && p->GetHealthPercent()<=45.f && (action=="vanish" || action=="stealth"))
        { mem.rogueRecoveryUntil=Now()+12000; p->AttackStop(); }
    }
    if (index == 2) ++mem.failedActions;
}

void ArenaBrain::ObserveMatch(BattleGround* bg, int32_t winner)
{
    if (!Cfg().log || !bg || !bg->IsArena() || bg->GetPlayers().empty()) return;
    auto match = Match(bg, true);
    if (match->telemetryEnded) return;
    uint32 const now = Now();
    int const status = int(bg->GetStatus());
    bool const ending = winner >= 0;
    bool const changed = match->observedStatus != status;
    if (!match->observedStarted && status == STATUS_IN_PROGRESS) match->observedStarted = now;
    if (!ending && !changed && match->observedAt && WorldTimer::getMSTimeDiff(match->observedAt, now) < 1000) return;
    match->observedAt = now;
    match->observedStatus = status;
    std::ostringstream base;
    base << "arena=" << bg->GetInstanceId() << " | map=" << bg->GetMapId()
         << " | bracket=" << uint32(bg->GetArenaType()) << " | rated=" << (bg->IsRated() ? 1 : 0)
         << " | status=" << status << " | elapsed_ms=" << (match->observedStarted ? WorldTimer::getMSTimeDiff(match->observedStarted, now) : 0);
    if (changed || ending)
    {
        std::string phase = ending ? "ended" : status == STATUS_IN_PROGRESS ? "started" : "waiting";
        LogLine(base.str() + " | event=match | phase=" + phase + " | winner=" +
            (ending ? winner == int32(ALLIANCE) ? "A" : winner == int32(HORDE) ? "H" : "draw" : "unknown") +
            " | brain_enabled=" + (Cfg().enabled ? "1" : "0"));
    }
    for (auto const& entry : bg->GetPlayers())
    {
        uint64 const guid = Raw(entry.first);
        std::ostringstream identity;
        identity << base.str() << " | team=" << (entry.second.playerTeam == ALLIANCE ? "A" : "H") << " | guid=" << guid;
        BotMemory& mem = match->bots[guid];
        // Flush even if this participant just became unavailable; otherwise the
        // last failure interval could disappear during removal/teleport.
        for (auto const& item : mem.decisions.entries)
        {
            auto const& e = item.second;
            std::ostringstream trace;
            trace << identity.str() << " | event=decision | bot=" << TelemetryField(mem.traceName)
                << " | state=" << e.state << " | requested=" << TelemetryField(e.requested)
                << " | resolved=" << TelemetryField(e.resolved) << " | stage=" << TelemetryField(e.stage)
                << " | reason=" << TelemetryField(e.reason) << " | count=" << e.count
                << " | first_ago_ms=" << WorldTimer::getMSTimeDiff(e.firstMs, now)
                << " | last_ago_ms=" << WorldTimer::getMSTimeDiff(e.lastMs, now)
                << " | first_tick=" << e.firstTick << " | last_tick=" << e.lastTick
                << " | priority_min=" << e.minPriority << " | priority_max=" << e.maxPriority
                << " | spell_id=" << e.spell << " | native_result=" << e.nativeResult
                << " | target_guid=" << e.target << " | distance=" << e.distance;
            if (e.movement)
                trace << " | move_map=" << e.moveMap << " | first_to=" << e.firstX << ',' << e.firstY << ',' << e.firstZ
                      << " | last_to=" << e.lastX << ',' << e.lastY << ',' << e.lastZ;
            LogLine(trace.str());
        }
        if (mem.decisions.occurrences)
            LogLine(identity.str() + " | event=decision_coverage | bot=" + TelemetryField(mem.traceName) +
                " | occurrences=" + std::to_string(mem.decisions.occurrences) +
                " | dropped=" + std::to_string(mem.decisions.dropped) + " | key_limit=128");
        mem.decisions.Clear();
        Player* p = sObjectMgr.GetPlayer(entry.first);
        if (!p || !p->IsInWorld() || p->IsBeingTeleported() || p->GetBattleGround() != bg)
        {
            LogLine(identity.str() + " | event=snapshot | available=0");
            continue;
        }
        bool const human = IsHuman(p);
        Unit* victim = p->GetVictim();
        if (victim && (!victim->IsInWorld() || victim->GetMap() != p->GetMap())) victim = nullptr;
        Unit* aiTarget = nullptr;
        std::string combatStrategies, noncombatStrategies;
        if (!human && p->GetPlayerbotAI())
        {
            PlayerbotAI* pai = p->GetPlayerbotAI();
            aiTarget = pai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
            if (aiTarget && (!aiTarget->IsInWorld() || aiTarget->GetMap() != p->GetMap())) aiTarget = nullptr;
            for (auto name : pai->GetStrategies(BotState::BOT_STATE_COMBAT)) { combatStrategies += std::string(name); combatStrategies += ','; }
            for (auto name : pai->GetStrategies(BotState::BOT_STATE_NON_COMBAT)) { noncombatStrategies += std::string(name); noncombatStrategies += ','; }
        }
        Spell* currentSpell = p->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (!currentSpell) currentSpell = p->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
        Unit* spellTarget = currentSpell ? currentSpell->m_targets.getUnitTarget() : nullptr;
        BattleGroundScore const* score = nullptr;
        for (auto it = bg->GetPlayerScoresBegin(); it != bg->GetPlayerScoresEnd(); ++it)
            if (it->first == entry.first) { score = it->second; break; }
        std::ostringstream sample;
        sample << identity.str() << " | event=snapshot | available=1 | bot=" << p->GetName()
               << " | human=" << (human ? 1 : 0) << " | class=" << uint32(p->getClass())
               << " | spec=" << AiFactory::GetPlayerSpecTab(p) << " | healer=" << (IsHealer(p) ? 1 : 0)
               << " | alive=" << (p->IsAlive() ? 1 : 0) << " | hp=" << Fmt(p->GetHealthPercent())
               << " | mana=" << (p->GetMaxPower(POWER_MANA) ? Fmt(100.f * p->GetPower(POWER_MANA) / p->GetMaxPower(POWER_MANA)) : "-1")
               << " | x=" << Fmt(p->GetPositionX()) << " | y=" << Fmt(p->GetPositionY()) << " | z=" << Fmt(p->GetPositionZ())
               << " | moving=" << (p->IsMoving() ? 1 : 0) << " | combat=" << (p->IsInCombat() ? 1 : 0)
               << " | form=" << uint32(p->GetShapeshiftForm())
               << " | stealth=" << (p->HasStealthAura() ? 1 : 0)
               << " | casting=" << (p->IsNonMeleeSpellCasted(true) ? 1 : 0) << " | control_ms=" << ControlRemainingMs(p, true)
               << " | cast_id=" << (currentSpell && currentSpell->m_spellInfo ? currentSpell->m_spellInfo->Id : 0)
               << " | cast_remaining_ms=" << (currentSpell ? currentSpell->GetCastedTime() : 0)
               << " | cast_target_guid=" << (spellTarget ? Raw(spellTarget->GetObjectGuid()) : 0)
               << " | cast_interruptible=" << (currentSpell && currentSpell->IsInterruptible() ? 1 : 0)
               << " | victim=" << Name(victim) << " | victim_guid=" << (victim ? Raw(victim->GetObjectGuid()) : 0)
               << " | distance=" << (victim ? Fmt(p->GetDistance(victim)) : "-1")
               << " | victim_los=" << (victim && p->IsWithinLOSInMap(victim) ? 1 : 0)
               << " | damage=" << (score ? score->GetDamageDone() : 0) << " | healing=" << (score ? score->GetHealingDone() : 0)
               << " | deaths=" << (score ? score->GetDeaths() : 0) << " | engine_ticks=" << mem.engineTicks
               << " | executed=" << mem.executedActions << " | failed=" << mem.failedActions << " | brain_contexts=" << mem.contexts
               << " | last_action=" << TelemetryField(mem.lastAction) << " | final=" << (ending ? 1 : 0);
        sample << " | ai_target_guid=" << (aiTarget ? Raw(aiTarget->GetObjectGuid()) : 0)
               << " | combat_strategies=" << TelemetryField(combatStrategies)
               << " | noncombat_strategies=" << TelemetryField(noncombatStrategies)
               << " | decision_trace=1 | no_action_ticks=" << mem.noActionTicks
               << " | budget_exhausted_ticks=" << mem.budgetExhaustedTicks
               << " | last_iterations=" << mem.lastIterations << " | last_budget=" << mem.lastBudget
               << " | last_queue=" << mem.lastQueued << " | arena_hold=" << (now < mem.holdUntil ? 1 : 0);
        // Directed live sight for every available participant, including allies.
        // This is geometric sight, not spell readiness or stealth detection.
        sample << " | spatial_v=1 | collision_height=" << Fmt(p->GetCollisionHeight()) << " | sight=";
        for (auto const& other : bg->GetPlayers())
        {
            if (other.first == entry.first) continue;
            Player* q = sObjectMgr.GetPlayer(other.first);
            if (!q || !q->IsInWorld() || q->IsBeingTeleported() || q->GetBattleGround() != bg || q->GetMap() != p->GetMap()) continue;
            sample << Raw(other.first) << ':' << (p->IsWithinLOSInMap(q) ? 1 : 0) << ',';
        }
        LogLine(sample.str());
        for (auto const& action : mem.actionCounts)
            LogLine(identity.str() + " | event=action | bot=" + p->GetName() + " | action=" + TelemetryField(action.first) +
                " | selected=" + std::to_string(action.second[0]) + " | executed=" + std::to_string(action.second[1]) +
                " | failed=" + std::to_string(action.second[2]));
        mem.actionCounts.clear();
    }
    match->telemetryEnded = ending;
}

void ArenaBrain::RecordDamage(Unit* victim, Unit* attacker, uint32_t damage, uint32_t healthBefore,
    uint32_t spell, uint32_t damageType, uint32_t school)
{
    if (!Cfg().log || !victim || victim->GetTypeId() != TYPEID_PLAYER || !damage) return;
    Player* p = static_cast<Player*>(victim);
    BattleGround* bg = p->GetBattleGround();
    if (!bg || !bg->IsArena()) return;
    auto match = Match(bg, true);
    if (!match->observedStarted) return;
    std::ostringstream out;
    out << "event=damage | spatial_v=1 | arena=" << bg->GetInstanceId() << " | map=" << bg->GetMapId()
        << " | elapsed_ms=" << WorldTimer::getMSTimeDiff(match->observedStarted, Now())
        << " | bot=" << TelemetryField(p->GetName()) << " | guid=" << Raw(p->GetObjectGuid())
        << " | attacker_guid=" << (attacker ? Raw(attacker->GetObjectGuid()) : 0)
        << " | attacker_type=" << (attacker ? uint32(attacker->GetTypeId()) : 0)
        << " | spell_id=" << spell << " | damage_type=" << damageType << " | school=" << school
        << " | damage=" << damage << " | health_before=" << healthBefore << " | health_after=" << p->GetHealth()
        << " | x=" << Fmt(p->GetPositionX()) << " | y=" << Fmt(p->GetPositionY()) << " | z=" << Fmt(p->GetPositionZ());
    if (attacker && attacker->IsInWorld() && attacker->GetMap() == p->GetMap())
        out << " | attacker_x=" << Fmt(attacker->GetPositionX()) << " | attacker_y=" << Fmt(attacker->GetPositionY())
            << " | attacker_z=" << Fmt(attacker->GetPositionZ());
    // Impact location is not the cast-start location; DoTs/projectiles may land behind cover.
    LogLine(out.str());
}

// ---------------------------------------------------------------- logging
void ArenaBrain::LogLine(std::string const& line)
{
    if (!Cfg().log) return;
    // Serialize sequence assignment with the write, across all arena map threads.
    static std::mutex logMutex;
    static uint64 sequence = 0;
    static auto const session = std::chrono::system_clock::now().time_since_epoch().count();
    std::lock_guard<std::mutex> guard(logMutex);
    if (!sequence)
    {
        std::ostringstream config;
        config << "event=session | snapshot_ms=1000 | decision_trace=1 | decision_key_limit=128 | brain_enabled=" << (Cfg().enabled ? 1 : 0)
               << " | templates_enabled=" << (sPlayerbotAIConfig.arenaTemplate.enabled ? 1 : 0)
               << " | ally_skill=" << Cfg().allySkill << " | enemy_skill=" << Cfg().enemySkill << " | base2=" << Cfg().skill.base2
               << " | base3=" << Cfg().skill.base3 << " | base5=" << Cfg().skill.base5
               << " | rating_floor=" << Cfg().skill.ratingFloor << " | rating_ceiling=" << Cfg().skill.ratingCeiling;
        sPlayerbotAIConfig.log("PlayerBotArena.log", "%s | v=2 | session=%lld | seq=%llu | build=" __DATE__ " " __TIME__ " | %s",
            sPlayerbotAIConfig.GetTimestampStr().c_str(), static_cast<long long>(session),
            static_cast<unsigned long long>(++sequence), config.str().c_str());
    }
    sPlayerbotAIConfig.log("PlayerBotArena.log", "%s | v=2 | session=%lld | seq=%llu | build=" __DATE__ " " __TIME__ " | %s",
        sPlayerbotAIConfig.GetTimestampStr().c_str(), static_cast<long long>(session),
        static_cast<unsigned long long>(++sequence), line.c_str());
}

void ArenaBrain::Log(PlayerbotAI* ai, char const* event, std::string const& details)
{
    if (!ai) return;
    Player* bot = ai->GetBot();
    BattleGround* bg = bot ? bot->GetBattleGround() : nullptr;
    if (Cfg().log && bot)
    {
        float skill = -1.f;
        if (bg)
        {
            std::lock_guard<std::mutex> guard(g_matchMutex);
            auto it = g_matches.find(bg->GetInstanceId());
            if (it != g_matches.end()) skill = it->second->team[GetTeamIndexByTeamId(bot->GetBGTeam())].skill;
        }
        std::ostringstream line;
        line << "arena=" << (bg ? bg->GetInstanceId() : 0) << " | team=" << (bot->GetBGTeam() == ALLIANCE ? "A" : "H")
             << " | bot=" << bot->GetName() << " | skill=" << Fmt(skill) << " | event=" << event << " | " << details;
        LogLine(line.str());
    }
    GroupBotTrace::LogReason(ai, std::string("arena_") + event, "decision", nullptr, details);
}
