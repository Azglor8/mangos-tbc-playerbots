#include "playerbot/playerbot.h"
#include "CoilfangWitchTrash.h"
#include "CoilfangWitchPolicy.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/GroupBotTrace.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include <map>
#include <mutex>

using namespace ai;
namespace P = ai::CoilfangWitchPolicy;

namespace
{
    std::mutex witchLock;
    std::map<std::pair<uint32, uint64>, P::WitchState> witches;   // (instance, witch)

    class WitchCheck
    {
    public:
        explicit WitchCheck(WorldObject const* origin) : origin(origin) {}
        WorldObject const& GetFocusObject() const { return *origin; }
        bool operator()(Unit* u)
        {
            return u && u->GetEntry() == P::NPC_FATHOM_WITCH && u->IsAlive() && u->IsInCombat() &&
                origin->IsWithinDistInMap(u, P::SEARCH_RANGE);
        }
    private:
        WorldObject const* origin;
    };

    bool Eligible(PlayerbotAI* ai)
    {
        Player* bot = ai ? ai->GetBot() : nullptr;
        return bot && bot->IsInWorld() && bot->IsAlive() && bot->GetMapId() == P::MAP_SERPENTSHRINE &&
            bot->GetGroup() && !PlayerbotAI::IsTank(bot) && !PlayerbotAI::IsHeal(bot) && !ai->IsRanged(bot);
    }

    // Engaged witches that have not used Shadow Nova yet.
    std::vector<Unit*> PendingWitches(PlayerbotAI* ai)
    {
        std::vector<Unit*> out;
        if (!Eligible(ai))
            return out;
        Player* bot = ai->GetBot();
        std::list<Unit*> units;
        WitchCheck check(bot);
        MaNGOS::UnitListSearcher<WitchCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, P::SEARCH_RANGE);

        uint32 const now = WorldTimer::getMSTime();
        std::lock_guard<std::mutex> guard(witchLock);
        for (Unit* u : units)
        {
            P::WitchState& s = witches[{ bot->GetInstanceId(), u->GetObjectGuid().GetRawValue() }];
            P::Observe(s, now);
            if (P::Pending(s, now))
                out.push_back(u);
        }
        return out;
    }

    float Nearest(std::vector<Unit*> const& units, float x, float y)
    {
        float best = 1000.0f;
        for (Unit* u : units)
            best = std::min(best, std::hypot(u->GetPositionX() - x, u->GetPositionY() - y));
        return best;
    }

    bool InDanger(Player* bot, std::vector<Unit*> const& pending)
    {
        return !pending.empty() && Nearest(pending, bot->GetPositionX(), bot->GetPositionY()) < P::UNSAFE_RANGE;
    }
}

void CoilfangWitchTrash::ObserveSpellGo(Player* bot, WorldPacket const& packet)
{
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != P::MAP_SERPENTSHRINE)
        return;
    WorldPacket p(packet);
    p.rpos(0);
    ObjectGuid source, caster;
    uint32 spellId = 0;
    p >> source.ReadAsPacked();
    p >> caster.ReadAsPacked();
    p >> spellId;
    if (spellId != P::SPELL_SHADOW_NOVA || !caster.IsCreature() || caster.GetEntry() != P::NPC_FATHOM_WITCH)
        return;

    uint32 const now = WorldTimer::getMSTime();
    std::lock_guard<std::mutex> guard(witchLock);
    P::WitchState& s = witches[{ bot->GetInstanceId(), caster.GetRawValue() }];
    P::Observe(s, now);
    s.nova = true;
}

bool CoilfangWitchTrash::HoldingMelee(PlayerbotAI* ai)
{
    return !PendingWitches(ai).empty();
}

bool CoilfangWitchNovaTrigger::IsActive()
{
    return Eligible(ai) && InDanger(ai->GetBot(), PendingWitches(ai));
}

bool CoilfangWitchNovaAction::isUseful() { return Eligible(ai) && InDanger(bot, PendingWitches(ai)); }
bool CoilfangWitchNovaAction::isPossible() { return ai->CanMove(); }

bool CoilfangWitchNovaAction::Execute(Event&)
{
    std::vector<Unit*> const pending = PendingWitches(ai);
    if (!InDanger(bot, pending))
        return false;

    float x = 0.0f, y = 0.0f, z = 0.0f, bestTravel = 1000.0f;
    char const* how = "ally";
    // First choice: the nearest group member already out of range (known floor, no new pulls).
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->getSource();
        if (!m || m == bot || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != bot->GetMap() ||
            Nearest(pending, m->GetPositionX(), m->GetPositionY()) < P::RETREAT_RANGE)
            continue;
        float const travel = bot->GetDistance(m);
        if (travel < bestTravel && travel < P::SEARCH_RANGE)
        {
            bestTravel = travel;
            x = m->GetPositionX(); y = m->GetPositionY(); z = m->GetPositionZ();
        }
    }
    // Fallback: the shortest visible point that is out of range.
    if (bestTravel >= P::SEARCH_RANGE)
    {
        how = "point";
        for (float radius = 8.0f; radius <= 40.0f && bestTravel >= P::SEARCH_RANGE; radius += 8.0f)
            for (int step = 0; step < 16; ++step)
            {
                float const angle = step * M_PI_F / 8.0f;
                float const px = bot->GetPositionX() + std::cos(angle) * radius;
                float const py = bot->GetPositionY() + std::sin(angle) * radius;
                float const pz = bot->GetMap()->GetHeight(px, py, bot->GetPositionZ() + 4.0f);
                if (pz <= INVALID_HEIGHT || std::fabs(pz - bot->GetPositionZ()) > 5.0f ||
                    Nearest(pending, px, py) < P::RETREAT_RANGE || !bot->IsWithinLOS(px, py, pz + 1.0f, true))
                    continue;
                x = px; y = py; z = pz; bestTravel = radius;
                break;
            }
    }
    if (bestTravel >= P::SEARCH_RANGE)
    {
        GroupBotTrace::LogReason(ai, "coilfang_witch_nova", "no_safe_spot", pending.front());
        return false;
    }

    bot->AttackStop();
    if (bot->IsNonMeleeSpellCasted(false))
        bot->InterruptNonMeleeSpells(false);
    bot->GetMotionMaster()->Clear();
    bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
    GroupBotTrace::LogReason(ai, "coilfang_witch_nova", "retreat", pending.front(),
        std::string("to=") + how + ";pending=" + std::to_string(pending.size()) +
        ";travel=" + std::to_string(bestTravel));
    SetDuration(sPlayerbotAIConfig.reactDelay);
    return true;
}

float CoilfangWitchNovaMultiplier::GetValue(Action* action)
{
    if (!action)
        return 1.0f;
    std::string const& name = action->getName();
    if (name == "coilfang witch nova" || name == "underbog colossus aoe escape")
        return 1.0f;
    bool const approach = dynamic_cast<MovementAction*>(action) || name == "charge" || name == "intercept" ||
        name == "feral charge - bear" || name == "feral charge - cat" || name == "feral charge";
    return approach && CoilfangWitchTrash::HoldingMelee(ai) ? 0.0f : 1.0f;
}
