#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Pure Hydross the Unstable rules (no server types) so they compile in
// contrib/tests/HydrossPolicyChecks.cpp. Values verified 2026-11-14 against
// boss_hydross_the_unstable.cpp, creature_spell_list 2121601-2121603,
// tbcmangos.creature (map 548) and spell_template. See
// Server_Commands/Hydross_Raid_Strategy.md.
namespace ai { namespace HydrossPolicy
{
    // Hydross Cleansing Field Helper (21934, guid 5480280) carries the area aura
    // Cleansing Field 37935 (EffectRadiusIndex 9 = 20 yd; script SWITCH_RADIUS 20).
    // Hydross gaining the aura turns him Clean (frost); losing it turns him
    // Corrupt (nature). The area check (WorldObject::_IsWithinDist) adds both
    // combat reaches: Hydross 5 + Cleansing Field Helper 21934 3, so the real
    // switch line is 28 yd from the centre (2026-12-02: he stood at 25 yd for
    // 75 s without changing; he changes at 30-33 yd in every trace).
    constexpr float FIELD_X = -239.715f, FIELD_Y = -366.440f, FIELD_Z = -0.745f;
    constexpr float FIELD_RADIUS = 20.0f;
    constexpr float BOSS_REACH = 5.0f, HELPER_REACH = 3.0f;
    constexpr float FIELD_EDGE = FIELD_RADIUS + BOSS_REACH + HELPER_REACH;
    // Where the tanks hold him, with margin on both sides of the line.
    constexpr float CLEAN_HOLD = 12.0f;     // Clean form stays inside this
    constexpr float CORRUPT_HOLD = 32.0f;   // Corrupt form stays outside this
    // Anchors on the corrupt bearing (from the field centre). He stops about
    // 6 yd short of the tank he follows, so the tank stands 10 yd past the line.
    constexpr float CORRUPT_ANCHOR = 42.0f; // nature tank waits / holds here
    constexpr float CORRUPT_DRAG = 38.0f;   // frost tank drags him to here
    constexpr float CORRUPT_DRAG_MAX = 48.0f;   // walks further out while he stays inside
    constexpr float DRAG_STEP = 6.0f;
    // A drag that has not changed him by then no longer freezes the raid's damage.
    constexpr uint32_t DRAG_LIMIT_MS = 20000;
    constexpr float CLEAN_ANCHOR = -3.0f;   // frost tank: 3 yd past the centre, far side
    constexpr float CLEAN_DRAG = 0.0f;      // nature tank drags him to the centre
    // 2026-12-02 (21:25 pull): the incoming tank meets him at the line during a stage and drag.
    // From Clean home (3 yd past the centre, far side) the warrior had to walk 28 yd after the
    // change at 21:27:24 before its melee-range Taunt reached him. Draegrian and Oberek took
    // him first. The meet spots are 8 yd past the line on the new form's side, on the drag line.
    // He changes about 26 yd out and stops by the dragger, a few yards from the meet spot.
    constexpr float CLEAN_MEET = FIELD_EDGE - 8.0f;    // 20: frost tank before a change to Clean
    constexpr float CORRUPT_MEET = FIELD_EDGE + 8.0f;  // 36: nature tank before a change to Corrupt
    constexpr float ANCHOR_TOLERANCE = 4.0f;
    // Corrupt anchor search: the line out must stay on the platform floor.
    constexpr float FLOOR_TOLERANCE = 3.5f;
    constexpr int BEARING_STEPS = 24;

    // Hydross 21216, spawns 22035 (Pure, frost-immune) / 22036 (Tainted, nature-immune).
    constexpr uint32_t NPC_HYDROSS = 21216, NPC_PURE_SPAWN = 22035, NPC_TAINTED_SPAWN = 22036;
    constexpr uint32_t SPELL_CORRUPTION = 37961;   // aura while Corrupt (transform)
    constexpr uint32_t SPELL_WATER_TOMB = 38235;   // every 7 s, random non-tank, 5 yd stun
    constexpr uint32_t SPELL_VILE_SLUDGE = 38246;
    constexpr uint32_t SPELL_BERSERK = 27680;      // 10 min
    constexpr uint32_t SPELL_CLEANSING_FIELD = 37935;

