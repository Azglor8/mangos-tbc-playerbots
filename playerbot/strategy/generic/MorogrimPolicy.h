#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

// Morogrim Tidewalker (SSC 21213) pure rules, 2026-11-30. Game side: Morogrim sections of
// SerpentshrineHelpers.cpp / SerpentshrineStrategies.cpp. Checks: contrib/tests/MorogrimPolicyChecks.cpp.
//
// Pull of 2026-11-30 08:57 (wipe at 73%): wave 1 ran all 12 Lurkers onto a healer standing next
// to the north add-tank station, wave 2 dragged a Tidewalker patrol into the room, and DPS stayed
// off ten tanked murlocs for 20 s because one straggler kept the whole wave "loose".
namespace ai
{
    namespace MorogrimPolicy
    {
        // Room geometry (boss home 370.8 / -723.9). Murlocs walk down the corridor at Y -716..-707:
        // north lane from X ~250, south lane from X ~540.
        constexpr float ROOM_Y = -723.939f;
        constexpr float STATION_Y_OFFSET = 10.0f;               // corridor centre (Y ~ -714)
        // Before (2026-11-30 first pass): NORTH_MIN_X 340, SOUTH_MIN_X 414 (fixed lane mouths).
        // 11:00 pull: Morogrim was tanked at X 337, so the south station (414) stood 77 yd from the
        // boss and the raid (Jedut "wandering off"). The stations now follow the boss; only the room
        // edges clamp them.
        constexpr float NORTH_MIN_X = 317.0f, NORTH_MAX_X = 356.0f, NORTH_BOSS_OFFSET = 44.0f;
        constexpr float SOUTH_MIN_X = 0.0f, SOUTH_MAX_X = 428.0f, SOUTH_BOSS_OFFSET = 28.0f;
        // The south mouth is uphill (floor -7 against the boss at about -14).
        constexpr float STATION_MAX_RISE = 9.0f;

        // Add-tank intercept spot: west of the raid's healers (X 366-385) for the north lane and at
        // the south ramp for the south lane, so a wave meets its tank before it reaches the raid.
        inline float AddStationX(int lane, float bossX)
        {
            return lane == 0 ? std::clamp(bossX - NORTH_BOSS_OFFSET, NORTH_MIN_X, NORTH_MAX_X) :
                std::min(bossX + SOUTH_BOSS_OFFSET, SOUTH_MAX_X);
        }
        inline float AddStationY() { return ROOM_Y + STATION_Y_OFFSET; }

        // Lane of a unit that is not a Morogrim summon (a patrol pack) from where it stands now.
        inline int LaneOfPosition(float x, float bossHomeX) { return x < bossHomeX ? 0 : 1; }

        // A non-tank chased by loose murlocs walks them to its lane's add tank instead of
        // waiting for the tank to chase (Consecration / Swipe / Righteous Defense reach them there).
        constexpr float KITE_ARRIVED = 6.0f, KITE_MAX_TANK_DISTANCE = 45.0f;
        // 2026-12-03: a murloc tank standing behind Morogrim (out of the Tidal Wave cone) is the
        // destination for anyone with murloc aggro anywhere in the room; the route detours round the
        // boss's rear, so the 45 yd cap (no run "through the boss") only applies to a tank elsewhere.
        constexpr float KITE_MAX_BEHIND_DISTANCE = 75.0f;
        // Before (2026-12-03):
        // inline bool KiteToTank(bool botIsTank, int looseOnBot, bool addTankAvailable, float distanceToTank)
        // {
        //     return !botIsTank && looseOnBot > 0 && addTankAvailable &&
        //         distanceToTank > KITE_ARRIVED && distanceToTank <= KITE_MAX_TANK_DISTANCE;
        // }
        inline bool KiteToTank(bool botIsTank, int looseOnBot, bool addTankAvailable, float distanceToTank,
            bool tankBehindBoss = false)
        {
            return !botIsTank && looseOnBot > 0 && addTankAvailable && distanceToTank > KITE_ARRIVED &&
                distanceToTank <= (tankBehindBoss ? KITE_MAX_BEHIND_DISTANCE : KITE_MAX_TANK_DISTANCE);
        }

