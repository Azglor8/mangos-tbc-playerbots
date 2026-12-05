#include "playerbot/playerbot.h"
#include "TempestKeepStrategies.h"
#include "TempestKeepHelpers.h"
#include "HealCoordination.h"
#include "RaidMisdirectionPolicy.h"
#include "KarazhanDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "BossCombatStay.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/Multiplier.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "Movement/MoveSplineInit.h"
#include "Movement/MoveSpline.h"
#include "Spells/SpellMgr.h"
#include <cstring>

using namespace ai;
using namespace ai::TempestKeep;

namespace
{
    struct MissileRescue
    {
        Unit* target = nullptr;
        char const* spell = nullptr;
        uint32 deadline = 0;
        uint32 ticks = 0;
    };

    MissileRescue GetMissileRescue(PlayerbotAI* ai)
    {
        Player* bot = ai->GetBot();
        if (!ai->IsHeal(bot) || bot->IsNonMeleeSpellCasted(false, false, true) ||
            bot->HasAura(SolarianPolicy::SPELL_WRATH) || Falling(bot)) return {};

        Encounter const fight = GetEncounter(ai, Boss::Solarian);
        if (!fight.active || !fight.missileTicks || Urgent(ai, fight)) return {};
        Unit* target = ai->GetUnit(fight.missileTarget);
        if (!target || !target->IsPlayer() || !target->IsAlive() ||
            (target != bot && !ai->IsGroupMember(target)) || !bot->IsWithinLOSInMap(target)) return {};

        float const health = float(target->GetHealth());
        float const maxHealth = float(target->GetMaxHealth());
        float const absorb = SolarianArcaneAbsorb(target);
        uint32 const deadline = SolarianPolicy::MissileHealDeadline(health, maxHealth, absorb, fight.missileTicks, fight.nextMissileMs);
        if (!deadline) return {};
        if (HealCoordination::Enabled(ai))
        {
            float const coveredHealth = std::min(maxHealth, health + HealCoordination::IncomingHeals(ai, target, deadline).amount);
            if (!SolarianPolicy::MissileHealDeadline(coveredHealth, maxHealth, absorb, fight.missileTicks, fight.nextMissileMs))
                return {};
        }

        auto canLand = [&](char const* name)
        {
            uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
            SpellEntry const* spell = sServerFacade.LookupSpellInfo(id);
            if (!spell || !bot->IsSpellReady(id) || bot->HasGCD(spell)) return false;
            int32 castMs = int32(GetSpellCastTime(spell, bot));
            if (castMs > 0)
            {
                bot->ApplySpellMod(id, SPELLMOD_CASTING_TIME, castMs, false);
                if (!spell->HasAttribute(SPELL_ATTR_IS_ABILITY) && !spell->HasAttribute(SPELL_ATTR_EX3_IGNORE_CASTER_MODIFIERS))
                    castMs = int32(castMs * bot->GetFloatValue(UNIT_MOD_CAST_SPEED));
            }
            return uint32(std::max(0, castMs)) + 150u < deadline &&
                (castMs <= 0 || !sServerFacade.isMoving(bot)) && ai->CanCastSpell(id, target, 0);
        };

        bool const injured = health < maxHealth;
        char const* spell = nullptr;
        switch (bot->getClass())
        {
            case CLASS_PRIEST:
                if (!ai->HasAura("weakened soul", target) && canLand("power word: shield"))
                    spell = "power word: shield";
                else if (injured && canLand("flash heal")) spell = "flash heal";
                break;
            case CLASS_PALADIN:
                if (injured && canLand("holy shock")) spell = "holy shock";
                else if (injured && canLand("flash of light")) spell = "flash of light";
                break;
            case CLASS_DRUID:
                if (!injured) break;
                if ((ai->HasAura("rejuvenation", target) || ai->HasAura("regrowth", target)) && canLand("swiftmend"))
                    spell = "swiftmend";
                else if (canLand("regrowth")) spell = "regrowth";
                break;
            case CLASS_SHAMAN:
                if (injured && canLand("lesser healing wave")) spell = "lesser healing wave";
                break;
            default: break;
        }
        return { target, spell, deadline, fight.missileTicks };
    }

    bool IsChargeSpell(std::string const& name)
    {
        return name == "charge" || name == "intercept" || name == "feral charge" || name == "feral charge - bear";
    }

    std::string PlayerName(Player* player) { return player ? player->GetName() : "none"; }

