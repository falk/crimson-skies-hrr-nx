# Contributing

Thank you for wanting to help. The maintainer's own work is now bug fixes; contributions from others, including
new features, are welcome. For a large change, please open an issue first so we can agree on it before you write it.

## Never include game files

No disc images, game files, textures, audio, `CrimsonSkies.dll`, or code translated from the game's executable,
in a commit, an issue or a pull request. Never commit anything from `assets/`, `generated/` or `out/`.

## Making a change

- Build as described in the README under "Building from source". [docs/MAINTAINING.md](docs/MAINTAINING.md) says
  where things are.
- Changes to the recompiler or runtime (`sdk/`) go to
  [nacholuver1/XboxXBERecomp](https://github.com/nacholuver1/XboxXBERecomp), branch `crimson-skies`, as their own
  pull request. Open the game pull request here against `main`.
- New features are **off by default**, so players who change nothing see no difference.
- A new player option needs a settings key, a command-line flag, and its entry in the README and
  `recomplauncher.json`.
- Reuse only code whose license allows it (MIT, BSD and similar) and credit it. No GPL or unlicensed code.

## In your pull request, say

- what changes for the player;
- what you tested, and on what hardware and operating system;
- what you could not test.

The maintainer may not have your hardware (there is no Mac here, for example). Such features are marked
experimental or community supported.

## AI assistance

This project is built with AI help and says so. You may use it too; please say that you did, and only send what
you have checked yourself.

Contributions are released under the project's [MIT license](LICENSE).
