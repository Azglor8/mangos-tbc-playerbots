#include "playerbot/playerbot.h"
#include "SteamvaultDungeonStrategies.h"
#include "SteamvaultDungeonHelpers.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"

using namespace ai;
using namespace ai::Steamvault;

namespace
{
    bool IsAutomaticTargetSelection(const std::string& name)
    {
        return name == "dps assist" || name == "tank assist" ||
               name == "attack anything" || name == "select new target";
    }

    class SteamriggerTargetControlMultiplier : public Multiplier
    {
    public:
        SteamriggerTargetControlMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "steamrigger target control") {}

        float GetValue(Action* action) override
        {
            if (!action || !FindCreature(ai, NPC_MEKGINEER_STEAMRIGGER))
                return 1.0f;

            const std::string& name = action->getName();
            Unit* desired = GetSteamriggerFocusTarget(ai);
            if (desired)
            {
                if (IsAutomaticTargetSelection(name))
                    return 0.0f;
                // Attacker-targeted DoTs/abilities can choose a different unit
                // even when current target is correct. Enforce the assignment
                // on those casts too; incidental self/ground AoE stays legal.
                ActionThreatType const threat = action->getThreatType();
                Unit* target = action->GetTarget();
                if ((threat == ActionThreatType::ACTION_THREAT_SINGLE || threat == ActionThreatType::ACTION_THREAT_AOE) &&
                    target && target != desired &&
                    (target->GetEntry() == NPC_MEKGINEER_STEAMRIGGER || target->GetEntry() == NPC_STEAMRIGGER_MECHANIC))
                    return 0.0f;
            }

            return 1.0f;
        }
    };

    class KalithreshTargetControlMultiplier : public Multiplier
    {
    public:
        KalithreshTargetControlMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "kalithresh target control") {}

        float GetValue(Action* action) override
        {
            if (!action || !FindCreature(ai, NPC_WARLORD_KALITHRESH))
                return 1.0f;

            const std::string& name = action->getName();
            if (PlayerbotAI::IsTank(bot))
                return IsAutomaticTargetSelection(name) ? 0.0f : 1.0f;

            if (!PlayerbotAI::IsHeal(bot) && FindActiveDistiller(ai))
                return IsAutomaticTargetSelection(name) ? 0.0f : 1.0f;

            return 1.0f;
        }
    };

    class KalithreshSpellReflectionMultiplier : public Multiplier
    {
    public:
        KalithreshSpellReflectionMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "kalithresh spell reflection") {}

        float GetValue(Action* action) override
        {
            if (!action || !IsKalithreshReflecting(ai))
                return 1.0f;

            CastSpellAction* spellAction = dynamic_cast<CastSpellAction*>(action);
            Unit* boss = FindCreature(ai, NPC_WARLORD_KALITHRESH);
            if (!spellAction || !boss || action->GetTarget() != boss)
                return 1.0f;

            uint32 const spellId = AI_VALUE2(uint32, "spell id", spellAction->getName());
            SpellEntry const* spellInfo = sServerFacade.LookupSpellInfo(spellId);
            return spellInfo && IsPositiveSpell(spellInfo, bot, boss) ? 1.0f : 0.0f;
        }
    };

    class ThespiaLightningCloudEvacuationMultiplier : public Multiplier
    {
    public:
        ThespiaLightningCloudEvacuationMultiplier(PlayerbotAI* ai)
            : Multiplier(ai, "thespia lightning cloud evacuation") {}

        float GetValue(Action* action) override
        {
            if (!action)
                return 1.0f;

            DynamicObject* cloud = FindLightningCloud(ai);
            if (!cloud || bot->GetDistance(cloud) >= LIGHTNING_CLOUD_DANGER_DISTANCE)
                return 1.0f;

            // Strict safety lock: inside the danger radius of Lightning Cloud,
            // no combat, heal, cast, or other normal actions are allowed.
            std::string const& name = action->getName();
            return (name == "move out of thespia lightning cloud") ? 1.0f : 0.0f;
        }
    };
}

void SteamvaultDungeonStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "thespia lightning cloud",
        NextAction::array(0, new NextAction("move out of thespia lightning cloud", 120.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "start mekgineer steamrigger fight",
        NextAction::array(0, new NextAction("enable mekgineer steamrigger fight strategy", 100.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "start warlord kalithresh fight",
        NextAction::array(0, new NextAction("enable warlord kalithresh fight strategy", 100.0f), NULL)));
}

void SteamvaultDungeonStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "thespia lightning cloud",
        NextAction::array(0, new NextAction("move out of thespia lightning cloud", 120.0f), NULL)));
}

void SteamvaultDungeonStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new ThespiaLightningCloudEvacuationMultiplier(ai));
}

void SteamvaultDungeonStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new ThespiaLightningCloudEvacuationMultiplier(ai));
}

void MekgineerSteamriggerFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "steamrigger focus target",
        NextAction::array(0, new NextAction("steamrigger focus target", 102.0f), NULL)));
}

void MekgineerSteamriggerFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "end mekgineer steamrigger fight",
        NextAction::array(0, new NextAction("disable mekgineer steamrigger fight strategy", 100.0f), NULL)));
}

void MekgineerSteamriggerFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void MekgineerSteamriggerFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new SteamriggerTargetControlMultiplier(ai));
}

void WarlordKalithreshFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "kalithresh spell reflection",
        NextAction::array(0, new NextAction("stop casting at reflected kalithresh", 110.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "kalithresh tank boss",
        NextAction::array(0, new NextAction("kalithresh tank boss", 102.0f), NULL)));
    triggers.push_back(new TriggerNode(
        "kalithresh active distiller",
        NextAction::array(0, new NextAction("attack active distiller", 101.0f), NULL)));
}

void WarlordKalithreshFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "end warlord kalithresh fight",
        NextAction::array(0, new NextAction("disable warlord kalithresh fight strategy", 100.0f), NULL)));
}

void WarlordKalithreshFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    InitNonCombatTriggers(triggers);
}

void WarlordKalithreshFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new KalithreshTargetControlMultiplier(ai));
    multipliers.push_back(new KalithreshSpellReflectionMultiplier(ai));
}
