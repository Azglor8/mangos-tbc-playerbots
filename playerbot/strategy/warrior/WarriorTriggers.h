#pragma once
#include "playerbot/strategy/triggers/GenericTriggers.h"

namespace ai
{
    // 2026-12-02 (Hydross 21:25 pull): Rhenkaku swapped to Battle Stance out of combat after
    // the trash, came back to the boss with no rage (a stance change drops rage) and opened
    // with Defensive Stance, two shouts and Shield Slam 6 s in. Tank warriors stay defensive.
    // Previous: BUFF_TRIGGER(BattleStanceTrigger, "battle stance");
    class BattleStanceTrigger : public BuffTrigger
    {
    public:
        BattleStanceTrigger(PlayerbotAI* ai) : BuffTrigger(ai, "battle stance") {}
        bool IsActive() override { return !ai->IsTank(bot) && BuffTrigger::IsActive(); }
    };
    BUFF_TRIGGER(DefensiveStanceTrigger, "defensive stance");
    BUFF_TRIGGER(BerserkerStanceTrigger, "berserker stance");
    BUFF_TRIGGER(ShieldBlockTrigger, "shield block");
    // Tank shouts spend rage that Shield Slam (20), Revenge (5) and Devastate (15) need for
    // threat: a tank shouts only with spare rage (same 2026-12-02 opener).
    constexpr uint8 TANK_SHOUT_MIN_RAGE = 40;
    inline bool TankShoutAllowed(bool tank, uint8 rage) { return !tank || rage >= TANK_SHOUT_MIN_RAGE; }
    BUFF_TRIGGER_A(CommandingShoutTrigger, "commanding shout");
    // Own Rend only: the custom Bloodsurge proc comes from the warrior's own Rend ticks,
    // so another warrior's Rend on the target must not suppress ours.
    class RendDebuffTrigger : public DebuffTrigger
    {
    public:
        RendDebuffTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "rend", 1, true) {}
    };
    DEBUFF_TRIGGER(DisarmDebuffTrigger, "disarm");
    DEBUFF_TRIGGER_A(SunderArmorDebuffTrigger, "sunder armor");
    // Previous: DEBUFF_TRIGGER(DemoralizingShoutDebuffTrigger, "demoralizing shout");
    class DemoralizingShoutDebuffTrigger : public DebuffTrigger
    {
    public:
        DemoralizingShoutDebuffTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "demoralizing shout") {}
        bool IsActive() override
        {
            return TankShoutAllowed(ai->IsTank(bot), AI_VALUE2(uint8, "rage", "self target")) && DebuffTrigger::IsActive();
        }
    };
#ifdef MANGOSBOT_ONE
    // Mortal Strike is a rotational attack, even when another warrior already
    // supplies the healing debuff or the target has reached its debuff limit.
    // Previous: DEBUFF_TRIGGER(MortalStrikeDebuffTrigger, "mortal strike");
    CAN_CAST_TRIGGER(MortalStrikeDebuffTrigger, "mortal strike");
#else
    DEBUFF_TRIGGER(MortalStrikeDebuffTrigger, "mortal strike");
#endif
    DEBUFF_ENEMY_TRIGGER(RendDebuffOnAttackerTrigger, "rend");
    CAN_CAST_TRIGGER(DevastateAvailableTrigger, "devastate");
    CAN_CAST_TRIGGER(RevengeAvailableTrigger, "revenge");
    CAN_CAST_TRIGGER(OverpowerAvailableTrigger, "overpower");
    BUFF_TRIGGER(RampageAvailableTrigger, "rampage");
    BUFF_TRIGGER_A(BloodrageBuffTrigger, "bloodrage");
    CAN_CAST_TRIGGER(VictoryRushTrigger, "victory rush");
    HAS_AURA_TRIGGER(SwordAndBoardTrigger, "sword and board");
    SNARE_TRIGGER(ConcussionBlowTrigger, "concussion blow");
    SNARE_TRIGGER(HamstringTrigger, "hamstring");
    SNARE_TRIGGER(MockingBlowTrigger, "mocking blow");
    SNARE_TRIGGER(ThunderClapSnareTrigger, "thunder clap");
