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

## Your own picture while the game loads

Before `valCoverShow`, write a 960x544 RGBA picture to `VALCOVER_PICTURE`
(see `kernel/valmenu.h`). It is used once, then deleted.

## Your own pause menu

`kernel/valmenu.h` describes the file: a picture, where its buttons are, and up to a few
recent games.
