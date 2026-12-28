# Xbox and xemu saves (issue #18)

## What was wrong

A save folder from a real Xbox or xemu (`UDATA\4d530021\<save id>\`, with `SaveMeta.xbx` and `CrimsonData.txt`) has the
same layout as this port's, but the game refused it ("Unable to load saved game").

`CrimsonData.txt` ends with a 20-byte HMAC-SHA1 of the text before it. The game's own XAPI code (`XCalculateSignature`)
signs and checks it with `XboxSignatureKey`, the title key from the XBE certificate (certificate +0xC0). It is the same on
every console, so saves roam between consoles and xemu. The runtime left that kernel export at zero, so the port signed
with a zero key and rejected any save signed with the real one (and its own saves would not load on a console).

Checked 2026-12-13 with the retail `default.xbe` (certificate key `04a3c2a6...`):
- the port's old saves carry HMAC(zero key, text);
- a save re-signed with the certificate key loads;
- a save with a signature matching neither key fails with "Unable to load saved game".

## What changed (SDK fork, `runtime/kernel/savesig.cpp`)

- At boot `XboxSignatureKey` and `XboxAlternateSignatureKeys` are filled from the XBE certificate.
- Saves written by older builds (zero-key signature) are re-signed once at start. The whole save folder is copied first
  to `hdd\save-backup\zero-key-signatures-<time>\`. Files that already verify with the real key are never touched.

## Importing a save

Experimental: the launcher's "Import a save" row (or `--import-save [folder]`; without a folder, the Xbox Store
version's saves on this PC) copies a save and signs the copy with the game's key, so a save that another copy of the
game made is accepted (`src/common/save_import.cpp`). The source is not changed and a different save of the same player
is never overwritten. Confirmed with a real Xbox Store save (issue #18, 2026-12-26);
xemu and Xbox saves are untested. The steps below copy a save by hand, which only works for a save signed with the same key.

The save folder name is derived from the player name by the game, so copy the folder as it is.

1. Close the game. Back up `hdd\E\UDATA` (the launcher's Saves row opens it).
2. Copy the save folder (e.g. `A1B2C3D4E5F6`) into `hdd\E\UDATA\4d530021\`. From xemu, take it from the virtual E: drive
   (`E:\UDATA\4d530021\`, e.g. over FTP; see xemu's FAQ). Only the save folders are needed, not `SaveImage.xbx` etc.
3. Start the game: the player is in Select a Player.

Saves moved the other way (port to Xbox or xemu) now carry the real signature as well.

## Experimental: the key may be wrong

Codex's pre-release review (2026-12-13) pointed out that the Xbox kernel does not use the certificate's key as it
stands: it derives `XboxSignatureKey` as HMAC-SHA1(`XboxCertificateKey`, certificate key), `XboxCertificateKey` being a
fixed secret inside the kernel (Cxbx-Reloaded's `SetupPerTitleKeys` does this, with that secret left at zero). This
build uses the certificate key directly, so saves from a real Xbox or xemu (which runs the real kernel) may still be
refused, and the re-signing of this port's old saves would then need doing again with the derived key. Releases call
this experimental. Fixing it needs the kernel's `XboxCertificateKey` (it can be read from the user's own BIOS dump;
never download one) and a test with a real save.

## Not covered

- Saves signed non-roamably (console HD key) cannot be verified anywhere else; this game does not use that mode.
- No real console or xemu save was available: the checks above use the port's own saves re-signed with the certificate
  key. A report from a player with a real save is still welcome.
- `XboxLANKey` is still zero (System Link).