        // ---- 2026-12-03: the fight is built around "boss faces away, every add behind him" -------
        // 14:45 pull (14:51:00): Morogrim was casting Tidal Wave on the boss tank Rhenkaku when the
        // warrior's generic "protect party member" Intervene (relevance 90) charged him to a hunter in
        // the ranged stack behind the boss. Morogrim turned 180 deg mid-cast (o 5.47 -> 2.64) and the
        // wave killed the healers Jenusade and Celsilla.
        // The boss tank never leaves his front: no Intervene / Charge / Intercept, ever.
        inline bool BossTankBlockedSpell(std::string const& name)
        {
            return name == "intervene" || name == "charge" || name == "intercept" ||
                name == "feral charge" || name == "feral charge - bear";
        }
        // While he casts Tidal Wave (2 s), the unit he is hitting does not move at all: he turns
        // to his victim during the cast.
        inline bool TidalWaveFreeze(bool isBossVictim, bool castingTidalWave) { return isBossVictim && castingTidalWave; }
        // A murloc counts as gathered for the mage/warlock kill only once it stands behind the boss
        // (out of the Tidal Wave cone); only murlocs held by the boss tank itself (both murloc tanks
        // down) are exempt.
        inline bool MurlocGatheredBehind(bool inTidalWaveCone, bool heldByBossTank) { return !inTidalWaveCone || heldByBossTank; }
        // 14:45 pull (2026-12-03): Morogrim went to the murloc tank Bemvaen at the pull (14:45:42) and
        // stayed on him 202 s; the generic taunt gate refused Rhenkaku's taunt ("another_tank_holds_aggro"),
        // so every wave piled onto Bemvaen in front of the boss. The assigned boss tank takes him back
        // from anyone, tanks included (not while it is graved / controlled).
        inline bool MainTankTakesBoss(bool isMainTank, bool mainTankAvailable, bool victimIsMe, bool hasVictim)
        {
            return isMainTank && mainTankAvailable && hasVictim && !victimIsMe;
        }
        // Kite destination: of the murloc tanks behind the boss, the nearest one.
        inline bool BetterKiteTank(bool behind, float distance, bool bestBehind, float bestDistance)
        {
            if (behind != bestBehind) return behind;
            return distance < bestDistance;
        }

        // Challenging Roar / Shout radius is 10 yd; worth the cooldown from three loose murlocs.
        constexpr float AOE_TAUNT_RADIUS = 9.0f;
        constexpr int AOE_TAUNT_MIN = 3;
        inline bool AoeTauntWorth(int looseInRadius) { return looseInRadius >= AOE_TAUNT_MIN; }

        // Single-target DPS may hit a murloc as soon as that murloc is secured on a tank (victim and
        // threat), even while other murlocs of the wave are still loose. Area damage still waits for
        // the whole wave (it would splash the loose ones on healers).
        inline bool MurlocSingleTargetAllowed(bool secured, bool controlled) { return secured && !controlled; }
        // Before (2026-11-30 first pass): inline bool MurlocAreaAllowed(bool waveLoose) { return !waveLoose; }
        // 11:00 pull: one murloc on a healer blocked Blizzard / Seed on every tanked pack for 40 s.
        // Now per pack: area damage on a held murloc whose surroundings hold no loose murloc
        // (Seed of Corruption detonates in 15 yd).
        constexpr float AOE_SAFE_RADIUS = 16.0f;
        inline bool MurlocAreaAllowed(bool waveLoose, bool packSafe = false) { return !waveLoose || packSafe; }

        // DPS order while the boss is up: secured murlocs (short-lived, wave timer), then any
        // patrol mob that joined the fight, then Morogrim.
        enum class DpsPick { Murloc, Foreign, Boss };
        inline DpsPick DpsOrder(bool securedMurloc, bool foreignAdd)
        {
            return securedMurloc ? DpsPick::Murloc : foreignAdd ? DpsPick::Foreign : DpsPick::Boss;
        }