    class TempestKeepControlMultiplier : public Multiplier
    {
    public:
        TempestKeepControlMultiplier(PlayerbotAI* ai, Boss boss) : Multiplier(ai, "tempest keep control"), boss(boss) {}
        float GetValue(Action* action) override
        {
            if (!action) return 1.0f;
            std::string const& name = action->getName();
            Refresh();
            auto* cast = dynamic_cast<CastSpellAction*>(action);
            SpellEntry const* voidReaverSpell = voidReaverMoving && cast
                ? sServerFacade.LookupSpellInfo(cast->GetSpellID()) : nullptr;
            bool mobileCast = false;
            if (voidReaverSpell && !IsChanneledSpell(voidReaverSpell) && !IsAutoRepeatRangedSpell(voidReaverSpell) &&
                !IsNextMeleeSwingSpell(voidReaverSpell) && !IsChargeSpell(name) && name != "blink")
            {
                int32 castMs = int32(GetSpellCastTime(voidReaverSpell, bot));
                if (castMs > 0)
                    bot->ApplySpellMod(voidReaverSpell->Id, SPELLMOD_CASTING_TIME, castMs, false);
                mobileCast = castMs <= 0;
            }

            // Before: every class action was blocked until the Orb dodge ended.
            if (active && escaping && name != std::string(BossName(boss)) + " escape" &&
                name != "set combat state" && name.rfind("disable ", 0) != 0 &&
                !(voidReaverMoving && (mobileCast || name == "void reaver coordinate"))) return 0.0f;
            if (voidReaverMoving && cast && !mobileCast) return 0.0f;
            // 2026-11-23 (07:14:32, Knumocke): with the role move refused, "reach party member to heal"
            // walked a healer up to the platform 1 ledge to a dead player while everyone fought below.
            // On the phase 2 floor a heal reach never targets a dead unit or one up on a ledge.
            if (active && alarFloor && name == "reach party member to heal")
            {
                Unit* target = action->GetTarget();
                if (target && (!target->IsAlive() ||
                    (target->GetPositionZ() > AlarPolicy::LEDGE_HEIGHT && ai->GetBot()->GetPositionZ() <= AlarPolicy::LEDGE_HEIGHT)))
                    return 0.0f;
            }
            if (name.rfind(BossName(boss), 0) == 0) return 1.0f;
            if (!active) return 1.0f;
            // 2026-11-22 (19:19 pull): running the 140 yd rim between Al'ar platforms dropped
            // Ikpi out of attacker scan range and fired "set non combat state" -> noncombat
            // follow dragged him back down the stairs and shifted him out of Bear Form. Keep
            // living bots in combat for the entire active Tempest Keep boss fight.
            if (name == "set non combat state" && !ai->IsStateActive(BotState::BOT_STATE_DEAD)) return 0.0f;
            if (name == "set combat state" || name.rfind("disable ", 0) == 0) return 1.0f;
            if (name == "follow" || name == "select new target" || name == "tank assist" || name == "dps assist" ||
                dynamic_cast<AttackAction*>(action)) return 0.0f;
            // The strategy places this bot: generic chase / reach / flee movement stays off.
            if ((moving || owns || voidReaverMoving) && (dynamic_cast<MovementAction*>(action) || IsChargeSpell(name))) return 0.0f;
            // In noncombat (e.g. momentary tick after battle-rez), prevent form-dropping heals.
            if (ai->IsStateActive(BotState::BOT_STATE_NON_COMBAT) && name == "caster form") return 0.0f;
            if (alarFloor && name == "raid misdirection") return 0.0f;
            if (alarMdPending)
            {
                Unit* target = cast ? action->GetTarget() : nullptr;
                if (name == "melee" || (target && sServerFacade.IsHostileTo(ai->GetBot(), target))) return 0.0f;
            }
            // 2026-12-01 (21:37 pull): never send melee pets onto Longbow (0..8 yd threat wipe) or Capernian.
            if (boss == Boss::Kaelthas && (name == "hunter pet attack" || name == "pet attack"))
            {
                Unit* petTarget = AI_VALUE(Unit*, "current target");
                if (petTarget && (petTarget->GetEntry() == KaelthasPolicy::NPC_LONGBOW ||
                    petTarget->GetEntry() == KaelthasPolicy::NPC_CAPERNIAN))
                    return 0.0f;
            }
            // 2026-12-01 (16:16 pull): Thaladred's fixate target runs; no melee, no wand.
            if (boss == Boss::Kaelthas && (name == "melee" || name == "shoot") && KaelKiter(ai->GetBot())) return 0.0f;
            if (name == "melee") return AllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (cast)
            {
                std::string spellName = name;
                size_t const suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(
                    ai->GetAiObjectContext()->GetValue<uint32>("spell id", spellName)->Get());
                if (!AllowsSpell(ai, spell, action->GetTarget())) return 0.0f;
            }
            return 1.0f;
        }
    private:
        // One encounter read per engine tick, not one per candidate action.
        void Refresh()
        {
            uint32 const now = WorldTimer::getMSTime();
            if (stamp && WorldTimer::getMSTimeDiff(stamp, now) < 100) return;
            stamp = now;
            Encounter const fight = GetEncounter(ai, boss);
            active = fight.active;
            alarFloor = false;
            alarMdPending = false;
            voidReaverMoving = active && boss == Boss::VoidReaver && VoidReaverMoving(ai);
            if (!active) return;
            alarFloor = boss == Boss::Alar &&
                (fight.alarPhase == AlarPolicy::Phase::Two || fight.alarPhase == AlarPolicy::Phase::DiveBomb);
            Player* bot = ai->GetBot();
            auto const state = ai->GetAiObjectContext()->GetValue<TempestKeepState>("tempest keep state")->Get();
            alarMdPending = alarFloor && state.alarMdEmber && bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION);
            bool const noRoute = state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, now) < 1200;
            moving = state.lastMove && (sServerFacade.isMoving(bot) || Falling(bot)) &&
                WorldTimer::getMSTimeDiff(state.lastMove, now) < 9000;
            // Before: owns = !noRoute && OwnsMovement(ai, fight);
            // Before: escaping = boss == Boss::Alar && ((Urgent(ai, fight) && !noRoute) || (moving && state.urgentMove));
            owns = (!noRoute || boss == Boss::VoidReaver) && OwnsMovement(ai, fight);
            bool const canDodge = boss == Boss::Alar || (boss == Boss::VoidReaver && ai->CanMove() && !Falling(bot));
            escaping = (boss == Boss::Alar || boss == Boss::VoidReaver) &&
                ((canDodge && Urgent(ai, fight) && !noRoute) || (moving && state.urgentMove));
            if (boss == Boss::Solarian && bot->HasAura(SolarianPolicy::SPELL_WRATH))
            {
                MovementGeneratorType const motion = bot->GetMotionMaster()->GetCurrentMovementGeneratorType();
                bool const runningOut = state.urgentMove && !bot->movespline->Finalized() &&
                    (motion == PATH_MOTION_TYPE || motion == POINT_MOTION_TYPE);
                escaping = ai->CanMove() && !Falling(bot) && (runningOut || (!noRoute && Urgent(ai, fight)));
            }
        }
        Boss const boss;
        uint32 stamp = 0;
        bool active = false, moving = false, owns = false, escaping = false, alarFloor = false;
        bool voidReaverMoving = false, alarMdPending = false;
    };
}

void TempestKeepFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
    InitReactionTriggers(triggers);
    switch (kind)
    {
        case Boss::Alar:
            triggers.push_back(new TriggerNode("alar coordinate", NextAction::array(0,
                new NextAction("alar coordinate", 108.0f), new NextAction("alar position", 95.0f),
                new NextAction("alar shadow bolt", 8.0f), new NextAction("alar frostbolt", 8.0f), nullptr)));
            break;
        case Boss::VoidReaver:
            // Before: coordinate 108, position 95. Prioritize spreading when the pull starts.
            triggers.push_back(new TriggerNode("void reaver coordinate", NextAction::array(0,
                new NextAction("void reaver coordinate", 108.0f), new NextAction("void reaver position", 109.0f), nullptr)));
            break;
        case Boss::Solarian:
            triggers.push_back(new TriggerNode("solarian coordinate", NextAction::array(0,
                new NextAction("solarian coordinate", 108.0f), new NextAction("solarian position", 95.0f), nullptr)));
            switch (ai->GetBot()->getClass())
            {
                case CLASS_PRIEST:
                    triggers.push_back(new TriggerNode("solarian heal triage", NextAction::array(0,
                        new NextAction("flash heal on party", 104.0f), nullptr)));
                    break;
                case CLASS_PALADIN:
                    triggers.push_back(new TriggerNode("solarian heal triage", NextAction::array(0,
                        new NextAction("holy shock on party", 105.0f), new NextAction("flash of light on party", 104.0f), nullptr)));
                    break;
                case CLASS_SHAMAN:
                    triggers.push_back(new TriggerNode("solarian heal triage", NextAction::array(0,
                        new NextAction("lesser healing wave on party", 104.0f), nullptr)));
                    break;
                case CLASS_DRUID:
                    triggers.push_back(new TriggerNode("solarian heal triage", NextAction::array(0,
                        new NextAction("swiftmend on party", 105.0f), new NextAction("regrowth on party", 104.0f), nullptr)));
                    break;
                default: break;
            }
            break;
        case Boss::Kaelthas:
            triggers.push_back(new TriggerNode("kaelthas coordinate", NextAction::array(0,
                new NextAction("kaelthas coordinate", 108.0f), new NextAction("kaelthas position", 95.0f), nullptr)));
            // 2026-12-01: Capernian's warlock tank and the legendary weapons.
            if (ai->GetBot()->getClass() == CLASS_WARLOCK)
                triggers.push_back(new TriggerNode("kaelthas capernian tank", NextAction::array(0,
                    new NextAction("kaelthas capernian tank", 107.0f), nullptr)));
            triggers.push_back(new TriggerNode("kaelthas weapon combat", NextAction::array(0,
                new NextAction("kaelthas weapon combat", 104.0f), nullptr)));
            triggers.push_back(new TriggerNode("kaelthas weapons", NextAction::array(0,
                new NextAction("kaelthas weapons", 106.0f), nullptr)));
            // 2026-12-01 (later): legendary on-use effects; above the interrupt (125) so the
            // Bulwark barrier lands inside Kael's 4 s Pyroblast.
            triggers.push_back(new TriggerNode("kaelthas weapon use", NextAction::array(0,
                new NextAction("kaelthas weapon use", 126.0f), nullptr)));
            break;
        default:
            break;
    }
}

void TempestKeepFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    switch (kind)
    {
        case Boss::Alar:
            triggers.push_back(new TriggerNode("end alar fight",
                NextAction::array(0, new NextAction("disable alar fight strategy", 110.0f), nullptr)));
            break;
        case Boss::VoidReaver:
            triggers.push_back(new TriggerNode("end void reaver fight",
                NextAction::array(0, new NextAction("disable void reaver fight strategy", 110.0f), nullptr)));
            break;
        case Boss::Solarian:
            triggers.push_back(new TriggerNode("end solarian fight",
                NextAction::array(0, new NextAction("disable solarian fight strategy", 110.0f), nullptr)));
            break;
        case Boss::Kaelthas:
            triggers.push_back(new TriggerNode("end kaelthas fight",
                NextAction::array(0, new NextAction("disable kaelthas fight strategy", 110.0f), nullptr)));
            // 2026-12-01: the stored weapons go back on before the strategy switches off.
            triggers.push_back(new TriggerNode("kaelthas restore weapons",
                NextAction::array(0, new NextAction("kaelthas restore weapons", 111.0f), nullptr)));
            break;
        default:
            break;
    }
}

void TempestKeepFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    switch (kind)
    {
        case Boss::Alar:
            triggers.push_back(new TriggerNode("alar escape", NextAction::array(0, new NextAction("alar escape", 120.0f), nullptr)));
            break;
        case Boss::VoidReaver:
            triggers.push_back(new TriggerNode("void reaver escape", NextAction::array(0, new NextAction("void reaver escape", 120.0f), nullptr)));
            break;
        case Boss::Solarian:
            triggers.push_back(new TriggerNode("solarian interrupt", NextAction::array(0, new NextAction("solarian interrupt", 125.0f), nullptr)));
            triggers.push_back(new TriggerNode("solarian escape", NextAction::array(0, new NextAction("solarian escape", 120.0f), nullptr)));
            triggers.push_back(new TriggerNode("solarian missile rescue", NextAction::array(0,
                new NextAction("solarian missile rescue", 119.0f), nullptr)));
            break;
        case Boss::Kaelthas:
            triggers.push_back(new TriggerNode("kaelthas interrupt", NextAction::array(0, new NextAction("kaelthas interrupt", 125.0f), nullptr)));
            triggers.push_back(new TriggerNode("kaelthas escape", NextAction::array(0, new NextAction("kaelthas escape", 120.0f), nullptr)));
            break;
        default:
            break;
    }
}

void TempestKeepFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void TempestKeepFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new TempestKeepControlMultiplier(ai, kind));
}
void TempestKeepFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void TempestKeepFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

bool TempestKeepTrigger::IsActive()
{
    Encounter const fight = GetEncounter(ai, boss);
    switch (kind)
    {
        case Start: return fight.active && !ai->HasStrategy(BossName(boss), BotState::BOT_STATE_COMBAT);
        // Before (2026-12-01): case End: return !fight.active;
        // Kael'thas: the strategy stays on until the stored weapons are back on.
        case End: return !fight.active && !(boss == Boss::Kaelthas && KaelWeaponsStored(bot));
        case CapernianTank: return fight.active && CapernianSearingPain(ai, fight) != nullptr;
        case Weapons: return fight.active && KaelWeaponWork(ai, fight);
        case RestoreWeapons: return !fight.active && bot->IsAlive() && KaelWeaponsStored(bot);
        case WeaponUse: return fight.active && KaelWeaponUseWork(ai, fight);
        case WeaponCombat: return fight.active && KaelWeaponCombatWork(ai, fight);
        case Coordinate: return fight.active;
        case Escape: return fight.active && Urgent(ai, fight);
        case HealTriage:
            return fight.active && ai->IsHeal(bot) && !Urgent(ai, fight) &&
                SolarianHealingPriority(fight, AI_VALUE(Unit*, "party member to heal")).tier >= SolarianPolicy::URGENT_HEAL_TIER;
        case MissileRescue: return fight.active && fight.missileTicks && ai->IsHeal(bot);
        case Interrupt:
        {
            if (!fight.active) return false;
            Unit* target = nullptr;
            // Before (2026-12-01): return !GetInterrupt(ai, fight, target).empty() || GetFearWard(ai, fight);
            return !GetInterrupt(ai, fight, target).empty() || GetFearWard(ai, fight) || GetTremor(ai, fight) ||
                GetRestoreEarthTotem(ai, fight) != nullptr;
        }
    }
    return false;
}

bool TempestKeepChangeAction::Execute(Event& event)
{
    if (!enable)
    {
        context->GetValue<TempestKeepState>("tempest keep state")->Reset();
        context->GetValue<Unit*>("tank target")->Reset();
        context->GetValue<Unit*>("dps target")->Reset();
        BossCombatStay::Restore(ai, BossName(boss));
        return ChangeAllStrategyAction::Execute(event);
    }
    Encounter const fight = GetEncounter(ai, boss);
    BossCombatStay::Suspend(ai, BossName(boss), fight.boss); // 2026-11-28: pre-pull `stay`
    std::string tanks;
    for (size_t i = 0; i < fight.tanks.size(); ++i)
        tanks += (i ? "," : "") + PlayerName(fight.tanks[i]);
    GroupBotTrace::LogReason(ai, BossName(boss), "strategy_enabled", fight.boss, "tanks=" + (tanks.empty() ? std::string("none") : tanks));
    return ChangeAllStrategyAction::Execute(event);
}

