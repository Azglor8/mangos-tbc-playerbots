#include "playerbot/playerbot.h"
#include "ShatteredHallsDungeonStrategies.h"
#include "ShatteredHallsDungeonHelpers.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "playerbot/ServerFacade.h"
#include "Spells/SpellMgr.h"
#include "CcAoeSafety.h"
#include "playerbot/GroupBotTrace.h"

using namespace ai;
using namespace ai::ShatteredHalls;

namespace
{
    // Any evacuation escape stays eligible under every evacuation multiplier.
    // Nethekurse keeps spawning shadow fissures while Dark Spin channels, so a
    // bot can be inside BOTH hazards at once; with per-mechanic allowlists the
    // two multipliers zeroed each other's escape and the bot froze mid-void-zone
    // (observed 25 Aug: Cish locked at fissure distance 0.00, Ikpi at 5.95yd,
    // both dead without executing another action).
    bool IsEvacuationAction(std::string const& name)
    {
        return name == "nethekurse escape shadow fissure" ||
            name == "nethekurse escape dark spin" ||
            name == "omrogg escape burning maul" ||
            name == "kargath escape blade dance";
    }

    // While the bot stands inside a shadow fissure nothing else may win the
    // next tick: follow, reach spell, assist movement or melee approach would
    // all pull the bot straight back into the void zone. Only evacuation
    // escapes and the strategy teardown stay eligible. Heals are deliberately
    // suppressed for the short evacuation window, matching Thorngrin.
    class FissureEvacuationMultiplier : public Multiplier
    {
    public:
        FissureEvacuationMultiplier(PlayerbotAI* ai) : Multiplier(ai, "shattered halls fissure evacuation") {}

        float GetValue(Action* action) override
        {
            if (!action || !IsBotInShadowFissureDanger(ai))
                return 1.0f;

            std::string const& name = action->getName();
            return IsEvacuationAction(name) ||
                name == "disable shattered halls strategy" ? 1.0f : 0.0f;
        }
    };

    class DarkSpinEvacuationMultiplier : public Multiplier
    {
    public:
        DarkSpinEvacuationMultiplier(PlayerbotAI* ai) : Multiplier(ai, "nethekurse dark spin evacuation") {}

        float GetValue(Action* action) override
        {
            if (!action)
                return 1.0f;

            Unit* nethekurse = FindBoss(ai, NPC_GRAND_WARLOCK_NETHEKURSE);
            if (!nethekurse || !IsCastingDarkSpin(nethekurse))
                return 1.0f;

            // Ranged bots keep fighting from outside the whirl radius: only a
            // bot actually inside the danger zone is locked to evacuation.
            // Melee and the tank are held OUT for the whole channel instead.
            // Releasing them at the danger boundary made them walk straight
            // back in and oscillate escape/re-approach for the entire spin
            // (observed 25 Aug: the tank pulled the boss, then never landed a
            // single melee hit - growl failed out of range while the spin
            // wrecked the healers). The +2yd margin over the escape's safe
            // distance adds the same hysteresis the fissure hold uses.
            float const holdBoundary = ai->IsRanged(bot) ? DARK_SPIN_DANGER_DISTANCE
                                                         : DARK_SPIN_SAFE_DISTANCE + 2.0f;
            if (bot->GetDistance(nethekurse) >= holdBoundary)
                return 1.0f;

            std::string const& name = action->getName();
            return IsEvacuationAction(name) ||
                name == "disable nethekurse fight strategy" ? 1.0f : 0.0f;
        }
    };

    class BladeDanceEvacuationMultiplier : public Multiplier
    {
    public:
        BladeDanceEvacuationMultiplier(PlayerbotAI* ai) : Multiplier(ai, "kargath blade dance evacuation") {}