    // Marks: whole raid (100 yd), one new tier every 15 s after a form starts.
    constexpr uint32_t MARK_HYDROSS[6] = { 38215, 38216, 38217, 38218, 38231, 40584 };
    constexpr uint32_t MARK_CORRUPTION[6] = { 38219, 38220, 38221, 38222, 38230, 40583 };
    constexpr int MARK_PERCENT[6] = { 10, 25, 50, 100, 250, 500 };
    constexpr uint32_t MARK_INTERVAL_MS = 15000;
    // Swap at 100% (tier 4, 60 s); the 250% tier lands at 75 s.
    constexpr int SWAP_TIER = 4;
    // From 50% (tier 3) the next tank is at its anchor before the drag.
    constexpr int STAGE_TIER = 3;

    // Water Tomb: EffectRadiusIndex 8 = 5 yd around the target. The Wowhead
    // guide asks for 8 yd spacing; support keeps 9 yd, melee 6 yd round the boss.
    constexpr float TOMB_RADIUS = 5.0f;
    constexpr float SUPPORT_SPACING_TRIGGER = 7.5f, SUPPORT_SPACING = 9.0f;
    constexpr float MELEE_SPACING_TRIGGER = 5.5f, MELEE_SPACING = 6.5f;
    constexpr float SUPPORT_INNER_TRIGGER = 9.0f, SUPPORT_INNER = 12.0f;
    constexpr float SUPPORT_OUTER_TRIGGER = 32.0f, SUPPORT_OUTER = 27.0f;
    constexpr float HEAL_RANGE = 36.0f;

    // Threat reset at every form change: DPS waits for the new tank.
    constexpr uint32_t SECURE_MS = 3000;        // new tank holds him this long first
    constexpr uint32_t PICKUP_LIMIT_MS = 20000; // after this the pickup rules end
    constexpr float THREAT_CAP = 0.90f;
    // 2026-12-02: opening throttle. Nobody but the tank hits him for the first
    // seconds of the pull, and every form starts with a lower threat cap.
    constexpr uint32_t OPENING_HOLD_MS = 8000, OPENING_CAP_MS = 15000;
    constexpr float OPENING_THREAT_CAP = 0.70f;
    constexpr float HEAL_PICKUP_HP = 50.0f;     // non-tank heals during the pickup only below this

    enum class Form { Clean, Corrupt };
    enum class Step { Hold, Stage, Drag, Pickup };

    inline char const* StepName(Step s)
    {
        switch (s)
        {
            case Step::Stage: return "stage";
            case Step::Drag: return "drag";
            case Step::Pickup: return "pickup";
            default: return "hold";
        }
    }

    // 1..6 for a mark of this form, 0 otherwise.
    inline int MarkTier(uint32_t spellId, Form form)
    {
        uint32_t const* marks = form == Form::Clean ? MARK_HYDROSS : MARK_CORRUPTION;
        for (int i = 0; i < 6; ++i)
            if (marks[i] == spellId) return i + 1;
        return 0;
    }

    // Tier expected from the time spent in this form (marks at 15/30/45/60/75/90 s).
    inline int TimeTier(uint32_t msInForm)
    {
        return std::min(6, int(msInForm / MARK_INTERVAL_MS));
    }

    // Corrupt from the transform aura, independent of where he stands.
    inline Form FormOf(bool hasCorruptionAura) { return hasCorruptionAura ? Form::Corrupt : Form::Clean; }

    // Marks outlive a form change (a stale 100% mark re-started the drag seconds
    // after he flipped back), so after a change only the time in form counts.
    inline int EffectiveTier(int markTier, uint32_t msInForm, bool flipSeen)
    {
        return flipSeen ? TimeTier(msInForm) : std::max(markTier, TimeTier(msInForm));
    }

