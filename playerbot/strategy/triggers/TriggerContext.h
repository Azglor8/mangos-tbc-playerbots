#pragma once

#include "playerbot/strategy/actions/PullActions.h"
#include "playerbot/strategy/actions/PullCcActions.h"

#include "HealthTriggers.h"
#include "GenericTriggers.h"
#include "LootTriggers.h"
#include "GenericTriggers.h"
#include "LfgTriggers.h"
#include "PvpTriggers.h"
#include "RpgTriggers.h"
#include "TravelTriggers.h"
#include "RtiTriggers.h"
#include "CureTriggers.h"
#include "GuildTriggers.h"
#include "StuckTriggers.h"
#include "BotStateTriggers.h"
#include "PullTriggers.h"
#include "OnyxiasLairDungeonTriggers.h"
#include "MoltenCoreDungeonTriggers.h"
#include "BlackwingLairDungeonTriggers.h"
#include "KarazhanDungeonTriggers.h"
#include "NaxxramasDungeonTriggers.h"
#include "MechanarDungeonTriggers.h"
#include "ArcatrazDungeonTriggers.h"
#include "GruulsLairDungeonTriggers.h"
#include "playerbot/strategy/generic/MagtheridonStrategy.h"
#include "playerbot/strategy/generic/HellfireWarderStrategy.h"
#include "playerbot/strategy/generic/TidewalkerTrash.h"
#include "playerbot/strategy/generic/CoilfangWitchTrash.h"
#include "playerbot/strategy/generic/TempestKeepTrashStrategy.h"
#include "playerbot/strategy/generic/CrucibleRingStrategy.h"
#include "playerbot/strategy/generic/RaidTrashCcStrategy.h"
#include "playerbot/strategy/generic/OutlandWorldBossStrategies.h"
#include "playerbot/strategy/generic/SerpentshrineStrategies.h"
#include "playerbot/strategy/generic/TempestKeepStrategies.h"
#include "playerbot/strategy/generic/LurkerFishing.h"
#include "playerbot/strategy/generic/RaidMisdirection.h"
#include "SteamvaultDungeonTriggers.h"
#include "BotanicaDungeonTriggers.h"
#include "BlackheartDungeonTriggers.h"
#include "MurmurDungeonTriggers.h"
#include "SethekkDungeonTriggers.h"
#include "AuchenaiCryptsDungeonTriggers.h"
#include "RampartsDungeonTriggers.h"
#include "ShatteredHallsDungeonTriggers.h"
#include "MogorDungeonTriggers.h"
#include "OldHillsbradDungeonTriggers.h"
#include "GlyphTriggers.h"
#include "../generic/OfftankStrategy.h"
#include "WorldBuffTravelTriggers.h"
#include "../generic/ArenaBrainStrategy.h"
#include "../generic/BgDirectorStrategy.h"

#ifdef GenerateBotTests
#include "../tests/TestTriggers.h"
#endif

