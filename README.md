# Vita Auto Launcher

A taiHEN plugin for PS Vita that opens your own launcher instead of LiveArea, on boot and whenever you close a game or homebrew. An optional second plugin blacks out LiveArea in between, so the switch looks like it all happens inside your launcher.

![Booting into PS5ita and starting a game on a real PS Vita](docs/demo-ps5ita-2.webp)

Recorded on a real PS Vita. [Watch the full video](https://github.com/Fanatiikon/PS5ita/releases/download/v2.0.0/PS5ita-showcase.mp4). The artwork shown is not included.

Comes with a companion app (VPK) that installs, updates and removes it, and picks your launcher, all on the Vita.

**Looking for a launcher?** [PS5ita](https://github.com/Fanatiikon/PS5ita) is a lightweight PS5-style launcher that supports all of these features, and a working example if you want to add them to your own.

- [What you get](#what-you-get)
- [Installation](#installation)
- [Using it](#using-it)
- [The black cover](#the-black-cover)
- [For launcher developers](#for-launcher-developers)
- [Building](#building)
- [Requirements](#requirements)

## What you get

| File | Required? | What it does |
|------|-----------|--------------|
| `VALConfigurator.vpk` | **Start here** | The app. Installs, updates and removes the plugins, and chooses your launcher. It has both plugins inside. |
| `VitaAutoLauncher.suprx` | Only for installing by hand | The plugin. Opens your launcher on boot and after games. |
| `ValCover.skprx` | Optional | Kernel plugin that hides LiveArea behind a black screen. |

When updating, replace `VitaAutoLauncher.suprx` and `ValCover.skprx` together.

Download them from the [releases page](https://github.com/Fanatiikon/vita-auto-launcher/releases).

## Installation

**With PS5ita:** go to **Settings → Vita Auto Launcher → Install**, then restart. That's all.

**With any other launcher:**

1. Install `VALConfigurator.vpk` with VitaShell and open it.
2. Choose **Install**, then restart when it asks.
3. Open the app again and pick your launcher.

Your plugin settings are backed up first (`config.txt.val-backup`), and only Vita Auto Launcher's own lines are changed. To update or uninstall, open the app and press **Square**.

### By hand

1. Copy `VitaAutoLauncher.suprx` to `ur0:/tai/`. If you want the black cover, copy `ValCover.skprx` there too.
2. Edit `ur0:/tai/config.txt`:
   ```
   *KERNEL
   ur0:tai/ValCover.skprx

   *main
   ur0:tai/VitaAutoLauncher.suprx
   ```
   Skip the `*KERNEL` lines if you are not using the black cover. Put `VitaAutoLauncher.suprx` before any other `*main` entries. (If you have a `ux0:/tai/config.txt`, taiHEN reads that one instead.)
3. Install `VALConfigurator.vpk` with VitaShell, open it and choose your launcher.
4. Reboot.

**If something goes wrong:** power the Vita off and hold **L** while turning it on. It starts without plugins, and you can remove the lines from `config.txt`.

## Using it

**Boot into a launcher (e.g. RetroFlow).** On boot the plugin opens your launcher instead of LiveArea. When you start a game from it and later close that game, you are taken back to the launcher. Closing the launcher itself leaves you on LiveArea, as that is treated as intentional.

**Press PS twice** to bring your launcher up from anywhere; a game that is open stays paused behind it. (Needs `ValCover.skprx`.)

**The pause menu.** In a big game that closes your launcher to get enough memory, PS twice shows a menu over LiveArea instead: Resume, Close, or switch to a recent game (it asks before closing). Use touch, or X and O. A launcher can supply its own picture for it (see `valmenu.h`), and the loading artwork shown while a game starts.

**PSP games** (Adrenaline) are covered too, including the first start after a restart.

**Boot straight into a game.** Set the game as the configured app. The Vita boots into it, and closing it returns you to LiveArea.

### Configurator

| Button | Action |
|--------|--------|
| Up / Down | Browse installed apps |
| Confirm (X or O, as set in your Vita's system settings) | Select as launcher |
| Triangle | Toggle plugin enabled/disabled (persists across reboots) |
| Square | Install, update or uninstall the plugins |
| Cancel (the other one) | Exit / back |

### Bypasses

| Input | Effect | How to trigger |
|-------|--------|----------------|
| SELECT | Skip the next redirect only | Hold SELECT while booting or closing a game |
| L + R | Disable all redirects until the next reboot | Hold L + R while booting or closing a game |
| Triangle in configurator | Disable until you turn it back on | The header turns red while disabled |

## The black cover

Without it, LiveArea is visible for a moment every time the Vita switches between your launcher and a game. With `ValCover.skprx` installed, the screen stays black instead:

- **When you close a game**, until your launcher appears.
- **When the Vita boots**, if the lock screen is disabled with [NoLockScreen](https://github.com/TheOfficialFloW/VitaTweaks). With a normal lock screen nothing is covered at boot, so you can still unlock.
- **When your launcher starts a game**, if the launcher supports it (see [below](#hiding-livearea-when-starting-an-app)).

If your launcher is [PS5ita](https://github.com/Fanatiikon/PS5ita), the boot screen shows its logo instead of plain black. The picture is built into the plugin; `kernel/make_logo.py` makes it.

You are never stuck on black: it always times out (a few seconds, or at most about 15 at boot), pressing **PS** lifts it straight away, and holding **SELECT** skips it along with the redirect.

To turn it off without uninstalling, create an empty file at `ux0:/data/VitaAutoLauncher/nocover`.

**How it works.** LiveArea draws on a display layer that an ordinary user plugin cannot draw over. The kernel plugin hooks `ksceDisplaySetFrameBufInternal` and, while covering, paints LiveArea's frames black just before they are shown. Other apps' frames are never changed, and the cover ends as soon as the next app draws. The user plugin tells it when to start, including the moment LiveArea asks for a game to be closed, before the closing animation can be seen.

## For launcher developers

Any app works as a launcher without changes. The following are optional extras that make yours behave better. They are plain files in `ux0:/data/VitaAutoLauncher/` (create the folder first if needed), apart from the cover call.

| File | Written by | Purpose |
|------|-----------|---------|
| `config.txt` | Configurator | Title ID of the launcher (9 characters) |
| `disabled` | Configurator or you | If present, the plugin does nothing |
| `nocover` | You | If present, LiveArea is not blacked out |
| `boot/<TITLEID>` | Plugin | "The Vita has just booted", for the configured launcher |
| `launched` | Your launcher | "I am about to start this app" |
| `return` | Your launcher | "Reopen me after the system app I am about to open" |
| `played.txt` | Plugin | Time spent in apps, as lines of `TITLEID seconds`. Read it and delete it |
| `timing` | Plugin | Created when it reads `launched`: it is counting play time, so you don't have to |

### Launchers that stay open

A launcher built to run as a system app is paused while a game runs, instead of closing. The plugin brings it back when the game is closed. Such a launcher should not exit after starting an app, and should call `valCoverHide` once it has drawn again, because the cover cannot tell when a system app draws. [PS5ita](https://github.com/Fanatiikon/PS5ita) works this way.

### Telling the plugin what you are starting

Write the app's title ID to `launched` just before starting it. The plugin then keeps track of it even if the user presses PS while it is still loading, and brings your launcher back when it is closed. Without this, an app that never reached the screen can go unnoticed.

### Hiding LiveArea when starting an app

Call `valCoverShow` just before launching. The screen stays black until the new app draws its first frame.

1. Copy [`kernel/valcover.h`](kernel/valcover.h) into your project.
2. Link against `libValCover_stub_weak.a` ([build](#building) this repository to get it, from `build/kernel/stubs/`). Because it is a weak import, your app still runs for people who don't have the plugin.
3. Build your app as unsafe homebrew (`vita_create_self(eboot.bin YourApp UNSAFE)`).

Both plugins need to be installed for the cover to appear.

**Check that `ValCover.skprx` is loaded before calling it:** calling a plugin that isn't there crashes your app.

```c
#include <psp2/vshbridge.h>         // link SceVshBridge_stub

int found[2] = { 0, 0 };
int have_cover = _vshKernelSearchModuleByName("ValCover", found) >= 0;
```

`valCoverShow` returns the plugin's version (`VALCOVER_VERSION` in `valcover.h`). Only call `valCoverResume` or `valCoverPsTwice` if it is at least that: older versions don't have them.

```c
#include <stdio.h>
#include <psp2/appmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include "valcover.h"

#define VAL_DIR "ux0:data/VitaAutoLauncher"

void launch_app(const char *titleid) {
    // Tell the plugin what is starting.
    sceIoMkdir(VAL_DIR, 0777);
    SceUID fd = sceIoOpen(VAL_DIR "/launched", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (fd >= 0) {
        sceIoWrite(fd, titleid, 9);
        sceIoClose(fd);
    }

    // Cover LiveArea until the app draws, unless the user turned that off.
    SceIoStat st;
    if (sceIoGetstat(VAL_DIR "/nocover", &st) < 0)
        valCoverShow(5000);         // milliseconds, 5000 at most (only if have_cover)

    // Launch, then exit so the Vita doesn't ask to close the launcher first.
    char uri[32];
    snprintf(uri, sizeof(uri), "psgm:play?titleid=%s", titleid);
    if (sceAppMgrLaunchAppByUri(0xFFFFF, uri) >= 0) {
        sceKernelDelayThread(10000);
        sceAppMgrLaunchAppByUri(0xFFFFF, uri);      // in case the first is lost as we exit
        sceKernelExitProcess(0);
    }

    // The launch failed: undo.
    valCoverHide();                 // only if have_cover
    sceIoRemove(VAL_DIR "/launched");
}
```

### Coming back from a system app

The plugin ignores system apps such as Settings. If your launcher opens one and wants to be reopened when it is closed, create the empty file `return` just before launching it.

### Knowing the Vita has just booted

On every boot the plugin creates an empty file in `boot/`, named after the configured launcher's title ID. To do something only on the first start after a boot (a welcome screen, for example), check for your own file and delete it:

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
docker build -t val-build -f Dockerfile.build .
docker run --rm -v "$PWD":/build val-build sh -c "cmake -B build && cmake --build build"
```

Outputs:
- `build/plugin/VitaAutoLauncher.suprx`
- `build/kernel/ValCover.skprx`
- `build/kernel/stubs/libValCover_stub_weak.a` (for launchers that call the cover)
- `build/configurator/VALConfigurator.vpk`

## Requirements

- PS Vita with HENkaku or Ensō (firmware 3.60 or 3.65). The black cover has so far only been tested on a PS Vita 1000 running 3.65.
- taiHEN
- Docker (for building)

## Credits

Vita Auto Launcher began as a fork of [vita-auto-launcher](https://github.com/rnikoopour/vita-auto-launcher) by Reza Nikoopour. The original plugin, which opens your chosen app when the Vita starts and again when a game closes, is his work, and this project would not exist without it. Thank you.

The plugin and the configurator app are his. This fork adds the black cover over LiveArea (the `ValCover` kernel plugin), the pause menu, PS button handling and support for launchers that stay open, and extends the configurator so it can install and update the plugins on the Vita itself.