    // Before 2026-12-02 (17:30 pull) the boss DPS rule was time based: OpeningHold 8 s,
    // then ThreatCapAt (70% for 15 s, then 90%). Kept for reference; no longer used.
    inline bool OpeningHold(uint32_t msInForm, bool flipSeen) { return !flipSeen && msInForm < OPENING_HOLD_MS; }
    inline float ThreatCapAt(uint32_t msInForm) { return msInForm < OPENING_CAP_MS ? OPENING_THREAT_CAP : THREAT_CAP; }
    // Now threat based (user rule, 2026-12-02): DPS hold off him until the tank he hits
    // has TANK_READY_THREAT, then stay under 80% of that tank's threat, in every form.
    constexpr float TANK_READY_THREAT = 4000.0f;
    constexpr float DPS_THREAT_CAP = 0.80f;
    inline float DpsThreatCap(float tankThreat) { return tankThreat >= TANK_READY_THREAT ? DPS_THREAT_CAP : 0.0f; }

    // Heals during the pull opening and a pickup: heal threat lands on every enemy, so
    // until the tank he hits has HEAL_READY_THREAT, only members under 50% are healed
    // (17:30:11: an Earth Shield proc, 69 threat, beat the warrior's 4).
    constexpr float HEAL_READY_THREAT = 1500.0f;
    inline bool OpeningHealAllowed(float tankThreat, bool tankHolds, float targetHp)
    {
        return (tankHolds && tankThreat >= HEAL_READY_THREAT) || targetHp < HEAL_PICKUP_HP;
    }

    // The pull is not settled until the frost tank has held him once: nobody else
    // moves up (a bot walking in takes him over the line before any threat exists).
    inline bool OpeningUnsettled(uint32_t msInForm, bool flipSeen, bool securedOnce)
    {
        return !flipSeen && !securedOnce && msInForm < OPENING_CAP_MS;
    }

    // `secured`: the tank of the current form has held him for SECURE_MS since the change.
    inline Step StepOf(int tier, uint32_t msSinceFlip, bool flipSeen, bool secured)
    {
        if (flipSeen && msSinceFlip < PICKUP_LIMIT_MS && !secured) return Step::Pickup;
        if (tier >= SWAP_TIER) return Step::Drag;
        if (tier >= STAGE_TIER) return Step::Stage;
        return Step::Hold;
    }

    // Damage that lands after the cast (DoTs, Consecration, Oil of Immolation,
    // damage totems) must be gone before the form change: a tick after the threat
    // wipe gives him to that player (2026-12-02 16:39: moonkin and warlock DoTs,
    // the old tank's Consecration). The new tank may use it during its pickup.
    constexpr uint32_t LASTING_MARGIN_MS = 3000;
    inline bool LastingDamageAllowed(Step step, bool onFormTank, uint32_t msInForm, uint32_t durationMs)
    {
        if (onFormTank && step == Step::Pickup) return true;
        if (step != Step::Hold) return false;
        return msInForm + durationMs + LASTING_MARGIN_MS <= uint32_t(SWAP_TIER) * MARK_INTERVAL_MS;
    }

    // Clean -> Corrupt drag radius for the frost tank: if he is still inside the
    // line when the tank has arrived, step further out; once he is past it, stay.
    inline float CorruptDragRadius(float tankR, float bossR)
    {
        float r = std::max(CORRUPT_DRAG, std::min(tankR, CORRUPT_DRAG_MAX));
        if (bossR < FIELD_EDGE + 2.0f && tankR >= CORRUPT_DRAG - 2.0f) r = std::min(CORRUPT_DRAG_MAX, tankR + DRAG_STEP);
        return r;
    }

    // The drag starts at tier 4 (60 s in form); past DRAG_LIMIT_MS more it is overdue.
    inline bool DragOverdue(Step step, uint32_t msInForm)
    {
        return step == Step::Drag && msInForm >= SWAP_TIER * MARK_INTERVAL_MS + DRAG_LIMIT_MS;
    }

