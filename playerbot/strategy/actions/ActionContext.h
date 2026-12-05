#pragma once

#include "GenericActions.h"
#include "EmoteAction.h"
#include "AddLootAction.h"
#include "LootAction.h"
#include "AddLootAction.h"
#include "LootRollAction.h"
#include "StayActions.h"
#include "FollowActions.h"
#include "ChangeStrategyAction.h"
#include "ChooseTargetActions.h"
#include "SuggestWhatToDoAction.h"
#include "PositionAction.h"
#include "AttackAction.h"
#include "CheckMailAction.h"
#include "CheckValuesAction.h"
#include "ChooseRpgTargetAction.h"
#include "ChooseTravelTargetAction.h"
#include "DelayAction.h"
#include "GiveItemAction.h"
#include "GreetAction.h"
#include "ImbueAction.h"
#include "MovementActions.h"
#include "MoveToRpgTargetAction.h"
#include "MoveToTravelTargetAction.h"
#include "OutfitAction.h"
#include "RevealGatheringItemAction.h"
#include "SayAction.h"
#include "OutfitAction.h"
#include "RandomBotUpdateAction.h"
#include "RemoveAuraAction.h"
#include "RpgAction.h"
#include "TravelAction.h"
#include "RtiAction.h"
#include "BattleGroundTactics.h"
#include "CheckMountStateAction.h"
#include "ChangeTalentsAction.h"
#include "AutoLearnSpellAction.h"
#include "XpGainAction.h"
#include "HonorGainAction.h"
#include "InviteToGroupAction.h"
#include "LeaveGroupAction.h"
#include "ReleaseSpiritAction.h"
#include "CombatActions.h"
#include "WorldBuffAction.h"
#include "CastCustomSpellAction.h"
#include "BattleGroundJoinAction.h"
#include "DestroyItemAction.h"
#include "ResetInstancesAction.h"
#include "BuyAction.h"
#include "GuildCreateActions.h"
#include "BuyGuildBankTabAction.h"
#include "GuildManagementActions.h"
#include "GuildAcceptAction.h"
#include "GuildAcceptQuestOrderAction.h"
#include "GuildShareItemAction.h"
#include "GuildShareAhBuyAction.h"
#include "RpgSubActions.h"
#include "VehicleActions.h"
#include "UseTrinketAction.h"
#include "BotStateActions.h"
#include "WaitForAttackAction.h"
#include "PullActions.h"
#include "PullCcActions.h"
#include "ResetAiAction.h"
#include "ShareQuestAction.h"
#include "UpdateGearAction.h"
#include "SetAvoidAreaAction.h"
#include "GlyphAction.h"
#include "FishAction.h"
#include "AutoCompleteQuestAction.h"
#include "UnstuckAction.h"
#include "RangeAction.h"
#include "UseConsumableAction.h"
#include "WorldBuffTravelActions.h"

#include "OnyxiasLairDungeonActions.h"
#include "MoltenCoreDungeonActions.h"
#include "BlackwingLairDungeonActions.h"
#include "KarazhanDungeonActions.h"
#include "NaxxramasDungeonActions.h"
#include "MechanarDungeonActions.h"
#include "ArcatrazDungeonActions.h"
#include "GruulsLairDungeonActions.h"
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
#include "SteamvaultDungeonActions.h"
#include "BotanicaDungeonActions.h"
#include "BlackheartDungeonActions.h"
#include "MurmurDungeonActions.h"
#include "RampartsDungeonActions.h"
#include "SethekkDungeonActions.h"
#include "AuchenaiCryptsDungeonActions.h"
#include "ShatteredHallsDungeonActions.h"
#include "MogorDungeonActions.h"
#include "OldHillsbradDungeonActions.h"
#include "../generic/ArenaBrainStrategy.h"
#include "../generic/BgDirectorStrategy.h"

#ifdef GenerateBotTests
#include "../tests/TestAction.h"
#endif

