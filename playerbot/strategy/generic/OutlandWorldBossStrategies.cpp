#include "playerbot/playerbot.h"
#include "OutlandWorldBossStrategies.h"
#include "OutlandWorldBossHelpers.h"
#include "KarazhanDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "BossCombatStay.h"
#include "playerbot/ServerFacade.h"
#include "Spells/SpellMgr.h"

using namespace ai;
using namespace ai::OutlandWorldBoss;

namespace
{
    bool IsChargeSpell(std::string const& name)
    {
        return name == "charge" || name == "intercept" || name == "feral charge" || name == "feral charge - bear";
    }

    // Keeps generic play from undoing the encounter: owns boss targeting, keeps
    // support out of melee/Overrun range, freezes ordinary movement during a
    // committed escape, holds a marked bot away from Doomwalker and stops a dead
    // marked bot from standing up inside the Mark of Death pulse.
    class WorldBossControlMultiplier : public Multiplier
    {
    public:
        WorldBossControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "world boss control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action) return 1.0f;
            std::string const name = action->getName();
            // Before (2026-11-01): a `cast` order during a committed escape scored 0 and was lost.
            if (name.rfind("world boss ", 0) == 0 || name == "kazzak dispel" || name == "cast" ||
                name == "disable doomwalker fight strategy" || name == "disable kazzak fight strategy") return 1.0f;
            if (!bot->IsAlive())
            {
                if ((name == "revive from corpse" || name == "self resurrect" || name == "accept resurrect") &&
                    MarkOfDeathReviveUnsafe(ai, name))
                {
                    GroupBotTrace::LogReason(ai, "doomwalker|" + name, "mark_of_death_revive_inside_100yd");
                    return 0.0f;
                }
                return 1.0f;
            }
            WorldBossEncounter const fight = GetWorldBossEncounter(ai);
            bool const doomwalker = fight.active && fight.entry == NPC_DOOMWALKER;
            // Marked by Doomwalker: stay out of the fight entirely while he is engaged.
            // Before (2026-10-27 08:51 pull): (doomwalker || MarkOfDeathDanger(ai)) only, so a marked
            // bot followed the leader up to him before the pull and could not get out after aggro.
            if (bot->HasAura(SPELL_MARK_OF_DEATH_PLAYER) && (doomwalker || MarkOfDeathDanger(ai) || MarkOfDeathHold(ai)))
            {
                if (dynamic_cast<MovementAction*>(action) || dynamic_cast<AttackAction*>(action) || name == "follow" ||
                    name == "tank assist" || name == "dps assist" || name == "attack anything" || name == "select new target" ||
                    IsChargeSpell(name)) return 0.0f;
            }
            if (!fight.active) return 1.0f;
            // Kazzak out of combat: only the Enrage run-out and hold apply there.
            if (!doomwalker && ai->GetState() != BotState::BOT_STATE_COMBAT && ai->GetState() != BotState::BOT_STATE_REACTION &&
                !KazzakVolleyHold(ai) && !EscapeMoving(ai)) return 1.0f;
            // A committed escape owns the bot until it arrives (bounded by EscapeMoving).
            if (EscapeMoving(ai)) return 0.0f;
            // Nothing runs into the path of a running Doomwalker.
            if (fight.charging && IsChargeSpell(name)) return 0.0f;
            // Blink goes 20 yd along the facing, i.e. into the boss the bot is casting at.
            if (name == "blink" && BlinkUnsafe(ai))
            {
                GroupBotTrace::LogReason(ai, std::string(doomwalker ? "doomwalker|" : "kazzak|") + name, "blink_toward_boss", fight.boss);
                return 0.0f;
            }
            // Pulls 2026-10-27 09:07/09:11 (Doomwalker, 69 runs) and 2026-11-01 (Kazzak, 60 runs, 19 by
            // tanks): the generic "enemy too close for melee" back-off fights the positions and turns
            // the boss. Both have huge combat reach, so standing inside the model is normal.
            if (name == "move out of enemy contact") return 0.0f;
            // 2026-11-26 (Doomwalker 20:20 pull): 19 bots spent 298 snapshot-seconds channeling First Aid
            // bandages (triggered directly and as `healing potion`'s alternative), freezing healers/tanks/DPS
            // for 8-10 s mid-Earthquake and mid-Overrun (Knumocke bandaging at 31 yd right before death).
            if (name == "use bandage") return 0.0f;
            // Pulls 15:02-15:12 (Kazzak Thunderclap) and 15:24-15:30 (Doomwalker Earthquake / Aura of Death):
            // `avoid aoe` ran `flee` at emergency relevance in the reaction engine (leaving no decision
            // record), and the tank being hit dragged the boss up the cliff wall / around the hill.
            if (name == "flee" && (doomwalker || PlayerbotAI::IsTank(bot) || bot->GetHealthPercent() > 35.0f)) return 0.0f;
            // The tank he is hitting is his anchor: only closing back into melee moves it.
            if (PlayerbotAI::IsTank(bot) && fight.boss->GetVictim() == bot && name != "reach melee" &&
                dynamic_cast<MovementAction*>(action) && !dynamic_cast<AttackAction*>(action)) return 0.0f;
            if (!doomwalker)
            {
                // Kazzak Enrage: an evacuee neither attacks nor walks back in until the
                // aura drops (the escape action is admitted above by name).
                if (KazzakVolleyHold(ai))
                {
                    // Before (2026-11-01 pulls): no attack and no boss spell for any bot in the window.
                    // Now a bot that can hit him from where it stands keeps going, but nothing walks.
                    bool const canAttack = KazzakVolleyCanAttack(ai);
                    bool const attack = name == "melee" || dynamic_cast<AttackAction*>(action) || name == "tank assist" ||
                        name == "dps assist" || name == "attack anything" || name == "select new target";
                    if (attack ? !canAttack : (dynamic_cast<MovementAction*>(action) || name == "follow" || IsChargeSpell(name))) return 0.0f;
                    if (!canAttack && dynamic_cast<CastSpellAction*>(action) && action->GetTarget() == fight.boss) return 0.0f;
                }
                // Pulls 15:02-15:12: Thunderclap's slow counts as an area debuff, so `avoid aoe` ran
                // `flee` at emergency relevance every 10-14 s. It runs in the reaction engine, so it
                // left no decision record, and the tank he was hitting dragged him around the hill.
                if (name == "flee" && (PlayerbotAI::IsTank(bot) || bot->GetHealthPercent() > 35.0f)) return 0.0f;
                // The tank he is hitting is his anchor: only closing back into melee moves it.
                if (PlayerbotAI::IsTank(bot) && fight.boss->GetVictim() == bot && name != "reach melee" &&
                    dynamic_cast<MovementAction*>(action) && !dynamic_cast<AttackAction*>(action)) return 0.0f;
                // Melee coming up the raid side go round the flank, not into Cleave.
                if (KazzakFrontApproach(ai) && (name == "reach melee" || name == "move into melee" || IsChargeSpell(name)))
                {
                    auto const state = context->GetValue<WorldBossState>("world boss state")->Get();
                    if (!state.noSpotUntil || int32(state.noSpotUntil - WorldTimer::getMSTime()) <= 0) return 0.0f;
                }
                // The tank being hit never walks round the boss: it would turn Cleave onto the raid.
                // Before (pull 14:30): the victim only, so Jedut left its far spot after losing him.
                if ((fight.boss->GetVictim() == bot || Karazhan::GetAttumenMainTank(ai) == bot) &&
                    (name == "set behind" || name == "move behind")) return 0.0f;
            }
            else
            {
                // Pull 2026-10-27 08:24: rogues' `set behind` stacked them on one spot behind
                // him (Doomwalker has no frontal) and Lightning Wrath chained through the clump.
                if (name == "set behind" || name == "move behind") return 0.0f;
                // Pull 2026-11-01 15:35:42: the chase behind `reach melee` ends inside his 18 yd
                // reach, so 11 units stood within 10 yd of his centre and Lightning Wrath ran all
                // 10 hops (80846 on Ikpi). They walk to their ring slot instead, unless no spot validates.
                if ((name == "reach melee" || name == "move into melee") && DoomwalkerMeleeOnRing(ai))
                {
                    auto const state = context->GetValue<WorldBossState>("world boss state")->Get();
                    if (!state.noSpotUntil || int32(state.noSpotUntil - WorldTimer::getMSTime()) <= 0) return 0.0f;
                }
                // While he runs an Overrun charge nobody chases him: the run ends 40-50 yd away,
                // the next charge starts from there, and chasers walk into the corridor.
                if (fight.charging && (name == "reach melee" || name == "move into melee" || name == "reach spell")) return 0.0f;
                // 2026-11-26: Hunters fled to 86 yd after Earthquake dropped them under 35% HP.
                if (Support(ai, bot) && name == "flee with pet") return 0.0f;
                // 2026-11-26: Mark of Death (37128) blocks dead players from accepting rez inside
                // 118 yd of Doomwalker, so Rebirth is futile and trapped Sholse in a 20x caster-form loop.
                if (name == "rebirth") return 0.0f;
                // 2026-11-26: With dedicated healers covering the full 360-degree ring, hybrid DPS
                // stay on boss DPS (keeping Shadowform -15% physical DR against Earthquake, Moonkin
                // Form, and melee uptime) instead of running off to off-heal.
                if (!PlayerbotAI::IsHeal(bot) && HasLivingHealer(ai))
                {
                    if (name == "reach party member to heal" || name == "remove shadowform") return 0.0f;
                    if (Support(ai, bot) && bot->getClass() == CLASS_DRUID && name == "caster form" &&
                        bot->GetHealthPercent() >= DoomwalkerPolicy::HYBRID_SELF_HEAL_HP) return 0.0f;
                    if (dynamic_cast<CastHealingSpellAction*>(action))
                    {
                        bool const selfTarget = action->GetTarget() == bot &&
                            name.find(" on party") == std::string::npos && name.find(" on tank") == std::string::npos;
                        if (!DoomwalkerPolicy::HybridHealAllowed(false, true, selfTarget, bot->GetHealthPercent()))
                            return 0.0f;
                    }
                }
                // Walking out of the Overrun pick range or finishing a needed support slot move:
                // a cast-time spell would stop the walk (PlayerbotAI::CastSpell stops movement).
                // Instants and instant HoTs still go out.
                if ((BandExitMoving(ai) || SlotCommitMoving(ai)) && dynamic_cast<CastSpellAction*>(action))
                {
                    std::string spellName = name;
                    auto const suffix = spellName.find(" on party");
                    if (suffix != std::string::npos) spellName.erase(suffix);
                    SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                    bool const castTime = spell && (GetSpellCastTime(spell, bot) > 0 || (IsChanneledSpell(spell) && GetSpellDuration(spell) > 0));
                    Player* mainTank = MainTank(ai);
                    if (DoomwalkerPolicy::BandExitHoldsCast(castTime, PlayerbotAI::IsHeal(bot), mainTank ? mainTank->GetHealthPercent() : 100.0f))
                        return 0.0f;
                }
            }
            // Pull 21:46: Kinarin spent most casts topping off warlock and hunter pets
            // while Kazzak took 35-45% of the tank per swing. Heals go to group players only.
            if (dynamic_cast<CastHealingSpellAction*>(action) && PlayerbotAI::IsHeal(bot) && !HealTargetAllowed(ai, action->GetTarget()))
                return 0.0f;
            bool const support = Support(ai, bot);
            // MeleeAction inherits AttackAction; admit it before the generic attack block.
            if (name == "melee") return AllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "attack anything" || name == "select new target") return 0.0f;
            // Spacing owns positions; follow drags support into the chain / Overrun / Thunderclap.
            if (name == "follow") return 0.0f;
            if (support && (name == "move behind" || name == "reach melee" || name == "move into melee")) return 0.0f;
            if (support && name == "flee" && bot->GetHealthPercent() > 35.0f) return 0.0f;
            if (support && (name == "reach spell" || name == "reach party member to heal"))
            {
                auto const state = context->GetValue<WorldBossState>("world boss state")->Get();
                bool const noSpot = state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0;
                // Before (2026-10-27 08:24 pull): DoomwalkerPolicy::SupportOuter (44 yd cap).
                float const outer = fight.entry == NPC_DOOMWALKER ? DoomwalkerPolicy::SupportOuterV2(fight.boss->GetCombatReach()) :
                    KazzakPolicy::SupportOuter(fight.boss->GetCombatReach());
                // Inside the band every boss spell is in range by construction; a
                // far heal recipient may still pull a healer.
                Unit* target = action->GetTarget();
                // Before (2026-10-27 09:07 pull): DoomwalkerPolicy::HEAL_RANGE + 2 (40) for both bosses;
                // Doomwalker healer slots can sit up to ~43 yd from the tank, still in range.
                float const healReach = fight.entry == NPC_DOOMWALKER ? DoomwalkerPolicy::HEAL_REACH : DoomwalkerPolicy::HEAL_RANGE + 2.0f;
                // Pull 2026-11-01 15:35: healers left their slots up to 15 times a pull to reach
                // someone on the far side, whom the healers spread round the ring already cover.
                bool const farMember = target && target != fight.boss && sServerFacade.GetDistance2d(bot, target) > healReach &&
                    (fight.entry != NPC_DOOMWALKER || target == MainTank(ai));
                if (!noSpot && !farMember && sServerFacade.GetDistance2d(bot, fight.boss) <= outer + 2.0f) return 0.0f;
            }
            if (dynamic_cast<CastSpellAction*>(action) && !dynamic_cast<CastHealingSpellAction*>(action))
            {
                std::string spellName = name;
                auto suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (!AllowsSpell(ai, spell, action->GetTarget()))
                {
                    GroupBotTrace::LogReason(ai, std::string(doomwalker ? "doomwalker|" : "kazzak|") + name,
                        "taunt_threat_or_healer_damage", action->GetTarget());
                    return 0.0f;
                }
            }
            return 1.0f;
        }
    };

    void Fight(std::list<TriggerNode*>& triggers, bool kazzak, bool reaction)
    {
        // Overrun runs ~20 yd/s and Mark of Death kills on the next 10 s pulse.
        triggers.push_back(new TriggerNode("world boss escape", NextAction::array(0, new NextAction("world boss escape", 120.0f), nullptr)));
        triggers.push_back(new TriggerNode("world boss coordinate", NextAction::array(0, new NextAction("world boss coordinate", 106.0f), nullptr)));
        // After Overrun he kills casters at 7-13k a hit until a tank has him; above the coordinate
        // so a tank with no current target still taunts.
        if (!kazzak)
            triggers.push_back(new TriggerNode("world boss tank pickup", NextAction::array(0, new NextAction("world boss tank pickup", 115.0f), nullptr)));
        if (reaction) return;
        // Twisted Reflection heals Kazzak 25000 per hit on the carrier; above ordinary heals.
        if (kazzak)
            triggers.push_back(new TriggerNode("kazzak dispel", NextAction::array(0, new NextAction("kazzak dispel", 89.0f), nullptr)));
        // Tank first: above critical/medium/light party heals (80/70/60), below the
        // Twisted Reflection dispel; a healer below 40% heals itself first (policy).
        triggers.push_back(new TriggerNode("world boss tank heal", NextAction::array(0, new NextAction("world boss tank heal", 87.0f), nullptr)));
        if (!kazzak)
        {
            // Earthquake (2000 per 2 s tick, 8 s): rescue heals during it, otherwise HoTs and heals
            // on anyone not at full health, since Lightning Wrath gives no warning;
            // just under the tank focus, above the generic party heals (80/70/60).
            triggers.push_back(new TriggerNode("world boss quake heal", NextAction::array(0, new NextAction("world boss quake heal", 86.0f), nullptr)));
            // +70 nature resistance cuts Earthquake and Lightning Wrath by ~14%.
            triggers.push_back(new TriggerNode("world boss nature resist", NextAction::array(0, new NextAction("world boss nature resist", 65.0f), nullptr)));
            // 09:58 pull: the remaining ticks would kill this bot. Own defensive (Ice Block, Divine
            // Shield, Power Word: Shield, Barkskin...), else a healthstone, else a healing potion.
            triggers.push_back(new TriggerNode("world boss quake defensive", NextAction::array(0,
                new NextAction("world boss quake defensive", 110.0f), new NextAction("healthstone", 109.0f),
                new NextAction("healing potion", 108.0f), nullptr)));
        }
        // Spread between casts: chain/explosion/Thunderclap spacing is not an emergency.
        triggers.push_back(new TriggerNode("world boss position", NextAction::array(0, new NextAction("world boss position", 80.0f), nullptr)));
    }
}

void DoomwalkerFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end doomwalker fight", NextAction::array(0, new NextAction("disable doomwalker fight strategy", 110.0f), nullptr)));
    Fight(triggers, false, false);
}
void DoomwalkerFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // A marked bot drifts out of combat while it waits ~113 yd away; keep the run-out armed.
    triggers.push_back(new TriggerNode("end doomwalker fight", NextAction::array(0, new NextAction("disable doomwalker fight strategy", 110.0f), nullptr)));
    triggers.push_back(new TriggerNode("world boss escape", NextAction::array(0, new NextAction("world boss escape", 120.0f), nullptr)));
}
void DoomwalkerFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers) { Fight(triggers, false, true); }
void DoomwalkerFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end doomwalker fight", NextAction::array(0, new NextAction("disable doomwalker fight strategy", 110.0f), nullptr)));
}
void DoomwalkerFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new WorldBossControlMultiplier(ai)); }
void DoomwalkerFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void DoomwalkerFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void DoomwalkerFightStrategy::InitDeadMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

void KazzakFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end kazzak fight", NextAction::array(0, new NextAction("disable kazzak fight strategy", 110.0f), nullptr)));
    Fight(triggers, true, false);
}
void KazzakFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end kazzak fight", NextAction::array(0, new NextAction("disable kazzak fight strategy", 110.0f), nullptr)));
    // A bot that has not damaged Kazzak yet is out of combat; the Enrage run-out still applies.
    triggers.push_back(new TriggerNode("world boss escape", NextAction::array(0, new NextAction("world boss escape", 120.0f), nullptr)));
}
void KazzakFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers) { Fight(triggers, true, true); }
void KazzakFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    // Before: InitNonCombatTriggers(triggers) — now that list also holds the escape.
    triggers.push_back(new TriggerNode("end kazzak fight", NextAction::array(0, new NextAction("disable kazzak fight strategy", 110.0f), nullptr)));
}
void KazzakFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new WorldBossControlMultiplier(ai)); }
// Out of combat (not yet on Kazzak's threat list) `follow` would walk an evacuee back into the volleys.
void KazzakFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void KazzakFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

