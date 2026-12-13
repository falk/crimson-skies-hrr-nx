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

## Troubleshooting

- **Game won’t start** — Use application mode and check the [SD card layout](../README.md#install-and-play).
- **Mission loads an older build** — Replace the NRO on the SD card even when testing over nxlink.
- **No vibration** — Check **Vibration** in Settings. Switch Lite needs an external controller with rumble.
- **Reporting a crash** — Include the mission, what happened, and the latest log from
  `/switch/crimsonskies/logs/`. Atmosphère saves crash reports in `/atmosphere/crash_reports/`.

## Mission checkpoints

The game saves a 14 MiB mission snapshot to `Z:\checkpoint.dat` during loading. The Switch build reserves
up to 15 MiB of RAM for that file and serves restarts through the same handle. It falls back to SD if the
allocation fails or the snapshot outgrows the buffer. Persistent saves on `U:` still use the SD card.
