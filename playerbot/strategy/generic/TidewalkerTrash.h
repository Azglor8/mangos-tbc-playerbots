#pragma once

#include "playerbot/strategy/Trigger.h"
#include "playerbot/strategy/actions/GenericSpellActions.h"

// Serpentshrine Cavern Tidewalker murloc packs (Depth-Seer / Warrior / Shaman / Harpooner /
// Hydromancer), 2026-11-29. Always on in map 548 through DungeonStrategy (no toggle):
//   tidewalker taunt       tanks taunt a Warrior that reset threat onto a non-tank
//   tidewalker interrupt   interrupt Hydromancer Frostbolt (the only interruptible cast)
//   tidewalker purge       DPS shamans / priests / mages strip Rejuvenation and Lightning Shield
//   tidewalker tranq shot  hunters remove Warrior Frenzy (Enrage)
// plus the kill order in DpsTargetValue (no Skull set). Rules: TidewalkerTrashPolicy.h.
namespace ai
{
    namespace TidewalkerTrash
    {
        // Kill target for DPS when a Tidewalker pack is engaged (nullptr: not a Tidewalker pull).
        Unit* SelectKillTarget(PlayerbotAI* ai);
        // 2026-12-03: an engaged, uncontrolled Depth-Seer (healer). While one lives, non-tanks
        // are single target only (SkullFocus::AllowsSpell).
        Unit* EngagedHealer(PlayerbotAI* ai);
        Unit* PurgeTarget(PlayerbotAI* ai, std::string* spell = nullptr);
        Unit* InterruptTarget(PlayerbotAI* ai, std::string* spell = nullptr);
        Unit* TranqShotTarget(PlayerbotAI* ai);
        // Returns the loose Warrior; *spellTarget is who the taunt is cast on
        // (the Warrior, or its victim for Righteous Defense).
        Unit* TauntTarget(PlayerbotAI* ai, std::string* spell = nullptr, Unit** spellTarget = nullptr);
    }

    class TidewalkerTrashTrigger : public Trigger
    {
    public:
        enum Kind { Taunt, Interrupt, Purge, TranqShot };
        TidewalkerTrashTrigger(PlayerbotAI* ai, Kind kind, std::string const& name) : Trigger(ai, name, 1), kind(kind) {}
        bool IsActive() override;
    private:
        Kind kind;
    };

    // One spell action per kind; the spell name is picked per class at selection time.
    class TidewalkerTrashAction : public CastSpellAction
    {
    public:
        TidewalkerTrashAction(PlayerbotAI* ai, TidewalkerTrashTrigger::Kind kind, std::string const& name);
        Unit* GetTarget() override;
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event& event) override;
        NextAction** getPrerequisites() override { return nullptr; }
    private:
        Unit* Resolve(std::string* spell);
        TidewalkerTrashTrigger::Kind kind;
    };
}
