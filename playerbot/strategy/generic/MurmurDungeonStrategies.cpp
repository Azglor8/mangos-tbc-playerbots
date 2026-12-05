#include "playerbot/playerbot.h"
#include "MurmurDungeonStrategies.h"
#include "MurmurDungeonHelpers.h"
#include "playerbot/ServerFacade.h"

using namespace ai;

namespace
{
    // Sonic Boom is an evacuation phase. Do not let an attack, charge, chase,
    // heal, or other normal action replace the escape movement before the cast
    // finishes. The escape action remains eligible in both combat and reaction
    // engines.
    class MurmurSonicBoomEvacuationMultiplier : public Multiplier
    {
    public:
        MurmurSonicBoomEvacuationMultiplier(PlayerbotAI* ai) : Multiplier(ai, "murmur sonic boom evacuation") {}

        float GetValue(Action* action) override
        {
            Unit* murmur = Murmur::FindBoss(ai);
            if (!action || !Murmur::IsCastingSonicBoom(murmur))
                return 1.0f;

            // Strict safety lock: inside the danger radius during Sonic Boom cast,
            // no combat, heal, or other actions are allowed.
            if (sServerFacade.GetDistance2d(ai->GetBot(), murmur) < Murmur::SONIC_BOOM_DANGER_DISTANCE)
            {
                std::string const& name = action->getName();
                return (name == "murmur escape sonic boom" || name == "disable murmur fight strategy") ? 1.0f : 0.0f;
            }

            return 1.0f;
        }
    };
}

void MurmurFightStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    // Keep a combat-engine fallback for bots which are already taking a normal
    // combat update when the cast begins. Priority 120 beats all heals/attacks.
    triggers.push_back(new TriggerNode("murmur sonic boom",
        NextAction::array(0, new NextAction("murmur escape sonic boom", 120.0f), NULL)));
    triggers.push_back(new TriggerNode("murmur touch danger",
        NextAction::array(0, new NextAction("murmur spread from touch", 104.0f), NULL)));
}

void MurmurFightStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    // Normal combat updates can be deferred while a bot is casting or executing
    // another action. The reaction engine is evaluated first and can interrupt
    // that work, so Sonic Boom must live here as well. This is the path that
    // protects tanks, healers, and melee bots during the same cast.
    triggers.push_back(new TriggerNode("murmur sonic boom",
        NextAction::array(0, new NextAction("murmur escape sonic boom", 120.0f), NULL)));
}

void MurmurFightStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new MurmurSonicBoomEvacuationMultiplier(ai));
}

void MurmurFightStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers)
{
    InitCombatMultipliers(multipliers);
}

void MurmurFightStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end murmur fight",
        NextAction::array(0, new NextAction("disable murmur fight strategy", 100.0f), NULL)));
}

void MurmurFightStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("end murmur fight",
        NextAction::array(0, new NextAction("disable murmur fight strategy", 100.0f), NULL)));
}