        // ---- 2026-11-30 (second pass) ------------------------------------------------------
        // Configurable add-tank spots (aiplayerbot.conf AiPlayerbot.Morogrim.*). Pickup = where the
        // lane's add tank waits for the wave; Hold = where it drags the wave once it has every murloc.
        // Before (11:20): enum SpotIndex { NORTH_PICKUP = 0, NORTH_HOLD = 1, SOUTH_PICKUP = 2, SOUTH_HOLD = 3 };
        enum SpotIndex { NORTH_PICKUP = 0, NORTH_HOLD = 1, SOUTH_PICKUP = 2, SOUTH_HOLD = 3,
            BOSS_TANK = 4, RANGED = 5, ADD_TANK = 6, SPOT_COUNT = 7 };
        inline int PickupIndex(int lane) { return lane == 0 ? NORTH_PICKUP : SOUTH_PICKUP; }
        inline int HoldIndex(int lane) { return lane == 0 ? NORTH_HOLD : SOUTH_HOLD; }
        // User GPS (.gps) of 2026-11-30, the defaults of the north lane.
        constexpr float DEFAULT_NORTH_PICKUP[3] = {313.078705f, -695.519836f, -13.158135f};
        constexpr float DEFAULT_NORTH_HOLD[3] = {328.836487f, -705.053772f, -13.158135f};

        // The ranged3 balcony is 43 yd north of room centre. Keep the original southern boundary.
        constexpr float PATH_MIN_Y = ROOM_Y - 37.0f;
        constexpr float PATH_MAX_Y = -673.0f;
        inline float OutsidePathY(float y) { return std::max(PATH_MIN_Y - y, y - PATH_MAX_Y); }

        inline unsigned GraveHealers(size_t available)
        {
            return available >= 4 ? 2 : available >= 2 ? 1 : 0;
        }

        // "x y z" or "x,y,z" (a .gps line's numbers). Empty / unparsable / outside the room = unset.
        inline bool ParseSpot(std::string const& text, float out[3])
        {
            std::string s = text;
            for (char& c : s)
                if (c == ',' || c == ';' || c == '\t') c = ' ';
            char const* p = s.c_str();
            for (int i = 0; i < 3; ++i)
            {
                char* end = nullptr;
                double const v = std::strtod(p, &end);
                if (end == p || !std::isfinite(v)) return false;
                out[i] = float(v);
                p = end;
            }
            // Config bounds include the original room and the northern ranged3 staging area.
            return out[0] > 300.0f && out[0] < 460.0f && out[1] > ROOM_Y - 40.0f && out[1] <= PATH_MAX_Y && std::abs(out[2]) < 60.0f;
        }

        // The tank drags its wave to the hold spot only once every in-room murloc of its lane is on
        // it (none loose), and only when the spot is set and further than HOLD_ARRIVED.
        constexpr float HOLD_ARRIVED = 4.0f;
        inline bool MoveToHold(bool holdSet, int laneInRoom, int laneOnTank, float distanceToHold)
        {
            return holdSet && laneInRoom > 0 && laneOnTank == laneInRoom && distanceToHold > HOLD_ARRIVED;
        }

        // Watery Grave Explosion (37852) on release: measured 2026-11-30 at 0-9 yd hit, 10+ yd missed
        // (spell radius from the DBC at runtime; this is the fallback).
        constexpr float GRAVE_SPLASH_FALLBACK = 10.0f;
        inline float GraveAvoidRadius(float splashRadius, float margin)
        {
            return (splashRadius > 0.0f ? splashRadius : GRAVE_SPLASH_FALLBACK) + std::max(0.0f, margin);
        }
        // Move off a graved ally (always) or, for ranged/healers, off a grave landing spot (graves
        // only run above 25%; the boss's own tank never moves for it).
        inline bool GraveAvoid(bool enabled, bool mainTank, bool retreat, bool support,
            float nearestGravedAlly, float nearestGraveSpot, float radius)
        {
            if (!enabled || mainTank || retreat) return false;
            if (nearestGravedAlly < radius) return true;
            return support && nearestGraveSpot < radius;
        }