bool TempestKeepCoordinateAction::isUseful()
{
    Encounter const fight = GetEncounter(ai, boss);
    if (!fight.active) return false;
    std::string taunt;
    if (GetTaunt(ai, fight, taunt) || AlarSupport(ai, fight, false)) return true;
    if (boss == Boss::Alar && bot->getClass() == CLASS_HUNTER &&
        context->GetValue<TempestKeepState>("tempest keep state")->Get().alarMdEmber) return false;
    Unit* target = TempestKeep::GetTarget(ai, fight);
    Unit* petVictim = bot->GetPet() ? bot->GetPet()->GetVictim() : nullptr;
    if (target) return target != AI_VALUE(Unit*, "current target") || target != bot->GetVictim() ||
        (petVictim && petVictim != target);
    return bot->GetVictim() || petVictim || AI_VALUE(Unit*, "current target");
}

bool TempestKeepCoordinateAction::Execute(Event& event)
{
    Encounter const fight = GetEncounter(ai, boss);
    if (!fight.active) return false;
    std::string taunt;
    if (Unit* target = GetTaunt(ai, fight, taunt))
        if (ai->CastSpell(taunt, target))
        {
            GroupBotTrace::LogReason(ai, BossName(boss), "taunt", target, "spell=" + taunt);
            return true;
        }
    if (AlarSupport(ai, fight, true)) return true;
    Unit* target = TempestKeep::GetTarget(ai, fight);
    if (!target)
    {
        // Nothing this bot may hit right now (threat hold, rebirth, split, platform wait).
        if (boss == Boss::VoidReaver && !AllowsAttack(ai, fight.boss))
            GroupBotTrace::LogReason(ai, BossName(boss), "threat_hold", fight.boss);
        Karazhan::StopAttumenDamage(ai, true);
        return true;
    }
    bool const success = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    if (success)
        GroupBotTrace::LogReason(ai, BossName(boss), target == fight.boss ? "boss_focus" : "add_focus", target);
    return success;
}

bool AlarCasterFillerAction::isUseful()
{
    Player* bot = ai->GetBot();
    if (!bot || bot->getClass() != casterClass || !GetSpellID()) return false;
    Unit* target = GetTarget();
    if (!target || target->GetEntry() != AlarPolicy::NPC_ALAR) return false;
    Encounter const fight = GetEncounter(ai, Boss::Alar);
    return fight.active && target == fight.boss &&
        !Urgent(ai, fight) && AllowsAttack(ai, target) && CastSpellAction::isUseful();
}

bool TempestKeepMoveAction::isUseful()
{
    Encounter const fight = GetEncounter(ai, boss);
    if (!fight.active || !ai->CanMove()) return false;
    // 18:19 pull: the drop and the refuge move restarted each other mid-fall (each saw the
    // falling bot as idle) and froze Cish, Welilan, Knumocke, Poison, Hemo at z ~14.
    if (Falling(bot)) return false;
    if (urgent != Urgent(ai, fight) || !NeedsPosition(ai, fight)) return false;
    auto const state = context->GetValue<TempestKeepState>("tempest keep state")->Get();
    uint32 const now = WorldTimer::getMSTime();
    // Before: if (state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, now) < 1200) return false;
    // A held ring return should never delay a new emergency dodge for 1.2 s.
    uint32 const retry = urgent && (boss == Boss::VoidReaver || boss == Boss::Solarian) ? 300u : 1200u;
    if (state.lastNoPath && WorldTimer::getMSTimeDiff(state.lastNoPath, now) < retry) return false;
    if (boss == Boss::VoidReaver && !urgent && state.urgentMove && !bot->movespline->Finalized()) return false;
    if (!urgent && bot->IsNonMeleeSpellCasted(false, false, true)) return false;
    if (!state.lastMove || !sServerFacade.isMoving(bot)) return true;
    uint32 const age = WorldTimer::getMSTimeDiff(state.lastMove, now);
    // Before: if (urgent) return age >= 700u;
    if (urgent) return age >= (boss == Boss::VoidReaver ? 300u : 700u);
    // React immediately when the assigned spot changes (e.g. Flame Quills ends -> climb ramp
    // to platform 0/3), and avoid stopping/restarting an active walk to the same spot every 2 s.
    if (DestinationMoved(ai, fight, state)) return true;
    MovementGeneratorType const motion = bot->GetMotionMaster()->GetCurrentMovementGeneratorType();
    if (motion != PATH_MOTION_TYPE && motion != POINT_MOTION_TYPE) return age >= 1000u;
    return age >= 6000u;
}

