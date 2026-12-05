#include "playerbot/playerbot.h"
#include "playerbot/ServerFacade.h"
#include "LurkerFishing.h"
#include "LurkerPolicy.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "playerbot/strategy/actions/EquipAction.h"
#include "Spells/Spell.h"
#include "AI/ScriptDevAI/include/sc_instance.h"
#include "AI/ScriptDevAI/scripts/outland/coilfang_reservoir/serpent_shrine/serpent_shrine.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>

using namespace ai;
namespace LP = ai::LurkerPolicy;

// ---------------------------------------------------------------------------
// "fishlurker" (2026-11-28). See LurkerFishing.h.
// ---------------------------------------------------------------------------
namespace
{
    constexpr uint32 MAP_SSC = 548;

    // One election per instance, so the 25 bots that all hear the command agree.
    struct Election { uint32 issued = 0; bool stop = false; ObjectGuid fisher; };
    std::mutex g_electionMutex;
    std::unordered_map<uint32, Election> g_elections;

    float PoolDistance(WorldObject const* o) { return std::hypot(o->GetPositionX() - LP::POOL_X, o->GetPositionY() - LP::POOL_Y); }
    bool NearPool(Player const* p) { return p && p->GetMapId() == MAP_SSC && PoolDistance(p) <= LP::COMMAND_RANGE; }
    bool IsBotPlayer(Player* p) { return p && p->GetPlayerbotAI() && !p->GetPlayerbotAI()->IsRealPlayer(); }

