#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ai { namespace GruulPolicy
{
    constexpr float PI = 3.141592654f;
    struct Point { float x = 0, y = 0; };
    inline Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y}; }
    inline Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
    inline Point operator*(Point a, float n) { return {a.x * n, a.y * n}; }
    inline float Length(Point a) { return std::hypot(a.x, a.y); }
    constexpr Point CENTER{237.403f,357.981f};
    inline Point Normal(Point p) { return p*(1.f/std::max(.001f,Length(p))); }
    struct Field { Point at; float radius; };
    // Conservative search envelope around the locally verified 19044 spawn.
    // Native indoor floor and complete MMap checks are still mandatory.
    inline bool InRoom(Point p) { return Length(p - Point{237.403f, 357.981f}) < 82 && p.x > 175 && p.y > 280; }
    inline bool NavigationRoom(Point p) { return Length(p-CENTER)<100 && p.x>155 && p.y>275; }
    // Radius of the fighting floor from CENTER at each 10 degree bearing, measured
    // from the installed 565 navmesh (main walkable component below z 1.5, gaps
    // under 4 yards ignored). The rock rim and its nav islands lie outside it, and
    // bot paths never leave them: Cish spent the 1 Nov 2026 pull at (221,410,10).
    // 160-190 degrees are capped at the room mouth, where Gruul goes out of sight.
    constexpr float FLOOR_EDGE[36]={35.5f,40,37.5f,34,50,60,53,62.5f,62.5f,64,59.5f,53,
        56.5f,51.5f,52.5f,52,51,51,51,51,53.5f,45,50,51.5f,51.5f,48.5f,48.5f,46.5f,48.5f,51,47,50.5f,43.5f,41.5f,47,46};
    constexpr float FLOOR_TOP=4.f,THROW_EDGE=3.f;
    // Positive inside the floor, negative outside it.
    inline float FloorClearance(Point p)
    {
        Point d=p-CENTER;float bearing=std::atan2(d.y,d.x)*18/PI;
        if(bearing<0) bearing+=36;
        int low=int(bearing)%36;float part=bearing-std::floor(bearing);
        return FLOOR_EDGE[low]*(1-part)+FLOOR_EDGE[(low+1)%36]*part-Length(d);
    }
    inline bool OnFloor(Point p,float z) { return FloorClearance(p)>0 && z<FLOOR_TOP; }
    inline bool CombatRoom(Point p) { return InRoom(p) && Length(p-CENTER)<55 && FloorClearance(p)>0; }
    // How many samples of a flight arc to keep. A bot has no client to stop it at
    // the rim, and Ground Slam throws up to 37 yards; a throw inward always completes.
    inline size_t ThrowKeep(Point launch,std::vector<Point> const& arc)
    {
        float clearance=FloorClearance(launch);
        for(size_t i=0;i<arc.size();++i)
        {
            float next=FloorClearance(arc[i]);
            if(next<THROW_EDGE && next<=clearance) return i;
            clearance=next;
        }
        return arc.size();
    }
    inline bool Safe(std::vector<Field> const& fields, Point p)
    {
        for (auto const& h : fields) if (Length(p - h.at) < h.radius) return false;
        return true;
    }
    // Shared/recorded Cave In fields carry native radius + CAVE_MARGIN.
    constexpr float CAVE_MARGIN = 2.f;
    // The native tick is applied within the radius, but PersistentAreaAura::Update
    // only removes it once 3D distance minus the target's combat reach exceeds
    // the radius. Male Tauren (model reach 4.05) stayed in the aura at 11 yards.
    inline float CaveExitMargin(float reach) { return std::max(CAVE_MARGIN, reach + .5f); }
    // Widen the shared fields for one actor. A live Cave In aura while outside
    // every widened field means the model is still short: extend the nearest
    // field two yards past the actor so it keeps leaving until the aura drops.
    inline void ActorFields(std::vector<Field>& fields, Point p, float reach, bool affected)
    {
        float extra = CaveExitMargin(reach) - CAVE_MARGIN;
        for (auto& h : fields) h.radius += extra;
        if (!affected || fields.empty() || !Safe(fields, p)) return;
        auto nearest = std::min_element(fields.begin(), fields.end(),
            [p](Field const& a, Field const& b) { return Length(p - a.at) < Length(p - b.at); });
        nearest->radius = std::max(nearest->radius, Length(p - nearest->at) + 2.f);
    }
    // slack > 0 tolerates small native-spline wiggles while already leaving a
    // field; it never permits entering or crossing one from outside.
    inline bool Segment(std::vector<Field> const& fields, Point a, Point b, float slack = 0)
    {
        for (auto const& h : fields)
        {
            float before = Length(a - h.at), after = Length(b - h.at);
            if (before < h.radius)
            {
                Point away=a-h.at,d=b-a;
                if (slack > 0) { if (after + slack < before) return false; continue; }
                if (after + .01f < before || away.x*d.x+away.y*d.y < -.01f) return false;
            }
            else
            {
                Point d = b - a;
                float t = std::clamp(((h.at.x-a.x)*d.x + (h.at.y-a.y)*d.y) /
                    std::max(.0001f, d.x*d.x+d.y*d.y), 0.f, 1.f);
                if (Length(a + d*t - h.at) < h.radius) return false;
            }
        }
        return true;
    }
    // Native MMaps know walls, but not temporary Cave In circles. Plan around
    // the live fields first, then validate every leg against the native mesh.
    // room: predicate accepting detour nodes (each encounter has its own floor envelope).
    template<class Room>
    inline std::vector<Point> Route(std::vector<Field> const& fields,Point start,Point goal,Room room)
    {
        if (Segment(fields,start,goal)) return {start,goal};
        std::vector<Point> nodes{start,goal};
        for (auto const& h : fields) for (int i=0;i<24;++i)
        {
            float a=i*PI/12;Point p=h.at+Point{std::cos(a),std::sin(a)}*(h.radius+1.2f);
            if (room(p) && Safe(fields,p)) nodes.push_back(p);
        }
        std::vector<float> cost(nodes.size(),1e9f);std::vector<int> prev(nodes.size(),-1);
        std::vector<bool> used(nodes.size(),false);cost[0]=0;
        for (size_t step=0;step<nodes.size();++step)
        {
            size_t at=nodes.size();
            for(size_t i=0;i<nodes.size();++i) if(!used[i] && (at==nodes.size() || cost[i]<cost[at])) at=i;
            if(at==nodes.size() || cost[at]>=1e9f) break;
            if(at==1) break;used[at]=true;
            for(size_t i=1;i<nodes.size();++i) if(!used[i] && Segment(fields,nodes[at],nodes[i]))
            {float next=cost[at]+Length(nodes[i]-nodes[at]);if(next<cost[i]){cost[i]=next;prev[i]=int(at);}}
        }
        if(prev[1]<0) return {};
        std::vector<Point> out;for(int i=1;i>=0;i=prev[i]){out.push_back(nodes[i]);if(i==0)break;}
        std::reverse(out.begin(),out.end());return out;
    }
    inline std::vector<Point> Route(std::vector<Field> const& fields,Point start,Point goal)
    { return Route(fields,start,goal,[](Point p){ return NavigationRoom(p); }); }
    // Core Shatter uses 20 yards minus the exploding player's combat reach.
    // Sum contributions: several moderately close players can still kill.
    inline float ShatterRisk(Point p, std::vector<Point> const& others, float reach = 1.5f)
    {
        float risk = 0;
        for (auto q : others) risk += std::max(0.f, 1.f - std::max(0.f, Length(p-q)-reach)/20.f);
        return risk;
    }
    // Gronn Lord's Grasp adds one 20% slow per second; the fifth stack Stones.
    // Yards still coverable at the current (already slowed) run speed.
    inline float GraspTravel(float speed, unsigned stacks)
    {
        if (stacks >= 5) return 0;
        float base = speed / std::max(.2f, 1.f - .2f*stacks), total = 0;
        for (unsigned k = stacks; k < 5; ++k) total += base * (1.f - .2f*k);
        return total * .85f;
    }
    // Shortest way out of every field containing p, weighted by depth. Cave In
    // lands on its target's feet; from the exact centre step sideways around
    // the room (keeps casting distance, avoids walls and the boss's melee).
    inline Point EscapeDirection(std::vector<Field> const& fields, Point p)
    {
        Point side = p - CENTER; side = Length(side) < .05f ? Point{0,1} : Normal(Point{-side.y, side.x});
        Point sum{0,0};
        for (auto const& h : fields)
        {
            float d = Length(p - h.at);
            if (d >= h.radius) continue;
            Point out = d < .05f ? side : (p - h.at)*(1.f/d);
            sum = sum + out*(h.radius - d + .1f);
        }
        return Length(sum) < .001f ? side : Normal(sum);
    }
    inline std::vector<Point> EscapeGoals(std::vector<Field> const& fields, Point p)
    {
        std::vector<Point> goals;
        if(Safe(fields,p)) return goals;
        Point out=EscapeDirection(fields,p); float base=std::atan2(out.y,out.x);
        for(int i=0;i<32;++i)
        {
            float a=base+i*PI/16; Point dir{std::cos(a),std::sin(a)}; float distance=0;
            for(auto const& h : fields)
            {
                Point delta=p-h.at; float d=Length(delta);
                if(d>=h.radius) continue;
                float dot=delta.x*dir.x+delta.y*dir.y;
                distance=std::max(distance,-dot+std::sqrt(std::max(0.f,dot*dot+h.radius*h.radius-d*d))+1.f);
            }
            Point goal=p+dir*distance;
            if(NavigationRoom(goal) && Safe(fields,goal) && Segment(fields,p,goal)) goals.push_back(goal);
        }
        return goals;
    }
    // Only proposals: a real floor/collision walk plus a complete native
    // continuation must be proved before leaving an isolated landing patch.
    inline std::vector<Point> RecoveryGoals(Point here)
    {
        std::vector<Point> goals;
        for(float radius : {2.f,4.f,6.f,8.f}) for(int i=0;i<32;++i)
        {
            float angle=i*PI/16;Point p=here+Point{std::cos(angle),std::sin(angle)}*radius;
            if(NavigationRoom(p)) goals.push_back(p);
        }
        return goals;
    }
    // Landing spots for a bot stranded on the rim, nearest first. Only proposals:
    // the floor height and a complete native onward route are still required.
    inline std::vector<Point> DropGoals(Point here)
    {
        std::vector<Point> goals;
        for(float radius=4;radius<=32;radius+=4) for(int i=0;i<16;++i)
        {
            float angle=i*PI/8;Point p=here+Point{std::cos(angle),std::sin(angle)}*radius;
            if(FloorClearance(p)>=2) goals.push_back(p);
        }
        return goals;
    }
    inline bool Warning(uint32_t now, uint32_t next)
    {
        int32_t remaining = int32_t(next-now);
        return next && remaining <= 6000 && remaining >= -12000;
    }
    inline bool ThreatAllowed(float own, float main, float off, bool isTank, bool melee, bool offReady)
    {
        if (isTank) return true;
        if (main <= 0) return false;
        // Melee must stay below the Hurtful owner, not merely below Gruul's victim.
        if (melee) return offReady && off > 0 && own < std::min(main, off)*.85f;
        return own < main*.90f;
    }
    inline bool SlamPhase(uint32_t now,uint32_t began,bool completed)
    { return began && !completed && uint32_t(now-began)<15000; }
    inline int HealPriority(float hp, bool main, bool off, bool grasp, unsigned growth)
    {
        if (hp >= 98) return 0;
        if (hp < 25) return 1000 + int(100-hp);
        return (main ? 500 : off ? 450 : 100) + int(100-hp) +
            ((main || off) ? int(std::min(growth, 30u))*4 : 0) + (grasp ? 70 : 0);
    }
} }
