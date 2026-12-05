
#include "playerbot/playerbot.h"
#include "KarazhanDungeonStrategies.h"
#include "DungeonMultipliers.h"
#include "KarazhanDungeonHelpers.h"
#include "MaidenPolicy.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "playerbot/strategy/actions/MovementActions.h"
#include "playerbot/strategy/generic/CcAoeSafety.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/AiFactory.h"

using namespace ai;

namespace
{
    class SpellfilcherPositionMultiplier : public Multiplier
    {
    public:
        SpellfilcherPositionMultiplier(PlayerbotAI* ai) : Multiplier(ai, "spellfilcher positioning") {}
        float GetValue(ai::Action* action) override
        {
            if (!action || !(Karazhan::SpellfilcherMoving(ai) || Karazhan::OperaSpotlightMoving(ai))) return 1.0f;
            std::string const name = action->getName();
            if (name == "spellfilcher position" || name == "opera spotlight position") return 1.0f;
            if (name == "flee" || name.find("avoid") == 0 || name.find("move away") == 0) return 1.0f;
            // Own only a submitted, bounded movement leg. Threat spells,
            // interrupts and defensives remain available while walking.
            if (dynamic_cast<MovementAction*>(action) || dynamic_cast<AttackAction*>(action) ||
                name == "tank assist" || name == "follow" || name == "select new target" ||
                name.find("jump") != std::string::npos || name == "charge" || name == "intercept" ||
                name.find("feral charge") == 0) return 0.0f;
            return 1.0f;
        }
    };
    class WatchmanControlMultiplier : public Multiplier
    {
    public:
        WatchmanControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "watchman control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action) return 1.0f;
            auto const fight = Karazhan::GetWatchmanFight(ai);
            if (!fight.active) return 1.0f;
            std::string const name = action->getName();
            if (name.find("watchman ") == 0) return 1.0f;
            // Overload doubles each tick, so the escape outranks everything for its short leg.
            if (Karazhan::WatchmanEscaping(ai)) return 0.0f;
            bool const pursuit = dynamic_cast<MovementAction*>(action) || dynamic_cast<AttackAction*>(action) ||
                name == "tank assist" || name == "follow" || name == "select new target" ||
                name.find("jump") != std::string::npos || name == "charge" || name == "intercept" || name.find("feral charge") == 0;
            if (Karazhan::WatchmanLegActive(ai) && pursuit) return 0.0f;
            bool const tank = PlayerbotAI::IsTank(bot);
            if (tank)
            {
                // The split owns tank targets; generic assist would stack both tanks on one mob again.
                if (Karazhan::GetWatchmanTankTarget(ai) && (name == "tank assist" || name == "dps assist" ||
                    name == "attack anything" || name == "select new target")) return 0.0f;
                return 1.0f;
            }
            // These walk bots straight back into a neighbour's blast.
            if (name == "follow" || name == "move behind" || name == "return to stay position") return 0.0f;
            // Generic flee picks arbitrary spots, often beside the next Overload target.
            if (name == "flee" && bot->GetHealthPercent() > 35.0f) return 0.0f;
            Unit* target = action->GetTarget();
            if (!target) target = AI_VALUE(Unit*, "current target");
            if ((name == "reach melee" || name == "move into melee" || name == "charge" || name == "intercept" ||
                name.find("feral charge") == 0) && Karazhan::WatchmanNearOverload(fight, target)) return 0.0f;
            // A spread bot already in range must not close up and stack again.
            if ((name == "reach spell" || name == "reach party member to heal") && target &&
                sServerFacade.GetDistance2d(bot, target) <= (PlayerbotAI::IsHeal(bot) ? 38.0f : 30.0f) &&
                bot->IsWithinLOSInMap(target)) return 0.0f;
            return 1.0f;
        }
    };
    class FleshbeastControlMultiplier : public Multiplier
    {
    public:
        FleshbeastControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "fleshbeast control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action) return 1.0f;
            auto const fight = Karazhan::GetFleshbeastFight(ai);
            if (fight.mobs.empty()) return 1.0f;
            std::string const name = action->getName();
            if (name.find("fleshbeast ") == 0) return 1.0f;
            if (dynamic_cast<CastHealingSpellAction*>(action)) return 1.0f;
            // Gaping Maw ticks every 3 s and breaks First Aid while locking the AI for 8 s.
            if (name == "use bandage" && bot->HasAura(FleshbeastPolicy::SPELL_GAPING_MAW)) return 0.0f;
            if (Karazhan::FleshbeastEscaping(ai)) return 0.0f;
            bool const pursuit = dynamic_cast<MovementAction*>(action) || dynamic_cast<AttackAction*>(action) ||
                name == "tank assist" || name == "follow" || name == "select new target" ||
                name.find("jump") != std::string::npos || name == "charge" || name == "intercept" || name.find("feral charge") == 0;
            if (Karazhan::FleshbeastLegActive(ai) && pursuit) return 0.0f;
            if (PlayerbotAI::IsTank(bot))
            {
                if (Karazhan::GetFleshbeastTankTarget(ai) && (name == "tank assist" || name == "dps assist" ||
                    name == "attack anything" || name == "select new target")) return 0.0f;
                return 1.0f;
            }
            if (name == "follow" || name == "return to stay position") return 0.0f;
            if (Karazhan::MaidenSupport(ai, bot))
            {
                if (name == "move behind" || name == "reach melee" || name == "move into melee") return 0.0f;
                if (name == "flee" && bot->GetHealthPercent() > 35.0f) return 0.0f;
                Unit* target = action->GetTarget();
                if (!target) target = AI_VALUE(Unit*, "current target");
                if ((name == "reach spell" || name == "reach party member to heal") && target &&
                    sServerFacade.GetDistance2d(bot, target) <= (PlayerbotAI::IsHeal(bot) ? 38.0f : 28.0f) &&
                    bot->IsWithinLOSInMap(target)) return 0.0f;
            }
            return 1.0f;
        }
    };
    class PrinceControlMultiplier : public Multiplier
    {
    public:
        PrinceControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "prince control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action || !Karazhan::GetPrinceEncounter(ai).active) return 1;
            std::string name = action->getName();
            if (name == "prince move" || name == "prince coordinate" || name == "disable prince malchezaar fight strategy") return 1;
            if (name == "melee") return Karazhan::PrinceAllowsAttack(ai, AI_VALUE(Unit*, "current target")) && !Karazhan::PrinceEscaping(ai) ? 1.0f : 0.0f;
            if (dynamic_cast<MovementAction*>(action) || dynamic_cast<AttackAction*>(action) ||
                name == "tank assist" || name == "dps assist" || name == "attack anything" || name == "select new target" ||
                name == "follow" || name == "blink" || name.find("jump") != std::string::npos ||
                name == "charge" || name == "intercept" || name.find("feral charge") == 0) return 0;
            if (dynamic_cast<CastSpellAction*>(action))
            {
                auto suffix = name.find(" on party"); if (suffix != std::string::npos) name.erase(suffix);
                // Support wrappers choose their real spell inside isUseful;
                // their native cast path still applies the final spell gate.
                if (name == "prince heal" || name == "prince dispel" || name == "prince defensive" || name == "prince burst") return 1;
                auto spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", name)->Get());
                if (!Karazhan::PrinceAllowsSpell(ai, spell, action->GetTarget())) return 0;
            }
            if (bot->HasAura(Karazhan::SPELL_PRINCE_ENFEEBLE) &&
                (name == "life tap" || name == "healing potion" || name == "healthstone" || name == "use bandage")) return 0;
            if (Karazhan::PrinceEscaping(ai) && name == "use bandage") return 0;
            if (name == "frost nova") return 0;
            return 1;
        }
    };
    class NetherspiteControlMultiplier : public Multiplier
    {
    public:
        NetherspiteControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "netherspite control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action || !Karazhan::GetNetherspiteEncounter(ai).active) return 1;
            std::string name = action->getName();
            if (name == "netherspite move" || name == "netherspite coordinate" || name == "disable netherspite fight strategy") return 1;
            // First Aid holds the whole AI for 8 s. Both healers froze this way
            // between two breaths and died; others stood 7 s in a void zone.
            if (name == "use bandage") return 0;
            // MeleeAction inherits AttackAction/MovementAction. Admit it before
            // blocking generic movement or this branch can never be reached.
            if (name == "melee") return Karazhan::NetherspiteAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (dynamic_cast<MovementAction*>(action) || dynamic_cast<AttackAction*>(action) ||
                name == "tank assist" || name == "dps assist" || name == "attack anything" || name == "select new target" ||
                name == "follow" || name.find("jump") != std::string::npos || name == "blink" ||
                name == "charge" || name == "intercept" || name.find("feral charge") == 0) return 0;
            if (dynamic_cast<CastSpellAction*>(action))
            {
                auto suffix = name.find(" on party");
                if (suffix != std::string::npos) name.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", name)->Get());
                if (!Karazhan::NetherspiteAllowsSpell(ai, spell, action->GetTarget())) return 0;
            }
            // Life Tap's health cost is unsafe with stacked blue vulnerability.
            if (name == "life tap" && ai->GetBot()->HasAura(30423)) return 0;
            // Netherspite is root immune. Frost Nova's close-enemy trigger
            // sees his eighteen-yard combat reach and wastes a damage GCD.
            if (name == "frost nova") return 0;
            return 1;
        }
    };
    class AranControlMultiplier : public Multiplier
    {
    public:
        AranControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "aran control") {}
        float GetValue(ai::Action* action) override
        {
            auto const fight = Karazhan::GetAranEncounter(ai);
            if (!action || !fight.active) return 1.0f;
            std::string const name = action->getName();
            if (name == "aran move" || name == "aran position" || name == "aran coordinate" || name == "aran dispel" || name == "aran immunity" ||
                name == "aran interrupt" || name == "aran banish" || name == "aran brace" || name == "disable aran fight strategy") return 1.0f;
            // First Aid runs as an 8 s reaction: it blocks every other action, escapes
            // included, even once damage or Magnetic Pull breaks the channel. On
            // 31 Oct a warlock escaped 7 s late this way and died to Explosion.
            if (name == "use bandage") return 0.0f;
            bool const escape = Karazhan::AranEscaping(ai);
            // MeleeAction derives from AttackAction and MovementAction but never
            // moves (it only faces and starts the swing), so gate it here, before
            // both blocks below. Before (2026-11-04 20:20 pull): it sat after them,
            // was always 0, and Cish/Bemvaen/Ikpi had melee suppressed 178 times.
            if (name == "melee") return Karazhan::AranAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (dynamic_cast<MovementAction*>(action) || name == "follow" || name == "move behind" ||
                name == "charge" || name == "intercept" || name.find("feral charge") == 0 || name == "blink" || name.find("jump") != std::string::npos)
            {
                if (fight.wreath || fight.explosion || escape) return 0.0f;
                // Ranged DPS may recover range/LoS on their focused elemental.
                Unit* focus = Karazhan::GetAranTarget(ai);
                if (!focus || focus == fight.boss) return 0.0f;
            }
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "attack anything" || name == "select new target") return 0.0f;
            if (IsCasterDamageAoeAction(action) || name == "multi-shot" || name == "cleave" || name == "blade flurry" ||
                name == "magma totem" || name == "fire nova totem" || name == "explosive trap" ||
                name == "sweeping strikes" || name == "consecration" || name == "fear" || name == "fear on cc") return 0.0f;
            if (dynamic_cast<CastSpellAction*>(action))
            {
                std::string spellName = name;
                auto suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                auto spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (!Karazhan::AranAllowsSpell(ai, spell, action->GetTarget())) return 0.0f;
            }
            return 1.0f;
        }
    };
    class IllhoofControlMultiplier : public Multiplier
    {
    public:
        IllhoofControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "ilhoof control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action || !Karazhan::GetIllhoofEncounter(ai).active) return 1.0f;
            std::string const name = action->getName();
            if (name.find("ilhoof ") == 0 || name == "disable ilhoof fight strategy" || name == "disable karazhan strategy") return 1.0f;
            if (dynamic_cast<CastHealingSpellAction*>(action)) return 1.0f;
            // Do not let a generic curse rotation immediately overwrite the
            // explicitly maintained boss Agony, or Corruption consume a Seed.
            if (bot->getClass() == CLASS_WARLOCK && name.find("curse of ") == 0 &&
                name.find("curse of agony") != 0) return 0.0f;
            // MeleeAction derives from AttackAction; gate it on the encounter
            // focus BEFORE the generic targeting block below, or every bot's
            // auto-attack is suppressed for the whole fight (bear tank Ikpi
            // rage-starved and lost Illhoof to DPS and the player, 2026-11-04).
            if (name == "melee") return Karazhan::IllhoofAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "attack anything" || name == "select new target") return 0.0f;
            bool const main = bot == Karazhan::GetAttumenMainTank(ai);
            bool const support = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
            if (name == "follow" || (support && (name == "move behind" || name == "move into melee" || name == "reach melee"))) return 0.0f;
            // The anchor owns main-tank movement only while Ilhoof is on the
            // tank; otherwise the tank must close in and win the boss back.
            Unit* const boss = Karazhan::GetIllhoofEncounter(ai).boss;
            // The portal anchor owns offtank movement the same way, so imps come
            // to the Consecration instead of the tank chasing them (277 yd on 2026-10-30).
            if (((main && boss && boss->GetVictim() == bot) || Karazhan::IllhoofOnPortalDuty(ai)) &&
                (name == "reach melee" || name == "reach spell" || name == "move behind" ||
                name == "move into melee" || name == "charge" || name == "intercept" || name == "feral charge")) return 0.0f;
            if (support && name == "flee" && bot->GetHealthPercent() > 35.0f) return 0.0f;
            if (support && name == "reach spell")
            {
                Unit* target = action->GetTarget();
                if (!target) target = Karazhan::GetIllhoofTarget(ai);
                if (target && bot->IsWithinDistInMap(target, 27.0f) && bot->IsWithinLOSInMap(target)) return 0.0f;
            }
            bool const off = bot == Karazhan::GetIllhoofOffTank(ai);
            if ((IsCasterDamageAoeAction(action) || name == "multi-shot" || name == "cleave" || name == "blade flurry" ||
                name == "magma totem" || name == "fire nova totem" || name == "explosive trap" || name == "sweeping strikes" ||
                name == "chain lightning") && (!off || Karazhan::GetIllhoofEncounter(ai).chains)) return 0.0f;
            if (name == "consecration" && !off) return 0.0f;
            // Retarget first, before another queued rotation action can fire.
            Unit* focus = Karazhan::GetIllhoofTarget(ai);
            if (dynamic_cast<CastSpellAction*>(action))
            {
                std::string spellName = name;
                auto suffix = spellName.find(" on ");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (!Karazhan::IllhoofAllowsSpell(ai, spell, action->GetTarget())) return 0.0f;
                // Self-centred AoE such as Consecration targets the caster, never the focus.
                if (spell && !IsPositiveSpell(spell, bot, action->GetTarget()) &&
                    action->GetTarget() != focus && action->GetTarget() != bot) return 0.0f;
            }
            return 1.0f;
        }
    };
    class CuratorControlMultiplier : public Multiplier
    {
    public:
        CuratorControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "curator control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action) return 1.0f;
            auto const fight = Karazhan::GetCuratorEncounter(ai);
            if (!fight.active) return 1.0f;
            std::string const name = action->getName();
            // The generic start trigger can still enqueue work with no saved pull target.
            if (name == "pull start") return 0.0f;
            if (name == "curator coordinate" || name == "curator spread" ||
                name == "curator bolt support" || name == "disable curator fight strategy" || name == "disable karazhan strategy") return 1.0f;
            if (dynamic_cast<CastHealingSpellAction*>(action)) return 1.0f;
            // MeleeAction derives from AttackAction; check the encounter threat
            // gate before the generic targeting block below.
            if (name == "melee") return Karazhan::CuratorAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "attack anything" || name == "select new target") return 0.0f;
            bool const support = !PlayerbotAI::IsTank(bot) && (PlayerbotAI::IsHeal(bot) || ai->IsRanged(bot));
            bool const main = bot == Karazhan::GetAttumenMainTank(ai);
            bool const curatorTank = main || bot == Karazhan::GetAttumenOffTank(ai);
            if (curatorTank && (name == "set behind" || name == "move out of enemy contact")) return 0.0f;
            auto const state = context->GetValue<Karazhan::CuratorState>("curator state")->Get();
            bool const tankStep = PlayerbotAI::IsTank(bot) && state.moveReserved && sServerFacade.isMoving(bot) &&
                WorldTimer::getMSTimeDiff(state.lastMove, WorldTimer::getMSTime()) < 8000;
            if (main && fight.boss->GetVictim() == bot &&
                (name == "reach melee" || name == "reach spell" || name == "charge" || name == "intercept" ||
                    name == "feral charge" || name == "feral charge - bear") &&
                (tankStep || Karazhan::CuratorNeedsPosition(ai))) return 0.0f;
            if (name == "follow" || name == "move behind" || name == "move into melee" ||
                (support && name == "reach melee")) return 0.0f;
            if (support && name == "flee" && bot->GetHealthPercent() > 35.0f) return 0.0f;
            if (support && name == "reach spell")
            {
                Unit* focus = Karazhan::GetCuratorTarget(ai);
                // An add outside the normal spread ring must still be reached.
                // Only out-of-range healing may override a reserved spread spot.
                Unit* healTarget = action->GetTarget();
                if (PlayerbotAI::IsHeal(bot) && healTarget && sServerFacade.GetDistance2d(bot, healTarget) <= 30.0f &&
                    bot->IsWithinLOSInMap(healTarget)) return 0.0f;
                if (!PlayerbotAI::IsHeal(bot) && focus && sServerFacade.GetDistance2d(bot, focus) <= 27.0f) return 0.0f;
            }
            // Tanks keep Consecration/Avenger's Shield threat (spell check below
            // still threat-caps the Bolt tank and blocks its AoE taunts).
            if (!curatorTank && (IsCasterDamageAoeAction(action) || name == "multi-shot" || name == "cleave" || name == "blade flurry" ||
                name == "magma totem" || name == "fire nova totem" || name == "explosive trap" ||
                name == "sweeping strikes" || name == "consecration")) return 0.0f;
            if (dynamic_cast<CastSpellAction*>(action))
            {
                std::string spellName = name;
                auto suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (!Karazhan::CuratorAllowsSpell(ai, spell, action->GetTarget()))
                {
                    GroupBotTrace::LogReason(ai, "curator|" + name, "add_focus_bolt_threat_or_arcane_immunity", action->GetTarget());
                    return 0.0f;
                }
            }
            return 1.0f;
        }
    };

    // True when a straight walk from a to b stays outside Maiden's Holy Ground.
    bool MaidenWalkClear(Unit* a, Unit* b, Unit* boss)
    {
        float const ax = a->GetPositionX(), ay = a->GetPositionY();
        float const dx = b->GetPositionX() - ax, dy = b->GetPositionY() - ay;
        float const length = dx * dx + dy * dy;
        float t = length > 0.01f ? ((boss->GetPositionX() - ax) * dx + (boss->GetPositionY() - ay) * dy) / length : 0.0f;
        t = std::max(0.0f, std::min(1.0f, t));
        return std::hypot(ax + dx * t - boss->GetPositionX(), ay + dy * t - boss->GetPositionY()) >=
            MaidenPolicy::SUPPORT_INNER_TRIGGER;
    }

    class MaidenControlMultiplier : public Multiplier
    {
    public:
        MaidenControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "maiden control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action) return 1.0f;
            auto const fight = Karazhan::GetMaidenEncounter(ai);
            if (!fight.active) return 1.0f;
            std::string const name = action->getName();
            if (name.find("maiden ") == 0 || name == "disable maiden fight strategy" || name == "disable karazhan strategy") return 1.0f;
            bool const support = Karazhan::MaidenSupport(ai, bot);
            // MeleeAction inherits AttackAction; admit it before the generic attack block.
            if (name == "melee") return Karazhan::MaidenAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "attack anything" || name == "select new target") return 0.0f;
            // Spacing owns melee positions; follow drags support into the Holy Wrath chain.
            if (name == "follow" || name == "move behind") return 0.0f;
            if (support && (name == "reach melee" || name == "move into melee")) return 0.0f;
            // Generic flee picks arbitrary spots, often inside Holy Ground or next to a neighbour.
            if (support && name == "flee" && bot->GetHealthPercent() > 35.0f) return 0.0f;
            if (support && (name == "reach spell" || name == "reach party member to heal"))
            {
                auto const state = context->GetValue<Karazhan::MaidenState>("maiden state")->Get();
                bool const noSpot = state.noSpotUntil && int32(state.noSpotUntil - WorldTimer::getMSTime()) > 0;
                Unit* target = action->GetTarget();
                if (!noSpot)
                {
                    // maiden position owns healer range/LoS to the main tank. Only a far
                    // support target reached without crossing Holy Ground may pull a healer.
                    if (PlayerbotAI::IsHeal(bot) && !(target && target != fight.boss &&
                        sServerFacade.GetDistance2d(target, fight.boss) >= MaidenPolicy::SUPPORT_INNER &&
                        MaidenWalkClear(bot, target, fight.boss))) return 0.0f;
                    // Ranged DPS may close from the outer ring; never from the inner ring.
                    if (!PlayerbotAI::IsHeal(bot) && sServerFacade.GetDistance2d(bot, fight.boss) <= 22.0f) return 0.0f;
                }
            }
            if (dynamic_cast<CastSpellAction*>(action) && !dynamic_cast<CastHealingSpellAction*>(action))
            {
                std::string spellName = name;
                auto suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (!Karazhan::MaidenAllowsSpell(ai, spell, action->GetTarget()))
                {
                    GroupBotTrace::LogReason(ai, "maiden|" + name, "taunt_threat_or_healer_damage", action->GetTarget());
                    return 0.0f;
                }
            }
            return 1.0f;
        }
    };

    // Intro flight: generic follow would drag the staged raid back to the master, and a
    // druid buff's caster-form prerequisite would cancel the tank's bear form.
    class NightbaneIntroMultiplier : public Multiplier
    {
    public:
        NightbaneIntroMultiplier(PlayerbotAI* ai) : Multiplier(ai, "nightbane intro") {}
        float GetValue(ai::Action* action) override
        {
            if (!action || !Karazhan::GetNightbaneIntroBoss(ai)) return 1.0f;
            std::string const name = action->getName();
            if (name.find("nightbane ") == 0 || name == "disable nightbane fight strategy" || name == "dire bear form" || name == "bear form") return 1.0f;
            if (name == "follow" || name == "move behind" || name == "caster form" || name == "attack anything" ||
                dynamic_cast<MovementAction*>(action) || dynamic_cast<AttackAction*>(action)) return 0.0f;
            return 1.0f;
        }
    };

    class NightbaneControlMultiplier : public Multiplier
    {
    public:
        NightbaneControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "nightbane control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action) return 1.0f;
            auto const fight = Karazhan::GetNightbaneEncounter(ai);
            if (!fight.active) return 1.0f;
            std::string const name = action->getName();
            if (name.find("nightbane ") == 0 || name == "disable nightbane fight strategy" || name == "disable karazhan strategy") return 1.0f;
            bool const escape = Karazhan::NightbaneEscaping(ai);
            // MeleeAction inherits AttackAction; admit it before the generic attack block.
            if (name == "melee") return !escape && Karazhan::NightbaneAllowsAttack(ai, AI_VALUE(Unit*, "current target")) ? 1.0f : 0.0f;
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "attack anything" || name == "select new target") return 0.0f;
            bool const support = Karazhan::NightbaneSupport(ai, bot);
            bool const main = bot == Karazhan::GetAttumenMainTank(ai);
            // Generic Fear Ward is a self buff with a 3 min cooldown: 2026-10-23 it was
            // spent on the priest, so Bellowing Roar feared the main tank three times.
            if (name == "fear ward") return 0.0f;
            bool const movement = dynamic_cast<MovementAction*>(action) || name == "follow" || name == "move behind" ||
                name == "charge" || name == "intercept" || name.find("feral charge") == 0 || name == "blink" || name.find("jump") != std::string::npos;
            // Generic flee picks arbitrary spots: into a cone, a patch or barrage range.
            if (name == "flee" && (escape || (support && bot->GetHealthPercent() > 35.0f))) return 0.0f;
            if (movement)
            {
                // The escape owns the route out of Charred Earth / Rain of Bones.
                if (escape) return 0.0f;
                // The main tank is walking the boss to a new spot: no generic pull-back to melee.
                if (main && Karazhan::NightbaneTankDragging(ai)) return 0.0f;
                // Pull 4: after each turn, reach melee pulled the main tank to 2-4 yd from the
                // boss's centre (combat reach 10.5) at a new angle; at that range a 3 yd step
                // swings the facing 50 deg+. In reach it holds its tank spot.
                if (main && !fight.air && (name == "reach melee" || name == "move into melee") &&
                    bot->CanReachWithMeleeAttack(fight.boss)) return 0.0f;
                // Behind the boss is Tail Sweep (30 yd, 82 deg); follow drags support into the cones.
                if (name == "follow" || name == "move behind") return 0.0f;
                if (support && (name == "reach melee" || name == "move into melee")) return 0.0f;
                // Landing path: AttackClosestEnemy must find the main tank on the spot.
                // It holds there; nobody else chases a skeleton onto it.
                if (fight.air && fight.landing && name.find("nightbane ") != 0)
                {
                    if (main) return 0.0f;
                    Unit* target = action->GetTarget();
                    if (target && std::hypot(target->GetPositionX() - NightbanePolicy::LAND_X,
                        target->GetPositionY() - NightbanePolicy::LAND_Y) < NightbanePolicy::AIR_INNER_TRIGGER) return 0.0f;
                }
                bool const backoff = Karazhan::NightbaneBackoff(ai);
                if (!fight.air && !backoff && !main)
                {
                    Unit* focus = Karazhan::GetNightbaneTarget(ai);
                    // Ground melee walk to a flank slot via "nightbane position"; a straight
                    // reach/charge would cross the breath or tail cone.
                    if (!support && focus == fight.boss && (name == "reach melee" || name == "move into melee" ||
                        name == "charge" || name == "intercept" || name.find("feral charge") == 0)) return 0.0f;
                    if (support && (name == "reach spell" || name == "reach party member to heal"))
                    {
                        Unit* target = action->GetTarget();
                        if (!target) target = focus;
                        if (target && sServerFacade.GetDistance2d(bot, target) <= (PlayerbotAI::IsHeal(bot) ? 36.0f : 28.0f) &&
                            bot->IsWithinLOSInMap(target)) return 0.0f;
                    }
                }
            }
            if (dynamic_cast<CastSpellAction*>(action) && !dynamic_cast<CastHealingSpellAction*>(action))
            {
                std::string spellName = name;
                auto suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (!Karazhan::NightbaneAllowsSpell(ai, spell, action->GetTarget()))
                {
                    GroupBotTrace::LogReason(ai, "nightbane|" + name, "taunt_threat_or_healer_damage", action->GetTarget());
                    return 0.0f;
                }
            }
            return 1.0f;
        }
    };

    class AttumenControlMultiplier : public Multiplier
    {
    public:
        AttumenControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "attumen control") {}
        float GetValue(ai::Action* action) override
        {
            if (!action || !Karazhan::GetAttumenEncounter(ai).active) return 1.0f;
            std::string const name = action->getName();
            if (name == "attumen coordinate" || name == "attumen position" || name == "attumen decurse" ||
                name == "disable attumen fight strategy" || name == "disable karazhan strategy") return 1.0f;
            // Keep healing and defenses available through the entire mount wait.
            if (dynamic_cast<CastHealingSpellAction*>(action)) return 1.0f;
            // MeleeAction derives from AttackAction and MovementAction; gate it on
            // the focus/damage-safe rule before both blocks below, or it is always 0
            // (the old check at the end of this function was unreachable, 2026-11-04).
            if (name == "melee")
                return Karazhan::AttumenAllowsAttack(ai, context->GetValue<Unit*>("current target")->Get()) ? 1.0f : 0.0f;
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "attack anything" || name == "select new target") return 0.0f;
            if (dynamic_cast<MovementAction*>(action)) return 0.0f;
            if (name == "charge" || name == "intercept" || name == "feral charge" || name == "blink" ||
                name == "chase jump" || name.find("jump::") == 0) return 0.0f;
            // Single-target focus applies to tanks too: avoid splitting Midnight
            // damage or breaking the mounted threat reset with offensive AoE.
            if (IsCasterDamageAoeAction(action) || name == "multi-shot" || name == "cleave" || name == "blade flurry" ||
                name == "magma totem" || name == "fire nova totem" || name == "explosive trap" ||
                name == "sweeping strikes") return 0.0f;
            if (dynamic_cast<CastSpellAction*>(action))
            {
                std::string spellName = name;
                auto suffix = spellName.find(" on party");
                if (suffix != std::string::npos) spellName.erase(suffix);
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
                if (!Karazhan::AttumenAllowsSpell(ai, spell, action->GetTarget()))
                {
                    GroupBotTrace::LogReason(ai, "attumen|" + name, "focus_threat_or_aoe_gate", action->GetTarget());
                    return 0.0f;
                }
            }
            return 1.0f;
        }
    };
}

void AranFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end aran fight", NextAction::array(0, new NextAction("disable aran fight strategy", 110.0f), nullptr)));
    triggers.push_back(new TriggerNode("aran mechanic", NextAction::array(0,
        new NextAction("aran immunity", 125.0f), new NextAction("aran move", 120.0f), new NextAction("aran position", 78.0f), new NextAction("aran coordinate", 106.0f),
        new NextAction("aran dispel", 105.0f), new NextAction("aran brace", 104.0f), new NextAction("aran banish", 86.0f), new NextAction("aran interrupt", 84.0f), nullptr)));
}
void AranFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("aran mechanic", NextAction::array(0,
        new NextAction("aran immunity", 125.0f), new NextAction("aran move", 120.0f), new NextAction("aran coordinate", 106.0f),
        new NextAction("aran dispel", 105.0f), new NextAction("aran interrupt", 84.0f), nullptr)));
}
void AranFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end aran fight", NextAction::array(0, new NextAction("disable aran fight strategy", 110.0f), nullptr)));
}
void AranFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void AranFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new AranControlMultiplier(ai)); }
void AranFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

void IllhoofFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end ilhoof fight", NextAction::array(0, new NextAction("disable ilhoof fight strategy", 110.0f), nullptr)));
    triggers.push_back(new TriggerNode("ilhoof coordinate", NextAction::array(0,
        new NextAction("ilhoof coordinate", 106.0f), new NextAction("ilhoof position", 78.0f),
        new NextAction("ilhoof sacrifice heal", 85.0f), new NextAction("ilhoof chain damage", 65.0f), nullptr)));
    if (ai->GetBot()->getClass() == CLASS_WARLOCK)
        triggers.push_back(new TriggerNode("ilhoof coordinate", NextAction::array(0,
            new NextAction("ilhoof corruption", 62.0f), new NextAction("ilhoof curse of agony", 61.0f),
            new NextAction("ilhoof seed of corruption", 60.0f), nullptr)));
    if (ai->GetBot()->getClass() == CLASS_MAGE)
        triggers.push_back(new TriggerNode("ilhoof coordinate", NextAction::array(0, new NextAction("ilhoof blizzard", 60.0f), nullptr)));
    if (ai->GetBot()->getClass() == CLASS_PALADIN)
        triggers.push_back(new TriggerNode("ilhoof coordinate", NextAction::array(0, new NextAction("ilhoof consecration", 79.0f), nullptr)));
}
void IllhoofFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("ilhoof coordinate", NextAction::array(0, new NextAction("ilhoof coordinate", 106.0f), nullptr)));
}
void IllhoofFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end ilhoof fight", NextAction::array(0, new NextAction("disable ilhoof fight strategy", 110.0f), nullptr)));
}
void IllhoofFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void IllhoofFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new IllhoofControlMultiplier(ai)); }
void IllhoofFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

void CuratorFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end curator fight", NextAction::array(0, new NextAction("disable curator fight strategy", 110.0f), nullptr)));
    triggers.push_back(new TriggerNode("curator coordinate", NextAction::array(0, new NextAction("curator coordinate", 106.0f), nullptr)));
    // Spread between casts, below emergency healing; avoid a movement reaction
    // repeatedly interrupting the very DPS required to finish each flare.
    triggers.push_back(new TriggerNode("curator spread", NextAction::array(0, new NextAction("curator spread", 78.0f), nullptr)));
    triggers.push_back(new TriggerNode("curator bolt support", NextAction::array(0, new NextAction("curator bolt support", 76.0f), nullptr)));
    switch (ai->GetBot()->getClass())
    {
        case CLASS_DRUID:
            triggers.push_back(new TriggerNode("curator tank threat", NextAction::array(0,
                new NextAction("mangle (bear)", 89.0f), new NextAction("enrage", 88.0f),
                new NextAction("lacerate", 87.0f), new NextAction("maul", 86.0f), nullptr)));
            break;
        case CLASS_WARRIOR:
            triggers.push_back(new TriggerNode("curator tank threat", NextAction::array(0,
                new NextAction("shield slam", 89.0f), new NextAction("revenge", 88.0f),
                new NextAction("devastate", 87.0f), nullptr)));
            break;
        case CLASS_MAGE:
        {
            bool const fire = AiFactory::GetPlayerSpecTab(ai->GetBot()) == 1;
            triggers.push_back(new TriggerNode("curator non arcane damage",
                NextAction::array(0, new NextAction(fire ? "fireball" : "frostbolt", 26.0f),
                    new NextAction(fire ? "frostbolt" : "fireball", 25.0f), nullptr)));
            triggers.push_back(new TriggerNode("curator burst",
                NextAction::array(0, new NextAction("arcane power", 75.0f), new NextAction("combustion", 75.0f), nullptr)));
            break;
        }
        case CLASS_HUNTER:
            triggers.push_back(new TriggerNode("curator burst", NextAction::array(0, new NextAction("rapid fire", 75.0f), nullptr)));
            break;
        case CLASS_ROGUE:
            triggers.push_back(new TriggerNode("curator burst", NextAction::array(0, new NextAction("adrenaline rush", 75.0f), nullptr)));
            break;
        case CLASS_PALADIN:
            triggers.push_back(new TriggerNode("curator tank threat", NextAction::array(0,
                new NextAction("righteous fury", 89.0f), new NextAction("judgement", 88.0f),
                new NextAction("seal of righteousness", 87.0f), new NextAction("avenger's shield", 86.0f),
                new NextAction("consecration", 85.0f), nullptr)));
            triggers.push_back(new TriggerNode("curator burst", NextAction::array(0, new NextAction("avenging wrath", 75.0f), nullptr)));
            break;
        case CLASS_SHAMAN:
            triggers.push_back(new TriggerNode("curator burst",
                NextAction::array(0, new NextAction("bloodlust", 75.0f), new NextAction("heroism", 75.0f), nullptr)));
            break;
    }
}
void CuratorFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("curator coordinate", NextAction::array(0, new NextAction("curator coordinate", 106.0f), nullptr)));
}
void CuratorFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end curator fight", NextAction::array(0, new NextAction("disable curator fight strategy", 110.0f), nullptr)));
}
void CuratorFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void CuratorFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new CuratorControlMultiplier(ai)); }
void CuratorFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

void MaidenFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end maiden fight", NextAction::array(0, new NextAction("disable maiden fight strategy", 110.0f), nullptr)));
    triggers.push_back(new TriggerNode("maiden coordinate", NextAction::array(0, new NextAction("maiden coordinate", 106.0f), nullptr)));
    // Holy Fire ticks ~1750 every 2 s for 12 s; above ordinary heals, below emergency saves.
    triggers.push_back(new TriggerNode("maiden dispel", NextAction::array(0, new NextAction("maiden dispel", 89.0f), nullptr)));
    // Spread between casts; Holy Wrath is periodic (25-35 s), so it needs no cast interrupt.
    triggers.push_back(new TriggerNode("maiden position", NextAction::array(0, new NextAction("maiden position", 80.0f), nullptr)));
}
void MaidenFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("maiden coordinate", NextAction::array(0, new NextAction("maiden coordinate", 106.0f), nullptr)));
}
void MaidenFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end maiden fight", NextAction::array(0, new NextAction("disable maiden fight strategy", 110.0f), nullptr)));
}
void MaidenFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void MaidenFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new MaidenControlMultiplier(ai)); }
void MaidenFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

void NightbaneFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end nightbane fight", NextAction::array(0, new NextAction("disable nightbane fight strategy", 110.0f), nullptr)));
    // Charred Earth ticks 2187 fire every 3 s; Rain of Bones 351 every 0.4 s.
    triggers.push_back(new TriggerNode("nightbane escape", NextAction::array(0, new NextAction("nightbane move", 120.0f), nullptr)));
    triggers.push_back(new TriggerNode("nightbane coordinate", NextAction::array(0, new NextAction("nightbane coordinate", 106.0f), nullptr)));
    // Searing Cinders ticks 500 every 3 s for 18 s; above ordinary heals, below emergency saves.
    triggers.push_back(new TriggerNode("nightbane dispel", NextAction::array(0, new NextAction("nightbane dispel", 89.0f), nullptr)));
    triggers.push_back(new TriggerNode("nightbane fear counter", NextAction::array(0, new NextAction("nightbane fear counter", 88.0f), nullptr)));
    // Flank/air-camp placement between casts.
    triggers.push_back(new TriggerNode("nightbane position", NextAction::array(0, new NextAction("nightbane position", 80.0f), nullptr)));
}
void NightbaneFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("nightbane escape", NextAction::array(0, new NextAction("nightbane move", 120.0f), nullptr)));
    triggers.push_back(new TriggerNode("nightbane coordinate", NextAction::array(0, new NextAction("nightbane coordinate", 106.0f), nullptr)));
}
void NightbaneFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end nightbane fight", NextAction::array(0, new NextAction("disable nightbane fight strategy", 110.0f), nullptr)));
    // Intro flight: the main tank shifts and waits on its landing spot (the boss attacks
    // the closest player 2 s after landing), the raid stages on the predicted flanks.
    triggers.push_back(new TriggerNode("nightbane intro tank form", NextAction::array(0, new NextAction("dire bear form", 96.0f), nullptr)));
    triggers.push_back(new TriggerNode("nightbane position", NextAction::array(0, new NextAction("nightbane position", 95.0f), nullptr)));
}
void NightbaneFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void NightbaneFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new NightbaneControlMultiplier(ai)); }
void NightbaneFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void NightbaneFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new NightbaneIntroMultiplier(ai)); }

void AttumenFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end attumen fight", NextAction::array(0, new NextAction("disable attumen fight strategy", 110.0f), nullptr)));
    triggers.push_back(new TriggerNode("attumen coordinate", NextAction::array(0, new NextAction("attumen coordinate", 106.0f), nullptr)));
    triggers.push_back(new TriggerNode("attumen position", NextAction::array(0, new NextAction("attumen position", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("attumen decurse", NextAction::array(0, new NextAction("attumen decurse", 75.0f), nullptr)));
    triggers.push_back(new TriggerNode("attumen disarm", NextAction::array(0, new NextAction("disarm", 75.0f), nullptr)));
}
void AttumenFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("attumen coordinate", NextAction::array(0, new NextAction("attumen coordinate", 106.0f), nullptr)));
}
void AttumenFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end attumen fight", NextAction::array(0, new NextAction("disable attumen fight strategy", 110.0f), nullptr)));
}
void AttumenFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { InitNonCombatTriggers(triggers); }
void AttumenFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new AttumenControlMultiplier(ai)); }
void AttumenFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

void KarazhanDungeonStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("spellfilcher position",
        NextAction::array(0, new NextAction("spellfilcher position", 85.0f), nullptr)));
    triggers.push_back(new TriggerNode("opera spotlight position",
        NextAction::array(0, new NextAction("opera spotlight position", 85.0f), nullptr)));
    // Overload reaches 3200 by its fourth tick: leaving the blast outranks healing.
    triggers.push_back(new TriggerNode("watchman overload", NextAction::array(0, new NextAction("watchman overload", 120.0f), nullptr)));
    triggers.push_back(new TriggerNode("watchman tank", NextAction::array(0, new NextAction("watchman tank", 106.0f), nullptr)));
    triggers.push_back(new TriggerNode("watchman separate", NextAction::array(0, new NextAction("watchman separate", 86.0f), nullptr)));
    // Spread between casts, below emergency healing.
    triggers.push_back(new TriggerNode("watchman spread", NextAction::array(0, new NextAction("watchman spread", 78.0f), nullptr)));
    // Fleshbeast & Greater Fleshbeast trash: split/taunt loose mobs, avoid 10 yd frontal cones,
    // use defensives if targeted, and heal Gaping Maw bleed.
    triggers.push_back(new TriggerNode("fleshbeast tank", NextAction::array(0, new NextAction("fleshbeast tank", 106.0f), nullptr)));
    triggers.push_back(new TriggerNode("fleshbeast escape", NextAction::array(0, new NextAction("fleshbeast escape", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("fleshbeast defensive", NextAction::array(0, new NextAction("fleshbeast defensive", 102.0f), nullptr)));
    triggers.push_back(new TriggerNode("fleshbeast heal", NextAction::array(0, new NextAction("fleshbeast heal", 92.0f), nullptr)));
    triggers.push_back(new TriggerNode("fleshbeast position", NextAction::array(0, new NextAction("fleshbeast position", 82.0f), nullptr)));
	triggers.push_back(new TriggerNode(
		"start netherspite fight",
		NextAction::array(0, new NextAction("enable netherspite fight strategy", 100.0f), NULL)));

	triggers.push_back(new TriggerNode(
		"start prince malchezaar fight",
		NextAction::array(0, new NextAction("enable prince malchezaar fight strategy", 100.0f), NULL)));

	triggers.push_back(new TriggerNode(
		"mana warp low health",
		NextAction::array(0, new NextAction("mana warp stun", 95.0f), NULL)));
}

void KarazhanDungeonStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Gaping Maw persists after combat and ticks for 1150 / 3 s.
    triggers.push_back(new TriggerNode("fleshbeast heal", NextAction::array(0, new NextAction("fleshbeast heal", 92.0f), nullptr)));
}

void KarazhanDungeonStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // As a reaction a MovementAction interrupts the current cast.
    triggers.push_back(new TriggerNode("watchman overload", NextAction::array(0, new NextAction("watchman overload", 120.0f), nullptr)));
    triggers.push_back(new TriggerNode("fleshbeast tank", NextAction::array(0, new NextAction("fleshbeast tank", 106.0f), nullptr)));
    triggers.push_back(new TriggerNode("fleshbeast escape", NextAction::array(0, new NextAction("fleshbeast escape", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("fleshbeast defensive", NextAction::array(0, new NextAction("fleshbeast defensive", 102.0f), nullptr)));
	triggers.push_back(new TriggerNode(
		"mana warp low health",
		NextAction::array(0, new NextAction("mana warp stun", 95.0f), NULL)));
}

void KarazhanDungeonStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new SpellfilcherPositionMultiplier(ai));
    multipliers.push_back(new WatchmanControlMultiplier(ai));
    multipliers.push_back(new FleshbeastControlMultiplier(ai));
}

void NetherspiteFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // The ordinary frostbolt fallback is ACTION_IDLE and can be starved by
    // raid utility. Supply a sustained single-target action as on Curator.
    if (ai->GetBot()->getClass() == CLASS_MAGE)
    {
        int spec = AiFactory::GetPlayerSpecTab(ai->GetBot());
        triggers.push_back(new TriggerNode("netherspite mage damage", NextAction::array(0,
            new NextAction(spec == 1 ? "fireball" : spec == 0 ? "arcane blast" : "frostbolt", 26.0f),
            new NextAction(spec == 0 ? "arcane missiles" : spec == 1 ? "frostbolt" : "fireball", 25.0f), nullptr)));
        if (spec == 2)
            triggers.push_back(new TriggerNode("ice barrier", NextAction::array(0, new NextAction("ice barrier", 28.0f), nullptr)));
    }
    triggers.push_back(new TriggerNode("end netherspite fight", NextAction::array(0, new NextAction("disable netherspite fight strategy", 110.0f), nullptr)));
    triggers.push_back(new TriggerNode("netherspite move", NextAction::array(0, new NextAction("netherspite move", 109.0f), nullptr)));
    triggers.push_back(new TriggerNode("netherspite coordinate", NextAction::array(0, new NextAction("netherspite coordinate", 106.0f), nullptr)));
}
void NetherspiteFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("netherspite move", NextAction::array(0, new NextAction("netherspite move", 109.0f), nullptr)));
    triggers.push_back(new TriggerNode("netherspite coordinate", NextAction::array(0, new NextAction("netherspite coordinate", 106.0f), nullptr)));
}
void NetherspiteFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers) { InitCombatTriggers(triggers); }
void NetherspiteFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end netherspite fight", NextAction::array(0, new NextAction("disable netherspite fight strategy", 110.0f), nullptr)));
}
void NetherspiteFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new NetherspiteControlMultiplier(ai)); }
void NetherspiteFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

void PrinceMalchezaarFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end prince malchezaar fight", NextAction::array(0, new NextAction("disable prince malchezaar fight strategy", 110.0f), nullptr)));
    triggers.push_back(new TriggerNode("prince move", NextAction::array(0, new NextAction("prince move", 109.0f), nullptr)));
    triggers.push_back(new TriggerNode("prince coordinate", NextAction::array(0, new NextAction("prince coordinate", 106.0f), nullptr)));
    triggers.push_back(new TriggerNode("prince support", NextAction::array(0,
        new NextAction("prince defensive", 98.0f), new NextAction("prince heal", 97.0f), new NextAction("prince dispel", 82.0f),
        new NextAction("prince burst", 27.0f), nullptr)));
    if (ai->GetBot()->getClass() == CLASS_MAGE)
    {
        int spec = AiFactory::GetPlayerSpecTab(ai->GetBot());
        triggers.push_back(new TriggerNode("prince support", NextAction::array(0,
            new NextAction(spec == 1 ? "fireball" : spec == 0 ? "arcane blast" : "frostbolt", 26.0f),
            new NextAction(spec == 0 ? "arcane missiles" : spec == 1 ? "frostbolt" : "fireball", 25.0f), nullptr)));
    }
}

void PrinceMalchezaarFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    InitCombatTriggers(triggers);
}

void PrinceMalchezaarFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end prince malchezaar fight",
        NextAction::array(0, new NextAction("disable prince malchezaar fight strategy", 110.0f), nullptr)));
}
void PrinceMalchezaarFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("prince move", NextAction::array(0, new NextAction("prince move", 109.0f), nullptr)));
    triggers.push_back(new TriggerNode("prince coordinate", NextAction::array(0, new NextAction("prince coordinate", 106.0f), nullptr)));
}
void PrinceMalchezaarFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new PrinceControlMultiplier(ai)); }
void PrinceMalchezaarFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void PrinceMalchezaarFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
