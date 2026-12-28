# Downloadable content (issue #27)

Xbox Live once offered four planes (**Fury**, **Firebrand**, **Vampire**, **Hellhound**), three maps (**Caverns**,
**Lost Plateau**, **Badlands**) and two modes (**Chicken Pox**, **Gun Heist**), and a title update that taught the game the
planes and modes. The port plays them from the player's **own copy** of those files. It has none of them and never
downloads any. Off by default, Windows only.

Written with AI assistance (Claude), from the files themselves and the game's own code.

## Using it
- Launcher: **Downloadable content**, then **Import**. Pick the `.zip` your copy is in, or any `contentmeta.xbx` inside its folder:
  the packs and the update beside it are found too. When it is done, **Planes, maps and modes** is on; the same row turns it off again.
- Command line: `CrimsonSkies.exe --import-dlc=<zip, folder or contentmeta.xbx>` (no window; `progress <0-1> <text>` lines; exit 0
  on success, and `dlc` is switched on). Without a path it takes `--dlc-files=<path>`, else what is in `dlc\`.
  `--dlc` and `--no-dlc` switch it for one run.
- RecompLauncher: tick **Downloadable content** at setup and pick the `.zip`.
- Turning it on or off makes the next start translate the game's code again (about a minute on a fast PC).

| In the game | Split Screen | System Link |
|---|---|---|
| The three maps | yes | yes |
| Chicken Pox, Gun Heist | no | yes |
| The four planes | no | yes |

That is the title update's own choice, not the port's. System Link also works without a network, with two players on one PC.
Everyone in a System Link game should have the same content; mixed games have not been tried. The single player campaign is
not changed, unless the mod **Planes in the campaign** is on too ([campaign-planes.md](campaign-planes.md)).

## What it takes
A `.zip` or folder in any layout, as long as each pack's files are beside their `contentmeta.xbx`:

| Pack | Content | Pack | Content |
|---|---|---|---|
| `4d53002101000001` | Firebrand | `4d53002101000005` | Vampire |
| `4d53002101000002` | Fury | `4d53002101000006` | Hellhound |
| `4d53002101000003` | Caverns | `4d53002101000007` | Lost Plateau |
| `4d53002101000004` | Chicken Pox and Gun Heist | `4d53002101000008` | Badlands |

and the USA (NTSC) title update: `autoupdate.zip` and its `default.xbe` (SHA-1 `9da1a0e1...`). Packs `01000102` and `01000103` are the Japanese
editions of the Fury and Caverns; they are left out. A part of the set works too: without the title update, only the maps
can be played. The European title update has the same data but another program, which the merge below does not know.

## What it checks
- Only the eight packs and the update as they were published are taken. Each `contentmeta.xbx` holds a list of its files with their
  sizes and SHA-1s, and `dlc.cpp` knows the SHA-1 of each list, so a changed file is refused also when the list was changed with it.
  The signature in front of the list is not compared, as every console makes its own. The known SHA-1s come from one copy of the
  downloads. If another genuine edition turns up, the log has its list's SHA-1.
- The files are checked at the import and again at each start with the DLC on (about 0.1 s). When the game restarts itself for a
  mission, only their sizes are.
- Files that are not on a known list are not unpacked. An import takes no `.zip` over 512 MB and stops after reading that much. Only one
  runs at a time, also when the game is open twice.
- The game's program must be a known one too: the USA disc, the USA disc as extract-xiso writes it, or the Australian Xbox Store
  version. After the merge the result's SHA-1 is checked. If anything differs, or the update's data cannot be put on the hard disk,
  the game starts without the update, and the log says why.
- Nothing that comes with the files is run. File names from a zip are used only when they are plain names.

## Where things go
- `dlc\installed\`: the imported files. This is the only place the import writes to. A pack that is there is replaced only when the new
  copy is complete.
- `hdd\E\TDATA\4d530021\$C\<pack>` and `$u`: where the game looks for them, as on the console's hard disk. At each start with the DLC on
  they are put there (as a second name of the same file, or a copy if the drive cannot do that); with it off they are taken away.
  A pack or update that a player put there by hand is never replaced or removed; the game uses it as it is.
- `hdd\dlc-packs.txt` and `hdd\dlc-update.txt`: what the port put there (the SHA-1 of each `contentmeta.xbx`), so that it can be taken
  away again, also after the `dlc` folder was deleted.
- Saves, the disc image and the game's files are not touched.

## Formats
`contentmeta.xbx`, little-endian: 20 bytes signature; `XCSF`; at 0x18 the size of the signed part; at 0x24 the title id; at 0x28 the pack's
id (64 bits, 0 for the update); at 0x34 and 0x50 two parts (offset, size, SHA-1): the names shown, and the file list. The signature
is HMAC-SHA1 of the signed part, with HMAC-SHA1(hard disk key, title id) as its key. A console makes it when it saves a
download, so a copy from another console has the wrong one. The port's hard disk key is all zeros; the import signs for it.

## The title update
The update is not a patch. It is a second, whole `default.xbe` that the console started in place of the disc's, linked anew, so most
functions have moved. The port's hooks are at the disc's addresses. So `src/common/xbe_merge.cpp` keeps the disc's program as it is and adds the
update's changes to it, in memory, before the recompiler reads it:

- a section `.updt` with the functions the update changed or added, and `.updd` with their data;
- in each disc function the update replaced, a jump to the new one;
- where the port hooks code inside a replaced function, or looks at a call's return address, that piece stays at the disc's address and the
  new function goes through it (the health cheat, the HUD markers of the wide view);
- every address and distance in the copied blocks brought up to date.

`config/title_update.txt` lists where all of that goes: addresses and sizes, no byte of either program. It was made by comparing the two
programs function by function. CMake puts the list in the executable. `config/game.toml` names `.updt` as a code section; without the
DLC there is no such section, and the recompiler gives the same code as before.

The update also brings data, `autoupdate.zip`, whose files win over the disc's, `ca/res/game.db` with a new campaign's start values among
them. A part of the port that changes such a file for the player calls `dlc::UseUpdateCopy` with a folder that has its own `autoupdate.zip` and
`contentmeta.xbx` (listed and signed again) before `dlc::Prepare()`. Its `done.txt` has three lines, each a name and a SHA-1:
`update` (the imported `contentmeta.xbx`), `contentmeta.xbx` and `autoupdate.zip` (the copy's). If the copy is missing or anything in
it does not match, the imported update is used and the log says so. The imported files are never changed.

The sdk's part is one hook, `GameInfo::program`, called with the xbe before it is translated, and a SHA-1 that uses the processor's own
instructions where it has them: the game checks the three map packs, 25 MB each, every time it starts.

## Tests
- `tools\test_xbe_merge.ps1` builds `work\test_xbe_merge.exe <title_update.txt> <update default.xbe> <disc default.xbe>...` (needs the player's
  files): the three supported programs give the expected SHA-1s; changed or cut-short files and damaged lists are refused.
- Import, by hand: a folder and a `.zip` of the whole set, a zip cut short, a pack with 5,000 bytes overwritten, two packs without the title
  update, a folder without DLC.
- Import and hard disk, by a test program: a changed plane with a list to match, the European update, an import that cannot be finished,
  files deleted, cut short or changed after the import, packs and an update put there by hand, the update's data missing or not writable.
- In the game, on Windows 11 with a GeForce RTX 5090, with the files of the USA disc (the extract-xiso one):
  - next to 1.28.0 without the DLC, on short flights: the money, tokens, ammo and boost cheats, F5 to F10, 21:9 at 120 fps, 4:3 at 30 fps and
    side by side 3D at 240 fps. No difference seen. The health cheat switches on at the start of a flight, as without the DLC.
  - loading, the time from a restart to the first 3D scene, the middle one of 8: 0.98 s with the DLC, 0.90 s without.
  - a campaign begun with the DLC on goes on with it off; the save file did not change.
  - with a build on 1.27.1: a whole Chicken Pox match on Badlands with the Firebrand and Hellhound (System Link, two local players), a whole Gun
    Heist match on Lost Plateau with the Fury and Vampire, Caverns in Split Screen. With the DLC off again, the modes, maps and planes looked
    at were the disc's.
- RecompLauncher 0.95.0-beta.2 with a local build: the option is off by default, the setup step imports the `.zip` and switches it on, and
  the game's settings page switches it off.
- With the Australian Xbox Store version's files, on 1.27.1: the port's own build of the merged program, and a whole Chicken Pox match on Lost
  Plateau with the Fury and Vampire.
- Without the title update: the three maps are listed in Split Screen (with the text of another map below them), and Lost Plateau flies.
- The campaign with the DLC on: the hangar with an older save, and the start of a new campaign's first mission.
- `UseUpdateCopy`, with a test build that stops before the game: the copy put in place, built again, switched off, deleted, unfinished,
  changed afterwards, wrongly signed and made from another update; and the `dlc` folder deleted by hand.
- Not tested: VR, the other 3D modes, the cheat for all planes, the launcher's file dialog, starting the game from RecompLauncher and installing it
  from its catalog, two PCs over a network, a game between players with and without the DLC, Xbox Live replacements, and a match with the
  untouched USA disc program (its merge is only checked by SHA-1).

## Linux, macOS and Android

Only the planes can be used there, through the [campaign planes mod](campaign-planes.md): the title update is not merged
into the game's program, and there is no second controller for split screen. The planes wear the download's own paint.

- Android: on the start screen, "Import downloaded content (.zip)", then switch on Campaign planes.
- Linux and macOS: put the .zip (or the pack folders) in the folder `dlc` of the port's data folder, and set
  `campaign_planes = true` in `settings.toml` (or pass `--campaign_planes`). It is imported at the next start.