#ifdef MANGOSBOT_ONE
    // 2026-12-02: Thunder Clap only with 2+ enemies inside its 8 yd radius. On a single
    // boss the tank spends the GCD on threat (Shield Slam / Revenge / Devastate) instead.
    // Previous: DEBUFF_TRIGGER(ThunderClapTrigger, "thunder clap");
    class ThunderClapTrigger : public DebuffTrigger
    {
    public:
        ThunderClapTrigger(PlayerbotAI* ai) : DebuffTrigger(ai, "thunder clap") {}
        bool IsActive() override;
    };
#else
    DEBUFF_TRIGGER(ThunderClapTrigger, "thunder clap");
#endif
    SNARE_TRIGGER(TauntSnareTrigger, "taunt");
    SNARE_TRIGGER(InterceptSnareTrigger, "intercept");
    CD_TRIGGER(InterceptCanCastTrigger, "intercept");
    SNARE_TRIGGER(ShockwaveSnareTrigger, "shockwave");
    DEBUFF_TRIGGER(ShockwaveTrigger, "shockwave");
    BOOST_TRIGGER(DeathWishTrigger, "death wish");
    BOOST_TRIGGER(RecklessnessTrigger, "recklessness");
    INTERRUPT_HEALER_TRIGGER(ShieldBashInterruptEnemyHealerSpellTrigger, "shield bash");
    INTERRUPT_TRIGGER(ShieldBashInterruptSpellTrigger, "shield bash");
    INTERRUPT_HEALER_TRIGGER(PummelInterruptEnemyHealerSpellTrigger, "pummel");
    INTERRUPT_TRIGGER(PummelInterruptSpellTrigger, "pummel");
    INTERRUPT_HEALER_TRIGGER(InterceptInterruptEnemyHealerSpellTrigger, "intercept");
    INTERRUPT_TRIGGER(InterceptInterruptSpellTrigger, "intercept");
    DEFLECT_TRIGGER(SpellReflectionTrigger, "spell reflection");
    HAS_AURA_TRIGGER(SuddenDeathTrigger, "sudden death");
#ifdef MANGOSBOT_ONE
    // TBC custom baseline Bloodsurge: the proc aura is spell 28605 (named "Wyatt Test"), so it cannot be
    // matched by name; ask the core for the proc state instead.
    class SlamInstantTrigger : public Trigger
    {
    public:
        SlamInstantTrigger(PlayerbotAI* ai) : Trigger(ai, "instant slam") {}
        bool IsActive() override { return bot->HasBaselineBloodsurge(); }
    };
#else
    HAS_AURA_TRIGGER(SlamInstantTrigger, "slam!");