bool DoomwalkerStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("doomwalker", BotState::BOT_STATE_COMBAT) && DoomwalkerRelevant(ai);
}
bool DoomwalkerEndFightTrigger::IsActive()
{
    // An alive marked bot keeps the strategy while Doomwalker is still engaged.
    return !DoomwalkerRelevant(ai) && !MarkOfDeathDanger(ai);
}
bool KazzakStartFightTrigger::IsActive()
{
    return !ai->HasStrategy("kazzak", BotState::BOT_STATE_COMBAT) && GetKazzakEncounter(ai).active;
}
bool KazzakEndFightTrigger::IsActive() { return !GetKazzakEncounter(ai).active; }
bool WorldBossCoordinateTrigger::IsActive() { return GetWorldBossEncounter(ai).active; }
bool WorldBossPositionTrigger::IsActive() { return NeedsPosition(ai); }
bool WorldBossEscapeTrigger::IsActive() { return bot->IsAlive() && NeedsEscape(ai); }
bool KazzakDispelTrigger::IsActive() { return GetDispelTarget(ai) != nullptr; }

bool DoomwalkerEnableFightStrategyAction::Execute(Event& event)
{
    bool const result = ChangeAllStrategyAction::Execute(event);
    GroupBotTrace::LogReason(ai, "doomwalker", "strategy_enabled", GetDoomwalkerEncounter(ai).boss);
    BossCombatStay::Suspend(ai, "doomwalker", GetDoomwalkerEncounter(ai).boss); // 2026-11-28: pre-pull `stay`
    // Pulls 2026-10-27 08:51/08:53: the raid was still marked from an earlier wipe and
    // nobody could tell why every bot ran away.
    AnnounceMarkOfDeath(ai);
    return result;
}
bool DoomwalkerDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<WorldBossState>("world boss state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    GroupBotTrace::LogReason(ai, "doomwalker", "strategy_disabled");
    BossCombatStay::Restore(ai, "doomwalker");
    return ChangeAllStrategyAction::Execute(event);
}
bool KazzakEnableFightStrategyAction::Execute(Event& event)
{
    bool const result = ChangeAllStrategyAction::Execute(event);
    GroupBotTrace::LogReason(ai, "kazzak", "strategy_enabled", GetKazzakEncounter(ai).boss);
    BossCombatStay::Suspend(ai, "kazzak", GetKazzakEncounter(ai).boss); // 2026-11-28: pre-pull `stay`
    return result;
}
bool KazzakDisableFightStrategyAction::Execute(Event& event)
{
    context->GetValue<WorldBossState>("world boss state")->Reset();
    context->GetValue<Unit*>("tank target")->Reset();
    context->GetValue<Unit*>("dps target")->Reset();
    GroupBotTrace::LogReason(ai, "kazzak", "strategy_disabled");
    BossCombatStay::Restore(ai, "kazzak");
    return ChangeAllStrategyAction::Execute(event);
}

