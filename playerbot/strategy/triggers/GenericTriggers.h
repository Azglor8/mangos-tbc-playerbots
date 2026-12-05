#pragma once
#include "playerbot/strategy/Trigger.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "Spells/SpellAuraDefines.h"
#include "DungeonTriggers.h"

namespace ai
{
	class StatAvailable : public Trigger
	{
	public:
		StatAvailable(PlayerbotAI* ai, int amount, std::string name = "stat available") : Trigger(ai, name)
		{
			this->amount = amount;
		}

	protected:
		int amount;
	};

	class RageAvailable : public StatAvailable
    {
    public:
        RageAvailable(PlayerbotAI* ai, int amount) : StatAvailable(ai, amount, "rage available") {}
        virtual bool IsActive() override;
    };

    class LightRageAvailableTrigger : public RageAvailable
    {
    public:
        LightRageAvailableTrigger(PlayerbotAI* ai) : RageAvailable(ai, 20) {}
    };

    class MediumRageAvailableTrigger : public RageAvailable
    {
    public:
        MediumRageAvailableTrigger(PlayerbotAI* ai) : RageAvailable(ai, 40) {}
    };

    class HighRageAvailableTrigger : public RageAvailable
    {
    public:
        HighRageAvailableTrigger(PlayerbotAI* ai) : RageAvailable(ai, 60) {}
    };

	class EnergyAvailable : public StatAvailable
	{
	public:
		EnergyAvailable(PlayerbotAI* ai, int amount) : StatAvailable(ai, amount, "energy available") {}
		virtual bool IsActive() override;
	};

    class NoEnergyAvailableTrigger : public EnergyAvailable
    {
    public:
        NoEnergyAvailableTrigger(PlayerbotAI* ai) : EnergyAvailable(ai, 20) {}

        bool IsActive() override
        {
            return AI_VALUE2(uint8, "energy", "self target") < amount;
        }
    };

    class LightEnergyAvailableTrigger : public EnergyAvailable
    {
    public:
        LightEnergyAvailableTrigger(PlayerbotAI* ai) : EnergyAvailable(ai, 20) {}
    };

    class MediumEnergyAvailableTrigger : public EnergyAvailable
    {
    public:
        MediumEnergyAvailableTrigger(PlayerbotAI* ai) : EnergyAvailable(ai, 40) {}
    };

    class HighEnergyAvailableTrigger : public EnergyAvailable
    {
    public:
        HighEnergyAvailableTrigger(PlayerbotAI* ai) : EnergyAvailable(ai, 60) {}
    };

	class ComboPointsAvailableTrigger : public StatAvailable
	{
	public:
	    ComboPointsAvailableTrigger(PlayerbotAI* ai, uint8 amount = 5) : StatAvailable(ai, amount, "combo points available") {}
		virtual bool IsActive() override;
	};

	class LoseAggroTrigger : public Trigger 
    {
	public:
		LoseAggroTrigger(PlayerbotAI* ai) : Trigger(ai, "lose aggro") {}
		virtual bool IsActive() override;
	};

	class HasAggroTrigger : public Trigger 
    {
	public:
	    HasAggroTrigger(PlayerbotAI* ai) : Trigger(ai, "have aggro") {}
		virtual bool IsActive() override;
	};

	class SpellTrigger : public Trigger
	{
	public:
		SpellTrigger(PlayerbotAI* ai, std::string spell, int checkInterval = 1) : Trigger(ai, spell, checkInterval)
		{
			this->spell = spell;
		}

		virtual std::string GetTargetName() override { return "current target"; }
		virtual std::string getName() override { return spell; }
		virtual bool IsActive() override;

	protected:
		std::string spell;
	};

	class SpellCanBeCastedTrigger : public SpellTrigger
	{
	public:
		SpellCanBeCastedTrigger(PlayerbotAI* ai, std::string spell) : SpellTrigger(ai, spell) {}
		virtual bool IsActive() override;
	};

    class SpellNoCooldownTrigger : public SpellTrigger
    {
    public:
        SpellNoCooldownTrigger(PlayerbotAI* ai, std::string spell) : SpellTrigger(ai, spell) {}
        virtual bool IsActive() override;
    };

	// TODO: check other targets
    class InterruptSpellTrigger : public SpellTrigger
	{
    public:
        InterruptSpellTrigger(PlayerbotAI* ai, std::string spell) : SpellTrigger(ai, spell) {}
        virtual std::string GetTargetName() override { return "current target"; }
        virtual bool IsActive() override;
    };

    class TargetOfAttacker : public Trigger
    {
    public:
        TargetOfAttacker(PlayerbotAI* ai, std::string name = "target of attacker", int checkInterval = 1) : Trigger(ai, name, checkInterval) {}
        virtual bool IsActive() override;
    };

    class TargetOfAttackerInRange : public TargetOfAttacker
    {
    public:
        TargetOfAttackerInRange(PlayerbotAI* ai, std::string name, float distance, int checkInterval = 1) : TargetOfAttacker(ai, name, checkInterval), distance(distance) {}
        virtual bool IsActive() override;

    private:
        float distance;
    };

    class TargetOfAttackerClose : public TargetOfAttackerInRange
    {
    public:
        TargetOfAttackerClose(PlayerbotAI* ai) : TargetOfAttackerInRange(ai, "target of attacker close", sPlayerbotAIConfig.tooCloseDistance) {}
    };

    class TargetOfCastedAuraTypeTrigger : public Trigger
    {
    public:
        TargetOfCastedAuraTypeTrigger(PlayerbotAI* ai, std::string name, AuraType auraType, int checkInterval = 1) : Trigger(ai, name, checkInterval), auraType(auraType) {}
        virtual bool IsActive() override;

    private:
        AuraType auraType;
    };

    class TargetOfFearCastTrigger : public TargetOfCastedAuraTypeTrigger
    {
    public:
        TargetOfFearCastTrigger(PlayerbotAI* ai, std::string name = "target of fear cast") : TargetOfCastedAuraTypeTrigger(ai, name, AuraType::SPELL_AURA_MOD_FEAR) {}
    };

    class DeflectSpellTrigger : public SpellTrigger
    {
    public:
        DeflectSpellTrigger(PlayerbotAI* ai, std::string spell) : SpellTrigger(ai, spell) {}
        virtual bool IsActive() override;
    };

    class AttackerCountTrigger : public Trigger
    {
    public:
        AttackerCountTrigger(PlayerbotAI* ai, int amount, float distance = sPlayerbotAIConfig.sightDistance) : Trigger(ai, "attackers count", 2)
        {
            this->amount = amount;
            this->distance = distance;
        }

