
#include "playerbot/playerbot.h"
#include "DungeonStrategy.h"
#include "HellfireWarderDungeonHelpers.h"
#include "SerpentshrineHelpers.h"
#include "RaidTrashCcStrategy.h"
#include "TempestKeepTrashStrategy.h"
#include "CrucibleRingStrategy.h"
#include "CoilfangWitchTrash.h"
#include "playerbot/strategy/Multiplier.h"

using namespace ai;

namespace
{
    class WarderRainMultiplier : public Multiplier
    {
    public:
        WarderRainMultiplier(PlayerbotAI* ai) : Multiplier(ai, "hellfire warder rain") {}
        float GetValue(Action* action) override
        {
            if (!action || action->getName() == "hellfire warder rain escape") return 1.f;
            return HellfireWarder::WarderRainDanger(ai) || HellfireWarder::WarderRainMoving(ai) ? 0.f : 1.f;
        }
    };
    class UnderbogColossusAoeMultiplier : public Multiplier
    {
    public:
        UnderbogColossusAoeMultiplier(PlayerbotAI* ai) : Multiplier(ai, "underbog colossus aoe") {}
        float GetValue(Action* action) override
        {
            if (!action || action->getName() == "underbog colossus aoe escape") return 1.f;
            if ((Serpentshrine::ColossusAoeDanger(ai) && !Serpentshrine::ColossusAoeInNoRouteBackoff(ai)) ||
                Serpentshrine::ColossusAoeMoving(ai))
                return 0.f;
            if (Serpentshrine::ColossusToxicPoolBlocksAction(ai, action))
                return 0.f;
            return 1.f;
        }
    };
    void RainTrigger(std::list<TriggerNode*>& triggers)
    {
        triggers.push_back(new TriggerNode("hellfire warder rain escape",
            NextAction::array(0, new NextAction("hellfire warder rain escape", 120.f), nullptr)));
        // SSC Underbog Colossus (21251) & Rancid Mushroom (22250): Acid Spray cone, Spore Quake,
        // post-death Toxic Pool (38718), and Rancid Mushroom / Spore Cloud (38652).
        triggers.push_back(new TriggerNode("underbog colossus aoe escape",
            NextAction::array(0, new NextAction("underbog colossus aoe escape", 120.f), nullptr)));
    }
}
void DungeonStrategy::InitCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new WarderRainMultiplier(ai));
    multipliers.push_back(new UnderbogColossusAoeMultiplier(ai));
    multipliers.push_back(new RaidTrashCcControlMultiplier(ai));
    multipliers.push_back(new TempestKeepTrashLegMultiplier(ai));
    multipliers.push_back(new CoilfangWitchNovaMultiplier(ai));
}
// 2026-11-27: + Crucible outer ring (follow / loot held while the ring rule owns the bot).
// Before: void DungeonStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers) { multipliers.push_back(new WarderRainMultiplier(ai)); }
void DungeonStrategy::InitNonCombatMultipliers(std::list<Multiplier*>& multipliers)
{
    multipliers.push_back(new WarderRainMultiplier(ai));
    multipliers.push_back(new UnderbogColossusAoeMultiplier(ai));
    multipliers.push_back(new CrucibleRingMultiplier(ai));
    multipliers.push_back(new CoilfangWitchNovaMultiplier(ai));
}
void DungeonStrategy::InitReactionMultipliers(std::list<Multiplier*>& multipliers) { InitCombatMultipliers(multipliers); }

