# Mod: the downloadable planes in the campaign (issue #27)

**This is a mod, not a part of the original downloadable content.** The four planes once offered on Xbox Live (**Fury**,
**Firebrand**, **Hellhound**, **Vampire**) could only be flown in multiplayer. The mod puts them in the hangar of the single player
campaign from the start, and each can be upgraded with money and tokens like the game's own planes.

- **Official:** the base planes' stats, handling, weapons, models and paint, from the player's **own copy** of the downloads
  ([dlc-import.md](dlc-import.md)). The port has none of their data.
- **The mod's own:** the place in the campaign, the upgrades with their stats and prices, and the added mission rules.

Off by default, Windows only. Written with AI assistance (Claude), from the files themselves and the game's own code.

## Using it
- Launcher: **Downloadable content**, **Import** once, then **Planes in the campaign (mod)**. **Planes, maps and modes** may be on or off.
- RecompLauncher: tick **Mod: downloadable planes in the campaign** at setup and pick the `.zip`.
- Command line: `CrimsonSkies.exe --prepare --campaign-planes` makes the files without a window and switches the option on; without an
  import it imports first. Without `--prepare`, `--campaign-planes` and `--no-campaign-planes` switch it for one run.
- Some of the four planes work too; a damaged pack is left out and named.
- Works with the USA disc and the Australian Xbox Store version. With any other data the option stays off and says why.

## What the mod adds
The base planes have the official values. Only the names of their entries, how far below the plane a package hangs, and the upgrade's
price are the mod's. The upgrades are all its own:

| Upgrade | Fury | Firebrand | Hellhound | Vampire |
|---|---|---|---|---|
| Top speed, boost speed, health | +50, +30, +1200 | +50, +30, +1200 | +50, +30, +1200 | +50, +30, +1200 |
| Ammunition, in all | 140 | 20 | 84 | 20 |
| Shots a second | as the game's upgraded machine cannon | 0.87 | 12 | 1.13 |
| Damage a shot | as the game's upgraded machine cannon, a little less than before | unchanged | unchanged | unchanged |
| Price, as the upgrade of the | Devastator | Brigand | Desert Fox | Piranha |

- **Paint:** an upgraded plane wears the download's Fortune Hunters paint. The name signs, the pictures on the upgrade screen and the
  shine are made on the player's PC from the game's and the downloads' own files.
- **Missions:** the two parts of Gauntlet and the sea cave ask which plane is flown, so they get rules for the added ones. Nothing
  changes there for the game's own planes.
- **Enemy Furies:** some missions have them, on the entry names the added Fury uses. The made files give the enemies copies of
  the disc's entries and plane files under other names, so they fly, fight and look as on the disc.
- **Landing and taking off:** the downloads have no scenes for this. An added plane plays those of the game's plane nearest in size:
  the Fury the Gangster's, the Firebrand the Piranha's, the Hellhound the CopPlane's (on a strip the Piranha's), the Vampire the Desert
  Fox's. Flaps, rudders and propeller do not move, and Nathan does not climb out. The planes have no wheels, so on a strip they stop a
  little above the ground.

## Saves
The save holds which of the four are upgraded, the money and tokens, and the name of the selected plane.

| What the player does | What happens |
|---|---|
| Turns the option on with an older save | The four planes are in the hangar, not upgraded |
| Turns it off with one of them selected | The Devastator is flown. The save keeps the planes and upgrades, also for when it is turned on again |
| Has a plane selected whose download is missing or damaged | The same, for that plane |
| Changes the option in the middle of a mission | The mission is flown from its start, as after any restart of the game: it empties `checkpoint.dat` at the start of a mission and never reads an older one. The file is left alone |
| Opens the save in a version without this mod | With one of the planes selected, a Devastator or an enemy's Fury is flown, and Gauntlet may not go on. Picking a plane in the hangar puts that right. Tried only in part |
| Goes back to a version without this mod while the option is on | The game may still use the mod's files from its cache in `hdd\Z`. Turn the option off and start the game once first, or empty `hdd\Z`. Not tested |

## With the option off
No files are made and the disc's are read. What still differs from a version without the mod:

- the game's code has 18 more calls (21 with the title update), which return at once. It is prepared once more after the update to this version;
- if a save has one of the four planes selected, the Devastator is flown;
- the launcher has one more row, and `settings.toml` one more line;
- `--import-dlc` with nothing to import says that no download was found;
- once the option was on, `mods\campaign-planes` (120 MB), `mods\campaign-planes-update` and the planes' paint in `textures\ai` stay
  until deleted by hand.

`default.xbe`, the disc image and an extracted game are never written to, on or off.

## How it works
1. `campaign_planes.cpp` makes `PandoraBridge.bin`, `airplanes.zip` and `data.zip` again with the planes in them, in `mods\campaign-planes\`
   (about 5 seconds, once). The inputs must have the known SHA-1s.
2. While the option is on, the runtime reads those three in place of the disc's (`kernel::OverlayFile`).
3. The hangar is written for ten planes. `campaign_hooks.cpp` hooks the instructions that hold that number, for up to 14, so switching the
   option does not translate the game again.
4. The title update brings its own `game.db`. With it on as well, a copy of its archive with the four planes is made in
   `mods\campaign-planes-update\` and used in its place.
5. `campaign_scenes.cpp` puts the lending plane's name in where the game asks for a scene, and leaves out the tracks that move that plane's
   own parts. No scene is copied or changed. One whose camera does not end is stopped two seconds after its length.
6. The downloads' skins are 256 x 256. `campaign_paint.cpp` makes them 1024 x 1024, drawn as a texture pack is, below the player's own and
   the AI one. With custom and AI textures both off, the downloads' own are shown.

`campaign_build.cpp` puts the three files together; `campaign_tables.cpp`, `campaign_files.cpp` and `campaign_pictures.cpp` do the tables, the
file formats and the pictures.

## Tests
`tools\test_campaign_planes.ps1` builds a tool that makes the files without the game. The USA disc and the Store version give the same three
files, and the base planes' values were compared with the downloads by script.

In the game, on one PC with Windows 11 and a GeForce RTX 5090, mostly in unattended runs seen in screenshots:

- the hangar with all four planes: USA disc with and without the title update, and the Store version;
- a mission in each plane with its weapons, and the four upgrades bought;
- a copy of a real save with the option on, off and on again;
- landing and taking off: the Pandora's dock and a strip with all four, a gun with the Vampire, a service station with the Hellhound and the Vampire;
- a mission with the upgraded Vampire selected: with the mod off, with the DLC off too, and without the Vampire's pack the Devastator is flown;
- a System Link match with the mod off and the DLC on, both players on one PC in its Firebrand;
- the title update and the planes together, with a build that stops before the game: either both are in use, or the planes are left out;
- missing, damaged and cut short downloads, and files of the mod deleted or damaged: the game starts each time;
- the tick in RecompLauncher 0.95.0-beta.2, with a local build.

Not tested: a whole campaign from start to end with Gauntlet and the sea cave, the Firebrand and the Hellhound in a mission with the Store version, landing and taking off with the Store
version, the Fury and the Firebrand at a service station, VR, other languages, other graphics cards, starting the game from
RecompLauncher, and a Linux build.