    inline bool Secured(bool onFormTankHolds, uint32_t heldMs) { return onFormTankHolds && heldMs >= SECURE_MS; }

    // Signed distance along the corrupt bearing for each anchor.
    enum class Anchor { None, StandStill, CleanHome, CorruptHome, CleanDrag, CorruptDrag, Boss, CleanMeet, CorruptMeet };
    inline float AnchorRadius(Anchor a)
    {
        switch (a)
        {
            case Anchor::CleanHome: return CLEAN_ANCHOR;
            case Anchor::CorruptHome: return CORRUPT_ANCHOR;
            case Anchor::CleanDrag: return CLEAN_DRAG;
            case Anchor::CorruptDrag: return CORRUPT_DRAG;
            case Anchor::CleanMeet: return CLEAN_MEET;
            case Anchor::CorruptMeet: return CORRUPT_MEET;
            default: return 0.0f;
        }
    }
    inline void AnchorPoint(Anchor a, float bearing, float& x, float& y)
    {
        float const r = AnchorRadius(a);
        x = FIELD_X + std::cos(bearing) * r;
        y = FIELD_Y + std::sin(bearing) * r;
    }

    // Where an elected tank belongs. `frost` / `nature`: this bot's elected roles
    // (both with a single tank). `victimIsMe`: Hydross is attacking this bot.
    inline Anchor TankGoal(bool frost, bool nature, Form form, Step step, bool victimIsMe)
    {
        if (!frost && !nature) return Anchor::None;
        bool const onForm = form == Form::Clean ? frost : nature;
        if (onForm)
        {
            if (step == Step::Pickup) return Anchor::Boss;  // taunt / close in
            if (!victimIsMe) return Anchor::Boss;
            if (step == Step::Drag) return form == Form::Clean ? Anchor::CorruptDrag : Anchor::CleanDrag;
            return form == Form::Clean ? Anchor::CleanHome : Anchor::CorruptHome;
        }
        // Off-form tank: never walk him back over the line while he still hits us,
        // and not before the new tank has secured him (a taunt alone is lost again).
        if (victimIsMe || step == Step::Pickup) return Anchor::StandStill;
        // The next form's tank waits at its anchor: frost at the centre, nature outside.
        // During a stage or drag toward its form it waits at the meet spot by the line.
        // Previous: return frost ? Anchor::CleanHome : Anchor::CorruptHome;
        bool const changing = step == Step::Stage || step == Step::Drag;
        if (frost) return changing && form == Form::Corrupt ? Anchor::CleanMeet : Anchor::CleanHome;
        return changing && form == Form::Clean ? Anchor::CorruptMeet : Anchor::CorruptHome;
    }

    // 2026-12-02 (21:27:27): the warrior's Taunt went out in melee range but he went to Draegrian
    // and then Oberek (Taunt can be resisted against a level 73 boss; it then has a 10 s
    // cooldown). Challenging Shout came 3 s later from the generic AoE trigger. A warrior
    // picking him up whose Taunt is on cooldown uses Challenging Shout as soon as he is within
    // its 10 yd.
    constexpr float CHALLENGING_SHOUT_RANGE = 10.0f;
    inline bool ChallengingShoutPickup(bool warrior, bool tauntReady, bool shoutReady, float reachDistance)
    {
        return warrior && !tauntReady && shoutReady && reachDistance <= CHALLENGING_SHOUT_RANGE;
    }

    // The holder only walks when clearly off its anchor (hysteresis); a drag
    // always walks until the boss has changed form.
    inline bool TankNeedsMove(Anchor goal, float distanceToGoal)
    {
        if (goal == Anchor::None || goal == Anchor::StandStill || goal == Anchor::Boss) return false;
        if (goal == Anchor::CorruptDrag || goal == Anchor::CleanDrag) return distanceToGoal > 1.5f;
        return distanceToGoal > ANCHOR_TOLERANCE;
    }

    // Boss damage. `onFormTank`/`offFormTank` are exclusive unless one tank does both.
    inline bool BossDamageAllowed(bool healer, bool onFormTank, bool offFormTank, Step step)
    {
        if (healer) return false;
        if (onFormTank) return true;
        if (offFormTank) return false;
        return step == Step::Hold || step == Step::Stage;
    }