        virtual bool IsActive() override
		{
            return AI_VALUE(uint8, "attackers count") >= amount;
        }

        virtual std::string getName() override { return "attackers count"; }

    protected:
        int amount;
        float distance;
    };

    class HasAttackersTrigger : public AttackerCountTrigger
    {
    public:
        HasAttackersTrigger(PlayerbotAI* ai) : AttackerCountTrigger(ai, 1) {}
    };

    class MyAttackerCountTrigger : public AttackerCountTrigger
    {
    public:
        MyAttackerCountTrigger(PlayerbotAI* ai, int amount) : AttackerCountTrigger(ai, amount) {}
        virtual bool IsActive() override;

        virtual std::string getName() override { return "my attacker count"; }
    };

    class MultipleAttackersTrigger : public MyAttackerCountTrigger
    {
    public:
        MultipleAttackersTrigger(PlayerbotAI* ai) : MyAttackerCountTrigger(ai, 2) {}
    };

    class HighThreatTrigger : public Trigger
    {
    public:
        HighThreatTrigger(PlayerbotAI* ai, std::string name = "high threat", int checkinterval = 1) : Trigger(ai, name, checkinterval) {}
        virtual bool IsActive() override;
    };

    class MediumThreatTrigger : public Trigger
    {
    public:
        MediumThreatTrigger(PlayerbotAI* ai, std::string name = "medium threat", int checkinterval = 1) : Trigger(ai, name, checkinterval) {}
        virtual bool IsActive() override;
    };

    class SomeThreatTrigger : public Trigger
    {
    public:
        SomeThreatTrigger(PlayerbotAI* ai, std::string name = "some threat", int checkinterval = 1) : Trigger(ai, name, checkinterval) {}
        virtual bool IsActive() override;
    };

    class NoThreatTrigger : public SomeThreatTrigger
    {
    public:
        NoThreatTrigger(PlayerbotAI* ai, std::string name = "some threat", int checkinterval = 1) : SomeThreatTrigger(ai, name, checkinterval) {}
        virtual bool IsActive() override;
    };

    class AoeTrigger : public AttackerCountTrigger
    {
    public:
        AoeTrigger(PlayerbotAI* ai, int amount = 3, float range = 40.0f) : AttackerCountTrigger(ai, amount), range(range) {}
        std::string getName() override { return "aoe"; }
        bool IsActive() override;

    private:
        float range;
    };

    class MeleeLightAoeTrigger : public AoeTrigger
    {
    public:
        MeleeLightAoeTrigger(PlayerbotAI* ai) : AoeTrigger(ai, 2, 5.0f) {}
    };

    class MeleeMediumAoeTrigger : public AoeTrigger
    {
    public:
        MeleeMediumAoeTrigger(PlayerbotAI* ai) : AoeTrigger(ai, 3, 5.0f) {}
    };

    class MeleeHighAoeTrigger : public AoeTrigger
    {
    public:
        MeleeHighAoeTrigger(PlayerbotAI* ai) : AoeTrigger(ai, 6, 5.0f) {}
    };

    class MeleeVeryHighAoeTrigger : public AoeTrigger
    {
    public:
        MeleeVeryHighAoeTrigger(PlayerbotAI* ai) : AoeTrigger(ai, 10, 5.0f) {}
    };

    class RangedLightAoeTrigger : public AoeTrigger
    {
    public:
        RangedLightAoeTrigger(PlayerbotAI* ai) : AoeTrigger(ai, 2) {}
    };

    class RangedMediumAoeTrigger : public AoeTrigger
    {
    public:
        RangedMediumAoeTrigger(PlayerbotAI* ai) : AoeTrigger(ai, 3) {}
    };

    class RangedHighAoeTrigger : public AoeTrigger
    {
    public:
        RangedHighAoeTrigger(PlayerbotAI* ai) : AoeTrigger(ai, 5) {}
    };

    class RangedVeryHighAoeTrigger : public AoeTrigger
    {
    public:
        RangedVeryHighAoeTrigger(PlayerbotAI* ai) : AoeTrigger(ai, 10) {}
    };

    class BuffTrigger : public SpellTrigger
    {
    public:
        BuffTrigger(PlayerbotAI* ai, std::string spell, int checkInterval = 1, bool checkIsOwner = false) : SpellTrigger(ai, spell, checkInterval) { this->checkIsOwner = checkIsOwner; }

    public:
		virtual std::string GetTargetName() override { return "self target"; }
        virtual bool IsActive() override;

    protected:
        bool checkIsOwner;
    };

    class MyBuffTrigger : public BuffTrigger
    {
    public:
        MyBuffTrigger(PlayerbotAI* ai, std::string spell, int checkInterval = 1) : BuffTrigger(ai, spell, checkInterval) {}

    public:
        virtual bool IsActive() override;
    };

    class BuffOnPartyTrigger : public BuffTrigger
    {
    public:
        BuffOnPartyTrigger(PlayerbotAI* ai, std::string spell, int checkInterval = 2, bool ignoreTanks = false) : BuffTrigger(ai, spell, checkInterval), ignoreTanks(ignoreTanks) {}

    public:
		virtual Value<Unit*>* GetTargetValue() override;
		virtual std::string getName() override { return spell + " on party"; }

    protected:
        bool ignoreTanks;
    };

    class GreaterBuffOnPartyTrigger : public BuffOnPartyTrigger
    {
    public:
        GreaterBuffOnPartyTrigger(PlayerbotAI* ai, std::string spell, std::string lowerSpell, int checkInterval = 2, bool ignoreTanks = false) : BuffOnPartyTrigger(ai, spell, checkInterval, ignoreTanks), lowerSpell(lowerSpell) {}
        virtual Value<Unit*>* GetTargetValue() override;
        virtual bool IsActive() override;

    private:
        std::string lowerSpell;
    };

    class BuffOnTankTrigger : public BuffTrigger
    {
    public:
        BuffOnTankTrigger(PlayerbotAI* ai, std::string spell, int checkInterval = 2) : BuffTrigger(ai, spell, checkInterval) {}

    public:
        virtual Value<Unit*>* GetTargetValue() override;
        virtual std::string getName() override { return spell + " on tank"; }
    };

    class MyBuffOnPartyTrigger : public BuffOnPartyTrigger
    {
    public:
        MyBuffOnPartyTrigger(PlayerbotAI* ai, std::string spell, int checkInterval = 2, bool ignoreTanks = false) : BuffOnPartyTrigger(ai, spell, checkInterval, ignoreTanks) {}

    public:
        virtual Value<Unit*>* GetTargetValue() override;
        virtual std::string getName() override { return spell + " on party"; }
    };

