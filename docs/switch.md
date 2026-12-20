# Switch settings and troubleshooting

Pause and open **Settings**. Use Up and Down to move through both columns and Left and Right to change a value.
From **Vibration**, press Up to jump to **Handheld Res**. The Switch saves graphics changes
to `settings.toml` in the background. Allow a second for changes to take effect.

| Graphics option | Choices |
| --- | --- |
| SSAO | Turn contact shading on or off. |
| SMAA | Turn edge smoothing on or off. |
| Anisotropic | **Game** uses the original sampler settings. Choose 2×, 4×, 8× or 16× to sharpen distant surfaces. |
| Shadow Scale | Choose 1× to 4× the original shadow map dimensions. |
| Soft Shadows | Smooth shadow edges at scales above 1×. |
| Handheld Res | **Auto** favors smooth motion. **Sharp** keeps at least 85% resolution. **Fixed** locks the scene to 720p. |

## Optional settings

Edit `/switch/crimsonskies/settings.toml` before launch. The game uses these defaults for missing keys.

| Setting | Default | What to change |
| --- | --- | --- |
| `game_fps` | 60 | Set to 30 for the original frame rate. |
| `anisotropic_filtering` | 8 | Try 4 to reduce GPU load on ground and water. |
| `handheld_drs` | 0 | 0 for Auto, 1 for Sharp, 2 for Fixed. |
| `soft_shadows` | true | Filter shadow edges when the shadow scale exceeds 1×. |
| `shadow_scale` | 4 | Lower to 2 for smaller shadow maps. |
| `ssao` | true | Set to false to remove contact shading. |
| `smaa` | true | Set to false to disable edge smoothing. |
| `hd_rumble` | true | Set to false to restore the original vibration balance. |
| `crash_rumble` | true | Set to false for shorter impacts. |

## Handheld resolution

The 3D scene starts at 1280×720. The HUD stays at full resolution when the scene scales down.
To override the starting mode for a benchmark, add one of these lines to `/switch/crimsonskies/env.txt` and restart the game.
Remove the line to use the saved menu setting. Docked mode ignores this override.

| Line | Handheld behavior |
| --- | --- |
| `CS_HANDHELD_DRS=adaptive` | Lower resolution after two consecutive GPU samples above 15 ms. Keep at least 85% of each dimension. |
| `CS_HANDHELD_DRS=fixed` | Keep the 3D scene at 720p, even during heavy effects. |
| `CS_HANDHELD_DRS=legacy` | Lower resolution after one GPU sample above 13.8 ms. Keep at least 70% of each dimension. |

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