        float GetValue(Action* action) override
        {
            if (!action)
                return 1.0f;

            Unit* kargath = FindBoss(ai, NPC_WARCHIEF_KARGATH_BLADEFIST);
            if (!kargath || !IsBladeDancing(kargath))
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "kargath pause dps") return 1.0f;
            if (name == "kargath reach cc") return bot->GetDistance(kargath) >= BLADE_DANCE_DANGER_DISTANCE ? 1.0f : 0.0f;
            if (IsEvacuationAction(name) || name == "kargath hold arena" ||
                name == "disable kargath fight strategy") return 1.0f;
            // Allow healing/support throughout the dance. Movement ownership
            // prevents re-approach; there is no global escape-only action lock.
            if (dynamic_cast<CastSpellAction*>(action))
            {
                std::string canonical = name;
                size_t suffix = canonical.find(" on party");
                if (suffix != std::string::npos) canonical.erase(suffix);
                uint32 id = context->GetValue<uint32>("spell id", canonical)->Get();
                SpellEntry const* info = sServerFacade.LookupSpellInfo(id);
                Unit* target = action->GetTarget();
                if (info && IsPositiveSpell(info, bot, target ? target : bot)) return 1.0f;
            }
            if (bot->GetDistance(kargath) < BLADE_DANCE_DANGER_DISTANCE) return 0.0f;
            // Melee never chases the dancing boss; it may attack local adds
            // when they are away from the whirl, while ranged keeps casting.
            if (!ai->IsRanged(bot) && (action->GetTarget() == kargath ||
                (name == "melee" && context->GetValue<Unit*>("current target")->Get() == kargath))) return 0.0f;
            return 1.0f;
        }
    };

    class KargathArenaMultiplier : public Multiplier
    {
    public:
        KargathArenaMultiplier(PlayerbotAI* ai) : Multiplier(ai, "kargath arena control") {}
        float GetValue(Action* action) override
        {
            if (!action || !FindActiveKargath(ai)) return 1.0f;
            std::string const& name = action->getName();
            if (name == "kargath pause dps" || name == "kargath hold arena" || name == "kargath focus target" || name == "kargath reach cc" ||
                name == "kargath escape blade dance" || name == "disable kargath fight strategy" ||
                name == "disable shattered halls strategy") return 1.0f;
            // Assigned CC must remain eligible while damage is constrained.
            if (dynamic_cast<CastCrowdControlSpellAction*>(action) && !IsCasterDamageAoeAction(action)) return 1.0f;
            SpellEntry const* info = nullptr;
            if (dynamic_cast<CastSpellAction*>(action))
            {
                // Party actions append a display suffix which is not a spell name.
                std::string spellName = name;
                std::string const partySuffix = " on party";
                if (spellName.size() >= partySuffix.size() &&
                    spellName.compare(spellName.size() - partySuffix.size(), partySuffix.size(), partySuffix) == 0)
                    spellName.erase(spellName.size() - partySuffix.size());
                info = sServerFacade.LookupSpellInfo(context->GetValue<uint32>("spell id", spellName)->Get());
            }
            // Healing has AoE threat semantics even for single-target heals.
            // Keep it eligible independently of spell metadata availability.
            if (dynamic_cast<CastHealingSpellAction*>(action)) return 1.0f;
            bool const positive = info && IsPositiveSpell(info, bot, action->GetTarget());
            bool const damagingAoe = IsCasterDamageAoeAction(action) || name == "swipe" || name == "swipe (bear)" ||
                name == "multi-shot" || name == "cleave" || name == "blade flurry" || name == "magma totem" ||
                name == "fire nova totem" || name == "consecration" || name == "thunder clap" ||
                name == "chain lightning" || name == "sweeping strikes" || name == "holy nova" ||
                name == "hurricane" || name == "explosive trap" ||
                name == "whirlwind" || (!positive && (action->getThreatType() == ActionThreatType::ACTION_THREAT_AOE ||
                    (info && IsAreaOfEffectSpell(info))));
            if (damagingAoe)
            {
                GroupBotTrace::LogReason(ai, "kargath|" + name, "single_target_only", action->GetTarget());
                return 0.0f;
            }
            Unit* target = name == "melee" ? context->GetValue<Unit*>("current target")->Get() : action->GetTarget();
            if (!positive && (name == "melee" || action->getThreatType() == ActionThreatType::ACTION_THREAT_SINGLE))
            {
                if (target && bot->CanAttack(target) && target != SelectKargathTarget(ai)) return 0.0f;
                if (!KargathBossThreatSafe(ai, target))
                {
                    // AttackStop also shuts down already-running autoattacks.
                    KargathStopBossDamage(ai);
                    GroupBotTrace::LogReason(ai, "kargath|" + name, "boss_threat_95_percent", target);
                    return 0.0f;
                }
            }
            if (name == "melee")
            {
                Unit* target = context->GetValue<Unit*>("current target")->Get();
                return target && target == SelectKargathTarget(ai) &&
                    bot->CanReachWithMeleeAttack(target) ? 1.0f : 0.0f;
            }
            // MovementAction also covers assist/attack prerequisites. Preserve
            // rotations and support, but prohibit automatic target hand-offs.
            if (dynamic_cast<AttackAction*>(action) || name == "tank assist" || name == "dps assist" ||
                name == "select new target" || name == "attack anything") return 0.0f;
            if (dynamic_cast<MovementAction*>(action) && name != "set facing") return 0.0f;
            if (name == "feral charge" || name == "charge" || name == "intercept" ||
                name == "blink" || name == "chase jump" || name.find("jump::") == 0) return 0.0f;
            return 1.0f;
        }
    };
}

void ShatteredHallsDungeonStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("nethekurse shadow fissure",
        NextAction::array(0, new NextAction("nethekurse escape shadow fissure", 105.0f), NULL)));

    triggers.push_back(new TriggerNode("start nethekurse fight",
        NextAction::array(0, new NextAction("enable nethekurse fight strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode("start omrogg fight",
        NextAction::array(0, new NextAction("enable omrogg fight strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode("start kargath fight",
        NextAction::array(0, new NextAction("enable kargath fight strategy", 100.0f), NULL)));
}

void ShatteredHallsDungeonStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // The fissure is a ground hazard that ticks shortly after spawn; the
    // reaction engine lets a bot start escaping before its ordinary combat
    // update finishes the current cast or movement.
    InitCombatTriggers(triggers);
}

void ShatteredHallsDungeonStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new FissureEvacuationMultiplier(ai));
}

void ShatteredHallsDungeonStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

void NethekurseFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("nethekurse dark spin",
        NextAction::array(0, new NextAction("nethekurse escape dark spin", 105.0f), NULL)));
}

void NethekurseFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    InitCombatTriggers(triggers);
}

void NethekurseFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new DarkSpinEvacuationMultiplier(ai));
}

void NethekurseFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

void NethekurseFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end nethekurse fight",
        NextAction::array(0, new NextAction("disable nethekurse fight strategy", 100.0f), NULL)));
}

void NethekurseFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void WarbringerOmroggFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("omrogg burning maul",
        NextAction::array(0, new NextAction("omrogg escape burning maul", 105.0f), NULL)));
}

void WarbringerOmroggFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // Burning Maul is followed by an immediate Blast Wave through the server
    // SpellScript, so the escape must be able to preempt an in-progress cast.
    InitCombatTriggers(triggers);
}

// No evacuation multiplier for O'mrogg: the local script fires exactly one
// Blast Wave immediately when Burning Maul lands, so a hard action lock would
// only freeze bots after the wave has already happened. The relevance-105
// reaction trigger outruns ordinary positioning for the one dangerous moment.

void WarbringerOmroggFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end omrogg fight",
        NextAction::array(0, new NextAction("disable omrogg fight strategy", 100.0f), NULL)));
}

void WarbringerOmroggFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void WarchiefKargathFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("kargath dps threat",
        NextAction::array(0, new NextAction("kargath pause dps", 115.0f), NULL)));
    triggers.push_back(new TriggerNode("kargath blade dance",
        NextAction::array(0, new NextAction("kargath escape blade dance", 120.0f), NULL)));
    triggers.push_back(new TriggerNode("kargath arena violation",
        NextAction::array(0, new NextAction("kargath hold arena", 110.0f), NULL)));
    triggers.push_back(new TriggerNode("kargath target",
        NextAction::array(0, new NextAction("kargath focus target", 101.0f), NULL)));
    triggers.push_back(new TriggerNode("kargath position",
        NextAction::array(0, new NextAction("kargath hold arena", 75.0f), NULL)));
}

void WarchiefKargathFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("kargath dps threat",
        NextAction::array(0, new NextAction("kargath pause dps", 115.0f), NULL)));
    triggers.push_back(new TriggerNode("kargath blade dance",
        NextAction::array(0, new NextAction("kargath escape blade dance", 120.0f), NULL)));
    triggers.push_back(new TriggerNode("kargath arena violation",
        NextAction::array(0, new NextAction("kargath hold arena", 110.0f), NULL)));
}

void WarchiefKargathFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new BladeDanceEvacuationMultiplier(ai));
    multipliers.push_back(new KargathArenaMultiplier(ai));
}

void WarchiefKargathFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

void WarchiefKargathFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

void WarchiefKargathFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end kargath fight",
        NextAction::array(0, new NextAction("disable kargath fight strategy", 100.0f), NULL)));
    // A member may temporarily leave its combat engine during the party fight.
    InitCombatTriggers(triggers);
}

void WarchiefKargathFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}
