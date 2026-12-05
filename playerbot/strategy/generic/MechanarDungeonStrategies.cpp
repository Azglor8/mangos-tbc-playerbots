
#include "playerbot/playerbot.h"
#include "MechanarDungeonStrategies.h"
#include "MechanarDungeonHelpers.h"
#include "DungeonMultipliers.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/actions/AttackAction.h"
#include "playerbot/strategy/actions/MovementActions.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"
#include "Spells/SpellMgr.h"

using namespace ai;
using namespace ai::Mechanar;

namespace
{
    class SepethreaRagingFlamesEvacuationMultiplier : public Multiplier
    {
    public:
        SepethreaRagingFlamesEvacuationMultiplier(PlayerbotAI* ai) : Multiplier(ai, "sepethrea raging flames evacuation") {}
        float GetValue(ai::Action* action) override
        {
            if (!action) return 1.0f;
            uint32 now = WorldTimer::getMSTime();
            if (!lastRead || WorldTimer::getMSTimeDiff(lastRead, now) >= 200)
            {
                frame = ReadSepethreaFrame(ai);
                lastRead = now;
            }
            if (frame.boss.IsEmpty()) return 1.0f;
            std::string const& name = action->getName();
            if (name == "move away from raging flames" || name == "sepethrea healer support" ||
                name == "sepethrea focus boss" || name == "sepethrea instant damage" ||
                name == "disable nethermancer sepethrea fight strategy") return 1.0f;
            if (name == "initialize pet" || name == "health funnel") return 0.0f;
            float window = Kiting::CastWindow({bot->GetPositionX(),bot->GetPositionY()},frame.dangers);
            // Boss acquisition has its own action which does not dispatch a chase.
            // All ordinary travel uses the encounter's geometry/traffic policy instead.
            if (dynamic_cast<AttackAction*>(action) || name == "dps assist" || name == "tank assist" ||
                name == "select new target" || name == "feral charge" || name == "charge" ||
                name == "intercept" || name == "blink") return 0.0f;
            if (dynamic_cast<MovementAction*>(action) && name != "set facing") return 0.0f;
            CastSpellAction* spell = dynamic_cast<CastSpellAction*>(action);
            if (spell)
            {
                std::string canonical = name;
                size_t suffix = canonical.find(" on party");
                if (suffix != std::string::npos) canonical.erase(suffix);
                uint32 id = context->GetValue<uint32>("spell id",canonical)->Get();
                SpellEntry const* info = sServerFacade.LookupSpellInfo(id);
                if (!info) return frame.pursued ? 0.0f : 1.0f;
                Unit* target = action->GetTarget();
                bool positive = IsPositiveSpell(info,bot,target ? target : bot);
                if (!positive && target && target->GetEntry()==NPC_RAGING_FLAMES) return 0.0f;
                float seconds = GetSpellCastTime(info,bot)/1000.0f;
                if (IsChanneledSpell(info)) seconds = std::max(seconds,GetSpellDuration(info)/1000.0f);
                if (seconds>0)
                {
                    if (!Kiting::CanFinishCast(window,seconds)) return 0.0f;
                    if (frame.pursued) return 0.0f; // Instants own active pursuit; hard casts use the pause.
                    // Observed stationary Inferno creates a real cast window even
                    // while the flame still lists this bot as its fixation target.
                    return positive ? 2.0f : (frame.stationaryFlames ? 3.0f : 1.0f);
                }
                // Instant actions retain their ordinary spell/GCD/range checks.
                return positive ? 3.0f : ((bot->IsMoving() || frame.pursued) ? 3.0f : 1.0f);
            }
            return 1.0f;
        }
    private:
        SepethreaFrame frame;
        uint32 lastRead = 0;
    };
    // Pathaleon Domination protection: suppress melee/reach attacks whose
    // resolved target is a member of our own group (mind-controlled ally).
    // Selection guards exclude them first; this covers forced/commanded cases.
    // Arcane Explosion evacuation: while the 1.5s cast runs, only the escape
    // (ranged/healers sprinting past 33y) and teardown may act. Tank/melee
    // hold the boss and eat it; the escape trigger never fires for them.
    class PathaleonExplosionEvacuationMultiplier : public Multiplier
    {
    public:
        PathaleonExplosionEvacuationMultiplier(PlayerbotAI* ai) : Multiplier(ai, "pathaleon explosion evacuation") {}
        float GetValue(ai::Action* action) override
        {
            if (!action)
                return 1.0f;
            if (!PathaleonExplosionCasting(ai))
                return 1.0f;
            std::string const& name = action->getName();
            if (name == "move away from pathaleon explosion" ||
                name == "disable pathaleon the calculator fight strategy")
                return 1.0f;
            return 0.0f;
        }
    };
    // Cast protection: while the bot has an in-flight beneficial cast-time
    // spell (Greater Heal etc.), suppress everything that would break it or
    // pointlessly replace it. Movement breaks casts server-side; target
    // switches and DPS/assist picks steal ticks; another long cast is churn.
    // Instant emergency casts (shield, pain suppression, renew) pass through,
    // and the explosion escape deliberately interrupts via its own Execute.
    class PathaleonCastProtectionMultiplier : public Multiplier
    {
    public:
        PathaleonCastProtectionMultiplier(PlayerbotAI* ai) : Multiplier(ai, "pathaleon cast protection") {}
        float GetValue(ai::Action* action) override
        {
            if (!action)
                return 1.0f;

            Unit* boss = FindPathaleon(ai);
            if (!boss || !boss->IsInCombat())
                return 1.0f;

            Spell* current = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            if (!current)
                current = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
            if (!current || !current->m_spellInfo)
                return 1.0f;

            SpellEntry const* info = current->m_spellInfo;
            float seconds = GetSpellCastTime(info, bot) / 1000.0f;
            if (IsChanneledSpell(info))
                seconds = std::max(seconds, GetSpellDuration(info) / 1000.0f);
            if (seconds <= 0.0f || !IsPositiveSpell(info, bot, bot))
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "move away from pathaleon explosion" ||
                name == "disable pathaleon the calculator fight strategy")
                return 1.0f;