namespace ai
{
    class ActionContext : public NamedObjectContext<Action>
    {
    public:
        ActionContext()
        {
            creators["mark rti"] = [](PlayerbotAI* ai) { return new MarkRtiAction(ai); };
            creators["set return position"] = [](PlayerbotAI* ai) { return new SetReturnPositionAction(ai); };
            creators["rpg"] = [](PlayerbotAI* ai) { return new RpgAction(ai); };
            creators["crpg"] = [](PlayerbotAI* ai) { return new CRpgAction(ai); };
            creators["choose rpg target"] = [](PlayerbotAI* ai) { return new ChooseRpgTargetAction(ai); };
            creators["move to rpg target"] = [](PlayerbotAI* ai) { return new MoveToRpgTargetAction(ai); };
			creators["travel"] = [](PlayerbotAI* ai) { return new TravelAction(ai); };
			creators["choose travel target"] = [](PlayerbotAI* ai) { return new ChooseTravelTargetAction(ai); };
            creators["choose group travel target"] = [](PlayerbotAI* ai) { return new ChooseGroupTravelTargetAction(ai); };
            creators["refresh travel target"] = [](PlayerbotAI* ai) { return new RefreshTravelTargetAction(ai); };
            creators["request travel target"] = [](PlayerbotAI* ai) { return new RequestTravelTargetAction(ai); };
            creators["request named travel target"] = [](PlayerbotAI* ai) { return new RequestNamedTravelTargetAction(ai); };
            creators["request quest travel target"] = [](PlayerbotAI* ai) { return new RequestQuestTravelTargetAction(ai); };
            creators["reset travel target"] = [](PlayerbotAI* ai) { return new ResetTargetAction(ai); };
            creators["move to travel target"] = [](PlayerbotAI* ai) { return new MoveToTravelTargetAction(ai); };
            creators["move out of collision"] = [](PlayerbotAI* ai) { return new MoveOutOfCollisionAction(ai); };
            creators["move random"] = [](PlayerbotAI* ai) { return new MoveRandomAction(ai); };
            creators["attack"] = [](PlayerbotAI* ai) { return new MeleeAction(ai); };
            creators["melee"] = [](PlayerbotAI* ai) { return new MeleeAction(ai); };
            creators["switch to melee"] = [](PlayerbotAI* ai) { return new SwitchToMeleeAction(ai); };
            creators["switch to ranged"] = [](PlayerbotAI* ai) { return new SwitchToRangedAction(ai); };
            creators["reach spell"] = [](PlayerbotAI* ai) { return new ReachSpellAction(ai); };
            creators["reach melee"] = [](PlayerbotAI* ai) { return new ReachMeleeAction(ai); };
            creators["reach pull"] = [](PlayerbotAI* ai) { return new ReachPullAction(ai); };
            creators["reach party member to heal"] = [](PlayerbotAI* ai) { return new ReachPartyMemberToHealAction(ai); };
            creators["reach party member for totem"] = [](PlayerbotAI* ai) { return new ReachPartyMemberForTotemAction(ai); };
            creators["flee"] = [](PlayerbotAI* ai) { return new FleeAction(ai); };
            creators["flee with pet"] = [](PlayerbotAI* ai) { return new FleeWithPetAction(ai); };
            creators["wait for attack keep safe distance"] = [](PlayerbotAI* ai) { return new WaitForAttackKeepSafeDistanceAction(ai); };
            creators["shoot"] = [](PlayerbotAI* ai) { return new CastShootAction(ai); };
            creators["whipper root tuber"] = [](PlayerbotAI* ai) { return new UseWhipperRootTuberAction(ai); };
            creators["healthstone"] = [](PlayerbotAI* ai) { return new UseHealthstoneAction(ai); };
            creators["healing potion"] = [](PlayerbotAI* ai) { return new UseHealingPotionAction(ai); };
            creators["mana potion"] = [](PlayerbotAI* ai) { return new UseManaPotionAction(ai); };
            creators["food"] = [](PlayerbotAI* ai) { return new EatAction(ai); };
            creators["drink"] = [](PlayerbotAI* ai) { return new DrinkAction(ai); };
            creators["tank assist"] = [](PlayerbotAI* ai) { return new TankAssistAction(ai); };
            creators["dps assist"] = [](PlayerbotAI* ai) { return new DpsAssistAction(ai); };
            creators["dps aoe"] = [](PlayerbotAI* ai) { return new DpsAoeAction(ai); };
            creators["attack rti target"] = [](PlayerbotAI* ai) { return new AttackRTITargetAction(ai); };
            creators["loot"] = [](PlayerbotAI* ai) { return new LootAction(ai); };
            creators["add loot"] = [](PlayerbotAI* ai) { return new AddLootAction(ai); };
            creators["add gathering loot"] = [](PlayerbotAI* ai) { return new AddGatheringLootAction(ai); };
            creators["add all loot"] = [](PlayerbotAI* ai) { return new AddAllLootAction(ai); };
            creators["release loot"] = [](PlayerbotAI* ai) { return new ReleaseLootAction(ai); };
            creators["auto loot roll"] = [](PlayerbotAI* ai) { return new AutoLootRollAction(ai); };
            creators["follow"] = [](PlayerbotAI* ai) { return new FollowAction(ai); };
            creators["stop follow"] = [](PlayerbotAI* ai) { return new StopFollowAction(ai); };
            creators["flee to master"] = [](PlayerbotAI* ai) { return new FleeToMasterAction(ai); };
            creators["party flee to master"] = [](PlayerbotAI* ai) { return new PartyRetreatAction(ai); };
            creators["staged outland travel"] = [](PlayerbotAI* ai) { return new StagedOutlandTravelAction(ai); };
            creators["runaway"] = [](PlayerbotAI* ai) { return new RunAwayAction(ai); };
            creators["stay"] = [](PlayerbotAI* ai) { return new StayAction(ai); };
            creators["sit"] = [](PlayerbotAI* ai) { return new SitAction(ai); };
            creators["attack anything"] = [](PlayerbotAI* ai) { return new AttackAnythingAction(ai); };
            creators["attack aggro target"] = [](PlayerbotAI* ai) { return new AttackAggroTargetAction(ai); };
            creators["attack least hp target"] = [](PlayerbotAI* ai) { return new AttackLeastHpTargetAction(ai); };
            creators["attack arena kill target"] = [](PlayerbotAI* ai) { return new AttackArenaKillTargetAction(ai); };
            creators["arena interrupt"] = [](PlayerbotAI* ai) { return new ArenaInterruptAction(ai); };
            creators["arena cc"] = [](PlayerbotAI* ai) { return new ArenaCrowdControlAction(ai); };
            creators["attack bg priority target"] = [](PlayerbotAI* ai) { return new AttackBgPriorityTargetAction(ai); };
            creators["bg peel for ally"] = [](PlayerbotAI* ai) { return new BgPeelForAllyAction(ai); };
            creators["bg healer follow squad"] = [](PlayerbotAI* ai) { return new BgHealerFollowSquadAction(ai); };
            creators["arena peel"] = [](PlayerbotAI* ai) { return new ArenaPeelAction(ai); };
            creators["arena rescue cc"] = [](PlayerbotAI* ai) { return new ArenaRescueControlAction(ai); };
            creators["arena defensive"] = [](PlayerbotAI* ai) { return new ArenaDefensiveAction(ai); };
            creators["arena trinket"] = [](PlayerbotAI* ai) { return new ArenaTrinketAction(ai); };
            creators["arena offensive cooldown"] = [](PlayerbotAI* ai) { return new ArenaOffensiveCooldownAction(ai); };
            creators["arena los"] = [](PlayerbotAI* ai) { return new ArenaLineOfSightAction(ai); };
            creators["arena leash"] = [](PlayerbotAI* ai) { return new ArenaLeashAction(ai); };
            creators["arena healer kite"] = [](PlayerbotAI* ai) { return new ArenaHealerKiteAction(ai); };
            creators["arena mana pressure"] = [](PlayerbotAI* ai) { return new ArenaManaPressureAction(ai); };
            creators["arena druid heal"] = [](PlayerbotAI* ai) { return new ArenaDruidHealAction(ai); };
            creators["arena opening"] = [](PlayerbotAI* ai) { return new ArenaOpeningAction(ai); };
            creators["arena rogue opener"] = [](PlayerbotAI* ai) { return new ArenaRogueOpenerAction(ai); };
            creators["arena ranged pressure"] = [](PlayerbotAI* ai) { return new ArenaRangedPressureAction(ai); };
            creators["arena melee pressure"] = [](PlayerbotAI* ai) { return new ArenaMeleePressureAction(ai); };
            creators["arena retreat"] = [](PlayerbotAI* ai) { return new ArenaRetreatAction(ai); };
            creators["arena totem kill"] = [](PlayerbotAI* ai) { return new ArenaTotemKillAction(ai); };
            creators["arena rez denial"] = [](PlayerbotAI* ai) { return new ArenaRezDenialAction(ai); };
            creators["attack enemy player"] = [](PlayerbotAI* ai) { return new AttackEnemyPlayerAction(ai); };
            creators["pull my target"] = [](PlayerbotAI* ai) { return new PullMyTargetAction(ai); };
            creators["pullcc"] = [](PlayerbotAI* ai) { return new PullCcAction(ai); };
            creators["pullcc retry"] = [](PlayerbotAI* ai) { return new PullCcRetryAction(ai); };
            creators["pullhunter"] = [](PlayerbotAI* ai) { return new PullHunterAction(ai); };
            creators["pullhunter retry"] = [](PlayerbotAI* ai) { return new PullHunterRetryAction(ai); };
            creators["separate tank from cc"] = [](PlayerbotAI* ai) { return new PullCcTankSeparationAction(ai); };
            creators["pull rti target"] = [](PlayerbotAI* ai) { return new PullRTITargetAction(ai); };
            creators["pull start"] = [](PlayerbotAI* ai) { return new PullStartAction(ai); };
            creators["pull action"] = [](PlayerbotAI* ai) { return new PullAction(ai); };
            creators["return to pull position"] = [](PlayerbotAI* ai) { return new ReturnToPullPositionAction(ai); };
            creators["pull end"] = [](PlayerbotAI* ai) { return new PullEndAction(ai); };
            creators["emote"] = [](PlayerbotAI* ai) { return new EmoteAction(ai); };
            creators["talk"] = [](PlayerbotAI* ai) { return new TalkAction(ai); };
            creators["mount anim"] = [](PlayerbotAI* ai) { return new MountAnimAction(ai); };
            creators["suggest what to do"] = [](PlayerbotAI* ai) { return new SuggestWhatToDoAction(ai); };
            creators["suggest trade"] = [](PlayerbotAI* ai) { return new SuggestTradeAction(ai); };
            creators["return"] = [](PlayerbotAI* ai) { return new ReturnAction(ai); };
            creators["move to loot"] = [](PlayerbotAI* ai) { return new MoveToLootAction(ai); };
            creators["open loot"] = [](PlayerbotAI* ai) { return new OpenLootAction(ai); };
            creators["guard"] = [](PlayerbotAI* ai) { return new GuardAction(ai); };
            creators["return to stay position"] = [](PlayerbotAI* ai) { return new ReturnToStayPositionAction(ai); };
            creators["move out of enemy contact"] = [](PlayerbotAI* ai) { return new MoveOutOfEnemyContactAction(ai); };
            creators["set facing"] = [](PlayerbotAI* ai) { return new SetFacingTargetAction(ai); };
            creators["set behind"] = [](PlayerbotAI* ai) { return new SetBehindTargetAction(ai); };
            creators["attack duel opponent"] = [](PlayerbotAI* ai) { return new AttackDuelOpponentAction(ai); };
            creators["select new target"] = [](PlayerbotAI* ai) { return new SelectNewTargetAction(ai); };
            creators["check mail"] = [](PlayerbotAI* ai) { return new CheckMailAction(ai); };
            creators["say"] = [](PlayerbotAI* ai) { return new SayAction(ai); };
            creators["reveal gathering item"] = [](PlayerbotAI* ai) { return new RevealGatheringItemAction(ai); };
            creators["outfit"] = [](PlayerbotAI* ai) { return new OutfitAction(ai); };
            creators["random bot update"] = [](PlayerbotAI* ai) { return new RandomBotUpdateAction(ai); };
            creators["delay"] = [](PlayerbotAI* ai) { return new DelayAction(ai); };
            creators["greet"] = [](PlayerbotAI* ai) { return new GreetAction(ai); };
            creators["check values"] = [](PlayerbotAI* ai) { return new CheckValuesAction(ai); };
            creators["update spec strats"] = [](PlayerbotAI* ai) { return new UpdateSpecStratsAction(ai); };
            creators["set avoid area"] = [](PlayerbotAI* ai) { return new SetAvoidAreaAction(ai); };
            creators["ra"] = [](PlayerbotAI* ai) { return new RemoveAuraAction(ai); };
            creators["remove blessing of salvation"] = [](PlayerbotAI* ai) { return new RemoveBlessingOfSalvationAction(ai); };
            creators["remove greater blessing of salvation"] = [](PlayerbotAI* ai) { return new RemoveGreaterBlessingOfSalvationAction(ai); };
            creators["apply stone"] = [](PlayerbotAI* ai) { return new ImbueWithStoneAction(ai); };
            creators["apply oil"] = [](PlayerbotAI* ai) { return new ImbueWithOilAction(ai); };
            creators["try emergency"] = [](PlayerbotAI* ai) { return new TryEmergencyAction(ai); };
            creators["give food"] = [](PlayerbotAI* ai) { return new GiveFoodAction(ai); };
            creators["give water"] = [](PlayerbotAI* ai) { return new GiveWaterAction(ai); };
            creators["mount"] = [](PlayerbotAI* ai) { return new CastSpellAction(ai, "mount"); };
            creators["auto talents"] = [](PlayerbotAI* ai) { return new AutoSetTalentsAction(ai); };
			creators["auto learn spell"] = [](PlayerbotAI* ai) { return new AutoLearnSpellAction(ai); };
            creators["auto share quest"] = [](PlayerbotAI* ai) { return new AutoShareQuestAction(ai); };
            creators["xp gain"] = [](PlayerbotAI* ai) { return new XpGainAction(ai); };
            creators["honor gain"] = [](PlayerbotAI* ai) { return new HonorGainAction(ai); };
            creators["invite nearby"] = [](PlayerbotAI* ai) { return new InviteNearbyToGroupAction(ai); };
            creators["invite guild"] = [](PlayerbotAI* ai) { return new InviteGuildToGroupAction(ai); };
            creators["leave far away"] = [](PlayerbotAI* ai) { return new LeaveFarAwayAction(ai); };
            creators["move to dark portal"] = [](PlayerbotAI* ai) { return new MoveToDarkPortalAction(ai); };
            creators["move from dark portal"] = [](PlayerbotAI* ai) { return new MoveFromDarkPortalAction(ai); };
            creators["use dark portal azeroth"] = [](PlayerbotAI* ai) { return new DarkPortalAzerothAction(ai); };
            creators["world buff"] = [](PlayerbotAI* ai) { return new WorldBuffAction(ai); };
            creators["world buff travel apply"] = [](PlayerbotAI* ai) { return new WorldBuffTravelApplyAction(ai); };
            creators["world buff travel cast portal"] = [](PlayerbotAI* ai) { return new WorldBuffTravelCastPortalAction(ai); };
            creators["world buff travel take portal"] = [](PlayerbotAI* ai) { return new WorldBuffTravelTakePortalAction(ai); };
            creators["world buff travel finish"] = [](PlayerbotAI* ai) { return new WorldBuffTravelFinishAction(ai); };
            creators["world buff travel set target"] = [](PlayerbotAI* ai) { return new WorldBuffTravelSetTargetAction(ai); };
            creators["world buff travel dm buffed"] = [](PlayerbotAI* ai) { return new WorldBuffTravelDMBuffedAction(ai); };
            creators["world buff travel dm exited"] = [](PlayerbotAI* ai) { return new WorldBuffTravelDMExitedAction(ai); };
            creators["world buff travel dm cast portal"] = [](PlayerbotAI* ai) { return new WorldBuffTravelDMCastPortalAction(ai); };
            creators["world buff travel dm take portal"] = [](PlayerbotAI* ai) { return new WorldBuffTravelDMTakePortalAction(ai); };
            creators["hearthstone"] = [](PlayerbotAI* ai) { return new UseHearthStoneAction(ai); };
            creators["cast random spell"] = [](PlayerbotAI* ai) { return new CastRandomSpellAction(ai); };
            creators["free bg join"] = [](PlayerbotAI* ai) { return new FreeBGJoinAction(ai); };
            creators["use random recipe"] = [](PlayerbotAI* ai) { return new UseRandomRecipeAction(ai); };
            creators["open random item"] = [](PlayerbotAI* ai) { return new OpenRandomItemAction(ai); };
            creators["use random quest item"] = [](PlayerbotAI* ai) { return new UseRandomQuestItemAction(ai); };
            creators["craft random item"] = [](PlayerbotAI* ai) { return new CraftRandomItemAction(ai); };
            creators["smart destroy item"] = [](PlayerbotAI* ai) { return new SmartDestroyItemAction(ai); };
            creators["disenchant random item"] = [](PlayerbotAI* ai) { return new DisenchantRandomItemAction(ai); };
            creators["enchant random item"] = [](PlayerbotAI* ai) { return new EnchantRandomItemAction(ai); };
            creators["reset instances"] = [](PlayerbotAI* ai) { return new ResetInstancesAction(ai); };
            creators["reset raids"] = [](PlayerbotAI* ai) { return new ResetRaidsAction(ai); };
            creators["update gear"] = [](PlayerbotAI* ai) { return new UpdateGearAction(ai); };
            creators["buy petition"] = [](PlayerbotAI* ai) { return new BuyPetitionAction(ai); };
            creators["offer petition"] = [](PlayerbotAI* ai) { return new PetitionOfferAction(ai); };
            creators["offer petition nearby"] = [](PlayerbotAI* ai) { return new PetitionOfferNearbyAction(ai); };
            creators["turn in petition"] = [](PlayerbotAI* ai) { return new PetitionTurnInAction(ai); };
            creators["buy tabard"] = [](PlayerbotAI* ai) { return new BuyTabardAction(ai); };
#ifndef MANGOSBOT_ZERO
            creators["buy guild bank tab"] = [](PlayerbotAI* ai) { return new BuyGuildBankTabAction(ai); };
#endif
            creators["guild manage nearby"] = [](PlayerbotAI* ai) { return new GuildManageNearbyAction(ai); };
            creators["guild share item"] = [](PlayerbotAI* ai) { return new GuildShareItemAction(ai); };
            creators["guild ah buy"] = [](PlayerbotAI* ai) { return new GuildShareAhBuyAction(ai); };
            creators["guild accept quest order"] = [](PlayerbotAI* ai) { return new GuildAcceptQuestOrderAction(ai); };
            creators["use trinket"] = [](PlayerbotAI* ai) { return new UseTrinketAction(ai); };
            creators["unstuck"] = [](PlayerbotAI* ai) { return new UnstuckAction(ai); };
            creators["reset"] = [](PlayerbotAI* ai) { return new ResetAction(ai); };
            creators["interrupt current spell"] = [](PlayerbotAI* ai) { return new InterruptCurrentSpellAction(ai); };
            creators["initialize pet"] = [](PlayerbotAI* ai) { return new InitializePetAction(ai); };

            // item helpers
            creators["goblin sapper"] = [](PlayerbotAI* ai) { return new UseGoblinSapperChargeAction(ai); };
            creators["oil of immolation"] = [](PlayerbotAI* ai) { return new UseOilOfImmolationAction(ai); };
            creators["stoneshield potion"] = [](PlayerbotAI* ai) { return new UseStoneshieldPotionAction(ai); };
            creators["dark rune"] = [](PlayerbotAI* ai) { return new UseDarkRuneAction(ai); };
            creators["throw grenade"] = [](PlayerbotAI* ai) { return new ThrowGrenadeAction(ai); };
            creators["bg banner"] = [](PlayerbotAI* ai) { return new UseBgBannerAction(ai); };
            creators["use bandage"] = [](PlayerbotAI* ai) { return new UseBandageAction(ai); };
            creators["rocket boots"] = [](PlayerbotAI* ai) { return new UseRocketBootsAction(ai); };
            creators["fire protection potion"] = [](PlayerbotAI* ai) { return new UseFireProtectionPotionAction(ai); };
            creators["free action potion"] = [](PlayerbotAI* ai) { return new UseFreeActionPotionAction(ai); };
            creators["use consumable"] = [](PlayerbotAI* ai) { return new UseConsumableAction(ai); };
            creators["anti-venom"] = [](PlayerbotAI* ai) { return new UseAntiVenomAction(ai); };

            // BG Tactics
            creators["bg tactics"] = [](PlayerbotAI* ai) { return new BGTactics(ai); };
            creators["bg move to start"] = [](PlayerbotAI* ai) { return new BGTactics(ai, "move to start"); };
            creators["bg move to objective"] = [](PlayerbotAI* ai) { return new BGTactics(ai, "move to objective"); };
            creators["bg select objective"] = [](PlayerbotAI* ai) { return new BGTactics(ai, "select objective"); };
            creators["bg check objective"] = [](PlayerbotAI* ai) { return new BGTactics(ai, "check objective"); };
            creators["bg attack fc"] = [](PlayerbotAI* ai) { return new BGTactics(ai, "attack fc"); };
            creators["bg protect fc"] = [](PlayerbotAI* ai) { return new BGTactics(ai, "protect fc"); };
            creators["bg use buff"] = [](PlayerbotAI* ai) { return new BGTactics(ai, "use buff"); };
            creators["attack enemy flag carrier"] = [](PlayerbotAI* ai) { return new AttackEnemyFlagCarrierAction(ai); };
            creators["bg check flag"] = [](PlayerbotAI* ai) { return new BGTactics(ai, "check flag"); };

            // lightwell
            creators["use lightwell"] = [](PlayerbotAI* ai) { return new UseLightwellAction(ai); };

            // Vehicles
            creators["enter vehicle"] = [](PlayerbotAI* ai) { return new EnterVehicleAction(ai); };
            creators["leave vehicle"] = [](PlayerbotAI* ai) { return new LeaveVehicleAction(ai); };
            creators["hurl boulder"] = [](PlayerbotAI* ai) { return new CastHurlBoulderAction(ai); };
            creators["ram"] = [](PlayerbotAI* ai) { return new CastRamAction(ai); };
            creators["steam rush"] = [](PlayerbotAI* ai) { return new CastSteamRushAction(ai); };
            creators["steam blast"] = [](PlayerbotAI* ai) { return new CastSteamBlastAction(ai); };
            creators["napalm"] = [](PlayerbotAI* ai) { return new CastNapalmAction(ai); };
            creators["fire cannon"] = [](PlayerbotAI* ai) { return new CastFireCannonAction(ai); };
            creators["incendiary rocket"] = [](PlayerbotAI* ai) { return new CastIncendiaryRocketAction(ai); };
            creators["rocket blast"] = [](PlayerbotAI* ai) { return new CastRocketBlastAction(ai); };
            creators["blade salvo"] = [](PlayerbotAI* ai) { return new CastBladeSalvoAction(ai); };
            creators["glaive throw"] = [](PlayerbotAI* ai) { return new CastGlaiveThrowAction(ai); };

            // Quest vehicles
            creators["deliver stolen horse"] = [](PlayerbotAI* ai) { return new CastDeliverStolenHorseAction(ai); };
            creators["horsemans call"] = [](PlayerbotAI* ai) { return new CastHorsemansCallAction(ai); };

            creators["scarlet cannon"] = [](PlayerbotAI* ai) { return new CastScarletCannonAction(ai); };
            creators["electro - magnetic pulse"] = [](PlayerbotAI* ai) { return new CastElectroMagneticPulseAction(ai); };            
            creators["skeletal gryphon escape"] = [](PlayerbotAI* ai) { return new CastSkeletalGryphonEscapeAction(ai); };
            
            creators["frozen deathbolt"] = [](PlayerbotAI* ai) { return new CastFrozenDeathboltAction(ai); };
            creators["devour humanoid"] = [](PlayerbotAI* ai) { return new CastDevourHumanoidAction(ai); };            
            

            //Rpg
            creators["rpg stay"] = [](PlayerbotAI* ai) { return new RpgStayAction(ai); };
            creators["rpg work"] = [](PlayerbotAI* ai) { return new RpgWorkAction(ai); };
            creators["rpg emote"] = [](PlayerbotAI* ai) { return new RpgEmoteAction(ai); };
            creators["rpg cancel"] = [](PlayerbotAI* ai) { return new RpgCancelAction(ai); };
            creators["rpg taxi"] = [](PlayerbotAI* ai) { return new RpgTaxiAction(ai); };
            creators["rpg discover"] = [](PlayerbotAI* ai) { return new RpgDiscoverAction(ai); };
            creators["rpg start quest"] = [](PlayerbotAI* ai) { return new RpgStartQuestAction(ai); };
            creators["rpg end quest"] = [](PlayerbotAI* ai) { return new RpgEndQuestAction(ai); };
            creators["rpg buy"] = [](PlayerbotAI* ai) { return new RpgBuyAction(ai); };
            creators["rpg sell"] = [](PlayerbotAI* ai) { return new RpgSellAction(ai); };
            creators["rpg ah sell"] = [](PlayerbotAI* ai) { return new RpgAHSellAction(ai); };
            creators["rpg ah buy"] = [](PlayerbotAI* ai) { return new RpgAHBuyAction(ai); };
            creators["rpg get mail"] = [](PlayerbotAI* ai) { return new RpgGetMailAction(ai); };
            creators["rpg repair"] = [](PlayerbotAI* ai) { return new RpgRepairAction(ai); };
            creators["rpg train"] = [](PlayerbotAI* ai) { return new RpgTrainAction(ai); };
            creators["rpg heal"] = [](PlayerbotAI* ai) { return new RpgHealAction(ai); };
            creators["rpg home bind"] = [](PlayerbotAI* ai) { return new RpgHomeBindAction(ai); };
            creators["rpg queue bg"] = [](PlayerbotAI* ai) { return new RpgQueueBgAction(ai); };
            creators["rpg buy petition"] = [](PlayerbotAI* ai) { return new RpgBuyPetitionAction(ai); };
            creators["rpg use"] = [](PlayerbotAI* ai) { return new RpgUseAction(ai); };
            creators["rpg ai chat"] = [](PlayerbotAI* ai) { return new RpgAIChatAction(ai); };
            creators["rpg spell"] = [](PlayerbotAI* ai) { return new RpgSpellAction(ai); };
            creators["rpg spell click"] = [](PlayerbotAI* ai) { return new RpgSpellClickAction(ai); };
            creators["rpg craft"] = [](PlayerbotAI* ai) { return new RpgCraftAction(ai); };
            creators["rpg trade useful"] = [](PlayerbotAI* ai) { return new RpgTradeUsefulAction(ai); };
            creators["rpg enchant"] = [](PlayerbotAI* ai) { return new RpgEnchantAction(ai); };
            creators["rpg duel"] = [](PlayerbotAI* ai) { return new RpgDuelAction(ai); };
            creators["rpg item"] = [](PlayerbotAI* ai) { return new RpgItemAction(ai); };
            creators["rpg gossip talk"] = [](PlayerbotAI* ai) { return new RpgGossipTalkAction(ai); };
            creators["rpg bank deposit"] = [](PlayerbotAI* ai) { return new RpgBankDepositAction(ai); };
            creators["rpg bank withdraw"] = [](PlayerbotAI* ai) { return new RpgBankWithdrawAction(ai); };
#ifndef MANGOSBOT_ZERO
            creators["rpg guild bank deposit"] = [](PlayerbotAI* ai) { return new RpgGuildBankDepositAction(ai); };
            creators["rpg guild bank withdraw"] = [](PlayerbotAI* ai) { return new RpgGuildBankWithdrawAction(ai); };
#endif

            creators["auto set glyph"] = [](PlayerbotAI* ai) { return new AutoSetGlyphAction(ai); };
            creators["auto complete quest"] = [](PlayerbotAI* ai) { return new AutoCompleteQuestAction(ai); };

            creators["move to fish"] = [](PlayerbotAI* ai) { return new MoveToFishAction(ai); };
            creators["fish"] = [](PlayerbotAI* ai) { return new FishAction(ai); };
            creators["use fishing bobber"] = [](PlayerbotAI* ai) { return new UseFishingBobberAction(ai); };

            // Bot States
            creators["set combat state"] = [](PlayerbotAI* ai) { return new SetCombatStateAction(ai); };
            creators["set non combat state"] = [](PlayerbotAI* ai) { return new SetNonCombatStateAction(ai); };
            creators["set dead state"] = [](PlayerbotAI* ai) { return new SetDeadStateAction(ai); };

            //racials
            creators["war stomp"] = [](PlayerbotAI* ai) { return new CastWarStompAction(ai); };
            creators["berserking"] = [](PlayerbotAI* ai) { return new CastBerserkingAction(ai); };
            creators["blood fury"] = [](PlayerbotAI* ai) { return new CastBloodFuryAction(ai); };
            creators["cannibalize"] = [](PlayerbotAI* ai) { return new CastCannibalizeAction(ai); };
            creators["escape artist"] = [](PlayerbotAI* ai) { return new CastEscapeArtistAction(ai); };
            creators["shadowmeld"] = [](PlayerbotAI* ai) { return new CastShadowmeldAction(ai); };
            creators["stoneform"] = [](PlayerbotAI* ai) { return new CastStoneformAction(ai); };
            creators["perception"] = [](PlayerbotAI* ai) { return new CastPerceptionAction(ai); };
            creators["will of the forsaken"] = [](PlayerbotAI* ai) { return new CastWillOfTheForsakenAction(ai); };
#ifndef MANGOSBOT_ZERO
            creators["mana tap"] = [](PlayerbotAI* ai) { return new CastManaTapAction(ai); };
            creators["arcane torrent"] = [](PlayerbotAI* ai) { return new CastArcaneTorrentAction(ai); };
            creators["gift of the naaru"] = [](PlayerbotAI* ai) { return new CastGiftOfTheNaaruAction(ai); };
#endif
#ifdef MANGOSBOT_TWO
            creators["every_man_for_himself"] = [](PlayerbotAI* ai) { return new CastEveryManforHimselfAction(ai); };
#endif

            creators["use id"] = [](PlayerbotAI* ai) { return new UseItemIdAction(ai); };
            creators["move to"] = [](PlayerbotAI* ai) { return new MoveToAction(ai); };

            // Dungeon Actions
            creators["enable onyxia's lair strategy"] = [](PlayerbotAI* ai) { return new OnyxiasLairEnableDungeonStrategyAction(ai); };
            creators["disable onyxia's lair strategy"] = [](PlayerbotAI* ai) { return new OnyxiasLairDisableDungeonStrategyAction(ai); };
            creators["enable molten core strategy"] = [](PlayerbotAI* ai) { return new MoltenCoreEnableDungeonStrategyAction(ai); };
            creators["disable molten core strategy"] = [](PlayerbotAI* ai) { return new MoltenCoreDisableDungeonStrategyAction(ai); };
            creators["enable blackwing lair strategy"] = [](PlayerbotAI* ai) { return new BlackwingLairEnableDungeonStrategyAction(ai); };
            creators["disable blackwing lair strategy"] = [](PlayerbotAI* ai) { return new BlackwingLairDisableDungeonStrategyAction(ai); };
            creators["enable karazhan strategy"] = [](PlayerbotAI* ai) { return new KarazhanEnableDungeonStrategyAction(ai); };
            creators["disable karazhan strategy"] = [](PlayerbotAI* ai) { return new KarazhanDisableDungeonStrategyAction(ai); };
            creators["enable aran fight strategy"] = [](PlayerbotAI* ai) { return new AranEnableFightStrategyAction(ai); };
            creators["enable attumen fight strategy"] = [](PlayerbotAI* ai) { return new AttumenEnableFightStrategyAction(ai); };
            creators["disable attumen fight strategy"] = [](PlayerbotAI* ai) { return new AttumenDisableFightStrategyAction(ai); };
            creators["attumen coordinate"] = [](PlayerbotAI* ai) { return new AttumenCoordinateAction(ai); };
            creators["attumen position"] = [](PlayerbotAI* ai) { return new AttumenPositionAction(ai); };
            creators["attumen decurse"] = [](PlayerbotAI* ai) { return new AttumenDecurseAction(ai); };
            // Curator factories (documented 2026-10-10, missing from the tree until 2026-10-14).
            creators["enable curator fight strategy"] = [](PlayerbotAI* ai) { return new CuratorEnableFightStrategyAction(ai); };
            creators["disable curator fight strategy"] = [](PlayerbotAI* ai) { return new CuratorDisableFightStrategyAction(ai); };
            creators["curator coordinate"] = [](PlayerbotAI* ai) { return new CuratorCoordinateAction(ai); };
            creators["curator spread"] = [](PlayerbotAI* ai) { return new CuratorSpreadAction(ai); };
            creators["curator bolt support"] = [](PlayerbotAI* ai) { return new CuratorBoltSupportAction(ai); };
            creators["enable maiden fight strategy"] = [](PlayerbotAI* ai) { return new MaidenEnableFightStrategyAction(ai); };
            creators["disable maiden fight strategy"] = [](PlayerbotAI* ai) { return new MaidenDisableFightStrategyAction(ai); };
            creators["maiden coordinate"] = [](PlayerbotAI* ai) { return new MaidenCoordinateAction(ai); };
            creators["maiden position"] = [](PlayerbotAI* ai) { return new MaidenPositionAction(ai); };
            creators["maiden dispel"] = [](PlayerbotAI* ai) { return new MaidenDispelAction(ai); };
            creators["enable nightbane fight strategy"] = [](PlayerbotAI* ai) { return new NightbaneEnableFightStrategyAction(ai); };
            creators["disable nightbane fight strategy"] = [](PlayerbotAI* ai) { return new NightbaneDisableFightStrategyAction(ai); };
            creators["nightbane coordinate"] = [](PlayerbotAI* ai) { return new NightbaneCoordinateAction(ai); };
            creators["nightbane move"] = [](PlayerbotAI* ai) { return new NightbaneMoveAction(ai); };
            creators["nightbane position"] = [](PlayerbotAI* ai) { return new NightbaneMoveAction(ai, true); };
            creators["nightbane dispel"] = [](PlayerbotAI* ai) { return new NightbaneDispelAction(ai); };
            creators["nightbane fear counter"] = [](PlayerbotAI* ai) { return new NightbaneFearCounterAction(ai); };
            creators["enable doomwalker fight strategy"] = [](PlayerbotAI* ai) { return new DoomwalkerEnableFightStrategyAction(ai); };
            creators["disable doomwalker fight strategy"] = [](PlayerbotAI* ai) { return new DoomwalkerDisableFightStrategyAction(ai); };
            creators["enable kazzak fight strategy"] = [](PlayerbotAI* ai) { return new KazzakEnableFightStrategyAction(ai); };
            creators["disable kazzak fight strategy"] = [](PlayerbotAI* ai) { return new KazzakDisableFightStrategyAction(ai); };
            creators["world boss coordinate"] = [](PlayerbotAI* ai) { return new WorldBossCoordinateAction(ai); };
            creators["world boss position"] = [](PlayerbotAI* ai) { return new WorldBossPositionAction(ai); };
            creators["world boss escape"] = [](PlayerbotAI* ai) { return new WorldBossEscapeAction(ai); };
            creators["kazzak dispel"] = [](PlayerbotAI* ai) { return new KazzakDispelAction(ai); };
            creators["raid misdirection"] = [](PlayerbotAI* ai) { return new RaidMisdirectionAction(ai); };
            creators["world boss tank heal"] = [](PlayerbotAI* ai) { return new WorldBossTankHealAction(ai); };
            creators["world boss quake heal"] = [](PlayerbotAI* ai) { return new WorldBossQuakeHealAction(ai); };
            creators["world boss nature resist"] = [](PlayerbotAI* ai) { return new WorldBossNatureResistAction(ai); };
            creators["world boss quake defensive"] = [](PlayerbotAI* ai) { return new WorldBossQuakeDefensiveAction(ai); };
            creators["world boss tank pickup"] = [](PlayerbotAI* ai) { return new WorldBossTankPickupAction(ai); };
            creators["hydross pull"] = [](PlayerbotAI* ai) { return new HydrossPullAction(ai); };
            creators["enable hydross fight strategy"] = [](PlayerbotAI* ai) { return new HydrossEnableFightStrategyAction(ai); };
            creators["disable hydross fight strategy"] = [](PlayerbotAI* ai) { return new HydrossDisableFightStrategyAction(ai); };
            creators["hydross coordinate"] = [](PlayerbotAI* ai) { return new HydrossCoordinateAction(ai); };
            creators["hydross tank"] = [](PlayerbotAI* ai) { return new HydrossTankAction(ai); };
            creators["hydross pickup"] = [](PlayerbotAI* ai) { return new HydrossPickupAction(ai); };
            creators["hydross position"] = [](PlayerbotAI* ai) { return new HydrossPositionAction(ai); };
            creators["enable lurker fight strategy"] = [](PlayerbotAI* ai) { return new LurkerEnableFightStrategyAction(ai); };
            creators["disable lurker fight strategy"] = [](PlayerbotAI* ai) { return new LurkerDisableFightStrategyAction(ai); };
            creators["lurker coordinate"] = [](PlayerbotAI* ai) { return new LurkerCoordinateAction(ai); };
            creators["lurker water"] = [](PlayerbotAI* ai) { return new LurkerWaterAction(ai); };
            creators["lurker tank"] = [](PlayerbotAI* ai) { return new LurkerTankAction(ai); };
            creators["lurker position"] = [](PlayerbotAI* ai) { return new LurkerPositionAction(ai); };
            creators["lurker ring"] = [](PlayerbotAI* ai) { return new LurkerRingAction(ai); };
            creators["lurker add"] = [](PlayerbotAI* ai) { return new LurkerAddAction(ai); };
            creators["enable morogrim fight strategy"] = [](PlayerbotAI* ai) { return new MorogrimChangeStrategyAction(ai, true); };
            creators["disable morogrim fight strategy"] = [](PlayerbotAI* ai) { return new MorogrimChangeStrategyAction(ai, false); };
            creators["morogrim coordinate"] = [](PlayerbotAI* ai) { return new MorogrimCoordinateAction(ai); };
            creators["morogrim position"] = [](PlayerbotAI* ai) { return new MorogrimPositionAction(ai, false); };
            creators["morogrim escape"] = [](PlayerbotAI* ai) { return new MorogrimPositionAction(ai, true); };
            creators["morogrim pack drop"] = [](PlayerbotAI* ai) { return new MorogrimPackDropAction(ai); };
            creators["morogrim seed"] = [](PlayerbotAI* ai) { return new MorogrimSeedAction(ai); };
            creators["enable karathress fight strategy"] = [](PlayerbotAI* ai) { return new KarathressChangeAction(ai, true); };
            creators["disable karathress fight strategy"] = [](PlayerbotAI* ai) { return new KarathressChangeAction(ai, false); };
            creators["karathress coordinate"] = [](PlayerbotAI* ai) { return new KarathressCoordinateAction(ai); };
            creators["karathress position"] = [](PlayerbotAI* ai) { return new KarathressMoveAction(ai, false); };
            creators["karathress escape"] = [](PlayerbotAI* ai) { return new KarathressMoveAction(ai, true); };
            creators["karathress interrupt"] = [](PlayerbotAI* ai) { return new CaribdisInterruptAction(ai); };
            creators["enable vashj fight strategy"] = [](PlayerbotAI* ai) { return new VashjChangeAction(ai, true); };
            creators["disable vashj fight strategy"] = [](PlayerbotAI* ai) { return new VashjChangeAction(ai, false); };
            creators["vashj coordinate"] = [](PlayerbotAI* ai) { return new VashjCoordinateAction(ai); };
            creators["vashj position"] = [](PlayerbotAI* ai) { return new VashjMoveAction(ai, false); };
            creators["vashj escape"] = [](PlayerbotAI* ai) { return new VashjMoveAction(ai, true); };
            creators["vashj core"] = [](PlayerbotAI* ai) { return new VashjCoreAction(ai); };
            creators["enable leotheras fight strategy"] = [](PlayerbotAI* ai) { return new LeotherasChangeAction(ai, true); };
            creators["disable leotheras fight strategy"] = [](PlayerbotAI* ai) { return new LeotherasChangeAction(ai, false); };
            creators["leotheras coordinate"] = [](PlayerbotAI* ai) { return new LeotherasCoordinateAction(ai); };
            creators["leotheras cast"] = [](PlayerbotAI* ai) { return new LeotherasCastAction(ai); };
            creators["leotheras position"] = [](PlayerbotAI* ai) { return new LeotherasMoveAction(ai, false); };
            creators["leotheras escape"] = [](PlayerbotAI* ai) { return new LeotherasMoveAction(ai, true); };
            // Tempest Keep: The Eye (2026-11-15).
            creators["enable alar fight strategy"] = [](PlayerbotAI* ai) { return new TempestKeepChangeAction(ai, TempestKeep::Boss::Alar, true, "enable alar fight strategy", "+alar"); };
            creators["disable alar fight strategy"] = [](PlayerbotAI* ai) { return new TempestKeepChangeAction(ai, TempestKeep::Boss::Alar, false, "disable alar fight strategy", "-alar"); };
            creators["alar shadow bolt"] = [](PlayerbotAI* ai) { return new AlarCasterFillerAction(ai, "shadow bolt", CLASS_WARLOCK); };
            creators["alar frostbolt"] = [](PlayerbotAI* ai) { return new AlarCasterFillerAction(ai, "frostbolt", CLASS_MAGE); };
            creators["alar coordinate"] = [](PlayerbotAI* ai) { return new TempestKeepCoordinateAction(ai, TempestKeep::Boss::Alar, "alar coordinate"); };
            creators["alar position"] = [](PlayerbotAI* ai) { return new TempestKeepMoveAction(ai, TempestKeep::Boss::Alar, false, "alar position"); };
            creators["alar escape"] = [](PlayerbotAI* ai) { return new TempestKeepMoveAction(ai, TempestKeep::Boss::Alar, true, "alar escape"); };
            creators["enable void reaver fight strategy"] = [](PlayerbotAI* ai) { return new TempestKeepChangeAction(ai, TempestKeep::Boss::VoidReaver, true, "enable void reaver fight strategy", "+void reaver"); };
            creators["disable void reaver fight strategy"] = [](PlayerbotAI* ai) { return new TempestKeepChangeAction(ai, TempestKeep::Boss::VoidReaver, false, "disable void reaver fight strategy", "-void reaver"); };
            creators["void reaver coordinate"] = [](PlayerbotAI* ai) { return new TempestKeepCoordinateAction(ai, TempestKeep::Boss::VoidReaver, "void reaver coordinate"); };
            creators["void reaver position"] = [](PlayerbotAI* ai) { return new TempestKeepMoveAction(ai, TempestKeep::Boss::VoidReaver, false, "void reaver position"); };
            creators["void reaver escape"] = [](PlayerbotAI* ai) { return new TempestKeepMoveAction(ai, TempestKeep::Boss::VoidReaver, true, "void reaver escape"); };
            creators["enable solarian fight strategy"] = [](PlayerbotAI* ai) { return new TempestKeepChangeAction(ai, TempestKeep::Boss::Solarian, true, "enable solarian fight strategy", "+solarian"); };
            creators["disable solarian fight strategy"] = [](PlayerbotAI* ai) { return new TempestKeepChangeAction(ai, TempestKeep::Boss::Solarian, false, "disable solarian fight strategy", "-solarian"); };
            creators["solarian coordinate"] = [](PlayerbotAI* ai) { return new TempestKeepCoordinateAction(ai, TempestKeep::Boss::Solarian, "solarian coordinate"); };
            creators["solarian position"] = [](PlayerbotAI* ai) { return new TempestKeepMoveAction(ai, TempestKeep::Boss::Solarian, false, "solarian position"); };
            creators["solarian escape"] = [](PlayerbotAI* ai) { return new TempestKeepMoveAction(ai, TempestKeep::Boss::Solarian, true, "solarian escape"); };
            creators["solarian interrupt"] = [](PlayerbotAI* ai) { return new TempestKeepInterruptAction(ai, TempestKeep::Boss::Solarian, "solarian interrupt"); };
            creators["solarian missile rescue"] = [](PlayerbotAI* ai) { return new SolarianMissileRescueAction(ai); };
            creators["enable kaelthas fight strategy"] = [](PlayerbotAI* ai) { return new TempestKeepChangeAction(ai, TempestKeep::Boss::Kaelthas, true, "enable kaelthas fight strategy", "+kaelthas"); };
            creators["disable kaelthas fight strategy"] = [](PlayerbotAI* ai) { return new TempestKeepChangeAction(ai, TempestKeep::Boss::Kaelthas, false, "disable kaelthas fight strategy", "-kaelthas"); };
            creators["kaelthas coordinate"] = [](PlayerbotAI* ai) { return new TempestKeepCoordinateAction(ai, TempestKeep::Boss::Kaelthas, "kaelthas coordinate"); };
            creators["kaelthas position"] = [](PlayerbotAI* ai) { return new TempestKeepMoveAction(ai, TempestKeep::Boss::Kaelthas, false, "kaelthas position"); };
            creators["kaelthas escape"] = [](PlayerbotAI* ai) { return new TempestKeepMoveAction(ai, TempestKeep::Boss::Kaelthas, true, "kaelthas escape"); };
            creators["kaelthas interrupt"] = [](PlayerbotAI* ai) { return new TempestKeepInterruptAction(ai, TempestKeep::Boss::Kaelthas, "kaelthas interrupt"); };
            // 2026-12-01: Capernian warlock tank, legendary weapons loot / wear / restore.
            creators["kaelthas capernian tank"] = [](PlayerbotAI* ai) { return new KaelthasDutyAction(ai, KaelthasDutyAction::CapernianTank, "kaelthas capernian tank"); };
            creators["kaelthas weapons"] = [](PlayerbotAI* ai) { return new KaelthasDutyAction(ai, KaelthasDutyAction::Weapons, "kaelthas weapons"); };
            creators["kaelthas restore weapons"] = [](PlayerbotAI* ai) { return new KaelthasDutyAction(ai, KaelthasDutyAction::RestoreWeapons, "kaelthas restore weapons"); };
            creators["kaelthas weapon use"] = [](PlayerbotAI* ai) { return new KaelthasDutyAction(ai, KaelthasDutyAction::WeaponUse, "kaelthas weapon use"); };
            creators["kaelthas weapon combat"] = [](PlayerbotAI* ai) { return new KaelthasDutyAction(ai, KaelthasDutyAction::WeaponCombat, "kaelthas weapon combat"); };
            creators["raid trash cc"] = [](PlayerbotAI* ai) { return new RaidTrashCcAction(ai); };
            creators["raid trash cc restore"] = [](PlayerbotAI* ai) { return new RaidTrashCcRestoreAction(ai); };
            creators["raid trash cc cleanup"] = [](PlayerbotAI* ai) { return new RaidTrashCcCleanupAction(ai); };
            creators["disable aran fight strategy"] = [](PlayerbotAI* ai) { return new AranDisableFightStrategyAction(ai); };
            creators["aran coordinate"] = [](PlayerbotAI* ai) { return new AranCoordinateAction(ai); };
            creators["aran move"] = [](PlayerbotAI* ai) { return new AranMoveAction(ai); };
            creators["aran position"] = [](PlayerbotAI* ai) { return new AranMoveAction(ai, true); };
            creators["aran interrupt"] = [](PlayerbotAI* ai) { return new AranInterruptAction(ai); };
            creators["aran banish"] = [](PlayerbotAI* ai) { return new AranBanishAction(ai); };
            creators["aran dispel"] = [](PlayerbotAI* ai) { return new AranDispelAction(ai); };
            creators["aran immunity"] = [](PlayerbotAI* ai) { return new AranImmunityAction(ai); };
            creators["aran brace"] = [](PlayerbotAI* ai) { return new AranBraceAction(ai); };
            creators["enable ilhoof fight strategy"] = [](PlayerbotAI* ai) { return new IllhoofEnableFightStrategyAction(ai); };
            creators["disable ilhoof fight strategy"] = [](PlayerbotAI* ai) { return new IllhoofDisableFightStrategyAction(ai); };
            creators["ilhoof coordinate"] = [](PlayerbotAI* ai) { return new IllhoofCoordinateAction(ai); };
            creators["ilhoof position"] = [](PlayerbotAI* ai) { return new IllhoofPositionAction(ai); };
            creators["ilhoof blizzard"] = [](PlayerbotAI* ai) { return new IllhoofImpAoeAction(ai); };
            creators["ilhoof seed of corruption"] = [](PlayerbotAI* ai) { return new IllhoofImpAoeAction(ai); };
            creators["ilhoof consecration"] = [](PlayerbotAI* ai) { return new IllhoofConsecrationAction(ai); };
            creators["ilhoof chain damage"] = [](PlayerbotAI* ai) { return new IllhoofChainSpellAction(ai); };
            creators["ilhoof sacrifice heal"] = [](PlayerbotAI* ai) { return new IllhoofSacrificeHealAction(ai); };
            creators["ilhoof corruption"] = [](PlayerbotAI* ai) { return new IllhoofDotAction(ai, "corruption"); };
            creators["ilhoof curse of agony"] = [](PlayerbotAI* ai) { return new IllhoofDotAction(ai, "curse of agony"); };
            creators["mana warp stun"] = [](PlayerbotAI* ai) { return new ManaWarpStunAction(ai); };
        creators["spellfilcher position"] = [](PlayerbotAI* ai) { return new SpellfilcherPositionAction(ai); };
        creators["opera spotlight position"] = [](PlayerbotAI* ai) { return new OperaSpotlightPositionAction(ai); };
        creators["watchman overload"] = [](PlayerbotAI* ai) { return new WatchmanMoveAction(ai, "watchman overload", ArcaneWatchmanPolicy::Move::Escape); };
        creators["watchman spread"] = [](PlayerbotAI* ai) { return new WatchmanMoveAction(ai, "watchman spread", ArcaneWatchmanPolicy::Move::Spread); };
        creators["watchman separate"] = [](PlayerbotAI* ai) { return new WatchmanMoveAction(ai, "watchman separate", ArcaneWatchmanPolicy::Move::Separate); };
        creators["watchman tank"] = [](PlayerbotAI* ai) { return new WatchmanTankAction(ai); };
        creators["fleshbeast tank"] = [](PlayerbotAI* ai) { return new FleshbeastTankAction(ai); };
        creators["fleshbeast escape"] = [](PlayerbotAI* ai) { return new FleshbeastMoveAction(ai, "fleshbeast escape", true); };
        creators["fleshbeast position"] = [](PlayerbotAI* ai) { return new FleshbeastMoveAction(ai, "fleshbeast position", false); };
        creators["fleshbeast heal"] = [](PlayerbotAI* ai) { return new FleshbeastHealAction(ai); };
        creators["fleshbeast defensive"] = [](PlayerbotAI* ai) { return new FleshbeastDefensiveAction(ai); };
            creators["enable naxxramas strategy"] = [](PlayerbotAI* ai) { return new NaxxramasEnableDungeonStrategyAction(ai); };
            creators["disable naxxramas strategy"] = [](PlayerbotAI* ai) { return new NaxxramasDisableDungeonStrategyAction(ai); };
            creators["enable mechanar strategy"] = [](PlayerbotAI* ai) { return new MechanarEnableDungeonStrategyAction(ai); };
            creators["disable mechanar strategy"] = [](PlayerbotAI* ai) { return new MechanarDisableDungeonStrategyAction(ai); };
            creators["enable zereketh fight strategy"] = [](PlayerbotAI* ai) { return new ZerekethEnableFightStrategyAction(ai); };
            creators["disable zereketh fight strategy"] = [](PlayerbotAI* ai) { return new ZerekethDisableFightStrategyAction(ai); };
            creators["zereketh escape void zone"] = [](PlayerbotAI* ai) { return new ZerekethEscapeVoidZoneAction(ai); };
            creators["zereketh spread ranged"] = [](PlayerbotAI* ai) { return new ZerekethSpreadRangedAction(ai); };
            creators["enable soccothrates fight strategy"] = [](PlayerbotAI* ai) { return new SoccothratesEnableFightStrategyAction(ai); };
            creators["disable soccothrates fight strategy"] = [](PlayerbotAI* ai) { return new SoccothratesDisableFightStrategyAction(ai); };
            creators["soccothrates escape felfire"] = [](PlayerbotAI* ai) { return new SoccothratesEscapeFelfireAction(ai); };
            creators["soccothrates spread ranged"] = [](PlayerbotAI* ai) { return new SoccothratesSpreadRangedAction(ai); };
            creators["enable gargantuan abyssal fight strategy"] = [](PlayerbotAI* ai) { return new GargantuanAbyssalEnableFightStrategyAction(ai); };
            creators["disable gargantuan abyssal fight strategy"] = [](PlayerbotAI* ai) { return new GargantuanAbyssalDisableFightStrategyAction(ai); };
            creators["gargantuan abyssal stack for meteor"] = [](PlayerbotAI* ai) { return new GargantuanAbyssalMeteorStackAction(ai); };
            creators["arcatraz sentinel retreat"] = [](PlayerbotAI* ai) { return new ArcatrazSentinelRetreatAction(ai); };
            creators["enable mechano-lord capacitus fight strategy"] = [](PlayerbotAI* ai) { return new MechanoLordCapacitusEnableFightStrategyAction(ai); };
            creators["disable mechano-lord capacitus fight strategy"] = [](PlayerbotAI* ai) { return new MechanoLordCapacitusDisableFightStrategyAction(ai); };
            creators["move away from capacitus nether charge"] = [](PlayerbotAI* ai) { return new CapacitusMoveAwayFromNetherChargeAction(ai); };
            creators["capacitus separate polarity"] = [](PlayerbotAI* ai) { return new CapacitusSeparatePolarityAction(ai); };
            creators["stop casting at reflected capacitus"] = [](PlayerbotAI* ai) { return new CapacitusStopReflectedCastAction(ai); };
            creators["enable gruul's lair strategy"] = [](PlayerbotAI* ai) { return new GruulsLairEnableDungeonStrategyAction(ai); };
            creators["disable gruul's lair strategy"] = [](PlayerbotAI* ai) { return new GruulsLairDisableDungeonStrategyAction(ai); };
            creators["enable steamvault strategy"] = [](PlayerbotAI* ai) { return new SteamvaultEnableDungeonStrategyAction(ai); };
            creators["disable steamvault strategy"] = [](PlayerbotAI* ai) { return new SteamvaultDisableDungeonStrategyAction(ai); };
            creators["enable thorngrin fight strategy"] = [](PlayerbotAI* ai) { return new ThorngrinEnableFightStrategyAction(ai); };
            creators["disable thorngrin fight strategy"] = [](PlayerbotAI* ai) { return new ThorngrinDisableFightStrategyAction(ai); };
            creators["thorngrin escape hellfire"] = [](PlayerbotAI* ai) { return new ThorngrinEscapeHellfireAction(ai); };
            creators["enable warp splinter fight strategy"] = [](PlayerbotAI* ai) { return new WarpSplinterEnableFightStrategyAction(ai); };
            creators["disable warp splinter fight strategy"] = [](PlayerbotAI* ai) { return new WarpSplinterDisableFightStrategyAction(ai); };
            creators["warp splinter maintain distance"] = [](PlayerbotAI* ai) { return new WarpSplinterMaintainDistanceAction(ai); };
            creators["warp splinter attack treant"] = [](PlayerbotAI* ai) { return new WarpSplinterAttackTreantAction(ai); };
            creators["warp splinter tank boss"] = [](PlayerbotAI* ai) { return new WarpSplinterTankBossAction(ai); };
            creators["enable blackheart fight strategy"] = [](PlayerbotAI* ai) { return new BlackheartEnableFightStrategyAction(ai); };
            creators["disable blackheart fight strategy"] = [](PlayerbotAI* ai) { return new BlackheartDisableFightStrategyAction(ai); };
            creators["blackheart unequip weapons"] = [](PlayerbotAI* ai) { return new BlackheartUnequipWeaponsAction(ai); };
            creators["blackheart reequip weapons"] = [](PlayerbotAI* ai) { return new BlackheartReequipWeaponsAction(ai); };
            creators["enable murmur fight strategy"] = [](PlayerbotAI* ai) { return new MurmurEnableFightStrategyAction(ai); };
            creators["disable murmur fight strategy"] = [](PlayerbotAI* ai) { return new MurmurDisableFightStrategyAction(ai); };
            creators["murmur escape sonic boom"] = [](PlayerbotAI* ai) { return new MurmurEscapeSonicBoomAction(ai); };
            creators["murmur spread from touch"] = [](PlayerbotAI* ai) { return new MurmurSpreadFromTouchAction(ai); };
            creators["enable ramparts fight strategy"] = [](PlayerbotAI* ai) { return new RampartsEnableFightStrategyAction(ai); };
            creators["disable ramparts fight strategy"] = [](PlayerbotAI* ai) { return new RampartsDisableFightStrategyAction(ai); };
            creators["ramparts flee from bane"] = [](PlayerbotAI* ai) { return new RampartsFleeFromBaneAction(ai); };
            creators["ramparts flee from carrier"] = [](PlayerbotAI* ai) { return new RampartsFleeFromCarrierAction(ai); };
            creators["enable sethekk fight strategy"] = [](PlayerbotAI* ai) { return new SethekkEnableFightStrategyAction(ai); };
            creators["disable sethekk fight strategy"] = [](PlayerbotAI* ai) { return new SethekkDisableFightStrategyAction(ai); };
            creators["attack charming totem"] = [](PlayerbotAI* ai) { return new SethekkAttackCharmingTotemAction(ai); };
            creators["ikiss escape arcane explosion"] = [](PlayerbotAI* ai) { return new SethekkIkissEscapeExplosionAction(ai); };
            creators["ikiss take cover"] = [](PlayerbotAI* ai) { return new SethekkIkissTakeCoverAction(ai); };
            creators["ikiss reengage boss"] = [](PlayerbotAI* ai) { return new SethekkIkissReengageAction(ai); };
            creators["ikiss renew party"] = [](PlayerbotAI* ai) { return new SethekkIkissRenewPartyAction(ai); };
            creators["ikiss shield party"] = [](PlayerbotAI* ai) { return new SethekkIkissShieldPartyAction(ai); };
            creators["ikiss aggro drop run to tank"] = [](PlayerbotAI* ai) { return new SethekkIkissAggroDropAction(ai); };
            creators["enable auchenai crypts fight strategy"] = [](PlayerbotAI* ai) { return new AuchenaiCryptsEnableFightStrategyAction(ai); };
            creators["disable auchenai crypts fight strategy"] = [](PlayerbotAI* ai) { return new AuchenaiCryptsDisableFightStrategyAction(ai); };
            creators["shirrak ranged spacing"] = [](PlayerbotAI* ai) { return new ShirrakRangedSpacingAction(ai); };
            creators["shirrak tank spacing"] = [](PlayerbotAI* ai) { return new ShirrakTankSpacingAction(ai); };
            creators["shirrak escape fiery blast"] = [](PlayerbotAI* ai) { return new ShirrakEscapeFieryBlastAction(ai); };
            creators["shirrak renew party"] = [](PlayerbotAI* ai) { return new ShirrakRenewPartyAction(ai); };
            creators["shirrak bite retreat"] = [](PlayerbotAI* ai) { return new ShirrakBiteRetreatAction(ai); };
            creators["shirrak self heal"] = [](PlayerbotAI* ai) { return new ShirrakSelfHealAction(ai); };
            creators["enable skarloc fight strategy"] = [](PlayerbotAI* ai) { return new SkarlocEnableFightStrategyAction(ai); };
            creators["disable skarloc fight strategy"] = [](PlayerbotAI* ai) { return new SkarlocDisableFightStrategyAction(ai); };
            creators["skarloc rescue healer"] = [](PlayerbotAI* ai) { return new SkarlocRescueHealerAction(ai); };
            creators["skarloc hold dps"] = [](PlayerbotAI* ai) { return new SkarlocHoldDpsAction(ai); };
            creators["skarloc focus target"] = [](PlayerbotAI* ai) { return new SkarlocFocusTargetAction(ai); };
        creators["skarloc move out of consecration"] = [](PlayerbotAI* ai) { return new SkarlocMoveOutOfConsecrationAction(ai); };
            creators["skarloc dispel hammer of justice"] = [](PlayerbotAI* ai) { return new SkarlocDispelHammerOfJusticeAction(ai); };
            creators["move out of thespia lightning cloud"] = [](PlayerbotAI* ai) { return new ThespiaMoveOutOfLightningCloudAction(ai); };
            creators["enable mekgineer steamrigger fight strategy"] = [](PlayerbotAI* ai) { return new MekgineerSteamriggerEnableFightStrategyAction(ai); };
            creators["disable mekgineer steamrigger fight strategy"] = [](PlayerbotAI* ai) { return new MekgineerSteamriggerDisableFightStrategyAction(ai); };
            creators["steamrigger mechanic priority"] = [](PlayerbotAI* ai) { return new SteamriggerMechanicPriorityAction(ai); };
            creators["steamrigger tank boss"] = [](PlayerbotAI* ai) { return new SteamriggerTankBossAction(ai); };
            creators["steamrigger focus target"] = [](PlayerbotAI* ai) { return new SteamriggerFocusTargetAction(ai); };
            creators["enable warlord kalithresh fight strategy"] = [](PlayerbotAI* ai) { return new WarlordKalithreshEnableFightStrategyAction(ai); };
            creators["disable warlord kalithresh fight strategy"] = [](PlayerbotAI* ai) { return new WarlordKalithreshDisableFightStrategyAction(ai); };
            creators["attack active distiller"] = [](PlayerbotAI* ai) { return new KalithreshAttackActiveDistillerAction(ai); };
            creators["stop casting at reflected kalithresh"] = [](PlayerbotAI* ai) { return new KalithreshStopReflectedCastAction(ai); };
            creators["kalithresh tank boss"] = [](PlayerbotAI* ai) { return new KalithreshTankBossAction(ai); };
            creators["enable high king maulgar fight strategy"] = [](PlayerbotAI* ai) { return new HighKingMaulgarEnableFightStrategyAction(ai); };
            creators["disable high king maulgar fight strategy"] = [](PlayerbotAI* ai) { return new HighKingMaulgarDisableFightStrategyAction(ai); };
            creators["high king maulgar main tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarMainTankAction(ai); };
            creators["maulgar coordinate"] = [](PlayerbotAI* ai) { return new MaulgarCoordinateAction(ai); };
            creators["enable gruul fight strategy"] = [](PlayerbotAI* ai) { return new GruulEnableFightStrategyAction(ai); };
            creators["disable gruul fight strategy"] = [](PlayerbotAI* ai) { return new GruulDisableFightStrategyAction(ai); };
            creators["gruul coordinate"] = [](PlayerbotAI* ai) { return new GruulCoordinateAction(ai); };
            creators["gruul position"] = [](PlayerbotAI* ai) { return new GruulPositionAction(ai); };
            creators["gruul heal"] = [](PlayerbotAI* ai) { return new GruulHealAction(ai); };
            creators["gruul support"] = [](PlayerbotAI* ai) { return new GruulSupportAction(ai); };
            creators["enable magtheridon fight strategy"] = [](PlayerbotAI* ai) { return new MagtheridonEnableFightStrategyAction(ai); };
            creators["disable magtheridon fight strategy"] = [](PlayerbotAI* ai) { return new MagtheridonDisableFightStrategyAction(ai); };
            creators["positions"] = [](PlayerbotAI* ai) { return new MagtheridonPositionsAction(ai); };
            creators["fishlurker"] = [](PlayerbotAI* ai) { return new FishLurkerCommandAction(ai); };
            creators["lurker fish"] = [](PlayerbotAI* ai) { return new LurkerFishAction(ai); };
            creators["magtheridon prepull position"] = [](PlayerbotAI* ai) { return new MagtheridonPrepullPositionAction(ai); };
            creators["magtheridon prepull attack"] = [](PlayerbotAI* ai) { return new MagtheridonPrepullAttackAction(ai); };
            creators["alar prepull position"] = [](PlayerbotAI* ai) { return new AlarPrepullPositionAction(ai); };
            creators["alar prepull attack"] = [](PlayerbotAI* ai) { return new AlarPrepullAttackAction(ai); };
            creators["morogrim prepull position"] = [](PlayerbotAI* ai) { return new MorogrimPrepullPositionAction(ai); };
            creators["morogrim prepull attack"] = [](PlayerbotAI* ai) { return new MorogrimPrepullAttackAction(ai); };
            creators["magtheridon cube"] = [](PlayerbotAI* ai) { return new MagtheridonCubeAction(ai); };
            creators["magtheridon position"] = [](PlayerbotAI* ai) { return new MagtheridonPositionAction(ai); };
            creators["magtheridon coordinate"] = [](PlayerbotAI* ai) { return new MagtheridonCoordinateAction(ai); };
            creators["magtheridon channeler tank"] = [](PlayerbotAI* ai) { return new MagtheridonChannelerTankAction(ai); };
            creators["magtheridon curse of tongues"] = [](PlayerbotAI* ai) { return new MagtheridonCurseAction(ai); };
            creators["magtheridon infernal cc"] = [](PlayerbotAI* ai) { return new MagtheridonInfernalAction(ai); };
            creators["magtheridon channeler position"] = [](PlayerbotAI* ai) { return new MagtheridonChannelerPositionAction(ai); };
            creators["magtheridon tank heal"] = [](PlayerbotAI* ai) { return new MagtheridonTankHealAction(ai); };
            creators["magtheridon cube heal"] = [](PlayerbotAI* ai) { return new MagtheridonCubeHealAction(ai); };
            creators["hellfire warder interrupt"] = [](PlayerbotAI* ai) { return new HellfireWarderInterruptAction(ai); };
            // SSC Tidewalker murloc packs (2026-11-29).
            creators["tidewalker taunt"] = [](PlayerbotAI* ai) { return new TidewalkerTrashAction(ai, TidewalkerTrashTrigger::Taunt, "tidewalker taunt"); };
            creators["tidewalker interrupt"] = [](PlayerbotAI* ai) { return new TidewalkerTrashAction(ai, TidewalkerTrashTrigger::Interrupt, "tidewalker interrupt"); };
            creators["tidewalker purge"] = [](PlayerbotAI* ai) { return new TidewalkerTrashAction(ai, TidewalkerTrashTrigger::Purge, "tidewalker purge"); };
            creators["tidewalker tranq shot"] = [](PlayerbotAI* ai) { return new TidewalkerTrashAction(ai, TidewalkerTrashTrigger::TranqShot, "tidewalker tranq shot"); };
            creators["coilfang witch nova"] = [](PlayerbotAI* ai) { return new CoilfangWitchNovaAction(ai); };
            creators["hellfire warder focus"] = [](PlayerbotAI* ai) { return new HellfireWarderFocusAction(ai); };
            creators["hellfire warder stage"] = [](PlayerbotAI* ai) { return new HellfireWarderStageAction(ai); };
            creators["hellfire warder rain escape"] = [](PlayerbotAI* ai) { return new HellfireWarderRainAction(ai); };
            creators["underbog colossus aoe escape"] = [](PlayerbotAI* ai) { return new UnderbogColossusAoeAction(ai); };
            creators["tempest keep trash spacing"] = [](PlayerbotAI* ai) { return new TempestKeepTrashSpacingAction(ai); };
            creators["crucible outer ring"] = [](PlayerbotAI* ai) { return new CrucibleRingAction(ai); };
            creators["tempest keep mind control"] = [](PlayerbotAI* ai) { return new TempestKeepMindControlAction(ai); };
            creators["tempest keep power up stop"] = [](PlayerbotAI* ai) { return new TempestKeepPowerUpStopAction(ai); };
            creators["tempest keep tank wall"] = [](PlayerbotAI* ai) { return new TempestKeepTankWallAction(ai); };
            creators["tempest keep hatchling pickup"] = [](PlayerbotAI* ai) { return new TempestKeepHatchlingPickupAction(ai); };
            creators["maulgar position"] = [](PlayerbotAI* ai) { return new MaulgarPositionAction(ai); };
            creators["maulgar support"] = [](PlayerbotAI* ai) { return new MaulgarSupportAction(ai); };
            creators["maulgar prepare"] = [](PlayerbotAI* ai) { return new MaulgarPreparationAction(ai); };
            creators["maulgar heal"] = [](PlayerbotAI* ai) { return new MaulgarHealAction(ai); };
            creators["maulgar demon"] = [](PlayerbotAI* ai) { return new MaulgarDemonAction(ai); };
            creators["high king maulgar blindeye tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarBlindeyeTankAction(ai); };
            creators["high king maulgar olm tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarOlmTankAction(ai); };
            creators["high king maulgar krosh mage tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarKroshMageTankAction(ai); };
            creators["high king maulgar kiggler moonkin tank"] = [](PlayerbotAI* ai) { return new HighKingMaulgarKigglerMoonkinTankAction(ai); };
            creators["high king maulgar dps priority"] = [](PlayerbotAI* ai) { return new HighKingMaulgarDpsPriorityAction(ai); };
            creators["high king maulgar avoid whirlwind"] = [](PlayerbotAI* ai) { return new HighKingMaulgarAvoidWhirlwindAction(ai); };
            creators["high king maulgar avoid krosh"] = [](PlayerbotAI* ai) { return new HighKingMaulgarAvoidKroshAction(ai); };
            creators["high king maulgar banish fel stalker"] = [](PlayerbotAI* ai) { return new HighKingMaulgarBanishFelStalkerAction(ai); };
            creators["enable mogor fight strategy"] = [](PlayerbotAI* ai) { return new MogorEnableFightStrategyAction(ai); };
            creators["disable mogor fight strategy"] = [](PlayerbotAI* ai) { return new MogorDisableFightStrategyAction(ai); };
            creators["mogor move out of chain lightning"] = [](PlayerbotAI* ai) { return new MogorMoveOutOfChainLightningAction(ai); };
            creators["enable shattered halls strategy"] = [](PlayerbotAI* ai) { return new ShatteredHallsEnableDungeonStrategyAction(ai); };
            creators["disable shattered halls strategy"] = [](PlayerbotAI* ai) { return new ShatteredHallsDisableDungeonStrategyAction(ai); };
            creators["nethekurse escape shadow fissure"] = [](PlayerbotAI* ai) { return new NethekurseEscapeShadowFissureAction(ai); };
            creators["enable nethekurse fight strategy"] = [](PlayerbotAI* ai) { return new NethekurseEnableFightStrategyAction(ai); };
            creators["disable nethekurse fight strategy"] = [](PlayerbotAI* ai) { return new NethekurseDisableFightStrategyAction(ai); };
            creators["nethekurse escape dark spin"] = [](PlayerbotAI* ai) { return new NethekurseEscapeDarkSpinAction(ai); };
            creators["enable omrogg fight strategy"] = [](PlayerbotAI* ai) { return new OmroggEnableFightStrategyAction(ai); };
            creators["disable omrogg fight strategy"] = [](PlayerbotAI* ai) { return new OmroggDisableFightStrategyAction(ai); };
            creators["omrogg escape burning maul"] = [](PlayerbotAI* ai) { return new OmroggEscapeBurningMaulAction(ai); };
            creators["enable kargath fight strategy"] = [](PlayerbotAI* ai) { return new KargathEnableFightStrategyAction(ai); };
            creators["disable kargath fight strategy"] = [](PlayerbotAI* ai) { return new KargathDisableFightStrategyAction(ai); };
            creators["kargath escape blade dance"] = [](PlayerbotAI* ai) { return new KargathEscapeBladeDanceAction(ai); };
            creators["kargath hold arena"] = [](PlayerbotAI* ai) { return new KargathPositionAction(ai); };
            creators["kargath focus target"] = [](PlayerbotAI* ai) { return new KargathFocusAction(ai); };
            creators["kargath pause dps"] = [](PlayerbotAI* ai) { return new KargathPauseDpsAction(ai); };
            creators["kargath reach cc"] = [](PlayerbotAI* ai) { return new KargathReachCcAction(ai); };

            // Dungeon Boss Actions
            creators["enable onyxia fight strategy"] = [](PlayerbotAI* ai) { return new OnyxiaEnableFightStrategyAction(ai); };
            creators["disable onyxia fight strategy"] = [](PlayerbotAI* ai) { return new OnyxiaDisableFightStrategyAction(ai); };

            creators["enable magmadar fight strategy"] = [](PlayerbotAI* ai) { return new MagmadarEnableFightStrategyAction(ai); };
            creators["disable magmadar fight strategy"] = [](PlayerbotAI* ai) { return new MagmadarDisableFightStrategyAction(ai); };
            creators["move away from magmadar"] = [](PlayerbotAI* ai) { return new MagmadarMoveAwayAction(ai); };

            creators["move away from hazard"] = [](PlayerbotAI* ai) { return new MoveAwayFromHazard(ai); };
            creators["move to mc rune"] = [](PlayerbotAI* ai) { return new MoveToMCRuneAction(ai); };
            creators["douse mc rune aqual"] = [](PlayerbotAI* ai) { return new DouseMCRuneActionAqual(ai); };
            creators["douse mc rune eternal"] = [](PlayerbotAI* ai) { return new DouseMCRuneActionEternal(ai); };

            creators["move to suppression device"] = [](PlayerbotAI* ai) { return new MoveToSuppressionDeviceAction(ai); };
            creators["stealth for suppression device"] = [](PlayerbotAI* ai) { return new StealthForSuppressionDeviceAction(ai); };
            creators["disarm suppression device"] = [](PlayerbotAI* ai) { return new DisarmSuppressionDeviceAction(ai); };

            creators["enable netherspite fight strategy"] = [](PlayerbotAI* ai) { return new NetherspiteEnableFightStrategyAction(ai); };
            creators["disable netherspite fight strategy"] = [](PlayerbotAI* ai) { return new NetherspiteDisableFightStrategyAction(ai); };
            creators["netherspite move"] = [](PlayerbotAI* ai) { return new NetherspiteMoveAction(ai); };
            creators["netherspite coordinate"] = [](PlayerbotAI* ai) { return new NetherspiteCoordinateAction(ai); };
            creators["move away from void zone"] = [](PlayerbotAI* ai) { return new VoidZoneMoveAwayAction(ai); };

            creators["enable prince malchezaar fight strategy"] = [](PlayerbotAI* ai) { return new PrinceMalchezaarEnableFightStrategyAction(ai); };
            creators["prince move"] = [](PlayerbotAI* ai) { return new PrinceMoveAction(ai); };
            creators["prince coordinate"] = [](PlayerbotAI* ai) { return new PrinceCoordinateAction(ai); };
            creators["prince heal"] = [](PlayerbotAI* ai) { return new PrinceHealAction(ai); };
            creators["prince dispel"] = [](PlayerbotAI* ai) { return new PrinceDispelAction(ai); };
            creators["prince defensive"] = [](PlayerbotAI* ai) { return new PrinceDefensiveAction(ai); };
            creators["prince burst"] = [](PlayerbotAI* ai) { return new PrinceBurstAction(ai); };
            creators["disable prince malchezaar fight strategy"] = [](PlayerbotAI* ai) { return new PrinceMalchezaarDisableFightStrategyAction(ai); };
            creators["move away from netherspite infernal"] = [](PlayerbotAI* ai) { return new NetherspiteInfernalMoveAwayAction(ai); };

            creators["enable four horseman fight strategy"] = [](PlayerbotAI* ai) { return new FourHorsemanEnableFightStrategyAction(ai); };
            creators["disable four horseman fight strategy"] = [](PlayerbotAI* ai) { return new FourHorsemanDisableFightStrategyAction(ai); };

            creators["enable nethermancer sepethrea fight strategy"] = [](PlayerbotAI* ai) { return new NethermancerSepethreaEnableFightStrategyAction(ai); };
            creators["disable nethermancer sepethrea fight strategy"] = [](PlayerbotAI* ai) { return new NethermancerSepethreaDisableFightStrategyAction(ai); };
            creators["move away from raging flames"] = [](PlayerbotAI* ai) { return new RagingFlamesMoveAwayAction(ai); };
            creators["enable pathaleon the calculator fight strategy"] = [](PlayerbotAI* ai) { return new PathaleonEnableFightStrategyAction(ai); };
            creators["disable pathaleon the calculator fight strategy"] = [](PlayerbotAI* ai) { return new PathaleonDisableFightStrategyAction(ai); };
            creators["move away from pathaleon explosion"] = [](PlayerbotAI* ai) { return new PathaleonExplosionEscapeAction(ai); };
            creators["move to pathaleon distance"] = [](PlayerbotAI* ai) { return new PathaleonDistanceAction(ai); };
            creators["sepethrea focus boss"] = [](PlayerbotAI* ai) { return new SepethreaFocusBossAction(ai); };
            creators["sepethrea instant damage"] = [](PlayerbotAI* ai) { return new SepethreaInstantDamageAction(ai); };
            creators["sepethrea healer support"] = [](PlayerbotAI* ai) { return new SepethreaHealerSupportAction(ai); };

            creators["move away from specific creatures"] = [](PlayerbotAI* ai) { return new MoveAwayFromSpecificCreatures(ai, 15); };

#ifdef GenerateBotTests
            creators["test"] = [](PlayerbotAI* ai) { return new TestAction(ai); };
#endif
        }    
    };
};
