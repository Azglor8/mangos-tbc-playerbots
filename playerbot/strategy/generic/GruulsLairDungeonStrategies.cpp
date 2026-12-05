#include "playerbot/playerbot.h"
#include "GruulsLairDungeonStrategies.h"
#include "GruulsLairDungeonHelpers.h"
#include "GruulDungeonHelpers.h"
#include "playerbot/strategy/actions/GruulsLairDungeonActions.h"
#include "playerbot/strategy/actions/MovementActions.h"

using namespace ai;
using namespace ai::GruulsLair;
namespace
{
    class GruulControlMultiplier : public Multiplier
    {
    public:
        GruulControlMultiplier(PlayerbotAI* ai) : Multiplier(ai,"gruul control") {}
        float GetValue(Action* action) override
        {
            if (!action || !GetGruulEncounter(ai).active) return 1;
            auto const& name=action->getName();
            if (name=="gruul position" && GruulDanger(ai)) return 118.f/112.f;
            if (name.find("gruul")!=std::string::npos) return 1;
            // MeleeAction derives from MovementAction, but does not navigate.
            if(name=="melee") return GruulAllowsDamage(ai) && GruulMayStartAttack(ai) ? 1.f : 0.f;
            if(name=="use bandage" && (bot->GetHealthPercent()>35 || GruulDanger(ai))) return 0;
            if(ai->ContainsStrategy(STRATEGY_TYPE_TANK,BotState::BOT_STATE_COMBAT) && bot->getClass()==CLASS_DRUID &&
                (name=="caster form" || name=="cat form" || name=="travel form" || name=="remove bear form" ||
                 name=="remove dire bear form")) return 0;
            if (dynamic_cast<MovementAction*>(action) || name=="follow" || name=="flee" ||
                name=="tank assist" || name=="dps assist" || name=="select new target" ||
                name=="rti target" || name=="attack anything" || name.find("pull ")==0) return 0;
            if ((name=="pet attack" || name=="hunter pet attack" || name=="attack my target") && GruulPetUnsafe(ai)) return 0;
            // Spell actions are evaluated by their actual spell/recipient in
            // CastSpellAction, rather than treating every buff as DPS threat.
            return 1;
        }
    };
    void GruulActive(std::list<TriggerNode*>& triggers,bool reaction=false)
    {
        triggers.push_back(new TriggerNode("gruul active",NextAction::array(0,
            new NextAction("gruul coordinate",113.f),new NextAction("gruul position",112.f),
            new NextAction("gruul support",114.f),reaction ? nullptr : new NextAction("gruul heal",106.f),nullptr)));
    }
    void GruulEnd(std::list<TriggerNode*>& triggers)
    { triggers.push_back(new TriggerNode("end gruul fight",NextAction::array(0,new NextAction("disable gruul fight strategy",115.f),nullptr))); }
    class MaulgarControlMultiplier : public Multiplier
    {
      public:
        MaulgarControlMultiplier(PlayerbotAI* ai) : Multiplier(ai, "maulgar control") {}
        float GetValue(Action* action) override
        {
            if (!action || !GetMaulgarEncounter(ai).active)
                return 1;
            auto const& name = action->getName();
            if (name == "maulgar heal" && MaulgarMageHealInRange(ai))
                return 112.f / 106.f; // Promote only an injured mage's assigned healer.
            if (name.find("maulgar") != std::string::npos)
                return 1;
            if (MaulgarMageTanking(ai) && (name == "invisibility" || name == "lesser invisibility"))
                return 0;
            if (name.find("pull ") == 0 || name == "reach pull" || name == "return to pull position")
                return 0;
            auto f = GetMaulgarEncounter(ai);
            if (!MaulgarRoleReleased(ai))
                return 0;
            if ((MaulgarWaitingShield(ai) || MaulgarWaitingInterrupt(ai) || MaulgarWaitingDemon(ai)) &&
                !PlayerbotAI::IsHeal(bot, true) && name != "set facing" &&
                name != "mana potion" && name != "dark rune" && name != "evocation")
                return 0;
            if (bot == f.owners[MaulgarPolicy::KIGGLER] && bot->getClass() == CLASS_DRUID &&
                (name == "caster form" || name == "remove moonkin form" || name.find(" on party") != std::string::npos))
                return 0;
            if ((action->getThreatType() == ActionThreatType::ACTION_THREAT_AOE && !MaulgarAllowsTankArea(ai, name)) ||
                name == "multi-shot" || name == "chain lightning" || name.find("trap") != std::string::npos ||
                name == "challenging roar" || name == "challenging shout")
                return 0;
            if (GetMaulgarEncounter(ai).phaseTwo && bot->getClass() == CLASS_SHAMAN &&
                (name == "strength of earth totem" || name == "stoneskin totem" || name == "earthbind totem"))
                return 0;
            if (dynamic_cast<MovementAction*>(action) && !MaulgarAllowsMovement(ai, name))
                return 0;
            if (name == "tank assist" || name == "dps assist" || name == "attack anything" ||
                name == "attack least hp target" || name == "select new target" || name == "rti target" ||
                name == "follow" || name == "flee")
                return 0;
            if (bot->HasCharm() && (name.find("summon") != std::string::npos || name.find("pet") != std::string::npos))
                return 0;
            if (MaulgarPetUnsafe(ai) && (name == "pet attack" || name == "hunter pet attack" ||
                name == "attack my target"))
                return 0;
            return 1;
        }
    };
    void Active(std::list<TriggerNode*>& triggers, bool reaction = false)
    {
        triggers.push_back(new TriggerNode(
            "maulgar active",
            NextAction::array(0, new NextAction("maulgar coordinate", 110.f), new NextAction("maulgar position", 109.f),
                              new NextAction("maulgar support", 111.f),
                              new NextAction("maulgar demon", 113.f),
                              reaction ? nullptr : new NextAction("maulgar prepare", 105.f),
                              new NextAction("maulgar heal", 106.f), nullptr)));
    }
    void End(std::list<TriggerNode*>& triggers)
    {
        triggers.push_back(new TriggerNode(
            "end high king maulgar fight",
            NextAction::array(0, new NextAction("disable high king maulgar fight strategy", 115.f), nullptr)));
    }
} // namespace
void GruulsLairDungeonStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("start gruul fight",NextAction::array(0,new NextAction("enable gruul fight strategy",115.f),nullptr)));
    triggers.push_back(new TriggerNode(
        "start high king maulgar fight",
        NextAction::array(0, new NextAction("enable high king maulgar fight strategy", 115.f), nullptr)));
}
void GruulFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers) { GruulActive(triggers); GruulEnd(triggers); }
void GruulFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers) { InitCombatTriggers(triggers); }
void GruulFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers) { GruulActive(triggers,true); GruulEnd(triggers); }
void GruulFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers) { GruulEnd(triggers); }
void GruulFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new GruulControlMultiplier(ai)); }
void GruulFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void GruulFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }
void HighKingMaulgarFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    Active(triggers);
    End(triggers);
}
void HighKingMaulgarFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    Active(triggers);
    End(triggers);
}
void HighKingMaulgarFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    Active(triggers, true);
}
void HighKingMaulgarFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    End(triggers);
}
void HighKingMaulgarFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new MaulgarControlMultiplier(ai));
}
void HighKingMaulgarFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}
void HighKingMaulgarFightStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}