    enum class Lurker { Waiting, Up, Dead };
    Lurker LurkerStatus(Player* bot)
    {
        auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData());
        if (!instance) return Lurker::Waiting;
        uint32 const data = instance->GetData(TYPE_THELURKER_EVENT);
        if (data == IN_PROGRESS) return Lurker::Up;
        if (data == DONE || data == SPECIAL) return Lurker::Dead;
        return Lurker::Waiting;   // NOT_STARTED or FAIL (pool respawns after a wipe)
    }

    GameObject* StrangePool(Player* bot)
    {
        auto* instance = dynamic_cast<ScriptedInstance*>(bot->GetInstanceData());
        GameObject* pool = instance ? instance->GetSingleGameObjectFromStorage(LP::GO_STRANGE_POOL) : nullptr;
        return pool && pool->IsInWorld() && pool->IsSpawned() ? pool : nullptr;
    }

    bool IsPole(Item const* item)
    {
        return item && item->GetProto()->Class == ITEM_CLASS_WEAPON && item->GetProto()->SubClass == ITEM_SUBCLASS_WEAPON_FISHING_POLE;
    }
    Item* MainHand(Player* p) { return p->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND); }
    Item* FindPole(Player* p)
    {
        if (Item* mh = MainHand(p); IsPole(mh)) return mh;
        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
            if (Item* item = p->GetItemByPos(INVENTORY_SLOT_BAG_0, slot); IsPole(item)) return item;
        for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
            if (Bag* b = (Bag*)p->GetItemByPos(INVENTORY_SLOT_BAG_0, bag))
                for (uint32 slot = 0; slot < b->GetBagSize(); ++slot)
                    if (Item* item = p->GetItemByPos(bag, slot); IsPole(item)) return item;
        return nullptr;
    }
    uint32 FishingSpell(Player* p)
    {
        for (uint32 id : LP::FISHING_SPELLS) if (p->HasSpell(id)) return id;
        return 0;
    }
    bool CanFishHere(Player* p) { return FishingSpell(p) && p->GetSkillValue(SKILL_FISHING) >= LP::FISH_SKILL_MIN; }

    std::vector<Player*> PoolBots(Player* bot)
    {
        std::vector<Player*> out;
        Group* group = bot->GetGroup();
        if (!group) return out;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* p = ref->getSource();
            if (!IsBotPlayer(p) || !p->IsAlive() || p->IsInCombat() || !p->IsInWorld()) continue;
            if (p->GetMap() != bot->GetMap() || !NearPool(p)) continue;
            out.push_back(p);
        }
        return out;
    }

    // Every bot that can fish, best tier first (LP::FisherTier), random order inside a
    // tier. The caller takes the first LP::FISHER_COUNT that can be equipped.
    std::vector<Player*> FisherCandidates(std::vector<Player*> const& bots)
    {
        std::vector<std::pair<int, Player*>> ranked;
        for (Player* p : bots)
        {
            bool const random = sRandomPlayerbotMgr.IsRandomBot(p);
            int const tier = LP::FisherTier(CanFishHere(p), FindPole(p) != nullptr, random,
                PlayerbotAI::IsTank(p) || PlayerbotAI::IsHeal(p));
            if (tier >= 0) ranked.emplace_back(tier, p);
        }
        for (size_t i = ranked.size(); i > 1; --i)   // shuffle, then stable sort by tier
            std::swap(ranked[i - 1], ranked[urand(0, uint32(i) - 1)]);
        std::stable_sort(ranked.begin(), ranked.end(), [](auto const& a, auto const& b) { return a.first < b.first; });
        std::vector<Player*> out;
        for (auto const& r : ranked) out.push_back(r.second);
        return out;
    }

    // Random bots that cannot fish yet are given Master Fishing 375/375 and a pole.
    bool GrantFishing(Player* p, std::string& note)
    {
        if (!CanFishHere(p))
        {
            if (!FishingSpell(p)) p->learnSpell(LP::FISHING_SPELLS[0], false);
            p->SetSkill(SKILL_FISHING, LP::FISH_SKILL_GRANT, LP::FISH_SKILL_GRANT);
            note += " (taught Fishing " + std::to_string(LP::FISH_SKILL_GRANT) + ")";
        }
        if (!FindPole(p))
        {
            if (!p->StoreNewItemInInventorySlot(LP::ITEM_FISHING_POLE, 1)) return false;
            note += " (given a Fishing Pole)";
        }
        return CanFishHere(p) && FindPole(p);
    }

    LurkerFishPlan PlanOf(PlayerbotAI* ai) { return ai->GetAiObjectContext()->GetValue<LurkerFishPlan>("lurker fishing")->Get(); }
    void SetPlan(PlayerbotAI* ai, LurkerFishPlan const& plan) { ai->GetAiObjectContext()->GetValue<LurkerFishPlan>("lurker fishing")->Set(plan); }

    Player* RequesterOf(PlayerbotAI* ai, LurkerFishPlan const& plan)
    {
        Player* p = plan.requester ? sObjectMgr.GetPlayer(plan.requester) : nullptr;
        return p ? p : ai->GetMaster();
    }

    void ReleaseLoot(Player* bot)
    {
        if (!bot->GetLootGuid()) return;
        WorldPacket packet(CMSG_LOOT_RELEASE, 8);
        packet << bot->GetLootGuid();
        bot->GetSession()->HandleLootReleaseOpcode(packet);
    }

    // Stop fishing, put the weapon back, drop the strategy. Safe to call twice.
    void FinishFishing(PlayerbotAI* ai, char const* reason, std::string const& message)
    {
        Player* bot = ai->GetBot();
        LurkerFishPlan const plan = PlanOf(ai);
        Player* requester = RequesterOf(ai, plan);
        if (Spell* channel = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
            if (std::string(channel->m_spellInfo->SpellName[0]).find("Fishing") == 0)
                bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
        ReleaseLoot(bot);
        if (plan.weapon)
            if (Item* weapon = bot->GetItemByGuid(plan.weapon))
                if (weapon != MainHand(bot))
                    EquipAction::EquipItem(ai, requester, weapon, true);
        // The pole is two-handed, so equipping it put the shield / off-hand in a bag
        // (2026-11-28 live test: Cish and Alesthis came back without their shields).
        // Straight into the off-hand slot (auto-equip could pick the main hand for
        // a dual-wield weapon); EquipItem as the fallback.
        if (plan.offhand)
            if (Item* off = bot->GetItemByGuid(plan.offhand); off && !off->IsEquipped())
            {
                bot->SwapItem(uint16((off->GetBagSlot() << 8) | off->GetSlot()),
                    uint16((INVENTORY_SLOT_BAG_0 << 8) | EQUIPMENT_SLOT_OFFHAND));
                if (!off->IsEquipped())
                    EquipAction::EquipItem(ai, requester, off, true);
                if (!off->IsEquipped())
                    GroupBotTrace::LogCcGate(ai, "lurker_fish", "result=offhand_not_restored;item=" + std::to_string(off->GetEntry()));
            }
        SetPlan(ai, LurkerFishPlan());
        if (ai->HasStrategy("lurker fishing", BotState::BOT_STATE_NON_COMBAT))
            ai->ChangeStrategy("-lurker fishing", BotState::BOT_STATE_NON_COMBAT);
        if (ai->HasStrategy("lurker fishing", BotState::BOT_STATE_COMBAT))
            ai->ChangeStrategy("-lurker fishing", BotState::BOT_STATE_COMBAT);
        GroupBotTrace::LogCcGate(ai, "lurker_fish", std::string("result=finish;reason=") + reason + ";casts=" + std::to_string(plan.casts) +
            ";index=" + std::to_string(plan.index));
        // Reasons every fisher hits at once are announced by the lead fisher only.
        std::string const why = reason;
        bool const groupWide = why == "lurker_up" || why == "lurker_dead" || why == "combat" || why == "timeout" || why == "no_pool";
        if (requester && !message.empty() && (!groupWide || plan.index == 0))
            ai->TellPlayerNoFacing(requester, message, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    }

    // Dry platform spot nearest the bot whose bobber band (10..20 yd toward the hole,
    // with the cast's angle spread) is water in sight. Mirrors Spell.cpp
    // TARGET_LOCATION_CASTER_FISHING_SPOT: IsInWater(x, y, waterLevel - 1).
    // Spots already held by the other fishers of the group (LP::FISHER_COUNT fish together).
    std::vector<std::pair<float, float>> TakenSpots(Player* bot)
    {
        std::vector<std::pair<float, float>> out;
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* p = ref->getSource(); p != bot && IsBotPlayer(p) && p->GetMap() == bot->GetMap())
                    if (LurkerFishPlan const other = PlanOf(p->GetPlayerbotAI()); other.armed && other.hasSpot)
                        out.emplace_back(other.x, other.y);
        return out;
    }

    bool FindFishSpot(Player* bot, float& sx, float& sy, float& sz)
    {
        std::vector<std::pair<float, float>> const taken = TakenSpots(bot);
        TerrainInfo const* terrain = bot->GetTerrain();
        Map* map = bot->GetMap();
        float best = 1e9f;
        for (float r = LP::BOBBER_MIN + 2.0f; r <= LP::BOBBER_MIN + LP::POOL_HOLE_RADIUS; r += 1.5f)
        {
            if (!LP::FishSpotRadiusOk(r)) continue;
            for (int k = 0; k < 48; ++k)
            {
                float const a = k * (2.0f * M_PI_F / 48.0f);
                float const x = LP::POOL_X + std::cos(a) * r, y = LP::POOL_Y + std::sin(a) * r;
                if (std::any_of(taken.begin(), taken.end(), [x, y](auto const& t)
                    { return std::hypot(t.first - x, t.second - y) < LP::FISH_SPOT_SPACING; }))
                    continue;
                float const floor = map->GetHeight(x, y, LP::PLATFORM_Z + 4.0f);
                if (floor <= INVALID_HEIGHT || std::fabs(floor - LP::PLATFORM_Z) > 2.5f) continue;
                float ground = INVALID_HEIGHT_VALUE;
                float const level = terrain->GetWaterLevel(x, y, floor + 2.0f, &ground);
                if (level > INVALID_HEIGHT && level - floor > 0.5f) continue;     // standing in water
                float const face = std::atan2(LP::POOL_Y - y, LP::POOL_X - x);
                bool ok = true;
                for (float dis : { LP::BOBBER_MIN + 1.0f, 15.0f, LP::BOBBER_MAX - 1.0f })
                    for (float spread : { -0.22f, 0.0f, 0.22f })
                    {
                        if (!ok) break;
                        if (spread != 0.0f && dis != 15.0f) continue;
                        float const qx = x + std::cos(face + spread) * dis, qy = y + std::sin(face + spread) * dis;
                        GridMapLiquidData liquid;
                        if (!terrain->IsInWater(qx, qy, terrain->GetWaterLevel(qx, qy, floor) - 1.0f, &liquid) ||
                            !map->IsInLineOfSight(x, y, floor + 2.0f, qx, qy, liquid.level + 1.0f, true))
                            ok = false;
                    }
                if (!ok) continue;
                float const travel = std::hypot(x - bot->GetPositionX(), y - bot->GetPositionY());
                if (travel < best) { best = travel; sx = x; sy = y; sz = floor; }
            }
        }
        return best < 1e8f;
    }
}

