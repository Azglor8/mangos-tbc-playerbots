#include "playerbot/playerbot.h"
#include "GruulDungeonHelpers.h"
#include "GruulsLairDungeonHelpers.h"
#include "OfftankStrategy.h"
#include "PullStrategy.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/GroupBotTrace.h"
#include "BossCombatStay.h"
#include "playerbot/AiFactory.h"
#include "Entities/DynamicObject.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSplineInit.h"
#include "Maps/GridMap.h"
#include "Spells/SpellMgr.h"
#include <iomanip>

using namespace ai;
using namespace ai::GruulsLair;
namespace GP = ai::GruulPolicy;
namespace
{
    GP::Point At(WorldObject const* p) { return {p->GetPositionX(), p->GetPositionY()}; }
    bool IsHealer(Player* p)
    { return (AiFactory::GetPlayerRoles(p->getClass(),AiFactory::GetPlayerSpecTab(p))&BOT_ROLE_HEALER)!=0; }
    bool PhysicalTank(Player* p)
    {
        // Classify before the pull too: feral tank role must not depend on Bear form.
        if (auto pa=p->GetPlayerbotAI())
            return pa->ContainsStrategy(STRATEGY_TYPE_TANK,BotState::BOT_STATE_COMBAT) && !IsHealer(p);
        return PlayerbotAI::IsTank(p) && !IsHealer(p);
    }
    bool Spreading(Player* p,GruulEncounter const& f)
    { return f.spread && !(f.preSpread && PhysicalTank(p)); }
    std::vector<Player*> Members(PlayerbotAI* ai, bool living = true)
    {
        std::vector<Player*> out; Player* bot = ai->GetBot();
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* p = ref->getSource();
                // Knockback can leave a player airborne: never drop raid members on Z alone.
                if (p && p->IsInWorld() && (!living || p->IsAlive()) && p->GetMap() == bot->GetMap() &&
                    GP::Length(At(p)-GP::Point{237.403f,357.981f}) < 120) out.push_back(p);
            }
        std::sort(out.begin(), out.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return out;
    }
    bool Controlled(Unit* p)
    {
        return p->HasAuraType(SPELL_AURA_MOD_STUN) || p->HasAuraType(SPELL_AURA_MOD_FEAR) ||
            p->HasAuraType(SPELL_AURA_MOD_CONFUSE) || p->HasAuraType(SPELL_AURA_MOD_ROOT);
    }
    bool Slammed(Unit const* p)
    {
        return p->HasAura(SPELL_GRUUL_SLAM) || p->HasAura(39187) || p->HasAura(SPELL_GRUUL_GRASP) ||
            p->HasAura(SPELL_GRUUL_STONED);
    }
    void Share(PlayerbotAI* ai, GruulState const& state)
    {
        for (Player* p : Members(ai, false)) if (auto pa = p->GetPlayerbotAI())
            pa->GetAiObjectContext()->GetValue<GruulState>("gruul state")->Set(state);
    }
    Player* Owner(GruulEncounter const& f, ObjectGuid guid)
    {
        for (Player* p : f.members) if (p->GetObjectGuid() == guid && PhysicalTank(p)) return p;
        return nullptr;
    }
    void Elect(PlayerbotAI* ai, GruulEncounter& f)
    {
        f.main = Owner(f, f.state.main); f.off = Owner(f, f.state.off);
        Group* group = ai->GetBot()->GetGroup();
        if (!f.main)
        {
            for (Player* p : f.members)
                if (PhysicalTank(p) && (p->GetObjectGuid() == group->GetMainTankGuid() ||
                    (p->GetPlayerbotAI() && IsMaintank(p->GetPlayerbotAI())))) { f.main = p; break; }
            // Preserve a surviving Hurtful owner when replacing a dead main tank.
            if (!f.main && f.off) { f.main = f.off; f.off = nullptr; }
            // Initial aggro is not a role assignment. A rushing secondary tank
            // must not silently become the primary before the command is read.
            if (!f.main)
                for (bool includeOff : {false,true})
                {
                    for (Player* p : f.members)
                        if (PhysicalTank(p) && (includeOff || !p->GetPlayerbotAI() || !IsOfftank(p->GetPlayerbotAI())) &&
                            (!f.main || p->GetMaxHealth() > f.main->GetMaxHealth())) f.main = p;
                    if (f.main) break;
                }
        }
        if (f.off == f.main) f.off = nullptr;
        if (!f.off)
        {
            for (Player* p : f.members)
                if (p != f.main && PhysicalTank(p) && p->GetPlayerbotAI() && IsOfftank(p->GetPlayerbotAI()) &&
                    !IsOfftank2(p->GetPlayerbotAI())) { f.off = p; break; }
            if (!f.off)
                for (Player* p : f.members)
                    if (p != f.main && PhysicalTank(p) && (!f.off || p->GetMaxHealth() > f.off->GetMaxHealth())) f.off = p;
        }
        // Every tank builds unrestricted threat. Follow native aggro changes for
        // positioning/healing, and protect DPS behind the actual Hurtful candidate.
        if (f.engaged)
            for (Player* p : f.members)
                if (p==f.boss->GetVictim() && PhysicalTank(p))
                {
                    Player* previousMain=f.main;
                    f.main=p;
                    if (f.off==f.main) f.off=previousMain!=f.main ? previousMain : nullptr;
                    Player* soak=nullptr; float threat=0;
                    for (Player* other : f.members)
                        if (other!=f.main && PhysicalTank(other) && f.boss->CanReachWithMeleeAttack(other) &&
                            f.boss->getThreatManager().getThreat(other)>threat)
                        { soak=other; threat=f.boss->getThreatManager().getThreat(other); }
                    if (soak) f.off=soak;
                    break;
                }
        f.state.main = f.main ? f.main->GetObjectGuid() : ObjectGuid();
        f.state.off = f.off ? f.off->GetObjectGuid() : ObjectGuid();
    }
    struct CaveCheck
    {
        ObjectGuid boss;
        bool operator()(DynamicObject* p) const
        { return p && p->IsInWorld() && p->GetDuration() && p->GetSpellId() == SPELL_GRUUL_CAVE && p->GetCasterGuid() == boss; }
    };
    std::vector<GP::Point> Others(PlayerbotAI* ai, GruulEncounter const& f, bool planned)
    {
        std::vector<GP::Point> out;
        for (Player* p : f.members)
        {
            if (p == ai->GetBot()) continue;
            out.push_back(At(p)); // Human positions and frozen players always contribute.
            if (planned && p->GetPlayerbotAI())
            {
                auto move = p->GetPlayerbotAI()->GetAiObjectContext()->GetValue<GruulMove>("gruul movement")->Get();
                if (move.valid && move.spread == Spreading(p,f) && p->IsMoving() &&
                    WorldTimer::getMSTimeDiff(move.launched, WorldTimer::getMSTime()) < 8000 &&
                    GP::Length(move.goal-At(p)) > 2) out.back()=move.goal;
            }
        }
        return out;
    }
    // Loose mode trusts the native navmesh for walkability; it only needs a
    // destination height and is used when the strict sampler finds nothing.
    bool Floor(Player* bot, GP::Point p, float& z, bool strict = true)
    {
        if (!GP::NavigationRoom(p)) return false;
        z = bot->GetMap()->GetHeight(p.x, p.y, std::max(18.f,bot->GetPositionZ()+4));
        return std::isfinite(z) && z > INVALID_HEIGHT && z > -16 && z < 20 &&
            (!strict || !bot->GetTerrain()->IsOutdoors(p.x, p.y, z+1));
    }
    void Gate(PlayerbotAI* ai,char const* scope,char const* reason,Unit* target,std::string const& details="")
    {
        GroupBotTrace::LogReason(ai,scope,reason,target,details);
        auto value=ai->GetAiObjectContext()->GetValue<GruulMove>("gruul movement");auto m=value->Get();
        std::string* previous=std::string(scope)=="gruul_attack" ? &m.attackReason :
            std::string(scope)=="gruul_position" ? &m.positionReason : &m.spellReason;
        uint32* last=std::string(scope)=="gruul_attack" ? &m.attackLogged :
            std::string(scope)=="gruul_position" ? &m.positionLogged : &m.spellLogged;
        uint32 now=WorldTimer::getMSTime();std::string key=reason;
        if(*previous!=key || WorldTimer::getMSTimeDiff(*last,now)>=2000)
        {
            *previous=key;*last=now;value->Set(m);
            GroupBotTrace::LogCcGate(ai,scope,"reason="+std::string(reason)+";"+details);
        }
    }
    struct Band {float low=18,high=34,preferred=25;};
    Band CastingBand(PlayerbotAI* ai,GruulEncounter const& f)
    {
        float maximum=ai->GetRange("spell"),minimum=0;
        char const* spell=ai->GetBot()->getClass()==CLASS_HUNTER ? "auto shot" :
            ai->GetBot()->getClass()==CLASS_MAGE ? "frostbolt" : ai->GetBot()->getClass()==CLASS_WARLOCK ? "shadow bolt" :
            ai->GetBot()->getClass()==CLASS_SHAMAN ? "lightning bolt" : ai->GetBot()->getClass()==CLASS_DRUID ? "wrath" : "mind blast";
        if(IsHealer(ai->GetBot())) {maximum=ai->GetRange("heal");minimum=0;}
        else ai->GetSpellRange(spell,&maximum,&minimum);
        float reach=ai->GetBot()->GetCombatReach()+f.boss->GetCombatReach();
        // Hurtful Strike one-shots any non-victim in native melee reach
        // (reach + 4/3); keep a margin for a moving, growing boss.
        float low=std::max({18.f,reach+minimum+1.5f,reach+9.f}),high=reach+maximum-2.f;
        high=std::max(low+2,high);return {low,high,std::min(high-1,low+6)};
    }
    Player* HealerOwner(GruulEncounter const& f, Player* healer)
    {
        std::vector<Player*> healers;
        for (Player* member : f.members) if (IsHealer(member)) healers.push_back(member);
        auto it=std::find(healers.begin(),healers.end(),healer);
        return f.off && it!=healers.end() && (std::distance(healers.begin(),it)%3)==1 ? f.off : f.main;
    }
    bool HealingReach(GruulEncounter const& f, Player* bot, GP::Point p, float z)
    {
        if (IsHealer(bot))
        {
            Player* own = HealerOwner(f,bot);
            return !own || (GP::Length(p-At(own)) < 36 && own->IsWithinLOS(p.x,p.y,z+1.5f));
        }
        if (!PhysicalTank(bot)) return true;
        bool any = false;
        for (Player* member : f.members) if (IsHealer(member))
        {
            any = true;
            if (GP::Length(p-At(member)) < 36 && member->IsWithinLOS(p.x,p.y,z+1.5f)) return true;
        }
        return !any;
    }
    char const* DamageReason(PlayerbotAI* ai,GruulEncounter const& f,Unit* target)
    {
        Player* bot = ai->GetBot();
        if(!bot->IsAlive()) return "dead";
        if(target!=f.boss) return "not_boss";
        if(IsHealer(bot)) return "healer_role";
        if(Controlled(bot)) return "controlled";
        if(!f.engaged) return PhysicalTank(bot) ? nullptr : "tanks_only_pull";
        if(f.spread && !f.preSpread && (!ai->IsRanged(bot) ||
            GP::ShatterRisk(At(bot),Others(ai,f,false))>.15f)) return "shatter_separation";
        // Tank instants/melee can sustain threat while a native escape runs.
        if(PhysicalTank(bot)) return nullptr;
        if(!f.main || !PhysicalTank(f.main) || f.boss->GetVictim()!=f.main) return "main_tank_recovery";
        if(WorldTimer::getMSTimeDiff(f.state.started,WorldTimer::getMSTime())<3000 ||
            f.boss->getThreatManager().getThreat(f.main)<3000) return "opening_threat_window";
        bool melee = !ai->IsRanged(bot) || PlayerbotAI::IsTank(bot);
        bool offReady = f.off && f.boss->CanReachWithMeleeAttack(f.off);
        float own = f.boss->getThreatManager().getThreat(bot);
        if (Pet* pet = bot->GetPet()) own = std::max(own, f.boss->getThreatManager().getThreat(pet));
        bool allowed=GP::ThreatAllowed(own,f.boss->getThreatManager().getThreat(f.main),
            f.off ? f.boss->getThreatManager().getThreat(f.off) : 0,false,melee,offReady);
        if(allowed) return nullptr;
        return melee ? (!offReady ? "hurtful_owner_out_of_melee" : "hurtful_threat_budget") : "main_threat_budget";
    }
    bool ThreatReady(PlayerbotAI* ai,GruulEncounter const& f,Unit* target)
    { return DamageReason(ai,f,target)==nullptr; }
    bool Danger(PlayerbotAI* ai, GruulEncounter const& f)
    {
        return !GP::Safe(f.state.fields, At(ai->GetBot())) || (Spreading(ai->GetBot(),f) &&
            GP::ShatterRisk(At(ai->GetBot()), Others(ai,f,false)) > .15f);
    }
    char const* PositionReason(PlayerbotAI* ai, GruulEncounter const& f)
    {
        Player* bot = ai->GetBot();
        if (!bot->IsAlive() || Controlled(bot)) return nullptr;
        if(!f.engaged && !PhysicalTank(bot)) return nullptr;
        if (!GP::Safe(f.state.fields,At(bot))) return "cave_in";
        if (Spreading(bot,f)) return GP::ShatterRisk(At(bot),Others(ai,f,false)) > .15f ? "shatter_spread" : nullptr;
        // A ranged bot on the rim can still be in range and sight of Gruul.
        if (f.engaged && !GP::OnFloor(At(bot),bot->GetPositionZ())) return "outside_boundary";
        if (!HealingReach(f,bot,At(bot),bot->GetPositionZ())) return "tank_healing_reach";
        if (!bot->IsWithinLOSInMap(f.boss)) return "boss_los";
        if(bot==f.main && (f.boss->GetVictim()==bot || !f.engaged) &&
            GP::Length(At(f.boss)-GP::CENTER)>9) return "tank_recenter";
        if (PhysicalTank(bot) || (!ai->IsRanged(bot) && !IsHealer(bot)))
        {
            // Players require real 3D melee reach; NPC reach is only 2D.
            if (!bot->CanReachWithMeleeAttack(f.boss)) return "melee_recovery";
            if (bot != f.main && f.boss->isInFront(bot,100.f,GP::PI)) return "melee_behind";
        }
        else
        {
            float d = GP::Length(At(bot)-At(f.boss));
            auto band=CastingBand(ai,f);
            if (d < band.low || d > band.high) return "ranged_casting_band";
            for (Player* p : f.members) if (p != bot && GP::Length(At(bot)-At(p)) < 5) return "cave_spacing";
        }
        return nullptr;
    }
    bool PlanValid(PlayerbotAI* ai, GruulEncounter const& f, GruulMove const& plan)
    {
        Player* bot=ai->GetBot(); GP::Point here=At(bot);
        if (!plan.valid || plan.spread!=Spreading(bot,f) || !GP::Safe(f.state.fields,plan.goal) ||
            WorldTimer::getMSTimeDiff(plan.launched,WorldTimer::getMSTime())>=12000) return false;
        size_t closest=0; float distance=1e9f;
        for (size_t i=0;i<plan.path.size();++i) if (GP::Length(plan.path[i]-here)<distance)
        { closest=i; distance=GP::Length(plan.path[i]-here); }
        auto previous=here;
        // A native MovePoint fallback owns its own spline; only goal/phase/age apply.
        // So does a rim drop (stage 4), which leaves the mesh on purpose.
        for (size_t i=closest+1;plan.stage!=2 && plan.stage!=4 && i<plan.path.size();++i)
        {
            if (!GP::Segment(f.state.fields,previous,plan.path[i],plan.stage==1 ? .75f : 0.f)) return false;
            previous=plan.path[i];
        }
        if (Spreading(bot,f))
        {
            auto others=Others(ai,f,true);
            if (GP::ShatterRisk(plan.goal,others)>GP::ShatterRisk(here,others)+.1f) return false;
        }
        // An escape may end outside healer coverage; never stop it mid-field.
        else if (GP::Safe(f.state.fields,here) && !HealingReach(f,bot,plan.goal,bot->GetPositionZ())) return false;
        return true;
    }
    void Record(PlayerbotAI* ai, GruulEncounter const& f)
    {
        PlayerbotAI* trace = nullptr;
        for (Player* p : f.members) if (p->GetPlayerbotAI() && GroupBotTrace::IsEnabledFor(p->GetPlayerbotAI()))
        { trace = p->GetPlayerbotAI(); break; }
        if (!trace) return;
        std::ostringstream out; out << std::fixed << std::setprecision(3);
        out << "event=frame;boss=" << f.boss->GetObjectGuid().GetRawValue() << ";x=" << f.boss->GetPositionX()
            << ";y=" << f.boss->GetPositionY() << ";main=" << f.state.main.GetRawValue() << ";off=" << f.state.off.GetRawValue()
            << ";spread=" << f.spread << ";pre_spread=" << f.preSpread << ";engaged=" << f.engaged
            << ";growth=" << f.growth << ";boss_reach=" << f.boss->GetCombatReach() << ";boss_hp=" << f.boss->GetHealthPercent()
            << ";victim=" << (f.boss->GetVictim() ? f.boss->GetVictim()->GetObjectGuid().GetRawValue() : 0)
            // Before: << ";schema=2;players=";
            // Schema 3 appends each player's live Cave In aura and combat reach.
            << ";schema=3;players=";
        bool first=true;
        for (Player* p : Members(ai,false))
        {
            if (!first) out << '|'; first=false;
            out << p->GetObjectGuid().GetRawValue() << ',' << p->GetPositionX() << ',' << p->GetPositionY() << ','
                << p->GetPositionZ() << ',' << p->GetHealthPercent() << ',' << p->IsAlive() << ',' << Slammed(p) << ','
                << p->HasAura(SPELL_GRUUL_STONED) << ',' << f.boss->getThreatManager().getThreat(p);
            Spell* cast=p->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            if(!cast) cast=p->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
            if(!cast) cast=p->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL);
            out << ',' << (p==f.main ? 1 : p==f.off ? 2 : IsHealer(p) ? 3 : PhysicalTank(p) ? 4 : 0) << ','
                << (p->GetPlayerbotAI() && ThreatReady(p->GetPlayerbotAI(),f,f.boss)) << ',' << p->IsMoving() << ','
                // Before: << (cast ? cast->m_spellInfo->Id : 0) << ',' << p->GetPower(POWER_MANA) << ',' << p->GetPower(POWER_RAGE);
                << (cast ? cast->m_spellInfo->Id : 0) << ',' << p->GetPower(POWER_MANA) << ',' << p->GetPower(POWER_RAGE)
                << ',' << p->HasAura(SPELL_GRUUL_CAVE) << ',' << p->GetCombatReach();
        }
        out << ";caves="; first=true;
        for (auto const& h : f.state.fields) { if (!first) out << '|'; first=false; out << h.at.x << ',' << h.at.y << ',' << h.radius; }
        out << ";blocks=";first=true;
        Player* hurtful=nullptr;float threat=-1;
        for(Player* p : f.members)
        {
            if(p!=f.boss->GetVictim() && f.boss->CanReachWithMeleeAttack(p) && f.boss->getThreatManager().getThreat(p)>threat)
            {hurtful=p;threat=f.boss->getThreatManager().getThreat(p);}
            if(auto pa=p->GetPlayerbotAI())
            {if(!first) out << '|';first=false;auto why=DamageReason(pa,f,f.boss);out << p->GetObjectGuid().GetRawValue() << ',' << (why ? why : "damage_ready");}
        }
        out << ";hurtful_candidate=" << (hurtful ? hurtful->GetObjectGuid().GetRawValue() : 0);
        GroupBotTrace::LogEncounter(trace,out.str(),"gruul");
    }
    bool InstantReady(PlayerbotAI* ai, std::string const& name, Unit* target)
    {
        if (!target) return false;
        SpellCastResult result=SPELL_CAST_OK;
        if (ai->CanCastSpell(name,target,0,nullptr,false,false,false,&result)) return true;
        if (result != SPELL_FAILED_SPELL_IN_PROGRESS) return false;
        uint32 id=ai->GetAiObjectContext()->GetValue<uint32>("spell id",name)->Get();
        auto spell=sSpellTemplate.LookupEntry<SpellEntry>(id);
        float range=0;
        return spell && ai->GetBot()->HasSpell(id) && ai->GetBot()->IsSpellReady(id) && GetSpellCastTime(spell,ai->GetBot())==0 &&
            ai->GetBot()->IsWithinLOSInMap(target) && (target==ai->GetBot() ||
                (ai->GetSpellRange(name,&range) && ai->GetBot()->GetDistance(target)<range));
    }
}

