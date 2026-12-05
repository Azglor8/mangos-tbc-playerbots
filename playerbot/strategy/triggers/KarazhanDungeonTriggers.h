#pragma once
#include "DungeonTriggers.h"
#include "GenericTriggers.h"
#include "playerbot/strategy/generic/ArcaneWatchmanPolicy.h"

namespace ai
{
    class AranStartFightTrigger : public Trigger
    {
    public:
        AranStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start aran fight", 1) {}
        bool IsActive() override;
    };
    class AranEndFightTrigger : public Trigger
    {
    public:
        AranEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end aran fight", 1) {}
        bool IsActive() override;
    };
    class AranMechanicTrigger : public Trigger
    {
    public:
        AranMechanicTrigger(PlayerbotAI* ai) : Trigger(ai, "aran mechanic", 1) {}
        bool IsActive() override;
    };
    class IllhoofStartFightTrigger : public Trigger
    {
    public:
        IllhoofStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start ilhoof fight", 1) {}
        bool IsActive() override;
    };
    class IllhoofEndFightTrigger : public Trigger
    {
    public:
        IllhoofEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end ilhoof fight", 1) {}
        bool IsActive() override;
    };
    class IllhoofCoordinateTrigger : public Trigger
    {
    public:
        IllhoofCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "ilhoof coordinate", 1) {}
        bool IsActive() override;
    };
    class MaidenStartFightTrigger : public Trigger
    {
    public:
        MaidenStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start maiden fight", 1) {}
        bool IsActive() override;
    };
    class MaidenEndFightTrigger : public Trigger
    {
    public:
        MaidenEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end maiden fight", 1) {}
        bool IsActive() override;
    };
    class MaidenCoordinateTrigger : public Trigger
    {
    public:
        MaidenCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "maiden coordinate", 1) {}
        bool IsActive() override;
    };
    class MaidenPositionTrigger : public Trigger
    {
    public:
        MaidenPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "maiden position", 1) {}
        bool IsActive() override;
    };
    class MaidenDispelTrigger : public Trigger
    {
    public:
        MaidenDispelTrigger(PlayerbotAI* ai) : Trigger(ai, "maiden dispel", 1) {}
        bool IsActive() override;
    };
    class NightbaneStartFightTrigger : public Trigger
    {
    public:
        NightbaneStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start nightbane fight", 1) {}
        bool IsActive() override;
    };
    class NightbaneEndFightTrigger : public Trigger
    {
    public:
        NightbaneEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end nightbane fight", 1) {}
        bool IsActive() override;
    };
    class NightbaneCoordinateTrigger : public Trigger
    {
    public:
        NightbaneCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "nightbane coordinate", 1) {}
        bool IsActive() override;
    };
    class NightbaneEscapeTrigger : public Trigger
    {
    public:
        NightbaneEscapeTrigger(PlayerbotAI* ai) : Trigger(ai, "nightbane escape", 1) {}
        bool IsActive() override;
    };
    class NightbanePositionTrigger : public Trigger
    {
    public:
        NightbanePositionTrigger(PlayerbotAI* ai) : Trigger(ai, "nightbane position", 1) {}
        bool IsActive() override;
    };
    class NightbaneDispelTrigger : public Trigger
    {
    public:
        NightbaneDispelTrigger(PlayerbotAI* ai) : Trigger(ai, "nightbane dispel", 1) {}
        bool IsActive() override;
    };
    class NightbaneFearCounterTrigger : public Trigger
    {
    public:
        NightbaneFearCounterTrigger(PlayerbotAI* ai) : Trigger(ai, "nightbane fear counter", 2) {}
        bool IsActive() override;
    };
    class NightbaneIntroTankFormTrigger : public Trigger
    {
    public:
        NightbaneIntroTankFormTrigger(PlayerbotAI* ai) : Trigger(ai, "nightbane intro tank form", 1) {}
        bool IsActive() override;
    };
    class CuratorStartFightTrigger : public Trigger
    {
    public:
        CuratorStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start curator fight", 1) {}
        bool IsActive() override;
    };
    class CuratorEndFightTrigger : public Trigger
    {
    public:
        CuratorEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end curator fight", 1) {}
        bool IsActive() override;
    };
    class CuratorCoordinateTrigger : public Trigger
    {
    public:
        CuratorCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "curator coordinate", 1) {}
        bool IsActive() override;
    };
    class CuratorSpreadTrigger : public Trigger
    {
    public:
        CuratorSpreadTrigger(PlayerbotAI* ai) : Trigger(ai, "curator spread", 1) {}
        bool IsActive() override;
    };
    class CuratorTankThreatTrigger : public Trigger
    {
    public:
        CuratorTankThreatTrigger(PlayerbotAI* ai) : Trigger(ai, "curator tank threat", 1) {}
        bool IsActive() override;
    };
    class CuratorBurstTrigger : public Trigger
    {
    public:
        CuratorBurstTrigger(PlayerbotAI* ai) : Trigger(ai, "curator burst", 1) {}
        bool IsActive() override;
    };
    class CuratorMageDamageTrigger : public Trigger
    {
    public:
        CuratorMageDamageTrigger(PlayerbotAI* ai) : Trigger(ai, "curator non arcane damage", 1) {}
        bool IsActive() override;
    };
    class CuratorBoltSupportTrigger : public Trigger
    {
    public:
        CuratorBoltSupportTrigger(PlayerbotAI* ai) : Trigger(ai, "curator bolt support", 1) {}
        bool IsActive() override;
    };

    class AttumenStartFightTrigger : public Trigger
    {
    public:
        AttumenStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start attumen fight", 1) {}
        bool IsActive() override;
    };
    class AttumenEndFightTrigger : public Trigger
    {
    public:
        AttumenEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end attumen fight", 1) {}
        bool IsActive() override;
    };
    class AttumenCoordinateTrigger : public Trigger
    {
    public:
        AttumenCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "attumen coordinate", 1) {}
        bool IsActive() override;
    };
    class AttumenPositionTrigger : public Trigger
    {
    public:
        AttumenPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "attumen position", 1) {}
        bool IsActive() override;
    };
    class AttumenDisarmTrigger : public Trigger
    {
    public:
        AttumenDisarmTrigger(PlayerbotAI* ai) : Trigger(ai, "attumen disarm", 1) {}
        bool IsActive() override;
    };
    class AttumenDecurseTrigger : public Trigger
    {
    public:
        AttumenDecurseTrigger(PlayerbotAI* ai) : Trigger(ai, "attumen decurse", 1) {}
        bool IsActive() override;
    };

	class KarazhanEnterDungeonTrigger : public EnterDungeonTrigger
	{
	public:
		KarazhanEnterDungeonTrigger(PlayerbotAI* ai) : EnterDungeonTrigger(ai, "enter karazhan", "karazhan", 532) {}
	};

	class KarazhanLeaveDungeonTrigger : public LeaveDungeonTrigger
	{
	public:
		KarazhanLeaveDungeonTrigger(PlayerbotAI* ai) : LeaveDungeonTrigger(ai, "leave karazhan", "karazhan", 532) {}
	};

    class NetherspiteStartFightTrigger : public Trigger
    {
    public:
        NetherspiteStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start netherspite fight", 1) {}
        bool IsActive() override;
    };
    class NetherspiteEndFightTrigger : public Trigger
    {
    public:
        NetherspiteEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end netherspite fight", 1) {}
        bool IsActive() override;
    };
    class NetherspiteMoveTrigger : public Trigger
    {
    public:
        NetherspiteMoveTrigger(PlayerbotAI* ai) : Trigger(ai, "netherspite move", 0) {}
        bool IsActive() override;
    };
    class NetherspiteCoordinateTrigger : public Trigger
    {
    public:
        NetherspiteCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "netherspite coordinate", 0) {}
        bool IsActive() override;
    };
    class NetherspiteMageDamageTrigger : public Trigger
    {
    public:
        NetherspiteMageDamageTrigger(PlayerbotAI* ai) : Trigger(ai, "netherspite mage damage", 1) {}
        bool IsActive() override;
    };
    class VoidZoneTooCloseTrigger : public CloseToCreatureHazardTrigger
    {
    public:
        VoidZoneTooCloseTrigger(PlayerbotAI* ai) : CloseToCreatureHazardTrigger(ai, "void zone too close", 16697, 5.0f, 99999999.0f) {}
    };

    class PrinceMalchezaarStartFightTrigger : public Trigger
    {
    public:
        PrinceMalchezaarStartFightTrigger(PlayerbotAI* ai) : Trigger(ai, "start prince malchezaar fight", 1) {}
        bool IsActive() override;
    };

    class PrinceMalchezaarEndFightTrigger : public Trigger
    {
    public:
        PrinceMalchezaarEndFightTrigger(PlayerbotAI* ai) : Trigger(ai, "end prince malchezaar fight", 1) {}
        bool IsActive() override;
    };
    class PrinceMoveTrigger : public Trigger
    {
    public:
        PrinceMoveTrigger(PlayerbotAI* ai) : Trigger(ai, "prince move", 0) {}
        bool IsActive() override;
    };
    class PrinceCoordinateTrigger : public Trigger
    {
    public:
        PrinceCoordinateTrigger(PlayerbotAI* ai) : Trigger(ai, "prince coordinate", 0) {}
        bool IsActive() override;
    };
    class PrinceSupportTrigger : public Trigger
    {
    public:
        PrinceSupportTrigger(PlayerbotAI* ai) : Trigger(ai, "prince support", 1) {}
        bool IsActive() override;
    };

	class NetherspiteInfernalTooCloseTrigger : public CloseToCreatureTrigger
	{
	public:
		NetherspiteInfernalTooCloseTrigger(PlayerbotAI* ai) : CloseToCreatureTrigger(ai, "netherspite infernal too close", 17646, 20.0f) {}
	};

	class ManaWarpLowHealthTrigger : public Trigger
	{
	public:
        ManaWarpLowHealthTrigger(PlayerbotAI* ai) : Trigger(ai, "mana warp low health", 0) {}
		bool IsActive() override;
	};

    class SpellfilcherPositionTrigger : public Trigger
    {
    public:
        SpellfilcherPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "spellfilcher position", 1) {}
        bool IsActive() override;
    };

    class OperaSpotlightPositionTrigger : public Trigger
    {
    public:
        OperaSpotlightPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "opera spotlight position", 1) {}
        bool IsActive() override;
    };

    class WatchmanMoveTrigger : public Trigger
    {
    public:
        WatchmanMoveTrigger(PlayerbotAI* ai, std::string const& name, ArcaneWatchmanPolicy::Move move, int interval) :
            Trigger(ai, name, interval), move(move) {}
        bool IsActive() override;
    private:
        ArcaneWatchmanPolicy::Move move;
    };

    class WatchmanTankTrigger : public Trigger
    {
    public:
        WatchmanTankTrigger(PlayerbotAI* ai) : Trigger(ai, "watchman tank", 1) {}
        bool IsActive() override;
    };

    class FleshbeastTankTrigger : public Trigger
    {
    public:
        FleshbeastTankTrigger(PlayerbotAI* ai) : Trigger(ai, "fleshbeast tank", 0) {}
        bool IsActive() override;
    };

    class FleshbeastMoveTrigger : public Trigger
    {
    public:
        FleshbeastMoveTrigger(PlayerbotAI* ai, std::string const& name, bool urgentOnly, int interval) :
            Trigger(ai, name, interval), urgentOnly(urgentOnly) {}
        bool IsActive() override;
    private:
        bool urgentOnly;
    };

    class FleshbeastHealTrigger : public Trigger
    {
    public:
        FleshbeastHealTrigger(PlayerbotAI* ai) : Trigger(ai, "fleshbeast heal", 1) {}
        bool IsActive() override;
    };

    class FleshbeastDefensiveTrigger : public Trigger
    {
    public:
        FleshbeastDefensiveTrigger(PlayerbotAI* ai) : Trigger(ai, "fleshbeast defensive", 0) {}
        bool IsActive() override;
    };
}