// ---- chat command -----------------------------------------------------------
bool FishLurkerCommandAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string const param = event.getParam();
    bool const stop = param == "stop" || param == "cancel";
    if (!param.empty() && !stop) return false;
    if (!requester || !bot->GetGroup() || requester->GetGroup() != bot->GetGroup()) return false;
    // Not near the pool: not our command (and nothing to say for 24 bots).
    if (bot->GetMapId() != MAP_SSC || requester->GetMapId() != MAP_SSC || requester->GetMap() != bot->GetMap())
        return false;

    uint32 const now = WorldTimer::getMSTime();
    uint32 const instanceId = bot->GetInstanceId();
    {
        std::lock_guard<std::mutex> lock(g_electionMutex);
        auto it = g_elections.find(instanceId);
        if (it != g_elections.end() && it->second.stop == stop && WorldTimer::getMSTimeDiff(it->second.issued, now) < LP::FISH_DEDUPE_MS)
            return true;   // another bot already handled this command
        Election& e = g_elections[instanceId];
        e.issued = now;
        e.stop = stop;
    }

    if (stop)
    {
        bool found = false;
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
            if (Player* p = ref->getSource(); IsBotPlayer(p))
                if (PlanOf(p->GetPlayerbotAI()).armed)
                {
                    LurkerFishPlan plan = PlanOf(p->GetPlayerbotAI());
                    plan.stop = true;
                    SetPlan(p->GetPlayerbotAI(), plan);
                    found = true;
                }
        ai->TellPlayerNoFacing(requester, found ? "Lurker fishing stopped." : "Nobody is fishing for the Lurker.",
            PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        return true;
    }

    if (!NearPool(requester))
    {
        ai->TellPlayerNoFacing(requester, "fishlurker: get within " + std::to_string(int(LP::COMMAND_RANGE)) +
            " yd of the Strange Pool (The Lurker Below's platform) first.", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        return true;
    }
    Lurker const status = LurkerStatus(bot);
    if (status != Lurker::Waiting)
    {
        ai->TellPlayerNoFacing(requester, status == Lurker::Up ? "The Lurker Below is already up." :
            "The Lurker Below is already dead.",
            PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        return true;
    }

    std::vector<Player*> const bots = PoolBots(bot);
    for (Player* p : bots)
        if (PlanOf(p->GetPlayerbotAI()).armed)
        {
            ai->TellPlayerNoFacing(requester, p->GetName() + std::string(" is already fishing for the Lurker."),
                PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
            return true;
        }

    // Up to LP::FISHER_COUNT fishers; a candidate that cannot be equipped is skipped.
    std::vector<Player*> fishers;
    std::string roster;
    for (Player* candidate : FisherCandidates(bots))
    {
        if (fishers.size() >= LP::FISHER_COUNT) break;
        std::string note;
        if (!GrantFishing(candidate, note)) continue;
        fishers.push_back(candidate);
        uint32 const skill = candidate->GetSkillValue(SKILL_FISHING);
        roster += (roster.empty() ? "" : ", ") + std::string(candidate->GetName()) + " " + std::to_string(skill) + note;
    }
    if (fishers.empty())
    {
        ai->TellPlayerNoFacing(requester, "fishlurker: no bot near the pool can fish (needs Fishing 300 and a pole; random bots are equipped automatically).",
            PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        GroupBotTrace::LogCcGate(ai, "lurker_fish", "result=no_fisher;bots=" + std::to_string(bots.size()));
        return true;
    }

    for (uint32 i = 0; i < fishers.size(); ++i)
    {
        Player* fisher = fishers[i];
        PlayerbotAI* fai = fisher->GetPlayerbotAI();
        LurkerFishPlan plan;
        plan.armed = true;
        plan.issued = now;
        plan.index = i;
        plan.requester = requester->GetObjectGuid();
        if (Item* mh = MainHand(fisher); mh && !IsPole(mh)) plan.weapon = mh->GetObjectGuid();
        if (Item* oh = fisher->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND)) plan.offhand = oh->GetObjectGuid();
        SetPlan(fai, plan);
        if (!fai->HasStrategy("lurker fishing", BotState::BOT_STATE_NON_COMBAT))
            fai->ChangeStrategy("+lurker fishing", BotState::BOT_STATE_NON_COMBAT);
        if (!fai->HasStrategy("lurker fishing", BotState::BOT_STATE_COMBAT))
            fai->ChangeStrategy("+lurker fishing", BotState::BOT_STATE_COMBAT);
        uint32 const skill = fisher->GetSkillValue(SKILL_FISHING);
        GroupBotTrace::LogCcGate(ai, "lurker_fish", "result=elected;fisher=" + std::string(fisher->GetName()) + ";index=" +
            std::to_string(i) + ";skill=" + std::to_string(skill) + ";bots=" + std::to_string(bots.size()));
    }
    {
        std::lock_guard<std::mutex> lock(g_electionMutex);
        g_elections[instanceId].fisher = fishers[0]->GetObjectGuid();
    }
    fishers[0]->GetPlayerbotAI()->TellPlayerNoFacing(requester, std::to_string(fishers.size()) + " bots fishing for The Lurker Below (" +
        roster + "; 10% of catches bring him up). Say 'fishlurker stop' to stop.",
        PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
    return true;
}

// ---- fisher strategy --------------------------------------------------------
namespace
{
    class LurkerFishingMultiplier : public Multiplier
    {
    public:
        LurkerFishingMultiplier(PlayerbotAI* ai) : Multiplier(ai, "lurker fishing") {}
        float GetValue(Action* action) override
        {
            if (!action || action->getName() == "lurker fish") return 1.0f;
            if (!PlanOf(ai).armed) return 1.0f;
            std::string const& name = action->getName();
            // Nothing walks the fisher off its spot or starts a fight while it fishes.
            return dynamic_cast<MovementAction*>(action) || name == "follow" || name == "attack anything" ||
                name == "pull my target" || name == "loot" || name == "equip upgrades" ? 0.0f : 1.0f;
        }
    };
}

bool LurkerFishTrigger::IsActive()
{
    // Also while only the strategy is left (no plan): the action then drops it.
    return PlanOf(ai).armed || ai->HasStrategy("lurker fishing", BotState::BOT_STATE_NON_COMBAT);
}

void LurkerFishingStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("lurker fishing", NextAction::array(0, new NextAction("lurker fish", 105.0f), nullptr)));
}
void LurkerFishingStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // In combat the action only puts the weapon back and drops the strategy.
    triggers.push_back(new TriggerNode("lurker fishing", NextAction::array(0, new NextAction("lurker fish", 105.0f), nullptr)));
}
void LurkerFishingStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new LurkerFishingMultiplier(ai));
}

