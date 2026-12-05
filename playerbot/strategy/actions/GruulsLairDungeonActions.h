#pragma once

#include "AttackAction.h"
#include "ChangeStrategyAction.h"
#include "GenericSpellActions.h"

namespace ai
{
    class GruulEnableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        GruulEnableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai,"enable gruul fight strategy","+gruul") {}
        bool Execute(Event&) override;
    };
    class GruulDisableFightStrategyAction : public ChangeAllStrategyAction
    {
    public:
        GruulDisableFightStrategyAction(PlayerbotAI* ai) : ChangeAllStrategyAction(ai,"disable gruul fight strategy","-gruul") {}
        bool Execute(Event&) override;
    };
    class GruulPositionAction : public MovementAction
    {
    public:
        GruulPositionAction(PlayerbotAI* ai) : MovementAction(ai,"gruul position") { SetDuration(250); }
        bool Execute(Event&) override;
        bool isUseful() override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    class GruulCoordinateAction : public AttackAction
    {
    public:
        GruulCoordinateAction(PlayerbotAI* ai) : AttackAction(ai,"gruul coordinate") {}
        bool Execute(Event&) override;
        bool isUseful() override;
        Unit* GetTarget() override;
        bool isPossible() override { return true; }
        bool isUsefulWhenStunned() override { return true; }
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    class GruulHealAction : public CastSpellAction
    {
    public:
        GruulHealAction(PlayerbotAI* ai) : CastSpellAction(ai,"flash heal") { name="gruul heal"; }
        bool isUseful() override;
        Unit* GetTarget() override;
        NextAction** getPrerequisites() override { return nullptr; }
    private:
        ObjectGuid recipient;
    };
    class GruulSupportAction : public CastSpellAction
    {
    public:
        GruulSupportAction(PlayerbotAI* ai) : CastSpellAction(ai,"barkskin") { name="gruul support"; }
        bool isUseful() override;
        bool isPossible() override;
        bool Execute(Event&) override;
        Unit* GetTarget() override;
        NextAction** getPrerequisites() override { return nullptr; }
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    private:
        ObjectGuid recipient;
        bool urgent = false;
    };
    class GruulsLairEnableDungeonStrategyAction : public ChangeAllStrategyAction
    {
      public:
        GruulsLairEnableDungeonStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable gruul's lair strategy", "+gruul's lair")
        {
        }
    };

    class GruulsLairDisableDungeonStrategyAction : public ChangeAllStrategyAction
    {
      public:
        GruulsLairDisableDungeonStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable gruul's lair strategy", "-gruul's lair")
        {
        }
    };

    class HighKingMaulgarEnableFightStrategyAction : public ChangeAllStrategyAction
    {
      public:
        HighKingMaulgarEnableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "enable high king maulgar fight strategy", "+high king maulgar")
        {
        }
        bool Execute(Event& event) override;
    };

    class HighKingMaulgarDisableFightStrategyAction : public ChangeAllStrategyAction
    {
      public:
        HighKingMaulgarDisableFightStrategyAction(PlayerbotAI* ai)
            : ChangeAllStrategyAction(ai, "disable high king maulgar fight strategy", "-high king maulgar")
        {
        }
        bool Execute(Event& event) override;
    };

    class MaulgarPreparationAction : public Action
    {
      public:
        MaulgarPreparationAction(PlayerbotAI* ai) : Action(ai, "maulgar prepare") {}
        bool isUseful() override;
        bool Execute(Event&) override;
    };
    class MaulgarPositionAction : public MovementAction
    {
      public:
        MaulgarPositionAction(PlayerbotAI* ai) : MovementAction(ai, "maulgar position") {}
        bool isUseful() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
    };
    class MaulgarCoordinateAction : public AttackAction
    {
      public:
        MaulgarCoordinateAction(PlayerbotAI* ai) : AttackAction(ai, "maulgar coordinate") {}
        bool isUseful() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
        bool isPossible() override { return true; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }
    };
    class MaulgarSupportAction : public CastSpellAction
    {
      public:
        MaulgarSupportAction(PlayerbotAI* ai) : CastSpellAction(ai, "maulgar support") {}
        bool Execute(Event&) override;
        Unit* GetTarget() override;
        bool isUseful() override;
        bool isPossible() override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }

      protected:
        std::string GetReachActionName() override { return ""; }
        ObjectGuid supportTarget;
    };
    class MaulgarHealAction : public CastSpellAction
    {
      public:
        MaulgarHealAction(PlayerbotAI* ai) : CastSpellAction(ai, "maulgar heal") {}
        bool Execute(Event&) override;
        Unit* GetTarget() override;
        bool isUseful() override;
        bool isPossible() override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override { return false; }
        ActionThreatType getThreatType() override { return ActionThreatType::ACTION_THREAT_NONE; }

      protected:
        std::string GetReachActionName() override { return ""; }
        ObjectGuid healTarget;
    };
    class MaulgarDemonAction : public Action
    {
      public:
        MaulgarDemonAction(PlayerbotAI* ai) : Action(ai, "maulgar demon") {}
        bool isUseful() override;
        bool Execute(Event&) override;
        bool ShouldReactionInterruptCast() const override;
        bool ShouldReactionInterruptMovement() const override;
    };
    class HighKingMaulgarAttackTargetAction : public AttackAction
    {
      public:
        HighKingMaulgarAttackTargetAction(PlayerbotAI* ai, std::string name, uint32 targetEntry, float x = 0.0f,
                                          float y = 0.0f, float z = 0.0f);
        bool Execute(Event& event) override;

      protected:
        uint32 targetEntry;
        float positionX;
        float positionY;
        float positionZ;
    };

    class HighKingMaulgarMainTankAction : public HighKingMaulgarAttackTargetAction
    {
      public:
        HighKingMaulgarMainTankAction(PlayerbotAI* ai);
    };

    class HighKingMaulgarBlindeyeTankAction : public HighKingMaulgarAttackTargetAction
    {
      public:
        HighKingMaulgarBlindeyeTankAction(PlayerbotAI* ai);
    };

    class HighKingMaulgarOlmTankAction : public HighKingMaulgarAttackTargetAction
    {
      public:
        HighKingMaulgarOlmTankAction(PlayerbotAI* ai);
    };

    class HighKingMaulgarKroshMageTankAction : public HighKingMaulgarAttackTargetAction
    {
      public:
        HighKingMaulgarKroshMageTankAction(PlayerbotAI* ai);
        bool Execute(Event& event) override;
    };

    class HighKingMaulgarKigglerMoonkinTankAction : public HighKingMaulgarAttackTargetAction
    {
      public:
        HighKingMaulgarKigglerMoonkinTankAction(PlayerbotAI* ai);
        bool Execute(Event& event) override;
    };

    class HighKingMaulgarDpsPriorityAction : public AttackAction
    {
      public:
        HighKingMaulgarDpsPriorityAction(PlayerbotAI* ai) : AttackAction(ai, "high king maulgar dps priority") {}
        bool Execute(Event& event) override;
    };

    class HighKingMaulgarAvoidWhirlwindAction : public MovementAction
    {
      public:
        HighKingMaulgarAvoidWhirlwindAction(PlayerbotAI* ai) : MovementAction(ai, "high king maulgar avoid whirlwind")
        {
        }
        bool Execute(Event& event) override;
    };

    class HighKingMaulgarAvoidKroshAction : public MovementAction
    {
      public:
        HighKingMaulgarAvoidKroshAction(PlayerbotAI* ai) : MovementAction(ai, "high king maulgar avoid krosh") {}
        bool Execute(Event& event) override;
    };

    class HighKingMaulgarBanishFelStalkerAction : public Action
    {
      public:
        HighKingMaulgarBanishFelStalkerAction(PlayerbotAI* ai) : Action(ai, "high king maulgar banish fel stalker") {}
        bool Execute(Event& event) override;
    };
} // namespace ai
