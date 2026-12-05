#pragma once
#include "DungeonTriggers.h"
#include "GenericTriggers.h"

namespace ai
{
	class MechanarEnterDungeonTrigger : public EnterDungeonTrigger
	{
	public:
		MechanarEnterDungeonTrigger(PlayerbotAI* ai) : EnterDungeonTrigger(ai, "enter mechanar", "mechanar", 554) {}
	};

	class MechanarLeaveDungeonTrigger : public LeaveDungeonTrigger
	{
	public:
		MechanarLeaveDungeonTrigger(PlayerbotAI* ai) : LeaveDungeonTrigger(ai, "leave mechanar", "mechanar", 554) {}
	};

	class NethermancerSepethreaStartFightTrigger : public StartBossFightTrigger
	{
	public:
		NethermancerSepethreaStartFightTrigger(PlayerbotAI* ai) : StartBossFightTrigger(ai, "start nethermancer sepethrea fight", "nethermancer sepethrea", 19221) {}
	};

	class NethermancerSepethreaEndFightTrigger : public EndBossFightTrigger
	{
	public:
		NethermancerSepethreaEndFightTrigger(PlayerbotAI* ai) : EndBossFightTrigger(ai, "end nethermancer sepethrea fight", "nethermancer sepethrea", 19221) {}
	};

	class PathaleonStartFightTrigger : public StartBossFightTrigger
	{
	public:
		PathaleonStartFightTrigger(PlayerbotAI* ai) : StartBossFightTrigger(ai, "start pathaleon the calculator fight", "pathaleon the calculator", 19220) {}
	};

	class PathaleonEndFightTrigger : public EndBossFightTrigger
	{
	public:
		PathaleonEndFightTrigger(PlayerbotAI* ai) : EndBossFightTrigger(ai, "end pathaleon the calculator fight", "pathaleon the calculator", 19220) {}
	};

    // Arcane Explosion (1.5s cast, 30y): ranged/healers inside 32y must run.
    // Tank/melee hold the boss and eat it (a tank sprint would drag her).
    class PathaleonExplosionTrigger : public Trigger
    {
    public:
        PathaleonExplosionTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    // Ring maintenance for ranged/healers: drift out below 27y, back in
    // above 31y, resting at 29y (28y keeps 30y-range spells usable).
    class PathaleonDistanceTrigger : public Trigger
    {
    public:
        PathaleonDistanceTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

	class RagingFlamesTooCloseTrigger : public Trigger
	{
	public:
        RagingFlamesTooCloseTrigger(PlayerbotAI* ai);
        bool IsActive() override;
	};

    class SepethreaCombatTrigger : public Trigger
    {
    public:
        SepethreaCombatTrigger(PlayerbotAI* ai) : Trigger(ai, "sepethrea combat", 1) {}
        bool IsActive() override;
    };

    class SepethreaHealerSupportTrigger : public Trigger
    {
    public:
        SepethreaHealerSupportTrigger(PlayerbotAI* ai) : Trigger(ai, "sepethrea healer support", 1) {}
        bool IsActive() override
        {
            return bot->IsAlive() && bot->GetMapId() == 554 && ai->IsHeal(bot);
        }
    };

    class MechanoLordCapacitusStartFightTrigger : public StartBossFightTrigger
    {
    public:
        MechanoLordCapacitusStartFightTrigger(PlayerbotAI* ai) : StartBossFightTrigger(ai, "start mechano-lord capacitus fight", "mechano-lord capacitus", 19219) {}
    };

    class MechanoLordCapacitusEndFightTrigger : public EndBossFightTrigger
    {
    public:
        MechanoLordCapacitusEndFightTrigger(PlayerbotAI* ai) : EndBossFightTrigger(ai, "end mechano-lord capacitus fight", "mechano-lord capacitus", 19219) {}
    };

    class CapacitusNetherChargeTooCloseTrigger : public Trigger
    {
    public:
        CapacitusNetherChargeTooCloseTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class CapacitusOppositePolarityTooCloseTrigger : public Trigger
    {
    public:
        CapacitusOppositePolarityTooCloseTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class CapacitusReflectiveMagicShieldTrigger : public Trigger
    {
    public:
        CapacitusReflectiveMagicShieldTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };
}