    inline bool ThreatReady(float own, float pet, float tank, bool tankHolds, float cap = THREAT_CAP)
    {
        return tankHolds && std::isfinite(own) && std::isfinite(pet) && std::isfinite(tank) &&
            tank > 0.0f && own < tank * cap && pet < tank * cap;
    }

    // During an unsecured pickup every heal adds threat on a boss with no threat
    // table: only tanks and members in danger are healed.
    inline bool PickupHealAllowed(bool targetIsTank, float targetHp)
    {
        return targetIsTank || targetHp < HEAL_PICKUP_HP;
    }

    // 2026-12-02 (20:23:09 swap, rotation review): the incoming paladin had Holy Shield
    // only 13 s after its taunt. The off-form tank may raise it while he is being dragged
    // to it (the swap is seconds away) or on add duty, never while he still hits it
    // (its block damage would be threat on him).
    inline bool OffFormHolyShieldAllowed(bool bossHitsMe, bool addDuty, Step step)
    {
        if (bossHitsMe) return false;
        return addDuty || step == Step::Drag;
    }

    // During Pickup the tank taking him spends no GCD helping others (Blessing of
    // Protection on a healer at 20:23:17): taunts and spells on itself only.
    inline bool PickupHelpAllowed(bool onFormTank, Step step, bool onSelf, bool taunt)
    {
        return !onFormTank || step != Step::Pickup || onSelf || taunt;
    }

    // He is immune to every mechanic: a spell that only stuns / disarms / snares him is a
    // wasted GCD (Hammer of Justice at 20:23:13). Spells that also deal damage still land.
    inline bool ControlOnBossAllowed(bool bossImmune, bool dealsDamage)
    {
        return !bossImmune || dealsDamage;
    }

    // 2026-12-02 (second review): heal-over-time ticks after the threat wipe give
    // him to the healer (heal threat goes to every enemy in combat), so a HoT must
    // end before the change like lasting damage. Emergencies still get one.
    constexpr float LASTING_HEAL_EMERGENCY_HP = 35.0f;
    inline bool LastingHealAllowed(Step step, uint32_t msInForm, uint32_t durationMs, float targetHp)
    {
        if (targetHp < LASTING_HEAL_EMERGENCY_HP) return true;
        if (step != Step::Hold) return false;
        return msInForm + durationMs + LASTING_MARGIN_MS <= uint32_t(SWAP_TIER) * MARK_INTERVAL_MS;
    }

    // Spare tanks. A druid's feral tree tanks and deals damage, and a warrior or
    // paladin with DPS talents fights well as DPS. A protection-talented warrior or
    // paladin keeps its tank spec (Retribution without Crusader Strike or Fury
    // without Bloodthirst is weak) and only leaves the boss to the elected tanks.
    inline bool SpareTankSwaps(bool druid, bool tankTalents) { return druid || !tankTalents; }
    // The DPS spec must come off again even when the in-memory flag was lost
    // (restart, value reset): a protection-talented bot running its DPS spec
    // without the tank spec carries the swap (2026-12-02: Bemvaen tanked nature
    // on Retribution, no Righteous Fury, after a lost restore).
    inline bool RoleNeedsRestore(bool flagged, bool tankTalents, bool runsDpsSpec, bool runsTankSpec)
    {
        return flagged || (tankTalents && runsDpsSpec && !runsTankSpec);
    }

    // Misdirection belongs to the pickups: the pull opening and the first seconds
    // after a change. Outside them it waits, so the second hunter still has it
    // for the next change (both hunters spent it on one change 2-7 s apart).
    constexpr uint32_t MISDIRECT_SWAP_MS = 12000;
    inline bool MisdirectWindow(bool opening, bool flipSeen, uint32_t msSinceFlip)
    {
        return opening || (flipSeen && msSinceFlip < MISDIRECT_SWAP_MS);
    }