        // ---- 2026-11-30 (third pass): murloc damage split ----------------------------------------
        // Only warlocks and mages (Seed / Blizzard / Arcane Explosion and single target) kill the
        // murlocs; every other DPS stays on Morogrim. Class ids as in SharedDefines (MAGE 8, WARLOCK 9).
        constexpr int CLASS_ID_MAGE = 8, CLASS_ID_WARLOCK = 9, CLASS_ID_HUNTER = 3, CLASS_ID_SHAMAN = 7;
        inline bool MurlocKillerClass(int cls) { return cls == CLASS_ID_MAGE || cls == CLASS_ID_WARLOCK; }
        // Shamans (Magma Totem) and hunters (Explosive Trap) run to a held pack, drop once per wave
        // and return to the boss.
        inline bool PackDropClass(int cls) { return cls == CLASS_ID_SHAMAN || cls == CLASS_ID_HUNTER; }
        constexpr float PACK_RADIUS = 8.0f;        // Magma Totem Fire Nova pulse radius
        constexpr float PACK_LOOSE_RADIUS = 12.0f; // no loose murloc this close to the drop point
        constexpr int PACK_MIN = 3;
        constexpr float DROP_RANGE = 3.5f;         // trap / totem go down at the bot's feet
        constexpr unsigned DROP_COOLDOWN_MS = 40000; // one drop per wave (Earthquake every 50 s)
        constexpr float DROP_MAX_TRAVEL = 45.0f;
        inline bool PackDropReady(bool classOk, int heldNearTank, int looseNearTank, unsigned msSinceLastDrop,
            bool neverDropped, float distanceToPack)
        {
            return classOk && heldNearTank >= PACK_MIN && looseNearTank == 0 &&
                (neverDropped || msSinceLastDrop >= DROP_COOLDOWN_MS) && distanceToPack <= DROP_MAX_TRAVEL;
        }

        // ---- 2026-11-30 (11:20) fixed layout: tank2 / ranged2 / protpaladin2 ---------------------
        // 11:09 pull: DPS opened 6 s after the pull, Shothiwzo took aggro and died, and every ranged
        // re-ran its Tidal Wave ring around the turning boss ("running around").
        // Before (11:40 review): BOSS_SPOT_RADIUS 8 and the tank walked to the spot itself, which left
        // Morogrim north of it on the murloc tank's spot. BossTankSpot is where *Morogrim* stands:
        // the tank drags to DRAG_SOUTH_OFFSET south of it and he follows onto it.
        constexpr float BOSS_SPOT_RADIUS = 5.0f;   // boss further than this from BossTankSpot: drag him
        constexpr float DRAG_SOUTH_OFFSET = 4.0f;
        // 2026-11-30 (20:47 review): druid boss tank stands ESE (-25 deg) of BossTankSpot so
        // Tidal Wave points clear of all four Watery Grave return paths and the tank clears Grave #2.
        constexpr float TANK_FACE_ANGLE = -0.4363323f;
        constexpr float TANK_FACE_COS = 0.9063078f;
        constexpr float TANK_FACE_SIN = -0.4226183f;
        constexpr float TANK_FACE_TOLERANCE = 0.45f;
        inline void BossTankDragSpot(float bossSpotX, float bossSpotY, float& dragX, float& dragY)
        {
            dragX = bossSpotX + DRAG_SOUTH_OFFSET * TANK_FACE_COS;
            dragY = bossSpotY + DRAG_SOUTH_OFFSET * TANK_FACE_SIN;
        }
        constexpr float STACK_RADIUS = 4.0f;       // ranged / healers / waiting melee stack this close
        constexpr float COLLECTOR_HOLD = 3.0f;     // murloc tank returns when further from its spot
        constexpr float COLLECTOR_REACH = 8.0f;    // murloc tank never chases past this from its spot
        constexpr float ROUNDER_BRING = 4.0f;      // second add tank stops this close to the murloc tank
        // Inside the north approach where the first wave bent toward the raid at 14:53.
        constexpr float NORTH_INTERCEPT_X = 348.0f, NORTH_INTERCEPT_Y = -694.0f;
        constexpr float NORTH_BYPASS_X = 343.0f;
        constexpr float TANK_HEAL_STACK_OFFSET_X = 4.0f, TANK_HEAL_STACK_RADIUS = 5.0f;
        constexpr float ADD_THREAT = 400.0f;
        constexpr float MURLOC_SEED_THREAT = 1200.0f;
        inline bool MurlocSeedReady(int securedWithSeedThreat, bool packSafe)
        {
            return securedWithSeedThreat >= PACK_MIN && packSafe;
        }
        inline bool InTidalWaveCone(float bossX, float bossY, float bossFacing, float px, float py, float halfArc, float range)
        {
            return std::hypot(px - bossX, py - bossY) < range &&
                std::abs(std::remainder(std::atan2(py - bossY, px - bossX) - bossFacing, 2.0f * 3.14159265358979323846f)) < halfArc;
        }