bool TempestKeepMoveAction::Execute(Event&)
{
    Encounter const fight = GetEncounter(ai, boss);
    if (!fight.active) return false;
    auto* value = context->GetValue<TempestKeepState>("tempest keep state");
    uint32 const now = WorldTimer::getMSTime();
    std::vector<G3D::Vector3> route;
    char const* reason = "position";
    // Left hanging in the air (bot or pet): drop straight down first.
    if (fight.kind == Boss::Alar)
    {
        Pet* pet = bot->GetPet();
        bool const self = Floating(bot), pets = pet && Floating(pet);
        if (self || pets)
        {
            if (self)
            {
                bot->GetMotionMaster()->Clear();
                if (fight.alarPhase == AlarPolicy::Phase::Quills && FindRoute(ai, fight, route, reason) && !route.empty())
                {
                    G3D::Vector3 const safe = route.back();
                    bot->GetMotionMaster()->MoveFallTo(safe.x, safe.y, safe.z);
                }
                else
                    bot->GetMotionMaster()->MoveFall();
            }
            if (pets) pet->GetMotionMaster()->MoveFall();
            TempestKeepState state = value->Get();
            state.lastMove = now;
            state.lastNoPath = 0;
            value->Set(state);
            GroupBotTrace::LogReason(ai, BossName(boss), "mid_air_fall", nullptr,
                std::string("self=") + (self ? "1" : "0") + ";pet=" + (pets ? "1" : "0") +
                ";z=" + std::to_string(bot->GetPositionZ()));
            return true;
        }
        // A pet on a ledge in the quills while its owner is already on the floor.
        if (PetInQuills(fight, pet) && bot->GetPositionZ() <= AlarPolicy::LEDGE_HEIGHT)
        {
            float px, py, pz;
            PetQuillsDrop(pet, px, py, pz);
            pet->GetMotionMaster()->MoveFallTo(px, py, pz);
            GroupBotTrace::LogReason(ai, BossName(boss), "pet_quills_drop", nullptr, "pet=" + std::string(pet->GetName()) +
                ";x=" + std::to_string(px) + ";y=" + std::to_string(py));
            return true;
        }
    }
    if (!FindRoute(ai, fight, route, reason) || route.empty())
    {
        TempestKeepState state = value->Get();
        state.lastNoPath = now;
        value->Set(state);
        // Before: GroupBotTrace::LogReason(ai, BossName(boss), urgent ? "escape_no_route" : "position_no_route");
        if (std::strcmp(reason, "orb_return_hold") == 0 || std::strcmp(reason, "orb_dodge_continue") == 0)
            GroupBotTrace::LogReason(ai, BossName(boss), reason);
        else
            GroupBotTrace::LogReason(ai, BossName(boss), urgent ? "escape_no_route" : "position_no_route");
        return false;
    }
    if (urgent)
    {
        ai->InterruptSpell(false);
        // Before: Karazhan::StopAttumenDamage(ai, false);
        // Orb dodges move the player. Their pets can keep fighting under the existing threat gate.
        // Before (2026-12-01): if (boss != Boss::VoidReaver) Karazhan::StopAttumenDamage(ai, false);
        // The Thaladred kite keeps its instants and its pet's attack (16:16 pull).
        if (boss != Boss::VoidReaver && std::strcmp(reason, "thaladred_kite") != 0) Karazhan::StopAttumenDamage(ai, false);
    }
    G3D::Vector3 const destination = route.back();
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    bool const native = route.size() < 2;
    // Kael'thas Gravity Lapse: the bot flies (aura 39432), the path must too.
    bool const flying = bot->HasAura(KaelthasPolicy::SPELL_GRAVITY_LAPSE_FLY);
    // 2026-11-22: the Flame Quills ledge drop was a straight 2-point run path down
    // ~20 yd: bots slid down slowly with jagged height corrections and several stalled
    // in mid-air inside the quill radius (16:49-16:54: Hemo, Kinarin, Knumocke, Ikpi
    // killed at z 3-10). A falling spline drops them with gravity (~1.5 s for 20 yd)
    // while it carries them out to the floor spot.
    bool fell = false;
    // Before (2026-11-22): if (std::strcmp(reason, "quills_drop") == 0 && route.size() >= 2)
    // 2026-11-23: a phase 2 ledge bot (healer over a corpse on the platform 1 ledge) falls the same way.
    // 2026-11-23 second pass: and a ledge bot leaving his phase 1 Ember Blast ("blast_drop").
    if ((std::strcmp(reason, "quills_drop") == 0 || std::strcmp(reason, "phase2_ledge_drop") == 0 ||
        std::strcmp(reason, "blast_drop") == 0) && route.size() >= 2)
    {
        // 17:35 pull: a raw spline is not "moving" for isMoving (no movement generator), so
        // the drop logged position_move_failed, set lastNoPath, released the control and a
        // healer chase walked the holy paladin along the ledge into the quills. 18:19: a raw
        // spline was also cut by the next move mid-fall. MoveFallTo is a real generator.
        bot->GetMotionMaster()->MoveFallTo(destination.x, destination.y, destination.z);
        fell = Falling(bot);
        // Pets cannot path off the ledge in time (they took the ramps and died in the
        // quills): the pet jumps down beside its owner.
        Pet* pet = bot->GetPet();
        if (pet && pet->IsAlive() && pet->GetPositionZ() > AlarPolicy::LEDGE_HEIGHT &&
            pet->GetDistance(bot) < 30.0f)
        {
            float const a = bot->GetAngle(destination.x, destination.y) + M_PI_F / 2.0f;
            pet->GetMotionMaster()->MoveFallTo(destination.x + 2.0f * std::cos(a), destination.y + 2.0f * std::sin(a), destination.z);
            GroupBotTrace::LogReason(ai, BossName(boss), "pet_quills_drop", nullptr, "pet=" + std::string(pet->GetName()));
        }
    }
    else if (native)
        bot->GetMotionMaster()->MovePoint(0, destination.x, destination.y, destination.z, FORCED_MOVEMENT_RUN, true);
    else
        bot->GetMotionMaster()->MovePath(route, FORCED_MOVEMENT_RUN, flying, false);
    bool const moved = fell || sServerFacade.isMoving(bot);
    TempestKeepState state = value->Get();
    if (moved)
    {
        state.lastMove = now;
        state.moveX = destination.x;
        state.moveY = destination.y;
        state.urgentMove = urgent;
    }
    state.lastNoPath = moved ? 0 : now;
    value->Set(state);
    GroupBotTrace::LogReason(ai, BossName(boss), moved ? reason : "position_move_failed", nullptr,
        "x=" + std::to_string(destination.x) + ";y=" + std::to_string(destination.y) + ";z=" + std::to_string(destination.z) +
        (native ? ";native=1" : "") + (urgent ? ";urgent=1" : ""));
    return moved;
}