    class NoBuffAndComboPointsAvailableTrigger : public BuffTrigger
    {
    public:
        NoBuffAndComboPointsAvailableTrigger(PlayerbotAI* ai, std::string spell, uint8 comboPoints, bool checkIsOwner = true, int checkInterval = 1) : BuffTrigger(ai, spell, checkInterval, checkIsOwner), comboPoints(comboPoints) {}
        virtual std::string GetTargetName() override { return "self target"; }
        virtual std::string GetComboPointsTargetName() { return "current target"; }
        virtual bool IsActive() override;

    private:
        uint8 comboPoints;
    };

    class NoDebuffAndComboPointsAvailableTrigger : public NoBuffAndComboPointsAvailableTrigger
    {
    public:
        NoDebuffAndComboPointsAvailableTrigger(PlayerbotAI* ai, std::string spell, uint8 comboPoints, bool checkIsOwner = true, int checkInterval = 1) : NoBuffAndComboPointsAvailableTrigger(ai, spell, comboPoints, checkIsOwner, checkIsOwner) {}
        virtual std::string GetTargetName() override { return "current target"; }
    };

    class SpellTargetTrigger : public SpellTrigger
    {
    public:
        SpellTargetTrigger(PlayerbotAI* ai, std::string spell, std::string targetsValue, bool aliveCheck = false, bool auraCheck = false, int checkInterval = 1) : SpellTrigger(ai, spell, checkInterval), targetsValue(targetsValue), aliveCheck(aliveCheck), auraCheck(auraCheck) {}
        virtual std::string GetTargetName() override { return "self target"; }
        virtual bool IsTargetValid(Unit* target);
        virtual bool IsSpellReady();

    private:
        bool IsActive() override;

    private:
        std::string targetsValue;
        bool aliveCheck;
        bool auraCheck;
    };

    class ItemTargetTrigger : public SpellTargetTrigger
    {
    public:
        ItemTargetTrigger(PlayerbotAI* ai, std::string targetsValue, bool aliveCheck = false, bool auraCheck = false, int checkInterval = 1) : SpellTargetTrigger(ai, "item target", targetsValue, aliveCheck, false, checkInterval), itemAuraCheck(auraCheck) {}
        virtual bool IsTargetValid(Unit* target) override;
        virtual bool IsSpellReady() override;
        virtual uint32 GetItemId() = 0;

    private:
        bool itemAuraCheck;
    };

    class ProtectPartyMemberTrigger : public Trigger
    {
    public:
        ProtectPartyMemberTrigger(PlayerbotAI* ai) : Trigger(ai, "protect party member") {}
        virtual std::string GetTargetName() override { return "party member to protect"; }

        virtual bool IsActive() override
        {
            return AI_VALUE(Unit*, "party member to protect");
        }
    };

    class NoAttackersTrigger : public Trigger
    {
    public:
        NoAttackersTrigger(PlayerbotAI* ai, std::string name = "no attackers") : Trigger(ai, name) {}
        virtual bool IsActive() override;
    };

    class NoTargetTrigger : public Trigger
    {
    public:
        NoTargetTrigger(PlayerbotAI* ai) : Trigger(ai, "no target") {}
        virtual bool IsActive() override;
    };

    class InvalidTargetTrigger : public Trigger
    {
    public:
        InvalidTargetTrigger(PlayerbotAI* ai) : Trigger(ai, "invalid target") {}
        virtual bool IsActive() override;
    };

    class TargetInSightTrigger : public Trigger 
    {
    public:
        TargetInSightTrigger(PlayerbotAI* ai) : Trigger(ai, "target in sight") {}
        virtual bool IsActive() override { return AI_VALUE(Unit*, "grind target"); }
    };

    class DebuffTrigger : public BuffTrigger
    {
    public:
        DebuffTrigger(PlayerbotAI* ai, std::string spell, int checkInterval = 1, bool checkIsOwner = false) : BuffTrigger(ai, spell, checkInterval, checkIsOwner) {}

    public:
		virtual std::string GetTargetName() override { return "current target"; }
        virtual bool IsActive() override;

    protected:
        bool HasMaxDebuffs();
    };

    class DebuffOnAttackerTrigger : public DebuffTrigger
    {
    public:
        DebuffOnAttackerTrigger(PlayerbotAI* ai, std::string spell) : DebuffTrigger(ai, spell) {}

    public:
        virtual Value<Unit*>* GetTargetValue() override;
        virtual std::string getName() override { return spell + " on attacker"; }
    };

	class BoostTrigger : public BuffTrigger
	{
	public:
		BoostTrigger(PlayerbotAI* ai, std::string spell, float balance = 50) : BuffTrigger(ai, spell, 3), balance(balance) {}
		virtual bool IsActive() override;

	protected:
		float balance;
	};

    // Custom baseline feature: fires while the boost strategy is manually
    // activated on the combat engine (+boost). Used to gate reserved consumables
    // (Haste Potion 22838 for melee/hunters, Destruction Potion 22839 for
    // ranged casters) so they are used only as part of the boost burst window.
    class BoostPotionActiveTrigger : public Trigger
    {
    public:
        BoostPotionActiveTrigger(PlayerbotAI* ai, std::string name) : Trigger(ai, name) {}
        virtual bool IsActive() override
        {
            if (!ai->HasStrategy("boost", BotState::BOT_STATE_COMBAT))
                return false;

            Unit* target = AI_VALUE(Unit*, "current target");
            if (!target || !target->IsCreature())
                return false;

            // Kazzak (18728) and Doomwalker (17711) are open-world bosses, so they bypass the instance check.
            uint32 entry = target->GetEntry();
            if (entry == 18728 || entry == 17711)
                return true;

            Map* map = bot->GetMap();
            if (!map || (!map->IsDungeon() && !map->IsRaid()))
                return false;

            // Before (rank-based; matched rank-3 elites such as Hellfire Channeler 17256,
            // and missed Kael'thas 19622/24857 which are not rank 3 everywhere):
            // return target && target->IsCreature() && static_cast<Creature*>(target)->IsWorldBoss();
            return target && target->IsCreature() && IsTbcRaidOrDungeonBossEntry(target->GetEntry());
        }