        // DPS on Morogrim start once the boss tank has held him for startMs and he is at the boss
        // spot. After a later aggro loss (taunt back) half the delay is enough and the spot is ignored.
        // Before (11:40 review): time only, counted from the pull. 11:40 pull: the gate opened 5 s in,
        // 3 s of it spent dragging, with one Lacerate of threat; Earth Shock took aggro at once.
        // Now heldMs counts from the boss reaching his spot and the tank also needs startThreat.
        inline bool DpsStartOpen(bool tankHolds, unsigned heldMs, unsigned startMs, bool bossAtSpot, bool openedBefore,
            float tankThreat = 1.0e9f, float startThreat = 0.0f)
        {
            if (!tankHolds) return false;
            return openedBefore ? heldMs >= startMs / 2 : heldMs >= startMs && bossAtSpot && tankThreat >= startThreat;
        }

        // For the first OPENING_MS after the gate opens, a DPS keeps its boss threat under this share
        // of the boss tank's (the generic cap is 90%): one crit/Earth Shock must not take aggro.
        constexpr unsigned OPENING_MS = 15000;
        constexpr float OPENING_THREAT_CAP = 0.5f;
        inline bool OpeningThreatOk(unsigned msSinceOpen, float own, float tank)
        {
            return msSinceOpen >= OPENING_MS || own < tank * OPENING_THREAT_CAP;
        }

        // Healers do not top anyone off before the DPS start (heal threat lands on Morogrim; 11:40
        // pull: Jenusade's opening Healing Wave pulled him after Mahpussissu died).
        constexpr float OPENING_HEAL_PCT = 60.0f;
        inline bool OpeningHealAllowed(bool dpsEverOpened, float healthPct) { return dpsEverOpened || healthPct < OPENING_HEAL_PCT; }

        // The rounder standing on the murloc tank counts as holding (11:40 pull: Jedut kept 10-15
        // murlocs on himself at Bemvaen through Swipe threat, so "held by the paladin" never came and
        // nobody killed them). It keeps hitting them (Swipe) so DPS threat cannot peel them off it.
        constexpr float ROUNDER_AT_COLLECTOR = 6.0f;
        inline bool RounderAtCollector(float distance) { return distance <= ROUNDER_AT_COLLECTOR; }

        enum class RounderPlan { Intercept, Chase, Bring, Idle };
        inline bool RounderCanRescue(bool delivered, bool incoming, bool north, bool northPassedStation)
        {
            return delivered || (north ? northPassedStation : !incoming);
        }

        inline RounderPlan Rounder(bool incoming, bool rescue, bool returning, bool delivered, bool hasPickup,
            float distanceToCollector)
        {
            if (distanceToCollector > ROUNDER_BRING && (returning || (!delivered && hasPickup)))
                return RounderPlan::Bring;
            if (rescue) return RounderPlan::Chase;
            if (incoming && !delivered) return RounderPlan::Intercept;
            return RounderPlan::Idle;
        }

        // Where a non-tank stands with the layout set: healers on the murloc tank while a wave is
        // alive, everyone else (and healers between waves) on the ranged spot. Melee only until the
        // boss DPS gate opens, then they melee Morogrim.
        enum class StackSpot { None, Ranged, Collector };
        inline StackSpot StackFor(bool healer, bool ranged, bool waveAlive, bool collectorSet, bool dpsOpen)
        {
            if (healer) return waveAlive && collectorSet ? StackSpot::Collector : StackSpot::Ranged;
            if (ranged) return StackSpot::Ranged;
            return dpsOpen ? StackSpot::None : StackSpot::Ranged;
        }

        // ---- 2026-11-30: pre-pull staging ("positions" / "pull" / "positions cancel") -------------
        // Bots walk to their layout spots before the pull and hold there; "pull" sends a hunter
        // (Misdirection on the boss tank) or the boss tank (Faerie Fire (Feral)) at Morogrim so he
        // runs straight onto BossTankSpot (no drag: the 11:40 drag cost the bear its opening rage).
        constexpr unsigned PREPULL_MAX_MS = 600000;     // staging holds 10 min at most
        constexpr unsigned PULL_WINDOW_MS = 30000;      // the puller has this long to start the fight
        constexpr unsigned PREPULL_RETRY_MS = 2000;
        constexpr unsigned COMMAND_DEDUPE_MS = 3000;    // one raid-chat command reaches every bot
        constexpr float PREPULL_ARRIVED = 2.5f;
        constexpr float HUNTER_PULL_RANGE = 32.0f;      // Arcane Shot 35 yd
        constexpr float TANK_PULL_RANGE = 27.0f;        // Faerie Fire (Feral) 30 yd
        constexpr float BOSS_HOME_X = 370.829f, BOSS_HOME_Y = -723.939f;

