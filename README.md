# Vita Auto Launcher

A taiHEN plugin for PS Vita (firmware 3.60, HENkaku/Ensō) that replaces the default LiveArea launcher with a custom launcher on boot and whenever you return from a game or homebrew.

Comes with a companion configurator app (VPK) for selecting the launcher from within the Vita.

## Components

### Plugin — `VitaAutoLauncher.suprx`

Runs inside SceShell and redirects to a configured app on boot and whenever you return to LiveArea.

**Scenario A — Boot into a launcher (e.g. RetroFlow)**

Set the configured app to a game launcher like RetroFlow. On boot the plugin opens RetroFlow instead of LiveArea. When you launch a game from RetroFlow and later exit it, the plugin redirects you back to RetroFlow. Pressing Home from within RetroFlow itself returns you to LiveArea normally — the redirect only fires when something launched *from* RetroFlow exits.

**Scenario B — Boot directly into a game**

Set the configured app to a specific game. The Vita boots straight into it. Exiting the game returns you to LiveArea (no redirect back in — pressing Home or quitting the configured app is treated as intentional).

The redirect fires as soon as the plugin confirms no other app is launching — typically instant when a launcher is involved, or within about a second otherwise.

### Configurator — `VALConfigurator.vpk`

A vita2d app for configuring the plugin without editing files.

| Button | Action |
|--------|--------|
| Up / Down | Browse installed apps |
| O | Select as launcher |
| Triangle | Toggle plugin enabled/disabled (persists across reboots) |
| X | Exit |

## Bypasses

| Input | Scope | How to trigger |
|-------|-------|----------------|
| SELECT | Skip the next redirect only — resumes normally after | Hold SELECT while booting or exiting a game |
| L + R | Disable all redirects until the next reboot | Hold L + R while booting or exiting a game |
| Triangle in configurator | Disable persistently across reboots | Toggle in the configurator (header turns red when active) |

You can also create `ux0:/data/VitaAutoLauncher/disabled` manually to persistently disable without opening the configurator.

### Telling the plugin what you launch (optional)

Just before starting an app, a launcher can write that app's title ID to `ux0:data/VitaAutoLauncher/launched`. The plugin then tracks it even if the user presses PS while it is still loading.

### Black cover (optional) — `ValCover.skprx`

A small kernel plugin that blacks out LiveArea while the launcher is being reopened. A launcher can also call `valCoverShow` (see `kernel/valcover.h`, link `libValCover_stub_weak.a`) just before starting an app, to hide LiveArea until the app draws. Copy it to `ur0:/tai/`, add `ur0:tai/ValCover.skprx` under `*KERNEL` in `config.txt`, and reboot. Without it everything else works as before.

## Installation

### Plugin

1. Copy `VitaAutoLauncher.suprx` to `ur0:/tai/`
2. Add to `ur0:/tai/config.txt` under `*main`, before any other entries:
   ```
   *main
   ur0:tai/VitaAutoLauncher.suprx
   ```
3. Reboot

### Configurator

Install `VALConfigurator.vpk` normally via VitaShell or a package manager.

## Data files

| Path | Purpose |
|------|---------|
| `ux0:/data/VitaAutoLauncher/config.txt` | Title ID of the launcher to redirect to (9 chars) |
| `ux0:/data/VitaAutoLauncher/disabled` | If present, plugin is disabled |
| `ux0:/data/VitaAutoLauncher/nocover` | If present, LiveArea is not blacked out while returning to the launcher |
| `ux0:/data/VitaAutoLauncher/boot/<TITLEID>` | Boot note for the configured launcher (see below) |

## For launcher developers

### Coming back from a system app
The plugin ignores system apps (Settings and the like). If your launcher opens one and wants to be reopened when it is closed, create the empty file `ux0:/data/VitaAutoLauncher/return` just before launching it.

### Knowing the Vita has just booted

On every boot the plugin creates an empty file named after the configured launcher's title ID. To do something only on the first start after a boot (a welcome screen, for example), check for your own file and delete it:

```c
#define BOOT_NOTE "ux0:data/VitaAutoLauncher/boot/ABCD12345"  // your title ID

SceIoStat st;
int fresh_boot = sceIoGetstat(BOOT_NOTE, &st) >= 0;
if (fresh_boot)
    sceIoRemove(BOOT_NOTE);
```

## Building

Requires Docker.

```sh
make          # build Docker image and compile everything
make clean    # remove build directory
```

Outputs:
- `build/plugin/VitaAutoLauncher.suprx`
- `build/configurator/VALConfigurator.vpk`

## Requirements

- PS Vita with HENkaku or Ensō (firmware 3.60)
- taiHEN
- Docker (for building)