bool WorldBossCoordinateAction::isUseful()
{
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    if (!fight.active) return false;
    Unit* target = GetWorldBossTarget(ai);
    if (target && AllowsAttack(ai, target))
        return AI_VALUE(Unit*, "current target") != target || bot->GetVictim() != target ||
            (bot->GetPet() && bot->GetPet()->GetVictim() && bot->GetPet()->GetVictim() != target);
    // Healer, marked bot or threat hold: drop any running melee/pet attack on the boss.
    return (bot->GetVictim() && bot->GetVictim() == fight.boss) ||
        (bot->GetPet() && bot->GetPet()->GetVictim() == fight.boss);
}

bool WorldBossCoordinateAction::Execute(Event& event)
{
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    char const* scope = fight.entry == NPC_DOOMWALKER ? "doomwalker" : "kazzak";
    Unit* target = GetWorldBossTarget(ai);
    if (!target || !AllowsAttack(ai, target))
    {
        // Shared normal stop/pet-follow handling preserves positive healing.
        Karazhan::StopAttumenDamage(ai, true);
        GroupBotTrace::LogReason(ai, scope, !target ? (PlayerbotAI::IsHeal(bot) ? "healer_no_damage" : "marked_stay_out") :
            fight.overrun ? "overrun_threat_reset_hold" : KazzakVolleyHold(ai) ? "enrage_volley_hold" :
            KazzakOpenerHold(ai) ? "opener_hold_tank_threat" : "threat_hold_below_main_tank", fight.boss);
        return true;
    }
    if (AI_VALUE(Unit*, "current target") != target) Karazhan::StopAttumenDamage(ai, true);
    bool const attacked = Attack(event.getOwner() ? event.getOwner() : GetMaster(), target);
    GroupBotTrace::LogReason(ai, scope, "boss_focus", target);
    return attacked;
}