GruulEncounter GruulsLair::GetGruulEncounter(PlayerbotAI* ai)
{
    GruulEncounter f;
    if (!ai || ai->GetBot()->GetMapId()!=MAP_GRUULS_LAIR || !ai->GetBot()->GetGroup()) return f;
    auto value=ai->GetAiObjectContext()->GetValue<GruulState>("gruul state"); f.state=value->Get();
    uint32 now=WorldTimer::getMSTime();
    bool refresh=!f.state.scanned || WorldTimer::getMSTimeDiff(f.state.scanned,now)>=250;
    if (refresh)
    {
        Unit* boss=f.state.boss ? ai->GetUnit(f.state.boss) : nullptr;
        if(!boss || !boss->IsInWorld() || !boss->IsAlive()) boss=FindCreature(ai,NPC_GRUUL,180);
        bool engaged=boss && IsGroupEngagedAoeTarget(ai,boss);
        bool staged=f.state.pullRequested && !f.state.engaged &&
            WorldTimer::getMSTimeDiff(f.state.pullRequested,now)<15000;
        if (!boss || (!engaged && !staged))
        {
            if (f.state.boss) Share(ai,GruulState());
            value->Reset(); return f;
        }
        if (f.state.boss!=boss->GetObjectGuid()) f.state=GruulState();
        f.state.boss=boss->GetObjectGuid(); f.state.scanned=now;
        if(engaged)
        {
            f.state.engaged=true;
            if (!f.state.started) { f.state.started=now; f.state.nextSlam=now+35000; f.state.nextSilence=now+115000; }
        }
        DynamicObjectList fields; CaveCheck check{f.state.boss};
        MaNGOS::DynamicObjectListSearcher<CaveCheck> searcher(fields,check);
        Cell::VisitAllObjects(boss,searcher,140.f);
        f.state.fields.clear();
        for (DynamicObject* field : fields) f.state.fields.push_back({At(field),field->GetRadius()+2.f});
    }
    f.boss=ai->GetUnit(f.state.boss);
    if (!f.boss || !f.boss->IsInWorld() || !f.boss->IsAlive()) return f;
    f.active=true;f.engaged=f.state.engaged; f.members=Members(ai); Elect(ai,f);
    if (SpellAuraHolder* holder=f.boss->GetSpellAuraHolder(SPELL_GRUUL_GROWTH)) f.growth=holder->GetStackAmount();
    bool slammed=false, silenced=false,shatterCast=false,freshSlam=false;
    auto previousSlam=f.state.slamCreated;bool previousShatter=f.state.shatterSeen,previousCompletion=f.state.shatterCompleted;
    // Lingering Stoned after an out-of-radius Shatter belongs to that player;
    // it must not keep the whole raid idle for the aura's 30-second lifetime.
    for (Player* p : f.members)
    { freshSlam=freshSlam||p->HasAura(SPELL_GRUUL_SLAM)||p->HasAura(39187);
      slammed=slammed||freshSlam||p->HasAura(SPELL_GRUUL_GRASP);
      silenced=silenced||p->HasAura(SPELL_GRUUL_REVERB); }
    if (Spell* spell=f.boss->GetCurrentSpell(CURRENT_GENERIC_SPELL))
    {
        if (spell->m_spellInfo->Id==SPELL_GRUUL_SLAM)
        {
            slammed=true;
            if (f.state.slamCreated!=spell->GetCreationTime())
            { f.state.slamCreated=spell->GetCreationTime();f.state.slamStarted=now;f.state.shatterCompleted=false;
              f.state.shatterSeen=false;f.state.nextSlam=now+70000; }
        }
        if (spell->m_spellInfo->Id==SPELL_GRUUL_SHATTER)
        {shatterCast=true;f.shatter=true;f.state.shatterCreated=spell->GetCreationTime();}
    }
    if((slammed && !f.state.slamStarted) || (freshSlam && WorldTimer::getMSTimeDiff(f.state.slamStarted,now)>=15000))
    {f.state.slamStarted=now;f.state.nextSlam=now+70000;f.state.shatterCompleted=false;f.state.shatterSeen=false;}
    if(f.state.shatterSeen && !shatterCast) f.state.shatterCompleted=true;
    f.state.shatterSeen=shatterCast;
    if (silenced && !f.state.silenceSeen) f.state.nextSilence=now+35000;
    bool changed=f.state.slamSeen!=slammed || f.state.silenceSeen!=silenced || previousSlam!=f.state.slamCreated ||
        previousShatter!=f.state.shatterSeen || previousCompletion!=f.state.shatterCompleted;
    f.state.slamSeen=slammed; f.state.silenceSeen=silenced;
    bool phase=GP::SlamPhase(now,f.state.slamStarted,f.state.shatterCompleted);
    f.preSpread=f.engaged && !phase && GP::Warning(now,f.state.nextSlam);
    f.spread=phase || f.preSpread;
    int32 silenceIn=int32(f.state.nextSilence-now);
    f.silenceSoon=silenceIn<=6000 && silenceIn>=-8000;
    if (refresh || changed)
    {
        // Publish before diagnostics; no recursive encounter evaluation in Record.
        Share(ai,f.state); value->Set(f.state);
        if (refresh) Record(ai,f);
    }
    // Before: return f; (every actor used the shared native radius + 2 yards)
    // After: widen only this caller's copy; shared state and frames keep +2.
    Player* actor=ai->GetBot();
    GP::ActorFields(f.state.fields,At(actor),actor->GetCombatReach(),actor->HasAura(SPELL_GRUUL_CAVE));
    return f;
}
bool GruulsLair::GruulRequestPull(PlayerbotAI* ai,Player* requester)
{
    Player* bot=ai->GetBot();
    if(bot->GetMapId()!=MAP_GRUULS_LAIR || !bot->IsAlive() || !bot->GetGroup() ||
        !GP::NavigationRoom(At(bot)) || GP::Length(At(bot)-GP::CENTER)>100) return false;
    Unit* boss=FindCreature(ai,NPC_GRUUL,160);if(!boss) return false;
    auto f=GetGruulEncounter(ai);if(f.active) return true;
    GruulState state;state.boss=boss->GetObjectGuid();state.pullRequested=WorldTimer::getMSTime();Share(ai,state);
    f=GetGruulEncounter(ai);GruulEnableGroup(ai);
    GroupBotTrace::LogCcGate(ai,"gruul_pull","reason=explicit_pull;result=tanks_only;main="+
        std::to_string(f.state.main.GetRawValue())+";off="+std::to_string(f.state.off.GetRawValue()));
    if(!f.main || !f.off)
        ai->TellPlayerNoFacing(requester,"Gruul needs a main tank and a separate Hurtful Strike tank. Assign .maintank and .offtank.");
    for(Player* p : f.members) if(auto pa=p->GetPlayerbotAI())
    {
        if(PullStrategy* pull=PullStrategy::Get(pa)) if(pull->HasTarget()) pull->OnPullEnded();
        p->GetMotionMaster()->Clear();p->StopMoving();p->AttackStop();GruulRecallPet(pa);
        pa->GetAiObjectContext()->GetValue<GruulMove>("gruul movement")->Reset();
        pa->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(boss);
        pa->ForceImmediateInternalUpdate();
        if(PhysicalTank(p)) {Event event;pa->DoSpecificAction("gruul coordinate",event,true);GruulPosition(pa);}
    }
    return true;
}
bool GruulsLair::GruulGroupNeedsStrategy(PlayerbotAI* ai)
{
    for (Player* p : Members(ai)) if (auto pa=p->GetPlayerbotAI())
        for (BotState state : {BotState::BOT_STATE_COMBAT,BotState::BOT_STATE_NON_COMBAT,BotState::BOT_STATE_REACTION})
            if (!pa->HasStrategy("gruul",state)) return true;
    return false;
}
bool GruulsLair::GruulEnableGroup(PlayerbotAI* ai)
{
    if (!GetGruulEncounter(ai).active) return false;
    for (Player* p : Members(ai)) if (auto pa=p->GetPlayerbotAI())
    {
        if (PullStrategy* pull=PullStrategy::Get(pa)) if (pull->HasTarget()) pull->OnPullEnded();
        if (!pa->HasStrategy("gruul",BotState::BOT_STATE_COMBAT) || !pa->HasStrategy("gruul",BotState::BOT_STATE_REACTION) ||
            !pa->HasStrategy("gruul",BotState::BOT_STATE_NON_COMBAT))
        { pa->ChangeStrategy("+gruul",BotState::BOT_STATE_ALL); GroupBotTrace::LogCcGate(pa,"gruul_bootstrap","reason=group_strategy_enabled");
          // 2026-11-28: a pre-pull `stay` vetoes generic reach melee / reach spell all fight.
          // Only when the strategy is added: this runs every coordinate tick, and a `stay`
          // typed mid-fight is a deliberate order. Restored by the disable action.
          BossCombatStay::Suspend(pa,"gruul"); }
    }
    return true;
}
bool GruulsLair::GruulDanger(PlayerbotAI* ai) { auto f=GetGruulEncounter(ai); return f.active && Danger(ai,f); }
bool GruulsLair::GruulNeedsPosition(PlayerbotAI* ai)
{
    auto f=GetGruulEncounter(ai); if (!f.active) return false;
    auto plan=ai->GetAiObjectContext()->GetValue<GruulMove>("gruul movement")->Get();
    char const* why=PositionReason(ai,f);
    Gate(ai,"gruul_position",why ? why : "position_ready",f.boss);
    if(Controlled(ai->GetBot()) || !ai->CanMove()) return false;
    if(!Danger(ai,f))
        for(CurrentSpellTypes type : {CURRENT_GENERIC_SPELL,CURRENT_CHANNELED_SPELL})
            if(Spell* cast=ai->GetBot()->GetCurrentSpell(type))
                if(GetSpellCastTime(cast->m_spellInfo,ai->GetBot())>0 || IsChanneledSpell(cast->m_spellInfo)) return false;
    // The spline continues independently of the action scheduler. Yield the
    // ordinary decision to healing/instants while a useful route is running.
    if (ai->GetBot()->IsMoving() && plan.valid)
    {
        if(!why && ai->GetBot()==f.main && !Spreading(ai->GetBot(),f)) return true;
        return !PlanValid(ai,f,plan);
    }
    uint32 retry=GP::Safe(f.state.fields,At(ai->GetBot())) ? 750 : 250;
    return why && (!plan.attempted || WorldTimer::getMSTimeDiff(plan.attempted,WorldTimer::getMSTime())>=retry);
}
bool GruulsLair::GruulAllowsMovement(PlayerbotAI* ai,std::string const& name)
{ return !GetGruulEncounter(ai).active || name=="gruul position" || name=="gruul coordinate" || name=="melee"; }
bool GruulsLair::GruulAllowsAttack(PlayerbotAI* ai,Unit* target) { auto f=GetGruulEncounter(ai); return !f.active || ThreatReady(ai,f,target); }
Unit* GruulsLair::GetGruulTarget(PlayerbotAI* ai) { auto f=GetGruulEncounter(ai); return f.active ? f.boss : nullptr; }
bool GruulsLair::GruulAllowsDamage(PlayerbotAI* ai)
{
    auto f=GetGruulEncounter(ai);if(!f.active) return true;
    auto reason=DamageReason(ai,f,f.boss);
    Player* bot=ai->GetBot();
    Gate(ai,"gruul_attack",reason ? reason : "damage_ready",f.boss,
        "own="+std::to_string(f.boss->getThreatManager().getThreat(bot))+";main_threat="+
        std::to_string(f.main ? f.boss->getThreatManager().getThreat(f.main) : 0)+";off_threat="+
        std::to_string(f.off ? f.boss->getThreatManager().getThreat(f.off) : 0));
    return !reason;
}
bool GruulsLair::GruulMayStartAttack(PlayerbotAI* ai)
{
    auto f=GetGruulEncounter(ai);if(!f.active || !ThreatReady(ai,f,f.boss)) return false;
    Player* bot=ai->GetBot();
    // Setting a retained focus is allowed while approaching; beginning a
    // physical attack is separate and respects actual native range/LoS.
    if(!bot->IsWithinLOSInMap(f.boss)) return false;
    if(PhysicalTank(bot) || !ai->IsRanged(bot)) return bot->CanReachWithMeleeAttack(f.boss);
    auto band=CastingBand(ai,f);float d=GP::Length(At(bot)-At(f.boss));
    return d>=band.low && d<=band.high && !bot->IsMoving();
}
bool GruulsLair::GruulAllowsSpell(PlayerbotAI* ai,SpellEntry const* spell,Unit* target)
{
    auto f=GetGruulEncounter(ai); if (!f.active || !spell) return true;
    Player* bot=ai->GetBot(); bool positive=IsPositiveSpell(spell,bot,target);
    // Native queued swings/auto-repeat can retain a self/source target. Their
    // harmful recipient is the stable boss focus, not the player's own unit.
    if(!positive && target==bot && (IsAutoRepeatRangedSpell(spell) || IsNextMeleeSwingSpell(spell))) target=f.boss;
    bool damagingInterrupt=false;
    for (int i=0;i<MAX_EFFECT_INDEX;++i) if (spell->Effect[i]==SPELL_EFFECT_SCHOOL_DAMAGE) damagingInterrupt=true;
    char const* denied=nullptr;
    for (int i=0;i<MAX_EFFECT_INDEX;++i)
    {
        if (spell->Effect[i]==SPELL_EFFECT_ATTACK_ME || spell->EffectApplyAuraName[i]==SPELL_AURA_MOD_TAUNT ||
            spell->Effect[i]==SPELL_EFFECT_CHARGE || spell->Effect[i]==SPELL_EFFECT_LEAP || spell->Effect[i]==SPELL_EFFECT_TELEPORT_UNITS)
            denied="encounter_taunt_or_mobility";
        // Earth Shock still deals native damage to an interrupt-immune boss.
        if (target==f.boss && ((spell->Effect[i]==SPELL_EFFECT_INTERRUPT_CAST && !damagingInterrupt) ||
            spell->EffectApplyAuraName[i]==SPELL_AURA_MOD_STUN || spell->EffectApplyAuraName[i]==SPELL_AURA_MOD_FEAR ||
            spell->EffectApplyAuraName[i]==SPELL_AURA_MOD_CONFUSE || spell->EffectApplyAuraName[i]==SPELL_AURA_MOD_SILENCE)) denied="boss_control_immune";
    }
    if (PhysicalTank(bot))
        if (sSpellMgr.GetFirstSpellInChain(spell->Id)==642 || sSpellMgr.GetFirstSpellInChain(spell->Id)==498 ||
            sSpellMgr.GetFirstSpellInChain(spell->Id)==1022)
            denied="tank_immunity_threat_loss";
    if (std::any_of(f.members.begin(),f.members.end(),[&](Player* p){return p==target && PhysicalTank(p);}))
        if (sSpellMgr.GetFirstSpellInChain(spell->Id)==1022) denied="tank_protection_threat_loss";
    if ((GetSpellCastTime(spell,bot)>0 || IsChanneledSpell(spell)) && (bot->IsMoving() || Danger(ai,f))) denied="movement_or_shatter";
    if(IsAutoRepeatRangedSpell(spell) && bot->IsMoving()) denied="moving_auto_shot";
    if(spell->Id==27031 && bot->GetHealthPercent()>35) denied="routine_bandage_during_raid_combat";
    if (!positive)
    {
        // Native caster-area tank threat spells target self, not the boss.
        bool area=target==bot && IsAreaOfEffectSpell(spell) && bot->CanReachWithMeleeAttack(f.boss);
        if(auto why=DamageReason(ai,f,area ? f.boss : target)) denied=why;
    }
    if (denied) Gate(ai,"gruul_spell",denied,target,"spell="+std::to_string(spell->Id));
    return !denied;
}

