# MaNGOS TBC Custom PlayerBots

A heavily customized **PlayerBots** C++ module for **CMaNGOS TBC (2.4.3 / 2.5.3)**, extended from the ike3/CMaNGOS PlayerBots core with autonomous TBC raid boss mechanics, 5-man heroic dungeon strategies, coordinated tank/healer/CC brains, and PvP automation.

> **Note:** This repository contains only the `src/modules/PlayerBots` module extracted as a clean snapshot. Some custom boss, movement, and trace features rely on matching hooks in the companion CMaNGOS TBC core.

## Key Features & Custom Systems

### TBC Raid Encounters & Trash
- **Karazhan:** Attumen the Huntsman, Maiden of Virtue, The Curator, Shade of Aran, Netherspite, Nightbane, Chess Event, Prince Malchezaar, plus Arcane Watchman and Fleshbeast trash handling.
- **Gruul's Lair:** High King Maulgar (multi-target pull, control, and offtanking) and Gruul the Dragonkiller.
- **Magtheridon's Lair:** Magtheridon (cube clicker/channeler and phase coordination).
- **Serpentshrine Cavern:** Hydross the Unstable, The Lurker Below (including fishing and spout/submerge handling), Leotheras the Blind, Fathom-Lord Karathress, Morogrim Tidewalker, Lady Vashj, plus Coilfang Witch and Tidewalker trash.
- **Tempest Keep (The Eye):** Al'ar, Void Reaver, High Astromancer Solarian, Kael'thas Sunstrider, and Tempest Keep trash.
- **Outland World Bosses:** Doom Lord Kazzak and Doomwalker.

### TBC 5-Man Dungeons
Encounter-specific helpers and strategies for:
- Hellfire Ramparts, The Shattered Halls, Hellfire Warder encounters
- Auchenai Crypts, Sethekk Halls, Shadow Labyrinth (Murmur)
- The Steamvault, Old Hillsbrad Foothills
- The Mechanar, The Botanica, The Arcatraz
- Ring of Blood / Mogor (`MogorDungeonStrategies`, `CrucibleRingStrategy`)

### Group, Tank, Healer & CC Coordination
- **Healer Coordination (`HealCoordination`, `PrayerOfHealingPolicy`):** Coordinated multi-healer target selection, overheal reduction, and AoE healing policies.
- **Tank & Threat Management (`OfftankStrategy`, `RaidTankPoolHelpers`, `TankAssistStrategy`, `RaidMisdirection`, `SkullFocus`):** Tank-pool assignment, automated Misdirection, skull/focus prioritization, and pickup logic.
- **CC & AoE Safety (`RaidTrashCcStrategy`, `CcAoeSafety`):** Automated raid trash crowd control and AoE suppression near CC'd targets.
- **Reactive Engine (`ReactionEngine`, `BossCombatStay`):** Fast reaction handling and encounter-aware positioning.

### PvP (Arenas & Battlegrounds)
- **Arena Brain (`ArenaBrain`, `ArenaRoster`, `ArenaTemplateMgr`):** Template-based arena teams with coordinated offensive cooldowns, target swaps, and decision tracing.
- **Battleground Director (`BgDirector`, `BattlegroundStrategy`):** Objective-driven battleground coordination.

## Core PlayerBots Capabilities
- Populate the open world, Battlegrounds, and Arenas with autonomous bots.
- Play alongside your own alt characters as bots.
- Configurable bot behaviors via `aiplayerbot.conf`.
- Extensive in-game chat commands for controlling strategies, roles, and positioning.

## Building & Setup (Inside CMaNGOS TBC)

1. Place this module at `src/modules/PlayerBots` inside your CMaNGOS TBC source tree.
2. Enable `BUILD_PLAYERBOTS` in CMake when configuring the build.
3. After building, copy the appropriate `aiplayerbot*.conf.dist` from `playerbot/` into your server's settings directory and rename it to `aiplayerbot.conf`.
4. Apply the SQL files from `sql/characters/` and `sql/world/` (using the `tbc/` subfolder for TBC-specific world tables) to your `characters` and `world` databases.