bool WorldBossPositionAction::isUseful()
{
    // Before: `|| sServerFacade.isMoving(bot)` always waited for the current spline,
    // which let a melee bot finish a straight run into Kazzak's face.
    // Before (2026-10-27 09:58 pull): IsNonMeleeSpellCasted(false) also counted auto-repeat, so a
    // hunter with Auto Shot running never moved (Ferathe stood at 31.5 yd, inside the pick range, 20 s).
    // if (!NeedsPosition(ai) || bot->IsNonMeleeSpellCasted(false)) return false;
    if (!NeedsPosition(ai) || bot->IsNonMeleeSpellCasted(false, false, true)) return false;
    auto const state = context->GetValue<WorldBossState>("world boss state")->Get();
    uint32 const since = state.lastMove ? WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) : UINT32_MAX;
    if (sServerFacade.isMoving(bot))
    {
        // A chase still running from before the strategy started would carry melee through the ring.
        if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE && DoomwalkerMeleeOnRing(ai)) return true;
        // Redirect a front approach once, then let our own flank move finish.
        return KazzakFrontApproach(ai) && (!state.moveReserved || since >= 2500);
    }
    return since >= 1000;
}

bool WorldBossPositionAction::Execute(Event&)
{
    if (!isUseful()) return false;
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    bool const approach = KazzakFrontApproach(ai);
    DoomwalkerPolicy::SupportMove const supportMove = fight.entry == NPC_DOOMWALKER ? DoomwalkerSupportMove(ai) : DoomwalkerPolicy::SupportMove::None;
    bool const healerFollow = fight.entry == NPC_KAZZAK && KazzakHealerFollow(ai);
    bool const support = Support(ai, bot);
    auto value = context->GetValue<WorldBossState>("world boss state");
    WorldBossState state = value->Get();
    // 2026-11-26: detect slope-stuck melee/tanks making < 1.5 yd progress while out of melee reach.
    if (fight.entry == NPC_DOOMWALKER && !support && !bot->CanReachWithMeleeAttack(fight.boss))
    {
        if (state.lastMove && std::hypot(bot->GetPositionX() - state.stuckX, bot->GetPositionY() - state.stuckY) < 1.5f)
            state.stuckTicks = std::min<uint8>(10, state.stuckTicks + 1);
        else
            state.stuckTicks = 0;
        state.stuckX = bot->GetPositionX();
        state.stuckY = bot->GetPositionY();
        value->Set(state);
    }
    else if (state.stuckTicks)
    {
        state.stuckTicks = 0;
        value->Set(state);
    }
    float x, y, z;
    bool const found = GetPosition(ai, x, y, z);
    bool moved = found && MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    // Native fallback for slope-stuck Doomwalker melee/tanks so they never stand idle at mot=0/8.
    if (!moved && found && fight.entry == NPC_DOOMWALKER && !support && !bot->CanReachWithMeleeAttack(fight.boss))
    {
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
        moved = true;
    }
    // A short decision duration lets instants and healing run during travel.
    if (moved) SetDuration(sPlayerbotAIConfig.reactDelay);
    state = value->Get();
    uint32 const now = WorldTimer::getMSTime();
    state.lastMove = now; state.moveReserved = moved;
    bool const tankTurn = fight.entry == NPC_KAZZAK && PlayerbotAI::IsTank(bot) && fight.boss->GetVictim() == bot;
    if (tankTurn && moved)
    {
        ++state.turnTries;
        state.turnX = x; state.turnY = y; state.turnZ = z;
    }
    // Leaving Doomwalker's pick range or finishing a needed support slot move is committed
    // (casts with a cast time wait, see the multiplier).
    state.bandExit = moved && supportMove == DoomwalkerPolicy::SupportMove::BandExit;
    state.slotCommit = moved && (supportMove == DoomwalkerPolicy::SupportMove::BandExit ||
        supportMove == DoomwalkerPolicy::SupportMove::Slot ||
        supportMove == DoomwalkerPolicy::SupportMove::BandReturn ||
        supportMove == DoomwalkerPolicy::SupportMove::HealerRange);
    if (moved) { state.moveX = x; state.moveY = y; state.moveZ = z; state.noSpotUntil = 0; }
    // No valid spot: back off for 3 s and let generic reach/heal movement work.
    else state.noSpotUntil = now + 3000;
    value->Set(state);
    // Before (2026-10-27 08:24 pull): every Doomwalker support move logged "support_outside_overrun_pick_and_chain".
    char const* const doomwalkerSupport =
        supportMove == DoomwalkerPolicy::SupportMove::BandExit ? "support_leave_overrun_pick_range" :
        supportMove == DoomwalkerPolicy::SupportMove::Slot ? "support_take_slot" :
        supportMove == DoomwalkerPolicy::SupportMove::Spacing ? "support_break_lightning_chain" : "support_return_to_band";
    // Before (2026-10-27 09:07 pull): melee always logged "melee_spread_break_lightning_chain".
    char const* const doomwalkerMelee = DoomwalkerHasSlot(ai) ? "melee_take_slot" : "melee_spread_break_lightning_chain";
    char const* reason = !moved ? (found ? "path_failed" : "no_safe_spot") :
        fight.entry == NPC_DOOMWALKER ? (support ? doomwalkerSupport : doomwalkerMelee) :
        tankTurn ? "tank_turn_boss_from_raid" : healerFollow ? "healer_follow_tank" :
        (support ? "support_outside_thunderclap" : approach ? "melee_flank_around_cleave" : "melee_behind_cleave");
    GroupBotTrace::LogReason(ai, fight.entry == NPC_DOOMWALKER ? "doomwalker_position" : "kazzak_position", reason, fight.boss);
    return moved;
}

