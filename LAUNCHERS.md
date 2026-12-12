# Making a launcher work with Vita Auto Launcher

Any launcher works with VAL as it is: it is opened at startup, after a game closes, and
when PS is pressed twice (with a Resume / Close menu during a game). These extras are
for launcher developers.

## Black screen when starting a game

VAL does this by itself: it sees your launcher call `sceAppMgrLaunchAppByUri`. To do it
yourself, earlier (while you are still on screen), link `libValCover_stub_weak.a`, include `kernel/valcover.h`, and call this right before
launching:

```c
valCoverShow(5000);     // lifts by itself when the game draws
```

Calling it without the plugin loaded crashes, so check first:

```c
int search[2] = {0, 0};
if (_vshKernelSearchModuleByName("ValCover", search) >= 0)
    valCoverShow(5000);
```

## Tell VAL which app you are starting (recommended)

Write the app's title ID (9 characters) to `ux0:/data/VitaAutoLauncher/launched` just before
you start it. If the user presses PS while the app is still loading, the system sends it
to the background before it has appeared. VAL ignores that press and asks for the app
again, but it can only do that if it knows which app you started. Without the note the
user can end up in LiveArea, and the app may be lost. See the README for the details.

## Your own picture while the game loads

Before `valCoverShow`, write a 960x544 RGBA picture to `VALCOVER_PICTURE`
(see `kernel/valmenu.h`). It is used once, then deleted.

## Your own pause menu

`kernel/valmenu.h` describes the file: a picture, where its buttons are, and up to a few
recent games.
