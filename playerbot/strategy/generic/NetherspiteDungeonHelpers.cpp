#include "playerbot/playerbot.h"
#include "NetherspiteDungeonHelpers.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/strategy/generic/OfftankStrategy.h"
#include "playerbot/GroupBotTrace.h"
#include "BossCombatStay.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSplineInit.h"
#include "Maps/GridMap.h"
#include "Spells/SpellMgr.h"
#include <iomanip>

using namespace ai;
using namespace ai::Karazhan;
namespace NP = ai::NetherspitePolicy;

namespace
{
    constexpr uint32 PORTAL[3] = {17369, 17367, 17368};
    constexpr uint32 BUFF[3] = {30421, 30422, 30423};
    constexpr uint32 EXHAUSTION[3] = {38637, 38638, 38639};
    constexpr int32 DURATION[3] = {20000, 10000, 8000};
    constexpr NP::Point ROOM_CENTER{-11150.7852f, -1639.4951f};
    constexpr uint32 NETHERBREATH = 38523;
    // A carry leaves red uncovered for up to nine seconds, so it is only worth
    // it when the beam is too short for the tank to stand between boss and portal.
    constexpr float RECENTER_BEAM_LENGTH = 22.0f;
    constexpr float BANISH_SLOT_TOLERANCE = 3.0f;
    NP::Point NetherspitePoint(Unit* u) { return {u->GetPositionX(), u->GetPositionY()}; }
    bool Deadline(uint32 until, uint32 now) { return until && int32(until - now) > 0; }
    uint32 Stacks(Unit* u, int c)
    {
        SpellAuraHolder* aura = u ? u->GetSpellAuraHolder(BUFF[c]) : nullptr;
        return aura ? aura->GetStackAmount() : 0;
    }
    int32 Remaining(Unit* u, int c)
    {
        SpellAuraHolder* aura = u ? u->GetSpellAuraHolder(BUFF[c]) : nullptr;
        return aura ? aura->GetAuraDuration() : 0;
    }
    bool Present(Player* p, Player* bot)
    {
        return p && p->IsInWorld() && p->IsAlive() && p->GetMap() == bot->GetMap() &&
            std::abs(p->GetPositionZ() - bot->GetPositionZ()) < 10 && p->GetDistance(bot) < 160;
    }
    bool Controlled(Unit* u)
    {
        return u->HasAuraType(SPELL_AURA_MOD_STUN) || u->HasAuraType(SPELL_AURA_MOD_FEAR) ||
            u->HasAuraType(SPELL_AURA_MOD_CONFUSE);
    }
    std::vector<Player*> Members(PlayerbotAI* ai)
    {
        std::vector<Player*> result;
        Player* bot = ai->GetBot();
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Present(ref->getSource(), bot)) result.push_back(ref->getSource());
        std::sort(result.begin(), result.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return result;
    }
    void Share(PlayerbotAI* ai, NetherspiteState const& state)
    {
        for (Player* member : Members(ai))
            if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
                memberAi->GetAiObjectContext()->GetValue<NetherspiteState>("netherspite state")->Set(state);
    }
    NP::Member Describe(PlayerbotAI* ai, Player* p, NetherspiteState const& state)
    {
        NP::Member m;
        m.id = p->GetObjectGuid().GetRawValue();
        m.tank = PlayerbotAI::IsTank(p) || (p->GetPlayerbotAI() && IsOfftank(p->GetPlayerbotAI()));
        m.offtank = p->GetPlayerbotAI() && IsOfftank(p->GetPlayerbotAI());
        m.feral = p->getClass() == CLASS_DRUID && m.tank;
        m.healer = PlayerbotAI::IsHeal(p);
        m.ranged = ai->IsRanged(p);
        // Feral mana remains vulnerable in forms. Keep it for shifting/red.
        m.manaless = p->getClass() == CLASS_ROGUE || p->getClass() == CLASS_WARRIOR;
        m.alive = p->IsAlive(); m.controlled = Controlled(p);
        m.health = p->GetHealthPercent(); m.mana = p->GetMaxPower(POWER_MANA); m.maxHealth = p->GetMaxHealth();
        m.manaPct = m.mana ? p->GetPower(POWER_MANA) * 100 / m.mana : 100;
        for (int c = 0; c < 3; ++c)
        {
            m.exhausted[c] = p->HasAura(EXHAUSTION[c]); m.stacks[c] = Stacks(p, c);
            m.retired[c] = std::find(state.retired[c].begin(), state.retired[c].end(), p->GetObjectGuid()) != state.retired[c].end();
        }
        return m;
    }
    bool Intercepts(Unit* portal, Unit* boss, Player* player)
    {
        if (!portal || !player || player->HasAura(EXHAUSTION[portal->GetEntry() == PORTAL[0] ? 0 : portal->GetEntry() == PORTAL[1] ? 1 : 2])) return false;
        return portal->isInFront(player, 100, 5 * NP::PI / 180) &&
            NP::Length(NetherspitePoint(player) - NetherspitePoint(portal)) + 0.5f < NP::Length(NetherspitePoint(boss) - NetherspitePoint(portal));
    }
    Player* Interceptor(NetherspiteEncounter const& fight, int c, std::vector<Player*> const& members)
    {
        Player* result = nullptr;
        for (Player* p : members)
            if (Intercepts(fight.portals[c], fight.boss, p) &&
                (!result || p->GetDistance(fight.portals[c]) < result->GetDistance(fight.portals[c]))) result = p;
        return result;
    }
    bool RedUncovered(NetherspiteEncounter const& fight, std::vector<Player*> const& members)
    {
        Player* actual = Interceptor(fight, NP::RED, members);
        return !actual || Remaining(actual, NP::RED) <= DURATION[NP::RED] - 1800 ||
            !(PlayerbotAI::IsTank(actual) || (actual->GetPlayerbotAI() && IsOfftank(actual->GetPlayerbotAI())));
    }
    void OpenRedPickup(NP::Scene& scene)
    {
        scene.beams[NP::GREEN].passable = scene.beams[NP::BLUE].passable = true;
    }
    void Retire(NetherspiteState& state, int c, ObjectGuid guid)
    {
        if (guid && std::find(state.retired[c].begin(), state.retired[c].end(), guid) == state.retired[c].end())
            state.retired[c].push_back(guid);
    }
    bool Destination(PlayerbotAI* ai, NetherspiteEncounter const& fight, NP::Point& goal, int& allowed);
    void DelayRetry(NetherspiteState& state, int c, ObjectGuid guid, uint32 now)
    {
        // Long enough for the other tank to take over, but a full three-second
        // bench on the only unexhausted tank left the boss on the raid (31 Oct).
        if (guid) state.retryAfter[c][guid] = now + (c == NP::RED ? 500 : 3000);
    }
    void Assign(PlayerbotAI* ai, NetherspiteEncounter& fight, std::vector<Player*> const& members, uint32 now)
    {
        auto& state = fight.state;
        auto resolve = [&](ObjectGuid guid) -> Player*
        {
            for (Player* p : members) if (p->GetObjectGuid() == guid) return p;
            return nullptr;
        };
        auto busy = [&]()
        {
            std::vector<uint64_t> ids;
            for (ObjectGuid g : state.owners) if (g) ids.push_back(g.GetRawValue());
            for (ObjectGuid g : state.incoming) if (g) ids.push_back(g.GetRawValue());
            return ids;
        };
        // Tanks belong on red. Green may only borrow one after red is really
        // held and nobody else in the raid is free to soak it. A route failing
        // for one scan is not that: it sent the spare tank to green 2 s into a
        // generation while red had no tank at all (31 Oct).
        auto greenNeedsTank = [&]()
        {
            Player* red = resolve(state.owners[NP::RED]);
            if (!red || !Stacks(red, NP::RED)) return false;
            auto used = busy();
            for (Player* p : members)
            {
                if (!p->GetPlayerbotAI()) continue;
                auto m = Describe(ai, p, state);
                if (!m.tank && NP::Eligible(m, NP::GREEN) && std::find(used.begin(), used.end(), m.id) == used.end()) return false;
            }
            return true;
        };
        auto choose = [&](int c, bool handoff, bool emergency = false) -> ObjectGuid
        {
            bool tanksForGreen = c == NP::GREEN && greenNeedsTank();
            std::vector<NP::Member> roster;
            for (Player* p : members)
                if (PlayerbotAI* memberAi = p->GetPlayerbotAI())
                {
                    auto retry = state.retryAfter[c].find(p->GetObjectGuid());
                    if (retry != state.retryAfter[c].end() && Deadline(retry->second, now)) continue;
                    if (!memberAi->HasStrategy("netherspite", BotState::BOT_STATE_COMBAT) ||
                        !memberAi->HasStrategy("netherspite", BotState::BOT_STATE_REACTION) || !memberAi->CanMove()) continue;
                    auto m = Describe(ai, p, state);
                    if (!NP::Eligible(m, c)) continue;
                    if (c == NP::GREEN && m.tank && !tanksForGreen) continue;
                    auto candidate = fight;
                    candidate.state.owners[c] = p->GetObjectGuid();
                    candidate.state.incoming[c] = ObjectGuid();
                    if (handoff) { candidate.state.owners[c] = state.owners[c]; candidate.state.incoming[c] = p->GetObjectGuid(); }
                    if (c == NP::RED && RedUncovered(fight, members)) OpenRedPickup(candidate.scene);
                    NP::Point goal; int allowed;
                    if (!Destination(memberAi, candidate, goal, allowed)) continue;
                    auto route = NP::Route(candidate.scene, NetherspitePoint(p), goal, allowed);
                    if (route.empty()) continue;
                    for (size_t i = 1; i < route.size(); ++i) m.travel += NP::Length(route[i] - route[i - 1]);
                    roster.push_back(m);
                }
            auto used = busy();
            // Green recovery may borrow an unconfirmed blue replacement while
            // the current blue owner continues soaking. Never steal live blue.
            Player* blue = resolve(state.owners[NP::BLUE]);
            Player* blueNext = resolve(state.incoming[NP::BLUE]);
            bool borrow = c == NP::GREEN && emergency && blue && blueNext &&
                Interceptor(fight, NP::BLUE, members) == blue && Remaining(blue, NP::BLUE) > DURATION[NP::BLUE] - 1800 &&
                !Stacks(blueNext, NP::BLUE);
            if (borrow) used.erase(std::remove(used.begin(), used.end(), blueNext->GetObjectGuid().GetRawValue()), used.end());
            uint64_t id = NP::Choose(roster, c, used, handoff, emergency);
            if (borrow && id == blueNext->GetObjectGuid().GetRawValue())
            {
                state.incoming[NP::BLUE] = ObjectGuid();
                GroupBotTrace::LogCcGate(ai, "netherspite_handoff", "reason=green_priority_borrow_blue_replacement;incoming=" + std::to_string(id));
            }
            for (Player* p : members) if (p->GetObjectGuid().GetRawValue() == id) return p->GetObjectGuid();
            return ObjectGuid();
        };
        // Red reserves a tank; green must remain continuously intercepted.
        for (int c : {NP::RED, NP::GREEN, NP::BLUE})
        {
            if (!fight.portals[c]) continue;
            Player* actual = Interceptor(fight, c, members);
            Player* owner = resolve(state.owners[c]);
            bool covered = actual && Remaining(actual, c) > DURATION[c] - 1800;
            Player* incoming = resolve(state.incoming[c]);
            bool humanBlueHold = c == NP::BLUE && owner && !owner->GetPlayerbotAI();
            if (state.incoming[c] && (!incoming || !NP::Eligible(Describe(ai, incoming, state), c) ||
                (!humanBlueHold && WorldTimer::getMSTimeDiff(state.pendingSince[c], now) > 20000)))
            {
                DelayRetry(state, c, state.incoming[c], now); state.incoming[c] = ObjectGuid(); incoming = nullptr;
            }
            if (incoming && actual == incoming && Remaining(incoming, c) > DURATION[c] - 1800 &&
                !(humanBlueHold && Intercepts(fight.portals[c], fight.boss, owner)))
            {
                // Do not release the outgoing player until a real tick proves
                // the replacement has intercepted. No artificial aura edits.
                if (Stacks(owner, c)) Retire(state, c, state.owners[c]);
                state.owners[c] = state.incoming[c];
                state.incoming[c] = ObjectGuid(); state.pendingSince[c] = now;
                if (c == NP::RED) state.redSoakStarted = now - 1000;
                owner = incoming; incoming = nullptr;
                state.relocate[c] = false;
                GroupBotTrace::LogReason(ai, "netherspite_handoff", "confirmed_live_beam_tick", owner);
                std::ostringstream confirmed;
                confirmed << "reason=confirmed_live_beam_tick;colour=" << c << ";owner=" << state.owners[c].GetRawValue();
                GroupBotTrace::LogCcGate(ai, "netherspite_handoff", confirmed.str());
            }
            if (owner && (!Present(owner, ai->GetBot()) || Controlled(owner) || owner->HasAura(EXHAUSTION[c])))
            {
                Retire(state, c, state.owners[c]); state.owners[c] = ObjectGuid(); owner = nullptr;
            }
            // A human actively intercepting owns the beam. Bots may prepare a
            // safe upstream replacement, but never issue movement to a human.
            // Red is the exception: a DPS clipping it for a tick must not stand
            // a bot tank down, or that tank idles for the human's retained 20 s.
            bool clippedRed = c == NP::RED && owner && owner->GetPlayerbotAI() && actual && !Describe(ai, actual, state).tank;
            if (actual && !actual->GetPlayerbotAI() && Remaining(actual, c) > DURATION[c] - 1800 &&
                state.owners[c] != actual->GetObjectGuid() && !clippedRed)
            {
                auto used = busy();
                if (std::find(used.begin(), used.end(), actual->GetObjectGuid().GetRawValue()) == used.end())
                {
                    if (Stacks(owner, c)) Retire(state, c, state.owners[c]);
                    state.owners[c] = actual->GetObjectGuid(); owner = actual;
                    state.pendingSince[c] = now;
                }
            }
            // A human who has left the beam stops owning it. The retained buff
            // says nothing about coverage, so reassign without waiting it out.
            if (owner && !owner->GetPlayerbotAI() && owner != actual && Remaining(owner, c) < DURATION[c] - 2500)
            {
                if (Stacks(owner, c)) Retire(state, c, state.owners[c]);
                state.owners[c] = ObjectGuid(); owner = nullptr;
            }
            if (!owner && incoming)
            {
                state.owners[c] = state.incoming[c]; state.incoming[c] = ObjectGuid();
                owner = incoming; incoming = nullptr;
            }
            if (!owner && !Deadline(state.blockedUntil[c], now))
            {
                state.owners[c] = choose(c, false, c == NP::GREEN && !covered && state.pendingSince[c]); state.pendingSince[c] = now;
                state.relocate[c] = false;
                owner = resolve(state.owners[c]);
                if (owner)
                {
                    std::ostringstream assignment;
                    assignment << "reason=role_assignment;colour=" << c << ";owner=" << state.owners[c].GetRawValue();
                    GroupBotTrace::LogCcGate(ai, "netherspite_assignment", assignment.str());
                }
            }
            if (!owner) continue;
            if (c == NP::RED && actual == owner && Stacks(owner, c) && !state.redSoakStarted)
                state.redSoakStarted = now - 1000;
            auto m = Describe(ai, owner, state);
            bool urgent = NP::Retire(m, c);
            // A capped tank can retain fixation to the imminent phase end.
            // Do not needlessly give the spare red exhaustion just before banish.
            uint32 phaseElapsed = WorldTimer::getMSTimeDiff(state.phaseStarted, now);
            bool redTail = c == NP::RED && phaseElapsed >= 40000 &&
                int32(60000 - std::min(phaseElapsed, uint32(60000))) + 2500 < Remaining(owner, c);
            bool redEmergency = c == NP::RED && (m.health < 35 || (m.stacks[c] && m.maxHealth < 8000));
            bool prepare = urgent || state.relocate[c] || (c == NP::BLUE && (m.stacks[c] >= 15 || !owner->GetPlayerbotAI())) ||
                // An owner already on the beam is only waiting for its first
                // tick. A backup here stood upstream and took the beam from
                // the opening healer after two stacks, wasting that exhaustion.
                (c == NP::GREEN && (!owner->GetPlayerbotAI() ||
                    (!m.manaless && (m.stacks[c] >= 12 || m.mana < 5500)) ||
                    (!covered && actual != owner && (m.stacks[c] || WorldTimer::getMSTimeDiff(state.pendingSince[c], now) > 1500)))) ||
                (c == NP::RED && (m.stacks[c] >= 27 || (!owner->GetPlayerbotAI() && !m.tank)));
            if (c == NP::RED && redTail && !redEmergency && !state.relocate[c]) prepare = false;
            // Serenity refills mana on every tick, so a drained healer takes
            // green from any non-healer as soon as exhaustion allows.
            bool manaRescue = false;
            if (c == NP::GREEN && !m.healer)
                for (Player* p : members)
                    if (p->GetPlayerbotAI() && PlayerbotAI::IsHeal(p))
                    {
                        auto healer = Describe(ai, p, state);
                        if (NP::NeedsGreenMana(healer) && NP::Eligible(healer, NP::GREEN)) manaRescue = true;
                    }
            // If the only available spare tank owns green, first arrange a
            // real green handoff. Once confirmed, that tank is free for red.
            // Stealing it immediately would heal the boss through the gap.
            Player* redOwner = resolve(state.owners[NP::RED]);
            bool needsRedBackup = !redOwner || state.relocate[NP::RED] || NP::Retire(Describe(ai, redOwner, state), NP::RED);
            bool redRescue = c == NP::GREEN && needsRedBackup && m.tank && owner->GetPlayerbotAI() && NP::Eligible(m, NP::RED);
            prepare = prepare || redRescue;
            bool stalled = owner->GetPlayerbotAI() && !Stacks(owner, c) &&
                WorldTimer::getMSTimeDiff(state.pendingSince[c], now) > 20000;
            if ((prepare || stalled || manaRescue) && !incoming && !Deadline(state.blockedUntil[c], now))
            {
                state.incoming[c] = choose(c, true, c == NP::GREEN && (!covered || !owner->GetPlayerbotAI()));
                // A rescue that cannot reach the healer must not spend a DPS.
                Player* next = resolve(state.incoming[c]);
                if (manaRescue && !prepare && !stalled && next && !PlayerbotAI::IsHeal(next)) state.incoming[c] = ObjectGuid();
                if (state.incoming[c])
                {
                    state.pendingSince[c] = now;
                    std::ostringstream prepared;
                    prepared << "reason=prepare_replacement;colour=" << c << ";owner=" << state.owners[c].GetRawValue()
                        << ";incoming=" << state.incoming[c].GetRawValue() << ";stacks=" << m.stacks[c]
                        << ";covered=" << covered << ";actual=" << (actual ? actual->GetObjectGuid().GetRawValue() : 0);
                    GroupBotTrace::LogCcGate(ai, "netherspite_handoff", prepared.str());
                }
            }
            // Low health before the first tick is a pickup emergency, not a
            // completed unsafe soak. Retiring that tank would forbid recovery
            // for the entire generation even after a healer saves it.
            bool hardLimit = (c == NP::RED && redEmergency && m.stacks[c] && !state.incoming[c]) ||
                (c == NP::GREEN && !m.manaless && m.mana < 1500) ||
                (c == NP::BLUE && owner->GetPlayerbotAI() && (m.stacks[c] >= 32 || m.health < 30));
            if (hardLimit || (stalled && !state.incoming[c]))
            {
                if (hardLimit) Retire(state, c, state.owners[c]);
                else DelayRetry(state, c, state.owners[c], now);
                state.owners[c] = ObjectGuid();
                GroupBotTrace::LogReason(ai, "netherspite_handoff", "unsafe_soak_release", owner);
            }
        }
        if (!state.diagnosed || WorldTimer::getMSTimeDiff(state.diagnosed, now) >= 5000)
        {
            state.diagnosed = now;
            for (int c = 0; c < 3; ++c)
                if (fight.portals[c])
                {
                    Player* owner = resolve(state.owners[c]);
                    Player* actual = Interceptor(fight, c, members);
                    float facing = fight.portals[c]->GetOrientation();
                    NP::Point side{-std::sin(facing), std::cos(facing)};
                    std::ostringstream status;
                    status << "reason=beam_status;colour=" << c << ";owner=" << state.owners[c].GetRawValue()
                        << ";incoming=" << state.incoming[c].GetRawValue() << ";actual=" << (actual ? actual->GetObjectGuid().GetRawValue() : 0)
                        << ";covered=" << (actual && Remaining(actual, c) > DURATION[c] - 1800)
                        << ";buff_remaining=" << Remaining(owner, c) << ";stacks=" << Stacks(owner, c)
                        << ";portal_facing=" << facing;
                    if (owner)
                        status << ";owner_x=" << owner->GetPositionX() << ";owner_y=" << owner->GetPositionY()
                            << ";cross_track=" << NP::Dot(NetherspitePoint(owner) - NetherspitePoint(fight.portals[c]), side)
                            << ";intercepts=" << Intercepts(fight.portals[c], fight.boss, owner)
                            << ";strategy=" << (owner->GetPlayerbotAI() && owner->GetPlayerbotAI()->HasStrategy("netherspite", BotState::BOT_STATE_COMBAT));
                    GroupBotTrace::LogCcGate(ai, "netherspite_assignment", status.str());
                }
        }
        Player* red = resolve(state.owners[NP::RED]);
        bool carryHazard = state.recentering && NP::Risk(fight.scene, state.recenterGoal, NP::RED) > 0.03f;
        if (state.recentering && (!red || fight.boss->GetVictim() != red || Remaining(red, NP::RED) < 8000 ||
            WorldTimer::getMSTimeDiff(state.recenterStarted, now) > 9000 ||
            carryHazard || Stacks(red, NP::RED) >= 29 ||
            NP::Length(fight.scene.boss - ROOM_CENTER) < 7)) state.recentering = false;
        bool replanCarry = carryHazard && WorldTimer::getMSTimeDiff(state.recenterStarted, now) <= 9000;
        if (!state.recentering && (!state.recentered || replanCarry) && red && red->GetPlayerbotAI() && fight.boss->GetVictim() == red &&
            Remaining(red, NP::RED) > (replanCarry ? 8000 : 14000) && Stacks(red, NP::RED) < 29 && !state.incoming[NP::RED] &&
            NP::Length(fight.scene.boss - ROOM_CENTER) > 12 && fight.portals[NP::RED] &&
            NP::Length(fight.scene.boss - NetherspitePoint(fight.portals[NP::RED])) < RECENTER_BEAM_LENGTH)
        {
            // A retained native red buff keeps fixation while the tank carries
            // the boss away from a portal. Strict interception cannot pull the
            // boss in that direction: the tank must briefly cross its centre.
            NP::Point direction = NP::Normal(ROOM_CENTER - fight.scene.boss);
            float reach = std::max(3.0f, fight.boss->GetCombatReach() + red->GetCombatReach() - 1);
            float best = 1e9f;
            for (float radius : {0.0f, 4.0f, 8.0f})
                for (int i = 0; i < (radius == 0 ? 1 : 16); ++i)
                {
                    float a = i * NP::PI / 8;
                    NP::Point anchor = ROOM_CENTER + NP::Point{std::cos(a), std::sin(a)} * radius;
                    NP::Point p = anchor + direction * reach;
                    if (!NP::InRoom(p) || NP::Risk(fight.scene, p, NP::RED) > 0.03f ||
                        NP::Risk(fight.scene, anchor, NP::RED) > 0.03f ||
                        NP::Route(fight.scene, NetherspitePoint(red), p, NP::RED).empty()) continue;
                    float score = radius * 3 + NP::Length(p - NetherspitePoint(red));
                    if (score < best) { state.recenterGoal = p; best = score; }
                }
            if (best < 1e9f)
            {
                if (!state.recentered) state.recenterStarted = now;
                state.recentering = true; state.recentered = true;
                std::ostringstream carry;
                carry << "reason=recenter_with_retained_red;owner=" << red->GetObjectGuid().GetRawValue()
                    << ";boss_x=" << fight.scene.boss.x << ";boss_y=" << fight.scene.boss.y
                    << ";goal_x=" << state.recenterGoal.x << ";goal_y=" << state.recenterGoal.y;
                GroupBotTrace::LogCcGate(ai, "netherspite_move", carry.str());
            }
        }
        if ((!state.owners[0] || !state.owners[1] || !state.owners[2]) &&
            (!state.reported || WorldTimer::getMSTimeDiff(state.reported, now) >= 5000))
        {
            state.reported = now;
            std::ostringstream reason;
            reason << "reason=no_eligible_soaker;red=" << state.owners[0].GetRawValue()
                << ";green=" << state.owners[1].GetRawValue() << ";blue=" << state.owners[2].GetRawValue();
            GroupBotTrace::LogCcGate(ai, "netherspite_assignment", reason.str());
        }
    }
    int Colour(NetherspiteEncounter const& fight, Player* bot)
    {
        for (int c = 0; c < 3; ++c)
            if (fight.portals[c] && !bot->HasAura(EXHAUSTION[c]) &&
                (fight.state.owners[c] == bot->GetObjectGuid() || fight.state.incoming[c] == bot->GetObjectGuid())) return c;
        return -1;
    }
    bool RedOut(NetherspiteEncounter const& fight, Player* bot)
    {
        return fight.state.owners[NP::RED] == bot->GetObjectGuid() &&
            (Stacks(bot, NP::RED) >= 29 || (!fight.state.incoming[NP::RED] && !fight.state.recentering &&
                NP::RedStepOut(fight.state.redSoakStarted ? WorldTimer::getMSTimeDiff(fight.state.redSoakStarted, WorldTimer::getMSTime()) : 0,
                    Stacks(bot, NP::RED), Remaining(bot, NP::RED), bot->GetHealthPercent())));
    }
    bool HealingReach(PlayerbotAI* ai, NP::Point p)
    {
        if (!PlayerbotAI::IsHeal(ai->GetBot())) return true;
        for (Player* other : Members(ai))
            if (other->HasAura(BUFF[NP::BLUE]) && other->GetHealthPercent() < 95 &&
                (NP::Length(p - NetherspitePoint(other)) > 35 ||
                    !other->IsWithinLOS(p.x, p.y, ai->GetBot()->GetPositionZ()))) return false;
        return true;
    }
    bool HunterShotBand(PlayerbotAI* ai, NetherspiteEncounter const& fight, float& low, float& high)
    {
        Player* bot = ai->GetBot();
        if (bot->getClass() != CLASS_HUNTER || !ai->IsRanged(bot)) return false;
        float autoMax, autoMin;
        if (!ai->GetSpellRange("auto shot", &autoMax, &autoMin)) return false;
        float steadyMax, steadyMin;
        if (ai->GetSpellRange("steady shot", &steadyMax, &steadyMin))
        {
            autoMin = std::max(autoMin, steadyMin);
            autoMax = std::min(autoMax, steadyMax);
        }
        // CastSpellAction compares these limits to distance minus combined reach.
        float const reach = bot->GetCombinedCombatReach(fight.boss, false);
        low = reach + autoMin;
        high = reach + autoMax;
        return high > low + 2.0f;
    }
    bool HunterShotPosition(PlayerbotAI* ai, NetherspiteEncounter const& fight, NP::Point p,
        float low, float high, float margin = 0.0f)
    {
        // Project from this arena's floor; the movement action checks actual
        // floor, LOS and the complete route before committing the spline.
        float const dz = ai->GetBot()->GetPositionZ() - fight.boss->GetPositionZ();
        float const xy = NP::Length(p - fight.scene.boss);
        return NP::HunterShotDistance(xy, dz, low, high, margin);
    }
    bool BanishSlot(PlayerbotAI* ai, NetherspiteEncounter const& fight, float radius, NP::Point& goal)
    {
        Player* bot = ai->GetBot();
        std::vector<NP::Member> roster;
        for (Player* p : Members(ai))
            if (p->GetPlayerbotAI()) roster.push_back(Describe(ai, p, fight.state));
        auto order = NP::BanishOrder(roster);
        auto self = std::find(order.begin(), order.end(), bot->GetObjectGuid().GetRawValue());
        if (self == order.end()) return false;
        float angle = NP::BanishAngle(self - order.begin(), order.size());
        // A void or a live breath can cover the spoke: slide along the ring.
        for (float turn : {0.0f, 0.15f, -0.15f, 0.3f, -0.3f, 0.45f, -0.45f, 0.6f, -0.6f})
        {
            NP::Point p = fight.scene.boss + NP::Point{std::cos(angle + turn), std::sin(angle + turn)} * radius;
            if (!NP::InRoom(p) || NP::Risk(fight.scene, p, -1) > 0.03f ||
                !fight.boss->IsWithinLOS(p.x, p.y, bot->GetPositionZ())) continue;
            goal = p;
            return true;
        }
        return false;
    }
    bool Destination(PlayerbotAI* ai, NetherspiteEncounter const& fight, NP::Point& goal, int& allowed)
    {
        Player* bot = ai->GetBot();
        NP::Point here = NetherspitePoint(bot);
        int colour = Colour(fight, bot);
        bool blueHumanStandby = false;
        if (colour == NP::BLUE && fight.state.incoming[NP::BLUE] == bot->GetObjectGuid())
        {
            if (Unit* ownerUnit = ai->GetUnit(fight.state.owners[NP::BLUE]))
                if (ownerUnit->GetTypeId() == TYPEID_PLAYER && !static_cast<Player*>(ownerUnit)->GetPlayerbotAI())
                    blueHumanStandby = true;
        }
        allowed = (RedOut(fight, bot) || blueHumanStandby) ? -1 : colour;
        if (colour == NP::RED && fight.state.recentering && fight.state.owners[NP::RED] == bot->GetObjectGuid())
        {
            goal = fight.state.recenterGoal;
            return NP::InRoom(goal) && NP::Risk(fight.scene, goal, NP::RED) <= 0.03f;
        }
        float shotNear = 0.0f, shotFar = 0.0f;
        bool const hunter = HunterShotBand(ai, fight, shotNear, shotFar);
        bool const shotsHere = !hunter || HunterShotPosition(ai, fight, here, shotNear, shotFar);
        if (colour >= 0)
        {
            Unit* portal = fight.portals[colour];
            NP::Point axis = NP::Normal(fight.scene.boss - NetherspitePoint(portal));
            NP::Point side{-axis.y, axis.x};
            NP::Point liveAxis{std::cos(portal->GetOrientation()), std::sin(portal->GetOrientation())};
            float length = NP::Length(fight.scene.boss - NetherspitePoint(portal));
            float offset = colour == NP::RED ? std::max(5.0f, fight.boss->GetCombatReach()) :
                colour == NP::GREEN ? (bot->getClass() == CLASS_WARRIOR || bot->getClass() == CLASS_ROGUE ? 6.0f : 18.0f) :
                ai->IsRanged(bot) ? 20.0f : 6.0f;
            if (!blueHumanStandby && fight.state.incoming[colour] == bot->GetObjectGuid())
            {
                Unit* old = ai->GetUnit(fight.state.owners[colour]);
                if (old) offset = std::max(offset, length - NP::Dot(NetherspitePoint(old) - NetherspitePoint(portal), axis) + 4);
            }
            // After confirmation, remain upstream until the outgoing player
            // has actually left. Moving behind them too early gives the beam
            // straight back, despite a successful initial handoff tick.
            if (fight.state.owners[colour] == bot->GetObjectGuid())
                for (Player* other : Members(ai))
                    if (other != bot && std::find(fight.state.retired[colour].begin(), fight.state.retired[colour].end(),
                        other->GetObjectGuid()) != fight.state.retired[colour].end() && Intercepts(portal, fight.boss, other))
                        offset = std::max(offset, length - NP::Dot(NetherspitePoint(other) - NetherspitePoint(portal), axis) + 4);
            if (allowed >= 0)
                if (Player* nearest = Interceptor(fight, colour, Members(ai)))
                    if (nearest != bot && fight.state.owners[colour] == bot->GetObjectGuid())
                        offset = std::max(offset, length - NP::Length(NetherspitePoint(nearest) - NetherspitePoint(portal)) + 2);
            if (length < 2.5f) return false;
            offset = std::min(offset, length - 1.2f);
            NP::Point center = fight.scene.boss - axis * offset;
            bool incoming = fight.state.incoming[colour] == bot->GetObjectGuid();
            bool holding = !incoming && allowed >= 0 && Interceptor(fight, colour, Members(ai)) == bot &&
                Remaining(bot, colour) > DURATION[colour] - 1800;
            float attackRange = ai->IsRanged(bot) || PlayerbotAI::IsHeal(bot) ? 30.0f :
                fight.boss->GetCombatReach() + bot->GetCombatReach() - 0.5f;
            // A healer's green soak is its mana. Requiring reach to the blue
            // soaker, often across the room, barred healers from green outright.
            bool reachOk = colour == NP::GREEN || HealingReach(ai, here);
            if (hunter && allowed == colour && !blueHumanStandby &&
                (!holding || !shotsHere || NP::Risk(fight.scene, here, colour) > 0.03f))
            {
                // Test live portal rays farther upstream. An incoming soaker
                // must still obey the existing upstream handoff offset.
                float const start = std::max(offset, shotNear - 1.0f);
                float const end = std::min(length - 1.0f, shotFar);
                float best = 1e9f;
                NP::Point chosen{};
                for (NP::Point ray : {axis, liveAxis})
                    for (float d = start; d <= end; d += 1.0f)
                    {
                        NP::Point const p = NetherspitePoint(portal) + ray * (length - d);
                        if (!HunterShotPosition(ai, fight, p, shotNear, shotFar, 1.0f) ||
                            !NP::InRoom(p) || NP::Risk(fight.scene, p, colour) > 0.03f ||
                            !NP::InterceptsBeam(fight.scene.beams[colour], p) ||
                            !fight.boss->IsWithinLOS(p.x, p.y, bot->GetPositionZ())) continue;
                        auto const route = NP::Route(fight.scene, here, p, colour);
                        if (route.empty()) continue;
                        if (holding)
                        {
                            bool retains = true;
                            for (size_t i = 1; retains && i < route.size(); ++i)
                            {
                                int const n = std::max(1, int(std::ceil(NP::Length(route[i] - route[i - 1]) * 2)));
                                for (int j = 1; retains && j <= n; ++j)
                                    retains = NP::InterceptsBeam(fight.scene.beams[colour],
                                        route[i - 1] + (route[i] - route[i - 1]) * (float(j) / n));
                            }
                            if (!retains) continue;
                        }
                        float const score = NP::Length(p - here);
                        if (score < best) { best = score; chosen = p; }
                    }
                if (best < 1e9f) { goal = chosen; return true; }
                // No joint solution: do not drop the beam to take a shot.
            }
            if (holding && NP::Risk(fight.scene, here, colour) <= 0.03f && reachOk &&
                NP::Length(here - fight.scene.boss) <= attackRange && bot->IsWithinLOSInMap(fight.boss))
            { goal = here; return true; }
            if (blueHumanStandby)
            {
                if (shotsHere && NP::Risk(fight.scene, here, -1) <= 0.03f && reachOk &&
                    NP::Length(here - fight.scene.boss) <= std::max(attackRange, 10.0f) &&
                    bot->IsWithinLOSInMap(fight.boss) && NP::Length(here - center) <= 9.0f)
                { goal = here; return true; }
                float best = 1e9f; bool found = false;
                for (float delta : {0.0f, 3.0f, -3.0f, 6.0f, -6.0f})
                {
                    float d = offset + delta;
                    if (d < 1.0f || d > length - 1.0f) continue;
                    NP::Point beamPoint = NetherspitePoint(portal) + axis * (length - d);
                    for (float lat : {3.5f, -3.5f, 5.0f, -5.0f, 7.0f, -7.0f, 9.0f, -9.0f})
                    {
                        NP::Point p = beamPoint + side * lat;
                        if (!NP::InRoom(p) || NP::Risk(fight.scene, p, -1) > 0.03f || !HealingReach(ai, p) ||
                            !fight.boss->IsWithinLOS(p.x, p.y, bot->GetPositionZ())) continue;
                        float outOfRangePenalty = NP::Length(p - fight.scene.boss) > attackRange ? 15.0f : 0.0f;
                        if (hunter && !HunterShotPosition(ai, fight, p, shotNear, shotFar, 1.0f))
                            outOfRangePenalty += 25.0f;
                        float score = NP::Length(p - here) + std::abs(delta) * 0.5f + std::abs(lat) + outOfRangePenalty;
                        if (score < best) { best = score; goal = p; found = true; }
                    }
                }
                if (!found) return false;
                return NP::InRoom(goal) && NP::Risk(fight.scene, goal, allowed) <= 0.03f;
            }
            if (allowed < 0)
            {
                float width = (length - offset) * std::tan(2.5f * NP::PI / 180) + 2.8f;
                float melee = std::max(5.0f, fight.boss->GetCombatReach() + bot->GetCombatReach() - 0.5f);
                if (width >= melee - 0.3f) return false;
                // Strafe on a melee-radius arc instead of walking backward
                // and dragging the boss, which would rotate every beam.
                center = fight.scene.boss - axis * std::sqrt(melee * melee - width * width);
                NP::Point a = center + side * width, b = center - side * width;
                goal = NP::Risk(fight.scene, a, -1) <= NP::Risk(fight.scene, b, -1) ? a : b;
            }
            else
            {
                // Slide along the same beam around a void zone. Moving
                // laterally would silently drop green/blue interception.
                float best = 1e9f; bool found = false;
                for (NP::Point ray : {axis, liveAxis})
                for (float delta : {0.0f, 3.0f, 6.0f, 9.0f, -3.0f, -6.0f, -9.0f})
                {
                    float d = offset + delta;
                    if (d < 1 || d > length - 1) continue;
                    NP::Point p = NetherspitePoint(portal) + ray * (length - d);
                    if (!NP::InRoom(p) || NP::Risk(fight.scene, p, colour) > 0.03f ||
                        (colour != NP::GREEN && !HealingReach(ai, p))) continue;
                    // A fresh soaker dodges a void longitudinally first. Avoid
                    // changing the interception angle just to reach an ideal slot.
                    float score = NP::Length(p - here) + std::abs(delta) * (holding ? 0.2f : 2) +
                        (NP::InterceptsBeam(fight.scene.beams[colour], p) ? 0 : 100);
                    if (score < best) { best = score; goal = p; found = true; }
                }
                if (!found) return false;
            }
            return NP::InRoom(goal) && NP::Risk(fight.scene, goal, allowed) <= 0.03f;
        }
        bool ranged = ai->IsRanged(bot) || PlayerbotAI::IsHeal(bot);
        float range = ranged ? 24.0f : std::max(2.0f, fight.boss->GetCombatReach() + bot->GetCombatReach() - 1);
        // Twenty yards keeps every spoke of the normal ring within heal reach.
        // Hunters try their own boss-relative ring before using that fallback.
        float const hunterRadius = hunter ? std::clamp(30.0f, shotNear + 1.0f, shotFar - 1.0f) : 0.0f;
        if (fight.banish && hunter && BanishSlot(ai, fight, hunterRadius, goal) &&
            HunterShotPosition(ai, fight, goal, shotNear, shotFar)) return true;
        if (fight.banish && BanishSlot(ai, fight, ranged ? 20.0f : range, goal)) return true;
        float distance = NP::Length(here - fight.scene.boss);
        bool safe = NP::Risk(fight.scene, here, -1) <= 0.03f;
        if (safe && (hunter ? shotsHere : (distance < range + (ranged ? 6 : 0.5f) &&
            distance > (ranged ? 8 : 0.5f))) &&
            bot->IsWithinLOSInMap(fight.boss) && HealingReach(ai, here))
        {
            goal = here; return true;
        }
        float best = 1e9f; bool found = false;
        float preferred = fight.boss->GetOrientation() + NP::PI;
        auto members = Members(ai);
        // Every non-soaker avoids all beams, including buffs that have not
        // expired yet. The same rule applies to retired/exhausted players.
        std::vector<float> radii;
        if (hunter) radii = {hunterRadius, shotNear + 1.0f, shotFar - 1.0f};
        radii.insert(radii.end(), {range, ranged ? range + 3 : range - 0.5f, ranged ? range - 4 : range - 1});
        for (float radius : radii)
            for (int i = 0; i < 32; ++i)
            {
                float angle = preferred + i * NP::PI / 16;
                NP::Point p = fight.scene.boss + NP::Point{std::cos(angle), std::sin(angle)} * radius;
                if (!NP::InRoom(p) || NP::Risk(fight.scene, p, -1) > 0.03f || !HealingReach(ai, p) ||
                    !fight.boss->IsWithinLOS(p.x, p.y, bot->GetPositionZ())) continue;
                float score = NP::Length(p - here) + (hunter ? std::abs(radius - hunterRadius) :
                    (radius - range) * 2);
                if (hunter && !HunterShotPosition(ai, fight, p, shotNear, shotFar, 0.5f))
                    score += 1000.0f;
                for (Player* other : members)
                    if (other != bot && NP::Length(p - NetherspitePoint(other)) < 3) score += 8;
                if (score < best) { goal = p; best = score; found = true; }
            }
        return found;
    }
    bool Floor(Player* bot, NP::Point p, float& z)
    {
        if (!NP::InRoom(p)) return false;
        z = bot->GetMap()->GetHeight(p.x, p.y, bot->GetPositionZ() + 4);
        return std::isfinite(z) && z > INVALID_HEIGHT && std::abs(z - 279.0f) < 8 &&
            // The observatory can be classified as outdoors by the WMO.
            // Enforce indoor containment when the fixed room anchor is indoors.
            (bot->GetTerrain()->IsOutdoors(-11139.78f, -1681.278f, 278.3217f) ||
                !bot->GetTerrain()->IsOutdoors(p.x, p.y, z));
    }
    char const* PositionBlockReason(PlayerbotAI* ai, NetherspiteEncounter const& fight, Unit* healTarget = nullptr)
    {
        Player* bot = ai->GetBot();
        if (!bot->IsAlive()) return "dead";
        if (Controlled(bot)) return "crowd_controlled";
        int colour = Colour(fight, bot);
        bool redOut = RedOut(fight, bot);
        int allowed = redOut ? -1 : colour;
        NP::Point here = NetherspitePoint(bot);
        for (auto const& v : fight.scene.voids)
            if (v.radius - NP::Length(here - v.center) > 0.03f) return "inside_void";
        if (NP::Risk(fight.scene, here, allowed) > 0.03f) return "beam_or_breath_risk";
        // Blue coverage guides positioning, but cannot veto a heal on a
        // different reachable recipient. Keep all physical safety gates.
        if (healTarget)
        {
            if (!healTarget->IsAlive() || healTarget->GetMap() != bot->GetMap() ||
                bot->GetDistance(healTarget) > ai->GetRange("heal") ||
                !bot->IsWithinLOSInMap(healTarget)) return "heal_target_unreachable";
        }
        else if (colour != NP::GREEN && !HealingReach(ai, here)) return "blue_healing_reach";
        if (!bot->IsWithinLOSInMap(fight.boss)) return "boss_los_missing";
        if (colour == NP::RED && fight.state.recentering &&
            fight.state.owners[NP::RED] == bot->GetObjectGuid())
            return NP::Length(here - fight.state.recenterGoal) <= 1.5f ? nullptr : "recenter_unfinished";
        if (colour >= 0 && !redOut &&
            (Interceptor(fight, colour, Members(ai)) != bot || Remaining(bot, colour) <= DURATION[colour] - 1800)) return "beam_unacquired";
        // Cast readiness is physical: a preferred 24-yard slot or failed route
        // is not permission to starve a safe stationary ranged player forever.
        float shotNear = 0.0f, shotFar = 0.0f;
        if (HunterShotBand(ai, fight, shotNear, shotFar))
        {
            // Do not label a legal hunter firing point as out of range only
            // because it lies beyond the generic caster distance.
            float const dz = bot->GetPositionZ() - fight.boss->GetPositionZ();
            return NP::HunterShotDistance(NP::Length(here - fight.scene.boss), dz, 0.0f, shotFar, 0.0f) ?
                nullptr : "outside_combat_range";
        }
        float range = ai->IsRanged(bot) || PlayerbotAI::IsHeal(bot) ? 35.0f :
            fight.boss->GetCombatReach() + bot->GetCombatReach() - 0.5f;
        return NP::Length(here - fight.scene.boss) <= range ? nullptr : "outside_combat_range";
    }
    bool PositionReady(PlayerbotAI* ai, NetherspiteEncounter const& fight)
    {
        return PositionBlockReason(ai, fight) == nullptr;
    }
    Spell* BreathCast(Unit* boss)
    {
        Spell* cast = boss->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        return cast && cast->m_spellInfo->Id == NETHERBREATH ? cast : nullptr;
    }
    std::string JsonName(std::string const& name)
    {
        std::string result;
        for (unsigned char ch : name)
        {
            if (ch == '"' || ch == '\\') result += '\\';
            if (ch >= 32 && ch != ';') result += char(ch);
        }
        return result;
    }
    void RecordFrame(PlayerbotAI* ai, NetherspiteEncounter& fight, uint32 now)
    {
        // Choose a traced observer independently of the bot which refreshed
        // the raid-wide scene. Exactly one frame is emitted per shared scan.
        Group* group = ai->GetBot()->GetGroup();
        PlayerbotAI* observer = nullptr;
        if (!group) return;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            if (Player* p = ref->getSource())
                if (p->GetPlayerbotAI() && p->GetMap() == ai->GetBot()->GetMap() && GroupBotTrace::IsEnabledFor(p->GetPlayerbotAI()))
                { observer = p->GetPlayerbotAI(); break; }
        if (!observer) return;
        ++fight.state.frame;
        std::ostringstream out;
        out << std::fixed << std::setprecision(3);
        out << "event=frame;schema=1;session=" << fight.state.sessionStarted << ";generation=" << fight.state.generation
            << ";frame=" << fight.state.frame << ";elapsed_ms=" << WorldTimer::getMSTimeDiff(fight.state.sessionStarted, now)
            << ";payload={\"phase\":\"" << (fight.banish ? "banish" : "portal") << "\",\"boss\":["
            << fight.boss->GetPositionX() << ',' << fight.boss->GetPositionY() << ',' << fight.boss->GetPositionZ()
            << ',' << fight.boss->GetOrientation() << ',' << fight.boss->GetHealthPercent()
            << ',' << (fight.boss->GetVictim() ? fight.boss->GetVictim()->GetObjectGuid().GetRawValue() : 0) << "],\"beams\":[";
        auto members = Members(ai);
        for (int c = 0; c < 3; ++c)
        {
            if (c) out << ',';
            Unit* portal = fight.portals[c];
            Player* actual = portal ? Interceptor(fight, c, members) : nullptr;
            out << "{\"colour\":" << c << ",\"owner\":" << fight.state.owners[c].GetRawValue()
                << ",\"incoming\":" << fight.state.incoming[c].GetRawValue()
                << ",\"actual\":" << (actual ? actual->GetObjectGuid().GetRawValue() : 0)
                << ",\"fresh\":" << (actual && Remaining(actual, c) > DURATION[c] - 1800) << ",\"portal\":";
            if (portal) out << '[' << portal->GetPositionX() << ',' << portal->GetPositionY() << ',' << portal->GetPositionZ() << ',' << portal->GetOrientation() << ']';
            else out << "null";
            out << '}';
        }
        out << "],\"voids\":[";
        for (size_t i = 0; i < fight.scene.voids.size(); ++i)
        {
            auto const& v = fight.scene.voids[i];
            if (i) out << ',';
            out << '[' << v.center.x << ',' << v.center.y << ',' << v.radius << ']';
        }
        out << "],\"players\":[";
        bool first = true;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* p = ref->getSource();
            if (!p || !p->IsInWorld() || p->GetMap() != ai->GetBot()->GetMap() || p->GetDistance(ai->GetBot()) > 160) continue;
            if (!first) out << ',';
            first = false;
            uint32 spell = 0;
            for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
                if (Spell* cast = p->GetCurrentSpell(type)) spell = cast->m_spellInfo->Id;
            PlayerbotAI* memberAi = p->GetPlayerbotAI();
            int colour = Colour(fight, p);
            bool stepOut = colour == NP::RED && RedOut(fight, p);
            int allowed = stepOut ? -1 : colour;
            char const* positionReason = memberAi ? PositionBlockReason(memberAi, fight) : "human_player";
            float nearestVoid = -1;
            for (auto const& v : fight.scene.voids)
            {
                float distance = NP::Length(NetherspitePoint(p) - v.center);
                if (nearestVoid < 0 || distance < nearestVoid) nearestVoid = distance;
            }
            out << "{\"id\":" << p->GetObjectGuid().GetRawValue() << ",\"name\":\"" << JsonName(p->GetName())
                << "\",\"pos\":[" << p->GetPositionX() << ',' << p->GetPositionY() << ',' << p->GetPositionZ() << ',' << p->GetOrientation()
                << "],\"hp\":" << p->GetHealthPercent() << ",\"max_hp\":" << p->GetMaxHealth()
                << ",\"class\":" << uint32(p->getClass()) << ",\"tank\":" << PlayerbotAI::IsTank(p)
                << ",\"offtank\":" << (memberAi && IsOfftank(memberAi)) << ",\"healer\":" << PlayerbotAI::IsHeal(p)
                << ",\"mana\":" << p->GetPower(POWER_MANA) << ",\"max_mana\":" << p->GetMaxPower(POWER_MANA)
                << ",\"alive\":" << p->IsAlive() << ",\"moving\":" << p->IsMoving()
                << ",\"spell\":" << spell << ",\"colour\":" << colour << ",\"red_out\":" << stepOut
                << ",\"risk\":" << NP::Risk(fight.scene, NetherspitePoint(p), allowed) << ",\"nearest_void\":" << nearestVoid
                << ",\"position_ready\":" << (positionReason == nullptr)
                << ",\"position_reason\":\"" << (positionReason ? positionReason : "ready") << "\",\"auras\":[";
            for (int c = 0; c < 3; ++c)
            {
                if (c) out << ',';
                SpellAuraHolder* exhausted = p->GetSpellAuraHolder(EXHAUSTION[c]);
                out << '[' << Stacks(p, c) << ',' << Remaining(p, c) << ',' << (exhausted ? exhausted->GetAuraDuration() : 0) << ']';
            }
            out << "],\"path\":[";
            NetherspiteMovePlan plan;
            if (memberAi) plan = memberAi->GetAiObjectContext()->GetValue<NetherspiteMovePlan>("netherspite movement")->Get();
            if (plan.valid && WorldTimer::getMSTimeDiff(plan.launched, now) < 1800)
                for (size_t i = 0; i < plan.path.size(); ++i)
                {
                    if (i) out << ',';
                    out << '[' << plan.path[i].x << ',' << plan.path[i].y << ']';
                }
            Unit* target = memberAi ? memberAi->GetAiObjectContext()->GetValue<Unit*>("current target")->Get() : nullptr;
            out << "],\"move_reason\":\"" << JsonName(plan.reason) << "\",\"target\":" << (target ? target->GetObjectGuid().GetRawValue() : 0) << '}';
        }
        Spell* breath = BreathCast(fight.boss);
        Unit* breathTarget = breath ? breath->m_targets.getUnitTarget() : nullptr;
        out << "],\"breath_target\":" << (breathTarget ? breathTarget->GetObjectGuid().GetRawValue() : 0) << '}';
        GroupBotTrace::LogEncounter(observer, out.str());
    }
}

