#include "playerbot/playerbot.h"
#include "ChessDungeonHelpers.h"
#include "playerbot/strategy/actions/MovementActions.h"
#include "playerbot/GroupBotTrace.h"
#include "AI/ScriptDevAI/include/sc_common.h"
#include "AI/ScriptDevAI/scripts/eastern_kingdoms/karazhan/karazhan.h"
#include "Spells/SpellMgr.h"
#include "Entities/Pet.h"
#include "MotionGenerators/PathFinder.h"

using namespace ai;
using namespace ai::Karazhan;
namespace CP = ai::ChessPolicy;
namespace CR = KarazhanChessRules;

namespace
{
    constexpr uint32 CONTROL = 30019, RECENT = 30529, FACING = 30284, OCCUPIED = 39400;
    bool Future(uint32 until, uint32 now) { return until && int32(until - now) > 0; }
    CP::Point At(Unit* u) { return {u->GetPositionX(), u->GetPositionY()}; }
    instance_karazhan* Instance(PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        if (bot->GetMapId() != 532 || !bot->IsInWorld()) return nullptr;
        return dynamic_cast<instance_karazhan*>(bot->GetInstanceData());
    }
    void ChessTrace(PlayerbotAI* ai, char const* scope, char const* reason, Unit* target, Unit* piece = nullptr, uint32 spell = 0)
    {

        std::ostringstream details;
        if (piece) details << "piece_guid=" << piece->GetObjectGuid().GetRawValue() << ' ';
        if (spell) details << "spell=" << spell;
        Player* bot = ai->GetBot();
        details << " bot_x=" << bot->GetPositionX() << " bot_y=" << bot->GetPositionY() << " bot_z=" << bot->GetPositionZ();
        if (piece) details << " piece_entry=" << piece->GetEntry() << " piece_x=" << piece->GetPositionX() << " piece_y=" << piece->GetPositionY() << " piece_z=" << piece->GetPositionZ();
        if (target) details << " target_guid=" << target->GetObjectGuid().GetRawValue() << " target_x=" << target->GetPositionX() << " target_y=" << target->GetPositionY() << " target_z=" << target->GetPositionZ();
        sLog.outChessLog("category=chess_bot;instance=%u;bot=%s;bot_guid=%llu;scope=%s;reason=%s;%s", bot->GetMap()->GetInstanceId(), bot->GetName(), (unsigned long long)bot->GetObjectGuid().GetRawValue(), scope, reason, details.str().c_str());
        if (GroupBotTrace::IsReasonTrace(ai)) GroupBotTrace::LogReason(ai, scope, reason, target, details.str());
    }
    bool ChessPiece(Unit* u) { return u && u->IsCreature() && CR::PieceKind(u->GetEntry()) != CR::NONE; }
    bool Nearby(Player* player, Player* bot)
    {
        return player && player->IsInWorld() && player->IsAlive() && player->GetMap() == bot->GetMap() &&
            !player->IsBeingTeleported() && std::abs(player->GetPositionZ() - 220.75f) < 10 &&
            CP::Distance(At(player), {-11080.f, -1875.f}) < 110;
    }
    std::vector<Player*> Members(PlayerbotAI* ai)
    {
        std::vector<Player*> result;
        if (Group* group = ai->GetBot()->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Nearby(ref->getSource(), ai->GetBot())) result.push_back(ref->getSource());
        std::sort(result.begin(), result.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return result;
    }
    ChessState Read(PlayerbotAI* ai)
    {
        for (Player* p : Members(ai))
            if (PlayerbotAI* other = p->GetPlayerbotAI())
                if (!other->IsRealPlayer() && ChessOwnsUpdate(other)) return other->GetAiObjectContext()->GetValue<ChessState>("chess state")->Get();
        return ai->GetAiObjectContext()->GetValue<ChessState>("chess state")->Get();
    }
    void Share(PlayerbotAI* ai, ChessState const& state)
    {
        ai->GetAiObjectContext()->GetValue<ChessState>("chess state")->Set(state);
        for (Player* p : Members(ai))
            if (PlayerbotAI* other = p->GetPlayerbotAI())
                if (!other->IsRealPlayer() && ChessOwnsUpdate(other)) other->GetAiObjectContext()->GetValue<ChessState>("chess state")->Set(state);
    }
    Unit* Resolve(Player* bot, CP::Id id) { return id ? bot->GetMap()->GetUnit(ObjectGuid(id)) : nullptr; }
    float Range(uint32 spell, float fallback)
    {
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(spell);
        return info ? GetSpellMaxRange(sSpellRangeStore.LookupEntry(info->rangeIndex)) : fallback;
    }
    float Radius(uint32 spell, int effect, float fallback)
    {
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(spell);
        SpellRadiusEntry const* radius = info ? sSpellRadiusStore.LookupEntry(info->EffectRadiusIndex[effect]) : nullptr;
        return radius ? GetSpellRadius(radius) : fallback;
    }
    bool Ready(Unit* piece, uint32 spell)
    {
        SpellEntry const* info = sSpellTemplate.LookupEntry<SpellEntry>(spell);
        return info && piece->HasSpell(spell) && piece->IsSpellReady(*info);
    }
    void Scan(PlayerbotAI* ai, instance_karazhan* instance, ChessState& state, uint32 now)
    {
        if (state.scanned && uint32(now - state.scanned) < 250) return;
        CP::Id oldFocus = state.board.focus;
        state.board = CP::Board();
        state.board.side = instance->GetPlayerTeam() == HORDE ? 1 : 0;
        state.board.focus = oldFocus;
        Player* bot = ai->GetBot();
        for (uint32 faction : {uint32(FACTION_ID_CHESS_ALLIANCE), uint32(FACTION_ID_CHESS_HORDE)})
        {
            GuidList list; instance->GetChessPiecesByFaction(list, faction);
            for (ObjectGuid guid : list)
            {
                Unit* u = bot->GetMap()->GetUnit(guid);
                if (!u || !u->IsAlive() || !ChessPiece(u)) continue;
                CP::Piece p;
                p.id = guid.GetRawValue(); p.side = CR::Side(u->GetEntry()); p.kind = CR::PieceKind(u->GetEntry());
                p.pos = At(u); p.facing = u->GetOrientation(); p.health = u->GetHealthPercent();
                p.empowered = u->HasAura(39339);
                p.missing = int(u->GetMaxHealth() - u->GetHealth()); p.controller = u->HasCharmer() ? u->GetMasterGuid().GetRawValue() : 0;
                p.moveRange = Range(CR::MoveSpell(p.kind), 8);
                p.attackRange = p.kind == CR::QUEEN ? Range(CR::Primary(p.kind, p.side), 20) :
                    p.kind == CR::BISHOP ? Radius(CR::Secondary(p.kind, p.side), 0, 18) :
                    Radius(CR::Primary(p.kind, p.side), 0, 8);
                p.healRange = Range(CR::Primary(CR::BISHOP, p.side), 25);
                p.areaRange = Range(CR::Secondary(CR::QUEEN, p.side), 25);
                p.areaRadius = Radius(CR::Secondary(CR::QUEEN, p.side), 0, 6);
                p.moveReady = Ready(u, CR::MoveSpell(p.kind));
                p.primaryReady = Ready(u, CR::Primary(p.kind, p.side));
                p.secondaryReady = Ready(u, CR::Secondary(p.kind, p.side));
                p.moving = !u->IsStopped();
                for (auto const& claim : state.moves)
                    if (claim.piece == guid && Future(claim.until, now)) p.moving = true;
                state.board.pieces.push_back(p);
            }
        }
        Creature* anchor = instance->GetSingleCreatureFromStorage(NPC_ECHO_MEDIVH);
        if (!anchor) { state.scanned = now; return; }
        std::list<Creature*> fires;
        GetCreatureListWithEntryInGrid(fires, anchor, 22521, 100);
        for (Creature* fire : fires)
            if (fire->IsAlive() && fire->HasAura(39383))
                state.board.fires.push_back({At(fire), std::max(Radius(39384, 0, 5), Radius(39384, 1, 5)) + 1.5f});
        std::list<Creature*> squares;
        GetCreatureListWithEntryInGrid(squares, anchor, NPC_SQUARE_WHITE, 100);
        GetCreatureListWithEntryInGrid(squares, anchor, NPC_SQUARE_BLACK, 100);
        for (Creature* u : squares)
        {
            if (std::abs(u->GetPositionZ() - 220.75f) > 3) continue;
            CP::Square s; s.id = u->GetObjectGuid().GetRawValue(); s.pos = At(u);
            s.disabled = u->HasAura(OCCUPIED) || u->HasAura(32745);
            s.fire = CP::Burning(state.board, s.pos);
            for (auto const& p : state.board.pieces) if (CP::Distance(s.pos, p.pos) < 2) s.occupied = p.id;
            for (auto const& claim : state.moves)
                if (claim.square == u->GetObjectGuid() && Future(claim.until, now)) s.reserved = claim.piece.GetRawValue();
            state.board.squares.push_back(s);
        }
        state.board.focus = CP::Focus(state.board);
        state.scanned = now;
    }
    void Prune(PlayerbotAI* ai, ChessState& state, uint32 now)
    {
        Player* bot = ai->GetBot();
        state.moves.erase(std::remove_if(state.moves.begin(), state.moves.end(), [&](ChessMoveClaim const& c)
        {
            Unit* piece = bot->GetMap()->GetUnit(c.piece);
            Unit* square = bot->GetMap()->GetUnit(c.square);
            return !piece || !piece->IsAlive() || !piece->HasCharmer() || !square || !Future(c.until, now) || CP::Distance(At(piece), At(square)) < 1;
        }), state.moves.end());
        state.heals.erase(std::remove_if(state.heals.begin(), state.heals.end(), [&](ChessHealClaim const& c)
        {
            Unit* target = bot->GetMap()->GetUnit(c.target);
            Unit* piece = bot->GetMap()->GetUnit(c.piece);
            return !target || !target->IsAlive() || !piece || !piece->HasCharmer() || !Future(c.until, now) || target->GetHealth() > c.healthBefore;
        }), state.heals.end());
    }
    bool Eligible(Player* p, int side)
    {
        return p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer() && p->GetTeam() == (side ? HORDE : ALLIANCE) &&
            !p->HasAura(RECENT) && !p->HasCharmer() && !p->HasCharm() && !p->IsInCombat();
    }
    int RoleScore(PlayerbotAI* ai, Player* player, CR::Kind kind)
    {
        bool heal = PlayerbotAI::IsHeal(player), tank = PlayerbotAI::IsTank(player), ranged = ai->IsRanged(player);
        if (kind == CR::KING) return tank ? 100 : 0;
        if (kind == CR::BISHOP) return heal ? 100 : !tank ? 10 : 0;
        if (kind == CR::QUEEN) return !heal && ranged ? 100 : !heal ? 50 : 0;
        return !heal && !tank ? 100 : 0;
    }
    void Assign(PlayerbotAI* ai, ChessState& state)
    {
        std::vector<Player*> members = Members(ai);
        for (auto it = state.assignments.begin(); it != state.assignments.end();)
        {
            Unit* piece = ai->GetBot()->GetMap()->GetUnit(it->second);
            Player* player = nullptr;
            for (Player* p : members) if (p->GetObjectGuid() == it->first) player = p;
            if (!player || !piece || !piece->IsAlive() ||
                (piece->HasCharmer() && !piece->HasCharmer(it->first)) ||
                (!player->HasCharm(it->second) && (player->HasAura(RECENT) || player->HasCharm()))) it = state.assignments.erase(it);
            else ++it;
        }
        std::vector<CP::Piece> priorities = state.board.pieces;
        CP::Piece const* king = CP::King(state.board, state.board.side);
        CP::Piece const* queen = nullptr;
        for (auto const& p : priorities) if (p.side == state.board.side && p.kind == CR::QUEEN) queen = &p;
        auto priority = [&](CP::Piece const& p)
        {
            if (p.kind == CR::KING) return 1000.f;
            if (p.kind == CR::BISHOP) return 900.f;
            if (p.kind == CR::QUEEN) return 850.f;
            if (p.kind == CR::ROOK) return 800.f;
            if (p.kind == CR::PAWN)
            {
                float d = king ? CP::Distance(p.pos, king->pos) : 100;
                if (queen) d = std::min(d, CP::Distance(p.pos, queen->pos));
                return d < 7 ? 750.f - d : 100.f - d;
            }
            return 600.f;
        };
        // Copy the queen point before sorting invalidates its location in this vector.
        CP::Piece queenCopy; if (queen) { queenCopy = *queen; queen = &queenCopy; }
        std::sort(priorities.begin(), priorities.end(), [&](CP::Piece const& a, CP::Piece const& b)
        { float x = priority(a), y = priority(b); return x == y ? a.id < b.id : x > y; });
        int openingPawns = 0;
        for (auto const& p : priorities)
        {
            if (p.side != state.board.side || p.controller) continue;
            if (state.phase == NOT_STARTED && p.kind != CR::KING) continue;
            if (p.kind == CR::PAWN && priority(p) > 700 && ++openingPawns > 2) continue;
            bool taken = false;
            for (auto const& entry : state.assignments) if (entry.second.GetRawValue() == p.id) taken = true;
            if (taken) continue;
            Player* best = nullptr; int score = -1;
            for (Player* player : members)
            {
                if (!Eligible(player, state.board.side) || state.assignments.count(player->GetObjectGuid())) continue;
                if (state.phase == NOT_STARTED && !player->GetPlayerbotAI()->HasStrategy("chess", BotState::BOT_STATE_NON_COMBAT)) continue;
                int current = RoleScore(ai, player, p.kind);
                if (current > score) { best = player; score = current; }
            }
            if (best)
            {
                state.assignments[best->GetObjectGuid()] = ObjectGuid(p.id);
                ChessTrace(best->GetPlayerbotAI(), "chess_assignment", "role_piece_claim", Resolve(ai->GetBot(), p.id), nullptr);
            }
        }
    }
    class ChessApproach : public MovementAction
    {
    public:
        ChessApproach(PlayerbotAI* ai) : MovementAction(ai, "chess approach") {}
        bool Go(Unit* u) { return MoveTo(u, 1.5f); }
    };
    bool Claim(PlayerbotAI* ai, Creature* piece)
    {
        Player* bot = ai->GetBot();
        if (piece->HasCharmer() || bot->HasCharm() || bot->HasAura(RECENT)) return false;
        if (bot->GetDistance(piece) > INTERACTION_DISTANCE - 0.5f || !bot->IsWithinLOSInMap(piece))
        {
            ChessApproach approach(ai); return approach.Go(piece);
        }
        ai->StopMoving(); ai->InterruptSpell(); bot->AttackStop();
        WorldPacket hello(CMSG_GOSSIP_HELLO); hello << piece->GetObjectGuid();
        bot->GetSession()->HandleGossipHelloOpcode(hello);
        GossipMenu& menu = bot->GetPlayerMenu()->GetGossipMenu();
        for (uint32 i = 0; i < menu.MenuItemCount(); ++i)
        {
            if (bot->GetPlayerMenu()->GossipOptionAction(i) != GOSSIP_ACTION_INFO_DEF + 1) continue;
            WorldPacket select(CMSG_GOSSIP_SELECT_OPTION);
            select << piece->GetObjectGuid() << menu.GetMenuId() << i;
            bot->GetSession()->HandleGossipSelectOptionOpcode(select);
            bool confirmed = bot->GetCharm() == piece && piece->HasCharmer(bot->GetObjectGuid());
            ChessTrace(ai, "chess_control", confirmed ? "gossip_control_confirmed" : "gossip_control_not_confirmed", piece, nullptr);
            return confirmed;
        }
        return false;
    }
    bool Cast(PlayerbotAI* ai, Unit* piece, uint32 spell, Unit* target, bool destination)
    {
        Player* bot = ai->GetBot();
        if (bot->GetCharm() != piece || !piece->HasCharmer(bot->GetObjectGuid()) || !Ready(piece, spell) ||
            piece->IsNonMeleeSpellCasted(true)) return false;
        if (target && (!target->IsInWorld() || target->GetMap() != bot->GetMap())) return false;
        SpellCastTargets targets;
        if (target) targets.setUnitTarget(target);
        if (destination && target) targets.setDestination(target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());
        piece->SetTarget(target);
        WorldPacket packet(CMSG_PET_CAST_SPELL);
        packet << piece->GetObjectGuid() << spell; targets.write(packet);
        bot->GetSession()->HandlePetCastSpellOpcode(packet);
        // Observe the actual cooldown. A rejected packet must not reserve a move/heal.
        bool accepted = !Ready(piece, spell) || piece->IsNonMeleeSpellCasted(true);
        if (accepted) ChessTrace(ai, "chess_cast", "controlled_piece_spell", target ? target : piece, piece, spell);
        return accepted;
    }
    bool Move(PlayerbotAI* ai, Unit* piece, CP::Piece const& p, ChessState& state, uint32 now)
    {
        CP::Id squareId = CP::MoveSquare(state.board, p);
        Unit* square = Resolve(ai->GetBot(), squareId);
        if (!square || square->HasAura(OCCUPIED) || square->HasAura(32745)) return false;
        // Refresh the live landing and avoid both sides' pieces while their movement is pending.
        for (auto const& other : state.board.pieces)
            if (Unit* u = Resolve(ai->GetBot(), other.id))
                if (u->IsAlive() && CP::Distance(At(u), At(square)) < 2) return false;
        if (!CP::FirePathSafe(state.board, At(piece), At(square))) return false;
        PathFinder path(piece);
        if (!path.calculate(square->GetPositionX(), square->GetPositionY(), square->GetPositionZ()) ||
            !(path.getPathType() & PATHFIND_NORMAL) ||
            (path.getPathType() & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH)) ||
            path.getPath().size() < 2) return false;
        std::vector<CP::Point> actualPath{At(piece)};
        for (auto const& point : path.getPath())
        {
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z) ||
                std::abs(point.z - 220.75f) > 3 || CP::Distance({point.x, point.y}, {-11080.f, -1875.f}) > 48) return false;
            actualPath.push_back({point.x, point.y});
        }
        if (CP::Distance(actualPath.back(), At(square)) > 1 || !CP::RouteFireSafe(state.board, actualPath)) return false;
        if (!Cast(ai, piece, CR::MoveSpell(p.kind), square, true)) return false;
        state.moves.push_back({piece->GetObjectGuid(), square->GetObjectGuid(), now + 8000});
        state.scanned = 0;
        ChessTrace(ai, "chess_move", CP::Burning(state.board, At(piece)) ? "escape_medivh_fire" : "coordinated_board_position", square, piece);
        return true;
    }
    bool Face(PlayerbotAI* ai, Unit* piece, CP::Piece const& p, Unit* target, ChessState const& state, float half)
    {
        if (!target || CP::Faces(p, At(target), half)) return false;
        Unit* square = Resolve(ai->GetBot(), CP::FaceSquare(state.board, p, At(target)));
        return square && Cast(ai, piece, FACING, square, true);
    }
    void Play(PlayerbotAI* ai, Unit* piece, ChessState& state, uint32 now)
    {
        CP::Piece const* view = CP::Find(state.board, piece->GetObjectGuid().GetRawValue());
        if (!view) return;
        CP::Piece p = *view;
        p.pos = At(piece); p.facing = piece->GetOrientation();
        p.moveReady = Ready(piece, CR::MoveSpell(p.kind));
        p.primaryReady = Ready(piece, CR::Primary(p.kind, p.side));
        p.secondaryReady = Ready(piece, CR::Secondary(p.kind, p.side));
        bool burning = CP::Burning(state.board, p.pos);
        if (burning && Move(ai, piece, p, state, now)) return;
        // During a committed delayed move, let the original NPC script finish it.
        if (p.moving) return;
        if (p.kind == CR::PAWN)
        {
            bool blocksLane = false;
            for (auto const& ally : state.board.pieces)
                if (ally.side == p.side && (ally.kind == CR::KING || ally.kind == CR::QUEEN) && CP::Distance(p.pos, ally.pos) < 7) blocksLane = true;
            if (blocksLane && Move(ai, piece, p, state, now)) return;
        }
        if (p.kind == CR::BISHOP && p.primaryReady)
        {
            std::vector<CP::HealClaim> claims;
            for (auto const& c : state.heals) claims.push_back({c.target.GetRawValue(), 12000});
            Unit* target = Resolve(ai->GetBot(), CP::HealTarget(state.board, p, claims));
            uint32 before = target ? target->GetHealth() : 0;
            if (target && Cast(ai, piece, CR::Primary(p.kind, p.side), target, false))
            {
                state.heals.push_back({piece->GetObjectGuid(), target->GetObjectGuid(), before, now + 1200});
                state.scanned = 0; return;
            }
        }
        Unit* enemy = Resolve(ai->GetBot(), CP::AttackTarget(state.board, p, p.attackRange));
        if (p.kind == CR::QUEEN)
        {
            Unit* area = Resolve(ai->GetBot(), CP::AreaTarget(state.board, p));
            if (p.secondaryReady && area && Cast(ai, piece, CR::Secondary(p.kind, p.side), area, true)) return;
            if (p.primaryReady && enemy && Cast(ai, piece, CR::Primary(p.kind, p.side), enemy, false)) return;
        }
        else
        {
            // Keep real automatic melee pointing at an enemy; player facing spells use squares.
            float half = p.kind == CR::BISHOP ? 7.f : 26.f;
            if (enemy && Face(ai, piece, p, enemy, state, half)) return;
            bool frontal = enemy && CP::Faces(p, At(enemy), half);
            if (p.kind == CR::BISHOP)
            {
                if (p.secondaryReady && frontal && Cast(ai, piece, CR::Secondary(p.kind, p.side), nullptr, false)) return;
            }
            else
            {
                bool pressured = CP::Danger(state.board, p.pos) > 5;
                if (p.kind == CR::KING && p.secondaryReady && enemy &&
                    Cast(ai, piece, CR::Secondary(p.kind, p.side), nullptr, false)) return;
                if (p.kind == CR::KNIGHT && p.secondaryReady && frontal && !enemy->HasAura(CR::Secondary(p.kind, p.side)) &&
                    Cast(ai, piece, CR::Secondary(p.kind, p.side), nullptr, false)) return;
                if ((p.kind == CR::ROOK || p.kind == CR::PAWN) && pressured && p.health < 70 && p.secondaryReady &&
                    Cast(ai, piece, CR::Secondary(p.kind, p.side), nullptr, false)) return;
                if (p.primaryReady && enemy && (frontal || p.kind == CR::ROOK || p.kind == CR::KING) &&
                    Cast(ai, piece, CR::Primary(p.kind, p.side), nullptr, false)) return;
                if (p.secondaryReady && (p.kind == CR::KING || (p.kind == CR::KNIGHT && frontal)) && enemy &&
                    Cast(ai, piece, CR::Secondary(p.kind, p.side), nullptr, false)) return;
            }
        }
        if (Move(ai, piece, p, state, now)) return;
        if (burning && (!state.reported || uint32(now - state.reported) > 5000))
        {
            ChessTrace(ai, "chess_blocked", "fire_escape_waiting_for_move_cooldown_or_empty_square", piece, nullptr);
            state.reported = now;
        }
    }
}