            if (dynamic_cast<MovementAction*>(action))
                return 0.0f;

            if (name == "dps assist" || name == "tank assist" ||
                name == "select new target" || name == "attack anything" ||
                name == "reach melee" || name == "reach spell" ||
                name == "follow" || name == "flee")
                return 0.0f;

            if (CastSpellAction* spellAction = dynamic_cast<CastSpellAction*>(action))
            {
                std::string canonical = name;
                size_t suffix = canonical.find(" on party");
                if (suffix != std::string::npos)
                    canonical.erase(suffix);
                uint32 id = context->GetValue<uint32>("spell id", canonical)->Get();
                SpellEntry const* other = sServerFacade.LookupSpellInfo(id);
                if (!other)
                    return 0.0f;
                float otherSeconds = GetSpellCastTime(other, bot) / 1000.0f;
                if (IsChanneledSpell(other))
                    otherSeconds = std::max(otherSeconds, GetSpellDuration(other) / 1000.0f);
                if (otherSeconds > 0.0f)
                    return 0.0f;
            }

            return 1.0f;
        }
    };
    class PathaleonDominatedProtectionMultiplier : public Multiplier
    {    public:
        PathaleonDominatedProtectionMultiplier(PlayerbotAI* ai) : Multiplier(ai, "pathaleon dominated protection") {}
        float GetValue(ai::Action* action) override
        {
            if (!action)
                return 1.0f;

            Unit* boss = FindPathaleon(ai);
            if (!boss || !boss->IsInCombat())
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "disable pathaleon the calculator fight strategy")
                return 1.0f;

            Unit* target = action->GetTarget();
            if (target && PlayerbotAI::IsGroupMember(bot, target) &&
                !sServerFacade.IsFriendlyTo(bot, target) &&
                (!bot->duel || bot->duel->opponent != target))
                return 0.0f;

            return 1.0f;
        }
    };
    class CapacitusReflectiveShieldMultiplier : public Multiplier
    {
    public:
        CapacitusReflectiveShieldMultiplier(PlayerbotAI* ai) : Multiplier(ai, "capacitus reflective shield") {}

        // Before: float GetValue(Action* action) override
        // ScriptDevAI also exposes a global Action symbol; use the PlayerBots type explicitly.
        float GetValue(ai::Action* action) override
        {
            if (!action)
                return 1.0f;

            Unit* boss = FindCapacitus(ai);
            if (!boss || action->GetTarget() != boss)
                return 1.0f;

            if (IsCapacitusReflectingMagic(ai))
            {
                CastSpellAction* spellAction = dynamic_cast<CastSpellAction*>(action);
                if (!spellAction)
                    return 1.0f;

                uint32 const spellId = AI_VALUE2(uint32, "spell id", spellAction->getName());
                SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
                return spellInfo && IsPositiveSpell(spellInfo, bot, boss) ? 1.0f : 0.0f;
            }

            if (IsCapacitusReflectingDamage(ai) && !PlayerbotAI::IsTank(bot) &&
                (dynamic_cast<AttackAction*>(action) || dynamic_cast<CastMeleeSpellAction*>(action)))
            {
                return 0.0f;
            }

            return 1.0f;
        }
    };

    class CapacitusPolarityPositioningMultiplier : public Multiplier
    {
    public:
        CapacitusPolarityPositioningMultiplier(PlayerbotAI* ai) : Multiplier(ai, "capacitus polarity positioning") {}

        // Before: float GetValue(Action* action) override
        // ScriptDevAI also exposes a global Action symbol; use the PlayerBots type explicitly.
        float GetValue(ai::Action* action) override
        {
            if (!action || !FindNearbyOppositePolarity(ai))
                return 1.0f;

            std::string const& name = action->getName();
            if (name == "capacitus separate polarity" || name == "disable mechano-lord capacitus fight strategy")
                return 1.0f;

            return name == "follow" || name == "reach spell" || name == "dps assist" ||
                name == "tank assist" || name == "attack anything" || name == "select new target" ? 0.0f : 1.0f;
        }
    };
}

void MechanarDungeonStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
	triggers.push_back(new TriggerNode(
		"start nethermancer sepethrea fight",
		NextAction::array(0, new NextAction("enable nethermancer sepethrea fight strategy", 100.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "start mechano-lord capacitus fight",
        NextAction::array(0, new NextAction("enable mechano-lord capacitus fight strategy", 100.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "start pathaleon the calculator fight",
        NextAction::array(0, new NextAction("enable pathaleon the calculator fight strategy", 100.0f), NULL)));
}

void NethermancerSepethreaFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
	triggers.push_back(new TriggerNode(
		"raging flames too close",
		NextAction::array(0, new NextAction("move away from raging flames", 100.0f), NULL)));
    triggers.push_back(new TriggerNode("sepethrea healer support",
        NextAction::array(0, new NextAction("sepethrea healer support", 95.0f), NULL)));
    triggers.push_back(new TriggerNode("sepethrea combat",
        NextAction::array(0, new NextAction("sepethrea focus boss", 102.0f),
            new NextAction("sepethrea instant damage", 90.0f), NULL)));
}

void MechanarDungeonStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("sepethrea healer support",
        NextAction::array(0, new NextAction("sepethrea healer support", 30.0f), NULL)));
}

void NethermancerSepethreaFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // Raging Flames move and pulse immediately; do not wait for the next
    // ordinary combat decision while a bot is casting or following.
    triggers.push_back(new TriggerNode("raging flames too close",
        NextAction::array(0, new NextAction("move away from raging flames", 100.0f), NULL)));
}

void NethermancerSepethreaFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("sepethrea healer support",
        NextAction::array(0, new NextAction("sepethrea healer support", 95.0f), NULL)));
	// A bot can temporarily use the non-combat engine while its Unit is still
	// combat-flagged (for example, during follow/movement state transitions).
	// Keep the immediate Raging Flames escape available in that gap.
	triggers.push_back(new TriggerNode(
		"raging flames too close",
		NextAction::array(0, new NextAction("move away from raging flames", 100.0f), NULL)));
    triggers.push_back(new TriggerNode("sepethrea combat",
        NextAction::array(0, new NextAction("sepethrea focus boss", 102.0f),
            new NextAction("sepethrea instant damage", 90.0f), NULL)));

	triggers.push_back(new TriggerNode(
		"end nethermancer sepethrea fight",
		NextAction::array(0, new NextAction("disable nethermancer sepethrea fight strategy", 100.0f), NULL)));
}

void NethermancerSepethreaFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
	triggers.push_back(new TriggerNode(
		"end nethermancer sepethrea fight",
		NextAction::array(0, new NextAction("disable nethermancer sepethrea fight strategy", 100.0f), NULL)));
}

void NethermancerSepethreaFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new SepethreaRagingFlamesEvacuationMultiplier(ai));
}

void NethermancerSepethreaFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    // The escape trigger also runs in the reaction engine. The same safe-cast
    // rule must be present there or reaction movement will still cancel heals.
    multipliers.push_back(new SepethreaRagingFlamesEvacuationMultiplier(ai));
}

void NethermancerSepethreaFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new SepethreaRagingFlamesEvacuationMultiplier(ai));
}

void MechanoLordCapacitusFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("capacitus nether charge too close",
        NextAction::array(0, new NextAction("move away from capacitus nether charge", 110.0f), NULL)));
    triggers.push_back(new TriggerNode("capacitus opposite polarity too close",
        NextAction::array(0, new NextAction("capacitus separate polarity", 110.0f), NULL)));
    triggers.push_back(new TriggerNode("capacitus reflective magic shield",
        NextAction::array(0, new NextAction("stop casting at reflected capacitus", 110.0f), NULL)));
}

void MechanoLordCapacitusFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    InitCombatTriggers(triggers);
}

void MechanoLordCapacitusFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end mechano-lord capacitus fight",
        NextAction::array(0, new NextAction("disable mechano-lord capacitus fight strategy", 100.0f), NULL)));
}

void MechanoLordCapacitusFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void MechanoLordCapacitusFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new CapacitusReflectiveShieldMultiplier(ai));
    multipliers.push_back(new CapacitusPolarityPositioningMultiplier(ai));
}

void PathaleonFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // No active mechanics: Domination is handled by target-selection guards
    // plus the protection multiplier below. This strategy's presence marks
    // the fight (and gates the multiplier) and arms the boss-start shaman
    // haste reset via the start trigger.
    triggers.push_back(new TriggerNode(
        "pathaleon arcane explosion",
        NextAction::array(0, new NextAction("move away from pathaleon explosion", 100.0f), NULL)));
    // Ring maintenance for ranged/healers (27-31y, rest 29y): beats normal
    // rotation, loses to the escape, heals and interrupts.
    triggers.push_back(new TriggerNode(
        "pathaleon keep distance",
        NextAction::array(0, new NextAction("move to pathaleon distance", 35.0f), NULL)));
}

void PathaleonFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // The 1.5s cast demands reaction speed; escape must not wait a full tick.
    triggers.push_back(new TriggerNode(
        "pathaleon arcane explosion",
        NextAction::array(0, new NextAction("move away from pathaleon explosion", 100.0f), NULL)));
}

void PathaleonFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end pathaleon the calculator fight",
        NextAction::array(0, new NextAction("disable pathaleon the calculator fight strategy", 100.0f), NULL)));
}

void PathaleonFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void PathaleonFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new PathaleonDominatedProtectionMultiplier(ai));
    multipliers.push_back(new PathaleonExplosionEvacuationMultiplier(ai));
    multipliers.push_back(new PathaleonCastProtectionMultiplier(ai));
}

void PathaleonFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    // Reaction escape needs the same cast discipline as combat movement.
    multipliers.push_back(new PathaleonExplosionEvacuationMultiplier(ai));
}
