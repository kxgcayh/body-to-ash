# Body to Ash

**Development version 0.4.0**

Download: [Body to Ash on Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/203352)

Drag a dead body onto a fire and it begins to smoke. Flames build as it heats, then engulf the body and leave a cooling ash pile beside the fire. The body's original inventory is available through the pile as soon as it appears.

`BodyToAsh.esp` is a light plugin that supplies the new effects and sounds. With the ESP disabled, the DLL still uses the original burn and ash pile if the required vanilla records are available.

## Requirements

- Skyrim 1.7.104
- [SKSE64](https://skse.silverlock.org/) for that version
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)

### Supported optional mods

- [Floating Ash Pile Fix](https://www.nexusmods.com/skyrimspecialedition/mods/63434) supplies the ash pile meshes when installed. The original placement was tested with it in 0.2.4. A comparison of cooling with and without the mesh replacement is pending.

## The Problem

Bodies stay where they fall until the game cleans them up. A burning campfire or forge does nothing to a body lying on it.

## What the Mod Does

1. Once a second, an SKSE plugin looks for dead bodies that lie on a fire near you.
2. The body smokes on contact, catches fire at about 2 seconds and burns more strongly at about 5 seconds. If it rolls off, heating pauses and the crackling stops. Smoke fades, with a few lingering embers on high quality if the body had caught fire. Returning before the third missed one-second scan resumes the same heating phase. After three misses, heating starts over on the next contact.
3. Around 10 seconds the body is engulfed. Giant campfires take 6 seconds and forges 4, with the earlier stages shortened to match. Moving it away at this point cannot interrupt cremation. After 4 more seconds it turns into the game's own ash pile, using the vanilla disintegration sequence.
4. The pile is half the vanilla size by default. The mod tries the ground on your side of the fire first, then checks other positions around the fire to avoid obstacles and recent piles.
5. Once its model loads, the pile cools for 10 seconds by default. Loot is available during cooling.

**Setting a body alight yourself:** raise a torch (hold block) or keep a continuous fire spell such as Flames on a body for about 3 seconds. The body then burns on its own, about 20 seconds from a torch and 15 from a spell, and the ash pile stays where it lay. Firebolts, a lowered torch and anything you do in combat never count. Bodies in water do not light. Fire-enchanted weapons can be enabled in the INI under `[Ignition]`.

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
| `LogScans` | 0 | 1 logs each scan and pile update separately, including active sound counts during placement and cooling |
| `Visuals.ProgressiveBurning` | 1 | effects during heating and the onset of engulfment |
| `Visuals.Smoke` | 1 | smoke during heating |
| `Visuals.Embers` | 1 | sparks and a flare at high quality |
| `Visuals.AshGlow` | 1 | glow on cooling ash at medium or high quality |
| `Visuals.AshCoolingSeconds` | 10 | cooling duration in seconds |
| `Visuals.VisualQuality` | 2 | 0 for basic flames and smoke, 1 for progressive flames and cooling, 2 for sparks and a flare |
| `Audio.Enabled` | 1 | spatial fire and collapse sounds |
| `Visuals.FullEffectBodies` | 5 | bodies burning at once with every effect, further ones burn without smoke and embers |
| `Ignition.Torch`, `Ignition.FireSpells` | 1 | setting bodies alight with a raised torch or a continuous fire spell |
| `Ignition.FireWeapons` | 0 | the same with 3 hits (`WeaponHits`) of a fire-enchanted weapon |
| `Ignition.HoldSeconds` | 3 | how long the torch or spell must stay on the body |
| `Ignition.InCombat` | 0 | 1 = also works in combat |
| `Ignition.TorchSeconds`, `SpellSeconds`, `WeaponSeconds` | 16, 11, 11 | seconds a lit body burns before the flames engulf it |
| `Audio.Volume` | 0.75 | relative sound level, from 0 to 1 |

`Visuals.Charring` is reserved pending testing across skin, armor and creature meshes.

The `[Fires]` section lists each fire with its size and the distance of the ash pile. A time such as `6s` at the end of a line sets how long a body must lie on that fire. Fires without one use `Seconds`.

If a body does not burn, see `Documents/My Games/Skyrim Special Edition/SKSE/BodyToAsh.log`. It names the body, its distance to the fire and the reason it was kept.

## Install

Install with a mod manager. Load order does not matter.

To remove the mod, wait until no body is burning, save, then disable it. Ash piles already made are ordinary game ash piles.

## Build from Source

See `BUILDING.md`.

## Verification Status

All results are from Skyrim 1.7.104. Version 0.4.0 is still in development.

**Tested in game with 0.4.0 development builds:**

| Fire | Ash pile appears after |
|---|---|
| Fireplace | 14.4 seconds |
| Giant campfire | 10.4 seconds |
| Riverwood forge and Lunar Forge | 8.3 seconds |
| Raised torch | 20.6 seconds after the body lights |
| Flames spell | 15.6 seconds after the body lights |

- Seven bodies burned at once on a giant campfire. Each left its own pile and kept its inventory. The frame rate went from about 40 to no lower than 38.
- Taking the fire away while a body heats stops the burn, and bringing it back in time resumes it.
- Saving and reloading during a burn, leaving the area while a pile cools and looting a cooling pile all worked.
- A body beside a fire, a living character in a fire, a unique character and an essential character were left alone.
- A torch held too briefly, a Firebolt, a torch in combat and a body in water did not start a burn.
- Flames, smoke, sparks and the flare show on the body. Smoke and sparks are faint in full daylight.

**Tested with earlier versions:**

- Campfire: two bodies burned in separate runs with 0.3.0, with the pile about 14.5 seconds after contact.
- Alvor's forge, the Lunar Forge and the Sleeping Giant Inn fireplace: bodies burned with 0.2.x, with the pile in a sensible place.

**Not tested yet:**

- The glow on cooling ash in a complete burn with the current build. It showed correctly when played by itself.
- Dragging a body on and off a fire by hand with 0.4.0, and checking the player's inventory for duplicate loot.
- Dry run, lower quality levels, sound switched off, custom times, an INI from 0.2.4 and running without `BodyToAsh.esp`.
- Running without Floating Ash Pile Fix.
- Dragons, bodies protected by a quest, and removing the mod from a running save.

## Credits and Permissions

- [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) by its authors: GPL-3.0 with exceptions, linked into the DLL.
- Bethesda Game Studios: the ash pile, flames and the order of the disintegration steps. No game files are included.

No files from other mods are included.

## License

The source code here is MIT, see `LICENSE`. The compiled `BodyToAsh.dll` contains CommonLibSSE-NG and is distributed under GPL-3.0 with that project's exceptions.