    // Healers follow the change: from the stage to the end of the pickup they stand
    // in range of both tanks on the incoming tank's side, so heal threat that wins
    // him moves him the right way, not back over the line.
    inline bool HealerFollowsChange(Step step, bool opening)
    {
        return !opening && (step == Step::Stage || step == Step::Drag || step == Step::Pickup);
    }
    constexpr float HEALER_BOSS_CLEARANCE = 10.0f;
    // `toIncoming`/`toHolder`: distances to the incoming tank and the tank he hits;
    // `toBoss`: distance to him. Pickup (`incoming` holds him) only needs range.
    inline bool HealerSwapNeedsMove(float toIncoming, float toHolder, float toBoss, bool pickup)
    {
        if (toIncoming > HEAL_RANGE - 2.0f || toHolder > HEAL_RANGE - 2.0f) return true;
        if (toBoss < HEALER_BOSS_CLEARANCE - 2.0f) return true;
        return !pickup && toIncoming + 2.0f > toBoss;
    }
    inline bool HealerSwapSpotValid(float toIncoming, float toHolder, float toBoss, bool pickup)
    {
        if (toIncoming > HEAL_RANGE - 4.0f || toHolder > HEAL_RANGE - 4.0f || toBoss < HEALER_BOSS_CLEARANCE) return false;
        return pickup || toIncoming + 4.0f <= toBoss;
    }

    // 2026-12-02 (21:00:52 and 21:04:36 changes): heal aggro after the threat wipe sent him to
    // a healer on the wrong side of the line (Celsilla 41 yd out after a change to Clean, Hemo
    // 18 yd from the centre after a change to Corrupt). He walked to the healer and changed
    // straight back. Healers stand on the side of the form he is changing to (Stage / Drag) or is
    // in (Pickup, Corrupt hold), far enough that a chase stops on that side too: he stops about
    // 6 yd short of whoever he follows, and the switch line is FIELD_EDGE (28 yd).
    // Stage before a change to Corrupt: the Clean tank still holds him at the centre (Clean
    // home is 3 yd past it), so healers in its range wait on the anchor side short of the line
    // and step out during the drag. In the Corrupt hold they also stay within FAR, so the
    // walk back in for the next change stays short (21:00:40: Celsilla 71 yd, Hemo 66 yd out
    // when the stage began; Celsilla was still 41 yd out 10 s later).
    constexpr float HEALER_CLEAN_SIDE = FIELD_EDGE - 8.0f;       // 20: chased from outside he stops by 26
    constexpr float HEALER_CORRUPT_SIDE = CORRUPT_HOLD + 4.0f;   // 36: chased from inside he stops by 30
    constexpr float HEALER_CORRUPT_STAGE = FIELD_EDGE - 4.0f;    // 24
    constexpr float HEALER_CORRUPT_FAR = CORRUPT_ANCHOR + 8.0f;  // 50
    constexpr float HEALER_SIDE_SLACK = 1.0f;
    inline bool Changing(Step step) { return step == Step::Stage || step == Step::Drag; }
    inline Form HealerSideForm(Form current, Step step)
    {
        return Changing(step) ? (current == Form::Clean ? Form::Corrupt : Form::Clean) : current;
    }
    inline float HealerSideLimit(Form side, Step step)
    {
        if (side == Form::Clean) return HEALER_CLEAN_SIDE;
        return step == Step::Stage ? HEALER_CORRUPT_STAGE : HEALER_CORRUPT_SIDE;
    }
    // A healer at `fieldDist` from the centre must walk to the `side` form's side first.
    inline bool HealerSideNeedsMove(Form side, Step step, float fieldDist)
    {
        float const limit = HealerSideLimit(side, step);
        if (side == Form::Clean) return fieldDist > limit + HEALER_SIDE_SLACK;
        return fieldDist < limit - HEALER_SIDE_SLACK || fieldDist > HEALER_CORRUPT_FAR;
    }
    // How far a spot is from its side (0 = valid). The slack runs the other way, so
    // arriving never re-triggers the walk.
    inline float HealerSideShortfall(Form side, Step step, float fieldDist)
    {
        float const limit = HealerSideLimit(side, step);
        if (side == Form::Clean) return std::max(0.0f, fieldDist - (limit - HEALER_SIDE_SLACK));
        return std::max(0.0f, limit + HEALER_SIDE_SLACK - fieldDist) +
               std::max(0.0f, fieldDist - (HEALER_CORRUPT_FAR - 4.0f));
    }
    inline bool HealerSideSpotValid(Form side, Step step, float fieldDist)
    {
        return HealerSideShortfall(side, step, fieldDist) <= 0.0f;
    }
    // While it walks to its side during a stage or drag, a healer casts only emergency heals
    // (a cast stops the walk: at 21:04 Hemo moved 5 yd in 22 s, healing between every step,
    // because the move action is idle while the bot moves and a heal won the next tick).
    // `walking`: wrong side, not rooted, and a spot to walk to.
    inline bool HealerWalkHeal(Step step, bool walking, bool targetTank, float targetHp)
    {
        if (!Changing(step) || !walking) return true;
        return targetHp < LASTING_HEAL_EMERGENCY_HP || (targetTank && targetHp < 50.0f);
    }