void DungeonStrategy::InitCombatTriggers(std::list<TriggerNode*>& triggers)
{
    RainTrigger(triggers);
    // SSC Coilfang Fathom-Witch pulls (2026-12-03): melee stay out of the first Shadow Novas.
    triggers.push_back(new TriggerNode("coilfang witch nova",
        NextAction::array(0, new NextAction("coilfang witch nova", 110.0f), nullptr)));
    // SSC / Tempest Keep shared raid trash auto-CC pool (2026-11-22).
    triggers.push_back(new TriggerNode("raid trash cc",
        NextAction::array(0, new NextAction("raid trash cc", ACTION_EMERGENCY + 6), nullptr)));
    // 2026-12-03: only CC'd mobs left -> tanks Skull the lowest health one and kill it.
    triggers.push_back(new TriggerNode("raid trash cc cleanup",
        NextAction::array(0, new NextAction("raid trash cc cleanup", ACTION_EMERGENCY - 1.0f), nullptr)));
    triggers.push_back(new TriggerNode("raid trash cc restore",
        NextAction::array(0, new NextAction("raid trash cc restore", ACTION_EMERGENCY), nullptr)));
    // Tempest Keep trash (2026-11-22): ranged/healers leave the Phoenix-Hawk Hatchling
    // Silence / Wing Buffet and Tempest Falconer Knockback radius. Above critical heals
    // (80): a heal started inside the radius is silenced or knocked out of its cast.
    triggers.push_back(new TriggerNode("tempest keep trash spacing",
        NextAction::array(0, new NextAction("tempest keep trash spacing", 84.0f), nullptr)));
    // Tempest Keep Priest Mind Control on Tempest-Smith (20042) while nearby Crystalcore Golems live.
    // Above emote (99) / select new target (90) / First Aid so an active cast or channel is never interrupted.
    triggers.push_back(new TriggerNode("tempest keep mind control",
        NextAction::array(0, new NextAction("tempest keep mind control", 108.0f), nullptr)));
    // Actively stun or CC Tempest-Smiths channeling Power Up (37112).
    triggers.push_back(new TriggerNode("tempest keep power up stop",
        NextAction::array(0, new NextAction("tempest keep power up stop", 102.0f), nullptr)));
    triggers.push_back(new TriggerNode("tempest keep hatchling pickup",
        NextAction::array(0, new NextAction("tempest keep hatchling pickup", 101.0f), nullptr)));
    // Drag Tempest-Smiths and Crystalcore Golems toward the nearest outer arena wall.
    triggers.push_back(new TriggerNode("tempest keep tank wall",
        NextAction::array(0, new NextAction("tempest keep tank wall", 76.0f), nullptr)));
    triggers.push_back(new TriggerNode("start gruul fight",
        NextAction::array(0,new NextAction("enable gruul fight strategy",115.f),nullptr)));
    triggers.push_back(new TriggerNode("hellfire warder interrupt",
        NextAction::array(0,new NextAction("hellfire warder interrupt",100.f),nullptr)));
    triggers.push_back(new TriggerNode("hellfire warder focus",
        NextAction::array(0,new NextAction("hellfire warder focus",70.f),nullptr)));
    triggers.push_back(new TriggerNode("hellfire warder stage",
        NextAction::array(0,new NextAction("hellfire warder stage",66.f),nullptr)));
    // SSC Tidewalker murloc packs (2026-11-29): tanks taunt Warriors that reset threat onto
    // a non-tank, interrupt Hydromancer Frostbolt, strip Rejuvenation / Lightning Shield,
    // Tranquilizing Shot on Frenzy. The helpers early-out outside map 548.
    triggers.push_back(new TriggerNode("tidewalker taunt",
        NextAction::array(0, new NextAction("tidewalker taunt", ACTION_EMERGENCY - 2.0f), nullptr)));
    triggers.push_back(new TriggerNode("tidewalker interrupt",
        NextAction::array(0, new NextAction("tidewalker interrupt", ACTION_INTERRUPT + 10.0f), nullptr)));
    triggers.push_back(new TriggerNode("tidewalker tranq shot",
        NextAction::array(0, new NextAction("tidewalker tranq shot", ACTION_DISPEL + 2.0f), nullptr)));
    triggers.push_back(new TriggerNode("tidewalker purge",
        NextAction::array(0, new NextAction("tidewalker purge", ACTION_DISPEL), nullptr)));
    triggers.push_back(new TriggerNode("start magtheridon fight",
        NextAction::array(0,new NextAction("enable magtheridon fight strategy",115.f),nullptr)));
    triggers.push_back(new TriggerNode("start high king maulgar fight",
        NextAction::array(0,new NextAction("enable high king maulgar fight strategy",115.f),nullptr)));
    triggers.push_back(new TriggerNode("start prince malchezaar fight",
        NextAction::array(0, new NextAction("enable prince malchezaar fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start netherspite fight",
        NextAction::array(0, new NextAction("enable netherspite fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start aran fight",
        NextAction::array(0, new NextAction("enable aran fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start ilhoof fight",
        NextAction::array(0, new NextAction("enable ilhoof fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start curator fight",
        NextAction::array(0, new NextAction("enable curator fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start maiden fight",
        NextAction::array(0, new NextAction("enable maiden fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start nightbane fight",
        NextAction::array(0, new NextAction("enable nightbane fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start attumen fight",
        NextAction::array(0, new NextAction("enable attumen fight strategy", 101.0f), nullptr)));
    // Outland world bosses (map 530, open world like Mogor): Doomwalker and Doom Lord Kazzak.
    triggers.push_back(new TriggerNode("start doomwalker fight",
        NextAction::array(0, new NextAction("enable doomwalker fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start kazzak fight",
        NextAction::array(0, new NextAction("enable kazzak fight strategy", 105.0f), nullptr)));
    // Serpentshrine Cavern: Hydross the Unstable (2026-11-14).
    triggers.push_back(new TriggerNode("hydross pull",
        NextAction::array(0, new NextAction("hydross pull", 104.0f), nullptr)));
    triggers.push_back(new TriggerNode("start hydross fight",
        NextAction::array(0, new NextAction("enable hydross fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start lurker fight",
        NextAction::array(0, new NextAction("enable lurker fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start morogrim fight",
        NextAction::array(0, new NextAction("enable morogrim fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start karathress fight",
        NextAction::array(0, new NextAction("enable karathress fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start vashj fight",
        NextAction::array(0, new NextAction("enable vashj fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start leotheras fight",
        NextAction::array(0, new NextAction("enable leotheras fight strategy", 105.0f), nullptr)));
    // Tempest Keep: The Eye (2026-11-15).
    triggers.push_back(new TriggerNode("start alar fight",
        NextAction::array(0, new NextAction("enable alar fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start void reaver fight",
        NextAction::array(0, new NextAction("enable void reaver fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start solarian fight",
        NextAction::array(0, new NextAction("enable solarian fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start kaelthas fight",
        NextAction::array(0, new NextAction("enable kaelthas fight strategy", 105.0f), nullptr)));
    // Add this combat triggers in case the bot gets summoned into the dungeon and goes straight into combat
    triggers.push_back(new TriggerNode(
        "enter onyxia's lair",
        NextAction::array(0, new NextAction("enable onyxia's lair strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter molten core",
        NextAction::array(0, new NextAction("enable molten core strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter blackwing lair",
        NextAction::array(0, new NextAction("enable blackwing lair strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter karazhan",
        NextAction::array(0, new NextAction("enable karazhan strategy", 100.0f), NULL)));
    
    triggers.push_back(new TriggerNode(
        "enter mechanar",
        NextAction::array(0, new NextAction("enable mechanar strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter gruul's lair",
        NextAction::array(0, new NextAction("enable gruul's lair strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter steamvault",
        NextAction::array(0, new NextAction("enable steamvault strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter shattered halls",
        NextAction::array(0, new NextAction("enable shattered halls strategy", 100.0f), NULL)));

    // Bootstrap this exact boss strategy from the always-active dungeon
    // strategy. Class/spec combat strategies do not all derive from the base
    // CombatStrategy, so placing this trigger there leaves some roles without
    // encounter activation.
    triggers.push_back(new TriggerNode(
        "start thorngrin fight",
        NextAction::array(0, new NextAction("enable thorngrin fight strategy", 101.0f), NULL)));

    // Warp Splinter is the third boss of The Botanica on the same map. It uses
    // the same always-active dungeon strategy bootstrap as Thorngrin so every
    // role picks up the encounter even if the fight starts immediately.
    triggers.push_back(new TriggerNode(
        "start warp splinter fight",
        NextAction::array(0, new NextAction("enable warp splinter fight strategy", 101.0f), NULL)));

    // Mogor (Ring of Blood, Nagrand) is an outdoor world boss rather than a dungeon,
    // so the fight can begin while the bot is already in combat. Bootstrap the mogor
    // strategy from this always-active strategy (a trigger inside the mogor strategy
    // itself could never fire because it is only evaluated once already active).
    triggers.push_back(new TriggerNode(
        "start mogor fight",
        NextAction::array(0, new NextAction("enable mogor fight strategy", 100.0f), NULL)));

    // Blackheart the Inciter (Shadow Labyrinth) uses the same always-active
    // dungeon strategy bootstrap so every role activates the encounter,
    // including bots that enter combat the moment the boss is pulled.
    triggers.push_back(new TriggerNode(
        "start blackheart fight",
        NextAction::array(0, new NextAction("enable blackheart fight strategy", 101.0f), NULL)));

    // Murmur (Shadow Labyrinth) uses the same always-active dungeon strategy
    // bootstrap so every role activates the encounter, including bots that
    // enter combat the moment the boss is pulled. Without this, Sonic Boom
    // evacuation and Murmur's Touch separation never arm.
    triggers.push_back(new TriggerNode(
        "start murmur fight",
        NextAction::array(0, new NextAction("enable murmur fight strategy", 101.0f), NULL)));

    // Omor the Unscarred (Hellfire Ramparts) uses the same always-active
    // dungeon strategy bootstrap so every role activates the encounter,
    // including bots that enter combat the moment the boss is pulled. Without
    // this, Bane of Treachery carrier escapes never arm.
    triggers.push_back(new TriggerNode(
        "start ramparts fight",
        NextAction::array(0, new NextAction("enable ramparts fight strategy", 101.0f), NULL)));

    // Charming Totem (Sethekk Halls): the totem can appear mid-pull, so the
    // fight strategy must arm from this always-active bootstrap. Without it,
    // the tank/DPS instant-switch to the totem never runs.
    triggers.push_back(new TriggerNode(
        "start sethekk fight",
        NextAction::array(0, new NextAction("enable sethekk fight strategy", 101.0f), NULL)));

    // Shirrak the Dead Watcher (Auchenai Crypts) uses the same always-active
    // bootstrap so every role arms the encounter, including bots that enter
    // combat the moment the boss is pulled. Without it the Carnivorous Bite
    // melee escape and the Inhibit Magic spacing never activate.
    triggers.push_back(new TriggerNode(
        "start auchenai crypts fight",
        NextAction::array(0, new NextAction("enable auchenai crypts fight strategy", 101.0f), NULL)));

    // Captain Skarloc (Old Hillsbrad Foothills, map 560) uses the same
    // always-active dungeon strategy bootstrap so every role activates the
    // encounter, including bots that enter combat the moment the boss is
    // pulled. Without this, the Consecration evacuation never arms.
    triggers.push_back(new TriggerNode(
        "start skarloc fight",
        NextAction::array(0, new NextAction("enable skarloc fight strategy", 101.0f), NULL)));
}

void DungeonStrategy::InitNonCombatTriggers(std::list<TriggerNode*>& triggers)
{
    RainTrigger(triggers);
    // SSC Coilfang Fathom-Witch pulls (2026-12-03): melee stay out of the first Shadow Novas.
    triggers.push_back(new TriggerNode("coilfang witch nova",
        NextAction::array(0, new NextAction("coilfang witch nova", 110.0f), nullptr)));
    // The Crucible (The Eye): walk the outer ring around idle trash / Void Reaver (2026-11-27).
    triggers.push_back(new TriggerNode("crucible outer ring",
        NextAction::array(0, new NextAction("crucible outer ring", 60.0f), nullptr)));
    // A tank can drop to the non-combat engine when every remaining mob is CC'd.
    triggers.push_back(new TriggerNode("raid trash cc cleanup",
        NextAction::array(0, new NextAction("raid trash cc cleanup", ACTION_EMERGENCY - 1.0f), nullptr)));
    triggers.push_back(new TriggerNode("raid trash cc restore",
        NextAction::array(0, new NextAction("raid trash cc restore", ACTION_EMERGENCY), nullptr)));
    triggers.push_back(new TriggerNode("maulgar preparation",
        NextAction::array(0,new NextAction("maulgar prepare",105.f),nullptr)));
    triggers.push_back(new TriggerNode("start gruul fight",
        NextAction::array(0,new NextAction("enable gruul fight strategy",115.f),nullptr)));
    triggers.push_back(new TriggerNode("start magtheridon fight",
        NextAction::array(0,new NextAction("enable magtheridon fight strategy",115.f),nullptr)));
    triggers.push_back(new TriggerNode("start high king maulgar fight",
        NextAction::array(0,new NextAction("enable high king maulgar fight strategy",115.f),nullptr)));
    triggers.push_back(new TriggerNode("start prince malchezaar fight",
        NextAction::array(0, new NextAction("enable prince malchezaar fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start netherspite fight",
        NextAction::array(0, new NextAction("enable netherspite fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start aran fight",
        NextAction::array(0, new NextAction("enable aran fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start ilhoof fight",
        NextAction::array(0, new NextAction("enable ilhoof fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start curator fight",
        NextAction::array(0, new NextAction("enable curator fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start maiden fight",
        NextAction::array(0, new NextAction("enable maiden fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start nightbane fight",
        NextAction::array(0, new NextAction("enable nightbane fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start attumen fight",
        NextAction::array(0, new NextAction("enable attumen fight strategy", 101.0f), nullptr)));
    // Outland world bosses (map 530, open world like Mogor): Doomwalker and Doom Lord Kazzak.
    triggers.push_back(new TriggerNode("start doomwalker fight",
        NextAction::array(0, new NextAction("enable doomwalker fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start kazzak fight",
        NextAction::array(0, new NextAction("enable kazzak fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("hydross pull",
        NextAction::array(0, new NextAction("hydross pull", 104.0f), nullptr)));
    triggers.push_back(new TriggerNode("start hydross fight",
        NextAction::array(0, new NextAction("enable hydross fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start lurker fight",
        NextAction::array(0, new NextAction("enable lurker fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start morogrim fight",
        NextAction::array(0, new NextAction("enable morogrim fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start karathress fight",
        NextAction::array(0, new NextAction("enable karathress fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start vashj fight",
        NextAction::array(0, new NextAction("enable vashj fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start leotheras fight",
        NextAction::array(0, new NextAction("enable leotheras fight strategy", 105.0f), nullptr)));
    // Tempest Keep: The Eye (2026-11-15).
    triggers.push_back(new TriggerNode("start alar fight",
        NextAction::array(0, new NextAction("enable alar fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start void reaver fight",
        NextAction::array(0, new NextAction("enable void reaver fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start solarian fight",
        NextAction::array(0, new NextAction("enable solarian fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode("start kaelthas fight",
        NextAction::array(0, new NextAction("enable kaelthas fight strategy", 105.0f), nullptr)));
    triggers.push_back(new TriggerNode(
        "enter onyxia's lair",
        NextAction::array(0, new NextAction("enable onyxia's lair strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leave onyxia's lair",
        NextAction::array(0, new NextAction("disable onyxia's lair strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter molten core",
        NextAction::array(0, new NextAction("enable molten core strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leave molten core",
        NextAction::array(0, new NextAction("disable molten core strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter blackwing lair",
        NextAction::array(0, new NextAction("enable blackwing lair strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leave blackwing lair",
        NextAction::array(0, new NextAction("disable blackwing lair strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter karazhan",
        NextAction::array(0, new NextAction("enable karazhan strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leave karazhan",
        NextAction::array(0, new NextAction("disable karazhan strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter mechanar",
        NextAction::array(0, new NextAction("enable mechanar strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leave mechanar",
        NextAction::array(0, new NextAction("disable mechanar strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter gruul's lair",
        NextAction::array(0, new NextAction("enable gruul's lair strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leave gruul's lair",
        NextAction::array(0, new NextAction("disable gruul's lair strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter steamvault",
        NextAction::array(0, new NextAction("enable steamvault strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leave steamvault",
        NextAction::array(0, new NextAction("disable steamvault strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "enter shattered halls",
        NextAction::array(0, new NextAction("enable shattered halls strategy", 100.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "leave shattered halls",
        NextAction::array(0, new NextAction("disable shattered halls strategy", 100.0f), NULL)));

    // Also arm the fight strategy before combat when Thorngrin is already in
    // range. This removes one combat update of avoidable activation latency.
    triggers.push_back(new TriggerNode(
        "start thorngrin fight",
        NextAction::array(0, new NextAction("enable thorngrin fight strategy", 101.0f), NULL)));

    // Arm the Warp Splinter fight strategy before combat as well, so the
    // encounter is active by the time the boss is engaged.
    triggers.push_back(new TriggerNode(
        "start warp splinter fight",
        NextAction::array(0, new NextAction("enable warp splinter fight strategy", 101.0f), NULL)));

    // Bootstrap the mogor strategy from this always-active strategy (see comment in
    // InitCombatTriggers). Covers the case where the bot encounters Mogor before
    // entering combat.
    triggers.push_back(new TriggerNode(
        "start mogor fight",
        NextAction::array(0, new NextAction("enable mogor fight strategy", 100.0f), NULL)));

    // Arm the Blackheart fight strategy before combat as well, so the
    // encounter is active by the time the boss is engaged and the Incite
    // Chaos weapon-strip is armed from the first pull.
    triggers.push_back(new TriggerNode(
        "start blackheart fight",
        NextAction::array(0, new NextAction("enable blackheart fight strategy", 101.0f), NULL)));

    // Murmur (Shadow Labyrinth) uses the same always-active dungeon strategy
    // bootstrap so every role activates the encounter, including bots that
    // enter combat the moment the boss is pulled. Without this, Sonic Boom
    // evacuation and Murmur's Touch separation never arm.
    triggers.push_back(new TriggerNode(
        "start murmur fight",
        NextAction::array(0, new NextAction("enable murmur fight strategy", 101.0f), NULL)));

    // Arm the Omor (Hellfire Ramparts) fight strategy before combat as well,
    // so the encounter is active by the time the boss is engaged.
    triggers.push_back(new TriggerNode(
        "start ramparts fight",
        NextAction::array(0, new NextAction("enable ramparts fight strategy", 101.0f), NULL)));

    // Arm the Sethekk Halls fight strategy before combat as well: Charming
    // Totems are spawned by trash casters and can be up before the group
    // engages, and the tank/DPS instant-switch must be ready on the first pull.
    triggers.push_back(new TriggerNode(
        "start sethekk fight",
        NextAction::array(0, new NextAction("enable sethekk fight strategy", 101.0f), NULL)));

    // Arm the Shirrak (Auchenai Crypts) fight strategy before combat as well,
    // so the encounter is active by the time the boss is engaged.
    triggers.push_back(new TriggerNode(
        "start auchenai crypts fight",
        NextAction::array(0, new NextAction("enable auchenai crypts fight strategy", 101.0f), NULL)));

    // Arm the Captain Skarloc (Old Hillsbrad Foothills) fight strategy before
    // combat as well, so the encounter is active by the time the boss is
    // engaged. Without this, the Consecration evacuation never arms.
    triggers.push_back(new TriggerNode(
        "start skarloc fight",
        NextAction::array(0, new NextAction("enable skarloc fight strategy", 101.0f), NULL)));
}

void DungeonStrategy::InitDeadTriggers(std::list<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode("raid trash cc restore",
        NextAction::array(0, new NextAction("raid trash cc restore", ACTION_EMERGENCY), nullptr)));
}

void DungeonStrategy::InitReactionTriggers(std::list<TriggerNode*>& triggers)
{
    RainTrigger(triggers);
    // Every raid boss: hunters feed Misdirection to the main tank on the pull (2026-11-01).
    triggers.push_back(new TriggerNode("raid misdirection",
        NextAction::array(0,new NextAction("raid misdirection",95.f),nullptr)));
    // Cancel the current cast the moment a Warder starts its Shadow Bolt Volley.
    triggers.push_back(new TriggerNode("hellfire warder interrupt",
        NextAction::array(0,new NextAction("hellfire warder interrupt",100.f),nullptr)));
    // Tidewalker Hydromancer Frostbolt / loose Warrior: react inside the current cast.
    triggers.push_back(new TriggerNode("tidewalker interrupt",
        NextAction::array(0, new NextAction("tidewalker interrupt", ACTION_INTERRUPT + 10.0f), nullptr)));
    triggers.push_back(new TriggerNode("tidewalker taunt",
        NextAction::array(0, new NextAction("tidewalker taunt", ACTION_EMERGENCY - 2.0f), nullptr)));
}
