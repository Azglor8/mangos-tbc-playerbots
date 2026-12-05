#pragma once

#include "DungeonTriggers.h"

namespace ai
{
    class ShatteredHallsEnterDungeonTrigger : public EnterDungeonTrigger
    {
    public:
        ShatteredHallsEnterDungeonTrigger(PlayerbotAI* ai);
    };

    class ShatteredHallsLeaveDungeonTrigger : public LeaveDungeonTrigger
    {
    public:
        ShatteredHallsLeaveDungeonTrigger(PlayerbotAI* ai);
    };

    // Nethekurse: Lesser/Wild Shadow Fissure ground hazard. Fires when the bot
    // stands inside one or was already damaged by one, whichever is recognized
    // first. Applies to every role.
    class NethekurseShadowFissureTrigger : public Trigger
    {
    public:
        NethekurseShadowFissureTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class NethekurseStartFightTrigger : public StartBossFightTrigger
    {
    public:
        NethekurseStartFightTrigger(PlayerbotAI* ai);
    };

    class NethekurseEndFightTrigger : public EndBossFightTrigger
    {
    public:
        NethekurseEndFightTrigger(PlayerbotAI* ai);
    };

    // Nethekurse: Dark Spin channel hits everyone around him.
    class NethekurseDarkSpinTrigger : public Trigger
    {
    public:
        NethekurseDarkSpinTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class OmroggStartFightTrigger : public StartBossFightTrigger
    {
    public:
        OmroggStartFightTrigger(PlayerbotAI* ai);
    };

    class OmroggEndFightTrigger : public EndBossFightTrigger
    {
    public:
        OmroggEndFightTrigger(PlayerbotAI* ai);
    };

    // O'mrogg: Burning Maul is followed by an immediate Blast Wave. The tank
    // stays on the boss; everybody else moves out.
    class OmroggBurningMaulTrigger : public Trigger
    {
    public:
        OmroggBurningMaulTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class KargathStartFightTrigger : public StartBossFightTrigger
    {
    public:
        KargathStartFightTrigger(PlayerbotAI* ai);
    };

    class KargathEndFightTrigger : public EndBossFightTrigger
    {
    public:
        KargathEndFightTrigger(PlayerbotAI* ai);
    };

    // Kargath: while Blade Dancing he charges random targets whirling at each.
    class KargathBladeDanceTrigger : public Trigger
    {
    public:
        KargathBladeDanceTrigger(PlayerbotAI* ai);
        bool IsActive() override;
    };

    class KargathPositionTrigger : public Trigger
    {
    public:
        KargathPositionTrigger(PlayerbotAI* ai) : Trigger(ai, "kargath position", 1) {}
        bool IsActive() override;
    };

    class KargathArenaViolationTrigger : public Trigger
    {
    public:
        KargathArenaViolationTrigger(PlayerbotAI* ai) : Trigger(ai, "kargath arena violation", 1) {}
        bool IsActive() override;
    };

    class KargathFocusTrigger : public Trigger
    {
    public:
        KargathFocusTrigger(PlayerbotAI* ai) : Trigger(ai, "kargath target", 1) {}
        bool IsActive() override;
    };

    class KargathDpsThreatTrigger : public Trigger
    {
    public:
        KargathDpsThreatTrigger(PlayerbotAI* ai) : Trigger(ai, "kargath dps threat", 1) {}
        bool IsActive() override;
    };
}
