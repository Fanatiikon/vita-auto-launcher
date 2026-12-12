#pragma once

// valCoverSetShell and valCoverShow return this. Older plugins return 0, and don't have
// valCoverResume or valCoverPsTwice: calling those there crashes.
#define VALCOVER_VERSION 8
#define VALCOVER_HAS_PS_TWICE 2     // from this version on
#define VALCOVER_HAS_MENU     3
#define VALCOVER_HAS_PS_HELD  4
#define VALCOVER_HAS_PS_ONCE  5
#define VALCOVER_HAS_LAUNCHER 6
#define VALCOVER_HAS_AGAIN    7
#define VALCOVER_HAS_START_PS 8

// what valCoverMenuResult returns
enum { VALCOVER_MENU_WAITING, VALCOVER_MENU_RESUME, VALCOVER_MENU_CLOSE, VALCOVER_MENU_GONE,
       VALCOVER_MENU_GAME = 16 };     // plus which one of the picture's games

// SceShell calls this once, so the kernel knows whose screen to paint.
int valCoverSetShell(void);
// Black out LiveArea for up to this many milliseconds (at most 5000), or until another app draws.
int valCoverShow(unsigned int ms);
int valCoverHide(void);
// For going back to an app that is already open.
int valCoverResume(void);
// Like valCoverShow, with the PS5ita logo in the middle.
int valCoverBoot(unsigned int ms);
// 1 if the PS button has asked for the launcher since the last call: pressed twice, or
// once (not twice, not held) after valCoverPsOnce(1).
int valCoverPsTwice(void);
// Whether one press of PS is enough. Only for a launcher that stays open beside a game.
int valCoverPsOnce(int once);
// Shows the pause menu over LiveArea, which gets no buttons or touches meanwhile. game is
// the title ID of the paused game, to find a picture made for it (see valmenu.h).
int valCoverMenu(const char *game);
// Which was chosen. VALCOVER_MENU_WAITING until then.
int valCoverMenuResult(void);
// For a launcher that wants the PS button for itself while it is on screen (it also has to
// lock the button with sceShellUtilLock). Returns whether it is held down. While this is
// being called, every few hundredths of a second, presses are the caller's own.
int valCoverPsHeld(void);
// Cover whenever the app with this process ID starts another, without it having to ask.
// 0 for none.
int valCoverLauncher(int pid);
// 1 if PS was pressed while an app the launcher started was still loading, since this was
// last called. That sends the app to the background before it has appeared: ask for it again.
int valCoverStartPress(void);
// Cover as soon as the app with this process ID ends. 0 stops watching.
int valCoverWatch(int pid);
// For an app that closes and opens again by itself as it starts (Adrenaline does, the first
// time after the Vita starts): keeps the screen covered, over the app's own frames too,
// until valCoverHide. Call it again and again while waiting. Returns 1 if the loading
// picture is what is shown.
int valCoverAgain(void);