bool WorldBossEscapeAction::isUseful() { return bot->IsAlive() && (NeedsEscape(ai) || EscapeMoving(ai)); }
bool WorldBossEscapeAction::isPossible() { return ai->CanMove(); }
bool WorldBossEscapeAction::ShouldReactionInterruptMovement() const { return !EscapeMoving(ai); }

bool WorldBossEscapeAction::Execute(Event&)
{
    // Keep the committed spline; never restart it each tick.
    if (EscapeMoving(ai)) return true;
    float x, y, z;
    char const* kind = "";
    if (!PlanWorldBossEscape(ai, x, y, z, kind))
    {
        GroupBotTrace::LogReason(ai, "world_boss_escape", "no_safe_spot");
        return false;
    }
    ai->InterruptSpell();
    bool moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    bool native = false;
    if (!moved)
    {
        // Native fallback must force running (players walk by default).
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
        moved = native = true;
    }
    CommitWorldBossEscape(ai, x, y, kind);
    GroupBotTrace::LogReason(ai, "world_boss_escape", kind, GetWorldBossEncounter(ai).boss,
        "x=" + std::to_string(x) + ";y=" + std::to_string(y) + (native ? ";native=1" : ""));
    return moved;
}

bool WorldBossTankHealTrigger::IsActive()
{
    Player* tank = nullptr;
    return PlayerbotAI::IsHeal(bot) && !TankHealSpell(ai, tank).empty();
}
bool WorldBossTankHealAction::isUseful()
{
    Player* tank = nullptr;
    return !TankHealSpell(ai, tank).empty();
}
bool WorldBossTankHealAction::Execute(Event&)
{
    Player* tank = nullptr;
    std::string const spell = TankHealSpell(ai, tank);
    if (spell.empty() || !tank) return false;
    // A re-space walk would cancel the cast; the band is rechecked after it.
    if (bot->IsMoving()) ai->StopMoving();
    bool const cast = ai->CastSpell(spell, tank);
    WorldBossEncounter const fight = GetWorldBossEncounter(ai);
    GroupBotTrace::LogReason(ai, fight.entry == NPC_DOOMWALKER ? "doomwalker_tank_heal" : "kazzak_tank_heal",
        cast ? "cast" : "cast_failed", tank, "spell=" + spell + ";hp=" + std::to_string(int(tank->GetHealthPercent())));
    return cast;
}