namespace ai
{
    class TriggerContext : public NamedObjectContext<Trigger>
    {
    public:
        TriggerContext()
        {
            creators["return"] = [](PlayerbotAI* ai) { return new ReturnTrigger(ai); };
            creators["sit"] = [](PlayerbotAI* ai) { return new SitTrigger(ai); };
            creators["return to stay position"] = [](PlayerbotAI* ai) { return new ReturnToStayPositionTrigger(ai); };
            creators["return to pull position"] = [](PlayerbotAI* ai) { return new ReturnToPullPositionTrigger(ai); };
            creators["collision"] = [](PlayerbotAI* ai) { return new CollisionTrigger(ai); };

            creators["timer"] = [](PlayerbotAI* ai) { return new TimerTrigger(ai); };
            creators["random"] = [](PlayerbotAI* ai) { return new RandomTrigger(ai, "random", 20); };
            creators["seldom"] = [](PlayerbotAI* ai) { return new RandomTrigger(ai, "seldom", 300); };
            creators["often"] = [](PlayerbotAI* ai) { return new RandomTrigger(ai, "often", 5); };
            creators["boost potion active"] = [](PlayerbotAI* ai) { return new BoostPotionActiveTrigger(ai, "boost potion active"); };
            creators["very often"] = [](PlayerbotAI* ai) { return new TimeTrigger(ai, "very often", 5); };
            creators["cheat inventory full"] = [](PlayerbotAI* ai) { return new CheatInventoryFullTrigger(ai); };

            creators["target critical health"] = [](PlayerbotAI* ai) { return new TargetCriticalHealthTrigger(ai); };

            creators["critical health"] = [](PlayerbotAI* ai) { return new CriticalHealthTrigger(ai); };
            creators["low health"] = [](PlayerbotAI* ai) { return new LowHealthTrigger(ai); };
            creators["should rest eat"] = [](PlayerbotAI* ai) { return new WantsRestEatTrigger(ai); };
            creators["medium health"] = [](PlayerbotAI* ai) { return new MediumHealthTrigger(ai); };
            creators["almost full health"] = [](PlayerbotAI* ai) { return new AlmostFullHealthTrigger(ai); };

            creators["no mana"] = [](PlayerbotAI* ai) { return new NoManaTrigger(ai); };
            creators["low mana"] = [](PlayerbotAI* ai) { return new LowManaTrigger(ai); };
            creators["medium mana"] = [](PlayerbotAI* ai) { return new MediumManaTrigger(ai); };
            creators["high mana"] = [](PlayerbotAI* ai) { return new HighManaTrigger(ai); };
            creators["should rest drink"] = [](PlayerbotAI* ai) { return new WantsRestDrinkTrigger(ai); };
            creators["almost full mana"] = [](PlayerbotAI* ai) { return new AlmostFullManaTrigger(ai); };

            creators["party member critical health"] = [](PlayerbotAI* ai) { return new PartyMemberCriticalHealthTrigger(ai); };
            creators["party member low health"] = [](PlayerbotAI* ai) { return new PartyMemberLowHealthTrigger(ai); };
            creators["party member medium health"] = [](PlayerbotAI* ai) { return new PartyMemberMediumHealthTrigger(ai); };
            creators["party member almost full health"] = [](PlayerbotAI* ai) { return new PartyMemberAlmostFullHealthTrigger(ai); };

            creators["protect party member"] = [](PlayerbotAI* ai) { return new ProtectPartyMemberTrigger(ai); };

            creators["light rage available"] = [](PlayerbotAI* ai) { return new LightRageAvailableTrigger(ai); };
            creators["medium rage available"] = [](PlayerbotAI* ai) { return new MediumRageAvailableTrigger(ai); };
            creators["high rage available"] = [](PlayerbotAI* ai) { return new HighRageAvailableTrigger(ai); };

            creators["no energy available"] = [](PlayerbotAI* ai) { return new NoEnergyAvailableTrigger(ai); };
            creators["light energy available"] = [](PlayerbotAI* ai) { return new LightEnergyAvailableTrigger(ai); };
            creators["medium energy available"] = [](PlayerbotAI* ai) { return new MediumEnergyAvailableTrigger(ai); };
            creators["high energy available"] = [](PlayerbotAI* ai) { return new HighEnergyAvailableTrigger(ai); };

            creators["loot available"] = [](PlayerbotAI* ai) { return new LootAvailableTrigger(ai); };
            creators["no attackers"] = [](PlayerbotAI* ai) { return new NoAttackersTrigger(ai); };
            creators["no target"] = [](PlayerbotAI* ai) { return new NoTargetTrigger(ai); };
            creators["target in sight"] = [](PlayerbotAI* ai) { return new TargetInSightTrigger(ai); };
            creators["not dps target active"] = [](PlayerbotAI* ai) { return new NotDpsTargetActiveTrigger(ai); };
            creators["not dps aoe target active"] = [](PlayerbotAI* ai) { return new NotDpsAoeTargetActiveTrigger(ai); };
            creators["has nearest adds"] = [](PlayerbotAI* ai) { return new HasNearestAddsTrigger(ai); };
            creators["enemy player near"] = [](PlayerbotAI* ai) { return new EnemyPlayerNear(ai); };
            creators["arena focus"] = [](PlayerbotAI* ai) { return new ArenaFocusTrigger(ai); };
            creators["arena burst window"] = [](PlayerbotAI* ai) { return new ArenaBurstWindowTrigger(ai); };
            creators["arena interrupt"] = [](PlayerbotAI* ai) { return new ArenaInterruptTrigger(ai); };
            creators["arena cc"] = [](PlayerbotAI* ai) { return new ArenaCrowdControlTrigger(ai); };
            creators["arena peel"] = [](PlayerbotAI* ai) { return new ArenaPeelTrigger(ai); };
            creators["arena rescue cc"] = [](PlayerbotAI* ai) { return new ArenaRescueControlTrigger(ai); };
            creators["bg priority target"] = [](PlayerbotAI* ai) { return new BgPriorityTargetTrigger(ai); };
            creators["bg peel"] = [](PlayerbotAI* ai) { return new BgPeelTrigger(ai); };
            creators["bg healer follow"] = [](PlayerbotAI* ai) { return new BgHealerFollowTrigger(ai); };
            creators["arena defensive"] = [](PlayerbotAI* ai) { return new ArenaDefensiveTrigger(ai); };
            creators["arena trinket"] = [](PlayerbotAI* ai) { return new ArenaTrinketTrigger(ai); };
            creators["arena offensive cooldown"] = [](PlayerbotAI* ai) { return new ArenaOffensiveCooldownTrigger(ai); };
            creators["arena los"] = [](PlayerbotAI* ai) { return new ArenaLineOfSightTrigger(ai); };
            creators["arena leash"] = [](PlayerbotAI* ai) { return new ArenaLeashTrigger(ai); };
            creators["arena healer kite"] = [](PlayerbotAI* ai) { return new ArenaHealerKiteTrigger(ai); };
            creators["arena mana pressure"] = [](PlayerbotAI* ai) { return new ArenaManaPressureTrigger(ai); };
            creators["arena druid heal"] = [](PlayerbotAI* ai) { return new ArenaDruidHealTrigger(ai); };
            creators["arena mount"] = [](PlayerbotAI* ai) { return new ArenaMountTrigger(ai); };
            creators["arena opening"] = [](PlayerbotAI* ai) { return new ArenaOpeningTrigger(ai); };
            creators["arena rogue opener"] = [](PlayerbotAI* ai) { return new ArenaRogueOpenerTrigger(ai); };
            creators["arena ranged pressure"] = [](PlayerbotAI* ai) { return new ArenaRangedPressureTrigger(ai); };
            creators["arena melee pressure"] = [](PlayerbotAI* ai) { return new ArenaMeleePressureTrigger(ai); };
            creators["arena retreat"] = [](PlayerbotAI* ai) { return new ArenaRetreatTrigger(ai); };
            creators["arena totem kill"] = [](PlayerbotAI* ai) { return new ArenaTotemKillTrigger(ai); };
            creators["arena rez denial"] = [](PlayerbotAI* ai) { return new ArenaRezDenialTrigger(ai); };

            creators["combat start"] = [](PlayerbotAI* ai) { return new CombatStartTrigger(ai); };
            creators["combat end"] = [](PlayerbotAI* ai) { return new CombatEndTrigger(ai); };
            creators["death"] = [](PlayerbotAI* ai) { return new DeathTrigger(ai); };
            creators["resurrect"] = [](PlayerbotAI* ai) { return new ResurrectTrigger(ai); };

            creators["pull start"] = [](PlayerbotAI* ai) { return new PullStartTrigger(ai); };
            creators["pull end"] = [](PlayerbotAI* ai) { return new PullEndTrigger(ai); };
            creators["pullcc retry"] = [](PlayerbotAI* ai) { return new PullCcRetryTrigger(ai); };
            creators["pullhunter retry"] = [](PlayerbotAI* ai) { return new PullHunterRetryTrigger(ai); };
            creators["separate tank from cc"] = [](PlayerbotAI* ai) { return new PullCcTankSeparationTrigger(ai); };
            creators["dps assist"] = [](PlayerbotAI* ai) { return new DpsAssistTrigger(ai); };
            creators["tank assist"] = [](PlayerbotAI* ai) { return new TankAssistTrigger(ai); };
            creators["lose aggro"] = [](PlayerbotAI* ai) { return new LoseAggroTrigger(ai); };
            creators["has aggro"] = [](PlayerbotAI* ai) { return new HasAggroTrigger(ai); };

            creators["ranged light aoe"] = [](PlayerbotAI* ai) { return new RangedLightAoeTrigger(ai); };
            creators["ranged medium aoe"] = [](PlayerbotAI* ai) { return new RangedMediumAoeTrigger(ai); };
            creators["ranged high aoe"] = [](PlayerbotAI* ai) { return new RangedHighAoeTrigger(ai); };
            creators["ranged very high aoe"] = [](PlayerbotAI* ai) { return new RangedVeryHighAoeTrigger(ai); };
            creators["melee light aoe"] = [](PlayerbotAI* ai) { return new RangedLightAoeTrigger(ai); };
            creators["melee medium aoe"] = [](PlayerbotAI* ai) { return new RangedMediumAoeTrigger(ai); };
            creators["melee high aoe"] = [](PlayerbotAI* ai) { return new RangedHighAoeTrigger(ai); };
            creators["melee very high aoe"] = [](PlayerbotAI* ai) { return new RangedVeryHighAoeTrigger(ai); };

            creators["has area debuff"] = [](PlayerbotAI* ai) { return new HasAreaDebuffTrigger(ai); };
            creators["has aura"] = [](PlayerbotAI* ai) { return new HasAuraTrigger(ai); };

            creators["potion cooldown"] = [](PlayerbotAI* ai) { return new PotionCooldownTrigger(ai); };

            creators["enemy out of melee"] = [](PlayerbotAI* ai) { return new EnemyOutOfMeleeTrigger(ai); };
            creators["enemy out of spell"] = [](PlayerbotAI* ai) { return new EnemyOutOfSpellRangeTrigger(ai); };
            creators["enemy too close for spell"] = [](PlayerbotAI* ai) { return new EnemyTooCloseForSpellTrigger(ai); };
            creators["enemy too close for shoot"] = [](PlayerbotAI* ai) { return new EnemyTooCloseForShootTrigger(ai); };
            creators["enemy too close for melee"] = [](PlayerbotAI* ai) { return new EnemyTooCloseForMeleeTrigger(ai); };
            creators["enemy is close"] = [](PlayerbotAI* ai) { return new EnemyIsCloseTrigger(ai); };
            creators["party member to heal out of spell range"] = [](PlayerbotAI* ai) { return new PartyMemberToHealOutOfSpellRangeTrigger(ai); };
            creators["enemy fifteen yards"] = [](PlayerbotAI* ai) { return new EnemyInRangeTrigger(ai, "enemy fifteen yards", 15.0f); };
            creators["enemy ten yards"] = [](PlayerbotAI* ai) { return new EnemyInRangeTrigger(ai, "enemy ten yards", 10.0f); };
            creators["enemy five yards"] = [](PlayerbotAI* ai) { return new EnemyInRangeTrigger(ai, "enemy five yards", 5.0f); };
            creators["wait for attack safe distance"] = [](PlayerbotAI* ai) { return new WaitForAttackSafeDistanceTrigger(ai); };
            creators["enemy player ten yards"] = [](PlayerbotAI* ai) { return new EnemyInRangeTrigger(ai, "enemy player ten yards", 10.0f, true); };
            creators["combo points available"] = [](PlayerbotAI* ai) { return new ComboPointsAvailableTrigger(ai); };
            creators["multiple attackers"] = [](PlayerbotAI* ai) { return new MultipleAttackersTrigger(ai); };
            creators["high threat"] = [](PlayerbotAI* ai) { return new HighThreatTrigger(ai); };
            creators["medium threat"] = [](PlayerbotAI* ai) { return new MediumThreatTrigger(ai); };
            creators["some threat"] = [](PlayerbotAI* ai) { return new SomeThreatTrigger(ai); };
            creators["no threat"] = [](PlayerbotAI* ai) { return new NoThreatTrigger(ai); };
            creators["dead"] = [](PlayerbotAI* ai) { return new DeadTrigger(ai); };
            creators["corpse near"] = [](PlayerbotAI* ai) { return new CorpseNearTrigger(ai); };
            creators["party member dead"] = [](PlayerbotAI* ai) { return new PartyMemberDeadTrigger(ai); };
            creators["no pet"] = [](PlayerbotAI* ai) { return new NoPetTrigger(ai); };
            creators["has attackers"] = [](PlayerbotAI* ai) { return new HasAttackersTrigger(ai); };
            creators["no possible targets"] = [](PlayerbotAI* ai) { return new NoPossibleTargetsTrigger(ai); };
            creators["possible adds"] = [](PlayerbotAI* ai) { return new PossibleAddsTrigger(ai); };
            creators["panic"] = [](PlayerbotAI* ai) { return new PanicTrigger(ai); };
            creators["outnumbered"] = [](PlayerbotAI* ai) { return new OutNumberedTrigger(ai); };
            creators["party retreat"] = [](PlayerbotAI* ai) { return new PartyRetreatTrigger(ai); };
            creators["staged outland travel"] = [](PlayerbotAI* ai) { return new StagedOutlandTravelTrigger(ai); };
            creators["behind target"] = [](PlayerbotAI* ai) { return new IsBehindTargetTrigger(ai); };
            creators["not behind target"] = [](PlayerbotAI* ai) { return new IsNotBehindTargetTrigger(ai); };
            creators["not facing target"] = [](PlayerbotAI* ai) { return new IsNotFacingTargetTrigger(ai); };
            creators["far from master"] = [](PlayerbotAI* ai) { return new FarFromMasterTrigger(ai); };
            creators["not near master"] = [](PlayerbotAI* ai) { return new NotNearMasterTrigger(ai); };
            creators["out of react range"] = [](PlayerbotAI* ai) { return new OutOfReactRangeTrigger(ai); };
            creators["out of free move range"] = [](PlayerbotAI* ai) { return new OutOfFreeMoveRangeTrigger(ai); };
            creators["update follow"] = [](PlayerbotAI* ai) { return new UpdateFollowTrigger(ai); };
            creators["stop follow"] = [](PlayerbotAI* ai) { return new StopFollowTrigger(ai); };

            // Register freefollow triggers
            creators["wander far"] = [](PlayerbotAI* ai) { return new WanderFarTrigger(ai); };
            creators["wander medium"] = [](PlayerbotAI* ai) { return new WanderMediumTrigger(ai); };
            creators["wander near"] = [](PlayerbotAI* ai) { return new WanderNearTrigger(ai); };

            creators["far from loot target"] = [](PlayerbotAI* ai) { return new FarFromCurrentLootTrigger(ai); };
            creators["can loot"] = [](PlayerbotAI* ai) { return new CanLootTrigger(ai); };
            creators["swimming"] = [](PlayerbotAI* ai) { return new IsSwimmingTrigger(ai); };
            creators["target changed"] = [](PlayerbotAI* ai) { return new TargetChangedTrigger(ai); };

            creators["critical aoe heal"] = [](PlayerbotAI* ai) { return new AoeHealTrigger(ai, "critical aoe heal", "critical", 2); };
            creators["low aoe heal"] = [](PlayerbotAI* ai) { return new AoeHealTrigger(ai, "low aoe heal", "low", 2); };
            creators["medium aoe heal"] = [](PlayerbotAI* ai) { return new AoeHealTrigger(ai, "medium aoe heal", "medium", 2); };
            creators["invalid target"] = [](PlayerbotAI* ai) { return new InvalidTargetTrigger(ai); };
            creators["lfg proposal active"] = [](PlayerbotAI* ai) { return new LfgProposalActiveTrigger(ai); };

            creators["unknown dungeon"] = [](PlayerbotAI* ai) { return new UnknownDungeonTrigger(ai); };

            creators["random bot update"] = [](PlayerbotAI* ai) { return new RandomBotUpdateTrigger(ai); };
            creators["no non bot players around"] = [](PlayerbotAI* ai) { return new NoNonBotPlayersAroundTrigger(ai); };
            creators["new player nearby"] = [](PlayerbotAI* ai) { return new NewPlayerNearbyTrigger(ai); };
            creators["no rpg target"] = [](PlayerbotAI* ai) { return new NoRpgTargetTrigger(ai); };
            creators["has rpg target"] = [](PlayerbotAI* ai) { return new HasRpgTargetTrigger(ai); };
            creators["far from rpg target"] = [](PlayerbotAI* ai) { return new FarFromRpgTargetTrigger(ai); };
            creators["near rpg target"] = [](PlayerbotAI* ai) { return new NearRpgTargetTrigger(ai); };
            creators["no rti target"] = [](PlayerbotAI* ai) { return new NoRtiTrigger(ai); };

            creators["give food"] = [](PlayerbotAI* ai) { return new GiveFoodTrigger(ai); };
            creators["give water"] = [](PlayerbotAI* ai) { return new GiveWaterTrigger(ai); };

            creators["bg waiting"] = [](PlayerbotAI* ai) { return new BgWaitingTrigger(ai); };
            creators["bg active"] = [](PlayerbotAI* ai) { return new BgActiveTrigger(ai); };
            creators["bg ended"] = [](PlayerbotAI* ai) { return new BgEndedTrigger(ai); };
            creators["bg invite active"] = [](PlayerbotAI* ai) { return new BgInviteActiveTrigger(ai); };
            creators["player has no flag"] = [](PlayerbotAI* ai) { return new PlayerHasNoFlag(ai); };
            creators["player has flag"] = [](PlayerbotAI* ai) { return new PlayerHasFlag(ai); };
            creators["team has flag"] = [](PlayerbotAI* ai) { return new TeamHasFlag(ai); };
            creators["enemy team has flag"] = [](PlayerbotAI* ai) { return new EnemyTeamHasFlag(ai); };
            creators["enemy flagcarrier near"] = [](PlayerbotAI* ai) { return new EnemyFlagCarrierNear(ai); };
            creators["in battleground"] = [](PlayerbotAI* ai) { return new PlayerIsInBattleground(ai); };
            creators["in battleground without flag"] = [](PlayerbotAI* ai) { return new PlayerIsInBattlegroundWithoutFlag(ai); };
            creators["wants in bg"] = [](PlayerbotAI* ai) { return new PlayerWantsInBattlegroundTrigger(ai); };
            creators["use trinket"] = [](PlayerbotAI* ai) { return new UseTrinketTrigger(ai); };
            creators["has blessing of salvation"] = [](PlayerbotAI* ai) { return new HasBlessingOfSalvationTrigger(ai); };
            creators["has greater blessing of salvation"] = [](PlayerbotAI* ai) { return new HasGreaterBlessingOfSalvationTrigger(ai); };
            creators["target of attacker"] = [](PlayerbotAI* ai) { return new TargetOfAttacker(ai); };
            creators["target of attacker close"] = [](PlayerbotAI* ai) { return new TargetOfAttackerClose(ai); };
            creators["target of fear cast"] = [](PlayerbotAI* ai) { return new TargetOfFearCastTrigger(ai); };
            creators["heal target full health"] = [](PlayerbotAI* ai) { return new HealTargetFullHealthTrigger(ai); };
            creators["dispel enrage"] = [](PlayerbotAI* ai) { return new DispelEnrageOnTargetTrigger(ai); };
            creators["has poison debuff"] = [](PlayerbotAI* ai) { return new HasPoisonDebuffTrigger(ai); };
            creators["at war"] = [](PlayerbotAI* ai) { return new AtWarTrigger(ai); };

            creators["mounted"] = [](PlayerbotAI* ai) { return new IsMountedTrigger(ai); };
            creators["rooted"] = [](PlayerbotAI* ai) { return new RootedTrigger(ai); };
            creators["party member rooted"] = [](PlayerbotAI* ai) { return new PartyMemberRootedTrigger(ai); };
            creators["feared"] = [](PlayerbotAI* ai) { return new FearedTrigger(ai); };
            creators["charmed"] = [](PlayerbotAI* ai) { return new CharmedTrigger(ai); };
            creators["stunned"] = [](PlayerbotAI* ai) { return new StunnedTrigger(ai); };

            // move to/enter dark portal if near
            creators["near dark portal"] = [](PlayerbotAI* ai) { return new NearDarkPortalTrigger(ai); };
            creators["at dark portal azeroth"] = [](PlayerbotAI* ai) { return new AtDarkPortalAzerothTrigger(ai); };
            creators["at dark portal outland"] = [](PlayerbotAI* ai) { return new AtDarkPortalOutlandTrigger(ai); };

            creators["vehicle near"] = [](PlayerbotAI* ai) { return new VehicleNearTrigger(ai); };
            creators["in vehicle"] = [](PlayerbotAI* ai) { return new InVehicleTrigger(ai); };

            creators["need world buff"] = [](PlayerbotAI* ai) { return new NeedWorldBuffTrigger(ai); };

            // World Buff Travel triggers
            creators["world buff travel zone reached"] = [](PlayerbotAI* ai) { return new WorldBuffTravelZoneReachedTrigger(ai); };
            creators["world buff travel need move"] = [](PlayerbotAI* ai) { return new WorldBuffTravelNeedMoveTrigger(ai); };
            creators["world buff travel portal step"] = [](PlayerbotAI* ai) { return new WorldBuffTravelPortalStepTrigger(ai); };
            creators["world buff travel use portal"] = [](PlayerbotAI* ai) { return new WorldBuffTravelUsePortalTrigger(ai); };
            creators["world buff travel done"] = [](PlayerbotAI* ai) { return new WorldBuffTravelDoneTrigger(ai); };
            creators["world buff travel dm buffed"] = [](PlayerbotAI* ai) { return new WorldBuffTravelDMBuffedTrigger(ai); };
            creators["world buff travel dm exited"] = [](PlayerbotAI* ai) { return new WorldBuffTravelDMExitedTrigger(ai); };
            creators["world buff travel dm portal cast"] = [](PlayerbotAI* ai) { return new WorldBuffTravelDMPortalCastTrigger(ai); };
            creators["world buff travel dm portal use"] = [](PlayerbotAI* ai) { return new WorldBuffTravelDMPortalUseTrigger(ai); };

            creators["falling"] = [](PlayerbotAI* ai) { return new IsFallingTrigger(ai); };
            creators["falling far"] = [](PlayerbotAI* ai) { return new IsFallingFarTrigger(ai); };
            creators["move stuck"] = [](PlayerbotAI* ai) { return new MoveStuckTrigger(ai); };
            creators["move long stuck"] = [](PlayerbotAI* ai) { return new MoveLongStuckTrigger(ai); };
            creators["combat stuck"] = [](PlayerbotAI* ai) { return new CombatStuckTrigger(ai); };
            creators["combat long stuck"] = [](PlayerbotAI* ai) { return new CombatLongStuckTrigger(ai); };
            creators["leader is afk"] = [](PlayerbotAI* ai) { return new LeaderIsAfkTrigger(ai); };

            creators["petition signed"] = [](PlayerbotAI* ai) { return new PetitionTurnInTrigger(ai); };
            creators["buy tabard"] = [](PlayerbotAI* ai) { return new BuyTabardTrigger(ai); };
            creators["leave large guild"] = [](PlayerbotAI* ai) { return new LeaveLargeGuildTrigger(ai); };
            creators["in pvp"] = [](PlayerbotAI* ai) { return new InPvpTrigger(ai); };
            creators["in pve"] = [](PlayerbotAI* ai) { return new InPveTrigger(ai); };
            creators["in raid fight"] = [](PlayerbotAI* ai) { return new InRaidFightTrigger(ai); };
            creators["spec changed"] = [](PlayerbotAI* ai) { return new SpecChangedTrigger(ai); };

            creators["val"] = [](PlayerbotAI* ai) { return new ValueTrigger(ai); };

            creators["rpg"] = [](PlayerbotAI* ai) { return new RpgTrigger(ai); };
            creators["rpg wander"] = [](PlayerbotAI* ai) { return new RpgWanderTrigger(ai); };
            creators["rpg taxi"] = [](PlayerbotAI* ai) { return new RpgTaxiTrigger(ai); };
            creators["rpg discover"] = [](PlayerbotAI* ai) { return new RpgDiscoverTrigger(ai); };
            creators["rpg start quest"] = [](PlayerbotAI* ai) { return new RpgStartQuestTrigger(ai); };
            creators["rpg end quest"] = [](PlayerbotAI* ai) { return new RpgEndQuestTrigger(ai); };
            creators["rpg repeat quest"] = [](PlayerbotAI* ai) { return new RpgRepeatQuestTrigger(ai); };
            creators["rpg buy"] = [](PlayerbotAI* ai) { return new RpgBuyTrigger(ai); };
            creators["rpg sell"] = [](PlayerbotAI* ai) { return new RpgSellTrigger(ai); };
            creators["rpg ah sell"] = [](PlayerbotAI* ai) { return new RpgAHSellTrigger(ai); };
            creators["rpg ah buy"] = [](PlayerbotAI* ai) { return new RpgAHBuyTrigger(ai); };
            creators["rpg get mail"] = [](PlayerbotAI* ai) { return new RpgGetMailTrigger(ai); };
            creators["rpg repair"] = [](PlayerbotAI* ai) { return new RpgRepairTrigger(ai); };
            creators["rpg train"] = [](PlayerbotAI* ai) { return new RpgTrainTrigger(ai); };
            creators["rpg heal"] = [](PlayerbotAI* ai) { return new RpgHealTrigger(ai); };
            creators["rpg home bind"] = [](PlayerbotAI* ai) { return new RpgHomeBindTrigger(ai); };
            creators["rpg queue bg"] = [](PlayerbotAI* ai) { return new RpgQueueBGTrigger(ai); };
            creators["rpg buy petition"] = [](PlayerbotAI* ai) { return new RpgBuyPetitionTrigger(ai); };
            creators["rpg use"] = [](PlayerbotAI* ai) { return new RpgUseTrigger(ai); };
            creators["rpg quest use"] = [](PlayerbotAI* ai) { return new RpgQuestUseTrigger(ai); };
            creators["rpg ai chat"] = [](PlayerbotAI* ai) { return new RpgAIChatTrigger(ai); };
            creators["rpg spell"] = [](PlayerbotAI* ai) { return new RpgSpellTrigger(ai); };
            creators["rpg spell click"] = [](PlayerbotAI* ai) { return new RpgSpellClickTrigger(ai); };
            creators["rpg craft"] = [](PlayerbotAI* ai) { return new RpgCraftTrigger(ai); };
            creators["rpg trade useful"] = [](PlayerbotAI* ai) { return new RpgTradeUsefulTrigger(ai); };
            creators["rpg enchant"] = [](PlayerbotAI* ai) { return new RpgEnchantTrigger(ai); };
            creators["rpg duel"] = [](PlayerbotAI* ai) { return new RpgDuelTrigger(ai); };
            creators["rpg item"] = [](PlayerbotAI* ai) { return new RpgItemTrigger(ai); };
            creators["rpg gossip talk"] = [](PlayerbotAI* ai) { return new RpgGossipTalkTrigger(ai); };
            creators["rpg bank deposit"] = [](PlayerbotAI* ai) { return new RpgBankDepositTrigger(ai); };
            creators["rpg bank withdraw"] = [](PlayerbotAI* ai) { return new RpgBankWithdrawTrigger(ai); };
#ifndef MANGOSBOT_ZERO
            creators["rpg guild bank deposit"] = [](PlayerbotAI* ai) { return new RpgGuildBankDepositTrigger(ai); };
            creators["rpg guild bank withdraw"] = [](PlayerbotAI* ai) { return new RpgGuildBankWithdrawTrigger(ai); };
#endif

            creators["random jump"] = [](PlayerbotAI* ai) { return new RandomJumpTrigger(ai); };
            creators["rtsc jump active"] = [](PlayerbotAI* ai) { return new RtscJumpTrigger(ai); };
            creators["rtsc active move"] = [](PlayerbotAI* ai) { return new RtscActiveMoveTrigger(ai); };

            creators["apply glyphs"] = [](PlayerbotAI* ai) { return new ApplyGlyphTrigger(ai); };

            // racials
            creators["berserking"] = [](PlayerbotAI* ai) { return new BerserkingTrigger(ai); };
            creators["blood fury"] = [](PlayerbotAI* ai) { return new BloodFuryTrigger(ai); };
            creators["cannibalize"] = [](PlayerbotAI* ai) { return new CannibalizeTrigger(ai); };
            creators["will of the forsaken"] = [](PlayerbotAI* ai) { return new WOtFTrigger(ai); };
            creators["stoneform"] = [](PlayerbotAI* ai) { return new StoneformTrigger(ai); };
            creators["shadowmeld"] = [](PlayerbotAI* ai) { return new ShadowmeldTrigger(ai); };
            creators["mana tap"] = [](PlayerbotAI* ai) { return new ManaTapTrigger(ai); };
            creators["arcane torrent"] = [](PlayerbotAI* ai) { return new ArcanetorrentTrigger(ai); };
            creators["war stomp"] = [](PlayerbotAI* ai) { return new WarStompTrigger(ai); };
            creators["perception"] = [](PlayerbotAI* ai) { return new PerceptionTrigger(ai); };

            // Dungeon Triggers
            creators["enter onyxia's lair"] = [](PlayerbotAI* ai) { return new OnyxiasLairEnterDungeonTrigger(ai); };
            creators["leave onyxia's lair"] = [](PlayerbotAI* ai) { return new OnyxiasLairLeaveDungeonTrigger(ai); };
            creators["enter molten core"] = [](PlayerbotAI* ai) { return new MoltenCoreEnterDungeonTrigger(ai); };
            creators["leave molten core"] = [](PlayerbotAI* ai) { return new MoltenCoreLeaveDungeonTrigger(ai); };
            creators["start aran fight"] = [](PlayerbotAI* ai) { return new AranStartFightTrigger(ai); };
            creators["start attumen fight"] = [](PlayerbotAI* ai) { return new AttumenStartFightTrigger(ai); };
            creators["end attumen fight"] = [](PlayerbotAI* ai) { return new AttumenEndFightTrigger(ai); };
            creators["attumen coordinate"] = [](PlayerbotAI* ai) { return new AttumenCoordinateTrigger(ai); };
            creators["attumen position"] = [](PlayerbotAI* ai) { return new AttumenPositionTrigger(ai); };
            creators["attumen decurse"] = [](PlayerbotAI* ai) { return new AttumenDecurseTrigger(ai); };
            creators["attumen disarm"] = [](PlayerbotAI* ai) { return new AttumenDisarmTrigger(ai); };
            creators["start maiden fight"] = [](PlayerbotAI* ai) { return new MaidenStartFightTrigger(ai); };
            creators["end maiden fight"] = [](PlayerbotAI* ai) { return new MaidenEndFightTrigger(ai); };
            creators["maiden coordinate"] = [](PlayerbotAI* ai) { return new MaidenCoordinateTrigger(ai); };
            creators["maiden position"] = [](PlayerbotAI* ai) { return new MaidenPositionTrigger(ai); };
            creators["maiden dispel"] = [](PlayerbotAI* ai) { return new MaidenDispelTrigger(ai); };
            creators["start nightbane fight"] = [](PlayerbotAI* ai) { return new NightbaneStartFightTrigger(ai); };
            creators["end nightbane fight"] = [](PlayerbotAI* ai) { return new NightbaneEndFightTrigger(ai); };
            creators["nightbane coordinate"] = [](PlayerbotAI* ai) { return new NightbaneCoordinateTrigger(ai); };
            creators["nightbane escape"] = [](PlayerbotAI* ai) { return new NightbaneEscapeTrigger(ai); };
            creators["nightbane position"] = [](PlayerbotAI* ai) { return new NightbanePositionTrigger(ai); };
            creators["nightbane dispel"] = [](PlayerbotAI* ai) { return new NightbaneDispelTrigger(ai); };
            creators["nightbane fear counter"] = [](PlayerbotAI* ai) { return new NightbaneFearCounterTrigger(ai); };
            creators["nightbane intro tank form"] = [](PlayerbotAI* ai) { return new NightbaneIntroTankFormTrigger(ai); };
            creators["start doomwalker fight"] = [](PlayerbotAI* ai) { return new DoomwalkerStartFightTrigger(ai); };
            creators["end doomwalker fight"] = [](PlayerbotAI* ai) { return new DoomwalkerEndFightTrigger(ai); };
            creators["start kazzak fight"] = [](PlayerbotAI* ai) { return new KazzakStartFightTrigger(ai); };
            creators["end kazzak fight"] = [](PlayerbotAI* ai) { return new KazzakEndFightTrigger(ai); };
            creators["world boss coordinate"] = [](PlayerbotAI* ai) { return new WorldBossCoordinateTrigger(ai); };
            creators["world boss position"] = [](PlayerbotAI* ai) { return new WorldBossPositionTrigger(ai); };
            creators["world boss escape"] = [](PlayerbotAI* ai) { return new WorldBossEscapeTrigger(ai); };
            creators["kazzak dispel"] = [](PlayerbotAI* ai) { return new KazzakDispelTrigger(ai); };
            creators["raid misdirection"] = [](PlayerbotAI* ai) { return new RaidMisdirectionTrigger(ai); };
            creators["world boss tank heal"] = [](PlayerbotAI* ai) { return new WorldBossTankHealTrigger(ai); };
            creators["world boss quake heal"] = [](PlayerbotAI* ai) { return new WorldBossQuakeHealTrigger(ai); };
            creators["world boss nature resist"] = [](PlayerbotAI* ai) { return new WorldBossNatureResistTrigger(ai); };
            creators["world boss quake defensive"] = [](PlayerbotAI* ai) { return new WorldBossQuakeDefensiveTrigger(ai); };
            creators["world boss tank pickup"] = [](PlayerbotAI* ai) { return new WorldBossTankPickupTrigger(ai); };
            creators["hydross pull"] = [](PlayerbotAI* ai) { return new HydrossPullTrigger(ai); };
            creators["start hydross fight"] = [](PlayerbotAI* ai) { return new HydrossStartFightTrigger(ai); };
            creators["end hydross fight"] = [](PlayerbotAI* ai) { return new HydrossEndFightTrigger(ai); };
            creators["hydross coordinate"] = [](PlayerbotAI* ai) { return new HydrossCoordinateTrigger(ai); };
            creators["hydross tank"] = [](PlayerbotAI* ai) { return new HydrossTankTrigger(ai); };
            creators["hydross pickup"] = [](PlayerbotAI* ai) { return new HydrossPickupTrigger(ai); };
            creators["hydross position"] = [](PlayerbotAI* ai) { return new HydrossPositionTrigger(ai); };
            creators["start lurker fight"] = [](PlayerbotAI* ai) { return new LurkerStartFightTrigger(ai); };
            creators["end lurker fight"] = [](PlayerbotAI* ai) { return new LurkerEndFightTrigger(ai); };
            creators["lurker coordinate"] = [](PlayerbotAI* ai) { return new LurkerCoordinateTrigger(ai); };
            creators["lurker water"] = [](PlayerbotAI* ai) { return new LurkerWaterTrigger(ai); };
            creators["lurker tank"] = [](PlayerbotAI* ai) { return new LurkerTankTrigger(ai); };
            creators["lurker position"] = [](PlayerbotAI* ai) { return new LurkerPositionTrigger(ai); };
            creators["lurker ring"] = [](PlayerbotAI* ai) { return new LurkerRingTrigger(ai); };
            creators["lurker add"] = [](PlayerbotAI* ai) { return new LurkerAddTrigger(ai); };
            creators["lurker fishing"] = [](PlayerbotAI* ai) { return new LurkerFishTrigger(ai); };
            creators["start morogrim fight"] = [](PlayerbotAI* ai) { return new MorogrimFightTrigger(ai, true); };
            creators["end morogrim fight"] = [](PlayerbotAI* ai) { return new MorogrimFightTrigger(ai, false); };
            creators["morogrim escape"] = [](PlayerbotAI* ai) { return new MorogrimEscapeTrigger(ai); };
            creators["morogrim tank pack"] = [](PlayerbotAI* ai) { return new MorogrimPackTrigger(ai, true); };
            creators["morogrim damage pack"] = [](PlayerbotAI* ai) { return new MorogrimPackTrigger(ai, false); };
            creators["morogrim burn"] = [](PlayerbotAI* ai) { return new MorogrimBurnTrigger(ai); };
            creators["morogrim pack drop"] = [](PlayerbotAI* ai) { return new MorogrimPackDropTrigger(ai); };
            creators["start karathress fight"] = [](PlayerbotAI* ai) { return new KarathressTrigger(ai, KarathressTrigger::Start, "start karathress fight"); };
            creators["end karathress fight"] = [](PlayerbotAI* ai) { return new KarathressTrigger(ai, KarathressTrigger::End, "end karathress fight"); };
            creators["karathress coordinate"] = [](PlayerbotAI* ai) { return new KarathressTrigger(ai, KarathressTrigger::Coordinate, "karathress coordinate"); };
            creators["karathress escape"] = [](PlayerbotAI* ai) { return new KarathressTrigger(ai, KarathressTrigger::Escape, "karathress escape"); };
            creators["karathress interrupt"] = [](PlayerbotAI* ai) { return new KarathressTrigger(ai, KarathressTrigger::Interrupt, "karathress interrupt"); };
            creators["start vashj fight"] = [](PlayerbotAI* ai) { return new VashjTrigger(ai, VashjTrigger::Start, "start vashj fight"); };
            creators["end vashj fight"] = [](PlayerbotAI* ai) { return new VashjTrigger(ai, VashjTrigger::End, "end vashj fight"); };
            creators["vashj coordinate"] = [](PlayerbotAI* ai) { return new VashjTrigger(ai, VashjTrigger::Coordinate, "vashj coordinate"); };
            creators["vashj core"] = [](PlayerbotAI* ai) { return new VashjTrigger(ai, VashjTrigger::Core, "vashj core"); };
            creators["vashj escape"] = [](PlayerbotAI* ai) { return new VashjTrigger(ai, VashjTrigger::Escape, "vashj escape"); };
            creators["vashj strider slow"] = [](PlayerbotAI* ai) { return new VashjTrigger(ai, VashjTrigger::Slow, "vashj strider slow"); };
            creators["vashj burn"] = [](PlayerbotAI* ai) { return new VashjTrigger(ai, VashjTrigger::Burn, "vashj burn"); };
            creators["start leotheras fight"] = [](PlayerbotAI* ai) { return new LeotherasTrigger(ai, LeotherasTrigger::Start, "start leotheras fight"); };
            creators["end leotheras fight"] = [](PlayerbotAI* ai) { return new LeotherasTrigger(ai, LeotherasTrigger::End, "end leotheras fight"); };
            creators["leotheras coordinate"] = [](PlayerbotAI* ai) { return new LeotherasTrigger(ai, LeotherasTrigger::Coordinate, "leotheras coordinate"); };
            creators["leotheras escape"] = [](PlayerbotAI* ai) { return new LeotherasTrigger(ai, LeotherasTrigger::Escape, "leotheras escape"); };
            // Tempest Keep: The Eye (2026-11-15).
            creators["start alar fight"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Alar, TempestKeepTrigger::Start, "start alar fight"); };
            creators["end alar fight"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Alar, TempestKeepTrigger::End, "end alar fight"); };
            creators["alar coordinate"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Alar, TempestKeepTrigger::Coordinate, "alar coordinate"); };
            creators["alar escape"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Alar, TempestKeepTrigger::Escape, "alar escape"); };
            creators["start void reaver fight"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::VoidReaver, TempestKeepTrigger::Start, "start void reaver fight"); };
            creators["end void reaver fight"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::VoidReaver, TempestKeepTrigger::End, "end void reaver fight"); };
            creators["void reaver coordinate"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::VoidReaver, TempestKeepTrigger::Coordinate, "void reaver coordinate"); };
            creators["void reaver escape"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::VoidReaver, TempestKeepTrigger::Escape, "void reaver escape"); };
            creators["start solarian fight"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Solarian, TempestKeepTrigger::Start, "start solarian fight"); };
            creators["end solarian fight"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Solarian, TempestKeepTrigger::End, "end solarian fight"); };
            creators["solarian coordinate"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Solarian, TempestKeepTrigger::Coordinate, "solarian coordinate"); };
            creators["solarian escape"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Solarian, TempestKeepTrigger::Escape, "solarian escape"); };
            creators["solarian interrupt"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Solarian, TempestKeepTrigger::Interrupt, "solarian interrupt"); };
            creators["solarian heal triage"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Solarian, TempestKeepTrigger::HealTriage, "solarian heal triage"); };
            creators["solarian missile rescue"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Solarian, TempestKeepTrigger::MissileRescue, "solarian missile rescue"); };
            creators["start kaelthas fight"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::Start, "start kaelthas fight"); };
            creators["end kaelthas fight"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::End, "end kaelthas fight"); };
            creators["kaelthas coordinate"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::Coordinate, "kaelthas coordinate"); };
            creators["kaelthas escape"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::Escape, "kaelthas escape"); };
            creators["kaelthas interrupt"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::Interrupt, "kaelthas interrupt"); };
            // 2026-12-01: Capernian warlock tank, legendary weapons loot / wear / restore.
            creators["kaelthas capernian tank"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::CapernianTank, "kaelthas capernian tank"); };
            creators["kaelthas weapons"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::Weapons, "kaelthas weapons"); };
            creators["kaelthas restore weapons"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::RestoreWeapons, "kaelthas restore weapons"); };
            creators["kaelthas weapon use"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::WeaponUse, "kaelthas weapon use"); };
            creators["kaelthas weapon combat"] = [](PlayerbotAI* ai) { return new TempestKeepTrigger(ai, TempestKeep::Boss::Kaelthas, TempestKeepTrigger::WeaponCombat, "kaelthas weapon combat"); };
            creators["end aran fight"] = [](PlayerbotAI* ai) { return new AranEndFightTrigger(ai); };
            creators["aran mechanic"] = [](PlayerbotAI* ai) { return new AranMechanicTrigger(ai); };
            creators["start ilhoof fight"] = [](PlayerbotAI* ai) { return new IllhoofStartFightTrigger(ai); };
            creators["end ilhoof fight"] = [](PlayerbotAI* ai) { return new IllhoofEndFightTrigger(ai); };
            creators["ilhoof coordinate"] = [](PlayerbotAI* ai) { return new IllhoofCoordinateTrigger(ai); };
            // Curator factories (documented 2026-10-10, missing from the tree until 2026-10-14).
            creators["start curator fight"] = [](PlayerbotAI* ai) { return new CuratorStartFightTrigger(ai); };
            creators["end curator fight"] = [](PlayerbotAI* ai) { return new CuratorEndFightTrigger(ai); };
            creators["curator coordinate"] = [](PlayerbotAI* ai) { return new CuratorCoordinateTrigger(ai); };
            creators["curator spread"] = [](PlayerbotAI* ai) { return new CuratorSpreadTrigger(ai); };
            creators["curator tank threat"] = [](PlayerbotAI* ai) { return new CuratorTankThreatTrigger(ai); };
            creators["curator burst"] = [](PlayerbotAI* ai) { return new CuratorBurstTrigger(ai); };
            creators["curator non arcane damage"] = [](PlayerbotAI* ai) { return new CuratorMageDamageTrigger(ai); };
            creators["curator bolt support"] = [](PlayerbotAI* ai) { return new CuratorBoltSupportTrigger(ai); };
            creators["enter karazhan"] = [](PlayerbotAI* ai) { return new KarazhanEnterDungeonTrigger(ai); };
            creators["leave karazhan"] = [](PlayerbotAI* ai) { return new KarazhanLeaveDungeonTrigger(ai); };
            creators["mana warp low health"] = [](PlayerbotAI* ai) { return new ManaWarpLowHealthTrigger(ai); };
        creators["spellfilcher position"] = [](PlayerbotAI* ai) { return new SpellfilcherPositionTrigger(ai); };
        creators["opera spotlight position"] = [](PlayerbotAI* ai) { return new OperaSpotlightPositionTrigger(ai); };
        creators["watchman overload"] = [](PlayerbotAI* ai) { return new WatchmanMoveTrigger(ai, "watchman overload", ArcaneWatchmanPolicy::Move::Escape, 0); };
        creators["watchman spread"] = [](PlayerbotAI* ai) { return new WatchmanMoveTrigger(ai, "watchman spread", ArcaneWatchmanPolicy::Move::Spread, 1); };
        creators["watchman separate"] = [](PlayerbotAI* ai) { return new WatchmanMoveTrigger(ai, "watchman separate", ArcaneWatchmanPolicy::Move::Separate, 1); };
        creators["watchman tank"] = [](PlayerbotAI* ai) { return new WatchmanTankTrigger(ai); };
        creators["fleshbeast tank"] = [](PlayerbotAI* ai) { return new FleshbeastTankTrigger(ai); };
        creators["fleshbeast escape"] = [](PlayerbotAI* ai) { return new FleshbeastMoveTrigger(ai, "fleshbeast escape", true, 0); };
        creators["fleshbeast position"] = [](PlayerbotAI* ai) { return new FleshbeastMoveTrigger(ai, "fleshbeast position", false, 1); };
        creators["fleshbeast heal"] = [](PlayerbotAI* ai) { return new FleshbeastHealTrigger(ai); };
        creators["fleshbeast defensive"] = [](PlayerbotAI* ai) { return new FleshbeastDefensiveTrigger(ai); };
            creators["enter naxxramas"] = [](PlayerbotAI* ai) { return new NaxxramasEnterDungeonTrigger(ai); };
            creators["leave naxxramas"] = [](PlayerbotAI* ai) { return new NaxxramasLeaveDungeonTrigger(ai); };
            creators["enter blackwing lair"] = [](PlayerbotAI* ai) { return new BlackwingLairEnterDungeonTrigger(ai); };
            creators["leave blackwing lair"] = [](PlayerbotAI* ai) { return new BlackwingLairLeaveDungeonTrigger(ai); };
            creators["enter mechanar"] = [](PlayerbotAI* ai) { return new MechanarEnterDungeonTrigger(ai); };
            creators["leave mechanar"] = [](PlayerbotAI* ai) { return new MechanarLeaveDungeonTrigger(ai); };
            creators["start zereketh fight"] = [](PlayerbotAI* ai) { return new ZerekethStartFightTrigger(ai); };
            creators["end zereketh fight"] = [](PlayerbotAI* ai) { return new ZerekethEndFightTrigger(ai); };
            creators["zereketh void zone"] = [](PlayerbotAI* ai) { return new ZerekethVoidZoneTrigger(ai); };
            creators["zereketh ranged spread"] = [](PlayerbotAI* ai) { return new ZerekethRangedSpreadTrigger(ai); };
            creators["start soccothrates fight"] = [](PlayerbotAI* ai) { return new SoccothratesStartFightTrigger(ai); };
            creators["end soccothrates fight"] = [](PlayerbotAI* ai) { return new SoccothratesEndFightTrigger(ai); };
            creators["soccothrates felfire"] = [](PlayerbotAI* ai) { return new SoccothratesFelfireTrigger(ai); };
            creators["soccothrates ranged spread"] = [](PlayerbotAI* ai) { return new SoccothratesRangedSpreadTrigger(ai); };
            creators["start gargantuan abyssal fight"] = [](PlayerbotAI* ai) { return new GargantuanAbyssalStartFightTrigger(ai); };
            creators["end gargantuan abyssal fight"] = [](PlayerbotAI* ai) { return new GargantuanAbyssalEndFightTrigger(ai); };
            creators["gargantuan abyssal meteor"] = [](PlayerbotAI* ai) { return new GargantuanAbyssalMeteorTrigger(ai); };
            creators["arcatraz sentinel retreat"] = [](PlayerbotAI* ai) { return new ArcatrazSentinelRetreatTrigger(ai); };
            creators["start mechano-lord capacitus fight"] = [](PlayerbotAI* ai) { return new MechanoLordCapacitusStartFightTrigger(ai); };
            creators["end mechano-lord capacitus fight"] = [](PlayerbotAI* ai) { return new MechanoLordCapacitusEndFightTrigger(ai); };
            creators["capacitus nether charge too close"] = [](PlayerbotAI* ai) { return new CapacitusNetherChargeTooCloseTrigger(ai); };
            creators["capacitus opposite polarity too close"] = [](PlayerbotAI* ai) { return new CapacitusOppositePolarityTooCloseTrigger(ai); };
            creators["capacitus reflective magic shield"] = [](PlayerbotAI* ai) { return new CapacitusReflectiveMagicShieldTrigger(ai); };
            creators["enter gruul's lair"] = [](PlayerbotAI* ai) { return new GruulsLairEnterDungeonTrigger(ai); };
            creators["leave gruul's lair"] = [](PlayerbotAI* ai) { return new GruulsLairLeaveDungeonTrigger(ai); };
            creators["enter steamvault"] = [](PlayerbotAI* ai) { return new SteamvaultEnterDungeonTrigger(ai); };
            creators["leave steamvault"] = [](PlayerbotAI* ai) { return new SteamvaultLeaveDungeonTrigger(ai); };
            creators["start thorngrin fight"] = [](PlayerbotAI* ai) { return new ThorngrinStartFightTrigger(ai); };
            creators["end thorngrin fight"] = [](PlayerbotAI* ai) { return new ThorngrinEndFightTrigger(ai); };
            creators["thorngrin hellfire"] = [](PlayerbotAI* ai) { return new ThorngrinHellfireTrigger(ai); };
            creators["start warp splinter fight"] = [](PlayerbotAI* ai) { return new WarpSplinterStartFightTrigger(ai); };
            creators["end warp splinter fight"] = [](PlayerbotAI* ai) { return new WarpSplinterEndFightTrigger(ai); };
            creators["warp splinter maintain distance"] = [](PlayerbotAI* ai) { return new WarpSplinterMaintainDistanceTrigger(ai); };
            creators["warp splinter treant priority"] = [](PlayerbotAI* ai) { return new WarpSplinterTreantPriorityTrigger(ai); };
            creators["warp splinter tank boss"] = [](PlayerbotAI* ai) { return new WarpSplinterTankBossTrigger(ai); };
            creators["start blackheart fight"] = [](PlayerbotAI* ai) { return new BlackheartStartFightTrigger(ai); };
            creators["end blackheart fight"] = [](PlayerbotAI* ai) { return new BlackheartEndFightTrigger(ai); };
            creators["blackheart incite chaos incoming"] = [](PlayerbotAI* ai) { return new BlackheartInciteChaosIncomingTrigger(ai); };
            creators["blackheart incite chaos over"] = [](PlayerbotAI* ai) { return new BlackheartInciteChaosOverTrigger(ai); };
            creators["start murmur fight"] = [](PlayerbotAI* ai) { return new MurmurStartFightTrigger(ai); };
            creators["end murmur fight"] = [](PlayerbotAI* ai) { return new MurmurEndFightTrigger(ai); };
            creators["murmur sonic boom"] = [](PlayerbotAI* ai) { return new MurmurSonicBoomTrigger(ai); };
            creators["murmur touch danger"] = [](PlayerbotAI* ai) { return new MurmurTouchDangerTrigger(ai); };
            creators["start ramparts fight"] = [](PlayerbotAI* ai) { return new RampartsStartFightTrigger(ai); };
            creators["end ramparts fight"] = [](PlayerbotAI* ai) { return new RampartsEndFightTrigger(ai); };
            creators["ramparts bane danger"] = [](PlayerbotAI* ai) { return new RampartsBaneDangerTrigger(ai); };
            creators["ramparts bane cluster"] = [](PlayerbotAI* ai) { return new RampartsBaneClusterTrigger(ai); };
            creators["start sethekk fight"] = [](PlayerbotAI* ai) { return new SethekkStartFightTrigger(ai); };
            creators["end sethekk fight"] = [](PlayerbotAI* ai) { return new SethekkEndFightTrigger(ai); };
            creators["charming totem priority"] = [](PlayerbotAI* ai) { return new SethekkCharmingTotemPriorityTrigger(ai); };
            creators["ikiss arcane explosion"] = [](PlayerbotAI* ai) { return new SethekkIkissExplosionTrigger(ai); };
            creators["ikiss watch point"] = [](PlayerbotAI* ai) { return new SethekkIkissWatchPointTrigger(ai); };
            creators["ikiss reengage"] = [](PlayerbotAI* ai) { return new SethekkIkissReengageTrigger(ai); };
            creators["ikiss renew party"] = [](PlayerbotAI* ai) { return new SethekkIkissRenewPartyTrigger(ai); };
            creators["ikiss shield party"] = [](PlayerbotAI* ai) { return new SethekkIkissShieldPartyTrigger(ai); };
            creators["ikiss aggro drop"] = [](PlayerbotAI* ai) { return new SethekkIkissAggroDropTrigger(ai); };
            creators["start auchenai crypts fight"] = [](PlayerbotAI* ai) { return new AuchenaiCryptsStartFightTrigger(ai); };
            creators["end auchenai crypts fight"] = [](PlayerbotAI* ai) { return new AuchenaiCryptsEndFightTrigger(ai); };
            creators["shirrak ranged spacing"] = [](PlayerbotAI* ai) { return new ShirrakRangedSpacingTrigger(ai); };
            creators["shirrak tank spacing"] = [](PlayerbotAI* ai) { return new ShirrakTankSpacingTrigger(ai); };
            creators["shirrak fiery blast"] = [](PlayerbotAI* ai) { return new ShirrakFieryBlastTrigger(ai); };
            creators["shirrak renew party"] = [](PlayerbotAI* ai) { return new ShirrakRenewPartyTrigger(ai); };
            creators["shirrak bite retreat"] = [](PlayerbotAI* ai) { return new ShirrakBiteRetreatTrigger(ai); };
            creators["shirrak self heal"] = [](PlayerbotAI* ai) { return new ShirrakSelfHealTrigger(ai); };
            creators["thespia lightning cloud"] = [](PlayerbotAI* ai) { return new ThespiaLightningCloudTrigger(ai); };
            creators["start mekgineer steamrigger fight"] = [](PlayerbotAI* ai) { return new MekgineerSteamriggerStartFightTrigger(ai); };
            creators["end mekgineer steamrigger fight"] = [](PlayerbotAI* ai) { return new MekgineerSteamriggerEndFightTrigger(ai); };
            creators["steamrigger mechanic priority"] = [](PlayerbotAI* ai) { return new SteamriggerMechanicPriorityTrigger(ai); };
            creators["steamrigger tank boss"] = [](PlayerbotAI* ai) { return new SteamriggerTankBossTrigger(ai); };
            creators["steamrigger focus target"] = [](PlayerbotAI* ai) { return new SteamriggerFocusTargetTrigger(ai); };
            creators["start warlord kalithresh fight"] = [](PlayerbotAI* ai) { return new WarlordKalithreshStartFightTrigger(ai); };
            creators["end warlord kalithresh fight"] = [](PlayerbotAI* ai) { return new WarlordKalithreshEndFightTrigger(ai); };
            creators["kalithresh active distiller"] = [](PlayerbotAI* ai) { return new KalithreshActiveDistillerTrigger(ai); };
            creators["kalithresh spell reflection"] = [](PlayerbotAI* ai) { return new KalithreshSpellReflectionTrigger(ai); };
            creators["kalithresh tank boss"] = [](PlayerbotAI* ai) { return new KalithreshTankBossTrigger(ai); };
            creators["start high king maulgar fight"] = [](PlayerbotAI* ai) { return new HighKingMaulgarStartFightTrigger(ai); };
            creators["maulgar active"] = [](PlayerbotAI* ai) { return new MaulgarActiveTrigger(ai); };
            creators["maulgar preparation"] = [](PlayerbotAI* ai) { return new MaulgarPreparationTrigger(ai); };
            creators["start gruul fight"] = [](PlayerbotAI* ai) { return new GruulStartFightTrigger(ai); };
            creators["end gruul fight"] = [](PlayerbotAI* ai) { return new GruulEndFightTrigger(ai); };
            creators["gruul active"] = [](PlayerbotAI* ai) { return new GruulActiveTrigger(ai); };
            creators["start magtheridon fight"] = [](PlayerbotAI* ai) { return new MagtheridonStartFightTrigger(ai); };
            creators["end magtheridon fight"] = [](PlayerbotAI* ai) { return new MagtheridonEndFightTrigger(ai); };
            creators["magtheridon active"] = [](PlayerbotAI* ai) { return new MagtheridonActiveTrigger(ai); };
            creators["hellfire warder interrupt"] = [](PlayerbotAI* ai) { return new HellfireWarderInterruptTrigger(ai); };
            // SSC Tidewalker murloc packs (2026-11-29).
            creators["tidewalker taunt"] = [](PlayerbotAI* ai) { return new TidewalkerTrashTrigger(ai, TidewalkerTrashTrigger::Taunt, "tidewalker taunt"); };
            creators["tidewalker interrupt"] = [](PlayerbotAI* ai) { return new TidewalkerTrashTrigger(ai, TidewalkerTrashTrigger::Interrupt, "tidewalker interrupt"); };
            creators["tidewalker purge"] = [](PlayerbotAI* ai) { return new TidewalkerTrashTrigger(ai, TidewalkerTrashTrigger::Purge, "tidewalker purge"); };
            creators["tidewalker tranq shot"] = [](PlayerbotAI* ai) { return new TidewalkerTrashTrigger(ai, TidewalkerTrashTrigger::TranqShot, "tidewalker tranq shot"); };
            creators["coilfang witch nova"] = [](PlayerbotAI* ai) { return new CoilfangWitchNovaTrigger(ai); };
            creators["hellfire warder focus"] = [](PlayerbotAI* ai) { return new HellfireWarderFocusTrigger(ai); };
            creators["hellfire warder stage"] = [](PlayerbotAI* ai) { return new HellfireWarderStageTrigger(ai); };
            creators["hellfire warder rain escape"] = [](PlayerbotAI* ai) { return new HellfireWarderRainTrigger(ai); };
            creators["underbog colossus aoe escape"] = [](PlayerbotAI* ai) { return new UnderbogColossusAoeTrigger(ai); };
            creators["tempest keep trash spacing"] = [](PlayerbotAI* ai) { return new TempestKeepTrashSpacingTrigger(ai); };
            creators["crucible outer ring"] = [](PlayerbotAI* ai) { return new CrucibleRingTrigger(ai); };
            creators["tempest keep mind control"] = [](PlayerbotAI* ai) { return new TempestKeepMindControlTrigger(ai); };
            creators["tempest keep power up stop"] = [](PlayerbotAI* ai) { return new TempestKeepPowerUpStopTrigger(ai); };
            creators["tempest keep tank wall"] = [](PlayerbotAI* ai) { return new TempestKeepTankWallTrigger(ai); };
            creators["tempest keep hatchling pickup"] = [](PlayerbotAI* ai) { return new TempestKeepHatchlingPickupTrigger(ai); };
            creators["raid trash cc"] = [](PlayerbotAI* ai) { return new RaidTrashCcTrigger(ai); };
            creators["raid trash cc restore"] = [](PlayerbotAI* ai) { return new RaidTrashCcRestoreTrigger(ai); };
            creators["raid trash cc cleanup"] = [](PlayerbotAI* ai) { return new RaidTrashCcCleanupTrigger(ai); };
            creators["end high king maulgar fight"] = [](PlayerbotAI* ai) { return new HighKingMaulgarEndFightTrigger(ai); };
            creators["high king maulgar main tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarMainTankTrigger(ai); };
            creators["high king maulgar blindeye tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarBlindeyeTankTrigger(ai); };
            creators["high king maulgar olm tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarOlmTankTrigger(ai); };
            creators["high king maulgar krosh mage tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarKroshMageTankTrigger(ai); };
            creators["high king maulgar kiggler moonkin tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarKigglerMoonkinTankTrigger(ai); };
            creators["high king maulgar dps priority"] = [](PlayerbotAI* ai) { return new HighKingMaulgarDpsPriorityTrigger(ai); };
            creators["high king maulgar whirlwind"] = [](PlayerbotAI* ai) { return new HighKingMaulgarWhirlwindTrigger(ai); };
            creators["high king maulgar krosh danger"] = [](PlayerbotAI* ai) { return new HighKingMaulgarKroshDangerTrigger(ai); };
            creators["high king maulgar fel stalker"] = [](PlayerbotAI* ai) { return new HighKingMaulgarFelStalkerTrigger(ai); };
            creators["start mogor fight"] = [](PlayerbotAI* ai) { return new MogorStartFightTrigger(ai); };
            creators["end mogor fight"] = [](PlayerbotAI* ai) { return new MogorEndFightTrigger(ai); };
            creators["mogor chain lightning"] = [](PlayerbotAI* ai) { return new MogorChainLightningTrigger(ai); };
            creators["enter shattered halls"] = [](PlayerbotAI* ai) { return new ShatteredHallsEnterDungeonTrigger(ai); };
            creators["leave shattered halls"] = [](PlayerbotAI* ai) { return new ShatteredHallsLeaveDungeonTrigger(ai); };
            creators["nethekurse shadow fissure"] = [](PlayerbotAI* ai) { return new NethekurseShadowFissureTrigger(ai); };
            creators["start nethekurse fight"] = [](PlayerbotAI* ai) { return new NethekurseStartFightTrigger(ai); };
            creators["end nethekurse fight"] = [](PlayerbotAI* ai) { return new NethekurseEndFightTrigger(ai); };
            creators["nethekurse dark spin"] = [](PlayerbotAI* ai) { return new NethekurseDarkSpinTrigger(ai); };
            creators["start omrogg fight"] = [](PlayerbotAI* ai) { return new OmroggStartFightTrigger(ai); };
            creators["end omrogg fight"] = [](PlayerbotAI* ai) { return new OmroggEndFightTrigger(ai); };
            creators["omrogg burning maul"] = [](PlayerbotAI* ai) { return new OmroggBurningMaulTrigger(ai); };
            creators["start kargath fight"] = [](PlayerbotAI* ai) { return new KargathStartFightTrigger(ai); };
            creators["end kargath fight"] = [](PlayerbotAI* ai) { return new KargathEndFightTrigger(ai); };
            creators["kargath blade dance"] = [](PlayerbotAI* ai) { return new KargathBladeDanceTrigger(ai); };
            creators["kargath position"] = [](PlayerbotAI* ai) { return new KargathPositionTrigger(ai); };
            creators["kargath arena violation"] = [](PlayerbotAI* ai) { return new KargathArenaViolationTrigger(ai); };
            creators["kargath target"] = [](PlayerbotAI* ai) { return new KargathFocusTrigger(ai); };
            creators["kargath dps threat"] = [](PlayerbotAI* ai) { return new KargathDpsThreatTrigger(ai); };
            creators["has nearby quest taker"] = [](PlayerbotAI* ai) { return new HasNearbyQuestTakerTrigger(ai); };
            creators["offtank assist"] = [](PlayerbotAI* ai) { return new OfftankAssistTrigger(ai); };
            creators["offtank rescue control"] = [](PlayerbotAI* ai) { return new OfftankRescueControlTrigger(ai); };
            creators["start skarloc fight"] = [](PlayerbotAI* ai) { return new SkarlocStartFightTrigger(ai); };
            creators["end skarloc fight"] = [](PlayerbotAI* ai) { return new SkarlocEndFightTrigger(ai); };
            creators["skarloc rescue healer"] = [](PlayerbotAI* ai) { return new SkarlocRescueHealerTrigger(ai); };
            creators["skarloc focus target"] = [](PlayerbotAI* ai) { return new SkarlocFocusTargetTrigger(ai); };
            creators["skarloc consecration"] = [](PlayerbotAI* ai) { return new SkarlocConsecrationTrigger(ai); };
            creators["skarloc hold dps"] = [](PlayerbotAI* ai) { return new SkarlocHoldDpsTrigger(ai); };
            creators["skarloc dispel hammer of justice"] = [](PlayerbotAI* ai) { return new SkarlocDispelHammerOfJusticeTrigger(ai); };

            // Dungeon Boss Triggers
            creators["start onyxia fight"] = [](PlayerbotAI* ai) { return new OnyxiaStartFightTrigger(ai); };
            creators["end onyxia fight"] = [](PlayerbotAI* ai) { return new OnyxiaEndFightTrigger(ai); };

            creators["start magmadar fight"] = [](PlayerbotAI* ai) { return new MagmadarStartFightTrigger(ai); };
            creators["end magmadar fight"] = [](PlayerbotAI* ai) { return new MagmadarEndFightTrigger(ai); };
            creators["magmadar lava bomb"] = [](PlayerbotAI* ai) { return new MagmadarLavaBombTrigger(ai); };
            creators["magmadar too close"] = [](PlayerbotAI* ai) { return new MagmadarTooCloseTrigger(ai); };

            creators["fire protection potion ready"] = [](PlayerbotAI* ai) { return new FireProtectionPotionReadyTrigger(ai); };

            creators["mc rune in sight"] = [](PlayerbotAI* ai) { return new MCRuneInSightTrigger(ai); };
            creators["mc rune close"] = [](PlayerbotAI* ai) { return new MCRuneCloseTrigger(ai); };

            creators["suppression device need stealth"] = [](PlayerbotAI* ai) { return new SuppressionDeviceNeedStealthTrigger(ai); };
            creators["suppression device in sight"] = [](PlayerbotAI* ai) { return new SuppressionDeviceInSightTrigger(ai); };
            creators["suppression device close"] = [](PlayerbotAI* ai) { return new SuppressionDeviceCloseTrigger(ai); };

            creators["start netherspite fight"] = [](PlayerbotAI* ai) { return new NetherspiteStartFightTrigger(ai); };
            creators["end netherspite fight"] = [](PlayerbotAI* ai) { return new NetherspiteEndFightTrigger(ai); };
            creators["netherspite move"] = [](PlayerbotAI* ai) { return new NetherspiteMoveTrigger(ai); };
            creators["netherspite mage damage"] = [](PlayerbotAI* ai) { return new NetherspiteMageDamageTrigger(ai); };
            creators["netherspite coordinate"] = [](PlayerbotAI* ai) { return new NetherspiteCoordinateTrigger(ai); };
            creators["void zone too close"] = [](PlayerbotAI* ai) { return new VoidZoneTooCloseTrigger(ai); };

            creators["start prince malchezaar fight"] = [](PlayerbotAI* ai) { return new PrinceMalchezaarStartFightTrigger(ai); };
            creators["prince move"] = [](PlayerbotAI* ai) { return new PrinceMoveTrigger(ai); };
            creators["prince coordinate"] = [](PlayerbotAI* ai) { return new PrinceCoordinateTrigger(ai); };
            creators["prince support"] = [](PlayerbotAI* ai) { return new PrinceSupportTrigger(ai); };
            creators["end prince malchezaar fight"] = [](PlayerbotAI* ai) { return new PrinceMalchezaarEndFightTrigger(ai); };
            creators["netherspite infernal too close"] = [](PlayerbotAI* ai) { return new NetherspiteInfernalTooCloseTrigger(ai); };

            creators["start four horseman fight"] = [](PlayerbotAI* ai) { return new FourHorsemanStartFightTrigger(ai); };
            creators["end four horseman fight"] = [](PlayerbotAI* ai) { return new FourHorsemanEndFightTrigger(ai); };

            creators["start nethermancer sepethrea fight"] = [](PlayerbotAI* ai) { return new NethermancerSepethreaStartFightTrigger(ai); };
            creators["end nethermancer sepethrea fight"] = [](PlayerbotAI* ai) { return new NethermancerSepethreaEndFightTrigger(ai); };
            creators["raging flames too close"] = [](PlayerbotAI* ai) { return new RagingFlamesTooCloseTrigger(ai); };
            creators["start pathaleon the calculator fight"] = [](PlayerbotAI* ai) { return new PathaleonStartFightTrigger(ai); };
            creators["end pathaleon the calculator fight"] = [](PlayerbotAI* ai) { return new PathaleonEndFightTrigger(ai); };
            creators["pathaleon arcane explosion"] = [](PlayerbotAI* ai) { return new PathaleonExplosionTrigger(ai); };
            creators["pathaleon keep distance"] = [](PlayerbotAI* ai) { return new PathaleonDistanceTrigger(ai); };
            creators["sepethrea combat"] = [](PlayerbotAI* ai) { return new SepethreaCombatTrigger(ai); };
            creators["sepethrea healer support"] = [](PlayerbotAI* ai) { return new SepethreaHealerSupportTrigger(ai); };

            creators["specific creature too close"] = [](PlayerbotAI* ai) { return new CloseToSpecificCreaturesTrigger(ai, "specific creature too close", 10.0f, true); };

            // Test framework triggers
#ifdef GenerateBotTests
            creators["test ready"] = [](PlayerbotAI* ai) { return new TestReadyTrigger(ai); };
#endif
        }
    };
};
