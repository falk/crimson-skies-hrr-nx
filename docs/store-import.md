# Xbox Store version import (issue #16)

The Xbox app on Windows ("Xbox Backward Compatibility on PC", 2026) installs Crimson Skies as a **GOD / PIRS package**:
`<drive>:\XboxGames\<game>\Content\Game\DefaultPackage` plus `DefaultPackage.data\Data0000..Data0025`. The port cannot
read that directly, so it converts it once into a normal disc image, `assets\CrimsonSkies.iso` (about 4.4 GB), which it
already reads. Windows only. The package holds the same untouched USA retail `default.xbe` (SHA-1 65f5d29d...) as the
disc, verified on a real install by the reporter of issue #16.
The Australian Store's copy (SHA-1 05f06eee..., issue #24) is accepted too: the same program with another region certificate.

Written with AI assistance (Claude), from the format as the reporter's install showed it. No code of another launcher
is used.

## Using it
- Launcher: the **Xbox Store version** row. Enter finds the install on your drives (the Xbox app's games folder from each
  drive's `.GamingRoot`, else `XboxGames`) or asks for the `DefaultPackage` file. The bar shows progress; Enter again
  stops it. When it finishes, the new image becomes your game.
- Command line: `CrimsonSkies.exe --import-store [<DefaultPackage>] [--verify-only]` (no window; `progress <0-1> <text>`
  lines; exit 0 on success). `--verify-only` reads and checks everything and writes nothing: run it first on a new
  install and send the log (`logs\`) with a bug report.
- `--game <DefaultPackage or its folder>` imports on first use, then starts the game from the image.
- RecompLauncher: the setup step's "Import the Xbox Store version" option.

## What it checks
Header (magic, content type 0x5000, title id 0x4D530021), the sizes of every data file, the root hash, each master
table's link to the next, every sub-table and every 4 KiB block against its SHA-1; the disc descriptor at the start of
the data; the finished image's folders and files; and `default.xbe`'s SHA-1 against the supported builds (checked
**before** anything is written, so another region or build fails in seconds). A different build shows "only the USA
retail release works". The hash chain proves the package is intact and self-consistent, not that it came from Microsoft.

## Safety
It writes only `assets\CrimsonSkies.iso`, through a staging file `CrimsonSkies.import-<pid>-<tick>.tmp` in the same folder,
published by a rename that never replaces an existing file. Free space and FAT32 are checked first; a stopped,
failed or killed import leaves no image (a dead run's staging file is removed at the next import once it is 10 minutes
old). Settings and saves are never touched. Package files are opened read-only.

## Format (as used)
Header: "PIRS", content type u32 BE at 0x344, title id at 0x360, root hash at 0x37D, block count (u24 BE) at 0x392, file
count (u32 BE) at 0x39D, total size (u64 BE) at 0x3A1, u32 BE 1 at 0x3A9. Each data file: 4 KiB blocks, a master table,
then groups of a sub-table (204 SHA-1) and 204 data blocks, 203 groups per file; the master's last slot holds the SHA-1
of the next file's master. The data blocks in order are the disc's game partition from sector 32 (volume descriptor at
byte 0); the image is 0x10000 zero bytes followed by them.

## Tests
`work\store_import_test.py` (needs `tools\test_store_import.ps1` built, no game): a synthetic package with a real hash
chain made by `work\god_synth2.py` from a small fake xiso; byte-for-byte comparison, every hash level corrupted,
truncated or missing files, wrong header values, bad descriptor, extent outside the image, Unicode paths, cancel, two
imports at once, verify-only, a foreign file in the way. Not covered by tests: a full disk (the free-space check and
write errors are handled in code), FAT32, and the Xbox app holding the files.