        // TBC raid and dungeon boss entries (creature_template.entry), verified by name against
        // the live tbcmangos DB on 2026-11-24. creature_template.rank is NOT a boss flag: rank 3
        // also covers non-boss elites, so boss identity must come from this list.
        // Excluded on purpose: adds and escorts (Midnight 16151, Hellfire Channeler 17256,
        // Hellfire Warder 18829, Thrall/Jaina/Tyrande escorts, Lurker-style adds), Ragnaros 11502
        // (Molten Core, not TBC), and entries whose boss role was not verified (Reliquary of the Lost 22856,
        // Arcatraz Skyriss variants 21466/21467, Anveena replica 26579).
        static bool IsTbcRaidOrDungeonBossEntry(uint32 entry)
        {
            switch (entry)
            {
                // Dungeons: Hellfire Ramparts, Blood Furnace, Shattered Halls, Slave Pens, Underbog, Steamvault
                case 17307: case 17308: case 17536:                     // Vazruden the Herald, Omor, Nazan
                case 17377: case 17380: case 17381:                     // Keli'dan, Broggok, The Maker
                case 16808: case 16809:                                 // Kargath Bladefist, O'mrogg
                case 17941: case 17991: case 17942:                     // Mennu, Rokmar, Quagmirran
                case 17770: case 18105: case 17826: case 17882:         // Hungarfen, Ghaz'an, Musel'ek, Black Stalker
                case 17797: case 17796: case 17798:                     // Thespia, Steamrigger, Kalithresh
                // Dungeons: Mana-Tombs, Auchenai Crypts, Sethekk Halls, Shadow Labyrinth
                case 18344: case 18341: case 18343:                     // Shaffar, Pandemonius, Tavarok
                case 18371: case 18373:                                 // Shirrak, Maladaar
                case 18472: case 18473:                                 // Darkweaver Syth, Talon King Ikiss
                case 18731: case 18667: case 18732: case 18708:         // Hellmaw, Blackheart, Vorpil, Murmur
                // Dungeons: Old Hillsbrad, Mechanar, Arcatraz, Botanica
                case 17862: case 18096: case 17848: case 17881:         // Skarloc, Epoch Hunter, Lt. Drake, Aeonus
                case 19218: case 19710: case 19219: case 19221: case 19220: // Gyro-Kill, Iron-Hand, Capacitus, Sepethrea, Pathaleon
                case 20870: case 20885: case 20886: case 20912:         // Zereketh, Dalliah, Soccothrates, Skyriss
                case 17976: case 17975: case 17977: case 17978: case 17980: // Sarannis, Freywinn, Warp Splinter, Thorngrin, Laj
                // Karazhan (532)
                case 15687: case 16457: case 16152: case 15688: case 16524: // Moroes, Maiden, Attumen, Illhoof, Shade of Aran
                case 15689: case 15690: case 15691: case 17225: case 16816: // Netherspite, Malchezaar, Curator, Nightbane, Medivh
                case 17521: case 17533: case 17534: case 17535: case 17547: // Big Bad Wolf, Romulo, Julianne, Dorothee, Tinhead
                case 17546: case 17543: case 18168:                     // Roar, Strawman, The Crone
                // Gruul's Lair (565), Magtheridon (544)
                case 18831: case 18832: case 18834: case 18835: case 18836: // Maulgar, Krosh, Olm, Kiggler, Blindeye
                case 19044: case 17257:                                 // Gruul, Magtheridon
                // Serpentshrine Cavern (548)
                case 21216: case 21217: case 21215: case 21214: case 21213: case 21212: // Hydross, Lurker, Leotheras, Karathress, Morogrim, Vashj
                case 21964: case 21965: case 21966:                     // Caribdis, Tidalvess, Sharkkis
                // Tempest Keep (550)
                case 19514: case 19516: case 18805: case 19622:         // Al'ar, Void Reaver, Solarian, Kael'thas
                case 20062: case 20060: case 20063: case 20064:         // Capernian, Sanguinar, Telonicus, Thaladred
                // Black Temple (564)
                case 22887: case 22898: case 22841: case 22871: case 22948: // Najentus, Supremus, Shade of Akama, Gorefiend, Gurtogg
                case 22947: case 22949: case 22950: case 22951: case 22952: // Shahraz, Gathios, Zerevor, Malande, Veras
                case 23426: case 22917:                                 // Illidari Council, Illidan
                // Mount Hyjal (534)
                case 17767: case 17808: case 17842: case 17888: case 17968: // Winterchill, Anetheron, Azgalor, Kaz'rogal, Archimonde
                // Zul'Aman (568)
                case 23574: case 23576: case 23577: case 23578: case 23863: case 24239: // Akil'zon, Nalorakk, Halazzi, Jan'alai, Zul'jin, Malacrass
                // Magisters' Terrace (585)
                case 24723: case 24744: case 24560: case 24857:         // Selin, Vexallus, Delrissa, Kael'thas
                // Sunwell Plateau (580)
                case 24882: case 25038: case 24850: case 24892: case 25166: // Brutallus, Felmyst, Kalecgos, Sathrovarr, Alythess
                case 25741: case 25840: case 25315: case 25165: case 26046: // M'uru, Entropius, Kil'jaeden, Sacrolash, Anveena
                // Open-world raid-tier world bosses (requested 2026-11-24)
                case 18728: case 17711:                                 // Doom Lord Kazzak (Hellfire), Doomwalker (Shadowmoon Valley)
                    return true;
                default:
                    return false;
            }
        }
    };

    class RandomTrigger : public Trigger
    {
    public:
        RandomTrigger(PlayerbotAI* ai, std::string name, int probability = 7) : Trigger(ai, name)
        {
            this->probability = probability;
            lastCheck = time(0);         
        }

        virtual bool IsActive() override;

    protected:
        time_t lastCheck;
        int probability;
    };

    class TimeTrigger : public Trigger
    {
    public:
        TimeTrigger(PlayerbotAI* ai, std::string name, int interval = 2) : Trigger(ai, name, interval) {}
        virtual bool IsActive() override { return true; }
    };

    class AndTrigger : public Trigger, public Qualified
    {
    public:
         AndTrigger(PlayerbotAI* ai, std::string name = "and", int checkInterval = 1) : Trigger(ai, name, checkInterval), Qualified() {}
        virtual bool IsActive() override;
        virtual std::string getName() override;
    };

    class OrTrigger : public Trigger, public Qualified
    {
    public:
        OrTrigger(PlayerbotAI* ai, std::string name = "or", int checkInterval = 1) : Trigger(ai, name, checkInterval), Qualified() {}
        virtual bool IsActive() override;
        virtual std::string getName() override;
    };

    class TwoTriggers : public Trigger
    {
    public:
        TwoTriggers(PlayerbotAI* ai, std::string name1 = "", std::string name2 = "") : Trigger(ai)
        {
            this->name1 = name1;
            this->name2 = name2;
        }

        virtual bool IsActive() override;
        virtual std::string getName() override;