        inline bool PrepullHolds(bool armed, bool hasSpot, unsigned sinceIssuedMs, bool inCombat, bool pulled, unsigned sincePullMs)
        {
            if (!armed || !hasSpot || inCombat || sinceIssuedMs >= PREPULL_MAX_MS) return false;
            return !pulled || sincePullMs < PULL_WINDOW_MS;
        }

        // Pull spot: on the line from Morogrim towards the raid, `range` yards from him.
        inline void PullSpot(float bossX, float bossY, float towardX, float towardY, float range, float& x, float& y)
        {
            float const dx = towardX - bossX, dy = towardY - bossY;
            float const length = std::sqrt(dx * dx + dy * dy);
            if (length < 0.1f) { x = bossX + range; y = bossY; return; }
            float const r = std::min(range, length);
            x = bossX + dx / length * r;
            y = bossY + dy / length * r;
        }

        // PullSpot stops at a nearer marker. Staging must instead extend a point inside aggro.
        inline bool StandOutsideAggro(float bossX, float bossY, float safeRange, float& x, float& y)
        {
            float const dx = x - bossX, dy = y - bossY;
            float const distance = std::hypot(dx, dy);
            if (distance >= safeRange) return false;
            x = bossX + (distance > 0.01f ? dx / distance : 0.0f) * safeRange;
            y = bossY + (distance > 0.01f ? dy / distance : 1.0f) * safeRange;
            return true;
        }

        enum class PullStep { Wait, Walk, Misdirect, Shoot };
        inline PullStep NextPullStep(bool atSpot, bool hunter, bool misdirectUsable, bool misdirectActive)
        {
            if (!atSpot) return PullStep::Walk;
            if (hunter && misdirectUsable && !misdirectActive) return PullStep::Misdirect;
            return PullStep::Shoot;
        }

        // Wave opener (collector paladin): in the 2-3 GCDs after spawn, re-cast an already-maintained
        // threat-generating Greater Blessing while loose murlocs have no tank threat, yielding to
        // Consecration in 8 yd radius and skipping below 30% mana.
        constexpr unsigned WAVE_BLESS_OPENER_MAX_MS = 5000;
        constexpr unsigned WAVE_BLESS_OPENER_MAX_CASTS = 2;
        constexpr float WAVE_BLESS_OPENER_MIN_MANA_PCT = 30.0f;
        constexpr float WAVE_BLESS_OPENER_THREAT_CAP = 25.0f;
        inline bool WaveBlessOpenerAllowed(bool isCollector, unsigned msSinceWaveSpawn, unsigned castsThisWave,
            float manaPct, bool hasUntaggedLooseMurloc, bool consecrationReadyInRadius)
        {
            return isCollector && !consecrationReadyInRadius && hasUntaggedLooseMurloc &&
                msSinceWaveSpawn < WAVE_BLESS_OPENER_MAX_MS &&
                castsThisWave < WAVE_BLESS_OPENER_MAX_CASTS &&
                manaPct >= WAVE_BLESS_OPENER_MIN_MANA_PCT;
        }

        // Healer hold: for ~2 s after wave spawn, skip non-emergency heals on murloc victims (>= 50%)
        // so the collector's Greater Blessing threat lead holds; the 80% rule starts after the hold.
        constexpr unsigned WAVE_HEALER_HOLD_MS = 2000;
        constexpr float WAVE_HEALER_HOLD_EMERGENCY_PCT = 50.0f;
        inline bool InWaveHealerHold(unsigned msSinceWaveSpawn)
        {
            return msSinceWaveSpawn < WAVE_HEALER_HOLD_MS;
        }

        // While a wave is loose, healers still heal a player a murloc is hitting once it drops
        // below this (2026-11-30: Draegrian, Celsilla and Knumocke died under murlocs).
        constexpr float MURLOC_VICTIM_HEAL_PCT = 80.0f;
        inline bool HealMurlocVictim(bool hitByMurloc, float healthPct, unsigned msSinceWaveSpawn = WAVE_HEALER_HOLD_MS)
        {
            return hitByMurloc && healthPct < (InWaveHealerHold(msSinceWaveSpawn) ? WAVE_HEALER_HOLD_EMERGENCY_PCT : MURLOC_VICTIM_HEAL_PCT);
        }
    }
}
