# Switch settings and troubleshooting

Pause and open **Settings**. Choose **Phosphor** for a subtle glow and scanlines. **Off** keeps
your preferred **CRT Strength**. **Color Grade** works independently. Try 35% to start.

## Optional settings

Edit `/switch/crimsonskies/settings.toml` before launch. The game uses these defaults for missing keys.

| Setting | Default | What to change |
| --- | --- | --- |
| `game_fps` | 60 | Set to 30 for the original frame rate. |
| `anisotropic_filtering` | 8 | Try 4 to reduce GPU load on ground and water. |
| `shadow_scale` | 4 | Lower to 2 for smaller shadow maps. |
| `ssao` | true | Set to false to remove contact shading. |
| `smaa` | true | Set to false to disable edge smoothing. |
| `hd_rumble` | true | Set to false to restore the original vibration balance. |
| `crash_rumble` | true | Set to false for shorter impacts. |

## Cutscenes

The original movies play at about 30 fps. Widescreen cutscenes use the full screen width.
A thin black strip can remain above and below pictures wider than 16:9. Full-height 4:3
movies, including the map transitions and credits, have bars on the sides. The game draws
subtitles separately so they stay visible.

## Troubleshooting

- **Game won’t start** — Use application mode and check the [SD card layout](../README.md#install-and-play).
- **Mission loads an older build** — Replace the NRO on the SD card even when testing over nxlink.
- **No vibration** — Check **Vibration** in Settings. Switch Lite needs an external controller with rumble.
- **Reporting a crash** — Include the mission and what happened. Use `nxlink -s` for live diagnostics.
  Release builds write to `/switch/crimsonskies/logs/` only with `XBE_SD_LOG=1` in `env.txt`.
  Set `DEBUG=1`, `PROFILE=1` or `PROF=1` when running `docker/build.sh` or `switch/build.sh` to enable SD logging automatically.
  Set `XBE_SD_LOG=0` in `env.txt` to disable those logs. Using a saved PGO profile alone does not enable logging.
  Set `XBE_LOG=1` for more detail. Atmosphère saves crash reports in `/atmosphere/crash_reports/`.

## Mission checkpoints

The game saves a 14 MiB mission snapshot to `Z:\checkpoint.dat` during loading. The Switch build reserves
up to 15 MiB of RAM for that file and serves restarts through the same handle. It falls back to SD if the
allocation fails or the snapshot outgrows the buffer. Persistent saves on `U:` still use the SD card.