bool TempestKeepInterruptAction::Execute(Event&)
{
    Encounter const fight = GetEncounter(ai, boss);
    if (!fight.active) return false;
    Unit* target = nullptr;
    std::string const spell = GetInterrupt(ai, fight, target);
    if (!spell.empty() && target)
    {
        ai->InterruptSpell(false);
        bool const cast = ai->CastSpell(spell, target);
        GroupBotTrace::LogReason(ai, BossName(boss), cast ? "interrupt" : "interrupt_failed", target, "spell=" + spell);
        if (cast) return true;
    }
    if (Unit* tank = GetFearWard(ai, fight))
    {
        bool const cast = ai->CastSpell("fear ward", tank);
        GroupBotTrace::LogReason(ai, BossName(boss), cast ? "fear_ward" : "fear_ward_failed", tank);
        return cast;
    }
    // 2026-12-01: Lord Sanguinar's Bellowing Roar: pre-emptive Tremor Totem overrides Earth
    // totem before Roar, and restores the prior Earth totem during the safe window.
    if (GetTremor(ai, fight))
    {
        RecordPreviousEarthTotem(ai);
        bool const cast = ai->CastSpell("tremor totem", bot);
        GroupBotTrace::LogReason(ai, BossName(boss), cast ? "tremor_totem" : "tremor_totem_failed", fight.sanguinar);
        return cast;
    }
    if (char const* restore = GetRestoreEarthTotem(ai, fight))
    {
        bool const cast = ai->CastSpell(restore, bot);
        if (cast) ClearRestoredEarthTotem(ai);
        GroupBotTrace::LogReason(ai, BossName(boss), cast ? "earth_totem_restore" : "earth_totem_restore_failed",
            fight.sanguinar, std::string("totem=") + restore);
        return cast;
    }
    return false;
}

bool KaelthasDutyAction::isUseful()
{
    Encounter const fight = GetEncounter(ai, Boss::Kaelthas);
    switch (duty)
    {
        case CapernianTank: return fight.active && CapernianSearingPain(ai, fight) != nullptr;
        case Weapons: return fight.active && KaelWeaponWork(ai, fight);
        case RestoreWeapons: return !fight.active && KaelWeaponsStored(bot);
        case WeaponUse: return fight.active && KaelWeaponUseWork(ai, fight);
        case WeaponCombat: return fight.active && KaelWeaponCombatWork(ai, fight);
    }
    return false;
}

bool KaelthasDutyAction::Execute(Event&)
{
    Encounter const fight = GetEncounter(ai, Boss::Kaelthas);
    switch (duty)
    {
        case CapernianTank:
        {
            Unit* capernian = CapernianSearingPain(ai, fight);
            if (!capernian) return false;
            bool const cast = ai->CastSpell("searing pain", capernian);
            GroupBotTrace::LogReason(ai, "kaelthas", cast ? "capernian_searing_pain" : "capernian_searing_pain_failed", capernian,
                std::string("victim=") + (capernian->GetVictim() ? capernian->GetVictim()->GetName() : "none") +
                ";settled=" + (fight.capernianSettled ? "1" : "0"));
            return cast;
        }
        case Weapons: return KaelWeaponAct(ai, fight);
        case WeaponUse: return KaelWeaponUseAct(ai, fight);
        case WeaponCombat: return KaelWeaponCombatAct(ai, fight);
        case RestoreWeapons:
            if (fight.active) return false;
            KaelRestoreWeapons(ai);
            return true;
    }
    return false;
}

bool SolarianMissileRescueAction::isUseful()
{
    return GetMissileRescue(ai).spell != nullptr;
}

bool SolarianMissileRescueAction::Execute(Event&)
{
    MissileRescue const rescue = GetMissileRescue(ai);
    if (!rescue.spell) return false;
    bool const cast = ai->CastSpell(rescue.spell, rescue.target);
    GroupBotTrace::LogReason(ai, "solarian", cast ? "missile_rescue" : "missile_rescue_failed", rescue.target,
        std::string("spell=") + rescue.spell + ";ticks_left=" + std::to_string(rescue.ticks) +
        ";deadline_ms=" + std::to_string(rescue.deadline) + ";hp=" + std::to_string(rescue.target->GetHealth()));
    return cast;
}