bool WorldBossQuakeHealTrigger::IsActive()
{
    Player* target = nullptr;
    return PlayerbotAI::IsHeal(bot) && !QuakeHealSpell(ai, target).empty();
}
bool WorldBossQuakeHealAction::isUseful()
{
    Player* target = nullptr;
    return !QuakeHealSpell(ai, target).empty();
}
bool WorldBossQuakeHealAction::Execute(Event&)
{
    Player* target = nullptr;
    std::string const spell = QuakeHealSpell(ai, target);
    if (spell.empty() || !target) return false;
    QuakeTiming const quake = DoomwalkerQuake(ai);
    // A re-space walk would cancel the cast; the slot is rechecked after it.
    // Before (2026-11-01 pull 15:35): every spell stopped the walk, instant HoTs included.
    bool const instant = spell == "renew" || spell == "rejuvenation" || spell == "power word: shield";
    if (bot->IsMoving() && !instant) ai->StopMoving();
    bool const cast = ai->CastSpell(spell, target);
    GroupBotTrace::LogReason(ai, "doomwalker_quake_heal", cast ? (quake.active ? "rescue" : quake.prep ? "top_up" : "pre_heal") : "cast_failed", target,
        "spell=" + spell + ";hp=" + std::to_string(int(target->GetHealthPercent())) + ";ticks=" + std::to_string(quake.ticksLeft));
    return cast;
}