#endif
    HAS_AURA_TRIGGER(TasteForBloodTrigger, "taste for blood");

    class BattleShoutTrigger : public Trigger
    {
    public:
        BattleShoutTrigger(PlayerbotAI* ai) : Trigger(ai, "battle shout") {}

        bool IsActive() override
        {
            uint32 comShout = AI_VALUE2(uint32, "spell id", "commanding shout");
            uint32 batShout = AI_VALUE2(uint32, "spell id", "battle shout");
            if (!batShout)
                return false;

            if (comShout && bot->HasSpell(comShout))
                return !ai->HasAura("battle shout", bot) && !ai->HasMyAura("commanding shout", bot);

            if (bot->HasSpell(batShout))
                return !ai->HasAura("battle shout", bot);

            return false;
        }
    };

    class BerserkerRageBuffTrigger : public TargetOfFearCastTrigger
    {
    public:
        BerserkerRageBuffTrigger(PlayerbotAI* ai) : TargetOfFearCastTrigger(ai) {}
        bool IsActive() override
        {
            // Check for spell cooldown
            uint32 spellid = AI_VALUE2(uint32, "spell id", "berserker rage");
            if (spellid && bot->IsSpellReady(spellid))
            {
                return TargetOfFearCastTrigger::IsActive();
            }

            return false;
        }
    };

    class SweepingStrikesTrigger : public SpellCanBeCastedTrigger
    {
    public:
        SweepingStrikesTrigger(PlayerbotAI* ai) : SpellCanBeCastedTrigger(ai, "sweeping strikes") {}
        bool IsActive() override
        {
            return SpellCanBeCastedTrigger::IsActive();
        }
    };

    class BloodthirstTrigger : public SpellCanBeCastedTrigger
    {
    public:
        BloodthirstTrigger(PlayerbotAI* ai) : SpellCanBeCastedTrigger(ai, "bloodthirst") {}
        bool IsActive() override
        {
#ifdef MANGOSBOT_ZERO
            return SpellCanBeCastedTrigger::IsActive() && (AI_VALUE2(uint8, "health", "current target") > 20 || ai->IsTank(bot));
#elif MANGOSBOT_ONE
            return SpellCanBeCastedTrigger::IsActive()
                && (AI_VALUE2(uint8, "health", "current target") > 20 || AI_VALUE2(uint8, "rage", "self target") >= 40);
#else
            return SpellCanBeCastedTrigger::IsActive();
#endif

        }
    };

    class WhirlwindTrigger : public SpellCanBeCastedTrigger
    {
    public:
        WhirlwindTrigger(PlayerbotAI* ai) : SpellCanBeCastedTrigger(ai, "whirlwind") {}
        bool IsActive() override
        {
#ifdef MANGOSBOT_TWO
            return SpellCanBeCastedTrigger::IsActive();
#else
            return SpellCanBeCastedTrigger::IsActive() && AI_VALUE2(uint8, "health", "current target") > 20;
#endif
        }
    };

    // 2026-12-02 (Hydross 21:00 / 21:25 pulls): Rhenkaku cast zero Heroic Strikes and 11 Cleaves.
    // Heroic Strike needed 45 rage at ACTION_NORMAL + 2, while WarriorAoeStrategy cast Cleave
    // at ACTION_HIGH + 3 on "melee light aoe" (2 enemies anywhere in range, spawns included).
    // On a boss a Cleave that reaches a second enemy splits rage and threat, and near Hydross it
    // pulls loose spawns onto the holder.
    // Tank rules:
    //   - Heroic Strike is the rage dump: 45 rage, or 35 while Shield Slam is on cooldown.
    //   - Cleave needs 2+ enemies in melee reach that are hitting the tank, needs the same rage,
    //     and never goes out while the tank's target is a boss (holding him or picking him up).
    //   - Cleave sits below Heroic Strike (ProtectionWarriorAoeStrategy, "tank cleave").
    // Non-tanks keep the old Cleave rule ("cleave" = the previous "melee light aoe" trigger).
    constexpr uint8 TANK_HEROIC_STRIKE_RAGE = 45, TANK_HEROIC_STRIKE_RAGE_NO_SLAM = 35;
    inline uint8 TankHeroicStrikeRage(bool shieldSlamReady)
    {
        return shieldSlamReady ? TANK_HEROIC_STRIKE_RAGE : TANK_HEROIC_STRIKE_RAGE_NO_SLAM;
    }
    inline bool TankCleaveAllowed(bool targetIsBoss, uint32 tankedInReach, uint8 rage, uint8 dumpRage)
    {
        return !targetIsBoss && tankedInReach >= 2 && rage >= dumpRage;
    }
    // Is Shield Slam (highest learned rank) off cooldown? Not learned counts as not ready.
    inline bool ShieldSlamReady(PlayerbotAI* ai, Player* bot)
    {
        uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", "shield slam")->Get();
        return id && bot->HasSpell(id) && bot->IsSpellReady(id);
    }

    class CleaveTrigger : public RangedLightAoeTrigger
    {
    public:
        CleaveTrigger(PlayerbotAI* ai) : RangedLightAoeTrigger(ai) {}
        bool IsActive() override { return !ai->IsTank(bot) && RangedLightAoeTrigger::IsActive(); }
    };

    class TankCleaveTrigger : public SpellCanBeCastedTrigger
    {
    public:
        TankCleaveTrigger(PlayerbotAI* ai) : SpellCanBeCastedTrigger(ai, "cleave") {}
        bool IsActive() override
        {
            if (!ai->IsTank(bot)) return false;
            Unit* target = AI_VALUE(Unit*, "current target");
            if (!target) return false;
            bool const boss = target->GetTypeId() == TYPEID_UNIT && static_cast<Creature*>(target)->IsWorldBoss();
            uint32 tanked = 0;
            for (ObjectGuid const& guid : AI_VALUE(std::list<ObjectGuid>, "attackers"))
            {
                Unit* unit = ai->GetUnit(guid);
                if (unit && unit->IsAlive() && unit->GetVictim() == bot && bot->CanReachWithMeleeAttack(unit))
                    ++tanked;
            }
            return TankCleaveAllowed(boss, tanked, AI_VALUE2(uint8, "rage", "self target"),
                TankHeroicStrikeRage(ShieldSlamReady(ai, bot))) && SpellCanBeCastedTrigger::IsActive();
        }
    };

    // A tank's full Sunder stack is refreshed by Devastate at high priority only when less
    // than this is left on it (Sunder lasts 30 s); otherwise Devastate is the filler.
    constexpr int TANK_SUNDER_REFRESH_MS = 8000;

    class HeroicStrikeTrigger : public SpellCanBeCastedTrigger
    {
    public:
        HeroicStrikeTrigger(PlayerbotAI* ai) : SpellCanBeCastedTrigger(ai, "heroic strike") {}
        bool IsActive() override
        {
            // 2026-12-02: Heroic Strike waits for the next swing and has no global cooldown
            // (the engine wakes after the react delay). Already queued: do not queue it again,
            // or it would win every tick over the Devastate filler until the swing lands.
            if (bot->GetCurrentSpell(CURRENT_MELEE_SPELL))
                return false;
#ifdef MANGOSBOT_TWO
            return SpellCanBeCastedTrigger::IsActive();
#else
            bool hasTalents = bot->HasSpell(12294) || bot->HasSpell(21551) || bot->HasSpell(21552) || bot->HasSpell(21553) || bot->HasSpell(25248) || bot->HasSpell(30330) || bot->HasSpell(23881) || bot->HasSpell(23892) || bot->HasSpell(23893) || bot->HasSpell(23894) || bot->HasSpell(25251) || bot->HasSpell(30335);
#ifdef MANGOSBOT_ONE
            // 2026-12-02: a tank keeps rage for Shield Slam (20) / Revenge / Devastate (15);
            // Heroic Strike is only its rage dump above 45 (was 15), 35 while Shield Slam
            // is on cooldown (second review: zero Heroic Strikes in two pulls).
            // Previous: uint8 const minRage = hasTalents ? 61 : (ai->IsTank(bot) ? 45 : 15);
            uint8 const minRage = hasTalents ? 61 : (ai->IsTank(bot) ? TankHeroicStrikeRage(ShieldSlamReady(ai, bot)) : 15);
            if (AI_VALUE2(uint8, "rage", "self target") >= minRage)
#else
            if ((hasTalents && AI_VALUE2(uint8, "rage", "self target") > 60) || (!hasTalents && AI_VALUE2(uint8, "rage", "self target") >= 15))
#endif
            {
                return SpellCanBeCastedTrigger::IsActive()
                    && (AI_VALUE2(uint8, "health", "current target") > 20 || ai->IsTank(bot));
            }
            return false;
#endif
        }
    };

    class SlamTrigger : public SpellCanBeCastedTrigger
    {
    public:
        SlamTrigger(PlayerbotAI* ai) : SpellCanBeCastedTrigger(ai, "slam") {}
    };
}