    protected:
        std::string name1;
        std::string name2;
    };

    class ValueTrigger : public Trigger, public Qualified
    {
    public:
        ValueTrigger(PlayerbotAI* ai, std::string name = "val", int checkInterval = 1) : Trigger(ai, name, checkInterval), Qualified() {}
        virtual bool IsActive() override { name = getQualifier();  return AI_VALUE(bool, getQualifier()); }
    };

    class SnareTargetTrigger : public DebuffTrigger
    {
    public:
        SnareTargetTrigger(PlayerbotAI* ai, std::string spell, int interval = 1) : DebuffTrigger(ai, spell, interval) {}
        virtual std::string getName() override { return spell + " on snare target"; }
        virtual Value<Unit*>* GetTargetValue() override;
    };

    class NoManaTrigger : public Trigger
    {
    public:
        NoManaTrigger(PlayerbotAI* ai) : Trigger(ai, "no mana") {}

        virtual bool IsActive() override;
    };

	class LowManaTrigger : public Trigger
	{
	public:
		LowManaTrigger(PlayerbotAI* ai) : Trigger(ai, "low mana") {}

		virtual bool IsActive() override;
	};

	class MediumManaTrigger : public Trigger
	{
	public:
		MediumManaTrigger(PlayerbotAI* ai) : Trigger(ai, "medium mana") {}

		virtual bool IsActive() override;
	};

    class HighManaTrigger : public Trigger
    {
    public:
        HighManaTrigger(PlayerbotAI* ai) : Trigger(ai, "high mana") {}

        virtual bool IsActive() override;
    };

    class AlmostFullManaTrigger : public Trigger
    {
    public:
        AlmostFullManaTrigger(PlayerbotAI* ai) : Trigger(ai, "almost full mana") {}

        virtual bool IsActive() override;
    };

    BEGIN_TRIGGER(PanicTrigger, Trigger)
        virtual std::string getName() override { return "panic"; }
    END_TRIGGER()

    BEGIN_TRIGGER(OutNumberedTrigger, Trigger)
        virtual std::string getName() override { return "outnumbered"; }
    END_TRIGGER()

    BEGIN_TRIGGER(PartyRetreatTrigger, Trigger)
        virtual std::string getName() override { return "party retreat"; }
    END_TRIGGER()

    // Staged Outland travel (2026-09-07): far party bots stage in Shattrath and taxi to the player.
    BEGIN_TRIGGER(StagedOutlandTravelTrigger, Trigger)
        virtual std::string getName() override { return "staged outland travel"; }
    END_TRIGGER()

	class NoPetTrigger : public Trigger
	{
	public:
		NoPetTrigger(PlayerbotAI* ai) : Trigger(ai, "no pet", 30) {}

		virtual bool IsActive() override
        {
			return !AI_VALUE(Unit*, "pet target") && !AI_VALUE2(bool, "mounted", "self target");
		}
	};

	class ItemCountTrigger : public Trigger 
    {
	public:
		ItemCountTrigger(PlayerbotAI* ai, std::string item, int count, int interval = 30) : Trigger(ai, item, interval) 
        {
			this->item = item;
			this->count = count;
		}

		virtual bool IsActive() override;
		virtual std::string getName() override { return "item count"; }

	protected:
		std::string item;
		int count;
	};

    class AmmoCountTrigger : public ItemCountTrigger
    {
    public:
        AmmoCountTrigger(PlayerbotAI* ai, std::string item, uint32 count = 1, int interval = 30) : ItemCountTrigger(ai, item, count, interval) {}
    };

	class HasAuraTrigger : public Trigger, public Qualified
    {
	public:
		HasAuraTrigger(PlayerbotAI* ai, std::string spell = "", int interval = 1, int auraTypeId = TOTAL_AURAS) : Trigger(ai, spell, interval), Qualified(), auraTypeId(auraTypeId) {}
		virtual std::string GetTargetName() override { return "self target"; }
		virtual bool IsActive() override;
      virtual std::string getName() override;

    protected:
        int auraTypeId;
	};

    class HasNoAuraTrigger : public Trigger 
    {
    public:
        HasNoAuraTrigger(PlayerbotAI* ai, std::string spell) : Trigger(ai, spell) {}
        virtual std::string GetTargetName() override { return "self target"; }
        virtual bool IsActive() override;
    };

    class CheatInventoryFullTrigger : public Trigger
    {
    public:
        CheatInventoryFullTrigger(PlayerbotAI* ai) : Trigger(ai, "cheat inventory full", 5) {}
        bool IsActive() override
        {
            return ai->HasCheat(BotCheatMask::item) && bot->IsAlive() &&
                !bot->IsInCombat() && !bot->GetTradeData() &&
                !bot->IsNonMeleeSpellCasted(false) && AI_VALUE(uint8, "bag space") >= 90;
        }
    };
    class TimerTrigger : public Trigger
    {
    public:
        TimerTrigger(PlayerbotAI* ai) : Trigger(ai, "timer"), lastCheck(0) {}

        virtual bool IsActive() override
        {
            if (time(0) != lastCheck)
            {
                lastCheck = time(0);
                return true;
            }
            return false;
        }

    private:
        time_t lastCheck;
    };

	class TankAssistTrigger : public NoAttackersTrigger
	{
	public:
        TankAssistTrigger(PlayerbotAI* ai) : NoAttackersTrigger(ai, "tank assist") {}
		virtual bool IsActive() override;
	};

    class DpsAssistTrigger : public Trigger
	{
	public:
        DpsAssistTrigger(PlayerbotAI* ai) : Trigger(ai, "dps assist", 2) {}
		virtual bool IsActive() override;
	};

    class IsBehindTargetTrigger : public Trigger
    {
    public:
        IsBehindTargetTrigger(PlayerbotAI* ai) : Trigger(ai) {}
        virtual bool IsActive() override;
    };

    class IsNotBehindTargetTrigger : public Trigger
    {
    public:
        IsNotBehindTargetTrigger(PlayerbotAI* ai) : Trigger(ai) {}
        virtual bool IsActive() override;
    };

    class IsNotFacingTargetTrigger : public Trigger
    {
    public:
        IsNotFacingTargetTrigger(PlayerbotAI* ai) : Trigger(ai) {}
        virtual bool IsActive() override;
    };

    class HasCcTargetTrigger : public Trigger
    {
    public:
        HasCcTargetTrigger(PlayerbotAI* ai, std::string name) : Trigger(ai, name) {}
        virtual bool IsActive() override;
    };

	class NoMovementTrigger : public Trigger
	{
	public:
		NoMovementTrigger(PlayerbotAI* ai, std::string name) : Trigger(ai, name) {}
		virtual bool IsActive() override;
	};