bool WorldBossTankPickupTrigger::IsActive()
{
    std::string spell;
    Unit* target = nullptr;
    return DoomwalkerPickup(ai, spell, target) != DoomwalkerPolicy::PickupStep::None;
}
bool WorldBossTankPickupAction::isUseful()
{
    std::string spell;
    Unit* target = nullptr;
    DoomwalkerPolicy::PickupStep const step = DoomwalkerPickup(ai, spell, target);
    if (step != DoomwalkerPolicy::PickupStep::Close) return step == DoomwalkerPolicy::PickupStep::Taunt;
    // The reaction engine asks on every update: restart the walk at most once a second.
    auto const state = context->GetValue<WorldBossState>("world boss state")->Get();
    return !state.lastMove || WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) >= 1000;
}
bool WorldBossTankPickupAction::Execute(Event&)
{
    std::string spell;
    Unit* target = nullptr;
    DoomwalkerPolicy::PickupStep const step = DoomwalkerPickup(ai, spell, target);
    WorldBossEncounter const fight = GetDoomwalkerEncounter(ai);
    if (step == DoomwalkerPolicy::PickupStep::Taunt)
    {
        bool const cast = ai->CastSpell(spell, target);
        GroupBotTrace::LogReason(ai, "doomwalker_pickup", cast ? "taunt" : "taunt_failed", fight.boss, "spell=" + spell);
        return cast;
    }
    if (step != DoomwalkerPolicy::PickupStep::Close) return false;
    float x, y, z;
    DoomwalkerPickupSpot(ai, x, y, z);
    bool const moved = MoveTo(bot->GetMapId(), x, y, z, false, false, false, true) && sServerFacade.isMoving(bot);
    if (!moved)
    {
        // Native fallback must force running (players walk by default).
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        bot->GetMotionMaster()->MovePoint(bot->GetMapId(), x, y, z, FORCED_MOVEMENT_RUN, true);
    }
    // A short decision duration: the taunt goes out as soon as it reaches him.
    SetDuration(sPlayerbotAIConfig.reactDelay);
    auto value = context->GetValue<WorldBossState>("world boss state");
    WorldBossState state = value->Get();
    state.lastMove = WorldTimer::getMSTime();
    value->Set(state);
    GroupBotTrace::LogReason(ai, "doomwalker_pickup", "close", fight.boss,
        "distance=" + std::to_string(int(sServerFacade.GetDistance2d(bot, fight.boss))) + (moved ? "" : ";native=1"));
    return true;
}

bool WorldBossQuakeDefensiveTrigger::IsActive() { return QuakeDeathRisk(ai); }
bool WorldBossQuakeDefensiveAction::isUseful() { return !QuakeDefensiveSpell(ai).empty(); }
bool WorldBossQuakeDefensiveAction::Execute(Event&)
{
    std::string const spell = QuakeDefensiveSpell(ai);
    if (spell.empty()) return false;
    bool const cast = ai->CastSpell(spell, bot);
    GroupBotTrace::LogReason(ai, "doomwalker_quake_defensive", cast ? "cast" : "cast_failed", GetDoomwalkerEncounter(ai).boss,
        "spell=" + spell + ";hp=" + std::to_string(int(bot->GetHealthPercent())) + ";ticks=" + std::to_string(DoomwalkerQuake(ai).ticksLeft));
    return cast;
}

bool WorldBossNatureResistTrigger::IsActive() { return !NatureResistSpell(ai).empty(); }
bool WorldBossNatureResistAction::isUseful() { return !NatureResistSpell(ai).empty(); }
bool WorldBossNatureResistAction::Execute(Event&)
{
    std::string const spell = NatureResistSpell(ai);
    if (spell.empty()) return false;
    bool const cast = ai->CastSpell(spell, bot);
    GroupBotTrace::LogReason(ai, "doomwalker_nature_resist", cast ? "cast" : "cast_failed", GetDoomwalkerEncounter(ai).boss, "spell=" + spell);
    return cast;
}

Unit* KazzakDispelAction::GetTarget() { return GetDispelTarget(ai); }
bool KazzakDispelAction::isUseful()
{
    return (bot->getClass() == CLASS_PRIEST || bot->getClass() == CLASS_PALADIN) && GetTarget() && CastSpellAction::isUseful();
}