namespace
{
    // Remaining yards before Gronn Lord's Grasp Stones the bot; -1 outside the chain.
    float TravelBeforeStoned(Player* bot)
    {
        unsigned stacks=0;
        if (SpellAuraHolder* holder=bot->GetSpellAuraHolder(SPELL_GRUUL_GRASP)) stacks=holder->GetStackAmount();
        if (!stacks && !bot->HasAura(39187) && !bot->HasAura(SPELL_GRUUL_SLAM)) return -1;
        return GP::GraspTravel(bot->GetSpeed(MOVE_RUN),stacks);
    }
    // Stage 0: circle detours, every native leg complete, sampled indoor floor.
    // Stage 1: one native navmesh path checked only against the live fields.
    // In the 13 Oct 16:15-16:42 pulls ~58% of stage 0 attempts failed (spline
    // Z on the bowl floor, knockback landings beside the mesh), leaving bots
    // frozen until a Cave In landed on them.
    bool BuildRoute(Player* bot,GruulEncounter const& f,GP::Point here,GP::Point goal,int stage,Movement::PointsArray& points,
        Movement::Vector3 const* start=nullptr)
    {
        points.clear(); points.push_back(start ? *start : Movement::Vector3(here.x,here.y,bot->GetPositionZ()));
        if (stage==0)
        {
            auto route=GP::Route(f.state.fields,here,goal);if(route.size()<2) return false;
            for(size_t leg=1;leg<route.size();++leg)
            {
                float z;if(!Floor(bot,route[leg],z)) return false;
                PathFinder path(bot);path.setPathLengthLimit(120);
                Movement::Vector3 destination(route[leg].x,route[leg].y,z);
                if(!path.calculate(points.back(),destination) || !(path.getPathType()&PATHFIND_NORMAL) ||
                    (path.getPathType()&(PATHFIND_INCOMPLETE|PATHFIND_NOPATH|PATHFIND_SHORT|PATHFIND_NOT_USING_PATH|PATHFIND_SHORTCUT)))
                    return false;
                auto native=path.getPath();
                if(native.size()<2 || (native.back()-destination).length()>1.5f ||
                    (start && leg==1 && (native.front()-points.back()).length()>1.5f)) return false;
                points.insert(points.end(),native.begin()+1,native.end());
            }
            return points.size()>=2;
        }
        float z=points.front().z;
        if(GP::Safe(f.state.fields,here))
        {
            if(!Floor(bot,goal,z,false)) return false;
        }
        // Inside Cave In use the actor's floor seed and let the native mesh
        // supply the destination height; do not require the routine Floor gate.
        PathFinder path(bot);
        if(!path.calculate(points.back(),Movement::Vector3(goal.x,goal.y,z)) ||
            (path.getPathType()&(PATHFIND_NOPATH|PATHFIND_SHORT|PATHFIND_NOT_USING_PATH|PATHFIND_SHORTCUT))) return false;
        auto native=path.getPath();
        // INCOMPLETE (start beside the mesh after a knockback) is fine if it still arrives.
        if(native.size()<2 || GP::Length(GP::Point{native.back().x,native.back().y}-goal)>2.5f ||
            !GP::Safe(f.state.fields,{native.back().x,native.back().y})) return false;
        points.insert(points.end(),native.begin()+1,native.end());
        return true;
    }
    bool RouteSafe(Player* bot,GruulEncounter const& f,GP::Point here,Movement::PointsArray const& points,int stage,bool coverage)
    {
        GP::Point previous=here;
        for (size_t i=1;i<points.size();++i)
        {
            auto a=points[i-1],b=points[i];
            if (stage==1 || stage==4)
            {
                GP::Point next{b.x,b.y};
                if (!GP::Segment(f.state.fields,previous,next,.75f)) return false;
                previous=next; continue;
            }
            int samples=std::max(1,int(std::ceil((b-a).length()*2)));
            for (int j=1;j<=samples;++j)
            {
                auto p=a+(b-a)*(float(j)/samples); float floor; GP::Point next{p.x,p.y};
                if (!Floor(bot,next,floor) || std::abs(floor-p.z)>2.f || !GP::Segment(f.state.fields,previous,next) ||
                    (coverage && !HealingReach(f,bot,next,p.z))) return false;
                previous=next;
            }
        }
        return true;
    }
    // A knockback can land on a small mesh island: native paths cannot leave
    // it, even though a short walk across the real WMO floor can rejoin the
    // main mesh. Validate that walk independently, never force a native path.
    bool BuildRecoveryStep(Player* bot,GruulEncounter const& f,GP::Point goal,Movement::PointsArray& points,bool coverage,float minimum)
    {
        GP::Point here=At(bot);float distance=GP::Length(goal-here),floor;
        points.clear();
        if(distance<1 || distance>8.1f || !Floor(bot,here,floor) || std::abs(floor-bot->GetPositionZ())>1.f) return false;
        points.push_back({here.x,here.y,bot->GetPositionZ()});
        int samples=int(std::ceil(distance*2));
        for(int i=1;i<=samples;++i)
        {
            GP::Point p=here+(goal-here)*(float(i)/samples);auto previous=points.back();
            if(!Floor(bot,p,floor) || GP::Length(p-At(f.boss))<minimum) return false;
            float step=GP::Length(p-GP::Point{previous.x,previous.y});
            // Match the installed extractor's 60 degree walkable slope limit;
            // check feet and body against walls as well as continuous floor.
            if(std::abs(floor-previous.z)>step*1.732051f+.05f ||
                !GP::Segment(f.state.fields,{previous.x,previous.y},p) ||
                (coverage && !HealingReach(f,bot,p,floor)) ||
                !bot->GetMap()->IsInLineOfSight(previous.x,previous.y,previous.z+.5f,p.x,p.y,floor+.5f,true) ||
                !bot->GetMap()->IsInLineOfSight(previous.x,previous.y,previous.z+1.5f,p.x,p.y,floor+1.5f,true)) return false;
            points.push_back({p.x,p.y,floor});
        }
        return true;
    }
    bool FindRecoveryStep(Player* bot,GruulEncounter const& f,std::vector<GP::Point> const& goals,
        Movement::PointsArray& step,bool coverage,float minimum,unsigned& tried,unsigned& rejected)
    {
        for(auto anchor : GP::RecoveryGoals(At(bot)))
        {
            ++tried;
            if(!BuildRecoveryStep(bot,f,anchor,step,coverage,minimum)) {++rejected;continue;}
            for(auto goal : goals)
            {
                Movement::PointsArray onward;
                if(BuildRoute(bot,f,anchor,goal,0,onward,&step.back()) && RouteSafe(bot,f,anchor,onward,0,coverage)) return true;
            }
            ++rejected;
        }
        return false;
    }
    // Rim rock and nav islands have no bot path back (the pathfinder refuses steep
    // ground) and their edges are drops, not 60 degree walks: at Cish's ledge every
    // 8 yard recovery walk failed for the whole pull. A player would hop down, so
    // slide to a floor spot that has a complete route onward. Sight of the landing
    // is required until the bot has been stuck for a while.
    bool FindDrop(Player* bot,GruulEncounter const& f,std::vector<GP::Point> const& goals,float minimum,bool sighted,
        Movement::PointsArray& drop,unsigned& tried)
    {
        GP::Point here=At(bot);float top=bot->GetPositionZ();
        for(auto p : GP::DropGoals(here))
        {
            float z;
            if(!GP::Safe(f.state.fields,p) || !GP::Segment(f.state.fields,here,p) || GP::Length(p-At(f.boss))<minimum ||
                !Floor(bot,p,z,false) || !GP::OnFloor(p,z) || z>top+2) continue;
            if(sighted && !bot->GetMap()->IsInLineOfSight(here.x,here.y,top+1.5f,p.x,p.y,z+1.5f,true)) continue;
            ++tried;
            Movement::Vector3 landing(p.x,p.y,z);
            for(auto goal : goals)
            {
                Movement::PointsArray onward;
                if(BuildRoute(bot,f,p,goal,0,onward,&landing))
                {
                    drop.clear();drop.push_back({here.x,here.y,top});drop.push_back(landing);
                    return true;
                }
            }
            if(tried>=24) return false;
        }
        return false;
    }
}

