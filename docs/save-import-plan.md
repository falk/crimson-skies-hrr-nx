# Save import (issue #18)

A save from another copy of the game (Xbox Store / PC Backward Compatibility, xemu, Xbox) is refused because its
20-byte signature was made with another key. Import copies it and signs the copy with this game's certificate key.
NathanD19 confirmed on #18 (2026-12-27 UTC) that this alone makes a Store save load.

## Pass criteria (written before any run)

Automatic (`tools/test_save_import.ps1`, synthetic saves):
1. A save folder and a Store `wgs` folder each import; the copy verifies with the key; the text is byte-identical.
2. The source is unchanged.
3. An existing, different save with the same id is not touched.
4. A second import of the same source does nothing, also after the imported save was played on.
5. Damaged or hostile input (truncated index, huge counts, unsafe names, a file that is no save) imports nothing and
   does not crash.

In the game (ask before launching): a real save of this port, re-signed with the wrong key and wrapped as a Store
folder, imports and loads. Then NathanD19 tries a real Store save; until then the feature is "experimental".

## Format

`wgs\<user>\containers.index` + one GUID folder per container with `container.N` and GUID-named blobs. Layout as read by
Z1ni/XGP-save-extractor (MIT); written fresh here. Which names this game's wrapper stores is not known, so the two files
are recognised by content, and the save id is the `4d530021\<12 hex>` found in the index.

## Not verified (no real Store save here)

The automatic tests write the Store layout from the same reading as the reader, so they cannot show a real one imports.
Assumed: the binary layout above; blobs are the raw save files, one container per save; the container name holds
`4d530021\<id>`; the package folder is `Xbox360BackwardCompatibil.*CrimsonSkies*`. The log lists names, sizes and first
bytes so one tester's log settles them. Cheapest check first: a names-and-sizes listing of a real `wgs` folder.

## Result

2026-12-26: NathanD19 imported a real Xbox Store save (Australian copy) with v1.27.1-save-test2 (issue #18). Released in 1.28.0.