bool Karazhan::NetherspiteGroupNeedsStrategy(PlayerbotAI* ai)
{
    for (Player* member : Members(ai))
        if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
            if (!memberAi->HasStrategy("netherspite", BotState::BOT_STATE_COMBAT) ||
                !memberAi->HasStrategy("netherspite", BotState::BOT_STATE_REACTION) ||
                !memberAi->HasStrategy("netherspite", BotState::BOT_STATE_NON_COMBAT)) return true;
    return false;
}
bool Karazhan::NetherspiteEnableGroup(PlayerbotAI* ai)
{
    if (!GetNetherspiteEncounter(ai).active) return false;
    // Called only from action execution, never inside multiplier/trigger
    // evaluation where rebuilding an engine could invalidate its iteration.
    for (Player* member : Members(ai))
        if (PlayerbotAI* memberAi = member->GetPlayerbotAI())
        {
            if (!memberAi->HasStrategy("netherspite", BotState::BOT_STATE_COMBAT) ||
                !memberAi->HasStrategy("netherspite", BotState::BOT_STATE_REACTION) ||
                !memberAi->HasStrategy("netherspite", BotState::BOT_STATE_NON_COMBAT))
            {
                memberAi->ChangeStrategy("+netherspite", BotState::BOT_STATE_ALL);
                GroupBotTrace::LogCcGate(memberAi, "netherspite_bootstrap", "reason=group_encounter_strategy_enabled");
                // 2026-11-28: a pre-pull `stay` vetoes generic reach melee / reach spell
                // (only when added: this runs every coordinate tick). Restored on disable.
                BossCombatStay::Suspend(memberAi, "netherspite");
            }
        }
    return true;
}
NetherspiteEncounter Karazhan::GetNetherspiteEncounter(PlayerbotAI* ai)
{
    NetherspiteEncounter fight;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || !bot->IsAlive() || bot->GetMapId() != 532 || !bot->GetGroup()) return fight;
    auto value = ai->GetAiObjectContext()->GetValue<NetherspiteState>("netherspite state");
    fight.state = value->Get();
    uint32 now = WorldTimer::getMSTime();
    // Only a bot inside the room may rescan and share. Members() is relative to
    // the scanner, so one outside (feared, kiting, stairs) sees a partial raid
    // and would share partial assignments (Maulgar, 15 Oct 2026).
    bool refresh = (!fight.state.scanned || WorldTimer::getMSTimeDiff(fight.state.scanned, now) >= 250) &&
        NP::InRoom(NetherspitePoint(bot));
    std::list<Unit*> units;
    MaNGOS::AnyUnitInObjectRangeCheck check(bot, 160.0f);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(units, check);
    // GUID cache resolves encounter ownership; live coordinates are read on
    // every call. Void zones are refreshed with the shared assignment tick.
    if (refresh)
    {
        Cell::VisitAllObjects(bot, searcher, 160.0f);
        ObjectGuid boss; std::array<ObjectGuid, 3> portals{};
        for (Unit* u : units)
        {
            if (!u || !u->IsAlive() || !u->IsInWorld() || std::abs(u->GetPositionZ() - bot->GetPositionZ()) > 10) continue;
            if (u->GetEntry() == 15689 && IsGroupEngagedAoeTarget(ai, u)) boss = u->GetObjectGuid();
            for (int c = 0; c < 3; ++c) if (u->GetEntry() == PORTAL[c]) portals[c] = u->GetObjectGuid();
        }
        if (!boss)
        {
            // Cache negative discovery too: generic actions check these gates
            // repeatedly while fighting other Karazhan bosses.
            NetherspiteState absent; absent.scanned = now;
            value->Set(absent);
            ai->GetAiObjectContext()->GetValue<NetherspiteMovePlan>("netherspite movement")->Reset();
            return NetherspiteEncounter();
        }
        Unit* unit = ai->GetUnit(boss);
        bool banish = unit && unit->HasAura(38542);
        bool anyPortal = portals[0] || portals[1] || portals[2];
        bool replaced = false;
        for (int c = 0; c < 3; ++c)
            if (portals[c] && fight.state.portals[c] && portals[c] != fight.state.portals[c]) replaced = true;
        if (boss != fight.state.boss || (!banish && anyPortal && (fight.state.awaitingPortals || replaced)))
        {
            uint32 reported = fight.state.reported;
            uint32 session = fight.state.sessionStarted, generation = fight.state.generation, frame = fight.state.frame;
            bool samePull = boss == fight.state.boss && session;
            fight.state = NetherspiteState(); fight.state.reported = reported;
            fight.state.phaseStarted = now;
            fight.state.sessionStarted = samePull ? session : now;
            fight.state.generation = samePull ? generation + 1 : 1;
            fight.state.frame = samePull ? frame : 0;
        }
        fight.state.boss = boss; fight.state.portals = portals;
        if (banish) fight.state.awaitingPortals = true;
        fight.state.banish = banish; fight.state.scanned = now;
    }
    fight.boss = ai->GetUnit(fight.state.boss);
    if (!fight.boss || !fight.boss->IsAlive() || !fight.boss->IsInWorld() || !IsGroupEngagedAoeTarget(ai, fight.boss)) return fight;
    fight.active = true; fight.banish = fight.boss->HasAura(38542);
    fight.scene.boss = NetherspitePoint(fight.boss);
    // The boss snaps to a new target for every Dummy Nuke, so its facing between
    // casts predicts nothing, and dodging it kept the whole raid running and not
    // casting. Only a live breath is a hazard: it follows its target and the
    // cone lands around that target, so its target stays put and the rest clear.
    if (fight.banish)
        if (Spell* breath = BreathCast(fight.boss))
        {
            Unit* target = breath->m_targets.getUnitTarget();
            if (target != bot)
            {
                fight.scene.banish = true;
                fight.scene.facing = target && target != fight.boss ?
                    std::atan2(target->GetPositionY() - fight.boss->GetPositionY(), target->GetPositionX() - fight.boss->GetPositionX()) :
                    fight.boss->GetOrientation();
            }
        }
    for (int c = 0; c < 3; ++c)
        if (!fight.banish)
            if (Unit* portal = ai->GetUnit(fight.state.portals[c]))
                if (portal->IsInWorld() && portal->IsAlive())
                {
                    fight.portals[c] = portal;
                    fight.scene.beams[c] = {NetherspitePoint(portal), fight.scene.boss, portal->GetOrientation(), true};
                }
    // Void zones are stationary; keep this grid snapshot for at most 250 ms.
    if (refresh)
    {
        fight.state.voids.clear();
        for (Unit* u : units)
            if (u && u->GetEntry() == 16697 && u->IsInWorld() && u->IsAlive() &&
                std::abs(u->GetPositionZ() - bot->GetPositionZ()) < 8)
                fight.state.voids.push_back({NetherspitePoint(u), 4.0f});
    }
    fight.scene.voids = fight.state.voids;
    auto members = Members(ai);
    // Red's soaker leaves the beam every five seconds to dance, so a player
    // downstream of it is never protected: red stays a full-length hazard.
    for (int c : {NP::GREEN, NP::BLUE})
        if (Player* actual = Interceptor(fight, c, members))
            if (Remaining(actual, c) > DURATION[c] - 1800)
                fight.scene.beams[c].interceptedAt = NP::Length(NetherspitePoint(actual) - fight.scene.beams[c].portal);
    if (refresh)
    {
        if (!fight.banish) Assign(ai, fight, members, now);
        RecordFrame(ai, fight, now);
        Share(ai, fight.state);
    }
    // After Assign: the shared planner must see every beam as solid for the
    // other colours. This scene belongs to this bot alone.
    bool redBot = fight.portals[NP::RED] && !fight.state.recentering &&
        (fight.state.owners[NP::RED] == bot->GetObjectGuid() || fight.state.incoming[NP::RED] == bot->GetObjectGuid());
    if (redBot && !RedOut(fight, bot) && (!Stacks(bot, NP::RED) || Remaining(bot, NP::RED) < 12000) && RedUncovered(fight, members))
        OpenRedPickup(fight.scene);
    return fight;
}

