#pragma once
#include "DungeonActions.h"
#include "ChangeStrategyAction.h"
#include "playerbot/strategy/generic/BossCombatStay.h"
#include "UseItemAction.h"
#include "AttackAction.h"
#include "GenericSpellActions.h"
#include "playerbot/strategy/generic/ArcaneWatchmanPolicy.h"

namespace ai
{
    // 2026-11-28: also suspends a pre-pull combat `stay` (BossCombatStay.h).
    class AranEnableFightStrategyAction : public BossFightEnableStrategyAction
    {
    public:
        AranEnableFightStrategyAction(PlayerbotAI* ai) : BossFightEnableStrategyAction(ai, "enable aran fight strategy", "+aran", "aran") {}
    };
    class AranDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        AranDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable aran fight strategy", "-aran") {}
        bool Execute(Event& event) override;
    };
    class AranCoordinateAction : public AttackAction
    {
    public:
        AranCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "aran coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    class AranMoveAction : public MovementAction
    {
    public:
        AranMoveAction(PlayerbotAI* ai, bool routinePosition = false) : MovementAction(ai, routinePosition ? "aran position" : "aran move"), routine(routinePosition) {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool isPossible() override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    private:
        bool routine;
    };
    class AranInterruptAction : public CastSpellAction
    {
    public:
        AranInterruptAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_WARRIOR ? "pummel" :
            ai->GetBot()->getClass() == CLASS_ROGUE ? "kick" :
            ai->GetBot()->getClass() == CLASS_SHAMAN ? "earth shock" :
            ai->GetBot()->getClass() == CLASS_MAGE ? "counterspell" : "silencing shot") { name = "aran interrupt"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        // Elected while nuking: the reaction cancels the damage cast first.
        bool ShouldReactionInterruptCast() const override;
        NextAction** getPrerequisites() override { return nullptr; }
    };
    // Ice Block / Divine Shield / Cloak of Shadows for a bot the Explosion will hit.
    class AranImmunityAction : public CastSpellAction
    {
    public:
        AranImmunityAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_PALADIN ? "divine shield" :
            ai->GetBot()->getClass() == CLASS_ROGUE ? "cloak of shadows" : "ice block") { name = "aran immunity"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool ShouldReactionInterruptCast() const override { return true; }
        NextAction** getPrerequisites() override { return nullptr; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    // Power Word: Shield / Fire Ward before the post-drink Pyroblast.
    class AranBraceAction : public CastSpellAction
    {
    public:
        AranBraceAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_MAGE ? "fire ward" : "power word: shield") { name = "aran brace"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        bool Execute(Event& event) override;
        NextAction** getPrerequisites() override { return nullptr; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    class AranBanishAction : public CastSpellAction
    {
    public:
        AranBanishAction(PlayerbotAI* ai) : CastSpellAction(ai, "banish") { name = "aran banish"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
    };
    class AranDispelAction : public CastSpellAction
    {
    public:
        AranDispelAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_PRIEST ? "dispel magic" : "cleanse") { name = "aran dispel"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    // 2026-11-28: also suspends a pre-pull combat `stay` (BossCombatStay.h).
    class IllhoofEnableFightStrategyAction : public BossFightEnableStrategyAction
    {
    public:
        IllhoofEnableFightStrategyAction(PlayerbotAI* ai) : BossFightEnableStrategyAction(ai, "enable ilhoof fight strategy", "+ilhoof", "ilhoof") {}
    };
    class IllhoofDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        IllhoofDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable ilhoof fight strategy", "-ilhoof") {}
        bool Execute(Event& event) override;
    };
    class IllhoofCoordinateAction : public AttackAction
    {
    public:
        IllhoofCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "ilhoof coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    class IllhoofPositionAction : public MovementAction
    {
    public:
        IllhoofPositionAction(PlayerbotAI* ai) : MovementAction(ai, "ilhoof position") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };
    class IllhoofDotAction : public CastSpellAction
    {
    public:
        IllhoofDotAction(PlayerbotAI* ai, std::string spell) : CastSpellAction(ai, spell) { name = "ilhoof " + spell; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
    };
    class IllhoofImpAoeAction : public CastSpellAction
    {
    public:
        IllhoofImpAoeAction(PlayerbotAI* ai) : CastSpellAction(ai, ai->GetBot()->getClass() == CLASS_MAGE ? "blizzard" : "seed of corruption")
        { name = "ilhoof " + GetSpellName(); }
        Unit* GetTarget() override;
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event& event) override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_AOE; }
        NextAction** getPrerequisites() override { return nullptr; }
    };
    class IllhoofConsecrationAction : public CastSpellAction
    {
    public:
        IllhoofConsecrationAction(PlayerbotAI* ai) : CastSpellAction(ai, "consecration") { name = "ilhoof consecration"; }
        Unit* GetTarget() override { return bot; }
        bool isUseful() override;
        bool Execute(Event& event) override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
        NextAction** getPrerequisites() override { return nullptr; }
    };
    class IllhoofChainSpellAction : public CastSpellAction
    {
    public:
        IllhoofChainSpellAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_PRIEST ? "smite" :
            ai->GetBot()->getClass() == CLASS_PALADIN ? "judgement" :
            ai->GetBot()->getClass() == CLASS_SHAMAN ? "lightning bolt" : "wrath") { name = "ilhoof chain damage"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
    };
    class IllhoofSacrificeHealAction : public CastHealingSpellAction
    {
    public:
        IllhoofSacrificeHealAction(PlayerbotAI* ai) : CastHealingSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_PRIEST ? "flash heal" :
            ai->GetBot()->getClass() == CLASS_PALADIN ? "flash of light" :
            ai->GetBot()->getClass() == CLASS_SHAMAN ? "lesser healing wave" : "regrowth") { name = "ilhoof sacrifice heal"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
    };
    class CuratorEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        CuratorEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable curator fight strategy", "+curator") {}
        bool Execute(Event& event) override;
    };
    class CuratorDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        CuratorDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable curator fight strategy", "-curator") {}
        bool Execute(Event& event) override;
    };
    class CuratorCoordinateAction : public AttackAction
    {
    public:
        CuratorCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "curator coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    class CuratorSpreadAction : public MovementAction
    {
    public:
        CuratorSpreadAction(PlayerbotAI* ai) : MovementAction(ai, "curator spread") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };
    class CuratorBoltSupportAction : public CastHealingSpellAction
    {
    public:
        CuratorBoltSupportAction(PlayerbotAI* ai) : CastHealingSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_PRIEST ? "flash heal" :
            ai->GetBot()->getClass() == CLASS_PALADIN ? "flash of light" :
            ai->GetBot()->getClass() == CLASS_SHAMAN ? "lesser healing wave" : "regrowth")
        { name = "curator bolt support"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
        NextAction** getPrerequisites() override { return nullptr; }
    protected:
        std::string GetReachActionName() override { return ""; }
    };

    // 2026-11-28: also suspends a pre-pull combat `stay` (BossCombatStay.h).
    class MaidenEnableFightStrategyAction : public BossFightEnableStrategyAction
    {
    public:
        MaidenEnableFightStrategyAction(PlayerbotAI* ai) : BossFightEnableStrategyAction(ai, "enable maiden fight strategy", "+maiden", "maiden") {}
    };
    class MaidenDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        MaidenDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable maiden fight strategy", "-maiden") {}
        bool Execute(Event& event) override;
    };
    class MaidenCoordinateAction : public AttackAction
    {
    public:
        MaidenCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "maiden coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    class MaidenPositionAction : public MovementAction
    {
    public:
        MaidenPositionAction(PlayerbotAI* ai) : MovementAction(ai, "maiden position") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };
    class MaidenDispelAction : public CastSpellAction
    {
    public:
        MaidenDispelAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_PRIEST ? "dispel magic" : "cleanse") { name = "maiden dispel"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    protected:
        std::string GetReachActionName() override { return ""; }
    };

    // 2026-11-28: also suspends a pre-pull combat `stay` (BossCombatStay.h).
    class NightbaneEnableFightStrategyAction : public BossFightEnableStrategyAction
    {
    public:
        NightbaneEnableFightStrategyAction(PlayerbotAI* ai) : BossFightEnableStrategyAction(ai, "enable nightbane fight strategy", "+nightbane", "nightbane") {}
    };
    class NightbaneDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        NightbaneDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable nightbane fight strategy", "-nightbane") {}
        bool Execute(Event& event) override;
    };
    class NightbaneCoordinateAction : public AttackAction
    {
    public:
        NightbaneCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "nightbane coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptMovement() const override { return false; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    // "nightbane move" escapes Charred Earth / Rain of Bones (reaction, interrupts casts);
    // "nightbane position" is the throttled flank/air-camp placement.
    class NightbaneMoveAction : public MovementAction
    {
    public:
        NightbaneMoveAction(PlayerbotAI* ai, bool routinePosition = false) :
            MovementAction(ai, routinePosition ? "nightbane position" : "nightbane move"), routine(routinePosition) {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    private:
        bool routine;
    };
    class NightbaneDispelAction : public CastSpellAction
    {
    public:
        NightbaneDispelAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_PRIEST ? "dispel magic" : "cleanse") { name = "nightbane dispel"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    protected:
        std::string GetReachActionName() override { return ""; }
    };
    class NightbaneFearCounterAction : public CastSpellAction
    {
    public:
        NightbaneFearCounterAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_PRIEST ? "fear ward" : "tremor totem") { name = "nightbane fear counter"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    protected:
        std::string GetReachActionName() override { return ""; }
    };

    // 2026-11-28: also suspends a pre-pull combat `stay` (BossCombatStay.h).
    class AttumenEnableFightStrategyAction : public BossFightEnableStrategyAction
    {
    public:
        AttumenEnableFightStrategyAction(PlayerbotAI* ai) : BossFightEnableStrategyAction(ai, "enable attumen fight strategy", "+attumen", "attumen") {}
    };
    class AttumenDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        AttumenDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable attumen fight strategy", "-attumen") {}
        bool Execute(Event& event) override;
    };
    class AttumenCoordinateAction : public AttackAction
    {
    public:
        AttumenCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "attumen coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    class AttumenPositionAction : public MovementAction
    {
    public:
        AttumenPositionAction(PlayerbotAI* ai) : MovementAction(ai, "attumen position") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
    };
    class AttumenDecurseAction : public CastSpellAction
    {
    public:
        AttumenDecurseAction(PlayerbotAI* ai) : CastSpellAction(ai,
            ai->GetBot()->getClass() == CLASS_MAGE ? "remove lesser curse" : "remove curse") { name = "attumen decurse"; }
        Unit* GetTarget() override;
        bool isUseful() override;
        NextAction** getPrerequisites() override { return nullptr; }
    };

    class KarazhanEnableDungeonStrategyAction : public ChangeAllStrategyAction
    {
    public:
        KarazhanEnableDungeonStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable karazhan strategy", "+karazhan") {}
    };

    class KarazhanDisableDungeonStrategyAction : public ChangeAllStrategyAction
    {
    public:
        KarazhanDisableDungeonStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable karazhan strategy", "-karazhan") {}
    };

    class NetherspiteEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        NetherspiteEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable netherspite fight strategy", "+netherspite") {}
        bool Execute(Event& event) override;
    };

    class NetherspiteDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        NetherspiteDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable netherspite fight strategy", "-netherspite") {}
        bool Execute(Event& event) override;
    };

    class NetherspiteMoveAction : public MovementAction
    {
    public:
        NetherspiteMoveAction(PlayerbotAI* ai) : MovementAction(ai, "netherspite move") {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    class NetherspiteCoordinateAction : public AttackAction
    {
    public:
        NetherspiteCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "netherspite coordinate") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class VoidZoneMoveAwayAction : public MoveAwayFromCreature
    {
    public:
        VoidZoneMoveAwayAction(PlayerbotAI* ai) : MoveAwayFromCreature(ai, "move away from void zone", 16697, 6.0f) {}
    };

    class PrinceMalchezaarEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        PrinceMalchezaarEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "enable prince malchezaar fight strategy", "+prince malchezaar") {}
        bool Execute(Event& event) override;
    };

    class PrinceMalchezaarDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        PrinceMalchezaarDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai, "disable prince malchezaar fight strategy", "-prince malchezaar") {}
        bool Execute(Event& event) override;
    };

    class PrinceMoveAction : public MovementAction
    {
    public:
        PrinceMoveAction(PlayerbotAI* ai) : MovementAction(ai, "prince move") {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    class PrinceCoordinateAction : public AttackAction
    {
    public:
        PrinceCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "prince coordinate") {}
        bool Execute(Event&) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    class PrinceHealAction : public CastSpellAction
    {
    public:
        PrinceHealAction(PlayerbotAI* ai) : CastSpellAction(ai, "prince heal") {}
        bool isUseful() override;
        Unit* GetTarget() override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    protected:
        std::string GetReachActionName() override { return ""; }
    };
    class PrinceDispelAction : public CastSpellAction
    {
    public:
        PrinceDispelAction(PlayerbotAI* ai) : CastSpellAction(ai, "prince dispel") {}
        bool isUseful() override;
        Unit* GetTarget() override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    protected:
        std::string GetReachActionName() override { return ""; }
    };
    class PrinceDefensiveAction : public CastSpellAction
    {
    public:
        PrinceDefensiveAction(PlayerbotAI* ai) : CastSpellAction(ai, "prince defensive") {}
        bool isUseful() override;
        Unit* GetTarget() override { return bot; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    protected:
        std::string GetReachActionName() override { return ""; }
    };
    class PrinceBurstAction : public CastSpellAction
    {
    public:
        PrinceBurstAction(PlayerbotAI* ai) : CastSpellAction(ai, "prince burst") {}
        bool isUseful() override;
        Unit* GetTarget() override { return bot; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    protected:
        std::string GetReachActionName() override { return ""; }
    };

    class NetherspiteInfernalMoveAwayAction : public MoveAwayFromCreature
    {
    public:
        NetherspiteInfernalMoveAwayAction(PlayerbotAI* ai) : MoveAwayFromCreature(ai, "move away from netherspite infernal", 17646, 21.0f) {}
    };

    class ManaWarpStunAction : public Action
    {
    public:
        ManaWarpStunAction(PlayerbotAI* ai) : Action(ai, "mana warp stun") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override { return true; }
        bool ShouldReactionInterruptMovement() const override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class SpellfilcherPositionAction : public MovementAction
    {
    public:
        SpellfilcherPositionAction(PlayerbotAI* ai) : MovementAction(ai, "spellfilcher position") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class OperaSpotlightPositionAction : public MovementAction
    {
    public:
        OperaSpotlightPositionAction(PlayerbotAI* ai) : MovementAction(ai, "opera spotlight position") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    // One planner, three jobs: escape an Overload blast, keep support spread,
    // walk the second tank away from the main tank.
    class WatchmanMoveAction : public MovementAction
    {
    public:
        WatchmanMoveAction(PlayerbotAI* ai, std::string const& name, ArcaneWatchmanPolicy::Move move) : MovementAction(ai, name), move(move) {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    private:
        ArcaneWatchmanPolicy::Move move;
    };

    class WatchmanTankAction : public AttackAction
    {
    public:
        WatchmanTankAction(PlayerbotAI* ai) : AttackAction(ai, "watchman tank") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class FleshbeastTankAction : public AttackAction
    {
    public:
        FleshbeastTankAction(PlayerbotAI* ai) : AttackAction(ai, "fleshbeast tank") {}
        bool Execute(Event& event) override;
        bool isUseful() override;
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class FleshbeastMoveAction : public MovementAction
    {
    public:
        FleshbeastMoveAction(PlayerbotAI* ai, std::string const& name, bool urgentOnly) : MovementAction(ai, name), urgentOnly(urgentOnly) {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool ShouldReactionInterruptCast() const override { return urgentOnly; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    private:
        bool urgentOnly;
    };

    class FleshbeastHealAction : public Action
    {
    public:
        FleshbeastHealAction(PlayerbotAI* ai) : Action(ai, "fleshbeast heal") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };

    class FleshbeastDefensiveAction : public Action
    {
    public:
        FleshbeastDefensiveAction(PlayerbotAI* ai) : Action(ai, "fleshbeast defensive") {}
        bool isUseful() override;
        bool Execute(Event& event) override;
        bool ShouldReactionInterruptCast() const override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
}