bool LurkerFishAction::isUseful()
{
    return PlanOf(ai).armed || ai->HasStrategy("lurker fishing", BotState::BOT_STATE_NON_COMBAT);
}

bool LurkerFishAction::Execute(Event&)
{
    LurkerFishPlan plan = PlanOf(ai);
    uint32 const now = WorldTimer::getMSTime();
    if (!plan.armed) { FinishFishing(ai, "not_armed", ""); return false; }

    Lurker const status = LurkerStatus(bot);
    if (status == Lurker::Up) { FinishFishing(ai, "lurker_up", "The Lurker Below is coming up!"); return false; }
    if (status == Lurker::Dead) { FinishFishing(ai, "lurker_dead", "The Lurker Below is already dead."); return false; }
    if (plan.stop) { FinishFishing(ai, "stop", ""); return true; }
    if (bot->IsInCombat()) { FinishFishing(ai, "combat", "Stopped fishing for the Lurker: in combat. Say 'fishlurker' again after the fight."); return false; }
    if (!bot->IsAlive() || bot->GetMapId() != MAP_SSC || PoolDistance(bot) > LP::COMMAND_RANGE + 40.0f)
    { FinishFishing(ai, "left", "Stopped fishing for the Lurker: left the pool."); return false; }
    if (WorldTimer::getMSTimeDiff(plan.issued, now) > LP::FISH_TIMEOUT_MS)
    { FinishFishing(ai, "timeout", "Stopped fishing for the Lurker after 20 minutes. Say 'fishlurker' to try again."); return true; }

    // 1. A fishing spot on the platform.
    if (!plan.hasSpot)
    {
        if (plan.lastSpotSearch && WorldTimer::getMSTimeDiff(plan.lastSpotSearch, now) < 2000) { SetDuration(500); return true; }
        plan.lastSpotSearch = now;
        plan.hasSpot = FindFishSpot(bot, plan.x, plan.y, plan.z);
        SetPlan(ai, plan);
        if (!plan.hasSpot) { FinishFishing(ai, "no_spot", "fishlurker: found no dry spot facing the pool."); return true; }
        GroupBotTrace::LogCcGate(ai, "lurker_fish", "result=spot;x=" + std::to_string(plan.x) + ";y=" + std::to_string(plan.y) +
            ";pool_distance=" + std::to_string(std::hypot(plan.x - LP::POOL_X, plan.y - LP::POOL_Y)));
    }

    // 2. Walk there (native path; never a teleport).
    float const away = std::hypot(bot->GetPositionX() - plan.x, bot->GetPositionY() - plan.y);
    if (away > LP::FISH_SPOT_ARRIVED)
    {
        if (bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL)) bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
        if (MoveTo(MAP_SSC, plan.x, plan.y, plan.z, false, false, false, true)) return true;
        // No path: forget the spot and search again from here.
        plan.hasSpot = false;
        SetPlan(ai, plan);
        SetDuration(1000);
        return true;
    }
    if (sServerFacade.isMoving(bot)) { ai->StopMoving(); SetDuration(300); return true; }

    // 3. Fishing pole in hand (the weapon goes back on finish).
    Item* pole = FindPole(bot);
    uint32 const spell = FishingSpell(bot);
    if (!pole || !spell) { FinishFishing(ai, "no_pole", "fishlurker: lost my fishing pole or skill."); return true; }
    if (pole != MainHand(bot))
    {
        EquipAction::EquipItem(ai, RequesterOf(ai, plan), pole, true);
        SetDuration(1000);
        return true;
    }

    // 4. Waiting for a bite: click the bobber when it is ready.
    if (Spell* channel = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
    {
        if (std::string(channel->m_spellInfo->SpellName[0]).find("Fishing") == 0)
        {
            GameObject* bobber = bot->GetGameObject(channel->m_spellInfo->Id);
            if (bobber && bobber->GetLootState() == GO_READY)
            {
                std::unique_ptr<WorldPacket> packet(new WorldPacket(CMSG_GAMEOBJ_USE));
                *packet << bobber->GetObjectGuid();
                bot->GetSession()->QueuePacket(std::move(packet));
                SetDuration(1500);
                return true;
            }
            SetDuration(400);
            return true;
        }
    }

    // 5. Wait for the pool if it just despawned (respawns in a few seconds), then face and cast.
    if (!StrangePool(bot)) { SetDuration(2000); return true; }
    ReleaseLoot(bot);
    float const face = std::atan2(LP::POOL_Y - bot->GetPositionY(), LP::POOL_X - bot->GetPositionX());
    float diff = std::fabs(LP::Normalize(face) - LP::Normalize(bot->GetOrientation()));
    diff = std::min(diff, LP::TWO_PI - diff);
    if (diff > 0.15f)
    {
        bot->SetFacingTo(face);
        SetDuration(300);
        return true;
    }
    SpellCastResult const result = bot->CastSpell(bot, spell, TRIGGERED_NONE);
    if (result == SPELL_CAST_OK)
    {
        ++plan.casts;
        plan.failures = 0;
        SetPlan(ai, plan);
        SetDuration(1000);
        return true;
    }
    GroupBotTrace::LogCcGate(ai, "lurker_fish", "result=cast_failed;code=" + std::to_string(int(result)) + ";spell=" + std::to_string(spell));
    if (++plan.failures >= 8)
    {
        SetPlan(ai, plan);
        FinishFishing(ai, "cast_failed", "fishlurker: Fishing keeps failing (spell error " + std::to_string(int(result)) + ").");
        return true;
    }
    if (result == SPELL_FAILED_NOT_FISHABLE || result == SPELL_FAILED_LINE_OF_SIGHT)
    {
        // Step a little closer to the hole and retry from there.
        float const step = 2.0f;
        plan.x += std::cos(face) * step;
        plan.y += std::sin(face) * step;
        if (std::hypot(plan.x - LP::POOL_X, plan.y - LP::POOL_Y) < LP::BOBBER_MIN + 1.0f)
        { FinishFishing(ai, "not_fishable", "fishlurker: the bobber will not land in the pool from here."); return true; }
    }
    SetPlan(ai, plan);
    SetDuration(1500);
    return true;
}
