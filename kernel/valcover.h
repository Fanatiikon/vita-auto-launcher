#pragma once

// valCoverSetShell and valCoverShow return this. Older plugins return 0, and don't have
// valCoverResume or valCoverPsTwice: calling those there crashes.
#define VALCOVER_VERSION 2

// SceShell calls this once, so the kernel knows whose screen to paint.
int valCoverSetShell(void);
// Black out LiveArea for up to this many milliseconds (at most 5000), or until another app draws.
int valCoverShow(unsigned int ms);
int valCoverHide(void);
// For going back to an app that is already open.
int valCoverResume(void);
// Like valCoverShow, with the PS5ita logo in the middle.
int valCoverBoot(unsigned int ms);
// 1 if the PS button has been pressed twice quickly since the last call.
int valCoverPsTwice(void);
// Cover as soon as the app with this process ID ends. 0 stops watching.
int valCoverWatch(int pid);