    // 2026-12-02 (21:49 pull, the one double crossing at 21:52:05): he changed to Clean 25 yd
    // out, the frost warrior's Taunt was resisted, and he went to Oberek (shadow priest, 23 yd
    // out) just as Oberek walked to a Water Tomb spread spot 35 yd out. He followed it over the
    // line, changed to Corrupt and straight back to Clean, and 4 more spawns came out.
    // 1) A DPS/support spread spot never takes a bot toward the line from his side: in Clean
    //    no further out than max(where it stands, SUPPORT_CLEAN_LIMIT); in Corrupt no closer
    //    in than min(where it stands, SUPPORT_CORRUPT_LIMIT). He stops ~6 yd short of whoever
    //    he chases, so a chase from these limits ends on his side of FIELD_EDGE.
    constexpr float SUPPORT_CLEAN_LIMIT = FIELD_EDGE - 6.0f;    // 22
    constexpr float SUPPORT_CORRUPT_LIMIT = FIELD_EDGE + 6.0f;  // 34
    inline bool SupportSpotSideOk(Form form, float botFieldDist, float spotFieldDist)
    {
        if (form == Form::Clean) return spotFieldDist <= std::max(botFieldDist, SUPPORT_CLEAN_LIMIT);
        return spotFieldDist >= std::min(botFieldDist, SUPPORT_CORRUPT_LIMIT);
    }
    // 2) A non-tank he is hitting walks him to the tank of his form (which stands on his side)
    //    instead of to a spread spot, and stops BOSS_RUN_STOP from it.
    constexpr float BOSS_RUN_STOP = 5.0f;
    inline bool BossRunToTank(bool hunted, bool selfIsTank, bool tankAlive, float toTank)
    {
        return hunted && !selfIsTank && tankAlive && toTank > BOSS_RUN_STOP;
    }

    // DPS close in once he is held (both forms): melee to melee reach, ranged into
    // 30 yd with sight. Not during the opening, a drag or a pickup.
    constexpr float RANGED_REACH = 30.0f;
    inline bool DpsApproachNeeded(bool settled, bool melee, float toBoss, bool inMeleeReach, bool sight)
    {
        if (!settled) return false;
        return melee ? !inMeleeReach : (toBoss > RANGED_REACH || !sight);
    }

    // Seed of Corruption (27243) detonates on its target for 15 yd: only when the
    // spawns are stacked on him (target within SEED_STACK_RADIUS of him and at
    // least SEED_STACK enemies there, him included). A Seed on a lone spawn is a
    // single-target DoT that cost the warlock its rotation.
    constexpr uint32_t SPELL_SEED_OF_CORRUPTION = 27243;
    constexpr float SEED_STACK_RADIUS = 10.0f;
    constexpr int SEED_STACK = 3;
    inline bool SeedAllowed(bool targetOnBoss, int enemiesStacked) { return targetOnBoss && enemiesStacked >= SEED_STACK; }