// ---- Al'ar pre-pull staging (2026-11-22) -------------------------------------
namespace
{
    class AlarPrepullMultiplier : public Multiplier
    {
    public:
        AlarPrepullMultiplier(PlayerbotAI* ai) : Multiplier(ai, "alar prepull") {}
        float GetValue(Action* action) override
        {
            if (!action) return 1.0f;
            std::string const& name = action->getName();
            // Only the selected puller skips rest. Other staged bots can still recover mana.
            if ((name == "drink" || name == "food") && AlarPrepullAttackTarget(ai)) return 0.0f;
            // 2026-11-30: an armed pullhunter must still run its "pullhunter retry" (a MovementAction).
            if (name == "alar prepull position" || name == "alar prepull attack" || name == "pullhunter retry" ||
                !AlarPrepullHolding(ai)) return 1.0f;
            // Holding: nothing walks the bot off its spot and nothing starts the fight early.
            return dynamic_cast<MovementAction*>(action) || name == "follow" || name == "attack anything" ||
                name == "dps assist" || name == "tank assist" || name == "select new target" || name == "pull my target" ? 0.0f : 1.0f;
        }
    };
}

NextAction** AlarPrepullStrategy::GetDefaultNonCombatActions()
{
    return NextAction::array(0, new NextAction("alar prepull attack", 115.0f),
        new NextAction("alar prepull position", 110.0f), nullptr);
}
void AlarPrepullStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new AlarPrepullMultiplier(ai));
}
bool AlarPrepullPositionAction::isUseful() { return AlarNeedsPrepullPosition(ai); }
bool AlarPrepullPositionAction::Execute(Event&) { return AlarPrepullPosition(ai); }
namespace
{
    // Ranged pull (2026-11-22): wait on the pull spot until he flies into range,
    // Misdirection on the point 0 tank as he approaches, then shoot.
    AlarPolicy::PullStep PullStepFor(PlayerbotAI* ai, Unit* boss, Player* tank0)
    {
        Player* bot = ai->GetBot();
        bool const hunter = bot->getClass() == CLASS_HUNTER;
        bool const misdirectUsable = hunter && tank0 && tank0->IsAlive() &&
            bot->HasSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION) && bot->IsSpellReady(RaidMisdirectionPolicy::SPELL_MISDIRECTION) &&
            !bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) && !tank0->HasAura(RaidMisdirectionPolicy::SPELL_ON_TANK) &&
            bot->IsWithinDistInMap(tank0, RaidMisdirectionPolicy::RANGE) && bot->IsWithinLOSInMap(tank0);
        // 16:18 test: the hunter fired from the stairs on its way up (out of the window it
        // was walking through) and never again. Act only from the pull spot.
        auto const plan = ai->GetAiObjectContext()->GetValue<TempestKeep::AlarPrepull>("alar prepull")->Get();
        bool const arrived = plan.hasSpot && bot->GetDistance(plan.x, plan.y, plan.z) <= AlarPolicy::PREPULL_ARRIVED + 1.0f &&
            !sServerFacade.isMoving(bot);
        return AlarPolicy::NextPullStep(hunter, bot->GetDistance(boss), bot->IsWithinLOSInMap(boss), misdirectUsable, arrived);
    }
}
bool AlarPrepullAttackAction::isUseful()
{
    Player* tank0 = nullptr;
    Unit* target = AlarPrepullAttackTarget(ai, &tank0);
    // No "victim != target" gate: a refused or missed attempt leaves him as the victim
    // without starting the fight, and the next pass must try again (16:19 test).
    return target && !bot->IsInCombat() && PullStepFor(ai, target, tank0) != AlarPolicy::PullStep::Wait;
}
bool AlarPrepullAttackAction::Execute(Event& event)
{
    Player* tank0 = nullptr;
    Unit* target = AlarPrepullAttackTarget(ai, &tank0);
    if (!target) return false;
    AlarPolicy::PullStep const step = PullStepFor(ai, target, tank0);
    std::string const distance = "distance=" + std::to_string(bot->GetDistance(target));
    if (step == AlarPolicy::PullStep::Misdirect)
    {
        bool const cast = ai->CastSpell(RaidMisdirectionPolicy::SPELL_MISDIRECTION, tank0);
        GroupBotTrace::LogCcGate(ai, "alar_prepull", std::string(cast ? "result=misdirection;" : "result=misdirection_failed;") + distance);
        if (cast) SetDuration(sPlayerbotAIConfig.reactDelay);
        return cast;
    }
    if (step != AlarPolicy::PullStep::Shoot) return false;
    bool shot = false;
    if (bot->getClass() == CLASS_HUNTER)
    {
        // An instant shot starts the fight on the spot; Auto Shot follows from the rotation.
        shot = ai->CastSpell("arcane shot", target);
        if (!shot && !bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL)) shot = ai->CastSpell("auto shot", target);
        // A rejected shot or a pending Auto Shot must not fall through to a melee chase.
        SetDuration(sPlayerbotAIConfig.reactDelay);
        if (shot)
            GroupBotTrace::LogCcGate(ai, "alar_prepull", "result=attack;" + distance + ";shot=1;misdirection=" +
                (bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) ? std::string("1") : std::string("0")));
        return true;
    }
    bool const result = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target) || shot;
    GroupBotTrace::LogCcGate(ai, "alar_prepull", std::string(result ? "result=attack;" : "result=attack_refused;") +
        distance + ";shot=" + (shot ? "1" : "0") + ";misdirection=" + (bot->HasAura(RaidMisdirectionPolicy::SPELL_MISDIRECTION) ? "1" : "0"));
    return result;
}
