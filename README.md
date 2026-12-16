# Body to Ash

**Version 0.2.4**

Download: [Body to Ash on Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/203352)

Drag a dead body onto a fire and it burns to ash. After about 10 seconds on the fire the body goes up in flames, then leaves an ash pile on the ground beside the fire. The loot stays in the ash pile.

No plugin (`.esp`), so it takes no load order slot.

## Requirements

- Skyrim 1.7.104, the only version it is built for and tested on
- [SKSE64](https://skse.silverlock.org/) for that version
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)

### Supported optional mods

- [Floating Ash Pile Fix](https://www.nexusmods.com/skyrimspecialedition/mods/63434): its ash pile meshes are used if installed. Tested together.

## The Problem

Bodies stay where they fall until the game cleans them up. A burning campfire or forge does nothing to a body lying on it.

## What the Mod Does

1. Once a second, an SKSE plugin looks for dead bodies that lie on a fire near you.
2. A body that stays there for 10 seconds starts to burn. If it rolls off for less than about 3 seconds, the count goes on.
3. After 4 seconds of flames it turns into the game's own ash pile, with the same steps the game uses for its disintegration effects.
4. The pile is made half the vanilla size and put on the ground beside the fire, on the side facing you. More bodies get their own places around the fire.

**Fires that count:** campfires (normal and giant), burning fireplace wood, the common open fire effects, blacksmith forges, and the fire of the Lunar Forge, where the pile stays on the coals. Other fires can be added in the INI by model name.

**Bodies that never burn:** dragons, essential and unique characters, characters an active quest marks as essential or as a quest object, and anything the game marks as impossible to disintegrate.

**A burned body cannot be brought back**, except by loading an earlier save. Only dead bodies are touched; a living character standing in a fire is ignored.

## Settings

`SKSE/Plugins/BodyToAsh.ini`, read when the game starts:

| Setting | Default | Meaning |
|---|---|---|
| `Seconds` | 10 | time on the fire before the body burns |
| `BurnSeconds` | 4 | time in flames before the ash pile appears |
| `PileScale` | 0.5 | size of the ash pile; 1 is the vanilla size |
| `Messages` | 0 | 1 shows a message when a body burns or is kept |
| `DryRun` | 0 | 1 burns nothing and only writes to the log |
| `ForgeAhead` | 167 | how far the coals of a forge lie ahead of the place where the smith stands |
| `ScanRadius` | 2500 | how far from you fires and bodies are checked, in game units |

The `[Fires]` section lists each fire with its size and the distance of the ash pile.

If a body does not burn, see `Documents/My Games/Skyrim Special Edition/SKSE/BodyToAsh.log`. It names the body, its distance to the fire and the reason it was kept.

## Install

Install with a mod manager. Load order does not matter.

To remove the mod, wait until no body is burning, save, then disable it. Ash piles already made are ordinary game ash piles.

## Build from Source

See `BUILDING.md`.

## Verification Status

Tested in game on Skyrim 1.7.104 with versions 0.2.0 to 0.2.4. Version 0.2.4 was tested at Alvor's forge.

- Campfire: two bodies burned one after the other, each with its own ash pile beside the fire.
- Lunar Forge: bodies burned, and gold was taken from an ash pile.
- Alvor's forge in Riverwood: a body burned, the ash pile lay on the ground beside the forge, and its gold was taken.
- Sleeping Giant Inn in Riverwood: bodies burned, with the ash pile on the floor beside the fire.
- A body lying beside a campfire was left alone.
- No script errors. A scan took 0.03 to 2.8 ms, once a second.

Not tested yet: other forges, giant campfires and fireplaces, two bodies burning at the same moment, removing the mod from a running save, a dragon dying on a fire.

## Credits and Permissions

- [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) by its authors: GPL-3.0 with exceptions, linked into the DLL.
- Bethesda Game Studios: the ash pile, flames and the order of the disintegration steps. No game files are included.

No files from other mods are included.

## License

The source code here is MIT, see `LICENSE`. The compiled `BodyToAsh.dll` contains CommonLibSSE-NG and is distributed under GPL-3.0 with that project's exceptions.