bool Karazhan::NetherspiteAllowsMovement(PlayerbotAI* ai, std::string const& name)
{
    return !GetNetherspiteEncounter(ai).active || name == "netherspite move";
}
Unit* Karazhan::GetNetherspiteTarget(PlayerbotAI* ai)
{
    auto fight = GetNetherspiteEncounter(ai);
    return fight.active && !PlayerbotAI::IsHeal(ai->GetBot()) ? fight.boss : nullptr;
}
int Karazhan::NetherspiteHealingPriority(NetherspiteEncounter const& fight, Unit const* target)
{
    if (!fight.active || !target || !target->IsAlive()) return 0;
    // Support an unbuffed boss victim before the generic 30% emergency.
    // Preserve normal blue triage while a red-buffed tank can refresh itself;
    // a genuinely critical boss victim still takes precedence either way.
    if (fight.boss && target == fight.boss->GetVictim() &&
        (target->GetHealthPercent() < 30 ||
            (target->GetHealthPercent() < 50 && !target->HasAura(BUFF[NP::RED])))) return 3;
    if (target->GetHealthPercent() < 30) return 2;
    return target->HasAura(BUFF[NP::BLUE]) && target->GetHealthPercent() < 85 ? 1 : 0;
}
bool Karazhan::NetherspiteNeedsPosition(PlayerbotAI* ai)
{
    auto fight = GetNetherspiteEncounter(ai);
    if (!fight.active) return false;
    float shotNear = 0.0f, shotFar = 0.0f;
    bool const hunterNeedsRange = HunterShotBand(ai, fight, shotNear, shotFar) &&
        !HunterShotPosition(ai, fight, NetherspitePoint(ai->GetBot()), shotNear, shotFar);
    if (!hunterNeedsRange && !ai->GetBot()->IsMoving() && PositionReady(ai, fight))
    {
        // A safe spot is not enough in banish: bots standing together share
        // every breath, so walk to the slot even when nothing threatens yet.
        NP::Point slot; int unused = -1;
        if (!fight.banish || !Destination(ai, fight, slot, unused) ||
            NP::Length(slot - NetherspitePoint(ai->GetBot())) <= BANISH_SLOT_TOLERANCE) return false;
    }
    if (!ai->GetBot()->IsMoving() && PlayerbotAI::IsHeal(ai->GetBot()))
    {
        // Finish reachable healing before relocating solely for blue coverage.
        // This also keeps the movement reaction from starving an emergency
        // heal before it starts. Voids, breath and beam pickup still win.
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* cast = ai->GetBot()->GetCurrentSpell(type))
                if (PlayerbotAI::IsHealSpell(cast->m_spellInfo))
                    if (Unit* target = cast->m_targets.getUnitTarget())
                        if (!PositionBlockReason(ai, fight, target)) return false;
        Unit* target = ai->GetAiObjectContext()->GetValue<Unit*>("party member to heal")->Get();
        if (NetherspiteHealingPriority(fight, target) >= 2 &&
            !PositionBlockReason(ai, fight, target)) return false;
    }
    NP::Point goal; int allowed = -1;
    int colour = Colour(fight, ai->GetBot());
    if (!hunterNeedsRange && colour >= 0 && fight.state.relocate[colour] && fight.state.owners[colour] == ai->GetBot()->GetObjectGuid() &&
        !(colour == NP::RED && fight.state.recentering) &&
        Interceptor(fight, colour, Members(ai)) == ai->GetBot() &&
        Remaining(ai->GetBot(), colour) > DURATION[colour] - 1800 &&
        NP::Risk(fight.scene, NetherspitePoint(ai->GetBot()), colour) <= 0.03f) return false;
    if (!Destination(ai, fight, goal, allowed))
        return NP::Risk(fight.scene, NetherspitePoint(ai->GetBot()), colour) > 0.03f;
    auto plan = ai->GetAiObjectContext()->GetValue<NetherspiteMovePlan>("netherspite movement")->Get();
    if (plan.valid && ai->GetBot()->IsMoving() && plan.colour == allowed &&
        WorldTimer::getMSTimeDiff(plan.launched, WorldTimer::getMSTime()) < 1800 &&
        NP::Length(plan.goal - goal) < 4.0f && plan.path.size() >= 2)
    {
        // Project the bot onto its already-validated navigation path. Check
        // every remaining segment against current beams, facing and voids.
        NP::Point here = NetherspitePoint(ai->GetBot());
        size_t next = 1; float nearest = 1e9f;
        for (size_t i = 1; i < plan.path.size(); ++i)
        {
            NP::Point delta = plan.path[i] - plan.path[i - 1];
            float t = std::clamp(NP::Dot(here - plan.path[i - 1], delta) / std::max(0.01f, NP::Dot(delta, delta)), 0.0f, 1.0f);
            float distance = NP::Length(here - (plan.path[i - 1] + delta * t));
            if (distance < nearest) { nearest = distance; next = i; }
        }
        bool safe = nearest < 1.5f;
        bool preserve = colour >= 0 && allowed == colour && !(colour == NP::RED && fight.state.recentering) &&
            Intercepts(fight.portals[colour], fight.boss, ai->GetBot()) &&
            Remaining(ai->GetBot(), colour) > DURATION[colour] - 1800;
        for (size_t i = next; safe && i < plan.path.size(); ++i)
        {
            safe = NP::SegmentSafe(fight.scene, here, plan.path[i], allowed, i == next);
            if (preserve)
            {
                int samples = std::max(1, int(std::ceil(NP::Length(plan.path[i] - here) * 2)));
                for (int j = 1; safe && j <= samples; ++j)
                    safe = NP::InterceptsBeam(fight.scene.beams[colour], here + (plan.path[i] - here) * (float(j) / samples));
            }
            here = plan.path[i];
        }
        if (safe) return false;
    }
    // The native five-degree cone can be narrower than either the ordinary
    // stopping tolerance or a rounded navigation endpoint near a portal.
    bool missed = colour >= 0 && allowed == colour && !(colour == NP::RED && fight.state.recentering) &&
        !Intercepts(fight.portals[colour], fight.boss, ai->GetBot());
    bool acquiring = colour >= 0 && allowed == colour && !(colour == NP::RED && fight.state.recentering) &&
        Interceptor(fight, colour, Members(ai)) != ai->GetBot();
    return missed || NP::Risk(fight.scene, NetherspitePoint(ai->GetBot()), allowed) > 0.03f ||
        NP::Length(goal - NetherspitePoint(ai->GetBot())) > (acquiring ? 0.025f : 1.5f);
}
bool Karazhan::NetherspiteCanCastFromHere(PlayerbotAI* ai)
{
    auto fight = GetNetherspiteEncounter(ai);
    if (!fight.active) return true;
    bool stationary = !ai->GetBot()->IsMoving();
    char const* positionReason = PositionBlockReason(ai, fight);
    bool ready = !positionReason;
    std::ostringstream gate;
    gate << "reason=" << (!stationary ? "moving" : positionReason ? positionReason : "physical_position_ready")
        << ";stationary=" << stationary << ";position_ready=" << ready
        << ";colour=" << Colour(fight, ai->GetBot());
    GroupBotTrace::LogCcGate(ai, "netherspite_cast_position", gate.str());
    return stationary && ready;
}
namespace
{
    bool RedControlsBoss(PlayerbotAI* ai, NetherspiteEncounter const& fight)
    {
        if (fight.banish) return true;
        Unit* victim = fight.boss->GetVictim();
        if (!victim) return false;
        for (Player* p : Members(ai))
            if (p == victim)
                return p->HasAura(BUFF[NP::RED]) ||
                    ((PlayerbotAI::IsTank(p) || (p->GetPlayerbotAI() && IsOfftank(p->GetPlayerbotAI()))) &&
                    WorldTimer::getMSTimeDiff(fight.state.phaseStarted, WorldTimer::getMSTime()) >= 3000);
        return false;
    }
}
bool Karazhan::NetherspiteAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    auto fight = GetNetherspiteEncounter(ai);
    if (!fight.active) return true;
    if (!target || target != fight.boss || PlayerbotAI::IsHeal(ai->GetBot())) return false;
    // No DPS burst into a fresh threat reset until a red tank actually owns
    // the boss. Banish has no melee and deliberately resets the threat table.
    if (!fight.banish && !PlayerbotAI::IsTank(ai->GetBot()))
    {
        if (!RedControlsBoss(ai, fight)) return false;
    }
    // Starting an attack does not own movement; the existing final movement
    // gates still prohibit chase. Instants/melee can work while repositioning.
    return true;
}
bool Karazhan::NetherspiteAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    auto fight = GetNetherspiteEncounter(ai);
    if (!fight.active || !spell) return true;
    if (ai->GetBot()->HasAura(BUFF[NP::BLUE]) && sSpellMgr.GetFirstSpellInChain(spell->Id) == 1454) return false;
    for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
    {
        if (spell->Effect[i] == SPELL_EFFECT_TELEPORT_UNITS || spell->Effect[i] == SPELL_EFFECT_CHARGE ||
            spell->Effect[i] == SPELL_EFFECT_LEAP || spell->Effect[i] == SPELL_EFFECT_ATTACK_ME ||
            spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT) return false;
        // Earth Shock remains ordinary damage here; the Aran-only reservation
        // must not leak into Netherspite's shaman rotation.
        if (target == fight.boss && spell->Effect[i] == SPELL_EFFECT_INTERRUPT_CAST &&
            spell->SpellFamilyName != SPELLFAMILY_SHAMAN) return false;
    }
    bool hardCast = GetSpellCastTime(spell, ai->GetBot()) > 0 || IsChanneledSpell(spell);
    Unit* healTarget = target && PlayerbotAI::IsHealSpell(spell) && IsPositiveSpell(spell, ai->GetBot(), target) ? target : nullptr;
    char const* positionReason = PositionBlockReason(ai, fight, healTarget);
    bool positionReady = !ai->GetBot()->IsMoving() && !positionReason;
    if (hardCast && !positionReady)
    {
        char const* reason = ai->GetBot()->IsMoving() ? "moving" : positionReason;
        GroupBotTrace::LogCcGate(ai, "netherspite_spell_gate", std::string("reason=") + (reason ? reason : "cast_position_blocked") + ";spell=" + std::to_string(spell->Id));
        return false;
    }
    if (IsPositiveSpell(spell, ai->GetBot(), target)) return true;
    // Instant attacks can continue while following an owned, validated route.
    if (target != fight.boss || PlayerbotAI::IsHeal(ai->GetBot())) return false;
    if (fight.banish) return true;
    if (PlayerbotAI::IsTank(ai->GetBot())) return true;
    bool ready = RedControlsBoss(ai, fight);
    GroupBotTrace::LogCcGate(ai, "netherspite_spell_gate", std::string("reason=") + (ready ? "damage_ready" : "red_control_missing") +
        ";spell=" + std::to_string(spell->Id) + ";position_ready=" + std::to_string(positionReady));
    return ready;
}
bool Karazhan::NetherspiteMove(PlayerbotAI* ai)
{
    auto fight = GetNetherspiteEncounter(ai);
    if (!fight.active || !ai->CanMove() || !NetherspiteNeedsPosition(ai)) return false;
    Player* bot = ai->GetBot();
    NP::Point goal; int allowed = -1;
    bool destination = Destination(ai, fight, goal, allowed);
    int assignedColour = Colour(fight, bot);
    float shotNear = 0.0f, shotFar = 0.0f;
    bool const hunterRangeRecovery = destination && HunterShotBand(ai, fight, shotNear, shotFar) &&
        !HunterShotPosition(ai, fight, NetherspitePoint(bot), shotNear, shotFar) &&
        HunterShotPosition(ai, fight, goal, shotNear, shotFar);
    std::string moveReason = fight.scene.banish ? "breath_escape" : fight.banish ? "banish_slot" :
        assignedColour == NP::RED && fight.state.recentering ? "recenter" :
        assignedColour == NP::RED && RedOut(fight, bot) ? "red_five_second_break_or_cap" :
        NP::Risk(fight.scene, NetherspitePoint(bot), assignedColour) > 0.03f ? "hazard_escape" :
        hunterRangeRecovery ? "hunter_firing_range" :
        assignedColour >= 0 ? "acquire_or_return_beam" : "combat_position";
    bool preserveBeam = assignedColour >= 0 && allowed == assignedColour && !(assignedColour == NP::RED && fight.state.recentering) &&
        Intercepts(fight.portals[assignedColour], fight.boss, bot) && Remaining(bot, assignedColour) > DURATION[assignedColour] - 1800;
    auto planValue = ai->GetAiObjectContext()->GetValue<NetherspiteMovePlan>("netherspite movement");
    planValue->Reset();
    auto tryPath = [&](NP::Point endpoint, bool keepBeam = true) -> bool
    {
        float z;
        if (!Floor(bot, endpoint, z)) return false;
        PathFinder finder(bot); finder.setPathLengthLimit(100);
        if (!finder.calculate(endpoint.x, endpoint.y, z) || !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT))) return false;
        auto points = finder.getPath();
        if (points.size() < 2 || NP::Length(NP::Point{points.back().x, points.back().y} - endpoint) > 1) return false;
        NP::Point landed{points.back().x, points.back().y};
        bool finalPickup = destination && assignedColour >= 0 && allowed == assignedColour &&
            !(assignedColour == NP::RED && fight.state.recentering) && NP::Length(endpoint - goal) < 0.1f;
        if (finalPickup && !NP::InterceptsBeam(fight.scene.beams[assignedColour], landed)) return false;
        if (hunterRangeRecovery && NP::Length(endpoint - goal) < 0.1f &&
            !NP::HunterShotDistance(NP::Length(landed - fight.scene.boss),
                points.back().z - fight.boss->GetPositionZ(), shotNear, shotFar, 0.0f)) return false;
        float allowance = NP::Risk(fight.scene, NetherspitePoint(bot), allowed);
        for (size_t i = 1; i < points.size(); ++i)
        {
            auto a = points[i - 1], b = points[i];
            int samples = std::max(1, int(std::ceil((b - a).length() * 2)));
            for (int j = 1; j <= samples; ++j)
            {
                auto p = a + (b - a) * (float(j) / samples);
                float floor;
                if (!Floor(bot, {p.x, p.y}, floor) || std::abs(floor - p.z) > 1.5f) return false;
                float risk = NP::Risk(fight.scene, {p.x, p.y}, allowed);
                if (preserveBeam && keepBeam && !NP::InterceptsBeam(fight.scene.beams[assignedColour], {p.x, p.y})) return false;
                if (risk > allowance + 0.03f) return false;
                allowance = std::min(allowance, risk);
            }
        }
        if (Spell* cast = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            if (GetSpellCastTime(cast->m_spellInfo, bot) > 0) bot->InterruptSpell(CURRENT_GENERIC_SPELL);
        if (bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL)) bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
        // Do not cancel a working attack/cast/spline until its replacement has
        // passed all ground, navigation and hazard checks.
        bot->GetMotionMaster()->Clear(); bot->StopMoving();
        Movement::MoveSplineInit init(*bot); init.MovebyPath(points); init.SetWalk(false);
        bool moved = init.Launch() > 0;
        if (moved)
        {
            NetherspiteMovePlan plan;
            plan.valid = true; plan.launched = WorldTimer::getMSTime();
            plan.colour = allowed; plan.goal = destination ? goal : endpoint;
            plan.reason = moveReason;
            for (auto const& point : points) plan.path.push_back({point.x, point.y});
            planValue->Set(plan);
        }
        std::ostringstream reason;
        reason << "reason=validated_live_beam_route;colour=" << allowed << ";banish=" << fight.banish
            << ";move_reason=" << moveReason
            << ";preserve_beam=" << (preserveBeam && keepBeam) << ";recenter=" << fight.state.recentering
            << ";boss_x=" << fight.scene.boss.x << ";boss_y=" << fight.scene.boss.y
            << ";x=" << endpoint.x << ";y=" << endpoint.y
            << ";land_x=" << landed.x << ";land_y=" << landed.y << ";final_pickup=" << finalPickup
            << ";intercepts=" << (assignedColour >= 0 && NP::InterceptsBeam(fight.scene.beams[assignedColour], landed))
            << ";buff_remaining=" << (assignedColour >= 0 ? Remaining(bot, assignedColour) : 0) << ";result=" << (moved ? "move" : "failed");
        GroupBotTrace::LogCcGate(ai, "netherspite_move", reason.str());
        return moved;
    };
    if (destination)
    {
        auto route = NP::Route(fight.scene, NetherspitePoint(bot), goal, allowed);
        if (route.size() > 1)
        {
            NP::Point delta = route[1] - NetherspitePoint(bot);
            // A short exact spline limits exposure to changing boss position.
            NP::Point step = NetherspitePoint(bot) + NP::Normal(delta) * std::min(8.0f, NP::Length(delta));
            if (tryPath(step)) return true;
        }
    }
    // Try another point on the live beam when navigation rounds the final
    // endpoint outside its narrow cone. These are still fully validated paths.
    if (destination && assignedColour >= 0 && allowed == assignedColour && !preserveBeam &&
        !(assignedColour == NP::RED && fight.state.recentering))
    {
        NP::Point live{std::cos(fight.portals[assignedColour]->GetOrientation()), std::sin(fight.portals[assignedColour]->GetOrientation())};
        for (float shift : {-3.0f, 3.0f, -6.0f, 6.0f})
        {
            NP::Point p = goal + live * shift;
            if (NP::Length(p - NetherspitePoint(bot)) > 8 || !NP::InterceptsBeam(fight.scene.beams[assignedColour], p) ||
                NP::Risk(fight.scene, p, allowed) > 0.03f) continue;
            NP::Point original = goal; goal = p;
            bool moved = tryPath(p); goal = original;
            if (moved) return true;
        }
    }
    // A void can cover the entire legal soak position or a mesh route can
    // fail. Survival comes first; never fall back to an unchecked MoveTo.
    float risk = NP::Risk(fight.scene, NetherspitePoint(bot), allowed);
    int colour = Colour(fight, bot);
    // Prefer escaping along the assigned beam before any lateral survival
    // fallback. A side step is allowed only when neither direction is safe.
    if (colour >= 0 && fight.portals[colour] && risk > 0.03f)
    {
        NP::Point axis = NP::Normal(fight.scene.boss - NetherspitePoint(fight.portals[colour]));
        for (float distance : {5.0f, -5.0f, 8.0f, -8.0f})
        {
            NP::Point p = NetherspitePoint(bot) + axis * distance;
            if (Intercepts(fight.portals[colour], fight.boss, bot) &&
                NP::InterceptsBeam(fight.scene.beams[colour], p) &&
                NP::Risk(fight.scene, p, allowed) < 0.03f && tryPath(p)) return true;
        }
    }
    for (float distance : {3.0f, 5.0f, 8.0f})
        for (int i = 0; i < 16; ++i)
        {
            float angle = i * NP::PI / 8;
            NP::Point p = NetherspitePoint(bot) + NP::Point{std::cos(angle), std::sin(angle)} * distance;
            if (risk > 0.03f && NP::Risk(fight.scene, p, allowed) < 0.03f && tryPath(p, false)) return true;
        }
    // A blocked optional range adjustment is not a failed beam assignment.
    if (hunterRangeRecovery && preserveBeam && risk <= 0.03f)
    {
        GroupBotTrace::LogCcGate(ai, "netherspite_move", "reason=hunter_range_path_failed_keep_beam");
        return false;
    }
    // Tell the shared planner this particular assignment cannot be reached.
    auto state = fight.state;
    if (colour >= 0)
    {
        bool holding = state.owners[colour] == bot->GetObjectGuid() && Interceptor(fight, colour, Members(ai)) == bot &&
            Remaining(bot, colour) > DURATION[colour] - 1800 && NP::Risk(fight.scene, NetherspitePoint(bot), colour) <= 0.03f;
        if (holding) state.relocate[colour] = true; // Keep a working beam until replacement confirms.
        else
        {
            DelayRetry(state, colour, bot->GetObjectGuid(), WorldTimer::getMSTime());
            if (state.owners[colour] == bot->GetObjectGuid()) state.owners[colour] = ObjectGuid();
            if (state.incoming[colour] == bot->GetObjectGuid()) state.incoming[colour] = ObjectGuid();
            // A failed route is temporary and local to this candidate. It
            // must not retire both tanks or freeze the entire colour.
        }
        Share(ai, state);
    }
    std::ostringstream failure;
    failure << "reason=route_retry;colour=" << colour << ";destination=" << destination
        << ";x=" << bot->GetPositionX() << ";y=" << bot->GetPositionY()
        << ";boss_x=" << fight.scene.boss.x << ";boss_y=" << fight.scene.boss.y << ";risk=" << risk;
    GroupBotTrace::LogCcGate(ai, "netherspite_move", failure.str());
    NetherspiteReportBlocked(ai);
    return false;
}
void Karazhan::NetherspiteReportBlocked(PlayerbotAI* ai)
{
    auto fight = GetNetherspiteEncounter(ai);
    if (!fight.active) return;
    uint32 now = WorldTimer::getMSTime();
    auto state = fight.state;
    if (state.reported && WorldTimer::getMSTimeDiff(state.reported, now) < 5000) return;
    state.reported = now; Share(ai, state);
    std::ostringstream message;
    message << "reason=no_safe_path_or_eligible_soaker;red=" << state.owners[0].GetRawValue()
        << ";green=" << state.owners[1].GetRawValue() << ";blue=" << state.owners[2].GetRawValue();
    GroupBotTrace::LogCcGate(ai, "netherspite_assignment", message.str());
}