    class NoPossibleTargetsTrigger : public Trigger
    {
    public:
        NoPossibleTargetsTrigger(PlayerbotAI* ai) : Trigger(ai, "no possible targets") {}
        virtual bool IsActive() override;
    };

    class NotDpsTargetActiveTrigger : public Trigger
    {
    public:
        NotDpsTargetActiveTrigger(PlayerbotAI* ai) : Trigger(ai, "not dps target active", 2) {}
        virtual bool IsActive() override;
    };

    class NotDpsAoeTargetActiveTrigger : public Trigger
    {
    public:
        NotDpsAoeTargetActiveTrigger(PlayerbotAI* ai) : Trigger(ai, "not dps aoe target active") {}
        virtual bool IsActive() override;
    };

    class PossibleAddsTrigger : public Trigger
    {
    public:
        PossibleAddsTrigger(PlayerbotAI* ai) : Trigger(ai, "possible adds") {}
        virtual bool IsActive() override;
    };

    class IsSwimmingTrigger : public Trigger
    {
    public:
        IsSwimmingTrigger(PlayerbotAI* ai) : Trigger(ai, "swimming") {}
        virtual bool IsActive() override;
    };

    class HasNearestAddsTrigger : public Trigger
    {
    public:
        HasNearestAddsTrigger(PlayerbotAI* ai) : Trigger(ai, "has nearest adds") {}
        virtual bool IsActive() override;
    };

    class HasItemForSpellTrigger : public Trigger
    {
    public:
        HasItemForSpellTrigger(PlayerbotAI* ai, std::string spell) : Trigger(ai, spell) {}
        virtual bool IsActive() override;
    };

    class TargetChangedTrigger : public Trigger
    {
    public:
        TargetChangedTrigger(PlayerbotAI* ai) : Trigger(ai, "target changed") {}
        virtual bool IsActive() override;
    };

    class InterruptEnemyHealerTrigger : public SpellTrigger
    {
    public:
        InterruptEnemyHealerTrigger(PlayerbotAI* ai, std::string spell) : SpellTrigger(ai, spell) {}
        virtual Value<Unit*>* GetTargetValue() override;
        virtual std::string getName() override { return spell + " on enemy healer"; }
    };

    class RandomBotUpdateTrigger : public RandomTrigger
    {
    public:
        RandomBotUpdateTrigger(PlayerbotAI* ai) : RandomTrigger(ai, "random bot update", 30) {}

        virtual bool IsActive() override
        {
            return RandomTrigger::IsActive() && AI_VALUE(bool, "random bot update");
        }
    };

    class NoNonBotPlayersAroundTrigger : public Trigger
    {
    public:
        NoNonBotPlayersAroundTrigger(PlayerbotAI* ai) : Trigger(ai, "no non bot players around", 10) {}

        virtual bool IsActive() override
        {
            return !ai->HasPlayerNearby();
            /*if (!bot->InBattleGround())
                return AI_VALUE(std::list<ObjectGuid>, "nearest non bot players").empty();
            else
                return false;*/
        }
    };

    class NewPlayerNearbyTrigger : public Trigger
    {
    public:
        NewPlayerNearbyTrigger(PlayerbotAI* ai) : Trigger(ai, "new player nearby", 10) {}

        virtual bool IsActive() override
        {
            return AI_VALUE(ObjectGuid, "new player nearby");
        }
    };

    class CollisionTrigger : public Trigger
    {
    public:
        CollisionTrigger(PlayerbotAI* ai) : Trigger(ai, "collision", 5) {}

        virtual bool IsActive() override
        {
            return AI_VALUE2(bool, "collision", "self target");
        }
    };

    class StayTimeTrigger : public Trigger
    {
    public:
        StayTimeTrigger(PlayerbotAI* ai, uint32 delay, std::string name) : Trigger(ai, name, 5), delay(delay) {}

        virtual bool IsActive() override;

    private:
        uint32 delay;
    };

    class SitTrigger : public StayTimeTrigger
    {
    public:
        SitTrigger(PlayerbotAI* ai) : StayTimeTrigger(ai, sPlayerbotAIConfig.sitDelay, "sit") {}
    };

    class ReturnTrigger : public StayTimeTrigger
    {
    public:
        ReturnTrigger(PlayerbotAI* ai) : StayTimeTrigger(ai, sPlayerbotAIConfig.returnDelay, "return") {}
    };

    class ReturnToStayPositionTrigger : public Trigger
    {
    public:
        ReturnToStayPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "return to stay position", 2) {}