bool ai::Karazhan::ChessOwnsUpdate(PlayerbotAI* ai)
{
    if (ai->IsRealPlayer() || !Nearby(ai->GetBot(), ai->GetBot()) || !ai->GetBot()->GetGroup()) return false;
    instance_karazhan* instance = Instance(ai);
    if (!instance) return false;
    uint32 phase = instance->GetData(TYPE_CHESS);
    return phase == IN_PROGRESS || (phase == NOT_STARTED && ai->HasStrategy("chess", BotState::BOT_STATE_NON_COMBAT));
}

bool ai::Karazhan::UpdateChess(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!ChessOwnsUpdate(ai))
    {
        ChessState previous = ai->GetAiObjectContext()->GetValue<ChessState>("chess state")->Get();
        if (previous.entered)
        {
            ai->GetAiObjectContext()->GetValue<ChessState>("chess state")->Set(ChessState());
            ChessTrace(ai, "chess_control", "event_finished_or_controller_left", nullptr, nullptr);
        }
        return false;
    }
    instance_karazhan* instance = Instance(ai);
    ChessState state = Read(ai);
    uint32 now = sWorld.GetCurrentMSTime(), phase = instance->GetData(TYPE_CHESS);
    if (phase != state.phase) { state = ChessState(); state.phase = phase; }
    if (std::find(state.parked.begin(), state.parked.end(), bot->GetObjectGuid()) == state.parked.end())
    {
        ai->InterruptSpell(); bot->AttackStop(); ai->StopMoving();
        ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(nullptr);
        state.parked.push_back(bot->GetObjectGuid());
    }
    state.entered = true;
    if (phase == IN_PROGRESS)
        for (Player* member : Members(ai))
            if (PlayerbotAI* other = member->GetPlayerbotAI())
                if (other->HasStrategy("chess", BotState::BOT_STATE_NON_COMBAT))
                    other->ChangeStrategy("-chess", BotState::BOT_STATE_NON_COMBAT); // one start request, not an automatic retry
    Prune(ai, state, now);
    Scan(ai, instance, state, now);
    Assign(ai, state);
    uint32& lastDebug = state.debugTimes[bot->GetObjectGuid()];
    if (!lastDebug || uint32(now - lastDebug) >= 5000)
    {
        lastDebug = now;
        Unit* controlled = bot->GetCharm();
        auto assignment = state.assignments.find(bot->GetObjectGuid());
        CP::Id assigned = assignment == state.assignments.end() ? 0 : assignment->second.GetRawValue();
        sLog.outChessLog("category=chess_bot;reason=controller_state;instance=%u;bot=%s;bot_guid=%llu;phase=%u;side=%d;assigned_piece=%llu;controlled_piece=%llu;focus=%llu;living_pieces=%u;squares=%u;move_claims=%u;heal_claims=%u;recently_in_game=%u;combat=%u;bot_x=%.3f;bot_y=%.3f;bot_z=%.3f",
            bot->GetMap()->GetInstanceId(), bot->GetName(), (unsigned long long)bot->GetObjectGuid().GetRawValue(), phase, state.board.side,
            (unsigned long long)assigned, (unsigned long long)(controlled ? controlled->GetObjectGuid().GetRawValue() : 0), (unsigned long long)state.board.focus,
            uint32(state.board.pieces.size()), uint32(state.board.squares.size()), uint32(state.moves.size()), uint32(state.heals.size()),
            uint32(bot->HasAura(RECENT)), uint32(bot->IsInCombat()), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
    }
    if (Unit* piece = bot->GetCharm())
    {
        if (ChessPiece(piece) && piece->IsAlive() && CR::Side(piece->GetEntry()) == state.board.side && phase == IN_PROGRESS)
            Play(ai, piece, state, now);
    }
    else if (!bot->HasAura(RECENT) && !bot->HasCharmer() && !bot->IsInCombat())
    {
        auto assignment = state.assignments.find(bot->GetObjectGuid());
        if (assignment != state.assignments.end())
            if (Creature* claimPiece = bot->GetMap()->GetCreature(assignment->second)) Claim(ai, claimPiece);
    }
    Share(ai, state);
    return true;
}