    // 2026-12-02 (19:45/19:49 pulls): adds. Spawns and Tainted Water Elementals hit the
    // healers (Hemo 31.8k, Jenusade 32.7k from Pure Spawns) while the off-form tank stood
    // idle at its anchor, and the whole ranged raid chased them. Now the tank not holding
    // him (in Hold, once he no longer hits it) collects the adds and holds them next to
    // him; a non-tank an add hits runs to that tank; warlocks AoE the stack, melee kill it,
    // other ranged stay on the boss. Pets never attack him (a Ravager was second on his
    // threat 10 s into the pull).
    constexpr uint32_t NPC_TAINTED_ELEMENTAL = 21253;
    constexpr float ADD_HOLD_DIST = 8.0f;       // the add tank holds them this far from him
    constexpr float ADD_HOLD_TRIGGER = 13.0f;   // and walks back once further than this
    constexpr float ADD_STACK_RADIUS = 12.0f;   // an add this close to him or the add tank is collected
    constexpr float ADD_RUN_TRIGGER = 7.0f;     // a non-tank an add hits runs until this close to the add tank
    inline bool AddDuty(bool offFormTank, bool opening, Step step, bool victimIsOffFormTank)
    {
        return offFormTank && !opening && step == Step::Hold && !victimIsOffFormTank;
    }
    enum class DpsFocus { Boss, Adds };
    inline DpsFocus DpsFocusOf(bool warlock, bool melee, bool collectedAdds, bool bossAllowed)
    {
        if (!collectedAdds) return DpsFocus::Boss;
        if (warlock || melee) return DpsFocus::Adds;
        return bossAllowed ? DpsFocus::Boss : DpsFocus::Adds;
    }
    // Seed on a collected add: SEED_STACK adds within SEED_STACK_RADIUS of its target.
    inline bool AddSeedAllowed(int addsStacked) { return addsStacked >= SEED_STACK; }

    // Spawn focus: lowest health first, then lowest GUID, so the raid agrees.
    inline bool SpawnBefore(float hpA, uint32_t guidA, float hpB, uint32_t guidB)
    {
        if (std::fabs(hpA - hpB) > 0.5f) return hpA < hpB;
        return guidA < guidB;
    }

    // Water Tomb spacing (Clean form only).
    inline bool SupportNeedsMove(float bossDistance, float nearestMember, bool settled)
    {
        if (nearestMember < SUPPORT_SPACING_TRIGGER) return true;
        return settled && (bossDistance < SUPPORT_INNER_TRIGGER || bossDistance > SUPPORT_OUTER_TRIGGER);
    }
    inline bool SupportSpotValid(float bossDistance, float clearance)
    {
        return bossDistance >= SUPPORT_INNER && bossDistance <= SUPPORT_OUTER && clearance >= SUPPORT_SPACING;
    }
    inline float SupportScore(float clearance, float bossDistance, float travel, bool healer)
    {
        float const preferred = healer ? 18.0f : 21.0f;
        return std::min(clearance, 12.0f) * 10.0f - std::fabs(bossDistance - preferred) - travel * 0.25f;
    }
    inline bool MeleeNeedsMove(float nearestMember) { return nearestMember < MELEE_SPACING_TRIGGER; }
    inline bool MeleeSpotWorthIt(float before, float after) { return after >= MELEE_SPACING || after >= before + 2.0f; }
    inline float MeleeRadius(float meleeReach) { return std::max(2.0f, meleeReach - 1.5f); }

    // Corrupt bearing candidate: closer to the preferred bearing wins.
    inline float AngleGap(float a, float b)
    {
        float d = std::fmod(std::fabs(a - b), 6.2831853f);
        return d > 3.14159265f ? 6.2831853f - d : d;
    }

    inline float DistanceFromField(float x, float y) { return std::hypot(x - FIELD_X, y - FIELD_Y); }
} }