bool GruulsLair::GruulPosition(PlayerbotAI* ai)
{
    auto f=GetGruulEncounter(ai); Player* bot=ai->GetBot();
    if (!f.active || !bot->IsAlive() || Controlled(bot) || !ai->CanMove()) return false;
    auto value=ai->GetAiObjectContext()->GetValue<GruulMove>("gruul movement"); auto old=value->Get();
    uint32 now=WorldTimer::getMSTime(); auto others=Others(ai,f,true); GP::Point here=At(bot);
    char const* reason=PositionReason(ai,f);
    if(!reason && old.valid && bot->IsMoving() && bot==f.main && !Spreading(bot,f))
    {bot->GetMotionMaster()->Clear();bot->StopMoving();old.valid=false;value->Set(old);return true;}
    // Do not repeatedly restart a valid escape. A newly spawned field or phase
    // change can revoke it immediately, even during the retry throttle.
    bool valid=PlanValid(ai,f,old);
    if (valid && bot->IsMoving()) return true;
    if (old.valid && bot->IsMoving()) { bot->GetMotionMaster()->Clear(); bot->StopMoving(); }
    old.valid=false; if (!reason) old.failures=0; value->Set(old);
    if (!reason) return true;
    bool urgent=!GP::Safe(f.state.fields,here);
    // The first Cave In tick lands three seconds after the field appears.
    if (old.attempted && WorldTimer::getMSTimeDiff(old.attempted,now)<(urgent ? 250u : 750u)) return false;
    old.attempted=now; value->Set(old);
    bool tank=PhysicalTank(bot);
    bool spreading=Spreading(bot,f);
    bool centralizing=bot==f.main && (f.boss->GetVictim()==bot || !f.engaged) && !spreading;
    bool ranged=IsHealer(bot) || (!tank && ai->IsRanged(bot));
    float reach=std::max(2.f,f.boss->GetCombatReach()+bot->GetCombatReach()-1.5f);
    float travel=spreading ? TravelBeforeStoned(bot) : -1;
    auto band=CastingBand(ai,f);
    GP::Point centerDirection=GP::Normal(GP::CENTER-At(f.boss));
    if(GP::Length(centerDirection)<.5f) centerDirection=GP::Normal(GP::CENTER-here);
    if(GP::Length(centerDirection)<.5f) centerDirection={1,0};
    struct Candidate { GP::Point p; float score; };
    std::vector<Candidate> candidates;
    unsigned hazardRejected=0,roomRejected=0,floorRejected=0;
    auto add=[&](GP::Point p)
    {
        if (!GP::Safe(f.state.fields,p)) {++hazardRejected;return;}
        if (!(urgent ? GP::NavigationRoom(p) : GP::CombatRoom(p))) {++roomRejected;return;}
        float z=bot->GetPositionZ();
        if (!urgent && (!Floor(bot,p,z,false) || z>6)) {++floorRejected;return;}
        if (!spreading && !urgent && ((!centralizing && !HealingReach(f,bot,p,z)) ||
            (!centralizing && !f.boss->IsWithinLOS(p.x,p.y,z+1.5f)))) return;
        if (!spreading && !urgent && !ranged && bot!=f.main &&
            std::cos(std::atan2(p.y-f.boss->GetPositionY(),p.x-f.boss->GetPositionX())-f.boss->GetOrientation())>-.05f) return;
        float score=GP::Length(p-here);
        if(urgent && !HealingReach(f,bot,p,z)) score+=1.f;
        // Any exit beats standing in Cave In, but prefer one that stays on the floor.
        if(urgent && GP::FloorClearance(p)<=0) score+=8.f;
        float risk=GP::ShatterRisk(p,others);
        if (spreading && !urgent) score+=risk*180.f+GP::Length(p-GP::CENTER)*.15f;
        else if(!tank && !urgent) for (auto q : others) score+=std::max(0.f,(ranged ? 5.f : 2.5f)-GP::Length(p-q))*4.f;
        // Grasp slows then Stones: a separated goal that cannot be reached
        // before the fifth stack strands the bot beside someone else.
        if(travel>=0 && !urgent) score+=std::max(0.f,GP::Length(p-here)-travel)*25.f;
        if(centralizing && !urgent)
        {
            // Pull the boss toward its actual room center; raid crowding does
            // not push its primary tank continually around a moving ring.
            score=GP::Length(p-here)*.25f+GP::Length(p-centerDirection*reach-GP::CENTER)*8.f;
        }
        else if(tank && !spreading && !urgent) score+=std::abs(GP::Length(p-At(f.boss))-reach*.75f)*3.f;
        candidates.push_back({p,score});
    };
    if (spreading)
    {
        // Local candidates permit fast knockback recovery; the room grid gives
        // dense raids genuinely separate destinations rather than one ring.
        for (float r : {6.f,12.f,20.f,30.f}) for (int i=0;i<32;++i)
        { float a=i*GP::PI/16; add(here+GP::Point{std::cos(a),std::sin(a)}*r); }
        for (float x=181;x<297;x+=8) for (float y=301;y<419;y+=8) add({x,y});
    }
    else if(centralizing)
    {
        add(GP::CENTER+centerDirection*reach);
        for(float r : {reach,reach*.65f,20.f}) for(int i=0;i<32;++i)
        {float a=i*GP::PI/16;add(GP::CENTER+GP::Point{std::cos(a),std::sin(a)}*r);}
    }
    else
        for (float r : ranged ? std::vector<float>{band.preferred,band.low+1,band.high-1} : std::vector<float>{reach*.65f,reach*.85f,reach})
            for (int i=0;i<48;++i) { float a=i*GP::PI/24; add(At(f.boss)+GP::Point{std::cos(a),std::sin(a)}*r); }
    if(urgent)
    {
        // Include short exits near the actual field edge rather than only
        // four-yard rings; do not require a normal combat position to evacuate.
        for(auto p : GP::EscapeGoals(f.state.fields,here)) add(p);
        for(float r : {4.f,8.f,12.f,16.f}) for(int i=0;i<32;++i)
        {float a=i*GP::PI/16;add(here+GP::Point{std::cos(a),std::sin(a)}*r);}
    }
    std::sort(candidates.begin(),candidates.end(),[](Candidate const& a,Candidate const& b){return a.score<b.score;});
    size_t considered=std::min(size_t(urgent ? 64 : 12),candidates.size());
    auto launch=[&](Movement::PointsArray& points,int stage)->bool
    {
        // A recentering main tank advances eight yards at a time, preserving
        // live healer coverage as both boss and support follow inward.
        if(centralizing && !urgent && stage!=4)
        {
            float travelled=0;
            for(size_t i=1;i<points.size();++i)
            {
                float step=(points[i]-points[i-1]).length();
                if(travelled+step>8)
                {
                    auto end=points[i-1]+(points[i]-points[i-1])*((8-travelled)/std::max(.001f,step));
                    if(GP::Safe(f.state.fields,{end.x,end.y})){points[i]=end;points.resize(i+1);}break;
                }
                travelled+=step;
            }
        }
        GP::Point goal{points.back().x,points.back().y};
        if(!RouteSafe(bot,f,here,points,stage,!spreading && !urgent && tank)) return false;
        ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
        Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false); if (!init.Launch()) return false;
        old.valid=true; old.spread=spreading; old.launched=now; old.goal=goal; old.stage=uint8(stage); old.failures=0; old.path.clear();
        for (auto p : points) old.path.push_back({p.x,p.y}); value->Set(old);
        // Before: ...";shatter_risk="+std::to_string(GP::ShatterRisk(goal,others)));
        GroupBotTrace::LogCcGate(ai,"gruul_move","reason="+std::string(reason)+";result=validated_move;stage="+std::to_string(stage)+
            ";x="+std::to_string(goal.x)+";y="+std::to_string(goal.y)+";shatter_risk="+std::to_string(GP::ShatterRisk(goal,others))+
            ";cave_margin="+std::to_string(GP::CaveExitMargin(bot->GetCombatReach()))+";cave_aura="+std::to_string(bot->HasAura(SPELL_GRUUL_CAVE)));
        return true;
    };
    // Escalate only while stuck: the native route after one failed attempt
    // (at once inside Cave In), native MovePoint after ~3 s or inside Cave In.
    int maxStage=urgent || old.failures>=4 ? 2 : old.failures>=1 ? 1 : 0;
    int rejected[2]={0,0};
    for (int stage=urgent ? 1 : 0;stage<=std::min(1,maxStage);++stage)
        for (size_t c=0;c<considered;++c)
        {
            auto goal=candidates[c].p;
            if (GP::Length(goal-here)<1 || (spreading && !urgent &&
                GP::ShatterRisk(goal,others)+.03f>=GP::ShatterRisk(here,others))) continue;
            Movement::PointsArray points;
            if (!BuildRoute(bot,f,here,goal,stage,points) || !launch(points,stage)) { ++rejected[stage]; continue; }
            return true;
        }
    unsigned recoveryTried=0,recoveryRejected=0;
    if(!spreading && !urgent && old.failures>=1)
    {
        // A local step need not already see Gruul or be in casting range.
        // Require a complete, terrain-checked native continuation to an actual
        // combat slot before committing to it, so it cannot wander/oscillate.
        std::vector<GP::Point> goals;
        for(size_t c=0;c<considered;++c) goals.push_back(candidates[c].p);
        Movement::PointsArray step;
        if(FindRecoveryStep(bot,f,goals,step,tank,ranged ? band.low : 0.f,recoveryTried,recoveryRejected) && launch(step,3)) return true;
    }
    unsigned dropTried=0;
    if((!spreading || urgent) && old.failures>=2 && !GP::OnFloor(here,bot->GetPositionZ()))
    {
        // Three nearest slots plus the room center, so an empty slot list cannot
        // strand the bot; the first slots are always the cheapest proof.
        std::vector<GP::Point> goals;
        for(size_t c=0;c<std::min(size_t(3),candidates.size());++c) goals.push_back(candidates[c].p);
        goals.push_back(GP::CENTER);
        Movement::PointsArray drop;
        if(FindDrop(bot,f,goals,ranged ? band.low : 0.f,old.failures<8,drop,dropTried) && launch(drop,4)) return true;
    }
    if (maxStage>=2)
    {
        std::vector<GP::Point> goals;
        if (urgent)
        {
            // Cave In centres on its target: leave along the shortest way out,
            // fanning out when a wall or second field blocks that direction.
            float needed=0;
            for (auto const& h : f.state.fields) needed=std::max(needed,h.radius-GP::Length(here-h.at));
            GP::Point out=GP::EscapeDirection(f.state.fields,here);
            float base=std::atan2(out.y,out.x);
            for (int i=0;i<16;++i)
            {
                float a=base+(i%2 ? 1 : -1)*float((i+1)/2)*GP::PI/8;
                for (float extra : {2.f,5.f}) goals.push_back(here+GP::Point{std::cos(a),std::sin(a)}*(needed+extra));
            }
        }
        for (size_t c=0;c<considered;++c) goals.push_back(candidates[c].p);
        for (auto goal : goals)
        {
            float z;
            if (GP::Length(goal-here)<1 || !GP::Safe(f.state.fields,goal) || !GP::Segment(f.state.fields,here,goal,.75f) ||
                !Floor(bot,goal,z,false) || std::abs(z-bot->GetPositionZ())>8 || !bot->IsWithinLOS(goal.x,goal.y,z+1.5f)) continue;
            ai->InterruptSpell(); bot->GetMotionMaster()->Clear(); bot->StopMoving();
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(),goal.x,goal.y,z,FORCED_MOVEMENT_RUN,true);
            old.valid=true; old.spread=spreading; old.launched=now; old.goal=goal; old.stage=2; old.failures=0;
            old.path={here,goal}; value->Set(old);
            GroupBotTrace::LogCcGate(ai,"gruul_move","reason="+std::string(reason)+";result=native_fallback;stage=2;x="+
                std::to_string(goal.x)+";y="+std::to_string(goal.y)+";urgent="+std::to_string(urgent));
            return true;
        }
    }
    ++old.failures; value->Set(old);
    // Always on (throttled) so the next live review can see why a bot stood still.
    if (old.failures==1 || old.failures%4==0)
        GroupBotTrace::LogCcGate(ai,"gruul_move","reason="+std::string(reason)+";result=no_route;failures="+std::to_string(old.failures)+
            ";urgent="+std::to_string(urgent)+";candidates="+std::to_string(candidates.size())+";strict_rejects="+
            std::to_string(rejected[0])+";native_rejects="+std::to_string(rejected[1])+";hazard_rejects="+
            std::to_string(hazardRejected)+";room_rejects="+std::to_string(roomRejected)+";floor_rejects="+
            std::to_string(floorRejected)+";recovery_tried="+std::to_string(recoveryTried)+";recovery_rejects="+
            std::to_string(recoveryRejected)+";drop_tried="+std::to_string(dropTried)+";travel="+std::to_string(travel));
    GroupBotTrace::LogReason(ai,"gruul_move","no_safe_navigable_route",f.boss); return false;
}
int GruulsLair::GruulHealPriority(PlayerbotAI* ai,Unit const* target)
{
    auto f=GetGruulEncounter(ai); if (!f.active || !target) return 0;
    return GP::HealPriority(target->GetHealthPercent(),target==f.main,target==f.off,Slammed(target),f.growth);
}
Unit* GruulsLair::GetGruulHealTarget(PlayerbotAI* ai)
{
    auto f=GetGruulEncounter(ai); Player* bot=ai->GetBot();
    if (!f.active || !IsHealer(bot)) return nullptr;
    Player* assigned=HealerOwner(f,bot);
    Unit* best=nullptr; int priority=0;
    for (Player* p : f.members)
    {
        if (p->GetHealthPercent()>=95 || bot->GetDistance(p)>ai->GetRange("heal") || !bot->IsWithinLOSInMap(p)) continue;
        int score=GP::HealPriority(p->GetHealthPercent(),p==f.main,p==f.off,Slammed(p),f.growth);
        if (p==assigned) score+=120;
        if (score>priority) { priority=score; best=p; }
    }
    return best;
}
GruulSpell GruulsLair::GruulSupport(PlayerbotAI* ai)
{
    auto f=GetGruulEncounter(ai); Player* bot=ai->GetBot(); if (!f.active || Controlled(bot)) return {};
    auto pick=[&](std::initializer_list<char const*> names,Unit* target,bool urgent)->GruulSpell
    { for (auto name : names) if (InstantReady(ai,name,target)) return {name,target,urgent}; return {}; };
    bool tank=PhysicalTank(bot);
    if (tank && bot->GetHealthPercent()<(f.growth>=8 ? 65 : 45))
    {
        // TBC Divine Protection is an immunity; never drop a tank's threat.
        auto s=pick({"shield wall","last stand","barkskin"},bot,true);
        if (!s.name.empty()) return s;
    }
    if (f.spread && bot->GetHealthPercent()<65)
    { auto s=pick({"barkskin","power word: shield"},bot,true); if (!s.name.empty()) return s; }
    if (tank && !f.spread && !Danger(ai,f))
    {
        if (bot->getClass()==CLASS_WARRIOR && f.boss->GetVictim()==bot) return pick({"shield block"},bot,false);
        if (bot->getClass()==CLASS_PALADIN)
        {
            if (!ai->HasAura("righteous fury",bot)) return pick({"righteous fury"},bot,false);
            if (!ai->HasAura("seal of righteousness",bot)) return pick({"seal of righteousness"},bot,false);
            if (!ai->HasAura("holy shield",bot)) return pick({"holy shield"},bot,false);
        }
    }
    if (IsHealer(bot) && (f.silenceSoon || f.spread) && !bot->HasAuraType(SPELL_AURA_MOD_SILENCE))
    {
        Player* target=HealerOwner(f,bot);
        if (target)
            for (char const* name : {"renew","rejuvenation","lifebloom","power word: shield"})
                if (!ai->HasAura(name,target) && InstantReady(ai,name,target)) return {name,target,false};
    }
    if (!f.spread && !Danger(ai,f) && f.main && f.boss->GetVictim()==f.main && f.boss->GetHealthPercent()<90 &&
        (!f.off || f.boss->getThreatManager().getThreat(f.off)>0))
    {
        if (bot->getClass()==CLASS_SHAMAN && !bot->HasAura(57724) && !bot->HasAura(57723) &&
            !ai->HasAura("bloodlust",bot) && !ai->HasAura("heroism",bot)) return pick({"bloodlust","heroism"},bot,false);
        if (!tank && !IsHealer(bot) && ThreatReady(ai,f,f.boss))
        {
            auto burst=pick({"adrenaline rush","blade flurry","rapid fire","bestial wrath","arcane power",
                "icy veins","combustion","death wish","recklessness","berserking"},bot,false);
            if (!burst.name.empty()) return burst;
        }
    }
    // Native Rebirth only; preserve the selected corpse with the spell in the action.
    if (bot->getClass()==CLASS_DRUID && !tank && !f.spread && !Danger(ai,f))
        for (Player* p : Members(ai,false))
            if (!p->IsAlive() && (PlayerbotAI::IsTank(p) || IsHealer(p)) && ai->CanCastSpell("rebirth",p,0))
                return {"rebirth",p,false};
    return {};
}
bool GruulsLair::GruulSupportPossible(PlayerbotAI* ai,std::string const& name,Unit* target)
{ return InstantReady(ai,name,target); }
bool GruulsLair::GruulPetUnsafe(PlayerbotAI* ai)
{
    auto f=GetGruulEncounter(ai); if (!f.active) return false;
    Pet* pet=ai->GetBot()->GetPet();
    return pet && (f.spread || !ThreatReady(ai,f,f.boss) || !GP::Safe(f.state.fields,At(pet)) ||
        !GP::Segment(f.state.fields,At(pet),At(f.boss)));
}
void GruulsLair::GruulRecallPet(PlayerbotAI* ai)
{
    Player* bot=ai->GetBot(); Pet* pet=bot->GetPet(); if (!pet) return;
    pet->AttackStop();
    WorldPacket passive(CMSG_PET_ACTION); passive<<pet->GetObjectGuid()<<uint32((ACT_REACTION<<24)|REACT_PASSIVE)<<uint64(0);
    bot->GetSession()->HandlePetAction(passive);
    WorldPacket follow(CMSG_PET_ACTION); follow<<pet->GetObjectGuid()<<uint32((ACT_COMMAND<<24)|COMMAND_FOLLOW)<<uint64(0);
    bot->GetSession()->HandlePetAction(follow);
}