        virtual bool IsActive() override;
    };

    class ReturnToPullPositionTrigger : public Trigger
    {
    public:
        ReturnToPullPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "return to pull position", 2) {}

        virtual bool IsActive() override;
    };

    class GiveItemTrigger : public Trigger
    {
    public:
        GiveItemTrigger(PlayerbotAI* ai, std::string name, std::string item) : Trigger(ai, name, 2), item(item) {}

        virtual bool IsActive() override
        {
            return AI_VALUE2(Unit*, "party member without item", item) && AI_VALUE2(uint32, "item count", item);
        }

    protected:
        std::string item;
    };

    class GiveFoodTrigger : public GiveItemTrigger
    {
    public:
        GiveFoodTrigger(PlayerbotAI* ai) : GiveItemTrigger(ai, "give food", "conjured food") {}

        virtual bool IsActive() override
        {
            return AI_VALUE(Unit*, "party member without food") && AI_VALUE2(uint32, "item count", item);
        }
    };

    class GiveWaterTrigger : public GiveItemTrigger
    {
    public:
        GiveWaterTrigger(PlayerbotAI* ai) : GiveItemTrigger(ai, "give water", "conjured water") {}

        virtual bool IsActive() override
        {
            return AI_VALUE(Unit*, "party member without water") && AI_VALUE2(uint32, "item count", item);
        }
    };

    class IsMountedTrigger : public Trigger
    {
    public:
        IsMountedTrigger(PlayerbotAI* ai) : Trigger(ai, "mounted", 1) {}

    public:
        virtual bool IsActive() override;
    };

    class CorpseNearTrigger : public Trigger
    {
    public:
        CorpseNearTrigger(PlayerbotAI* ai) : Trigger(ai, "corpse near", 10) {}

    public:
        virtual bool IsActive() override;
    };

    class IsFallingTrigger : public Trigger
    {
    public:
        IsFallingTrigger(PlayerbotAI* ai) : Trigger(ai, "falling", 10) {}

    public:
        virtual bool IsActive() override;
    };

    class IsFallingFarTrigger : public Trigger
    {
    public:
        IsFallingFarTrigger(PlayerbotAI* ai) : Trigger(ai, "falling far", 10) {}

    public:
        virtual bool IsActive() override;
    };

    class UseTrinketTrigger : public Trigger
    {
    public:
        UseTrinketTrigger(PlayerbotAI* ai) : Trigger(ai, "use trinket", 3) {}
        virtual bool IsActive() override { return !AI_VALUE(std::list<Item*>, "trinkets on use").empty(); }
    };

    class HasAreaDebuffTrigger : public Trigger 
    {
    public:
        HasAreaDebuffTrigger(PlayerbotAI* ai) : Trigger(ai, "has area debuff", 3) {}
        virtual bool IsActive() override;
    };

    // racials

    class BerserkingTrigger : public BoostTrigger
    {
    public:
        BerserkingTrigger(PlayerbotAI* ai) : BoostTrigger(ai, "berserking") {}

        // 2026-09-13: boost-type racials fire only while co +boost is active
        // (part of the boost burst, not on automatic cooldown rotation).
        virtual bool IsActive() override
        {
            return ai->HasStrategy("boost", BotState::BOT_STATE_COMBAT) && BoostTrigger::IsActive();
        }
    };

    class BloodFuryTrigger : public BoostTrigger
    {
    public:
        BloodFuryTrigger(PlayerbotAI* ai) : BoostTrigger(ai, "blood fury") {}

        // 2026-09-13: boost-type racials fire only while co +boost is active
        // (part of the boost burst, not on automatic cooldown rotation).
        virtual bool IsActive() override
        {
            return ai->HasStrategy("boost", BotState::BOT_STATE_COMBAT) && BoostTrigger::IsActive();
        }
    };

    class CannibalizeTrigger : public Trigger
    {
    public:
        CannibalizeTrigger(PlayerbotAI* ai) : Trigger(ai, "cannibalize") {}

        virtual bool IsActive() override
        {
            if (AI_VALUE2(uint8, "health", "self target") > sPlayerbotAIConfig.almostFullHealth)
                return false;

            std::list<ObjectGuid> corpses = context->GetValue<std::list<ObjectGuid> >("nearest corpses")->Get();
            for (std::list<ObjectGuid>::iterator i = corpses.begin(); i != corpses.end(); i++)
            {
                if (!i->IsUnit())
                    continue;

                Unit* corpse = ai->GetUnit(*i);
                if (!corpse)
                    continue;

                if (!(corpse->GetCreatureType() == CREATURE_TYPE_HUMANOID || corpse->GetCreatureType() == CREATURE_TYPE_UNDEAD))
                    continue;

                if (sServerFacade.GetDistance2d(bot, corpse) <= 5.0f)
                    return true;
            }
            return false;
        }

    };

    class WOtFTrigger : public Trigger
    {
    public:
        WOtFTrigger(PlayerbotAI* ai) : Trigger(ai, "will of the forsaken") {}

        virtual bool IsActive() override
        {
            return bot->HasAuraType(SPELL_AURA_MOD_FEAR);
            return bot->HasAuraType(SPELL_AURA_MOD_STUN);
            return bot->HasAuraType(SPELL_AURA_MOD_CHARM);
            return bot->HasAuraType(SPELL_AURA_MOD_CONFUSE);
        }
    };

    class RootedTrigger : public Trigger
    {
    public:
        RootedTrigger(PlayerbotAI* ai) : Trigger(ai, "rooted") {}

        bool IsActive() override
        {
            // 6 Nov 2026: Freedom cannot break fear/stun/confuse; do not burn it while one is up.
            if (bot->HasAuraType(SPELL_AURA_MOD_FEAR) || bot->HasAuraType(SPELL_AURA_MOD_STUN) ||
                bot->HasAuraType(SPELL_AURA_MOD_CONFUSE) || bot->hasUnitState(UNIT_STAT_FLEEING | UNIT_STAT_CONFUSED | UNIT_STAT_STUNNED))
                return false;
            return bot->HasAuraType(SPELL_AURA_MOD_ROOT) ||
                   (bot->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED) && !ai->HasAnyAuraOf(bot, "tree of life", NULL));
        }
    };

    class PartyMemberRootedTrigger : public Trigger
    {
    public:
        PartyMemberRootedTrigger(PlayerbotAI* ai) : Trigger(ai, "party member rooted") {}

        bool IsActive() override
        {
            return AI_VALUE(Unit*, "party member to remove roots");
        }
    };

    class FearedTrigger : public Trigger
    {
    public:
        FearedTrigger(PlayerbotAI* ai) : Trigger(ai, "feared") {}

        bool IsActive() override
        {
            return bot->HasAuraType(SPELL_AURA_MOD_FEAR);
        }
    };

    class StunnedTrigger : public Trigger
    {
    public:
        StunnedTrigger(PlayerbotAI* ai) : Trigger(ai, "stunned") {}

        bool IsActive() override
        {
            return bot->HasAuraType(SPELL_AURA_MOD_STUN);
        }
    };

    class CharmedTrigger : public Trigger
    {
    public:
        CharmedTrigger(PlayerbotAI* ai) : Trigger(ai, "charmed") {}

        bool IsActive() override
        {
            return bot->HasAuraType(SPELL_AURA_MOD_CHARM);
        }
    };

    class StoneformTrigger : public Trigger
    {
    public:
        StoneformTrigger(PlayerbotAI* ai) : Trigger(ai, "stoneform") {}

        virtual bool IsActive() override
        {
            uint32 disMask = GetDispellMask(DISPEL_DISEASE);
            uint32 poisMask = GetDispellMask(DISPEL_POISON);
            uint32 bleedType = 1 << (MECHANIC_BLEED - 1);
            for (auto itr : bot->GetSpellAuraHolderMap())
            {
                SpellEntry const* spell = itr.second->GetSpellProto();
                if (IsPositiveSpell(spell->Id))
                    continue;

                if (((1 << spell->Dispel) & disMask) || ((1 << spell->Dispel) & poisMask))
                    return true;

                if (!spell->HasAttribute(SPELL_ATTR_NO_IMMUNITIES) && itr.second->HasMechanicMask(bleedType))
                    return true;
            }
            return false;
        }
    };

    class ShadowmeldTrigger : public Trigger
    {
    public:
        ShadowmeldTrigger(PlayerbotAI* ai) : Trigger(ai, "shadowmeld") {}

        virtual bool IsActive() override
        {
            Unit* master = ai->GetMaster();
            if (ai->HasAura("shadowmeld", bot))
                return false;
            return ((!master || (master && master->HasStealthAura() && !master->IsMoving())) && !bot->IsMoving());
        }
    };

    class ManaTapTrigger : public Trigger
    {
    public:
        ManaTapTrigger(PlayerbotAI* ai) : Trigger(ai, "mana tap") {}

        virtual bool IsActive() override
        {
            Unit* target = AI_VALUE(Unit*, "current target");
            return target && AI_VALUE2(bool, "has mana", "current target");
        }
    };

    class ArcanetorrentTrigger : public InterruptSpellTrigger
    {
    public:
        ArcanetorrentTrigger(PlayerbotAI* ai) : InterruptSpellTrigger(ai, "arcane torrent") {}

        virtual bool IsActive() override
        {
            Unit* target = AI_VALUE(Unit*, "current target");
            return InterruptSpellTrigger::IsActive() && target && AI_VALUE2(float, "distance", "current target") <= 8.0f;
        }
    };

    class WarStompTrigger : public Trigger
    {
    public:
        WarStompTrigger(PlayerbotAI* ai) : Trigger(ai, "war stomp") {}

        virtual bool IsActive() override
        {
            Unit* target = AI_VALUE(Unit*, "current target");
            return target && AI_VALUE2(bool, "combat", "self target") && AI_VALUE2(float, "distance", "current target") <= 8.0f &&
                (AI_VALUE2(uint8, "health", "self target") < sPlayerbotAIConfig.mediumHealth ||
                    AI_VALUE(uint8, "my attacker count") >= 3 ||
                    target->IsNonMeleeSpellCasted(true));
        }
    };

    class PerceptionTrigger : public BuffTrigger
    {
    public:
        PerceptionTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "perception") {}

        virtual bool IsActive() override
        {
            for (auto& attacker : ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get())
            {
                Unit* enemy = ai->GetUnit(attacker);
                if (!enemy)
                    continue;

                if (enemy->getClass() == CLASS_ROGUE || enemy->getClass() == CLASS_DRUID)
                    return true;
            }
            return false;
        }
    };

    class InPvpTrigger : public Trigger
    {
    public:
        InPvpTrigger(PlayerbotAI* ai, std::string name = "in pvp") : Trigger(ai, name, 5) {}
        bool IsActive() override;
    };

    class InPveTrigger : public Trigger
    {
    public:
        InPveTrigger(PlayerbotAI* ai, std::string name = "in pve") : Trigger(ai, name, 5) {}
        bool IsActive() override;
    };

    class InRaidFightTrigger : public Trigger
    {
    public:
        InRaidFightTrigger(PlayerbotAI* ai, std::string name = "in raid fight") : Trigger(ai, name, 5) {}
        bool IsActive() override;
    };

    // Fires when the bot's live talent tab no longer matches the tab recorded
    // the last time strategies were built from talents (see "manual int /
    // spec tab"). Compared at most every 30 s, noncombat only: talent points
    // can only change at a trainer, so this cannot fire mid-fight.
    class SpecChangedTrigger : public Trigger
    {
    public:
        SpecChangedTrigger(PlayerbotAI* ai) : Trigger(ai, "spec changed", 30) {}
        bool IsActive() override;
    };

    class HasBlessingOfSalvationTrigger : public HasAuraTrigger
    {
    public:
        HasBlessingOfSalvationTrigger(PlayerbotAI* ai) : HasAuraTrigger(ai, "blessing of salvation") {}
    };

    class HasGreaterBlessingOfSalvationTrigger : public HasAuraTrigger
    {
    public:
        HasGreaterBlessingOfSalvationTrigger(PlayerbotAI* ai) : HasAuraTrigger(ai, "greater blessing of salvation") {}
    };

    class BuffOnTargetTrigger : public Trigger
    {
    public:
        BuffOnTargetTrigger(PlayerbotAI* ai, std::string name, uint32 buffID)
        : Trigger(ai, name, 1)
        , buffID(buffID) {}

        virtual bool IsActive() override;

    protected:
        virtual std::string GetTargetName() override { return "current target"; }

    protected:
        uint32 buffID;
    };

    class DispelOnTargetTrigger : public Trigger
    {
    public:
        DispelOnTargetTrigger(PlayerbotAI* ai, std::string name, DispelType dispelType, int checkInterval = 1)
        : Trigger(ai, name, checkInterval)
        , dispelType(dispelType) {}

        virtual bool IsActive() override;

    protected:
        virtual std::string GetTargetName() override { return "current target"; }

    private:
        DispelType dispelType;
    };

    class DispelEnrageOnTargetTrigger : public DispelOnTargetTrigger
    {
    public:
        DispelEnrageOnTargetTrigger(PlayerbotAI* ai, std::string name = "dispel enrage") : DispelOnTargetTrigger(ai, name, DISPEL_ENRAGE) {}
    };

    class HasPoisonDebuffTrigger : public Trigger
    {
    public:
        HasPoisonDebuffTrigger(PlayerbotAI* ai) : Trigger(ai, "has poison debuff", 3) {}

        bool IsActive() override
        {
            return ai->HasAuraToDispel(bot, DISPEL_POISON);
        }
    };

    class RtscJumpTrigger : public Trigger
    {
    public:
        RtscJumpTrigger(PlayerbotAI* ai) : Trigger(ai, "rtsc jump active") {}

        bool IsActive() override;
    };

    class RtscActiveMoveTrigger : public Trigger
    {
    public:
        RtscActiveMoveTrigger(PlayerbotAI* ai) : Trigger(ai, "rtsc active move") {}

        bool IsActive() override;
    };

    class AtWarTrigger : public Trigger
    {
    public:
        AtWarTrigger(PlayerbotAI* ai) : Trigger(ai, "at war", 60) {}

        bool IsActive() override;
    };
}

class PotionCooldownTrigger : public ai::ItemBuffReadyTrigger
{
public:
    PotionCooldownTrigger(PlayerbotAI* ai, uint32 itemID = 0, uint32 buffID = 0)
        : ai::ItemBuffReadyTrigger(ai, "potion cooldown", itemID, buffID), lastPotionTime(0), localItemID(itemID), localBuffID(buffID) {}

    virtual bool IsActive() override
    {
        if (localItemID == 0 && localBuffID == 0)
        {
            time_t now = time(0);
            if (now - lastPotionTime >= 120)
            {
                lastPotionTime = now;
                return true;
            }
            return false;
        }

        return ai::ItemBuffReadyTrigger::IsActive();
    }

private:
    time_t lastPotionTime;
    uint32 localItemID;
    uint32 localBuffID;
};

#include "RangeTriggers.h"
#include "HealthTriggers.h"
#include "CureTriggers.h"
